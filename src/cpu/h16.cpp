#include "cpu/h16.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

#include "core/state.h"

using scemu::core::StateRegistry;

namespace scemu::cpu
{

namespace
{

uint32_t sz_mask(int sz) { return sz == 0 ? 0xff : sz == 1 ? 0xffff : 0xffffffff; }
uint32_t sz_sign(int sz) { return sz == 0 ? 0x80 : sz == 1 ? 0x8000 : 0x80000000; }
uint32_t sext(int sz, uint32_t v) { return sz == 0 ? uint32_t(int32_t(int8_t(v))) : sz == 1 ? uint32_t(int32_t(int16_t(v))) : v; }
bool bit(uint32_t v, int n) { return (v >> n) & 1; }
uint32_t bits(uint32_t v, int n, int w) { return (v >> n) & ((1u << w) - 1); }

}

void H16::init(const Bus *wiring)
{
	bus = *wiring;
	memset(read_page, 0, sizeof(read_page));
	memset(write_page, 0, sizeof(write_page));
	memset(ram, 0, sizeof(ram));
	pc = ppc = ssp = bsp = ebr = rbr = ibr = cbnr = 0;
	sr = 0;
	bmr = gbnr = vbnr = 0;
	sleeping = reset_pending = trace_pending = false;
	last_access = 0;
	in_dma = false;
	icr = 0;
	irq_pins = 3;
	irq_latch = 0;
	nmi_pending = false;
	int_level = int_vector = 0;
	pcr0 = mcr = 0;
	opcr = 0;
	dma_requests = 0;
	memset(timer, 0, sizeof(timer));
	memset(asci, 0, sizeof(asci));
	memset(dmac, 0, sizeof(dmac));
	for (Asci &a : asci)
	{
		a.rxd = true;
		a.cts = false;
		a.dcd = false;
	}
	ipr[0] = ipr[1] = ipr[2] = 0;
	std::fill(std::begin(abr), std::end(abr), 0);
	cycles = 0;
	icount = 0;
	instructions = dma_cycles = 0;
	unknown = 0;
	insn_before = 0;
	insn_trace = insn_inhibit = false;
	peeking = false;
	abort_vector = abort_access = 0;
	abort_pc = 0;
}

void H16::map(uint32_t base, uint32_t size, uint8_t *data, bool writable)
{
	for (uint32_t p = 0; p < size >> H16_PAGE_SHIFT; p++)
	{
		const uint32_t page = ((base >> H16_PAGE_SHIFT) + p) & (H16_PAGES - 1);
		read_page[page] = data + (p << H16_PAGE_SHIFT);
		write_page[page] = writable ? data + (p << H16_PAGE_SHIFT) : nullptr;
	}
}

void H16::unmap(uint32_t base, uint32_t size)
{
	for (uint32_t p = 0; p < size >> H16_PAGE_SHIFT; p++)
	{
		const uint32_t page = ((base >> H16_PAGE_SHIFT) + p) & (H16_PAGES - 1);
		read_page[page] = nullptr;
		write_page[page] = nullptr;
	}
}

void H16::reset()
{
	ebr &= 0xff000000;
	rbr = 0x00fff800 | (rbr & 0xff0003ff);
	ibr = 0x00ff0000 | (ibr & 0xff00ffff);
	cbnr = 0;
	sr = 0x2700 | (sr & 0x001f);
	bmr = 0xa4;
	gbnr &= 0xf0;
	vbnr &= 0xf8;
	sleeping = false;
	trace_pending = false;
	nmi_pending = false;
	irq_latch = 0;
	peripherals_reset();
	reset_pending = true;
}

/* ---------------------------------------------------------------- registers */

uint32_t &H16::bank_reg(int bank, int n)
{
	switch (bank)
	{
	case 1:
		return ram[ring_base(cbnr) + n];
	case 2:
		return ram[ring_base(cbnr - 1) + n];
	default:
		return greg(n);
	}
}

void H16::set_sr(uint16_t data)
{
	sr = data & 0xb71f;
	update_interrupts();
}

int H16::cr_size(uint8_t cr)
{
	return bits(cr, 5, 2) == 3 ? 2 : bits(cr, 5, 2);
}

uint32_t H16::read_cr(uint8_t cr)
{
	switch (cr)
	{
	case 0x01: return vbnr;
	case 0x20: return sr & 0x001f;
	case 0x40: return cbnr;
	case 0x41: return bsp;
	case 0x80: return bmr;
	case 0x81: return gbnr;
	case 0xa0: return sr;
	case 0xc0: return ebr;
	case 0xc1: return rbr;
	case 0xc2: return usp();
	case 0xc3: return ibr;
	default: return 0;
	}
}

void H16::write_cr(uint8_t cr, uint32_t data)
{
	switch (cr)
	{
	case 0x01: vbnr = data & 0xff; break;
	case 0x20: sr = (sr & 0xb700) | (data & 0x001f); break;
	case 0x40: cbnr = data; break;
	case 0x41: bsp = data; break;
	case 0x80: bmr = data & 0xff; break;
	case 0x81: gbnr = data & 0xff; break;
	case 0xa0: set_sr(data); break;
	case 0xc0: ebr = data; break;
	case 0xc1: rbr = data; break;
	case 0xc2: usp() = data; break;
	case 0xc3: ibr = data; break;
	default: break;
	}
}

/* ---------------------------------------------------------------- memory */

int H16::area_of(uint32_t addr) const
{
	if (((addr ^ ibr) & 0xff0000) == 0 && (addr & 0xfe00) == 0xfe00)
		return 2;
	if ((bmr & 0x80) && ((addr ^ rbr) & 0xfffc00) == 0)
		return 1;
	return 0;
}

bool H16::ram_bank_area(uint32_t offs) const
{
	if (ring_mode())
		return true;
	return offs >= 0x400u - ((global_bank_mask() + 1u) << 6);
}

uint8_t H16::ram_read8(uint32_t offs)
{
	offs &= 0x3ff;
	if (!(bmr & 0x40) && ram_bank_area(offs))
		return 0xff;
	return uint8_t(ram[offs >> 2] >> (24 - 8 * (offs & 3)));
}

void H16::ram_write8(uint32_t offs, uint8_t data)
{
	offs &= 0x3ff;
	if (!(bmr & 0x40) && ram_bank_area(offs))
		return;
	const int shift = 24 - 8 * (offs & 3);
	ram[offs >> 2] = (ram[offs >> 2] & ~(0xffu << shift)) | (uint32_t(data) << shift);
}

void H16::access_violation(bool read)
{
	uint8_t info = last_access;
	if (read)
		info |= bit(info, 4) ? 0x08 : 0x01;
	fault(VEC_ACCESS_LEVEL, info, pc);
}

uint8_t H16::ext_read8(uint32_t addr)
{
	const uint8_t *p = read_page[addr >> H16_PAGE_SHIFT];
	if (p)
		return p[addr & ((1u << H16_PAGE_SHIFT) - 1)];
	return bus.read8(bus.user, addr);
}

uint16_t H16::ext_read16(uint32_t addr)
{
	const uint8_t *p = read_page[addr >> H16_PAGE_SHIFT];
	if (p)
	{
		p += addr & ((1u << H16_PAGE_SHIFT) - 1);
		return uint16_t(p[0] << 8 | p[1]);
	}
	if (bus.read16)
		return bus.read16(bus.user, addr);
	const uint16_t hi = bus.read8(bus.user, addr);
	return uint16_t(hi << 8 | bus.read8(bus.user, addr + 1));
}

void H16::ext_write8(uint32_t addr, uint8_t data)
{
	uint8_t *p = write_page[addr >> H16_PAGE_SHIFT];
	if (p)
		p[addr & ((1u << H16_PAGE_SHIFT) - 1)] = data;
	else
		bus.write8(bus.user, addr, data);
}

void H16::ext_write16(uint32_t addr, uint16_t data)
{
	uint8_t *p = write_page[addr >> H16_PAGE_SHIFT];
	if (p)
	{
		p += addr & ((1u << H16_PAGE_SHIFT) - 1);
		p[0] = uint8_t(data >> 8);
		p[1] = uint8_t(data);
	}
	else if (bus.write16)
		bus.write16(bus.user, addr, data);
	else
	{
		bus.write8(bus.user, addr, uint8_t(data >> 8));
		bus.write8(bus.user, addr + 1, uint8_t(data));
	}
}

uint8_t H16::read8(uint32_t addr)
{
	addr &= 0xffffff;
	switch (area_of(addr))
	{
	case 2:
	{
		const uint8_t data = io_read8(addr & 0x1ff);
		if (!privileged_access())
		{
			last_access = 0x04;
			access_violation(true);
		}
		return data;
	}
	case 1:
	{
		const uint8_t data = ram_read8(addr);
		if (!privileged_access() && (bmr & 0x20))
		{
			last_access = 0x10;
			access_violation(true);
		}
		return data;
	}
	default:
		return ext_read8(addr);
	}
}

uint16_t H16::read16(uint32_t addr)
{
	addr &= 0xffffff;
	const int area = area_of(addr);
	if (area == 1)
	{
		const uint16_t hi = read8(addr);
		return uint16_t(hi << 8 | read8((addr & ~0x3ffu) | ((addr + 1) & 0x3ff)));
	}
	if (addr & 1)
	{
		const uint16_t hi = read8(addr);
		return uint16_t(hi << 8 | read8(addr + 1));
	}
	if (area == 2)
	{
		const uint16_t data = io_read16(addr & 0x1ff);
		if (!privileged_access())
		{
			last_access = 0x04;
			access_violation(true);
		}
		return data;
	}
	return ext_read16(addr);
}

uint32_t H16::read32(uint32_t addr)
{
	addr &= 0xffffff;
	if (area_of(addr) == 1)
	{
		uint32_t data = 0;
		for (int i = 0; i < 4; i++)
			data = (data << 8) | read8((addr & ~0x3ffu) | ((addr + i) & 0x3ff));
		return data;
	}
	if (addr & 1)
	{
		uint32_t data = uint32_t(read8(addr)) << 24;
		data |= uint32_t(read16(addr + 1)) << 8;
		return data | read8(addr + 3);
	}
	const uint32_t data = uint32_t(read16(addr)) << 16;
	return data | read16(addr + 2);
}

void H16::write8(uint32_t addr, uint8_t data)
{
	addr &= 0xffffff;
	switch (area_of(addr))
	{
	case 2:
		io_write8(addr & 0x1ff, data);
		if (!privileged_access())
		{
			last_access = 0x04;
			access_violation(false);
		}
		break;
	case 1:
		ram_write8(addr, data);
		if (!privileged_access() && (bmr & 0x20))
		{
			last_access = 0x10;
			access_violation(false);
		}
		break;
	default:
		ext_write8(addr, data);
		break;
	}
}

void H16::write16(uint32_t addr, uint16_t data)
{
	addr &= 0xffffff;
	const int area = area_of(addr);
	if (area == 1)
	{
		write8(addr, uint8_t(data >> 8));
		write8((addr & ~0x3ffu) | ((addr + 1) & 0x3ff), uint8_t(data));
	}
	else if (addr & 1)
	{
		write8(addr, uint8_t(data >> 8));
		write8(addr + 1, uint8_t(data));
	}
	else if (area == 2)
	{
		io_write16(addr & 0x1ff, data, 0xffff);
		if (!privileged_access())
		{
			last_access = 0x04;
			access_violation(false);
		}
	}
	else
		ext_write16(addr, data);
}

void H16::write32(uint32_t addr, uint32_t data)
{
	addr &= 0xffffff;
	if (area_of(addr) == 1)
	{
		for (int i = 0; i < 4; i++)
			write8((addr & ~0x3ffu) | ((addr + i) & 0x3ff), uint8_t(data >> (24 - 8 * i)));
	}
	else if (addr & 1)
	{
		write8(addr, uint8_t(data >> 24));
		write16(addr + 1, uint16_t(data >> 8));
		write8(addr + 3, uint8_t(data));
	}
	else
	{
		write16(addr, uint16_t(data >> 16));
		write16(addr + 2, uint16_t(data));
	}
}

uint32_t H16::read_sz(int sz, uint32_t addr)
{
	switch (sz)
	{
	case 0: return read8(addr);
	case 1: return read16(addr);
	default: return read32(addr);
	}
}

void H16::write_sz(int sz, uint32_t addr, uint32_t data)
{
	switch (sz)
	{
	case 0: write8(addr, uint8_t(data)); break;
	case 1: write16(addr, uint16_t(data)); break;
	default: write32(addr, data); break;
	}
}

uint8_t H16::fetch8()
{
	const uint32_t addr = pc++ & 0xffffff;
	const uint8_t *p = read_page[addr >> H16_PAGE_SHIFT];
	if (p)
		return p[addr & ((1u << H16_PAGE_SHIFT) - 1)];
	return bus.fetch8 ? bus.fetch8(bus.user, addr) : bus.read8(bus.user, addr);
}

uint16_t H16::fetch16()
{
	const uint16_t d = uint16_t(fetch8() << 8);
	return d | fetch8();
}

uint32_t H16::fetch32()
{
	const uint32_t d = uint32_t(fetch16()) << 16;
	return d | fetch16();
}

uint32_t H16::fetch_sz(int sz)
{
	switch (sz)
	{
	case 0: return uint32_t(int32_t(int8_t(fetch8())));
	case 1: return uint32_t(int32_t(int16_t(fetch16())));
	default: return fetch32();
	}
}

void H16::push32(uint32_t data)
{
	uint32_t &sp = greg(15);
	sp -= 4;
	write32(sp, data);
}

uint16_t H16::pop16()
{
	uint32_t &sp = greg(15);
	const uint16_t data = read16(sp);
	sp += 2;
	return data;
}

uint32_t H16::pop32()
{
	uint32_t &sp = greg(15);
	const uint32_t data = read32(sp);
	sp += 4;
	return data;
}

/* ---------------------------------------------------------------- effective addresses */

void H16::fault(uint8_t vector, uint8_t access, uint32_t at)
{
	abort_vector = vector;
	abort_access = access;
	abort_pc = at;
	std::longjmp(abort_jmp, 1);
}

H16::Operand H16::decode_ea(uint8_t ea, int sz, int bank, bool &abit)
{
	auto disp = [this](int sd) -> uint32_t
	{
		switch (sd)
		{
		case 1: return uint32_t(int32_t(int8_t(fetch8())));
		case 2: return uint32_t(int32_t(int16_t(fetch16())));
		case 3: return fetch32();
		default: return 0;
		}
	};

	Operand op;
	op.reg = nullptr;
	op.value = 0;
	const int extra = sz == 2 ? 3 : 0;
	ea &= 0x7f;
	if (ea < 0x40)
	{
		op.type = Operand::MEM;
		const uint32_t base = bank_reg(bank, ea & 0x0f);
		op.value = base + disp(ea >> 4);
		static const uint8_t cyc[4] = { 6, 9, 12, 17 };
		icount -= cyc[ea >> 4] + extra;
	}
	else if (ea < 0x50)
	{
		op.type = Operand::REG;
		op.reg = &bank_reg(bank, ea & 0x0f);
		icount -= 1;
	}
	else if (ea < 0x70)
	{
		op.type = Operand::MEM;
		const int n = ea & 0x0f;
		uint32_t &r = bank_reg(bank, n);
		const uint32_t step = (sz == 0 && n == 15) ? 2 : (1u << sz);
		if (bit(ea, 5))
		{
			r -= step;
			op.value = r;
		}
		else
		{
			op.value = r;
			r += step;
		}
		icount -= 6 + extra;
	}
	else
		switch (ea)
		{
		case 0x70: case 0x74:
		{
			if (!ring_mode())
				bank_mode_violation();
			const uint8_t next = fetch8();
			abit = bit(next, 7);
			icount -= 2;
			return decode_ea(next, sz, ea == 0x70 ? 1 : 2, abit);
		}

		case 0x71: case 0x72: case 0x73:
			op.type = Operand::IMM;
			op.value = fetch_sz(ea - 0x71);
			icount -= ea == 0x71 ? 3 : ea == 0x72 ? 7 : 12;
			break;

		case 0x75: case 0x76: case 0x77:
			op.type = Operand::MEM;
			op.value = fetch_sz(ea - 0x75);
			icount -= (ea == 0x75 ? 7 : ea == 0x76 ? 10 : 15) + extra;
			break;

		case 0x78: case 0x79: case 0x7a: case 0x7b:
		{
			const uint8_t xb = fetch8();
			op.type = Operand::MEM;
			const uint32_t index = bank_reg(bank, xb & 0x0f) << bits(xb, 4, 2);
			op.value = index + disp(ea & 3);
			static const uint8_t cyc[4] = { 7, 10, 13, 18 };
			icount -= cyc[ea & 3] + extra;
			break;
		}

		case 0x7c:
		{
			const uint8_t xb1 = fetch8();
			if (bit(xb1, 7))
				illegal();
			const uint8_t xb2 = fetch8();
			op.type = Operand::MEM;
			const uint32_t base = bank_reg(bank, xb1 & 0x0f);
			uint32_t index = greg(xb2 & 0x0f);
			if (!bit(xb1, 6))
				index = uint32_t(int32_t(int16_t(index)));
			op.value = base + (index << bits(xb2, 4, 2)) + disp(bits(xb1, 4, 2));
			static const uint8_t cyc[4] = { 10, 13, 16, 21 };
			icount -= cyc[bits(xb1, 4, 2)] + (bit(xb1, 6) ? 0 : 1) + extra;
			break;
		}

		case 0x7d:
		{
			const uint8_t xb1 = fetch8();
			op.type = Operand::MEM;
			if (xb1 < 0x80)
			{
				const uint8_t xb2 = fetch8();
				uint32_t index = bank_reg(bank, xb2 & 0x0f);
				if (!bit(xb1, 6))
					index = uint32_t(int32_t(int16_t(index)));
				const uint32_t d = disp(bits(xb1, 4, 2));
				op.value = pc + (index << bits(xb2, 4, 2)) + d;
				static const uint8_t cyc[4] = { 10, 13, 16, 21 };
				icount -= cyc[bits(xb1, 4, 2)] + (bit(xb1, 6) ? 0 : 1) + extra;
			}
			else if (xb1 < 0xc0)
			{
				const uint32_t d = disp(bits(xb1, 4, 2));
				op.value = pc + d;
				static const uint8_t cyc[4] = { 7, 9, 12, 17 };
				icount -= cyc[bits(xb1, 4, 2)] + extra;
			}
			else
				illegal();
			break;
		}

		case 0x7e:
		{
			const uint8_t xb = fetch8();
			if ((xb & 0x50) != 0x50)
				illegal();
			const uint32_t ds1 = bit(xb, 5) ? fetch32() : uint32_t(int32_t(int8_t(fetch8())));
			const uint32_t ds2 = bit(xb, 7) ? fetch32() : uint32_t(int32_t(int8_t(fetch8())));
			op.type = Operand::MEM;
			op.value = read32(bank_reg(bank, xb & 0x0f) + ds1) + ds2;
			icount -= 21 + (bit(xb, 5) ? 8 : 0) + (bit(xb, 7) ? 8 : 0) + extra;
			break;
		}

		default:
			illegal();
		}
	return op;
}

H16::Operand H16::decode_dst(int sz, bool abit)
{
	if (abit)
	{
		Operand op;
		op.type = Operand::REG;
		op.reg = &greg(0);
		op.value = 0;
		return op;
	}
	return decode_ea(fetch8(), sz);
}

uint32_t H16::get_op(const Operand &op, int sz)
{
	switch (op.type)
	{
	case Operand::REG:
		return *op.reg & sz_mask(sz);
	case Operand::IMM:
		return op.value & sz_mask(sz);
	default:
		return read_sz(sz, op.value);
	}
}

void H16::set_op(const Operand &op, int sz, uint32_t data)
{
	switch (op.type)
	{
	case Operand::REG:
		*op.reg = (*op.reg & ~sz_mask(sz)) | (data & sz_mask(sz));
		break;
	case Operand::IMM:
		illegal();
	default:
		write_sz(sz, op.value, data);
		break;
	}
}

uint32_t H16::ea_address(const Operand &op)
{
	if (op.type != Operand::MEM)
		illegal();
	return op.value;
}

/* ---------------------------------------------------------------- flags */

void H16::set_nz(int sz, uint32_t r)
{
	r &= sz_mask(sz);
	sr &= ~0x000c;
	if (r == 0)
		sr |= 0x0004;
	if (r & sz_sign(sz))
		sr |= 0x0008;
}

uint32_t H16::do_add(int sz, uint32_t s, uint32_t d, uint32_t c, bool x)
{
	const uint32_t mask = sz_mask(sz), sign = sz_sign(sz);
	s &= mask;
	d &= mask;
	const uint64_t r64 = uint64_t(s) + d + c;
	const uint32_t r = uint32_t(r64) & mask;
	uint16_t f = sr & ~0x001b;
	if (r & sign)
		f |= 0x0008;
	if (~(s ^ d) & (s ^ r) & sign)
		f |= 0x0002;
	if ((r64 >> (8 << sz)) & 1)
		f |= 0x0011;
	if (r != 0)
		f &= ~0x0004;
	else if (!x)
		f |= 0x0004;
	sr = f;
	return r;
}

uint32_t H16::do_sub(int sz, uint32_t s, uint32_t d, uint32_t c, bool x, bool cmp)
{
	const uint32_t mask = sz_mask(sz), sign = sz_sign(sz);
	s &= mask;
	d &= mask;
	const uint64_t r64 = uint64_t(d) - s - c;
	const uint32_t r = uint32_t(r64) & mask;
	uint16_t f = sr & (cmp ? ~0x000f : ~0x001b);
	if (r & sign)
		f |= 0x0008;
	if ((s ^ d) & (d ^ r) & sign)
		f |= 0x0002;
	if ((r64 >> (8 << sz)) & 1)
		f |= cmp ? 0x0001 : 0x0011;
	if (r != 0)
		f &= ~0x0004;
	else if (!x)
		f |= 0x0004;
	sr = f;
	return r;
}

bool H16::condition(int cc) const
{
	const bool c = bit(sr, 0), v = bit(sr, 1), z = bit(sr, 2), n = bit(sr, 3);
	switch (cc & 15)
	{
	case 0: return true;
	case 1: return false;
	case 2: return !c && !z;
	case 3: return c || z;
	case 4: return !c;
	case 5: return c;
	case 6: return !z;
	case 7: return z;
	case 8: return !v;
	case 9: return v;
	case 10: return !n;
	case 11: return n;
	case 12: return n == v;
	case 13: return n != v;
	case 14: return !z && n == v;
	default: return z || n != v;
	}
}

/* ---------------------------------------------------------------- exceptions */

void H16::take_exception(uint8_t vector, uint32_t at)
{
	const uint16_t old_sr = sr;
	sr = (sr | 0x2000) & ~0x8000;
	ssp -= 4;
	write32(ssp, at & 0xffffff);
	ssp -= 2;
	write16(ssp, old_sr);
	pc = read32(ebr + (uint32_t(vector) << 2)) & 0xffffff;
	sleeping = false;
	icount -= 20;
}

void H16::take_bus_exception(uint8_t vector, uint32_t at, uint8_t access)
{
	const uint16_t old_sr = sr;
	sr = (sr | 0x2000) & ~0x8000;
	ssp -= 4;
	write32(ssp, at & 0xffffff);
	ssp -= 2;
	write16(ssp, old_sr);
	ssp -= 4;
	write32(ssp, 0);
	ssp -= 2;
	write16(ssp, access & 0x1f);
	pc = read32(ebr + (uint32_t(vector) << 2)) & 0xffffff;
	sleeping = false;
	icount -= 30;
}

void H16::check_interrupts()
{
	if (nmi_pending)
	{
		nmi_pending = false;
		opcr &= ~0x0001;
		take_exception(VEC_NMI, pc);
		sr = (sr & ~0x0700) | 0x1700;
		update_interrupts();
		return;
	}

	if (int_level == 0 || int_level <= bits(sr, 8, 3))
		return;

	const uint8_t level = int_level;
	uint8_t vector = int_vector;
	if (vector == VEC_IRQ0 || vector == VEC_IRQ1)
	{
		const bool irq0 = vector == VEC_IRQ0;
		if (bit(icr, irq0 ? 3 : 2))
			irq_latch &= ~(irq0 ? 1 : 2);
		if (bit(icr, irq0 ? 5 : 4) || (irq0 && bit(icr, 7)))
			vector = bus.iack ? bus.iack(bus.user, irq0 ? 6 : 5) : 0x0f;
	}
	take_exception(vector, pc);
	sr = (sr & ~0x0700) | 0x1000 | (level << 8);
	update_interrupts();
}

void H16::set_nmi(bool asserted)
{
	if (asserted)
		nmi_pending = true;
}

void H16::set_irq(int line, bool asserted)
{
	switch (line)
	{
	case H16_IRQ0:
	case H16_IRQ1:
	{
		const uint8_t b = uint8_t(1 << (line - H16_IRQ0));
		if (asserted && (irq_pins & b))
			irq_latch |= b;
		if (asserted)
			irq_pins &= ~b;
		else
			irq_pins |= b;
		update_interrupts();
		break;
	}
	case H16_DREQ0: case H16_DREQ1: case H16_DREQ2: case H16_DREQ3:
		if (asserted)
			dma_request(line - H16_DREQ0);
		break;
	default:
		break;
	}
}

void H16::dreq(int channel)
{
	dma_request(channel & 3);
}

/* ---------------------------------------------------------------- execution */

int H16::step()
{
	const uint64_t start = cycles;
	icount = STEP_BUDGET;
	if (setjmp(abort_jmp))
		finish(true);
	else
		iterate();
	icount = 0;
	return int(cycles - start);
}

int H16::run(int budget)
{
	const uint64_t start = cycles;
	icount += budget;
	if (setjmp(abort_jmp))
		finish(true);
	while (icount > 0)
		iterate();
	return int(cycles - start);
}

void H16::iterate()
{
	if (reset_pending)
	{
		reset_pending = false;
		ssp = read32(ebr);
		pc = read32(ebr + 4) & 0xffffff;
		ppc = pc;
		icount -= 43;
		cycles += 43;
	}

	insn_before = icount;
	if (dma_requests)
		dma_service();

	if (sleeping)
	{
		check_interrupts();
		if (sleeping)
		{
			const int32_t skip = std::max<int32_t>(std::min<int32_t>(icount, int32_t(cycles_to_next_event())), 1);
			icount -= skip;
			advance_peripherals(uint32_t(skip));
			cycles += uint32_t(insn_before - icount);
			return;
		}
	}

	ppc = pc;
	insn_trace = bit(sr, 15);
	insn_inhibit = false;
	const uint32_t at = pc & 0xffffff;
	const uint8_t *p = read_page[at >> H16_PAGE_SHIFT];
	const uint8_t op = p ? p[at & ((1u << H16_PAGE_SHIFT) - 1)] : bus.fetch8 ? bus.fetch8(bus.user, at) : bus.read8(bus.user, at);
	insn_inhibit = op >= 0xf8 && op <= 0xfc;
	execute_one();
	instructions++;
	if (insn_trace)
		take_exception(VEC_TRACE, pc);
	finish(false);
}

void H16::finish(bool aborted)
{
	if (aborted)
	{
		instructions++;
		if (abort_vector == VEC_ACCESS_LEVEL)
			take_bus_exception(abort_vector, abort_pc, abort_access);
		else
			take_exception(abort_vector, abort_pc);
	}
	if (!insn_inhibit)
		check_interrupts();
	const int32_t used = insn_before - icount;
	if (used > 0)
		advance_peripherals(uint32_t(used));
	cycles += uint32_t(used);
}

void H16::execute_one()
{
	const uint8_t op = fetch8();
	const int sz = op & 3;

	switch (op)
	{
	case 0x00: case 0x01: case 0x02: case 0x04: case 0x05: case 0x06:
	case 0x08: case 0x09: case 0x0a: case 0x0c: case 0x0d: case 0x0e:
	case 0x40: case 0x41: case 0x42: case 0x44: case 0x45: case 0x46:
	case 0x48: case 0x49: case 0x4a: case 0x4c: case 0x4d: case 0x4e:
	case 0x50: case 0x51: case 0x52: case 0x54: case 0x55: case 0x56:
	case 0x80: case 0x81: case 0x82: case 0x84: case 0x85: case 0x86:
	case 0x88: case 0x89: case 0x8a:
		execute_two_operand(op);
		break;

	case 0x10: case 0x11: case 0x12: case 0x18: case 0x19: case 0x1a:
	case 0x1c: case 0x1d: case 0x1e:
	{
		const uint32_t imm = uint32_t(int32_t(int8_t(fetch8())));
		const Operand dst = decode_ea(fetch8(), sz);
		icount -= 5;
		switch (op >> 2)
		{
		case 0x04:
			set_op(dst, sz, do_add(sz, imm, get_op(dst, sz), 0, false));
			break;
		case 0x06:
			do_sub(sz, imm, get_op(dst, sz), 0, false, true);
			break;
		default:
			if (dst.type == Operand::IMM)
				illegal();
			set_op(dst, sz, imm);
			set_nz(sz, imm);
			sr &= ~0x0003;
			break;
		}
		break;
	}

	case 0x14: case 0x15: case 0x16:
	{
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type == Operand::IMM)
			illegal();
		icount -= 3;
		set_op(dst, sz, 0);
		sr = (sr & ~0x000f) | 0x0004;
		break;
	}

	case 0x20: case 0x21: case 0x22: case 0x24: case 0x25: case 0x26:
	case 0x28: case 0x29: case 0x2a: case 0x2c: case 0x2d: case 0x2e:
	{
		const uint8_t rr = fetch8();
		const uint32_t s = greg(rr >> 4) & sz_mask(sz);
		uint32_t &d = greg(rr & 15);
		const uint32_t m = sz_mask(sz);
		icount -= 5;
		switch (bits(op, 2, 2))
		{
		case 0: d = (d & ~m) | do_add(sz, s, d, 0, false); break;
		case 1: d = (d & ~m) | do_sub(sz, s, d, 0, false, false); break;
		case 2: do_sub(sz, s, d, 0, false, true); break;
		default:
			d = (d & ~m) | s;
			set_nz(sz, s);
			sr &= ~0x0003;
			break;
		}
		break;
	}

	case 0x30: case 0x31: case 0x32: case 0x34: case 0x35: case 0x36:
	case 0x38: case 0x39: case 0x3a: case 0x3c: case 0x3d: case 0x3e:
	{
		const uint8_t xb = fetch8();
		uint32_t imm = xb & 15;
		if (bit(op, 3))
			imm = uint32_t(int32_t(imm << 28) >> 28);
		uint32_t &d = greg(xb >> 4);
		const uint32_t m = sz_mask(sz);
		icount -= 4;
		switch (bits(op, 2, 2))
		{
		case 0: d = (d & ~m) | do_add(sz, imm, d, 0, false); break;
		case 1: d = (d & ~m) | do_sub(sz, imm, d, 0, false, false); break;
		case 2: do_sub(sz, imm, d, 0, false, true); break;
		default:
			d = (d & ~m) | (imm & m);
			set_nz(sz, imm);
			sr &= ~0x0003;
			break;
		}
		break;
	}

	case 0x58: case 0x59: case 0x5a:
	{
		const Operand dst = decode_ea(fetch8(), sz);
		icount -= 3;
		set_nz(sz, get_op(dst, sz));
		sr &= ~0x0003;
		break;
	}

	case 0x5c: case 0x5d: case 0x5e:
	{
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type == Operand::IMM)
			illegal();
		icount -= 5;
		const uint32_t r0 = greg(0) & sz_mask(sz);
		set_op(dst, sz, r0);
		set_nz(sz, r0);
		sr &= ~0x0003;
		break;
	}

