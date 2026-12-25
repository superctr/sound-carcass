#include <algorithm>
#include <type_traits>
#include <cstring>
#include "cpu/sh2.h"
#include "core/state.h"
#include "cpu/sh2_jit.h"

namespace scemu::cpu
{

constexpr uint32_t SR_T = 0x00000001u;
constexpr uint32_t SR_S = 0x00000002u;
constexpr uint32_t SR_I = 0x000000f0u;
constexpr uint32_t SR_Q = 0x00000100u;
constexpr uint32_t SR_M = 0x00000200u;
constexpr uint32_t SR_MASK = 0x000003f3u;

constexpr int VEC_ILLEGAL = 4;
constexpr int VEC_NMI = 11;

static_assert(std::is_standard_layout_v<Sh2>, "the state addresses the fields in one class");
using namespace scemu::core;

enum
{
	IO_SCI0 = 0x1a0, IO_SCI1 = 0x1b0,
	IO_TSTR = 0x240, IO_TSYR = 0x241,
	IO_MTU0 = 0x260, IO_MTU1 = 0x280, IO_MTU2 = 0x2a0,
	IO_IPRA = 0x348, IO_ICR = 0x358, IO_ISR = 0x35a,
	IO_PADRL = 0x382, IO_PAIORL = 0x386, IO_PACRL1 = 0x38c, IO_PACRL2 = 0x38e,
	IO_PBDR = 0x390, IO_PBIOR = 0x394, IO_PBCR1 = 0x398, IO_PBCR2 = 0x39a,
	IO_PEDR = 0x3b0, IO_PFDR = 0x3b3, IO_PEIOR = 0x3b4, IO_PECR1 = 0x3b8, IO_PECR2 = 0x3ba,
	IO_ADDRA = 0x420, IO_ADCSR = 0x428, IO_ADCR = 0x429,
	IO_WDT = 0x610, IO_RSTCSR = 0x612,
	IO_BSC = 0x620,
	IO_DMAOR = 0x6b0, IO_DMA0 = 0x6c0, IO_DMA1 = 0x6d0,
	IO_CCR = 0x740
};

enum
{
	SSR_TDRE = 0x80, SSR_RDRF = 0x40, SSR_ORER = 0x20,
	SSR_FER = 0x10, SSR_PER = 0x08, SSR_TEND = 0x04,
	SSR_MPB = 0x02, SSR_MPBT = 0x01
};

enum
{
	SCR_TIE = 0x80, SCR_RIE = 0x40, SCR_TE = 0x20, SCR_RE = 0x10,
	SCR_MPIE = 0x08, SCR_TEIE = 0x04
};

enum
{
	CHCR_DE = 0x0001, CHCR_TE = 0x0002, CHCR_IE = 0x0004, CHCR_TM = 0x0020
};

static const int sci_vector[2][4] =
{
	{ 128, 129, 130, 131 },
	{ 132, 133, 134, 135 }
};

static const int mtu_vector[3][6] =
{
	{ 88, 89, 90, 91, 92, -1 },
	{ 96, 97, -1, -1, 100, 101 },
	{ 104, 105, -1, -1, 108, 109 }
};

static const int dma_vector[2] = { 72, 76 };

static void dma_check(Sh2 *cpu, int n);
static int dma_activate(Sh2 *cpu, int vector);

/* ------------------------------------------------------------------ */
/* memory                                                             */
/* ------------------------------------------------------------------ */

static int region_find(Sh2 *cpu, uint32_t addr, uint32_t len, uint8_t **ptr)
{
	int i;
	for (i = 0; i < cpu->region_count; i++)
	{
		const Sh2::Region *r = &cpu->regions[i];
		uint32_t off = addr - r->base;
		if (off < r->size && off + len <= r->size)
		{
			if (r->bypass)
				break;
			*ptr = r->data + off;
			return r->writable ? 1 : 2;
		}
	}
	*ptr = nullptr;
	return 0;
}

static inline void code_write(Sh2 *cpu, uint32_t addr)
{
	if (cpu->code_map && cpu->code_map[addr >> SH2_CODE_SHIFT])
		cpu->code_dirty = true;
}

/* the SH7709: P4 and area 1 hold the on-chip registers, everything else folds to 29 bits */
static bool sh3_onchip(uint32_t a) { return a >= 0xe0000000u || (a & 0x1c000000u) == 0x04000000u; }

/* the bytes an access reaches where they are plain memory, as the idle probe sees them */
static uint8_t *idle_plain(Sh2 *cpu, uint32_t addr, int width, bool write)
{
	uint8_t *p;
	addr &= ~(uint32_t)(width - 1);
	if (cpu->model == SH2_MODEL_SH7709)
	{
		if (sh3_onchip(addr))
			return nullptr;
		addr &= 0x1fffffffu;
	}
	else
	{
		addr &= cpu->amask;
		if (cpu->model == SH2_MODEL_SH7034 && addr - SH7034_IO_BASE < SH7034_IO_SIZE)
			return nullptr;
		if (addr >= SH2_IO_BASE)
			return addr >= SH2_RAM_BASE ? &cpu->ram[addr - SH2_RAM_BASE] : nullptr;
	}
	const int kind = region_find(cpu, addr, width, &p);
	return kind == 1 || (kind == 2 && !write) ? p : nullptr;
}

void Sh2::idle_access(uint32_t addr, int width, bool write)
{
	const uint8_t *p = idle_plain(this, addr, width, write);
	idle.access(p, width, p && (write || idle_plain(this, addr, width, true)));
}

bool Sh2::idle_peek16(uint32_t addr, uint16_t *op)
{
	const uint8_t *p = idle_plain(this, addr, 2, false);
	if (!p)
		return false;
	*op = (uint16_t)(p[0] << 8 | p[1]);
	return true;
}

size_t Sh2::idle_regs(uint32_t *out) const
{
	size_t n = 0;
	for (int i = 0; i < 16; i++)
		out[n++] = r[i];
	out[n++] = sr;
	out[n++] = gbr;
	out[n++] = vbr;
	out[n++] = mach;
	out[n++] = macl;
	out[n++] = pr;
	return n * sizeof(uint32_t);
}

bool Sh2::idle_visit(uint64_t now, core::IdleProbe::Turn *turn)
{
	uint32_t regs[40];
	const size_t size = idle_regs(regs);
	return idle.visit(pc, idle_last, regs, size, now, 0, turn);
}

core::IdleProbe::Check Sh2::idle_check(core::IdleProbe::Turn *turn)
{
	uint32_t regs[40];
	const size_t size = idle_regs(regs);
	return idle.check(regs, size, turn);
}

static uint8_t sh3_read8(Sh2 *cpu, uint32_t addr)
{
	uint8_t *p;
	if (sh3_onchip(addr))
		return sh7709_io_read(cpu, addr, 1);
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 1, &p))
		return *p;
	return cpu->bus.read8 ? cpu->bus.read8(cpu->bus.user, addr) : 0;
}

static uint16_t sh3_read16(Sh2 *cpu, uint32_t addr)
{
	uint8_t *p;
	addr &= ~1u;
	if (sh3_onchip(addr))
		return sh7709_io_read(cpu, addr, 2);
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 2, &p))
		return (p[0] << 8) | p[1];
	return cpu->bus.read16 ? cpu->bus.read16(cpu->bus.user, addr) : 0;
}

static uint32_t sh3_read32(Sh2 *cpu, uint32_t addr)
{
	uint8_t *p;
	addr &= ~3u;
	if (sh3_onchip(addr))
		return sh7709_io_read(cpu, addr, 4);
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 4, &p))
		return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
	if (cpu->bus.read32)
		return cpu->bus.read32(cpu->bus.user, addr);
	return ((uint32_t)sh3_read16(cpu, addr) << 16) | sh3_read16(cpu, addr + 2);
}

static void sh3_write8(Sh2 *cpu, uint32_t addr, uint8_t data)
{
	uint8_t *p;
	if (sh3_onchip(addr))
	{
		sh7709_io_write(cpu, addr, 1, data);
		return;
	}
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 1, &p) == 1)
	{
		code_write(cpu, addr);
		*p = data;
		return;
	}
	if (cpu->bus.write8)
		cpu->bus.write8(cpu->bus.user, addr, data);
}

static void sh3_write16(Sh2 *cpu, uint32_t addr, uint16_t data)
{
	uint8_t *p;
	addr &= ~1u;
	if (sh3_onchip(addr))
	{
		sh7709_io_write(cpu, addr, 2, data);
		return;
	}
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 2, &p) == 1)
	{
		code_write(cpu, addr);
		p[0] = data >> 8;
		p[1] = data;
		return;
	}
	if (cpu->bus.write16)
		cpu->bus.write16(cpu->bus.user, addr, data);
}

static void sh3_write32(Sh2 *cpu, uint32_t addr, uint32_t data)
{
	uint8_t *p;
	addr &= ~3u;
	if (sh3_onchip(addr))
	{
		sh7709_io_write(cpu, addr, 4, data);
		return;
	}
	addr &= 0x1fffffffu;
	if (region_find(cpu, addr, 4, &p) == 1)
	{
		code_write(cpu, addr);
		p[0] = data >> 24; p[1] = data >> 16;
		p[2] = data >> 8; p[3] = data;
		return;
	}
	if (cpu->bus.write32)
	{
		cpu->bus.write32(cpu->bus.user, addr, data);
		return;
	}
	sh3_write16(cpu, addr, data >> 16);
	sh3_write16(cpu, addr + 2, data);
}

uint8_t Sh2::mem_read8(uint32_t addr)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 1, false);
	if (model == SH2_MODEL_SH7709)
		return sh3_read8(this, addr);
	addr &= amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
		return (uint8_t)sh7034_io_read(this, addr - SH7034_IO_BASE, 1);
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			return io_read(addr, 1);
		if (addr >= SH2_RAM_BASE)
			return ram[addr - SH2_RAM_BASE];
		return 0;
	}
	bus_extra += data_states[0][(addr >> 24) & 7];
	if (region_find(this, addr, 1, &p))
		return *p;
	return bus.read8 ? bus.read8(bus.user, addr) : 0;
}

uint16_t Sh2::mem_read16(uint32_t addr)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 2, false);
	if (model == SH2_MODEL_SH7709)
		return sh3_read16(this, addr);
	addr &= ~1u & amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
		return (uint16_t)sh7034_io_read(this, addr - SH7034_IO_BASE, 2);
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			return io_read(addr, 2);
		if (addr >= SH2_RAM_BASE)
		{
			uint32_t o = addr - SH2_RAM_BASE;
			return (ram[o] << 8) | ram[o + 1];
		}
		return 0;
	}
	bus_extra += data_states[1][(addr >> 24) & 7];
	if (region_find(this, addr, 2, &p))
		return (p[0] << 8) | p[1];
	return bus.read16 ? bus.read16(bus.user, addr) : 0;
}

uint32_t Sh2::mem_read32(uint32_t addr)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 4, false);
	if (model == SH2_MODEL_SH7709)
		return sh3_read32(this, addr);
	addr &= ~3u & amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
		return sh7034_io_read(this, addr - SH7034_IO_BASE, 4);
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			return io_read(addr, 4);
		if (addr >= SH2_RAM_BASE)
		{
			uint32_t o = addr - SH2_RAM_BASE;
			return ((uint32_t)ram[o] << 24) | ((uint32_t)ram[o + 1] << 16)
				| ((uint32_t)ram[o + 2] << 8) | ram[o + 3];
		}
		return 0;
	}
	if (region_find(this, addr, 4, &p))
	{
		bus_extra += data_states[2][(addr >> 24) & 7];
		return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
	}
	if (bus.read32)
	{
		bus_extra += data_states[2][(addr >> 24) & 7];
		return bus.read32(bus.user, addr);
	}
	return ((uint32_t)mem_read16(addr) << 16) | mem_read16(addr + 2);
}

void Sh2::mem_write8(uint32_t addr, uint8_t data)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 1, true);
	if (model == SH2_MODEL_SH7709)
	{
		sh3_write8(this, addr, data);
		return;
	}
	addr &= amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
	{
		sh7034_io_write(this, addr - SH7034_IO_BASE, 1, data);
		return;
	}
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			io_write(addr, 1, data);
		else if (addr >= SH2_RAM_BASE)
			ram[addr - SH2_RAM_BASE] = data;
		return;
	}
	bus_extra += data_states[0][(addr >> 24) & 7];
	switch (region_find(this, addr, 1, &p))
	{
	case 1: code_write(this, addr); *p = data; return;
	case 2: break;
	default: break;
	}
	if (bus.write8)
		bus.write8(bus.user, addr, data);
}

