#include <string.h>
#include "cpu/sh2.h"
#include "cpu/sh2_jit.h"
#include "cpu/sh2_priv.h"
#include "core/state.h"

enum
{
	DMA_DE = 0x0001, DMA_TE = 0x0002, DMA_IE = 0x0004, DMA_TS = 0x0008,
	DMA_TM = 0x0010, DMA_DS = 0x0020
};

enum
{
	TSR_IMFA = 0x01, TSR_OVF = 0x04
};

enum
{
	O_SCI0 = 0xc0, O_SCI1 = 0xc8,
	O_ADDR = 0xe0, O_ADCSR_M = 0xe8, O_ADCR_M = 0xe9, O_ADCSR = 0xf8, O_ADCR = 0xf9,
	O_TSTR = 0x100, O_TSNC = 0x101, O_TMDR = 0x102, O_TFCR = 0x103, O_TOCR = 0x131,
	O_DMA = 0x140, O_DMAOR = 0x148,
	O_IPR = 0x184, O_ICR = 0x18e,
	O_UBC = 0x190,
	O_BSC = 0x1a0, O_RCR = 0x1ac, O_RTCSR = 0x1ae, O_RTCNT = 0x1b0, O_RTCOR = 0x1b2,
	O_WDT = 0x1b8, O_RSTCSR = 0x1ba, O_SBYCR = 0x1bc,
	O_PADR = 0x1c0, O_PBDR = 0x1c2, O_PAIOR = 0x1c4, O_PBIOR = 0x1c6, O_PFC = 0x1c8, O_PCDR = 0x1d0,
	O_CASCR = 0x1ee, O_TPC = 0x1f0
};

static const uint16_t itu_base[SH7034_ITU_CHANNELS] = { 0x104, 0x10e, 0x118, 0x122, 0x132 };

enum
{
	ITU_TCR, ITU_TIOR, ITU_TIER, ITU_TSR
};

static const int adc_vector = 109;
static const int rt_vector = 113;

/* ------------------------------------------------------------------ */
/* the interrupt controller                                           */
/* ------------------------------------------------------------------ */

int sh7034_vector_level(const sh2_t *cpu, int vector)
{
	const uint16_t *ipr = cpu->ipr;
	switch (vector)
	{
	case 11: return 16;
	case 12: return 15;
	case 64: return (ipr[0] >> 12) & 15;
	case 65: return (ipr[0] >> 8) & 15;
	case 66: return (ipr[0] >> 4) & 15;
	case 67: return ipr[0] & 15;
	case 68: return (ipr[1] >> 12) & 15;
	case 69: return (ipr[1] >> 8) & 15;
	case 70: return (ipr[1] >> 4) & 15;
	case 71: return ipr[1] & 15;
	case 72: case 74: return (ipr[2] >> 12) & 15;
	case 76: case 78: return (ipr[2] >> 8) & 15;
	case 80: case 81: case 82: return (ipr[2] >> 4) & 15;
	case 84: case 85: case 86: return ipr[2] & 15;
	case 88: case 89: case 90: return (ipr[3] >> 12) & 15;
	case 92: case 93: case 94: return (ipr[3] >> 8) & 15;
	case 96: case 97: case 98: return (ipr[3] >> 4) & 15;
	case 100: case 101: case 102: case 103: return ipr[3] & 15;
	case 104: case 105: case 106: case 107: return (ipr[4] >> 12) & 15;
	case 108: case 109: return (ipr[4] >> 8) & 15;
	case 112: case 113: return (ipr[4] >> 4) & 15;
	default: return 0;
	}
}

void sh7034_nmi(sh2_t *cpu)
{
	cpu->y.dmaor |= 2;
	for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
	{
		cpu->y.dma[n].active = false;
		cpu->y.dma[n].timer = 0;
	}
}

/* ------------------------------------------------------------------ */
/* the integrated timer pulse unit                                    */
/* ------------------------------------------------------------------ */

static bool itu_compare(const sh7034_itu_t *c, int tmdr_pwm, int i)
{
	if (tmdr_pwm)
		return true;
	return !(c->tior & (i ? 0x40 : 0x04));
}

static bool itu_pwm(const sh7034_t *y, int n)
{
	return (y->tmdr >> n) & 1;
}

static bool itu_buffered(const sh7034_t *y, int n, int i)
{
	if (n < 3)
		return false;
	return (y->tfcr >> ((n - 3) * 2 + i)) & 1;
}

static int itu_clear_source(const sh7034_itu_t *c)
{
	switch ((c->tcr >> 5) & 3)
	{
	case 1: return 0;
	case 2: return 1;
	default: return -1;
	}
}

static bool itu_clear_sync(const sh7034_itu_t *c)
{
	return ((c->tcr >> 5) & 3) == 3;
}

static bool itu_synchronized(const sh7034_t *y, int n)
{
	return (y->tsnc >> n) & 1;
}

static bool itu_clock(const sh7034_itu_t *c, int *shift)
{
	if (c->tcr & 4)
		return false;
	*shift = c->tcr & 3;
	return true;
}

static void itu_requests(sh2_t *cpu, int n)
{
	sh7034_itu_t *c = &cpu->y.itu[n];
	const uint8_t want = (uint8_t)(c->tsr & c->tier & 7);
	const uint8_t rise = (uint8_t)(want & ~c->req);
	const uint8_t fall = (uint8_t)(c->req & ~want);
	c->req = want;
	for (int s = 0; s < 3; s++)
	{
		if (rise & (1u << s))
			sh2_intc_raise(cpu, 80 + 4 * n + s);
		if (fall & (1u << s))
			sh2_intc_clear(cpu, 80 + 4 * n + s);
	}
}

static void itu_event(sh2_t *cpu, int n, int s)
{
	sh7034_itu_t *c = &cpu->y.itu[n];
	c->tsr |= (uint8_t)(1u << s);
	if (c->tier & (1u << s))
	{
		c->req |= (uint8_t)(1u << s);
		sh2_intc_raise(cpu, 80 + 4 * n + s);
	}
}

