#include <string.h>
#include "periph/s7_ext.h"
#include "core/state.h"

#define MODE_PIN6 0x01
#define MODE_PIN7 0x02
#define LINE_PIN6 0x10
#define LINE_PIN7 0x20
#define LINE_PIN8 0x40

void s7_ext_init(s7_ext_t *e, uint32_t clock)
{
	memset(e, 0, sizeof(*e));
	msx_mouse_init(&e->mouse, clock);
	rc100_hle_init(&e->remote, clock);
	e->device = SCEMU_EXT_PORT_MOUSE;
}

static bool has_mouse(const s7_ext_t *e)
{
	return e->device == SCEMU_EXT_PORT_MOUSE || e->device == SCEMU_EXT_PORT_REMOTE_MOUSE;
}

static bool has_remote(const s7_ext_t *e)
{
	return e->device == SCEMU_EXT_PORT_REMOTE || e->device == SCEMU_EXT_PORT_REMOTE_MOUSE;
}

static msx_mouse_t *jack(s7_ext_t *e)
{
	return e->device == SCEMU_EXT_PORT_REMOTE_MOUSE ? &e->mouse : NULL;
}

static void drive(s7_ext_t *e, uint64_t now)
{
	if (e->device == SCEMU_EXT_PORT_MOUSE)
		msx_mouse_strobe(&e->mouse, e->pin8, now);
	else if (has_remote(e))
		rc100_hle_lines(&e->remote, e->pin6, e->pin7, e->pin8, now);
}

static void power_on(s7_ext_t *e, uint64_t now)
{
	msx_mouse_reset(&e->mouse);
	if (has_remote(e))
	{
		rc100_hle_reset(&e->remote, jack(e), now);
		rc100_hle_lines(&e->remote, e->pin6, e->pin7, e->pin8, now);
	}
}

void s7_ext_reset(s7_ext_t *e, uint64_t now)
{
	e->mode = 0;
	e->latch = 0;
	e->pin6 = e->pin7 = true;
	e->pin8 = false;
	power_on(e, now);
}

void s7_ext_plug(s7_ext_t *e, scemu_ext_port_t device, uint64_t now)
{
	if (device == e->device)
		return;
	e->device = device;
	power_on(e, now);
	drive(e, now);
}

void s7_ext_write_mode(s7_ext_t *e, uint8_t data, uint64_t now)
{
	e->mode = data;
	if (!(data & MODE_PIN6))
		e->pin6 = true;
	if (!(data & MODE_PIN7))
		e->pin7 = true;
	drive(e, now);
}

void s7_ext_write(s7_ext_t *e, uint8_t data, uint64_t now)
{
	e->latch = data;
	if (e->mode & MODE_PIN6)
		e->pin6 = (data & LINE_PIN6) != 0;
	if (e->mode & MODE_PIN7)
		e->pin7 = (data & LINE_PIN7) != 0;
	e->pin8 = (data & LINE_PIN8) != 0;
	drive(e, now);
}

uint8_t s7_ext_read(s7_ext_t *e, uint64_t now)
{
	if (e->device == SCEMU_EXT_PORT_MOUSE)
		return msx_mouse_read(&e->mouse);
	if (has_remote(e))
		return rc100_hle_read(&e->remote, now);
	return 0xff;
}

void s7_ext_advance(s7_ext_t *e, uint64_t now)
{
	if (has_remote(e))
		rc100_hle_advance(&e->remote, now);
}

void s7_ext_mouse(s7_ext_t *e, int dx, int dy, unsigned buttons)
{
	if (!has_mouse(e))
		return;
	msx_mouse_move(&e->mouse, dx, dy);
	msx_mouse_buttons(&e->mouse, (buttons & SCEMU_MOUSE_LEFT ? MSX_MOUSE_LEFT : 0) | (buttons & SCEMU_MOUSE_RIGHT ? MSX_MOUSE_RIGHT : 0));
}