void Sh2::mem_write16(uint32_t addr, uint16_t data)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 2, true);
	if (model == SH2_MODEL_SH7709)
	{
		sh3_write16(this, addr, data);
		return;
	}
	addr &= ~1u & amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
	{
		sh7034_io_write(this, addr - SH7034_IO_BASE, 2, data);
		return;
	}
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			io_write(addr, 2, data);
		else if (addr >= SH2_RAM_BASE)
		{
			uint32_t o = addr - SH2_RAM_BASE;
			ram[o] = data >> 8;
			ram[o + 1] = data;
		}
		return;
	}
	bus_extra += data_states[1][(addr >> 24) & 7];
	switch (region_find(this, addr, 2, &p))
	{
	case 1: code_write(this, addr); p[0] = data >> 8; p[1] = data; return;
	case 2: break;
	default: break;
	}
	if (bus.write16)
		bus.write16(bus.user, addr, data);
}

void Sh2::mem_write32(uint32_t addr, uint32_t data)
{
	uint8_t *p;
	if (idle.on())
		idle_access(addr, 4, true);
	if (model == SH2_MODEL_SH7709)
	{
		sh3_write32(this, addr, data);
		return;
	}
	addr &= ~3u & amask;
	if (addr - SH7034_IO_BASE < SH7034_IO_SIZE && model == SH2_MODEL_SH7034)
	{
		sh7034_io_write(this, addr - SH7034_IO_BASE, 4, data);
		return;
	}
	if (addr >= SH2_IO_BASE)
	{
		if (addr < SH2_IO_END)
			io_write(addr, 4, data);
		else if (addr >= SH2_RAM_BASE)
		{
			uint32_t o = addr - SH2_RAM_BASE;
			ram[o] = data >> 24;
			ram[o + 1] = data >> 16;
			ram[o + 2] = data >> 8;
			ram[o + 3] = data;
		}
		return;
	}
	switch (region_find(this, addr, 4, &p))
	{
	case 1:
		bus_extra += data_states[2][(addr >> 24) & 7];
		code_write(this, addr);
		p[0] = data >> 24; p[1] = data >> 16;
		p[2] = data >> 8; p[3] = data;
		return;
	case 2: break;
	default: break;
	}
	if (bus.write32)
	{
		bus_extra += data_states[2][(addr >> 24) & 7];
		bus.write32(bus.user, addr, data);
		return;
	}
	mem_write16(addr, data >> 16);
	mem_write16(addr + 2, data);
}

/* ------------------------------------------------------------------ */
/* interrupt controller                                               */
/* ------------------------------------------------------------------ */

int Sh2::vector_level(int vector) const
{
	if (model == SH2_MODEL_SH7034)
		return sh7034_vector_level(this, vector);
	if (model == SH2_MODEL_SH7709)
		return 0;
	if (model)
		return sh7042_vector_level(this, vector);
	switch (vector)
	{
	case VEC_NMI: return 16;
	case 64: return (ipr[0] >> 12) & 15;
	case 65: return (ipr[0] >> 8) & 15;
	case 66: return (ipr[0] >> 4) & 15;
	case 67: return ipr[0] & 15;
	case 70: return (ipr[1] >> 4) & 15;
	case 71: return ipr[1] & 15;
	case 72: return (ipr[2] >> 12) & 15;
	case 76: return (ipr[2] >> 8) & 15;
	case 88: case 89: case 90: case 91: return (ipr[3] >> 12) & 15;
	case 92: return (ipr[3] >> 8) & 15;
	case 96: case 97: return (ipr[3] >> 4) & 15;
	case 100: case 101: return ipr[3] & 15;
	case 104: case 105: return (ipr[4] >> 12) & 15;
	case 108: case 109: return (ipr[4] >> 8) & 15;
	case 128: case 129: case 130: case 131: return (ipr[5] >> 4) & 15;
	case 132: case 133: case 134: case 135: return ipr[5] & 15;
	case 136: return (ipr[6] >> 12) & 15;
	case 144: return (ipr[6] >> 4) & 15;
	case 148: return ipr[6] & 15;
	case 152: case 153: return (ipr[7] >> 12) & 15;
	default: return 0;
	}
}

void Sh2::intc_clear(int vector)
{
	pending[vector >> 5] &= ~(1u << (vector & 31));
}

void Sh2::intc_raise(int vector)
{
	if (model == SH2_MODEL_SH7034 ? sh7034_dma_activate(this, vector)
		: model == SH2_MODEL_SH7709 ? 0
		: model ? sh7042_dma_activate(this, vector) : dma_activate(this, vector))
	{
		intc_clear(vector);
		return;
	}
	pending[vector >> 5] |= 1u << (vector & 31);
}

void Sh2::intc_set(int vector, bool state)
{
	if (state)
		intc_raise(vector);
	else
		intc_clear(vector);
}

void Sh2::irq_pins_update()
{
	uint32_t bits = 0;
	if (isr & (model ? 0xffu : 0xf3u))
	{
		int i;
		for (i = 0; i < 8; i++)
			if (isr & (1u << (7 - i)))
				bits |= 1u << i;
	}
	pending[2] = (pending[2] & ~0xffu) | bits;
}

int Sh2::irq_select(int *out_level)
{
	int mask = (sr & SR_I) >> 4;
	int best = -1, best_level = -1;
	int i, j;

	if (model == SH2_MODEL_SH7709)
		return sh7709_irq_select(this, out_level);
	irq_pins_update();
	if (nmi_pending)
	{
		*out_level = 16;
		return VEC_NMI;
	}
	if (!(pending[0] | pending[1] | pending[2]
		| pending[3] | pending[4]))
	{
		*out_level = -1;
		return -1;
	}
	for (i = 0; i < 8; i++)
	{
		uint32_t p = pending[i];
		while (p)
		{
			int b = 0;
			uint32_t bit;
			for (j = 0; j < 32; j++)
				if (p & (1u << j)) { b = j; break; }
			bit = 1u << b;
			p &= ~bit;
			{
				int vect = i * 32 + b;
				int level = vector_level(vect);
				if (level > mask && level > best_level)
				{
					best = vect;
					best_level = level;
				}
			}
		}
	}
	*out_level = best_level;
	return best;
}

void Sh2::exception(int vector, uint32_t ret_pc, int level)
{
	r[15] -= 4;
	mem_write32(r[15], sr);
	r[15] -= 4;
	mem_write32(r[15], ret_pc);
	if (level >= 0)
	{
		if (level > 15)
			sr |= SR_I;
		else
			sr = (sr & ~SR_I) | (uint32_t)(level << 4);
	}
	pc = mem_read32(vbr + (uint32_t)vector * 4);
	sleeping = false;
}

void Sh2::take_interrupt(int vector, int level)
{
	irq_hold = false;
	idle.stop();
	idle_resume = pc;
	if (model == SH2_MODEL_SH7709)
	{
		sh7709_take_interrupt(this, vector, level);
		return;
	}
	if (vector == VEC_NMI)
		nmi_pending = false;
	else
	{
		intc_clear(vector);
		if (vector >= 64 && vector < 72)
		{
			const int line = vector - 64;
			if ((icr >> (7 - line)) & 1)
				isr &= (uint16_t)~(1u << (7 - line));
		}
	}
	exception(vector, pc, level);
}

/* a pin changes while translated code holds cycles the peripherals have not seen */
static void jit_sync(Sh2 *cpu)
{
	const uint32_t p = cpu->jit_pending;
	if (p)
	{
		cpu->jit_pending = 0;
		if (!cpu->jit_ahead)
			cpu->cycles += p;
		cpu->peripherals_tick(p);
	}
	cpu->jit_resync = true;
}

void Sh2::pin_sync()
{
	jit_sync(this);
}

