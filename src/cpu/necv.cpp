#include <type_traits>
#include <cstring>
#include "cpu/necv.h"
#include "core/idle.h"
#include "core/state.h"

namespace scemu::cpu
{

constexpr uint32_t BASIC_MASK = 0xfffffu;
constexpr uint32_t EXT_MASK = 0xffffffu;

static_assert(std::is_standard_layout_v<Necv> && std::is_trivially_copyable_v<Necv>, "the chip is plain data");
static_assert(std::is_trivially_copyable_v<V30>, "the chip is plain data");
static_assert(std::is_trivially_copyable_v<Necv25>, "the chip is plain data");
using namespace scemu::core;


enum { REP_NONE = 0, REP_NC = 0x64, REP_C = 0x65, REP_NE = 0xf2, REP_E = 0xf3 };
enum { SEG_DS1 = 0, SEG_PS = 1, SEG_SS = 2, SEG_DS0 = 3 };

static const uint8_t PARITY[256] = {
#define P2(n) n, n ^ 1, n ^ 1, n
#define P4(n) P2(n), P2(n ^ 1), P2(n ^ 1), P2(n)
#define P6(n) P4(n), P4(n ^ 1), P4(n ^ 1), P4(n)
	P6(1), P6(0), P6(0), P6(1)
#undef P2
#undef P4
#undef P6
};

/* ---------------------------------------------------------------- registers */

static inline uint8_t *bankp(Necv *c) { return &c->rf[(unsigned)c->bank << 5]; }

static inline uint16_t rr(const Necv *c, unsigned off)
{
	const uint8_t *p = &c->rf[((unsigned)c->bank << 5) + off];
	return p[0] | (p[1] << 8);
}

static inline void wr(Necv *c, unsigned off, uint16_t v)
{
	uint8_t *p = &bankp(c)[off];
	p[0] = v;
	p[1] = v >> 8;
}

static inline unsigned r16off(unsigned i) { return 0x1e - 2 * (i & 7); }
static inline unsigned r8off(unsigned i) { return 0x1e - 2 * (i & 3) + ((i >> 2) & 1); }
static inline unsigned sregoff(unsigned i) { return 0x0e - 2 * (i & 3); }

static inline uint16_t rg16(const Necv *c, unsigned i) { return rr(c, r16off(i)); }
static inline void rs16(Necv *c, unsigned i, uint16_t v) { wr(c, r16off(i), v); }
static inline uint8_t rg8(const Necv *c, unsigned i) { return c->rf[((unsigned)c->bank << 5) + r8off(i)]; }
static inline void rs8(Necv *c, unsigned i, uint8_t v) { c->rf[((unsigned)c->bank << 5) + r8off(i)] = v; }

size_t Necv::idle_regs(uint8_t *out) const
{
	size_t n = 32;
	memcpy(out, &rf[(unsigned)bank << 5], 32);
	out[n++] = bank;
	out[n++] = cy;
	out[n++] = p;
	out[n++] = ac;
	out[n++] = z;
	out[n++] = s;
	out[n++] = v;
	out[n++] = dir;
	out[n++] = ie;
	out[n++] = brk;
	out[n++] = ibrk;
	return n;
}

uint16_t Necv::reg(unsigned offset) const { return rr(this, offset & 0x1e); }
void Necv::set_reg(unsigned offset, uint16_t value) { wr(this, offset & 0x1e, value); }
uint8_t Necv::reg8(unsigned index) const { return rg8(this, index); }

uint16_t Necv::bank_reg(unsigned which, unsigned offset) const
{
	const uint8_t *cell = &rf[((which & 15) << 5) + (offset & 0x1e)];
	return cell[0] | (cell[1] << 8);
}

void Necv::set_bank_reg(unsigned which, unsigned offset, uint16_t value)
{
	uint8_t *cell = &rf[((which & 15) << 5) + (offset & 0x1e)];
	cell[0] = value;
	cell[1] = value >> 8;
}

uint16_t Necv::psw() const
{
	return ((unsigned)bank << 12) | (v ? NECV_F_V : 0) | (dir ? NECV_F_DIR : 0) | (ie ? NECV_F_IE : 0) |
		(brk ? NECV_F_BRK : 0) | (s ? NECV_F_S : 0) | (z ? NECV_F_Z : 0) | (ac ? NECV_F_AC : 0) |
		(p ? NECV_F_P : 0) | (ibrk ? NECV_F_IBRK : 0) | (cy ? NECV_F_CY : 0);
}

void Necv::set_psw(uint16_t psw, bool with_bank)
{
	if (with_bank)
		bank = psw >> 12;
	v = (psw & NECV_F_V) != 0;
	dir = (psw & NECV_F_DIR) != 0;
	ie = (psw & NECV_F_IE) != 0;
	brk = (psw & NECV_F_BRK) != 0;
	s = (psw & NECV_F_S) != 0;
	z = (psw & NECV_F_Z) != 0;
	ac = (psw & NECV_F_AC) != 0;
	p = (psw & NECV_F_P) != 0;
	ibrk = (psw & NECV_F_IBRK) != 0;
	cy = (psw & NECV_F_CY) != 0;
}

/* ---------------------------------------------------------------- memory */

void Necv::map(uint32_t base, uint32_t size, uint8_t *data, bool writable)
{
	for (uint32_t off = 0; off < size; off += 1u << NECV_PAGE_SHIFT)
	{
		const uint32_t page = ((base + off) & EXT_MASK) >> NECV_PAGE_SHIFT;
		fetch_page[page] = data + off;
		read_page[page] = data + off;
		write_page[page] = writable ? data + off : nullptr;
	}
}

void Necv::map_rom(uint32_t base, uint32_t size, const uint8_t *data)
{
	for (uint32_t off = 0; off < size; off += 1u << NECV_PAGE_SHIFT)
	{
		const uint32_t page = ((base + off) & EXT_MASK) >> NECV_PAGE_SHIFT;
		fetch_page[page] = data + off;
		read_page[page] = data + off;
		write_page[page] = nullptr;
	}
}

void Necv::unmap_data(uint32_t base, uint32_t size)
{
	for (uint32_t off = 0; off < size; off += 1u << NECV_PAGE_SHIFT)
	{
		const uint32_t page = ((base + off) & EXT_MASK) >> NECV_PAGE_SHIFT;
		read_page[page] = nullptr;
		write_page[page] = nullptr;
	}
}

void Necv::unmap(uint32_t base, uint32_t size)
{
	for (uint32_t off = 0; off < size; off += 1u << NECV_PAGE_SHIFT)
	{
		const uint32_t page = ((base + off) & EXT_MASK) >> NECV_PAGE_SHIFT;
		fetch_page[page] = nullptr;
		read_page[page] = nullptr;
		write_page[page] = nullptr;
	}
}

void Necv::set_waits(uint32_t base, uint32_t size, unsigned states)
{
	for (uint32_t off = 0; off < size; off += 1u << NECV_PAGE_SHIFT)
		waits[((base + off) & EXT_MASK) >> NECV_PAGE_SHIFT] = states;
}

static inline void idle_touch(Necv *c, const uint8_t *p, bool writable)
{
	if (c->idle && c->idle->on())
		c->idle->access(p, 1, writable);
}

uint8_t Necv::read(uint32_t a)
{
	a &= EXT_MASK;
	const uint8_t *cell = read_page[a >> NECV_PAGE_SHIFT];
	idle_touch(this, cell ? cell + (a & ((1u << NECV_PAGE_SHIFT) - 1)) : nullptr, write_page[a >> NECV_PAGE_SHIFT] != nullptr);
	if (cell)
		return cell[a & ((1u << NECV_PAGE_SHIFT) - 1)];
	return bus.read8(bus.user, a);
}

void Necv::write(uint32_t a, uint8_t d)
{
	a &= EXT_MASK;
	uint8_t *cell = write_page[a >> NECV_PAGE_SHIFT];
	idle_touch(this, cell ? cell + (a & ((1u << NECV_PAGE_SHIFT) - 1)) : nullptr, true);
	if (cell)
		cell[a & ((1u << NECV_PAGE_SHIFT) - 1)] = d;
	else
		bus.write8(bus.user, a, d);
}

static inline uint32_t basic(uint16_t seg, uint16_t off) { return (((uint32_t)seg << 4) + off) & BASIC_MASK; }

/* an external read's cost beyond the on-chip RAM column of the timing table */
static inline void charge_read(Necv *c, uint32_t a, unsigned bytes)
{
	const unsigned t = c->waits[(a & EXT_MASK) >> NECV_PAGE_SHIFT];
	const unsigned cycles = c->bus8 ? bytes : (bytes + 1) / 2;
	c->clk += cycles * (c->bus_states + t);
}

template <class C> constexpr bool IS_V30 = std::is_same_v<C, V30>;
template <class C> constexpr bool IS_V25 = std::is_same_v<C, Necv25>;
/* the V55PI's DS2, DS3 and IRAM: */
template <class C> constexpr bool HAS_XSEG = std::is_same_v<C, Necv>;
/* the register bank field of a register or the PSW */
template <class C> constexpr unsigned BANK_MASK = IS_V25<C> ? 7u : 15u;

/* the V30's external bus cycles, four clocks and the block's wait states: a word at an odd address takes two */
constexpr uint32_t V30_CYCLE = 4;

/* what a jump taken costs beyond the timing table, for the instruction queue it empties: fixed, no queue being kept */
constexpr uint32_t V30_JUMP_REFILL = 3;

static inline void bus_cycle(V30 *c, uint32_t a)
{
	const unsigned t = c->waits[(a & BASIC_MASK) >> NECV_PAGE_SHIFT];
	c->clk += t;
	c->data_clocks += V30_CYCLE + t;
}

static inline uint8_t data_rb(V30 *c, uint32_t a)
{
	bus_cycle(c, a);
	return c->read(a);
}

static inline void data_wb(V30 *c, uint32_t a, uint8_t v)
{
	bus_cycle(c, a);
	c->write(a, v);
}

static inline uint16_t data_rw(V30 *c, uint32_t a)
{
	if (!(a & 1))
	{
		bus_cycle(c, a);
		return c->read16(a);
	}
	c->clk += V30_CYCLE;
	const uint8_t lo = data_rb(c, a);
	return lo | (data_rb(c, (a + 1) & BASIC_MASK) << 8);
}

static inline void data_ww(V30 *c, uint32_t a, uint16_t v)
{
	if (!(a & 1))
	{
		bus_cycle(c, a);
		c->write16(a, v);
		return;
	}
	c->clk += V30_CYCLE;
	data_wb(c, a, v);
	data_wb(c, (a + 1) & BASIC_MASK, v >> 8);
}

static inline uint8_t data_rb(Necv *c, uint32_t a)
{
	charge_read(c, a, 1);
	return c->read(a);
}

static inline void data_wb(Necv *c, uint32_t a, uint8_t v) { c->write(a, v); }

static inline void charge_write(Necv *, uint32_t, unsigned) {}

/* the V25's external accesses: their wait states, none in the internal data area */
static inline unsigned v25_waits(const Necv25 *c, uint32_t a)
{
	a &= BASIC_MASK;
	const uint32_t page = a & ~0xffu;
	if (a == BASIC_MASK || page == c->sfr_base || (c->ram_enabled && page == c->sfr_base - 0x100))
		return 0;
	return c->waits[a >> NECV_PAGE_SHIFT];
}

static inline void charge_read(Necv25 *c, uint32_t a, unsigned bytes)
{
	for (unsigned n = 0; n < bytes; n++)
		c->waited += v25_waits(c, a + n);
}

static inline void charge_write(Necv25 *c, uint32_t a, unsigned bytes)
{
	for (unsigned n = 0; n < bytes; n++)
		c->write_waits += v25_waits(c, a + n);
}

static inline uint8_t data_rb(Necv25 *c, uint32_t a)
{
	charge_read(c, a, 1);
	return c->read(a);
}

static inline void data_wb(Necv25 *c, uint32_t a, uint8_t v)
{
	charge_write(c, a, 1);
	c->write(a, v);
}

/* ---------------------------------------------------------------- the instruction stream */

template <class C> static inline uint8_t fetch8(C *c)
{
	const uint32_t a = basic(rr(c, NECV_PS), c->pc);
	const uint8_t *page = c->fetch_page[a >> NECV_PAGE_SHIFT];
	if (c->idle && c->idle->on())
		c->idle->access(page ? page + (a & ((1u << NECV_PAGE_SHIFT) - 1)) : nullptr, 1,
			c->write_page[a >> NECV_PAGE_SHIFT] != nullptr);
	const uint8_t b = page ? page[a & ((1u << NECV_PAGE_SHIFT) - 1)]
		: c->bus.fetch8 ? c->bus.fetch8(c->bus.user, a) : c->bus.read8(c->bus.user, a);
	c->pc++;
	c->fetched++;
	return b;
}

template <class C> static inline uint16_t fetch16(C *c)
{
	const uint8_t lo = fetch8(c);
	return lo | (fetch8(c) << 8);
}

/* ---------------------------------------------------------------- operands */

namespace
{
typedef struct ea
{
	bool reg;
	uint8_t r;
	uint8_t kind;
	uint16_t seg;
	uint16_t off;
} ea_t;
}

enum { EA_BASIC, EA_EXT, EA_IRAM };

/* a cell of the V25's timing table without its EA and its wait states: the internal RAM enabled, disabled, and
 * whether its writes are posted while disabled */
namespace
{
struct V25Cell
{
	uint16_t ram, noram;
	bool posted;
};
}

static constexpr V25Cell v25(unsigned both) { return { (uint16_t)both, (uint16_t)both, false }; }
static constexpr V25Cell v25(unsigned ram, unsigned noram) { return { (uint16_t)ram, (uint16_t)noram, false }; }
static constexpr V25Cell v25p(unsigned ram, unsigned noram) { return { (uint16_t)ram, (uint16_t)noram, true }; }

/* an instruction's clocks on each part */
static inline void spend(Necv *c, unsigned v55, int, V25Cell) { c->clk += v55; }
static inline void spend(V30 *c, unsigned, int v30, V25Cell) { c->clk += (uint32_t)v30; }
static inline void spend(Necv25 *c, unsigned, int, V25Cell k)
{
	c->clk += c->ram_enabled ? k.ram : k.noram;
	c->posted = c->posted || k.posted;
}

static const uint8_t EA_CLOCKS[8] = { 3, 3, 3, 3, 2, 2, 2, 2 };

static uint16_t seg_value(Necv *c, int def)
{
	if (c->xseg)
		return rr(c, c->xlast);
	return rr(c, sregoff(c->seg >= 0 ? c->seg : def));
}

template <class C> static ea_t decode(C *c, uint8_t modrm)
{
	ea_t e = { 0 };
	const unsigned mod = modrm >> 6, rm = modrm & 7;
	if (mod == 3)
	{
		e.reg = true;
		e.r = rm;
		return e;
	}
	uint16_t off;
	int def = SEG_DS0;
	switch (rm)
	{
	case 0: off = rr(c, NECV_BW) + rr(c, NECV_IX); break;
	case 1: off = rr(c, NECV_BW) + rr(c, NECV_IY); break;
	case 2: off = rr(c, NECV_BP) + rr(c, NECV_IX); def = SEG_SS; break;
	case 3: off = rr(c, NECV_BP) + rr(c, NECV_IY); def = SEG_SS; break;
	case 4: off = rr(c, NECV_IX); break;
	case 5: off = rr(c, NECV_IY); break;
	case 6:
		if (mod == 0)
			off = 0;
		else
		{
			off = rr(c, NECV_BP);
			def = SEG_SS;
		}
		break;
	default: off = rr(c, NECV_BW); break;
	}
	if (mod == 0 && rm == 6)
		off = fetch16(c);
	else if (mod == 1)
		off = off + (int8_t)fetch8(c);
	else if (mod == 2)
		off = off + fetch16(c);
	spend(c, EA_CLOCKS[rm], 0, v25(mod == 2 ? 4 : 3));
	e.off = off;
	if (c->iram)
		e.kind = EA_IRAM;
	else if (c->xseg)
	{
		e.kind = EA_EXT;
		e.seg = seg_value(c, def);
	}
	else
	{
		e.kind = EA_BASIC;
		e.seg = seg_value(c, def);
	}
	return e;
}

static inline uint32_t ea_phys(const ea_t *e, unsigned add)
{
	if (e->kind == EA_EXT)
		return (((uint32_t)e->seg << 8) + e->off + add) & EXT_MASK;
	return (((uint32_t)e->seg << 4) + e->off + add) & BASIC_MASK;
}

template <class C> static uint8_t mem_rb(C *c, const ea_t *e, unsigned add)
{
	if (e->kind == EA_IRAM)
	{
		idle_touch(c, &c->rf[(e->off + add) & (NECV_RF_SIZE - 1)], true);
		return c->rf[(e->off + add) & (NECV_RF_SIZE - 1)];
	}
	return data_rb(c, ea_phys(e, add));
}

template <class C> static void mem_wb(C *c, const ea_t *e, unsigned add, uint8_t v)
{
	if (e->kind == EA_IRAM)
	{
		idle_touch(c, &c->rf[(e->off + add) & (NECV_RF_SIZE - 1)], true);
		c->rf[(e->off + add) & (NECV_RF_SIZE - 1)] = v;
		return;
	}
	data_wb(c, ea_phys(e, add), v);
}

template <class C> static uint16_t mem_rw(C *c, const ea_t *e, unsigned add)
{
	if constexpr (IS_V30<C>)
		return data_rw(c, ea_phys(e, add));
	const uint8_t lo = mem_rb(c, e, add);
	return lo | (mem_rb(c, e, add + 1) << 8);
}

template <class C> static void mem_ww(C *c, const ea_t *e, unsigned add, uint16_t v)
{
	if constexpr (IS_V30<C>)
	{
		data_ww(c, ea_phys(e, add), v);
		return;
	}
	mem_wb(c, e, add, v);
	mem_wb(c, e, add + 1, v >> 8);
}

template <class C> static inline uint8_t rm_rb(C *c, const ea_t *e) { return e->reg ? rg8(c, e->r) : mem_rb(c, e, 0); }
template <class C> static inline uint16_t rm_rw(C *c, const ea_t *e) { return e->reg ? rg16(c, e->r) : mem_rw(c, e, 0); }

template <class C> static inline void rm_wb(C *c, const ea_t *e, uint8_t v)
{
	if (e->reg)
		rs8(c, e->r, v);
	else
		mem_wb(c, e, 0, v);
}

template <class C> static inline void rm_ww(C *c, const ea_t *e, uint16_t v)
{
	if (e->reg)
		rs16(c, e->r, v);
	else
		mem_ww(c, e, 0, v);
}

/* data at a segment and offset, for the block primitives and the stack */
template <class C> static uint8_t seg_rb(C *c, uint16_t seg, uint16_t off, bool ext)
{
	return data_rb(c, ext ? ((((uint32_t)seg << 8) + off) & EXT_MASK) : basic(seg, off));
}

template <class C> static void seg_wb(C *c, uint16_t seg, uint16_t off, bool ext, uint8_t v)
{
	data_wb(c, ext ? ((((uint32_t)seg << 8) + off) & EXT_MASK) : basic(seg, off), v);
}

template <class C> static uint16_t seg_rw(C *c, uint16_t seg, uint16_t off, bool ext)
{
	const uint32_t a = ext ? ((((uint32_t)seg << 8) + off) & EXT_MASK) : basic(seg, off);
	if constexpr (IS_V30<C>)
		return data_rw(c, a);
	charge_read(c, a, 2);
	return c->read(a) | (c->read((a + 1) & (ext ? EXT_MASK : BASIC_MASK)) << 8);
}

template <class C> static void seg_ww(C *c, uint16_t seg, uint16_t off, bool ext, uint16_t v)
{
	const uint32_t a = ext ? ((((uint32_t)seg << 8) + off) & EXT_MASK) : basic(seg, off);
	if constexpr (IS_V30<C>)
	{
		data_ww(c, a, v);
		return;
	}
	charge_write(c, a, 2);
	c->write(a, v);
	c->write((a + 1) & (ext ? EXT_MASK : BASIC_MASK), v >> 8);
}

template <class C> static void push(C *c, uint16_t v)
{
	const uint16_t sp = rr(c, NECV_SP) - 2;
	wr(c, NECV_SP, sp);
	seg_ww(c, rr(c, NECV_SS), sp, false, v);
}

template <class C> static uint16_t pop(C *c)
{
	const uint16_t sp = rr(c, NECV_SP);
	const uint16_t v = seg_rw(c, rr(c, NECV_SS), sp, false);
	wr(c, NECV_SP, sp + 2);
	return v;
}

/* the I/O space */
template <class C> static inline uint16_t port_in(C *c, uint16_t port, bool word)
{
	if constexpr (IS_V30<C>)
	{
		if (word && !(port & 1) && c->wide.in16)
			return c->wide.in16(c->bus.user, port);
		if (word && (port & 1))
			c->clk += V30_CYCLE;
	}
	if constexpr (IS_V25<C>)
		c->waited += c->io_waits * (word ? 2u : 1u);
	const uint8_t lo = c->bus.in8(c->bus.user, port);
	return word ? lo | (c->bus.in8(c->bus.user, (uint16_t)(port + 1)) << 8) : lo;
}

template <class C> static inline void port_out(C *c, uint16_t port, uint16_t v, bool word)
{
	if constexpr (IS_V30<C>)
	{
		if (word && !(port & 1) && c->wide.out16)
		{
			c->wide.out16(c->bus.user, port, v);
			return;
		}
		if (word && (port & 1))
			c->clk += V30_CYCLE;
	}
	if constexpr (IS_V25<C>)
		c->waited += c->io_waits * (word ? 2u : 1u);
	c->bus.out8(c->bus.user, port, v);
	if (word)
		c->bus.out8(c->bus.user, (uint16_t)(port + 1), v >> 8);
}

/* ---------------------------------------------------------------- flags and arithmetic */

static inline void szp8(Necv *c, uint8_t r) { c->s = r >> 7; c->z = r == 0; c->p = PARITY[r]; }
static inline void szp16(Necv *c, uint16_t r) { c->s = r >> 15; c->z = r == 0; c->p = PARITY[r & 0xff]; }

static uint8_t add8(Necv *c, uint8_t a, uint8_t b, unsigned cin)
{
	const unsigned r = (unsigned)a + b + cin;
	c->cy = (r >> 8) & 1;
	c->ac = ((a ^ b ^ r) >> 4) & 1;
	c->v = (((a ^ r) & (b ^ r)) >> 7) & 1;
	szp8(c, r);
	return r;
}

static uint16_t add16(Necv *c, uint16_t a, uint16_t b, unsigned cin)
{
	const uint32_t r = (uint32_t)a + b + cin;
	c->cy = (r >> 16) & 1;
	c->ac = ((a ^ b ^ r) >> 4) & 1;
	c->v = (((a ^ r) & (b ^ r)) >> 15) & 1;
	szp16(c, r);
	return r;
}

static uint8_t sub8(Necv *c, uint8_t a, uint8_t b, unsigned cin)
{
	const unsigned r = (unsigned)a - b - cin;
	c->cy = (r >> 8) & 1;
	c->ac = ((a ^ b ^ r) >> 4) & 1;
	c->v = (((a ^ b) & (a ^ r)) >> 7) & 1;
	szp8(c, r);
	return r;
}

static uint16_t sub16(Necv *c, uint16_t a, uint16_t b, unsigned cin)
{
	const uint32_t r = (uint32_t)a - b - cin;
	c->cy = (r >> 16) & 1;
	c->ac = ((a ^ b ^ r) >> 4) & 1;
	c->v = (((a ^ b) & (a ^ r)) >> 15) & 1;
	szp16(c, r);
	return r;
}

static inline void logic8(Necv *c, uint8_t r) { c->cy = 0; c->v = 0; c->ac = 0; szp8(c, r); }
static inline void logic16(Necv *c, uint16_t r) { c->cy = 0; c->v = 0; c->ac = 0; szp16(c, r); }

/* the ALU group: 0 ADD, 1 OR, 2 ADDC, 3 SUBC, 4 AND, 5 SUB, 6 XOR, 7 CMP; the result, or a's value for CMP */
static uint8_t alu8(Necv *c, unsigned op, uint8_t a, uint8_t b)
{
	switch (op & 7)
	{
	case 0: return add8(c, a, b, 0);
	case 1: a |= b; logic8(c, a); return a;
	case 2: return add8(c, a, b, c->cy);
	case 3: return sub8(c, a, b, c->cy);
	case 4: a &= b; logic8(c, a); return a;
	case 5: return sub8(c, a, b, 0);
	case 6: a ^= b; logic8(c, a); return a;
	default: sub8(c, a, b, 0); return a;
	}
}

static uint16_t alu16(Necv *c, unsigned op, uint16_t a, uint16_t b)
{
	switch (op & 7)
	{
	case 0: return add16(c, a, b, 0);
	case 1: a |= b; logic16(c, a); return a;
	case 2: return add16(c, a, b, c->cy);
	case 3: return sub16(c, a, b, c->cy);
	case 4: a &= b; logic16(c, a); return a;
	case 5: return sub16(c, a, b, 0);
	case 6: a ^= b; logic16(c, a); return a;
	default: sub16(c, a, b, 0); return a;
	}
}

/* shifts and rotates: 0 ROL, 1 ROR, 2 ROLC, 3 RORC, 4 SHL, 5 SHR, 7 SHRA; n is the count, unmasked */
static uint16_t shift(Necv *c, unsigned op, uint16_t x, unsigned n, bool word)
{
	const unsigned bits = word ? 16 : 8;
	const uint16_t msb = 1u << (bits - 1);
	const uint16_t mask = word ? 0xffff : 0xff;
	if (n == 0)
		return x;
	x &= mask;
	switch (op & 7)
	{
	case 0:
		for (unsigned i = 0; i < n % bits + (n % bits == 0 ? bits : 0); i++)
			x = ((x << 1) | (x >> (bits - 1))) & mask;
		c->cy = x & 1;
		c->v = (((x & msb) != 0) != c->cy);
		return x;
	case 1:
		for (unsigned i = 0; i < n % bits + (n % bits == 0 ? bits : 0); i++)
			x = ((x >> 1) | (x << (bits - 1))) & mask;
		c->cy = (x & msb) != 0;
		c->v = ((x ^ (x << 1)) & msb) != 0;
		return x;
	case 2:
		for (unsigned i = 0; i < n; i++)
		{
			const unsigned out = (x & msb) != 0;
			x = ((x << 1) | c->cy) & mask;
			c->cy = out;
		}
		c->v = (((x & msb) != 0) != c->cy);
		return x;
	case 3:
		for (unsigned i = 0; i < n; i++)
		{
			const unsigned out = x & 1;
			x = (x >> 1) | (c->cy ? msb : 0);
			c->cy = out;
		}
		c->v = ((x ^ (x << 1)) & msb) != 0;
		return x;
	case 4: case 6:
		for (unsigned i = 0; i < n && i <= bits; i++)
		{
			c->cy = (x & msb) != 0;
			x = (x << 1) & mask;
		}
		c->v = (((x & msb) != 0) != c->cy);
		break;
	case 5:
		c->v = (x & msb) != 0;
		for (unsigned i = 0; i < n && i <= bits; i++)
		{
			c->cy = x & 1;
			x >>= 1;
		}
		if (n > 1)
			c->v = 0;
		break;
	default:
		for (unsigned i = 0; i < n && i <= bits; i++)
		{
			c->cy = x & 1;
			x = (x >> 1) | (x & msb);
		}
		c->v = 0;
		break;
	}
	c->ac = 0;
	if (word)
		szp16(c, x);
	else
		szp8(c, x);
	return x;
}

/* ---------------------------------------------------------------- interrupts */

template <class C> static int vector_entry(C *c, unsigned n, uint16_t ret_pc)
{
	push(c, c->psw());
	push(c, rr(c, NECV_PS));
	push(c, ret_pc);
	c->ie = 0;
	c->brk = 0;
	const uint32_t at = (n & 0xff) * 4u;
	const uint16_t off = c->read(at) | (c->read(at + 1) << 8);
	const uint16_t segment = c->read(at + 2) | (c->read(at + 3) << 8);
	charge_read(c, at, 4);
	wr(c, NECV_PS, segment);
	c->pc = off;
	c->halted = false;
	const unsigned t = c->waits[0];
	return c->bus8 ? (int)(43 + 6 * t + 4 * t + 6 + 2 * t) : (int)(32 + 3 * t + 2 * t + 3 + t);
}

template <class C> static int bank_switch(C *c, unsigned which, uint16_t ret_pc)
{
	const uint16_t saved = c->psw();
	c->bank = which & BANK_MASK<C>;
	c->ie = 0;
	c->brk = 0;
	wr(c, NECV_PSW_SAVE, saved);
	wr(c, NECV_PC_SAVE, ret_pc);
	c->pc = rr(c, NECV_VPC);
	c->halted = false;
	return 14 + (c->bus8 ? 6 : 3);
}

int Necv::vector(unsigned n, uint16_t ret_pc) { return vector_entry(this, n, ret_pc); }
int Necv::bank_entry(unsigned which, uint16_t ret_pc) { return bank_switch(this, which, ret_pc); }

/* the V25's entry through a vector: the table's clocks and the wait states of the entry's own accesses */
static int v25_vector(Necv25 *c, unsigned n, uint16_t ret_pc, unsigned clocks)
{
	const uint32_t waited = c->waited, write_waits = c->write_waits;
	c->waited = c->write_waits = 0;
	vector_entry(c, n, ret_pc);
	clocks += c->waited + c->write_waits;
	c->waited = waited;
	c->write_waits = write_waits;
	c->repeating = false;
	return (int)clocks;
}

constexpr V25Cell V25_BRK = v25(55, 43);

template <class C> static void trap(C *c, unsigned n, uint16_t ret_pc, V25Cell entry = V25_BRK)
{
	if constexpr (IS_V25<C>)
		c->clk += v25_vector(c, n, ret_pc, c->ram_enabled ? entry.ram : entry.noram);
	else
		c->clk += c->vector(n, ret_pc);
	if constexpr (!IS_V30<C>)
		c->no_irq = true;
}

static void unknown(Necv *c, uint8_t a, uint8_t b)
{
	c->unknown++;
	c->unknown_op[0] = a;
	c->unknown_op[1] = b;
	c->unknown_at = basic(rr(c, NECV_PS), c->op_pc);
}

/* ---------------------------------------------------------------- the block primitives */

static inline int step_dir(const Necv *c, int w) { return c->dir ? -w : w; }

static uint16_t src_seg(Necv *c, bool *ext)
{
	*ext = (c->xseg & 1) != 0;
	if (*ext)
		return rr(c, NECV_DS2);
	return rr(c, sregoff(c->seg >= 0 ? c->seg : (int)SEG_DS0));
}

static uint16_t dst_seg(Necv *c, bool *ext)
{
	*ext = (c->xseg & 2) != 0;
	if (*ext)
		return rr(c, NECV_DS3);
	return rr(c, NECV_DS1);
}

/* the V25's block primitives: an iteration of a repeated one, or one alone */
static V25Cell v25_block(uint8_t op, bool repeated)
{
	const bool word = op & 1;
	switch (op & 0xfe)
	{
	case 0xa4: return repeated ? v25p(word ? 20 : 16, 12) : word ? v25p(24, 20) : v25p(20, 16);
	case 0xa6: return repeated ? v25(word ? 25 : 21) : word ? v25(27, 21) : v25(23, 19);
	case 0xaa: return repeated ? v25(word ? 10 : 8, 6) : v25p(word ? 14 : 12, 10);
	case 0xac: return v25(repeated ? (word ? 12 : 10) : (word ? 14 : 12));
	case 0xae: return v25(repeated ? (word ? 17 : 15) : (word ? 19 : 17));
	default: return repeated ? v25(word ? 15 : 13, 11) : v25(word ? 21 : 19, 17);
	}
}

template <class C> static void block_op(C *c, uint8_t op)
{
	const bool word = op & 1;
	const int w = word ? 2 : 1;
	bool sx, dx;
	switch (op & 0xfe)
	{
	case 0xa4:
	{
		const uint16_t ss = src_seg(c, &sx), ds = dst_seg(c, &dx);
		if (word)
			seg_ww(c, ds, rr(c, NECV_IY), dx, seg_rw(c, ss, rr(c, NECV_IX), sx));
		else
			seg_wb(c, ds, rr(c, NECV_IY), dx, seg_rb(c, ss, rr(c, NECV_IX), sx));
		wr(c, NECV_IX, rr(c, NECV_IX) + step_dir(c, w));
		wr(c, NECV_IY, rr(c, NECV_IY) + step_dir(c, w));
		spend(c, 11, 8, v25_block(op, c->rep != 0));
		break;
	}
	case 0xa6:
	{
		const uint16_t ss = src_seg(c, &sx), ds = dst_seg(c, &dx);
		if (word)
			sub16(c, seg_rw(c, ss, rr(c, NECV_IX), sx), seg_rw(c, ds, rr(c, NECV_IY), dx), 0);
		else
			sub8(c, seg_rb(c, ss, rr(c, NECV_IX), sx), seg_rb(c, ds, rr(c, NECV_IY), dx), 0);
		wr(c, NECV_IX, rr(c, NECV_IX) + step_dir(c, w));
		wr(c, NECV_IY, rr(c, NECV_IY) + step_dir(c, w));
		spend(c, 13, 14, v25_block(op, c->rep != 0));
		break;
	}
	case 0xaa:
	{
		const uint16_t ds = dst_seg(c, &dx);
		if (word)
			seg_ww(c, ds, rr(c, NECV_IY), dx, rr(c, NECV_AW));
		else
			seg_wb(c, ds, rr(c, NECV_IY), dx, rg8(c, 0));
		wr(c, NECV_IY, rr(c, NECV_IY) + step_dir(c, w));
		spend(c, 5, 4, v25_block(op, c->rep != 0));
		break;
	}
	case 0xac:
	{
		const uint16_t ss = src_seg(c, &sx);
		if (word)
			wr(c, NECV_AW, seg_rw(c, ss, rr(c, NECV_IX), sx));
		else
			rs8(c, 0, seg_rb(c, ss, rr(c, NECV_IX), sx));
		wr(c, NECV_IX, rr(c, NECV_IX) + step_dir(c, w));
		spend(c, 3, 9, v25_block(op, c->rep != 0));
		break;
	}
	case 0xae:
	{
		const uint16_t ds = dst_seg(c, &dx);
		if (word)
			sub16(c, rr(c, NECV_AW), seg_rw(c, ds, rr(c, NECV_IY), dx), 0);
		else
			sub8(c, rg8(c, 0), seg_rb(c, ds, rr(c, NECV_IY), dx), 0);
		wr(c, NECV_IY, rr(c, NECV_IY) + step_dir(c, w));
		spend(c, 7, 10, v25_block(op, c->rep != 0));
		break;
	}
	case 0x6c:
	{
		const uint16_t ds = dst_seg(c, &dx), port = rr(c, NECV_DW);
		if (word)
			seg_ww(c, ds, rr(c, NECV_IY), dx, port_in(c, port, true));
		else
			seg_wb(c, ds, rr(c, NECV_IY), dx, (uint8_t)port_in(c, port, false));
		wr(c, NECV_IY, rr(c, NECV_IY) + step_dir(c, w));
		spend(c, 10 + 3 * (unsigned)w, 8, v25_block(op, c->rep != 0));
		break;
	}
	default:
	{
		const uint16_t ss = src_seg(c, &sx), port = rr(c, NECV_DW);
		if (word)
			port_out(c, port, seg_rw(c, ss, rr(c, NECV_IX), sx), true);
		else
			port_out(c, port, seg_rb(c, ss, rr(c, NECV_IX), sx), false);
		wr(c, NECV_IX, rr(c, NECV_IX) + step_dir(c, w));
		spend(c, 7, 8, v25_block(op, c->rep != 0));
		break;
	}
	}
}

/* the V30's clocks of a block instruction beside its iterations', without a repeat prefix and with one */
static int block_once(uint8_t op)
{
	switch (op & 0xfe)
	{
	case 0xa4: case 0xaa: return 1;
	case 0xa6: return -1;
	case 0xae: return -3;
	case 0xac: return -2;
	default: return 2;
	}
}

static int block_setup(uint8_t op)
{
	switch (op & 0xfe)
	{
	case 0xa6: case 0xae: case 0xac: return 7;
	case 0xaa: return 5;
	default: return 9;
	}
}

template <class C> static void block(C *c, uint8_t op)
{
	bool again = false;
	if constexpr (IS_V30<C> || IS_V25<C>)
	{
		again = c->repeating;
		c->repeating = false;
	}
	if (!c->rep)
	{
		spend(c, 6, block_once(op), v25(0));
		block_op(c, op);
		return;
	}
	uint16_t cw = rr(c, NECV_CW);
	spend(c, 9, again ? 0 : block_setup(op), v25(again ? 0 : (op & 0xfc) == 0x6c ? 18 : 16));
	if (cw == 0)
		return;
	block_op(c, op);
	wr(c, NECV_CW, --cw);
	const bool compare = (op & 0xfe) == 0xa6 || (op & 0xfe) == 0xae;
	bool more = cw != 0;
	switch (c->rep)
	{
	case REP_E: if (compare && !c->z) more = false; break;
	case REP_NE: if (compare && c->z) more = false; break;
	case REP_C: if (!c->cy) more = false; break;
	case REP_NC: if (c->cy) more = false; break;
	default: break;
	}
	if (more)
	{
		c->pc = c->op_pc;
		if constexpr (IS_V30<C> || IS_V25<C>)
			c->repeating = true;
	}
}

template <class C> static bool io_allowed(C *c)
{
	if constexpr (IS_V30<C>)
		return true;
	if (c->ibrk)
		return true;
	if constexpr (IS_V25<C>)
		c->clk += v25_vector(c, 19, c->op_pc, c->ram_enabled ? V25_BRK.ram : V25_BRK.noram);
	else
		c->clk += c->vector(NECV_VEC_IO, c->op_pc);
	c->ibrk = 1;
	c->no_irq = true;
	return false;
}

/* ---------------------------------------------------------------- multiply and divide */

template <class C> static void div8(C *c, uint8_t d, bool sign)
{
	const uint16_t aw = rr(c, NECV_AW);
	if (d == 0)
	{
		trap(c, NECV_VEC_DIVIDE, c->pc);
		return;
	}
	if (sign)
	{
		const int32_t n = (int16_t)aw, dd = (int8_t)d;
		const int32_t q = n / dd, r = n % dd;
		if (q > 0x7f || q <= -0x80)
		{
			trap(c, NECV_VEC_DIVIDE, c->pc);
			return;
		}
		wr(c, NECV_AW, ((uint8_t)r << 8) | (uint8_t)q);
	}
	else
	{
		const uint32_t q = aw / d, r = aw % d;
		if (q > 0xff)
		{
			trap(c, NECV_VEC_DIVIDE, c->pc);
			return;
		}
		wr(c, NECV_AW, (r << 8) | q);
	}
}

template <class C> static void div16(C *c, uint16_t d, bool sign)
{
	const uint32_t n = ((uint32_t)rr(c, NECV_DW) << 16) | rr(c, NECV_AW);
	if (d == 0)
	{
		trap(c, NECV_VEC_DIVIDE, c->pc);
		return;
	}
	if (sign)
	{
		const int64_t nn = (int32_t)n, dd = (int16_t)d;
		const int64_t q = nn / dd, r = nn % dd;
		if (q > 0x7fff || q <= -0x8000)
		{
			trap(c, NECV_VEC_DIVIDE, c->pc);
			return;
		}
		wr(c, NECV_AW, q);
		wr(c, NECV_DW, r);
	}
	else
	{
		const uint32_t q = n / d, r = n % d;
		if (q > 0xffff)
		{
			trap(c, NECV_VEC_DIVIDE, c->pc);
			return;
		}
		wr(c, NECV_AW, q);
		wr(c, NECV_DW, r);
	}
}

/* ---------------------------------------------------------------- BCD strings and bit fields */

template <class C> static void bcd_string(C *c, uint8_t op)
{
	const unsigned n = ((unsigned)rg8(c, 1) + 1) / 2;
	bool sx, dx;
	const uint16_t ss = src_seg(c, &sx), ds = dst_seg(c, &dx);
	const uint16_t ix = rr(c, NECV_IX), iy = rr(c, NECV_IY);
	unsigned carry = 0, nonzero = 0;
	for (unsigned i = 0; i < n; i++)
	{
		const uint8_t s = seg_rb(c, ss, ix + i, sx);
		const uint8_t d = seg_rb(c, ds, iy + i, dx);
		int lo, hi;
		if (op == 0x20)
		{
			lo = (d & 15) + (s & 15) + (int)carry;
			unsigned cl = 0;
			if (lo > 9) { lo -= 10; cl = 1; }
			hi = (d >> 4) + (s >> 4) + (int)cl;
			carry = 0;
			if (hi > 9) { hi -= 10; carry = 1; }
		}
		else
		{
			lo = (d & 15) - (s & 15) - (int)carry;
			unsigned bl = 0;
			if (lo < 0) { lo += 10; bl = 1; }
			hi = (d >> 4) - (s >> 4) - (int)bl;
			carry = 0;
			if (hi < 0) { hi += 10; carry = 1; }
		}
		const uint8_t r = (hi << 4) | lo;
		nonzero |= r;
		if (op != 0x26)
			seg_wb(c, ds, iy + i, dx, r);
		spend(c, 15, 19, op == 0x26 ? v25(23) : v25(27, 25));
	}
	c->cy = carry;
	c->z = nonzero == 0;
	spend(c, 6, 7, v25(22));
}

template <class C> static unsigned bitfield_len(C *c, uint8_t modrm, bool immediate)
{
	if (immediate)
		return (fetch8(c) & 15u) + 1;
	return (rg8(c, (modrm >> 3) & 7) & 15u) + 1;
}

template <class C> static void ins(C *c, uint8_t modrm, bool immediate)
{
	const unsigned r = modrm & 7;
	const unsigned len = bitfield_len(c, modrm, immediate);
	const unsigned off = rg8(c, r) & 15u;
	bool dx;
	const uint16_t ds = dst_seg(c, &dx);
	const uint16_t iy = rr(c, NECV_IY);
	uint32_t field = seg_rw(c, ds, iy, dx);
	const bool two = off + len > 16;
	if (two)
		field |= (uint32_t)seg_rw(c, ds, iy + 2, dx) << 16;
	const uint32_t mask = (len == 32 ? 0xffffffffu : ((1u << len) - 1)) << off;
	field = (field & ~mask) | (((uint32_t)rr(c, NECV_AW) << off) & mask);
	seg_ww(c, ds, iy, dx, field);
	if (two)
		seg_ww(c, ds, iy + 2, dx, field >> 16);
	unsigned next = off + len;
	if (next > 15)
	{
		next -= 16;
		wr(c, NECV_IY, iy + 2);
	}
	rs8(c, r, next);
	spend(c, 22 + 2 * len, 27 + 4 * len + (two ? 26 : 0), v25((immediate ? 64 : 63) + ((len - 1) * 92 + 7) / 15));
}

template <class C> static void ext(C *c, uint8_t modrm, bool immediate)
{
	const unsigned r = modrm & 7;
	const unsigned len = bitfield_len(c, modrm, immediate);
	const unsigned off = rg8(c, r) & 15u;
	bool sx;
	const uint16_t ss = src_seg(c, &sx);
	const uint16_t ix = rr(c, NECV_IX);
	uint32_t field = seg_rw(c, ss, ix, sx);
	if (off + len > 16)
		field |= (uint32_t)seg_rw(c, ss, ix + 2, sx) << 16;
	wr(c, NECV_AW, (field >> off) & ((1u << len) - 1));
	unsigned next = off + len;
	if (next > 15)
	{
		next -= 16;
		wr(c, NECV_IX, ix + 2);
	}
	rs8(c, r, next);
	spend(c, 19 + len, 25 + len + (off + len > 16 ? 14 : 0), v25((immediate ? 42 : 41) + ((len - 1) * 80 + 7) / 15));
}

/* ---------------------------------------------------------------- the 0F page */

static int bitop_clocks(uint8_t op, bool reg)
{
	static const uint8_t REG[4] = { 3, 5, 4, 4 }, MEM[4] = { 7, 11, 10, 10 };
	const unsigned i = (op >> 1) & 3;
	return (reg ? REG[i] : MEM[i]) + ((op & 8) ? 1 : 0);
}

/* TEST1, CLR1, SET1 and NOT1 by CL or an immediate count on the V25: the memory forms byte and word, then the register's */
static V25Cell v25_bitop(uint8_t op, bool reg)
{
	static const uint8_t MEM[4][4][2] = {
		{ { 11, 11 }, { 8, 8 }, { 13, 13 }, { 10, 10 } },
		{ { 14, 12 }, { 11, 9 }, { 18, 14 }, { 15, 10 } },
		{ { 13, 11 }, { 10, 8 }, { 17, 13 }, { 14, 10 } },
		{ { 13, 11 }, { 10, 8 }, { 17, 13 }, { 14, 10 } },
	};
	static const uint8_t REG[4] = { 7, 8, 7, 7 };
	const unsigned kind = (op >> 1) & 3, imm = (op >> 3) & 1;
	if (reg)
		return v25(REG[kind] - imm);
	const uint8_t *cell = MEM[kind][(op & 1) * 2 + imm];
	return kind ? v25p(cell[0], cell[1]) : v25(cell[0]);
}

template <class C> static void bitop(C *c, uint8_t op)
{
	const uint8_t modrm = fetch8(c);
	ea_t e = decode(c, modrm);
	const bool word = op & 1;
	unsigned n = (op & 8) ? fetch8(c) : rg8(c, 1);
	n &= word ? 15u : 7u;
	const uint16_t bit = 1u << n;
	uint16_t x = word ? rm_rw(c, &e) : rm_rb(c, &e);
	spend(c, (op & 8) ? 2 : 3, bitop_clocks(op, e.reg), v25_bitop(op, e.reg));
	switch ((op >> 1) & 3)
	{
	case 0:
		c->z = (x & bit) == 0;
		c->cy = 0;
		c->v = 0;
		return;
	case 1: x &= (uint16_t)~bit; break;
	case 2: x |= bit; break;
	default: x ^= bit; break;
	}
	spend(c, e.reg ? 0 : 2, 0, v25(0));
	if (word)
		rm_ww(c, &e, x);
	else
		rm_wb(c, &e, x);
}

template <class C> static void op0f(C *c)
{
	const uint8_t op = fetch8(c);
	if (op >= 0x10 && op <= 0x1f)
	{
		bitop(c, op);
		return;
	}
	if constexpr (IS_V30<C>)
	{
		static const uint8_t COMMON[] = { 0x20, 0x22, 0x26, 0x28, 0x2a, 0x31, 0x33, 0x39, 0x3b };
		bool known = false;
		for (uint8_t o : COMMON)
			known = known || o == op;
		if (!known)
		{
			if (op == 0xff)
				fetch8(c);
			c->clk += 2;
			unknown(c, 0x0f, op);
			return;
		}
	}
	if constexpr (IS_V25<C>)
	{
		static const uint8_t V55PI_OWN[] = { 0x36, 0x3c, 0x3d, 0x3e, 0x70, 0x71, 0x72, 0x76, 0x77, 0x7e, 0x7f, 0x96, 0x9d };
		for (uint8_t o : V55PI_OWN)
			if (o == op)
			{
				c->clk += 2;
				unknown(c, 0x0f, op);
				return;
			}
	}
	switch (op)
	{
	case 0x20: case 0x22: case 0x26:
		bcd_string(c, op);
		return;
	case 0x28: case 0x2a:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const uint8_t x = rm_rb(c, &e), al = rg8(c, 0);
		uint8_t r;
		if (op == 0x28)
		{
			r = (x << 4) | (al & 15);
			rs8(c, 0, (al & 0xf0) | (x >> 4));
		}
		else
		{
			r = ((al & 15) << 4) | (x >> 4);
			rs8(c, 0, (al & 0xf0) | (x & 15));
		}
		rm_wb(c, &e, r);
		spend(c, 5, (e.reg ? 13 : 25) + (op == 0x2a ? 4 : 0),
			op == 0x28 ? (e.reg ? v25(17) : v25(18, 16)) : e.reg ? v25(21) : v25(24, 22));
		return;
	}
	case 0x25:
	{
		const unsigned old = (rr(c, NECV_PSW_SAVE) >> 12) & BANK_MASK<C>;
		wr(c, NECV_SS, c->bank_reg(old, NECV_SS));
		wr(c, NECV_SP, c->bank_reg(old, NECV_SP));
		spend(c, 8, 0, v25(16));
		c->no_irq = true;
		return;
	}
	case 0x2d:
	{
		const uint8_t modrm = fetch8(c);
		const unsigned bank = rg16(c, modrm & 7) & BANK_MASK<C>;
		if constexpr (IS_V25<C>)
		{
			bank_switch(c, bank, c->pc);
			spend(c, 0, 0, v25(15));
		}
		else
			c->clk += c->bank_entry(bank, c->pc);
		c->no_irq = true;
		return;
	}
	case 0x31: case 0x39:
		ins(c, fetch8(c), op == 0x39);
		return;
	case 0x33: case 0x3b:
		ext(c, fetch8(c), op == 0x3b);
		return;
	case 0x36: case 0x3e:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (e.reg)
			break;
		rs16(c, (modrm >> 3) & 7, mem_rw(c, &e, 0));
		wr(c, op == 0x3e ? NECV_DS2 : NECV_DS3, mem_rw(c, &e, 2));
		c->clk += 5;
		c->no_irq = true;
		return;
	}
	case 0x3c: case 0x3d:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const bool word = op & 1;
		const unsigned bits = word ? 16 : 8;
		const uint16_t x = word ? rm_rw(c, &e) : rm_rb(c, &e);
		unsigned n = 0;
		while (n < bits - 1 && !((x >> n) & 1))
			n++;
		c->z = !((x >> n) & 1);
		rs8(c, 1, n);
		c->clk += 4 + 3 * n;
		return;
	}
	case 0x76: push(c, rr(c, NECV_DS3)); c->clk += 7; return;
	case 0x7e: push(c, rr(c, NECV_DS2)); c->clk += 7; return;
	case 0x77: wr(c, NECV_DS3, pop(c)); c->clk += 4; c->no_irq = true; return;
	case 0x7f: wr(c, NECV_DS2, pop(c)); c->clk += 4; c->no_irq = true; return;
	case 0x91:
	{
		const uint16_t pc = rr(c, NECV_PC_SAVE), psw = rr(c, NECV_PSW_SAVE);
		c->pc = pc;
		c->set_psw(psw, true);
		spend(c, 9, 0, v25(12));
		c->no_irq = true;
		return;
	}
	case 0x92:
		if (c->bus.fint)
			c->bus.fint(c->bus.user);
		spend(c, 3, 0, v25(2));
		c->no_irq = true;
		return;
	case 0x94:
	{
		const uint8_t modrm = fetch8(c);
		const unsigned bank = rg16(c, modrm & 7) & BANK_MASK<C>;
		wr(c, NECV_PSW_SAVE, c->psw());
		wr(c, NECV_PC_SAVE, c->pc);
		c->bank = bank;
		c->set_psw(rr(c, NECV_PSW_SAVE), false);
		c->pc = rr(c, NECV_PC_SAVE);
		spend(c, 13, 0, v25(20));
		c->no_irq = true;
		return;
	}
	case 0x95:
	{
		const uint8_t modrm = fetch8(c);
		const unsigned bank = rg16(c, modrm & 7) & BANK_MASK<C>;
		c->set_bank_reg(bank, NECV_SS, rr(c, NECV_SS));
		c->set_bank_reg(bank, NECV_SP, rr(c, NECV_SP));
		spend(c, 9, 0, v25(11));
		c->no_irq = true;
		return;
	}
	case 0x96:
	{
		const uint8_t a = fetch8(c), b = fetch8(c);
		if ((uint8_t)~a == b)
		{
			if (c->bus.rstwdt)
				c->bus.rstwdt(c->bus.user, a);
			c->clk += 9;
		}
		else
			trap(c, NECV_VEC_FPO, c->op_pc);
		c->no_irq = true;
		return;
	}
	case 0x9c: case 0x9d:
	{
		const uint8_t sfr = fetch8(c), bit = fetch8(c) & 7;
		const int8_t disp = fetch8(c);
		uint32_t a = (op == 0x9c ? 0xfff00u : 0xffe00u) + sfr;
		if constexpr (IS_V25<C>)
			a = c->sfr_base + sfr;
		const uint8_t v = c->read(a);
		if (v & (1u << bit))
		{
			c->write(a, v & ~(1u << bit));
			c->pc = c->pc + disp;
			spend(c, op == 0x9c ? 21 : 20, 0, v25(29));
		}
		else
			spend(c, op == 0x9c ? 14 : 13, 0, v25(21));
		return;
	}
	case 0x9e:
		c->stopped = true;
		c->halted = true;
		return;
	case 0x70: case 0x71: case 0x72:
		fetch16(c);
		break;
	default:
		break;
	}
	unknown(c, 0x0f, op);
}

