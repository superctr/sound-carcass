#include <algorithm>
#include <type_traits>
#include <cstring>
#include "cpu/h8500.h"
#include "cpu/h8500_jit.h"
#include "core/state.h"

namespace scemu::cpu
{

constexpr uint32_t FLAG_C = 0x0001u;
constexpr uint32_t FLAG_V = 0x0002u;
constexpr uint32_t FLAG_Z = 0x0004u;
constexpr uint32_t FLAG_N = 0x0008u;
constexpr uint32_t SR_T = 0x8000u;
constexpr uint32_t SR_I = 0x0700u;
constexpr uint32_t SR_MASK = 0x870fu;


static_assert(std::is_standard_layout_v<H8500>, "the state addresses the fields in one class");

#ifndef SCEMU_H8500_JIT
void H8500JitFree::operator()(h8500_jit *) const {}
#endif
using namespace scemu::core;


enum
{
	VEC_INVALID = 2,
	VEC_DIVZERO = 3,
	VEC_TRAPV = 4,
	VEC_ADDRESS = 8,
	VEC_NMI = 11,
	VEC_TRAPA = 16
};

static void wdt_write16(H8500 *cpu, uint16_t data);



/* ------------------------------------------------------------------ */
/* memory                                                             */
/* ------------------------------------------------------------------ */

/* Returns 1 when the access lies in a mapped region: *ptr is then the byte
 * for a read, or nullptr for a write into a read-only region. */
static int region_find(H8500 *cpu, uint32_t addr, int len, uint8_t **ptr)
{
	int i;
	for (i = 0; i < cpu->region_count; i++)
	{
		const H8500::Region *r = &cpu->regions[i];
		uint32_t off = addr - r->base;
		if (off < r->size && off + (uint32_t)len <= r->size)
		{
			*ptr = r->data + off;
			return r->writable ? 1 : 2;
		}
	}
	*ptr = nullptr;
	return 0;
}

/* The offset of a masked address into the on-chip RAM and the register
 * file above it, in page 0 or the part's mirror page; -1 outside them. */
int32_t H8500::onchip(uint32_t addr) const
{
	const H8500::Variant *v = var;
	uint32_t span = v->ram_size + v->io_size;
	uint32_t o = addr - v->ram_base;
	if (o < span)
		return o;
	if (v->mirror && (o = addr - v->mirror - v->ram_base) < span)
		return o;
	return -1;
}

static inline void address_error(H8500 *cpu)
{
#ifdef H8500_ADDRESS_ERROR
	cpu->irq_pend[0] |= 1u << VEC_ADDRESS;
	cpu->jit_limit = 0;
#else
	(void)cpu;
#endif
}

static uint8_t bus_read8(H8500 *cpu, uint32_t addr)
{
	uint8_t *p;
	int32_t o;
	addr &= cpu->var->addr_mask;
	if ((o = cpu->onchip(addr)) >= 0)
		return o < cpu->var->ram_size ? cpu->iram[o]
		                              : cpu->io_read(cpu->var->ram_base + o);
	if (region_find(cpu, addr, 1, &p))
		return *p;
	return cpu->bus.read8 ? cpu->bus.read8(cpu->bus.user, addr) : 0xff;
}

static void bus_write8(H8500 *cpu, uint32_t addr, uint8_t data)
{
	uint8_t *p;
	int32_t o;
	addr &= cpu->var->addr_mask;
	if ((o = cpu->onchip(addr)) >= 0)
	{
		if (o < cpu->var->ram_size)
			cpu->iram[o] = data;
		else
			cpu->io_write(cpu->var->ram_base + o, data);
		return;
	}
	switch (region_find(cpu, addr, 1, &p))
	{
	case 1: *p = data; return;
	case 2: return;
	default: break;
	}
	if (cpu->bus.write8)
		cpu->bus.write8(cpu->bus.user, addr, data);
}

static uint16_t bus_read16(H8500 *cpu, uint32_t addr)
{
	uint8_t *p;
	int32_t o;
	addr &= cpu->var->addr_mask;
	if (addr & 1)
	{
		address_error(cpu);
		return (bus_read8(cpu, addr) << 8) | bus_read8(cpu, addr + 1);
	}
	if ((o = cpu->onchip(addr)) >= 0)
	{
		uint16_t a = cpu->var->ram_base + o;
		if (o < cpu->var->ram_size)
			return (cpu->iram[o] << 8) | cpu->iram[o + 1];
		return (cpu->io_read(a) << 8) | cpu->io_read(a + 1);
	}
	if (region_find(cpu, addr, 2, &p))
		return (p[0] << 8) | p[1];
	if (cpu->var->bus8)
		return (bus_read8(cpu, addr) << 8) | bus_read8(cpu, addr + 1);
	if (cpu->bus.read16)
		return cpu->bus.read16(cpu->bus.user, addr);
	return 0xffff;
}

static void bus_write16(H8500 *cpu, uint32_t addr, uint16_t data)
{
	uint8_t *p;
	int32_t o;
	addr &= cpu->var->addr_mask;
	if (addr & 1)
	{
		address_error(cpu);
		bus_write8(cpu, addr, data >> 8);
		bus_write8(cpu, addr + 1, data);
		return;
	}
	if ((o = cpu->onchip(addr)) >= 0)
	{
		uint16_t a = cpu->var->ram_base + o;
		if (o < cpu->var->ram_size)
		{
			cpu->iram[o] = data >> 8;
			cpu->iram[o + 1] = data;
		}
		else if (cpu->var->wdt_reg >= 0 && a == cpu->var->io_base + cpu->var->wdt_reg)
			wdt_write16(cpu, data);
		else
		{
			cpu->io_write(a, data >> 8);
			cpu->io_write(a + 1, data);
		}
		return;
	}
	switch (region_find(cpu, addr, 2, &p))
	{
	case 1:
		p[0] = data >> 8;
		p[1] = data;
		return;
	case 2:
		return;
	default:
		break;
	}
	if (cpu->var->bus8)
	{
		bus_write8(cpu, addr, data >> 8);
		bus_write8(cpu, addr + 1, data);
		return;
	}
	if (cpu->bus.write16)
		cpu->bus.write16(cpu->bus.user, addr, data);
}

/* The kind of memory at a (masked) address outside the register field:
 * AREA_3STATE and AREA_8BIT, or neither for the 16-bit 2-state space the
 * tables assume.  The H8/532's on-chip ROM and RAM are that space and its
 * external bus is 8-bit 3-state; on the H8/510 the 16-bit area ends at
 * ARBT:0000, page 0 always inside it, and the 3-state one starts at AR3T:0000
 * and at F0:0000 at the latest, and in its mode 3 everything is 8-bit; the
 * H8/570's is all that space. */
enum { AREA_3STATE = 1, AREA_8BIT = 2 };

static int area(const H8500 *cpu, uint32_t addr)
{
	const H8500::Variant *v = cpu->var;
	if (v->bus8)
		return addr < v->rom_size || addr - v->ram_base < v->ram_size ? 0 :
		       AREA_8BIT | (v->ar3t_reg < 0 || addr >= cpu->slow_base ? AREA_3STATE : 0);
	return (addr >= 0x10000 && addr > cpu->byte_top ? AREA_8BIT : 0) |
	       (addr >= cpu->slow_base ? AREA_3STATE : 0);
}

/* What an operand access costs beyond the tables (A.4.1): the register field
 * is 8-bit 3-state without wait states; the areas as the formulas give them,
 * with WCR's wait states on every 3-state bus cycle. */
static int is_io(const H8500 *cpu, uint32_t addr)
{
	int32_t o = cpu->onchip(addr);
	return o >= cpu->var->ram_size;
}

static uint32_t bus_access_states(const H8500 *cpu, uint32_t addr, int word)
{
	const H8500::Variant *v = cpu->var;
	uint32_t w = cpu->waits;
	addr &= v->addr_mask;
	if (is_io(cpu, addr))
		return word ? 4 : 1;
	switch (area(cpu, addr))
	{
	case AREA_3STATE: return 1 + w;
	case AREA_8BIT: return word ? 2 : 0;
	case AREA_3STATE | AREA_8BIT: return word ? 4 + 2 * w : 1 + w;
	default: return 0;
	}
}

static uint32_t access16_states(const H8500 *cpu, uint32_t addr)
{
	if (addr & 1)
		return bus_access_states(cpu, addr, 0) + bus_access_states(cpu, addr + 1, 0);
	return bus_access_states(cpu, addr, 1);
}

uint8_t H8500::mem_read8(uint32_t addr)
{
	bus_states += bus_access_states(this, addr, 0);
	return bus_read8(this, addr);
}

void H8500::mem_write8(uint32_t addr, uint8_t data)
{
	bus_states += bus_access_states(this, addr, 0);
	bus_write8(this, addr, data);
}

uint16_t H8500::mem_read16(uint32_t addr)
{
	bus_states += access16_states(this, addr);
	return bus_read16(this, addr);
}

void H8500::mem_write16(uint32_t addr, uint16_t data)
{
	bus_states += access16_states(this, addr);
	bus_write16(this, addr, data);
}

uint32_t H8500::access_states(uint32_t addr, int word) const
{
	return bus_access_states(this, addr, word);
}

static uint8_t fetch8(H8500 *cpu)
{
	uint8_t v = bus_read8(cpu, ((uint32_t)cpu->cp << 16) | cpu->pc);
	cpu->pc++;
	return v;
}

static uint16_t fetch16(H8500 *cpu)
{
	uint16_t hi = fetch8(cpu);
	return (hi << 8) | fetch8(cpu);
}

static void push16(H8500 *cpu, uint16_t v)
{
	cpu->r[7] = cpu->r[7] - 2;
	cpu->mem_write16(((uint32_t)cpu->tp << 16) | cpu->r[7], v);
}

static uint16_t pop16(H8500 *cpu)
{
	uint16_t v = cpu->mem_read16(((uint32_t)cpu->tp << 16) | cpu->r[7]);
	cpu->r[7] = cpu->r[7] + 2;
	return v;
}

/* ------------------------------------------------------------------ */
/* peripherals                                                        */
/* ------------------------------------------------------------------ */

enum
{
	R_P1DDR = 0x00, R_P2DDR, R_P1DR, R_P2DR,
	R_P3DDR = 0x04, R_P4DDR, R_P3DR, R_P4DR,
	R_P5DDR = 0x08, R_P6DDR, R_P5DR, R_P6DR,
	R_P8DDR = 0x0d, R_P7DR, R_P8DR,
	R_ADDR0 = 0x10,
	R_ADCSR = 0x18, R_ADCR,
	R_FRT1  = 0x20,
	R_FRT2  = 0x30,
	R_TMRCR = 0x40, R_TMRCSR, R_TCORA, R_TCORB, R_TCNT,
	R_SCI1  = 0x48,
	R_SCI2  = 0x50,
	R_IPRA  = 0x80, R_IPRB, R_IPRC, R_IPRD,
	R_DTEA  = 0x88,
	R_WDT   = 0x90,
	R_NMICR = 0x9c, R_IRQCR
};

/* H8/532 register file, offsets from FF80 */
enum
{
	M_P1DDR = 0x00, M_P2DDR, M_P1DR, M_P2DR,
	M_P4DDR = 0x05, M_P3DR, M_P4DR,
	M_P5DDR = 0x08, M_P6DDR, M_P5DR, M_P6DR,
	M_P7DDR = 0x0c, M_P7DR = 0x0e, M_P8DR,
	M_FRT1  = 0x10,
	M_FRT2  = 0x20,
	M_FRT3  = 0x30,
	M_TMRCR = 0x50,
	M_SCI1  = 0x58,
	M_ADDR0 = 0x60,
	M_WDT   = 0x6c,
	M_IPRA  = 0x70,
	M_DTEA  = 0x74,
	M_P1CR  = 0x7c,
	M_P9DDR = 0x7e, M_P9DR
};

/* H8/570 register field, offsets from FE80 */
enum
{
	N_ADDR0 = 0x00, N_WDT = 0x0a, N_P1DR = 0x0c,
	N_P5DR  = 0x10, N_P6DR, N_P7DR, N_P8DR, N_P9DR, N_P10DR, N_P11DR, N_P12DR,
	N_SCI   = 0x18,
	N_PWM   = 0x20,
	N_ISP   = 0x30,
	N_ICTL  = 0x98,
	N_P1DDR = 0xac,
	N_P5DDR = 0xb0, N_P6DDR, N_P8DDR = 0xb3, N_P9DDR, N_P10DDR, N_P11DDR, N_P12DDR,
	N_IPRA  = 0xc0,
	N_SYS   = 0xc8,
	N_SYSCR1 = 0xcc
};

/* FRT sub-offsets */
enum { F_TCR = 0, F_TCSR, F_FRCH, F_FRCL, F_OCRAH, F_OCRAL, F_OCRBH, F_OCRBL, F_ICRH, F_ICRL };
/* 8-bit timer sub-offsets */
enum { T_TCR = 0, T_TCSR, T_TCORA, T_TCORB, T_TCNT };
/* SCI sub-offsets */
enum { S_SMR = 0, S_BRR, S_SCR, S_TDR, S_SSR, S_RDR };
/* A/D sub-offsets */
enum { A_ADDR0 = 0, A_ADCSR = 8, A_ADCR };
/* watchdog sub-offsets */
enum { W_TCSR = 0, W_TCNT };
/* PWM timer sub-offsets */
enum { P_TCR = 0, P_TMSR, P_ODL, P_ODR0, P_OCR0 = 6, P_TMRH = 12, P_TMRL };
/* ISP sub-offsets: the flags, then the data registers at I_DR; its control pair */
enum { I_ISFH = 0, I_ISFL, I_IOF2, I_IOF1, I_IOF0, I_EGF, I_ICFH, I_ICFL, I_IEFH, I_IEFL,
       I_IOIEH, I_IOIEL, I_CLEH, I_CLEL, I_EVER = 0x0f, I_DR = 0x10 };
enum { C_IPR = 0, C_ICSR };
/* system control sub-offsets */
enum { Y_WSC = 0, Y_RAMCR, Y_MDCR, Y_SBYCR, Y_RSTCSRH = 6, Y_RSTCSRL };

/* which module owns a byte of the register file */
enum
{
	IOK_PLAIN = 0, IOK_PORT_DDR, IOK_PORT_DR,
	IOK_FRT, IOK_TMR, IOK_SCI, IOK_ADC, IOK_WDT, IOK_IPR, IOK_CTL,
	IOK_PWM, IOK_ISP, IOK_DR, IOK_ICTL, IOK_SYS
};

/* SSR bits */
constexpr int SSR_TDRE = 0x80;
constexpr int SSR_RDRF = 0x40;
constexpr int SSR_ORER = 0x20;
constexpr int SSR_FER = 0x10;
constexpr int SSR_PER = 0x08;
constexpr int SSR_TEND = 0x04;

/* the H8/510 in mode 4 (a 16-bit bus, ARBT's 8-bit area) and in mode 3 (an 8-bit bus throughout) */
#define VARIANT_H8510(BUS8, MODE) \
{ \
	.addr_mask = 0xffffffu, \
	.io_base = 0xfe80, .io_size = 0x180, \
	.ram_base = 0xfe80, .ram_size = 0, \
	.rom_size = 0, \
	.mirror = 0, \
	.bus8 = (BUS8), \
	.ep_pair = true, \
	.mode = (MODE), \
	.wcr_reg = 0x94, .arbt_reg = 0x96, .ar3t_reg = 0x97, \
 \
	.port_count = 8, \
	.port_ddr = { -1, R_P1DDR, R_P2DDR, R_P3DDR, R_P4DDR, R_P5DDR, R_P6DDR, -1, R_P8DDR, -1 }, \
	.port_dr  = { -1, R_P1DR, R_P2DR, R_P3DR, R_P4DR, R_P5DR, R_P6DR, R_P7DR, R_P8DR, -1 }, \
	.port_ddr_fixed = { 0, 0, 0, 0, 0, 0, 0, 0xff, 0, 0 }, \
	.port_ddr_reset = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0x00, 0 }, \
	.port_mask = { 0, 0, 0, 0, 0, 0, 0, 0xf0, 0, 0 }, \
 \
	.frt_count = 2, \
	.frt_reg = { R_FRT1, R_FRT2 }, \
	.frt_vector = { 40, 44 }, \
	.frt_temp = false, \
 \
	.tmr_reg = R_TMRCR, .tmr_vector = 48, \
 \
	.sci_count = 2, \
	.sci_reg = { R_SCI1, R_SCI2 }, \
	.sci_vector = { 52, 56 }, \
 \
	.adc_reg = R_ADDR0, .adc_vector = 60, \
 \
	.wdt_reg = R_WDT, .wdt_vector = 33, \
 \
	.ipr_reg = R_IPRA, \
 \
	.pwm_reg = -1, .pwm_vector = 0, \
	.isp_reg = -1, .isp_ctl_reg = -1, .isp_vector = 0, \
	.sys_reg = -1, \
 \
	.irq_pin_count = 4, \
	.irq_vector = { 32, 36, 37, 38 }, \
	.ctl_reg = { R_NMICR, R_IRQCR }, \
	.ctl_write = { 0x01, 0x0f }, \
	.ctl_read = { 0xfe, 0xf0 }, \
	.irq_ctl = 1, .irq_ctl_shift = 0, \
	.nmi_ctl = 0, .nmi_ctl_bit = 0, \
 \
	.vector_slot = \
	{ \
		-1, -1, -1, -1, -1, -1, -1, -1, \
		-1, -1, -1, -1, -1, -1, -1, -1, \
		-1, -1, -1, -1, -1, -1, -1, -1, \
		-1, -1, -1, -1, -1, -1, -1, -1, \
		 0,  0, -1, -1,  1,  1,  1, -1, \
		 2,  2,  2,  2,  3,  3,  3,  3, \
		 4,  4,  4, -1,  5,  5,  5, -1, \
		 6,  6,  6, -1,  7, -1, -1, -1 \
	} \
}