	case 0x60: case 0x61: case 0x62: case 0x64: case 0x65: case 0x66:
	{
		const uint8_t xb = fetch8();
		const uint32_t count = bit(op, 2) ? (xb & 0x1f) : (greg(xb & 15) & 0xff);
		const Operand dst = decode_ea(fetch8(), sz);
		op_shift(sz, bits(xb, 5, 3), count, dst);
		break;
	}

	case 0x68: case 0x69: case 0x6a: case 0x6c: case 0x6d: case 0x6e:
	{
		const uint8_t xb = fetch8();
		const uint32_t bitno = bit(op, 2) ? (xb & 0x1f) : greg(xb & 15);
		const Operand dst = decode_ea(fetch8(), sz);
		op_bit(sz, bits(xb, 5, 2), bitno, dst);
		break;
	}

	case 0x70: case 0x71: case 0x72:
	{
		const uint8_t ea = fetch8();
		int bank = 0;
		uint8_t code = ea & 0x7f;
		while (code == 0x70 || code == 0x74)
		{
			if (!ring_mode())
				bank_mode_violation();
			bank = code == 0x70 ? 1 : 2;
			code = fetch8() & 0x7f;
		}
		const uint32_t size = 1u << sz;
		if (code >= 0x60 && code < 0x70)
		{
			const uint16_t rl = fetch16();
			uint32_t &r = bank_reg(bank, code & 15);
			uint32_t addr = r;
			int n = 0;
			for (int i = 15; i >= 0; i--)
				if (bit(rl, i))
				{
					addr -= size;
					write_sz(sz, addr, bank_reg(bank, i));
					n++;
				}
			r = addr;
			icount -= (sz == 2 ? 6 : 4) * n + 13;
		}
		else if (code >= 0x50 && code < 0x60)
		{
			const uint16_t rl = fetch16();
			uint32_t &r = bank_reg(bank, code & 15);
			uint32_t addr = r;
			int n = 0;
			for (int i = 0; i < 16; i++)
				if (bit(rl, i))
				{
					write_sz(sz, addr, bank_reg(bank, i));
					addr += size;
					n++;
				}
			r = addr;
			icount -= (sz == 2 ? 6 : 4) * n + 12;
		}
		else
		{
			bool dummy;
			const Operand dst = decode_ea(code, sz, bank, dummy);
			if (dst.type != Operand::MEM)
				illegal();
			const uint16_t rl = fetch16();
			uint32_t addr = dst.value;
			int n = 0;
			for (int i = 0; i < 16; i++)
				if (bit(rl, i))
				{
					write_sz(sz, addr, bank_reg(bank, i));
					addr += size;
					n++;
				}
			icount -= (sz == 2 ? 6 : 4) * n + 9;
		}
		break;
	}

