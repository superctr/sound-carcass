#include <type_traits>
#include <cstring>
#include "cpu/v25.h"
#include "core/state.h"

namespace scemu::cpu
{

#define NEVER UINT64_MAX

static_assert(std::is_trivially_copyable_v<V25>, "the chip is plain data");
using namespace scemu::core;


/* register offsets from xxF00 */
enum
{
	R_P0 = 0x00, R_PM0 = 0x01, R_PMC0 = 0x02, R_P1 = 0x08, R_PM1 = 0x09, R_PMC1 = 0x0a, R_P2 = 0x10, R_PM2 = 0x11,
	R_PMC2 = 0x12, R_PT = 0x38, R_PMT = 0x3b, R_INTM = 0x40,
	R_SER0 = 0x60, R_SER1 = 0x70,
	R_TM0 = 0x80, R_MD0 = 0x82, R_TM1 = 0x88, R_MD1 = 0x8a, R_TMC0 = 0x90, R_TMC1 = 0x91,
	R_DMAC0 = 0xa0, R_DMAM0 = 0xa1, R_DMAC1 = 0xa2, R_DMAM1 = 0xa3, R_DMA0 = 0xc0, R_DMA1 = 0xd0,
	R_STBC = 0xe0, R_RFM = 0xe1, R_WTC = 0xe8, R_FLAG = 0xea, R_PRC = 0xeb, R_IRQS = 0xef, R_ISPR = 0xfc, R_IDB = 0xff
};

/* a serial channel's registers from its base */
enum { S_RXB = 0x0, S_TXB = 0x2, S_SCM = 0x8, S_SCC = 0x9, S_BRG = 0xa, S_SCS = 0xb };

/* the serial mode, status and interrupt request control bits */
enum { SCM_TXRDY = 0x80, SCM_RXE = 0x40, SCM_PRTY = 0x30, SCM_CL = 0x08, SCM_SL = 0x04, SCM_MD = 0x03 };
enum { SCS_RXD = 0x80, SCS_AS = 0x40, SCS_TXBE = 0x20, SCS_RXBF = 0x10, SCS_ERRORS = 0x07, SCS_ERO = 0x01 };
enum { IC_IF = 0x80, IC_MK = 0x40, IC_MS = 0x20, IC_ENCS = 0x10, IC_PR = 0x07 };

/* each source's vector, request control and macro service control registers (0: none), and its group's first */
static const struct { uint8_t vector, ic, ms, leader; } SOURCE[V25_SOURCES] = {
	{ 28, 0x9c, 0x94, V25_INTTU0 }, { 29, 0x9d, 0x95, V25_INTTU0 }, { 30, 0x9e, 0x96, V25_INTTU0 },
	{ 20, 0xac, 0, V25_INTD0 }, { 21, 0xad, 0, V25_INTD0 },
	{ 24, 0x4c, 0x44, V25_INTP0 }, { 25, 0x4d, 0x45, V25_INTP0 }, { 26, 0x4e, 0x46, V25_INTP0 },
	{ 12, 0x6c, 0, V25_INTSER0 }, { 13, 0x6d, 0x65, V25_INTSER0 }, { 14, 0x6e, 0x66, V25_INTSER0 },
	{ 16, 0x7c, 0, V25_INTSER1 }, { 17, 0x7d, 0x75, V25_INTSER1 }, { 18, 0x7e, 0x76, V25_INTSER1 },
	{ 31, 0xec, 0, V25_INTTB },
};

/* the bits a source's request control register keeps */
static uint8_t ic_bits(unsigned n)
{
	if (n == V25_INTTB)
		return IC_IF | IC_MK;
	uint8_t bits = IC_IF | IC_MK | IC_ENCS;
	if (SOURCE[n].ms)
		bits |= IC_MS;
	if (SOURCE[n].leader == n)
		bits |= IC_PR;
	return bits;
}

static unsigned level(const V25 *v, unsigned n)
{
	return n == V25_INTTB ? 7u : v->ic[SOURCE[n].leader] & IC_PR;
}

static void note_unimplemented(V25 *v, uint32_t off)
{
	v->unimplemented++;
	v->unimplemented_at = v->cpu.sfr_base + off;
}

void V25::request(unsigned n)
{
	if (n < V25_SOURCES)
		ic[n] |= IC_IF;
}

/* ---------------------------------------------------------------- the clocks */

static inline uint64_t now(const V25 *v) { return v->cpu.cycles; }

/* clocks of fx/2 a clock of fCLK */
static inline unsigned fclk(const V25 *v) { return 1u << (v->prc & 3); }

/* ---------------------------------------------------------------- the timers */

static bool one_shot(const V25 *v) { return (v->tmc[0] & 3) == 1; }

static bool tm_running(const V25 *v, int t) { return (v->tmc[t] & 0x80) != 0; }

static uint64_t tm_div(const V25 *v, int t)
{
	if (v->tmc[t] & 0x40)
		return 128ull * fclk(v);
	return (t == 0 && one_shot(v) ? 12ull : 6ull) * fclk(v);
}

static uint64_t md_div(const V25 *v) { return ((v->tmc[0] & 0x10) ? 128ull : 12ull) * fclk(v); }

static void tm_expired(V25 *v, int t)
{
	if (t == 1)
	{
		v->request(V25_INTTU1);
		v->request(V25_INTTU2);
	}
	else
		v->request(V25_INTTU0);
}

static void timer_sync(V25 *v, int t, uint64_t at)
{
	V25::Timer *tm = &v->timer[t];
	if (tm_running(v, t) && at >= tm->edge)
	{
		const uint64_t div = tm_div(v, t);
		uint64_t k = (at - tm->edge) / div + 1;
		tm->edge += k * div;
		if (t == 0 && one_shot(v))
		{
			if (k >= tm->tm)
			{
				tm->tm = 0;
				v->tmc[0] &= (uint8_t)~0x80;
				tm_expired(v, 0);
			}
			else
				tm->tm = (uint16_t)(tm->tm - k);
		}
		else
		{
			/* the count's place in its period of MD + 1 edges, 0 where it holds 0 */
			const uint64_t period = (uint64_t)tm->md + 1;
			const uint64_t place = (period - tm->tm % period) % period + k;
			tm->tm = (uint16_t)((period - place % period) % period);
			if (place >= period)
				tm_expired(v, t);
		}
	}
	if (t == 0 && one_shot(v) && (v->tmc[0] & 0x20) && at >= tm->md_edge)
	{
		const uint64_t div = md_div(v);
		const uint64_t k = (at - tm->md_edge) / div + 1;
		tm->md_edge += k * div;
		if (k >= tm->md)
		{
			tm->md = 0;
			v->tmc[0] &= (uint8_t)~0x20;
			v->request(V25_INTTU1);
		}
		else
			tm->md = (uint16_t)(tm->md - k);
	}
}

static uint64_t timer_next(const V25 *v, int t)
{
	const V25::Timer *tm = &v->timer[t];
	uint64_t next = NEVER;
	if (tm_running(v, t))
	{
		const uint64_t div = tm_div(v, t);
		if (tm->tm)
			next = tm->edge + (uint64_t)(tm->tm - 1) * div;
		else if (t == 0 && one_shot(v))
			next = tm->edge;
		else
			next = tm->edge + (uint64_t)tm->md * div;
	}
	if (t == 0 && one_shot(v) && (v->tmc[0] & 0x20))
	{
		const uint64_t m = tm->md ? tm->md_edge + (uint64_t)(tm->md - 1) * md_div(v) : tm->md_edge;
		if (m < next)
			next = m;
	}
	return next;
}

/* ---------------------------------------------------------------- the time base counter */

static uint64_t tb_period(const V25 *v)
{
	static const uint8_t SHIFT[4] = { 10, 13, 16, 20 };
	return (1ull << SHIFT[(v->prc >> 2) & 3]) * fclk(v);
}

static void tb_sync(V25 *v, uint64_t at)
{
	const uint64_t period = tb_period(v);
	const uint64_t ticks = (at - v->tb_origin) / period;
	if (ticks > v->tb_seen)
	{
		v->tb_seen = ticks;
		v->request(V25_INTTB);
	}
}

/* ---------------------------------------------------------------- the serial channels */

static uint32_t bit_clocks(const V25 *v, const V25::Uart *u)
{
	const unsigned n = u->scc & 15;
	const unsigned g = u->brg ? u->brg : 256u;
	return (2u << (n > 8 ? 8 : n)) * g * fclk(v);
}

static unsigned frame_bits(const V25::Uart *u)
{
	unsigned bits = 1 + ((u->scm & SCM_CL) ? 8 : 7);
	if (u->scm & SCM_PRTY)
		bits++;
	return bits + ((u->scm & SCM_SL) ? 2 : 1);
}

uint32_t V25::uart_frame(int ch) const
{
	const V25::Uart *u = &uart[ch & 1];
	return bit_clocks(this, u) * frame_bits(u);
}

static bool tx_on(const V25::Uart *u) { return (u->scm & (SCM_TXRDY | SCM_MD)) == (SCM_TXRDY | 1); }

static void uart_load(V25 *v, int ch)
{
	V25::Uart *u = &v->uart[ch];
	u->shift = u->txb;
	u->tx_full = false;
	u->shifting = true;
	u->shift_end = now(v) + bit_clocks(v, u) * frame_bits(u);
	u->scs = (uint8_t)((u->scs | SCS_TXBE) & ~SCS_AS);
	v->request(ch ? V25_INTST1 : V25_INTST0);
}

static void uart_sync(V25 *v, int ch, uint64_t at)
{
	V25::Uart *u = &v->uart[ch];
	while (u->shifting && at >= u->shift_end)
	{
		u->shifting = false;
		if (v->bus.uart_tx)
			v->bus.uart_tx(v->bus.user, ch, (u->scm & SCM_CL) ? u->shift : u->shift & 0x7f);
		if (u->tx_full && tx_on(u))
		{
			const uint64_t end = u->shift_end;
			uart_load(v, ch);
			u->shift_end = end + bit_clocks(v, u) * frame_bits(u);
		}
		else
			u->scs |= SCS_AS;
	}
}

void V25::uart_rx(int ch, uint8_t data)
{
	V25::Uart *u = &uart[ch & 1];
	if ((u->scm & (SCM_RXE | SCM_MD)) != (SCM_RXE | 1))
		return;
	u->scs &= (uint8_t)~SCS_ERRORS;
	if (u->scs & SCS_RXBF)
		u->scs |= SCS_ERO;
	u->rxb = (u->scm & SCM_CL) ? data : data & 0x7f;
	u->scs |= SCS_RXBF;
	if (u->scs & SCS_ERRORS)
		request(ch ? V25_INTSER1 : V25_INTSER0);
	request(ch ? V25_INTSR1 : V25_INTSR0);
}

bool V25::uart_rx_full(int ch) const { return (uart[ch & 1].scs & SCS_RXBF) != 0; }

static uint8_t uart_read(V25 *v, int ch, unsigned r)
{
	V25::Uart *u = &v->uart[ch];
	switch (r)
	{
	case S_RXB:
		u->scs &= (uint8_t)~SCS_RXBF;
		return u->rxb;
	case S_SCM: return u->scm;
	case S_SCC: return u->scc;
	case S_BRG: return u->brg;
	case S_SCS: uart_sync(v, ch, now(v)); return u->scs | SCS_RXD;
	default:
		note_unimplemented(v, (uint32_t)(ch ? R_SER1 : R_SER0) + r);
		return 0xff;
	}
}

static void uart_write(V25 *v, int ch, unsigned r, uint8_t d)
{
	V25::Uart *u = &v->uart[ch];
	uart_sync(v, ch, now(v));
	switch (r)
	{
	case S_TXB:
		u->txb = d;
		u->tx_full = true;
		u->scs &= (uint8_t)~(SCS_TXBE | SCS_AS);
		if (tx_on(u) && !u->shifting)
			uart_load(v, ch);
		break;
	case S_SCM:
	{
		const bool was = tx_on(u);
		u->scm = d;
		if ((d & SCM_MD) != 1)
			note_unimplemented(v, (uint32_t)(ch ? R_SER1 : R_SER0) + r);
		if (!was && tx_on(u) && !u->shifting)
		{
			if (u->tx_full)
				uart_load(v, ch);
			else
				v->request(ch ? V25_INTST1 : V25_INTST0);
		}
		break;
	}
	case S_SCC: u->scc = d & 15; break;
	case S_BRG: u->brg = d; break;
	case S_SCS: break;
	default:
		note_unimplemented(v, (uint32_t)(ch ? R_SER1 : R_SER0) + r);
		break;
	}
}

/* ---------------------------------------------------------------- memory outside the chip */

/* DMA and macro service reach the external memory at every address, the internal data area's too */
static uint8_t ext_read(V25 *v, uint32_t a)
{
	a &= 0xfffff;
	const uint32_t page = a & ~0xfffu;
	for (int i = 0; i < 2; i++)
		if (page == v->page_at[i])
			return v->page_read[i] ? v->page_read[i][a & 0xfff] : v->bus.read8 ? v->bus.read8(v->bus.user, a) : 0xff;
	if (v->cpu.read_page[page >> NECV_PAGE_SHIFT])
		return v->cpu.read(a);
	return v->bus.read8 ? v->bus.read8(v->bus.user, a) : 0xff;
}

static void ext_write(V25 *v, uint32_t a, uint8_t d)
{
	a &= 0xfffff;
	const uint32_t page = a & ~0xfffu;
	for (int i = 0; i < 2; i++)
		if (page == v->page_at[i])
		{
			if (v->page_write[i])
				v->page_write[i][a & 0xfff] = d;
			else if (v->bus.write8)
				v->bus.write8(v->bus.user, a, d);
			return;
		}
	if (v->cpu.write_page[page >> NECV_PAGE_SHIFT])
		v->cpu.write(a, d);
	else if (v->bus.write8)
		v->bus.write8(v->bus.user, a, d);
}

/* ---------------------------------------------------------------- DMA */

static unsigned dma_mode(const V25::Dma *d) { return d->dmam >> 5; }

static uint32_t dma_step(uint32_t a, unsigned update, unsigned w)
{
	switch (update & 3)
	{
	case 1: return (a + w) & 0xfffff;
	case 2: return (a - w) & 0xfffff;
	default: return a;
	}
}

/* one transfer; true at the terminal count */
static bool dma_transfer(V25 *v, int ch, uint64_t *clocks)
{
	V25::Dma *d = &v->dma[ch];
	const unsigned w = (d->dmam & 0x10) ? 2 : 1;
	for (unsigned b = 0; b < w; b++)
		ext_write(v, d->dar + b, ext_read(v, d->sar + b));
	const unsigned ts = v->cpu.waits[d->sar >> NECV_PAGE_SHIFT], td = v->cpu.waits[d->dar >> NECV_PAGE_SHIFT];
	*clocks += (uint64_t)w * (4u + ts + td) * fclk(v);
	d->sar = dma_step(d->sar, d->dmac, w);
	d->dar = dma_step(d->dar, d->dmac >> 4, w);
	const bool borrow = d->tc == 0;
	d->tc--;
	if (!borrow)
		return false;
	d->dmam &= (uint8_t)~0x08;
	d->request = false;
	v->request(ch ? V25_INTD1 : V25_INTD0);
	return true;
}

static int dma_run(V25 *v)
{
	uint64_t clocks = 0;
	v->dma_pending = false;
	for (int ch = 0; ch < 2; ch++)
	{
		V25::Dma *d = &v->dma[ch];
		if (!d->request)
			continue;
		if (!(d->dmam & 0x08))
		{
			d->request = false;
			continue;
		}
		if (dma_mode(d) == 4)
		{
			while (!dma_transfer(v, ch, &clocks))
				;
		}
		else if (!dma_transfer(v, ch, &clocks))
			v->dma_pending = true;
		break;
	}
	v->dma_pending = v->dma_pending || v->dma[0].request || v->dma[1].request;
	v->cpu.cycles += clocks;
	return (int)clocks;
}

static uint8_t dma_read(V25 *v, unsigned off)
{
	const int ch = (off >> 4) & 1;
	const V25::Dma *d = &v->dma[ch];
	switch (off & 15)
	{
	case 0: case 1: case 2: return (uint8_t)(d->sar >> ((off & 3) * 8));
	case 4: case 5: case 6: return (uint8_t)(d->dar >> ((off & 3) * 8));
	case 8: case 9: return (uint8_t)(d->tc >> ((off & 1) * 8));
	default:
		note_unimplemented(v, off);
		return 0xff;
	}
}

static void dma_write(V25 *v, unsigned off, uint8_t data)
{
	const int ch = (off >> 4) & 1;
	V25::Dma *d = &v->dma[ch];
	const unsigned shift = (off & 3) * 8;
	switch (off & 15)
	{
	case 0: case 1: case 2: d->sar = ((d->sar & ~(0xffu << shift)) | (uint32_t)data << shift) & 0xfffff; break;
	case 4: case 5: case 6: d->dar = ((d->dar & ~(0xffu << shift)) | (uint32_t)data << shift) & 0xfffff; break;
	case 8: case 9: d->tc = (uint16_t)((d->tc & ~(0xffu << shift)) | (unsigned)data << shift); break;
	default: note_unimplemented(v, off); break;
	}
}

static void dmam_write(V25 *v, int ch, uint8_t data)
{
	V25::Dma *d = &v->dma[ch];
	d->dmam = data & 0xf8;
	const unsigned mode = dma_mode(d);
	if ((data & 0x08) && mode != 0 && mode != 4)
		note_unimplemented(v, ch ? R_DMAM1 : R_DMAM0);
	if ((data & 0x0c) == 0x0c && (mode == 0 || mode == 4))
	{
		d->request = true;
		v->dma_pending = true;
	}
}

/* ---------------------------------------------------------------- the event schedule */

static void sync_all(V25 *v)
{
	const uint64_t at = now(v);
	for (int t = 0; t < 2; t++)
		timer_sync(v, t, at);
	for (int ch = 0; ch < 2; ch++)
		uart_sync(v, ch, at);
	if (!(v->ic[V25_INTTB] & IC_MK))
		tb_sync(v, at);
}

/* whether a timer's expiry reaches the CPU: a source unmasked; a masked one's flag is caught up as it is read */
static bool timer_heard(const V25 *v, int t)
{
	static const uint8_t SOURCES[2][2] = { { V25_INTTU0, V25_INTTU1 }, { V25_INTTU1, V25_INTTU2 } };
	for (uint8_t n : SOURCES[t])
		if (!(v->ic[n] & IC_MK))
			return true;
	return false;
}

static void reschedule(V25 *v)
{
	uint64_t next = NEVER;
	for (int t = 0; t < 2; t++)
	{
		const uint64_t e = timer_heard(v, t) ? timer_next(v, t) : NEVER;
		if (e < next)
			next = e;
	}
	for (int ch = 0; ch < 2; ch++)
		if (v->uart[ch].shifting && v->uart[ch].shift_end < next)
			next = v->uart[ch].shift_end;
	if (!(v->ic[V25_INTTB] & IC_MK))
	{
		const uint64_t t = v->tb_origin + (v->tb_seen + 1) * tb_period(v);
		if (t < next)
			next = t;
	}
	v->next_event = next;
}

/* ---------------------------------------------------------------- ports */

static uint8_t port_read(V25 *v, int n)
{
	const uint8_t pins = v->bus.read_port ? v->bus.read_port(v->bus.user, n) : 0xff;
	if (n == 1)
	{
		const uint8_t in = v->pm[1] | 0x0f;
		return (uint8_t)((((pins & 0xf0) | (v->p1_pins & 0x0f)) & in) | (v->port[1] & ~in));
	}
	return (uint8_t)((pins & v->pm[n]) | (v->port[n] & ~v->pm[n]));
}

static void port_out(V25 *v, int n)
{
	if (v->bus.write_port)
		v->bus.write_port(v->bus.user, n, v->port[n], (uint8_t)~(v->pm[n] | v->pmc[n] | (n == 1 ? 0x0f : 0)));
}

void V25::set_p1(uint8_t levels)
{
	const uint8_t old = p1_pins;
	p1_pins = levels;
	const uint8_t rise = levels & ~old, fall = ~levels & old;
	for (int n = 0; n < 4; n++)
	{
		const uint8_t m = (uint8_t)(1u << n);
		const bool edge = (intm >> (2 * n)) & 1 ? (rise & m) != 0 : (fall & m) != 0;
		if (!edge)
			continue;
		if (n == 0)
			nmi_pending = true;
		else
			request((unsigned)V25_INTP0 + (unsigned)(n - 1));
	}
}

/* ---------------------------------------------------------------- the waits */

/* a WTC field's wait states, READY's taken as its two */
static unsigned field_waits(const V25 *v, unsigned field)
{
	const unsigned w = (v->wtc >> (2 * field)) & 3;
	return w == 3 ? 2 : w;
}

static void update_waits(V25 *v)
{
	for (uint32_t a = 0; a < 0x100000; a += 1u << NECV_PAGE_SHIFT)
	{
		const unsigned block = a >> 17;
		v->cpu.waits[a >> NECV_PAGE_SHIFT] = (uint8_t)field_waits(v, block >= 6 ? 6 : block);
	}
	v->cpu.io_waits = (uint8_t)field_waits(v, 7);
	v->cpu.ram_enabled = (v->prc & 0x40) != 0;
}

/* ---------------------------------------------------------------- the internal data area's pages */

/* gives the pages' data maps back, then takes those of the IDB's page and FFFFF's */
static void take_pages(V25 *v)
{
	if (v->pages_taken)
		for (int i = 1; i >= 0; i--)
		{
			const uint32_t page = v->page_at[i] >> NECV_PAGE_SHIFT;
			v->cpu.read_page[page] = v->page_read[i];
			v->cpu.write_page[page] = v->page_write[i];
		}
	v->page_at[0] = (uint32_t)v->idb << 12;
	v->page_at[1] = 0xff000u;
	for (int i = 0; i < 2; i++)
	{
		const uint32_t page = v->page_at[i] >> NECV_PAGE_SHIFT;
		if (i == 1 && v->page_at[1] == v->page_at[0])
		{
			v->page_read[1] = v->page_read[0];
			v->page_write[1] = v->page_write[0];
			continue;
		}
		v->page_read[i] = v->cpu.read_page[page];
		v->page_write[i] = v->cpu.write_page[page];
		v->cpu.read_page[page] = nullptr;
		v->cpu.write_page[page] = nullptr;
	}
	v->pages_taken = true;
	v->cpu.sfr_base = (uint32_t)v->idb << 12 | 0xf00u;
}

/* ---------------------------------------------------------------- the SFRs */

static int source_of(unsigned off, bool ms)
{
	for (int n = 0; n < V25_SOURCES; n++)
		if ((ms ? SOURCE[n].ms : SOURCE[n].ic) == off && (!ms || SOURCE[n].ms))
			return n;
	return -1;
}

uint8_t V25::sfr_read(uint32_t address)
{
	if ((address & 0xfffff) == 0xfffff)
		return idb;
	const unsigned off = address & 0x1ff;
	if (off < 0x100)
		return cpu.rf[off];
	const unsigned r = off & 0xff;
	sync_all(this);
	const int ics = source_of(r, false);
	if (ics >= 0)
	{
		const uint8_t bits = ic_bits((unsigned)ics);
		return (uint8_t)((ic[ics] & bits) | (IC_PR & ~bits));
	}
	const int mss = source_of(r, true);
	if (mss >= 0)
		return msc[mss];
	if (r >= R_SER0 && r < R_SER0 + 0x0c)
		return uart_read(this, 0, r - R_SER0);
	if (r >= R_SER1 && r < R_SER1 + 0x0c)
		return uart_read(this, 1, r - R_SER1);
	if (r >= R_DMA0 && r < R_DMA1 + 0x10)
		return dma_read(this, r);
	switch (r)
	{
	case R_P0: return port_read(this, 0);
	case R_P1: return port_read(this, 1);
	case R_P2: return port_read(this, 2);
	case R_PM0: case R_PM1: case R_PM2: return pm[(r - R_PM0) >> 3];
	case R_PMC0: case R_PMC1: case R_PMC2: return pmc[(r - R_PMC0) >> 3];
	case R_PT: return bus.read_pt ? bus.read_pt(bus.user, pmt & 15 ? pmt & 15u : 16u) : 0;
	case R_PMT: return pmt;
	case R_INTM: return intm;
	case R_TM0: case R_TM0 + 1: return (uint8_t)(timer[0].tm >> ((r & 1) * 8));
	case R_MD0: case R_MD0 + 1: return (uint8_t)(timer[0].md >> ((r & 1) * 8));
	case R_TM1: case R_TM1 + 1: return (uint8_t)(timer[1].tm >> ((r & 1) * 8));
	case R_MD1: case R_MD1 + 1: return (uint8_t)(timer[1].md >> ((r & 1) * 8));
	case R_TMC0: return tmc[0];
	case R_TMC1: return tmc[1];
	case R_DMAC0: return dma[0].dmac;
	case R_DMAM0: return dma[0].dmam & (uint8_t)~0x04;
	case R_DMAC1: return dma[1].dmac;
	case R_DMAM1: return dma[1].dmam & (uint8_t)~0x04;
	case R_STBC: return stbc;
	case R_RFM: return rfm;
	case R_WTC: case R_WTC + 1: return (uint8_t)(wtc >> ((r & 1) * 8));
	case R_FLAG: return (uint8_t)((cpu.f1 ? 0x20 : 0) | (cpu.f0 ? 0x08 : 0));
	case R_PRC: return prc;
	case R_IRQS: return irqs;
	case R_ISPR: return ispr;
	case R_IDB: return idb;
	default:
		note_unimplemented(this, r);
		return 0xff;
	}
}

static void timer_start(V25 *v, int t)
{
	V25::Timer *tm = &v->timer[t];
	if (!(t == 0 && one_shot(v)))
		tm->tm = tm->md;
	tm->edge = now(v) + tm_div(v, t);
}

void V25::sfr_write(uint32_t address, uint8_t d)
{
	if ((address & 0xfffff) == 0xfffff)
	{
		idb = d;
		take_pages(this);
		return;
	}
	const unsigned off = address & 0x1ff;
	if (off < 0x100)
	{
		cpu.rf[off] = d;
		return;
	}
	const unsigned r = off & 0xff;
	sync_all(this);
	const int ics = source_of(r, false);
	const int mss = source_of(r, true);
	if (ics >= 0)
	{
		const uint8_t bits = ic_bits((unsigned)ics);
		ic[ics] = d & bits;
	}
	else if (mss >= 0)
		msc[mss] = d & 0xf7;
	else if (r >= R_SER0 && r < R_SER0 + 0x0c)
		uart_write(this, 0, r - R_SER0, d);
	else if (r >= R_SER1 && r < R_SER1 + 0x0c)
		uart_write(this, 1, r - R_SER1, d);
	else if (r >= R_DMA0 && r < R_DMA1 + 0x10)
		dma_write(this, r, d);
	else switch (r)
	{
	case R_P0: case R_P1: case R_P2:
		port[(r - R_P0) >> 3] = d;
		port_out(this, (r - R_P0) >> 3);
		break;
	case R_PM0: case R_PM1: case R_PM2:
		pm[(r - R_PM0) >> 3] = d;
		port_out(this, (r - R_PM0) >> 3);
		break;
	case R_PMC0: case R_PMC1: case R_PMC2:
		pmc[(r - R_PMC0) >> 3] = d;
		if (d)
			note_unimplemented(this, r);
		port_out(this, (r - R_PMC0) >> 3);
		break;
	case R_PMT: pmt = d & 15; break;
	case R_INTM: intm = d & 0x55; break;
	case R_TM0: case R_TM0 + 1: case R_TM1: case R_TM1 + 1:
	{
		Timer *tm = &timer[r >= R_TM1];
		const unsigned shift = (r & 1) * 8;
		tm->tm = (uint16_t)((tm->tm & ~(0xffu << shift)) | (unsigned)d << shift);
		break;
	}
	case R_MD0: case R_MD0 + 1: case R_MD1: case R_MD1 + 1:
	{
		Timer *tm = &timer[r >= R_MD1];
		const unsigned shift = (r & 1) * 8;
		tm->md = (uint16_t)((tm->md & ~(0xffu << shift)) | (unsigned)d << shift);
		break;
	}
	case R_TMC0:
	{
		const uint8_t old = tmc[0];
		tmc[0] = d;
		if (d & 0x0c)
			note_unimplemented(this, r);
		if ((d & 0x80) && (!(old & 0x80) || !one_shot(this)))
			timer_start(this, 0);
		if (one_shot(this) && (d & 0x20) && !(old & 0x20))
			timer[0].md_edge = now(this) + md_div(this);
		break;
	}
	case R_TMC1:
		tmc[1] = d & 0xc0;
		if (d & 0x80)
			timer_start(this, 1);
		break;
	case R_DMAC0: dma[0].dmac = d & 0x33; break;
	case R_DMAM0: dmam_write(this, 0, d); break;
	case R_DMAC1: dma[1].dmac = d & 0x33; break;
	case R_DMAM1: dmam_write(this, 1, d); break;
	case R_STBC: stbc |= d & 1; break;
	case R_RFM: rfm = d; break;
	case R_WTC: case R_WTC + 1:
	{
		const unsigned shift = (r & 1) * 8;
		wtc = (uint16_t)((wtc & ~(0xffu << shift)) | (unsigned)d << shift);
		update_waits(this);
		break;
	}
	case R_FLAG:
		cpu.f1 = (d >> 5) & 1;
		cpu.f0 = (d >> 3) & 1;
		break;
	case R_PRC:
	{
		if ((d & 3) == 3)
			note_unimplemented(this, r);
		const bool tb = (d ^ prc) & 0x0f;
		prc = d & 0x4f;
		cpu.ram_enabled = (prc & 0x40) != 0;
		if (tb)
		{
			tb_origin = now(this);
			tb_seen = 0;
		}
		break;
	}
	case R_IDB:
		idb = d;
		take_pages(this);
		break;
	default:
		note_unimplemented(this, r);
		break;
	}
	reschedule(this);
}

/* ---------------------------------------------------------------- the bus */

static bool internal(const V25 *v, uint32_t a)
{
	if (a == 0xfffff)
		return true;
	const uint32_t base = v->idb_base();
	if ((a & ~0xffu) == base + 0x100)
		return true;
	return (a & ~0xffu) == base && (v->prc & 0x40);
}

static uint8_t bus_read8(void *user, uint32_t a)
{
	V25 *v = static_cast<V25 *>(user);
	a &= 0xfffff;
	if (internal(v, a))
		return v->sfr_read(a);
	return ext_read(v, a);
}

static void bus_write8(void *user, uint32_t a, uint8_t d)
{
	V25 *v = static_cast<V25 *>(user);
	a &= 0xfffff;
	if (internal(v, a))
		v->sfr_write(a, d);
	else
		ext_write(v, a, d);
}

static uint8_t bus_fetch8(void *user, uint32_t a)
{
	V25 *v = static_cast<V25 *>(user);
	a &= 0xfffff;
	const uint32_t page = a & ~0xfffu;
	for (int i = 0; i < 2; i++)
		if (page == v->page_at[i] && v->page_read[i])
			return v->page_read[i][a & 0xfff];
	return v->bus.read8 ? v->bus.read8(v->bus.user, a) : 0xff;
}

static uint8_t bus_in8(void *user, uint16_t port)
{
	V25 *v = static_cast<V25 *>(user);
	return v->bus.in8 ? v->bus.in8(v->bus.user, port) : 0xff;
}

static void bus_out8(void *user, uint16_t port, uint8_t d)
{
	V25 *v = static_cast<V25 *>(user);
	if (v->bus.out8)
		v->bus.out8(v->bus.user, port, d);
}

static void bus_fint(void *user)
{
	V25 *v = static_cast<V25 *>(user);
	if (v->ispr)
		v->ispr &= (uint8_t)(v->ispr - 1);
}

void V25::init(const V25::Bus *wiring)
{
	memset(this, 0, sizeof(*this));
	bus = *wiring;
	const Necv::Bus cb = { bus_fetch8, bus_read8, bus_write8, bus_in8, bus_out8, bus_fint, nullptr, this };
	cpu.init(&cb);
}

void V25::reset()
{
	const uint64_t at = now(this);
	cpu.reset();
	idb = 0xff;
	take_pages(this);
	for (unsigned n = 0; n < V25_SOURCES; n++)
		ic[n] = (uint8_t)((IC_MK | IC_PR) & ic_bits(n));
	ispr = 0;
	irqs = 0;
	intm = 0;
	nmi_pending = false;
	for (int t = 0; t < 2; t++)
	{
		timer[t].edge = timer[t].md_edge = at;
	}
	tmc[0] = tmc[1] = 0;
	for (int ch = 0; ch < 2; ch++)
	{
		dma[ch].dmam = 0;
		dma[ch].request = false;
		V25::Uart *u = &uart[ch];
		u->scm = u->scc = u->brg = 0;
		u->scs = SCS_AS | SCS_TXBE;
		u->tx_full = false;
		u->shifting = false;
	}
	dma_pending = false;
	dma_yield = false;
	for (int n = 0; n < V25_PORTS; n++)
	{
		pm[n] = 0xff;
		pmc[n] = 0;
	}
	pmt = 0;
	prc = 0x4e;
	rfm = 0xfc;
	wtc = 0xffff;
	tb_origin = at;
	tb_seen = 0;
	update_waits(this);
	reschedule(this);
}

/* ---------------------------------------------------------------- the interrupt controller */

static int pending_source(const V25 *v)
{
	int best = -1;
	unsigned best_level = 8;
	for (unsigned n = 0; n < V25_SOURCES; n++)
	{
		if ((v->ic[n] & (IC_IF | IC_MK)) != IC_IF)
			continue;
		const unsigned l = level(v, n);
		if (l < best_level)
		{
			best = (int)n;
			best_level = l;
		}
	}
	if (best >= 0 && (v->ispr & ((2u << best_level) - 1)))
		return -1;
	return best;
}

static bool any_unmasked(const V25 *v)
{
	for (unsigned n = 0; n < V25_SOURCES; n++)
		if ((v->ic[n] & (IC_IF | IC_MK)) == IC_IF)
			return true;
	return false;
}

/* a transfer between the SFR at SFRP and the memory at MSS:MSP, by the channel the source's register names */
static int macro_service(V25 *v, unsigned n)
{
	const uint8_t m = v->msc[n];
	uint8_t *ch = &v->cpu.rf[(m & 7) * 8];
	const unsigned mode = m >> 5;
	const bool to_memory = (m & 0x10) != 0;
	const uint16_t msp = (uint16_t)(ch[4] | ch[5] << 8), mss = (uint16_t)(ch[6] | ch[7] << 8);
	const uint32_t sfr = v->cpu.sfr_base + ch[1];
	const uint32_t at = (((uint32_t)mss << 4) + msp) & 0xfffff;
	v->macro_services++;
	if (mode != 0 && mode != 1 && mode != 4)
	{
		note_unimplemented(v, SOURCE[n].ms);
		v->ic[n] &= (uint8_t)~IC_IF;
		return 0;
	}
	const unsigned bytes = mode == 1 ? 2 : 1;
	uint8_t data = 0;
	for (unsigned b = 0; b < bytes; b++)
	{
		if (to_memory)
		{
			data = v->sfr_read(sfr + b);
			ext_write(v, at + b, data);
		}
		else
		{
			data = ext_read(v, at + b);
			v->sfr_write(sfr + b, data);
		}
	}
	const uint16_t next = (uint16_t)(msp + bytes);
	ch[4] = (uint8_t)next;
	ch[5] = (uint8_t)(next >> 8);
	ch[0]--;
	if (ch[0] == 0 || (mode == 4 && data == ch[2]))
		v->ic[n] &= (uint8_t)~IC_MS;
	else
		v->ic[n] &= (uint8_t)~IC_IF;
	v->irqs = SOURCE[n].vector;
	const unsigned t = v->cpu.waits[at >> NECV_PAGE_SHIFT];
	const bool ram = (v->prc & 0x40) != 0;
	unsigned clocks;
	if (mode == 4)
		clocks = (to_memory ? (ram ? 37 : 34) : 27) + t;
	else if (mode == 1)
		clocks = (to_memory ? 22 : (ram ? 26 : 21)) + 2 * t;
	else
		clocks = (to_memory ? (ram ? 22 : 20) : (ram ? 24 : 19)) + t;
	return (int)(11 + clocks);
}

/* the hardware acknowledgement before the vector or the bank switch */
constexpr int ACKNOWLEDGE = 11;

static int take_interrupt(V25 *v)
{
	Necv25 *c = &v->cpu;
	if (c->no_irq)
		return 0;
	if (v->nmi_pending)
	{
		v->nmi_pending = false;
		v->irqs = NECV_VEC_NMI;
		return 18 + c->vector(NECV_VEC_NMI, c->pc);
	}
	const int n = pending_source(v);
	if (n < 0 || (!(v->ic[n] & IC_MS) && !c->ie))
		return 0;
	return v->accept((unsigned)n);
}

int V25::accept(unsigned n)
{
	if (n >= V25_SOURCES)
		return 0;
	if (ic[n] & IC_MS)
		return macro_service(this, n);
	const uint8_t was = ic[n];
	const unsigned l = level(this, n);
	ic[n] &= (uint8_t)~IC_IF;
	ispr |= (uint8_t)(1u << l);
	irqs = SOURCE[n].vector;
	if (was & IC_ENCS)
		return ACKNOWLEDGE + cpu.bank_entry(l, cpu.pc);
	return ACKNOWLEDGE + cpu.vector(SOURCE[n].vector, cpu.pc);
}

int V25::step()
{
	Necv25 *c = &cpu;
	if (c->cycles >= next_event)
	{
		sync_all(this);
		reschedule(this);
	}
	if (dma_pending && !dma_yield)
	{
		const int clocks = dma_run(this);
		dma_yield = dma_pending;
		if (clocks)
			return clocks;
	}
	dma_yield = false;
	if (c->halted)
	{
		if (nmi_pending || (any_unmasked(this) && !c->stopped))
			c->halted = false;
		else
			return 0;
	}
	int clocks = take_interrupt(this);
	if (!clocks)
		clocks = c->step();
	else
		c->cycles += clocks;
	const unsigned mul = fclk(this);
	if (mul > 1)
	{
		c->cycles += (uint64_t)clocks * (mul - 1);
		clocks *= (int)mul;
	}
	return clocks;
}

void V25::run(uint64_t until)
{
	Necv25 *c = &cpu;
	while (c->cycles < until)
	{
		if (step() == 0 && c->halted)
		{
			const uint64_t next = next_event < until ? next_event : until;
			c->cycles = next > c->cycles ? next : c->cycles;
			if (c->cycles >= next_event)
			{
				sync_all(this);
				reschedule(this);
			}
		}
	}
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	V25 *v = static_cast<V25 *>(user);
	take_pages(v);
	update_waits(v);
	return true;
}

void V25::state(StateRegistry *reg)
{
	cpu.state(reg);
	reg->array(101, ic);
	reg->array(102, msc);
	reg->var(103, ispr);
	reg->var(104, irqs);
	reg->var(105, intm);
	reg->flag(106, nmi_pending);
	reg->var(107, p1_pins);
	for (int t = 0; t < 2; t++)
	{
		reg->var(110 + 4 * t, timer[t].tm);
		reg->var(111 + 4 * t, timer[t].md);
		reg->var(112 + 4 * t, timer[t].edge);
		reg->var(113 + 4 * t, timer[t].md_edge);
	}
	reg->array(120, tmc);
	reg->var(121, tb_origin);
	reg->var(122, tb_seen);
	for (int ch = 0; ch < 2; ch++)
	{
		V25::Uart *u = &uart[ch];
		const int b = 130 + 12 * ch;
		reg->var(b, u->scm);
		reg->var(b + 1, u->scc);
		reg->var(b + 2, u->brg);
		reg->var(b + 3, u->scs);
		reg->var(b + 4, u->txb);
		reg->var(b + 5, u->rxb);
		reg->flag(b + 6, u->tx_full);
		reg->flag(b + 7, u->shifting);
		reg->var(b + 8, u->shift);
		reg->var(b + 9, u->shift_end);
	}
	for (int ch = 0; ch < 2; ch++)
	{
		V25::Dma *d = &dma[ch];
		const int b = 160 + 8 * ch;
		reg->var(b, d->sar);
		reg->var(b + 1, d->dar);
		reg->var(b + 2, d->tc);
		reg->var(b + 3, d->dmac);
		reg->var(b + 4, d->dmam);
		reg->flag(b + 5, d->request);
	}
	reg->flag(180, dma_pending);
	reg->flag(191, dma_yield);
	reg->array(181, port);
	reg->array(182, pm);
	reg->array(183, pmc);
	reg->var(184, pmt);
	reg->var(185, prc);
	reg->var(186, rfm);
	reg->var(187, stbc);
	reg->var(188, idb);
	reg->var(189, wtc);
	reg->var(190, next_event);
	reg->after_load(state_restored, this);
}

}