static void itu_edge(sh2_t *cpu, int n)
{
	sh7034_t *y = &cpu->y;
	sh7034_itu_t *c = &y->itu[n];
	const int source = itu_clear_source(c);
	const uint16_t old = c->tcnt;
	const int pwm = itu_pwm(y, n);
	bool matched[2] = { false, false };
	bool clear = false;

	for (int i = 0; i < 2; i++)
		if (itu_compare(c, pwm, i) && old == c->gr[i])
		{
			matched[i] = true;
			itu_event(cpu, n, i);
		}
	if (source >= 0 && matched[source])
		clear = true;
	for (int i = 0; i < 2; i++)
		if (matched[i] && itu_buffered(y, n, i))
			c->gr[i] = c->br[i];
	c->tcnt = clear ? 0 : (uint16_t)(old + 1);
	if (clear && itu_synchronized(y, n))
		y->sync_cleared |= (uint8_t)(1u << n);
	if (old == 0xffff)
		itu_event(cpu, n, 2);
}

static uint32_t itu_edges_to_event(const sh7034_t *y, const sh7034_itu_t *c, int n, bool all)
{
	const int source = itu_clear_source(c);
	const int pwm = itu_pwm(y, n);
	uint32_t best = UINT32_MAX;
	for (int i = 0; i < 2; i++)
	{
		uint32_t e;
		if (!itu_compare(c, pwm, i))
			continue;
		if (!all && !(c->tier & (1u << i)) && source != i)
			continue;
		e = (uint32_t)(uint16_t)(c->gr[i] - c->tcnt) + 1;
		if (e < best)
			best = e;
	}
	if (all || (c->tier & TSR_OVF))
	{
		const uint32_t e = 0x10000u - c->tcnt;
		if (e < best)
			best = e;
	}
	return best;
}

static uint64_t edge_count(uint64_t from, uint64_t to, int shift)
{
	return (to >> shift) - (from >> shift);
}

static uint64_t cycles_to_edge(uint64_t now, int shift, uint64_t k)
{
	const uint64_t first = ((now >> shift) + 1) << shift;
	return first - now + ((k - 1) << shift);
}

static bool itu_quiet(const sh7034_t *y, int n)
{
	return !(y->itu[n].tier & 7) && !itu_synchronized(y, n);
}

static void itu_advance_quiet(sh2_t *cpu, int n, uint64_t edges)
{
	sh7034_t *y = &cpu->y;
	sh7034_itu_t *c = &y->itu[n];
	const bool clears = itu_clear_source(c) >= 0;
	uint64_t mark = 0;
	uint8_t tsr = 0;
	uint16_t gr[2] = { 0, 0 };
	bool marked = false, skipped = false;
	while (edges)
	{
		const uint32_t e = itu_edges_to_event(y, c, n, true);
		if (edges < e)
		{
			c->tcnt = (uint16_t)(c->tcnt + edges);
			return;
		}
		c->tcnt = (uint16_t)(c->tcnt + (e - 1));
		itu_edge(cpu, n);
		edges -= e;
		if (!clears || skipped || c->tcnt)
			continue;
		if (marked && c->tsr == tsr && c->gr[0] == gr[0] && c->gr[1] == gr[1])
		{
			edges %= mark - edges;
			skipped = true;
			continue;
		}
		marked = true;
		mark = edges;
		tsr = c->tsr;
		gr[0] = c->gr[0];
		gr[1] = c->gr[1];
	}
}

static void itu_tick(sh2_t *cpu, uint64_t from, uint64_t to)
{
	sh7034_t *y = &cpu->y;
	uint8_t loud = 0;
	uint64_t t = from;

	for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
	{
		int shift;
		if (!y->itu[n].active || !itu_clock(&y->itu[n], &shift))
			continue;
		if (itu_quiet(y, n))
			itu_advance_quiet(cpu, n, edge_count(from, to, shift));
		else
			loud |= (uint8_t)(1u << n);
	}
	if (!loud)
		return;

	while (t < to)
	{
		uint64_t step = to - t;

		for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
		{
			const sh7034_itu_t *c = &y->itu[n];
			int shift = 0;
			if (!((loud >> n) & 1))
				continue;
			itu_clock(c, &shift);
			{
				const uint64_t when = cycles_to_edge(t, shift, itu_edges_to_event(y, c, n, true));
				if (when < step)
					step = when;
			}
		}

		for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
		{
			sh7034_itu_t *c = &y->itu[n];
			int shift = 0;
			uint64_t edges;
			if (!((loud >> n) & 1))
				continue;
			itu_clock(c, &shift);
			edges = edge_count(t, t + step, shift);
			if (!edges)
				continue;
			if (edges < itu_edges_to_event(y, c, n, true))
			{
				c->tcnt = (uint16_t)(c->tcnt + edges);
				continue;
			}
			c->tcnt = (uint16_t)(c->tcnt + (edges - 1));
			itu_edge(cpu, n);
		}

		if (y->sync_cleared)
		{
			for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
				if (itu_synchronized(y, n) && itu_clear_sync(&y->itu[n]) && (y->sync_cleared & ~(1u << n)))
					y->itu[n].tcnt = 0;
			y->sync_cleared = 0;
		}
		t += step;
	}
}

static uint32_t itu_horizon(const sh2_t *cpu)
{
	const sh7034_t *y = &cpu->y;
	uint32_t best = UINT32_MAX;
	for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
	{
		const sh7034_itu_t *c = &y->itu[n];
		int shift;
		uint32_t e;
		uint64_t cycles;
		if (!c->active || !itu_clock(c, &shift) || itu_quiet(y, n))
			continue;
		e = itu_edges_to_event(y, c, n, false);
		if (e == UINT32_MAX)
			continue;
		cycles = cycles_to_edge(y->phi, shift, e);
		if (cycles < best)
			best = (uint32_t)cycles;
	}
	return best;
}

