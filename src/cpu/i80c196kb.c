#include <string.h>
#include "cpu/i80c196kb.h"
#include "core/state.h"

#define F_Z  0x8000u
#define F_N  0x4000u
#define F_V  0x2000u
#define F_VT 0x1000u
#define F_C  0x0800u
#define F_I  0x0200u
#define F_ST 0x0100u

#define SP 0x18

#define NEVER UINT64_MAX

enum { M_DIR, M_IMM, M_IND, M_INC, M_SHORT, M_LONG };

typedef struct ea
{
	uint16_t addr;
	uint8_t mode;
	uint8_t ptr;
	bool ext;
} ea_t;

typedef uint8_t timing_t[6][2];

static const timing_t T_ALU2 = { { 4, 4 }, { 5, 5 }, { 6, 8 }, { 7, 9 }, { 6, 8 }, { 7, 9 } };
static const timing_t T_ALU3 = { { 5, 5 }, { 6, 6 }, { 7, 10 }, { 8, 11 }, { 7, 10 }, { 8, 11 } };
static const timing_t T_LD = { { 4, 4 }, { 5, 5 }, { 5, 8 }, { 6, 8 }, { 6, 9 }, { 7, 10 } };
static const timing_t T_ST = { { 4, 4 }, { 4, 4 }, { 5, 8 }, { 6, 9 }, { 6, 9 }, { 7, 10 } };
static const timing_t T_PUSH = { { 6, 6 }, { 7, 7 }, { 9, 12 }, { 10, 13 }, { 10, 13 }, { 11, 14 } };
static const timing_t T_POP = { { 8, 8 }, { 8, 8 }, { 10, 12 }, { 11, 13 }, { 11, 13 }, { 12, 14 } };
static const timing_t T_XCH = { { 5, 5 }, { 5, 5 }, { 5, 5 }, { 5, 5 }, { 8, 13 }, { 9, 14 } };

static inline int tm(const timing_t t, const ea_t *e)
{
	return t[e->mode][e->ext];
}

/* multiply and divide: the direct time, and whether the immediate is a byte */
static inline int tm_md(int d, const ea_t *e, int byte)
{
	static const uint8_t add[6][2] = { { 0, 0 }, { 1, 1 }, { 2, 5 }, { 3, 6 }, { 3, 6 }, { 4, 7 } };
	if (e->mode == M_IMM && byte)
		return d;
	return d + add[e->mode][e->ext];
}

static void sfr_write8(i80c196kb_t *c, uint8_t a, uint8_t v);
static uint8_t sfr_read8(i80c196kb_t *c, uint8_t a);
static uint16_t sfr_read16(i80c196kb_t *c, uint8_t a);
static void sfr_write16(i80c196kb_t *c, uint8_t a, uint16_t v);
static void recalc(i80c196kb_t *c);
static void service(i80c196kb_t *c);
static void chip_reset(i80c196kb_t *c);

/* ------------------------------------------------------------------ */
/* the register space and memory                                      */
/* ------------------------------------------------------------------ */

static inline uint8_t rr8(i80c196kb_t *c, uint8_t a)
{
	return a >= 0x18 ? c->reg[a] : sfr_read8(c, a);
}

static inline uint16_t rr16(i80c196kb_t *c, uint8_t a)
{
	a &= 0xfe;
	return a >= 0x18 ? (uint16_t)(c->reg[a] | (c->reg[a + 1] << 8)) : sfr_read16(c, a);
}

static inline void rw8(i80c196kb_t *c, uint8_t a, uint8_t v)
{
	if (a >= 0x18)
		c->reg[a] = v;
	else
		sfr_write8(c, a, v);
}

static inline void rw16(i80c196kb_t *c, uint8_t a, uint16_t v)
{
	a &= 0xfe;
	if (a >= 0x18)
	{
		c->reg[a] = (uint8_t)v;
		c->reg[a + 1] = (uint8_t)(v >> 8);
	}
	else
		sfr_write16(c, a, v);
}

static inline uint32_t rr32(i80c196kb_t *c, uint8_t a)
{
	return rr16(c, a) | ((uint32_t)rr16(c, (uint8_t)(a + 2)) << 16);
}

static inline void rw32(i80c196kb_t *c, uint8_t a, uint32_t v)
{
	rw16(c, a, (uint16_t)v);
	rw16(c, (uint8_t)(a + 2), (uint16_t)(v >> 16));
}

static uint8_t mr8(i80c196kb_t *c, uint16_t a)
{
	const uint8_t *p;
	if (a < 0x100)
		return rr8(c, (uint8_t)a);
	p = c->read_page[a >> 8];
	if (p)
		return p[a & 0xff];
	return c->bus.read8 ? c->bus.read8(c->bus.user, a) : 0xff;
}

static uint16_t mr16(i80c196kb_t *c, uint16_t a)
{
	const uint8_t *p;
	a &= 0xfffe;
	if (a < 0x100)
		return rr16(c, (uint8_t)a);
	p = c->read_page[a >> 8];
	if (p)
		return (uint16_t)(p[a & 0xff] | (p[(a & 0xff) + 1] << 8));
	if (c->bus.read16)
		return c->bus.read16(c->bus.user, a);
	if (c->bus.read8)
		return (uint16_t)(c->bus.read8(c->bus.user, a) | (c->bus.read8(c->bus.user, (uint16_t)(a + 1)) << 8));
	return 0xffff;
}

static void mw8(i80c196kb_t *c, uint16_t a, uint8_t v)
{
	uint8_t *p;
	if (a < 0x100)
	{
		rw8(c, (uint8_t)a, v);
		return;
	}
	p = c->write_page[a >> 8];
	if (p)
		p[a & 0xff] = v;
	else if (c->bus.write8)
		c->bus.write8(c->bus.user, a, v);
}

static void mw16(i80c196kb_t *c, uint16_t a, uint16_t v)
{
	uint8_t *p;
	a &= 0xfffe;
	if (a < 0x100)
	{
		rw16(c, (uint8_t)a, v);
		return;
	}
	p = c->write_page[a >> 8];
	if (p)
	{
		p[a & 0xff] = (uint8_t)v;
		p[(a & 0xff) + 1] = (uint8_t)(v >> 8);
	}
	else if (c->bus.write16)
		c->bus.write16(c->bus.user, a, v);
	else if (c->bus.write8)
	{
		c->bus.write8(c->bus.user, a, (uint8_t)v);
		c->bus.write8(c->bus.user, (uint16_t)(a + 1), (uint8_t)(v >> 8));
	}
}

static inline uint8_t fetch8(i80c196kb_t *c)
{
	uint16_t pc = c->pc++;
	const uint8_t *p = c->fetch_page[pc >> 8];
	if (p)
		return p[pc & 0xff];
	return c->bus.fetch ? c->bus.fetch(c->bus.user, pc) : 0xff;
}

static inline uint16_t fetch16(i80c196kb_t *c)
{
	uint16_t lo = fetch8(c);
	return (uint16_t)(lo | (fetch8(c) << 8));
}

static inline uint16_t sp_get(i80c196kb_t *c)
{
	return (uint16_t)(c->reg[SP] | (c->reg[SP + 1] << 8));
}

static inline void sp_set(i80c196kb_t *c, uint16_t v)
{
	c->reg[SP] = (uint8_t)v;
	c->reg[SP + 1] = (uint8_t)(v >> 8);
}

static void push16(i80c196kb_t *c, uint16_t v)
{
	uint16_t sp = (uint16_t)(sp_get(c) - 2);
	sp_set(c, sp);
	mw16(c, sp, v);
}

static uint16_t pop16(i80c196kb_t *c)
{
	uint16_t sp = sp_get(c);
	sp_set(c, (uint16_t)(sp + 2));
	return mr16(c, sp);
}

/* the stack is external once SP leaves the register file */
static inline int ext_stack(i80c196kb_t *c)
{
	return sp_get(c) >= 0x100;
}

/* ------------------------------------------------------------------ */
/* operands                                                           */
/* ------------------------------------------------------------------ */

/* indirect (aa 2) and indexed (aa 3): the address, and the register an
 * auto-increment updates */
static void ea_mem(i80c196kb_t *c, int aa, ea_t *e)
{
	uint8_t r = fetch8(c);
	if (aa == 2)
	{
		e->ptr = r & 0xfe;
		e->addr = rr16(c, e->ptr);
		e->mode = (r & 1) ? M_INC : M_IND;
	}
	else
	{
		uint16_t d;
		if (r & 1)
		{
			d = fetch16(c);
			e->mode = M_LONG;
		}
		else
		{
			d = (uint16_t)(int8_t)fetch8(c);
			e->mode = M_SHORT;
		}
		e->ptr = r & 0xfe;
		e->addr = (uint16_t)(rr16(c, e->ptr) + d);
	}
	e->ext = e->addr >= 0x100;
}

static inline void post(i80c196kb_t *c, const ea_t *e, int size)
{
	if (e->mode == M_INC)
		rw16(c, e->ptr, (uint16_t)(e->addr + size));
}

static uint16_t src16(i80c196kb_t *c, int aa, ea_t *e)
{
	switch (aa)
	{
	case 0:
		e->mode = M_DIR;
		e->ext = false;
		e->addr = fetch8(c);
		return rr16(c, (uint8_t)e->addr);
	case 1:
		e->mode = M_IMM;
		e->ext = false;
		return fetch16(c);
	default:
		ea_mem(c, aa, e);
		return mr16(c, e->addr);
	}
}

static uint8_t src8(i80c196kb_t *c, int aa, ea_t *e)
{
	switch (aa)
	{
	case 0:
		e->mode = M_DIR;
		e->ext = false;
		e->addr = fetch8(c);
		return rr8(c, (uint8_t)e->addr);
	case 1:
		e->mode = M_IMM;
		e->ext = false;
		return fetch8(c);
	default:
		ea_mem(c, aa, e);
		return mr8(c, e->addr);
	}
}

/* the destination of ST, POP and XCH: a register or an address */
static void dst_ea(i80c196kb_t *c, int aa, ea_t *e)
{
	if (aa == 0)
	{
		e->mode = M_DIR;
		e->ext = false;
		e->addr = fetch8(c);
	}
	else
		ea_mem(c, aa, e);
}