	case 0x74: case 0x75: case 0x76:
	{
		const uint8_t ea = fetch8();
		int bank = 0;
		uint8_t code = ea & 0x7f;
		while (code == 0x70 || code == 0x74)
		{
			if (!ring_mode())
				bank_mode_violation();
			bank = code == 0x70 ? 1 : 2;
			code = fetch8() & 0x7f;
		}
		const uint32_t size = 1u << sz;
		const uint32_t m = sz_mask(sz);
		if (code >= 0x60 && code < 0x70)
		{
			const uint16_t rl = fetch16();
			uint32_t *rp = &bank_reg(bank, code & 15);
			uint32_t addr = *rp;
			int n = 0;
			for (int i = 15; i >= 0; i--)
				if (bit(rl, i))
				{
					addr -= size;
					uint32_t &d = bank_reg(bank, i);
					d = (d & ~m) | read_sz(sz, addr);
					n++;
				}
			*rp = addr;
			icount -= (sz == 2 ? 8 : 6) * n + 9;
		}
		else if (code >= 0x50 && code < 0x60)
		{
			const uint16_t rl = fetch16();
			uint32_t *rp = &bank_reg(bank, code & 15);
			uint32_t addr = *rp;
			int n = 0;
			for (int i = 0; i < 16; i++)
				if (bit(rl, i))
				{
					uint32_t &d = bank_reg(bank, i);
					d = (d & ~m) | read_sz(sz, addr);
					addr += size;
					n++;
				}
			if (!bit(rl, code & 15))
				*rp = addr;
			icount -= (sz == 2 ? 8 : 6) * n + 9;
		}
		else
		{
			bool dummy;
			const Operand src = decode_ea(code, sz, bank, dummy);
			if (src.type != Operand::MEM)
				illegal();
			const uint16_t rl = fetch16();
			uint32_t addr = src.value;
			int n = 0;
			for (int i = 0; i < 16; i++)
				if (bit(rl, i))
				{
					uint32_t &d = bank_reg(bank, i);
					d = (d & ~m) | read_sz(sz, addr);
					addr += size;
					n++;
				}
			icount -= (sz == 2 ? 8 : 6) * n + 8;
		}
		break;
	}