static const H8500::Variant variant_h8510 = VARIANT_H8510(false, 4);
static const H8500::Variant variant_h8510_mode3 = VARIANT_H8510(true, 3);

static const H8500::Variant variant_h8532 =
{
	.addr_mask = 0x0fffffu,
	.io_base = 0xff80, .io_size = 0x80,
	.ram_base = 0xfb80, .ram_size = 0x400,
	.rom_size = 0x8000,
	.mirror = 0,
	.bus8 = true,
	.ep_pair = true,
	.mode = 4,
	.wcr_reg = 0x78, .arbt_reg = -1, .ar3t_reg = -1,

	.port_count = 9,
	.port_ddr = { -1, M_P1DDR, M_P2DDR, -1, M_P4DDR, M_P5DDR, M_P6DDR, M_P7DDR, -1, M_P9DDR },
	.port_dr  = { -1, M_P1DR, M_P2DR, M_P3DR, M_P4DR, M_P5DR, M_P6DR, M_P7DR, M_P8DR, M_P9DR },
	.port_ddr_fixed = { 0, 0, 0, 0xff, 0, 0, 0, 0, 0x00, 0 },
	.port_ddr_reset = { 0, 0xff, 0xff, 0, 0xff, 0xff, 0xff, 0xff, 0, 0xff },
	.port_mask = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },

	.frt_count = 3,
	.frt_reg = { M_FRT1, M_FRT2, M_FRT3 },
	.frt_vector = { 36, 40, 44 },
	.frt_temp = true,

	.tmr_reg = M_TMRCR, .tmr_vector = 48,

	.sci_count = 1,
	.sci_reg = { M_SCI1 },
	.sci_vector = { 52 },

	.adc_reg = M_ADDR0, .adc_vector = 56,

	.wdt_reg = M_WDT, .wdt_vector = 32,

	.ipr_reg = M_IPRA,

	.pwm_reg = -1, .pwm_vector = 0,
	.isp_reg = -1, .isp_ctl_reg = -1, .isp_vector = 0,
	.sys_reg = -1,

	.irq_pin_count = 2,
	.irq_vector = { 32, 33 },
	.ctl_reg = { M_P1CR, -1 },
	.ctl_write = { 0x78, 0 },
	.ctl_read = { 0x87, 0 },
	.irq_ctl = 0, .irq_ctl_shift = 5,
	.nmi_ctl = 0, .nmi_ctl_bit = 4,

	.vector_slot =
	{
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		 0,  1, -1, -1,  2,  2,  2,  2,
		 3,  3,  3,  3,  4,  4,  4,  4,
		 5,  5,  5, -1,  6,  6,  6, -1,
		 7, -1, -1, -1, -1, -1, -1, -1
	}
};

static const H8500::Variant variant_h8570 =
{
	.addr_mask = 0x0fffffu,
	.io_base = 0xfe80, .io_size = 0x100,
	.ram_base = 0xf680, .ram_size = 0x800,
	.rom_size = 0,
	.mirror = 0xf0000,
	.bus8 = false,
	.ep_pair = true,
	.mode = 3,
	.wcr_reg = -1, .arbt_reg = -1, .ar3t_reg = -1,

	.port_count = 12,
	.port_ddr = { -1, N_P1DDR, -1, -1, -1, N_P5DDR, N_P6DDR, -1, N_P8DDR, N_P9DDR, N_P10DDR, N_P11DDR, N_P12DDR },
	.port_dr  = { -1, N_P1DR, -1, -1, -1, N_P5DR, N_P6DR, N_P7DR, N_P8DR, N_P9DR, N_P10DR, N_P11DR, N_P12DR },
	.port_ddr_fixed = { 0, 0, 0, 0, 0, 0, 0, 0x00, 0, 0, 0, 0, 0 },
	.port_ddr_reset = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0, 0 },
	.port_mask = { 0 },

	.frt_count = 0,
	.frt_temp = false,

	.tmr_reg = -1, .tmr_vector = 0,

	.sci_count = 1,
	.sci_reg = { N_SCI },
	.sci_vector = { 56 },

	.adc_reg = N_ADDR0, .adc_vector = 60,

	.wdt_reg = N_WDT, .wdt_vector = 34,

	.ipr_reg = N_IPRA,

	.pwm_reg = N_PWM, .pwm_vector = 36,
	.isp_reg = N_ISP, .isp_ctl_reg = N_ICTL, .isp_vector = 40,
	.sys_reg = N_SYS,

	.irq_pin_count = 1,
	.irq_vector = { 32 },
	.ctl_reg = { N_SYSCR1, -1 },
	.ctl_write = { 0x38, 0 },
	.ctl_read = { 0x87, 0 },
	.irq_ctl = 0, .irq_ctl_shift = 5,
	.nmi_ctl = 0, .nmi_ctl_bit = 4,

	.vector_slot =
	{
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1,
		 0, -1,  0, -1,  1,  1,  1, -1,
		 3,  3,  3,  3,  2,  2,  2,  2,
		 5,  5,  5,  5,  4,  4,  4,  4,
		 6,  6,  6, -1,  7, -1, -1, -1
	}
};

const H8500::Variant *h8500_variant(int model)
{
	switch (model)
	{
	case H8500_H8510_MODE3: return &variant_h8510_mode3;
	case H8500_H8532: return &variant_h8532;
	case H8500_H8570: return &variant_h8570;
	default: return &variant_h8510;
	}
}

static void irq_raise(H8500 *cpu, int vector)
{
	cpu->irq_pend[vector >> 5] |= 1u << (vector & 31);
}

static void irq_clear(H8500 *cpu, int vector)
{
	cpu->irq_pend[vector >> 5] &= ~(1u << (vector & 31));
}

static int irq_priority(H8500 *cpu, int vector)
{
	int slot;
	if (vector == VEC_ADDRESS)
		return 9;
	if (vector == VEC_NMI)
		return 8;
	if (vector < 0 || vector >= 64)
		return 0;
	slot = cpu->var->vector_slot[vector];
	if (slot < 0)
		return 0;
	return (cpu->io[cpu->var->ipr_reg + (slot >> 1)] >> ((slot & 1) ? 0 : 4)) & 7;
}

static uint8_t port_ddr(H8500 *cpu, int port)
{
	if (cpu->var->port_ddr[port] < 0)
		return cpu->var->port_ddr_fixed[port];
	return cpu->io[cpu->var->port_ddr[port]];
}

static void port_update(H8500 *cpu, int port)
{
	uint8_t ddr = port_ddr(cpu, port);
	uint8_t dr = cpu->io[cpu->var->port_dr[port]];
	uint8_t mask = cpu->var->port_mask[port];
	uint8_t data = (dr | (uint8_t)~ddr) & (uint8_t)~mask;
	uint16_t out;
	ddr = ddr & (uint8_t)~mask;
	out = (ddr << 8) | data;
	if (cpu->port_out[port] != out)
	{
		cpu->port_out[port] = out;
		if (cpu->bus.write_port)
			cpu->bus.write_port(cpu->bus.user, port, data, ddr);
	}
}

static uint8_t port_read(H8500 *cpu, int port)
{
	uint8_t ddr = port_ddr(cpu, port);
	uint8_t mask = cpu->var->port_mask[port];
	uint8_t res = mask | (cpu->io[cpu->var->port_dr[port]] & ddr);
	if ((uint8_t)(ddr & ~mask) != (uint8_t)~mask)
	{
		uint8_t pins = cpu->bus.read_port ? cpu->bus.read_port(cpu->bus.user, port) : 0xff;
		res |= pins & ~ddr;
	}
	return res;
}

/* ---- serial ---- */

static uint32_t sci_char_cycles(H8500 *cpu, int ch)
{
	int base = cpu->var->sci_reg[ch];
	uint8_t smr = cpu->io[base + S_SMR];
	uint32_t d = 32u * ((uint32_t)cpu->io[base + S_BRR] + 1u);
	uint32_t cks = smr & 3u;
	uint32_t bits;
	while (cks--)
		d *= 4u;
	if (smr & 0x80)
		return d;                       /* clocked synchronous: 8 bits, no framing */
	bits = 10;
	if (smr & 0x40)
		bits--;
	if (smr & 0x20)
		bits++;
	if (smr & 0x08)
		bits++;
	return bits * d;
}

static void sci_tx_start(H8500 *cpu, int ch)
{
	int base = cpu->var->sci_reg[ch];
	int vec = cpu->var->sci_vector[ch];
	if (cpu->sci[ch].tx_busy)
		return;
	if (!(cpu->io[base + S_SCR] & 0x20))
		return;
	if (cpu->io[base + S_SSR] & SSR_TDRE)
		return;
	if (!cpu->sci[ch].tdr_new)
		return;
	cpu->sci[ch].tx_shift = cpu->io[base + S_TDR];
	cpu->sci[ch].tdr_new = false;
	cpu->sci[ch].tx_busy = true;
	cpu->sci[ch].tx_timer = sci_char_cycles(cpu, ch);
	cpu->io[base + S_SSR] |= SSR_TDRE;
	if (cpu->io[base + S_SCR] & 0x80)
		irq_raise(cpu, vec + 2);
}

static void sci_update(H8500 *cpu, int ch, uint32_t cycles)
{
	int base = cpu->var->sci_reg[ch];
	int vec = cpu->var->sci_vector[ch];
	uint8_t scr = cpu->io[base + S_SCR];

	if (cpu->sci[ch].tx_busy)
	{
		if (cpu->sci[ch].tx_timer <= cycles)
		{
			cpu->sci[ch].tx_timer = 0;
			cpu->sci[ch].tx_busy = false;
			if (cpu->bus.sci_tx)
				cpu->bus.sci_tx(cpu->bus.user, ch, cpu->sci[ch].tx_shift);
			if (!(cpu->io[base + S_SSR] & SSR_TDRE))
			{
				sci_tx_start(cpu, ch);
			}
			else
			{
				cpu->io[base + S_SSR] |= SSR_TEND;
				if (scr & 0x04)
					irq_raise(cpu, vec + 3);
			}
		}
		else
		{
			cpu->sci[ch].tx_timer -= cycles;
		}
	}

	if (cpu->sci[ch].rx_pending && (scr & 0x10))
	{
		cpu->sci[ch].rx_pending = false;
		if (cpu->io[base + S_SSR] & SSR_RDRF)
		{
			cpu->io[base + S_SSR] |= SSR_ORER;
			if (scr & 0x40)
				irq_raise(cpu, vec);
		}
		else
		{
			cpu->io[base + S_RDR] = cpu->sci[ch].rx_byte;
			cpu->io[base + S_SSR] |= SSR_RDRF;
			if (scr & 0x40)
				irq_raise(cpu, vec + 1);
		}
	}
}

/* ---- free-running timers ---- */

static void frt_update(H8500 *cpu, int n, uint32_t cycles)
{
	int base = cpu->var->frt_reg[n];
	int vec = cpu->var->frt_vector[n];
	uint8_t tcr = cpu->io[base + F_TCR];
	uint8_t tcsr = cpu->io[base + F_TCSR];
	uint32_t shift, steps;
	uint16_t ocra, ocrb, cnt;
	int cclra = (tcsr & 0x01) != 0;

	switch (tcr & 3)
	{
	case 0: shift = 2; break;
	case 1: shift = 3; break;
	case 2: shift = 5; break;
	default: return;
	}

	cpu->frt_prescale[n] += cycles;
	steps = cpu->frt_prescale[n] >> shift;
	cpu->frt_prescale[n] &= (1u << shift) - 1u;
	if (!steps)
		return;

	ocra = (cpu->io[base + F_OCRAH] << 8) | cpu->io[base + F_OCRAL];
	ocrb = (cpu->io[base + F_OCRBH] << 8) | cpu->io[base + F_OCRBL];
	cnt = cpu->frt_count[n];

	while (steps--)
	{
		int wrapped = 0;
		cnt = cnt + 1;
		if (cnt == (uint16_t)(ocra + 1))
		{
			tcsr |= 0x20;
			if (tcr & 0x20)
				irq_raise(cpu, vec + 1);
			if (cclra)
			{
				cnt = 0;
				wrapped = 1;
			}
		}
		if (cnt == (uint16_t)(ocrb + 1))
		{
			tcsr |= 0x40;
			if (tcr & 0x40)
				irq_raise(cpu, vec + 2);
		}
		if (cnt == 0 && !wrapped)
		{
			tcsr |= 0x10;
			if (tcr & 0x10)
				irq_raise(cpu, vec + 3);
		}
	}

	cpu->frt_count[n] = cnt;
	cpu->io[base + F_TCSR] = tcsr;
}

/* ---- 8-bit timer ---- */