static inline uint16_t ea_read16(i80c196kb_t *c, const ea_t *e)
{
	return e->mode == M_DIR ? rr16(c, (uint8_t)e->addr) : mr16(c, e->addr);
}

static inline uint8_t ea_read8(i80c196kb_t *c, const ea_t *e)
{
	return e->mode == M_DIR ? rr8(c, (uint8_t)e->addr) : mr8(c, e->addr);
}

static inline void ea_write16(i80c196kb_t *c, const ea_t *e, uint16_t v)
{
	if (e->mode == M_DIR)
		rw16(c, (uint8_t)e->addr, v);
	else
		mw16(c, e->addr, v);
}

static inline void ea_write8(i80c196kb_t *c, const ea_t *e, uint8_t v)
{
	if (e->mode == M_DIR)
		rw8(c, (uint8_t)e->addr, v);
	else
		mw8(c, e->addr, v);
}

/* ------------------------------------------------------------------ */
/* arithmetic                                                         */
/* ------------------------------------------------------------------ */

static inline void flags_nz(i80c196kb_t *c, uint32_t r, uint32_t sign)
{
	c->psw &= (uint16_t)~(F_Z | F_N | F_C | F_V);
	if (!r)
		c->psw |= F_Z;
	if (r & sign)
		c->psw |= F_N;
}

/* add and subtract, any width up to 32 bits: N is the sign of the true
 * result, VT sticks; keep_z leaves Z set only if it already was */
static uint32_t do_add(i80c196kb_t *c, uint32_t a, uint32_t b, uint32_t cin, int bits, int keep_z)
{
	uint32_t mask = bits == 32 ? 0xffffffffu : ((1u << bits) - 1);
	uint32_t sign = 1u << (bits - 1);
	uint64_t full = (uint64_t)a + b + cin;
	uint32_t r = (uint32_t)full & mask;
	uint16_t z = c->psw & F_Z;
	int v = ((~(a ^ b) & (a ^ r)) & sign) != 0;
	c->psw &= (uint16_t)~(F_Z | F_N | F_C | F_V);
	if (keep_z)
	{
		if (!r)
			c->psw |= z;
	}
	else if (!r)
		c->psw |= F_Z;
	if (((r & sign) != 0) != v)
		c->psw |= F_N;
	if (v)
		c->psw |= F_V | F_VT;
	if (full >> bits)
		c->psw |= F_C;
	return r;
}

/* a - b - borrow; C is the complement of the borrow */
static uint32_t do_sub(i80c196kb_t *c, uint32_t a, uint32_t b, uint32_t borrow, int bits, int keep_z)
{
	uint32_t mask = bits == 32 ? 0xffffffffu : ((1u << bits) - 1);
	uint32_t sign = 1u << (bits - 1);
	uint64_t full = (uint64_t)a - b - borrow;
	uint32_t r = (uint32_t)full & mask;
	uint16_t z = c->psw & F_Z;
	int v = (((a ^ b) & (a ^ r)) & sign) != 0;
	c->psw &= (uint16_t)~(F_Z | F_N | F_C | F_V);
	if (keep_z)
	{
		if (!r)
			c->psw |= z;
	}
	else if (!r)
		c->psw |= F_Z;
	if (((r & sign) != 0) != v)
		c->psw |= F_N;
	if (v)
		c->psw |= F_V | F_VT;
	if (!((full >> bits) & 1))
		c->psw |= F_C;
	return r;
}

static inline uint32_t carry(const i80c196kb_t *c)
{
	return (c->psw & F_C) ? 1 : 0;
}

/* the logical ops of the 2- and 3-operand groups: 0 AND, 1 ADD, 2 SUB, and
 * the 2-operand OR, XOR, CMP, ADDC, SUBC */
enum { L_AND, L_ADD, L_SUB, L_OR, L_XOR, L_CMP, L_ADDC, L_SUBC };

static uint32_t alu(i80c196kb_t *c, int op, uint32_t d, uint32_t a, int bits)
{
	uint32_t sign = 1u << (bits - 1), r;
	switch (op)
	{
	case L_AND: r = d & a; flags_nz(c, r, sign); return r;
	case L_OR: r = d | a; flags_nz(c, r, sign); return r;
	case L_XOR: r = d ^ a; flags_nz(c, r, sign); return r;
	case L_ADD: return do_add(c, d, a, 0, bits, 0);
	case L_SUB:
	case L_CMP: return do_sub(c, d, a, 0, bits, 0);
	case L_ADDC: return do_add(c, d, a, carry(c), bits, 1);
	default: return do_sub(c, d, a, 1 - carry(c), bits, 1);
	}
}

/* shifts, one place at a time as the hardware does; N follows the result's
 * top bit, C the last bit out, V any change of the top bit on the way left,
 * ST a one that went through C and on out on the way right */
enum { SH_RIGHT, SH_LEFT, SH_ARITH };

static uint32_t do_shift(i80c196kb_t *c, uint32_t v, int bits, int count, int kind)
{
	uint32_t sign = 1u << (bits - 1);
	uint32_t mask = bits == 32 ? 0xffffffffu : ((1u << bits) - 1);
	uint32_t cy = 0, st = 0, ov = 0;
	int i;
	v &= mask;
	for (i = 0; i < count; i++)
	{
		if (kind == SH_LEFT)
		{
			uint32_t top = v & sign;
			cy = top != 0;
			v = (v << 1) & mask;
			if ((v & sign) != top)
				ov = 1;
		}
		else
		{
			st |= cy;
			cy = v & 1;
			v = (kind == SH_ARITH) ? ((v >> 1) | (v & sign)) : (v >> 1);
		}
	}
	c->psw &= (uint16_t)~(F_Z | F_N | F_C | F_V | (kind == SH_LEFT ? 0 : F_ST));
	if (!v)
		c->psw |= F_Z;
	if (v & sign)
		c->psw |= F_N;
	if (cy)
		c->psw |= F_C;
	if (ov)
		c->psw |= F_V | F_VT;
	if (st)
		c->psw |= F_ST;
	return v;
}

static inline int shift_states(int base, int count)
{
	return count ? base + count : base + 1;
}

/* ------------------------------------------------------------------ */
/* time and the peripherals                                           */
/* ------------------------------------------------------------------ */

static inline uint64_t t1_count(const i80c196kb_t *c, uint64_t t)
{
	return (t - c->t1_origin) >> 3;
}

static inline uint16_t timer1_at(const i80c196kb_t *c, uint64_t t)
{
	return (uint16_t)(t1_count(c, t) + c->t1_add);
}

/* the state of Timer1's next increment after t */
static inline uint64_t t1_next(const i80c196kb_t *c, uint64_t t)
{
	return c->t1_origin + ((t1_count(c, t) + 1) << 3);
}

/* the state Timer1 next changes to `value`, from the increment at b on */
static uint64_t t1_reach(const i80c196kb_t *c, uint64_t b, uint16_t value)
{
	uint32_t d = (uint16_t)(value - timer1_at(c, b));
	if (!d)
		d = 0x10000;
	return b + ((uint64_t)d << 3);
}

uint16_t i80c196kb_timer1(const i80c196kb_t *c)
{
	return timer1_at(c, c->states);
}

uint16_t i80c196kb_timer2(const i80c196kb_t *c)
{
	return c->timer2;
}

static inline void irq(i80c196kb_t *c, int source)
{
	if (source < 8)
		c->int_pend |= (uint8_t)(1u << source);
	else
		c->int_pend1 |= (uint8_t)(1u << (source - 8));
}

/* HSO */

static void hso_pins(i80c196kb_t *c, uint8_t set, uint8_t clear)
{
	uint8_t old = c->ios0 & 0x3f;
	uint8_t pins = (uint8_t)((old | (set & ~clear)) & ~(clear & ~set));
	c->ios2 |= (uint8_t)((set | clear) & 0x3f);
	if (pins != old)
	{
		c->ios0 = (uint8_t)((c->ios0 & 0xc0) | pins);
		if (c->bus.hso)
			c->bus.hso(c->bus.user, pins);
	}
}

static void ad_start(i80c196kb_t *c)
{
	c->ad_done = c->states + ((c->ioc2 & 0x10) ? 91 : 158);
	c->ad_result |= 0x0008;
}

static void t2_reset(i80c196kb_t *c);

/* fire the entries in `which`; pins accumulate so opposite events cancel */
static void cam_fire(i80c196kb_t *c, uint8_t which)
{
	uint8_t set = 0, clear = 0;
	int i;
	for (i = 0; i < 8; i++)
	{
		uint8_t cmd;
		int ch;
		if (!(which & (1u << i)))
			continue;
		cmd = c->cam[i].command;
		ch = cmd & 0x0f;
		if (ch < 8)
		{
			uint8_t m = ch < 6 ? (uint8_t)(1u << ch) : (ch == 6 ? 0x03 : 0x0c);
			if (cmd & 0x20)
				set |= m;
			else
				clear |= m;
			if (cmd & 0x10)
				irq(c, I80C196KB_INT_HSO);
		}
		else
		{
			if (ch < 0x0c)
				c->ios1 |= (uint8_t)(1u << (ch - 8));
			else if (ch == 0x0e)
			{
				c->ios2 |= 0x40;
				t2_reset(c);
			}
			else if (ch == 0x0f)
			{
				c->ios2 |= 0x80;
				ad_start(c);
			}
			if (cmd & 0x10)
				irq(c, I80C196KB_INT_SWT);
		}
		if (!((cmd & 0x80) && (c->ioc2 & 0x40)))
			c->cam_used &= (uint8_t)~(1u << i);
		else if (!(cmd & 0x40))
			c->cam[i].due += (uint64_t)0x10000 << 3;
	}
	if (set | clear)
		hso_pins(c, set, clear);
}

static void hso_schedule_load(i80c196kb_t *c)
{
	if (c->hso_held && c->cam_used != 0xff && c->hso_load == NEVER)
		c->hso_load = t1_next(c, c->states);
}