void Sh2::set_irq(int line, bool state)
{
	jit_sync(this);
	if (model == SH2_MODEL_SH7709)
	{
		if (line == SH2_NMI)
			sh7709_nmi_changed(this, state);
		else if (line >= 0 && line < 6)
			sh7709_irq_changed(this, line, state);
		return;
	}
	if (line == SH2_NMI)
	{
		if (nmi_line == state)
			return;
		nmi_line = state;
		if (state)
		{
			nmi_pending = true;
			if (model == SH2_MODEL_SH7034)
				sh7034_nmi(this);
			else if (model)
				sh7042_nmi(this);
		}
		return;
	}
	if (line < 0 || line > 7)
		return;
	{
		uint8_t mask = 1u << line;
		bool was = (irq_line & mask) != 0;
		bool edge = ((icr >> (7 - line)) & 1) != 0;
		if (state)
			irq_line |= mask;
		else
			irq_line &= ~mask;
		if (edge)
		{
			if (state && !was)
				isr |= 1u << (7 - line);
		}
		else
		{
			if (state)
				isr |= 1u << (7 - line);
			else
				isr &= (uint16_t)~(1u << (7 - line));
		}
		irq_pins_update();
	}
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                          */
/* ------------------------------------------------------------------ */

static uint16_t port_pins(Sh2 *cpu, int port)
{
	return cpu->bus.read_port ? cpu->bus.read_port(cpu->bus.user, port) : 0;
}

static void port_update(Sh2 *cpu, int port, uint16_t dr, uint16_t ior)
{
	uint16_t v = dr & ior;
	if (cpu->port_out[port] == v)
		return;
	cpu->port_out[port] = v;
	if (cpu->bus.write_port)
		cpu->bus.write_port(cpu->bus.user, port, v, ior);
}

/* ------------------------------------------------------------------ */
/* serial                                                             */
/* ------------------------------------------------------------------ */

static uint32_t sci_bit_cycles(Sh2 *cpu, int ch)
{
	const Sh2::Sci *s = &cpu->sci[ch];
	uint32_t div = (s->smr & 0x80) ? 4u : 32u;
	return div * (1u << (2 * (s->smr & 3))) * ((uint32_t)s->brr + 1);
}

static uint32_t sci_char_cycles(Sh2 *cpu, int ch)
{
	const Sh2::Sci *s = &cpu->sci[ch];
	uint32_t bits;
	if (s->smr & 0x80)
		bits = 8;
	else
	{
		bits = 1 + ((s->smr & 0x40) ? 7u : 8u);
		if ((s->smr & 0x24) == 0x20)
			bits++;
		bits += (s->smr & 0x08) ? 2u : 1u;
	}
	return bits * sci_bit_cycles(cpu, ch);
}

static void sci_int(Sh2 *cpu, int ch, int which, bool state)
{
	bool *flag;
	switch (which)
	{
	case 0: flag = &cpu->sci[ch].int_eri; break;
	case 1: flag = &cpu->sci[ch].int_rxi; break;
	case 2: flag = &cpu->sci[ch].int_txi; break;
	default: flag = &cpu->sci[ch].int_tei; break;
	}
	if (!state && !*flag)
		return;
	*flag = state;
	cpu->intc_set(cpu->model == SH2_MODEL_SH7034 ? 100 + 4 * ch + which : sci_vector[ch][which], state);
}

static void sci_ints(Sh2 *cpu, int ch)
{
	const Sh2::Sci *s = &cpu->sci[ch];
	sci_int(cpu, ch, 0, (s->scr & SCR_RIE) && (s->ssr & (SSR_ORER | SSR_FER | SSR_PER)));
	sci_int(cpu, ch, 1, (s->scr & SCR_RIE) && (s->ssr & SSR_RDRF));
	sci_int(cpu, ch, 2, (s->scr & SCR_TIE) && (s->ssr & SSR_TDRE));
	sci_int(cpu, ch, 3, (s->scr & SCR_TEIE) && (s->ssr & SSR_TEND));
}

static void sci_tx_start(Sh2 *cpu, int ch)
{
	Sh2::Sci *s = &cpu->sci[ch];
	if (!(s->scr & SCR_TE) || (s->ssr & SSR_TDRE) || s->tx_busy)
		return;
	s->tx_shift = s->tdr;
	s->tx_busy = true;
	s->tx_timer = sci_char_cycles(cpu, ch);
	s->ssr |= SSR_TDRE;
	sci_ints(cpu, ch);
}

void Sh2::sci_update(int ch, uint32_t elapsed)
{
	Sh2::Sci *s = &sci[ch];

	if (s->tx_busy)
	{
		if (s->tx_timer > elapsed)
		{
			s->tx_timer -= elapsed;
		}
		else
		{
			s->tx_timer = 0;
			s->tx_busy = false;
			if (bus.sci_tx)
				bus.sci_tx(bus.user, ch, s->tx_shift);
			if (!(s->ssr & SSR_TDRE))
			{
				sci_tx_start(this, ch);
			}
			else
			{
				s->ssr |= SSR_TEND;
				sci_ints(this, ch);
			}
		}
	}

	if (s->rx_pending && (s->scr & SCR_RE))
	{
		s->rx_pending = false;
		if (!(s->ssr & SSR_RDRF))
		{
			s->rdr = s->rx_byte;
			s->ssr |= SSR_RDRF;
		}
		else
		{
			s->ssr |= SSR_ORER;
		}
		sci_ints(this, ch);
	}
}

void Sh2::sci_dma_ack(int ch, bool receive)
{
	Sh2::Sci *s = &sci[ch];
	if (receive)
	{
		s->ssr &= ~SSR_RDRF;
		s->ssr_read &= s->ssr;
	}
	else if (s->ssr & SSR_TDRE)
	{
		s->ssr &= (uint8_t)~(SSR_TDRE | SSR_TEND);
		sci_tx_start(this, ch);
	}
	sci_ints(this, ch);
}

void Sh2::sci_rx(int channel, uint8_t byte)
{
	int ch = channel & 1;
	jit_sync(this);
	if (model == SH2_MODEL_SH7709)
	{
		sh7709_sci_rx(this, channel, byte);
		return;
	}
	sci[ch].rx_byte = byte;
	sci[ch].rx_pending = true;
}

/* ------------------------------------------------------------------ */
/* multifunction timer                                                */
/* ------------------------------------------------------------------ */

static int mtu_shift(const Sh2 *cpu, int n)
{
	static const signed char sh0[8] = { 0, 2, 4, 6, -1, -1, -1, -1 };
	static const signed char sh1[8] = { 0, 2, 4, 6, -1, -1, 8, -1 };
	static const signed char sh2s[8] = { 0, 2, 4, 6, -1, -1, -1, 10 };
	int sel = cpu->mtu[n].tcr & 7;
	if (n == 0) return sh0[sel];
	if (n == 1) return sh1[sel];
	return sh2s[sel];
}

static int mtu_clear_source(const Sh2 *cpu, int n)
{
	int c = (cpu->mtu[n].tcr >> 5) & (n == 0 ? 7 : 3);
	if (c == 1 || c == 2)
		return c - 1;
	if (n == 0 && (c == 5 || c == 6))
		return c - 3;
	return -1;
}

static int mtu_tgr_count(int n)
{
	return n == 0 ? 4 : 2;
}

static void mtu_flag(Sh2 *cpu, int n, int i)
{
	Sh2::MtuChannel *ch = &cpu->mtu[n];
	if (ch->tsr & (1u << i))
		return;
	ch->tsr |= 1u << i;
	if ((ch->tier & (1u << i)) && mtu_vector[n][i] >= 0)
		cpu->intc_raise(mtu_vector[n][i]);
}

static void mtu_step(Sh2 *cpu, int n)
{
	Sh2::MtuChannel *ch = &cpu->mtu[n];
	int clear = mtu_clear_source(cpu, n);
	int count = mtu_tgr_count(n);
	int i;

	ch->tcnt = ch->tcnt + 1;
	for (i = 0; i < count; i++)
		if (ch->tcnt == ch->tgr[i])
			mtu_flag(cpu, n, i);
	if (clear >= 0 && ch->tcnt == ch->tgr[clear])
	{
		ch->tcnt = 0;
		return;
	}
	if (ch->tcnt == 0)
	{
		if (!(ch->tsr & 0x10))
		{
			ch->tsr |= 0x10;
			if ((ch->tier & 0x10) && mtu_vector[n][4] >= 0)
				cpu->intc_raise(mtu_vector[n][4]);
		}
	}
}

static uint32_t mtu_steps_to_event(const Sh2::MtuChannel *ch, int n)
{
	uint32_t best = (uint16_t)(0 - ch->tcnt), d;
	int i;
	if (!best)
		best = 0x10000;
	for (i = 0; i < mtu_tgr_count(n); i++)
	{
		d = (uint16_t)(ch->tgr[i] - ch->tcnt);
		if (!d)
			d = 0x10000;
		if (d < best)
			best = d;
	}
	return best;
}

static void mtu_update(Sh2 *cpu, int n, uint32_t cycles)
{
	Sh2::MtuChannel *ch = &cpu->mtu[n];
	int shift;
	uint32_t steps;

	if (!ch->active)
		return;
	shift = mtu_shift(cpu, n);
	if (shift < 0)
		return;
	ch->prescale += cycles;
	steps = ch->prescale >> shift;
	ch->prescale &= (1u << shift) - 1;
	while (steps)
	{
		const uint32_t d = mtu_steps_to_event(ch, n);
		if (steps < d)
		{
			ch->tcnt = ch->tcnt + steps;
			return;
		}
		ch->tcnt = ch->tcnt + (d - 1);
		mtu_step(cpu, n);
		steps -= d;
	}
}

static bool mtu_quiet(const Sh2 *cpu, int n)
{
	uint8_t raises = cpu->mtu[n].tier & ~cpu->mtu[n].tsr;
	int i;
	for (i = 0; i < 6; i++)
		if (((raises >> i) & 1) && mtu_vector[n][i] >= 0)
			return false;
	return true;
}

/* ------------------------------------------------------------------ */
/* watchdog                                                           */
/* ------------------------------------------------------------------ */

static int wdt_shift(const Sh2 *cpu)
{
	static const uint8_t shifts[8] = { 1, 6, 7, 8, 9, 10, 12, 13 };
	return shifts[cpu->wtcsr & 7];
}

static void wdt_interrupt(Sh2 *cpu)
{
	bool state = (cpu->wtcsr & 0xc0) == 0x80;
	if (state == cpu->wdt_int)
		return;
	cpu->wdt_int = state;
	cpu->intc_set(cpu->model == SH2_MODEL_SH7034 ? 112 : 152, state);
}

void Sh2::wdt_update(uint32_t elapsed)
{
	int shift;
	uint32_t steps;

	if (!(wtcsr & 0x20))
		return;
	shift = wdt_shift(this);
	wdt_prescale += elapsed;
	steps = wdt_prescale >> shift;
	wdt_prescale &= (1u << shift) - 1;
	while (steps--)
	{
		wtcnt++;
		if (wtcnt == 0)
		{
			if (wtcsr & 0x40)
				rstcsr |= 0x80;
			else
				wtcsr |= 0x80;
			wdt_interrupt(this);
		}
	}
}

/* ------------------------------------------------------------------ */
/* A/D                                                                */
/* ------------------------------------------------------------------ */

static void adc_interrupt(Sh2 *cpu)
{
	bool state = (cpu->adcsr & 0xc0) == 0xc0;
	if (state == cpu->adc_int)
		return;
	cpu->adc_int = state;
	cpu->intc_set(136, state);
}

static uint32_t adc_conv_cycles(const Sh2 *cpu)
{
	uint32_t one = (cpu->adcsr & 0x08) ? 134u : 266u;
	uint32_t n = (cpu->adcsr & 0x10) ? (uint32_t)(cpu->adcsr & 3) + 1u : 1u;
	return one * n;
}

static uint16_t adc_sample(Sh2 *cpu, int channel)
{
	uint16_t v = cpu->bus.read_adc ? cpu->bus.read_adc(cpu->bus.user, channel) : 0;
	return (v & 0x3ff) << 6;
}

static void adc_update(Sh2 *cpu, uint32_t cycles)
{
	if (!cpu->adc_timer)
		return;
	if (cpu->adc_timer > cycles)
	{
		cpu->adc_timer -= cycles;
		return;
	}
	cpu->adc_timer = 0;
	{
		int last = cpu->adcsr & 3;
		if (cpu->adcsr & 0x10)
		{
			int c;
			for (c = 0; c <= last; c++)
				cpu->addr_[c] = adc_sample(cpu, c);
			cpu->adc_timer = adc_conv_cycles(cpu);
		}
		else
		{
			cpu->addr_[last] = adc_sample(cpu, last);
			cpu->adcsr &= ~0x20;
		}
		cpu->adcsr |= 0x80;
		adc_interrupt(cpu);
	}
}

/* ------------------------------------------------------------------ */
/* DMA                                                                */
/* ------------------------------------------------------------------ */

enum
{
	DMA_SRC_EXT_DUAL = 0,
	DMA_SRC_EXT_SINGLE,
	DMA_SRC_AUTO,
	DMA_SRC_ONCHIP,
	DMA_SRC_PROHIBITED
};

static int dma_source_type(uint32_t chcr)
{
	switch ((chcr >> 8) & 15)
	{
	case 0: return DMA_SRC_EXT_DUAL;
	case 2: case 3: return DMA_SRC_EXT_SINGLE;
	case 4: return DMA_SRC_AUTO;
	case 6: case 7: case 8:
	case 11: case 12: case 13:
	case 14: case 15: return DMA_SRC_ONCHIP;
	default: return DMA_SRC_PROHIBITED;
	}
}

static int dma_source_vector(uint32_t chcr)
{
	switch ((chcr >> 8) & 15)
	{
	case 6: return 88;
	case 7: return 96;
	case 8: return 104;
	case 11: return 136;
	case 12: return 130;
	case 13: return 129;
	case 14: return 134;
	case 15: return 133;
	default: return -1;
	}
}

static bool dma_allowed(const Sh2 *cpu)
{
	return (cpu->dmaor & 1) != 0 && (cpu->dmaor & 6) == 0;
}

static void dma_check(Sh2 *cpu, int n)
{
	Sh2::DmaChannel *d = &cpu->dma[n];
	uint32_t sm, dm, ts;

	if (!dma_allowed(cpu) || !(d->chcr & CHCR_DE) || (d->chcr & CHCR_TE))
	{
		d->active = false;
		d->timer = 0;
		return;
	}
	if (d->active)
		return;

	dm = (d->chcr >> 14) & 3;
	sm = (d->chcr >> 12) & 3;
	ts = (d->chcr >> 3) & 3;
	if (dm == 3 || sm == 3 || ts == 3)
		return;

	if (d->dmatcr == 0)
		d->count = 0x10000;
	else
		d->count = d->dmatcr;
	d->active = true;

	{
		uint32_t unit = 1u << ts;
		if (unit > 1)
		{
			d->sar &= ~(unit - 1);
			d->dar &= ~(unit - 1);
		}
	}

	if (dma_source_type(d->chcr) != DMA_SRC_ONCHIP || (d->chcr & CHCR_TM))
		d->timer = 2;
	else
		d->timer = 0;
}

static int dma_activate(Sh2 *cpu, int vector)
{
	int n;
	if (!dma_allowed(cpu))
		return 0;
	for (n = 0; n < 2; n++)
	{
		Sh2::DmaChannel *d = &cpu->dma[n];
		if (dma_source_type(d->chcr) != DMA_SRC_ONCHIP || dma_source_vector(d->chcr) != vector)
			continue;
		if (!d->active)
			dma_check(cpu, n);
		if (!d->active)
			continue;
		d->timer = 2;
		return 1;
	}
	return 0;
}

static void dma_transfer(Sh2 *cpu, int n)
{
	Sh2::DmaChannel *d = &cpu->dma[n];
	uint32_t unit = 1u << ((d->chcr >> 3) & 3);
	uint32_t sm = (d->chcr >> 12) & 3;
	uint32_t dm = (d->chcr >> 14) & 3;

	if (sm == 2) d->sar -= unit;
	if (dm == 2) d->dar -= unit;

	switch (unit)
	{
	case 1: cpu->mem_write8(d->dar, cpu->mem_read8(d->sar)); break;
	case 2: cpu->mem_write16(d->dar, cpu->mem_read16(d->sar)); break;
	default: cpu->mem_write32(d->dar, cpu->mem_read32(d->sar)); break;
	}

	if (sm == 1) d->sar += unit;
	if (dm == 1) d->dar += unit;

	d->count--;
	d->dmatcr = d->count & 0xffff;

	if (d->count == 0)
	{
		d->chcr |= CHCR_TE;
		d->active = false;
		d->timer = 0;
		if (d->chcr & CHCR_IE)
		{
			d->int_te = true;
			cpu->intc_raise(dma_vector[n]);
		}
		return;
	}
	if (dma_source_type(d->chcr) != DMA_SRC_ONCHIP || (d->chcr & CHCR_TM))
		d->timer = 2;
	else
		d->timer = 0;
}

static void dma_update(Sh2 *cpu, int n, uint32_t cycles)
{
	Sh2::DmaChannel *d = &cpu->dma[n];
	while (d->active && d->timer && cycles)
	{
		if (d->timer > cycles)
		{
			d->timer -= cycles;
			return;
		}
		cycles -= d->timer;
		d->timer = 0;
		if (!dma_allowed(cpu))
		{
			d->active = false;
			return;
		}
		dma_transfer(cpu, n);
	}
}

/* ------------------------------------------------------------------ */
/* the peripheral clock                                               */
/* ------------------------------------------------------------------ */

void Sh2::peripherals_tick(uint32_t elapsed)
{
	if (!elapsed)
		return;
	if (model == SH2_MODEL_SH7034)
	{
		sh7034_tick(this, elapsed);
		return;
	}
	if (model == SH2_MODEL_SH7709)
	{
		sh7709_tick(this, elapsed);
		return;
	}
	if (model)
	{
		sh7042_tick(this, elapsed);
		return;
	}
	if (mtu[0].active) mtu_update(this, 0, elapsed);
	if (mtu[1].active) mtu_update(this, 1, elapsed);
	if (mtu[2].active) mtu_update(this, 2, elapsed);
	if (wtcsr & 0x20) wdt_update(elapsed);
	if (adc_timer) adc_update(this, elapsed);
	if (dma[0].active) dma_update(this, 0, elapsed);
	if (dma[1].active) dma_update(this, 1, elapsed);
	if (sci[0].tx_busy || sci[0].rx_pending) sci_update(0, elapsed);
	if (sci[1].tx_busy || sci[1].rx_pending) sci_update(1, elapsed);
}

static uint32_t mtu_horizon(Sh2 *cpu, int n)
{
	Sh2::MtuChannel *ch = &cpu->mtu[n];
	int shift = mtu_shift(cpu, n);
	int clear, count, i;
	uint32_t best, d;

	if (!ch->active || shift < 0 || mtu_quiet(cpu, n))
		return UINT32_MAX;
	clear = mtu_clear_source(cpu, n);
	count = mtu_tgr_count(n);
	best = (uint16_t)(0 - ch->tcnt);
	if (!best) best = 0x10000;
	for (i = 0; i < count; i++)
	{
		d = (uint16_t)(ch->tgr[i] - ch->tcnt);
		if (!d) d = 0x10000;
		if (d < best) best = d;
	}
	if (clear >= 0)
	{
		d = (uint16_t)(ch->tgr[clear] - ch->tcnt);
		if (!d) d = 0x10000;
		if (d < best) best = d;
	}
	return (best << shift) - ch->prescale;
}

uint32_t Sh2::wdt_horizon()
{
	if (!(wtcsr & 0x20))
		return UINT32_MAX;
	return ((256u - wtcnt) << wdt_shift(this)) - wdt_prescale;
}

uint32_t Sh2::sci_horizon(int ch)
{
	Sh2::Sci *s = &sci[ch];
	if (s->rx_pending && (s->scr & SCR_RE))
		return 1;
	if (s->tx_busy)
		return s->tx_timer ? s->tx_timer : 1;
	return UINT32_MAX;
}

uint32_t Sh2::tick_horizon()
{
	uint32_t h, d;
	if (model == SH2_MODEL_SH7034)
		return sh7034_horizon(this);
	if (model == SH2_MODEL_SH7709)
		return sh7709_horizon(this);
	if (model)
		return sh7042_horizon(this);
	h = mtu_horizon(this, 0);
	d = mtu_horizon(this, 1); if (d < h) h = d;
	d = mtu_horizon(this, 2); if (d < h) h = d;
	d = wdt_horizon(); if (d < h) h = d;
	d = adc_timer ? adc_timer : UINT32_MAX; if (d < h) h = d;
	d = (dma[0].active && dma[0].timer) ? dma[0].timer : UINT32_MAX; if (d < h) h = d;
	d = (dma[1].active && dma[1].timer) ? dma[1].timer : UINT32_MAX; if (d < h) h = d;
	d = sci_horizon(0); if (d < h) h = d;
	d = sci_horizon(1); if (d < h) h = d;
	return h ? h : 1;
}

/* ------------------------------------------------------------------ */
/* the on-chip register block                                         */
/* ------------------------------------------------------------------ */

static const uint16_t mtu_base[3] = { IO_MTU0, IO_MTU1, IO_MTU2 };

static int mtu_decode(uint32_t off, int *reg)
{
	int n;
	for (n = 0; n < 3; n++)
	{
		uint32_t o = off - mtu_base[n];
		if (o < 0x10)
		{
			*reg = o;
			return n;
		}
	}
	return -1;
}

uint8_t Sh2::sci_read(int ch, int reg)
{
	Sh2::Sci *s = &sci[ch];
	switch (reg)
	{
	case 0: return s->smr;
	case 1: return s->brr;
	case 2: return s->scr;
	case 3: return s->tdr;
	case 4: s->ssr_read = s->ssr; return s->ssr;
	default: return s->rdr;
	}
}

void Sh2::sci_write(int ch, int reg, uint8_t data)
{
	Sh2::Sci *s = &sci[ch];
	switch (reg)
	{
	case 0: s->smr = data; break;
	case 1: s->brr = data; break;
	case 2:
		s->scr = data;
		if (!(data & SCR_TE))
			s->ssr |= SSR_TEND | SSR_TDRE;
		sci_ints(this, ch);
		break;
	case 3: s->tdr = data; break;
	case 4:
	{
		uint8_t old = s->ssr;
		uint8_t clearable = SSR_TDRE | SSR_RDRF | SSR_ORER | SSR_FER | SSR_PER;
		uint8_t cleared = clearable & s->ssr_read & (uint8_t)~data;
		uint8_t held = old & (uint8_t)~cleared & (uint8_t)~SSR_MPBT;
		s->ssr = held | (data & SSR_MPBT);
		s->ssr_read &= s->ssr;
		if ((old & SSR_TDRE) && !(s->ssr & SSR_TDRE))
		{
			s->ssr &= ~SSR_TEND;
			sci_tx_start(this, ch);
		}
		if (!(s->scr & SCR_TE))
			s->ssr |= SSR_TEND | SSR_TDRE;
		sci_ints(this, ch);
		break;
	}
	default: break;
	}
}

void Sh2::wdt_write16(uint16_t data)
{
	if ((data >> 8) == 0x5a)
	{
		wtcnt = data;
		wdt_prescale = 0;
	}
	else if ((data >> 8) == 0xa5)
	{
		wtcsr = (wtcsr & data & 0x80) | (data & 0x7f) | 0x18;
		if (!(wtcsr & 0x20))
		{
			wtcnt = 0;
			wdt_prescale = 0;
		}
		wdt_interrupt(this);
	}
}

void Sh2::wdt_reset_write16(uint16_t data)
{
	if ((data >> 8) == 0xa5)
	{
		if (!(data & 0x80))
			rstcsr &= ~0x80;
	}
	else if ((data >> 8) == 0x5a)
		rstcsr = (rstcsr & 0x80) | (data & 0x60) | 0x1f;
}

static int io_reg8(Sh2 *cpu, uint32_t off, uint8_t *out)
{
	int reg, n;

	if (off - IO_SCI0 < 6) { *out = cpu->sci_read(0, off - IO_SCI0); return 1; }
	if (off - IO_SCI1 < 6) { *out = cpu->sci_read(1, off - IO_SCI1); return 1; }
	if (off == IO_TSTR)
	{
		*out = cpu->mtu[0].active | (cpu->mtu[1].active << 1) | (cpu->mtu[2].active << 2);
		return 1;
	}
	if (off == IO_TSYR) { *out = cpu->tsyr & 7; return 1; }

	n = mtu_decode(off, &reg);
	if (n > 0 && reg >= 0x0c)
		n = -1;
	if (n >= 0)
	{
		Sh2::MtuChannel *ch = &cpu->mtu[n];
		switch (reg)
		{
		case 0: *out = n ? (ch->tcr & 0x7f) : ch->tcr; return 1;
		case 1: *out = (n ? (ch->tmdr & 0x0f) : ch->tmdr) | 0xc0; return 1;
		case 2: *out = ch->tiorh; return 1;
		case 3: *out = n ? 0 : ch->tiorl; return 1;
		case 4: *out = ch->tier | 0x40; return 1;
		case 5:
			*out = n == 0 ? ((ch->tsr & 0x1f) | 0xc0) : ((ch->tsr & 0xb3) | 0x40);
			return 1;
		default: return 0;
		}
	}

	if (off == IO_PFDR) { *out = port_pins(cpu, SH2_PORT_F); return 1; }
	if (off == IO_ADCSR) { *out = cpu->adcsr; return 1; }
	if (off == IO_ADCR) { *out = cpu->adcr; return 1; }
	if (off == IO_WDT) { *out = cpu->wtcsr; return 1; }
	if (off == IO_WDT + 1) { *out = cpu->wtcnt; return 1; }
	if (off == IO_RSTCSR + 1) { *out = cpu->rstcsr; return 1; }
	return 0;
}

static int io_wreg8(Sh2 *cpu, uint32_t off, uint8_t data)
{
	int reg, n;

	if (off - IO_SCI0 < 6) { cpu->sci_write(0, off - IO_SCI0, data); return 1; }
	if (off - IO_SCI1 < 6) { cpu->sci_write(1, off - IO_SCI1, data); return 1; }
	if (off == IO_TSTR)
	{
		cpu->mtu[0].active = (data & 1) != 0;
		cpu->mtu[1].active = (data & 2) != 0;
		cpu->mtu[2].active = (data & 4) != 0;
		return 1;
	}
	if (off == IO_TSYR) { cpu->tsyr = data; return 1; }

	n = mtu_decode(off, &reg);
	if (n > 0 && reg >= 0x0c)
		n = -1;
	if (n >= 0)
	{
		Sh2::MtuChannel *ch = &cpu->mtu[n];
		switch (reg)
		{
		case 0:
		{
			int shift;
			ch->tcr = data;
			shift = mtu_shift(cpu, n);
			ch->prescale = (shift >= 0) ? (ch->prescale & ((1u << shift) - 1)) : 0;
			return 1;
		}
		case 1: ch->tmdr = data; return 1;
		case 2: ch->tiorh = data; return 1;
		case 3: if (!n) ch->tiorl = data; return 1;
		case 4: ch->tier = data; return 1;
		case 5:
		{
			uint8_t mask = n == 0 ? 0x1f : 0x33;
			ch->tsr = (data & (uint8_t)~mask) | (ch->tsr & data & mask) | (ch->tsr & 0x80);
			return 1;
		}
		default: return 0;
		}
	}

	if (off == IO_ADCSR)
	{
		bool was = (cpu->adcsr & 0x20) != 0;
		cpu->adcsr = (cpu->adcsr & data & 0x80) | (data & 0x7f);
		adc_interrupt(cpu);
		if ((cpu->adcsr & 0x20) && !was)
			cpu->adc_timer = adc_conv_cycles(cpu);
		else if (!(cpu->adcsr & 0x20))
			cpu->adc_timer = 0;
		return 1;
	}
	if (off == IO_ADCR) { cpu->adcr = data | 0x7f; return 1; }
	if (off == IO_PFDR) return 1;
	return 0;
}

static int io_reg16(Sh2 *cpu, uint32_t off, uint16_t *out)
{
	static const uint16_t ipr_read[8] = { 0xffff, 0xff00, 0xffff, 0xffff, 0xff00, 0x00ff, 0xf0ff, 0xf000 };
	int reg, n;

	if (off - IO_IPRA < 16 && !(off & 1))
	{
		int i = (off - IO_IPRA) >> 1;
		*out = cpu->ipr[i] & ipr_read[i];
		return 1;
	}
	n = mtu_decode(off, &reg);
	if (n >= 0 && reg >= 6 && !(reg & 1) && !(n > 0 && reg >= 0x0c))
	{
		Sh2::MtuChannel *ch = &cpu->mtu[n];
		*out = (reg == 6) ? ch->tcnt : ch->tgr[(reg - 8) >> 1];
		return 1;
	}

	switch (off)
	{
	case IO_ICR:
		*out = (cpu->icr & 0x01f3)
			| ((cpu->nmi_line == ((cpu->icr & 0x0100) != 0)) ? 0x8000u : 0u);
		return 1;
	case IO_ISR: *out = cpu->isr & 0xf3; return 1;
	case IO_PADRL:
		*out = ((cpu->padr & cpu->paior) | (port_pins(cpu, SH2_PORT_A) & ~cpu->paior)) & 0x83ff;
		return 1;
	case IO_PAIORL: *out = cpu->paior; return 1;
	case IO_PACRL1: *out = cpu->pacr1; return 1;
	case IO_PACRL2: *out = cpu->pacr2; return 1;
	case IO_PBDR:
		*out = ((cpu->pbdr & cpu->pbior) | (port_pins(cpu, SH2_PORT_B) & ~cpu->pbior)) & 0x03ff;
		return 1;
	case IO_PBIOR: *out = cpu->pbior; return 1;
	case IO_PBCR1: *out = cpu->pbcr1; return 1;
	case IO_PBCR2: *out = cpu->pbcr2; return 1;
	case IO_PEDR:
		*out = (cpu->pedr & cpu->peior) | (port_pins(cpu, SH2_PORT_E) & ~cpu->peior);
		return 1;
	case IO_PEIOR: *out = cpu->peior; return 1;
	case IO_PECR1: *out = cpu->pecr1; return 1;
	case IO_PECR2: *out = cpu->pecr2; return 1;
	case IO_ADDRA: *out = cpu->addr_[0]; return 1;
	case IO_ADDRA + 2: *out = cpu->addr_[1]; return 1;
	case IO_ADDRA + 4: *out = cpu->addr_[2]; return 1;
	case IO_ADDRA + 6: *out = cpu->addr_[3]; return 1;
	case IO_BSC + 0: *out = (cpu->bcr1 & 0x010f) | 0x2000; return 1;
	case IO_BSC + 2: *out = cpu->bcr2; return 1;
	case IO_BSC + 4: *out = cpu->wcr1; return 1;
	case IO_BSC + 6: *out = cpu->wcr2 & 0x03ff; return 1;
	case IO_BSC + 10: *out = cpu->dcr & (uint16_t)~0x48u; return 1;
	case IO_BSC + 12: *out = cpu->rtcsr & 0x7f; return 1;
	case IO_BSC + 14: *out = cpu->rtcnt & 0xff; return 1;
	case IO_BSC + 16: *out = cpu->rtcor & 0xff; return 1;
	case IO_DMAOR: *out = cpu->dmaor & 7; return 1;
	case IO_CCR: *out = cpu->ccr & 0x1f; return 1;
	default: return 0;
	}
}

static int io_wreg16(Sh2 *cpu, uint32_t off, uint16_t data)
{
	int reg, n;

	if (off - IO_IPRA < 16 && !(off & 1))
	{
		cpu->ipr[(off - IO_IPRA) >> 1] = data;
		return 1;
	}
	n = mtu_decode(off, &reg);
	if (n >= 0 && reg >= 6 && !(reg & 1) && !(n > 0 && reg >= 0x0c))
	{
		Sh2::MtuChannel *ch = &cpu->mtu[n];
		if (reg == 6)
			ch->tcnt = data;
		else
			ch->tgr[(reg - 8) >> 1] = data;
		return 1;
	}

	switch (off)
	{
	case IO_ICR: cpu->icr = data; cpu->irq_pins_update(); return 1;
	case IO_ISR:
	{
		uint16_t old = cpu->isr;
		cpu->isr = (old & ~cpu->icr) | (old & data & cpu->icr);
		cpu->irq_pins_update();
		return 1;
	}
	case IO_PADRL: cpu->padr = data & 0x83ff; port_update(cpu, SH2_PORT_A, cpu->padr, cpu->paior); return 1;
	case IO_PAIORL: cpu->paior = data & 0x83ff; port_update(cpu, SH2_PORT_A, cpu->padr, cpu->paior); return 1;
	case IO_PACRL1: cpu->pacr1 = data & 0x400f; return 1;
	case IO_PACRL2: cpu->pacr2 = data & 0xfd75; return 1;
	case IO_PBDR: cpu->pbdr = data; port_update(cpu, SH2_PORT_B, cpu->pbdr, cpu->pbior); return 1;
	case IO_PBIOR: cpu->pbior = data & 0x03fc; port_update(cpu, SH2_PORT_B, cpu->pbdr, cpu->pbior); return 1;
	case IO_PBCR1: cpu->pbcr1 = data & 0x000f; return 1;
	case IO_PBCR2: cpu->pbcr2 = data & 0xfff5; return 1;
	case IO_PEDR: cpu->pedr = data; port_update(cpu, SH2_PORT_E, cpu->pedr, cpu->peior); return 1;
	case IO_PEIOR: cpu->peior = data; port_update(cpu, SH2_PORT_E, cpu->pedr, cpu->peior); return 1;
	case IO_PECR1: cpu->pecr1 = data & 0xf000; return 1;
	case IO_PECR2: cpu->pecr2 = data & 0x55ff; return 1;
	case IO_WDT: cpu->wdt_write16(data); return 1;
	case IO_RSTCSR: cpu->wdt_reset_write16(data); return 1;
	case IO_BSC + 0: cpu->bcr1 = data; return 1;
	case IO_BSC + 2: cpu->bcr2 = data; return 1;
	case IO_BSC + 4: cpu->wcr1 = data; return 1;
	case IO_BSC + 6: cpu->wcr2 = data; return 1;
	case IO_BSC + 10: cpu->dcr = data; return 1;
	case IO_BSC + 12: cpu->rtcsr = data; return 1;
	case IO_BSC + 14: cpu->rtcnt = data; return 1;
	case IO_BSC + 16: cpu->rtcor = data; return 1;
	case IO_DMAOR:
		cpu->dmaor = (data & (uint16_t)~6u) | (cpu->dmaor & data & 6u);
		dma_check(cpu, 0);
		dma_check(cpu, 1);
		return 1;
	case IO_CCR: cpu->ccr = data; return 1;
	case IO_ADDRA: case IO_ADDRA + 2: case IO_ADDRA + 4: case IO_ADDRA + 6:
		return 1;
	default: return 0;
	}
}

static int io_reg32(Sh2 *cpu, uint32_t off, uint32_t *out)
{
	int n;
	for (n = 0; n < 2; n++)
	{
		uint32_t base = n ? IO_DMA1 : IO_DMA0;
		if (off - base < 0x10 && !(off & 3))
		{
			const Sh2::DmaChannel *d = &cpu->dma[n];
			switch (off - base)
			{
			case 0: *out = d->sar; return 1;
			case 4: *out = d->dar; return 1;
			case 8: *out = d->dmatcr & 0xffffu; return 1;
			default: *out = d->chcr & 0x000bff7fu; return 1;
			}
		}
	}
	return 0;
}

static int io_wreg32(Sh2 *cpu, uint32_t off, uint32_t data)
{
	int n;
	for (n = 0; n < 2; n++)
	{
		uint32_t base = n ? IO_DMA1 : IO_DMA0;
		if (off - base < 0x10 && !(off & 3))
		{
			Sh2::DmaChannel *d = &cpu->dma[n];
			switch (off - base)
			{
			case 0: d->sar = data; return 1;
			case 4: d->dar = data; return 1;
			case 8: d->dmatcr = data & 0xffffu; return 1;
			default:
				d->chcr = data;
				if (!(data & CHCR_TE))
					d->int_te = false;
				dma_check(cpu, n);
				return 1;
			}
		}
	}
	return 0;
}

static uint8_t io_read8(Sh2 *cpu, uint32_t off)
{
	uint8_t b;
	uint16_t w;
	uint32_t l;
	if (io_reg8(cpu, off, &b))
		return b;
	if (io_reg16(cpu, off & ~1u, &w))
		return (off & 1) ? (uint8_t)w : (uint8_t)(w >> 8);
	if (io_reg32(cpu, off & ~3u, &l))
		return l >> (8 * (3 - (off & 3)));
	return 0;
}

static void io_write8(Sh2 *cpu, uint32_t off, uint8_t data)
{
	uint16_t w;
	uint32_t l;
	if (io_wreg8(cpu, off, data))
		return;
	if (io_reg16(cpu, off & ~1u, &w))
	{
		w = (off & 1) ? (uint16_t)((w & 0xff00) | data) : (uint16_t)((w & 0x00ff) | (data << 8));
		io_wreg16(cpu, off & ~1u, w);
		return;
	}
	if (io_reg32(cpu, off & ~3u, &l))
	{
		int s = 8 * (3 - (int)(off & 3));
		l = (l & ~(0xffu << s)) | ((uint32_t)data << s);
		io_wreg32(cpu, off & ~3u, l);
	}
}

static uint16_t io_read16(Sh2 *cpu, uint32_t off)
{
	uint16_t w;
	uint32_t l;
	if (io_reg16(cpu, off, &w))
		return w;
	if (io_reg32(cpu, off & ~3u, &l))
		return (off & 2) ? l : (l >> 16);
	return (io_read8(cpu, off) << 8) | io_read8(cpu, off + 1);
}

static void io_write16(Sh2 *cpu, uint32_t off, uint16_t data)
{
	uint32_t l;
	if (io_wreg16(cpu, off, data))
		return;
	if (io_reg32(cpu, off & ~3u, &l))
	{
		l = (off & 2) ? ((l & 0xffff0000u) | data) : ((l & 0x0000ffffu) | ((uint32_t)data << 16));
		io_wreg32(cpu, off & ~3u, l);
		return;
	}
	io_write8(cpu, off, data >> 8);
	io_write8(cpu, off + 1, data);
}

static uint32_t io_read32(Sh2 *cpu, uint32_t off)
{
	uint32_t l;
	if (io_reg32(cpu, off, &l))
		return l;
	return ((uint32_t)io_read16(cpu, off) << 16) | io_read16(cpu, off + 2);
}

static void io_write32(Sh2 *cpu, uint32_t off, uint32_t data)
{
	if (io_wreg32(cpu, off, data))
		return;
	io_write16(cpu, off, data >> 16);
	io_write16(cpu, off + 2, data);
}

uint32_t Sh2::io_read(uint32_t address, int width)
{
	uint32_t off = address - SH2_IO_BASE;
	if (model == SH2_MODEL_SH7709)
		return sh7709_io_read(this, address, width);
	if (model == SH2_MODEL_SH7034)
	{
		off = (address & amask) - SH7034_IO_BASE;
		return off < SH7034_IO_SIZE ? sh7034_io_read(this, off, width) : 0;
	}
	if (off >= 0x800)
		return 0;
	if (model)
		return sh7042_io_read(this, off, width);
	switch (width)
	{
	case 1: return io_read8(this, off);
	case 2: return io_read16(this, off);
	default: return io_read32(this, off);
	}
}

void Sh2::io_write(uint32_t address, int width, uint32_t data)
{
	uint32_t off = address - SH2_IO_BASE;
	if (model == SH2_MODEL_SH7709)
	{
		sh7709_io_write(this, address, width, data);
		return;
	}
	if (model == SH2_MODEL_SH7034)
	{
		off = (address & amask) - SH7034_IO_BASE;
		if (off < SH7034_IO_SIZE)
			sh7034_io_write(this, off, width, data);
		return;
	}
	if (off >= 0x800)
		return;
	if (model)
	{
		sh7042_io_write(this, off, width, data);
		return;
	}
	switch (width)
	{
	case 1: io_write8(this, off, data); break;
	case 2: io_write16(this, off, data); break;
	default: io_write32(this, off, data); break;
	}
}

/* ------------------------------------------------------------------ */
/* instruction execution                                              */
/* ------------------------------------------------------------------ */

static void branch(Sh2 *cpu, uint32_t target)
{
	cpu->delay_target = target;
	cpu->delay = true;
}

static int illegal(Sh2 *cpu)
{
	if (cpu->model == SH2_MODEL_SH7709)
	{
		sh7709_exception(cpu, 0x180, cpu->pc - 2);
		return 5;
	}
	cpu->r[15] -= 4;
	cpu->mem_write32(cpu->r[15], cpu->sr);
	cpu->r[15] -= 4;
	cpu->mem_write32(cpu->r[15], cpu->pc - 2);
	cpu->pc = cpu->mem_read32(cpu->vbr + VEC_ILLEGAL * 4);
	return 5;
}

void Sh2::mac_l(uint32_t a, uint32_t b)
{
	int64_t prod = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
	uint64_t sum = (((uint64_t)mach << 32) | macl) + (uint64_t)prod;

	if (sr & SR_S)
	{
		if (sum > 0x00007fffffffffffULL && sum < 0xffff800000000000ULL)
			sum = ((a ^ b) & 0x80000000u) ? 0xffff800000000000ULL : 0x00007fffffffffffULL;
	}
	mach = sum >> 32;
	macl = sum;
}

void Sh2::mac_w(uint16_t a, uint16_t b)
{
	int32_t prod = (int32_t)(int16_t)a * (int32_t)(int16_t)b;
	if (sr & SR_S)
	{
		int64_t sum = (int64_t)(int32_t)macl + prod;
		if (sum > 0x7fffffffLL)
		{
			macl = 0x7fffffffu;
			mach |= 1;
		}
		else if (sum < -0x80000000LL)
		{
			macl = 0x80000000u;
			mach |= 1;
		}
		else
		{
			macl = sum;
		}
	}
	else
	{
		int64_t mac = ((uint64_t)mach << 32) | macl;
		mac += prod;
		mach = (uint64_t)mac >> 32;
		macl = mac;
	}
}

void Sh2::div1(int m, int n)
{
	uint32_t old_q = sr & SR_Q;
	uint32_t tmp0;
	uint32_t q, mm;
	int tmp1;

	q = (r[n] & 0x80000000u) ? SR_Q : 0;
	r[n] = (r[n] << 1) | (sr & SR_T);
	mm = sr & SR_M;

	if (!old_q)
	{
		if (!mm)
		{
			tmp0 = r[n];
			r[n] -= r[m];
			tmp1 = r[n] > tmp0;
			q = q ? (tmp1 ? 0 : SR_Q) : (tmp1 ? SR_Q : 0);
		}
		else
		{
			tmp0 = r[n];
			r[n] += r[m];
			tmp1 = r[n] < tmp0;
			q = q ? (tmp1 ? SR_Q : 0) : (tmp1 ? 0 : SR_Q);
		}
	}
	else
	{
		if (!mm)
		{
			tmp0 = r[n];
			r[n] += r[m];
			tmp1 = r[n] < tmp0;
			q = q ? (tmp1 ? 0 : SR_Q) : (tmp1 ? SR_Q : 0);
		}
		else
		{
			tmp0 = r[n];
			r[n] -= r[m];
			tmp1 = r[n] > tmp0;
			q = q ? (tmp1 ? SR_Q : 0) : (tmp1 ? 0 : SR_Q);
		}
	}

	sr = (sr & ~(SR_Q | SR_T)) | q;
	if ((q != 0) == (mm != 0))
		sr |= SR_T;
}

static int exec_0000(Sh2 *cpu, uint16_t op)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;

	switch (op & 0x3f)
	{
	case 0x02: cpu->r[n] = cpu->sr; return 1;
	case 0x12: cpu->r[n] = cpu->gbr; return 1;
	case 0x22: cpu->r[n] = cpu->vbr; return 1;

	case 0x03: cpu->pr = cpu->pc + 2; branch(cpu, cpu->pc + 2 + cpu->r[n]); return 2;
	case 0x23: branch(cpu, cpu->pc + 2 + cpu->r[n]); return 2;

	case 0x04: case 0x14: case 0x24: case 0x34:
		cpu->mem_write8(cpu->r[n] + cpu->r[0], cpu->r[m]); return 1;
	case 0x05: case 0x15: case 0x25: case 0x35:
		cpu->mem_write16(cpu->r[n] + cpu->r[0], cpu->r[m]); return 1;
	case 0x06: case 0x16: case 0x26: case 0x36:
		cpu->mem_write32(cpu->r[n] + cpu->r[0], cpu->r[m]); return 1;
	case 0x07: case 0x17: case 0x27: case 0x37:
		cpu->macl = cpu->r[n] * cpu->r[m]; return 2;

	case 0x08: cpu->sr &= ~SR_T; return 1;
	case 0x18: cpu->sr |= SR_T; return 1;
	case 0x28: cpu->mach = cpu->macl = 0; return 1;

	case 0x09: return 1;
	case 0x19: cpu->sr &= ~(SR_M | SR_Q | SR_T); return 1;
	case 0x29: cpu->r[n] = cpu->sr & SR_T; return 1;

	case 0x0a: cpu->r[n] = cpu->mach; return 1;
	case 0x1a: cpu->r[n] = cpu->macl; return 1;
	case 0x2a: cpu->r[n] = cpu->pr; return 1;

	case 0x0b: branch(cpu, cpu->pr); return 2;
	case 0x1b: cpu->sleeping = true; return 3;
	case 0x2b:
	{
		uint32_t target = cpu->mem_read32(cpu->r[15]);
		cpu->r[15] += 4;
		cpu->sr = cpu->mem_read32(cpu->r[15]) & SR_MASK;
		cpu->r[15] += 4;
		branch(cpu, target);
		return 4;
	}

	case 0x0c: case 0x1c: case 0x2c: case 0x3c:
		cpu->r[n] = (uint32_t)(int8_t)cpu->mem_read8(cpu->r[m] + cpu->r[0]); return 1;
	case 0x0d: case 0x1d: case 0x2d: case 0x3d:
		cpu->r[n] = (uint32_t)(int16_t)cpu->mem_read16(cpu->r[m] + cpu->r[0]); return 1;
	case 0x0e: case 0x1e: case 0x2e: case 0x3e:
		cpu->r[n] = cpu->mem_read32(cpu->r[m] + cpu->r[0]); return 1;
	case 0x0f: case 0x1f: case 0x2f: case 0x3f:
	{
		uint32_t a, b;
		a = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4;
		b = cpu->mem_read32(cpu->r[m]); cpu->r[m] += 4;
		cpu->mac_l(a, b);
		return 3;
	}
	default: return illegal(cpu);
	}
}

