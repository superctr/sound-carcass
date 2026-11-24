/* scemu_mode: the sound mode each firmware keeps in RAM, read where scemu knows the firmware (by its program ROM's
 * hash).  Each entry is a byte's address in the CPU's space and the mode each of its values means: the byte that
 * followed the mode in every mode the panel's keys and the mode messages reach, with the menus opened between, the
 * sounds and parts changed and the boards fitted or not, and nothing else; where a few do, the firmware's own mode
 * variable, a static (never what a heap allocates, which moves with what was done before).  tools/find_mode_byte.py
 * finds them, by the plans in tools/mode_plans.json. */

#include "scemu_internal.h"

uint64_t scemu_program_hash(const void *data, size_t size)
{
	const uint8_t *p = data;
	uint64_t h = 0xcbf29ce484222325ull;
	for (size_t n = 0; p && n < size; n++)
		h = (h ^ p[n]) * 0x100000001b3ull;
	return h;
}

#define P SCEMU_MODE_PATCH
#define F SCEMU_MODE_PERFORMANCE
#define R SCEMU_MODE_RHYTHM
#define G SCEMU_MODE_GM
#define M SCEMU_MODE_MULTITIMBRE

typedef struct mode_byte
{
	uint64_t program;
	uint32_t address;
	scemu_mode_t values[8];
	/* where the first says patch, a second byte that tells a rhythm set from a patch */
	uint32_t kind;
	scemu_mode_t kinds[8];
	/* where set, the value is a field of the big-endian halfword at the address: its three bits from this one */
	uint8_t shift;
} mode_byte_t;

static const mode_byte_t MODE_BYTES[] =
{
	/* the JV-880: Panel mode in the battery SRAM */
	{ 0xf148f1e41ffa6098ull, 0x0c0011, { F, P } },
	/* the JV-1080: the halfword the mode lamps are drawn from (its low byte), RHYTHM apart from PERFORM (its Panel
	 * mode parameter has the two as one) and a performance part's patch (3, PERFORM and PATCH lit) apart from both */
	{ 0x64d05f27c18ee14full, 0x0101f295, { F, P, R, F, G } },
	/* the XVs: the play screens' mode byte, a static the mode lamps are lit by (4 and 5 a performance part's patch or
	 * rhythm set); the XV-3080 1.11's and the XV-5080 1.30's and 1.28's (the same address) */
	{ 0x110218e155d3d15cull, 0x0101be78, { 0, F, P, R, F, F, G } },
	{ 0x356d75dd1e4e9822ull, 0x01256414, { 0, F, P, R, F, F, G } },
	{ 0xe0ac5fe3a497579bull, 0x01256414, { 0, F, P, R, F, F, G } },
	/* the Fantom: its Sound Mode parameter (the top three bits of the Setup block's first byte, which its RQ1 answers
	 * with; GM1, GM2 and GS the multitimbre's), and in patch mode the kind of sound the mode switch sets, which on a
	 * part's Patch Edit screen is the part's, not the mode; the 1.20's and the 1.18's (0x30 lower) */
	{ 0x6847d541495128dcull, 0x0c5f8ac0, { F, P, M, M, M, M }, 0x0c58214e, { 0, 0, 0, P, 0, 0, R }, 13 },
	{ 0x66b13c70a0965796ull, 0x0c5f8a90, { F, P, M, M, M, M }, 0x0c58211e, { 0, 0, 0, P, 0, 0, R }, 13 },
	/* the Studio Canvases: the system's mode parameter, the one the SD-90's display draws its mode mark from (1 native,
	 * 2 GM1, 3 GM2, 4 GS and XG, which a bit beside it tells apart; their own is also in the multitimbre's name) */
	{ 0x18831cef1f15db8cull, 0x08260d34, { 0, M, G, G, G }, 0, { 0 }, 6 },
	{ 0x56490b51a5089f65ull, 0x082119b8, { 0, M, G, G, G }, 0, { 0 }, 6 },
	/* the SC-880 1.04: a performance loaded or a patch, the same after a GS reset (whose setup bank reads 00 in either) */
	{ 0xa92b42d08f67af05ull, 0xc04a41, { P, F } },
};

/* the performance mode's performance and the patch mode's patch, bytes in the battery SRAM beside Panel mode */
static const struct { uint64_t program; scemu_mode_t mode; uint32_t address; } SLOT_BYTES[] =
{
	{ 0xf148f1e41ffa6098ull, SCEMU_MODE_PERFORMANCE, 0x0c000e },
	{ 0xf148f1e41ffa6098ull, SCEMU_MODE_PATCH, 0x0c000f },
};

int scemu_slot(scemu_t *m, scemu_mode_t mode)
{
	for (size_t n = 0; n < sizeof(SLOT_BYTES) / sizeof(SLOT_BYTES[0]); n++)
		if (SLOT_BYTES[n].program == m->program_id && SLOT_BYTES[n].mode == mode)
		{
			uint8_t v = 0;
			scemu_read(m, SCEMU_SPACE_PROGRAM, SLOT_BYTES[n].address, &v, 1, 8);
			return v;
		}
	return -1;
}

uint64_t scemu_program_id(const scemu_t *m)
{
	return m->program_id;
}

scemu_mode_t scemu_mode(scemu_t *m)
{
	for (size_t n = 0; n < sizeof(MODE_BYTES) / sizeof(MODE_BYTES[0]); n++)
	{
		const mode_byte_t *e = &MODE_BYTES[n];
		if (!e->program || e->program != m->program_id)
			continue;
		uint8_t v = 0xff;
		if (e->shift)
		{
			uint8_t h[2] = { 0xff, 0xff };
			scemu_read(m, SCEMU_SPACE_PROGRAM, e->address, h, 2, 8);
			v = (uint8_t)((((unsigned)h[0] << 8 | h[1]) >> e->shift) & 7);
		}
		else
			scemu_read(m, SCEMU_SPACE_PROGRAM, e->address, &v, 1, 8);
		const scemu_mode_t mode = v < 8 ? e->values[v] : SCEMU_MODE_UNKNOWN;
		if (mode != SCEMU_MODE_PATCH || !e->kind)
			return mode;
		v = 0xff;
		scemu_read(m, SCEMU_SPACE_PROGRAM, e->kind, &v, 1, 8);
		return v < 8 && e->kinds[v] ? e->kinds[v] : mode;
	}
	return SCEMU_MODE_UNKNOWN;
}