static void cam_load(i80c196kb_t *c, uint64_t b)
{
	int i;
	for (i = 0; i < 8; i++)
		if (!(c->cam_used & (1u << i)))
			break;
	c->cam[i].command = c->hso_command;
	c->cam[i].time = c->hso_time;
	c->cam[i].due = (c->hso_command & 0x40) ? NEVER : t1_reach(c, b, c->hso_time);
	c->cam_used |= (uint8_t)(1u << i);
	c->hso_held = false;
	c->hso_load = NEVER;
}

/* Timer2 */

static void t2_matched(i80c196kb_t *c)
{
	uint8_t hit = 0;
	int i;
	for (i = 0; i < 8; i++)
		if ((c->cam_used & (1u << i)) && (c->cam[i].command & 0x40) && c->cam[i].time == c->timer2)
			hit |= (uint8_t)(1u << i);
	if (hit)
	{
		cam_fire(c, hit);
		hso_schedule_load(c);
	}
}

static void t2_reset(i80c196kb_t *c)
{
	c->timer2 = 0;
	t2_matched(c);
}

static void t2_clock(i80c196kb_t *c)
{
	uint16_t old = c->timer2;
	uint16_t edge = (c->ioc2 & 0x20) ? 0x8000 : 0x0000;
	int down = (c->ioc2 & 0x02) && (c->pins & (1u << I80C196KB_T2UPDN));
	c->timer2 = (uint16_t)(down ? old - 1 : old + 1);
	if ((!down && c->timer2 == edge) || (down && old == edge))
	{
		c->ios1 |= 0x10;
		irq(c, I80C196KB_INT_T2OVF);
		if (c->ioc1 & 0x08)
			irq(c, I80C196KB_INT_TIMER);
	}
	t2_matched(c);
}

/* HSI */

static void hsi_push(i80c196kb_t *c, uint8_t bits, uint16_t time)
{
	if (!c->hsi_held)
	{
		c->hsi_held = true;
		c->hsi_time = time;
		c->hsi_status = bits;
		if (!(c->ioc1 & 0x80))
			irq(c, I80C196KB_INT_HSI_DATA);
		return;
	}
	if (c->hsi_count >= 7)
		return;
	c->hsi_fifo_time[c->hsi_count] = time;
	c->hsi_fifo_bits[c->hsi_count] = bits;
	c->hsi_count++;
	if (c->hsi_count == 4)
		irq(c, I80C196KB_INT_HSI4);
	if (c->hsi_count == 6)
	{
		irq(c, I80C196KB_INT_HSI_FULL);
		if (c->ioc1 & 0x80)
			irq(c, I80C196KB_INT_HSI_DATA);
	}
}

static void hsi_pop(i80c196kb_t *c)
{
	int i;
	if (!c->hsi_count)
	{
		c->hsi_held = false;
		return;
	}
	c->hsi_time = c->hsi_fifo_time[0];
	c->hsi_status = c->hsi_fifo_bits[0];
	for (i = 1; i < c->hsi_count; i++)
	{
		c->hsi_fifo_time[i - 1] = c->hsi_fifo_time[i];
		c->hsi_fifo_bits[i - 1] = c->hsi_fifo_bits[i];
	}
	c->hsi_count--;
	if (!(c->ioc1 & 0x80))
		irq(c, I80C196KB_INT_HSI_DATA);
}

/* the HSI pins take new levels at state t */
static void hsi_levels(i80c196kb_t *c, uint8_t levels, uint64_t t)
{
	uint8_t old = (uint8_t)((c->pins >> I80C196KB_HSI0) & 0x0f);
	uint8_t rise, fall, bits = 0;
	int p;
	levels &= 0x0f;
	rise = levels & ~old;
	fall = old & ~levels;
	if (!(rise | fall))
		return;
	c->pins = (uint16_t)((c->pins & ~(0x0fu << I80C196KB_HSI0)) | ((unsigned)levels << I80C196KB_HSI0));
	if (rise & 1)
	{
		irq(c, I80C196KB_INT_HSI0);
		if ((c->ioc0 & 0x28) == 0x28)
			t2_reset(c);
	}
	if (((rise | fall) & 2) && (c->ioc0 & 0x80))
		t2_clock(c);
	for (p = 0; p < 4; p++)
	{
		uint8_t m = (uint8_t)(1u << p);
		if (!(c->ioc0 & (1u << (p * 2))) || !((rise | fall) & m))
			continue;
		switch ((c->hsi_mode >> (p * 2)) & 3)
		{
		case 0:
			if ((rise & m) && !(c->hsi_div[p] = (uint8_t)((c->hsi_div[p] + 1) & 7)))
				bits |= m;
			break;
		case 1:
			if (rise & m)
				bits |= m;
			break;
		case 2:
			if (fall & m)
				bits |= m;
			break;
		default:
			bits |= m;
			break;
		}
	}
	if (bits)
		hsi_push(c, bits, timer1_at(c, t));
}

/* PWM */

static inline unsigned pwm_div(const i80c196kb_t *c)
{
	return (c->ioc2 & 0x04) ? 2 : 1;
}

/* the start of the PWM period running at t */
static inline uint64_t pwm_start(const i80c196kb_t *c, uint64_t t)
{
	uint64_t period = 256u * pwm_div(c);
	return t - (t - c->t1_origin) % period;
}

static inline uint8_t pwm_value(const i80c196kb_t *c, uint64_t t)
{
	return pwm_start(c, t) > c->pwm_written ? c->pwm_control : c->pwm_latch;
}

static bool pwm_out_at(const i80c196kb_t *c, uint64_t t)
{
	unsigned cnt;
	uint8_t v;
	if (!(c->ioc1 & 0x01))
		return (c->port2 >> 5) & 1;
	cnt = (unsigned)(((t - c->t1_origin) / pwm_div(c)) & 0xff);
	v = pwm_value(c, t);
	return v && cnt < v;
}

/* the next PWM edge after t */
static uint64_t pwm_edge_after(const i80c196kb_t *c, uint64_t t)
{
	uint64_t s = pwm_start(c, t);
	uint64_t period = 256u * pwm_div(c);
	uint8_t v = pwm_value(c, t);
	uint64_t fall = s + (uint64_t)v * pwm_div(c);
	if (v && fall > t)
		return fall;
	return s + period;
}

static void pwm_apply(i80c196kb_t *c, uint64_t t)
{
	uint8_t want, cur;
	if (!c->pwm_hsi)
		return;
	cur = (uint8_t)((c->pins >> I80C196KB_HSI0) & 0x0f);
	want = pwm_out_at(c, t) ? (uint8_t)(cur | c->pwm_hsi) : (uint8_t)(cur & ~c->pwm_hsi);
	hsi_levels(c, want, t);
}

bool i80c196kb_pwm_level(const i80c196kb_t *c)
{
	return pwm_out_at(c, c->states);
}

/* serial port */

static unsigned sp_bit_states(const i80c196kb_t *c)
{
	unsigned b = (c->baud & 0x7fff) + 1u;
	return (c->sp_con & 3) ? 8 * b : b;
}

static unsigned sp_frame_bits(const i80c196kb_t *c)
{
	switch (c->sp_con & 3)
	{
	case 0: return 8;
	case 1: return 10;
	default: return 11;
	}
}

static void sp_tx_start(i80c196kb_t *c)
{
	unsigned bit = sp_bit_states(c), n = sp_frame_bits(c);
	c->tx_busy = true;
	c->tx_ti = c->states + (uint64_t)bit * (n - 1);
	c->tx_end = c->states + (uint64_t)bit * n;
	c->tx_ninth = (c->sp_con & 0x04) ? (__builtin_popcount(c->sbuf_tx) & 1) : ((c->sp_con & 0x10) != 0);
	c->tx_shift = c->sbuf_tx;
	c->sp_con &= (uint8_t)~0x10;
	c->sp_stat &= (uint8_t)~0x08;
}

/* ------------------------------------------------------------------ */
/* the event loop                                                     */
/* ------------------------------------------------------------------ */

static inline uint64_t t1_last(const i80c196kb_t *c)
{
	return t1_next(c, c->states) - 8;
}

static void recalc(i80c196kb_t *c)
{
	uint64_t n = c->t1_ovf;
	int i;
	for (i = 0; i < 8; i++)
		if ((c->cam_used & (1u << i)) && c->cam[i].due < n)
			n = c->cam[i].due;
	if (c->hso_load < n)
		n = c->hso_load;
	if (c->pwm_hsi && c->pwm_next < n)
		n = c->pwm_next;
	if (c->ad_done && c->ad_done < n)
		n = c->ad_done;
	if (c->tx_busy)
	{
		if (c->tx_ti && c->tx_ti < n)
			n = c->tx_ti;
		if (c->tx_end < n)
			n = c->tx_end;
	}
	if (c->wdt_armed && c->wdt_clear + 0x10000 < n)
		n = c->wdt_clear + 0x10000;
	c->next_event = n;
}

static void service(i80c196kb_t *c)
{
	uint64_t now = c->states;
	while (c->next_event <= now)
	{
		uint64_t t = c->next_event;
		uint8_t hit = 0;
		int i;

		c->states = t;
		if (t == c->t1_ovf)
		{
			c->t1_ovf += (uint64_t)0x10000 << 3;
			c->ios1 |= 0x20;
			if (c->ioc1 & 0x04)
				irq(c, I80C196KB_INT_TIMER);
		}
		for (i = 0; i < 8; i++)
			if ((c->cam_used & (1u << i)) && c->cam[i].due == t)
				hit |= (uint8_t)(1u << i);
		if (hit)
		{
			cam_fire(c, hit);
			hso_schedule_load(c);
		}
		if (c->hso_load == t)
		{
			if (c->cam_used != 0xff)
				cam_load(c, t);
			else
				c->hso_load = NEVER;
		}
		if (c->pwm_hsi && c->pwm_next == t)
		{
			pwm_apply(c, t);
			c->pwm_next = pwm_edge_after(c, t);
		}
		if (c->ad_done == t)
		{
			int ch = c->ad_command & 7;
			uint16_t v = c->bus.read_adc ? (uint16_t)(c->bus.read_adc(c->bus.user, ch) & 0x3ff) : 0x3ff;
			c->ad_result = (uint16_t)((v << 6) | ch);
			c->ad_done = 0;
			irq(c, I80C196KB_INT_AD);
		}
		if (c->tx_busy)
		{
			if (c->tx_ti == t)
			{
				c->tx_ti = 0;
				c->sp_stat |= 0x20;
				irq(c, I80C196KB_INT_SERIAL);
				irq(c, I80C196KB_INT_TI);
				if (c->bus.serial_tx)
					c->bus.serial_tx(c->bus.user, c->tx_shift, c->tx_ninth);
			}
			if (c->tx_end == t)
			{
				c->tx_busy = false;
				if (c->tx_pending)
				{
					c->tx_pending = false;
					sp_tx_start(c);
				}
				else
					c->sp_stat |= 0x08;
			}
		}
		if (c->wdt_armed && c->wdt_clear + 0x10000 == t)
		{
			chip_reset(c);
			if (c->bus.reset_out)
				c->bus.reset_out(c->bus.user);
		}
		recalc(c);
	}
	c->states = now;
}