/* the V25's shifts and rotates: by one (D0, D1), by CL (D2, D3) or by an immediate count (C0, C1) */
static V25Cell v25_shift(uint8_t op, bool reg, unsigned n)
{
	const bool word = op & 1;
	if ((op & 0xfe) == 0xd0)
		return reg ? v25(8) : word ? v25p(18, 14) : v25p(14, 12);
	const unsigned base = (op & 0xfe) == 0xd2 ? 11 : 9;
	if (reg)
		return v25(base + 2 * n);
	return word ? v25p(base + 10 + 2 * n, base + 6 + 2 * n) : v25p(base + 6 + 2 * n, base + 4 + 2 * n);
}

/* ---------------------------------------------------------------- execution */

static inline bool cond(const Necv *c, unsigned n)
{
	bool r;
	switch ((n >> 1) & 7)
	{
	case 0: r = c->v; break;
	case 1: r = c->cy; break;
	case 2: r = c->z; break;
	case 3: r = c->cy || c->z; break;
	case 4: r = c->s; break;
	case 5: r = c->p; break;
	case 6: r = c->s != c->v; break;
	default: r = (c->s != c->v) || c->z; break;
	}
	return (n & 1) ? !r : r;
}

template <class C> static void group3(C *c, uint8_t op)
{
	const uint8_t modrm = fetch8(c);
	ea_t e = decode(c, modrm);
	const bool word = op & 1;
	const unsigned sub = (modrm >> 3) & 7;
	switch (sub)
	{
	case 0: case 1:
		if (word)
			logic16(c, rm_rw(c, &e) & fetch16(c));
		else
			logic8(c, rm_rb(c, &e) & fetch8(c));
		spend(c, e.reg ? 2 : 4, e.reg ? 4 : 10, e.reg ? v25(word ? 8 : 7) : v25(11));
		return;
	case 2:
		if (word)
			rm_ww(c, &e, ~rm_rw(c, &e));
		else
			rm_wb(c, &e, ~rm_rb(c, &e));
		spend(c, e.reg ? 2 : 3, e.reg ? 2 : 13, e.reg ? v25(5) : word ? v25p(15, 11) : v25p(11, 9));
		return;
	case 3:
		if (word)
			rm_ww(c, &e, sub16(c, 0, rm_rw(c, &e), 0));
		else
			rm_wb(c, &e, sub8(c, 0, rm_rb(c, &e), 0));
		spend(c, e.reg ? 2 : 3, e.reg ? 2 : 13, e.reg ? v25(5) : word ? v25p(15, 11) : v25p(11, 9));
		return;
	case 4:
		if (word)
		{
			const uint32_t r = (uint32_t)rr(c, NECV_AW) * rm_rw(c, &e);
			wr(c, NECV_AW, r);
			wr(c, NECV_DW, r >> 16);
			c->cy = c->v = (r >> 16) != 0;
			spend(c, 15, (e.reg ? 29 : 34) + c->cy, v25(e.reg ? 32 : 34));
		}
		else
		{
			const uint16_t r = rg8(c, 0) * rm_rb(c, &e);
			wr(c, NECV_AW, r);
			c->cy = c->v = (r >> 8) != 0;
			spend(c, 11, (e.reg ? 21 : 26) + c->cy, v25(e.reg ? 24 : 26));
		}
		return;
	case 5:
		if (word)
		{
			const int16_t a = (int16_t)rr(c, NECV_AW), b = (int16_t)rm_rw(c, &e);
			const int32_t r = (int32_t)a * b;
			wr(c, NECV_AW, r);
			wr(c, NECV_DW, (uint32_t)r >> 16);
			c->cy = c->v = r != (int16_t)r;
			spend(c, 14, e.reg ? 44 : 49, v25((e.reg ? 39 : 43) + (a < 0 || b < 0 ? 9 : 0)));
		}
		else
		{
			const int8_t a = (int8_t)rg8(c, 0), b = (int8_t)rm_rb(c, &e);
			const int16_t r = (int16_t)(a * b);
			wr(c, NECV_AW, r);
			c->cy = c->v = r != (int8_t)r;
			spend(c, 10, e.reg ? 36 : 41, v25((e.reg ? 31 : 33) + (a < 0 || b < 0 ? 9 : 0)));
		}
		return;
	case 6:
		if constexpr (IS_V25<C>)
			c->v = 0;
		if (word)
			div16(c, rm_rw(c, &e), false);
		else
			div8(c, rm_rb(c, &e), false);
		spend(c, word ? 23 : 15, (word ? 25 : 19) + (e.reg ? 0 : 5), v25(word ? (e.reg ? 39 : 43) : (e.reg ? 31 : 33)));
		return;
	default:
		if constexpr (IS_V25<C>)
			c->v = 0;
		bool negative;
		if (word)
		{
			const uint16_t d = rm_rw(c, &e);
			negative = (rr(c, NECV_DW) & 0x8000) || (d & 0x8000);
			div16(c, d, true);
		}
		else
		{
			const uint8_t d = rm_rb(c, &e);
			negative = (rr(c, NECV_AW) & 0x8000) || (d & 0x80);
			div8(c, d, true);
		}
		spend(c, word ? 25 : 17, (word ? 40 : 31) + (e.reg ? 0 : 5),
			v25(word ? (e.reg ? (negative ? 64 : 54) : (negative ? 68 : 58)) : e.reg ? (negative ? 56 : 45) : (negative ? 58 : 48)));
		return;
	}
}

