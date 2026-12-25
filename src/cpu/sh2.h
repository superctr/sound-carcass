#ifndef SCEMU_SH2_H
#define SCEMU_SH2_H

#include <array>
#include <memory>
#include <cstdint>
#include <cstddef>

/*
 * Hitachi SH-2 of the SH7010 group (SH7016/SH7017), the SH7042 of the
 * SH7040 series, or the SH7034 of the SH7030 series, an SH-1 (set_model): 32-bit addresses,
 * big-endian, with the on-chip peripherals the SC-8850 uses — the interrupt
 * controller, the two serial ports, the multifunction timer, the watchdog,
 * the DMA controller, the mid-speed A/D converter, the I/O ports, the bus
 * state controller's register file and the on-chip RAM.  The board is reached
 * through Sh2::Bus; the register block at FFFF8000-FFFF87FF and the on-chip
 * RAM at FFFFF000 never leave the core.
 *
 * Time is φ cycles (28.224 MHz on the SC-8850).  All state is plain data; a
 * snapshot is a copy of the struct with the bus and the region pointers put
 * back.
 */

#include "core/owned.h"
#include "core/idle.h"
#include "cpu/sh7042.h"
#include "cpu/sh7034.h"
#include "cpu/sh7709.h"

namespace scemu::core
{
class JitAlloc;
class StateRegistry;
}

namespace scemu::cpu
{

/* Memory the core may touch directly, bypassing the bus callbacks. */
constexpr int SH2_MAX_REGIONS = 8;

enum
{
	SH2_IRQ0 = 0, SH2_IRQ1, SH2_IRQ2, SH2_IRQ3,
	SH2_IRQ4, SH2_IRQ5, SH2_IRQ6, SH2_IRQ7,
	SH2_NMI = 8
};

enum
{
	SH2_PORT_A = 0,
	SH2_PORT_B,
	SH2_PORT_E,
	SH2_PORT_F,
	SH2_PORT_C,
	SH2_PORT_D
};

enum
{
	SH2_MODEL_SH7016 = 0,
	SH2_MODEL_SH7042,
	SH2_MODEL_SH7042A,
	SH2_MODEL_SH7034,
	SH2_MODEL_SH7709
};

enum
{
	SH2_SCI0 = 0,
	SH2_SCI1 = 1
};

constexpr int SH2_CODE_SHIFT = 8;

constexpr uint32_t SH2_IO_BASE = 0xffff8000u;
constexpr uint32_t SH2_IO_END = 0xffff8800u;
constexpr uint32_t SH2_RAM_BASE = 0xfffff000u;
constexpr uint32_t SH2_RAM_SIZE = 0x1000u;

struct sh2_jit;
/* frees a translator's tables; its code is the board's JitAlloc's */
struct Sh2JitFree
{
	void operator()(sh2_jit *j) const;
};

class Sh2
{
public:
	struct Bus
	{
		uint8_t (*read8)(void *user, uint32_t address);
		uint16_t (*read16)(void *user, uint32_t address);
		uint32_t (*read32)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		void (*write16)(void *user, uint32_t address, uint16_t data);
		void (*write32)(void *user, uint32_t address, uint32_t data);

		/* pins of a port, and the data/direction pair after a write; the SH7042's
		 * ports B, C, E and F come through here as SH2_PORT_B, _C, _E and _F */
		uint16_t (*read_port)(void *user, int port);
		void (*write_port)(void *user, int port, uint16_t data, uint16_t ior);

		/* a 10-bit conversion result for AN0-AN3, or AN0-AN7 on the SH7042 */
		uint16_t (*read_adc)(void *user, int channel);

		/* a byte leaves a serial transmitter, after its bit time */
		void (*sci_tx)(void *user, int channel, uint8_t byte);

		void *user;
	};

