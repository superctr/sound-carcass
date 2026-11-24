#include <string.h>
#include "cpu/sh2.h"
#include "cpu/sh2_priv.h"
#include "cpu/sh2_jit.h"
#include "core/state.h"

#define SR_MD 0x40000000u
#define SR_RB 0x20000000u
#define SR_BL 0x10000000u
#define SR_I 0x000000f0u

/* the interrupt sources, in the default order: a bit each in sh7709_t.req */
enum
{
	SRC_NMI = 0,
	SRC_IRL,
	SRC_IRQ0, SRC_IRQ1, SRC_IRQ2, SRC_IRQ3, SRC_IRQ4, SRC_IRQ5,
	SRC_PINT0, SRC_PINT8,
	SRC_DEI0, SRC_DEI1, SRC_DEI2, SRC_DEI3,
	SRC_ERI1, SRC_RXI1, SRC_BRI1, SRC_TXI1,
	SRC_ERI2, SRC_RXI2, SRC_BRI2, SRC_TXI2,
	SRC_ADI,
	SRC_TUNI0, SRC_TUNI1, SRC_TUNI2, SRC_TICPI2,
	SRC_ATI, SRC_PRI, SRC_CUI,
	SRC_ERI, SRC_RXI, SRC_TXI, SRC_TEI,
	SRC_ITI,
	SRC_RCMI, SRC_ROVI,
	SRC_COUNT
};

/* each source's INTEVT2 code and its priority field: IPRA-IPRE as 0-4, the
 * field's shift; -1 for the fixed levels */
static const struct
{
	uint16_t code;
	int8_t ipr, shift;
} sources[SRC_COUNT] =
{
	{ 0x1c0, -1, 0 }, { 0x200, -1, 0 },
	{ 0x600, 2, 0 }, { 0x620, 2, 4 }, { 0x640, 2, 8 }, { 0x660, 2, 12 }, { 0x680, 3, 0 }, { 0x6a0, 3, 4 },
	{ 0x700, 3, 12 }, { 0x720, 3, 8 },
	{ 0x800, 4, 12 }, { 0x820, 4, 12 }, { 0x840, 4, 12 }, { 0x860, 4, 12 },
	{ 0x880, 4, 8 }, { 0x8a0, 4, 8 }, { 0x8c0, 4, 8 }, { 0x8e0, 4, 8 },
	{ 0x900, 4, 4 }, { 0x920, 4, 4 }, { 0x940, 4, 4 }, { 0x960, 4, 4 },
	{ 0x980, 4, 0 },
	{ 0x400, 0, 12 }, { 0x420, 0, 8 }, { 0x440, 0, 4 }, { 0x460, 0, 4 },
	{ 0x480, 0, 0 }, { 0x4a0, 0, 0 }, { 0x4c0, 0, 0 },
	{ 0x4e0, 1, 4 }, { 0x500, 1, 4 }, { 0x520, 1, 4 }, { 0x540, 1, 4 },
	{ 0x560, 1, 12 },
	{ 0x580, 1, 8 }, { 0x5a0, 1, 8 }
};

static const uint8_t ratio_div[8] = { 1, 2, 4, 1, 3, 6, 1, 1 };
static const uint16_t tmu_div[4] = { 4, 16, 64, 256 };
static const uint16_t wdt_div[8] = { 1, 4, 16, 32, 64, 256, 1024, 4096 };

/* the serial channels' register blocks and interrupt sources */
static const int ser_src[3][4] =
{
	{ SRC_ERI, SRC_RXI, SRC_TXI, SRC_TEI },
	{ SRC_ERI1, SRC_RXI1, SRC_TXI1, SRC_BRI1 },
	{ SRC_ERI2, SRC_RXI2, SRC_TXI2, SRC_BRI2 }
};

enum
{
	SSR_TDRE = 0x80, SSR_RDRF = 0x40, SSR_ORER = 0x20, SSR_FER = 0x10, SSR_PER = 0x08, SSR_TEND = 0x04,
	SSR_MPB = 0x02, SSR_MPBT = 0x01
};

enum
{
	FSR_ER = 0x80, FSR_TEND = 0x40, FSR_TDFE = 0x20, FSR_BRK = 0x10, FSR_FER = 0x08, FSR_PER = 0x04,
	FSR_RDF = 0x02, FSR_DR = 0x01
};

enum
{
	SCR_TIE = 0x80, SCR_RIE = 0x40, SCR_TE = 0x20, SCR_RE = 0x10, SCR_TEIE = 0x04
};

enum
{
	FCR_TFRST = 0x04, FCR_RFRST = 0x02
};

static inline void set_req(sh2_t *cpu, int src, bool on)
{
	if (on)
		cpu->z.req |= 1ull << src;
	else
		cpu->z.req &= ~(1ull << src);
	cpu->pending[0] = cpu->z.req ? 1u : 0u;
}

/* ------------------------------------------------------------------ */
/* the interrupt controller                                           */
/* ------------------------------------------------------------------ */

static int src_level(const sh2_t *cpu, int src)
{
	if (src == SRC_NMI)
		return 16;
	if (src == SRC_IRL)
	{
		const unsigned irl = (unsigned)(~cpu->z.irq_pins & 15u);
		return 15 - (int)irl;
	}
	return (cpu->z.ipr[sources[src].ipr] >> sources[src].shift) & 15;
}

static bool irl_mode(const sh2_t *cpu)
{
	return (cpu->z.icr1 & 0x4000) != 0;
}

/* IRQ0-5 and the IRL lines as requests, from the pins, ICR1 and IRR0 */
static void irq_update(sh2_t *cpu)
{
	sh7709_t *z = &cpu->z;
	int n;
	for (n = 0; n < 6; n++)
	{
		const unsigned sense = (z->icr1 >> (2 * n)) & 3;
		const bool on = irl_mode(cpu) && n < 4 ? false : sense == 2 ? (z->irq_pins >> n) & 1 : (z->irr0 >> n) & 1;
		set_req(cpu, SRC_IRQ0 + n, on);
	}
	set_req(cpu, SRC_IRL, irl_mode(cpu) && (z->irq_pins & 15) != 0);
}

static void pint_update(sh2_t *cpu)
{
	const uint16_t active = (uint16_t)(~(cpu->z.pint_pins ^ cpu->z.icr2) & cpu->z.pinter);
	set_req(cpu, SRC_PINT0, (active & 0x00ff) != 0);
	set_req(cpu, SRC_PINT8, (active & 0xff00) != 0);
}

void sh7709_nmi_changed(sh2_t *cpu, bool state)
{
	sh7709_t *z = &cpu->z;
	const bool was = !(z->icr0 & 0x8000);
	if (state)
		z->icr0 &= 0x7fff;
	else
		z->icr0 |= 0x8000;
	if (was != state && state == !(z->icr0 & 0x0100))
	{
		cpu->nmi_pending = true;
		set_req(cpu, SRC_NMI, true);
		z->dmaor |= 2;
	}
}

void sh7709_irq_changed(sh2_t *cpu, int line, bool state)
{
	sh7709_t *z = &cpu->z;
	const uint8_t bit = (uint8_t)(1u << line);
	const bool was = (z->irq_pins & bit) != 0;
	const unsigned sense = (z->icr1 >> (2 * line)) & 3;
	if (state)
		z->irq_pins |= bit;
	else
		z->irq_pins &= (uint8_t)~bit;
	if (sense == 2)
		z->irr0 = (uint8_t)((z->irr0 & ~bit) | (state ? bit : 0));
	else if ((sense == 0 && state && !was) || (sense == 1 && !state && was))
		z->irr0 |= bit;
	irq_update(cpu);
}

void sh7709_set_pint(sh2_t *cpu, int n, bool level)
{
	if (n < 0 || n > 15)
		return;
	sh2_pin_sync(cpu);
	if (level)
		cpu->z.pint_pins |= (uint16_t)(1u << n);
	else
		cpu->z.pint_pins &= (uint16_t)~(1u << n);
	pint_update(cpu);
}

