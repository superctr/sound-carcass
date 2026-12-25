#include <algorithm>
#include <cstring>
#include <type_traits>
#include "cpu/v50.h"
#include "core/idle.h"
#include "core/state.h"

namespace scemu::cpu
{

using namespace scemu::core;

static_assert(std::is_trivially_copyable_v<V50>, "the chip is plain data");

constexpr uint64_t NEVER = UINT64_MAX;
constexpr uint32_t BUS_CYCLE = 4;
constexpr unsigned REFRESH_QUEUE = 7;
constexpr unsigned REFRESH_LEFT = 3;
/* an interrupt's entry beyond the vector's own clocks and the acknowledge cycles, as measured on an M1 */
constexpr uint32_t ENTRY_CLOCKS = 54;

/* the system I/O area */
enum
{
	S_TCKS = 0xfff0, S_RFC = 0xfff2, S_WMB = 0xfff4, S_WCY1 = 0xfff5, S_WCY2 = 0xfff6, S_SULA = 0xfff8,
	S_TULA = 0xfff9, S_IULA = 0xfffa, S_DULA = 0xfffb, S_OPHA = 0xfffc, S_OPSEL = 0xfffd, S_OPCN = 0xfffe
};

enum { SEL_DMAU = 0x01, SEL_ICU = 0x02, SEL_TCU = 0x04, SEL_SCU = 0x08 };
enum { CN_TOUT1_SRDY = 0x01, CN_SERIAL = 0x02, CN_INT1_SCU = 0x04, CN_INT2_TOUT1 = 0x08 };

/* the ICU's words */
enum { IW1_IW4 = 0x01, IW1_SINGLE = 0x02, IW1_LEVEL = 0x08, IW4_SELF_FI = 0x02, IW4_EXTENDED = 0x10 };
enum { EXPECT_NONE, EXPECT_IW2, EXPECT_IW3, EXPECT_IW4 };

/* the SCU's mode, command, mask and status bits */
enum { SM_LONG = 0x01, SM_8BITS = 0x04, SM_PARITY = 0x10, SM_2STOP = 0x80 };
enum { SC_TE = 0x01, SC_RE = 0x04, SC_BREAK = 0x08, SC_CLEAR = 0x10, SC_READY = 0x20 };
enum { SK_RX = 0x01, SK_TX = 0x02 };
enum { SS_TBRDY = 0x01, SS_RBRDY = 0x02, SS_OVERRUN = 0x10, SS_BREAK = 0x40, SS_ONES = 0x84 };

/* the DMAU's mode and control bits */
enum { DM_WORD = 0x01, DM_DIRECTION = 0x0c, DM_TO_MEMORY = 0x04, DM_TO_IO = 0x08, DM_AUTO = 0x10, DM_DOWN = 0x20 };
enum { DMODE_DEMAND, DMODE_SINGLE, DMODE_BLOCK, DMODE_CASCADE };
enum { DC_DISABLE = 0x04, DC_ROTATE = 0x10, DC_HOLD = 0x01 };

static inline uint64_t now(const V50 *v) { return v->cpu.cycles; }

/* ---------------------------------------------------------------- the interrupt controller */

static unsigned icu_rank(const V50 *v, unsigned n) { return (n - v->icu.lowest - 1) & 7; }

/* the lines the timers drive, which are edge-triggered in either mode */
static uint8_t icu_edges(const V50 *v)
{
	if (!(v->icu.iw1 & IW1_LEVEL))
		return 0xff;
	return 0x01 | ((v->opcn & CN_INT2_TOUT1) ? 0x04 : 0);
}

/* the request to be acknowledged, or -1 */
static int icu_pending(const V50 *v)
{
	const V50::Icu &i = v->icu;
	const uint8_t requests = i.irr & (uint8_t)~i.imr;
	if (!requests)
		return -1;
	int best = -1;
	unsigned best_rank = 8, served = 8;
	for (unsigned n = 0; n < 8; n++)
	{
		const unsigned rank = icu_rank(v, n);
		const bool again = !i.exceptional && (i.iw4 & IW4_EXTENDED) && !(i.iw1 & IW1_SINGLE) && ((i.slaves >> n) & 1);
		if (((requests >> n) & 1) && rank < best_rank && (again || !((i.isr >> n) & 1)))
		{
			best = (int)n;
			best_rank = rank;
		}
		if ((i.isr >> n) & 1)
			served = std::min(served, rank);
	}
	if (best >= 0 && !i.exceptional && served < best_rank)
		return -1;
	return best;
}

static void icu_update(V50 *v) { v->irq = v->icu.expect == EXPECT_NONE && icu_pending(v) >= 0; }

static void icu_line(V50 *v, unsigned n, bool level)
{
	const uint8_t bit = 1u << n;
	const bool was = (v->icu.lines & bit) != 0;
	v->icu.lines = level ? v->icu.lines | bit : v->icu.lines & ~bit;
	if (!level)
		v->icu.irr &= ~bit;
	else if (!was || !(icu_edges(v) & bit))
		v->icu.irr |= bit;
	icu_update(v);
}

static void icu_finish(V50 *v, unsigned n, bool rotate)
{
	v->icu.isr &= ~(1u << n);
	if (rotate)
		v->icu.lowest = n;
}

/* the in-service line of the highest priority, or -1 */
static int icu_serving(const V50 *v)
{
	for (unsigned rank = 0; rank < 8; rank++)
	{
		const unsigned n = (v->icu.lowest + 1 + rank) & 7;
		if ((v->icu.isr >> n) & 1)
			return (int)n;
	}
	return -1;
}

static void icu_take(V50 *v, unsigned n)
{
	const uint8_t bit = 1u << n;
	if (icu_edges(v) & bit)
		v->icu.irr &= ~bit;
	v->icu.isr |= bit;
	if (v->icu.iw4 & IW4_SELF_FI)
		icu_finish(v, n, v->icu.rotate_self);
	icu_update(v);
}

static uint8_t icu_read(V50 *v, unsigned a)
{
	if (a)
		return v->icu.imr;
	if (v->icu.poll)
	{
		v->icu.poll = false;
		const int n = icu_pending(v);
		if (n < 0)
			return 0x00;
		icu_take(v, (unsigned)n);
		return 0x80 | n;
	}
	return v->icu.read_isr ? v->icu.isr : v->icu.irr;
}

static void icu_write(V50 *v, unsigned a, uint8_t d)
{
	V50::Icu &i = v->icu;
	if (!a && (d & 0x10))
	{
		i.iw1 = d;
		i.iw4 = 0;
		i.imr = i.isr = 0;
		i.slaves = 0;
		i.lowest = 7;
		i.read_isr = i.poll = i.exceptional = false;
		i.irr = i.lines & (uint8_t)~icu_edges(v);
		i.expect = EXPECT_IW2;
	}
	else if (a && i.expect != EXPECT_NONE)
	{
		switch (i.expect)
		{
		case EXPECT_IW2:
			i.vector = d & 0xf8;
			i.expect = !(i.iw1 & IW1_SINGLE) ? EXPECT_IW3 : (i.iw1 & IW1_IW4) ? EXPECT_IW4 : EXPECT_NONE;
			break;
		case EXPECT_IW3:
			i.slaves = d & 0xfe;
			i.expect = (i.iw1 & IW1_IW4) ? EXPECT_IW4 : EXPECT_NONE;
			break;
		default:
			i.iw4 = d;
			i.expect = EXPECT_NONE;
			break;
		}
	}
	else if (a)
		i.imr = d;
	else if (d & 0x08)
	{
		if (d & 0x02)
			i.read_isr = d & 1;
		i.poll = (d & 0x04) != 0;
		if (d & 0x40)
			i.exceptional = (d & 0x20) != 0;
	}
	else
	{
		const int serving = icu_serving(v);
		const unsigned n = d & 7;
		switch (d >> 5)
		{
		case 0: i.rotate_self = false; break;
		case 4: i.rotate_self = true; break;
		case 1: case 5:
			if (serving >= 0)
				icu_finish(v, (unsigned)serving, (d & 0x80) != 0);
			break;
		case 3: case 7: icu_finish(v, n, (d & 0x80) != 0); break;
		case 6: i.lowest = n; break;
		default: break;
		}
	}
	icu_update(v);
}

/* ---------------------------------------------------------------- the timer/counters */

static bool serial_int(const V50 *v)
{
	return ((v->scu.scm & SC_RE) && v->scu.rx_full && !(v->scu.simk & SK_RX)) ||
		((v->scu.scm & SC_TE) && !v->scu.tx_full && !(v->scu.simk & SK_TX));
}

static void route_int1(V50 *v)
{
	icu_line(v, 1, (v->opcn & CN_INT1_SCU) ? serial_int(v) : (v->intp & 0x02) != 0);
}

static void route_int2(V50 *v)
{
	icu_line(v, 2, (v->opcn & CN_INT2_TOUT1) ? v->counter[1].out : (v->intp & 0x04) != 0);
}

static bool tout1_pin(const V50 *v) { return (v->opcn & (CN_TOUT1_SRDY | CN_SERIAL)) == CN_TOUT1_SRDY; }

/* whether anything sees the counter's output but through the registers and the baud rate */
static bool tcu_watched(const V50 *v, int n) { return n != 1 || tout1_pin(v) || (v->opcn & CN_INT2_TOUT1); }

static void tcu_out(V50 *v, int n, bool level)
{
	V50::Counter &c = v->counter[n];
	if (c.out == level)
		return;
	c.out = level;
	if (n == 0)
		icu_line(v, 0, level);
	else if (n == 1 && (v->opcn & CN_INT2_TOUT1))
		route_int2(v);
	if ((n == 2 || (n == 1 && tout1_pin(v))) && v->bus.tout)
		v->bus.tout(v->bus.user, n, level);
}

static unsigned tcu_mode(const V50::Counter &c)
{
	const unsigned m = (c.control >> 1) & 7;
	return m > 5 ? m - 4 : m;
}

static uint32_t tcu_wrap(const V50::Counter &c) { return (c.control & 1) ? 10000 : 65536; }

static uint32_t tcu_binary(const V50::Counter &c)
{
	const uint32_t x = c.cr;
	const uint32_t n = (c.control & 1) ? (x >> 12) * 1000 + ((x >> 8) & 15) * 100 + ((x >> 4) & 15) * 10 + (x & 15) : x;
	return n ? n : tcu_wrap(c);
}

static uint16_t tcu_value(const V50::Counter &c)
{
	uint32_t n = c.ce;
	if (tcu_mode(c) == 3 && c.running)
		n = (c.period & 1) && c.out ? 2 * (n - 1) : 2 * n;
	if (n >= tcu_wrap(c))
		n -= tcu_wrap(c);
	if (!(c.control & 1))
		return n;
	return n / 1000 % 10 << 12 | n / 100 % 10 << 8 | n / 10 % 10 << 4 | n % 10;
}

/* clocks until the count is loaded or the output changes, 0 when neither comes */
static uint32_t tcu_distance(const V50::Counter &c)
{
	const unsigned mode = tcu_mode(c);
	const bool reloads = mode == 2 || mode == 3;
	if (c.load && (!reloads || !c.running))
		return reloads && !c.gate ? 0 : 1;
	if (!c.running || (!c.gate && mode != 1 && mode != 5))
		return 0;
	switch (mode)
	{
	case 0: case 1: return c.out ? 0 : c.ce;
	case 2: return c.out && c.ce > 1 ? c.ce - 1 : 1;
	case 3: return c.ce;
	default: return !c.out ? 1 : c.armed ? c.ce : 0;
	}
}

static void tcu_count(V50::Counter &c, uint32_t n)
{
	if (!c.running || (!c.gate && tcu_mode(c) != 1 && tcu_mode(c) != 5))
		return;
	const uint32_t wrap = tcu_wrap(c);
	n %= wrap;
	c.ce = c.ce > n ? c.ce - n : c.ce == n ? 0 : c.ce + wrap - n;
}

static void tcu_load(V50::Counter &c)
{
	c.ce = c.period = tcu_binary(c);
	c.load = c.null_count = false;
	c.running = true;
}

static void tcu_advance(V50 *v, int n, uint64_t clocks)
{
	V50::Counter &c = v->counter[n];
	const unsigned mode = tcu_mode(c);
	while (clocks)
	{
		const uint32_t d = tcu_distance(c);
		if (!d || d > clocks)
		{
			tcu_count(c, (uint32_t)(clocks % tcu_wrap(c)));
			return;
		}
		if ((mode == 2 || mode == 3) && c.running && !c.load && c.period > 1 && clocks > c.period && !tcu_watched(v, n))
		{
			clocks %= c.period;
			continue;
		}
		clocks -= d;
		if (c.load && !((mode == 2 || mode == 3) && c.running))
		{
			tcu_load(c);
			c.armed = true;
			if (mode == 3)
				c.ce = (c.period + 1) / 2;
			if (mode == 1)
				tcu_out(v, n, false);
			continue;
		}
		switch (mode)
		{
		case 0: case 1:
			tcu_count(c, d);
			tcu_out(v, n, true);
			break;
		case 2:
			if (c.out && c.ce > 1)
			{
				c.ce = 1;
				tcu_out(v, n, false);
			}
			else
			{
				tcu_load(c);
				tcu_out(v, n, true);
			}
			break;
		case 3:
		{
			if (c.load)
				tcu_load(c);
			const bool out = !c.out;
			c.ce = out ? (c.period + 1) / 2 : std::max(c.period / 2, 1u);
			tcu_out(v, n, out);
			break;
		}
		default:
			tcu_count(c, d);
			if (c.out)
				c.armed = false;
			tcu_out(v, n, !c.out);
			break;
		}
	}
}

static bool tcu_external(const V50 *v, int n) { return ((v->tcks >> (2 + n)) & 1) != 0; }
static unsigned tcu_divider(const V50 *v) { return 2u << (v->tcks & 3); }

static void tcu_sync(V50 *v, int n, uint64_t at)
{
	V50::Counter &c = v->counter[n];
	const unsigned div = tcu_divider(v);
	const uint64_t clocks = at / div - c.last / div;
	c.last = at;
	if (clocks && !tcu_external(v, n))
		tcu_advance(v, n, clocks);
}

static uint64_t tcu_next(const V50 *v, int n)
{
	if (tcu_external(v, n) || !tcu_watched(v, n))
		return NEVER;
	const uint32_t d = tcu_distance(v->counter[n]);
	const unsigned div = tcu_divider(v);
	return d ? (v->counter[n].last / div + d) * div : NEVER;
}

static uint8_t tcu_read(V50 *v, unsigned n)
{
	if (n == 3)
		return 0xff;
	V50::Counter &c = v->counter[n];
	if (c.status_latched)
	{
		c.status_latched = false;
		return c.status;
	}
	tcu_sync(v, (int)n, now(v));
	const uint16_t value = c.latched ? c.latch : tcu_value(c);
	const unsigned bytes = (c.control >> 4) & 3;
	bool high = bytes == 2;
	if (bytes == 3)
	{
		high = c.read_high;
		c.read_high = !c.read_high;
	}
	if (c.latched)
		c.latched--;
	return high ? value >> 8 : value;
}

static void tcu_latch(V50::Counter &c)
{
	if (c.latched)
		return;
	c.latch = tcu_value(c);
	c.latched = ((c.control >> 4) & 3) == 3 ? 2 : 1;
}

static void tcu_write(V50 *v, unsigned n, uint8_t d)
{
	for (int i = 0; i < 3; i++)
		tcu_sync(v, i, now(v));
	if (n == 3)
	{
		if ((d >> 6) == 3)
		{
			for (int i = 0; i < 3; i++)
			{
				V50::Counter &c = v->counter[i];
				if (!((d >> (1 + i)) & 1))
					continue;
				if (!(d & 0x20))
					tcu_latch(c);
				if (!(d & 0x10) && !c.status_latched)
				{
					c.status = (c.out ? 0x80 : 0) | (c.null_count ? 0x40 : 0) | c.control;
					c.status_latched = true;
				}
			}
			return;
		}
		V50::Counter &c = v->counter[d >> 6];
		if (!(d & 0x30))
		{
			tcu_latch(c);
			return;
		}
		c.control = d & 0x3f;
		c.load = c.running = c.armed = false;
		c.null_count = true;
		c.write_high = c.read_high = false;
		c.latched = 0;
		c.status_latched = false;
		tcu_out(v, d >> 6, tcu_mode(c) != 0);
		return;
	}
	V50::Counter &c = v->counter[n];
	switch ((c.control >> 4) & 3)
	{
	case 1: c.cr = d; break;
	case 2: c.cr = d << 8; break;
	case 3:
		c.write_high = !c.write_high;
		if (c.write_high)
		{
			c.low = d;
			return;
		}
		c.cr = c.low | (d << 8);
		break;
	default: return;
	}
	c.null_count = true;
	if (tcu_mode(c) != 1 && tcu_mode(c) != 5)
		c.load = true;
}

/* ---------------------------------------------------------------- the serial port */

/* the clocks of a bit, from counter 1's output; 0 while it does not run */
static uint32_t scu_bit(const V50 *v)
{
	const V50::Counter &c = v->counter[1];
	const unsigned mode = tcu_mode(c);
	if (tcu_external(v, 1) || (mode != 2 && mode != 3) || !(c.running || c.load))
		return 0;
	return (c.running ? c.period : tcu_binary(c)) * tcu_divider(v) * ((v->scu.smd & SM_LONG) ? 64 : 16);
}

uint32_t V50::uart_frame() const
{
	const unsigned bits = 2 + ((scu.smd & SM_8BITS) ? 8 : 7) + ((scu.smd & SM_PARITY) ? 1 : 0) + ((scu.smd & SM_2STOP) ? 1 : 0);
	return scu_bit(this) * bits;
}

static void scu_load(V50 *v, uint64_t at)
{
	V50::Scu &s = v->scu;
	const uint32_t frame = v->uart_frame();
	if (s.shifting || !s.tx_full || !(s.scm & SC_TE) || (s.scm & SC_BREAK) || !frame)
		return;
	s.shift = s.stb & ((s.smd & SM_8BITS) ? 0xff : 0x7f);
	s.tx_full = false;
	s.shifting = true;
	s.shift_end = at + frame;
}

static void scu_update(V50 *v)
{
	if (v->opcn & CN_INT1_SCU)
		route_int1(v);
}

static void scu_sync(V50 *v, uint64_t at)
{
	V50::Scu &s = v->scu;
	while (s.shifting && at >= s.shift_end)
	{
		s.shifting = false;
		if (v->bus.uart_tx)
			v->bus.uart_tx(v->bus.user, s.shift);
		scu_load(v, s.shift_end);
	}
	scu_update(v);
}

void V50::uart_rx(uint8_t data)
{
	if (!(scu.scm & SC_RE))
		return;
	if (scu.rx_full)
		scu.errors |= SS_OVERRUN;
	scu.srb = data & ((scu.smd & SM_8BITS) ? 0xff : 0x7f);
	scu.rx_full = true;
	scu_update(this);
}

void V50::uart_break(bool level) { scu.break_in = level; }

bool V50::uart_ready() const { return (scu.scm & SC_READY) && !scu.rx_full; }

static uint8_t scu_read(V50 *v, unsigned r)
{
	V50::Scu &s = v->scu;
	scu_sync(v, now(v));
	switch (r)
	{
	case 0:
		s.rx_full = false;
		scu_update(v);
		return s.srb;
	case 1:
		return SS_ONES | s.errors | (s.break_in && (s.scm & SC_RE) ? SS_BREAK : 0) | (s.rx_full ? SS_RBRDY : 0) |
			(s.tx_used && !s.tx_full ? SS_TBRDY : 0);
	case 3: return s.simk;
	default: return 0xff;
	}
}

static void scu_write(V50 *v, unsigned r, uint8_t d)
{
	V50::Scu &s = v->scu;
	tcu_sync(v, 1, now(v));
	scu_sync(v, now(v));
	switch (r)
	{
	case 0:
		s.stb = d;
		s.tx_full = true;
		break;
	case 1:
		s.scm = d & 0x2d;
		if (d & SC_TE)
			s.tx_used = true;
		if (d & SC_CLEAR)
			s.errors = 0;
		break;
	case 2: s.smd = d; break;
	default: s.simk = d & 3; break;
	}
	scu_load(v, now(v));
	scu_update(v);
}

/* ---------------------------------------------------------------- the DMA channels */

static uint8_t dma_requests(const V50 *v)
{
	return v->dma.lines & ((v->opcn & CN_SERIAL) ? 0x07 : 0x0f);
}

static unsigned dma_mode(const V50::DmaChannel &c) { return c.mode >> 6; }

/* the channel the bus goes to, or -1 */
static int dma_grant(const V50 *v)
{
	const V50::Dma &d = v->dma;
	if (!(v->opsel & SEL_DMAU) || (d.control[0] & DC_DISABLE))
		return -1;
	const uint8_t ready = dma_requests(v) & (uint8_t)~d.mask;
	if (d.active >= 0)
	{
		const unsigned n = (unsigned)d.active;
		const unsigned mode = dma_mode(d.channel[n]);
		if (mode == DMODE_BLOCK || (mode == DMODE_DEMAND && !(d.control[1] & DC_HOLD) && ((ready >> n) & 1)))
			return (int)n;
	}
	for (unsigned rank = 0; rank < 4; rank++)
	{
		const unsigned n = (d.control[0] & DC_ROTATE) ? (d.lowest + 1 + rank) & 3 : rank;
		if ((ready >> n) & 1)
			return (int)n;
	}
	return -1;
}

static void dma_transfer(V50 *v, unsigned n)
{
	V50::Dma &d = v->dma;
	V50::DmaChannel &c = d.channel[n];
	const bool word = c.mode & DM_WORD;
	const uint32_t a = word ? c.address & 0xffffe : c.address;
	const unsigned mode = dma_mode(c);
	if (mode == DMODE_CASCADE || (c.mode & DM_DIRECTION) == DM_DIRECTION)
	{
		v->unimplemented++;
		d.mask |= 1u << n;
		d.active = -1;
		return;
	}
	d.active = (int8_t)n;
	if ((c.mode & DM_DIRECTION) == DM_TO_MEMORY)
	{
		const uint16_t x = v->bus.dma_read ? v->bus.dma_read(v->bus.user, (int)n) : 0xffff;
		if (word)
			v->cpu.write16(a, x);
		else
			v->cpu.write(a, x);
	}
	else if ((c.mode & DM_DIRECTION) == DM_TO_IO)
	{
		const uint16_t x = word ? v->cpu.read16(a) : v->cpu.read(a);
		if (v->bus.dma_write)
			v->bus.dma_write(v->bus.user, (int)n, x);
	}
	const uint32_t step = word ? 2 : 1;
	c.address = (a + ((c.mode & DM_DOWN) ? 0x100000 - step : step)) & 0xfffff;
	const bool end = c.count-- == 0;
	if (end)
	{
		d.ended |= 1u << n;
		if (c.mode & DM_AUTO)
		{
			c.address = c.base_address;
			c.count = c.base_count;
		}
		else
			d.mask |= 1u << n;
		if (v->bus.dma_end)
			v->bus.dma_end(v->bus.user, (int)n);
	}
	if (end || mode == DMODE_SINGLE)
	{
		d.active = -1;
		d.lowest = n;
		d.yield = !(d.control[1] & DC_HOLD) || !(dma_requests(v) & (uint8_t)~d.mask & (uint8_t)~(1u << n));
	}
}

static uint8_t dma_read(V50 *v, unsigned r)
{
	V50::Dma &d = v->dma;
	const V50::DmaChannel &c = d.channel[d.select];
	const uint32_t address = d.base_only ? c.base_address : c.address;
	const uint16_t count = d.base_only ? c.base_count : c.count;
	switch (r)
	{
	case 0x1: return (d.base_only ? 0x10 : 0) | (1u << d.select);
	case 0x2: return count;
	case 0x3: return count >> 8;
	case 0x4: return address;
	case 0x5: return address >> 8;
	case 0x6: return address >> 16;
	case 0x8: return d.control[0];
	case 0x9: return d.control[1];
	case 0xa: return c.mode;
	case 0xb:
	{
		const uint8_t s = dma_requests(v) << 4 | d.ended;
		d.ended = 0;
		return s;
	}
	case 0xf: return d.mask;
	default: return 0xff;
	}
}

static void dma_reset(V50 *v)
{
	V50::Dma &d = v->dma;
	d.select = 0;
	d.base_only = false;
	for (V50::DmaChannel &c : d.channel)
		c.mode = 0;
	d.control[0] = d.control[1] = 0;
	d.ended = 0;
	d.mask = 0x0f;
	d.lowest = 3;
	d.active = -1;
	d.yield = false;
}

static void dma_write(V50 *v, unsigned r, uint8_t x)
{
	V50::Dma &d = v->dma;
	V50::DmaChannel &c = d.channel[d.select];
	switch (r)
	{
	case 0x0:
		if (x & 1)
			dma_reset(v);
		break;
	case 0x1:
		d.select = x & 3;
		d.base_only = (x & 4) != 0;
		break;
	case 0x2: case 0x3:
	{
		const unsigned shift = (r & 1) * 8;
		c.base_count = (c.base_count & ~(0xffu << shift)) | x << shift;
		if (!d.base_only)
			c.count = (c.count & ~(0xffu << shift)) | x << shift;
		break;
	}
	case 0x4: case 0x5: case 0x6:
	{
		const unsigned shift = (r & 3) * 8;
		c.base_address = ((c.base_address & ~(0xffu << shift)) | (uint32_t)x << shift) & 0xfffff;
		if (!d.base_only)
			c.address = ((c.address & ~(0xffu << shift)) | (uint32_t)x << shift) & 0xfffff;
		break;
	}
	case 0x8: d.control[0] = x & 0x34; break;
	case 0x9: d.control[1] = x & 0x03; break;
	case 0xa: c.mode = x & 0xfd; break;
	case 0xf: d.mask = x & 0x0f; break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the event schedule */

static void sync_all(V50 *v)
{
	const uint64_t at = now(v);
	for (int n = 0; n < 3; n++)
		tcu_sync(v, n, at);
	scu_sync(v, at);
}

static void reschedule(V50 *v)
{
	uint64_t next = v->scu.shifting ? v->scu.shift_end : NEVER;
	for (int n = 0; n < 3; n++)
		next = std::min(next, tcu_next(v, n));
	v->next_event = next;
}

/* ---------------------------------------------------------------- waits and refresh */

static void update_waits(V50 *v)
{
	static const uint16_t KBYTES[8] = { 32, 64, 96, 128, 192, 256, 384, 512 };
	const uint32_t low = KBYTES[(v->wmb >> 4) & 7] * 1024u, high = KBYTES[v->wmb & 7] * 1024u;
	v->cpu.set_waits(0, 0x100000, (v->wcy1 >> 2) & 3);
	v->cpu.set_waits(0, low, v->wcy1 & 3);
	v->cpu.set_waits(0x100000 - high, high, (v->wcy1 >> 4) & 3);
}

static uint32_t refresh_interval(const V50 *v)
{
	const unsigned n = v->rfc & 0x1f;
	return 8 * (n < 4 ? n + 17 : n + 1);
}

static bool refreshing(const V50 *v) { return (v->rfc & 0x80) != 0; }

/* the bus after `clocks` of which the CPU left it `spare`: a waiting refresh takes the spare clocks and holds
 * the CPU for the rest of its cycle; seven waiting go before the CPU until three are left */
static void refresh_run(V50 *v, uint32_t spare)
{
	while (now(v) >= v->refresh_next)
	{
		v->refresh_next += refresh_interval(v);
		if (v->refresh_waiting < REFRESH_QUEUE)
			v->refresh_waiting++;
	}
	if (!v->refresh_waiting)
		return;
	const uint32_t cycle = BUS_CYCLE + (v->wcy2 & 3);
	uint32_t held = 0;
	while (v->refresh_waiting && spare)
	{
		held += cycle > spare ? cycle - spare : 0;
		spare -= std::min(spare, cycle);
		v->refresh_waiting--;
		v->refresh_cycles++;
	}
	if (v->refresh_waiting == REFRESH_QUEUE)
	{
		held += (REFRESH_QUEUE - REFRESH_LEFT) * cycle;
		v->refresh_waiting = REFRESH_LEFT;
		v->refresh_cycles += REFRESH_QUEUE - REFRESH_LEFT;
	}
	v->cpu.cycles += held;
	v->refresh_clocks += held;
}

/* the bus was free up to now */
static void refresh_free(V50 *v)
{
	v->refresh_waiting = 0;
	if (now(v) >= v->refresh_next)
	{
		const uint64_t per = refresh_interval(v), n = (now(v) - v->refresh_next) / per + 1;
		v->refresh_next += n * per;
		v->refresh_cycles += n;
	}
}

static uint32_t spare_clocks(const V50 *v, uint32_t clocks)
{
	const uint32_t used = v->cpu.data_clocks + v->cpu.fetch_clocks;
	return clocks > used ? clocks - used : 0;
}

/* ---------------------------------------------------------------- the I/O space */

static void system_write(V50 *v, uint16_t port, uint8_t d)
{
	switch (port)
	{
	case S_TCKS: v->tcks = d & 0x1f; break;
	case S_RFC:
		if (!refreshing(v) && (d & 0x80))
			v->refresh_waiting = 0;
		v->rfc = d & 0x9f;
		v->refresh_next = now(v) + refresh_interval(v);
		break;
	case S_WMB: v->wmb = d & 0x77; update_waits(v); break;
	case S_WCY1: v->wcy1 = d; update_waits(v); break;
	case S_WCY2: v->wcy2 = d & 0x0f; break;
	case S_SULA: v->sula = d & 0xf9; break;
	case S_TULA: v->tula = d & 0xf9; break;
	case S_IULA: v->iula = d & 0xf9; break;
	case S_DULA: v->dula = d & 0xf0; break;
	case S_OPHA: v->opha = d; break;
	case S_OPSEL: v->opsel = d & 0x0f; break;
	case S_OPCN:
		v->opcn = d & 0x0f;
		route_int1(v);
		route_int2(v);
		break;
	default: v->unimplemented++; break;
	}
}

static uint8_t system_read(V50 *v, uint16_t port)
{
	switch (port)
	{
	case S_TCKS: return v->tcks;
	case S_RFC: return v->rfc;
	case S_WMB: return v->wmb;
	case S_WCY1: return v->wcy1;
	case S_WCY2: return v->wcy2;
	case S_SULA: return v->sula;
	case S_TULA: return v->tula;
	case S_IULA: return v->iula;
	case S_DULA: return v->dula;
	case S_OPHA: return v->opha;
	case S_OPSEL: return v->opsel;
	case S_OPCN: return v->opcn;
	default: v->unimplemented++; return 0xff;
	}
}

enum { UNIT_NONE, UNIT_SYSTEM, UNIT_DMAU, UNIT_ICU, UNIT_TCU, UNIT_SCU };

static int unit_at(const V50 *v, uint16_t port)
{
	if (port >= 0xff00)
		return UNIT_SYSTEM;
	if ((port >> 8) != v->opha || !v->opsel)
		return UNIT_NONE;
	if ((v->opsel & SEL_DMAU) && (port & 0xf0) == v->dula)
		return UNIT_DMAU;
	const uint8_t low = port & 0xf9;
	if ((v->opsel & SEL_ICU) && low == v->iula)
		return UNIT_ICU;
	if ((v->opsel & SEL_TCU) && low == v->tula)
		return UNIT_TCU;
	if ((v->opsel & SEL_SCU) && low == v->sula)
		return UNIT_SCU;
	return UNIT_NONE;
}

static uint8_t unit_read(V50 *v, int unit, uint16_t port)
{
	uint8_t d;
	switch (unit)
	{
	case UNIT_SYSTEM: return system_read(v, port);
	case UNIT_DMAU: return dma_read(v, port & 15);
	case UNIT_ICU:
		sync_all(v);
		d = icu_read(v, (port >> 1) & 1);
		break;
	case UNIT_TCU: d = tcu_read(v, (port >> 1) & 3); break;
	default: d = scu_read(v, (port >> 1) & 3); break;
	}
	reschedule(v);
	return d;
}

static void unit_write(V50 *v, int unit, uint16_t port, uint8_t d)
{
	switch (unit)
	{
	case UNIT_SYSTEM:
		sync_all(v);
		system_write(v, port, d);
		break;
	case UNIT_DMAU: dma_write(v, port & 15, d); break;
	case UNIT_ICU:
		sync_all(v);
		icu_write(v, (port >> 1) & 1, d);
		break;
	case UNIT_TCU:
		tcu_write(v, (port >> 1) & 3, d);
		scu_sync(v, now(v));
		scu_load(v, now(v));
		scu_update(v);
		break;
	default: scu_write(v, (port >> 1) & 3, d); break;
	}
	reschedule(v);
}

uint8_t V50::io_read(uint16_t port)
{
	const int unit = unit_at(this, port);
	if (unit != UNIT_NONE)
		return unit_read(this, unit, port);
	return bus.in8 ? bus.in8(bus.user, port) : 0xff;
}

void V50::io_write(uint16_t port, uint8_t d)
{
	const int unit = unit_at(this, port);
	if (unit != UNIT_NONE)
		unit_write(this, unit, port, d);
	else if (bus.out8)
		bus.out8(bus.user, port, d);
}

/* a bus cycle of the I/O space: the chip's own units take four clocks, the board's the programmed waits too */
static void io_cycle(V50 *v, bool own)
{
	const uint32_t t = own ? 0 : v->wcy1 >> 6;
	v->cpu.clk += t;
	v->cpu.data_clocks += BUS_CYCLE + t;
}

static uint8_t bus_in8(void *user, uint16_t port)
{
	V50 *v = static_cast<V50 *>(user);
	io_cycle(v, unit_at(v, port) != UNIT_NONE);
	return v->io_read(port);
}

static void bus_out8(void *user, uint16_t port, uint8_t d)
{
	V50 *v = static_cast<V50 *>(user);
	io_cycle(v, unit_at(v, port) != UNIT_NONE);
	v->io_write(port, d);
}

static bool word_cycle(V50 *v, uint16_t port)
{
	const int low = unit_at(v, port), high = unit_at(v, port + 1);
	const bool own = low != UNIT_NONE || high != UNIT_NONE;
	io_cycle(v, own);
	if (low == UNIT_DMAU)
	{
		v->cpu.clk += BUS_CYCLE;
		v->cpu.data_clocks += BUS_CYCLE;
	}
	return own;
}

static uint16_t bus_in16(void *user, uint16_t port)
{
	V50 *v = static_cast<V50 *>(user);
	if (!word_cycle(v, port) && v->bus.in16)
		return v->bus.in16(v->bus.user, port);
	const uint8_t low = v->io_read(port);
	return low | v->io_read(port + 1) << 8;
}

static void bus_out16(void *user, uint16_t port, uint16_t d)
{
	V50 *v = static_cast<V50 *>(user);
	if (!word_cycle(v, port) && v->bus.out16)
	{
		v->bus.out16(v->bus.user, port, d);
		return;
	}
	v->io_write(port, d);
	v->io_write(port + 1, d >> 8);
}

static uint8_t bus_read8(void *user, uint32_t a)
{
	V50 *v = static_cast<V50 *>(user);
	return v->bus.read8 ? v->bus.read8(v->bus.user, a) : 0xff;
}

static void bus_write8(void *user, uint32_t a, uint8_t d)
{
	V50 *v = static_cast<V50 *>(user);
	if (v->bus.write8)
		v->bus.write8(v->bus.user, a, d);
}

static uint16_t bus_read16(void *user, uint32_t a)
{
	V50 *v = static_cast<V50 *>(user);
	if (v->bus.read16)
		return v->bus.read16(v->bus.user, a);
	const uint8_t low = bus_read8(user, a);
	return low | bus_read8(user, a + 1) << 8;
}

static void bus_write16(void *user, uint32_t a, uint16_t d)
{
	V50 *v = static_cast<V50 *>(user);
	if (v->bus.write16)
	{
		v->bus.write16(v->bus.user, a, d);
		return;
	}
	bus_write8(user, a, d);
	bus_write8(user, a + 1, d >> 8);
}

/* ---------------------------------------------------------------- the chip */

void V50::init(const V50::Bus *wiring)
{
	memset(static_cast<void *>(this), 0, sizeof(*this));
	bus = *wiring;
	const Necv::Bus bytes = { bus_read8, bus_read8, bus_write8, bus_in8, bus_out8, nullptr, nullptr, this };
	const V30::Wide words = { bus_read16, bus_write16, bus_in16, bus_out16 };
	cpu.init(&bytes, &words);
	for (Counter &c : counter)
		c.gate = true;
}

void V50::reset()
{
	const uint64_t at = now(this);
	const bool pin1 = tout1_pin(this);
	cpu.reset();
	opcn = opsel = 0;
	opha = dula = iula = tula = sula = 0;
	wcy1 = 0xff;
	wcy2 = 0x0f;
	wmb = 0x77;
	tcks = 0;
	rfc = (rfc & 0x80) | 0x08;
	update_waits(this);
	refresh_waiting = 0;
	refresh_next = at + refresh_interval(this);
	std::array<bool, 3> high;
	for (size_t n = 0; n < counter.size(); n++)
	{
		Counter &c = counter[n];
		const bool gate = c.gate;
		high[n] = c.out && n != 0 && (n != 1 || pin1);
		c = {};
		c.gate = gate;
		c.last = at;
		c.null_count = true;
		c.control = 0x30;
	}
	icu = {};
	icu.lowest = 7;
	icu.imr = 0xff;
	scu = {};
	scu.smd = 0x4b;
	scu.simk = 0x03;
	dma_reset(this);
	nmi_pending = false;
	irq = false;
	for (int n = 1; n < 3; n++)
		if (high[n] && bus.tout)
			bus.tout(bus.user, n, false);
	for (unsigned n = 1; n < 8; n++)
		icu_line(this, n, ((intp >> n) & 1) != 0);
	reschedule(this);
}

void V50::set_nmi(bool level)
{
	if (level && !nmi_level)
		nmi_pending = true;
	nmi_level = level;
}

void V50::set_intp(int line, bool level)
{
	if (line < 1 || line > 7)
		return;
	const uint8_t bit = 1u << line;
	intp = level ? intp | bit : intp & ~bit;
	if (line == 1)
		route_int1(this);
	else if (line == 2)
		route_int2(this);
	else
		icu_line(this, (unsigned)line, level);
}

void V50::set_tctl2(bool level)
{
	Counter &c = counter[2];
	if (c.gate == level)
		return;
	tcu_sync(this, 2, now(this));
	c.gate = level;
	const unsigned mode = tcu_mode(c);
	if (mode == 2 || mode == 3)
	{
		if (!level)
			tcu_out(this, 2, true);
		else if (c.running)
		{
			c.running = false;
			c.load = true;
		}
	}
	else if (level && (mode == 1 || mode == 5))
		c.load = true;
	reschedule(this);
}

void V50::tclk(uint32_t edges)
{
	for (int n = 0; n < 3; n++)
		if (tcu_external(this, n))
			tcu_advance(this, n, edges);
}

void V50::set_dmarq(int channel, bool level)
{
	const uint8_t bit = 1u << (channel & 3);
	dma.lines = level ? dma.lines | bit : dma.lines & ~bit;
}

/* the linear address PS:PC */
static uint32_t linear_pc(const Necv *c)
{
	return (((uint32_t)c->reg(NECV_PS) << 4) + c->pc) & 0xfffffu;
}

static bool interrupt_ready(const V50 *v)
{
	return !v->cpu.no_irq && (v->nmi_pending || (v->irq && v->cpu.ie && !v->cpu.no_int));
}

static int take_interrupt(V50 *v)
{
	if (v->idle)
	{
		v->idle->stop();
		v->idle_resume = linear_pc(&v->cpu);
	}
	unsigned vector = NECV_VEC_NMI;
	uint32_t acknowledge = 0;
	if (v->nmi_pending)
		v->nmi_pending = false;
	else
	{
		const unsigned n = (unsigned)icu_pending(v);
		const bool slave = !(v->icu.iw1 & IW1_SINGLE) && ((v->icu.slaves >> n) & 1);
		vector = v->icu.vector | n;
		icu_take(v, n);
		if (slave)
			vector = v->bus.slave_vector ? v->bus.slave_vector(v->bus.user, (int)n) : 0xff;
		acknowledge = 2 * BUS_CYCLE;
	}
	v->cpu.clk = 0;
	v->cpu.data_clocks = acknowledge;
	v->cpu.fetch_clocks = 0;
	const uint32_t entry = v->cpu.vector(vector, v->cpu.pc);
	return entry + v->cpu.clk + acknowledge + ENTRY_CLOCKS;
}

int V50::step()
{
	const uint64_t before = cpu.cycles;
	if (before >= next_event)
	{
		sync_all(this);
		reschedule(this);
	}
	if (dma.lines || dma.active >= 0)
	{
		const int n = dma.yield ? -1 : dma_grant(this);
		dma.yield = false;
		if (n >= 0)
		{
			if (idle)
				idle->stop();
			dma_transfer(this, (unsigned)n);
			cpu.cycles += BUS_CYCLE + ((wcy2 >> 2) & 3);
			if (refreshing(this))
				refresh_run(this, 0);
			return cpu.cycles - before;
		}
		dma.active = -1;
	}
	if (cpu.halted)
	{
		if (!nmi_pending && !irq)
			return 0;
		cpu.halted = false;
	}
	uint32_t clocks;
	if (interrupt_ready(this))
	{
		clocks = (uint32_t)take_interrupt(this);
		cpu.cycles += clocks;
	}
	else
		clocks = (uint32_t)cpu.step();
	if (refreshing(this))
		refresh_run(this, spare_clocks(this, clocks));
	return cpu.cycles - before;
}

void V50::idle_attach(core::IdleProbe *probe)
{
	idle = probe;
	cpu.idle = probe;
	idle_resume = 1;
}

/* events the watched idle turn may go without coming round before it is given up */
constexpr uint32_t IDLE_QUIET = 256;

static void idle_arm(V50 *v, bool force)
{
	if (v->idle->on() || (v->idle->watching() && !force))
		return;
	v->idle->arm(force);
	v->idle_last = linear_pc(&v->cpu);
}

/* the probe and the watch before step runs the instruction at PS:PC */
static void idle_point(V50 *v, uint64_t until)
{
	core::IdleProbe *idle = v->idle;
	V30 *c = &v->cpu;
	core::IdleProbe::Turn turn;
	uint8_t regs[64];
	bool skip = false;
	if (refreshing(v))
	{
		idle->stop();
		return;
	}
	if (c->cycles >= v->next_event)
	{
		idle->sync();
		if (idle->watching() && ++v->idle_quiet > IDLE_QUIET)
			idle->unwatch();
		idle_arm(v, false);
		return;
	}
	if (v->dma.lines || v->dma.active >= 0 || c->halted || c->repeating || interrupt_ready(v))
	{
		idle->stop();
		return;
	}
	const uint32_t at = linear_pc(c);
	const uint64_t lim = v->next_event < until ? v->next_event : until;
	if (at == v->idle_resume)
	{
		v->idle_resume = 1;
		idle_arm(v, false);
	}
	if (idle->on())
	{
		if (at - v->idle_last > 8)
			skip = idle->visit(at, v->idle_last, regs, c->idle_regs(regs), c->cycles, 0, &turn);
	}
	else if (idle->watching() && at == idle->watch_pc() && lim > c->cycles + idle->watch_len())
	{
		const core::IdleProbe::Check k = idle->check(regs, c->idle_regs(regs), &turn);
		skip = k == core::IdleProbe::Check::match;
		if (k == core::IdleProbe::Check::changed)
		{
			idle->unwatch();
			idle_arm(v, true);
		}
	}
	if (skip)
	{
		const uint64_t n = core::IdleProbe::turns(lim > c->cycles ? lim - c->cycles : 0, turn.cycles);
		c->cycles += n * turn.cycles;
		v->idle_quiet = 0;
		if (!idle->worth(n))
		{
			idle->unwatch();
			idle->fail();
		}
	}
	if (idle->on())
	{
		v->idle_last = at;
		idle->step();
	}
}

void V50::run(uint64_t until)
{
	if (idle)
		idle_arm(this, false);
	while (cpu.cycles < until)
	{
		if (idle)
			idle_point(this, until);
		if (step() == 0 && cpu.halted)
		{
			cpu.cycles = std::max(cpu.cycles, std::min(next_event, until));
			if (refreshing(this))
				refresh_free(this);
		}
	}
}

/* ---------------------------------------------------------------- the state */

/* the steps of a counter, or the clocks of refresh, a state may have left to run: far above what one leaves behind */
constexpr uint64_t MOST_BEHIND = 1u << 24;

static bool counter_whole(const V50 *v, int n)
{
	const V50::Counter &c = v->counter[n];
	if (c.last > now(v))
		return false;
	const unsigned mode = tcu_mode(c);
	if ((mode != 2 && mode != 3) || !c.running || !tcu_watched(v, n))
		return true;
	return (now(v) - c.last) / tcu_divider(v) / std::max(c.period, 1u) < MOST_BEHIND;
}

/* what a damaged state would have the chip index or count by */
static bool state_restored(void *user)
{
	const V50 *v = static_cast<const V50 *>(user);
	if (v->cpu.bank >= NECV_RF_SIZE / NECV_BANK_SIZE)
		return false;
	for (int n = 0; n < (int)v->counter.size(); n++)
		if (!counter_whole(v, n))
			return false;
	if (v->irq != (v->icu.expect == EXPECT_NONE && icu_pending(v) >= 0))
		return false;
	for (const V50::DmaChannel &c : v->dma.channel)
		if (c.address > 0xfffff || c.base_address > 0xfffff)
			return false;
	if (v->dma.select > 3 || v->dma.active < -1 || v->dma.active > 3)
		return false;
	if (v->scu.shifting && v->scu.shift_end + MOST_BEHIND < now(v))
		return false;
	return !refreshing(v) || v->refresh_next + MOST_BEHIND >= now(v);
}

void V50::state(StateRegistry *reg)
{
	reg->after_load(state_restored, this);
	cpu.state(reg);
	reg->var(101, opcn);
	reg->var(102, opsel);
	reg->var(103, opha);
	reg->var(104, dula);
	reg->var(105, iula);
	reg->var(106, tula);
	reg->var(107, sula);
	reg->var(108, wcy1);
	reg->var(109, wcy2);
	reg->var(110, wmb);
	reg->var(111, rfc);
	reg->var(112, tcks);
	for (int n = 0; n < 3; n++)
	{
		Counter *c = &counter[n];
		const int b = 120 + 20 * n;
		reg->var(b, c->control);
		reg->var(b + 1, c->cr);
		reg->var(b + 2, c->ce);
		reg->var(b + 3, c->period);
		reg->var(b + 4, c->last);
		reg->flag(b + 5, c->out);
		reg->flag(b + 6, c->gate);
		reg->flag(b + 7, c->load);
		reg->flag(b + 8, c->running);
		reg->flag(b + 9, c->armed);
		reg->flag(b + 10, c->null_count);
		reg->var(b + 11, c->low);
		reg->flag(b + 12, c->write_high);
		reg->flag(b + 13, c->read_high);
		reg->var(b + 14, c->latched);
		reg->var(b + 15, c->latch);
		reg->flag(b + 16, c->status_latched);
		reg->var(b + 17, c->status);
	}
	reg->var(180, icu.irr);
	reg->var(181, icu.imr);
	reg->var(182, icu.isr);
	reg->var(183, icu.lines);
	reg->var(184, icu.iw1);
	reg->var(185, icu.vector);
	reg->var(186, icu.slaves);
	reg->var(187, icu.iw4);
	reg->var(188, icu.expect);
	reg->var(189, icu.lowest);
	reg->flag(190, icu.read_isr);
	reg->flag(191, icu.poll);
	reg->flag(192, icu.exceptional);
	reg->flag(193, icu.rotate_self);
	reg->var(200, scu.smd);
	reg->var(201, scu.scm);
	reg->var(202, scu.simk);
	reg->var(203, scu.srb);
	reg->var(204, scu.stb);
	reg->var(205, scu.errors);
	reg->flag(206, scu.rx_full);
	reg->flag(207, scu.tx_full);
	reg->flag(208, scu.tx_used);
	reg->flag(209, scu.break_in);
	reg->flag(210, scu.shifting);
	reg->var(211, scu.shift);
	reg->var(212, scu.shift_end);
	for (int n = 0; n < 4; n++)
	{
		DmaChannel *c = &dma.channel[n];
		const int b = 220 + 5 * n;
		reg->var(b, c->base_address);
		reg->var(b + 1, c->address);
		reg->var(b + 2, c->base_count);
		reg->var(b + 3, c->count);
		reg->var(b + 4, c->mode);
	}
	reg->var(240, dma.select);
	reg->flag(241, dma.base_only);
	reg->array(242, dma.control);
	reg->var(243, dma.ended);
	reg->var(244, dma.mask);
	reg->var(245, dma.lines);
	reg->var(246, dma.lowest);
	reg->var(247, dma.active);
	reg->flag(248, dma.yield);
	reg->var(250, intp);
	reg->flag(251, nmi_level);
	reg->flag(252, nmi_pending);
	reg->flag(253, irq);
	reg->var(254, refresh_waiting);
	reg->var(255, refresh_next);
	reg->var(256, next_event);
}
}