template <class C> static void exec(C *c, uint8_t op)
{
	switch (op)
	{
	/* the ALU on r/m and registers, and on the accumulator */
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x08: case 0x09: case 0x0a: case 0x0b:
	case 0x10: case 0x11: case 0x12: case 0x13: case 0x18: case 0x19: case 0x1a: case 0x1b:
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x28: case 0x29: case 0x2a: case 0x2b:
	case 0x30: case 0x31: case 0x32: case 0x33: case 0x38: case 0x39: case 0x3a: case 0x3b:
	{
		const unsigned alu = op >> 3;
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned r = (modrm >> 3) & 7;
		if (op & 1)
		{
			if (op & 2)
			{
				const uint16_t v = alu16(c, alu, rg16(c, r), rm_rw(c, &e));
				if (alu != 7)
					rs16(c, r, v);
			}
			else
			{
				const uint16_t v = alu16(c, alu, rm_rw(c, &e), rg16(c, r));
				if (alu != 7)
					rm_ww(c, &e, v);
			}
		}
		else
		{
			if (op & 2)
			{
				const uint8_t v = alu8(c, alu, rg8(c, r), rm_rb(c, &e));
				if (alu != 7)
					rs8(c, r, v);
			}
			else
			{
				const uint8_t v = alu8(c, alu, rm_rb(c, &e), rg8(c, r));
				if (alu != 7)
					rm_wb(c, &e, v);
			}
		}
		spend(c, e.reg ? 3 : ((op & 2) ? 2 : 4), e.reg ? 2 : (op & 2) || alu == 7 ? 10 : 13,
			e.reg ? v25(2) : (op & 2) || alu == 7 ? v25((op & 1) ? 8 : 6) : (op & 1) ? v25p(12, 8) : v25p(8, 6));
		return;
	}
	case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c:
	{
		const uint8_t v = alu8(c, op >> 3, rg8(c, 0), fetch8(c));
		if ((op >> 3) != 7)
			rs8(c, 0, v);
		spend(c, 2, 4, v25(5));
		return;
	}
	case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d:
	{
		const uint16_t v = alu16(c, op >> 3, rr(c, NECV_AW), fetch16(c));
		if ((op >> 3) != 7)
			wr(c, NECV_AW, v);
		spend(c, 2, 4, v25(6));
		return;
	}
	case 0x06: case 0x0e: case 0x16: case 0x1e:
		push(c, rr(c, sregoff((op >> 3) & 3)));
		spend(c, 7, 6, v25p(11, 7));
		return;
	case 0x07: case 0x17: case 0x1f:
		wr(c, sregoff((op >> 3) & 3), pop(c));
		spend(c, 4, 8, v25(13));
		c->no_irq = true;
		return;
	case 0x0f:
		op0f(c);
		return;
	case 0x27:
	{
		uint8_t al = rg8(c, 0);
		if ((al & 15) > 9 || c->ac)
		{
			al = al + 6;
			c->ac = 1;
		}
		if (al > 0x9f || c->cy)
		{
			al = al + 0x60;
			c->cy = 1;
		}
		rs8(c, 0, al);
		szp8(c, al);
		spend(c, 3, 3, v25(9));
		return;
	}
	case 0x2f:
	{
		uint8_t al = rg8(c, 0);
		if ((al & 15) > 9 || c->ac)
		{
			c->cy |= al < 6;
			al = al - 6;
			c->ac = 1;
		}
		if (al > 0x9f || c->cy)
		{
			al = al - 0x60;
			c->cy = 1;
		}
		rs8(c, 0, al);
		szp8(c, al);
		spend(c, 3, 3, v25(9));
		return;
	}
	case 0x37: case 0x3f:
	{
		uint16_t aw = rr(c, NECV_AW);
		if ((aw & 15) > 9 || c->ac)
		{
			if (op == 0x37)
				aw = ((aw + 0x100) & 0xff00) | ((aw + 6) & 0xff);
			else
				aw = ((aw - 0x100) & 0xff00) | ((aw - 6) & 0xff);
			c->ac = c->cy = 1;
		}
		else
			c->ac = c->cy = 0;
		wr(c, NECV_AW, aw & 0xff0f);
		spend(c, c->bus8 ? 6 : 9, 7, v25(17));
		return;
	}
	case 0x26: case 0x2e: case 0x36: case 0x3e:
	case 0x64: case 0x65: case 0xf2: case 0xf3: case 0xf0:
		return;
	case 0x63: case 0xd6: case 0xf1:
		if constexpr (!HAS_XSEG<C>)
			break;
		return;
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
	{
		const uint8_t cy = c->cy;
		rs16(c, op & 7, add16(c, rg16(c, op & 7), 1, 0));
		c->cy = cy;
		spend(c, 2, 2, v25(2));
		return;
	}
	case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
	{
		const uint8_t cy = c->cy;
		rs16(c, op & 7, sub16(c, rg16(c, op & 7), 1, 0));
		c->cy = cy;
		spend(c, 2, 2, v25(2));
		return;
	}
	case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
		if ((op & 7) == 4)
		{
			const uint16_t sp = rr(c, NECV_SP) - 2;
			wr(c, NECV_SP, sp);
			seg_ww(c, rr(c, NECV_SS), sp, false, sp);
		}
		else
			push(c, rg16(c, op & 7));
		spend(c, 7, 6, v25p(10, 6));
		return;
	case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f:
		rs16(c, op & 7, pop(c));
		spend(c, 4, 8, v25(12));
		return;
	case 0x60:
	{
		const uint16_t sp = rr(c, NECV_SP);
		push(c, rr(c, NECV_AW));
		push(c, rr(c, NECV_CW));
		push(c, rr(c, NECV_DW));
		push(c, rr(c, NECV_BW));
		push(c, sp);
		push(c, rr(c, NECV_BP));
		push(c, rr(c, NECV_IX));
		push(c, rr(c, NECV_IY));
		spend(c, c->bus8 ? 57 : 36, 33, v25p(82, 50));
		return;
	}
	case 0x61:
		wr(c, NECV_IY, pop(c));
		wr(c, NECV_IX, pop(c));
		wr(c, NECV_BP, pop(c));
		pop(c);
		wr(c, NECV_BW, pop(c));
		wr(c, NECV_DW, pop(c));
		wr(c, NECV_CW, pop(c));
		wr(c, NECV_AW, pop(c));
		spend(c, 12, 43, v25(82, 58));
		return;
	case 0x62:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (e.reg)
			break;
		const int16_t v = (int16_t)rg16(c, (modrm >> 3) & 7);
		const int16_t lo = mem_rw(c, &e, 0), hi = mem_rw(c, &e, 2);
		spend(c, 11, 17, v25(26));
		if (v < lo || v > hi)
			trap(c, NECV_VEC_CHKIND, c->pc);
		return;
	}
	case 0x66: case 0x67: case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
	{
		const uint8_t modrm = fetch8(c);
		if constexpr (IS_V30<C>)
		{
			const ea_t e = decode(c, modrm);
			if (!e.reg)
				mem_rw(c, &e, 0);
			c->clk += e.reg ? 2 : 10;
			return;
		}
		[[maybe_unused]] const uint32_t before = c->clk;
		decode(c, modrm);
		if constexpr (IS_V25<C>)
			c->clk = before;
		trap(c, NECV_VEC_FPO, c->op_pc, v25(60, 48));
		return;
	}
	case 0x68: push(c, fetch16(c)); spend(c, 6, 6, v25p(14, 10)); return;
	case 0x6a: push(c, (uint16_t)(int8_t)fetch8(c)); spend(c, 6, 5, v25p(13, 9)); return;
	case 0x69: case 0x6b:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const int16_t a = rm_rw(c, &e);
		const int16_t b = op == 0x69 ? (int16_t)fetch16(c) : (int8_t)fetch8(c);
		const int32_t r = (int32_t)a * b;
		rs16(c, (modrm >> 3) & 7, r);
		c->cy = c->v = r != (int16_t)r;
		spend(c, 14, (op == 0x69 ? 39 : 31) + (e.reg ? 0 : 5),
			v25((op == 0x69 ? 40 : 39) + (e.reg ? 0 : 4) + (a < 0 || b < 0 ? 10 : 0)));
		return;
	}
	case 0x6c: case 0x6d: case 0x6e: case 0x6f:
		if (io_allowed(c))
			block(c, op);
		return;
	case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
	case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f:
	{
		const int8_t d = fetch8(c);
		if (cond(c, op & 15))
		{
			c->pc = c->pc + d;
			spend(c, 9, 14, v25(15));
		}
		else
			spend(c, 3, 4, v25(8));
		return;
	}
	case 0x80: case 0x81: case 0x82: case 0x83:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned alu = (modrm >> 3) & 7;
		if (op & 1)
		{
			const uint16_t a = rm_rw(c, &e);
			const uint16_t b = op == 0x81 ? fetch16(c) : (uint16_t)(int8_t)fetch8(c);
			const uint16_t v = alu16(c, alu, a, b);
			if (alu != 7)
				rm_ww(c, &e, v);
		}
		else
		{
			const uint8_t a = rm_rb(c, &e);
			const uint8_t v = alu8(c, alu, a, fetch8(c));
			if (alu != 7)
				rm_wb(c, &e, v);
		}
		spend(c, e.reg ? 2 : 4, e.reg ? 4 : alu == 7 ? 12 : 15,
			e.reg ? v25((op & 1) ? 6 : 5) : alu == 7 ? v25((op & 1) ? 10 : 7) : (op & 1) ? v25(14, 10) : v25(9, 7));
		return;
	}
	case 0x84: case 0x85:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (op & 1)
			logic16(c, rm_rw(c, &e) & rg16(c, (modrm >> 3) & 7));
		else
			logic8(c, rm_rb(c, &e) & rg8(c, (modrm >> 3) & 7));
		spend(c, e.reg ? 3 : 4, e.reg ? 2 : 9, e.reg ? v25(4) : v25((op & 1) ? 10 : 8));
		return;
	}
	case 0x86: case 0x87:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned r = (modrm >> 3) & 7;
		if (op & 1)
		{
			const uint16_t a = rm_rw(c, &e), b = rg16(c, r);
			rs16(c, r, a);
			rm_ww(c, &e, b);
		}
		else
		{
			const uint8_t a = rm_rb(c, &e), b = rg8(c, r);
			rs8(c, r, a);
			rm_wb(c, &e, b);
		}
		spend(c, 4, e.reg ? 3 : 13, e.reg ? v25(3) : (op & 1) ? v25(14, 10) : v25(10, 8));
		return;
	}
	case 0x88: case 0x89: case 0x8a: case 0x8b:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned r = (modrm >> 3) & 7;
		switch (op & 3)
		{
		case 0: rm_wb(c, &e, rg8(c, r)); break;
		case 1: rm_ww(c, &e, rg16(c, r)); break;
		case 2: rs8(c, r, rm_rb(c, &e)); break;
		default: rs16(c, r, rm_rw(c, &e)); break;
		}
		spend(c, 2, e.reg ? 2 : (op & 2) ? 10 : 7,
			e.reg ? v25(2) : (op & 2) ? v25((op & 1) ? 8 : 6) : v25p((op & 1) ? 6 : 4, 2));
		return;
	}
	case 0x8c:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned r = (modrm >> 3) & 7;
		uint16_t v;
		if (r < 4)
			v = rr(c, sregoff(r));
		else if (r == 6 && HAS_XSEG<C>)
			v = rr(c, NECV_DS3);
		else if (r == 7 && HAS_XSEG<C>)
			v = rr(c, NECV_DS2);
		else
		{
			unknown(c, op, modrm);
			return;
		}
		rm_ww(c, &e, v);
		spend(c, 2, e.reg ? 2 : 8, e.reg ? v25(3) : v25p(7, 3));
		if constexpr (IS_V30<C>)
			c->no_irq = true;
		return;
	}
	case 0x8d:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (e.reg)
			break;
		rs16(c, (modrm >> 3) & 7, e.off);
		spend(c, 2, 4, v25(2));
		return;
	}
	case 0x8e:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned r = (modrm >> 3) & 7;
		const uint16_t v = rm_rw(c, &e);
		if (r < 4)
			wr(c, sregoff(r), v);
		else if (r == 6 && HAS_XSEG<C>)
			wr(c, NECV_DS3, v);
		else if (r == 7 && HAS_XSEG<C>)
			wr(c, NECV_DS2, v);
		else
		{
			unknown(c, op, modrm);
			return;
		}
		spend(c, 2, e.reg ? 2 : 10, e.reg ? v25(4) : v25(10));
		c->no_irq = true;
		return;
	}
	case 0x8f:
	{
		const uint8_t modrm = fetch8(c);
		const uint16_t v = pop(c);
		ea_t e = decode(c, modrm);
		rm_ww(c, &e, v);
		spend(c, 7, 16, e.reg ? v25(12) : v25p(16, 12));
		return;
	}
	case 0x90: spend(c, 4, 3, v25(4)); return;
	case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
	{
		const uint16_t a = rr(c, NECV_AW);
		wr(c, NECV_AW, rg16(c, op & 7));
		rs16(c, op & 7, a);
		spend(c, 4, 3, v25(4));
		return;
	}
	case 0x98: wr(c, NECV_AW, (uint16_t)(int8_t)rg8(c, 0)); spend(c, 3, 2, v25(3)); return;
	case 0x99: wr(c, NECV_DW, (rr(c, NECV_AW) & 0x8000) ? 0xffff : 0); spend(c, 3, 4 + c->reg8(6) % 2, v25(8)); return;
	case 0x9a:
	{
		const uint16_t off = fetch16(c), seg = fetch16(c);
		push(c, rr(c, NECV_PS));
		push(c, c->pc);
		wr(c, NECV_PS, seg);
		c->pc = off;
		spend(c, c->bus8 ? 29 : 23, 21, v25(38, 34));
		return;
	}
	case 0x9b:
		spend(c, 4, 7, v25(4));
		if constexpr (IS_V30<C>)
			c->no_irq = true;
		return;
	case 0x9c: push(c, c->psw()); spend(c, 6, 6, v25p(10, 6)); return;
	case 0x9d: c->set_psw(pop(c), false); spend(c, 4, 8, v25(14)); c->no_irq = !IS_V30<C>; return;
	case 0x9e:
	{
		const uint8_t ah = rg8(c, 4);
		c->s = ah >> 7;
		c->z = (ah >> 6) & 1;
		c->ac = (ah >> 4) & 1;
		c->p = (ah >> 2) & 1;
		if constexpr (!IS_V30<C>)
			c->ibrk = (ah >> 1) & 1;
		if constexpr (IS_V25<C>)
		{
			c->f1 = (ah >> 5) & 1;
			c->f0 = (ah >> 3) & 1;
		}
		c->cy = ah & 1;
		spend(c, c->bus8 ? 3 : 2, 3, v25(3));
		return;
	}
	case 0x9f: rs8(c, 4, c->psw()); spend(c, 2, 2, v25(2)); return;
	case 0xa0: case 0xa1: case 0xa2: case 0xa3:
	{
		ea_t e = { 0 };
		e.off = fetch16(c);
		if (c->iram)
			e.kind = EA_IRAM;
		else
		{
			e.kind = c->xseg ? EA_EXT : EA_BASIC;
			e.seg = seg_value(c, SEG_DS0);
		}
		switch (op & 3)
		{
		case 0: rs8(c, 0, mem_rb(c, &e, 0)); break;
		case 1: wr(c, NECV_AW, mem_rw(c, &e, 0)); break;
		case 2: mem_wb(c, &e, 0, rg8(c, 0)); break;
		default: mem_ww(c, &e, 0, rr(c, NECV_AW)); break;
		}
		spend(c, 4, (op & 2) ? 9 : 10, (op & 2) ? v25p((op & 1) ? 9 : 7, 5) : v25((op & 1) ? 11 : 9));
		return;
	}
	case 0xa4: case 0xa5: case 0xa6: case 0xa7: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
		block(c, op);
		return;
	case 0xa8: logic8(c, rg8(c, 0) & fetch8(c)); spend(c, 2, 4, v25(5)); return;
	case 0xa9: logic16(c, rr(c, NECV_AW) & fetch16(c)); spend(c, 2, 4, v25(6)); return;
	case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
		rs8(c, op & 7, fetch8(c));
		spend(c, 2, 4, v25(5));
		return;
	case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
		rs16(c, op & 7, fetch16(c));
		spend(c, 2, 4, v25(6));
		return;
	case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const bool word = op & 1;
		const unsigned sub = (modrm >> 3) & 7;
		const uint16_t x = word ? rm_rw(c, &e) : rm_rb(c, &e);
		unsigned n;
		if (op <= 0xc1)
			n = fetch8(c);
		else if (op <= 0xd1)
			n = 1;
		else
			n = rg8(c, 1);
		const uint16_t r = shift(c, sub, x, n, word);
		if (word)
			rm_ww(c, &e, r);
		else
			rm_wb(c, &e, r);
		spend(c, (op & 0xfe) == 0xd0 ? 3 : 5 + n, (op & 0xfe) == 0xd0 ? (e.reg ? 6 : 13) : (e.reg ? 7 : 16) + n,
			v25_shift(op, e.reg, n));
		return;
	}
	case 0xc2: { const uint16_t n = fetch16(c); c->pc = pop(c); wr(c, NECV_SP, rr(c, NECV_SP) + n); spend(c, c->bus8 ? 13 : 12, 20, v25(20)); return; }
	case 0xc3: c->pc = pop(c); spend(c, c->bus8 ? 12 : 11, 15, v25(20)); return;
	case 0xc4: case 0xc5:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (e.reg)
			break;
		rs16(c, (modrm >> 3) & 7, mem_rw(c, &e, 0));
		wr(c, op == 0xc4 ? NECV_DS1 : NECV_DS0, mem_rw(c, &e, 2));
		spend(c, 5, 17, v25(19));
		return;
	}
	case 0xc6: case 0xc7:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		if (op & 1)
			rm_ww(c, &e, fetch16(c));
		else
			rm_wb(c, &e, fetch8(c));
		spend(c, 2, e.reg ? 4 : 9, e.reg ? v25((op & 1) ? 6 : 5) : v25(5));
		return;
	}
	case 0xc8:
	{
		const uint16_t size = fetch16(c);
		const unsigned level = fetch8(c);
		push(c, rr(c, NECV_BP));
		const uint16_t frame = rr(c, NECV_SP);
		if (level > 0)
		{
			uint16_t bp = rr(c, NECV_BP);
			for (unsigned i = 1; i < level; i++)
			{
				bp = bp - 2;
				push(c, seg_rw(c, rr(c, NECV_SS), bp, false));
			}
			push(c, frame);
			spend(c, 12 * level, 8 * (level - 1) + 5, v25(0));
		}
		wr(c, NECV_BP, frame);
		wr(c, NECV_SP, rr(c, NECV_SP) - size);
		spend(c, 9, 12,
			level == 0 ? v25(27, 26) : level == 1 ? v25(39, 37) : v25(46 + 19 * (level - 1), 44 + 19 * (level - 1)));
		return;
	}
	case 0xc9:
		wr(c, NECV_SP, rr(c, NECV_BP));
		wr(c, NECV_BP, pop(c));
		spend(c, 4, 6, v25(12));
		return;
	case 0xca: case 0xcb:
	{
		const uint16_t n = op == 0xca ? fetch16(c) : 0;
		c->pc = pop(c);
		wr(c, NECV_PS, pop(c));
		wr(c, NECV_SP, rr(c, NECV_SP) + n);
		spend(c, c->bus8 ? 14 : 12, op == 0xca ? 24 : 21, v25(op == 0xca ? 30 : 29));
		return;
	}
	case 0xcc: trap(c, NECV_VEC_BRK3, c->pc); return;
	case 0xcd: { const uint8_t n = fetch8(c); trap(c, n, c->pc, v25(56, 44)); return; }
	case 0xce:
		if (c->v)
			trap(c, NECV_VEC_BRKV, c->pc);
		else
			spend(c, 3, 3, v25(3));
		return;
	case 0xcf:
		c->pc = pop(c);
		wr(c, NECV_PS, pop(c));
		c->set_psw(pop(c), true);
		spend(c, c->bus8 ? 16 : 14, 27, v25(45, 37));
		c->no_irq = !IS_V30<C>;
		return;
	case 0xd4:
	{
		fetch8(c);
		const uint8_t al = rg8(c, 0);
		wr(c, NECV_AW, ((al / 10) << 8) | (al % 10));
		szp8(c, al % 10);
		spend(c, 18, 15, v25(19));
		return;
	}
	case 0xd5:
	{
		fetch8(c);
		const uint8_t al = rg8(c, 4) * 10 + rg8(c, 0);
		wr(c, NECV_AW, al);
		szp8(c, al);
		spend(c, 8, 7, v25(20));
		return;
	}
	case 0xd7:
	{
		ea_t e = { 0 };
		e.off = rr(c, NECV_BW) + rg8(c, 0);
		if (c->iram)
			e.kind = EA_IRAM;
		else
		{
			e.kind = c->xseg ? EA_EXT : EA_BASIC;
			e.seg = seg_value(c, SEG_DS0);
		}
		rs8(c, 0, mem_rb(c, &e, 0));
		spend(c, 6, 9, v25(10));
		return;
	}
	case 0xe0: case 0xe1: case 0xe2:
	{
		const int8_t d = fetch8(c);
		const uint16_t cw = rr(c, NECV_CW) - 1;
		wr(c, NECV_CW, cw);
		bool take = cw != 0;
		if (op == 0xe0)
			take = take && !c->z;
		else if (op == 0xe1)
			take = take && c->z;
		if (take)
		{
			c->pc = c->pc + d;
			spend(c, 10, op == 0xe2 ? 13 : 14, v25(17));
		}
		else
			spend(c, 5, 5, v25(8));
		return;
	}
	case 0xe3:
	{
		const int8_t d = fetch8(c);
		if (rr(c, NECV_CW) == 0)
		{
			c->pc = c->pc + d;
			spend(c, 10, 13, v25(15));
		}
		else
			spend(c, 5, 5, v25(8));
		return;
	}
	case 0xe4: case 0xe5: case 0xec: case 0xed:
	{
		const uint16_t port = op & 8 ? rr(c, NECV_DW) : fetch8(c);
		if (!io_allowed(c))
			return;
		const uint16_t v = port_in(c, port, op & 1);
		if (op & 1)
			wr(c, NECV_AW, v);
		else
			rs8(c, 0, v);
		spend(c, 7, (op & 8) ? 8 : 9, (op & 8) ? v25((op & 1) ? 15 : 13) : v25((op & 1) ? 16 : 14));
		return;
	}
	case 0xe6: case 0xe7: case 0xee: case 0xef:
	{
		const uint16_t port = op & 8 ? rr(c, NECV_DW) : fetch8(c);
		if (!io_allowed(c))
			return;
		port_out(c, port, rr(c, NECV_AW), op & 1);
		spend(c, 5, 8, v25((op & 8) ? 9 : 10));
		return;
	}
	case 0xe8:
	{
		const uint16_t d = fetch16(c);
		push(c, c->pc);
		c->pc = c->pc + d;
		spend(c, c->bus8 ? 19 : 16, 16, v25(22, 18));
		return;
	}
	case 0xe9: { const uint16_t d = fetch16(c); c->pc = c->pc + d; spend(c, 9, 13, v25(12)); return; }
	case 0xea:
	{
		const uint16_t off = fetch16(c), seg = fetch16(c);
		wr(c, NECV_PS, seg);
		c->pc = off;
		spend(c, 9, 15, v25(15));
		return;
	}
	case 0xeb: { const int8_t d = fetch8(c); c->pc = c->pc + d; spend(c, 9, 12, v25(12)); return; }
	case 0xf4: c->halted = true; spend(c, 2, 2, v25(2)); return;
	case 0xf5: c->cy ^= 1; spend(c, 2, 2, v25(2)); return;
	case 0xf6: case 0xf7: group3(c, op); return;
	case 0xf8: c->cy = 0; spend(c, 2, 2, v25(2)); return;
	case 0xf9: c->cy = 1; spend(c, 2, 2, v25(2)); return;
	case 0xfa: c->ie = 0; spend(c, 3, 2, v25(4)); c->no_irq = !IS_V30<C>; return;
	case 0xfb:
		c->ie = 1;
		spend(c, 3, 2, v25(12));
		if constexpr (IS_V30<C>)
			c->no_int = true;
		else
			c->no_irq = true;
		return;
	case 0xfc: c->dir = 0; spend(c, 2, 2, v25(2)); return;
	case 0xfd: c->dir = 1; spend(c, 2, 2, v25(2)); return;
	case 0xfe: case 0xff:
	{
		const uint8_t modrm = fetch8(c);
		ea_t e = decode(c, modrm);
		const unsigned sub = (modrm >> 3) & 7;
		if (op == 0xfe && sub > 1)
		{
			unknown(c, op, modrm);
			return;
		}
		switch (sub)
		{
		case 0: case 1:
		{
			const uint8_t cy = c->cy;
			if (op & 1)
			{
				const uint16_t x = rm_rw(c, &e);
				rm_ww(c, &e, sub ? sub16(c, x, 1, 0) : add16(c, x, 1, 0));
			}
			else
			{
				const uint8_t x = rm_rb(c, &e);
				rm_wb(c, &e, sub ? sub8(c, x, 1, 0) : add8(c, x, 1, 0));
			}
			c->cy = cy;
			spend(c, e.reg ? 2 : 3, e.reg ? 2 : 13,
				e.reg ? v25((op & 1) ? 2 : 5) : (op & 1) ? v25(15, 11) : v25(11, 9));
			return;
		}
		case 2:
		{
			const uint16_t target = rm_rw(c, &e);
			push(c, c->pc);
			c->pc = target;
			spend(c, c->bus8 ? 18 : 15, e.reg ? 14 : 23, e.reg ? v25(22, 18) : v25(26, 24));
			return;
		}
		case 3:
		{
			if (e.reg)
				break;
			const uint16_t off = mem_rw(c, &e, 0), seg = mem_rw(c, &e, 2);
			push(c, rr(c, NECV_PS));
			push(c, c->pc);
			wr(c, NECV_PS, seg);
			c->pc = off;
			spend(c, c->bus8 ? 32 : 26, 31, v25(36, 24));
			return;
		}
		case 4: c->pc = rm_rw(c, &e); spend(c, e.reg ? 8 : 9, e.reg ? 11 : 19, v25(e.reg ? 13 : 17)); return;
		case 5:
		{
			if (e.reg)
				break;
			const uint16_t off = mem_rw(c, &e, 0), seg = mem_rw(c, &e, 2);
			wr(c, NECV_PS, seg);
			c->pc = off;
			spend(c, 12, 26, v25(25));
			return;
		}
		case 6: push(c, rm_rw(c, &e)); spend(c, 7, e.reg ? 6 : 15, e.reg ? v25p(10, 6) : v25(18, 14)); return;
		default: break;
		}
		unknown(c, op, modrm);
		return;
	}
	default:
		break;
	}
	unknown(c, op, 0);
}