int sh7709_irq_select(sh2_t *cpu, int *out_level)
{
	const sh7709_t *z = &cpu->z;
	uint64_t req = z->req;
	int best = -1, best_level = -1;
	int mask;

	*out_level = -1;
	if (!req)
		return -1;
	if (cpu->sr & SR_BL)
	{
		if (!(req & 1) || !(z->icr1 & 0x2000))
			return -1;
	}
	mask = (int)((cpu->sr & SR_I) >> 4);
	while (req)
	{
		const int src = __builtin_ctzll(req);
		const int level = src_level(cpu, src);
		req &= req - 1;
		if (level > mask && level > best_level)
		{
			best = src;
			best_level = level;
		}
	}
	if (best < 0)
		return -1;
	*out_level = best_level;
	if (best == SRC_IRL)
		return 0x200 + 0x20 * (int)(~z->irq_pins & 15u);
	return sources[best].code;
}

static void enter_exception(sh2_t *cpu, uint32_t vector_offset)
{
	sh7709_t *z = &cpu->z;
	z->spc = cpu->pc;
	z->ssr = cpu->sr;
	if (!(cpu->sr & SR_RB))
	{
		uint32_t t[8];
		memcpy(t, cpu->r, sizeof(t));
		memcpy(cpu->r, z->bank, sizeof(t));
		memcpy(z->bank, t, sizeof(t));
	}
	cpu->sr |= SR_MD | SR_RB | SR_BL;
	cpu->pc = cpu->vbr + vector_offset;
	cpu->sleeping = false;
	cpu->delay = false;
}

void sh7709_take_interrupt(sh2_t *cpu, int code, int level)
{
	sh7709_t *z = &cpu->z;
	if (code == 0x1c0)
	{
		set_req(cpu, SRC_NMI, false);
		cpu->nmi_pending = false;
	}
	z->intevt2 = (uint32_t)code;
	z->intevt = code >= 0x600 ? (uint32_t)(0x3e0 - level * 0x20) : (uint32_t)code;
	enter_exception(cpu, 0x600);
}

/* a general exception: TRAPA and illegal instructions */
void sh7709_exception(sh2_t *cpu, uint32_t code, uint32_t ret_pc)
{
	cpu->z.expevt = code;
	cpu->pc = ret_pc;
	enter_exception(cpu, 0x100);
}

void sh7709_set_sr(sh2_t *cpu, uint32_t sr)
{
	sr &= 0x700003f3u;
	if ((sr ^ cpu->sr) & SR_RB)
	{
		uint32_t t[8];
		memcpy(t, cpu->r, sizeof(t));
		memcpy(cpu->r, cpu->z.bank, sizeof(t));
		memcpy(cpu->z.bank, t, sizeof(t));
	}
	cpu->sr = sr;
}

/* ------------------------------------------------------------------ */
/* the clock                                                          */
/* ------------------------------------------------------------------ */

static void clock_update(sh2_t *cpu)
{
	const uint16_t f = cpu->z.p4[0x180] << 8 | cpu->z.p4[0x181];
	cpu->z.ifc = ratio_div[((f >> 12) & 4) | ((f >> 2) & 3)];
	cpu->z.pfc = ratio_div[((f >> 11) & 4) | (f & 3)];
	cpu->z.bfc = ratio_div[((f >> 13) & 4) | ((f >> 4) & 3)];
}

static inline uint64_t to_cycles(const sh2_t *cpu, uint64_t units)
{
	return (units + cpu->z.ifc - 1) / cpu->z.ifc;
}

/* ------------------------------------------------------------------ */
/* the timers                                                         */
/* ------------------------------------------------------------------ */

static bool tmu_counts(const sh2_t *cpu, int n)
{
	return ((cpu->z.tstr >> n) & 1) && (cpu->z.tmu[n].tcr & 7) < 4;
}

static uint64_t tmu_period(const sh2_t *cpu, int n)
{
	return (uint64_t)tmu_div[cpu->z.tmu[n].tcr & 3] * cpu->z.pfc;
}

static void tmu_irq(sh2_t *cpu, int n)
{
	const uint16_t tcr = cpu->z.tmu[n].tcr;
	set_req(cpu, SRC_TUNI0 + n, (tcr & 0x120) == 0x120);
}

static void tmu_update(sh2_t *cpu, int n, uint64_t units)
{
	sh7709_tmu_t *t = &cpu->z.tmu[n];
	const uint64_t p = tmu_period(cpu, n);
	uint64_t counts;
	t->phase += units;
	if (t->phase < p)
		return;
	counts = t->phase / p;
	t->phase %= p;
	if (counts <= t->tcnt)
	{
		t->tcnt -= (uint32_t)counts;
		return;
	}
	counts -= (uint64_t)t->tcnt + 1;
	t->tcnt = t->tcor - (uint32_t)(counts % ((uint64_t)t->tcor + 1));
	t->tcr |= 0x100;
	tmu_irq(cpu, n);
}

static uint64_t tmu_horizon(const sh2_t *cpu, int n)
{
	const sh7709_tmu_t *t = &cpu->z.tmu[n];
	if (!tmu_counts(cpu, n) || (t->tcr & 0x120) != 0x020)
		return UINT64_MAX;
	return ((uint64_t)t->tcnt + 1) * tmu_period(cpu, n) - t->phase;
}

/* ------------------------------------------------------------------ */
/* the watchdog's interval timer                                      */
/* ------------------------------------------------------------------ */

static uint64_t wdt_period(const sh2_t *cpu)
{
	return (uint64_t)wdt_div[cpu->z.wtcsr & 7] * cpu->z.pfc;
}

static void wdt_update(sh2_t *cpu, uint64_t units)
{
	sh7709_t *z = &cpu->z;
	const uint64_t p = wdt_period(cpu);
	uint64_t counts;
	z->wdt_phase += units;
	if (z->wdt_phase < p)
		return;
	counts = z->wdt_phase / p;
	z->wdt_phase %= p;
	if (counts < 256u - z->wtcnt)
	{
		z->wtcnt = (uint8_t)(z->wtcnt + counts);
		return;
	}
	z->wtcnt = (uint8_t)(z->wtcnt + counts);
	if (z->wtcsr & 0x40)
		z->wtcsr |= 0x10;
	else
	{
		z->wtcsr |= 0x08;
		set_req(cpu, SRC_ITI, true);
	}
}

static uint64_t wdt_horizon(const sh2_t *cpu)
{
	const sh7709_t *z = &cpu->z;
	if (!(z->wtcsr & 0x80) || (z->wtcsr & 0x48))
		return UINT64_MAX;
	return (256u - z->wtcnt) * wdt_period(cpu) - z->wdt_phase;
}

/* ------------------------------------------------------------------ */
/* the serial channels                                                */
/* ------------------------------------------------------------------ */

static uint64_t ser_bit(const sh2_t *cpu, int ch)
{
	const sh7709_serial_t *s = &cpu->z.ser[ch];
	return ((uint64_t)32 << (2 * (s->smr & 3))) * ((uint64_t)s->brr + 1) * cpu->z.pfc;
}

static uint64_t ser_frame(const sh2_t *cpu, int ch)
{
	const sh7709_serial_t *s = &cpu->z.ser[ch];
	unsigned bits = 1 + ((s->smr & 0x40) ? 7u : 8u) + ((s->smr & 0x20) ? 1u : 0u) + ((s->smr & 0x08) ? 2u : 1u);
	return bits * ser_bit(cpu, ch);
}

static unsigned rx_trigger(const sh7709_serial_t *s)
{
	static const uint8_t levels[4] = { 1, 4, 8, 14 };
	return levels[(s->fcr >> 6) & 3];
}

static unsigned tx_trigger(const sh7709_serial_t *s)
{
	static const uint8_t levels[4] = { 8, 4, 2, 1 };
	return levels[(s->fcr >> 4) & 3];
}

static void ser_irq(sh2_t *cpu, int ch)
{
	const sh7709_serial_t *s = &cpu->z.ser[ch];
	if (ch == SH7709_SCI)
	{
		set_req(cpu, SRC_ERI, (s->scr & SCR_RIE) && (s->ssr & (SSR_ORER | SSR_FER | SSR_PER)));
		set_req(cpu, SRC_RXI, (s->scr & SCR_RIE) && (s->ssr & SSR_RDRF));
		set_req(cpu, SRC_TXI, (s->scr & SCR_TIE) && (s->ssr & SSR_TDRE));
		set_req(cpu, SRC_TEI, (s->scr & SCR_TEIE) && (s->ssr & SSR_TEND));
		return;
	}
	set_req(cpu, ser_src[ch][0], (s->scr & SCR_RIE) && (s->ssr & FSR_ER));
	set_req(cpu, ser_src[ch][1], (s->scr & SCR_RIE) && (s->ssr & (FSR_RDF | FSR_DR)));
	set_req(cpu, ser_src[ch][2], (s->scr & SCR_TIE) && (s->ssr & FSR_TDFE));
	set_req(cpu, ser_src[ch][3], (s->scr & SCR_RIE) && (s->ssr & FSR_BRK));
}