	case 0x78: case 0x79: case 0x7a:
	{
		const uint8_t eas = fetch8();
		if (bit(eas, 7))
			illegal();
		const Operand src = decode_ea(eas, sz);
		const uint32_t data = get_op(src, sz);
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type != Operand::MEM)
			illegal();
		const int n = 1 << sz;
		for (int i = n - 1; i >= 0; i--)
			write8(dst.value + 2 * i, uint8_t(data >> (8 * (n - 1 - i))));
		icount -= sz == 0 ? 12 : sz == 1 ? 25 : 43;
		break;
	}

	case 0x7c: case 0x7d: case 0x7e:
	{
		const uint8_t eas = fetch8();
		bool a = bit(eas, 7);
		const Operand src = decode_ea(eas, sz, 0, a);
		if (src.type != Operand::MEM)
			illegal();
		const int n = 1 << sz;
		uint32_t data = 0;
		for (int i = 0; i < n; i++)
			data = (data << 8) | read8(src.value + 2 * i);
		const Operand dst = decode_dst(sz, a);
		set_op(dst, sz, data);
		icount -= sz == 0 ? 14 : sz == 1 ? 23 : 46;
		break;
	}

	case 0x8c: case 0x8d: case 0x8e: case 0x9c: case 0x9d: case 0x9e:
	{
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type == Operand::IMM)
			illegal();
		icount -= 3;
		const bool x = bit(op, 4);
		set_op(dst, sz, do_sub(sz, get_op(dst, sz), 0, x ? bit(sr, 4) : 0, x, false));
		break;
	}

	case 0x90: case 0x91: case 0x92:
	{
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type == Operand::IMM)
			illegal();
		icount -= 3;
		const uint32_t r = ~get_op(dst, sz) & sz_mask(sz);
		set_op(dst, sz, r);
		set_nz(sz, r);
		sr &= ~0x0003;
		break;
	}

	case 0x94: case 0x95:
		op_string(op);
		break;

	case 0x98: case 0x99: case 0x9a:
	{
		const uint32_t d = fetch_sz(sz);
		pc += d;
		icount -= sz == 0 ? 10 : sz == 1 ? 14 : 19;
		break;
	}

	case 0x9b:
		pc = ea_address(decode_ea(fetch8(), 2));
		icount -= 10;
		break;

	case 0xa0: case 0xa1: case 0xa2: case 0xb0: case 0xb1: case 0xb2:
	{
		const uint32_t d = fetch_sz(sz);
		if (bit(sr, 2) != bit(op, 4))
		{
			pc += d;
			icount -= sz == 0 ? 12 : sz == 1 ? 15 : 20;
		}
		else
			icount -= sz == 0 ? 4 : sz == 1 ? 5 : 7;
		break;
	}

	case 0xa3: case 0xa7: case 0xaf:
		op_decimal(op);
		break;

	case 0xa4: case 0xa5: case 0xa6:
	{
		const uint8_t xb = fetch8();
		const uint32_t d = fetch_sz(sz);
		if (condition(xb & 15))
		{
			pc += d;
			icount -= sz == 0 ? 12 : sz == 1 ? 15 : 20;
		}
		else
			icount -= sz == 0 ? 4 : sz == 1 ? 5 : 7;
		break;
	}

	case 0xa8: case 0xa9: case 0xaa:
	{
		const uint32_t d = fetch_sz(sz);
		push32(pc);
		pc += d;
		icount -= sz == 0 ? 10 : sz == 1 ? 14 : 18;
		break;
	}

	case 0xab:
	{
		const uint32_t target = ea_address(decode_ea(fetch8(), 2));
		push32(pc);
		pc = target;
		icount -= 10;
		break;
	}

	case 0xac: case 0xad: case 0xae: case 0xbc: case 0xbd: case 0xbe:
	{
		uint32_t &r = greg(fetch8() & 15);
		icount -= 4;
		const bool sign = bit(op, 4);
		int rsz;
		switch (sz)
		{
		case 0: r = (r & 0xffff0000) | (sign ? uint16_t(int16_t(int8_t(r))) : (r & 0xff)); rsz = 1; break;
		case 1: r = sign ? uint32_t(int32_t(int16_t(r))) : (r & 0xffff); rsz = 2; break;
		default: r = sign ? uint32_t(int32_t(int8_t(r))) : (r & 0xff); rsz = 2; break;
		}
		set_nz(rsz, r);
		sr &= ~0x0003;
		if (!sign)
			sr &= ~0x0008;
		break;
	}

	case 0xb3:
	{
		const uint8_t rr = fetch8();
		std::swap(greg(rr >> 4), greg(rr & 15));
		icount -= 6;
		break;
	}

	case 0xb4: case 0xb5: case 0xb6:
	{
		const uint8_t xb = fetch8();
		const uint32_t d = fetch_sz(sz);
		if (condition(xb & 15))
			icount -= sz == 0 ? 5 : sz == 1 ? 6 : 8;
		else
		{
			uint32_t &r = greg(xb >> 4);
			r = (r & 0xffff0000) | ((r - 1) & 0xffff);
			if ((r & 0xffff) != 0xffff)
			{
				pc += d;
				icount -= sz == 0 ? 11 : sz == 1 ? 13 : 17;
			}
			else
				icount -= sz == 0 ? 7 : sz == 1 ? 8 : 10;
		}
		break;
	}

	case 0xb7:
	{
		const uint8_t xb = fetch8();
		const Operand dst = decode_ea(fetch8(), 0);
		if (dst.type == Operand::IMM)
			illegal();
		set_op(dst, 0, condition(xb & 15) ? 0xff : 0x00);
		icount -= 5;
		break;
	}

	case 0xb8: case 0xb9: case 0xba:
	{
		const uint32_t d = fetch_sz(sz);
		pc = pop32() & 0xffffff;
		greg(15) += d;
		icount -= sz == 0 ? 15 : sz == 1 ? 19 : 22;
		break;
	}

	case 0xbb:
		pc = pop32() & 0xffffff;
		icount -= 14;
		break;

	case 0xbf:
	{
		const uint8_t eas = fetch8();
		bool a = bit(eas, 7);
		const uint32_t addr = ea_address(decode_ea(eas, 2, 0, a));
		const Operand dst = decode_dst(2, a);
		set_op(dst, 2, addr);
		icount -= 4;
		break;
	}

	case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
		fault(VEC_UNIMPL_C0, 0, ppc);
	case 0xc8: case 0xc9: case 0xca: case 0xcb: case 0xcc: case 0xcd: case 0xce: case 0xcf:
		fault(VEC_UNIMPL_C8, 0, ppc);

	case 0xd0: case 0xd1: case 0xd2:
	{
		const int n = fetch8() & 15;
		const uint32_t d = fetch_sz(sz);
		push32(greg(n));
		greg(n) = greg(15);
		greg(15) += d;
		icount -= sz == 0 ? 10 : sz == 1 ? 12 : 18;
		break;
	}

	case 0xd3:
	{
		const int n = fetch8() & 15;
		greg(15) = greg(n);
		const uint32_t data = pop32();
		greg(n) = data;
		icount -= 11;
		break;
	}

	case 0xd4: case 0xd5: case 0xd6: case 0xd7:
		op_bitfield(op);
		break;

	case 0xe0: case 0xe1:
	{
		const int s = bit(op, 0) ? 2 : 1;
		const uint8_t eas = fetch8();
		if (bit(eas, 7))
			illegal();
		const Operand src = decode_ea(eas, s);
		const uint32_t data = get_op(src, s);
		const Operand dst = decode_ea(fetch8(), s);
		if (dst.type != Operand::MEM)
			illegal();
		const int n = 1 << s;
		for (int i = n - 1; i >= 0; i--)
			write8(dst.value + 2 * i, uint8_t(data >> (8 * (n - 1 - i))));
		icount -= s == 1 ? 10 : 17;
		break;
	}

	case 0xe2: case 0xe3:
	{
		const int s = bit(op, 0) ? 2 : 1;
		const uint8_t eas = fetch8();
		bool a = bit(eas, 7);
		const Operand src = decode_ea(eas, s, 0, a);
		if (src.type != Operand::MEM)
			illegal();
		const int n = 1 << s;
		uint32_t data = 0;
		for (int i = 0; i < n; i++)
			data = (data << 8) | read8(src.value + 2 * i);
		const Operand dst = decode_dst(s, a);
		set_op(dst, s, data);
		icount -= s == 1 ? 10 : 18;
		break;
	}

	case 0xe4: case 0xe5: case 0xe6: case 0xe7:
		op_cgbn(op);
		break;

	case 0xe8: case 0xe9:
		op_pgbn(op);
		break;

	case 0xea: case 0xeb:
	{
		const int s = bit(op, 0) ? 2 : 1;
		const Operand dst = decode_ea(fetch8(), s);
		if (dst.type == Operand::IMM)
			illegal();
		uint32_t v = get_op(dst, s);
		v = s == 1 ? uint16_t((v >> 8) | (v << 8)) : ((v >> 16) | (v << 16));
		set_op(dst, s, v);
		set_nz(s, v);
		sr &= ~0x0003;
		icount -= s == 1 ? 6 : 8;
		break;
	}

	case 0xec:
	{
		const Operand dst = decode_ea(fetch8(), 0);
		if (dst.type == Operand::IMM)
			illegal();
		const uint32_t v = get_op(dst, 0);
		set_nz(0, v);
		sr &= ~0x0003;
		set_op(dst, 0, v | 0x80);
		icount -= 7;
		break;
	}

	case 0xee: case 0xef:
		op_muldiv(op);
		break;

	case 0xf0:
		require_supervisor();
		icount -= 265;
		break;

	case 0xf1:
	{
		require_supervisor();
		const uint16_t nsr = read16(ssp);
		const uint32_t npc = read32(ssp + 2);
		ssp += 6;
		pc = npc & 0xffffff;
		set_sr(nsr);
		icount -= 19;
		break;
	}

	case 0xf2:
	{
		const uint8_t xb = fetch8();
		icount -= 6;
		take_exception(uint8_t(VEC_TRAPA + (xb & 15)), pc);
		break;
	}

	case 0xf3:
	{
		const uint8_t xb = fetch8();
		icount -= 3;
		if (condition(xb & 15))
			take_exception(VEC_TRAP, pc);
		break;
	}

	case 0xf4:
	{
		const uint16_t ccr = pop16();
		pc = pop32() & 0xffffff;
		sr = (sr & 0xb700) | (ccr & 0x001f);
		icount -= 17;
		break;
	}

	case 0xf5:
		require_supervisor();
		sleeping = true;
		icount -= 4;
		break;

	case 0xf8: case 0xf9: case 0xfa: case 0xfb: case 0xfc:
		op_cr(op);
		break;

	case 0xfd:
		op_icbn();
		break;
	case 0xfe:
		op_dcbn();
		break;

	case 0xff:
		icount -= 1;
		break;

	default:
		illegal_at(ppc);
	}
}