static inline void tick(i80c196kb_t *c, unsigned n)
{
	c->states += n;
	if (c->states >= c->next_event)
		service(c);
}

/* ------------------------------------------------------------------ */
/* the SFRs                                                           */
/* ------------------------------------------------------------------ */

static inline int window(const i80c196kb_t *c)
{
	switch (c->wsr & 0x7f)
	{
	case 15: return 15;
	case 14: return 14;
	default: return 0;
	}
}

static uint8_t port_read(i80c196kb_t *c, int port)
{
	uint8_t pins = c->bus.read_port ? c->bus.read_port(c->bus.user, port) : 0xff;
	switch (port)
	{
	case 0:
		return pins;
	case 1:
		return pins & (c->port1 | c->port_driven[1]);
	default:
	{
		uint8_t v = (uint8_t)((pins & 0x1e) | (pins & (c->port2 | c->port_driven[2]) & 0xc0));
		if ((c->ioc1 & 0x20) || (c->port2 & 0x01))
			v |= 0x01;
		if (pwm_out_at(c, c->states))
			v |= 0x20;
		return v;
	}
	}
}

/* one SFR byte as a read sees it, side effects included */
static uint8_t sfr_get(i80c196kb_t *c, uint8_t a)
{
	int w = window(c);
	switch (a)
	{
	case 0x00: case 0x01:
		return 0;
	case 0x08:
		return (uint8_t)c->psw;
	case 0x09:
		return c->int_pend;
	case 0x12:
		return c->int_pend1;
	case 0x13:
		return c->int_mask1;
	case 0x14:
		return c->wsr;
	default:
		break;
	}
	if (w == 15)
	{
		switch (a)
		{
		case 0x02: return c->ad_command;
		case 0x03: return c->hsi_mode;
		case 0x04: return (uint8_t)c->hso_time;
		case 0x05: return (uint8_t)(c->hso_time >> 8);
		case 0x06: return c->hso_command;
		case 0x07: return c->sbuf_tx;
		case 0x0a: return c->wdt_armed ? (uint8_t)((c->states - c->wdt_clear) >> 8) : 0;
		case 0x0b: return c->ioc2 | 0x80;
		case 0x0c: return (uint8_t)c->t2_capture;
		case 0x0d: return (uint8_t)(c->t2_capture >> 8);
		case 0x11: return c->sp_con;
		case 0x15: return c->ioc0 | 0x02;
		case 0x16: return c->ioc1;
		case 0x17: return c->pwm_control;
		default: return 0xff;
		}
	}
	if (w == 14)
	{
		if (a == 0x0c) return (uint8_t)c->t2_capture;
		if (a == 0x0d) return (uint8_t)(c->t2_capture >> 8);
		return 0xff;
	}
	switch (a)
	{
	case 0x02: return (uint8_t)c->ad_result;
	case 0x03: return (uint8_t)(c->ad_result >> 8);
	case 0x04:
	{
		uint8_t v = (uint8_t)c->hsi_time;
		hsi_pop(c);
		return v;
	}
	case 0x05: return (uint8_t)(c->hsi_time >> 8);
	case 0x06:
	{
		uint8_t st = 0;
		int p;
		for (p = 0; p < 4; p++)
		{
			if (c->hsi_status & (1u << p))
				st |= (uint8_t)(1u << (p * 2));
			if (c->pins & (1u << (I80C196KB_HSI0 + p)))
				st |= (uint8_t)(2u << (p * 2));
		}
		return st;
	}
	case 0x07: return c->sbuf_rx;
	case 0x0a: return (uint8_t)timer1_at(c, c->states);
	case 0x0b: return (uint8_t)(timer1_at(c, c->states) >> 8);
	case 0x0c: return (uint8_t)c->timer2;
	case 0x0d: return (uint8_t)(c->timer2 >> 8);
	case 0x0e: return port_read(c, 0);
	case 0x0f: return port_read(c, 1);
	case 0x10: return port_read(c, 2);
	case 0x11:
	{
		uint8_t v = c->sp_stat | 0x03;
		c->sp_stat &= 0x88;
		return v;
	}
	case 0x15:
		return (uint8_t)((c->ios0 & 0x3f) | (c->hso_held ? 0xc0 : 0) | (c->cam_used == 0xff ? 0x40 : 0));
	case 0x16:
	{
		uint8_t v = (uint8_t)((c->ios1 & 0x3f) | (c->hsi_held ? 0x80 : 0) | (c->hsi_count >= 6 ? 0x40 : 0));
		c->ios1 &= 0xc0;
		return v;
	}
	case 0x17:
	{
		uint8_t v = c->ios2;
		c->ios2 = 0;
		return v;
	}
	default:
		return 0xff;
	}
}

static uint8_t sfr_read8(i80c196kb_t *c, uint8_t a)
{
	uint8_t v = sfr_get(c, a);
	if (c->bus.sfr_read)
		v = c->bus.sfr_read(c->bus.user, a, v);
	return v;
}

static uint16_t sfr_read16(i80c196kb_t *c, uint8_t a)
{
	uint8_t lo, hi;
	if (a == 0x04 && window(c) == 0)
	{
		uint16_t v = c->hsi_time;
		hsi_pop(c);
		lo = (uint8_t)v;
		hi = (uint8_t)(v >> 8);
	}
	else
	{
		lo = sfr_get(c, a);
		hi = sfr_get(c, (uint8_t)(a + 1));
	}
	if (c->bus.sfr_read)
	{
		lo = c->bus.sfr_read(c->bus.user, a, lo);
		hi = c->bus.sfr_read(c->bus.user, (uint8_t)(a + 1), hi);
	}
	return (uint16_t)(lo | (hi << 8));
}

static void ioc2_write(i80c196kb_t *c, uint8_t v)
{
	uint8_t old = c->ioc2;
	c->ioc2 = v & 0x7f;
	if (v & 0x80)
	{
		c->cam_used = 0;
		hso_schedule_load(c);
	}
	if ((old ^ v) & 0x04)
	{
		pwm_apply(c, c->states);
		c->pwm_next = pwm_edge_after(c, c->states);
	}
}

static void hso_commit(i80c196kb_t *c)
{
	c->hso_held = true;
	c->hso_load = NEVER;
	hso_schedule_load(c);
}

static void t1_write(i80c196kb_t *c, uint16_t v)
{
	int i;
	c->t1_add = (uint16_t)(v - (uint16_t)t1_count(c, c->states));
	c->t1_ovf = t1_reach(c, t1_last(c), 0);
	for (i = 0; i < 8; i++)
		if ((c->cam_used & (1u << i)) && !(c->cam[i].command & 0x40))
			c->cam[i].due = t1_reach(c, t1_last(c), c->cam[i].time);
}

