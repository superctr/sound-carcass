#ifndef SCEMU_V50_H
#define SCEMU_V50_H

#include <array>
#include <cstdint>
#include "cpu/necv.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::cpu
{

/*
 * The NEC uPD70216 V50: a V30 (cpu/necv.cpp) on a 16-bit external bus and the
 * chip around it: the system I/O area at FFF0-FFFF, and in I/O pages the
 * program chooses the interrupt controller, the three timer/counters, the
 * asynchronous serial port and the four DMA channels; the wait states of the
 * three memory blocks and of the I/O space, and the refresh of dynamic
 * memory.  Time is CLKOUT, half the frequency at X1.
 */

class V50
{
public:
	struct Bus
	{
		/* memory outside the mapped pages, and the I/O space outside the chip's own; the 16-bit ones are a
		 * word at an even address in one bus cycle, and two bytes where they are nullptr */
		uint8_t (*read8)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		uint16_t (*read16)(void *user, uint32_t address);
		void (*write16)(void *user, uint32_t address, uint16_t data);
		uint8_t (*in8)(void *user, uint16_t port);
		void (*out8)(void *user, uint16_t port, uint8_t data);
		uint16_t (*in16)(void *user, uint16_t port);
		void (*out16)(void *user, uint16_t port, uint16_t data);
		/* TOUT1 (where OPCN puts it on its pin) and TOUT2 change */
		void (*tout)(void *user, int counter, bool level);
		/* a frame leaves TXD at the end of its stop bit */
		void (*uart_tx)(void *user, uint8_t data);
		/* the device's side of a DMA transfer, and the end of channel n's service */
		uint16_t (*dma_read)(void *user, int channel);
		void (*dma_write)(void *user, int channel, uint16_t data);
		void (*dma_end)(void *user, int channel);
		/* the vector an external controller on INTPn gives */
		uint8_t (*slave_vector)(void *user, int line);
		void *user;
	};

	/* one timer/counter: ce is the count of the down counter, 65536 or 10000 for a loaded 0; in mode 3 the
	 * clocks left of the half period */
	struct Counter
	{
		uint8_t control;
		uint16_t cr;
		uint32_t ce, period;
		uint64_t last;
		bool out, gate;
		bool load, running, armed, null_count;
		uint8_t low;
		bool write_high, read_high;
		uint8_t latched;
		uint16_t latch;
		bool status_latched;
		uint8_t status;
	};

	struct Icu
	{
		uint8_t irr, imr, isr, lines;
		uint8_t iw1, vector, slaves, iw4;
		uint8_t expect;
		uint8_t lowest;
		bool read_isr, poll, exceptional, rotate_self;
	};

	struct Scu
	{
		uint8_t smd, scm, simk;
		uint8_t srb, stb, errors;
		bool rx_full, tx_full, tx_used, break_in;
		bool shifting;
		uint8_t shift;
		uint64_t shift_end;
	};

	struct DmaChannel
	{
		uint32_t base_address, address;
		uint16_t base_count, count;
		uint8_t mode;
	};

	struct Dma
	{
		std::array<DmaChannel, 4> channel;
		uint8_t select;
		bool base_only;
		uint8_t control[2];
		uint8_t ended, mask, lines;
		uint8_t lowest;
		int8_t active;
		bool yield;
	};

	void init(const Bus *wiring);
	/* the RESET pin: PS:PC to FFFF:0000, the system I/O area to its reset values */
	void reset();
	/* Execute one instruction, one DMA transfer or an interrupt's entry; returns its clocks, 0 in HALT. */
	int step();
	/* Run until the clock reaches `until`. */
	void run(uint64_t until);
	uint64_t clock() const { return cpu.cycles; }
	/* the pins: NMI (rising edge), INTP1-INTP7, TCTL2, rising edges on TCLK, DMARQ0-DMARQ3 */
	void set_nmi(bool level);
	void set_intp(int line, bool level);
	void set_tctl2(bool level);
	void tclk(uint32_t edges);
	void set_dmarq(int channel, bool level);
	/* a frame arrives at RXD, or a break begins and ends */
	void uart_rx(uint8_t data);
	void uart_break(bool level);
	/* whether the receive buffer holds a frame not yet read */
	bool uart_rx_full() const { return scu.rx_full; }
	/* the length of a frame in clocks as the mode and counter 1 set it, 0 without a running counter */
	uint32_t uart_frame() const;
	/* whether the program lets the other side send, as the SRDY pin would say where OPCN selects it */
	bool uart_ready() const;
	/* an I/O port as an instruction reaches it, the chip's own or the board's */
	uint8_t io_read(uint16_t port);
	void io_write(uint16_t port, uint8_t data);
	void state(core::StateRegistry *reg);
	void idle_attach(core::IdleProbe *probe);

	V30 cpu;
	Bus bus;

	/* the system I/O area */
	uint8_t opcn, opsel, opha, dula, iula, tula, sula;
	uint8_t wcy1, wcy2, wmb, rfc, tcks;

	std::array<Counter, 3> counter;
	Icu icu;
	Scu scu;
	Dma dma;

	uint8_t intp;
	bool nmi_level, nmi_pending;
	/* the controller asks the CPU for an interrupt */
	bool irq;

	/* refresh requests waiting for the bus, and the clock of the next one */
	uint8_t refresh_waiting;
	uint64_t refresh_next;

	uint64_t next_event;

	/* the idle probe the board keeps for the chip (core/idle.h, attached after init; nullptr without one), the
	 * address an interrupt returns to, the address the probe last stepped from and the events since the watched
	 * turn last came round; a program that refreshes memory is never skipped */
	core::IdleProbe *idle;
	uint32_t idle_resume;
	uint32_t idle_last;
	uint32_t idle_quiet;

	/* what the chip does not model, and what refresh has cost, for tests and logs */
	uint32_t unimplemented;
	uint64_t refresh_cycles, refresh_clocks;
};

}

#endif