/* the V55PI's and the V25's step: prefixes, the instruction, the BRK flag's trap and the time of the bytes fetched */
template <class C> static int run_step(C *c)
{
	if (c->halted)
		return 0;
	c->op_pc = c->pc;
	c->seg = -1;
	c->xseg = 0;
	c->iram = false;
	c->rep = REP_NONE;
	c->clk = 0;
	c->fetched = 0;
	c->no_irq = false;
	[[maybe_unused]] uint32_t prefix = 0;
	if constexpr (IS_V25<C>)
	{
		c->waited = c->write_waits = 0;
		c->posted = false;
	}
	const bool brk_before = c->brk;
	c->fetch_wait = c->waits[basic(rr(c, NECV_PS), c->pc) >> NECV_PAGE_SHIFT];
	uint8_t op;
	for (;;)
	{
		op = fetch8(c);
		switch (op)
		{
		case 0x26: c->seg = SEG_DS1; prefix += 2; continue;
		case 0x2e: c->seg = SEG_PS; prefix += 2; continue;
		case 0x36: c->seg = SEG_SS; prefix += 2; continue;
		case 0x3e: c->seg = SEG_DS0; prefix += 2; continue;
		case 0x63:
			if constexpr (HAS_XSEG<C>)
			{
				c->xseg |= 1;
				c->xlast = NECV_DS2;
				continue;
			}
			break;
		case 0xd6:
			if constexpr (HAS_XSEG<C>)
			{
				c->xseg |= 2;
				c->xlast = NECV_DS3;
				continue;
			}
			break;
		case 0xf1:
			if constexpr (HAS_XSEG<C>)
			{
				c->iram = true;
				continue;
			}
			break;
		case 0x64: case 0x65: case 0xf2: case 0xf3: c->rep = op; continue;
		case 0xf0: prefix += 2; continue;
		default: break;
		}
		break;
	}
	if constexpr (IS_V25<C>)
	{
		const bool block = (op >= 0xa4 && op <= 0xaf && op != 0xa8 && op != 0xa9) || (op >= 0x6c && op <= 0x6f);
		if (c->rep && !block)
			prefix += 2;
		if (!c->repeating)
			c->clk += prefix;
	}
	exec(c, op);
	if constexpr (IS_V25<C>)
		c->clk += c->waited + (c->posted && !c->ram_enabled ? 0 : c->write_waits);
	if (brk_before && c->brk && !c->no_irq)
		c->clk += c->vector(NECV_VEC_BRK, c->pc);
	const unsigned per = c->bus_states + c->fetch_wait;
	const uint32_t fetch = c->bus8 ? c->fetched * per : (c->fetched + 1) / 2 * per;
	const uint32_t total = c->clk > fetch ? c->clk : fetch;
	c->cycles += total;
	return total;
}

