#include <string.h>
#include "cpu/sh2.h"
#include "cpu/sh2_jit.h"
#include "cpu/sh2_priv.h"
#include "core/state.h"

enum
{
	DMA_DE = 0x00001, DMA_TE = 0x00002, DMA_IE = 0x00004, DMA_TM = 0x00020,
	DMA_DS = 0x00040, DMA_DI = 0x100000, DMA_RO = 0x80000
};

enum
{
	MTU_REG_TCR, MTU_REG_TMDR, MTU_REG_TIORH, MTU_REG_TIORL, MTU_REG_TIER, MTU_REG_TSR
};

enum
{
	TSR_TGFA = 0x01,
	TSR_TCFV = 0x10
};

enum
{
	IO_SCI0 = 0x1a0, IO_SCI1 = 0x1b0,
	IO_TSTR = 0x240, IO_TSYR = 0x241,
	IO_IPRA = 0x348, IO_ICR = 0x358, IO_ISR = 0x35a,
	IO_PADRH = 0x380, IO_PADRL = 0x382, IO_PAIORH = 0x384, IO_PAIORL = 0x386,
	IO_PBDR = 0x390, IO_PCDR = 0x392, IO_PBIOR = 0x394, IO_PCIOR = 0x396,
	IO_PDDRH = 0x3a0, IO_PDDRL = 0x3a2, IO_PDIORH = 0x3a4, IO_PDIORL = 0x3a6,
	IO_PEDR = 0x3b0, IO_PFDR = 0x3b2, IO_PEIOR = 0x3b4,
	IO_CMSTR = 0x3d0, IO_CMCSR0 = 0x3d2, IO_CMCNT0 = 0x3d4, IO_CMCOR0 = 0x3d6,
	IO_CMCSR1 = 0x3d8, IO_CMCNT1 = 0x3da, IO_CMCOR1 = 0x3dc,
	IO_HS_ADCSR = 0x3e0, IO_HS_ADCR = 0x3e1, IO_HS_ADDR = 0x3f0,
	IO_MS_ADDR = 0x400, IO_MS_ADCSR0 = 0x410, IO_MS_ADCSR1 = 0x411,
	IO_MS_ADCR0 = 0x412, IO_MS_ADCR1 = 0x413,
	IO_WDT = 0x610, IO_RSTCSR = 0x612,
	IO_BSC = 0x620, IO_DMAOR = 0x6b0, IO_DMA = 0x6c0
};

static const int mtu_vector[SH7042_MTU_CHANNELS][6] =
{
	{ 88, 89, 90, 91, 92, -1 },
	{ 96, 97, -1, -1, 100, 101 },
	{ 104, 105, -1, -1, 108, 109 },
	{ 112, 113, 114, 115, 116, -1 },
	{ 120, 121, 122, 123, 124, -1 }
};

static const uint8_t mtu_flag_mask[SH7042_MTU_CHANNELS] = { 0x1f, 0x33, 0x33, 0x1f, 0x1f };
static const uint8_t mtu_tier_mask[SH7042_MTU_CHANNELS] = { 0x9f, 0xb3, 0xb3, 0x9f, 0x9f };

static const int dma_vector[SH7042_DMA_CHANNELS] = { 72, 76, 80, 84 };
static const int cmt_vector[2] = { 144, 148 };

typedef struct reg_ref
{
	uint16_t off;
	uint8_t n;
	uint8_t reg;
} reg_ref_t;

static const reg_ref_t mtu_byte_regs[] =
{
	{ 0x200, 3, MTU_REG_TCR }, { 0x201, 4, MTU_REG_TCR },
	{ 0x202, 3, MTU_REG_TMDR }, { 0x203, 4, MTU_REG_TMDR },
	{ 0x204, 3, MTU_REG_TIORH }, { 0x205, 3, MTU_REG_TIORL },
	{ 0x206, 4, MTU_REG_TIORH }, { 0x207, 4, MTU_REG_TIORL },
	{ 0x208, 3, MTU_REG_TIER }, { 0x209, 4, MTU_REG_TIER },
	{ 0x22c, 3, MTU_REG_TSR }, { 0x22d, 4, MTU_REG_TSR },
	{ 0x260, 0, MTU_REG_TCR }, { 0x261, 0, MTU_REG_TMDR }, { 0x262, 0, MTU_REG_TIORH },
	{ 0x263, 0, MTU_REG_TIORL }, { 0x264, 0, MTU_REG_TIER }, { 0x265, 0, MTU_REG_TSR },
	{ 0x280, 1, MTU_REG_TCR }, { 0x281, 1, MTU_REG_TMDR }, { 0x282, 1, MTU_REG_TIORH },
	{ 0x284, 1, MTU_REG_TIER }, { 0x285, 1, MTU_REG_TSR },
	{ 0x2a0, 2, MTU_REG_TCR }, { 0x2a1, 2, MTU_REG_TMDR }, { 0x2a2, 2, MTU_REG_TIORH },
	{ 0x2a4, 2, MTU_REG_TIER }, { 0x2a5, 2, MTU_REG_TSR }
};

enum
{
	MTU_WORD_TCNT = 4
};

static const reg_ref_t mtu_word_regs[] =
{
	{ 0x210, 3, MTU_WORD_TCNT }, { 0x212, 4, MTU_WORD_TCNT },
	{ 0x218, 3, 0 }, { 0x21a, 3, 1 }, { 0x21c, 4, 0 }, { 0x21e, 4, 1 },
	{ 0x224, 3, 2 }, { 0x226, 3, 3 }, { 0x228, 4, 2 }, { 0x22a, 4, 3 },
	{ 0x266, 0, MTU_WORD_TCNT }, { 0x268, 0, 0 }, { 0x26a, 0, 1 }, { 0x26c, 0, 2 }, { 0x26e, 0, 3 },
	{ 0x286, 1, MTU_WORD_TCNT }, { 0x288, 1, 0 }, { 0x28a, 1, 1 },
	{ 0x2a6, 2, MTU_WORD_TCNT }, { 0x2a8, 2, 0 }, { 0x2aa, 2, 1 }
};

/* ------------------------------------------------------------------ */
/* the interrupt controller                                           */
/* ------------------------------------------------------------------ */

int sh7042_vector_level(const sh2_t *cpu, int vector)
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
	case 72: return (ipr[2] >> 12) & 15;
	case 76: return (ipr[2] >> 8) & 15;
	case 80: return (ipr[2] >> 4) & 15;
	case 84: return ipr[2] & 15;
	case 88: case 89: case 90: case 91: return (ipr[3] >> 12) & 15;
	case 92: return (ipr[3] >> 8) & 15;
	case 96: case 97: return (ipr[3] >> 4) & 15;
	case 100: case 101: return ipr[3] & 15;
	case 104: case 105: return (ipr[4] >> 12) & 15;
	case 108: case 109: return (ipr[4] >> 8) & 15;
	case 112: case 113: case 114: case 115: return (ipr[4] >> 4) & 15;
	case 116: return ipr[4] & 15;
	case 120: case 121: case 122: case 123: return (ipr[5] >> 12) & 15;
	case 124: case 125: return (ipr[5] >> 8) & 15;
	case 128: case 129: case 130: case 131: return (ipr[5] >> 4) & 15;
	case 132: case 133: case 134: case 135: return ipr[5] & 15;
	case 136: case 137: return (ipr[6] >> 12) & 15;
	case 140: return (ipr[6] >> 8) & 15;
	case 144: return (ipr[6] >> 4) & 15;
	case 148: return ipr[6] & 15;
	case 152: case 153: return (ipr[7] >> 12) & 15;
	case 156: return (ipr[7] >> 8) & 15;
	default: return 0;
	}
}

void sh7042_nmi(sh2_t *cpu)
{
	cpu->x.dmaor |= 2;
	for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
	{
		cpu->x.dma[n].active = false;
		cpu->x.dma[n].timer = 0;
	}
}

/* ------------------------------------------------------------------ */
/* the multifunction timer pulse unit                                 */
/* ------------------------------------------------------------------ */

static int mtu_tgr_count(int n)
{
	return (n == 1 || n == 2) ? 2 : 4;
}

static bool mtu_has_buffers(int n)
{
	return n == 0 || n >= 3;
}

static bool mtu_buffer_a(const sh7042_mtu_t *c, int n) { return mtu_has_buffers(n) && (c->tmdr & 0x10); }
static bool mtu_buffer_b(const sh7042_mtu_t *c, int n) { return mtu_has_buffers(n) && (c->tmdr & 0x20); }

static bool decode_compare(const sh7042_mtu_t *c, int n, int i)
{
	uint8_t nibble;
	if (i == 2 && mtu_buffer_a(c, n))
		return false;
	if (i == 3 && mtu_buffer_b(c, n))
		return false;
	switch (i)
	{
	case 0: nibble = c->tiorh & 15; break;
	case 1: nibble = (uint8_t)(c->tiorh >> 4); break;
	case 2: nibble = c->tiorl & 15; break;
	default: nibble = (uint8_t)(c->tiorl >> 4); break;
	}
	return !(nibble & 8);
}

enum
{
	MTU_CLEAR_NONE = -1,
	MTU_CLEAR_SYNC = -2
};