/* the FIFO driven flags of an SCIF, which hold while their condition holds */
static void fifo_status(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	unsigned fer = 0, per = 0, i;
	for (i = 0; i < s->rx_count; i++)
	{
		const uint8_t e = s->rx_err[(s->rx_head + i) % SH7709_FIFO];
		fer += (e & FSR_FER) != 0;
		per += (e & FSR_PER) != 0;
	}
	s->ssr &= (uint16_t)~(0xff00u | FSR_FER | FSR_PER);
	s->ssr |= (uint16_t)((per > 15 ? 15 : per) << 12 | (fer > 15 ? 15 : fer) << 8);
	if (s->rx_count)
		s->ssr |= s->rx_err[s->rx_head];
	if (s->rx_count >= rx_trigger(s))
		s->ssr |= FSR_RDF;
	if (s->tx_count <= tx_trigger(s))
		s->ssr |= FSR_TDFE;
	if (!s->tx_count && !s->tx_busy)
		s->ssr |= FSR_TEND;
	ser_irq(cpu, ch);
}

/* TxD */
static void line_set(sh2_t *cpu, int ch, bool level)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	if (s->line == level)
		return;
	s->line = level;
	if (cpu->ext.sci_txd)
		cpu->ext.sci_txd(cpu->bus.user, ch, level);
}

/* a bit boundary: the next run of equal bits goes out */
static void line_next(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	const unsigned level = s->line_bits & 1;
	unsigned run = 0;
	while (s->line_left && (s->line_bits & 1) == level)
	{
		s->line_bits >>= 1;
		s->line_left--;
		run++;
	}
	s->line_timer = s->line_left ? run * ser_bit(cpu, ch) : 0;
	line_set(cpu, ch, level != 0);
}

static void line_frame(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	const unsigned data = (s->smr & 0x40) ? 7u : 8u;
	const unsigned byte = s->tx_shift & ((1u << data) - 1);
	unsigned bits = byte << 1, n = 1 + data;
	if (s->smr & 0x20)
	{
		const unsigned odd = (unsigned)__builtin_popcount(byte) & 1;
		bits |= (odd ^ ((s->smr & 0x10) ? 1u : 0u)) << n;
		n++;
	}
	bits |= ((s->smr & 0x08) ? 3u : 1u) << n;
	n += (s->smr & 0x08) ? 2 : 1;
	s->line_bits = (uint16_t)bits;
	s->line_left = (uint8_t)n;
	line_next(cpu, ch);
}

static void line_stop(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	s->line_left = 0;
	s->line_timer = 0;
	line_set(cpu, ch, true);
}

static void tx_start(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	if (!(s->scr & SCR_TE) || s->tx_busy)
		return;
	if (ch == SH7709_SCI)
	{
		if (s->ssr & SSR_TDRE)
			return;
		s->tx_shift = s->tdr;
		s->ssr |= SSR_TDRE;
	}
	else
	{
		if ((s->fcr & FCR_TFRST) || !s->tx_count)
			return;
		s->tx_shift = s->tx_fifo[s->tx_head];
		s->tx_head = (uint8_t)((s->tx_head + 1) % SH7709_FIFO);
		s->tx_count--;
		s->ssr &= (uint16_t)~FSR_TEND;
	}
	s->tx_busy = true;
	s->tx_timer = ser_frame(cpu, ch);
	if (cpu->ext.sci_txd)
		line_frame(cpu, ch);
	if (ch == SH7709_SCI)
		ser_irq(cpu, ch);
	else
		fifo_status(cpu, ch);
}

static void rx_byte(sh2_t *cpu, int ch, uint8_t byte)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	if (!(s->scr & SCR_RE))
		return;
	if (ch == SH7709_SCI)
	{
		if (s->ssr & (SSR_ORER | SSR_FER | SSR_PER))
			return;
		if (s->ssr & SSR_RDRF)
			s->ssr |= SSR_ORER;
		else
		{
			s->rdr = byte;
			s->ssr |= SSR_RDRF;
		}
		ser_irq(cpu, ch);
		return;
	}
	s->dr_armed = true;
	s->dr_timer = 15 * ser_bit(cpu, ch);
	if ((s->ssr & FSR_BRK) || (s->fcr & FCR_RFRST) || s->rx_count >= SH7709_FIFO)
		return;
	{
		const unsigned slot = (s->rx_head + s->rx_count) % SH7709_FIFO;
		s->rx_fifo[slot] = byte;
		s->rx_err[slot] = 0;
		s->rx_count++;
	}
	fifo_status(cpu, ch);
}

static void tx_done(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	s->tx_busy = false;
	if (cpu->bus.sci_tx)
		cpu->bus.sci_tx(cpu->bus.user, ch, s->tx_shift);
	if (ch == SH7709_SCI)
	{
		if (s->ssr & SSR_TDRE)
		{
			s->ssr |= SSR_TEND;
			ser_irq(cpu, ch);
		}
		else
			tx_start(cpu, ch);
		return;
	}
	tx_start(cpu, ch);
	fifo_status(cpu, ch);
}

static void dr_timeout(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	s->dr_armed = false;
	if (s->rx_count && s->rx_count < rx_trigger(s))
	{
		s->ssr |= FSR_DR;
		ser_irq(cpu, ch);
	}
}

static void rx_arrive(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	const uint8_t b = s->rx_in[s->rx_in_head];
	s->rx_in_head = (uint8_t)((s->rx_in_head + 1) % SH7709_FIFO);
	s->rx_in_count--;
	s->rx_wait = ser_frame(cpu, ch);
	rx_byte(cpu, ch, b);
}

/* the channel's events in their order: TxD changing, a frame sent, a byte
 * arriving, the receive timeout */
static void ser_update(sh2_t *cpu, int ch, uint64_t units)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	const uint64_t total = units;
	if (s->rx_in_count && !s->rx_wait)
		rx_arrive(cpu, ch);
	for (;;)
	{
		const bool line = s->line_timer != 0;
		uint64_t step = units;
		if (line && s->line_timer < step) step = s->line_timer;
		if (s->tx_busy && s->tx_timer < step) step = s->tx_timer;
		if (s->rx_wait && s->rx_wait < step) step = s->rx_wait;
		if (s->dr_armed && s->dr_timer < step) step = s->dr_timer;
		if (line) s->line_timer -= step;
		if (s->tx_busy) s->tx_timer -= step;
		if (s->rx_wait) s->rx_wait -= step;
		if (s->dr_armed) s->dr_timer -= step;
		units -= step;
		cpu->z.tick_at = total - units;
		if (line && !s->line_timer)
			line_next(cpu, ch);
		if (s->tx_busy && !s->tx_timer)
			tx_done(cpu, ch);
		if (!s->rx_wait && s->rx_in_count)
			rx_arrive(cpu, ch);
		if (s->dr_armed && !s->dr_timer)
			dr_timeout(cpu, ch);
		if (!units)
			break;
		if (!s->tx_busy && !s->rx_wait && !s->dr_armed && !s->line_timer)
			break;
	}
	cpu->z.tick_at = 0;
}

static uint64_t ser_horizon(const sh2_t *cpu, int ch)
{
	const sh7709_serial_t *s = &cpu->z.ser[ch];
	uint64_t h = UINT64_MAX;
	if (s->rx_in_count)
		return s->rx_wait ? s->rx_wait : 1;
	if (s->tx_busy)
		h = s->tx_timer ? s->tx_timer : 1;
	if (s->dr_armed && s->dr_timer < h)
		h = s->dr_timer ? s->dr_timer : 1;
	if (s->line_timer && s->line_timer < h)
		h = s->line_timer;
	return h;
}

void sh7709_sci_rx(sh2_t *cpu, int channel, uint8_t byte)
{
	sh7709_serial_t *s;
	if (channel < 0 || channel > 2)
		return;
	s = &cpu->z.ser[channel];
	if (s->rx_in_count >= SH7709_FIFO)
		return;
	s->rx_in[(s->rx_in_head + s->rx_in_count) % SH7709_FIFO] = byte;
	s->rx_in_count++;
}

int sh7709_sci_rx_room(const sh2_t *cpu, int channel)
{
	if (channel < 0 || channel > 2)
		return 0;
	return SH7709_FIFO - cpu->z.ser[channel].rx_in_count;
}