static void tmr_update(H8500 *cpu, uint32_t cycles)
{
	static const uint8_t shifts[4] = { 0, 3, 6, 10 };
	int base = cpu->var->tmr_reg;
	int vec = cpu->var->tmr_vector;
	uint8_t tcr, tcsr;
	uint32_t shift, steps;
	uint8_t cnt, cora, corb;
	int clr;

	if (base < 0)
		return;
	tcr = cpu->io[base + T_TCR];
	tcsr = cpu->io[base + T_TCSR];
	clr = (tcr >> 3) & 3;
	if ((tcr & 7) == 0 || (tcr & 7) > 3)
		return;
	shift = shifts[tcr & 3];

	cpu->tmr_prescale += cycles;
	steps = cpu->tmr_prescale >> shift;
	cpu->tmr_prescale &= (1u << shift) - 1u;
	if (!steps)
		return;

	cora = cpu->io[base + T_TCORA];
	corb = cpu->io[base + T_TCORB];
	cnt = cpu->tmr_count;

	while (steps--)
	{
		int wrapped = 0;
		cnt = cnt + 1;
		if (cnt == (uint8_t)(cora + 1))
		{
			if (!(tcsr & 0x40))
			{
				tcsr |= 0x40;
				if (tcr & 0x40)
					irq_raise(cpu, vec);
			}
			if (clr == 1)
			{
				cnt = 0;
				wrapped = 1;
			}
		}
		if (cnt == (uint8_t)(corb + 1))
		{
			if (!(tcsr & 0x80))
			{
				tcsr |= 0x80;
				if (tcr & 0x80)
					irq_raise(cpu, vec + 1);
			}
			if (clr == 2)
			{
				cnt = 0;
				wrapped = 1;
			}
		}
		if (cnt == 0 && !wrapped)
		{
			if (!(tcsr & 0x20))
			{
				tcsr |= 0x20;
				if (tcr & 0x20)
					irq_raise(cpu, vec + 2);
			}
		}
	}

	cpu->tmr_count = cnt;
	cpu->io[base + T_TCSR] = tcsr;
}

/* ---- watchdog ---- */

static void wdt_update(H8500 *cpu, uint32_t cycles)
{
	static const uint8_t shifts[8] = { 1, 5, 6, 7, 8, 9, 11, 12 };
	int base = cpu->var->wdt_reg;
	uint8_t tcsr;
	uint32_t shift, steps;

	if (base < 0)
		return;
	tcsr = cpu->io[base + W_TCSR];
	if (!(tcsr & 0x20))
	{
		cpu->io[base + W_TCNT] = 0;
		return;
	}
	shift = shifts[tcsr & 7];

	cpu->wdt_prescale += cycles;
	steps = cpu->wdt_prescale >> shift;
	cpu->wdt_prescale &= (1u << shift) - 1u;

	while (steps--)
	{
		cpu->io[base + W_TCNT]++;
		if (cpu->io[base + W_TCNT] == 0)
		{
			if (tcsr & 0x40)
			{
				cpu->reset();
				return;
			}
			if (!(cpu->io[base + W_TCSR] & 0x80))
			{
				cpu->io[base + W_TCSR] |= 0x80;
				irq_raise(cpu, cpu->var->wdt_vector);
			}
		}
	}
}

/* ---- A/D ---- */

static uint32_t adc_conv_cycles(H8500 *cpu, int first)
{
	if (cpu->io[cpu->var->adc_reg + A_ADCSR] & 0x08)
		return first ? 134u : 128u;
	return first ? 266u : 256u;
}

static void adc_start(H8500 *cpu)
{
	uint8_t adcsr = cpu->io[cpu->var->adc_reg + A_ADCSR];
	cpu->adc_channel = (adcsr & 0x10) ? (adcsr & 4) : (adcsr & 7);
	cpu->adc_busy = adc_conv_cycles(cpu, 1);
}

static void adc_update(H8500 *cpu, uint32_t cycles)
{
	int base = cpu->var->adc_reg;
	uint8_t adcsr;
	int scan, endch;
	uint16_t v;

	if (!cpu->adc_busy)
		return;
	if (cpu->adc_busy > cycles)
	{
		cpu->adc_busy -= cycles;
		return;
	}
	cpu->adc_busy = 0;

	adcsr = cpu->io[base + A_ADCSR];
	scan = (adcsr & 0x10) != 0;
	endch = adcsr & 7;

	v = cpu->bus.read_adc ? cpu->bus.read_adc(cpu->bus.user, cpu->adc_channel) : 0;
	cpu->io[base + A_ADDR0 + ((cpu->adc_channel & 3) << 1)] = v >> 2;
	cpu->io[base + A_ADDR0 + ((cpu->adc_channel & 3) << 1) + 1] = (v << 6) & 0xff;

	if (!scan)
	{
		cpu->io[base + A_ADCSR] = (adcsr | 0x80) & ~0x20u;
		if (adcsr & 0x40)
			irq_raise(cpu, cpu->var->adc_vector);
		return;
	}

	if (cpu->adc_channel == (uint8_t)endch)
	{
		cpu->io[base + A_ADCSR] |= 0x80;
		if (adcsr & 0x40)
			irq_raise(cpu, cpu->var->adc_vector);
		cpu->adc_channel = adcsr & 4;
	}
	else
	{
		cpu->adc_channel = (cpu->adc_channel + 1) & 7;
	}
	cpu->adc_busy = adc_conv_cycles(cpu, 0);
}

/* ---- the H8/570's ISP flags ---- */

static uint16_t isp_word(const H8500 *cpu, int sub)
{
	const uint8_t *r = &cpu->io[cpu->var->isp_reg];
	return (r[sub] << 8) | r[sub + 1];
}

static void isf_update(H8500 *cpu, uint16_t before)
{
	uint16_t rising = isp_word(cpu, I_ISFH) & isp_word(cpu, I_IEFH) & ~before;
	int n;
	for (n = 0; n < 16; n++)
		if (rising & (1u << n))
			irq_raise(cpu, cpu->var->isp_vector + n);
}

static void icf_set(H8500 *cpu, int n, bool state)
{
	uint8_t *r = &cpu->io[cpu->var->isp_reg + ((n & 8) ? I_ICFH : I_ICFL)];
	uint8_t bit = 1u << (n & 7);
	*r = state ? (uint8_t)(*r | bit) : (uint8_t)(*r & ~bit);
}

/* ---- the H8/570's PWM timer ---- */

static const uint8_t pwm_shifts[4] = { 0, 2, 3, 4 };

static uint16_t pwm_ocr(const H8500 *cpu, int n)
{
	const uint8_t *r = &cpu->io[cpu->var->pwm_reg + P_OCR0 + 2 * n];
	return (r[0] << 8) | r[1];
}

static uint32_t pwm_ticks(const H8500 *cpu)
{
	uint32_t t = 0x10000, d;
	int n;
	for (n = 0; n < 3; n++)
	{
		d = (uint32_t)(uint16_t)(pwm_ocr(cpu, n) - cpu->pwm_count) + 1u;
		if (d < t)
			t = d;
	}
	return t;
}

static void pwm_match(H8500 *cpu, int n)
{
	const H8500::Variant *v = cpu->var;
	uint8_t *r = &cpu->io[v->pwm_reg];
	uint8_t odl = (r[P_TCR] & 0x08) ? (uint8_t)(r[P_ODR0 + n] & 0x3f)
	                               : (uint8_t)((r[P_ODL] & ~(1u << n)) | (r[P_ODR0 + n] & (1u << n)));
	if (odl != r[P_ODL])
	{
		r[P_ODL] = odl;
		if (cpu->isp.pwm_out)
			cpu->isp.pwm_out(cpu->bus.user, odl);
	}
	if (!(r[P_TMSR] & (1u << n)))
	{
		r[P_TMSR] |= 1u << n;
		if (r[P_TMSR] & (8u << n))
			irq_raise(cpu, v->pwm_vector + n);
	}
	if (n == 0 && (r[P_TMSR] & 0x40))
		icf_set(cpu, 14, true);
	if (n == 2 && (r[P_TMSR] & 0x80))
		icf_set(cpu, 15, true);
}

static void pwm_update(H8500 *cpu, uint32_t cycles)
{
	uint8_t tcr;
	uint32_t p, shift, steps;

	if (cpu->var->pwm_reg < 0)
		return;
	tcr = cpu->io[cpu->var->pwm_reg + P_TCR];
	p = cpu->pwm_prescale;
	cpu->pwm_prescale = (p + cycles) & 15u;
	if (!(tcr & 0x80))
		return;
	shift = pwm_shifts[(tcr >> 4) & 3];
	steps = ((p + cycles) >> shift) - (p >> shift);
	while (steps)
	{
		uint32_t t = pwm_ticks(cpu);
		uint16_t matched;
		int n;
		if (steps < t)
		{
			cpu->pwm_count = cpu->pwm_count + steps;
			break;
		}
		matched = cpu->pwm_count + t - 1u;
		cpu->pwm_count = matched + 1u;
		steps -= t;
		for (n = 0; n < 3; n++)
			if (pwm_ocr(cpu, n) == matched)
				pwm_match(cpu, n);
		if ((tcr & 0x40) && pwm_ocr(cpu, 0) == matched)
			cpu->pwm_count = 0;
	}
}

static uint32_t pwm_horizon(H8500 *cpu)
{
	uint8_t tcr;
	uint32_t shift;
	if (cpu->var->pwm_reg < 0)
		return UINT32_MAX;
	tcr = cpu->io[cpu->var->pwm_reg + P_TCR];
	if (!(tcr & 0x80))
		return UINT32_MAX;
	shift = pwm_shifts[(tcr >> 4) & 3];
	return (pwm_ticks(cpu) << shift) - (cpu->pwm_prescale & ((1u << shift) - 1u));
}

void H8500::peripherals_tick(uint32_t elapsed)
{
	int n;
	if (!elapsed)
		return;
	for (n = 0; n < var->frt_count; n++)
		frt_update(this, n, elapsed);
	tmr_update(this, elapsed);
	pwm_update(this, elapsed);
	wdt_update(this, elapsed);
	adc_update(this, elapsed);
	for (n = 0; n < var->sci_count; n++)
		sci_update(this, n, elapsed);
}

static uint32_t frt_horizon(H8500 *cpu, int n)
{
	int base = cpu->var->frt_reg[n];
	uint8_t tcr = cpu->io[base + F_TCR];
	uint32_t shift, d, best;
	uint16_t ocra, ocrb, cnt;

	switch (tcr & 3)
	{
	case 0: shift = 2; break;
	case 1: shift = 3; break;
	case 2: shift = 5; break;
	default: return UINT32_MAX;
	}
	ocra = (cpu->io[base + F_OCRAH] << 8) | cpu->io[base + F_OCRAL];
	ocrb = (cpu->io[base + F_OCRBH] << 8) | cpu->io[base + F_OCRBL];
	cnt = cpu->frt_count[n];

	best = (uint16_t)(ocra + 1 - cnt);
	if (!best) best = 0x10000;
	d = (uint16_t)(ocrb + 1 - cnt);
	if (!d) d = 0x10000;
	if (d < best) best = d;
	d = (uint16_t)(0 - cnt);
	if (!d) d = 0x10000;
	if (d < best) best = d;
	return (best << shift) - cpu->frt_prescale[n];
}

static uint32_t tmr_horizon(H8500 *cpu)
{
	static const uint8_t shifts[4] = { 0, 3, 6, 10 };
	int base = cpu->var->tmr_reg;
	uint8_t tcr;
	uint32_t shift, d, best;
	uint8_t cnt = cpu->tmr_count;

	if (base < 0)
		return UINT32_MAX;
	tcr = cpu->io[base + T_TCR];
	if ((tcr & 7) == 0 || (tcr & 7) > 3)
		return UINT32_MAX;
	shift = shifts[tcr & 3];
	best = (uint8_t)(cpu->io[base + T_TCORA] + 1 - cnt);
	if (!best) best = 0x100;
	d = (uint8_t)(cpu->io[base + T_TCORB] + 1 - cnt);
	if (!d) d = 0x100;
	if (d < best) best = d;
	d = (uint8_t)(0 - cnt);
	if (!d) d = 0x100;
	if (d < best) best = d;
	return (best << shift) - cpu->tmr_prescale;
}

static uint32_t wdt_horizon(H8500 *cpu)
{
	static const uint8_t shifts[8] = { 1, 5, 6, 7, 8, 9, 11, 12 };
	int base = cpu->var->wdt_reg;
	uint8_t tcsr;
	uint32_t shift;
	if (base < 0)
		return UINT32_MAX;
	tcsr = cpu->io[base + W_TCSR];
	shift = shifts[tcsr & 7];
	if (!(tcsr & 0x20))
		return UINT32_MAX;
	return ((256u - cpu->io[base + W_TCNT]) << shift) - cpu->wdt_prescale;
}

static uint32_t sci_horizon(H8500 *cpu, int ch)
{
	int base = cpu->var->sci_reg[ch];
	uint32_t h = UINT32_MAX;
	if (cpu->sci[ch].rx_pending && (cpu->io[base + S_SCR] & 0x10))
		return 1;
	if (cpu->sci[ch].tx_busy)
		h = cpu->sci[ch].tx_timer ? cpu->sci[ch].tx_timer : 1;
	return h;
}

/* Cycles that can pass before a peripheral does anything but count:
 * a compare match, an overflow, a conversion or a character completing.
 * Ticking fewer cycles than this, in any number of pieces, leaves the
 * peripherals in the same state as ticking them at once. */
uint32_t H8500::tick_horizon()
{
	uint32_t h = UINT32_MAX, d;
	int n;
	for (n = 0; n < var->frt_count; n++)
	{
		d = frt_horizon(this, n); if (d < h) h = d;
	}
	d = tmr_horizon(this); if (d < h) h = d;
	d = pwm_horizon(this); if (d < h) h = d;
	d = wdt_horizon(this); if (d < h) h = d;
	d = adc_busy ? adc_busy : UINT32_MAX; if (d < h) h = d;
	for (n = 0; n < var->sci_count; n++)
	{
		d = sci_horizon(this, n); if (d < h) h = d;
	}
	return h ? h : 1;
}

/* ---- register file ---- */

static uint8_t frt_read(H8500 *cpu, int n, int sub)
{
	int base = cpu->var->frt_reg[n];
	switch (sub)
	{
	case F_FRCH:
		if (cpu->var->frt_temp)
			cpu->frt_temp[n] = cpu->frt_count[n];
		return cpu->frt_count[n] >> 8;
	case F_FRCL:
		return cpu->var->frt_temp ? cpu->frt_temp[n] : (uint8_t)cpu->frt_count[n];
	case F_ICRH:
		if (cpu->var->frt_temp)
			cpu->frt_temp[n] = cpu->io[base + F_ICRL];
		return cpu->io[base + F_ICRH];
	case F_ICRL:
		return cpu->var->frt_temp ? cpu->frt_temp[n] : cpu->io[base + F_ICRL];
	default:
		return cpu->io[base + sub];
	}
}

static void frt_write(H8500 *cpu, int n, int sub, uint8_t data)
{
	int base = cpu->var->frt_reg[n];
	switch (sub)
	{
	case F_TCSR:
	{
		uint8_t old = cpu->io[base + sub];
		cpu->io[base + sub] = (data & 0x0f) | (old & data & 0xf0);
		return;
	}
	case F_FRCH:
		if (cpu->var->frt_temp)
			cpu->frt_temp[n] = data;
		else
			cpu->frt_count[n] = (data << 8) | (cpu->frt_count[n] & 0xff);
		return;
	case F_FRCL:
		if (cpu->var->frt_temp)
			cpu->frt_count[n] = (cpu->frt_temp[n] << 8) | data;
		else
			cpu->frt_count[n] = (cpu->frt_count[n] & 0xff00) | data;
		return;
	case F_OCRAH: case F_OCRBH:
		if (cpu->var->frt_temp)
			cpu->frt_temp[n] = data;
		else
			cpu->io[base + sub] = data;
		return;
	case F_OCRAL: case F_OCRBL:
		if (cpu->var->frt_temp)
			cpu->io[base + sub - 1] = cpu->frt_temp[n];
		cpu->io[base + sub] = data;
		return;
	case F_ICRH: case F_ICRL:
		return;
	default:
		cpu->io[base + sub] = data;
		return;
	}
}

void H8500::frt_input(int n, bool level)
{
	int base;
	uint8_t tcsr;
	if (n < 0 || n >= var->frt_count)
		return;
	base = var->frt_reg[n];
	tcsr = io[base + F_TCSR];
	if (level != ((tcsr & 0x02) != 0))
		return;
	io[base + F_ICRH] = frt_count[n] >> 8;
	io[base + F_ICRL] = frt_count[n];
	io[base + F_TCSR] = tcsr | 0x80;
	if (io[base + F_TCR] & 0x80)
		irq_raise(this, var->frt_vector[n]);
}