static int exec_0100(Sh2 *cpu, uint16_t op)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;
	uint32_t v;

	switch (op & 0x3f)
	{
	case 0x00: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] >> 31); cpu->r[n] <<= 1; return 1;
	case 0x01: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] & 1); cpu->r[n] >>= 1; return 1;
	case 0x04:
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] >> 31);
		cpu->r[n] = (cpu->r[n] << 1) | (cpu->r[n] >> 31);
		return 1;
	case 0x05:
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] & 1);
		cpu->r[n] = (cpu->r[n] >> 1) | (cpu->r[n] << 31);
		return 1;
	case 0x20: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] >> 31); cpu->r[n] <<= 1; return 1;
	case 0x21:
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] & 1);
		cpu->r[n] = ((int32_t)cpu->r[n]) >> 1;
		return 1;
	case 0x24:
		v = cpu->sr & SR_T;
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] >> 31);
		cpu->r[n] = (cpu->r[n] << 1) | v;
		return 1;
	case 0x25:
		v = cpu->sr & SR_T;
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] & 1);
		cpu->r[n] = (cpu->r[n] >> 1) | (v << 31);
		return 1;
	case 0x08: cpu->r[n] <<= 2; return 1;
	case 0x09: cpu->r[n] >>= 2; return 1;
	case 0x18: cpu->r[n] <<= 8; return 1;
	case 0x19: cpu->r[n] >>= 8; return 1;
	case 0x28: cpu->r[n] <<= 16; return 1;
	case 0x29: cpu->r[n] >>= 16; return 1;

	case 0x10:
		cpu->r[n]--;
		cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] == 0);
		return 1;
	case 0x11:
		cpu->sr = (cpu->sr & ~SR_T) | ((int32_t)cpu->r[n] >= 0);
		return 1;
	case 0x15:
		cpu->sr = (cpu->sr & ~SR_T) | ((int32_t)cpu->r[n] > 0);
		return 1;

	case 0x02: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->mach); return 1;
	case 0x12: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->macl); return 1;
	case 0x22: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->pr); return 1;
	case 0x03: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->sr); return 2;
	case 0x13: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->gbr); return 2;
	case 0x23: cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->vbr); return 2;

	case 0x06: cpu->mach = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1;
	case 0x16: cpu->macl = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1;
	case 0x26: cpu->pr = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1;
	case 0x07: cpu->sr = cpu->mem_read32(cpu->r[n]) & SR_MASK; cpu->r[n] += 4; return 3;
	case 0x17: cpu->gbr = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 3;
	case 0x27: cpu->vbr = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 3;

	case 0x0a: cpu->mach = cpu->r[n]; return 1;
	case 0x1a: cpu->macl = cpu->r[n]; return 1;
	case 0x2a: cpu->pr = cpu->r[n]; return 1;
	case 0x0e: cpu->sr = cpu->r[n] & SR_MASK; return 1;
	case 0x1e: cpu->gbr = cpu->r[n]; return 1;
	case 0x2e: cpu->vbr = cpu->r[n]; return 1;

	case 0x0b: cpu->pr = cpu->pc + 2; branch(cpu, cpu->r[n]); return 2;
	case 0x2b: branch(cpu, cpu->r[n]); return 2;

	case 0x1b:
	{
		uint8_t b = cpu->mem_read8(cpu->r[n]);
		cpu->sr = (cpu->sr & ~SR_T) | (b == 0);
		cpu->mem_write8(cpu->r[n], b | 0x80);
		return 4;
	}

	case 0x0f: case 0x1f: case 0x2f: case 0x3f:
	{
		uint16_t a, b;
		a = cpu->mem_read16(cpu->r[n]); cpu->r[n] += 2;
		b = cpu->mem_read16(cpu->r[m]); cpu->r[m] += 2;
		cpu->mac_w(a, b);
		return 3;
	}
	default: return illegal(cpu);
	}
}