static uint8_t ser_read(sh2_t *cpu, int ch, unsigned reg)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	switch (reg)
	{
	case 0x0: return s->smr;
	case 0x2: return s->brr;
	case 0x4: return s->scr;
	case 0x6: return ch == SH7709_SCI ? s->tdr : 0;
	case 0x8:
		if (ch == SH7709_SCI)
		{
			s->ssr_read |= s->ssr & 0xfc;
			return (uint8_t)s->ssr;
		}
		s->ssr_read |= s->ssr;
		return (uint8_t)(s->ssr >> 8);
	case 0x9:
		if (ch == SH7709_SCI)
			return 0;
		s->ssr_read |= s->ssr;
		return (uint8_t)s->ssr;
	case 0xa:
		if (ch == SH7709_SCI)
			return s->rdr;
		if (!s->rx_count)
			return 0;
		{
			const uint8_t v = s->rx_fifo[s->rx_head];
			s->rx_err[s->rx_head] = 0;
			s->rx_head = (uint8_t)((s->rx_head + 1) % SH7709_FIFO);
			s->rx_count--;
			if (!(s->rx_count >= rx_trigger(s)))
				s->ssr &= (uint16_t)~FSR_RDF;
			fifo_status(cpu, ch);
			return v;
		}
	case 0xc: return ch == SH7709_SCI ? 0 : s->fcr;
	case 0xe: return ch == SH7709_SCI ? 0 : s->tx_count;
	case 0xf: return ch == SH7709_SCI ? 0 : s->rx_count;
	default: return 0;
	}
}

static void ser_write(sh2_t *cpu, int ch, unsigned reg, uint8_t data)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	switch (reg)
	{
	case 0x0: s->smr = data; return;
	case 0x2: s->brr = data; return;
	case 0x4:
	{
		const uint8_t old = s->scr;
		s->scr = data;
		if (ch == SH7709_SCI)
		{
			if ((old & SCR_TE) && !(data & SCR_TE))
			{
				s->tx_busy = false;
				s->ssr |= SSR_TDRE | SSR_TEND;
				line_stop(cpu, ch);
			}
			ser_irq(cpu, ch);
			tx_start(cpu, ch);
			return;
		}
		if (!(data & SCR_TE))
		{
			if (old & SCR_TE)
				s->ssr |= FSR_TEND;
			s->tx_busy = false;
			line_stop(cpu, ch);
		}
		fifo_status(cpu, ch);
		tx_start(cpu, ch);
		return;
	}
	case 0x6:
		if (ch == SH7709_SCI)
		{
			s->tdr = data;
			return;
		}
		if ((s->fcr & FCR_TFRST) || s->tx_count >= SH7709_FIFO)
			return;
		s->tx_fifo[(s->tx_head + s->tx_count) % SH7709_FIFO] = data;
		s->tx_count++;
		s->ssr &= (uint16_t)~FSR_TEND;
		if (s->tx_count > tx_trigger(s))
			s->ssr &= (uint16_t)~FSR_TDFE;
		fifo_status(cpu, ch);
		tx_start(cpu, ch);
		return;
	case 0x8:
		if (ch == SH7709_SCI)
		{
			const uint8_t cleared = (uint8_t)(s->ssr_read & ~data & 0xf8);
			s->ssr_read &= (uint16_t)~cleared;
			s->ssr = (uint16_t)((s->ssr & ~(cleared | SSR_MPBT)) | (data & SSR_MPBT));
			if (cleared & SSR_TDRE)
			{
				if (s->scr & SCR_TE)
				{
					s->ssr &= (uint16_t)~SSR_TEND;
					tx_start(cpu, ch);
				}
				else
					s->ssr |= SSR_TDRE;
			}
			ser_irq(cpu, ch);
		}
		return;
	case 0x9:
		if (ch != SH7709_SCI)
		{
			s->ssr &= (uint16_t)(data | 0xff0cu);
			fifo_status(cpu, ch);
			tx_start(cpu, ch);
		}
		return;
	case 0xc:
		if (ch == SH7709_SCI)
			return;
		s->fcr = data;
		if (data & FCR_RFRST)
		{
			s->rx_head = s->rx_count = 0;
			memset(s->rx_err, 0, sizeof(s->rx_err));
		}
		if (data & FCR_TFRST)
		{
			s->tx_head = s->tx_count = 0;
			s->tx_busy = false;
			line_stop(cpu, ch);
		}
		if (s->rx_count < rx_trigger(s))
			s->ssr &= (uint16_t)~FSR_RDF;
		if (s->tx_count > tx_trigger(s))
			s->ssr &= (uint16_t)~FSR_TDFE;
		fifo_status(cpu, ch);
		tx_start(cpu, ch);
		return;
	default:
		return;
	}
}

static void ser_reset(sh2_t *cpu, int ch)
{
	sh7709_serial_t *s = &cpu->z.ser[ch];
	memset(s, 0, sizeof(*s));
	s->brr = 0xff;
	s->line = true;
	if (ch == SH7709_SCI)
	{
		s->tdr = 0xff;
		s->ssr = SSR_TDRE | SSR_TEND;
	}
	else
		s->ssr = FSR_TDFE | FSR_TEND;
}

/* ------------------------------------------------------------------ */
/* the DMA controller                                                 */
/* ------------------------------------------------------------------ */

enum
{
	CHCR_DE = 0x01, CHCR_TE = 0x02, CHCR_IE = 0x04, CHCR_TM = 0x20, CHCR_DS = 0x40,
	CHCR_AM = 0x20000, CHCR_RO = 0x80000, CHCR_DI = 0x100000
};

enum
{
	DMAOR_DME = 0x01, DMAOR_NMIF = 0x02, DMAOR_AE = 0x04
};

static unsigned dma_rs(const sh7709_dma_t *d)
{
	return (d->chcr >> 8) & 15;
}

static bool dma_enabled(const sh2_t *cpu, int n)
{
	return (cpu->z.dmaor & 7) == DMAOR_DME && (cpu->z.dma[n].chcr & (CHCR_DE | CHCR_TE)) == CHCR_DE;
}

static bool dma_external(int n, unsigned rs)
{
	return n < 2 && (rs == 0 || rs == 2 || rs == 3);
}

static bool dma_wants(const sh2_t *cpu, int n)
{
	const sh7709_dma_t *d = &cpu->z.dma[n];
	const unsigned rs = dma_rs(d);
	if (!dma_enabled(cpu, n) || ((d->chcr >> 12) & 3) == 3 || ((d->chcr >> 14) & 3) == 3)
		return false;
	if (rs == 4)
		return true;
	if (dma_external(n, rs))
		return (d->chcr & CHCR_DS) ? d->edge : !((cpu->z.dreq_pins >> n) & 1);
	return false;
}

static void dma_irq(sh2_t *cpu, int n)
{
	set_req(cpu, SRC_DEI0 + n, (cpu->z.dma[n].chcr & (CHCR_TE | CHCR_IE)) == (CHCR_TE | CHCR_IE));
}

static int dma_order(const sh7709_t *z, int k)
{
	static const uint8_t order[3][4] = { { 0, 1, 2, 3 }, { 0, 2, 3, 1 }, { 2, 0, 1, 3 } };
	const unsigned mode = (z->dmaor >> 8) & 3;
	if (mode == 3)
		return (z->dma_first + k) & 3;
	return order[mode][k];
}

/* a unit's bus cycles: a read and a write, or the one access of single
 * address mode, four of each for 16 bytes, one more for channel 3's
 * indirect address; each two bus clocks */
static uint64_t dma_slot(const sh2_t *cpu, int n)
{
	const sh7709_dma_t *d = &cpu->z.dma[n];
	const unsigned rs = dma_rs(d);
	unsigned accesses = (rs == 2 || rs == 3) && n < 2 ? 1 : 2;
	if (((d->chcr >> 3) & 3) == 3)
		accesses *= 4;
	if (n == 3 && (d->chcr & CHCR_DI))
		accesses++;
	return (uint64_t)accesses * 2 * cpu->z.bfc;
}

static void dma_kick(sh2_t *cpu)
{
	sh7709_t *z = &cpu->z;
	int k;
	if (z->dma_bus != SH7709_DMA_IDLE)
		return;
	for (k = 0; k < 4; k++)
	{
		const int n = dma_order(z, k);
		sh7709_dma_t *d = &z->dma[n];
		if (!dma_wants(cpu, n))
			continue;
		if ((d->chcr & (CHCR_DS | CHCR_TM)) == CHCR_DS)
			d->edge = false;
		z->dma_bus = (int8_t)n;
		z->dma_timer = dma_slot(cpu, n);
		return;
	}
}