void s7_ext_remote_key(s7_ext_t *e, scemu_remote_key_t key, bool down)
{
	static const uint8_t CODES[SCEMU_REMOTE_KEY_COUNT] =
	{
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
		0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b,
		0x1c, 0x1d, 0x1e, 0x1f, RC100_KEY_START_STOP, RC100_KEY_REC,
	};
	if ((unsigned)key < SCEMU_REMOTE_KEY_COUNT)
		rc100_hle_key(&e->remote, CODES[key], down);
}

void s7_ext_remote_dial(s7_ext_t *e, int steps)
{
	if (has_remote(e))
		rc100_hle_dial(&e->remote, steps);
}

uint32_t s7_ext_remote_leds(const s7_ext_t *e)
{
	if (!has_remote(e))
		return 0;
	return (uint32_t)(rc100_hle_leds(&e->remote, 0) & 0x3fff) |
	       ((uint32_t)(rc100_hle_leds(&e->remote, 1) & 0x3fff) << SCEMU_REMOTE_LED_SECOND);
}

void s7_ext_state(s7_ext_t *e, state_registry_t *reg)
{
	state_var(reg, 1, e->device);
	state_var(reg, 2, e->mode);
	state_var(reg, 3, e->latch);
	state_bool(reg, 4, e->pin6);
	state_bool(reg, 5, e->pin7);
	state_bool(reg, 6, e->pin8);

	state_chunk(reg, "MOUS");
	msx_mouse_state(&e->mouse, reg);

	state_chunk(reg, "RC  ");
	rc100_hle_state(&e->remote, reg);
}

void s7_ext_restored(s7_ext_t *e)
{
	e->remote.jack = jack(e);
}

/* ---------------------------------------------------------------- the firmware's pointer */

#define OPENING 15
#define CLAMP_X 26
#define ROUTINE (OPENING + 2 * CLAMP_X + 3)
#define SEARCH_SECONDS 1

/* the opening: ldbse 28,DX / add X,28 / ldbze 2a,Y / ldbse 28,DY / add 2a,28 */
static bool opening(const uint8_t *c, uint8_t *x, uint8_t *y)
{
	if (c[0] != 0xbc || c[2] != 0x28 || c[3] != 0x64 || c[4] != 0x28 || c[6] != 0xac || c[8] != 0x2a ||
	    c[9] != 0xbc || c[11] != 0x28 || c[12] != 0x64 || c[13] != 0x28 || c[14] != 0x2a)
		return false;
	*x = c[5];
	*y = c[7];
	return true;
}

/* cmp REG,LIMIT (long-indexed off the zero register): 8B 01 lo hi REG */
static bool compare(const uint8_t *c, uint8_t reg, uint16_t *limit)
{
	if (c[0] != 0x8b || c[1] != 0x01 || c[4] != reg)
		return false;
	*limit = (uint16_t)(c[2] | (c[3] << 8));
	return true;
}

static bool routine_at(s7_pointer_t *p, const uint8_t *dram, uint32_t at)
{
	if (at + ROUTINE > S7_GA_DRAM_SIZE)
		return false;
	const uint8_t *c = dram + at;
	uint8_t x, y;
	uint16_t limit[4];
	if (!opening(c, &x, &y))
		return false;
	c += OPENING;
	if (!compare(c, x, &limit[0]) || !compare(c + 14, x, &limit[1]) || !compare(c + CLAMP_X, 0x2a, &limit[2]) ||
	    !compare(c + CLAMP_X + 14, 0x2a, &limit[3]))
		return false;
	c += 2 * CLAMP_X;
	if (c[0] != 0xc4 || c[1] != y || c[2] != 0x2a)
		return false;
	p->found = true;
	p->at = at;
	p->x_reg = x;
	p->y_reg = y;
	memcpy(p->limit, limit, sizeof(limit));
	return true;
}

static const uint32_t KNOWN[] =
{
	0x067ad,   /* S-770 and S-750, SYS-772 2.25 */
	0x144ca,   /* S-760, system 2.24 */
};

