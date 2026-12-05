#include <stdlib.h>
#include <string.h>
#include "periph/wave_rom.h"

static const uint8_t SRJV80_LINES[19] = { 2, 0, 3, 4, 1, 9, 13, 10, 18, 17, 6, 15, 11, 16, 8, 5, 12, 7, 14 };
static const uint8_t SRX_LINES[18] = { 0, 4, 2, 3, 1, 13, 7, 12, 5, 10, 16, 9, 6, 8, 14, 17, 11, 15 };
/* the SRX permutation wired the other way round */
static const uint8_t ADDRESS_LINES_SC8850[18] = { 0, 4, 2, 3, 1, 8, 12, 6, 13, 11, 9, 16, 7, 5, 14, 17, 10, 15 };

#define DESCRAMBLE_MAX_GROUPS 4

static void descramble_lines(uint8_t *out, const uint8_t *in, size_t size, const uint8_t *address_lines, int bits)
{
	static const uint8_t data_lines[8] = { 2, 0, 4, 5, 7, 6, 3, 1 };
	const int groups = (bits + 5) / 6;
	uint32_t address_of[DESCRAMBLE_MAX_GROUPS][64];
	uint8_t data_of[256];

	for (int part = 0; part < groups; part++)
		for (int v = 0; v < 64; v++)
		{
			uint32_t address = 0;
			for (int b = 0; b < 6 && part * 6 + b < bits; b++)
				if ((v >> b) & 1)
					address |= 1u << address_lines[part * 6 + b];
			address_of[part][v] = address;
		}
	for (int v = 0; v < 256; v++)
	{
		uint8_t data = 0;
		for (int b = 0; b < 8; b++)
			if ((v >> data_lines[b]) & 1)
				data |= (uint8_t)(1u << b);
		data_of[v] = (uint8_t)data;
	}

	for (size_t i = 0; i < size; i++)
	{
		size_t address = i & ~(((size_t)1 << bits) - 1);
		for (int part = 0; part < groups; part++)
			address |= address_of[part][(i >> (part * 6)) & 63];
		out[i] = data_of[in[address]];
	}
}

void wave_descramble(uint8_t *out, const uint8_t *in, size_t size, wave_wiring_t wiring)
{
	if (wiring == WAVE_WIRING_SRX)
		descramble_lines(out, in, size, SRX_LINES, 18);
	else if (wiring == WAVE_WIRING_SC8850)
		descramble_lines(out, in, size, ADDRESS_LINES_SC8850, 18);
	else
		descramble_lines(out, in, size, SRJV80_LINES, 19);
}

#define MB(n) ((uint32_t)(n) << 20)

static const wave_dump_t DUMP_SC55 = { WAVE_WIRING_SRJV80, { MB(1), MB(1), MB(1) } };
static const wave_dump_t DUMP_SC55MK2 = { WAVE_WIRING_SRJV80, { MB(2), MB(1) } };
static const wave_dump_t DUMP_SC88 = { WAVE_WIRING_SRX, { MB(2), MB(2), MB(2), MB(2) } };
static const wave_dump_t DUMP_SC88PRO = { WAVE_WIRING_SRX, { MB(4), MB(4), MB(4), MB(4), MB(4) } };
static const wave_dump_t DUMP_VEGSPRO = { WAVE_WIRING_SRX, { MB(8), MB(8), MB(4) } };
static const wave_dump_t DUMP_SC8820 = { WAVE_WIRING_SC8850, { MB(16), MB(8) } };
static const wave_dump_t DUMP_SC8850 = { WAVE_WIRING_SC8850, { MB(16), MB(16) } };
static const wave_dump_t DUMP_JV880 = { WAVE_WIRING_SRJV80, { MB(2), MB(2) } };
static const wave_dump_t DUMP_JV1080 = { WAVE_WIRING_SRX, { MB(2), MB(2), MB(2), MB(2) } };
static const wave_dump_t DUMP_XV = { WAVE_WIRING_SRX, { MB(16), MB(16) } };

/* the SC-55s: each chip on a 2 MB select without A20; the SC-88Pro's and the VE-GS Pro's set is the first 20 MB of
 * the SC-8850's and the SC-8820's, on their wiring */