static int decode_clear_source(const sh7042_mtu_t *c, int n)
{
	if (n == 1 || n == 2)
	{
		switch ((c->tcr >> 5) & 3)
		{
		case 1: return 0;
		case 2: return 1;
		case 3: return MTU_CLEAR_SYNC;
		default: return MTU_CLEAR_NONE;
		}
	}
	switch ((c->tcr >> 5) & 7)
	{
	case 1: return 0;
	case 2: return 1;
	case 3: case 7: return MTU_CLEAR_SYNC;
	case 5: return 2;
	case 6: return 3;
	default: return MTU_CLEAR_NONE;
	}
}

enum
{
	MTU_CLOCK_NONE,
	MTU_CLOCK_INTERNAL,
	MTU_CLOCK_CHAIN
};

static int decode_clock(const sh7042_mtu_t *c, int n, int *shift, uint32_t *phase)
{
	static const signed char div0[8] = { 0, 2, 4, 6, -1, -1, -1, -1 };
	static const signed char div1[8] = { 0, 2, 4, 6, -1, -1, 8, -2 };
	static const signed char div2[8] = { 0, 2, 4, 6, -1, -1, -1, 10 };
	static const signed char div34[8] = { 0, 2, 4, 6, 8, 10, -1, -1 };
	const signed char *table = n == 0 ? div0 : n == 1 ? div1 : n == 2 ? div2 : div34;
	int d = table[c->tcr & 7];
	*phase = 0;
	if (d == -2)
		return MTU_CLOCK_CHAIN;
	if (d < 0)
		return MTU_CLOCK_NONE;
	if (d >= 2)
	{
		switch ((c->tcr >> 3) & 3)
		{
		case 1: *phase = 1u << (d - 1); break;
		case 2: case 3: d--; break;
		default: break;
		}
	}
	*shift = d;
	return MTU_CLOCK_INTERNAL;
}

static void mtu_refresh(sh7042_mtu_memo_t *m, const sh7042_mtu_t *c, int n)
{
	int shift = 0;
	uint32_t phase = 0;
	if (m->dec_ok && m->dec_key[0] == c->tcr && m->dec_key[1] == c->tmdr && m->dec_key[2] == c->tiorh && m->dec_key[3] == c->tiorl)
		return;
	m->dec_ok = true;
	m->dec_key[0] = c->tcr;
	m->dec_key[1] = c->tmdr;
	m->dec_key[2] = c->tiorh;
	m->dec_key[3] = c->tiorl;
	m->dec_kind = (int8_t)decode_clock(c, n, &shift, &phase);
	m->dec_shift = (int8_t)shift;
	m->dec_phase = phase;
	m->dec_source = (int8_t)decode_clear_source(c, n);
	m->dec_cmp = 0;
	for (int i = 0; i < mtu_tgr_count(n); i++)
		if (decode_compare(c, n, i))
			m->dec_cmp |= (uint8_t)(1u << i);
}

static bool mtu_quiet(const sh2_t *cpu, int n);

static void mtu_refresh_all(sh2_t *cpu)
{
	sh7042_memo_t *xm = &cpu->xm;
	if (xm->dec_ok && xm->dec_gen == xm->gen)
		return;
	xm->quiet = xm->loud = 0;
	for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
	{
		mtu_refresh(&xm->mtu[n], &cpu->x.mtu[n], n);
		if (!cpu->x.mtu[n].active || xm->mtu[n].dec_kind != MTU_CLOCK_INTERNAL)
			continue;
		if (mtu_quiet(cpu, n))
			xm->quiet |= (uint8_t)(1u << n);
		else
			xm->loud |= (uint8_t)(1u << n);
	}
	xm->dec_ok = true;
	xm->dec_gen = xm->gen;
}

static bool mtu_compare(const sh7042_mtu_memo_t *m, int i)
{
	return (m->dec_cmp >> i) & 1;
}

static int mtu_clear_source(const sh7042_mtu_memo_t *m)
{
	return m->dec_source;
}

static int mtu_clock(const sh7042_mtu_memo_t *m, int *shift, uint32_t *phase)
{
	*shift = m->dec_shift;
	*phase = m->dec_phase;
	return m->dec_kind;
}

static bool mtu_synchronized(const sh2_t *cpu, int n)
{
	return (cpu->x.tsyr >> (n < 3 ? n : n + 3)) & 1;
}

static void mtu_requests(sh2_t *cpu, int n)
{
	sh7042_mtu_t *c = &cpu->x.mtu[n];
	const uint8_t want = (uint8_t)(c->tsr & c->tier & mtu_flag_mask[n]);
	const uint8_t rise = (uint8_t)(want & ~c->req);
	const uint8_t fall = (uint8_t)(c->req & ~want);
	c->req = want;
	for (int s = 0; s < 6; s++)
	{
		if (mtu_vector[n][s] < 0)
			continue;
		if (rise & (1u << s))
			sh2_intc_raise(cpu, mtu_vector[n][s]);
		if (fall & (1u << s))
			sh2_intc_clear(cpu, mtu_vector[n][s]);
	}
}

static void mtu_event(sh2_t *cpu, int n, int s)
{
	sh7042_mtu_t *c = &cpu->x.mtu[n];
	c->tsr |= (uint8_t)(1u << s);
	if ((c->tier & (1u << s)) && mtu_vector[n][s] >= 0)
	{
		c->req |= (uint8_t)(1u << s);
		sh2_intc_raise(cpu, mtu_vector[n][s]);
	}
}

static void mtu_edge(sh2_t *cpu, int n)
{
	sh7042_mtu_t *c = &cpu->x.mtu[n];
	const sh7042_mtu_memo_t *m = &cpu->xm.mtu[n];
	const int count = mtu_tgr_count(n);
	const int source = mtu_clear_source(m);
	const uint16_t old = c->tcnt;
	bool matched[4] = { false, false, false, false };
	bool clear = false;

	for (int i = 0; i < count; i++)
		if (mtu_compare(m, i) && old == c->tgr[i])
		{
			matched[i] = true;
			mtu_event(cpu, n, i);
		}
	if (source >= 0 && matched[source])
		clear = true;
	if (matched[0] && mtu_buffer_a(c, n))
		c->tgr[0] = c->tgr[2];
	if (matched[1] && mtu_buffer_b(c, n))
		c->tgr[1] = c->tgr[3];
	c->tcnt = clear ? 0 : (uint16_t)(old + 1);
	if (clear && mtu_synchronized(cpu, n))
		cpu->x.sync_cleared |= (uint8_t)(1u << n);
	if (old == 0xffff)
	{
		mtu_event(cpu, n, 4);
		if (n == 2 && cpu->x.mtu[1].active && (cpu->x.mtu[1].tcr & 7) == 7)
			mtu_edge(cpu, 1);
	}
}

enum
{
	MTU_EVENTS_ALL,
	MTU_EVENTS_INTERRUPT,
	MTU_EVENTS_INTERRUPT_OVERFLOW
};

static uint32_t mtu_edges_to_event(const sh7042_mtu_t *c, const sh7042_mtu_memo_t *m, int n, int mode)
{
	const int count = mtu_tgr_count(n);
	const int source = mtu_clear_source(m);
	uint32_t best = UINT32_MAX;
	for (int i = 0; i < count; i++)
	{
		uint32_t e;
		if (!mtu_compare(m, i))
			continue;
		if (mode != MTU_EVENTS_ALL && !(c->tier & (1u << i)) && source != i)
			continue;
		e = (uint32_t)(uint16_t)(c->tgr[i] - c->tcnt) + 1;
		if (e < best)
			best = e;
	}
	if (mode != MTU_EVENTS_INTERRUPT || (c->tier & TSR_TCFV))
	{
		const uint32_t e = 0x10000u - c->tcnt;
		if (e < best)
			best = e;
	}
	return best;
}

static uint64_t mtu_edge_count(uint64_t from, uint64_t to, int shift, uint32_t phase)
{
	return ((to + phase) >> shift) - ((from + phase) >> shift);
}

static uint64_t mtu_cycles_to_edge(uint64_t now, int shift, uint32_t phase, uint64_t k)
{
	const uint64_t first = (((now + phase) >> shift) + 1) << shift;
	return first - phase - now + ((k - 1) << shift);
}

static bool mtu_quiet(const sh2_t *cpu, int n)
{
	const sh7042_mtu_t *c = &cpu->x.mtu[n];
	if (c->tier & mtu_flag_mask[n])
		return false;
	if (mtu_synchronized(cpu, n))
		return false;
	return n != 2 || !cpu->x.mtu[1].active || (cpu->x.mtu[1].tcr & 7) != 7;
}

static void mtu_regs(const sh7042_mtu_t *c, uint8_t regs[6])
{
	regs[0] = c->tcr;
	regs[1] = c->tmdr;
	regs[2] = c->tiorh;
	regs[3] = c->tiorl;
	regs[4] = c->tier;
	regs[5] = c->tsr;
}

static bool mtu_steady(const sh7042_mtu_t *c, const sh7042_mtu_memo_t *m)
{
	uint8_t regs[6];
	if (!m->steady)
		return false;
	mtu_regs(c, regs);
	return !memcmp(regs, m->steady_regs, sizeof(regs)) && !memcmp(c->tgr, m->steady_tgr, sizeof(c->tgr));
}

