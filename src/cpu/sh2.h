#ifndef SCEMU_SH2_H
#define SCEMU_SH2_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * Hitachi SH-2 of the SH7010 group (SH7016/SH7017), the SH7042 of the
 * SH7040 series, or the SH7034 of the SH7030 series, an SH-1 (sh2_set_model): 32-bit addresses,
 * big-endian, with the on-chip peripherals the SC-8850 uses — the interrupt
 * controller, the two serial ports, the multifunction timer, the watchdog,
 * the DMA controller, the mid-speed A/D converter, the I/O ports, the bus
 * state controller's register file and the on-chip RAM.  The board is reached
 * through sh2_bus_t; the register block at FFFF8000-FFFF87FF and the on-chip
 * RAM at FFFFF000 never leave the core.
 *
 * Time is φ cycles (28.224 MHz on the SC-8850).  All state is plain data; a
 * snapshot is a copy of the struct with the bus and the region pointers put
 * back.
 */

#include "cpu/sh7042.h"
#include "cpu/sh7034.h"
#include "cpu/sh7709.h"

typedef struct sh2_bus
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
} sh2_bus_t;

/* What the SH7042 reaches the board by beyond sh2_bus_t, set with
 * sh2_set_bus_ext; the callbacks take sh2_bus_t's user. */
typedef struct sh2_bus_ext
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
} sh2_bus_ext_t;

/* Memory the core may touch directly, bypassing the bus callbacks. */
#define SH2_MAX_REGIONS 8

typedef struct sh2_region
{
	uint32_t base;
	uint32_t size;
	uint8_t *data;
	bool writable;
	bool bypass;
} sh2_region_t;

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

#define SH2_CODE_SHIFT 8

#define SH2_IO_BASE 0xffff8000u
#define SH2_IO_END  0xffff8800u
#define SH2_RAM_BASE 0xfffff000u
#define SH2_RAM_SIZE 0x1000u

typedef struct sh2_sci
{
	uint8_t smr, brr, scr, tdr, ssr, rdr;
	uint8_t ssr_read;
	uint8_t tx_shift;
	uint32_t tx_timer;
	bool tx_busy;
	uint8_t rx_byte;
	bool rx_pending;
	bool int_rxi, int_txi, int_tei, int_eri;
} sh2_sci_t;

typedef struct sh2_mtu_channel
{
	uint8_t tcr, tmdr, tiorh, tiorl, tier, tsr;
	uint16_t tcnt;
	uint16_t tgr[4];
	uint32_t prescale;
	bool active;
} sh2_mtu_channel_t;

typedef struct sh2_dma_channel
{
	uint32_t sar, dar, chcr;
	uint32_t dmatcr;
	uint32_t count;
	uint32_t timer;
	bool active;
	bool int_te;
} sh2_dma_channel_t;

typedef struct sh2
{
	sh2_bus_t bus;
	sh2_bus_ext_t ext;
	uint8_t model;
	uint32_t amask;
	sh2_region_t regions[SH2_MAX_REGIONS];
	int region_count;

	/* CPU */
	uint32_t r[16];
	uint32_t sr, gbr, vbr, mach, macl, pr, pc;
	uint32_t delay_target;
	bool delay;
	bool sleeping;
	bool irq_hold;
	bool hold_enable;
	uint8_t int_cycles;
	uint8_t fetch_states[8];

	/* interrupt controller */
	uint16_t ipr[8];
	uint16_t icr, isr;
	uint32_t pending[8];
	uint8_t irq_line;
	bool nmi_line, nmi_pending;

	/* serial */
	sh2_sci_t sci[2];

	/* multifunction timer */
	sh2_mtu_channel_t mtu[3];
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
	sh2_dma_channel_t dma[2];
	uint16_t dmaor;

	/* I/O ports */
	uint16_t padr, paior, pacr1, pacr2;
	uint16_t pbdr, pbior, pbcr1, pbcr2;
	uint16_t pedr, peior, pecr1, pecr2;
	uint16_t port_out[3];

	/* bus state controller and the cache control register, stored only */
	uint16_t bcr1, bcr2, wcr1, wcr2, dcr, rtcsr, rtcnt, rtcor;
	uint16_t ccr;

	uint8_t ram[SH2_RAM_SIZE];

	/* the SH7042's peripherals, in use when model is not SH2_MODEL_SH7016 */
	sh7042_t x;

	/* the SH7034's peripherals, in use when model is SH2_MODEL_SH7034 */
	sh7034_t y;

	/* the SH7709's CPU additions and peripherals, in use when model is SH2_MODEL_SH7709 */
	sh7709_t z;

	/* time */
	uint64_t cycles;

	/* the dynamic translator (sh2_jit.c), when attached */
	struct sh2_jit *jit;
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
	sh7042_memo_t xm;
} sh2_t;