void H16::execute_two_operand(uint8_t op)
{
	const int sz = op & 3;
	const uint8_t eas = fetch8();
	bool a = bit(eas, 7);
	icount -= 4;

	switch (op >> 2)
	{
	case 0x00: case 0x01: case 0x15: case 0x14:
	{
		const Operand src = decode_ea(eas, sz, 0, a);
		const uint32_t s = get_op(src, sz);
		const Operand dst = decode_dst(sz, a);
		if (dst.type == Operand::IMM)
			illegal();
		const uint32_t d = get_op(dst, sz);
		uint32_t r;
		switch (op >> 2)
		{
		case 0x00: r = do_add(sz, s, d, 0, false); break;
		case 0x01: r = do_sub(sz, s, d, 0, false, false); break;
		case 0x14: r = do_add(sz, s, d, bit(sr, 4), true); break;
		default: r = do_sub(sz, s, d, bit(sr, 4), true, false); break;
		}
		set_op(dst, sz, r);
		break;
	}

	case 0x02:
	{
		const Operand src = decode_ea(eas, sz, 0, a);
		const uint32_t s = get_op(src, sz);
		const Operand dst = decode_dst(sz, a);
		do_sub(sz, s, get_op(dst, sz), 0, false, true);
		break;
	}

	case 0x03:
	{
		const Operand src = decode_ea(eas, sz, 0, a);
		const uint32_t s = get_op(src, sz);
		const Operand dst = decode_dst(sz, a);
		if (dst.type == Operand::IMM)
			illegal();
		set_op(dst, sz, s);
		set_nz(sz, s);
		sr &= ~0x0003;
		break;
	}

	case 0x10: case 0x11: case 0x12: case 0x13:
	{
		const Operand src = decode_ea(eas, sz, 0, a);
		const uint32_t s = sext(sz, get_op(src, sz));
		const Operand dst = decode_dst(2, a);
		const int kind = (op >> 2) & 3;
		if (kind != 2 && dst.type == Operand::IMM)
			illegal();
		switch (kind)
		{
		case 0: set_op(dst, 2, get_op(dst, 2) + s); break;
		case 1: set_op(dst, 2, get_op(dst, 2) - s); break;
		case 2: do_sub(2, s, get_op(dst, 2), 0, false, true); break;
		default: set_op(dst, 2, s); break;
		}
		break;
	}

	default:
	{
		const Operand src = decode_ea(eas, sz, 0, a);
		const uint32_t s = get_op(src, sz);
		const Operand dst = decode_dst(sz, a);
		if (dst.type == Operand::IMM)
			illegal();
		const uint32_t d = get_op(dst, sz);
		const uint32_t r = (op >> 2) == 0x20 ? (d & s) : (op >> 2) == 0x21 ? (d ^ s) : (d | s);
		set_op(dst, sz, r);
		set_nz(sz, r);
		sr &= ~0x0003;
		break;
	}
	}
}