const wave_set_t WAVE_SET_SC55 = { MB(6), MB(2), { &DUMP_SC55 } };
const wave_set_t WAVE_SET_SC55MK2 = { MB(4), MB(2), { &DUMP_SC55MK2 } };
const wave_set_t WAVE_SET_SC88 = { MB(8), 0, { &DUMP_SC88 } };
const wave_set_t WAVE_SET_SC88PRO = { MB(20), 0, { &DUMP_SC88PRO, &DUMP_VEGSPRO, &DUMP_SC8850, &DUMP_SC8820 } };
const wave_set_t WAVE_SET_VEGSPRO = { MB(20), 0, { &DUMP_VEGSPRO, &DUMP_SC88PRO, &DUMP_SC8850, &DUMP_SC8820 } };
const wave_set_t WAVE_SET_SC8820 = { MB(24), 0, { &DUMP_SC8820 } };
const wave_set_t WAVE_SET_SC8850 = { MB(32), 0, { &DUMP_SC8850 } };
const wave_set_t WAVE_SET_JV880 = { MB(4), 0, { &DUMP_JV880 } };
const wave_set_t WAVE_SET_JV1080 = { MB(8), 0, { &DUMP_JV1080 } };
const wave_set_t WAVE_SET_XV = { MB(32), 0, { &DUMP_XV } };
const wave_set_t WAVE_SET_SD = { MB(32), 0, { &DUMP_XV } };

static size_t dump_size(const wave_dump_t *d)
{
	size_t size = 0;
	for (int n = 0; n < WAVE_DUMP_CHIPS && d->chip[n]; n++)
		size += d->chip[n];
	return size;
}

static bool dump_matches(const wave_dump_t *d, const scemu_roms_t *roms)
{
	int n = 0;
	for (; n < WAVE_DUMP_CHIPS && d->chip[n]; n++)
		if (n >= roms->wave_chip_count || !roms->wave_chip[n] || roms->wave_chip_size[n] != d->chip[n])
			return false;
	return n == roms->wave_chip_count;
}

/* the dump the images are, as chips or descrambled; NULL for none */
static const wave_dump_t *find_dump(const wave_set_t *set, const scemu_roms_t *roms, bool *descrambled)
{
	*descrambled = roms->wave_chip_count == 0;
	for (int n = 0; n < WAVE_SET_DUMPS && set->dumps[n]; n++)
	{
		const wave_dump_t *d = set->dumps[n];
		if (*descrambled ? roms->wave_rom && roms->wave_rom_size == dump_size(d) : dump_matches(d, roms))
			return d;
	}
	return NULL;
}

const char *wave_set_check(const wave_set_t *set, const scemu_roms_t *roms)
{
	bool descrambled;
	if (find_dump(set, roms, &descrambled))
		return NULL;
	if (descrambled)
		return roms->wave_rom ? "the descrambled wave set has the wrong size" : "no wave ROMs";
	return "the wave ROMs do not make a set";
}

const uint8_t *wave_set_take(const wave_set_t *set, const scemu_roms_t *roms, uint8_t **owned)
{
	*owned = NULL;
	bool descrambled;
	const wave_dump_t *d = find_dump(set, roms, &descrambled);
	if (!d)
		return NULL;
	if (descrambled && !set->select)
		return roms->wave_rom;
	if (!(*owned = malloc(set->size)))
		return NULL;
	size_t at = 0, from = 0;
	for (int n = 0; n < WAVE_DUMP_CHIPS && d->chip[n] && at < set->size; n++)
	{
		const size_t chip = d->chip[n];
		const size_t take = chip < set->size - at ? chip : set->size - at;
		if (descrambled)
			memcpy(*owned + at, (const uint8_t *)roms->wave_rom + from, take);
		else
			wave_descramble(*owned + at, roms->wave_chip[n], take, d->wiring);
		from += chip;
		const size_t select = set->select ? set->select : take;
		for (size_t fill = take; fill < select; fill += take)
			memcpy(*owned + at + fill, *owned + at, take);
		at += select;
	}
	return *owned;
}

uint64_t wave_hash_add(uint64_t h, const void *data, size_t size)
{
	const uint8_t *p = data;
	for (size_t n = 0; n + 8 <= size; n += 8)
	{
		uint64_t v;
		memcpy(&v, p + n, 8);
		h = (h ^ v) * 0x100000001b3ull;
	}
	for (size_t n = size & ~(size_t)7; n < size; n++)
		h = (h ^ p[n]) * 0x100000001b3ull;
	return h ^ (uint64_t)size;
}

void wave_map_selects(space_t *space, const uint8_t *image, size_t size, uint32_t piece)
{
	for (size_t at = 0, n = 0; at < size; at += piece, n++)
		space_map_memory(space, (uint32_t)(n << 24), 1u << 24, (void *)(image + at), (uint32_t)(size - at < piece ? size - at : piece), false);
}

bool wave_map_board(space_t *space, uint32_t first, uint32_t cells, uint8_t *image, size_t size, bool srx)
{
	if (srx)
	{
		uint16_t *words = (uint16_t *)(void *)image;
		for (size_t n = 0; n < size / 2; n++)
			words[n] = (uint16_t)(image[2 * n] | (image[2 * n + 1] << 8));
		return space_map_memory(space, first, cells, words, (uint32_t)(size / 2), false);
	}
	const space_region_t region = { first, cells, image, (uint32_t)size, 8, false, NULL, NULL, NULL };
	return space_map(space, &region);
}