static void itu_tcnt_write(sh2_t *cpu, int n, uint16_t data)
{
	sh7034_t *y = &cpu->y;
	y->itu[n].tcnt = data;
	if (itu_synchronized(y, n))
		for (int m = 0; m < SH7034_ITU_CHANNELS; m++)
			if (m != n && itu_synchronized(y, m))
				y->itu[m].tcnt = data;
}

/* ------------------------------------------------------------------ */
/* the refresh timer                                                  */
/* ------------------------------------------------------------------ */

static int rt_shift(const sh7034_t *y)
{
	static const signed char shifts[8] = { -1, 1, 3, 5, 7, 9, 11, 12 };
	return shifts[(y->rtcsr >> 3) & 7];
}

static void rt_requests(sh2_t *cpu)
{
	sh7034_t *y = &cpu->y;
	const bool want = (y->rtcsr & 0xc0) == 0xc0;
	if (want == y->rt_req)
		return;
	y->rt_req = want;
	sh2_intc_set(cpu, rt_vector, want);
}

static void rt_tick(sh2_t *cpu, uint64_t from, uint64_t to)
{
	sh7034_t *y = &cpu->y;
	const int shift = rt_shift(y);
	uint64_t edges;
	if (shift < 0)
		return;
	edges = edge_count(from, to, shift);
	while (edges)
	{
		const uint32_t e = (uint32_t)(uint8_t)(y->rtcor - y->rtcnt) + 1;
		if (edges < e)
		{
			y->rtcnt = (uint8_t)(y->rtcnt + edges);
			break;
		}
		edges -= e;
		y->rtcnt = 0;
		y->rtcsr |= 0x80;
		if (y->rtcsr & 0x40)
		{
			y->rt_req = true;
			sh2_intc_raise(cpu, rt_vector);
		}
	}
}

static uint32_t rt_horizon(const sh7034_t *y)
{
	const int shift = rt_shift(y);
	if (shift < 0 || !(y->rtcsr & 0x40))
		return UINT32_MAX;
	return (uint32_t)cycles_to_edge(y->phi, shift, (uint32_t)(uint8_t)(y->rtcor - y->rtcnt) + 1);
}

/* ------------------------------------------------------------------ */
/* the A/D converter                                                  */
/* ------------------------------------------------------------------ */

static void adc_requests(sh2_t *cpu)
{
	sh7034_t *y = &cpu->y;
	const bool want = (y->adc_csr & 0xc0) == 0xc0;
	if (want == y->adc_req)
		return;
	y->adc_req = want;
	sh2_intc_set(cpu, adc_vector, want);
}

static uint32_t adc_conversion(const sh7034_t *y)
{
	const uint32_t one = (y->adc_csr & 0x08) ? 134u : 266u;
	const uint32_t n = (y->adc_csr & 0x10) ? (uint32_t)(y->adc_csr & 3) + 1u : 1u;
	return one * n;
}

static uint16_t adc_sample(sh2_t *cpu, int channel)
{
	const uint16_t v = cpu->bus.read_adc ? cpu->bus.read_adc(cpu->bus.user, channel) : 0;
	return (uint16_t)(v & 0x3ff);
}

static void adc_csr_write(sh2_t *cpu, uint8_t data)
{
	sh7034_t *y = &cpu->y;
	const bool was = (y->adc_csr & 0x20) != 0;
	y->adc_csr = (uint8_t)((y->adc_csr & data & 0x80) | (data & 0x7f));
	adc_requests(cpu);
	if ((y->adc_csr & 0x20) && !was)
		y->adc_timer = adc_conversion(y);
	else if (!(y->adc_csr & 0x20))
		y->adc_timer = 0;
}

static void adc_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7034_t *y = &cpu->y;
	int group, last;
	if (!y->adc_timer)
		return;
	if (y->adc_timer > cycles)
	{
		y->adc_timer -= cycles;
		return;
	}
	y->adc_timer = 0;
	group = (y->adc_csr & 4) ? 4 : 0;
	last = y->adc_csr & 3;
	if (y->adc_csr & 0x10)
	{
		for (int c = 0; c <= last; c++)
			y->adc_addr[c] = adc_sample(cpu, group + c);
		y->adc_timer = adc_conversion(y);
	}
	else
	{
		y->adc_addr[last] = adc_sample(cpu, group + last);
		y->adc_csr &= (uint8_t)~0x20;
	}
	y->adc_csr |= 0x80;
	adc_requests(cpu);
}

/* ------------------------------------------------------------------ */
/* the ports                                                          */
/* ------------------------------------------------------------------ */

static uint16_t port_pins(sh2_t *cpu, int port)
{
	return cpu->bus.read_port ? cpu->bus.read_port(cpu->bus.user, port) : 0;
}

static void port_notify(sh2_t *cpu, int index, int port, uint16_t dr, uint16_t ior)
{
	sh7034_t *y = &cpu->y;
	const uint16_t out = (uint16_t)(dr & ior);
	if (y->port_out[index] == out && y->port_ior[index] == ior)
		return;
	y->port_out[index] = out;
	y->port_ior[index] = ior;
	if (cpu->bus.write_port)
		cpu->bus.write_port(cpu->bus.user, port, out, ior);
}

static uint16_t port_read(sh2_t *cpu, int port, uint16_t dr, uint16_t ior)
{
	return (uint16_t)((dr & ior) | (port_pins(cpu, port) & ~ior));
}

static void porta_update(sh2_t *cpu) { port_notify(cpu, 0, SH2_PORT_A, cpu->y.pa_dr, cpu->y.pa_ior); }
static void portb_update(sh2_t *cpu) { port_notify(cpu, 1, SH2_PORT_B, cpu->y.pb_dr, cpu->y.pb_ior); }

/* ------------------------------------------------------------------ */
/* the DMA controller                                                 */
/* ------------------------------------------------------------------ */

static int dma_rs(const sh7034_dma_t *d)
{
	return (int)((d->chcr >> 8) & 15);
}

static bool dma_rs_external(int rs)
{
	return rs == 0 || rs == 2 || rs == 3;
}