static bool mtu_fixed(const sh7042_mtu_t *c, sh7042_mtu_memo_t *m, int n, int source, uint32_t gen)
{
	const uint16_t top = c->tgr[source];
	uint8_t need = top == 0xffff ? TSR_TCFV : 0;
	if (m->fixed && m->steady && m->steady_gen == gen)
		return true;
	if (mtu_steady(c, m))
	{
		m->steady_gen = gen;
		return m->fixed;
	}
	m->steady = true;
	m->steady_gen = gen;
	mtu_regs(c, m->steady_regs);
	memcpy(m->steady_tgr, c->tgr, sizeof(c->tgr));
	m->fixed = false;
	for (int i = 0; i < mtu_tgr_count(n); i++)
		if (mtu_compare(m, i) && c->tgr[i] <= top)
			need |= (uint8_t)(1u << i);
	if ((c->tsr & need) != need)
		return false;
	if (mtu_buffer_a(c, n) && c->tgr[0] <= top && c->tgr[0] != c->tgr[2])
		return false;
	if (mtu_buffer_b(c, n) && c->tgr[1] <= top && c->tgr[1] != c->tgr[3])
		return false;
	m->fixed = true;
	return true;
}

static void mtu_advance_quiet(sh2_t *cpu, int n, uint64_t edges)
{
	sh7042_mtu_t *c = &cpu->x.mtu[n];
	sh7042_mtu_memo_t *m = &cpu->xm.mtu[n];
	const int source = mtu_clear_source(m);
	while (edges)
	{
		uint32_t e;
		if (source >= 0 && c->tcnt <= c->tgr[source] && mtu_fixed(c, m, n, source, cpu->xm.gen))
		{
			const uint32_t period = (uint32_t)c->tgr[source] + 1;
			const uint64_t at = c->tcnt + edges;
			c->tcnt = (uint16_t)(at < period ? at : at <= UINT32_MAX ? (uint32_t)at % period : at % period);
			return;
		}
		e = mtu_edges_to_event(c, m, n, MTU_EVENTS_ALL);
		if (edges < e)
		{
			c->tcnt = (uint16_t)(c->tcnt + edges);
			return;
		}
		c->tcnt = (uint16_t)(c->tcnt + (e - 1));
		mtu_edge(cpu, n);
		edges -= e;
	}
}

static uint64_t mtu_next_event(sh2_t *cpu, uint8_t loud, uint64_t t)
{
	uint64_t best = UINT64_MAX;
	for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
	{
		int shift = 0;
		uint32_t phase;
		uint64_t when;
		if (!((loud >> n) & 1))
			continue;
		mtu_clock(&cpu->xm.mtu[n], &shift, &phase);
		when = t + mtu_cycles_to_edge(t, shift, phase, mtu_edges_to_event(&cpu->x.mtu[n], &cpu->xm.mtu[n], n, MTU_EVENTS_ALL));
		if (when < best)
			best = when;
	}
	return best;
}

static void mtu_tick(sh2_t *cpu, uint64_t from, uint64_t to)
{
	sh7042_memo_t *xm = &cpu->xm;
	uint8_t loud;
	uint64_t t = from;

	mtu_refresh_all(cpu);
	for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
	{
		int shift;
		uint32_t phase;
		if (!((xm->quiet >> n) & 1))
			continue;
		mtu_clock(&xm->mtu[n], &shift, &phase);
		mtu_advance_quiet(cpu, n, mtu_edge_count(from, to, shift, phase));
	}
	loud = xm->loud;
	if (!loud)
		return;

	if (xm->next_ok && xm->next_gen == xm->gen && xm->next_epoch == xm->epoch && xm->next_loud == loud && to < xm->next_at)
	{
		for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
		{
			int shift = 0;
			uint32_t phase;
			if (!((loud >> n) & 1))
				continue;
			mtu_clock(&xm->mtu[n], &shift, &phase);
			cpu->x.mtu[n].tcnt = (uint16_t)(cpu->x.mtu[n].tcnt + mtu_edge_count(from, to, shift, phase));
		}
		return;
	}

	while (t < to)
	{
		uint64_t step = to - t;

		for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
		{
			const sh7042_mtu_t *c = &cpu->x.mtu[n];
			int shift = 0;
			uint32_t phase;
			if (!((loud >> n) & 1))
				continue;
			mtu_clock(&xm->mtu[n], &shift, &phase);
			{
				const uint64_t when = mtu_cycles_to_edge(t, shift, phase, mtu_edges_to_event(c, &xm->mtu[n], n, MTU_EVENTS_ALL));
				if (when < step)
					step = when;
			}
		}

		for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
		{
			sh7042_mtu_t *c = &cpu->x.mtu[n];
			int shift = 0;
			uint32_t phase;
			uint64_t edges;
			if (!((loud >> n) & 1))
				continue;
			mtu_clock(&xm->mtu[n], &shift, &phase);
			edges = mtu_edge_count(t, t + step, shift, phase);
			if (!edges)
				continue;
			if (edges < mtu_edges_to_event(c, &xm->mtu[n], n, MTU_EVENTS_ALL))
			{
				c->tcnt = (uint16_t)(c->tcnt + edges);
				continue;
			}
			c->tcnt = (uint16_t)(c->tcnt + (edges - 1));
			mtu_edge(cpu, n);
			xm->epoch++;
		}

		if (cpu->x.sync_cleared)
		{
			for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
				if (mtu_synchronized(cpu, n) && mtu_clear_source(&xm->mtu[n]) == MTU_CLEAR_SYNC
					&& (cpu->x.sync_cleared & ~(1u << n)))
					cpu->x.mtu[n].tcnt = 0;
			cpu->x.sync_cleared = 0;
		}
		t += step;
	}
	xm->next_at = mtu_next_event(cpu, loud, to);
	xm->next_loud = loud;
	xm->next_gen = xm->gen;
	xm->next_epoch = xm->epoch;
	xm->next_ok = true;
}

/* ------------------------------------------------------------------ */
/* the compare match timer                                            */
/* ------------------------------------------------------------------ */

static int cmt_shift(const sh7042_t *x, int i)
{
	return 3 + 2 * (x->cmcsr[i] & 3);
}

static void cmt_requests(sh2_t *cpu, int i)
{
	sh7042_t *x = &cpu->x;
	const bool want = (x->cmcsr[i] & 0xc0) == 0xc0;
	const bool have = (x->cmt_req >> i) & 1;
	if (want == have)
		return;
	x->cmt_req = (uint8_t)((x->cmt_req & ~(1u << i)) | ((unsigned)want << i));
	sh2_intc_set(cpu, cmt_vector[i], want);
}

static void cmt_tick(sh2_t *cpu, uint64_t from, uint64_t to)
{
	sh7042_t *x = &cpu->x;
	for (int i = 0; i < 2; i++)
	{
		uint64_t edges;
		if (!((x->cmstr >> i) & 1))
			continue;
		edges = mtu_edge_count(from, to, cmt_shift(x, i), 0);
		while (edges)
		{
			const uint32_t e = (uint32_t)(uint16_t)(x->cmcor[i] - x->cmcnt[i]) + 1;
			if (edges < e)
			{
				x->cmcnt[i] = (uint16_t)(x->cmcnt[i] + edges);
				break;
			}
			edges -= e;
			x->cmcnt[i] = 0;
			x->cmcsr[i] |= 0x80;
			if (x->cmcsr[i] & 0x40)
			{
				x->cmt_req |= (uint8_t)(1u << i);
				sh2_intc_raise(cpu, cmt_vector[i]);
			}
		}
	}
}

static uint32_t cmt_horizon(const sh7042_t *x)
{
	uint32_t best = UINT32_MAX;
	for (int i = 0; i < 2; i++)
	{
		uint64_t c;
		if (!((x->cmstr >> i) & 1) || !(x->cmcsr[i] & 0x40))
			continue;
		c = mtu_cycles_to_edge(x->phi, cmt_shift(x, i), 0, (uint32_t)(uint16_t)(x->cmcor[i] - x->cmcnt[i]) + 1);
		if (c < best)
			best = (uint32_t)c;
	}
	return best;
}

/* ------------------------------------------------------------------ */
/* the A/D converters                                                 */
/* ------------------------------------------------------------------ */

static bool adc_is_ms(const sh2_t *cpu)
{
	return cpu->model == SH2_MODEL_SH7042A;
}

static int adc_vector(const sh2_t *cpu, int u)
{
	return adc_is_ms(cpu) ? 136 + u : 136;
}

static uint16_t adc_sample(sh2_t *cpu, int channel)
{
	const uint16_t v = cpu->bus.read_adc ? cpu->bus.read_adc(cpu->bus.user, channel) : 0;
	return (uint16_t)(v & 0x3ff);
}

static void adc_requests(sh2_t *cpu, int u)
{
	sh7042_adc_t *a = &cpu->x.adc[u];
	const bool want = (a->csr & 0xc0) == 0xc0;
	if (want == a->req)
		return;
	a->req = want;
	sh2_intc_set(cpu, adc_vector(cpu, u), want);
}

static uint32_t adcms_conversion(const sh7042_adc_t *a)
{
	const uint32_t one = (a->csr & 0x08) ? 134u : 266u;
	const uint32_t n = (a->csr & 0x10) ? (uint32_t)(a->csr & 3) + 1u : 1u;
	return one * n;
}

