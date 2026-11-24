#ifndef SCEMU_S7_GA_H
#define SCEMU_S7_GA_H

#include <stdint.h>
#include <stdbool.h>
#include "cpu/i80c196kb.h"

/* The S-7xx's CPU gate array (HG62E33): the 80C196KB's bus in sixteen 16 KB windows (four for instruction fetches,
 * four for data, the last data window the board's I/O), the 1 MB of CPU DRAM, the interrupt sources on EXTINT1 with
 * the vector the gate array answers at 203A, the DMA between DRAM, the sampler chips' wave port, the floppy and the
 * SCSI controllers, and the MIDI UART.  Registers 0100-011F; time is the CPU's state clock.
 *
 * A bank value's bit 10 selects the board's boot space (ROM, flash), bits 0-9 a 1 KB page: the window's offset is added
 * to page << 10, twenty bits.  The board says what the boot space holds through boot_page, and answers the rest of it
 * and the I/O window through its own bus callbacks. */

#define S7_GA_DRAM_SIZE 0x100000u
#define S7_GA_REGS 16

enum
{
	S7_GA_IRQ_FDC = 0,
	S7_GA_IRQ_SAMPLER = 2,
	S7_GA_IRQ_DMA = 4,
	S7_GA_IRQ_MIDI_RX = 6
};

enum
{
	S7_GA_DEVICE_FDC,
	S7_GA_DEVICE_SCSI
};

typedef struct s7_ga_link
{
	/* the boot space's 256-byte page at a 20-bit address, for direct access; NULL where boot_read and boot_write
	 * answer it */
	const uint8_t *(*boot_page)(void *user, uint32_t address);
	uint8_t (*boot_read)(void *user, uint32_t address);
	void (*boot_write)(void *user, uint32_t address, uint8_t data);
	/* the I/O window, C000-FFFF of the data space: a word at an even address, the lanes `mask` names */
	uint16_t (*io_read)(void *user, uint16_t address, uint16_t mask);
	void (*io_write)(void *user, uint16_t address, uint16_t data, uint16_t mask);
	/* a DMA byte from or to a device (device to memory or the wave port, and back) */
	uint8_t (*dma_read)(void *user, int device);
	void (*dma_write)(void *user, int device, uint8_t data);
	/* the sampler chips' wave port */
	uint16_t (*wave_read)(void *user);
	void (*wave_write)(void *user, uint16_t data);
	/* the FDC's TC: low as a transfer starts, high at its end */
	void (*tc)(void *user, bool state);
	/* a byte leaves the MIDI UART */
	void (*midi_tx)(void *user, uint8_t data);
	void *user;
} s7_ga_link_t;

typedef struct s7_ga
{
	s7_ga_link_t link;
	i80c196kb_t *cpu;
	uint8_t *dram;
	uint32_t bit_states;        /* a MIDI bit in states */

	uint16_t regs[S7_GA_REGS];
	uint8_t pending;
	bool line;

	uint8_t dma_ctrl;
	uint32_t dma_addr;
	uint16_t dma_count;
	bool dma_active;
	bool dreq[2];
	uint16_t wave_word;
	bool in_service;

	uint8_t midi_rx;
	bool midi_rx_full;
	uint64_t tx_free;

	/* for tests: every access of the CPU to the registers and the I/O window, as it happens */
	void (*trace)(void *user, uint64_t states, bool write, uint16_t address, uint16_t data, uint16_t mask);
	void *trace_user;
} s7_ga_t;

/* `clock` the CPU's state clock in Hz; the gate array owns no memory, the board gives it the DRAM */
void s7_ga_init(s7_ga_t *ga, i80c196kb_t *cpu, uint8_t *dram, uint32_t clock, const s7_ga_link_t *link);
void s7_ga_reset(s7_ga_t *ga);

/* the CPU's bus as the gate array decodes it, for i80c196kb_init; the board adds its ports and pins */
void s7_ga_bus(s7_ga_t *ga, i80c196kb_bus_t *bus);
/* the CPU's pages for its windows, after a reset or a state's load (a bank register's write does it itself) */
void s7_ga_map(s7_ga_t *ga);

/* the bank register of a window: fetch or data, CPU address */
static inline uint16_t s7_ga_bank(const s7_ga_t *ga, bool fetch, uint16_t address)
{
	return ga->regs[(fetch ? 0 : 4) + (address >> 14)];
}
static inline bool s7_ga_boot(uint16_t bank) { return (bank & 0x400) != 0; }
static inline uint32_t s7_ga_address(uint16_t bank, uint16_t address)
{
	return (((uint32_t)(bank & 0x3ff) << 10) + (address & 0x3fff)) & 0xfffff;
}

/* the registers at 0100-011F, `offset` in words, with the byte lanes of `mask` */
/* the digital receiver's lines on the panel's port B: locked, emphasis, the rate found */
static inline bool s7_digital_rate_ok(uint32_t rate) { return rate == 0 || rate == 44100 || rate == 48000 || rate == 32000; }
static inline uint8_t s7_digital_status(uint32_t rate, bool emphasis)
{
	return !rate ? 0x00 : (uint8_t)(0x80 | (emphasis ? 0x40 : 0x00) | (rate == 48000 ? 0x10 : rate == 32000 ? 0x18 : 0x00));
}

uint16_t s7_ga_read(s7_ga_t *ga, unsigned offset, uint16_t mask);
uint16_t s7_ga_peek(const s7_ga_t *ga, unsigned offset);
void s7_ga_write(s7_ga_t *ga, unsigned offset, uint16_t data, uint16_t mask);

/* the vector the gate array puts on the bus at 203A while a source is active, else -1 */
int s7_ga_vector(const s7_ga_t *ga);

/* an interrupt source's level */
void s7_ga_irq(s7_ga_t *ga, int source, bool state);

/* a device's DMA request; the transfer moves what it can at once */
void s7_ga_dreq(s7_ga_t *ga, int device, bool state);
void s7_ga_dma_service(s7_ga_t *ga);

/* a MIDI byte arrives: false while the last is still unread */
bool s7_ga_midi_rx(s7_ga_t *ga, uint8_t data);

struct state_registry;
void s7_ga_state(s7_ga_t *ga, struct state_registry *reg);

#endif