static int dma_source_vector(int rs)
{
	static const int vectors[16] = { 0, 0, 0, 0, 101, 102, 105, 106, 80, 84, 88, 92, 0, 109, 0, 0 };
	return vectors[rs];
}

static bool dma_master(const sh2_t *cpu)
{
	return (cpu->y.dmaor & 1) != 0;
}

static bool dma_enabled(const sh2_t *cpu, int n)
{
	return dma_master(cpu) && (cpu->y.dmaor & 6) == 0 && (cpu->y.dma[n].chcr & (DMA_DE | DMA_TE)) == DMA_DE;
}

static bool dma_wanted(const sh2_t *cpu, int n)
{
	const sh7034_dma_t *d = &cpu->y.dma[n];
	const int rs = dma_rs(d);
	if (rs == 12)
		return true;
	if (dma_rs_external(rs))
	{
		if (n > 1)
			return false;
		return (d->chcr & DMA_DS) ? d->edge : d->dreq;
	}
	if (rs >= 4 && rs != 14 && rs != 15)
		return d->req;
	return false;
}

static void dma_check(sh2_t *cpu, int n)
{
	sh7034_dma_t *d = &cpu->y.dma[n];
	if (!dma_enabled(cpu, n))
	{
		d->active = false;
		d->timer = 0;
		return;
	}
	if (d->active)
		return;
	if (((d->chcr >> 12) & 3) == 3 || ((d->chcr >> 14) & 3) == 3)
		return;
	if (dma_wanted(cpu, n))
	{
		d->active = true;
		d->timer = 2;
	}
}

static void dma_requests(sh2_t *cpu, int n)
{
	sh7034_dma_t *d = &cpu->y.dma[n];
	const bool want = (d->chcr & (DMA_TE | DMA_IE)) == (DMA_TE | DMA_IE);
	if (want == d->int_req)
		return;
	d->int_req = want;
	sh2_intc_set(cpu, 72 + 2 * n, want);
}

int sh7034_dma_activate(sh2_t *cpu, int vector)
{
	for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
	{
		sh7034_dma_t *d = &cpu->y.dma[n];
		const int rs = dma_rs(d);
		if (rs < 4 || dma_source_vector(rs) != vector)
			continue;
		if (!dma_master(cpu) || !(d->chcr & DMA_DE))
			continue;
		if (dma_enabled(cpu, n))
		{
			d->req = true;
			dma_check(cpu, n);
		}
		return 1;
	}
	return 0;
}

void sh7034_dreq_changed(sh2_t *cpu, int channel, bool was, bool now)
{
	sh7034_dma_t *d = &cpu->y.dma[channel];
	if (!was && now && dma_rs_external(dma_rs(d)) && (d->chcr & DMA_DS) && dma_enabled(cpu, channel))
		d->edge = true;
	dma_check(cpu, channel);
}

static void dma_acknowledge(sh2_t *cpu, int rs)
{
	if (rs >= 4 && rs <= 7)
		sh2_sci_dma_ack(cpu, (rs - 4) >> 1, !(rs & 1));
	else if (rs >= 8 && rs <= 11)
	{
		sh7034_itu_t *c = &cpu->y.itu[rs - 8];
		c->tsr &= (uint8_t)~TSR_IMFA;
		itu_requests(cpu, rs - 8);
	}
	else if (rs == 13)
	{
		cpu->y.adc_csr &= (uint8_t)~0x80;
		adc_requests(cpu);
	}
}

static uint32_t dma_read(sh2_t *cpu, uint32_t address, uint32_t size)
{
	return size == 1 ? sh2_mem_read8(cpu, address) : sh2_mem_read16(cpu, address);
}

static void dma_write(sh2_t *cpu, uint32_t address, uint32_t size, uint32_t data)
{
	if (size == 1)
		sh2_mem_write8(cpu, address, (uint8_t)data);
	else
		sh2_mem_write16(cpu, address, (uint16_t)data);
}

static void dma_unit(sh2_t *cpu, int n)
{
	sh7034_dma_t *d = &cpu->y.dma[n];
	const int rs = dma_rs(d);
	const uint32_t size = (d->chcr & DMA_TS) ? 2u : 1u;
	const uint32_t sm = (d->chcr >> 12) & 3;
	const uint32_t dm = (d->chcr >> 14) & 3;
	const bool burst = (d->chcr & DMA_TM) != 0;
	uint32_t data;

	if (rs >= 4)
		d->req = false;
	if (dma_rs_external(rs))
		d->edge = false;

	if (rs == 3)
	{
		data = cpu->ext.dma_device_read ? cpu->ext.dma_device_read(cpu->bus.user, n, (int)size) : 0;
		if (dm == 2)
			d->dar -= size;
		dma_write(cpu, d->dar, size, data);
		if (dm == 1)
			d->dar += size;
	}
	else
	{
		if (sm == 2)
			d->sar -= size;
		data = dma_read(cpu, d->sar, size);
		if (sm == 1)
			d->sar += size;
		if (rs == 2)
		{
			if (cpu->ext.dma_device_write)
				cpu->ext.dma_device_write(cpu->bus.user, n, (int)size, data);
		}
		else
		{
			if (dm == 2)
				d->dar -= size;
			dma_write(cpu, d->dar, size, data);
			if (dm == 1)
				d->dar += size;
		}
	}

	d->tcr = (d->tcr - 1) & 0xffff;
	if (rs >= 4 && rs != 12)
		dma_acknowledge(cpu, rs);

	if (d->tcr == 0)
	{
		d->chcr |= DMA_TE;
		d->active = false;
		d->timer = 0;
		dma_requests(cpu, n);
		return;
	}
	if (!dma_enabled(cpu, n))
	{
		d->active = false;
		d->timer = 0;
		return;
	}
	{
		bool again;
		if (rs == 12)
			again = true;
		else if (dma_rs_external(rs))
			again = (d->chcr & DMA_DS) ? (d->edge || burst) : d->dreq;
		else
			again = burst;
		if (again)
			d->timer = 2;
		else
		{
			d->active = false;
			d->timer = 0;
			dma_check(cpu, n);
		}
	}
}