static void adcms_csr_write(sh2_t *cpu, int u, uint8_t data)
{
	sh7042_adc_t *a = &cpu->x.adc[u];
	const bool was = (a->csr & 0x20) != 0;
	a->csr = (uint8_t)((a->csr & data & 0x80) | (data & 0x7b));
	adc_requests(cpu, u);
	if ((a->csr & 0x20) && !was)
		a->timer = adcms_conversion(a);
	else if (!(a->csr & 0x20))
		a->timer = 0;
}

static void adcms_tick(sh2_t *cpu, int u, uint32_t cycles)
{
	sh7042_adc_t *a = &cpu->x.adc[u];
	const int base = 4 * u;
	int last;
	if (!a->timer)
		return;
	if (a->timer > cycles)
	{
		a->timer -= cycles;
		return;
	}
	a->timer = 0;
	last = a->csr & 3;
	if (a->csr & 0x10)
	{
		for (int c = 0; c <= last; c++)
			a->addr[c] = adc_sample(cpu, base + c);
		a->timer = adcms_conversion(a);
	}
	else
	{
		a->addr[last] = adc_sample(cpu, base + last);
		a->csr &= (uint8_t)~0x20;
	}
	a->csr |= 0x80;
	adc_requests(cpu, u);
}

static uint32_t adchs_time(const sh7042_adc_t *a)
{
	uint32_t t = (a->csr & 0x10) ? 44u : 24u;
	if (a->first)
		t += (a->csr & 0x10) ? 20u : 10u;
	if (a->first && !(a->cr & 0x40))
		t += 200;
	return t;
}

static void adchs_begin_round(sh7042_adc_t *a)
{
	if (a->csr & 0x08)
	{
		a->channel = 0;
		a->count = (uint8_t)((a->csr & 7) + 1);
	}
	else
	{
		a->channel = a->csr & 7;
		a->count = 1;
	}
}

static void adchs_csr_write(sh2_t *cpu, uint8_t data)
{
	sh7042_adc_t *a = &cpu->x.adc[0];
	const bool was = (a->csr & 0x20) != 0;
	a->csr = (uint8_t)((a->csr & data & 0x80) | (data & 0x7f));
	adc_requests(cpu, 0);
	if ((a->csr & 0x20) && !was)
	{
		adchs_begin_round(a);
		a->first = true;
		a->timer = adchs_time(a);
	}
	else if (!(a->csr & 0x20))
		a->timer = 0;
}

static void adchs_store(sh7042_adc_t *a, int channel, uint16_t v)
{
	const int buffers = a->cr & 3;
	if (buffers && channel < 4)
	{
		switch (buffers)
		{
		case 1:
			a->addr[1] = a->addr[0];
			a->addr[0] = v;
			return;
		case 2:
			a->addr[2 + (channel & 1)] = a->addr[channel & 1];
			a->addr[channel & 1] = v;
			return;
		default:
			a->addr[3] = a->addr[2];
			a->addr[2] = a->addr[1];
			a->addr[1] = a->addr[0];
			a->addr[0] = v;
			return;
		}
	}
	a->addr[channel] = v;
}

static void adchs_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7042_adc_t *a = &cpu->x.adc[0];
	if (!a->timer)
		return;
	if (a->timer > cycles)
	{
		a->timer -= cycles;
		return;
	}
	a->timer = 0;
	adchs_store(a, a->channel, adc_sample(cpu, a->channel));
	a->first = false;
	if (--a->count)
	{
		a->channel++;
		a->timer = adchs_time(a);
		return;
	}
	a->csr |= 0x80;
	adc_requests(cpu, 0);
	if (a->cr & 0x08)
	{
		adchs_begin_round(a);
		a->timer = adchs_time(a);
	}
	else
		a->csr &= (uint8_t)~0x20;
}

static void adc_tick(sh2_t *cpu, uint32_t cycles)
{
	if (adc_is_ms(cpu))
	{
		adcms_tick(cpu, 0, cycles);
		adcms_tick(cpu, 1, cycles);
	}
	else
		adchs_tick(cpu, cycles);
}

/* ------------------------------------------------------------------ */
/* the ports                                                          */
/* ------------------------------------------------------------------ */

enum
{
	PORT_PA_MASK = 0x00ffffffu, PORT_PB_MASK = 0x03ffu
};

static uint32_t port32_pins(sh2_t *cpu, int port)
{
	return cpu->ext.read_port32 ? cpu->ext.read_port32(cpu->bus.user, port) : 0;
}

static uint16_t port16_pins(sh2_t *cpu, int port)
{
	return cpu->bus.read_port ? cpu->bus.read_port(cpu->bus.user, port) : 0;
}

static void port32_notify(sh2_t *cpu, int index, int port, uint32_t dr, uint32_t ior)
{
	sh7042_t *x = &cpu->x;
	const uint32_t out = dr & ior;
	if (x->port_out32[index] == out && x->port_ior32[index] == ior)
		return;
	x->port_out32[index] = out;
	x->port_ior32[index] = ior;
	if (cpu->ext.write_port32)
		cpu->ext.write_port32(cpu->bus.user, port, out, ior);
}

static void port16_notify(sh2_t *cpu, int index, int port, uint16_t dr, uint16_t ior)
{
	sh7042_t *x = &cpu->x;
	const uint16_t out = (uint16_t)(dr & ior);
	if (x->port_out16[index] == out && x->port_ior16[index] == ior)
		return;
	x->port_out16[index] = out;
	x->port_ior16[index] = ior;
	if (cpu->bus.write_port)
		cpu->bus.write_port(cpu->bus.user, port, out, ior);
}

static uint32_t porta_read(sh2_t *cpu)
{
	const sh7042_t *x = &cpu->x;
	return ((x->pa_dr & x->pa_ior) | (port32_pins(cpu, SH2_PORT_A) & ~x->pa_ior)) & PORT_PA_MASK;
}

static uint32_t portd_read(sh2_t *cpu)
{
	const sh7042_t *x = &cpu->x;
	return (x->pd_dr & x->pd_ior) | (port32_pins(cpu, SH2_PORT_D) & ~x->pd_ior);
}

static uint16_t port16_read(sh2_t *cpu, int port, uint16_t dr, uint16_t ior, uint16_t mask)
{
	return (uint16_t)(((dr & ior) | (port16_pins(cpu, port) & ~ior)) & mask);
}

static void portd_update(sh2_t *cpu) { port32_notify(cpu, 1, SH2_PORT_D, cpu->x.pd_dr, cpu->x.pd_ior); }
static void porta_update(sh2_t *cpu) { port32_notify(cpu, 0, SH2_PORT_A, cpu->x.pa_dr, cpu->x.pa_ior); }
static void portb_update(sh2_t *cpu) { port16_notify(cpu, 0, SH2_PORT_B, cpu->x.pb_dr, cpu->x.pb_ior); }
static void portc_update(sh2_t *cpu) { port16_notify(cpu, 1, SH2_PORT_C, cpu->x.pc_dr, cpu->x.pc_ior); }
static void porte_update(sh2_t *cpu) { port16_notify(cpu, 2, SH2_PORT_E, cpu->x.pe_dr, cpu->x.pe_ior); }

/* ------------------------------------------------------------------ */
/* the DMA controller                                                 */
/* ------------------------------------------------------------------ */

static int dma_rs(const sh7042_dma_t *d)
{
	return (int)((d->chcr >> 8) & 15);
}

static bool dma_rs_external(int rs)
{
	return rs == 0 || rs == 2 || rs == 3;
}

static int dma_source_vector(const sh2_t *cpu, int rs)
{
	static const int vectors[16] = { 0, 0, 0, 0, 0, 0, 88, 96, 104, 112, 120, 136, 130, 129, 134, 133 };
	if (rs == 11 && cpu->model == SH2_MODEL_SH7042A)
		return 137;
	return vectors[rs];
}

static bool dma_master(const sh2_t *cpu)
{
	return (cpu->x.dmaor & 1) != 0;
}

static bool dma_enabled(const sh2_t *cpu, int n)
{
	return dma_master(cpu) && (cpu->x.dmaor & 6) == 0 && (cpu->x.dma[n].chcr & (DMA_DE | DMA_TE)) == DMA_DE;
}

static bool dma_wanted(const sh2_t *cpu, int n)
{
	const sh7042_dma_t *d = &cpu->x.dma[n];
	const int rs = dma_rs(d);
	if (rs == 4)
		return true;
	if (dma_rs_external(rs))
	{
		if (n > 1)
			return false;
		return d->dreq && ((d->chcr & DMA_DS) == 0 || d->edge);
	}
	if (rs >= 6)
		return d->req;
	return false;
}

static void dma_check(sh2_t *cpu, int n)
{
	sh7042_dma_t *d = &cpu->x.dma[n];
	if (!dma_enabled(cpu, n))
	{
		d->active = false;
		d->timer = 0;
		return;
	}
	if (d->active)
		return;
	if (((d->chcr >> 3) & 3) == 3 || ((d->chcr >> 12) & 3) == 3 || ((d->chcr >> 14) & 3) == 3)
		return;
	if (dma_wanted(cpu, n))
	{
		d->active = true;
		d->timer = 2;
	}
}