void H16::op_shift(int sz, int kind, uint32_t count, const Operand &dst)
{
	if (dst.type == Operand::IMM)
		illegal();
	const uint32_t mask = sz_mask(sz), sign = sz_sign(sz);
	uint32_t v = get_op(dst, sz);
	bool c = false, cx = bit(sr, 4), vflag = false;
	for (uint32_t i = 0; i < count; i++)
	{
		switch (kind)
		{
		case 0: c = v & 1; v = (v >> 1) | (v & sign); break;
		case 1: c = v & 1; v >>= 1; break;
		case 2: c = v & 1; v = (v >> 1) | (c ? sign : 0); break;
		case 3: c = v & 1; v = (v >> 1) | (cx ? sign : 0); cx = c; break;
		case 4: c = v & sign; v = (v << 1) & mask; if (bool(v & sign) != c) vflag = true; break;
		case 5: c = v & sign; v = (v << 1) & mask; break;
		case 6: c = v & sign; v = ((v << 1) & mask) | (c ? 1 : 0); break;
		default: c = v & sign; v = ((v << 1) & mask) | (cx ? 1 : 0); cx = c; break;
		}
	}
	set_op(dst, sz, v);
	set_nz(sz, v);
	sr &= ~0x0003;
	if (vflag)
		sr |= 0x0002;
	if (count == 0)
	{
		if (kind == 3 || kind == 7)
			sr |= bit(sr, 4);
	}
	else
	{
		if (c)
			sr |= 0x0001;
		if (kind != 2 && kind != 6)
			sr = (sr & ~0x0010) | (c ? 0x0010 : 0);
	}
	icount -= 4 + int32_t(std::min<uint32_t>(count, 15));
}

void H16::op_bit(int sz, int kind, uint32_t bitno, const Operand &dst)
{
	if (kind != 3 && dst.type == Operand::IMM)
		illegal();
	const uint32_t b = 1u << (bitno & ((8u << sz) - 1));
	const uint32_t v = get_op(dst, sz);
	sr = (sr & ~0x0004) | ((v & b) ? 0 : 0x0004);
	switch (kind)
	{
	case 0: set_op(dst, sz, v | b); break;
	case 1: set_op(dst, sz, v ^ b); break;
	case 2: set_op(dst, sz, v & ~b); break;
	default: break;
	}
	icount -= kind == 3 ? 7 : 8;
}