static uint8_t irq_enable(const H8500 *cpu)
{
	const H8500::Variant *v = cpu->var;
	return (cpu->io[v->ctl_reg[v->irq_ctl]] >> v->irq_ctl_shift) &
	                 ((1u << v->irq_pin_count) - 1u);
}

bool H8500::irq_enabled(int line) const
{
	return line >= 0 && line < var->irq_pin_count && (irq_enable(this) >> line & 1);
}

static void irq_ctl_update(H8500 *cpu)
{
	uint8_t en = irq_enable(cpu);
	int i;
	for (i = 0; i < cpu->var->irq_pin_count; i++)
	{
		if (!(en & (1u << i)))
		{
			cpu->irq_req &= (uint8_t)~(1u << i);
			irq_clear(cpu, cpu->var->irq_vector[i]);
		}
	}
	if ((en & 1) && (cpu->irq_lines & 1))
	{
		cpu->irq_req |= 1;
		irq_raise(cpu, cpu->var->irq_vector[0]);
	}
	else if (!(cpu->irq_lines & 1))
	{
		cpu->irq_req &= ~1u;
		irq_clear(cpu, cpu->var->irq_vector[0]);
	}
}

uint8_t H8500::io_read(uint16_t address)
{
	const H8500::Variant *v = var;
	uint32_t o = address - v->io_base;
	int unit;

	if (o >= v->io_size)
		return 0xff;
	unit = io_unit[o];

	switch (io_kind[o])
	{
	case IOK_PORT_DDR:
		return 0xff;
	case IOK_PORT_DR:
		return port_read(this, unit);
	case IOK_FRT:
		return frt_read(this, unit, o - v->frt_reg[unit]);
	case IOK_TMR:
		if (o - v->tmr_reg == T_TCNT)
			return tmr_count;
		break;
	case IOK_SCI:
		if (o - v->sci_reg[unit] == S_SSR)
		{
			sci[unit].ssr_read = io[o];
			return io[o];
		}
		break;
	case IOK_WDT:
		if (o - (uint32_t)v->wdt_reg == W_TCSR)
			return io[o] | 0x18;
		break;
	case IOK_CTL:
		return v->ctl_read[unit] | io[o];
	case IOK_PWM:
		switch (o - v->pwm_reg)
		{
		case P_ODL: case P_ODR0: case P_ODR0 + 1: case P_ODR0 + 2:
			return io[o] | 0xc0;
		case P_TMRH:
			pwm_temp = pwm_count;
			return pwm_count >> 8;
		case P_TMRL:
			return pwm_temp;
		default:
			break;
		}
		break;
	case IOK_ISP:
		switch (o - v->isp_reg)
		{
		case I_ICFH: case I_ICFL:
		{
			uint8_t value = io[o];
			io[o] = value & ~io[o + (I_CLEH - I_ICFH)];
			return value;
		}
		case I_EVER - 1:
			return 0xff;
		default:
			break;
		}
		break;
	default:
		break;
	}
	return io[o];
}

/* WCR: programmable and pin wait modes put WC1-0 wait states on every
 * 3-state access, pin auto-wait mode only while WAIT is low; WAIT is taken
 * as high.  ARBT and AR3T place the H8/510's areas in 64 KB steps. */
static void update_bus(H8500 *cpu)
{
	const H8500::Variant *v = cpu->var;
	uint8_t wcr = v->wcr_reg >= 0 ? cpu->io[v->wcr_reg] : 0x0c;
	cpu->waits = (wcr & 0x0c) == 0x00 || (wcr & 0x0c) == 0x08 ? (uint8_t)(wcr & 3) : 0;
	if (v->arbt_reg >= 0)
	{
		uint32_t s3 = (uint32_t)cpu->io[v->ar3t_reg] << 16;
		cpu->byte_top = (uint32_t)cpu->io[v->arbt_reg] << 16;
		cpu->slow_base = s3 < 0xf00000 ? s3 : 0xf00000;
	}
	else
		cpu->byte_top = cpu->slow_base = UINT32_MAX;
	cpu->bus_gen++;
}

void H8500::io_write(uint16_t address, uint8_t data)
{
	const H8500::Variant *v = var;
	uint32_t o = address - v->io_base;
	int unit;

	if (o >= v->io_size)
		return;
	if ((int)o == v->wcr_reg || (int)o == v->arbt_reg || (int)o == v->ar3t_reg)
	{
		io[o] = (int)o == v->wcr_reg ? (uint8_t)(data | 0xf0) : data;
		update_bus(this);
		return;
	}
	unit = io_unit[o];

	switch (io_kind[o])
	{
	case IOK_PORT_DDR: case IOK_PORT_DR:
		io[o] = data;
		port_update(this, unit);
		return;

	case IOK_FRT:
		frt_write(this, unit, o - v->frt_reg[unit], data);
		return;

	case IOK_TMR:
		switch (o - v->tmr_reg)
		{
		case T_TCR:
		{
			uint8_t old = io[o];
			uint8_t tcsr = io[v->tmr_reg + T_TCSR];
			io[o] = data;
			if ((data & 0x40) && !(old & 0x40) && (tcsr & 0x40))
				irq_raise(this, v->tmr_vector);
			if ((data & 0x80) && !(old & 0x80) && (tcsr & 0x80))
				irq_raise(this, v->tmr_vector + 1);
			if ((data & 0x20) && !(old & 0x20) && (tcsr & 0x20))
				irq_raise(this, v->tmr_vector + 2);
			return;
		}
		case T_TCSR:
		{
			uint8_t nv = io[o] & (data | 0x1f);
			io[o] = (nv & 0xf0) | (data & 0x0f);
			return;
		}
		case T_TCNT:
			tmr_count = data;
			return;
		default:
			break;
		}
		break;

	case IOK_SCI:
		switch (o - v->sci_reg[unit])
		{
		case S_SSR:
		{
			int base = v->sci_reg[unit];
			int vec = v->sci_vector[unit];
			uint8_t old = io[o];
			uint8_t seen = sci[unit].ssr_read;
			uint8_t nv = old;

			if ((io[base + S_SCR] & 0x20) && (seen & SSR_TDRE) && !(data & SSR_TDRE))
				nv &= (uint8_t)~(SSR_TDRE | SSR_TEND);
			if ((seen & SSR_RDRF) && !(data & SSR_RDRF)) nv &= ~SSR_RDRF;
			if ((seen & SSR_ORER) && !(data & SSR_ORER)) nv &= ~SSR_ORER;
			if ((seen & SSR_FER)  && !(data & SSR_FER))  nv &= ~SSR_FER;
			if ((seen & SSR_PER)  && !(data & SSR_PER))  nv &= ~SSR_PER;
			nv = (nv & 0xfe) | (data & 1);
			io[o] = nv;
			sci[unit].ssr_read &= nv;
			if (!(nv & (SSR_ORER | SSR_FER | SSR_PER)))
				irq_clear(this, vec);
			if (!(nv & SSR_RDRF))
				irq_clear(this, vec + 1);
			if (!(nv & SSR_TDRE))
				irq_clear(this, vec + 2);
			if (!(nv & SSR_TEND))
				irq_clear(this, vec + 3);
			if (!(nv & SSR_TDRE))
				sci_tx_start(this, unit);
			return;
		}
		case S_SCR:
		{
			int base = v->sci_reg[unit];
			int vec = v->sci_vector[unit];
			uint8_t old = io[o];
			uint8_t ssr;
			io[o] = data;
			ssr = io[base + S_SSR];
			if ((data & 0x80) && !(old & 0x80) && (ssr & SSR_TDRE))
				irq_raise(this, vec + 2);
			if ((data & 0x04) && !(old & 0x04) && (ssr & SSR_TEND))
				irq_raise(this, vec + 3);
			if ((data & 0x40) && !(old & 0x40))
			{
				if (ssr & SSR_RDRF)
					irq_raise(this, vec + 1);
				if (ssr & (SSR_ORER | SSR_FER | SSR_PER))
					irq_raise(this, vec);
			}
			if (!(data & 0x40))
			{
				irq_clear(this, vec);
				irq_clear(this, vec + 1);
			}
			if (!(data & 0x80))
				irq_clear(this, vec + 2);
			if (!(data & 0x04))
				irq_clear(this, vec + 3);
			return;
		}
		case S_TDR:
		{
			int base = v->sci_reg[unit];
			io[o] = data;
			sci[unit].tdr_new = true;
			if (!(io[base + S_SSR] & SSR_TDRE))
				sci_tx_start(this, unit);
			return;
		}
		case S_RDR:
			return;
		default:
			break;
		}
		break;

	case IOK_ADC:
		if (o - v->adc_reg == A_ADCSR)
		{
			uint8_t old = io[o];
			uint8_t nv = (data & 0x7f) | (old & data & 0x80);
			io[o] = nv;
			if ((nv & 0x20) && !(old & 0x20))
				adc_start(this);
			else if (!(nv & 0x20))
				adc_busy = 0;
			return;
		}
		break;

	case IOK_WDT:
		return;

	case IOK_IPR:
		io[o] = data & 0x77;
		return;

	case IOK_CTL:
		io[o] = data & v->ctl_write[unit];
		if (unit == v->irq_ctl)
			irq_ctl_update(this);
		return;

	case IOK_PWM:
		switch (o - v->pwm_reg)
		{
		case P_TMSR:
			io[o] = (data & ~7u) | (io[o] & data & 7u);
			return;
		case P_ODL:
			if ((data & 0x3f) != io[o])
			{
				io[o] = data & 0x3f;
				if (isp.pwm_out)
					isp.pwm_out(bus.user, io[o]);
			}
			return;
		case P_ODR0: case P_ODR0 + 1: case P_ODR0 + 2:
			io[o] = data & 0x3f;
			return;
		case P_OCR0: case P_OCR0 + 2: case P_OCR0 + 4: case P_TMRH:
			pwm_temp = data;
			return;
		case P_OCR0 + 1: case P_OCR0 + 3: case P_OCR0 + 5:
			io[o - 1] = pwm_temp;
			io[o] = data;
			return;
		case P_TMRL:
			pwm_count = (pwm_temp << 8) | data;
			return;
		default:
			break;
		}
		break;

	case IOK_ISP:
	{
		int sub = o - v->isp_reg;
		uint16_t before = isp_word(this, I_ISFH) & isp_word(this, I_IEFH);
		switch (sub)
		{
		case I_ISFH: case I_ISFL:
		{
			uint8_t cleared = io[o] & ~data;
			int n;
			io[o] = data;
			isf_update(this, before);
			if (isp.ack)
				for (n = 0; n < 8; n++)
					if (cleared & (1u << n))
						isp.ack(bus.user, n + (sub == I_ISFH ? 8 : 0));
			return;
		}
		case I_IEFH: case I_IEFL:
			io[o] = data;
			isf_update(this, before);
			return;
		case I_ICFH: case I_ICFL: case I_IOIEH: case I_IOIEL: case I_CLEH: case I_CLEL:
			io[o] = data;
			return;
		case I_EVER:
			io[o] = data & 7;
			return;
		default:
			return;
		}
	}

	case IOK_DR:
		io[o] = data;
		if (isp.dr_write)
			isp.dr_write(bus.user, o - v->isp_reg - I_DR, data);
		return;

	case IOK_ICTL:
		if (o - v->isp_ctl_reg == C_ICSR)
		{
			bool held = (io[o] & 0x20) != 0;
			io[o] = data & 0x3f;
			if (held != ((data & 0x20) != 0) && isp.reset)
				isp.reset(bus.user, !held);
			return;
		}
		break;

	case IOK_SYS:
		switch (o - v->sys_reg)
		{
		case Y_RAMCR:
			io[o] = data | 0x3f;
			return;
		case Y_MDCR: case Y_RSTCSRH: case Y_RSTCSRL:
			return;
		default:
			break;
		}
		break;

	default:
		break;
	}
	io[o] = data;
}

/* The watchdog register pair takes 16-bit writes only, with a password in
 * the high byte. */
static void wdt_write16(H8500 *cpu, uint16_t data)
{
	int base = cpu->var->wdt_reg;
	if ((data >> 8) == 0xa5)
	{
		uint8_t old = cpu->io[base + W_TCSR];
		cpu->io[base + W_TCSR] = (old & data & 0x80) | (data & 0x7f);
		if (!(old & 0x20) && (cpu->io[base + W_TCSR] & 0x20))
			cpu->wdt_prescale = 0;
	}
	else if ((data >> 8) == 0x5a)
	{
		if (cpu->io[base + W_TCSR] & 0x20)
		{
			cpu->io[base + W_TCNT] = data;
			cpu->wdt_prescale = 0;
		}
	}
}

/* ------------------------------------------------------------------ */
/* interrupts                                                         */
/* ------------------------------------------------------------------ */

int H8500::irq_select(int *out_level)
{
	int mask = (sr & SR_I) >> 8;
	int best = -1, best_level = -1;
	int i, j;
	for (i = 0; i < 3; i++)
	{
		uint32_t p = irq_pend[i];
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
				int level = irq_priority(this, vect);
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

void H8500::exception(int vector, uint16_t ret_pc, int level)
{
	uint32_t va = (uint32_t)vector * 4;
	push16(this, ret_pc);
	push16(this, cp);
	push16(this, sr);
	sr &= ~SR_T;
	if (level >= 0)
	{
		sr &= ~SR_I;
		sr |= (level > 7 ? 7 : level) << 8;
	}
	cp = mem_read16(va);
	pc = mem_read16(va + 2);
}

void H8500::take_interrupt(int vector, int level)
{
	int i;
	for (i = 0; i < var->irq_pin_count; i++)
	{
		if (vector == var->irq_vector[i])
		{
			if (i != 0)
				irq_req &= (uint8_t)~(1u << i);
			if (!(irq_req & (1u << i)))
				irq_clear(this, vector);
			break;
		}
	}
	if (i == var->irq_pin_count)
		irq_clear(this, vector);
	sleeping = false;
	exception(vector, pc, vector == VEC_ADDRESS ? -1 : level);
	no_irq = true;
}

void H8500::set_irq(int line, bool state)
{
	const H8500::Variant *v = var;
	uint8_t mask, en;
	if (line == H8500_NMI)
	{
		uint8_t edge = (io[v->ctl_reg[v->nmi_ctl]] >> v->nmi_ctl_bit) & 1;
		bool trigger = edge
			? (!state && (irq_lines & 0x80) != 0)
			: (state && (irq_lines & 0x80) == 0);
		if (state)
			irq_lines |= 0x80;
		else
			irq_lines &= ~0x80;
		if (trigger)
			irq_raise(this, VEC_NMI);
		return;
	}
	if (line < 0 || line >= v->irq_pin_count)
		return;
	mask = 1u << line;
	en = irq_enable(this);
	{
		bool was = (irq_lines & mask) != 0;
		if (state)
			irq_lines |= mask;
		else
			irq_lines &= ~mask;
		if (line == 0)
		{
			if (state && (en & 1))
			{
				irq_req |= 1;
				irq_raise(this, v->irq_vector[0]);
			}
			else
			{
				irq_req &= ~1u;
				irq_clear(this, v->irq_vector[0]);
			}
		}
		else if (state && !was && (en & mask))
		{
			irq_req |= mask;
			irq_raise(this, v->irq_vector[line]);
		}
	}
}

void H8500::sci_rx(int channel, uint8_t byte)
{
	int ch = channel & 1;
	if (!(io[var->sci_reg[ch] + S_SCR] & 0x10))
		return;
	sci[ch].rx_byte = byte;
	sci[ch].rx_pending = true;
}

void H8500::isp_raise(int n)
{
	uint16_t before;
	if (var->isp_reg < 0)
		return;
	before = isp_word(this, I_ISFH) & isp_word(this, I_IEFH);
	io[var->isp_reg + ((n & 8) ? I_ISFH : I_ISFL)] |= 1u << (n & 7);
	isf_update(this, before);
	jit_limit = 0;
}

void H8500::isp_set_icf(int n, bool state)
{
	if (var->isp_reg >= 0)
		icf_set(this, n & 15, state);
}

void H8500::isp_set_iof(uint32_t iof)
{
	uint8_t *regs;
	if (var->isp_reg < 0)
		return;
	regs = &io[var->isp_reg];
	regs[I_IOF2] = iof >> 16;
	regs[I_IOF1] = iof >> 8;
	regs[I_IOF0] = iof;
}

uint8_t H8500::isp_dr(int offset) const
{
	return var->isp_reg >= 0 ? io[var->isp_reg + I_DR + (offset & 63)] : 0xff;
}

void H8500::isp_dr_write(int offset, uint8_t data)
{
	if (var->isp_reg >= 0)
		io[var->isp_reg + I_DR + (offset & 63)] = data;
}

uint16_t H8500::isp_isf() const
{
	return var->isp_reg >= 0 ? isp_word(this, I_ISFH) : 0;
}

uint16_t H8500::isp_ief() const
{
	return var->isp_reg >= 0 ? isp_word(this, I_IEFH) : 0;
}

uint16_t H8500::isp_icf() const
{
	return var->isp_reg >= 0 ? isp_word(this, I_ICFH) : 0;
}

uint8_t H8500::isp_ipr() const
{
	return var->isp_reg >= 0 ? io[var->isp_ctl_reg + C_IPR] : 0;
}

bool H8500::isp_reset_held() const
{
	return var->isp_reg >= 0 && (io[var->isp_ctl_reg + C_ICSR] & 0x20) != 0;
}

/* ------------------------------------------------------------------ */
/* flags                                                              */
/* ------------------------------------------------------------------ */

static void set_nz8(H8500 *cpu, uint8_t r)
{
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z);
	if (r & 0x80) cpu->sr |= FLAG_N;
	if (!r) cpu->sr |= FLAG_Z;
}

static void set_nz16(H8500 *cpu, uint16_t r)
{
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z);
	if (r & 0x8000) cpu->sr |= FLAG_N;
	if (!r) cpu->sr |= FLAG_Z;
}