static void sfr_put(i80c196kb_t *c, uint8_t a, uint8_t v)
{
	int w = window(c);
	switch (a)
	{
	case 0x00: case 0x01:
		return;
	case 0x08:
		c->psw = (uint16_t)((c->psw & 0xff00) | v);
		return;
	case 0x09:
		c->int_pend = v;
		return;
	case 0x12:
		c->int_pend1 = v;
		return;
	case 0x13:
		c->int_mask1 = v;
		return;
	case 0x14:
		c->wsr = v;
		return;
	default:
		break;
	}
	if (w == 15)
	{
		switch (a)
		{
		case 0x02: c->ad_result = (uint16_t)((c->ad_result & 0xff00) | v); return;
		case 0x03: c->ad_result = (uint16_t)((c->ad_result & 0x00ff) | (v << 8)); return;
		case 0x04: c->hsi_time = (uint16_t)((c->hsi_time & 0xff00) | v); return;
		case 0x05: c->hsi_time = (uint16_t)((c->hsi_time & 0x00ff) | (v << 8)); return;
		case 0x06:
		{
			int p;
			c->hsi_status = 0;
			for (p = 0; p < 4; p++)
				if (v & (1u << (p * 2)))
					c->hsi_status |= (uint8_t)(1u << p);
			return;
		}
		case 0x07: c->sbuf_rx = v; return;
		case 0x0a: t1_write(c, (uint16_t)((timer1_at(c, c->states) & 0xff00) | v)); return;
		case 0x0b: t1_write(c, (uint16_t)((timer1_at(c, c->states) & 0x00ff) | (v << 8))); return;
		case 0x0c: c->t2_capture = (uint16_t)((c->t2_capture & 0xff00) | v); return;
		case 0x0d: c->t2_capture = (uint16_t)((c->t2_capture & 0x00ff) | (v << 8)); return;
		case 0x11: c->sp_stat = (uint8_t)((c->sp_stat & 0x1f) | (v & 0xe0)); return;
		case 0x15:
		{
			uint8_t pins = v & 0x3f;
			if (pins != (c->ios0 & 0x3f))
			{
				c->ios0 = (uint8_t)((c->ios0 & 0xc0) | pins);
				if (c->bus.hso)
					c->bus.hso(c->bus.user, pins);
			}
			return;
		}
		case 0x16: c->ios1 = (uint8_t)((c->ios1 & 0xc0) | (v & 0x3f)); return;
		case 0x17: c->ios2 = v; return;
		default: return;
		}
	}
	if (w == 14)
	{
		if (a == 0x0c) c->t2_capture = (uint16_t)((c->t2_capture & 0xff00) | v);
		if (a == 0x0d) c->t2_capture = (uint16_t)((c->t2_capture & 0x00ff) | (v << 8));
		return;
	}
	switch (a)
	{
	case 0x02:
		c->ad_command = v & 0x0f;
		if (v & 0x08)
			ad_start(c);
		break;
	case 0x03:
		c->hsi_mode = v;
		break;
	case 0x04:
		c->hso_time = (uint16_t)((c->hso_time & 0xff00) | v);
		break;
	case 0x05:
		c->hso_time = (uint16_t)((c->hso_time & 0x00ff) | (v << 8));
		hso_commit(c);
		break;
	case 0x06:
		c->hso_command = v;
		break;
	case 0x07:
		c->sbuf_tx = v;
		if (c->tx_busy)
			c->tx_pending = true;
		else
			sp_tx_start(c);
		c->sp_stat &= (uint8_t)~0x08;
		break;
	case 0x0a:
		if (c->wdt_last == 0x1e && v == 0xe1)
		{
			c->wdt_armed = true;
			c->wdt_clear = c->states;
		}
		c->wdt_last = v;
		return;
	case 0x0b:
		ioc2_write(c, v);
		break;
	case 0x0c:
		c->timer2 = (uint16_t)((c->timer2 & 0xff00) | v);
		t2_matched(c);
		break;
	case 0x0d:
		c->timer2 = (uint16_t)((c->timer2 & 0x00ff) | (v << 8));
		t2_matched(c);
		break;
	case 0x0e:
		if (c->baud_high)
			c->baud = (uint16_t)((c->baud & 0x00ff) | (v << 8));
		else
			c->baud = (uint16_t)((c->baud & 0xff00) | v);
		c->baud_high = !c->baud_high;
		break;
	case 0x0f:
		c->port1 = v;
		if (c->bus.write_port)
			c->bus.write_port(c->bus.user, 1, v);
		break;
	case 0x10:
		c->port2 = v;
		if (c->bus.write_port)
			c->bus.write_port(c->bus.user, 2, v);
		pwm_apply(c, c->states);
		break;
	case 0x11:
		if ((v & 3) != (c->sp_con & 3))
		{
			c->tx_busy = c->tx_pending = false;
			c->sp_stat |= 0x08;
		}
		c->sp_con = v & 0x1f;
		break;
	case 0x15:
		c->ioc0 = v & 0xfd;
		if (v & 0x02)
			t2_reset(c);
		break;
	case 0x16:
		c->ioc1 = v;
		pwm_apply(c, c->states);
		break;
	case 0x17:
		c->pwm_latch = pwm_value(c, c->states);
		c->pwm_control = v;
		c->pwm_written = c->states;
		break;
	default:
		break;
	}
	c->wdt_last = 0;
}

static void sfr_write8(i80c196kb_t *c, uint8_t a, uint8_t v)
{
	sfr_put(c, a, v);
	recalc(c);
}

static void sfr_write16(i80c196kb_t *c, uint8_t a, uint16_t v)
{
	if (a == 0x0a && window(c) == 15)
		t1_write(c, v);
	else if (a == 0x0c && window(c) == 0)
	{
		c->timer2 = v;
		t2_matched(c);
	}
	else
	{
		sfr_put(c, a, (uint8_t)v);
		sfr_put(c, (uint8_t)(a + 1), (uint8_t)(v >> 8));
	}
	recalc(c);
}

uint8_t i80c196kb_sfr_read(i80c196kb_t *c, uint8_t a)
{
	return rr8(c, a);
}

void i80c196kb_sfr_write(i80c196kb_t *c, uint8_t a, uint8_t v)
{
	rw8(c, a, v);
}

/* ------------------------------------------------------------------ */
/* pins                                                               */
/* ------------------------------------------------------------------ */

void i80c196kb_set_hsi(i80c196kb_t *c, uint8_t levels)
{
	if (c->states >= c->next_event)
		service(c);
	hsi_levels(c, levels & 0x0f, c->states);
	recalc(c);
}

void i80c196kb_set_pin(i80c196kb_t *c, int pin, bool level)
{
	uint16_t m = (uint16_t)(1u << pin);
	bool old = (c->pins & m) != 0;
	if (pin >= I80C196KB_HSI0 && pin <= I80C196KB_HSI3)
	{
		uint8_t l = (uint8_t)((c->pins >> I80C196KB_HSI0) & 0x0f);
		l = level ? (uint8_t)(l | (1u << (pin - I80C196KB_HSI0))) : (uint8_t)(l & ~(1u << (pin - I80C196KB_HSI0)));
		i80c196kb_set_hsi(c, l);
		return;
	}
	if (old == level)
		return;
	if (c->states >= c->next_event)
		service(c);
	c->pins = level ? (uint16_t)(c->pins | m) : (uint16_t)(c->pins & ~m);
	switch (pin)
	{
	case I80C196KB_EXTINT:
		if (level)
		{
			irq(c, I80C196KB_INT_EXTINT1);
			if (!(c->ioc1 & 0x02))
				irq(c, I80C196KB_INT_EXTINT);
			c->powerdown = false;
		}
		break;
	case I80C196KB_ACH7:
		if (level && (c->ioc1 & 0x02))
		{
			irq(c, I80C196KB_INT_EXTINT);
			c->powerdown = false;
		}
		break;
	case I80C196KB_NMI:
		if (level)
		{
			irq(c, I80C196KB_INT_NMI);
			c->powerdown = false;
		}
		break;
	case I80C196KB_T2CLK:
		if (!(c->ioc0 & 0x80))
			t2_clock(c);
		break;
	case I80C196KB_T2RST:
		if (level && (c->ioc0 & 0x28) == 0x08)
			t2_reset(c);
		break;
	case I80C196KB_T2CAP:
		if (level)
		{
			c->t2_capture = c->timer2;
			irq(c, I80C196KB_INT_T2CAP);
		}
		break;
	default:
		break;
	}
	recalc(c);
}

void i80c196kb_pwm_to_hsi(i80c196kb_t *c, uint8_t hsi_pins)
{
	c->pwm_hsi = hsi_pins & 0x0f;
	if (c->pwm_hsi)
	{
		pwm_apply(c, c->states);
		c->pwm_next = pwm_edge_after(c, c->states);
	}
	recalc(c);
}

void i80c196kb_serial_rx(i80c196kb_t *c, uint8_t data, bool ninth)
{
	if (!(c->sp_con & 0x08) || !(c->sp_con & 3))
		return;
	if ((c->sp_con & 3) == 2 && !ninth)
		return;
	if (c->sp_stat & 0x40)
		c->sp_stat |= 0x04;
	c->sbuf_rx = data;
	if (c->sp_con & 0x04)
	{
		if ((__builtin_popcount(data) & 1) != ninth)
			c->sp_stat |= 0x80;
		else
			c->sp_stat &= 0x7f;
	}
	else if (ninth)
		c->sp_stat |= 0x80;
	else
		c->sp_stat &= 0x7f;
	c->sp_stat |= 0x40;
	irq(c, I80C196KB_INT_SERIAL);
	irq(c, I80C196KB_INT_RI);
}

/* ------------------------------------------------------------------ */
/* interrupts and reset                                               */
/* ------------------------------------------------------------------ */

/* the source the controller would take now, or -1 */
static int irq_select(const i80c196kb_t *c)
{
	unsigned p1 = c->int_pend1, p0;
	if (p1 & 0x80)
		return I80C196KB_INT_NMI;
	if (!(c->psw & F_I))
		return -1;
	p1 &= c->int_mask1 & 0x7f;
	if (p1)
		return 8 + 31 - __builtin_clz(p1);
	p0 = c->int_pend & (c->psw & 0xff);
	if (p0)
		return 31 - __builtin_clz(p0);
	return -1;
}

static int take_interrupt(i80c196kb_t *c, int source)
{
	uint16_t vec = (uint16_t)(source < 8 ? 0x2000 + 2 * source : 0x2030 + 2 * (source - 8));
	int ext = ext_stack(c);
	if (source < 8)
		c->int_pend &= (uint8_t)~(1u << source);
	else
		c->int_pend1 &= (uint8_t)~(1u << (source - 8));
	push16(c, c->pc);
	c->pc = mr16(c, vec);
	c->no_irq = true;
	c->idle = false;
	return ext ? 18 : 16;
}

int i80c196kb_interrupt(i80c196kb_t *c, int source)
{
	int n = take_interrupt(c, source);
	tick(c, (unsigned)n);
	return n;
}

static void chip_reset(i80c196kb_t *c)
{
	c->pc = 0x2080;
	c->psw = 0;
	c->wsr = 0;
	c->int_pend = c->int_pend1 = c->int_mask1 = 0;
	c->no_irq = false;
	c->idle = c->powerdown = false;

	c->t1_origin = c->states;
	c->t1_add = 0;
	c->t1_ovf = c->states + ((uint64_t)0x10000 << 3);
	c->timer2 = 0;
	c->t2_capture = 0;
	c->ioc0 = 0;
	c->ioc1 = 0x21;
	c->ioc2 = 0;
	c->ios0 = c->ios1 = c->ios2 = 0;

	c->hsi_mode = 0xff;
	c->hsi_status = 0;
	c->hsi_time = 0;
	c->hsi_held = false;
	c->hsi_count = 0;
	memset(c->hsi_fifo_time, 0, sizeof(c->hsi_fifo_time));
	memset(c->hsi_fifo_bits, 0, sizeof(c->hsi_fifo_bits));
	memset(c->hsi_div, 0, sizeof(c->hsi_div));

	c->hso_command = 0;
	c->hso_time = 0;
	c->hso_held = false;
	c->hso_load = NEVER;
	memset(c->cam, 0, sizeof(c->cam));
	c->cam_used = 0;

	c->pwm_control = c->pwm_latch = 0;
	c->pwm_written = c->states;
	c->pwm_next = pwm_edge_after(c, c->states);

	c->ad_command = 0;
	c->ad_result = 0x7ff0;
	c->ad_done = 0;

	c->sp_con = 0x0b;
	c->sp_stat = 0x08;
	c->sbuf_rx = c->sbuf_tx = 0;
	c->baud = 0;
	c->baud_high = false;
	c->tx_busy = c->tx_pending = false;
	c->tx_ti = c->tx_end = 0;

	c->wdt_last = 0;
	c->wdt_armed = false;
	c->wdt_clear = 0;

	c->port1 = 0xff;
	c->port2 = 0xc1;
	if (c->bus.write_port)
	{
		c->bus.write_port(c->bus.user, 1, c->port1);
		c->bus.write_port(c->bus.user, 2, c->port2);
	}
	if (c->bus.hso)
		c->bus.hso(c->bus.user, 0);

	c->ccr = mr8(c, 0x2018);
	pwm_apply(c, c->states);
	recalc(c);
}

