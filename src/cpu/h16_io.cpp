#include "cpu/h16.h"

#include <algorithm>
#include <bit>
#include <iterator>

namespace scemu::cpu
{

namespace
{

enum : uint16_t
{
	CNTR_STP = 0x0001,
	CNTR_UCRC = 0x0002,
	CNTR_UCE = 0x0004,
	CNTR_OLA = 0x0008,
	CNTR_OLB = 0x0010,
	CNTR_MIE = 0x0020,
	CNTR_OIE = 0x0040,
	CNTR_CIE = 0x0080,
	CNTR_DMA = 0x0100,

	STR_OLS = 0x0001,
	STR_MF = 0x0002,
	STR_OF = 0x0004,
	STR_CF = 0x0008,

	CHCRA_TF = 0x0001,
	CHCRA_TIE = 0x0002,
	CHCRA_BTF = 0x0004,
	CHCRA_BIE = 0x0008,
	CHCRA_DIR = 0x0020,
	CHCRA_BM = 0x0040,
	CHCRA_OPS = 0x0100,
	CHCRA_DPS = 0x0200,
	CHCRA_MRC = 0x8000,

	CHCRB_DBER = 0x0800
};

enum : uint8_t
{
	ST0_RXRDY = 0x01,
	ST0_TXRDY = 0x02,
	ST1_IDL = 0x40,
	ST2_FRME = 0x10,
	ST2_OVRN = 0x08
};

bool bit(uint32_t v, int n) { return (v >> n) & 1; }
uint32_t bits(uint32_t v, int n, int w) { return (v >> n) & ((1u << w) - 1); }
void combine(uint16_t &reg, uint16_t data, uint16_t mask) { reg = uint16_t((reg & ~mask) | (data & mask)); }

}

/* ---------------------------------------------------------------- reset and scheduling */

void H16::peripherals_reset()
{
	ipr[0] = ipr[1] = ipr[2] = 0;
	icr = 0;
	pcr0 = 0;
	mcr = 0xf0e0;
	for (int i = 0; i < 4; i++)
	{
		abr[i * 3] = 0;
		abr[i * 3 + 1] = 0;
		abr[i * 3 + 2] = 0x0047;
	}

	for (Timer &t : timer)
	{
		t.ucr = 0;
		t.ccra = t.ccrb = 0xffff;
		t.cntr = 0;
		t.str = 0;
		t.str_read = 0;
		t.prescale = 0;
		t.output = false;
		t.matches = 0;
	}

	for (int ch = 0; ch < 2; ch++)
		asci_reset(ch);

	for (Dmac &d : dmac)
	{
		d.chcra = 0;
		d.chcrb = 0;
		d.request = false;
		d.chcra_read = false;
		d.end_flag = false;
	}
	opcr = 0;
	dma_requests = 0;
	in_dma = false;

	update_interrupts();
}

void H16::advance_peripherals(uint32_t elapsed)
{
	for (int ch = 0; ch < 2; ch++)
	{
		Timer &t = timer[ch];
		if ((t.cntr & (CNTR_UCE | CNTR_UCRC)) != CNTR_UCE)
			continue;
		const uint32_t div = timer_divider(ch);
		if (div == 0)
			continue;
		t.prescale += elapsed;
		if (t.prescale >= div)
		{
			const uint32_t ticks = t.prescale / div;
			t.prescale -= ticks * div;
			timer_advance(ch, ticks);
		}
	}

	for (int ch = 0; ch < 2; ch++)
		if (asci[ch].tx_active || asci[ch].rx_state != 0)
			asci_advance(ch, elapsed);
}

uint32_t H16::cycles_to_next_event() const
{
	uint32_t next = 0x100000;
	for (int ch = 0; ch < 2; ch++)
	{
		const Timer &t = timer[ch];
		if ((t.cntr & (CNTR_UCE | CNTR_UCRC)) != CNTR_UCE)
			continue;
		const uint32_t div = timer_divider(ch);
		if (div == 0)
			continue;
		uint32_t dist = 0x10000 - t.ucr;
		const uint32_t da = (t.ccra - t.ucr) & 0xffff;
		const uint32_t db = (t.ccrb - t.ucr) & 0xffff;
		if (da != 0)
			dist = std::min(dist, da);
		if (db != 0)
			dist = std::min(dist, db);
		const uint32_t c = dist * div - t.prescale;
		next = std::min(next, std::max<uint32_t>(c, 1));
	}
	for (int ch = 0; ch < 2; ch++)
	{
		const Asci &a = asci[ch];
		if (a.tx_active)
			next = std::min(next, std::max<uint32_t>(a.tx_clock, 1));
		if (a.rx_state != 0 && !(asci_sync(ch) && a.tx_active))
			next = std::min(next, std::max<uint32_t>(a.rx_clock, 1));
	}
	return next;
}

/* ---------------------------------------------------------------- the interrupt controller */

bool H16::asci_rxint(int ch) const
{
	const Asci &a = asci[ch];
	return (a.st[1] & a.ie[1] & 0x07) || (a.st[2] & a.ie[2] & 0x78);
}

bool H16::asci_txint(int ch) const
{
	const Asci &a = asci[ch];
	return (a.st[1] & a.ie[1] & 0x48) != 0;
}

void H16::update_interrupts()
{
	uint8_t best_level = 0, best_vector = 0;
	auto consider = [&](uint8_t level, uint8_t vector)
	{
		if (level > best_level)
		{
			best_level = level;
			best_vector = vector;
		}
	};

	for (int ch = 0; ch < 2; ch++)
	{
		const uint8_t level = uint8_t(bits(ipr[0], ch ? 8 : 12, 2));
		if (level == 0)
			continue;
		const Asci &a = asci[ch];
		const uint8_t base = ch ? 87 : 83;
		if ((a.st[0] & ST0_RXRDY) && bit(a.ie[0], 0))
			consider(level, base);
		else if (a.tx_enabled && !a.tx_full && bit(a.ie[0], 1))
			consider(level, base + 1);
		else if (asci_rxint(ch) && bit(a.ie[0], 6))
			consider(level, base + 2);
		else if (asci_txint(ch) && bit(a.ie[0], 7))
			consider(level, base + 3);
	}

	for (int ch = 0; ch < 2; ch++)
	{
		const uint8_t level = uint8_t(ch ? bits(ipr[1], 12, 2) : bits(ipr[0], 0, 2));
		if (level == 0)
			continue;
		const Timer &t = timer[ch];
		const uint8_t base = ch ? 69 : 66;
		if ((t.str & STR_CF) && (t.cntr & CNTR_CIE))
			consider(level, base);
		else if ((t.str & STR_MF) && (t.cntr & CNTR_MIE))
			consider(level, base + 1);
		else if ((t.str & STR_OF) && (t.cntr & CNTR_OIE))
			consider(level, base + 2);
	}

	for (int ch = 0; ch < 4; ch++)
	{
		static const uint8_t shift[4] = { 4, 0, 12, 8 };
		const uint8_t level = uint8_t(bits(ipr[ch < 2 ? 1 : 2], shift[ch], 2));
		if (level == 0)
			continue;
		const Dmac &d = dmac[ch];
		if ((d.chcra & CHCRA_BTF) && (d.chcra & CHCRA_BIE))
			consider(level, uint8_t(75 + ch * 2));
		else if ((d.chcra & CHCRA_TF) && (d.chcra & CHCRA_TIE))
			consider(level, uint8_t(76 + ch * 2));
	}

	for (int n = 0; n < 2; n++)
	{
		const uint8_t level = uint8_t(bits(ipr[2], n ? 0 : 4, 2));
		if (level == 0)
			continue;
		const bool edge = bit(icr, n ? 2 : 3) && !(n == 0 && bit(icr, 7));
		const bool active = edge ? bit(irq_latch, n) : !bit(irq_pins, n);
		if (active)
			consider(level, n ? VEC_IRQ1 : VEC_IRQ0);
	}

	int_level = best_level;
	int_vector = best_vector;
}

uint16_t H16::ipr_r(uint32_t offset)
{
	if (offset < 3)
		return ipr[offset];
	return icr;
}

void H16::ipr_w(uint32_t offset, uint16_t data, uint16_t mask)
{
	if (offset < 3)
	{
		combine(ipr[offset], data, mask);
		ipr[offset] &= 0x3333;
	}
	else
	{
		combine(icr, data, mask);
		icr &= 0x00fc;
	}
	update_interrupts();
}

/* ---------------------------------------------------------------- the register area */

uint16_t H16::io_read16(uint32_t addr)
{
	addr &= 0x1fe;
	if (addr >= 0x128 && addr < 0x140)
		return abr[((addr - 0x128) / 2) % 12];
	if (addr >= 0x140 && addr < 0x148)
		return ipr_r((addr - 0x140) / 2);
	if (addr == 0x14e)
		return pcr0;
	if (addr >= 0x158 && addr < 0x188)
		return uint16_t(asci_r(addr - 0x158) << 8 | asci_r(addr - 0x158 + 1));
	if (addr >= 0x18c && addr < 0x1a4)
		return timer_r((addr - 0x18c) / 2);
	if (addr >= 0x1b0 && addr < 0x1f0)
		return dmac_r((addr - 0x1b0) / 2);
	if (addr == 0x1f0)
		return opcr & 0x6667;
	if (addr == 0x1f8)
		return mcr;
	if (!peeking)
		unknown++;
	return 0;
}

uint16_t H16::io_peek16(uint32_t addr)
{
	peeking = true;
	const uint16_t data = io_read16(addr);
	peeking = false;
	return data;
}

uint8_t H16::io_read8(uint32_t addr)
{
	const bool odd = addr & 1;
	addr &= 0x1fe;
	if (addr >= 0x158 && addr < 0x188)
		return asci_r(addr - 0x158 + (odd ? 1 : 0));
	const uint16_t data = io_read16(addr);
	return uint8_t(odd ? data : data >> 8);
}

void H16::io_write16(uint32_t addr, uint16_t data, uint16_t mask)
{
	addr &= 0x1fe;
	if (addr >= 0x128 && addr < 0x140)
		combine(abr[((addr - 0x128) / 2) % 12], data, mask);
	else if (addr >= 0x140 && addr < 0x148)
		ipr_w((addr - 0x140) / 2, data, mask);
	else if (addr == 0x14e)
		combine(pcr0, data, mask);
	else if (addr >= 0x158 && addr < 0x188)
	{
		if (mask & 0xff00)
			asci_w(addr - 0x158, uint8_t(data >> 8));
		if (mask & 0x00ff)
			asci_w(addr - 0x158 + 1, uint8_t(data));
	}
	else if (addr >= 0x18c && addr < 0x1a4)
		timer_w((addr - 0x18c) / 2, data, mask);
	else if (addr >= 0x1b0 && addr < 0x1f0)
		dmac_w((addr - 0x1b0) / 2, data, mask);
	else if (addr == 0x1f0)
		opcr_w(data, mask);
	else if (addr == 0x1f8)
		combine(mcr, data, mask);
	else
		unknown++;
}

void H16::io_write8(uint32_t addr, uint8_t data)
{
	if (addr & 1)
		io_write16(addr, data, 0x00ff);
	else
		io_write16(addr, uint16_t(data << 8), 0xff00);
}

/* ---------------------------------------------------------------- the timers */

uint32_t H16::timer_divider(int ch) const
{
	switch (bits(timer[ch].cntr, 11, 3))
	{
	case 0: return 8;
	case 4: return 64;
	default: return 0;
	}
}

void H16::timer_match(int ch, bool a)
{
	Timer &t = timer[ch];
	const int mode = int(bits(t.cntr, 14, 2));
	t.str |= STR_CF;
	if (mode != 3 || a)
	{
		if (t.cntr & CNTR_DMA)
			dma_request(ch == 0 ? 1 : 2);
	}

	bool out = t.output;
	if (mode == 3)
		out = !out;
	else if (a)
		out = t.cntr & CNTR_OLB;
	else
		out = t.cntr & CNTR_OLA;
	if (out != t.output)
	{
		t.output = out;
		t.str = uint16_t((t.str & ~STR_OLS) | (out ? STR_OLS : 0));
		tout(ch, out);
	}

	if (a && mode != 0)
		t.ucr = 0;
	if (mode == 1)
	{
		const bool stop_at_a = (t.cntr & CNTR_STP) && t.ccra > t.ccrb;
		if (a ? (stop_at_a || t.ccra <= t.ccrb) : !stop_at_a)
			t.cntr &= ~CNTR_UCE;
	}
}

void H16::timer_advance(int ch, uint32_t ticks)
{
	Timer &t = timer[ch];
	while (ticks != 0 && (t.cntr & (CNTR_UCE | CNTR_UCRC)) == CNTR_UCE)
	{
		uint32_t dist = 0x10000 - t.ucr;
		const uint32_t da = (t.ccra - t.ucr) & 0xffff;
		const uint32_t db = (t.ccrb - t.ucr) & 0xffff;
		if (da != 0)
			dist = std::min(dist, da);
		if (db != 0)
			dist = std::min(dist, db);
		if (ticks < dist)
		{
			t.ucr = uint16_t(t.ucr + ticks);
			return;
		}
		ticks -= dist;
		const uint32_t next = t.ucr + dist;
		t.ucr = uint16_t(next);
		if (next == 0x10000)
			t.str |= STR_OF;
		const bool mb = t.ucr == t.ccrb;
		const bool ma = t.ucr == t.ccra;
		if (mb)
			timer_match(ch, false);
		if (ma)
			timer_match(ch, true);
		update_interrupts();
	}
}

uint16_t H16::timer_r(uint32_t offset)
{
	if (offset == 0 || offset > 10)
	{
		if (!peeking)
			unknown++;
		return 0;
	}
	const int ch = offset > 5 ? 1 : 0;
	Timer &t = timer[ch];
	const bool fx = !peeking;
	switch ((offset - 1) % 5)
	{
	case 0:
		if (fx && (t.str_read & STR_MF))
		{
			t.str &= ~STR_MF;
			t.str_read &= ~STR_MF;
			update_interrupts();
		}
		return t.ucr;
	case 1:
		return t.ccra;
	case 2:
		return t.ccrb;
	case 3:
		if (fx && (t.str_read & STR_CF))
		{
			t.str &= ~STR_CF;
			t.str_read &= ~STR_CF;
			update_interrupts();
		}
		return t.cntr;
	default:
		if (fx)
			t.str_read = uint8_t(t.str);
		return t.str;
	}
}

void H16::timer_w(uint32_t offset, uint16_t data, uint16_t mask)
{
	if (offset == 0 || offset > 10)
	{
		unknown++;
		return;
	}
	const int ch = offset > 5 ? 1 : 0;
	Timer &t = timer[ch];
	switch ((offset - 1) % 5)
	{
	case 0:
		combine(t.ucr, data, mask);
		break;
	case 1:
		combine(t.ccra, data, mask);
		if (t.str_read & STR_OF)
		{
			t.str &= ~STR_OF;
			t.str_read &= ~STR_OF;
		}
		break;
	case 2:
		combine(t.ccrb, data, mask);
		break;
	case 3:
		combine(t.cntr, data, mask);
		if (t.cntr & CNTR_UCRC)
		{
			t.ucr = 0;
			t.prescale = 0;
			const bool out = bits(t.cntr, 14, 2) == 3 ? false : bool(t.cntr & CNTR_OLB);
			if (out != t.output)
			{
				t.output = out;
				tout(ch, out);
			}
			t.str = uint16_t((t.str & ~STR_OLS) | (out ? STR_OLS : 0));
		}
		if (timer_divider(ch) == 0 && (t.cntr & CNTR_UCE))
			unknown++;
		break;
	default:
		break;
	}
	update_interrupts();
}

/* ---------------------------------------------------------------- the serial channels */

void H16::asci_reset(int ch)
{
	Asci &a = asci[ch];
	std::fill(std::begin(a.st), std::end(a.st), 0);
	std::fill(std::begin(a.ie), std::end(a.ie), 0);
	std::fill(std::begin(a.md), std::end(a.md), 0);
	a.ctl = 0x01;
	a.tmc = 0x01;
	a.rxs = 0;
	a.txs = 0;
	a.rx_buffer = 0;
	a.tx_buffer = 0;
	a.tx_full = false;
	a.tx_enabled = false;
	a.rx_enabled = false;
	a.tx_shift = 0;
	a.tx_bits = 0;
	a.tx_active = false;
	a.tx_mp = 0;
	a.tx_clock = 0;
	a.rx_shift = 0;
	a.rx_bits = 0;
	a.rx_state = 0;
	a.rx_clock = 0;
	a.mp_search = 0;
	txd(ch, true);
}

uint32_t H16::asci_brg_cycles(int ch) const
{
	const Asci &a = asci[ch];
	const uint32_t tmc = a.tmc == 0 ? 256 : a.tmc;
	return tmc << std::min<int>(a.txs & 0x0f, 9);
}

uint32_t H16::asci_bit_cycles(int ch) const
{
	const Asci &a = asci[ch];
	static const uint8_t rate[4] = { 1, 16, 32, 64 };
	const uint32_t brg = asci_brg_cycles(ch);
	return asci_sync(ch) ? brg : brg * rate[bits(a.md[1], 6, 2)];
}

void H16::asci_tx_start(int ch)
{
	Asci &a = asci[ch];
	const int nbits = bit(a.md[1], 4) ? 7 : 8;
	const int pm = int(bits(a.md[1], 0, 2));
	uint16_t frame = uint16_t(a.tx_buffer & ((1 << nbits) - 1));
	int n = nbits;
	if (pm != 0)
	{
		bool p;
		if (pm == 1)
			p = a.tx_mp;
		else
			p = (std::popcount(uint32_t(frame)) & 1) ^ (pm == 3) ^ a.tx_mp;
		frame = uint16_t(frame | (p ? 1 : 0) << n++);
	}
	if (!asci_sync(ch))
	{
		frame = uint16_t(frame << 1);
		n++;
		frame = uint16_t(frame | 1 << n++);
		if (bit(a.md[0], 1))
			frame = uint16_t(frame | 1 << n++);
	}
	a.tx_mp = 0;
	a.tx_shift = frame;
	a.tx_bits = uint8_t(n);
	a.tx_full = false;
	a.tx_active = true;
	a.tx_clock = 0;
	a.st[1] &= ~ST1_IDL;
	if ((a.txs & 0x70) != 0x40)
		unknown++;
	if (asci_sync(ch))
	{
		a.rx_shift = 0;
		a.rx_bits = 0;
	}
	asci_tx_bit(ch);
}

void H16::asci_tx_bit(int ch)
{
	Asci &a = asci[ch];
	if (asci_sync(ch) && a.rx_enabled && a.rx_bits < 8 && a.tx_bits != 0)
	{
		const int nbits = bit(a.md[1], 2) ? 7 : 8;
		if (a.rx_bits < nbits)
		{
			a.rx_shift = uint16_t(a.rx_shift | (a.rxd ? 1 : 0) << a.rx_bits);
			a.rx_bits++;
			if (a.rx_bits == nbits)
				asci_rx_char(ch);
		}
	}

	if (a.tx_bits == 0)
	{
		a.tx_active = false;
		if (a.tx_full && a.tx_enabled)
			asci_tx_start(ch);
		else
		{
			a.st[1] |= ST1_IDL;
			if (!asci_sync(ch))
				txd(ch, true);
		}
		update_interrupts();
		return;
	}
	txd(ch, a.tx_shift & 1);
	a.tx_shift >>= 1;
	a.tx_bits--;
	a.tx_clock += asci_bit_cycles(ch);
}

void H16::asci_rx_char(int ch)
{
	Asci &a = asci[ch];
	const int nbits = bit(a.md[1], 2) ? 7 : 8;
	const uint8_t data = uint8_t(a.rx_shift & ((1 << nbits) - 1));
	if (a.st[0] & ST0_RXRDY)
		a.st[2] |= ST2_OVRN;
	else
	{
		a.rx_buffer = data;
		a.st[0] |= ST0_RXRDY;
	}
	a.rx_shift = 0;
	a.rx_bits = 0;
	update_interrupts();
}

void H16::asci_rx_bit(int ch, bool b)
{
	Asci &a = asci[ch];
	const int nbits = bit(a.md[1], 2) ? 7 : 8;
	const int pm = int(bits(a.md[1], 0, 2));
	const int total = 1 + nbits + (pm ? 1 : 0) + 1;
	if (a.rx_bits == 0)
	{
		if (b)
		{
			a.rx_state = 0;
			return;
		}
	}
	else if (a.rx_bits <= nbits)
		a.rx_shift = uint16_t(a.rx_shift | (b ? 1 : 0) << (a.rx_bits - 1));
	else if (a.rx_bits < total - 1)
		a.st[2] = uint8_t((a.st[2] & ~0x40) | (b ? 0x40 : 0));
	a.rx_bits++;
	if (a.rx_bits == total)
	{
		a.rx_state = 0;
		if (!b)
			a.st[2] |= ST2_FRME;
		a.rx_bits = 0;
		asci_rx_char(ch);
	}
}

void H16::asci_advance(int ch, uint32_t elapsed)
{
	Asci &a = asci[ch];
	if (a.tx_active)
	{
		uint32_t left = elapsed;
		while (a.tx_active && left >= a.tx_clock)
		{
			left -= a.tx_clock;
			a.tx_clock = 0;
			asci_tx_bit(ch);
		}
		if (a.tx_active)
			a.tx_clock -= left;
	}
	if (a.rx_state != 0 && !asci_sync(ch))
	{
		uint32_t left = elapsed;
		while (a.rx_state != 0 && left >= a.rx_clock)
		{
			left -= a.rx_clock;
			a.rx_clock = asci_bit_cycles(ch);
			asci_rx_bit(ch, a.rxd);
		}
		if (a.rx_state != 0)
			a.rx_clock -= left;
	}
}

void H16::set_rxd(int ch, bool level)
{
	Asci &a = asci[ch];
	const bool old = a.rxd;
	a.rxd = level;
	if (old && !a.rxd && a.rx_enabled && a.rx_state == 0 && !asci_sync(ch))
	{
		if ((a.rxs & 0x70) != 0x40)
			unknown++;
		a.rx_state = 1;
		a.rx_bits = 0;
		a.rx_shift = 0;
		a.rx_clock = asci_bit_cycles(ch) / 2;
	}
}

void H16::set_cts(int ch, bool level)
{
	Asci &a = asci[ch];
	if (a.cts != level)
	{
		a.cts = level;
		a.st[1] |= 0x08;
		update_interrupts();
	}
}

void H16::set_dcd(int ch, bool level)
{
	Asci &a = asci[ch];
	if (a.dcd != level)
	{
		a.dcd = level;
		a.st[1] |= 0x04;
		update_interrupts();
	}
}

void H16::asci_command(int ch, uint8_t data)
{
	Asci &a = asci[ch];
	switch (data & 0x3f)
	{
	case 0x00:
		break;
	case 0x01:
		a.tx_enabled = false;
		a.tx_full = false;
		a.tx_active = false;
		a.ctl &= ~0x02;
		a.st[1] &= ~(ST1_IDL | 0x08);
		txd(ch, true);
		break;
	case 0x02:
		if (!a.tx_enabled)
		{
			a.tx_enabled = true;
			if (!a.tx_active)
			{
				a.st[1] |= ST1_IDL;
				if (a.tx_full)
					asci_tx_start(ch);
			}
		}
		break;
	case 0x03:
		a.tx_enabled = false;
		break;
	case 0x08:
		a.tx_mp = 1;
		break;
	case 0x09:
		a.tx_full = false;
		break;
	case 0x11:
		a.rx_enabled = false;
		a.rx_state = 0;
		a.rx_bits = 0;
		a.rx_shift = 0;
		a.st[0] &= ~ST0_RXRDY;
		a.st[1] &= ~0x07;
		a.st[2] = 0;
		break;
	case 0x12:
		if (!a.rx_enabled)
		{
			a.rx_enabled = true;
			a.rx_state = 0;
			a.rx_bits = 0;
			a.rx_shift = 0;
		}
		break;
	case 0x13:
		a.rx_enabled = false;
		a.rx_state = 0;
		break;
	case 0x16:
		a.mp_search = 1;
		unknown++;
		break;
	case 0x21:
		asci_reset(ch);
		break;
	default:
		unknown++;
		break;
	}
	update_interrupts();
}

uint8_t H16::asci_r(uint32_t offset)
{
	const int ch = int(offset / 0x18);
	const int reg = int(offset % 0x18);
	Asci &a = asci[ch];
	switch (reg)
	{
	case 0x00:
		if (!peeking && (a.st[0] & ST0_RXRDY))
		{
			a.st[0] &= ~ST0_RXRDY;
			update_interrupts();
		}
		return a.rx_buffer;
	case 0x01:
	{
		uint8_t st0 = a.st[0] & ST0_RXRDY;
		if (a.tx_enabled && !a.tx_full)
			st0 |= ST0_TXRDY;
		if (asci_rxint(ch))
			st0 |= 0x40;
		if (asci_txint(ch))
			st0 |= 0x80;
		return st0;
	}
	case 0x02: return a.st[1];
	case 0x03: return a.st[2];
	case 0x04: return uint8_t((a.cts ? 0x08 : 0) | (a.dcd ? 0x04 : 0) | (a.tx_enabled ? 0x02 : 0) | (a.rx_enabled ? 0x01 : 0));
	case 0x06: return a.ie[0];
	case 0x07: return a.ie[1];
	case 0x08: return a.ie[2];
	case 0x0a: return 0;
	case 0x0b: return a.md[0];
	case 0x0c: return a.md[1];
	case 0x0d: return a.md[2];
	case 0x0e: return a.ctl;
	case 0x12: return a.tmc;
	case 0x13: return a.rxs;
	case 0x14: return a.txs;
	default:
		if (!peeking)
			unknown++;
		return 0;
	}
}

void H16::asci_w(uint32_t offset, uint8_t data)
{
	const int ch = int(offset / 0x18);
	const int reg = int(offset % 0x18);
	Asci &a = asci[ch];
	switch (reg)
	{
	case 0x00:
		if (a.tx_enabled && !a.tx_full)
		{
			a.tx_buffer = data;
			a.tx_full = true;
			if (!a.tx_active)
				asci_tx_start(ch);
		}
		break;
	case 0x02: a.st[1] &= ~(data & 0x0f); break;
	case 0x03: a.st[2] &= ~(data & 0x78); break;
	case 0x06: a.ie[0] = data & 0xc3; break;
	case 0x07: a.ie[1] = data & 0x4f; break;
	case 0x08: a.ie[2] = data & 0x78; break;
	case 0x0a: asci_command(ch, data); break;
	case 0x0b: a.md[0] = data & 0xf3; break;
	case 0x0c: a.md[1] = data; break;
	case 0x0d:
		a.md[2] = data & 0x03;
		if (data & 3)
			unknown++;
		break;
	case 0x0e:
		a.ctl = data & 0x03;
		rts(ch, bit(data, 0));
		break;
	case 0x12: a.tmc = data; break;
	case 0x13: a.rxs = data & 0x7f; break;
	case 0x14: a.txs = data & 0x7f; break;
	default:
		unknown++;
		break;
	}
	update_interrupts();
}

/* ---------------------------------------------------------------- the DMA controller */

void H16::dma_request(int ch)
{
	if (bit(opcr, 14 - ch * 4))
		dmac[ch].request = true;
}

void H16::dma_end(int ch)
{
	Dmac &d = dmac[ch];
	d.chcra |= CHCRA_TF;
	opcr &= ~(0x4000 >> (ch * 4));
	update_interrupts();
}

bool H16::dma_transfer(int ch)
{
	Dmac &d = dmac[ch];
	const int dc = int(bits(d.chcra, 10, 3));
	if (dc < 4)
	{
		unknown++;
		opcr &= ~(0x4000 >> (ch * 4));
		return false;
	}

	const bool byte = (d.chcra & CHCRA_OPS) || (d.chcra & CHCRA_DPS);
	const uint32_t step = byte ? 1 : 2;
	const uint32_t dstep = (d.chcra & CHCRA_DPS) ? 2 : step;

	in_dma = true;
	if (d.chcra & CHCRA_DIR)
	{
		if (byte)
			write8(d.madr, read8(d.dadr));
		else
			write16(d.madr & ~1u, read16(d.dadr & ~1u));
	}
	else
	{
		if (byte)
			write8(d.dadr, read8(d.madr));
		else
			write16(d.dadr & ~1u, read16(d.madr & ~1u));
	}
	in_dma = false;

	d.madr += (d.chcra & CHCRA_MRC) ? -step : step;
	switch (bits(d.chcrb, 14, 2))
	{
	case 0: d.dadr += dstep; break;
	case 1: d.dadr -= dstep; break;
	default: break;
	}
	d.etcr--;
	icount -= 6;
	dma_cycles += 6;
	if (d.etcr == 0)
	{
		dma_end(ch);
		return false;
	}
	return true;
}

void H16::dma_service()
{
	if (!bit(opcr, 0))
		return;
	for (int ch = 0; ch < 4; ch++)
	{
		Dmac &d = dmac[ch];
		if (!bit(opcr, 14 - ch * 4))
			continue;
		const int dc = int(bits(d.chcra, 10, 3));
		bool req;
		switch (dc)
		{
		case 5:
		{
			const Asci &a = asci[ch >> 1];
			req = bit(ch, 0) ? (a.tx_enabled && !a.tx_full) : bool(a.st[0] & ST0_RXRDY);
			break;
		}
		case 7:
			req = true;
			break;
		default:
			req = d.request;
			break;
		}
		if (!req)
			continue;
		d.request = false;
		if (dc == 7 && !(d.chcra & CHCRA_BM))
		{
			while (dma_transfer(ch))
				;
		}
		else
			dma_transfer(ch);
		if (dc == 5)
			update_interrupts();
	}
	dma_requests = (opcr & 0x4444) ? 1 : 0;
}

uint16_t H16::dmac_r(uint32_t offset)
{
	const int ch = int(offset >> 3);
	Dmac &d = dmac[ch];
	const bool fx = !peeking;
	switch (offset & 7)
	{
	case 0: return uint16_t(bits(d.madr, 16, 8));
	case 1: return uint16_t(d.madr);
	case 2: return uint16_t(bits(d.dadr, 16, 8));
	case 3: return uint16_t(d.dadr);
	case 4:
		if (fx && d.chcra_read && (d.chcra & CHCRA_TF))
		{
			d.chcra &= ~CHCRA_TF;
			d.chcra_read = false;
			update_interrupts();
		}
		return d.etcr;
	case 5:
		if (fx && d.chcra_read && (d.chcra & CHCRA_BTF))
		{
			d.chcra &= ~CHCRA_BTF;
			d.chcra_read = false;
			update_interrupts();
		}
		return d.ntcr;
	case 6:
		if (fx)
			d.chcra_read = true;
		return d.chcra;
	default:
		return d.chcrb;
	}
}

void H16::dmac_w(uint32_t offset, uint16_t data, uint16_t mask)
{
	const int ch = int(offset >> 3);
	Dmac &d = dmac[ch];
	switch (offset & 7)
	{
	case 0:
		d.madr = (d.madr & 0x0000ffff) | (uint32_t(data & mask & 0x00ff) << 16) | (d.madr & ~(uint32_t(mask & 0x00ff) << 16) & 0x00ff0000);
		break;
	case 1: d.madr = (d.madr & ~uint32_t(mask)) | (data & mask); break;
	case 2:
		d.dadr = (d.dadr & 0x0000ffff) | (uint32_t(data & mask & 0x00ff) << 16) | (d.dadr & ~(uint32_t(mask & 0x00ff) << 16) & 0x00ff0000);
		break;
	case 3: d.dadr = (d.dadr & ~uint32_t(mask)) | (data & mask); break;
	case 4: combine(d.etcr, data, mask); break;
	case 5:
		combine(d.ntcr, data, mask);
		if (d.chcra_read && (d.chcra & CHCRA_BTF))
		{
			d.chcra &= ~CHCRA_BTF;
			d.chcra_read = false;
		}
		break;
	case 6:
	{
		uint16_t v = d.chcra;
		combine(v, data, mask);
		d.chcra = uint16_t((v & ~(CHCRA_TF | CHCRA_BTF)) | (d.chcra & (CHCRA_TF | CHCRA_BTF)));
		break;
	}
	default:
	{
		uint16_t v = d.chcrb;
		combine(v, data, mask);
		d.chcrb = uint16_t((v & 0xf000) | (d.chcrb & CHCRB_DBER & ~(v & CHCRB_DBER)));
		break;
	}
	}
	update_interrupts();
}

void H16::opcr_w(uint16_t data, uint16_t mask)
{
	if (!(mask & 0x00ff))
		data &= 0xff00;
	if (!(mask & 0xff00))
		data &= 0x00ff;
	bool enabled = false;
	for (int ch = 0; ch < 4; ch++)
	{
		const int we = 15 - ch * 4;
		if (bit(data, we))
		{
			const uint16_t b = uint16_t(0x6000 >> (ch * 4));
			opcr = uint16_t((opcr & ~b) | (data & b));
			if (bit(data, we - 1) && !(dmac[ch].chcrb & CHCRB_DBER))
				enabled = true;
		}
	}
	if (enabled)
		opcr |= 0x0001;
	dma_requests = (opcr & 0x4444) ? 1 : 0;
}

}