static uint8_t do_add8(H8500 *cpu, uint8_t d, uint8_t s, unsigned c, int keep_z)
{
	unsigned t = (unsigned)d + s + c;
	uint8_t r = t;
	uint16_t z = cpu->sr & FLAG_Z;
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
	if (r & 0x80) cpu->sr |= FLAG_N;
	if (!r && (!keep_z || z)) cpu->sr |= FLAG_Z;
	if ((~(d ^ s) & (d ^ r)) & 0x80) cpu->sr |= FLAG_V;
	if (t & 0x100) cpu->sr |= FLAG_C;
	return r;
}

static uint16_t do_add16(H8500 *cpu, uint16_t d, uint16_t s, unsigned c, int keep_z)
{
	uint32_t t = (uint32_t)d + s + c;
	uint16_t r = t;
	uint16_t z = cpu->sr & FLAG_Z;
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
	if (r & 0x8000) cpu->sr |= FLAG_N;
	if (!r && (!keep_z || z)) cpu->sr |= FLAG_Z;
	if ((~(d ^ s) & (d ^ r)) & 0x8000) cpu->sr |= FLAG_V;
	if (t & 0x10000) cpu->sr |= FLAG_C;
	return r;
}

static uint8_t do_sub8(H8500 *cpu, uint8_t d, uint8_t s, unsigned c, int keep_z)
{
	unsigned t = (unsigned)d - s - c;
	uint8_t r = t;
	uint16_t z = cpu->sr & FLAG_Z;
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
	if (r & 0x80) cpu->sr |= FLAG_N;
	if (!r && (!keep_z || z)) cpu->sr |= FLAG_Z;
	if (((d ^ s) & (d ^ r)) & 0x80) cpu->sr |= FLAG_V;
	if (t & 0x100) cpu->sr |= FLAG_C;
	return r;
}

static uint16_t do_sub16(H8500 *cpu, uint16_t d, uint16_t s, unsigned c, int keep_z)
{
	uint32_t t = (uint32_t)d - s - c;
	uint16_t r = t;
	uint16_t z = cpu->sr & FLAG_Z;
	cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
	if (r & 0x8000) cpu->sr |= FLAG_N;
	if (!r && (!keep_z || z)) cpu->sr |= FLAG_Z;
	if (((d ^ s) & (d ^ r)) & 0x8000) cpu->sr |= FLAG_V;
	if (t & 0x10000) cpu->sr |= FLAG_C;
	return r;
}

static int cond_true(H8500 *cpu, int cc)
{
	unsigned n = (cpu->sr & FLAG_N) != 0;
	unsigned z = (cpu->sr & FLAG_Z) != 0;
	unsigned v = (cpu->sr & FLAG_V) != 0;
	unsigned c = (cpu->sr & FLAG_C) != 0;
	switch (cc)
	{
	case 0x0: return 1;
	case 0x1: return 0;
	case 0x2: return !(c | z);
	case 0x3: return (c | z) != 0;
	case 0x4: return !c;
	case 0x5: return c != 0;
	case 0x6: return !z;
	case 0x7: return z != 0;
	case 0x8: return !v;
	case 0x9: return v != 0;
	case 0xa: return !n;
	case 0xb: return n != 0;
	case 0xc: return (n ^ v) == 0;
	case 0xd: return (n ^ v) != 0;
	case 0xe: return (z | (n ^ v)) == 0;
	default:  return (z | (n ^ v)) != 0;
	}
}

/* ------------------------------------------------------------------ */
/* effective addresses                                                */
/* ------------------------------------------------------------------ */

typedef struct
{
	uint8_t ea;
	uint8_t ext[2];
	uint8_t sz;
	uint8_t mode;
	uint8_t reg;
	uint8_t step;
	uint8_t committed;
	uint32_t addr;
} ea_t;

enum { EM_REG = 0, EM_IND, EM_D8, EM_D16, EM_PREDEC, EM_POSTINC, EM_ABS8, EM_ABS16, EM_IMM8, EM_IMM16 };

/* ------------------------------------------------------------------ */
/* execution states: the H8/520 hardware manual's appendix A.4        */
/* ------------------------------------------------------------------ */

/* Table A-7 (1)-(4), by addressing mode: the read-only row (ADD, MOV:G,
 * TST ...) and the read-modify-write one (ADD:Q, NEG, the shifts ...) */
static const uint8_t cyc_src[10] = { 2, 5, 5, 6, 5, 6, 5, 6, 3, 4 };
static const uint8_t cyc_rmw[10] = { 2, 7, 7, 8, 7, 8, 7, 8, 3, 4 };

/* the general group's states before the fetch and the operand accesses;
 * DIVXU is h8500_divxu_states, the 00-prefixed DADD/DSUB/MOVFPE/MOVTPE are
 * the caller's */
int h8500_general_states(uint8_t op, int mode, int sz)
{
	int src = cyc_src[mode], rmw = cyc_rmw[mode], reg = mode == EM_REG;

	switch (op)
	{
	case 0x04: return src + 1;                       /* CMP:G #xx:8,<EA> */
	case 0x05: return src + 2;                       /* CMP:G #xx:16,<EA> */
	case 0x06: return src + 2;                       /* MOV:G #xx:8,<EA> */
	case 0x07: return src + 3;                       /* MOV:G #xx:16,<EA> */
	case 0x08: case 0x09: case 0x0c: case 0x0d:      /* ADD:Q */
	case 0x14: case 0x15:                            /* NEG, NOT */
		return rmw;
	case 0x10: case 0x11: case 0x12:                 /* SWAP, EXTS, EXTU */
		return 3;
	case 0x13: case 0x16:                            /* CLR, TST */
		return src;
	case 0x17:                                       /* TAS */
		return reg ? 4 : rmw;
	default:
		break;
	}
	if (op >= 0x18 && op <= 0x1f)                    /* shifts and rotates */
		return rmw;

	switch (op & 0xf8)
	{
	case 0x28: case 0x38:                            /* ADDS, SUBS */
	case 0x78:                                       /* BTST Rs */
		return reg ? 3 : src;
	case 0x48: case 0x58: case 0x68:                 /* ORC/ANDC/XORC, or BSET/BCLR/BNOT Rs */
		if (mode == EM_IMM8)
			return 5;
		if (mode == EM_IMM16)
			return 9;
		return reg ? 4 : rmw;
	case 0x88:                                       /* LDC */
		return src + 1 + sz;
	case 0x90:                                       /* XCH, MOV:G Rs,<EA> */
		return reg ? 4 : src;
	case 0x98:                                       /* STC */
		return reg ? 4 : rmw;
	case 0xa8:                                       /* MULXU */
		if (sz)
			return reg ? 23 : src + 20 + (mode == EM_IMM16);
		return reg ? 16 : src + 14 + (mode == EM_IMM8);
	case 0xb8:
		return h8500_divxu_states(mode, sz, 0);
	default:
		break;
	}

	switch (op & 0xf0)
	{
	case 0xc0: case 0xd0: case 0xe0:                 /* BSET/BCLR/BNOT #xx */
		return reg ? 4 : rmw;
	case 0xf0:                                       /* BTST #xx */
		return reg ? 3 : src;
	default:
		return src;
	}
}

/* DIVXU: 0 a quotient, 1 an overflow, 2 a zero divisor (maximum mode, the
 * exception included; the immediate figures are the table's) */
int h8500_divxu_states(int mode, int sz, int outcome)
{
	int src = cyc_src[mode];
	switch (outcome)
	{
	case 0: return src + (sz ? 24 : 18);
	case 1: return src + 6;
	default:
		if (mode == EM_IMM8 || mode == EM_IMM16)
			return sz ? 27 : 21;
		return src + 23;
	}
}

/* Table A-8 (b): the adjustment for an instruction fetched from the 16-bit
 * 2-state space, by addressing mode and the parity of its first byte */
static const uint8_t adjust_tab[3][2][10] =
{
	{ { 0, 1, 0, 1, 1, 1, 0, 1, 0, 0 }, { 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 } },
	{ { 0, 1, 1, 1, 1, 1, 1, 1, 0, 0 }, { 0, 1, 1, 1, 1, 1, 1, 1, 0, 0 } },
	{ { 0, 2, 0, 2, 2, 2, 0, 2, 0, 0 }, { 0, 0, 2, 0, 0, 0, 2, 0, 0, 0 } }
};

int h8500_adjust(int cls, int mode, uint16_t pc)
{
	return adjust_tab[cls][pc & 1][mode];
}

int h8500_general_adjust(uint8_t op, int mode, uint16_t pc)
{
	return h8500_adjust(op == 0x06 ? H8500_ADJ_MOVB : op == 0x07 ? H8500_ADJ_MOVW : H8500_ADJ_OTHER, mode, pc);
}

/* the area an instruction at the address is fetched from */
int H8500::fetch_area(uint32_t addr) const
{
	addr &= var->addr_mask;
	if (is_io(this, addr))
		return AREA_3STATE | AREA_8BIT;
	return area(this, addr);
}

/* A.4.1: an instruction of jk fetch cycles from the area.  A 16-bit bus
 * adds Table A-8's adjustment, and in 3 states half the fetch cycles,
 * rounded down; an 8-bit one the fetch cycles, twice in 3 states; WCR's wait
 * states come on each 3-state cycle. */
int h8500_fetch_states(int fetch_area, int jk, int adj, int waits)
{
	switch (fetch_area)
	{
	case AREA_3STATE: return adj + (1 + waits) * (jk / 2);
	case AREA_8BIT: return jk;
	case AREA_3STATE | AREA_8BIT: return (2 + waits) * jk;
	default: return adj;
	}
}

/* what the fetch of the instruction in flight is: jk fetch cycles (-1 for
 * its length), and the Table A-8 adjustment */
typedef struct
{
	int jk;
	int adj;
} fetch_t;

/* Table A-8 (a): a branch's adjustment is its destination's parity */
static int branched(H8500 *cpu, fetch_t *f, int jk, int states)
{
	f->jk = jk;
	f->adj = cpu->pc & 1;
	return states;
}

static int ea_is_byte_stack(const ea_t *e)
{
	return e->ea == 0xb7 || e->ea == 0xc7;
}

static uint32_t ea_page(H8500 *cpu, int reg)
{
	if (reg < 4)
		return (uint32_t)cpu->dp << 16;
	if (reg < 6)
		return (uint32_t)cpu->ep << 16;
	return (uint32_t)cpu->tp << 16;
}

static int ea_decode(H8500 *cpu, ea_t *e, uint8_t ea)
{
	e->ea = ea;
	e->sz = (ea >> 3) & 1;
	e->reg = ea & 7;
	e->committed = 0;
	e->addr = 0;
	e->step = e->sz ? 2 : 1;

	switch (ea)
	{
	case 0x04: e->mode = EM_IMM8;  e->ext[0] = fetch8(cpu); return 1;
	case 0x0c: e->mode = EM_IMM16; e->ext[0] = fetch8(cpu); e->ext[1] = fetch8(cpu); return 1;
	case 0x05: case 0x0d:
		e->mode = EM_ABS8;
		e->ext[0] = fetch8(cpu);
		e->addr = (cpu->br << 8) | e->ext[0];
		return 1;
	case 0x15: case 0x1d:
		e->mode = EM_ABS16;
		e->ext[0] = fetch8(cpu);
		e->ext[1] = fetch8(cpu);
		e->addr = ((uint32_t)cpu->dp << 16) | (uint32_t)((e->ext[0] << 8) | e->ext[1]);
		return 1;
	default:
		break;
	}

	switch (ea & 0xf0)
	{
	case 0xa0: case 0xb0:
		if ((ea & 0xf0) == 0xa0)
		{
			e->mode = EM_REG;
			return 1;
		}
		e->mode = EM_PREDEC;
		if (ea_is_byte_stack(e))
			e->step = 2;
		e->addr = ea_page(cpu, e->reg) |
			(uint32_t)((cpu->r[e->reg] - e->step) & 0xffff);
		return 1;
	case 0xc0:
		e->mode = EM_POSTINC;
		if (ea_is_byte_stack(e))
			e->step = 2;
		e->addr = ea_page(cpu, e->reg) | cpu->r[e->reg];
		return 1;
	case 0xd0:
		e->mode = EM_IND;
		e->addr = ea_page(cpu, e->reg) | cpu->r[e->reg];
		return 1;
	case 0xe0:
		e->mode = EM_D8;
		e->ext[0] = fetch8(cpu);
		e->addr = ea_page(cpu, e->reg) |
			(uint32_t)((cpu->r[e->reg] + (int8_t)e->ext[0]) & 0xffff);
		return 1;
	case 0xf0:
		e->mode = EM_D16;
		e->ext[0] = fetch8(cpu);
		e->ext[1] = fetch8(cpu);
		e->addr = ea_page(cpu, e->reg) |
			(uint32_t)((cpu->r[e->reg] + (int16_t)((e->ext[0] << 8) | e->ext[1])) & 0xffff);
		return 1;
	default:
		return 0;
	}
}

static void ea_commit(H8500 *cpu, ea_t *e)
{
	if (e->committed)
		return;
	e->committed = 1;
	if (e->mode == EM_PREDEC)
		cpu->r[e->reg] = cpu->r[e->reg] - e->step;
	else if (e->mode == EM_POSTINC)
		cpu->r[e->reg] = cpu->r[e->reg] + e->step;
}