int Necv::step() { return run_step(this); }

void Necv::init(Necv::Variant kind, const Necv::Bus *wiring)
{
	memset(this, 0, sizeof(*this));
	variant = kind;
	bus = *wiring;
	bus8 = true;
	bus_states = 3;
}

void Necv::reset()
{
	bank = 15;
	set_psw(0xf002, true);
	wr(this, NECV_PS, 0xffff);
	wr(this, NECV_SS, 0);
	wr(this, NECV_DS0, 0);
	wr(this, NECV_DS1, 0);
	wr(this, NECV_DS2, 0);
	wr(this, NECV_DS3, 0);
	pc = 0;
	halted = false;
	stopped = false;
	no_irq = false;
}

/* ---------------------------------------------------------------- the V30 */

void V30::init(const Necv::Bus *wiring, const Wide *words)
{
	Necv::init(Necv::Variant::V30, wiring);
	bus8 = false;
	wide = *words;
	repeating = no_int = false;
	data_clocks = fetch_clocks = 0;
}

void V30::reset()
{
	Necv::reset();
	repeating = no_int = false;
}

void V30::set_psw(uint16_t psw, bool)
{
	Necv::set_psw(psw | NECV_F_IBRK, false);
}

uint16_t V30::read16(uint32_t a)
{
	const uint8_t *page = read_page[a >> NECV_PAGE_SHIFT];
	if (!page)
	{
		if (idle && idle->on())
			idle->opaque();
		return wide.read16 ? wide.read16(bus.user, a) : bus.read8(bus.user, a) | (bus.read8(bus.user, a + 1) << 8);
	}
	const uint8_t *cell = page + (a & ((1u << NECV_PAGE_SHIFT) - 1));
	if (idle && idle->on())
		idle->access(cell, 2, write_page[a >> NECV_PAGE_SHIFT] != nullptr);
	return cell[0] | (cell[1] << 8);
}