/* the registers an exception saves to, which the idle probe leaves out of a turn's registers: a turn that
 * reaches them is not followed */
static inline void idle_saved(Sh2 *cpu)
{
	if (cpu->idle.on())
		cpu->idle.opaque();
}

/* the SH-3's own in the 0000 and 0100 groups; the rest is the SH-2's */
static int exec_sh3_0000(Sh2 *cpu, uint16_t op)
{
	const int n = (op >> 8) & 15;
	const int m = (op >> 4) & 15;
	if ((m >= 3 && (op & 15) == 2) || (m == 2 && (op & 15) == 11))
		idle_saved(cpu);
	switch (op & 15)
	{
	case 2:
		if (m < 3) return exec_0000(cpu, op);
		if (m == 3) { cpu->r[n] = cpu->z.ssr; return 1; }
		if (m == 4) { cpu->r[n] = cpu->z.spc; return 1; }
		if (m >= 8) { cpu->r[n] = cpu->z.bank[m & 7]; return 1; }
		return illegal(cpu);
	case 3:
		if (m == 0 || m == 2) return exec_0000(cpu, op);
		if (m == 8) return 1;
		return illegal(cpu);
	case 8:
		if (m < 3) return exec_0000(cpu, op);
		if (m == 3) return 1;
		if (m == 4) { cpu->sr &= ~SR_S; return 1; }
		if (m == 5) { cpu->sr |= SR_S; return 1; }
		return illegal(cpu);
	case 9: case 10:
		if (m < 3) return exec_0000(cpu, op);
		return illegal(cpu);
	case 11:
		if (m < 2) return exec_0000(cpu, op);
		if (m == 2 && n == 0)
		{
			branch(cpu, cpu->z.spc);
			sh7709_set_sr(cpu, cpu->z.ssr);
			return 2;
		}
		return illegal(cpu);
	default:
		return exec_0000(cpu, op);
	}
}