void sh7034_dma_complete(sh2_t *cpu, int channel)
{
	sh7034_dma_t *d = &cpu->y.dma[channel];
	while (dma_enabled(cpu, channel) && d->active)
	{
		d->timer = 0;
		dma_unit(cpu, channel);
		if (!d->active && !(d->chcr & DMA_TE) && dma_enabled(cpu, channel))
		{
			d->active = true;
			d->timer = 2;
		}
	}
}

static const uint8_t *dma_ring(const sh2_t *cpu)
{
	static const uint8_t rings[4][4] = { { 0, 3, 2, 1 }, { 1, 3, 2, 0 }, { 0, 3, 2, 1 }, { 3, 2, 1, 0 } };
	return rings[(cpu->y.dmaor >> 8) & 3];
}

static void dma_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7034_t *y = &cpu->y;
	while (cycles)
	{
		uint32_t step = cycles;
		bool any = false;
		for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
			if (y->dma[n].active && y->dma[n].timer)
			{
				any = true;
				if (y->dma[n].timer < step)
					step = y->dma[n].timer;
			}
		if (!any)
			return;
		for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
			if (y->dma[n].active && y->dma[n].timer)
				y->dma[n].timer -= step;
		cycles -= step;
		{
			const int start = ((y->dmaor >> 8) & 2) ? y->dma_last : 0;
			for (int k = 0; k < SH7034_DMA_CHANNELS; k++)
			{
				const uint8_t *ring = dma_ring(cpu);
				const int pos = (start + k) & 3;
				const int n = ring[pos];
				sh7034_dma_t *d = &y->dma[n];
				if (!d->active || d->timer)
					continue;
				dma_unit(cpu, n);
				y->dma_last = (uint8_t)((pos + 1) & 3);
			}
		}
	}
}

static uint32_t dma_horizon(const sh7034_t *y)
{
	uint32_t best = UINT32_MAX;
	for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
		if (y->dma[n].active && y->dma[n].timer && y->dma[n].timer < best)
			best = y->dma[n].timer;
	return best;
}

/* ------------------------------------------------------------------ */
/* the peripheral clock                                               */
/* ------------------------------------------------------------------ */

void sh7034_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7034_t *y = &cpu->y;
	const uint64_t from = y->phi;
	const uint64_t to = from + cycles;
	y->phi = to;

	itu_tick(cpu, from, to);
	rt_tick(cpu, from, to);
	if (cpu->wtcsr & 0x20)
		sh2_wdt_update(cpu, cycles);
	adc_tick(cpu, cycles);
	dma_tick(cpu, cycles);
	if (cpu->sci[0].tx_busy || cpu->sci[0].rx_pending)
		sh2_sci_update(cpu, 0, cycles);
	if (cpu->sci[1].tx_busy || cpu->sci[1].rx_pending)
		sh2_sci_update(cpu, 1, cycles);
}

uint32_t sh7034_horizon(sh2_t *cpu)
{
	uint32_t h = itu_horizon(cpu), d;
	d = rt_horizon(&cpu->y); if (d < h) h = d;
	d = sh2_wdt_horizon(cpu); if (d < h) h = d;
	d = cpu->y.adc_timer ? cpu->y.adc_timer : UINT32_MAX; if (d < h) h = d;
	d = dma_horizon(&cpu->y); if (d < h) h = d;
	d = sh2_sci_horizon(cpu, 0); if (d < h) h = d;
	d = sh2_sci_horizon(cpu, 1); if (d < h) h = d;
	return h ? h : 1;
}

/* ------------------------------------------------------------------ */
/* the register block                                                 */
/* ------------------------------------------------------------------ */

static bool stored_register(uint32_t off)
{
	return (off >= O_UBC && off < O_UBC + 10)
		|| (off >= O_PFC && off < O_PFC + 8)
		|| off == O_CASCR || off == O_CASCR + 1
		|| (off >= O_TPC && off < O_TPC + 8)
		|| off == O_SBYCR;
}

static int itu_of(uint32_t off, uint32_t *reg)
{
	for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
	{
		const uint32_t size = n >= 3 ? 0x10u : 0x0au;
		if (off >= itu_base[n] && off < itu_base[n] + size)
		{
			*reg = off - itu_base[n];
			return n;
		}
	}
	return -1;
}

static uint8_t tstr_value(const sh7034_t *y)
{
	uint8_t v = 0;
	for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
		if (y->itu[n].active)
			v |= (uint8_t)(1u << n);
	return v;
}