bool s7_pointer_locate(s7_pointer_t *p, const s7_ga_t *ga, uint64_t frame, uint32_t rate)
{
	if (s7_ga_boot(ga->regs[0]))
		return p->found = false;
	if (p->found && routine_at(p, ga->dram, p->at))
		return true;
	p->found = false;
	for (size_t n = 0; n < sizeof(KNOWN) / sizeof(KNOWN[0]); n++)
		if (routine_at(p, ga->dram, KNOWN[n]))
			return true;
	if (p->searched && frame - p->searched < (uint64_t)rate * SEARCH_SECONDS)
		return false;
	p->searched = frame ? frame : 1;
	const uint8_t *d = ga->dram;
	for (uint32_t at = 0; at + ROUTINE <= S7_GA_DRAM_SIZE; at++)
	{
		const uint8_t *c = memchr(d + at, 0xbc, S7_GA_DRAM_SIZE - ROUTINE - at + 1);
		if (!c)
			break;
		at = (uint32_t)(c - d);
		if (routine_at(p, d, at))
			return true;
	}
	return false;
}

static bool data_word(const s7_ga_t *ga, uint16_t address, int16_t *value)
{
	const uint16_t bank = s7_ga_bank(ga, false, address);
	if (address < 0x100 || s7_ga_boot(bank))
		return false;
	const uint32_t a = s7_ga_address(bank, (uint16_t)(address & ~1u));
	*value = (int16_t)(ga->dram[a] | (ga->dram[(a + 1) & 0xfffff] << 8));
	return true;
}

static int clamp(int v, int lo, int hi)
{
	return v > hi ? hi : v < lo ? lo : v;
}

bool s7_pointer_set(s7_pointer_t *p, s7_ga_t *ga, int x, int y, uint64_t frame)
{
	if (!p->found)
		return false;
	int16_t l[4];
	for (int n = 0; n < 4; n++)
		if (!data_word(ga, p->limit[n], &l[n]))
			return false;
	p->x = (uint16_t)clamp(x, l[1], l[0]);
	p->y = (uint8_t)clamp(y, l[3], l[2]);
	if (!p->pending)
		p->since = frame;
	p->pending = true;
	return true;
}

bool s7_pointer_get(const s7_pointer_t *p, const s7_ga_t *ga, int *x, int *y)
{
	if (!p->found)
		return false;
	const uint8_t *r = ga->cpu->reg;
	*x = (int16_t)(r[p->x_reg] | (r[p->x_reg + 1] << 8));
	*y = r[p->y_reg];
	return true;
}

static uint32_t pc_address(const s7_ga_t *ga)
{
	const uint16_t pc = ga->cpu->pc, bank = s7_ga_bank(ga, true, pc);
	return s7_ga_boot(bank) ? UINT32_MAX : s7_ga_address(bank, pc);
}

static void write(s7_pointer_t *p, s7_ga_t *ga)
{
	uint8_t *r = ga->cpu->reg;
	r[p->x_reg] = (uint8_t)p->x;
	r[p->x_reg + 1] = (uint8_t)(p->x >> 8);
	r[p->y_reg] = p->y;
	p->pending = false;
}

void s7_pointer_watch(s7_pointer_t *p, s7_ga_t *ga)
{
	if (pc_address(ga) == p->at)
		write(p, ga);
}

void s7_pointer_apply(s7_pointer_t *p, s7_ga_t *ga, uint64_t frame, uint32_t rate)
{
	if (!p->pending || frame - p->since < rate / 10)
		return;
	const uint32_t pc = pc_address(ga);
	if (pc < p->at || pc >= p->at + ROUTINE)
		write(p, ga);
}

bool s7_pointer_set_dots(s7_pointer_t *p, s7_ga_t *ga, const rf5c16_t *vdp, uint64_t frame, uint32_t rate, int x, int y)
{
	if (!s7_pointer_locate(p, ga, frame, rate))
		return false;
	return s7_pointer_set(p, ga, x / (int)rf5c16_cursor_scale(vdp), y, frame);
}

bool s7_pointer_get_dots(s7_pointer_t *p, s7_ga_t *ga, const rf5c16_t *vdp, uint64_t frame, uint32_t rate, int *x, int *y)
{
	if (!s7_pointer_locate(p, ga, frame, rate) || !s7_pointer_get(p, ga, x, y))
		return false;
	*x *= (int)rf5c16_cursor_scale(vdp);
	return true;
}