static int exec_sh3_0100(Sh2 *cpu, uint16_t op)
{
	const int n = (op >> 8) & 15;
	const int m = (op >> 4) & 15;
	uint32_t v;
	if ((m == 0 || m >= 3) && ((op & 15) == 3 || (op & 15) == 7 || (op & 15) == 14))
		idle_saved(cpu);
	switch (op & 15)
	{
	case 12:
	{
		const uint32_t s = cpu->r[m];
		if (!(s & 0x80000000u))
			cpu->r[n] <<= s & 31;
		else if (!(s & 31))
			cpu->r[n] = (cpu->r[n] & 0x80000000u) ? 0xffffffffu : 0;
		else
			cpu->r[n] = (int32_t)cpu->r[n] >> ((~s & 31) + 1);
		return 1;
	}
	case 13:
	{
		const uint32_t s = cpu->r[m];
		if (!(s & 0x80000000u))
			cpu->r[n] <<= s & 31;
		else if (!(s & 31))
			cpu->r[n] = 0;
		else
			cpu->r[n] >>= (~s & 31) + 1;
		return 1;
	}
	case 15:
		return exec_0100(cpu, op);
	case 3:
		if (m < 3) return exec_0100(cpu, op);
		if (m == 3) { cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->z.ssr); return 1; }
		if (m == 4) { cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->z.spc); return 1; }
		if (m >= 8) { cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], cpu->z.bank[m & 7]); return 2; }
		return illegal(cpu);
	case 7:
		if (m == 0)
		{
			v = cpu->mem_read32(cpu->r[n]);
			sh7709_set_sr(cpu, v);
			cpu->r[n] += 4;
			return 3;
		}
		if (m < 3) return exec_0100(cpu, op);
		if (m == 3) { cpu->z.ssr = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1; }
		if (m == 4) { cpu->z.spc = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1; }
		if (m >= 8) { cpu->z.bank[m & 7] = cpu->mem_read32(cpu->r[n]); cpu->r[n] += 4; return 1; }
		return illegal(cpu);
	case 14:
		if (m == 0) { sh7709_set_sr(cpu, cpu->r[n]); return 1; }
		if (m < 3) return exec_0100(cpu, op);
		if (m == 3) { cpu->z.ssr = cpu->r[n]; return 1; }
		if (m == 4) { cpu->z.spc = cpu->r[n]; return 1; }
		if (m >= 8) { cpu->z.bank[m & 7] = cpu->r[n]; return 1; }
		return illegal(cpu);
	default:
		if (m < 3) return exec_0100(cpu, op);
		return illegal(cpu);
	}
}