void i80c196kb_reset(i80c196kb_t *c)
{
	chip_reset(c);
}

void i80c196kb_init(i80c196kb_t *c, const i80c196kb_bus_t *bus)
{
	memset(c, 0, sizeof(*c));
	c->bus = *bus;
	c->hso_load = NEVER;
	c->next_event = NEVER;
}

void i80c196kb_map_fetch(i80c196kb_t *c, uint16_t base, uint32_t size, const uint8_t *data)
{
	uint32_t i;
	for (i = 0; i < size >> 8 && (base >> 8) + i < I80C196KB_PAGES; i++)
		c->fetch_page[(base >> 8) + i] = data + (i << 8);
}

void i80c196kb_map_data(i80c196kb_t *c, uint16_t base, uint32_t size, uint8_t *data, bool writable)
{
	uint32_t i;
	for (i = 0; i < size >> 8 && (base >> 8) + i < I80C196KB_PAGES; i++)
	{
		uint32_t p = (base >> 8) + i;
		if (!p)
			continue;
		c->read_page[p] = data + (i << 8);
		c->write_page[p] = writable ? data + (i << 8) : NULL;
	}
}

void i80c196kb_unmap(i80c196kb_t *c, uint16_t base, uint32_t size)
{
	uint32_t i;
	for (i = 0; i < size >> 8 && (base >> 8) + i < I80C196KB_PAGES; i++)
	{
		uint32_t p = (base >> 8) + i;
		c->fetch_page[p] = NULL;
		c->read_page[p] = NULL;
		c->write_page[p] = NULL;
	}
}

/* ------------------------------------------------------------------ */
/* the instructions                                                   */
/* ------------------------------------------------------------------ */

static int jump_if(i80c196kb_t *c, int cond, int8_t d, int nt, int t)
{
	if (cond)
	{
		c->pc = (uint16_t)(c->pc + d);
		return t;
	}
	return nt;
}

static int cond_true(i80c196kb_t *c, uint8_t op)
{
	uint16_t f = c->psw;
	int r;
	switch (op & 7)
	{
	case 0: r = (f & F_ST) != 0; break;
	case 1: r = (f & F_C) && !(f & F_Z); break;
	case 2: r = (f & (F_N | F_Z)) != 0; break;
	case 3: r = (f & F_C) != 0; break;
	case 4: r = (f & F_VT) != 0; c->psw &= (uint16_t)~F_VT; break;
	case 5: r = (f & F_V) != 0; break;
	case 6: r = (f & F_N) != 0; break;
	default: r = (f & F_Z) != 0; break;
	}
	return (op & 8) ? r : !r;
}

static int mul_div(i80c196kb_t *c, uint8_t op, int sgn)
{
	ea_t e;
	int aa = op & 3;
	switch (op & 0xfc)
	{
	case 0x4c: /* MUL(U) 3 */
	case 0x6c: /* MUL(U) 2 */
	{
		uint16_t a = src16(c, aa, &e);
		uint8_t b = (op & 0x20) ? 0 : fetch8(c);
		uint8_t d = fetch8(c) & 0xfc;
		uint16_t x = (op & 0x20) ? rr16(c, d) : rr16(c, b);
		uint32_t r = sgn ? (uint32_t)((int32_t)(int16_t)x * (int16_t)a) : (uint32_t)x * a;
		rw32(c, d, r);
		post(c, &e, 2);
		return tm_md(sgn ? 16 : 14, &e, 0);
	}
	case 0x5c: /* MUL(U)B 3 */
	case 0x7c: /* MUL(U)B 2 */
	{
		uint8_t a = src8(c, aa, &e);
		uint8_t b = (op & 0x20) ? 0 : fetch8(c);
		uint8_t d = fetch8(c) & 0xfe;
		uint8_t x = (op & 0x20) ? rr8(c, d) : rr8(c, b);
		uint16_t r = sgn ? (uint16_t)((int16_t)(int8_t)x * (int8_t)a) : (uint16_t)(x * a);
		rw16(c, d, r);
		post(c, &e, 1);
		return tm_md(sgn ? 12 : 10, &e, 1);
	}
	case 0x8c: /* DIV(U) */
	{
		uint16_t a = src16(c, aa, &e);
		uint8_t d = fetch8(c) & 0xfc;
		c->psw &= (uint16_t)~F_V;
		if (!a)
			c->psw |= F_V | F_VT;
		else
		{
			uint32_t n = rr32(c, d);
			uint16_t q, r;
			int ov;
			if (sgn)
			{
				int64_t qq = (int64_t)(int32_t)n / (int16_t)a;
				int64_t rq = (int64_t)(int32_t)n % (int16_t)a;
				ov = qq > 32767 || qq < -32767;
				q = (uint16_t)qq;
				r = (uint16_t)rq;
			}
			else
			{
				uint32_t qq = n / a;
				ov = qq > 0xffff;
				q = (uint16_t)qq;
				r = (uint16_t)(n % a);
			}
			if (ov)
				c->psw |= F_V | F_VT;
			rw32(c, d, q | ((uint32_t)r << 16));
		}
		post(c, &e, 2);
		return tm_md(sgn ? 26 : 24, &e, 0);
	}
	default: /* DIV(U)B */
	{
		uint8_t a = src8(c, aa, &e);
		uint8_t d = fetch8(c) & 0xfe;
		c->psw &= (uint16_t)~F_V;
		if (!a)
			c->psw |= F_V | F_VT;
		else
		{
			uint16_t n = rr16(c, d);
			uint8_t q, r;
			int ov;
			if (sgn)
			{
				int32_t qq = (int16_t)n / (int8_t)a;
				int32_t rq = (int16_t)n % (int8_t)a;
				ov = qq > 127 || qq < -127;
				q = (uint8_t)qq;
				r = (uint8_t)rq;
			}
			else
			{
				uint32_t qq = n / a;
				ov = qq > 0xff;
				q = (uint8_t)qq;
				r = (uint8_t)(n % a);
			}
			if (ov)
				c->psw |= F_V | F_VT;
			rw16(c, d, (uint16_t)(q | (r << 8)));
		}
		post(c, &e, 1);
		return tm_md(sgn ? 18 : 16, &e, 1);
	}
	}
}

static int unimplemented(i80c196kb_t *c)
{
	int ext = ext_stack(c);
	push16(c, c->pc);
	c->pc = mr16(c, 0x2012);
	c->no_irq = true;
	return ext ? 18 : 16;
}