static uint32_t dma_read(sh2_t *cpu, uint32_t address, unsigned width)
{
	switch (width)
	{
	case 1: return sh2_mem_read8(cpu, address);
	case 2: return sh2_mem_read16(cpu, address);
	default: return sh2_mem_read32(cpu, address);
	}
}

static void dma_write(sh2_t *cpu, uint32_t address, unsigned width, uint32_t data)
{
	switch (width)
	{
	case 1: sh2_mem_write8(cpu, address, (uint8_t)data); break;
	case 2: sh2_mem_write16(cpu, address, (uint16_t)data); break;
	default: sh2_mem_write32(cpu, address, data); break;
	}
}

static uint32_t dma_step(uint32_t address, unsigned mode, unsigned size)
{
	return mode == 1 ? address + size : mode == 2 ? address - size : address;
}

/* one transfer unit */
static void dma_unit(sh2_t *cpu, int n)
{
	sh7709_t *z = &cpu->z;
	sh7709_dma_t *d = &z->dma[n];
	const unsigned rs = dma_rs(d);
	const unsigned ts = (d->chcr >> 3) & 3;
	const unsigned size = ts == 3 ? 16u : 1u << ts;
	const unsigned width = ts == 3 ? 4u : size;
	const unsigned count = ts == 3 ? 4u : 1u;
	const unsigned sm = (d->chcr >> 12) & 3, dm = (d->chcr >> 14) & 3;
	const bool indirect = n == 3 && (d->chcr & CHCR_DI);
	const bool from_device = n < 2 && rs == 3, to_device = n < 2 && rs == 2;
	const bool dack = n < 2 && rs == 0;
	uint32_t src = d->sar, data[4];
	unsigned i;

	if (indirect)
		src = sh2_mem_read32(cpu, d->sar);
	if ((!from_device && (src & (size - 1))) || (!to_device && (d->dar & (size - 1))))
	{
		z->dmaor |= DMAOR_AE;
		return;
	}
	if (dack && !(d->chcr & CHCR_AM) && cpu->ext.dma_dack)
		cpu->ext.dma_dack(cpu->bus.user, n);
	for (i = 0; i < count; i++)
		data[i] = from_device ? (cpu->ext.dma_device_read ? cpu->ext.dma_device_read(cpu->bus.user, n, (int)width) : 0)
			: dma_read(cpu, src + i * width, width);
	if (dack && (d->chcr & CHCR_AM) && cpu->ext.dma_dack)
		cpu->ext.dma_dack(cpu->bus.user, n);
	for (i = 0; i < count; i++)
	{
		if (to_device)
		{
			if (cpu->ext.dma_device_write)
				cpu->ext.dma_device_write(cpu->bus.user, n, (int)width, data[i]);
		}
		else
			dma_write(cpu, d->dar + i * width, width, data[i]);
	}
	if (!from_device)
		d->sar = dma_step(d->sar, sm, indirect ? 4 : size);
	if (!to_device)
		d->dar = dma_step(d->dar, dm, size);
	d->tcr = (d->tcr - 1) & 0xffffff;
	if (n == 2 && (d->chcr & CHCR_RO) && ++d->units == 4)
	{
		d->units = 0;
		d->sar = d->sar_start;
	}
	if (!d->tcr)
	{
		d->chcr |= CHCR_TE;
		d->edge = false;
		dma_irq(cpu, n);
	}
}

/* the unit on the bus ends; in cycle steal mode the CPU has the next bus
 * cycle, in burst mode the next unit follows */
static void dma_update(sh2_t *cpu, uint64_t units)
{
	sh7709_t *z = &cpu->z;
	while (z->dma_bus != SH7709_DMA_IDLE)
	{
		if (units < z->dma_timer)
		{
			z->dma_timer -= units;
			return;
		}
		units -= z->dma_timer;
		z->dma_timer = 0;
		if (z->dma_bus == SH7709_DMA_GAP)
			z->dma_bus = SH7709_DMA_IDLE;
		else
		{
			const int n = z->dma_bus;
			const bool steal = !(z->dma[n].chcr & CHCR_TM);
			if (dma_enabled(cpu, n))
				dma_unit(cpu, n);
			if (((z->dmaor >> 8) & 3) == 3)
				z->dma_first = (uint8_t)((n + 1) & 3);
			if (steal)
			{
				z->dma_bus = SH7709_DMA_GAP;
				z->dma_timer = 2u * z->bfc;
				continue;
			}
			z->dma_bus = SH7709_DMA_IDLE;
		}
		dma_kick(cpu);
	}
}

void sh7709_dreq(sh2_t *cpu, int channel, bool level)
{
	sh7709_t *z = &cpu->z;
	uint8_t bit;
	bool was;
	if (channel < 0 || channel > 1)
		return;
	sh2_pin_sync(cpu);
	bit = (uint8_t)(1u << channel);
	was = (z->dreq_pins & bit) != 0;
	if (level)
		z->dreq_pins |= bit;
	else
		z->dreq_pins &= (uint8_t)~bit;
	if (was && !level && dma_enabled(cpu, channel) && (z->dma[channel].chcr & CHCR_DS)
	    && dma_external(channel, dma_rs(&z->dma[channel])))
		z->dma[channel].edge = true;
	dma_kick(cpu);
}

static uint32_t dma_reg_read(sh2_t *cpu, uint32_t off, int width)
{
	sh7709_t *z = &cpu->z;
	if (off >= 0x60)
	{
		const uint32_t v = width == 1 ? (off & 1 ? z->dmaor & 0xff : z->dmaor >> 8) : z->dmaor;
		if (width != 1 || (off & 1))
			z->dmaor_read |= (uint8_t)(z->dmaor & 6);
		return width == 4 ? v << 16 : v;
	}
	{
		sh7709_dma_t *d = &z->dma[(off - 0x20) >> 4];
		const unsigned reg = (off >> 2) & 3;
		const uint32_t v = reg == 0 ? d->sar : reg == 1 ? d->dar : reg == 2 ? d->tcr : d->chcr;
		const unsigned shift = width == 4 ? 0 : 8 * (4 - width - (off & 3));
		if (reg == 3 && shift == 0 && (d->chcr & CHCR_TE))
			d->te_read = true;
		return width == 4 ? v : (v >> shift) & (width == 2 ? 0xffffu : 0xffu);
	}
}

static void dma_reg_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	sh7709_t *z = &cpu->z;
	if (off >= 0x60)
	{
		uint16_t v = z->dmaor, cleared;
		if (width == 4)
			return;
		if (width == 2)
			v = (uint16_t)data;
		else if (off & 1)
			v = (uint16_t)((v & 0xff00) | (data & 0xff));
		else
			v = (uint16_t)((v & 0x00ff) | (data & 0xff) << 8);
		cleared = (uint16_t)(z->dmaor_read & ~v & z->dmaor & 6);
		z->dmaor = (uint16_t)((v & 0x0301) | (z->dmaor & 6 & ~cleared));
		z->dmaor_read &= (uint8_t)~cleared;
		dma_kick(cpu);
		return;
	}
	{
		const int n = (int)(off - 0x20) >> 4;
		sh7709_dma_t *d = &z->dma[n];
		const unsigned reg = (off >> 2) & 3;
		uint32_t *r = reg == 0 ? &d->sar : reg == 1 ? &d->dar : reg == 2 ? &d->tcr : &d->chcr;
		uint32_t v = data;
		if (width != 4)
		{
			const unsigned shift = 8 * (4 - width - (off & 3));
			const uint32_t mask = (width == 2 ? 0xffffu : 0xffu) << shift;
			v = (*r & ~mask) | ((data << shift) & mask);
		}
		switch (reg)
		{
		case 0:
			d->sar = d->sar_start = v;
			d->units = 0;
			break;
		case 1:
			d->dar = v;
			break;
		case 2:
			d->tcr = v & 0xffffff;
			break;
		default:
		{
			static const uint32_t mask[4] = { 0x7ff7f, 0x7ff7f, 0x8ff3f, 0x10ff3f };
			uint32_t te = d->chcr & CHCR_TE;
			if (te && d->te_read && !(v & CHCR_TE))
			{
				te = 0;
				d->te_read = false;
			}
			d->chcr = (v & mask[n] & ~(uint32_t)CHCR_TE) | te;
			if (!dma_enabled(cpu, n) || !(d->chcr & CHCR_DS))
				d->edge = false;
			dma_irq(cpu, n);
			dma_kick(cpu);
			break;
		}
		}
	}
}