	/* What the SH7042 reaches the board by beyond Sh2::Bus, set with
	 * set_bus_ext; the callbacks take Sh2::Bus's user. */
	struct BusExt
	{
		/* the 32-bit ports A and D: the pins, and the data/direction pair after a
		 * write; on the SH7709 every port, SH7709_PORT_A to _SC, as the pins and
		 * the data/control register pair (sh7709.h) */
		uint32_t (*read_port32)(void *user, int port);
		void (*write_port32)(void *user, int port, uint32_t data, uint32_t ior);

		/* single address transfers: the device behind DACK on the transfer's one
		 * side; width is 1, 2 or 4 bytes */
		uint32_t (*dma_device_read)(void *user, int channel, int width);
		void (*dma_device_write)(void *user, int channel, int width, uint32_t data);

		/* the SH7709: DACK before the access it marks in a dual address
		 * transfer, and a serial channel's TxD level as it changes (sh7709.h) */
		void (*dma_dack)(void *user, int channel);
		void (*sci_txd)(void *user, int channel, bool level);
	};

	struct Region
	{
		uint32_t base;
		uint32_t size;
		uint8_t *data;
		bool writable;
		bool bypass;
	};

	struct Sci
	{
		uint8_t smr, brr, scr, tdr, ssr, rdr;
		uint8_t ssr_read;
		uint8_t tx_shift;
		uint32_t tx_timer;
		bool tx_busy;
		uint8_t rx_byte;
		bool rx_pending;
		bool int_rxi, int_txi, int_tei, int_eri;
	};

	struct MtuChannel
	{
		uint8_t tcr, tmdr, tiorh, tiorl, tier, tsr;
		uint16_t tcnt;
		uint16_t tgr[4];
		uint32_t prescale;
		bool active;
	};

	struct DmaChannel
	{
		uint32_t sar, dar, chcr;
		uint32_t dmatcr;
		uint32_t count;
		uint32_t timer;
		bool active;
		bool int_te;
	};

	void init(const Bus *wiring);


	/* Which chip the core is: SH2_MODEL_SH7016 (the default), SH2_MODEL_SH7042 (the
	 * high-speed A/D converter), SH2_MODEL_SH7042A (the A mask, with two
	 * mid-speed converters) or SH2_MODEL_SH7034 (the SH-1 with the integrated
	 * timer pulse unit, whose 28-bit address space leaves A27 undecoded: the
	 * registers answer at 05FFFE00, the 4 kB of RAM at 07FFF000, and the board
	 * maps the mask ROM, a read-only region, at 0) or SH2_MODEL_SH7709 (the
	 * SH-3, sh7709.h).  Called after init and
	 * before reset and any map. */
	void set_model(int which);
	void set_bus_ext(const BusExt *wiring);

	/* The cycles taking an interrupt costs: 8 by default, 10 on the SH7034, where the manual
	 * gives 10 to 11 with one-state stack and vector accesses.  MAME's cores take no time. */
	void set_interrupt_cycles(int count);

	/* The states one bus cycle takes for code fetched from an area (address bits 26 to 24), as the
	 * board's wait controller sets them: an instruction there costs that many times its cycles.
	 * 1 by default; data accesses are not charged.  Set before anything runs. */
	void set_fetch_states(int area, int states);

	/* The cycles a data access to an area (address bits 26 to 24) adds to its instruction, by width: a
	 * byte, a word and a long, as the board's bus sets them.  0 by default.  For areas that hold memory;
	 * set before anything runs. */
	void set_data_states(int area, int byte, int word, int lng);

	/* The DREQ0 and DREQ1 pins of the SH7042's, SH7034's and SH7709's DMAC, true while the request is
	 * asserted: a request is its assertion (low level) or its falling edge as
	 * the channel's DS bit says. */
	void set_dreq(int channel, bool state);
	void map(uint32_t base, uint32_t size, uint8_t *data, bool writable);