static bool rd16_special(sh2_t *cpu, uint32_t off, uint16_t *out)
{
	const sh7034_t *y = &cpu->y;
	uint32_t reg;
	int n;

	if (off >= O_ADDR && off < O_ADDR + 8)
	{
		*out = (uint16_t)(y->adc_addr[(off - O_ADDR) >> 1] << 6);
		return true;
	}
	if ((n = itu_of(off, &reg)) >= 0 && reg >= 4)
	{
		const sh7034_itu_t *c = &y->itu[n];
		switch (reg)
		{
		case 4: *out = c->tcnt; return true;
		case 6: *out = c->gr[0]; return true;
		case 8: *out = c->gr[1]; return true;
		case 10: *out = c->br[0]; return true;
		case 12: *out = c->br[1]; return true;
		default: return false;
		}
	}
	if (off >= O_IPR && off < O_IPR + 10)
	{
		const int i = (int)((off - O_IPR) >> 1);
		*out = (uint16_t)(i == 4 ? (cpu->ipr[i] & 0xfff0) : cpu->ipr[i]);
		return true;
	}
	if (off >= O_DMA && off < O_DMA + 0x40)
	{
		const uint32_t r = (off - O_DMA) & 15;
		const sh7034_dma_t *d = &y->dma[(off - O_DMA) >> 4];
		if (off == O_DMAOR) { *out = (uint16_t)(y->dmaor & 0x0307); return true; }
		if (r == 10) { *out = (uint16_t)d->tcr; return true; }
		if (r == 14) { *out = (uint16_t)d->chcr; return true; }
		return false;
	}
	switch (off)
	{
	case O_ICR:
		*out = (uint16_t)((cpu->icr & 0x01ff) | ((cpu->nmi_line == ((cpu->icr & 0x0100) != 0)) ? 0x8000u : 0u));
		return true;
	case O_BSC + 0: *out = (uint16_t)(y->bcr & 0xf800); return true;
	case O_BSC + 2: *out = y->wcr1; return true;
	case O_BSC + 4: *out = y->wcr2; return true;
	case O_BSC + 6: *out = (uint16_t)(y->wcr3 & 0xf800); return true;
	case O_BSC + 8: *out = (uint16_t)(y->dcr & 0xff00); return true;
	case O_BSC + 10: *out = (uint16_t)(y->pcr & 0xf800); return true;
	case O_RCR: *out = (uint16_t)(y->rcr & 0x00f0); return true;
	case O_RTCSR: *out = (uint16_t)(y->rtcsr & 0xf8); return true;
	case O_RTCNT: *out = y->rtcnt; return true;
	case O_RTCOR: *out = y->rtcor; return true;
	case O_PADR: *out = port_read(cpu, SH2_PORT_A, y->pa_dr, y->pa_ior); return true;
	case O_PBDR: *out = port_read(cpu, SH2_PORT_B, y->pb_dr, y->pb_ior); return true;
	case O_PAIOR: *out = y->pa_ior; return true;
	case O_PBIOR: *out = y->pb_ior; return true;
	case O_PCDR: *out = (uint16_t)(port_pins(cpu, SH2_PORT_C) & 0xff); return true;
	default: return false;
	}
}

static bool rd32_special(sh2_t *cpu, uint32_t off, uint32_t *out)
{
	if (off >= O_DMA && off < O_DMA + 0x40 && !(off & 3))
	{
		const sh7034_dma_t *d = &cpu->y.dma[(off - O_DMA) >> 4];
		switch ((off - O_DMA) & 15)
		{
		case 0: *out = d->sar; return true;
		case 4: *out = d->dar; return true;
		default: return false;
		}
	}
	return false;
}

static uint8_t rd8_plain(sh2_t *cpu, uint32_t off)
{
	const sh7034_t *y = &cpu->y;
	uint32_t reg;
	int n;

	if (off - O_SCI0 < 6) return sh2_sci_read(cpu, 0, (int)(off - O_SCI0));
	if (off - O_SCI1 < 6) return sh2_sci_read(cpu, 1, (int)(off - O_SCI1));
	if (off == O_ADCSR || off == O_ADCSR_M) return y->adc_csr;
	if (off == O_ADCR || off == O_ADCR_M) return y->adc_cr;
	switch (off)
	{
	case O_TSTR: return (uint8_t)(tstr_value(y) | 0xe0);
	case O_TSNC: return (uint8_t)(y->tsnc | 0xe0);
	case O_TMDR: return (uint8_t)(y->tmdr | 0x80);
	case O_TFCR: return (uint8_t)(y->tfcr | 0xc0);
	case O_TOCR: return (uint8_t)((y->tocr & 3) | 0xfc);
	case O_WDT: return cpu->wtcsr;
	case O_WDT + 1: return cpu->wtcnt;
	case O_RSTCSR + 1: return cpu->rstcsr;
	case O_SBYCR: return (uint8_t)((y->io[off] & 0xc0) | 0x3f);
	default: break;
	}
	if ((n = itu_of(off, &reg)) >= 0 && reg < 4)
	{
		const sh7034_itu_t *c = &y->itu[n];
		switch (reg)
		{
		case ITU_TCR: return (uint8_t)(c->tcr & 0x7f);
		case ITU_TIOR: return (uint8_t)((c->tior & 0x77) | 0x08);
		case ITU_TIER: return (uint8_t)((c->tier & 7) | 0xf8);
		default: return (uint8_t)((c->tsr & 7) | 0xf8);
		}
	}
	if (stored_register(off))
		return y->io[off];
	return 0;
}

static uint32_t io_read(sh2_t *cpu, uint32_t off, int width)
{
	uint16_t w;
	uint32_t l;

	if (width == 4)
	{
		if (rd32_special(cpu, off, &l))
			return l;
		return (io_read(cpu, off, 2) << 16) | io_read(cpu, off + 2, 2);
	}
	if (width == 2)
	{
		if (rd16_special(cpu, off, &w))
			return w;
		if (rd32_special(cpu, off & ~3u, &l))
			return (off & 2) ? (l & 0xffff) : (l >> 16);
		return (io_read(cpu, off, 1) << 8) | io_read(cpu, off + 1, 1);
	}
	if (rd16_special(cpu, off & ~1u, &w))
		return (off & 1) ? (w & 0xff) : (w >> 8);
	if (rd32_special(cpu, off & ~3u, &l))
		return (l >> (8 * (3 - (off & 3)))) & 0xff;
	return rd8_plain(cpu, off);
}

uint32_t sh7034_io_read(sh2_t *cpu, uint32_t off, int width)
{
	if (width == 1)
		return io_read(cpu, off, 1);
	if (width == 2)
		return io_read(cpu, off & ~1u, 2);
	return io_read(cpu, off & ~3u, 4);
}

static void dma_chcr_write(sh2_t *cpu, int n, uint32_t data)
{
	sh7034_dma_t *d = &cpu->y.dma[n];
	uint32_t mask = 0xff1d;
	if (n < 2)
		mask |= 0xe0;
	d->chcr = (data & mask) | (d->chcr & data & DMA_TE);
	if (!dma_rs_external(dma_rs(d)))
		d->edge = false;
	if (dma_rs(d) < 4)
		d->req = false;
	dma_requests(cpu, n);
	dma_check(cpu, n);
}