static int exec(i80c196kb_t *c)
{
	uint8_t op = fetch8(c);
	ea_t e;
	int aa = op & 3;

	switch (op)
	{
	case 0x00: /* SKIP */
		fetch8(c);
		return 3;

	case 0x01: { uint8_t d = fetch8(c) & 0xfe; rw16(c, d, 0); c->psw = (uint16_t)((c->psw & ~(F_N | F_C | F_V)) | F_Z); return 3; }
	case 0x11: { uint8_t d = fetch8(c); rw8(c, d, 0); c->psw = (uint16_t)((c->psw & ~(F_N | F_C | F_V)) | F_Z); return 3; }
	case 0x02: { uint8_t d = fetch8(c) & 0xfe; uint16_t r = (uint16_t)~rr16(c, d); flags_nz(c, r, 0x8000); rw16(c, d, r); return 3; }
	case 0x12: { uint8_t d = fetch8(c); uint8_t r = (uint8_t)~rr8(c, d); flags_nz(c, r, 0x80); rw8(c, d, r); return 3; }
	case 0x03: { uint8_t d = fetch8(c) & 0xfe; rw16(c, d, (uint16_t)do_sub(c, 0, rr16(c, d), 0, 16, 0)); return 3; }
	case 0x13: { uint8_t d = fetch8(c); rw8(c, d, (uint8_t)do_sub(c, 0, rr8(c, d), 0, 8, 0)); return 3; }
	case 0x05: { uint8_t d = fetch8(c) & 0xfe; rw16(c, d, (uint16_t)do_sub(c, rr16(c, d), 1, 0, 16, 0)); return 3; }
	case 0x15: { uint8_t d = fetch8(c); rw8(c, d, (uint8_t)do_sub(c, rr8(c, d), 1, 0, 8, 0)); return 3; }
	case 0x07: { uint8_t d = fetch8(c) & 0xfe; rw16(c, d, (uint16_t)do_add(c, rr16(c, d), 1, 0, 16, 0)); return 3; }
	case 0x17: { uint8_t d = fetch8(c); rw8(c, d, (uint8_t)do_add(c, rr8(c, d), 1, 0, 8, 0)); return 3; }
	case 0x06: /* EXT */
	{
		uint8_t d = fetch8(c) & 0xfc;
		uint32_t r = (uint32_t)(int32_t)(int16_t)rr16(c, d);
		flags_nz(c, r, 0x80000000u);
		rw16(c, (uint8_t)(d + 2), (uint16_t)(r >> 16));
		return 4;
	}
	case 0x16: /* EXTB */
	{
		uint8_t d = fetch8(c) & 0xfe;
		uint16_t r = (uint16_t)(int16_t)(int8_t)rr8(c, d);
		flags_nz(c, r, 0x8000);
		rw16(c, d, r);
		return 4;
	}

	case 0x04: /* XCH direct */
	case 0x0b: /* XCH indexed */
	{
		uint8_t d;
		uint16_t a, b;
		dst_ea(c, op == 0x04 ? 0 : 3, &e);
		d = fetch8(c) & 0xfe;
		if (e.mode == M_DIR)
			e.addr &= 0xfe;
		a = ea_read16(c, &e);
		b = rr16(c, d);
		ea_write16(c, &e, b);
		rw16(c, d, a);
		return tm(T_XCH, &e);
	}
	case 0x14:
	case 0x1b:
	{
		uint8_t d, a, b;
		dst_ea(c, op == 0x14 ? 0 : 3, &e);
		d = fetch8(c);
		a = ea_read8(c, &e);
		b = rr8(c, d);
		ea_write8(c, &e, b);
		rw8(c, d, a);
		return tm(T_XCH, &e);
	}

	case 0x08: case 0x09: case 0x0a: case 0x18: case 0x19: case 0x1a:
	case 0x0c: case 0x0d: case 0x0e:
	{
		uint8_t n = fetch8(c);
		uint8_t d = fetch8(c);
		int kind = (op & 3) == 0 ? SH_RIGHT : (op & 3) == 1 ? SH_LEFT : SH_ARITH;
		int count = n < 16 ? n : rr8(c, n) & 0x1f;
		if (op >= 0x0c && op <= 0x0e)
		{
			d &= 0xfc;
			rw32(c, d, do_shift(c, rr32(c, d), 32, count, kind));
			return shift_states(7, count);
		}
		if (op & 0x10)
			rw8(c, d, (uint8_t)do_shift(c, rr8(c, d), 8, count, kind));
		else
		{
			d &= 0xfe;
			rw16(c, d, (uint16_t)do_shift(c, rr16(c, d), 16, count, kind));
		}
		return shift_states(6, count);
	}
	case 0x0f: /* NORML */
	{
		uint8_t b = fetch8(c);
		uint8_t d = fetch8(c) & 0xfc;
		uint32_t v = rr32(c, d);
		int n = 0;
		while (n < 31 && !(v & 0x80000000u))
		{
			v <<= 1;
			n++;
		}
		c->psw &= (uint16_t)~(F_Z | F_N | F_C);
		if (!v)
			c->psw |= F_Z;
		if (v & 0x80000000u)
			c->psw |= F_N;
		rw8(c, b, (uint8_t)n);
		rw32(c, d, v);
		return n ? 8 + n : 9;
	}

	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
	case 0x28: case 0x29: case 0x2a: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
	{
		int16_t d = (int16_t)((((op & 7) << 8) | fetch8(c)) << 5) >> 5;
		if (op & 8)
		{
			int ext = ext_stack(c);
			push16(c, c->pc);
			c->pc = (uint16_t)(c->pc + d);
			return ext ? 13 : 11;
		}
		c->pc = (uint16_t)(c->pc + d);
		return 7;
	}

	case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
	case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3e: case 0x3f:
	{
		uint8_t r = fetch8(c);
		int8_t d = (int8_t)fetch8(c);
		int bit = (rr8(c, r) >> (op & 7)) & 1;
		return jump_if(c, (op & 8) ? bit : !bit, d, 5, 9);
	}

	case 0x40: case 0x41: case 0x42: case 0x43:
	case 0x44: case 0x45: case 0x46: case 0x47:
	case 0x48: case 0x49: case 0x4a: case 0x4b:
	{
		uint16_t a = src16(c, aa, &e);
		uint8_t b = fetch8(c);
		uint8_t d = fetch8(c);
		uint16_t x = rr16(c, b);
		rw16(c, d, (uint16_t)alu(c, (op >> 2) & 3, x, a, 16));
		post(c, &e, 2);
		return tm(T_ALU3, &e);
	}
	case 0x50: case 0x51: case 0x52: case 0x53:
	case 0x54: case 0x55: case 0x56: case 0x57:
	case 0x58: case 0x59: case 0x5a: case 0x5b:
	{
		uint8_t a = src8(c, aa, &e);
		uint8_t b = fetch8(c);
		uint8_t d = fetch8(c);
		uint8_t x = rr8(c, b);
		rw8(c, d, (uint8_t)alu(c, (op >> 2) & 3, x, a, 8));
		post(c, &e, 1);
		return e.mode == M_IMM ? 5 : tm(T_ALU3, &e);
	}

	case 0x60: case 0x61: case 0x62: case 0x63:
	case 0x64: case 0x65: case 0x66: case 0x67:
	case 0x68: case 0x69: case 0x6a: case 0x6b:
	case 0x80: case 0x81: case 0x82: case 0x83:
	case 0x84: case 0x85: case 0x86: case 0x87:
	case 0x88: case 0x89: case 0x8a: case 0x8b:
	case 0xa4: case 0xa5: case 0xa6: case 0xa7:
	case 0xa8: case 0xa9: case 0xaa: case 0xab:
	{
		static const uint8_t ops[] = { L_AND, L_ADD, L_SUB, 0, 0, 0, 0, 0, L_OR, L_XOR, L_CMP, 0, 0, 0, 0, 0, 0, L_ADDC, L_SUBC };
		int l = ops[((op - 0x60) >> 2) & 0x1f];
		uint16_t a = src16(c, aa, &e);
		uint8_t d = fetch8(c);
		uint16_t r = (uint16_t)alu(c, l, rr16(c, d), a, 16);
		if (l != L_CMP)
			rw16(c, d, r);
		post(c, &e, 2);
		return tm(T_ALU2, &e);
	}
	case 0x70: case 0x71: case 0x72: case 0x73:
	case 0x74: case 0x75: case 0x76: case 0x77:
	case 0x78: case 0x79: case 0x7a: case 0x7b:
	case 0x90: case 0x91: case 0x92: case 0x93:
	case 0x94: case 0x95: case 0x96: case 0x97:
	case 0x98: case 0x99: case 0x9a: case 0x9b:
	case 0xb4: case 0xb5: case 0xb6: case 0xb7:
	case 0xb8: case 0xb9: case 0xba: case 0xbb:
	{
		static const uint8_t ops[] = { L_AND, L_ADD, L_SUB, 0, 0, 0, 0, 0, L_OR, L_XOR, L_CMP, 0, 0, 0, 0, 0, 0, L_ADDC, L_SUBC };
		int l = ops[((op - 0x70) >> 2) & 0x1f];
		uint8_t a = src8(c, aa, &e);
		uint8_t d = fetch8(c);
		uint8_t r = (uint8_t)alu(c, l, rr8(c, d), a, 8);
		if (l != L_CMP)
			rw8(c, d, r);
		post(c, &e, 1);
		return e.mode == M_IMM ? 4 : tm(T_ALU2, &e);
	}

	case 0x4c: case 0x4d: case 0x4e: case 0x4f:
	case 0x5c: case 0x5d: case 0x5e: case 0x5f:
	case 0x6c: case 0x6d: case 0x6e: case 0x6f:
	case 0x7c: case 0x7d: case 0x7e: case 0x7f:
	case 0x8c: case 0x8d: case 0x8e: case 0x8f:
	case 0x9c: case 0x9d: case 0x9e: case 0x9f:
		return mul_div(c, op, 0);

	case 0xa0: case 0xa1: case 0xa2: case 0xa3: /* LD */
	{
		uint16_t a = src16(c, aa, &e);
		uint8_t d = fetch8(c);
		rw16(c, d, a);
		post(c, &e, 2);
		return tm(T_LD, &e);
	}
	case 0xb0: case 0xb1: case 0xb2: case 0xb3: /* LDB */
	{
		uint8_t a = src8(c, aa, &e);
		uint8_t d = fetch8(c);
		rw8(c, d, a);
		post(c, &e, 1);
		return e.mode == M_IMM ? 4 : tm(T_LD, &e);
	}
	case 0xac: case 0xad: case 0xae: case 0xaf: /* LDBZE */
	case 0xbc: case 0xbd: case 0xbe: case 0xbf: /* LDBSE */
	{
		uint8_t a = src8(c, aa, &e);
		uint8_t d = fetch8(c);
		rw16(c, d, (op & 0x10) ? (uint16_t)(int16_t)(int8_t)a : a);
		post(c, &e, 1);
		return e.mode == M_IMM ? 4 : tm(T_LD, &e);
	}

	case 0xc0: case 0xc2: case 0xc3: /* ST */
	{
		uint8_t s;
		dst_ea(c, aa, &e);
		s = fetch8(c);
		ea_write16(c, &e, rr16(c, s));
		post(c, &e, 2);
		return tm(T_ST, &e);
	}
	case 0xc4: case 0xc6: case 0xc7: /* STB */
	{
		uint8_t s;
		dst_ea(c, aa, &e);
		s = fetch8(c);
		ea_write8(c, &e, rr8(c, s));
		post(c, &e, 1);
		return tm(T_ST, &e);
	}

	case 0xc1: /* BMOV */
	{
		uint8_t n = fetch8(c);
		uint8_t p = fetch8(c) & 0xfe;
		uint16_t cnt = rr16(c, n);
		uint16_t src = rr16(c, p), dst = rr16(c, (uint8_t)(p + 2));
		unsigned st = 6;
		uint16_t i;
		for (i = 0; i < cnt; i++)
		{
			int ext = (src >= 0x100) + (dst >= 0x100);
			mw16(c, dst, mr16(c, src));
			src = (uint16_t)(src + 2);
			dst = (uint16_t)(dst + 2);
			st += ext == 0 ? 8 : ext == 1 ? 11 : 14;
		}
		rw16(c, p, src);
		rw16(c, (uint8_t)(p + 2), dst);
		return (int)st;
	}
	case 0xc5: /* CMPL */
	{
		uint8_t a = fetch8(c) & 0xfe;
		uint8_t d = fetch8(c) & 0xfe;
		do_sub(c, rr32(c, d), rr32(c, a), 0, 32, 0);
		return 7;
	}

	case 0xc8: case 0xc9: case 0xca: case 0xcb: /* PUSH */
	{
		uint16_t v = 0, sp;
		int ext = ext_stack(c);
		if (aa == 1)
		{
			e.mode = M_IMM;
			e.ext = false;
			v = fetch16(c);
		}
		else
			dst_ea(c, aa, &e);
		sp = (uint16_t)(sp_get(c) - 2);
		sp_set(c, sp);
		if (aa != 1)
			v = ea_read16(c, &e);
		mw16(c, sp, v);
		post(c, &e, 2);
		return tm(T_PUSH, &e) + (ext ? 2 : 0);
	}
	case 0xcc: case 0xce: case 0xcf: /* POP */
	{
		uint16_t v;
		int ext = ext_stack(c);
		dst_ea(c, aa, &e);
		v = pop16(c);
		if (e.mode != M_DIR && e.ptr == SP)
			e.addr = (uint16_t)(e.addr + 2);
		e.ext = e.mode != M_DIR && e.addr >= 0x100;
		ea_write16(c, &e, v);
		post(c, &e, 2);
		return tm(T_POP, &e) + (ext ? 3 : 0);
	}

	case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
	case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
	{
		int8_t d = (int8_t)fetch8(c);
		return jump_if(c, cond_true(c, op), d, 4, 8);
	}

	case 0xe0: /* DJNZ */
	{
		uint8_t r = fetch8(c);
		int8_t d = (int8_t)fetch8(c);
		uint8_t v = (uint8_t)(rr8(c, r) - 1);
		rw8(c, r, v);
		return jump_if(c, v != 0, d, 5, 9);
	}
	case 0xe1: /* DJNZW */
	{
		uint8_t r = fetch8(c);
		int8_t d = (int8_t)fetch8(c);
		uint16_t v = (uint16_t)(rr16(c, r) - 1);
		rw16(c, r, v);
		return jump_if(c, v != 0, d, 5, 9);
	}
	case 0xe3: /* BR [] */
	{
		uint8_t r = fetch8(c) & 0xfe;
		c->pc = rr16(c, r);
		return 7;
	}
	case 0xe7: /* LJMP */
	{
		uint16_t d = fetch16(c);
		c->pc = (uint16_t)(c->pc + d);
		return 7;
	}
	case 0xef: /* LCALL */
	{
		uint16_t d = fetch16(c);
		int ext = ext_stack(c);
		push16(c, c->pc);
		c->pc = (uint16_t)(c->pc + d);
		return ext ? 13 : 11;
	}
	case 0xf0: /* RET */
	{
		int ext = ext_stack(c);
		c->pc = pop16(c);
		return ext ? 14 : 11;
	}
	case 0xf2: /* PUSHF */
	{
		int ext = ext_stack(c);
		push16(c, c->psw);
		c->psw = 0;
		c->no_irq = true;
		return ext ? 8 : 6;
	}
	case 0xf3: /* POPF */
	{
		int ext = ext_stack(c);
		c->psw = pop16(c);
		c->no_irq = true;
		return ext ? 10 : 7;
	}
	case 0xf4: /* PUSHA */
	{
		int ext = ext_stack(c);
		push16(c, c->psw);
		c->psw = 0;
		push16(c, (uint16_t)(c->int_mask1 | (c->wsr << 8)));
		c->int_mask1 = 0;
		c->no_irq = true;
		return ext ? 18 : 12;
	}
	case 0xf5: /* POPA */
	{
		int ext = ext_stack(c);
		uint16_t v = pop16(c);
		c->int_mask1 = (uint8_t)v;
		c->wsr = (uint8_t)(v >> 8);
		c->psw = pop16(c);
		c->no_irq = true;
		return ext ? 18 : 12;
	}
	case 0xf6: /* IDLPD */
	{
		uint8_t key = fetch8(c);
		if (key == 1)
		{
			c->idle = true;
			return 8;
		}
		if (key == 2 && (c->ccr & 1))
		{
			c->powerdown = true;
			return 8;
		}
		chip_reset(c);
		if (c->bus.reset_out)
			c->bus.reset_out(c->bus.user);
		return 25;
	}
	case 0xf7: /* TRAP */
	{
		int ext = ext_stack(c);
		push16(c, c->pc);
		c->pc = mr16(c, 0x2010);
		c->no_irq = true;
		return ext ? 18 : 16;
	}
	case 0xf8: c->psw &= (uint16_t)~F_C; return 2;
	case 0xf9: c->psw |= F_C; return 2;
	case 0xfa: c->psw &= (uint16_t)~F_I; c->no_irq = true; return 2;
	case 0xfb: c->psw |= F_I; c->no_irq = true; return 2;
	case 0xfc: c->psw &= (uint16_t)~F_VT; return 2;
	case 0xfd: return 2;
	case 0xfe: /* the signed prefix */
	{
		uint8_t op2 = fetch8(c);
		while (op2 == 0xfe)
			op2 = fetch8(c);
		if ((op2 & 0x0c) == 0x0c && op2 >= 0x4c && op2 <= 0x9f)
			return mul_div(c, op2, 1);
		c->pc--;
		return exec(c);
	}
	case 0xff: /* RST */
		chip_reset(c);
		if (c->bus.reset_out)
			c->bus.reset_out(c->bus.user);
		return 15;

	default:
		return unimplemented(c);
	}
}

