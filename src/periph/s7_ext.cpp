#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/s7_ext.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int MODE_PIN6 = 0x01;
constexpr int MODE_PIN7 = 0x02;
constexpr int LINE_PIN6 = 0x10;
constexpr int LINE_PIN7 = 0x20;
constexpr int LINE_PIN8 = 0x40;

static_assert(std::is_standard_layout_v<S7Pointer> && std::is_trivially_copyable_v<S7Pointer>, "the chip is plain data");

static_assert(std::is_standard_layout_v<S7Ext> && std::is_trivially_copyable_v<S7Ext>, "the chip is plain data");
using namespace scemu::core;
using namespace scemu::cpu;


void S7Ext::init(uint32_t clock)
{
	*this = S7Ext{};
	mouse.init(clock);
	remote.init(clock);
	device = SCEMU_EXT_PORT_MOUSE;
}

static bool has_mouse(const S7Ext *e)
{
	return e->device == SCEMU_EXT_PORT_MOUSE || e->device == SCEMU_EXT_PORT_REMOTE_MOUSE;
}

static bool has_remote(const S7Ext *e)
{
	return e->device == SCEMU_EXT_PORT_REMOTE || e->device == SCEMU_EXT_PORT_REMOTE_MOUSE;
}

static MsxMouse *jack(S7Ext *e)
{
	return e->device == SCEMU_EXT_PORT_REMOTE_MOUSE ? &e->mouse : nullptr;
}

static void drive(S7Ext *e, uint64_t now)
{
	if (e->device == SCEMU_EXT_PORT_MOUSE)
		e->mouse.write_strobe(e->pin8, now);
	else if (has_remote(e))
		e->remote.lines(e->pin6, e->pin7, e->pin8, now);
}

static void power_on(S7Ext *e, uint64_t now)
{
	e->mouse.reset();
	if (has_remote(e))
	{
		e->remote.reset(jack(e), now);
		e->remote.lines(e->pin6, e->pin7, e->pin8, now);
	}
}

void S7Ext::reset(uint64_t now)
{
	mode = 0;
	latch = 0;
	pin6 = pin7 = true;
	pin8 = false;
	power_on(this, now);
}

void S7Ext::plug(scemu_ext_port_t plugged, uint64_t now)
{
	if (plugged == device)
		return;
	device = plugged;
	power_on(this, now);
	drive(this, now);
}

void S7Ext::write_mode(uint8_t data, uint64_t now)
{
	mode = data;
	if (!(data & MODE_PIN6))
		pin6 = true;
	if (!(data & MODE_PIN7))
		pin7 = true;
	drive(this, now);
}

void S7Ext::write(uint8_t data, uint64_t now)
{
	latch = data;
	if (mode & MODE_PIN6)
		pin6 = (data & LINE_PIN6) != 0;
	if (mode & MODE_PIN7)
		pin7 = (data & LINE_PIN7) != 0;
	pin8 = (data & LINE_PIN8) != 0;
	drive(this, now);
}

uint8_t S7Ext::read(uint64_t now)
{
	if (device == SCEMU_EXT_PORT_MOUSE)
		return mouse.read();
	if (has_remote(this))
		return remote.read(now);
	return 0xff;
}

void S7Ext::advance(uint64_t now)
{
	if (has_remote(this))
		remote.advance(now);
}

void S7Ext::move_mouse(int dx, int dy, unsigned buttons)
{
	if (!has_mouse(this))
		return;
	mouse.move(dx, dy);
	mouse.set_buttons((buttons & SCEMU_MOUSE_LEFT ? MSX_MOUSE_LEFT : 0) | (buttons & SCEMU_MOUSE_RIGHT ? MSX_MOUSE_RIGHT : 0));
}

void S7Ext::remote_key(scemu_remote_key_t key, bool down)
{
	static const uint8_t CODES[SCEMU_REMOTE_KEY_COUNT] =
	{
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
		0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b,
		0x1c, 0x1d, 0x1e, 0x1f, RC100_KEY_START_STOP, RC100_KEY_REC,
	};
	if ((unsigned)key < SCEMU_REMOTE_KEY_COUNT)
		remote.key(CODES[key], down);
}

void S7Ext::remote_dial(int steps)
{
	if (has_remote(this))
		remote.turn_dial(steps);
}

uint32_t S7Ext::remote_leds() const
{
	if (!has_remote(this))
		return 0;
	return (uint32_t)(remote.led_word(0) & 0x3fff) |
	       ((uint32_t)(remote.led_word(1) & 0x3fff) << SCEMU_REMOTE_LED_SECOND);
}