/* ------------------------------------------------------------------ */
/* the A/D converter                                                  */
/* ------------------------------------------------------------------ */

enum
{
	ADF = 0x80, ADIE = 0x40, ADST = 0x20, MULTI = 0x10, CKS = 0x08
};

/* in peripheral clock states: the first conversion's longest, then the
 * fixed time of the rest in multi and scan mode */
static uint64_t adc_time(const sh2_t *cpu, bool first)
{
	const unsigned states = (cpu->z.adcsr & CKS) ? (first ? 266 : 256) : (first ? 536 : 512);
	return (uint64_t)states * cpu->z.pfc;
}

static void adc_irq(sh2_t *cpu)
{
	set_req(cpu, SRC_ADI, (cpu->z.adcsr & (ADF | ADIE)) == (ADF | ADIE));
}

static void adc_start(sh2_t *cpu)
{
	sh7709_t *z = &cpu->z;
	z->adc_ch = (uint8_t)((z->adcsr & MULTI) ? (z->adcsr & 4) : (z->adcsr & 7));
	z->adc_timer = adc_time(cpu, true) + z->tick_at;
}

static void adc_convert(sh2_t *cpu)
{
	sh7709_t *z = &cpu->z;
	const unsigned ch = z->adc_ch;
	const uint16_t v = cpu->bus.read_adc ? cpu->bus.read_adc(cpu->bus.user, (int)ch) : 0;
	const bool multi = (z->adcsr & MULTI) != 0;
	z->addr[ch & 3] = (uint16_t)((v & 0x3ff) << 6);
	if (!multi || ch == (z->adcsr & 7u))
	{
		z->adcsr |= ADF;
		adc_irq(cpu);
		if (!multi || !(z->adcr & 0x20))
		{
			z->adcsr &= (uint8_t)~ADST;
			z->adc_timer = 0;
			return;
		}
		z->adc_ch = (uint8_t)(z->adcsr & 4);
	}
	else
		z->adc_ch++;
	z->adc_timer = adc_time(cpu, false);
}

static void adc_update(sh2_t *cpu, uint64_t units)
{
	sh7709_t *z = &cpu->z;
	while (z->adc_timer)
	{
		if (units < z->adc_timer)
		{
			z->adc_timer -= units;
			return;
		}
		units -= z->adc_timer;
		z->adc_timer = 0;
		adc_convert(cpu);
	}
}

void sh7709_adtrg(sh2_t *cpu, bool level)
{
	sh7709_t *z = &cpu->z;
	sh2_pin_sync(cpu);
	if (z->adtrg && !level && (z->adcr & 0xc0) == 0xc0 && !(z->adcsr & ADST))
	{
		z->adcsr |= ADST;
		adc_start(cpu);
	}
	z->adtrg = level;
}

/* the data registers' upper bytes at 80, 84, 88, 8C, the lower ones through
 * the latch at 82, 86, 8A, 8E; ADCSR at 90, ADCR at 92 */
static uint8_t adc_byte_read(sh2_t *cpu, uint32_t off)
{
	sh7709_t *z = &cpu->z;
	if (off & 1)
		return 0;
	if (off < 0x90)
	{
		if (off & 2)
			return z->adtemp;
		z->adtemp = (uint8_t)z->addr[(off - 0x80) >> 2];
		return (uint8_t)(z->addr[(off - 0x80) >> 2] >> 8);
	}
	if (off == 0x90)
	{
		if (z->adcsr & ADF)
			z->adf_read = true;
		return z->adcsr;
	}
	return (uint8_t)((z->adcr & 0xe0) | 0x07);
}

static uint32_t adc_read(sh2_t *cpu, uint32_t off, int width)
{
	if (width == 1)
		return adc_byte_read(cpu, off);
	if (width == 2)
		return (uint32_t)adc_byte_read(cpu, off) << 8;
	return (uint32_t)adc_byte_read(cpu, off) << 24 | (uint32_t)adc_byte_read(cpu, off + 2) << 8;
}

static void adc_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	sh7709_t *z = &cpu->z;
	if (width == 2)
		data >>= 8;
	if (width == 4 || (off & 1))
		return;
	if (off == 0x90)
	{
		const uint8_t old = z->adcsr;
		uint8_t adf = old & ADF;
		if (!(data & ADF) && z->adf_read)
			adf = 0;
		z->adf_read = false;
		z->adcsr = (uint8_t)(adf | (data & 0x7f));
		if (!(z->adcsr & ADST))
			z->adc_timer = 0;
		else if (!(old & ADST))
			adc_start(cpu);
		adc_irq(cpu);
	}
	else if (off == 0x92)
		z->adcr = (uint8_t)(data & 0xe0);
}

/* ------------------------------------------------------------------ */
/* the ports                                                          */
/* ------------------------------------------------------------------ */

static uint8_t port_outputs(uint16_t cr)
{
	uint8_t out = 0;
	int pin;
	for (pin = 0; pin < 8; pin++)
		if (((cr >> (2 * pin)) & 3) == 1)
			out |= (uint8_t)(1u << pin);
	return out;
}

static void port_written(sh2_t *cpu, int port)
{
	if (cpu->ext.write_port32)
		cpu->ext.write_port32(cpu->bus.user, port, cpu->z.pdr[port], cpu->z.pcr[port]);
}

static uint8_t port_read(sh2_t *cpu, int port)
{
	const uint8_t out = port_outputs(cpu->z.pcr[port]);
	const uint8_t pins = cpu->ext.read_port32 ? (uint8_t)cpu->ext.read_port32(cpu->bus.user, port) : 0xff;
	return (uint8_t)((pins & ~out) | (cpu->z.pdr[port] & out));
}

/* ------------------------------------------------------------------ */
/* the register blocks                                                */
/* ------------------------------------------------------------------ */

static uint32_t get_be(const uint8_t *p, int width)
{
	switch (width)
	{
	case 1: return p[0];
	case 2: return (uint32_t)(p[0] << 8 | p[1]);
	default: return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
	}
}

static void put_be(uint8_t *p, int width, uint32_t v)
{
	switch (width)
	{
	case 1: p[0] = (uint8_t)v; break;
	case 2: p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; break;
	default: p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; break;
	}
}

static uint32_t p4_read(sh2_t *cpu, uint32_t off, int width)
{
	sh7709_t *z = &cpu->z;
	switch (off & ~3u)
	{
	case 0x1d0: return width == 4 ? z->tra : 0;
	case 0x1d4: return width == 4 ? z->expevt : 0;
	case 0x1d8: return width == 4 ? z->intevt : 0;
	case 0x094: case 0x0a0: case 0x0ac:
		if (width == 4)
			return z->tmu[(off - 0x094) / 12].tcor;
		break;
	case 0x098: case 0x0a4: case 0x0b0:
		if (width == 4)
			return z->tmu[(off - 0x098) / 12].tcnt;
		break;
	case 0x0b8:
		if (width == 4)
			return z->tcpr2;
		break;
	default:
		break;
	}
	if (off >= 0x080 && off < 0x090)
		return ser_read(cpu, SH7709_SCI, off - 0x080);
	if (width == 1)
	{
		switch (off)
		{
		case 0x090: return z->tocr;
		case 0x092: return z->tstr;
		case 0x184: return z->wtcnt;
		case 0x186: return z->wtcsr;
		default: break;
		}
	}
	if (width == 2)
	{
		switch (off)
		{
		case 0x09c: case 0x0a8: case 0x0b4: return z->tmu[(off - 0x09c) / 12].tcr;
		case 0x0e0: return z->icr0;
		case 0x0e2: return z->ipr[0];
		case 0x0e4: return z->ipr[1];
		case 0x16e: case 0x170: case 0x172: return get_be(&z->p4[off], 2) & 0xff;
		default: break;
		}
	}
	return get_be(&z->p4[off], width);
}