static void dma_requests(sh2_t *cpu, int n)
{
	sh7042_dma_t *d = &cpu->x.dma[n];
	const bool want = (d->chcr & (DMA_TE | DMA_IE)) == (DMA_TE | DMA_IE);
	if (want == d->int_req)
		return;
	d->int_req = want;
	sh2_intc_set(cpu, dma_vector[n], want);
}

int sh7042_dma_activate(sh2_t *cpu, int vector)
{
	for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
	{
		sh7042_dma_t *d = &cpu->x.dma[n];
		const int rs = dma_rs(d);
		if (rs < 6 || dma_source_vector(cpu, rs) != vector)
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

void sh7042_dreq_changed(sh2_t *cpu, int channel, bool was, bool now)
{
	sh7042_dma_t *d = &cpu->x.dma[channel];
	if (!was && now)
		d->edge = true;
	dma_check(cpu, channel);
}

static void dma_acknowledge(sh2_t *cpu, int rs)
{
	if (rs >= 6 && rs <= 10)
	{
		sh7042_mtu_t *c = &cpu->x.mtu[rs - 6];
		c->tsr &= (uint8_t)~TSR_TGFA;
		mtu_requests(cpu, rs - 6);
	}
	else if (rs == 11)
	{
		const int u = adc_is_ms(cpu) ? 1 : 0;
		cpu->x.adc[u].csr &= (uint8_t)~0x80;
		adc_requests(cpu, u);
	}
	else if (rs >= 12)
		sh2_sci_dma_ack(cpu, (rs - 12) >> 1, (rs & 1) != 0);
}

static uint32_t dma_read(sh2_t *cpu, uint32_t address, uint32_t size)
{
	switch (size)
	{
	case 1: return sh2_mem_read8(cpu, address);
	case 2: return sh2_mem_read16(cpu, address);
	default: return sh2_mem_read32(cpu, address);
	}
}

static void dma_write(sh2_t *cpu, uint32_t address, uint32_t size, uint32_t data)
{
	switch (size)
	{
	case 1: sh2_mem_write8(cpu, address, (uint8_t)data); break;
	case 2: sh2_mem_write16(cpu, address, (uint16_t)data); break;
	default: sh2_mem_write32(cpu, address, data); break;
	}
}

static void dma_unit(sh2_t *cpu, int n)
{
	sh7042_dma_t *d = &cpu->x.dma[n];
	const int rs = dma_rs(d);
	const uint32_t size = 1u << ((d->chcr >> 3) & 3);
	const uint32_t sm = (d->chcr >> 12) & 3;
	const uint32_t dm = (d->chcr >> 14) & 3;
	const bool burst = (d->chcr & DMA_TM) != 0;
	uint32_t data;

	if (rs >= 6)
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
		uint32_t source;
		if (n == 3 && (d->chcr & DMA_DI))
		{
			if (sm == 2)
				d->sar -= 4;
			source = sh2_mem_read32(cpu, d->sar);
			if (sm == 1)
				d->sar += 4;
		}
		else
		{
			if (sm == 2)
				d->sar -= size;
			source = d->sar;
		}
		data = dma_read(cpu, source, size);
		if (!(n == 3 && (d->chcr & DMA_DI)) && sm == 1)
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

	d->tcr = (d->tcr - 1) & 0xffffff;
	d->units++;
	if (n == 2 && (d->chcr & DMA_RO) && !(d->units & 3))
		d->sar = d->sar_start;
	if (rs >= 6)
		dma_acknowledge(cpu, rs);

	if (d->tcr == 0)
	{
		d->chcr |= DMA_TE;
		d->active = false;
		d->timer = 0;
		d->units = 0;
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
		if (rs == 4)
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

static int dma_priority(const sh2_t *cpu, int start, int k)
{
	static const uint8_t order[3][4] = { { 0, 1, 2, 3 }, { 0, 2, 3, 1 }, { 2, 0, 1, 3 } };
	const int mode = (cpu->x.dmaor >> 8) & 3;
	if (mode == 3)
		return (start + k) & 3;
	return order[mode][k];
}

static void dma_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7042_t *x = &cpu->x;
	while (cycles)
	{
		uint32_t step = cycles;
		bool any = false;
		for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
			if (x->dma[n].active && x->dma[n].timer)
			{
				any = true;
				if (x->dma[n].timer < step)
					step = x->dma[n].timer;
			}
		if (!any)
			return;
		for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
			if (x->dma[n].active && x->dma[n].timer)
				x->dma[n].timer -= step;
		cycles -= step;
		{
			const int start = x->dma_last;
			for (int k = 0; k < SH7042_DMA_CHANNELS; k++)
			{
				const int n = dma_priority(cpu, start, k);
				sh7042_dma_t *d = &x->dma[n];
				if (!d->active || d->timer)
					continue;
				dma_unit(cpu, n);
				x->dma_last = (uint8_t)((n + 1) & 3);
			}
		}
	}
}

static uint32_t dma_horizon(const sh7042_t *x)
{
	uint32_t best = UINT32_MAX;
	for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
		if (x->dma[n].active && x->dma[n].timer && x->dma[n].timer < best)
			best = x->dma[n].timer;
	return best;
}

/* ------------------------------------------------------------------ */
/* the peripheral clock                                               */
/* ------------------------------------------------------------------ */

void sh7042_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7042_t *x = &cpu->x;
	const uint64_t from = x->phi;
	const uint64_t to = from + cycles;
	x->phi = to;

	mtu_tick(cpu, from, to);
	if (x->cmstr & 3)
		cmt_tick(cpu, from, to);
	if (cpu->wtcsr & 0x20)
		sh2_wdt_update(cpu, cycles);
	adc_tick(cpu, cycles);
	dma_tick(cpu, cycles);
	if (cpu->sci[0].tx_busy || cpu->sci[0].rx_pending)
		sh2_sci_update(cpu, 0, cycles);
	if (cpu->sci[1].tx_busy || cpu->sci[1].rx_pending)
		sh2_sci_update(cpu, 1, cycles);
}

static uint32_t mtu_horizon(sh2_t *cpu)
{
	const sh7042_t *x = &cpu->x;
	sh7042_memo_t *xm = &cpu->xm;
	uint32_t best = UINT32_MAX;
	if (xm->hz_ok && xm->hz_gen == xm->gen && xm->hz_epoch == xm->epoch)
		return xm->hz_at == UINT64_MAX ? UINT32_MAX : (uint32_t)(xm->hz_at - x->phi);
	mtu_refresh_all(cpu);
	for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
	{
		const sh7042_mtu_t *c = &x->mtu[n];
		int shift;
		uint32_t phase;
		uint32_t e;
		uint64_t cycles;
		if (!((xm->loud >> n) & 1))
			continue;
		mtu_clock(&xm->mtu[n], &shift, &phase);
		e = mtu_edges_to_event(c, &xm->mtu[n], n, (n == 2 && x->mtu[1].active && (x->mtu[1].tcr & 7) == 7)
			? MTU_EVENTS_INTERRUPT_OVERFLOW : MTU_EVENTS_INTERRUPT);
		if (e == UINT32_MAX)
			continue;
		cycles = mtu_cycles_to_edge(x->phi, shift, phase, e);
		if (cycles < best)
			best = (uint32_t)cycles;
	}
	xm->hz_at = best == UINT32_MAX ? UINT64_MAX : x->phi + best;
	xm->hz_gen = xm->gen;
	xm->hz_epoch = xm->epoch;
	xm->hz_ok = true;
	return best;
}

static uint32_t adc_horizon(const sh2_t *cpu)
{
	uint32_t best = UINT32_MAX;
	for (int u = 0; u < 2; u++)
		if (cpu->x.adc[u].timer && cpu->x.adc[u].timer < best)
			best = cpu->x.adc[u].timer;
	return best;
}

uint32_t sh7042_horizon(sh2_t *cpu)
{
	uint32_t h = mtu_horizon(cpu), d;
	d = cmt_horizon(&cpu->x); if (d < h) h = d;
	d = sh2_wdt_horizon(cpu); if (d < h) h = d;
	d = adc_horizon(cpu); if (d < h) h = d;
	d = dma_horizon(&cpu->x); if (d < h) h = d;
	d = sh2_sci_horizon(cpu, 0); if (d < h) h = d;
	d = sh2_sci_horizon(cpu, 1); if (d < h) h = d;
	return h ? h : 1;
}

/* ------------------------------------------------------------------ */
/* the register block                                                 */
/* ------------------------------------------------------------------ */

static bool stored_register(uint32_t off)
{
	return (off >= 0x20a && off < 0x224)
		|| (off >= 0x388 && off < 0x390)
		|| (off >= 0x398 && off < 0x39e)
		|| (off >= 0x3a8 && off < 0x3ae)
		|| (off >= 0x3b8 && off < 0x3bc)
		|| (off >= 0x3c0 && off < 0x3c4)
		|| off == 0x3c8 || off == 0x3c9
		|| (off >= 0x580 && off < 0x584)
		|| (off >= 0x600 && off < 0x60a)
		|| off == 0x614 || off == 0x628
		|| (off >= 0x700 && off < 0x70a)
		|| off == 0x740 || off == 0x741;
}

static bool mtu_access(const sh2_t *cpu, uint32_t off)
{
	return off >= 0x230 || (cpu->bcr1 & 0x2000) != 0;
}

static const reg_ref_t *byte_lookup(uint32_t off)
{
	for (size_t i = 0; i < sizeof(mtu_byte_regs) / sizeof(mtu_byte_regs[0]); i++)
		if (mtu_byte_regs[i].off == off)
			return &mtu_byte_regs[i];
	return NULL;
}

static const reg_ref_t *word_lookup(uint32_t off)
{
	for (size_t i = 0; i < sizeof(mtu_word_regs) / sizeof(mtu_word_regs[0]); i++)
		if (mtu_word_regs[i].off == off)
			return &mtu_word_regs[i];
	return NULL;
}

static uint8_t tstr_value(const sh7042_t *x)
{
	return (uint8_t)((x->mtu[0].active ? 1 : 0) | (x->mtu[1].active ? 2 : 0) | (x->mtu[2].active ? 4 : 0)
		| (x->mtu[3].active ? 0x40 : 0) | (x->mtu[4].active ? 0x80 : 0));
}

static uint8_t mtu_byte_read(const sh7042_mtu_t *c, int n, int reg)
{
	switch (reg)
	{
	case MTU_REG_TCR: return (n == 1 || n == 2) ? (uint8_t)(c->tcr & 0x7f) : c->tcr;
	case MTU_REG_TMDR: return (uint8_t)(0xc0 | (c->tmdr & (mtu_has_buffers(n) ? 0x3f : 0x0f)));
	case MTU_REG_TIORH: return c->tiorh;
	case MTU_REG_TIORL: return c->tiorl;
	case MTU_REG_TIER:
	{
		uint8_t v = (uint8_t)((c->tier & mtu_tier_mask[n]) | 0x40);
		if (n == 1 || n == 2)
			v |= 0x0c;
		return v;
	}
	default: return (uint8_t)(c->tsr | 0xc0);
	}
}

static void mtu_byte_write(sh2_t *cpu, int n, int reg, uint8_t data)
{
	sh7042_mtu_t *c = &cpu->x.mtu[n];
	switch (reg)
	{
	case MTU_REG_TCR: c->tcr = (n == 1 || n == 2) ? (uint8_t)(data & 0x7f) : data; break;
	case MTU_REG_TMDR: c->tmdr = (uint8_t)(data & (mtu_has_buffers(n) ? 0x3f : 0x0f)); break;
	case MTU_REG_TIORH: c->tiorh = data; break;
	case MTU_REG_TIORL: c->tiorl = data; break;
	case MTU_REG_TIER:
		c->tier = (uint8_t)(data & mtu_tier_mask[n]);
		mtu_requests(cpu, n);
		break;
	default:
		c->tsr = (uint8_t)(c->tsr & (data | ~mtu_flag_mask[n]));
		mtu_requests(cpu, n);
		break;
	}
}

static void tcnt_write(sh2_t *cpu, int n, uint16_t data)
{
	cpu->x.mtu[n].tcnt = data;
	if (mtu_synchronized(cpu, n))
		for (int m = 0; m < SH7042_MTU_CHANNELS; m++)
			if (m != n && mtu_synchronized(cpu, m))
				cpu->x.mtu[m].tcnt = data;
}

static bool reg_rd8(sh2_t *cpu, uint32_t off, uint8_t *out)
{
	const sh7042_t *x = &cpu->x;
	const reg_ref_t *r;

	if (off - IO_SCI0 < 6) { *out = sh2_sci_read(cpu, 0, (int)(off - IO_SCI0)); return true; }
	if (off - IO_SCI1 < 6) { *out = sh2_sci_read(cpu, 1, (int)(off - IO_SCI1)); return true; }
	if (off == IO_TSTR) { *out = tstr_value(x); return true; }
	if (off == IO_TSYR) { *out = x->tsyr; return true; }
	if ((r = byte_lookup(off)))
	{
		*out = (r->n >= 3 && !mtu_access(cpu, off)) ? 0 : mtu_byte_read(&x->mtu[r->n], r->n, r->reg);
		return true;
	}
	if (adc_is_ms(cpu))
	{
		if (off == IO_MS_ADCSR0 || off == IO_MS_ADCSR1)
		{
			*out = x->adc[off - IO_MS_ADCSR0].csr;
			return true;
		}
		if (off == IO_MS_ADCR0 || off == IO_MS_ADCR1)
		{
			*out = x->adc[off - IO_MS_ADCR0].cr;
			return true;
		}
	}
	else
	{
		if (off == IO_HS_ADCSR) { *out = x->adc[0].csr; return true; }
		if (off == IO_HS_ADCR) { *out = x->adc[0].cr; return true; }
	}
	if (off == IO_WDT) { *out = cpu->wtcsr; return true; }
	if (off == IO_WDT + 1) { *out = cpu->wtcnt; return true; }
	if (off == IO_RSTCSR + 1) { *out = cpu->rstcsr; return true; }
	if (stored_register(off))
	{
		*out = (off >= 0x200 && off < 0x230 && !mtu_access(cpu, off)) ? 0 : x->io[off];
		return true;
	}
	return false;
}

static bool reg_rd16(sh2_t *cpu, uint32_t off, uint16_t *out)
{
	const sh7042_t *x = &cpu->x;
	const reg_ref_t *r;

	if (off - IO_IPRA < 16 && !(off & 1))
	{
		const int i = (int)((off - IO_IPRA) >> 1);
		*out = (uint16_t)(i == 7 ? (cpu->ipr[i] & 0xff00) : cpu->ipr[i]);
		return true;
	}
	if ((r = word_lookup(off)))
	{
		if (r->n >= 3 && !mtu_access(cpu, off))
			*out = 0;
		else
			*out = r->reg == MTU_WORD_TCNT ? x->mtu[r->n].tcnt : x->mtu[r->n].tgr[r->reg];
		return true;
	}
	switch (off)
	{
	case IO_ICR:
		*out = (uint16_t)((cpu->icr & 0x01ff) | ((cpu->nmi_line == ((cpu->icr & 0x0100) != 0)) ? 0x8000u : 0u));
		return true;
	case IO_ISR: *out = (uint16_t)(cpu->isr & 0xff); return true;
	case IO_PADRH: *out = (uint16_t)(porta_read(cpu) >> 16); return true;
	case IO_PADRL: *out = (uint16_t)porta_read(cpu); return true;
	case IO_PAIORH: *out = (uint16_t)(x->pa_ior >> 16); return true;
	case IO_PAIORL: *out = (uint16_t)x->pa_ior; return true;
	case IO_PBDR: *out = port16_read(cpu, SH2_PORT_B, x->pb_dr, x->pb_ior, PORT_PB_MASK); return true;
	case IO_PCDR: *out = port16_read(cpu, SH2_PORT_C, x->pc_dr, x->pc_ior, 0xffff); return true;
	case IO_PBIOR: *out = x->pb_ior; return true;
	case IO_PCIOR: *out = x->pc_ior; return true;
	case IO_PDDRH: *out = (uint16_t)(portd_read(cpu) >> 16); return true;
	case IO_PDDRL: *out = (uint16_t)portd_read(cpu); return true;
	case IO_PDIORH: *out = (uint16_t)(x->pd_ior >> 16); return true;
	case IO_PDIORL: *out = (uint16_t)x->pd_ior; return true;
	case IO_PEDR: *out = port16_read(cpu, SH2_PORT_E, x->pe_dr, x->pe_ior, 0xffff); return true;
	case IO_PFDR: *out = (uint16_t)(port16_pins(cpu, SH2_PORT_F) & 0xff); return true;
	case IO_PEIOR: *out = x->pe_ior; return true;
	case IO_CMSTR: *out = (uint16_t)(x->cmstr & 3); return true;
	case IO_CMCSR0: *out = (uint16_t)(x->cmcsr[0] & 0xc3); return true;
	case IO_CMCNT0: *out = x->cmcnt[0]; return true;
	case IO_CMCOR0: *out = x->cmcor[0]; return true;
	case IO_CMCSR1: *out = (uint16_t)(x->cmcsr[1] & 0xc3); return true;
	case IO_CMCNT1: *out = x->cmcnt[1]; return true;
	case IO_CMCOR1: *out = x->cmcor[1]; return true;
	case IO_BSC + 0: *out = (uint16_t)(cpu->bcr1 & 0x21ff); return true;
	case IO_BSC + 2: *out = cpu->bcr2; return true;
	case IO_BSC + 4: *out = cpu->wcr1; return true;
	case IO_BSC + 6: *out = (uint16_t)(cpu->wcr2 & 0x03ff); return true;
	case IO_BSC + 10: *out = cpu->dcr; return true;
	case IO_BSC + 12: *out = (uint16_t)(cpu->rtcsr & 0xff); return true;
	case IO_BSC + 14: *out = (uint16_t)(cpu->rtcnt & 0xff); return true;
	case IO_BSC + 16: *out = (uint16_t)(cpu->rtcor & 0xff); return true;
	case IO_DMAOR: *out = (uint16_t)(x->dmaor & 0x0307); return true;
	default: break;
	}
	if (adc_is_ms(cpu))
	{
		if (off >= IO_MS_ADDR && off < IO_MS_ADDR + 16 && !(off & 1))
		{
			const int i = (int)((off - IO_MS_ADDR) >> 1);
			*out = (uint16_t)(x->adc[i >> 2].addr[i & 3] << 6);
			return true;
		}
	}
	else if (off >= IO_HS_ADDR && off < IO_HS_ADDR + 16 && !(off & 1))
	{
		*out = x->adc[0].addr[(off - IO_HS_ADDR) >> 1];
		return true;
	}
	return false;
}

static bool reg_rd32(sh2_t *cpu, uint32_t off, uint32_t *out)
{
	if (off >= IO_DMA && off < IO_DMA + 0x40 && !(off & 3))
	{
		const sh7042_dma_t *d = &cpu->x.dma[(off - IO_DMA) >> 4];
		switch ((off - IO_DMA) & 15)
		{
		case 0: *out = d->sar; return true;
		case 4: *out = d->dar; return true;
		case 8: *out = d->tcr & 0xffffff; return true;
		default: *out = d->chcr; return true;
		}
	}
	return false;
}

static uint32_t io_read(sh2_t *cpu, uint32_t off, int width)
{
	uint8_t b;
	uint16_t w;
	uint32_t l;

	if (width == 4)
	{
		if (reg_rd32(cpu, off, &l))
			return l;
		return (io_read(cpu, off, 2) << 16) | io_read(cpu, off + 2, 2);
	}
	if (width == 2)
	{
		if (reg_rd16(cpu, off, &w))
			return w;
		if (reg_rd32(cpu, off & ~3u, &l))
			return (off & 2) ? (l & 0xffff) : (l >> 16);
		return (io_read(cpu, off, 1) << 8) | io_read(cpu, off + 1, 1);
	}
	if (reg_rd8(cpu, off, &b))
		return b;
	if (reg_rd16(cpu, off & ~1u, &w))
		return (off & 1) ? (w & 0xff) : (w >> 8);
	if (reg_rd32(cpu, off & ~3u, &l))
		return (l >> (8 * (3 - (off & 3)))) & 0xff;
	return 0;
}

uint32_t sh7042_io_read(sh2_t *cpu, uint32_t off, int width)
{
	if (width == 1)
		return io_read(cpu, off, 1);
	if (width == 2)
		return io_read(cpu, off & ~1u, 2);
	return io_read(cpu, off & ~3u, 4);
}

static bool reg_wr8(sh2_t *cpu, uint32_t off, uint8_t data)
{
	sh7042_t *x = &cpu->x;
	const reg_ref_t *r;

	if (off - IO_SCI0 < 6) { sh2_sci_write(cpu, 0, (int)(off - IO_SCI0), data); return true; }
	if (off - IO_SCI1 < 6) { sh2_sci_write(cpu, 1, (int)(off - IO_SCI1), data); return true; }
	if (off == IO_TSTR)
	{
		x->mtu[0].active = (data & 0x01) != 0;
		x->mtu[1].active = (data & 0x02) != 0;
		x->mtu[2].active = (data & 0x04) != 0;
		x->mtu[3].active = (data & 0x40) != 0;
		x->mtu[4].active = (data & 0x80) != 0;
		return true;
	}
	if (off == IO_TSYR) { x->tsyr = (uint8_t)(data & 0xc7); return true; }
	if ((r = byte_lookup(off)))
	{
		if (r->n < 3 || mtu_access(cpu, off))
			mtu_byte_write(cpu, r->n, r->reg, data);
		return true;
	}
	if (adc_is_ms(cpu))
	{
		if (off == IO_MS_ADCSR0 || off == IO_MS_ADCSR1)
		{
			adcms_csr_write(cpu, (int)(off - IO_MS_ADCSR0), data);
			return true;
		}
		if (off == IO_MS_ADCR0 || off == IO_MS_ADCR1)
		{
			x->adc[off - IO_MS_ADCR0].cr = (uint8_t)((data & 0x80) | 0x7f);
			return true;
		}
	}
	else
	{
		if (off == IO_HS_ADCSR) { adchs_csr_write(cpu, data); return true; }
		if (off == IO_HS_ADCR) { x->adc[0].cr = (uint8_t)(data & 0x7f); return true; }
	}
	if (off == IO_WDT || off == IO_WDT + 1 || off == IO_RSTCSR || off == IO_RSTCSR + 1)
		return true;
	if (stored_register(off))
	{
		if (off >= 0x200 && off < 0x230 && !mtu_access(cpu, off))
			return true;
		if (off == 0x220 || off == 0x221)
			return true;
		x->io[off] = data;
		return true;
	}
	return false;
}

static void dma_chcr_write(sh2_t *cpu, int n, uint32_t data)
{
	sh7042_dma_t *d = &cpu->x.dma[n];
	uint32_t mask = 0xff3f;
	if (n < 2)
		mask |= 0x70040;
	if (n == 2)
		mask |= DMA_RO;
	if (n == 3)
		mask |= DMA_DI;
	d->chcr = (data & mask & ~(uint32_t)DMA_TE) | (d->chcr & data & DMA_TE);
	if (!dma_rs_external(dma_rs(d)))
		d->edge = false;
	if (dma_rs(d) < 6)
		d->req = false;
	dma_requests(cpu, n);
	d->units = 0;
	dma_check(cpu, n);
}

static bool reg_wr16(sh2_t *cpu, uint32_t off, uint16_t data)
{
	sh7042_t *x = &cpu->x;
	const reg_ref_t *r;

	if (off - IO_IPRA < 16 && !(off & 1))
	{
		cpu->ipr[(off - IO_IPRA) >> 1] = data;
		return true;
	}
	if ((r = word_lookup(off)))
	{
		if (r->n < 3 || mtu_access(cpu, off))
		{
			if (r->reg == MTU_WORD_TCNT)
				tcnt_write(cpu, r->n, data);
			else
				x->mtu[r->n].tgr[r->reg] = data;
		}
		return true;
	}
	switch (off)
	{
	case IO_ICR: cpu->icr = (uint16_t)(data & 0x01ff); sh2_irq_pins_update(cpu); return true;
	case IO_ISR:
	{
		const uint16_t old = cpu->isr;
		cpu->isr = (uint16_t)((old & ~cpu->icr) | (old & data & cpu->icr));
		sh2_irq_pins_update(cpu);
		return true;
	}
	case IO_PADRH:
		x->pa_dr = (x->pa_dr & 0xffffu) | ((uint32_t)data << 16);
		x->pa_dr &= PORT_PA_MASK;
		porta_update(cpu);
		return true;
	case IO_PADRL: x->pa_dr = (x->pa_dr & 0xffff0000u) | data; porta_update(cpu); return true;
	case IO_PAIORH:
		x->pa_ior = ((x->pa_ior & 0xffffu) | ((uint32_t)data << 16)) & PORT_PA_MASK;
		porta_update(cpu);
		return true;
	case IO_PAIORL: x->pa_ior = (x->pa_ior & 0xffff0000u) | data; porta_update(cpu); return true;
	case IO_PBDR: x->pb_dr = (uint16_t)(data & PORT_PB_MASK); portb_update(cpu); return true;
	case IO_PCDR: x->pc_dr = data; portc_update(cpu); return true;
	case IO_PBIOR: x->pb_ior = (uint16_t)(data & PORT_PB_MASK); portb_update(cpu); return true;
	case IO_PCIOR: x->pc_ior = data; portc_update(cpu); return true;
	case IO_PDDRH: x->pd_dr = (x->pd_dr & 0xffffu) | ((uint32_t)data << 16); portd_update(cpu); return true;
	case IO_PDDRL: x->pd_dr = (x->pd_dr & 0xffff0000u) | data; portd_update(cpu); return true;
	case IO_PDIORH: x->pd_ior = (x->pd_ior & 0xffffu) | ((uint32_t)data << 16); portd_update(cpu); return true;
	case IO_PDIORL: x->pd_ior = (x->pd_ior & 0xffff0000u) | data; portd_update(cpu); return true;
	case IO_PEDR: x->pe_dr = data; porte_update(cpu); return true;
	case IO_PFDR: return true;
	case IO_PEIOR: x->pe_ior = data; porte_update(cpu); return true;
	case IO_CMSTR: x->cmstr = (uint16_t)(data & 3); return true;
	case IO_CMCSR0:
	case IO_CMCSR1:
	{
		const int i = off == IO_CMCSR1;
		x->cmcsr[i] = (uint16_t)((x->cmcsr[i] & data & 0x80) | (data & 0x43));
		cmt_requests(cpu, i);
		return true;
	}
	case IO_CMCNT0: x->cmcnt[0] = data; return true;
	case IO_CMCOR0: x->cmcor[0] = data; return true;
	case IO_CMCNT1: x->cmcnt[1] = data; return true;
	case IO_CMCOR1: x->cmcor[1] = data; return true;
	case IO_WDT: sh2_wdt_write16(cpu, data); return true;
	case IO_RSTCSR: sh2_wdt_reset_write16(cpu, data); return true;
	case IO_BSC + 0: cpu->bcr1 = data; return true;
	case IO_BSC + 2: cpu->bcr2 = data; return true;
	case IO_BSC + 4: cpu->wcr1 = data; return true;
	case IO_BSC + 6: cpu->wcr2 = data; return true;
	case IO_BSC + 10: cpu->dcr = data; return true;
	case IO_BSC + 12: if ((data >> 8) == 0xa5) cpu->rtcsr = (uint16_t)(data & 0xff); return true;
	case IO_BSC + 14: if ((data >> 8) == 0x69) cpu->rtcnt = (uint16_t)(data & 0xff); return true;
	case IO_BSC + 16: if ((data >> 8) == 0x96) cpu->rtcor = (uint16_t)(data & 0xff); return true;
	case IO_DMAOR:
		x->dmaor = (uint16_t)((data & 0x0301) | (x->dmaor & data & 6));
		for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
			dma_check(cpu, n);
		return true;
	default: break;
	}
	if (adc_is_ms(cpu))
	{
		if (off >= IO_MS_ADDR && off < IO_MS_ADDR + 16 && !(off & 1))
			return true;
	}
	else if (off >= IO_HS_ADDR && off < IO_HS_ADDR + 16 && !(off & 1))
		return true;
	return false;
}

static bool reg_wr32(sh2_t *cpu, uint32_t off, uint32_t data)
{
	if (off >= IO_DMA && off < IO_DMA + 0x40 && !(off & 3))
	{
		const int n = (int)((off - IO_DMA) >> 4);
		sh7042_dma_t *d = &cpu->x.dma[n];
		switch ((off - IO_DMA) & 15)
		{
		case 0:
			d->sar = data;
			d->sar_start = data;
			return true;
		case 4: d->dar = data; return true;
		case 8: d->tcr = data & 0xffffff; return true;
		default: dma_chcr_write(cpu, n, data); return true;
		}
	}
	return false;
}

static void io_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	uint32_t cur;

	if (width == 4)
	{
		if (reg_wr32(cpu, off, data))
			return;
		io_write(cpu, off, 2, data >> 16);
		io_write(cpu, off + 2, 2, data & 0xffff);
		return;
	}
	if (width == 2)
	{
		if (reg_wr16(cpu, off, (uint16_t)data))
			return;
		if (off >= IO_DMA && off < IO_DMA + 0x40)
		{
			cur = io_read(cpu, off & ~3u, 4);
			cur = (off & 2) ? ((cur & 0xffff0000u) | (data & 0xffff)) : ((cur & 0xffffu) | (data << 16));
			reg_wr32(cpu, off & ~3u, cur);
			return;
		}
		io_write(cpu, off, 1, (data >> 8) & 0xff);
		io_write(cpu, off + 1, 1, data & 0xff);
		return;
	}
	if (reg_wr8(cpu, off, (uint8_t)data))
		return;
	{
		uint16_t w;
		if (reg_rd16(cpu, off & ~1u, &w))
		{
			w = (off & 1) ? (uint16_t)((w & 0xff00) | (data & 0xff)) : (uint16_t)((w & 0x00ff) | (data << 8));
			reg_wr16(cpu, off & ~1u, w);
			return;
		}
	}
	if (off >= IO_DMA && off < IO_DMA + 0x40)
	{
		const int s = 8 * (3 - (int)(off & 3));
		cur = io_read(cpu, off & ~3u, 4);
		cur = (cur & ~(0xffu << s)) | ((data & 0xff) << s);
		reg_wr32(cpu, off & ~3u, cur);
	}
}

void sh7042_io_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	cpu->xm.gen++;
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

void sh7042_reset(sh2_t *cpu)
{
	sh7042_t *x = &cpu->x;
	bool dreq[SH7042_DMA_CHANNELS];
	for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
		dreq[n] = x->dma[n].dreq;
	memset(x, 0, sizeof(*x));
	for (int n = 0; n < SH7042_DMA_CHANNELS; n++)
		x->dma[n].dreq = dreq[n];
	cpu->xm.gen++;
	for (int n = 0; n < SH7042_MTU_CHANNELS; n++)
		for (int i = 0; i < 4; i++)
			x->mtu[n].tgr[i] = 0xffff;
	for (int u = 0; u < 2; u++)
		x->adc[u].cr = adc_is_ms(cpu) ? 0x7f : 0;
	x->cmcor[0] = x->cmcor[1] = 0xffff;
	x->io[0x20a] = 0xc0;
	x->io[0x20d] = 0x80;
	x->io[0x214] = x->io[0x215] = 0xff;
	x->io[0x216] = x->io[0x217] = 0xff;
	x->io[0x222] = x->io[0x223] = 0xff;
	cpu->bcr1 = 0x200f;
	cpu->bcr2 = 0xffff;
	cpu->wcr1 = 0xffff;
	cpu->wcr2 = 0x000f;
	x->port_out32[0] = x->port_out32[1] = 0xffffffffu;
	x->port_ior32[0] = x->port_ior32[1] = 0xffffffffu;
	for (int i = 0; i < 3; i++)
	{
		x->port_out16[i] = 0xffff;
		x->port_ior16[i] = 0xffff;
	}
	porta_update(cpu);
	portd_update(cpu);
	portb_update(cpu);
	portc_update(cpu);
	porte_update(cpu);
}

void sh7042_state(sh2_t *cpu, state_registry_t *reg)
{
	sh7042_t *x = &cpu->x;

	state_var(reg, 200, x->phi);
	state_field(reg, 201, x->mtu, SH7042_MTU_CHANNELS, tcr);
	state_field(reg, 202, x->mtu, SH7042_MTU_CHANNELS, tmdr);
	state_field(reg, 203, x->mtu, SH7042_MTU_CHANNELS, tiorh);
	state_field(reg, 204, x->mtu, SH7042_MTU_CHANNELS, tiorl);
	state_field(reg, 205, x->mtu, SH7042_MTU_CHANNELS, tier);
	state_field(reg, 206, x->mtu, SH7042_MTU_CHANNELS, tsr);
	state_field(reg, 207, x->mtu, SH7042_MTU_CHANNELS, tcnt);
	for (int i = 0; i < 4; i++)
		state_field(reg, 1200 + i, x->mtu, SH7042_MTU_CHANNELS, tgr[i]);
	state_field(reg, 209, x->mtu, SH7042_MTU_CHANNELS, req);
	state_bool_field(reg, 210, x->mtu, SH7042_MTU_CHANNELS, active);
	state_var(reg, 211, x->tsyr);
	state_var(reg, 212, x->sync_cleared);

	state_field(reg, 213, x->dma, SH7042_DMA_CHANNELS, sar);
	state_field(reg, 214, x->dma, SH7042_DMA_CHANNELS, dar);
	state_field(reg, 215, x->dma, SH7042_DMA_CHANNELS, tcr);
	state_field(reg, 216, x->dma, SH7042_DMA_CHANNELS, chcr);
	state_field(reg, 217, x->dma, SH7042_DMA_CHANNELS, sar_start);
	state_field(reg, 218, x->dma, SH7042_DMA_CHANNELS, timer);
	state_field(reg, 219, x->dma, SH7042_DMA_CHANNELS, units);
	state_bool_field(reg, 220, x->dma, SH7042_DMA_CHANNELS, active);
	state_bool_field(reg, 221, x->dma, SH7042_DMA_CHANNELS, dreq);
	state_bool_field(reg, 222, x->dma, SH7042_DMA_CHANNELS, edge);
	state_bool_field(reg, 223, x->dma, SH7042_DMA_CHANNELS, req);
	state_bool_field(reg, 224, x->dma, SH7042_DMA_CHANNELS, int_req);
	state_var(reg, 225, x->dmaor);
	state_var(reg, 226, x->dma_last);

	state_var(reg, 227, x->cmstr);
	state_array(reg, 228, x->cmcsr);
	state_array(reg, 229, x->cmcnt);
	state_array(reg, 230, x->cmcor);
	state_var(reg, 231, x->cmt_req);

	state_var(reg, 232, x->pa_dr);
	state_var(reg, 233, x->pa_ior);
	state_var(reg, 234, x->pd_dr);
	state_var(reg, 235, x->pd_ior);
	state_var(reg, 236, x->pb_dr);
	state_var(reg, 237, x->pb_ior);
	state_var(reg, 238, x->pc_dr);
	state_var(reg, 239, x->pc_ior);
	state_var(reg, 240, x->pe_dr);
	state_var(reg, 241, x->pe_ior);
	state_array(reg, 242, x->port_out32);
	state_array(reg, 243, x->port_ior32);
	state_array(reg, 244, x->port_out16);
	state_array(reg, 245, x->port_ior16);

	for (int i = 0; i < 8; i++)
		state_field(reg, 1210 + i, x->adc, 2, addr[i]);
	state_field(reg, 247, x->adc, 2, csr);
	state_field(reg, 248, x->adc, 2, cr);
	state_field(reg, 249, x->adc, 2, channel);
	state_field(reg, 250, x->adc, 2, count);
	state_bool_field(reg, 251, x->adc, 2, first);
	state_bool_field(reg, 252, x->adc, 2, req);
	state_field(reg, 253, x->adc, 2, timer);

	state_array(reg, 254, x->io);

	state_var(reg, 255, cpu->bcr1);
	state_var(reg, 256, cpu->bcr2);
	state_var(reg, 257, cpu->wcr1);
	state_var(reg, 258, cpu->wcr2);
	state_var(reg, 259, cpu->dcr);
	state_var(reg, 260, cpu->rtcsr);
	state_var(reg, 261, cpu->rtcnt);
	state_var(reg, 262, cpu->rtcor);
}