void S7Ext::state(StateRegistry *reg)
{
	reg->var(1, device);
	reg->var(2, mode);
	reg->var(3, latch);
	reg->flag(4, pin6);
	reg->flag(5, pin7);
	reg->flag(6, pin8);

	reg->chunk("MOUS");
	mouse.state(reg);

	reg->chunk("RC  ");
	remote.state(reg);
}

void S7Ext::restored()
{
	remote.jack = jack(this);
}

/* ---------------------------------------------------------------- the firmware's pointer */

constexpr int OPENING = 15;
constexpr int CLAMP_X = 26;
constexpr int ROUTINE = OPENING + 2 * CLAMP_X + 3;
constexpr int SEARCH_SECONDS = 1;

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
	*limit = c[2] | (c[3] << 8);
	return true;
}

static bool routine_at(S7Pointer *p, const uint8_t *dram, uint32_t at)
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

bool S7Pointer::locate(const S7Ga *ga, uint64_t frame, uint32_t rate)
{
	if (s7_ga_boot(ga->regs[0]))
		return found = false;
	if (found && routine_at(this, ga->dram, at))
		return true;
	found = false;
	if (std::ranges::any_of(KNOWN, [this, ga](uint32_t at) { return routine_at(this, ga->dram, at); }))
		return true;
	if (searched && frame - searched < (uint64_t)rate * SEARCH_SECONDS)
		return false;
	searched = frame ? frame : 1;
	const uint8_t *d = ga->dram;
	for (uint32_t offset = 0; offset + ROUTINE <= S7_GA_DRAM_SIZE; offset++)
	{
		const uint8_t *c = static_cast<const uint8_t *>(memchr(d + offset, 0xbc, S7_GA_DRAM_SIZE - ROUTINE - offset + 1));
		if (!c)
			break;
		offset = c - d;
		if (routine_at(this, d, offset))
			return true;
	}
	return false;
}

static bool data_word(const S7Ga *ga, uint16_t address, int16_t *value)
{
	const uint16_t bank = ga->bank(false, address);
	if (address < 0x100 || s7_ga_boot(bank))
		return false;
	const uint32_t a = s7_ga_address(bank, address & ~1u);
	*value = ga->dram[a] | (ga->dram[(a + 1) & 0xfffff] << 8);
	return true;
}

static int clamp(int v, int lo, int hi)
{
	return v > hi ? hi : v < lo ? lo : v;
}

bool S7Pointer::set(S7Ga *ga, int px, int py, uint64_t frame)
{
	if (!found)
		return false;
	int16_t l[4];
	for (int n = 0; n < 4; n++)
		if (!data_word(ga, limit[n], &l[n]))
			return false;
	x = clamp(px, l[1], l[0]);
	y = clamp(py, l[3], l[2]);
	if (!pending)
		since = frame;
	pending = true;
	return true;
}

std::optional<core::Point> S7Pointer::get(const S7Ga *ga) const
{
	if (!found)
		return std::nullopt;
	const uint8_t *r = ga->cpu->reg.data();
	return core::Point{ (int16_t)(r[x_reg] | (r[x_reg + 1] << 8)), r[y_reg] };
}

static uint32_t pc_address(const S7Ga *ga)
{
	const uint16_t pc = ga->cpu->pc, bank = ga->bank(true, pc);
	return s7_ga_boot(bank) ? UINT32_MAX : s7_ga_address(bank, pc);
}

static void write(S7Pointer *p, S7Ga *ga)
{
	uint8_t *r = ga->cpu->reg.data();
	r[p->x_reg] = p->x;
	r[p->x_reg + 1] = p->x >> 8;
	r[p->y_reg] = p->y;
	p->pending = false;
}

void S7Pointer::watch(S7Ga *ga)
{
	if (pc_address(ga) == at)
		write(this, ga);
}

void S7Pointer::apply(S7Ga *ga, uint64_t frame, uint32_t rate)
{
	if (!pending || frame - since < rate / 10)
		return;
	const uint32_t pc = pc_address(ga);
	if (pc < at || pc >= at + ROUTINE)
		write(this, ga);
}

bool S7Pointer::set_dots(S7Ga *ga, const Rf5c16 *vdp, uint64_t frame, uint32_t rate, int px, int py)
{
	if (!locate(ga, frame, rate))
		return false;
	return set(ga, px / (int)vdp->cursor_scale(), py, frame);
}

std::optional<core::Point> S7Pointer::get_dots(S7Ga *ga, const Rf5c16 *vdp, uint64_t frame, uint32_t rate)
{
	if (!locate(ga, frame, rate))
		return std::nullopt;
	std::optional<core::Point> p = get(ga);
	if (p)
		p->x *= vdp->cursor_scale();
	return p;
}
}