static int exec_one_op(Sh2 *cpu, uint16_t op)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;
	uint32_t a, b, r;

	switch (op >> 12)
	{
	case 0x0: return cpu->model == SH2_MODEL_SH7709 ? exec_sh3_0000(cpu, op) : exec_0000(cpu, op);

	case 0x1:
		cpu->mem_write32(cpu->r[n] + (uint32_t)(op & 15) * 4, cpu->r[m]);
		return 1;

	case 0x2:
		switch (op & 15)
		{
		case 0: cpu->mem_write8(cpu->r[n], cpu->r[m]); return 1;
		case 1: cpu->mem_write16(cpu->r[n], cpu->r[m]); return 1;
		case 2: cpu->mem_write32(cpu->r[n], cpu->r[m]); return 1;
		case 4: a = cpu->r[m]; cpu->r[n] -= 1; cpu->mem_write8(cpu->r[n], a); return 1;
		case 5: a = cpu->r[m]; cpu->r[n] -= 2; cpu->mem_write16(cpu->r[n], a); return 1;
		case 6: a = cpu->r[m]; cpu->r[n] -= 4; cpu->mem_write32(cpu->r[n], a); return 1;
		case 7:
			cpu->sr &= ~(SR_Q | SR_M | SR_T);
			if (cpu->r[n] & 0x80000000u) cpu->sr |= SR_Q;
			if (cpu->r[m] & 0x80000000u) cpu->sr |= SR_M;
			if ((cpu->r[n] ^ cpu->r[m]) & 0x80000000u) cpu->sr |= SR_T;
			return 1;
		case 8: cpu->sr = (cpu->sr & ~SR_T) | ((cpu->r[n] & cpu->r[m]) == 0); return 1;
		case 9: cpu->r[n] &= cpu->r[m]; return 1;
		case 10: cpu->r[n] ^= cpu->r[m]; return 1;
		case 11: cpu->r[n] |= cpu->r[m]; return 1;
		case 12:
			r = cpu->r[n] ^ cpu->r[m];
			cpu->sr &= ~SR_T;
			if (!(r & 0xff000000u) || !(r & 0x00ff0000u) || !(r & 0x0000ff00u) || !(r & 0xffu))
				cpu->sr |= SR_T;
			return 1;
		case 13: cpu->r[n] = (cpu->r[m] << 16) | (cpu->r[n] >> 16); return 1;
		case 14: cpu->macl = (cpu->r[n] & 0xffffu) * (cpu->r[m] & 0xffffu); return 1;
		case 15: cpu->macl = (int32_t)(int16_t)cpu->r[n] * (int32_t)(int16_t)cpu->r[m]; return 1;
		default: return illegal(cpu);
		}

	case 0x3:
		switch (op & 15)
		{
		case 0: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] == cpu->r[m]); return 1;
		case 2: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] >= cpu->r[m]); return 1;
		case 3: cpu->sr = (cpu->sr & ~SR_T) | ((int32_t)cpu->r[n] >= (int32_t)cpu->r[m]); return 1;
		case 4: cpu->div1(m, n); return 1;
		case 5:
		{
			uint64_t p = (uint64_t)cpu->r[n] * (uint64_t)cpu->r[m];
			cpu->mach = p >> 32; cpu->macl = p;
			return 2;
		}
		case 6: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[n] > cpu->r[m]); return 1;
		case 7: cpu->sr = (cpu->sr & ~SR_T) | ((int32_t)cpu->r[n] > (int32_t)cpu->r[m]); return 1;
		case 8: cpu->r[n] -= cpu->r[m]; return 1;
		case 10:
		{
			uint64_t d = (uint64_t)cpu->r[n] - cpu->r[m] - (cpu->sr & SR_T);
			cpu->r[n] = d;
			cpu->sr = (cpu->sr & ~SR_T) | (uint32_t)((d >> 32) & 1);
			return 1;
		}
		case 11:
			a = cpu->r[n]; b = cpu->r[m];
			r = a - b;
			cpu->sr &= ~SR_T;
			if (((a ^ b) & (a ^ r) & 0x80000000u) != 0)
				cpu->sr |= SR_T;
			cpu->r[n] = r;
			return 1;
		case 12: cpu->r[n] += cpu->r[m]; return 1;
		case 13:
		{
			int64_t p = (int64_t)(int32_t)cpu->r[n] * (int64_t)(int32_t)cpu->r[m];
			cpu->mach = (uint64_t)p >> 32; cpu->macl = p;
			return 2;
		}
		case 14:
		{
			uint64_t sum = (uint64_t)cpu->r[n] + cpu->r[m] + (cpu->sr & SR_T);
			cpu->r[n] = sum;
			cpu->sr = (cpu->sr & ~SR_T) | (uint32_t)((sum >> 32) & 1);
			return 1;
		}
		case 15:
			a = cpu->r[n]; b = cpu->r[m];
			r = a + b;
			cpu->sr &= ~SR_T;
			if ((~(a ^ b) & (a ^ r) & 0x80000000u) != 0)
				cpu->sr |= SR_T;
			cpu->r[n] = r;
			return 1;
		default: return illegal(cpu);
		}

	case 0x4: return cpu->model == SH2_MODEL_SH7709 ? exec_sh3_0100(cpu, op) : exec_0100(cpu, op);

	case 0x5:
		cpu->r[n] = cpu->mem_read32(cpu->r[m] + (uint32_t)(op & 15) * 4);
		return 1;

	case 0x6:
		switch (op & 15)
		{
		case 0: cpu->r[n] = (uint32_t)(int8_t)cpu->mem_read8(cpu->r[m]); return 1;
		case 1: cpu->r[n] = (uint32_t)(int16_t)cpu->mem_read16(cpu->r[m]); return 1;
		case 2: cpu->r[n] = cpu->mem_read32(cpu->r[m]); return 1;
		case 3: cpu->r[n] = cpu->r[m]; return 1;
		case 4:
			cpu->r[n] = (uint32_t)(int8_t)cpu->mem_read8(cpu->r[m]);
			if (n != m) cpu->r[m] += 1;
			return 1;
		case 5:
			cpu->r[n] = (uint32_t)(int16_t)cpu->mem_read16(cpu->r[m]);
			if (n != m) cpu->r[m] += 2;
			return 1;
		case 6:
			cpu->r[n] = cpu->mem_read32(cpu->r[m]);
			if (n != m) cpu->r[m] += 4;
			return 1;
		case 7: cpu->r[n] = ~cpu->r[m]; return 1;
		case 8:
			cpu->r[n] = (cpu->r[m] & 0xffff0000u) | ((cpu->r[m] & 0xffu) << 8) | ((cpu->r[m] >> 8) & 0xffu);
			return 1;
		case 9: cpu->r[n] = (cpu->r[m] << 16) | (cpu->r[m] >> 16); return 1;
		case 10:
		{
			uint64_t d = (uint64_t)0 - cpu->r[m] - (cpu->sr & SR_T);
			cpu->r[n] = d;
			cpu->sr = (cpu->sr & ~SR_T) | (uint32_t)((d >> 32) & 1);
			return 1;
		}
		case 11: cpu->r[n] = 0 - cpu->r[m]; return 1;
		case 12: cpu->r[n] = cpu->r[m] & 0xffu; return 1;
		case 13: cpu->r[n] = cpu->r[m] & 0xffffu; return 1;
		case 14: cpu->r[n] = (uint32_t)(int8_t)cpu->r[m]; return 1;
		case 15: cpu->r[n] = (uint32_t)(int16_t)cpu->r[m]; return 1;
		default: return illegal(cpu);
		}

	case 0x7:
		cpu->r[n] += (uint32_t)(int8_t)(op & 0xff);
		return 1;

	case 0x8:
		switch ((op >> 8) & 15)
		{
		case 0: cpu->mem_write8(cpu->r[m] + (uint32_t)(op & 15), cpu->r[0]); return 1;
		case 1: cpu->mem_write16(cpu->r[m] + (uint32_t)(op & 15) * 2, cpu->r[0]); return 1;
		case 4: cpu->r[0] = (uint32_t)(int8_t)cpu->mem_read8(cpu->r[m] + (uint32_t)(op & 15)); return 1;
		case 5: cpu->r[0] = (uint32_t)(int16_t)cpu->mem_read16(cpu->r[m] + (uint32_t)(op & 15) * 2); return 1;
		case 8: cpu->sr = (cpu->sr & ~SR_T) | (cpu->r[0] == (uint32_t)(int8_t)(op & 0xff)); return 1;
		case 9:
			if (cpu->sr & SR_T) { cpu->pc = cpu->pc + 2 + (uint32_t)((int32_t)(int8_t)(op & 0xff) * 2); return 3; }
			return 1;
		case 11:
			if (!(cpu->sr & SR_T)) { cpu->pc = cpu->pc + 2 + (uint32_t)((int32_t)(int8_t)(op & 0xff) * 2); return 3; }
			return 1;
		case 13:
			if (cpu->sr & SR_T) { branch(cpu, cpu->pc + 2 + (uint32_t)((int32_t)(int8_t)(op & 0xff) * 2)); return 2; }
			return 1;
		case 15:
			if (!(cpu->sr & SR_T)) { branch(cpu, cpu->pc + 2 + (uint32_t)((int32_t)(int8_t)(op & 0xff) * 2)); return 2; }
			return 1;
		default: return illegal(cpu);
		}

	case 0x9:
		cpu->r[n] = (uint32_t)(int16_t)cpu->mem_read16(cpu->pc + 2 + (uint32_t)(op & 0xff) * 2);
		return 1;

	case 0xa:
		branch(cpu, cpu->pc + 2 + (uint32_t)(((int32_t)(op << 20) >> 20) * 2));
		return 2;

	case 0xb:
		cpu->pr = cpu->pc + 2;
		branch(cpu, cpu->pc + 2 + (uint32_t)(((int32_t)(op << 20) >> 20) * 2));
		return 2;

	case 0xc:
		switch ((op >> 8) & 15)
		{
		case 0: cpu->mem_write8(cpu->gbr + (uint32_t)(op & 0xff), cpu->r[0]); return 1;
		case 1: cpu->mem_write16(cpu->gbr + (uint32_t)(op & 0xff) * 2, cpu->r[0]); return 1;
		case 2: cpu->mem_write32(cpu->gbr + (uint32_t)(op & 0xff) * 4, cpu->r[0]); return 1;
		case 3:
			if (cpu->model == SH2_MODEL_SH7709)
			{
				cpu->z.tra = (uint32_t)(op & 0xff) << 2;
				sh7709_exception(cpu, 0x160, cpu->pc);
				return 8;
			}
			cpu->r[15] -= 4;
			cpu->mem_write32(cpu->r[15], cpu->sr);
			cpu->r[15] -= 4;
			cpu->mem_write32(cpu->r[15], cpu->pc);
			cpu->pc = cpu->mem_read32(cpu->vbr + (uint32_t)(op & 0xff) * 4);
			return 8;
		case 4: cpu->r[0] = (uint32_t)(int8_t)cpu->mem_read8(cpu->gbr + (uint32_t)(op & 0xff)); return 1;
		case 5: cpu->r[0] = (uint32_t)(int16_t)cpu->mem_read16(cpu->gbr + (uint32_t)(op & 0xff) * 2); return 1;
		case 6: cpu->r[0] = cpu->mem_read32(cpu->gbr + (uint32_t)(op & 0xff) * 4); return 1;
		case 7: cpu->r[0] = ((cpu->pc + 2) & ~3u) + (uint32_t)(op & 0xff) * 4; return 1;
		case 8: cpu->sr = (cpu->sr & ~SR_T) | ((cpu->r[0] & (uint32_t)(op & 0xff)) == 0); return 1;
		case 9: cpu->r[0] &= op & 0xff; return 1;
		case 10: cpu->r[0] ^= op & 0xff; return 1;
		case 11: cpu->r[0] |= op & 0xff; return 1;
		case 12:
			a = cpu->gbr + cpu->r[0];
			cpu->sr = (cpu->sr & ~SR_T) | ((cpu->mem_read8(a) & (uint8_t)op) == 0);
			return 3;
		case 13:
			a = cpu->gbr + cpu->r[0];
			cpu->mem_write8(a, cpu->mem_read8(a) & (uint8_t)op);
			return 3;
		case 14:
			a = cpu->gbr + cpu->r[0];
			cpu->mem_write8(a, cpu->mem_read8(a) ^ (uint8_t)op);
			return 3;
		default:
			a = cpu->gbr + cpu->r[0];
			cpu->mem_write8(a, cpu->mem_read8(a) | (uint8_t)op);
			return 3;
		}

	case 0xd:
		cpu->r[n] = cpu->mem_read32(((cpu->pc + 2) & ~3u) + (uint32_t)(op & 0xff) * 4);
		return 1;

	case 0xe:
		cpu->r[n] = (uint32_t)(int8_t)(op & 0xff);
		return 1;

	default:
		return illegal(cpu);
	}
}

bool sh2_irq_disabling(uint16_t op)
{
	switch (op & 0xf0cf)
	{
	case 0x400e: case 0x4007: case 0x0002: case 0x4003:
	case 0x400a: case 0x4006: case 0x000a: case 0x4002:
		return true;
	default:
		return false;
	}
}

int Sh2::exec_one()
{
	const uint32_t held = bus_extra;
	uint16_t op = mem_read16(pc);
	bus_extra = held;
	irq_hold = hold_enable && sh2_irq_disabling(op);
	if (delay)
	{
		pc = delay_target;
		delay = false;
	}
	else
	{
		pc += 2;
	}
	return exec_one_op(this, op);
}

/* ------------------------------------------------------------------ */

void Sh2::init(const Sh2::Bus *wiring)
{
	*this = Sh2{};
	bus = *wiring;
	amask = 0xffffffffu;
	int_cycles = 8;
}