static uint8_t ea_read8(H8500 *cpu, ea_t *e)
{
	uint8_t v;
	if (e->mode == EM_IMM8)
		return e->ext[0];
	if (e->mode == EM_IMM16)
		return e->ext[1];
	if (e->mode == EM_REG)
		return cpu->r[e->reg];
	if (ea_is_byte_stack(e))
	{
		v = cpu->mem_read16(e->addr);
		ea_commit(cpu, e);
		return v;
	}
	v = cpu->mem_read8(e->addr);
	ea_commit(cpu, e);
	return v;
}

static uint16_t ea_read16(H8500 *cpu, ea_t *e)
{
	uint16_t v;
	if (e->mode == EM_IMM16)
		return (e->ext[0] << 8) | e->ext[1];
	if (e->mode == EM_IMM8)
		return (uint16_t)(int16_t)(int8_t)e->ext[0];
	if (e->mode == EM_REG)
		return cpu->r[e->reg];
	v = cpu->mem_read16(e->addr);
	ea_commit(cpu, e);
	return v;
}

static void ea_write8(H8500 *cpu, ea_t *e, uint8_t v)
{
	if (e->mode == EM_REG)
	{
		cpu->r[e->reg] = (cpu->r[e->reg] & 0xff00) | v;
		return;
	}
	if (ea_is_byte_stack(e))
	{
		cpu->mem_write16(e->addr, v);
		ea_commit(cpu, e);
		return;
	}
	cpu->mem_write8(e->addr, v);
	ea_commit(cpu, e);
}

static void ea_write16(H8500 *cpu, ea_t *e, uint16_t v)
{
	if (e->mode == EM_REG)
	{
		cpu->r[e->reg] = v;
		return;
	}
	cpu->mem_write16(e->addr, v);
	ea_commit(cpu, e);
}

/* ------------------------------------------------------------------ */
/* control registers                                                  */
/* ------------------------------------------------------------------ */

static uint16_t cr_read(H8500 *cpu, int c)
{
	switch (c)
	{
	case 0: return cpu->sr & SR_MASK;
	case 1: return cpu->sr & 0x0f;
	case 3: return cpu->br;
	case 4: return cpu->ep;
	case 5: return cpu->dp;
	case 7: return cpu->tp;
	default: return 0;
	}
}

static void cr_write(H8500 *cpu, int c, uint16_t v)
{
	switch (c)
	{
	case 0: cpu->sr = v & SR_MASK; break;
	case 1: cpu->sr = (cpu->sr & 0xfff0) | (v & 0x0f); break;
	case 3: cpu->br = v; break;
	case 4: cpu->ep = v; break;
	case 5: cpu->dp = v; break;
	case 7: cpu->tp = v; break;
	default: break;
	}
}

/* ------------------------------------------------------------------ */
/* shifts and bit operations                                          */
/* ------------------------------------------------------------------ */

static void do_shift(H8500 *cpu, ea_t *e, int op)
{
	unsigned c_in = (cpu->sr & FLAG_C) ? 1u : 0u;
	unsigned carry = 0, v = 0, clear_v = 1;

	if (e->sz)
	{
		uint16_t d = ea_read16(cpu, e), r = 0;
		switch (op)
		{
		case 0x18: r = d << 1; carry = (d >> 15) & 1;
			v = ((d ^ r) >> 15) & 1; clear_v = 0; break;
		case 0x19: r = (int16_t)d >> 1; carry = d & 1; break;
		case 0x1a: r = d << 1; carry = (d >> 15) & 1; break;
		case 0x1b: r = d >> 1; carry = d & 1; break;
		case 0x1c: carry = (d >> 15) & 1; r = (d << 1) | carry; break;
		case 0x1d: carry = d & 1; r = (d >> 1) | (carry << 15); break;
		case 0x1e: carry = (d >> 15) & 1; r = (d << 1) | c_in; break;
		default:   carry = d & 1; r = (d >> 1) | (c_in << 15); break;
		}
		ea_write16(cpu, e, r);
		set_nz16(cpu, r);
		if (op == 0x1b)
			cpu->sr &= ~FLAG_N;
	}
	else
	{
		uint8_t d = ea_read8(cpu, e), r = 0;
		switch (op)
		{
		case 0x18: r = d << 1; carry = (d >> 7) & 1;
			v = ((d ^ r) >> 7) & 1; clear_v = 0; break;
		case 0x19: r = (int8_t)d >> 1; carry = d & 1; break;
		case 0x1a: r = d << 1; carry = (d >> 7) & 1; break;
		case 0x1b: r = d >> 1; carry = d & 1; break;
		case 0x1c: carry = (d >> 7) & 1; r = (d << 1) | carry; break;
		case 0x1d: carry = d & 1; r = (d >> 1) | (carry << 7); break;
		case 0x1e: carry = (d >> 7) & 1; r = (d << 1) | c_in; break;
		default:   carry = d & 1; r = (d >> 1) | (c_in << 7); break;
		}
		ea_write8(cpu, e, r);
		set_nz8(cpu, r);
		if (op == 0x1b)
			cpu->sr &= ~FLAG_N;
	}

	cpu->sr &= (uint16_t)~(FLAG_V | FLAG_C);
	if (!clear_v && v)
		cpu->sr |= FLAG_V;
	if (carry)
		cpu->sr |= FLAG_C;
}

static void do_bitop(H8500 *cpu, ea_t *e, int op, int bit, int bitreg)
{
	uint32_t m, d;

	if (e->sz)
		d = ea_read16(cpu, e);
	else
		d = ea_read8(cpu, e);

	if (bitreg >= 0)
		bit = cpu->r[bitreg];
	m = 1u << (bit & 15);

	if (d & m)
		cpu->sr &= ~FLAG_Z;
	else
		cpu->sr |= FLAG_Z;

	switch (op)
	{
	case 0: d |= m; break;
	case 1: d &= ~m; break;
	case 2: d ^= m; break;
	default: return;
	}

	if (e->sz)
		ea_write16(cpu, e, d);
	else
		ea_write8(cpu, e, d);
}

/* ------------------------------------------------------------------ */
/* the general (EA-first) instruction group                           */
/* ------------------------------------------------------------------ */

static int exec_general(H8500 *cpu, ea_t *e, uint16_t start_pc, fetch_t *f)
{
	uint8_t op = fetch8(cpu);
	int mode = e->mode;
	int cyc = h8500_general_states(op, mode, e->sz);
	int d;

	f->adj = h8500_general_adjust(op, mode, start_pc);

	switch (op)
	{
	case 0x00:
	{
		uint8_t op2 = fetch8(cpu);
		if ((op2 & 0xf8) == 0x80)
		{
			uint8_t v = ea_read8(cpu, e);
			cpu->r[op2 & 7] = (cpu->r[op2 & 7] & 0xff00) | v;
			return cyc_src[mode] + 8;
		}
		if ((op2 & 0xf8) == 0x90)
		{
			ea_write8(cpu, e, (uint8_t)cpu->r[op2 & 7]);
			return cyc_src[mode] + 8;
		}
		if ((op2 & 0xf0) == 0xa0 || (op2 & 0xf0) == 0xb0)
		{
			int rd = op2 & 7;
			uint8_t s = ea_read8(cpu, e);
			uint8_t dd = cpu->r[rd];
			unsigned c = (cpu->sr & FLAG_C) ? 1u : 0u;
			unsigned res;
			uint16_t z = cpu->sr & FLAG_Z;
			if ((op2 & 0xf0) == 0xa0)
			{
				res = (dd & 0x0f) + (s & 0x0f) + c;
				if (res >= 0x0a)
					res += 0x06;
				res += (dd & 0xf0) + (s & 0xf0);
				if (res >= 0xa0)
					res += 0x60;
			}
			else
			{
				int t = (int)(dd & 0x0f) - (int)(s & 0x0f) - (int)c;
				if (t < 0)
					t -= 0x06;
				t += (int)(dd & 0xf0) - (int)(s & 0xf0);
				if (t < 0)
					t -= 0x60;
				res = (unsigned)t & 0x1ff;
			}
			cpu->sr &= ~FLAG_C;
			if (res & 0x100)
				cpu->sr |= FLAG_C;
			cpu->r[rd] = (cpu->r[rd] & 0xff00) | (res & 0xff);
			cpu->sr &= ~FLAG_Z;
			if (!(res & 0xff) && z)
				cpu->sr |= FLAG_Z;
			return 4;
		}
		return -1;
	}

	case 0x04: case 0x06:
	{
		uint8_t imm = fetch8(cpu);
		if (e->sz)
		{
			uint16_t s = (uint16_t)(int16_t)(int8_t)imm;
			if (op == 0x04)
				do_sub16(cpu, ea_read16(cpu, e), s, 0, 0);
			else
			{
				ea_write16(cpu, e, s);
				set_nz16(cpu, s);
				cpu->sr &= ~FLAG_V;
			}
		}
		else
		{
			if (op == 0x04)
				do_sub8(cpu, ea_read8(cpu, e), imm, 0, 0);
			else
			{
				ea_write8(cpu, e, imm);
				set_nz8(cpu, imm);
				cpu->sr &= ~FLAG_V;
			}
		}
		return cyc;
	}

	case 0x05: case 0x07:
	{
		uint16_t imm = fetch16(cpu);
		if (e->sz)
		{
			if (op == 0x05)
				do_sub16(cpu, ea_read16(cpu, e), imm, 0, 0);
			else
			{
				ea_write16(cpu, e, imm);
				set_nz16(cpu, imm);
				cpu->sr &= ~FLAG_V;
			}
		}
		else
		{
			if (op == 0x05)
				do_sub8(cpu, ea_read8(cpu, e), imm, 0, 0);
			else
			{
				ea_write8(cpu, e, imm);
				set_nz8(cpu, imm);
				cpu->sr &= ~FLAG_V;
			}
		}
		return cyc;
	}

	case 0x08: case 0x09: case 0x0c: case 0x0d:
	{
		int add = (op == 0x08) ? 1 : (op == 0x09) ? 2 : (op == 0x0c) ? -1 : -2;
		if (e->sz)
			ea_write16(cpu, e, do_add16(cpu, ea_read16(cpu, e), add, 0, 0));
		else
			ea_write8(cpu, e, do_add8(cpu, ea_read8(cpu, e), add, 0, 0));
		return cyc;
	}

	case 0x10:                                       /* SWAP Rd */
		if (mode != EM_REG)
			return -1;
		{
			uint16_t v = cpu->r[e->reg];
			v = (v >> 8) | (v << 8);
			cpu->r[e->reg] = v;
			set_nz16(cpu, v);
			cpu->sr &= ~FLAG_V;
		}
		return cyc;

	case 0x11:                                       /* EXTS Rd */
		if (mode != EM_REG)
			return -1;
		{
			uint16_t v = (uint16_t)(int16_t)(int8_t)cpu->r[e->reg];
			cpu->r[e->reg] = v;
			set_nz16(cpu, v);
			cpu->sr &= (uint16_t)~(FLAG_V | FLAG_C);
		}
		return cyc;

	case 0x12:                                       /* EXTU Rd */
		if (mode != EM_REG)
			return -1;
		{
			uint16_t v = cpu->r[e->reg] & 0xff;
			cpu->r[e->reg] = v;
			set_nz16(cpu, v);
			cpu->sr &= (uint16_t)~(FLAG_N | FLAG_V | FLAG_C);
		}
		return cyc;

	case 0x13:                                       /* CLR */
		if (e->sz)
			ea_write16(cpu, e, 0);
		else
			ea_write8(cpu, e, 0);
		cpu->sr &= (uint16_t)~(FLAG_N | FLAG_V | FLAG_C);
		cpu->sr |= FLAG_Z;
		return cyc;

	case 0x14:                                       /* NEG */
		if (e->sz)
			ea_write16(cpu, e, do_sub16(cpu, 0, ea_read16(cpu, e), 0, 0));
		else
			ea_write8(cpu, e, do_sub8(cpu, 0, ea_read8(cpu, e), 0, 0));
		return cyc;

	case 0x15:                                       /* NOT */
		if (e->sz)
		{
			uint16_t r = ~ea_read16(cpu, e);
			ea_write16(cpu, e, r);
			set_nz16(cpu, r);
		}
		else
		{
			uint8_t r = ~ea_read8(cpu, e);
			ea_write8(cpu, e, r);
			set_nz8(cpu, r);
		}
		cpu->sr &= ~FLAG_V;
		return cyc;

	case 0x16:                                       /* TST */
		if (e->sz)
			set_nz16(cpu, ea_read16(cpu, e));
		else
			set_nz8(cpu, ea_read8(cpu, e));
		cpu->sr &= (uint16_t)~(FLAG_V | FLAG_C);
		return cyc;

	case 0x17:                                       /* TAS */
	{
		uint8_t v = ea_read8(cpu, e);
		set_nz8(cpu, v);
		cpu->sr &= (uint16_t)~(FLAG_V | FLAG_C);
		ea_write8(cpu, e, v | 0x80);
		return cyc;
	}

	case 0x18: case 0x19: case 0x1a: case 0x1b:
	case 0x1c: case 0x1d: case 0x1e: case 0x1f:
		do_shift(cpu, e, op);
		return cyc;

	default:
		break;
	}

	d = op & 7;

	/* the oracle fixes the order in which the two operands are fetched; it is
	 * observable when the EA register is also the operand register */
	switch (op & 0xf8)
	{
	case 0x20:                                       /* ADD:G */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			cpu->r[d] = do_add16(cpu, cpu->r[d], s, 0, 0);
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			cpu->r[d] = (cpu->r[d] & 0xff00) |
				do_add8(cpu, cpu->r[d], s, 0, 0);
		}
		return cyc;

	case 0x28:                                       /* ADDS */
	{
		uint16_t s = e->sz ? ea_read16(cpu, e)
				   : (uint16_t)(int16_t)(int8_t)ea_read8(cpu, e);
		cpu->r[d] = cpu->r[d] + s;
		return cyc;
	}

	case 0x30:                                       /* SUB */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			cpu->r[d] = do_sub16(cpu, cpu->r[d], s, 0, 0);
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			cpu->r[d] = (cpu->r[d] & 0xff00) |
				do_sub8(cpu, cpu->r[d], s, 0, 0);
		}
		return cyc;

	case 0x38:                                       /* SUBS */
	{
		uint16_t s = e->sz ? ea_read16(cpu, e)
				   : (uint16_t)(int16_t)(int8_t)ea_read8(cpu, e);
		cpu->r[d] = cpu->r[d] - s;
		return cyc;
	}

	case 0x40: case 0x50: case 0x60:                 /* OR / AND / XOR */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			uint16_t r = (op & 0xf8) == 0x40 ? (uint16_t)(cpu->r[d] | s)
				   : (op & 0xf8) == 0x50 ? (uint16_t)(cpu->r[d] & s)
							 : (uint16_t)(cpu->r[d] ^ s);
			cpu->r[d] = r;
			set_nz16(cpu, r);
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			uint8_t dv = cpu->r[d];
			uint8_t r = (op & 0xf8) == 0x40 ? (uint8_t)(dv | s)
				  : (op & 0xf8) == 0x50 ? (uint8_t)(dv & s)
							: (uint8_t)(dv ^ s);
			cpu->r[d] = (cpu->r[d] & 0xff00) | r;
			set_nz8(cpu, r);
		}
		cpu->sr &= ~FLAG_V;
		return cyc;

	case 0x70:                                       /* CMP:G <EAs>,Rd */
		if (e->sz)
		{
			uint16_t dv = cpu->r[d];
			do_sub16(cpu, dv, ea_read16(cpu, e), 0, 0);
		}
		else
		{
			uint8_t dv = cpu->r[d];
			do_sub8(cpu, dv, ea_read8(cpu, e), 0, 0);
		}
		return cyc;

	case 0x48: case 0x58: case 0x68:                 /* BSET/BCLR/BNOT Rs, or xxxC */
		if (mode == EM_IMM8 || mode == EM_IMM16)
		{
			int c = op & 7;
			uint16_t imm = (mode == EM_IMM16)
				? (uint16_t)((e->ext[0] << 8) | e->ext[1])
				: (uint16_t)e->ext[0];
			uint16_t cur, nv;
			cpu->no_irq = true;
			if (c == 2 || c == 6)
				return cyc;
			if (e->sz && c != 0)
				return cyc;
			cur = cr_read(cpu, c);
			switch (op & 0xf8)
			{
			case 0x48: nv = cur | imm; break;
			case 0x58: nv = cur & imm; break;
			default:   nv = cur ^ imm; break;
			}
			cr_write(cpu, c, nv);
			if (c != 0 && c != 1)
			{
				set_nz8(cpu, cr_read(cpu, c));
				cpu->sr &= ~FLAG_V;
			}
			return cyc;
		}
		do_bitop(cpu, e, ((op & 0xf8) == 0x48) ? 0 : ((op & 0xf8) == 0x58) ? 1 : 2,
			 cpu->r[d], -1);
		return cyc;

	case 0x78:                                       /* BTST Rs */
		do_bitop(cpu, e, 3, 0, d);
		return cyc;

	case 0x80:                                       /* MOV:G <EAs>,Rd */
		if (e->sz)
		{
			uint16_t v = ea_read16(cpu, e);
			cpu->r[d] = v;
			set_nz16(cpu, v);
		}
		else
		{
			uint8_t v = ea_read8(cpu, e);
			cpu->r[d] = (cpu->r[d] & 0xff00) | v;
			set_nz8(cpu, v);
		}
		cpu->sr &= ~FLAG_V;
		return cyc;

	case 0x88:                                       /* LDC <EAs>,CR */
	{
		int c = op & 7;
		cpu->no_irq = true;
		if (e->sz)
		{
			uint16_t v;
			if (c != 0 && c != 3 && c != 4 && c != 5)
				return cyc;
			v = ea_read16(cpu, e);
			if (c == 0)
				cpu->sr = v & SR_MASK;
			else if (c == 4 && cpu->var->ep_pair)
			{
				cpu->ep = v >> 8;
				cpu->dp = v;
			}
			else
				cr_write(cpu, c, v & 0xff);
		}
		else if (c == 4 && ea_is_byte_stack(e))
		{
			uint16_t v = cpu->mem_read16(e->addr);
			ea_commit(cpu, e);
			cpu->ep = v >> 8;
			cpu->dp = v;
		}
		else
		{
			uint8_t v = ea_read8(cpu, e);
			if (c != 0 && c != 2 && c != 6)
				cr_write(cpu, c, v);
		}
		return cyc;
	}

	case 0x90:                                       /* MOV:G Rs,<EAd> / XCH */
		if (mode == EM_REG)
		{
			uint16_t t = cpu->r[e->reg];
			cpu->r[e->reg] = cpu->r[d];
			cpu->r[d] = t;
			return cyc;
		}
		{
			uint16_t r = cpu->r[d];
			if (e->sz && mode == EM_PREDEC && e->reg == d)
				r = r - e->step;
			if (e->sz)
			{
				ea_write16(cpu, e, r);
				set_nz16(cpu, r);
			}
			else
			{
				ea_write8(cpu, e, r);
				set_nz8(cpu, r);
			}
		}
		cpu->sr &= ~FLAG_V;
		return cyc;

	case 0x98:                                       /* STC CR,<EAd> */
	{
		int c = op & 7;
		if (e->sz)
		{
			if (c == 0)
				ea_write16(cpu, e, cpu->sr & SR_MASK);
			else if (c == 4 && cpu->var->ep_pair)
				ea_write16(cpu, e, (cpu->ep << 8) | cpu->dp);
			else if (c == 3 || c == 4 || c == 5)
			{
				uint8_t v = cr_read(cpu, c);
				ea_write16(cpu, e, (v << 8) | v);
			}
		}
		else if (c == 4 && ea_is_byte_stack(e))
		{
			cpu->mem_write16(e->addr, (cpu->ep << 8) | cpu->dp);
			ea_commit(cpu, e);
		}
		else
		{
			ea_write8(cpu, e, cr_read(cpu, c));
		}
		return cyc;
	}

	case 0xa0:                                       /* ADDX */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			cpu->r[d] = do_add16(cpu, cpu->r[d], s, (cpu->sr & FLAG_C) ? 1u : 0u, 1);
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			cpu->r[d] = (cpu->r[d] & 0xff00) |
				do_add8(cpu, cpu->r[d], s, (cpu->sr & FLAG_C) ? 1u : 0u, 1);
		}
		return cyc;

	case 0xb0:                                       /* SUBX */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			cpu->r[d] = do_sub16(cpu, cpu->r[d], s, (cpu->sr & FLAG_C) ? 1u : 0u, 1);
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			cpu->r[d] = (cpu->r[d] & 0xff00) |
				do_sub8(cpu, cpu->r[d], s, (cpu->sr & FLAG_C) ? 1u : 0u, 1);
		}
		return cyc;

	case 0xa8:                                       /* MULXU */
		if (e->sz)
		{
			uint16_t s = ea_read16(cpu, e);
			uint32_t r = (uint32_t)cpu->r[d] * s;
			cpu->r[d] = r >> 16;
			cpu->r[(d + 1) & 7] = r;
			cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
			if (r & 0x80000000u) cpu->sr |= FLAG_N;
			if (!r) cpu->sr |= FLAG_Z;
			return cyc;
		}
		else
		{
			uint8_t s = ea_read8(cpu, e);
			uint16_t r = (cpu->r[d] & 0xff) * s;
			cpu->r[d] = r;
			set_nz16(cpu, r);
			cpu->sr &= (uint16_t)~(FLAG_V | FLAG_C);
			return cyc;
		}

	case 0xb8:                                       /* DIVXU */
		if (e->sz)
		{
			uint32_t dividend = ((uint32_t)cpu->r[d] << 16) | cpu->r[(d + 1) & 7];
			uint16_t s = ea_read16(cpu, e);
			if (!s)
			{
				cpu->sr &= (uint16_t)~(FLAG_N | FLAG_V | FLAG_C);
				cpu->sr |= FLAG_Z;
				f->jk = (uint16_t)(cpu->pc - start_pc);
				cpu->exception(VEC_DIVZERO, start_pc, -1);
				return h8500_divxu_states(mode, 1, 2);
			}
			if ((dividend >> 16) >= s)
			{
				cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_C);
				cpu->sr |= FLAG_V;
				return h8500_divxu_states(mode, 1, 1);
			}
			{
				uint16_t q = dividend / s;
				uint16_t rem = dividend % s;
				cpu->r[d] = rem;
				cpu->r[(d + 1) & 7] = q;
				cpu->sr &= ~FLAG_C;
				set_nz16(cpu, q);
				cpu->sr &= ~FLAG_V;
				return cyc;
			}
		}
		else
		{
			uint16_t dividend = cpu->r[d];
			uint8_t s = ea_read8(cpu, e);
			if (!s)
			{
				cpu->sr &= (uint16_t)~(FLAG_N | FLAG_V | FLAG_C);
				cpu->sr |= FLAG_Z;
				f->jk = (uint16_t)(cpu->pc - start_pc);
				cpu->exception(VEC_DIVZERO, start_pc, -1);
				return h8500_divxu_states(mode, 0, 2);
			}
			if ((dividend >> 8) >= s)
			{
				cpu->sr &= (uint16_t)~(FLAG_N | FLAG_Z | FLAG_C);
				cpu->sr |= FLAG_V;
				return h8500_divxu_states(mode, 0, 1);
			}
			{
				uint8_t q = dividend / s;
				uint8_t rem = dividend % s;
				cpu->r[d] = (rem << 8) | q;
				cpu->sr &= ~FLAG_C;
				set_nz8(cpu, q);
				cpu->sr &= ~FLAG_V;
				return cyc;
			}
		}

	default:
		break;
	}

	switch (op & 0xf0)
	{
	case 0xc0: do_bitop(cpu, e, 0, op & 15, -1); return cyc;
	case 0xd0: do_bitop(cpu, e, 1, op & 15, -1); return cyc;
	case 0xe0: do_bitop(cpu, e, 2, op & 15, -1); return cyc;
	case 0xf0: do_bitop(cpu, e, 3, op & 15, -1); return cyc;
	default: break;
	}

	return -1;
}