void V30::write16(uint32_t a, uint16_t d)
{
	uint8_t *page = write_page[a >> NECV_PAGE_SHIFT];
	if (!page)
	{
		if (idle && idle->on())
			idle->opaque();
		if (wide.write16)
			wide.write16(bus.user, a, d);
		else
		{
			bus.write8(bus.user, a, d);
			bus.write8(bus.user, a + 1, d >> 8);
		}
		return;
	}
	uint8_t *cell = page + (a & ((1u << NECV_PAGE_SHIFT) - 1));
	if (idle && idle->on())
		idle->access(cell, 2, true);
	cell[0] = d;
	cell[1] = d >> 8;
}

int V30::vector(unsigned n, uint16_t ret_pc)
{
	push(this, psw());
	push(this, rr(this, NECV_PS));
	push(this, ret_pc);
	ie = 0;
	brk = 0;
	const uint32_t at = (n & 0xff) * 4u;
	pc = data_rw(this, at);
	wr(this, NECV_PS, data_rw(this, at + 2));
	halted = false;
	repeating = false;
	return 38;
}

int V30::step()
{
	if (halted)
		return 0;
	const bool again = repeating;
	op_pc = pc;
	seg = -1;
	rep = REP_NONE;
	clk = 0;
	data_clocks = 0;
	fetched = 0;
	no_irq = false;
	no_int = false;
	const bool brk_before = brk;
	fetch_wait = waits[basic(rr(this, NECV_PS), pc) >> NECV_PAGE_SHIFT];
	uint8_t op;
	for (;;)
	{
		op = fetch8(this);
		switch (op)
		{
		case 0x26: seg = SEG_DS1; clk += again ? 0 : 2; continue;
		case 0x2e: seg = SEG_PS; clk += again ? 0 : 2; continue;
		case 0x36: seg = SEG_SS; clk += again ? 0 : 2; continue;
		case 0x3e: seg = SEG_DS0; clk += again ? 0 : 2; continue;
		case 0x64: case 0x65: case 0xf2: case 0xf3: rep = op; continue;
		case 0xf0: clk += again ? 0 : 2; continue;
		default: break;
		}
		break;
	}
	exec(this, op);
	const uint16_t next = op_pc + fetched;
	uint32_t words = 0;
	if (!again)
	{
		words = (op_pc + fetched + 1) / 2 - (op_pc + 1u) / 2;
		if (!repeating && pc != next)
		{
			words += pc & 1;
			clk += V30_JUMP_REFILL;
		}
	}
	if (brk_before && brk && !no_irq)
	{
		const int clocks = vector(NECV_VEC_BRK, pc);
		clk += clocks;
	}
	fetch_clocks = words * (V30_CYCLE + fetch_wait);
	const uint32_t total = clk > fetch_clocks ? clk : fetch_clocks;
	cycles += total;
	return total;
}