void H16::op_string(uint8_t op)
{
	const int sz = op & 1;
	const uint32_t step = 1u << sz;
	const uint8_t xb1 = fetch8();
	const int typ = bits(xb1, 4, 3);
	const bool compare = bit(xb1, 7);
	const bool move = (typ & 3) == 2 || (typ & 3) == 1;
	if (typ != 0 && typ != 4 && typ != 2 && typ != 5)
		illegal_at(pc - 1);
	const bool backward = bit(typ, 2);
	const uint8_t xb2 = fetch8();
	const uint8_t xb3 = compare ? fetch8() : 0;
	uint32_t &rc = greg(xb1 & 15);
	uint32_t &rs = greg(xb2 >> 4);
	uint32_t &rd = greg(xb2 & 15);
	const int cc = xb3 & 15;

	if ((rc & 0xffff) == 0)
	{
		icount -= 12;
		return;
	}

	bool found = false;
	while ((rc & 0xffff) != 0)
	{
		rc = (rc & 0xffff0000) | ((rc - 1) & 0xffff);
		if (!compare)
		{
			if (move)
			{
				if (backward)
				{
					rs -= step;
					rd -= step;
					write_sz(sz, rd, read_sz(sz, rs));
				}
				else
				{
					write_sz(sz, rd, read_sz(sz, rs));
					rs += step;
					rd += step;
				}
				icount -= 8;
			}
			else
			{
				if (backward)
				{
					rd -= step;
					write_sz(sz, rd, rs);
				}
				else
				{
					write_sz(sz, rd, rs);
					rd += step;
				}
				icount -= 4;
			}
		}
		else
		{
			uint32_t s, d;
			if (backward)
			{
				if (move)
				{
					rs -= step;
					s = read_sz(sz, rs);
				}
				else
					s = rs;
				rd -= step;
				d = read_sz(sz, rd);
			}
			else
			{
				s = move ? read_sz(sz, rs) : rs;
				d = read_sz(sz, rd);
				if (move)
					rs += step;
				rd += step;
			}
			const uint16_t saved = sr;
			do_sub(sz, s, d, 0, false, true);
			found = condition(cc);
			sr = saved;
			icount -= move ? 12 : 9;
			if (found)
				break;
		}

		if ((rc & 0xffff) != 0 && (icount <= 0 || interrupt_due()))
		{
			pc = ppc;
			return;
		}
	}

	if (compare)
	{
		greg(xb3 >> 4) = (greg(xb3 >> 4) & 0xffff0000) | (rc & 0xffff);
		sr = (sr & ~0x0004) | (found ? 0 : 0x0004);
	}
	icount -= 12;
}

void H16::op_bitfield(uint8_t op)
{
	const uint8_t rr = fetch8();
	if (op == 0xd7)
	{
		const uint8_t rr2 = fetch8();
		const uint8_t rr3 = fetch8();
		const uint32_t x = greg(rr >> 4) & 0xffff;
		const uint32_t pos = greg(rr & 15) & 15;
		uint32_t &ry = greg(rr2 >> 4);
		const uint32_t offset = greg(rr2 & 15);
		uint32_t &rs = greg(rr3 >> 4);
		uint32_t &rd = greg(rr3 & 15);
		while ((ry & 0xffff) != 0)
		{
			for (uint32_t i = 0; i < x; i++)
			{
				const uint8_t data = read8(rs + i);
				const uint32_t bitpos = pos + 8 * i;
				const uint32_t addr = rd + (bitpos >> 3);
				const int sh = bitpos & 7;
				const uint16_t hi = read8(addr);
				uint16_t w = uint16_t((hi << 8) | (sh ? read8(addr + 1) : 0));
				w = uint16_t((w & ~(0xff00 >> sh)) | ((data << 8) >> sh));
				write8(addr, uint8_t(w >> 8));
				if (sh)
					write8(addr + 1, uint8_t(w));
			}
			rs += x;
			rd += offset;
			ry = (ry & 0xffff0000) | ((ry - 1) & 0xffff);
			icount -= int32_t(14 + 13 * x);
			if ((ry & 0xffff) != 0 && (icount <= 0 || interrupt_due()))
			{
				pc = ppc;
				return;
			}
		}
		icount -= 12;
		return;
	}

	const uint32_t pos = greg(rr >> 4) & 31;
	uint32_t len = greg(rr & 15) & 15;
	if (len == 0)
		len = 16;
	const uint8_t eas = fetch8();
	const Operand src = decode_ea(eas, op == 0xd5 ? 1 : 2);
	if (src.type == Operand::IMM)
		illegal();
	const uint32_t s = get_op(src, op == 0xd5 ? 1 : 2);
	const Operand dst = decode_ea(fetch8(), op == 0xd5 ? 2 : 1);
	if (dst.type == Operand::IMM)
		illegal();

	const uint32_t fmask = (0xffffffffu << (32 - len)) >> pos;
	switch (op)
	{
	case 0xd4:
	{
		const uint32_t field = (s << pos) >> (32 - len);
		set_op(dst, 1, field);
		sr = (sr & ~0x000f) | (field == 0 ? 0x0004 : 0) | (bit(field, len - 1) ? 0x0008 : 0);
		icount -= 14;
		break;
	}

	case 0xd5:
	{
		const uint32_t d = get_op(dst, 2);
		const uint32_t ins = ((s << (32 - len)) >> pos) & fmask;
		set_op(dst, 2, (d & ~fmask) | ins);
		const uint32_t field = s & ((1u << len) - 1);
		sr = (sr & ~0x000f) | (field == 0 ? 0x0004 : 0) | (bit(field, len - 1) ? 0x0008 : 0);
		icount -= 23;
		break;
	}

	default:
	{
		const uint32_t field = s & fmask;
		uint32_t result;
		if (field == 0)
			result = pos + len + (pos + len > 32 ? 0 : 1);
		else
			result = uint32_t(std::countl_zero(field));
		set_op(dst, 1, result);
		sr = (sr & ~0x000f) | (field == 0 ? 0x0004 : 0) | ((field & (0x80000000u >> pos)) ? 0x0008 : 0);
		icount -= 20;
		break;
	}
	}
}

void H16::op_muldiv(uint8_t op)
{
	const uint8_t xb = fetch8();
	if ((xb & 0xa0) != 0)
		illegal();
	const bool word = bit(xb, 4);
	const bool is_unsigned = bit(xb, 6);
	const int ssz = word ? 1 : 0;
	const int dsz = word ? 2 : 1;
	const uint8_t eas = fetch8();
	bool a = bit(eas, 7);
	const Operand src = decode_ea(eas, ssz, 0, a);
	const uint32_t s = get_op(src, ssz);
	const Operand dst = decode_dst(dsz, a);
	if (dst.type == Operand::IMM)
		illegal();
	const uint32_t d = get_op(dst, dsz);

	if (op == 0xee)
	{
		uint32_t r;
		if (word)
			r = is_unsigned ? uint32_t(uint16_t(s)) * uint16_t(d) : uint32_t(int32_t(int16_t(s)) * int16_t(d));
		else
			r = is_unsigned ? uint16_t(uint8_t(s) * uint8_t(d)) : uint16_t(int16_t(int8_t(s)) * int8_t(d));
		set_op(dst, dsz, r);
		set_nz(dsz, r);
		sr &= ~0x0003;
		icount -= word ? 60 : 36;
		return;
	}

	if ((s & sz_mask(ssz)) == 0)
	{
		sr = (sr & ~0x000f) | 0x0004;
		icount -= 38;
		take_exception(VEC_ZERO_DIVIDE, pc);
		return;
	}

	icount -= word ? 75 : 55;
	if (is_unsigned)
	{
		const uint32_t divisor = s & sz_mask(ssz);
		const uint32_t q = d / divisor, r = d % divisor;
		if (q > sz_mask(ssz))
		{
			sr = (sr & ~0x0003) | 0x0002;
			return;
		}
		set_op(dst, dsz, (r << (8 << ssz)) | q);
		set_nz(ssz, q);
		sr &= ~0x0003;
	}
	else
	{
		const int32_t divisor = int32_t(sext(ssz, s));
		const int32_t dividend = int32_t(sext(dsz, d));
		const int64_t q = int64_t(dividend) / divisor;
		const int32_t r = int32_t(int64_t(dividend) % divisor);
		if (q < -int64_t(sz_sign(ssz)) || q > int64_t(sz_sign(ssz) - 1))
		{
			sr = (sr & ~0x0003) | 0x0002;
			return;
		}
		const uint32_t qm = uint32_t(q) & sz_mask(ssz);
		set_op(dst, dsz, ((uint32_t(r) & sz_mask(ssz)) << (8 << ssz)) | qm);
		set_nz(ssz, qm);
		sr &= ~0x0003;
	}
}

