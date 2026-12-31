#ifndef SCEMU_V25_H
#define SCEMU_V25_H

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
 * The NEC uPD70325 V25+: the V25 CPU (cpu/necv.cpp) with its eight register banks in the 256 bytes of internal RAM,
 * and the chip around it: the special function registers at xxF00-xxFFF and the RAM at xxE00-xxEFF, xx the IDB
 * register's (FF from reset, and always at FFFFF), the interrupt controller with its eight priority levels, register
 * bank switching and macro service, the two timers, the time base counter, the two serial channels with their status
 * registers, the two DMA channels with their linear address registers, ports 0 to 2 and the comparator port T, the
 * wait states of WTC and the HALT and STOP modes.
 *
 * Time is counted in clocks of the crystal halved, fx/2; the system clock fCLK is that divided by 1, 2 or 4 as PRC's
 * PCK selects (4 from reset), and every instruction and peripheral period in fCLK is counted that many times over.
 * Fetches anywhere reach memory; data accesses to the internal data area reach the registers and, with PRC's RAMEN
 * set, the RAM, which the core holds as its register file.
 */

constexpr int V25_SOURCES = 15;
constexpr int V25_PORTS = 3;

/* the maskable sources in the order the controller takes equal priority levels */
enum
{
	V25_INTTU0, V25_INTTU1, V25_INTTU2, V25_INTD0, V25_INTD1, V25_INTP0, V25_INTP1, V25_INTP2,
	V25_INTSER0, V25_INTSR0, V25_INTST0, V25_INTSER1, V25_INTSR1, V25_INTST1, V25_INTTB
};

class V25
{
public:
	struct Bus
	{
		/* memory outside the mapped pages and the I/O space, as the core's */
		uint8_t (*read8)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		uint8_t (*in8)(void *user, uint16_t port);
		void (*out8)(void *user, uint16_t port, uint8_t data);
		/* the levels on port n's pins, 0 or 2, or port 1's P14 to P17 (nullptr reads FF) */
		uint8_t (*read_port)(void *user, int port);
		/* port n's output latch after a write, and the pins driven from it (PM and PMC clear) */
		void (*write_port)(void *user, int port, uint8_t latch, uint8_t outputs);
		/* port T: a bit set where the pin's voltage is above VTH x vref / 16, vref 1 to 16 (nullptr reads 0) */
		uint8_t (*read_pt)(void *user, unsigned vref);
		/* a frame leaves serial channel n at the end of its stop bit */
		void (*uart_tx)(void *user, int channel, uint8_t data);
		void *user;
	};

	struct Timer
	{
		uint16_t tm, md;
		/* the next count edge of TM and of MD (one-shot mode) */
		uint64_t edge, md_edge;
	};

	struct Uart
	{
		uint8_t scm, scc, brg, scs, txb, rxb;
		bool tx_full;
		bool shifting;
		uint8_t shift;
		uint64_t shift_end;
	};

	struct Dma
	{
		uint32_t sar, dar;
		uint16_t tc;
		uint8_t dmac, dmam;
		bool request;
	};

	void init(const Bus *wiring);
	/* the RESET pin: the SFRs to their reset values, PS:PC to FFFF:0000 in bank 7 */
	void reset();
	/* Execute one instruction, a DMA transfer, a macro service or an interrupt's entry, or idle in HALT to the next
	 * event; returns its clocks. */
	int step();
	/* Run until the clock reaches `until`. */
	void run(uint64_t until);
	uint64_t clock() const { return cpu.cycles; }
	/* the pins of port 1's P10 to P13: NMI and INTP0 to INTP2, edges as INTM selects */
	void set_p1(uint8_t levels);
	/* a frame arrives at serial channel n */
	void uart_rx(int channel, uint8_t data);
	/* whether channel n's receive buffer holds a frame not yet read */
	bool uart_rx_full(int channel) const;
	/* the length of one frame of channel n in clocks, as its mode and baud rate set it */
	uint32_t uart_frame(int channel) const;
	/* the internal data area as an instruction reads and writes it: an address in xxE00-xxFFF or FFFFF */
	uint8_t sfr_read(uint32_t address);
	void sfr_write(uint32_t address, uint8_t data);
	/* a maskable source's request flag set, as its peripheral would */
	void request(unsigned source);
	/* source n taken now as the controller takes the one it picks: its macro service, or its vectored or bank-switched
	 * entry with its flag cleared and its level in service; returns the clocks */
	int accept(unsigned source);
	/* the internal data area's base, xxE00 */
	uint32_t idb_base() const { return (uint32_t)idb << 12 | 0xe00u; }
	void state(core::StateRegistry *reg);

	Necv25 cpu;
	Bus bus;

	/* interrupts: the request control and macro service control registers by source */
	uint8_t ic[V25_SOURCES];
	uint8_t msc[V25_SOURCES];
	uint8_t ispr, irqs, intm;
	bool nmi_pending;
	uint8_t p1_pins;

	Timer timer[2];
	uint8_t tmc[2];

	/* the time base counter's interrupt: the clock its interval was last set at */
	uint64_t tb_origin;
	uint64_t tb_seen;

	Uart uart[2];
	std::array<Dma, 2> dma;
	bool dma_pending;
	/* a single-step transfer done, the CPU's instruction next */
	bool dma_yield;

	uint8_t port[V25_PORTS];
	uint8_t pm[V25_PORTS];
	uint8_t pmc[V25_PORTS];
	uint8_t pmt;

	uint8_t prc, rfm, stbc, idb;
	uint16_t wtc;

	uint64_t next_event;

	/* the data maps the internal data area's pages held before the chip took them: the IDB's page, and FFFFF's */
	const uint8_t *page_read[2];
	uint8_t *page_write[2];
	uint32_t page_at[2];
	bool pages_taken;

	/* accesses to what the chip does not model: SFRs and modes, for tests and logs */
	uint32_t unimplemented;
	uint32_t unimplemented_at;
	uint32_t macro_services;
};

}

#endif