static bool wr16_special(sh2_t *cpu, uint32_t off, uint16_t data)
{
	sh7034_t *y = &cpu->y;
	uint32_t reg;
	int n;

	if ((n = itu_of(off, &reg)) >= 0 && reg >= 4)
	{
		sh7034_itu_t *c = &y->itu[n];
		switch (reg)
		{
		case 4: itu_tcnt_write(cpu, n, data); return true;
		case 6: c->gr[0] = data; return true;
		case 8: c->gr[1] = data; return true;
		case 10: c->br[0] = data; return true;
		case 12: c->br[1] = data; return true;
		default: return false;
		}
	}
	if (off >= O_IPR && off < O_IPR + 10)
	{
		cpu->ipr[(off - O_IPR) >> 1] = data;
		return true;
	}
	if (off >= O_DMA && off < O_DMA + 0x40)
	{
		const uint32_t r = (off - O_DMA) & 15;
		const int c = (int)((off - O_DMA) >> 4);
		if (off == O_DMAOR)
		{
			y->dmaor = (uint16_t)((data & 0x0301) | (y->dmaor & data & 6));
			for (int k = 0; k < SH7034_DMA_CHANNELS; k++)
				dma_check(cpu, k);
			return true;
		}
		if (r == 10) { y->dma[c].tcr = data; return true; }
		if (r == 14) { dma_chcr_write(cpu, c, data); return true; }
		return false;
	}
	switch (off)
	{
	case O_ICR: cpu->icr = (uint16_t)(data & 0x01ff); sh2_irq_pins_update(cpu); return true;
	case O_BSC + 0: y->bcr = data; return true;
	case O_BSC + 2: y->wcr1 = data; return true;
	case O_BSC + 4: y->wcr2 = data; return true;
	case O_BSC + 6: y->wcr3 = data; return true;
	case O_BSC + 8: y->dcr = data; return true;
	case O_BSC + 10: y->pcr = (uint16_t)((y->pcr & data & 0x8000) | (data & 0x7800)); return true;
	case O_RCR: if ((data >> 8) == 0x5a) y->rcr = (uint16_t)(data & 0xf0); return true;
	case O_RTCSR:
		if ((data >> 8) == 0xa5)
		{
			y->rtcsr = (uint8_t)((y->rtcsr & data & 0x80) | (data & 0x78));
			rt_requests(cpu);
		}
		return true;
	case O_RTCNT: if ((data >> 8) == 0x69) y->rtcnt = (uint8_t)data; return true;
	case O_RTCOR: if ((data >> 8) == 0x96) y->rtcor = (uint8_t)data; return true;
	case O_WDT: sh2_wdt_write16(cpu, data); return true;
	case O_RSTCSR: sh2_wdt_reset_write16(cpu, data); return true;
	case O_PADR: y->pa_dr = data; porta_update(cpu); return true;
	case O_PBDR: y->pb_dr = data; portb_update(cpu); return true;
	case O_PAIOR: y->pa_ior = data; porta_update(cpu); return true;
	case O_PBIOR: y->pb_ior = data; portb_update(cpu); return true;
	case O_PCDR: return true;
	default: return false;
	}
}

static bool wr32_special(sh2_t *cpu, uint32_t off, uint32_t data)
{
	if (off >= O_DMA && off < O_DMA + 0x40 && !(off & 3))
	{
		sh7034_dma_t *d = &cpu->y.dma[(off - O_DMA) >> 4];
		switch ((off - O_DMA) & 15)
		{
		case 0: d->sar = data; return true;
		case 4: d->dar = data; return true;
		default: return false;
		}
	}
	return false;
}

static void itu_byte_write(sh2_t *cpu, int n, uint32_t reg, uint8_t data)
{
	sh7034_itu_t *c = &cpu->y.itu[n];
	switch (reg)
	{
	case ITU_TCR: c->tcr = (uint8_t)(data & 0x7f); break;
	case ITU_TIOR: c->tior = (uint8_t)(data & 0x77); break;
	case ITU_TIER:
		c->tier = (uint8_t)(data & 7);
		itu_requests(cpu, n);
		break;
	default:
		c->tsr = (uint8_t)(c->tsr & (data | ~7u));
		itu_requests(cpu, n);
		break;
	}
}

static void wr8_plain(sh2_t *cpu, uint32_t off, uint8_t data)
{
	sh7034_t *y = &cpu->y;
	uint32_t reg;
	int n;

	if (off - O_SCI0 < 6) { sh2_sci_write(cpu, 0, (int)(off - O_SCI0), data); return; }
	if (off - O_SCI1 < 6) { sh2_sci_write(cpu, 1, (int)(off - O_SCI1), data); return; }
	if (off == O_ADCSR || off == O_ADCSR_M) { adc_csr_write(cpu, data); return; }
	if (off == O_ADCR || off == O_ADCR_M) { y->adc_cr = (uint8_t)((data & 0x80) | 0x7f); return; }
	switch (off)
	{
	case O_TSTR:
		for (int k = 0; k < SH7034_ITU_CHANNELS; k++)
			y->itu[k].active = (data >> k) & 1;
		return;
	case O_TSNC: y->tsnc = (uint8_t)(data & 0x1f); return;
	case O_TMDR: y->tmdr = (uint8_t)(data & 0x7f); return;
	case O_TFCR: y->tfcr = (uint8_t)(data & 0x3f); return;
	case O_TOCR: y->tocr = (uint8_t)(data & 3); return;
	case O_WDT: case O_WDT + 1: case O_RSTCSR: case O_RSTCSR + 1: return;
	default: break;
	}
	if ((n = itu_of(off, &reg)) >= 0 && reg < 4)
	{
		itu_byte_write(cpu, n, reg, data);
		return;
	}
	if (stored_register(off))
		y->io[off] = data;
}