static void p4_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	sh7709_t *z = &cpu->z;
	if (off >= 0x080 && off < 0x090)
	{
		if (width == 1)
			ser_write(cpu, SH7709_SCI, off - 0x080, (uint8_t)data);
		return;
	}
	if (width == 4)
	{
		switch (off)
		{
		case 0x1d0: z->tra = data; return;
		case 0x1d4: z->expevt = data; return;
		case 0x1d8: z->intevt = data; return;
		case 0x094: case 0x0a0: case 0x0ac: z->tmu[(off - 0x094) / 12].tcor = data; return;
		case 0x098: case 0x0a4: case 0x0b0: z->tmu[(off - 0x098) / 12].tcnt = data; return;
		case 0x0b8: z->tcpr2 = data; return;
		default: break;
		}
	}
	if (width == 1)
	{
		switch (off)
		{
		case 0x090: z->tocr = (uint8_t)(data & 1); return;
		case 0x092:
		{
			const uint8_t started = (uint8_t)(data & 7 & ~z->tstr);
			int n;
			z->tstr = (uint8_t)(data & 7);
			for (n = 0; n < 3; n++)
				if (started & (1u << n))
					z->tmu[n].phase = 0;
			return;
		}
		default: break;
		}
	}
	if (width == 2)
	{
		switch (off)
		{
		case 0x09c: case 0x0a8: case 0x0b4:
		{
			const int n = (int)(off - 0x09c) / 12;
			const uint16_t mask = n == 2 ? 0x03ff : 0x013f;
			z->tmu[n].tcr = (uint16_t)((data & mask & ~0x300u) | (z->tmu[n].tcr & data & 0x300u));
			tmu_irq(cpu, n);
			return;
		}
		case 0x0e0: z->icr0 = (uint16_t)((z->icr0 & 0x8000) | (data & 0x0100)); return;
		case 0x0e2: z->ipr[0] = (uint16_t)data; return;
		case 0x0e4: z->ipr[1] = (uint16_t)(data & 0xfff0); return;
		case 0x180:
			put_be(&z->p4[off], 2, (data & 0xe03f) | 0x0100);
			clock_update(cpu);
			return;
		case 0x184:
			if ((data & 0xff00) == 0x5a00)
			{
				z->wtcnt = (uint8_t)data;
				z->wdt_phase = 0;
			}
			return;
		case 0x186:
			if ((data & 0xff00) == 0xa500)
			{
				z->wtcsr = (uint8_t)((data & 0xe7) | (z->wtcsr & data & 0x18));
				z->wdt_phase = 0;
				set_req(cpu, SRC_ITI, (z->wtcsr & 0x08) != 0);
			}
			return;
		case 0x16e: case 0x170: case 0x172:
			if ((data & 0xff00) == 0xa500)
				put_be(&z->p4[off], 2, data & 0xff);
			return;
		case 0x174:
			if ((data & 0xfc00) == 0xa400)
				put_be(&z->p4[off], 2, data & 0x3ff);
			return;
		default: break;
		}
	}
	put_be(&z->p4[off], width, data);
}

static uint32_t a1_read(sh2_t *cpu, uint32_t off, int width)
{
	sh7709_t *z = &cpu->z;
	if (off >= 0x20 && off < 0x62)
		return dma_reg_read(cpu, off, width);
	if (off >= 0x80 && off < 0x94)
		return adc_read(cpu, off, width);
	if (off >= 0x140 && off < 0x160)
	{
		const int ch = off < 0x150 ? SH7709_IRDA : SH7709_SCIF;
		const unsigned reg = off & 15;
		if (width == 2)
			return (uint32_t)(ser_read(cpu, ch, reg) << 8 | ser_read(cpu, ch, reg + 1));
		return ser_read(cpu, ch, reg);
	}
	if (off >= 0x120 && off < 0x138 && width == 1)
	{
		if (off & 1)
			return 0;
		return port_read(cpu, (int)(off - 0x120) / 2);
	}
	if (off >= 0x100 && off < 0x118 && width == 2)
		return z->pcr[(off - 0x100) / 2];
	switch (off)
	{
	case 0x000: return width == 4 ? z->intevt2 : 0;
	case 0x004:
		if (width == 1)
			return (uint32_t)((z->irr0 & 0x3f) | ((z->req >> SRC_PINT0) & 1) << 7 | ((z->req >> SRC_PINT8) & 1) << 6);
		break;
	case 0x006:
		if (width == 1)
			return (uint32_t)((z->req >> SRC_DEI0) & 15) | (uint32_t)((z->req >> SRC_ERI1) & 1) << 4
				| (uint32_t)((z->req >> SRC_RXI1) & 1) << 5 | (uint32_t)((z->req >> SRC_BRI1) & 1) << 6
				| (uint32_t)((z->req >> SRC_TXI1) & 1) << 7;
		break;
	case 0x008:
		if (width == 1)
			return (uint32_t)((z->req >> SRC_ERI2) & 1) | (uint32_t)((z->req >> SRC_RXI2) & 1) << 1
				| (uint32_t)((z->req >> SRC_BRI2) & 1) << 2 | (uint32_t)((z->req >> SRC_TXI2) & 1) << 3
				| (uint32_t)((z->req >> SRC_ADI) & 1) << 4;
		break;
	case 0x010: if (width == 2) return z->icr1; break;
	case 0x012: if (width == 2) return z->icr2; break;
	case 0x014: if (width == 2) return z->pinter; break;
	case 0x016: if (width == 2) return z->ipr[2]; break;
	case 0x018: if (width == 2) return z->ipr[3]; break;
	case 0x01a: if (width == 2) return z->ipr[4]; break;
	default: break;
	}
	return get_be(&z->a1[off], width);
}

static void a1_write(sh2_t *cpu, uint32_t off, int width, uint32_t data)
{
	sh7709_t *z = &cpu->z;
	if (off >= 0x20 && off < 0x62)
	{
		dma_reg_write(cpu, off, width, data);
		return;
	}
	if (off >= 0x80 && off < 0x94)
	{
		adc_write(cpu, off, width, data);
		return;
	}
	if (off >= 0x140 && off < 0x160)
	{
		const int ch = off < 0x150 ? SH7709_IRDA : SH7709_SCIF;
		const unsigned reg = off & 15;
		if (width == 2)
		{
			if (reg == 8)
				ser_write(cpu, ch, 9, (uint8_t)data);
			return;
		}
		if (width == 1)
			ser_write(cpu, ch, reg, (uint8_t)data);
		return;
	}
	if (off >= 0x120 && off < 0x138 && width == 1)
	{
		if (!(off & 1))
		{
			const int port = (int)(off - 0x120) / 2;
			z->pdr[port] = (uint8_t)data;
			port_written(cpu, port);
		}
		return;
	}
	if (off >= 0x100 && off < 0x118 && width == 2)
	{
		const int port = (int)(off - 0x100) / 2;
		z->pcr[port] = (uint16_t)data;
		port_written(cpu, port);
		return;
	}
	switch (off)
	{
	case 0x000: if (width == 4) z->intevt2 = data; return;
	case 0x004:
		if (width == 1)
		{
			int n;
			for (n = 0; n < 6; n++)
				if (!((data >> n) & 1) && ((z->icr1 >> (2 * n)) & 3) != 2)
					z->irr0 &= (uint8_t)~(1u << n);
			irq_update(cpu);
		}
		return;
	case 0x006: case 0x008: return;
	case 0x010: if (width == 2) { z->icr1 = (uint16_t)data; irq_update(cpu); } return;
	case 0x012: if (width == 2) { z->icr2 = (uint16_t)data; pint_update(cpu); } return;
	case 0x014: if (width == 2) { z->pinter = (uint16_t)data; pint_update(cpu); } return;
	case 0x016: if (width == 2) z->ipr[2] = (uint16_t)data; return;
	case 0x018: if (width == 2) z->ipr[3] = (uint16_t)data; return;
	case 0x01a: if (width == 2) z->ipr[4] = (uint16_t)data; return;
	default: break;
	}
	put_be(&z->a1[off], width, data);
}

uint32_t sh7709_io_read(sh2_t *cpu, uint32_t addr, int width)
{
	if (addr >= 0xfffffe00u)
		return p4_read(cpu, addr - 0xfffffe00u, width);
	if (addr < 0xe0000000u && (addr & 0x1ffffe00u) == 0x04000000u)
		return a1_read(cpu, addr & 0x1ff, width);
	return 0;
}

void sh7709_io_write(sh2_t *cpu, uint32_t addr, int width, uint32_t data)
{
	if (addr >= 0xfffffe00u)
		p4_write(cpu, addr - 0xfffffe00u, width, data);
	else if (addr < 0xe0000000u && (addr & 0x1ffffe00u) == 0x04000000u)
		a1_write(cpu, addr & 0x1ff, width, data);
}