/* ------------------------------------------------------------------ */
/* the special (opcode-first) instruction group                       */
/* ------------------------------------------------------------------ */

static int exec_11(H8500 *cpu, uint16_t start_pc, fetch_t *f)
{
	uint8_t b = fetch8(cpu);
	uint16_t target;
	int n = b & 7;
	(void)start_pc;

	switch (b)
	{
	case 0x14:                                       /* PRTD #xx:8 */
	{
		int8_t imm = fetch8(cpu);
		cpu->cp = pop16(cpu);
		cpu->pc = pop16(cpu);
		cpu->r[7] = cpu->r[7] + imm;
		return branched(cpu, f, 5, 13);
	}
	case 0x1c:                                       /* PRTD #xx:16 */
	{
		int16_t imm = fetch16(cpu);
		cpu->cp = pop16(cpu);
		cpu->pc = pop16(cpu);
		cpu->r[7] = cpu->r[7] + imm;
		return branched(cpu, f, 6, 13);
	}
	case 0x19:                                       /* PRTS */
		cpu->cp = pop16(cpu);
		cpu->pc = pop16(cpu);
		return branched(cpu, f, 5, 12);
	default:
		break;
	}

	switch (b & 0xf8)
	{
	case 0xc0:                                       /* PJMP @Rn */
		cpu->cp = cpu->r[n];
		cpu->pc = cpu->r[(n + 1) & 7];
		return branched(cpu, f, 5, 8);
	case 0xc8:                                       /* PJSR @Rn */
	{
		uint8_t ncp = cpu->r[n];
		uint16_t npc = cpu->r[(n + 1) & 7];
		push16(cpu, cpu->pc);
		push16(cpu, cpu->cp);
		cpu->cp = ncp;
		cpu->pc = npc;
		return branched(cpu, f, 5, 13);
	}
	case 0xd0:                                       /* JMP @Rn */
		cpu->pc = cpu->r[n];
		return branched(cpu, f, 5, 6);
	case 0xd8:                                       /* JSR @Rn */
		target = cpu->r[n];
		push16(cpu, cpu->pc);
		cpu->pc = target;
		return branched(cpu, f, 5, 9);
	case 0xe0:                                       /* JMP @(d:8,Rn) */
		target = cpu->r[n] + (int8_t)fetch8(cpu);
		cpu->pc = target;
		return branched(cpu, f, 5, 7);
	case 0xe8:                                       /* JSR @(d:8,Rn) */
		target = cpu->r[n] + (int8_t)fetch8(cpu);
		push16(cpu, cpu->pc);
		cpu->pc = target;
		return branched(cpu, f, 5, 9);
	case 0xf0:                                       /* JMP @(d:16,Rn) */
		target = cpu->r[n] + (int16_t)fetch16(cpu);
		cpu->pc = target;
		return branched(cpu, f, 6, 8);
	case 0xf8:                                       /* JSR @(d:16,Rn) */
		target = cpu->r[n] + (int16_t)fetch16(cpu);
		push16(cpu, cpu->pc);
		cpu->pc = target;
		return branched(cpu, f, 6, 10);
	default:
		break;
	}

	return -1;
}