void Sh2::set_model(int which)
{
	model = which;
	amask = which == SH2_MODEL_SH7034 ? SH7034_ADDRESS_MASK : which == SH2_MODEL_SH7709 ? 0x1fffffffu : 0xffffffffu;
	hold_enable = which == SH2_MODEL_SH7034;
	int_cycles = which == SH2_MODEL_SH7034 ? 10 : 8;
	if (which == SH2_MODEL_SH7034)
		map(SH7034_RAM_BASE, SH2_RAM_SIZE, ram.data(), true);
}

void Sh2::set_bus_ext(const Sh2::BusExt *wiring)
{
	ext = *wiring;
}

void Sh2::set_interrupt_cycles(int count)
{
	int_cycles = count;
}

void Sh2::set_fetch_states(int area, int states)
{
	fetch_states[area & 7] = states > 1 ? states : 0;
}

void Sh2::set_data_states(int area, int byte, int word, int lng)
{
	data_states[0][area & 7] = (uint8_t)byte;
	data_states[1][area & 7] = (uint8_t)word;
	data_states[2][area & 7] = (uint8_t)lng;
	data_timed = false;
	for (const auto &w : data_states)
		for (uint8_t n : w)
			data_timed |= n != 0;
}

void Sh2::set_dreq(int channel, bool state)
{
	if (!model || channel < 0 || channel > 1)
		return;
	if (model == SH2_MODEL_SH7709)
	{
		sh7709_dreq(this, channel, !state);
		return;
	}
	jit_sync(this);
	if (model == SH2_MODEL_SH7034)
	{
		Sh7034::Dma *d = &y.dma[channel];
		const bool was = d->dreq;
		d->dreq = state;
		sh7034_dreq_changed(this, channel, was, state);
		return;
	}
	{
		Sh7042::Dma *d = &x.dma[channel];
		const bool was = d->dreq;
		d->dreq = state;
		sh7042_dreq_changed(this, channel, was, state);
	}
}

void Sh2::map(uint32_t base, uint32_t size, uint8_t *data, bool writable)
{
	Sh2::Region *g;
	if (region_count >= SH2_MAX_REGIONS)
		return;
	g = &regions[region_count++];
	g->base = base;
	g->size = size;
	g->data = data;
	g->writable = writable;
	idle.unwatch();
}

bool Sh2::bypass(const uint8_t *data, bool bypass)
{
	bool changed = false;
	for (int n = 0; n < region_count; n++)
	{
		Sh2::Region *g = &regions[n];
		if ((!data || g->data == data) && g->bypass != bypass)
		{
			g->bypass = bypass;
			changed = true;
			idle.unwatch();
		}
	}
	return changed;
}

void Sh2::reset()
{
	int i;

	r = {};
	sr = SR_I;
	gbr = vbr = mach = macl = pr = 0;
	delay = false;
	delay_target = 0;
	sleeping = false;
	irq_hold = false;

	std::ranges::fill(ipr, 0);
	icr = isr = 0;
	pending = {};
	irq_line = 0;
	nmi_line = nmi_pending = false;

	sci = {};
	for (i = 0; i < 2; i++)
	{
		sci[i].brr = 0xff;
		sci[i].tdr = 0xff;
		sci[i].ssr = SSR_TDRE | SSR_TEND;
	}

	mtu = {};
	for (i = 0; i < 3; i++)
		mtu[i].tsr = 0x80;
	tsyr = 0;

	wtcsr = 0x18;
	wtcnt = 0;
	rstcsr = 0x1f;
	wdt_prescale = 0;
	wdt_int = false;

	std::ranges::fill(addr_, 0);
	adcsr = 0;
	adcr = 0x7f;
	adc_timer = 0;
	adc_int = false;

	dma = {};
	dmaor = 0;

	padr = paior = pacr1 = pacr2 = 0;
	pbdr = pbior = pbcr1 = pbcr2 = 0;
	pedr = peior = pecr1 = pecr2 = 0;
	for (i = 0; i < 3; i++)
		port_out[i] = 0xffff;

	bcr1 = 0;
	bcr2 = 0xffff;
	wcr1 = 0xffff;
	wcr2 = 0x000f;
	dcr = rtcsr = rtcnt = rtcor = 0;
	ccr = 0;

	ram = {};
	cycles = 0;

	if (model == SH2_MODEL_SH7709)
	{
		sh7709_reset(this);
		sr = 0x700000f0u;
		pc = 0xa0000000u;
		r[15] = mem_read32(4);
		return;
	}
	if (model == SH2_MODEL_SH7034)
		sh7034_reset(this);
	else if (model)
		sh7042_reset(this);
	else
		for (i = 0; i < 3; i++)
			port_update(this, i, 0, 0);

	pc = mem_read32(0);
	r[15] = mem_read32(4);
	idle.stop();
	idle.unwatch();
	idle_resume = 1;
}

int Sh2::step()
{
	int took;

	if (!delay && !irq_hold)
	{
		int level;
		int vector = irq_select(&level);
		if (vector >= 0)
		{
			take_interrupt(vector, level);
			took = int_cycles;
			cycles += took;
			peripherals_tick(took);
			return took;
		}
	}

	if (sleeping)
	{
		cycles++;
		peripherals_tick(1);
		return 1;
	}

	const int states = fetch_states[(pc >> 24) & 7];
	bus_extra = 0;
	took = exec_one();
	if (delay)
		took += exec_one();
	if (took < 1)
		took = 1;
	if (states)
		took *= states;
	took += bus_extra;
	cycles += took;
	peripherals_tick(took);
	return took;
}

/* the probe and the watch before step runs the instruction at pc, left the cycles of the budget to go; event
 * the cycle of the next peripheral event the probe knows of */
void Sh2::idle_point(int left, uint64_t *event)
{
	core::IdleProbe::Turn turn;
	int level;
	bool skip = false;
	if (delay || sleeping || irq_hold || irq_select(&level) >= 0)
	{
		idle.stop();
		return;
	}
	if (pc == idle_resume)
	{
		idle_resume = 1;
		if (!idle.watching() && !idle.on())
		{
			idle.arm();
			idle_last = pc;
			*event = cycles + tick_horizon();
		}
	}
	if (idle.on())
	{
		if (cycles >= *event)
		{
			idle.sync();
			*event = cycles + tick_horizon();
		}
		skip = pc - idle_last > 4 && idle_visit(cycles, &turn);
	}
	else if (idle.watching() && pc == idle.watch_pc())
	{
		const core::IdleProbe::Check c = idle_check(&turn);
		skip = c == core::IdleProbe::Check::match;
		if (c == core::IdleProbe::Check::changed)
		{
			idle.unwatch();
			idle.arm(true);
			idle_last = pc;
			*event = cycles + tick_horizon();
		}
	}
	if (skip)
	{
		const uint64_t h = tick_horizon();
		const uint64_t t = core::IdleProbe::turns(h < (uint64_t)left ? h : (uint64_t)left, turn.cycles);
		const uint64_t n = t * turn.cycles;
		idle_quiet = 0;
		cycles += n;
		peripherals_tick(n);
		if (!idle.worth(t))
		{
			idle.unwatch();
			idle.fail();
		}
		*event = cycles + tick_horizon();
	}
	if (idle.on())
	{
		idle_last = pc;
		idle.step();
	}
}

int Sh2::run(int budget)
{
	int ran = 0;
	uint64_t event = cycles + tick_horizon();
	if (jit && jit_enabled)
		return jit_run(budget);
	if (!idle.watching())
	{
		idle.arm();
		idle_last = pc;
	}
	while (ran < budget)
	{
		const uint64_t before = cycles;
		if (idle.on() || pc == idle_resume || (idle.watching() && pc == idle.watch_pc()))
			idle_point(budget - ran, &event);
		ran += (int)(cycles - before);
		if (ran < budget)
			ran += step();
	}
	return ran;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Sh2 *cpu = static_cast<Sh2 *>(user);
	cpu->xm.gen++;
	cpu->irq_ready = false;
	cpu->jit_pending = 0;
	cpu->jit_limit = 0;
	cpu->jit_deadline = 0;
	cpu->idle.stop();
	cpu->idle.unwatch();
	cpu->jit_flush();
	return true;
}

void Sh2::state(StateRegistry *reg)
{
	reg->array(1, r);
	reg->var(2, sr);
	reg->var(3, gbr);
	reg->var(4, vbr);
	reg->var(5, mach);
	reg->var(6, macl);
	reg->var(7, pr);
	reg->var(8, pc);
	reg->var(9, delay_target);
	reg->flag(10, delay);
	reg->flag(11, sleeping);

	reg->array(12, ipr);
	reg->var(13, icr);
	reg->var(14, isr);
	reg->array(15, pending);
	reg->var(16, irq_line);
	reg->flag(17, nmi_line);
	reg->flag(18, nmi_pending);

	reg->field(19, sci.data(), 2, &sci[0].smr);
	reg->field(20, sci.data(), 2, &sci[0].brr);
	reg->field(21, sci.data(), 2, &sci[0].scr);
	reg->field(22, sci.data(), 2, &sci[0].tdr);
	reg->field(23, sci.data(), 2, &sci[0].ssr);
	reg->field(24, sci.data(), 2, &sci[0].ssr_read);
	reg->field(25, sci.data(), 2, &sci[0].rdr);
	reg->field(26, sci.data(), 2, &sci[0].tx_shift);
	reg->field(27, sci.data(), 2, &sci[0].tx_timer);
	reg->flag_field(28, sci.data(), 2, &sci[0].tx_busy);
	reg->field(29, sci.data(), 2, &sci[0].rx_byte);
	reg->flag_field(30, sci.data(), 2, &sci[0].rx_pending);
	reg->flag_field(31, sci.data(), 2, &sci[0].int_rxi);
	reg->flag_field(32, sci.data(), 2, &sci[0].int_txi);
	reg->flag_field(33, sci.data(), 2, &sci[0].int_tei);
	reg->flag_field(34, sci.data(), 2, &sci[0].int_eri);

	if (!model)
	{
		reg->field(35, mtu.data(), 3, &mtu[0].tcr);
		reg->field(36, mtu.data(), 3, &mtu[0].tmdr);
		reg->field(37, mtu.data(), 3, &mtu[0].tiorh);
		reg->field(38, mtu.data(), 3, &mtu[0].tiorl);
		reg->field(39, mtu.data(), 3, &mtu[0].tier);
		reg->field(40, mtu.data(), 3, &mtu[0].tsr);
		reg->field(41, mtu.data(), 3, &mtu[0].tcnt);
		for (int n = 0; n < 4; n++)
			reg->field(1000 + n, mtu.data(), 3, &mtu[0].tgr[n]);
		reg->field(43, mtu.data(), 3, &mtu[0].prescale);
		reg->flag_field(44, mtu.data(), 3, &mtu[0].active);
		reg->var(45, tsyr);
	}

	reg->var(46, wtcsr);
	reg->var(47, wtcnt);
	reg->var(48, rstcsr);
	reg->var(49, wdt_prescale);
	reg->flag(50, wdt_int);

	if (!model)
	{
		reg->array(51, addr_);
		reg->var(52, adcsr);
		reg->var(53, adcr);
		reg->var(54, adc_timer);
		reg->flag(55, adc_int);

		reg->field(56, dma.data(), 2, &dma[0].sar);
		reg->field(57, dma.data(), 2, &dma[0].dar);
		reg->field(58, dma.data(), 2, &dma[0].chcr);
		reg->field(59, dma.data(), 2, &dma[0].dmatcr);
		reg->field(60, dma.data(), 2, &dma[0].count);
		reg->field(61, dma.data(), 2, &dma[0].timer);
		reg->flag_field(62, dma.data(), 2, &dma[0].active);
		reg->flag_field(63, dma.data(), 2, &dma[0].int_te);
		reg->var(64, dmaor);

		reg->var(65, padr);
		reg->var(66, paior);
		reg->var(67, pacr1);
		reg->var(68, pacr2);
		reg->var(69, pbdr);
		reg->var(70, pbior);
		reg->var(71, pbcr1);
		reg->var(72, pbcr2);
		reg->var(73, pedr);
		reg->var(74, peior);
		reg->var(75, pecr1);
		reg->var(76, pecr2);
		reg->array(77, port_out);

		reg->var(78, bcr1);
		reg->var(79, bcr2);
		reg->var(80, wcr1);
		reg->var(81, wcr2);
		reg->var(82, dcr);
		reg->var(83, rtcsr);
		reg->var(84, rtcnt);
		reg->var(85, rtcor);
		reg->var(86, ccr);
	}
	else if (model == SH2_MODEL_SH7034)
	{
		reg->flag(87, irq_hold);
		sh7034_state(this, reg);
	}
	else if (model == SH2_MODEL_SH7709)
		sh7709_state(this, reg);
	else
		sh7042_state(this, reg);

	reg->array(88, ram);
	reg->var(89, cycles);
	reg->after_load(state_restored, this);
}
}