void H16::op_decimal(uint8_t op)
{
	uint32_t s = 0;
	Operand dst;
	if (op == 0xaf)
	{
		dst = decode_ea(fetch8(), 0);
		icount -= 4;
	}
	else
	{
		const uint8_t eas = fetch8();
		bool a = bit(eas, 7);
		const Operand src = decode_ea(eas, 0, 0, a);
		s = get_op(src, 0);
		dst = decode_dst(0, a);
		icount -= 5;
	}
	if (dst.type == Operand::IMM)
		illegal();
	const uint32_t d = get_op(dst, 0);
	const int x = bit(sr, 4);
	int lo, hi;
	bool carry;
	if (op == 0xa3)
	{
		lo = int(d & 15) + int(s & 15) + x;
		hi = int(d >> 4) + int(s >> 4);
		if (lo > 9)
		{
			lo -= 10;
			hi++;
		}
		carry = hi > 9;
		if (carry)
			hi -= 10;
	}
	else
	{
		const uint32_t minuend = op == 0xaf ? 0 : d;
		const uint32_t sub = op == 0xaf ? d : s;
		lo = int(minuend & 15) - int(sub & 15) - x;
		hi = int(minuend >> 4) - int(sub >> 4);
		if (lo < 0)
		{
			lo += 10;
			hi--;
		}
		carry = hi < 0;
		if (carry)
			hi += 10;
	}
	const uint32_t r = uint32_t(((hi & 15) << 4) | (lo & 15));
	set_op(dst, 0, r);
	uint16_t f = sr & ~0x001b;
	if (carry)
		f |= 0x0011;
	if (r & 0x80)
		f |= 0x0008;
	if (r != 0)
		f &= ~0x0004;
	sr = f;
}

void H16::op_cr(uint8_t op)
{
	const uint8_t cr = fetch8();
	if (bit(cr, 7))
		require_supervisor();
	const int sz = cr_size(cr);
	const bool known = cr == 0x01 || cr == 0x20 || cr == 0x40 || cr == 0x41 || cr == 0x80 || cr == 0x81
			|| cr == 0xa0 || cr == 0xc0 || cr == 0xc1 || cr == 0xc2 || cr == 0xc3;
	const bool ccr = cr == 0x20 || cr == 0xa0;

	if (op == 0xfc)
	{
		const Operand dst = decode_ea(fetch8(), sz);
		if (dst.type == Operand::IMM)
			illegal();
		set_op(dst, sz, known ? read_cr(cr) : 0);
		icount -= 7;
		return;
	}

	const Operand src = decode_ea(fetch8(), sz);
	const uint32_t s = get_op(src, sz);
	icount -= op == 0xfb ? 13 : 10;
	if (op == 0xfb)
	{
		if (known)
			write_cr(cr, s);
		return;
	}

	const uint32_t c = known ? read_cr(cr) : 0;
	uint32_t r;
	switch (op)
	{
	case 0xf8: r = c & s; break;
	case 0xf9: r = c | s; break;
	default: r = c ^ s; break;
	}
	r &= sz_mask(sz);
	if (known)
		write_cr(cr, r);
	if (!ccr)
	{
		set_nz(sz, r);
		sr &= ~0x0003;
	}
}

void H16::op_cgbn(uint8_t op)
{
	const uint8_t xb = fetch8();
	const uint16_t rl = bit(op, 0) ? fetch16() : 0;
	require_supervisor();
	const uint8_t value = bit(op, 1) ? xb : uint8_t(greg(xb & 15));
	const uint32_t old_base = global_base();
	ssp -= 2;
	write8(ssp, gbnr);
	gbnr = uint8_t((gbnr & ~global_bank_mask()) | (value & global_bank_mask()));
	const uint32_t new_base = global_base();
	int n = 0;
	for (int i = 0; i < 16; i++)
		if (bit(rl, i))
		{
			ram[new_base + i] = ram[old_base + i];
			n++;
		}
	icount -= rl ? 6 * n + 14 : 8;
}

void H16::op_pgbn(uint8_t op)
{
	const uint16_t rl = bit(op, 0) ? fetch16() : 0;
	require_supervisor();
	const uint32_t old_base = global_base();
	const uint8_t value = read8(ssp);
	ssp += 2;
	gbnr = value;
	const uint32_t new_base = global_base();
	int n = 0;
	for (int i = 0; i < 16; i++)
		if (bit(rl, i))
		{
			ram[new_base + i] = ram[old_base + i];
			n++;
		}
	icount -= rl ? 6 * n + 12 : 9;
}

void H16::op_icbn()
{
	if (!ring_mode())
		bank_mode_violation();
	cbnr++;
	if ((cbnr & 7) == (vbnr & 7u))
	{
		const uint32_t base = ring_base(cbnr);
		const uint32_t list = ram[base + 15];
		int n = 0;
		for (int i = 0; i < 15; i++)
			if (bit(list, i))
			{
				bsp -= 4;
				write32(bsp, ram[base + i]);
				n++;
			}
		bsp -= 4;
		write32(bsp, list);
		vbnr = uint8_t((vbnr & ~7) | ((vbnr + 1) & 7));
		icount -= 4 * (n + 1) + 12;
	}
	else
		icount -= 3;
}

void H16::op_dcbn()
{
	if (!ring_mode())
		bank_mode_violation();
	cbnr--;
	if ((cbnr & 7) == (vbnr & 7u) && cbnr != 0)
	{
		vbnr = uint8_t((vbnr & ~7) | ((vbnr - 1) & 7));
		const uint32_t base = ring_base(vbnr);
		const uint32_t list = read32(bsp);
		bsp += 4;
		ram[base + 15] = list;
		int n = 0;
		for (int i = 14; i >= 0; i--)
			if (bit(list, i))
			{
				ram[base + i] = read32(bsp);
				bsp += 4;
				n++;
			}
		icount -= 5 * (n + 1) + 16;
	}
	else
		icount -= 5;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	const H16 *c = static_cast<const H16 *>(user);
	for (const H16::Asci &a : c->asci)
		if (a.tx_bits > 16 || a.rx_bits > 16)
			return false;
	return true;
}

void H16::state(StateRegistry *reg)
{
	reg->after_load(state_restored, this);
	reg->array(1, ram);
	reg->var(2, pc);
	reg->var(3, ppc);
	reg->var(4, ssp);
	reg->var(5, bsp);
	reg->var(6, ebr);
	reg->var(7, rbr);
	reg->var(8, ibr);
	reg->var(9, cbnr);
	reg->var(10, sr);
	reg->var(11, bmr);
	reg->var(12, gbnr);
	reg->var(13, vbnr);
	reg->flag(14, sleeping);
	reg->flag(15, reset_pending);
	reg->flag(16, trace_pending);
	reg->var(17, last_access);
	reg->array(18, ipr);
	reg->var(19, icr);
	reg->var(20, irq_pins);
	reg->var(21, irq_latch);
	reg->flag(22, nmi_pending);
	reg->var(23, int_level);
	reg->var(24, int_vector);
	reg->array(25, abr);
	reg->var(26, pcr0);
	reg->var(27, mcr);
	reg->var(28, opcr);
	reg->var(29, dma_requests);
	reg->var(30, cycles);
	reg->var(31, icount);
	reg->var(32, instructions);
	reg->var(33, dma_cycles);
	reg->field(40, timer, 2, &timer[0].ucr);
	reg->field(41, timer, 2, &timer[0].ccra);
	reg->field(42, timer, 2, &timer[0].ccrb);
	reg->field(43, timer, 2, &timer[0].cntr);
	reg->field(44, timer, 2, &timer[0].str);
	reg->field(45, timer, 2, &timer[0].str_read);
	reg->field(46, timer, 2, &timer[0].prescale);
	reg->flag_field(47, timer, 2, &timer[0].output);
	reg->field(48, timer, 2, &timer[0].matches);
	for (int ch = 0; ch < 2; ch++)
	{
		Asci &a = asci[ch];
		const unsigned b = 60 + 40 * ch;
		reg->array(b, a.st);
		reg->array(b + 1, a.ie);
		reg->array(b + 2, a.md);
		reg->var(b + 3, a.ctl);
		reg->var(b + 4, a.tmc);
		reg->var(b + 5, a.rxs);
		reg->var(b + 6, a.txs);
		reg->var(b + 7, a.rx_buffer);
		reg->var(b + 8, a.tx_buffer);
		reg->flag(b + 9, a.tx_full);
		reg->flag(b + 10, a.tx_enabled);
		reg->flag(b + 11, a.rx_enabled);
		reg->var(b + 12, a.tx_shift);
		reg->var(b + 13, a.tx_bits);
		reg->flag(b + 14, a.tx_active);
		reg->var(b + 15, a.tx_mp);
		reg->var(b + 16, a.tx_clock);
		reg->var(b + 17, a.rx_shift);
		reg->var(b + 18, a.rx_bits);
		reg->var(b + 19, a.rx_state);
		reg->var(b + 20, a.rx_clock);
		reg->flag(b + 21, a.rxd);
		reg->flag(b + 22, a.cts);
		reg->flag(b + 23, a.dcd);
		reg->var(b + 24, a.mp_search);
	}
	reg->field(140, dmac, 4, &dmac[0].madr);
	reg->field(141, dmac, 4, &dmac[0].dadr);
	reg->field(142, dmac, 4, &dmac[0].etcr);
	reg->field(143, dmac, 4, &dmac[0].ntcr);
	reg->field(144, dmac, 4, &dmac[0].chcra);
	reg->field(145, dmac, 4, &dmac[0].chcrb);
	reg->flag_field(146, dmac, 4, &dmac[0].request);
	reg->flag_field(147, dmac, 4, &dmac[0].chcra_read);
	reg->flag_field(148, dmac, 4, &dmac[0].end_flag);
}

}