/* ------------------------------------------------------------------ */
/* running                                                            */
/* ------------------------------------------------------------------ */

/* time passes outside the chip: everything it schedules moves with it */
static void time_shift(i80c196kb_t *c, unsigned n)
{
	int i;
	c->states += n;
	c->t1_origin += n;
	c->t1_ovf += n;
	for (i = 0; i < 8; i++)
		if (c->cam[i].due != NEVER)
			c->cam[i].due += n;
	if (c->hso_load != NEVER)
		c->hso_load += n;
	c->pwm_next += n;
	c->pwm_written += n;
	if (c->ad_done)
		c->ad_done += n;
	if (c->tx_ti)
		c->tx_ti += n;
	if (c->tx_end)
		c->tx_end += n;
	c->wdt_clear += n;
	recalc(c);
}

int i80c196kb_step(i80c196kb_t *c)
{
	int n;

	if (c->powerdown)
	{
		time_shift(c, 64);
		return 64;
	}

	if (!c->no_irq)
	{
		int src = irq_select(c);
		if (src >= 0)
		{
			n = take_interrupt(c, src);
			tick(c, (unsigned)n);
			return n;
		}
	}

	if (c->idle)
	{
		uint64_t to = c->next_event;
		if ((c->int_pend & (c->psw & 0xff)) || (c->int_pend1 & (c->int_mask1 | 0x80)))
		{
			c->idle = false;
			return i80c196kb_step(c);
		}
		n = to > c->states && to - c->states < 64 ? (int)(to - c->states) : 64;
		tick(c, (unsigned)n);
		return n;
	}

	c->no_irq = false;
	n = exec(c);
	tick(c, (unsigned)n);
	return n;
}

int i80c196kb_run(i80c196kb_t *c, int states)
{
	int ran = 0;
	while (ran < states)
		ran += i80c196kb_step(c);
	return ran;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	i80c196kb_t *c = user;
	recalc(c);
	return true;
}

void i80c196kb_state(i80c196kb_t *c, state_registry_t *reg)
{
	state_var(reg, 1, c->pc);
	state_var(reg, 2, c->psw);
	state_array(reg, 3, c->reg);
	state_var(reg, 4, c->wsr);
	state_var(reg, 5, c->ccr);
	state_var(reg, 6, c->int_pend);
	state_var(reg, 7, c->int_pend1);
	state_var(reg, 8, c->int_mask1);
	state_bool(reg, 9, c->no_irq);
	state_bool(reg, 10, c->idle);
	state_bool(reg, 11, c->powerdown);
	state_var(reg, 12, c->pins);
	state_var(reg, 13, c->t1_origin);
	state_var(reg, 14, c->t1_add);
	state_var(reg, 15, c->t1_ovf);
	state_var(reg, 16, c->timer2);
	state_var(reg, 17, c->t2_capture);
	state_var(reg, 18, c->ioc0);
	state_var(reg, 19, c->ioc1);
	state_var(reg, 20, c->ioc2);
	state_var(reg, 21, c->ios0);
	state_var(reg, 22, c->ios1);
	state_var(reg, 23, c->ios2);
	state_var(reg, 24, c->hsi_mode);
	state_var(reg, 25, c->hsi_status);
	state_var(reg, 26, c->hsi_time);
	state_bool(reg, 27, c->hsi_held);
	state_var(reg, 28, c->hsi_count);
	state_array(reg, 29, c->hsi_fifo_time);
	state_array(reg, 30, c->hsi_fifo_bits);
	state_array(reg, 31, c->hsi_div);
	state_var(reg, 32, c->hso_command);
	state_var(reg, 33, c->hso_time);
	state_bool(reg, 34, c->hso_held);
	state_var(reg, 35, c->hso_load);
	state_field(reg, 36, c->cam, 8, command);
	state_field(reg, 37, c->cam, 8, time);
	state_field(reg, 38, c->cam, 8, due);
	state_var(reg, 39, c->cam_used);
	state_var(reg, 40, c->pwm_control);
	state_var(reg, 41, c->pwm_latch);
	state_var(reg, 42, c->pwm_written);
	state_var(reg, 43, c->pwm_hsi);
	state_var(reg, 44, c->pwm_next);
	state_var(reg, 45, c->ad_command);
	state_var(reg, 46, c->ad_result);
	state_var(reg, 47, c->ad_done);
	state_var(reg, 48, c->sp_con);
	state_var(reg, 49, c->sp_stat);
	state_var(reg, 50, c->sbuf_rx);
	state_var(reg, 51, c->sbuf_tx);
	state_var(reg, 52, c->baud);
	state_bool(reg, 53, c->baud_high);
	state_var(reg, 54, c->tx_shift);
	state_bool(reg, 55, c->tx_ninth);
	state_bool(reg, 56, c->tx_busy);
	state_bool(reg, 57, c->tx_pending);
	state_var(reg, 58, c->tx_ti);
	state_var(reg, 59, c->tx_end);
	state_var(reg, 60, c->wdt_last);
	state_bool(reg, 61, c->wdt_armed);
	state_var(reg, 62, c->wdt_clear);
	state_var(reg, 63, c->port1);
	state_var(reg, 64, c->port2);
	state_var(reg, 65, c->states);
	state_after_load(reg, state_restored, c);
}