void sh2_init(sh2_t *cpu, const sh2_bus_t *bus);

/* Which chip the core is: SH2_MODEL_SH7016 (the default), SH2_MODEL_SH7042 (the
 * high-speed A/D converter), SH2_MODEL_SH7042A (the A mask, with two
 * mid-speed converters) or SH2_MODEL_SH7034 (the SH-1 with the integrated
 * timer pulse unit, whose 28-bit address space leaves A27 undecoded: the
 * registers answer at 05FFFE00, the 4 kB of RAM at 07FFF000, and the board
 * maps the mask ROM, a read-only region, at 0) or SH2_MODEL_SH7709 (the
 * SH-3, sh7709.h).  Called after sh2_init and
 * before sh2_reset and any sh2_map. */
void sh2_set_model(sh2_t *cpu, int model);
void sh2_set_bus_ext(sh2_t *cpu, const sh2_bus_ext_t *ext);

/* The cycles taking an interrupt costs: 8 by default, 10 on the SH7034, where the manual
 * gives 10 to 11 with one-state stack and vector accesses.  MAME's cores take no time. */
void sh2_set_interrupt_cycles(sh2_t *cpu, int cycles);

/* The states one bus cycle takes for code fetched from an area (address bits 26 to 24), as the
 * board's wait controller sets them: an instruction there costs that many times its cycles.
 * 1 by default; data accesses are not charged.  Set before anything runs. */
void sh2_set_fetch_states(sh2_t *cpu, int area, int states);

/* The DREQ0 and DREQ1 pins of the SH7042's, SH7034's and SH7709's DMAC, true while the request is
 * asserted: a request is its assertion (low level) or its falling edge as
 * the channel's DS bit says. */
void sh2_set_dreq(sh2_t *cpu, int channel, bool state);
void sh2_map(sh2_t *cpu, uint32_t base, uint32_t size, uint8_t *data, bool writable);
/* the regions over data (every region for NULL) reached through the bus instead, or directly again; true when one
 * changed */
bool sh2_bypass(sh2_t *cpu, const uint8_t *data, bool bypass);
void sh2_reset(sh2_t *cpu);

/* Execute one instruction — a delayed branch and its slot count as one, since
 * no interrupt may fall between them — or take a pending interrupt, or idle
 * one cycle in SLEEP; returns the φ cycles it took. */
int sh2_step(sh2_t *cpu);

/* Run until at least `cycles` φ cycles have elapsed; returns the number
 * actually run, so the caller can carry the overshoot. */
int sh2_run(sh2_t *cpu, int cycles);

/* External interrupt pins, level: IRQ0-IRQ7 and NMI. */
void sh2_set_irq(sh2_t *cpu, int line, bool state);

/* A whole byte arrives at a serial receiver. */
void sh2_sci_rx(sh2_t *cpu, int channel, uint8_t byte);

/* The core reads and writes its own register block through these; the board
 * uses them for tests and for the boot snapshot. */
uint32_t sh2_io_read(sh2_t *cpu, uint32_t address, int width);
void sh2_io_write(sh2_t *cpu, uint32_t address, int width, uint32_t data);

/* The dynamic translator: attached to a core after its regions are mapped,
 * it takes over sh2_run while jit_enabled is set.  Translated code is taken
 * from the mapped regions, writable ones included: a write to memory that
 * translated code was read from, by the core or through sh2_jit_written,
 * drops the blocks built from writable memory before they run again.
 * Remapping a region means flushing or attaching again.  On a
 * host sljit cannot generate 64-bit code for, attaching fails and the
 * interpreter stays. */
struct jit_alloc;
bool sh2_jit_attach(sh2_t *cpu, struct jit_alloc *alloc);
void sh2_jit_detach(sh2_t *cpu);
void sh2_jit_flush(sh2_t *cpu);
/* the board has written size bytes at address behind the core's back */
void sh2_jit_written(sh2_t *cpu, uint32_t address, uint32_t size);
void sh2_jit_remap(sh2_t *cpu);
size_t sh2_jit_code_size(const sh2_t *cpu);
size_t sh2_jit_block_count(const sh2_t *cpu);
/* blocks run, instructions handed to the interpreter, interrupts taken, peripheral flushes */
void sh2_jit_stats(const sh2_t *cpu, uint64_t out[4]);

struct state_registry;
void sh2_state(sh2_t *cpu, struct state_registry *reg);

#endif