	/* the regions over data (every region for nullptr) reached through the bus instead, or directly again; true when one
	 * changed */
	bool bypass(const uint8_t *data, bool bypass);
	void reset();

	/* Execute one instruction — a delayed branch and its slot count as one, since
	 * no interrupt may fall between them — or take a pending interrupt, or idle
	 * one cycle in SLEEP; returns the φ cycles it took. */
	int step();

	/* Run until at least `budget` φ cycles have elapsed; returns the number
	 * actually run, so the caller can carry the overshoot. */
	int run(int budget);

	/* External interrupt pins, level: IRQ0-IRQ7 and NMI. */
	void set_irq(int line, bool state);

	/* A whole byte arrives at a serial receiver. */
	void sci_rx(int channel, uint8_t byte);

	/* The core reads and writes its own register block through these; the board
	 * uses them for tests and for the boot snapshot. */
	uint32_t io_read(uint32_t address, int width);
	void io_write(uint32_t address, int width, uint32_t data);

	/* The dynamic translator: attached to a core after its regions are mapped,
	 * it takes over run while jit_enabled is set.  Translated code is taken
	 * from the mapped regions, writable ones included: a write to memory that
	 * translated code was read from, by the core or through jit_written,
	 * drops the blocks built from writable memory before they run again.
	 * Remapping a region means flushing or attaching again.  On a
	 * host sljit cannot generate 64-bit code for, attaching fails and the
	 * interpreter stays. */
	bool jit_attach(core::JitAlloc *alloc);
	void jit_detach();
	void jit_flush();

	/* the board has written size bytes at address behind the core's back */
	void jit_written(uint32_t address, uint32_t size);
	void jit_remap();
	size_t jit_code_size() const;
	size_t jit_block_count() const;

	/* blocks run, instructions handed to the interpreter, interrupts taken, peripheral flushes */
	void jit_stats(uint64_t out[4]) const;

	void state(core::StateRegistry *reg);

	/* The core's internals a translator drives: the bus, one instruction of the
	 * interpreter, the interrupt controller and the peripheral clock. */
	uint8_t mem_read8(uint32_t addr);
	uint16_t mem_read16(uint32_t addr);
	uint32_t mem_read32(uint32_t addr);
	void mem_write8(uint32_t addr, uint8_t data);
	void mem_write16(uint32_t addr, uint16_t data);
	void mem_write32(uint32_t addr, uint32_t data);

	/* One instruction.  A delayed branch leaves cpu->delay set and cpu->pc at the
	 * slot; the next call runs the slot and lands on cpu->delay_target.  No
	 * interrupt may be taken while cpu->delay is set. */
	int exec_one();

	void peripherals_tick(uint32_t elapsed);
	uint32_t tick_horizon();

	int irq_select(int *out_level);

	/* the idle probe (core/idle.h): what it compares at a turn, and what it is told of an access */
	size_t idle_regs(uint32_t *out) const;
	void idle_access(uint32_t addr, int width, bool write);
	/* the halfword at addr where it is plain memory, read without reaching the bus */
	bool idle_peek16(uint32_t addr, uint16_t *op);
	bool idle_visit(uint64_t now, core::IdleProbe::Turn *turn);
	core::IdleProbe::Check idle_check(core::IdleProbe::Turn *turn);
	void idle_point(int left, uint64_t *event);
	void take_interrupt(int vector, int level);
	void exception(int vector, uint32_t ret_pc, int level);
	int vector_level(int vector) const;

	void mac_l(uint32_t a, uint32_t b);
	void mac_w(uint16_t a, uint16_t b);
	void div1(int m, int n);

	int jit_run(int budget);

	/* What the variant parts (sh7042.c, sh7034.c, sh7709.c) take from the shared part of the core. */
	void intc_raise(int vector);
	void intc_clear(int vector);
	void intc_set(int vector, bool state);
	void irq_pins_update();

	/* a pin changes: the peripherals catch up with a translated run first */
	void pin_sync();