static int exec_insn(H8500 *cpu, fetch_t *f)
{
	uint16_t start_pc = cpu->pc;
	uint8_t b0 = fetch8(cpu);
	ea_t e;
	int cyc;

	switch (b0)
	{
	case 0x00:                                       /* NOP */
		f->jk = 1;
		return 2;

	case 0x01: case 0x06: case 0x07:                 /* SCB/F, SCB/NE, SCB/EQ */
	{
		uint8_t b1 = fetch8(cpu);
		int8_t disp;
		int n;
		if ((b1 & 0xf8) != 0xb8)
			break;
		n = b1 & 7;
		disp = fetch8(cpu);
		f->jk = 3;
		if (b0 == 0x06 && !(cpu->sr & FLAG_Z))
			return 3;
		if (b0 == 0x07 && (cpu->sr & FLAG_Z))
			return 3;
		cpu->r[n] = cpu->r[n] - 1;
		if (cpu->r[n] == 0xffff)
			return 4;
		cpu->pc = cpu->pc + disp;
		return branched(cpu, f, 6, 8);
	}

	case 0x02:                                       /* LDM */
	{
		uint8_t list = fetch8(cpu);
		uint16_t sp = cpu->r[7];
		int n, count = 0;
		for (n = 0; n < 8; n++)
		{
			if (!(list & (1u << n)))
				continue;
			count++;
			{
				uint16_t v = cpu->mem_read16(((uint32_t)cpu->tp << 16) | sp);
				if (n != 7)
					cpu->r[n] = v;
			}
			sp = sp + 2;
		}
		cpu->r[7] = sp;
		f->jk = 2;
		return 6 + 4 * count;
	}

	case 0x12:                                       /* STM */
	{
		uint8_t list = fetch8(cpu);
		uint16_t sp = cpu->r[7];
		int n, count = 0;
		for (n = 7; n >= 0; n--)
		{
			if (!(list & (1u << n)))
				continue;
			count++;
			sp = sp - 2;
			cpu->mem_write16(((uint32_t)cpu->tp << 16) | sp,
				(n == 7) ? (uint16_t)(cpu->r[7] - 2) : cpu->r[n]);
		}
		cpu->r[7] = sp;
		f->jk = 2;
		return 6 + 3 * count;
	}

	case 0x03:                                       /* PJSR @aa:24 */
	{
		uint8_t page = fetch8(cpu);
		uint16_t addr = fetch16(cpu);
		push16(cpu, cpu->pc);
		push16(cpu, cpu->cp);
		cpu->cp = page;
		cpu->pc = addr;
		return branched(cpu, f, 6, 15);
	}

	case 0x13:                                       /* PJMP @aa:24 */
	{
		uint8_t page = fetch8(cpu);
		uint16_t addr = fetch16(cpu);
		cpu->cp = page;
		cpu->pc = addr;
		return branched(cpu, f, 6, 9);
	}

	case 0x08:                                       /* TRAPA #VEC */
	{
		uint8_t b1 = fetch8(cpu);
		if ((b1 & 0xf0) != 0x10)
			break;
		cpu->exception(VEC_TRAPA + (b1 & 15), cpu->pc, -1);
		return branched(cpu, f, 4, 22);
	}

	case 0x09:                                       /* TRAP/VS */
		if (cpu->sr & FLAG_V)
		{
			cpu->exception(VEC_TRAPV, cpu->pc, -1);
			return branched(cpu, f, 4, 23);
		}
		f->jk = 1;
		return 3;

	case 0x0a:                                       /* RTE */
		cpu->sr = pop16(cpu) & SR_MASK;
		cpu->cp = pop16(cpu);
		cpu->pc = pop16(cpu);
		cpu->no_irq = true;
		return branched(cpu, f, 4, 15);

	case 0x0e:                                       /* BSR d:8 */
	{
		int8_t disp = fetch8(cpu);
		push16(cpu, cpu->pc);
		cpu->pc = cpu->pc + disp;
		return branched(cpu, f, 4, 9);
	}

	case 0x1e:                                       /* BSR d:16 */
	{
		int16_t disp = fetch16(cpu);
		push16(cpu, cpu->pc);
		cpu->pc = cpu->pc + disp;
		return branched(cpu, f, 5, 9);
	}

	case 0x0f:                                       /* UNLK */
		cpu->r[7] = cpu->r[6];
		cpu->r[6] = pop16(cpu);
		f->jk = 1;
		return 5;

	case 0x10:                                       /* JMP @aa:16 */
		cpu->pc = fetch16(cpu);
		return branched(cpu, f, 5, 7);

	case 0x18:                                       /* JSR @aa:16 */
	{
		uint16_t addr = fetch16(cpu);
		push16(cpu, cpu->pc);
		cpu->pc = addr;
		return branched(cpu, f, 5, 9);
	}

	case 0x11:
		cyc = exec_11(cpu, start_pc, f);
		if (cyc < 0)
			break;
		return cyc;

	case 0x14:                                       /* RTD #xx:8 */
	{
		int8_t imm = fetch8(cpu);
		cpu->pc = pop16(cpu);
		cpu->r[7] = cpu->r[7] + imm;
		return branched(cpu, f, 4, 9);
	}

	case 0x1c:                                       /* RTD #xx:16 */
	{
		int16_t imm = fetch16(cpu);
		cpu->pc = pop16(cpu);
		cpu->r[7] = cpu->r[7] + imm;
		return branched(cpu, f, 5, 9);
	}

	case 0x17:                                       /* LINK FP,#xx:8 */
	{
		int8_t imm = fetch8(cpu);
		push16(cpu, cpu->r[6]);
		cpu->r[6] = cpu->r[7];
		cpu->r[7] = cpu->r[7] + imm;
		f->jk = 2;
		return 6;
	}

	case 0x1f:                                       /* LINK FP,#xx:16 */
	{
		int16_t imm = fetch16(cpu);
		push16(cpu, cpu->r[6]);
		cpu->r[6] = cpu->r[7];
		cpu->r[7] = cpu->r[7] + imm;
		f->jk = 3;
		return 7;
	}

	case 0x19:                                       /* RTS */
		cpu->pc = pop16(cpu);
		return branched(cpu, f, 4, 8);

	case 0x1a:                                       /* SLEEP */
		cpu->sleeping = true;
		f->jk = 0;
		return 2;

	default:
		break;
	}

	if (b0 >= 0x20 && b0 <= 0x2f)                    /* Bcc d:8 */
	{
		int8_t disp = fetch8(cpu);
		if (!cond_true(cpu, b0 & 15))
			return 3;
		cpu->pc = cpu->pc + disp;
		return branched(cpu, f, 5, 7);
	}

	if (b0 >= 0x30 && b0 <= 0x3f)                    /* Bcc d:16 */
	{
		int16_t disp = fetch16(cpu);
		if (!cond_true(cpu, b0 & 15))
			return 3;
		cpu->pc = cpu->pc + disp;
		return branched(cpu, f, 6, 7);
	}

	if (b0 >= 0x40 && b0 <= 0x9f)
	{
		int n = b0 & 7;
		switch (b0 & 0xf8)
		{
		case 0x40:                                   /* CMP:E #xx:8,Rd */
			do_sub8(cpu, cpu->r[n], fetch8(cpu), 0, 0);
			return 2;
		case 0x48:                                   /* CMP:I #xx:16,Rd */
			do_sub16(cpu, cpu->r[n], fetch16(cpu), 0, 0);
			return 3;
		case 0x50:                                   /* MOV:E #xx:8,Rd */
		{
			uint8_t v = fetch8(cpu);
			cpu->r[n] = (cpu->r[n] & 0xff00) | v;
			set_nz8(cpu, v);
			cpu->sr &= ~FLAG_V;
			return 2;
		}
		case 0x58:                                   /* MOV:I #xx:16,Rd */
		{
			uint16_t v = fetch16(cpu);
			cpu->r[n] = v;
			set_nz16(cpu, v);
			cpu->sr &= ~FLAG_V;
			return 3;
		}
		default:
			break;
		}

		if (b0 >= 0x60 && b0 <= 0x7f)                /* MOV:L / MOV:S @aa:8 */
		{
			int sz = (b0 >> 3) & 1;
			uint32_t addr = (cpu->br << 8) | fetch8(cpu);
			if (b0 < 0x70)
			{
				if (sz)
				{
					uint16_t v = cpu->mem_read16(addr);
					cpu->r[n] = v;
					set_nz16(cpu, v);
				}
				else
				{
					uint8_t v = cpu->mem_read8(addr);
					cpu->r[n] = (cpu->r[n] & 0xff00) | v;
					set_nz8(cpu, v);
				}
			}
			else
			{
				if (sz)
				{
					uint16_t v = cpu->r[n];
					cpu->mem_write16(addr, v);
					set_nz16(cpu, v);
				}
				else
				{
					uint8_t v = cpu->r[n];
					cpu->mem_write8(addr, v);
					set_nz8(cpu, v);
				}
			}
			cpu->sr &= ~FLAG_V;
			f->adj = h8500_adjust(H8500_ADJ_OTHER, EM_ABS8, start_pc);
			return 5;
		}

		/* 0x80-0x9f: MOV:F @(d:8,R6) */
		{
			int sz = (b0 >> 3) & 1;
			int8_t disp = fetch8(cpu);
			uint32_t addr = ((uint32_t)cpu->tp << 16) |
				(uint32_t)((cpu->r[6] + disp) & 0xffff);
			if (b0 < 0x90)
			{
				if (sz)
				{
					uint16_t v = cpu->mem_read16(addr);
					cpu->r[n] = v;
					set_nz16(cpu, v);
				}
				else
				{
					uint8_t v = cpu->mem_read8(addr);
					cpu->r[n] = (cpu->r[n] & 0xff00) | v;
					set_nz8(cpu, v);
				}
			}
			else
			{
				if (sz)
				{
					uint16_t v = cpu->r[n];
					cpu->mem_write16(addr, v);
					set_nz16(cpu, v);
				}
				else
				{
					uint8_t v = cpu->r[n];
					cpu->mem_write8(addr, v);
					set_nz8(cpu, v);
				}
			}
			cpu->sr &= ~FLAG_V;
			f->adj = h8500_adjust(H8500_ADJ_OTHER, EM_D8, start_pc);
			return 5;
		}
	}

	if (b0 == 0x04 || b0 == 0x05 || b0 == 0x0c || b0 == 0x0d ||
	    b0 == 0x15 || b0 == 0x1d || b0 >= 0xa0)
	{
		if (ea_decode(cpu, &e, b0))
		{
			cyc = exec_general(cpu, &e, start_pc, f);
			if (cyc >= 0)
				return cyc;
		}
	}

	cpu->pc = start_pc;
	cpu->exception(VEC_INVALID, start_pc, -1);
	return branched(cpu, f, 4, 22);
}

/* Table A-7's states, the fetch's, and the operand accesses' */
int H8500::exec_one()
{
	int from_area = fetch_area(((uint32_t)cp << 16) | pc);
	uint16_t start_pc = pc;
	int wait_states = waits;
	fetch_t f = { -1, 0 };
	int cyc;

	bus_states = 0;
	cyc = exec_insn(this, &f);
	if (f.jk < 0)
		f.jk = (uint16_t)(pc - start_pc);
	cyc += h8500_fetch_states(from_area, f.jk, f.adj, wait_states) + (int)bus_states;
	bus_states = 0;
	return cyc;
}

/* ------------------------------------------------------------------ */
/* public interface                                                   */
/* ------------------------------------------------------------------ */

static void io_map(H8500 *cpu, int base, int len, int kind, int unit)
{
	int i;
	for (i = 0; i < len; i++)
	{
		cpu->io_kind[base + i] = kind;
		cpu->io_unit[base + i] = unit;
	}
}

static void io_build(H8500 *cpu)
{
	const H8500::Variant *v = cpu->var;
	int i;

	memset(cpu->io_kind.data(), IOK_PLAIN, sizeof(cpu->io_kind));
	cpu->io_unit = {};

	for (i = 1; i <= v->port_count; i++)
	{
		if (v->port_ddr[i] >= 0)
			io_map(cpu, v->port_ddr[i], 1, IOK_PORT_DDR, i);
		if (v->port_dr[i] >= 0)
			io_map(cpu, v->port_dr[i], 1, IOK_PORT_DR, i);
	}
	for (i = 0; i < v->frt_count; i++)
		io_map(cpu, v->frt_reg[i], 10, IOK_FRT, i);
	if (v->tmr_reg >= 0)
		io_map(cpu, v->tmr_reg, 5, IOK_TMR, 0);
	if (v->pwm_reg >= 0)
		io_map(cpu, v->pwm_reg, 14, IOK_PWM, 0);
	if (v->isp_reg >= 0)
	{
		io_map(cpu, v->isp_reg, I_DR, IOK_ISP, 0);
		io_map(cpu, v->isp_reg + I_DR, 64, IOK_DR, 0);
		io_map(cpu, v->isp_ctl_reg, 2, IOK_ICTL, 0);
	}
	if (v->sys_reg >= 0)
	{
		io_map(cpu, v->sys_reg, 4, IOK_SYS, 0);
		io_map(cpu, v->sys_reg + Y_RSTCSRH, 2, IOK_SYS, 0);
	}
	for (i = 0; i < v->sci_count; i++)
		io_map(cpu, v->sci_reg[i], 6, IOK_SCI, i);
	io_map(cpu, v->adc_reg, 10, IOK_ADC, 0);
	if (v->wdt_reg >= 0)
		io_map(cpu, v->wdt_reg, 2, IOK_WDT, 0);
	io_map(cpu, v->ipr_reg, 4, IOK_IPR, 0);
	for (i = 0; i < 2; i++)
		if (v->ctl_reg[i] >= 0)
			io_map(cpu, v->ctl_reg[i], 1, IOK_CTL, i);
}

void H8500::init(const H8500::Bus *wiring)
{
	init_model(wiring, H8500_H8510);
}

void H8500::init_model(const H8500::Bus *wiring, int model)
{
	*this = H8500{};
	bus = *wiring;
	var = h8500_variant(model);
	io_build(this);
}

void H8500::map(uint32_t base, uint32_t size, uint8_t *data, bool writable)
{
	Region *g;
	if (region_count >= H8500_MAX_REGIONS)
		return;
	g = &regions[region_count++];
	g->base = base;
	g->size = size;
	g->data = data;
	g->writable = writable;
}

void H8500::reset()
{
	const H8500::Variant *v = var;
	int i;

	sr = 0x0700;
	cp = dp = ep = tp = br = 0;
	sleeping = false;
	no_irq = false;
	irq_req = 0;
	irq_pend[0] = irq_pend[1] = irq_pend[2] = 0;

	io = {};
	for (i = 1; i <= v->port_count; i++)
		if (v->port_ddr[i] >= 0)
			io[v->port_ddr[i]] = v->port_ddr_reset[i];
	if (v->wcr_reg >= 0)
		io[v->wcr_reg] = 0xf3;
	if (v->arbt_reg >= 0)
	{
		io[v->arbt_reg] = 0xff;
		io[v->ar3t_reg] = 0x00;
	}
	update_bus(this);
	if (v->tmr_reg >= 0)
	{
		io[v->tmr_reg + T_TCSR] = 0x10;
		io[v->tmr_reg + T_TCORA] = io[v->tmr_reg + T_TCORB] = 0xff;
	}
	if (v->pwm_reg >= 0)
		memset(&io[v->pwm_reg + P_OCR0], 0xff, 6);
	if (v->isp_reg >= 0)
		io[v->isp_ctl_reg + C_ICSR] = 0x20;
	if (v->sys_reg >= 0)
	{
		io[v->sys_reg + Y_RAMCR] = 0xff;
		io[v->sys_reg + Y_MDCR] = 0xc0 | v->mode;
		io[v->sys_reg + Y_SBYCR] = 0x7f;
		io[v->sys_reg + Y_RSTCSRL] = 0x3f;
	}
	for (i = 0; i < v->frt_count; i++)
	{
		int b = v->frt_reg[i];
		io[b + F_OCRAH] = io[b + F_OCRAL] = 0xff;
		io[b + F_OCRBH] = io[b + F_OCRBL] = 0xff;
	}
	for (i = 0; i < v->sci_count; i++)
	{
		int b = v->sci_reg[i];
		io[b + S_SSR] = 0x84;
		io[b + S_BRR] = 0xff;
		io[b + S_TDR] = 0xff;
	}

	memset(frt_count, 0, sizeof(frt_count));
	std::ranges::fill(frt_prescale, 0);
	std::ranges::fill(frt_temp, 0);
	tmr_count = 0;
	tmr_prescale = 0;
	wdt_prescale = 0;
	adc_busy = 0;
	adc_channel = 0;
	memset(sci, 0, sizeof(sci));
	pwm_count = 0;
	pwm_temp = 0;
	pwm_prescale = 0;

	for (i = 1; i <= v->port_count; i++)
	{
		if (v->port_dr[i] < 0)
			continue;
		port_out[i] = 0xffff;
		port_update(this, i);
	}
	if (v->isp_reg >= 0 && isp.reset)
		isp.reset(bus.user, true);

	cp = mem_read16(0);
	pc = mem_read16(2);
	bus_states = 0;
}

int H8500::step()
{
	int took;

	if (!no_irq)
	{
		int level;
		int vector = irq_select(&level);
		if (vector >= 0)
		{
			bus_states = 0;
			take_interrupt(vector, level);
			took = H8500_IRQ_STATES + (int)bus_states;
			bus_states = 0;
			cycles += took;
			peripherals_tick(took);
			return took;
		}
	}
	no_irq = false;

	if (sleeping)
	{
		cycles++;
		peripherals_tick(1);
		return 1;
	}

	took = exec_one();
	if (took < 1)
		took = 1;
	cycles += took;
	peripherals_tick(took);
	return took;
}

int H8500::run(int budget)
{
	int ran = 0;
#ifdef SCEMU_H8500_JIT
	if (jit && jit_enabled)
		return jit_run(budget);
#endif
	while (ran < budget)
		ran += step();
	return ran;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	H8500 *cpu = static_cast<H8500 *>(user);
	cpu->irq_ready = false;
	update_bus(cpu);
	cpu->bus_states = 0;
	cpu->jit_pending = 0;
	cpu->jit_limit = 0;
	cpu->jit_deadline = 0;
	return true;
}

void H8500::state(StateRegistry *reg)
{
	reg->var(1, pc);
	reg->var(2, sr);
	reg->var(3, cp);
	reg->var(4, dp);
	reg->var(5, ep);
	reg->var(6, tp);
	reg->var(7, br);
	reg->array(8, r);
	reg->flag(9, sleeping);
	reg->var(10, irq_lines);
	reg->var(11, irq_req);
	reg->array(12, irq_pend);
	reg->flag(13, no_irq);
	reg->array(14, io);
	reg->block(15, frt_count, var->frt_count);
	reg->block(16, frt_prescale, var->frt_count);
	if (var->frt_temp)
		reg->block(17, frt_temp, var->frt_count);
	reg->var(18, tmr_count);
	reg->var(19, tmr_prescale);
	reg->var(20, wdt_prescale);
	reg->var(21, adc_busy);
	reg->var(22, adc_channel);
	reg->field(23, sci, 2, &sci[0].rx_byte);
	reg->flag_field(24, sci, 2, &sci[0].rx_pending);
	reg->field(25, sci, 2, &sci[0].tx_timer);
	reg->field(26, sci, 2, &sci[0].tx_shift);
	reg->field(27, sci, 2, &sci[0].ssr_read);
	reg->flag_field(28, sci, 2, &sci[0].tx_busy);
	reg->flag_field(29, sci, 2, &sci[0].tdr_new);
	reg->block(30, port_out, (size_t)var->port_count + 1);
	if (var->ram_size)
		reg->block(31, iram.data(), var->ram_size);
	reg->var(32, cycles);
	if (var->pwm_reg >= 0)
	{
		reg->var(33, pwm_count);
		reg->var(34, pwm_temp);
		reg->var(35, pwm_prescale);
	}
	reg->after_load(state_restored, this);
}
}