/* ------------------------------------------------------------------ */
/* time                                                               */
/* ------------------------------------------------------------------ */

void sh7709_tick(sh2_t *cpu, uint32_t cycles)
{
	sh7709_t *z = &cpu->z;
	const uint64_t u = (uint64_t)cycles * z->ifc;
	int n;
	for (n = 0; n < 3; n++)
		if (tmu_counts(cpu, n))
			tmu_update(cpu, n, u);
	if (z->wtcsr & 0x80)
		wdt_update(cpu, u);
	for (n = 0; n < 3; n++)
	{
		const sh7709_serial_t *s = &z->ser[n];
		if (s->tx_busy || s->rx_in_count || s->rx_wait || s->dr_armed || s->line_timer)
			ser_update(cpu, n, u);
	}
	if (z->adc_timer)
		adc_update(cpu, u);
	if (z->dma_bus != SH7709_DMA_IDLE)
		dma_update(cpu, u);
}

uint32_t sh7709_horizon(sh2_t *cpu)
{
	uint64_t h = UINT64_MAX, d;
	int n;
	for (n = 0; n < 3; n++)
	{
		d = tmu_horizon(cpu, n);
		if (d < h) h = d;
		d = ser_horizon(cpu, n);
		if (d < h) h = d;
	}
	d = wdt_horizon(cpu);
	if (d < h) h = d;
	if (cpu->z.adc_timer && cpu->z.adc_timer < h)
		h = cpu->z.adc_timer;
	if (cpu->z.dma_bus != SH7709_DMA_IDLE && cpu->z.dma_timer < h)
		h = cpu->z.dma_timer ? cpu->z.dma_timer : 1;
	if (h == UINT64_MAX)
		return UINT32_MAX;
	h = to_cycles(cpu, h);
	if (h > UINT32_MAX - 1)
		h = UINT32_MAX - 1;
	return h ? (uint32_t)h : 1;
}

void sh7709_reset(sh2_t *cpu)
{
	sh7709_t *z = &cpu->z;
	int n;
	static const uint16_t pcr_reset[SH7709_PORTS] =
	{
		0x0000, 0x0000, 0xaaaa, 0xaa8a, 0xaaaa, 0xaaaa, 0xaaaa, 0xaaaa, 0x0000, 0x0000, 0x0000, 0xa888
	};

	memset(z, 0, sizeof(*z));
	z->icr0 = 0x8000;
	put_be(&z->p4[0x180], 2, 0x0102);
	clock_update(cpu);
	z->icr1 = 0x4000;
	for (n = 0; n < 3; n++)
	{
		z->tmu[n].tcor = 0xffffffffu;
		z->tmu[n].tcnt = 0xffffffffu;
	}
	for (n = 0; n < 3; n++)
		ser_reset(cpu, n);
	memcpy(z->pcr, pcr_reset, sizeof(pcr_reset));
	z->a1[0xa4] = 0x1f;
	put_be(&z->p4[0x160], 2, 0x0000);
	put_be(&z->p4[0x162], 2, 0x3ff0);
	put_be(&z->p4[0x164], 2, 0x3ff3);
	put_be(&z->p4[0x166], 2, 0xffff);
	z->pint_pins = 0xffff;
	z->dreq_pins = 3;
	z->dma_bus = SH7709_DMA_IDLE;
	z->adtrg = true;
	cpu->pending[0] = 0;
	for (n = 0; n < SH7709_PORTS; n++)
		port_written(cpu, n);
}

/* ------------------------------------------------------------------ */
/* the state                                                          */
/* ------------------------------------------------------------------ */

void sh7709_state(sh2_t *cpu, state_registry_t *reg)
{
	sh7709_t *z = &cpu->z;
	state_array(reg, 200, z->bank);
	state_var(reg, 201, z->ssr);
	state_var(reg, 202, z->spc);
	state_var(reg, 203, z->expevt);
	state_var(reg, 204, z->intevt);
	state_var(reg, 205, z->intevt2);
	state_var(reg, 206, z->tra);
	state_var(reg, 207, z->ifc);
	state_var(reg, 208, z->pfc);
	state_var(reg, 209, z->bfc);
	state_var(reg, 210, z->req);
	state_var(reg, 211, z->icr0);
	state_var(reg, 212, z->icr1);
	state_var(reg, 213, z->icr2);
	state_var(reg, 214, z->pinter);
	state_array(reg, 215, z->ipr);
	state_var(reg, 216, z->irr0);
	state_var(reg, 217, z->irq_pins);
	state_var(reg, 218, z->pint_pins);
	state_var(reg, 219, z->tocr);
	state_var(reg, 220, z->tstr);
	state_var(reg, 221, z->tcpr2);
	state_field(reg, 222, z->tmu, 3, tcor);
	state_field(reg, 223, z->tmu, 3, tcnt);
	state_field(reg, 224, z->tmu, 3, tcr);
	state_field(reg, 225, z->tmu, 3, phase);
	state_var(reg, 226, z->wtcnt);
	state_var(reg, 227, z->wtcsr);
	state_var(reg, 228, z->wdt_phase);
	state_field(reg, 229, z->ser, 3, smr);
	state_field(reg, 230, z->ser, 3, brr);
	state_field(reg, 231, z->ser, 3, scr);
	state_field(reg, 232, z->ser, 3, tdr);
	state_field(reg, 233, z->ser, 3, rdr);
	state_field(reg, 234, z->ser, 3, fcr);
	state_field(reg, 235, z->ser, 3, ssr);
	state_field(reg, 236, z->ser, 3, ssr_read);
	for (int i = 0; i < SH7709_FIFO; i++)
	{
		state_field(reg, 1200 + i, z->ser, 3, tx_fifo[i]);
		state_field(reg, 1300 + i, z->ser, 3, rx_fifo[i]);
		state_field(reg, 1400 + i, z->ser, 3, rx_err[i]);
		state_field(reg, 1500 + i, z->ser, 3, rx_in[i]);
	}
	state_field(reg, 241, z->ser, 3, tx_head);
	state_field(reg, 242, z->ser, 3, tx_count);
	state_field(reg, 243, z->ser, 3, rx_head);
	state_field(reg, 244, z->ser, 3, rx_count);
	state_field(reg, 245, z->ser, 3, tx_shift);
	state_bool_field(reg, 246, z->ser, 3, tx_busy);
	state_field(reg, 247, z->ser, 3, tx_timer);
	state_field(reg, 248, z->ser, 3, rx_in_head);
	state_field(reg, 249, z->ser, 3, rx_in_count);
	state_field(reg, 250, z->ser, 3, rx_wait);
	state_bool_field(reg, 251, z->ser, 3, dr_armed);
	state_field(reg, 252, z->ser, 3, dr_timer);
	state_bool_field(reg, 253, z->ser, 3, line);
	state_field(reg, 254, z->ser, 3, line_left);
	state_field(reg, 255, z->ser, 3, line_bits);
	state_field(reg, 256, z->ser, 3, line_timer);
	state_field(reg, 257, z->dma, 4, sar);
	state_field(reg, 258, z->dma, 4, dar);
	state_field(reg, 259, z->dma, 4, tcr);
	state_field(reg, 260, z->dma, 4, chcr);
	state_field(reg, 261, z->dma, 4, sar_start);
	state_field(reg, 262, z->dma, 4, units);
	state_bool_field(reg, 263, z->dma, 4, edge);
	state_bool_field(reg, 264, z->dma, 4, te_read);
	state_var(reg, 265, z->dmaor);
	state_var(reg, 266, z->dmaor_read);
	state_var(reg, 267, z->dreq_pins);
	state_var(reg, 268, z->dma_bus);
	state_var(reg, 269, z->dma_first);
	state_var(reg, 270, z->dma_timer);
	state_array(reg, 271, z->addr);
	state_var(reg, 272, z->adcsr);
	state_var(reg, 273, z->adcr);
	state_var(reg, 274, z->adtemp);
	state_var(reg, 275, z->adc_ch);
	state_bool(reg, 276, z->adf_read);
	state_bool(reg, 277, z->adtrg);
	state_var(reg, 278, z->adc_timer);
	state_array(reg, 279, z->pcr);
	state_array(reg, 280, z->pdr);
	state_array(reg, 281, z->p4);
	state_array(reg, 282, z->a1);
}