	uint8_t sci_read(int ch, int reg);
	void sci_write(int ch, int reg, uint8_t data);
	void sci_update(int ch, uint32_t elapsed);
	uint32_t sci_horizon(int ch);
	void sci_dma_ack(int ch, bool receive);

	void wdt_update(uint32_t elapsed);
	uint32_t wdt_horizon();
	void wdt_write16(uint16_t data);
	void wdt_reset_write16(uint16_t data);

	Bus bus;
	BusExt ext;
	uint8_t model;
	uint32_t amask;
	Region regions[SH2_MAX_REGIONS];
	int region_count;

	/* CPU */
	std::array<uint32_t, 16> r;
	uint32_t sr, gbr, vbr, mach, macl, pr, pc;
	uint32_t delay_target;
	bool delay;
	bool sleeping;
	bool irq_hold;
	bool hold_enable;
	uint8_t int_cycles;
	uint8_t fetch_states[8];
	uint8_t data_states[3][8];
	bool data_timed;
	uint32_t bus_extra;

	/* interrupt controller */
	uint16_t ipr[8];
	uint16_t icr, isr;
	std::array<uint32_t, 8> pending;
	uint8_t irq_line;
	bool nmi_line, nmi_pending;

	/* serial */
	std::array<Sci, 2> sci;

	/* multifunction timer */
	std::array<MtuChannel, 3> mtu;
	uint8_t tsyr;

	/* watchdog */
	uint8_t wtcsr, wtcnt, rstcsr;
	uint32_t wdt_prescale;
	bool wdt_int;

	/* A/D */
	uint16_t addr_[4];
	uint8_t adcsr, adcr;
	uint32_t adc_timer;
	bool adc_int;

	/* DMA */
	std::array<DmaChannel, 2> dma;
	uint16_t dmaor;

	/* I/O ports */
	uint16_t padr, paior, pacr1, pacr2;
	uint16_t pbdr, pbior, pbcr1, pbcr2;
	uint16_t pedr, peior, pecr1, pecr2;
	uint16_t port_out[3];

	/* bus state controller and the cache control register, stored only */
	uint16_t bcr1, bcr2, wcr1, wcr2, dcr, rtcsr, rtcnt, rtcor;
	uint16_t ccr;

	std::array<uint8_t, SH2_RAM_SIZE> ram;

	/* the SH7042's peripherals, in use when model is not SH2_MODEL_SH7016 */
	Sh7042 x;

	/* the SH7034's peripherals, in use when model is SH2_MODEL_SH7034 */
	Sh7034 y;

	/* the SH7709's CPU additions and peripherals, in use when model is SH2_MODEL_SH7709 */
	Sh7709 z;

	/* time */
	uint64_t cycles;

	/* the dynamic translator (sh2_jit.c), when attached */
	core::Owned<sh2_jit, Sh2JitFree> jit;
	bool jit_enabled;
	bool irq_ready;
	uint32_t jit_pending;
	uint32_t jit_limit;
	uint64_t jit_deadline;
	/* inside a translated access to memory: cycles already counts jit_pending,
	 * which the peripherals have not seen; a pin changed there: the limit is
	 * computed again */
	bool jit_ahead;
	bool jit_resync;

	/* one byte per 1 << SH2_CODE_SHIFT bytes of the address space, set where
	 * translated code or a constant folded into it was read from writable
	 * memory; a write there sets code_dirty */
	uint8_t *code_map;
	bool code_dirty;

	/* what the SH7042's timer code derives from its registers, kept to be
	 * checked against them rather than computed again */
	Sh7042Memo xm;

	/* the idle probe, the pc an interrupt returns to, the pc the probe last stepped from and the events since
	 * the watched turn last came round */
	core::IdleProbe idle;
	uint32_t idle_resume;
	uint32_t idle_last;
	uint32_t idle_quiet;
};

}

#endif