void V30::state(StateRegistry *reg)
{
	Necv::state(reg);
	reg->flag(20, repeating);
	reg->flag(21, no_int);
}

/* ---------------------------------------------------------------- the V25 */

void Necv25::init(const Necv::Bus *wiring)
{
	Necv::init(Necv::Variant::V25, wiring);
	bus_states = 2;
	sfr_base = 0xfff00u;
	f0 = f1 = 0;
	ram_enabled = true;
	io_waits = 2;
	repeating = posted = false;
	waited = write_waits = 0;
}

void Necv25::reset()
{
	Necv::reset();
	set_psw(0xf002, true);
	wr(this, NECV_PS, 0xffff);
	wr(this, NECV_SS, 0);
	wr(this, NECV_DS0, 0);
	wr(this, NECV_DS1, 0);
	repeating = false;
}

uint16_t Necv25::psw() const
{
	return (uint16_t)(Necv::psw() | 0x8000u | (f1 ? 0x20u : 0) | (f0 ? 0x08u : 0));
}

void Necv25::set_psw(uint16_t psw, bool with_bank)
{
	Necv::set_psw(psw, false);
	if (with_bank)
		bank = (psw >> 12) & 7;
	f1 = (psw >> 5) & 1;
	f0 = (psw >> 3) & 1;
}

int Necv25::vector(unsigned n, uint16_t ret_pc) { return v25_vector(this, n, ret_pc, 58); }

int Necv25::bank_entry(unsigned which, uint16_t ret_pc)
{
	bank_switch(this, which, ret_pc);
	repeating = false;
	return 27;
}

int Necv25::step() { return run_step(this); }

void Necv25::state(StateRegistry *reg)
{
	Necv::state(reg);
	reg->var(20, sfr_base);
	reg->var(21, f0);
	reg->var(22, f1);
	reg->flag(state_hint(23), repeating);
}

void Necv::state(StateRegistry *reg)
{
	reg->array(1, rf);
	reg->var(2, bank);
	reg->var(3, pc);
	reg->var(4, cy);
	reg->var(5, p);
	reg->var(6, ac);
	reg->var(7, z);
	reg->var(8, s);
	reg->var(9, v);
	reg->var(10, dir);
	reg->var(11, ie);
	reg->var(12, brk);
	reg->var(13, ibrk);
	reg->flag(14, halted);
	reg->flag(15, stopped);
	reg->flag(16, no_irq);
	reg->var(17, cycles);
	reg->array(18, waits);
	reg->flag(19, bus8);
}
}