static void io_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	uint16_t w;
	uint32_t l;

	if (width == 4)
	{
		if (wr32_special(cpu, off, data))
			return;
		io_write(cpu, off, 2, data >> 16);
		io_write(cpu, off + 2, 2, data & 0xffff);
		return;
	}
	if (width == 2)
	{
		if (wr16_special(cpu, off, (uint16_t)data))
			return;
		if (rd32_special(cpu, off & ~3u, &l))
		{
			l = (off & 2) ? ((l & 0xffff0000u) | (data & 0xffff)) : ((l & 0xffffu) | (data << 16));
			wr32_special(cpu, off & ~3u, l);
			return;
		}
		io_write(cpu, off, 1, (data >> 8) & 0xff);
		io_write(cpu, off + 1, 1, data & 0xff);
		return;
	}
	if (off >= O_WDT && off < O_WDT + 4)
		return;
	if (rd16_special(cpu, off & ~1u, &w))
	{
		w = (off & 1) ? (uint16_t)((w & 0xff00) | (data & 0xff)) : (uint16_t)((w & 0x00ff) | (data << 8));
		wr16_special(cpu, off & ~1u, w);
		return;
	}
	if (rd32_special(cpu, off & ~3u, &l))
	{
		const int s = 8 * (3 - (int)(off & 3));
		l = (l & ~(0xffu << s)) | ((data & 0xff) << s);
		wr32_special(cpu, off & ~3u, l);
		return;
	}
	wr8_plain(cpu, off, (uint8_t)data);
}

void sh7034_io_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	if (width == 1)
		io_write(cpu, off, 1, data);
	else if (width == 2)
		io_write(cpu, off & ~1u, 2, data);
	else
		io_write(cpu, off & ~3u, 4, data);
}

/* ------------------------------------------------------------------ */
/* reset and state                                                    */
/* ------------------------------------------------------------------ */

void sh7034_reset(sh2_t *cpu)
{
	sh7034_t *y = &cpu->y;
	bool dreq[SH7034_DMA_CHANNELS];
	for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
		dreq[n] = y->dma[n].dreq;
	memset(y, 0, sizeof(*y));
	for (int n = 0; n < SH7034_DMA_CHANNELS; n++)
		y->dma[n].dreq = dreq[n];
	for (int n = 0; n < SH7034_ITU_CHANNELS; n++)
	{
		y->itu[n].tior = 0x08;
		y->itu[n].gr[0] = y->itu[n].gr[1] = 0xffff;
		y->itu[n].br[0] = y->itu[n].br[1] = 0xffff;
	}
	y->tocr = 3;
	y->adc_cr = 0x7f;
	y->wcr1 = 0xffff;
	y->wcr2 = 0xffff;
	y->wcr3 = 0xf800;
	y->rtcor = 0xff;
	y->io[O_CASCR] = 0x5f;
	y->io[O_CASCR + 1] = 0xff;
	y->port_out[0] = y->port_out[1] = 0xffff;
	y->port_ior[0] = y->port_ior[1] = 0xffff;
	porta_update(cpu);
	portb_update(cpu);
}

void sh7034_state(sh2_t *cpu, state_registry_t *reg)
{
	sh7034_t *y = &cpu->y;

	state_var(reg, 200, y->phi);
	state_field(reg, 201, y->itu, SH7034_ITU_CHANNELS, tcr);
	state_field(reg, 202, y->itu, SH7034_ITU_CHANNELS, tior);
	state_field(reg, 203, y->itu, SH7034_ITU_CHANNELS, tier);
	state_field(reg, 204, y->itu, SH7034_ITU_CHANNELS, tsr);
	state_field(reg, 205, y->itu, SH7034_ITU_CHANNELS, tcnt);
	for (int i = 0; i < 2; i++)
	{
		state_field(reg, 1200 + i, y->itu, SH7034_ITU_CHANNELS, gr[i]);
		state_field(reg, 1210 + i, y->itu, SH7034_ITU_CHANNELS, br[i]);
	}
	state_field(reg, 208, y->itu, SH7034_ITU_CHANNELS, req);
	state_bool_field(reg, 209, y->itu, SH7034_ITU_CHANNELS, active);
	state_var(reg, 210, y->tsnc);
	state_var(reg, 211, y->tmdr);
	state_var(reg, 212, y->tfcr);
	state_var(reg, 213, y->tocr);
	state_var(reg, 214, y->sync_cleared);

	state_field(reg, 215, y->dma, SH7034_DMA_CHANNELS, sar);
	state_field(reg, 216, y->dma, SH7034_DMA_CHANNELS, dar);
	state_field(reg, 217, y->dma, SH7034_DMA_CHANNELS, tcr);
	state_field(reg, 218, y->dma, SH7034_DMA_CHANNELS, chcr);
	state_field(reg, 219, y->dma, SH7034_DMA_CHANNELS, timer);
	state_bool_field(reg, 220, y->dma, SH7034_DMA_CHANNELS, active);
	state_bool_field(reg, 221, y->dma, SH7034_DMA_CHANNELS, dreq);
	state_bool_field(reg, 222, y->dma, SH7034_DMA_CHANNELS, edge);
	state_bool_field(reg, 223, y->dma, SH7034_DMA_CHANNELS, req);
	state_bool_field(reg, 224, y->dma, SH7034_DMA_CHANNELS, int_req);
	state_var(reg, 225, y->dmaor);
	state_var(reg, 226, y->dma_last);

	state_array(reg, 227, y->adc_addr);
	state_var(reg, 228, y->adc_csr);
	state_var(reg, 229, y->adc_cr);
	state_bool(reg, 230, y->adc_req);
	state_var(reg, 231, y->adc_timer);

	state_var(reg, 232, y->pa_dr);
	state_var(reg, 233, y->pa_ior);
	state_var(reg, 234, y->pb_dr);
	state_var(reg, 235, y->pb_ior);
	state_array(reg, 236, y->port_out);
	state_array(reg, 237, y->port_ior);

	state_var(reg, 238, y->bcr);
	state_var(reg, 239, y->wcr1);
	state_var(reg, 240, y->wcr2);
	state_var(reg, 241, y->wcr3);
	state_var(reg, 242, y->dcr);
	state_var(reg, 243, y->pcr);
	state_var(reg, 244, y->rcr);
	state_var(reg, 245, y->rtcsr);
	state_var(reg, 246, y->rtcnt);
	state_var(reg, 247, y->rtcor);
	state_bool(reg, 248, y->rt_req);

	state_array(reg, 249, y->io);
}
