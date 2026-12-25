#ifndef SCEMU_SH7709_H
#define SCEMU_SH7709_H

#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::cpu
{

/*
 * The SH7709, an SH-3, as a model of the SH-2 core (cpu->set_model(
 * SH2_MODEL_SH7709) after init, before reset and map).
 *
 * Addresses: P0-P3 fold to 29 bits physical before they reach Sh2::Bus and
 * the mapped regions, so the board maps physical addresses (the flash at 0,
 * SDRAM at 08000000, devices in areas 5 and 6).  The on-chip registers at
 * FFFFFxxx and in area 1 (A40000xx) never leave the core.  No MMU, no cache.
 *
 * Time: Sh2::run counts internal clock (Iφ) cycles; the peripheral clock is
 * derived from FRQCR.
 *
 * Pins and serial channels:
 *  - cpu->set_irq(SH2_IRQ0..SH2_IRQ5, asserted): IRQ0-5, true while the
 *    request is asserted (the pin low); ICR1 picks edge or level.
 *  - sh7709_set_pint(cpu, n, level): PINT0-15, level the pin's level (true
 *    high); ICR2 picks the level that requests, PINTER enables.
 *  - Sh2::BusExt.read_port32(user, port) returns a port's pin levels, and
 *    write_port32(user, port, data, ctrl) follows every write of its data or
 *    control register: data = PxDR, ctrl = PxCR (two bits a pin: 00 other
 *    function, 01 output, 10 input with pull-up, 11 input).
 *  - Sh2::Bus.sci_tx(user, channel, byte) at the end of a byte's frame, and
 *    cpu->sci_rx(channel, byte), with channel SH7709_SCI, SH7709_IRDA or
 *    SH7709_SCIF; received bytes arrive at the line's rate, the first at once
 *    (sh7709_sci_rx_room).
 *  - Sh2::BusExt.sci_txd(user, channel, level): a channel's TxD as it
 *    changes, true high: the start bit, the data, parity and stop bits of each
 *    frame at their bit times.  Only while the callback is set.
 *  - sh7709_dreq(cpu, channel, level): DREQ0 and DREQ1, level the pin's level
 *    (true high; the request is low, or its falling edge by CHCR.DS);
 *    cpu->set_dreq(channel, asserted) reaches it too.  A dual address
 *    transfer on an external request calls Sh2::BusExt.dma_dack(user,
 *    channel) before the access DACK marks (the read, or the write by
 *    CHCR.AM); single address transfers reach the device with DACK through
 *    dma_device_read and dma_device_write.
 *  - sh7709_adtrg(cpu, level): ADTRG, true high; a falling edge starts the
 *    A/D converter when ADCR's TRGE bits are both set.  Each conversion asks
 *    Sh2::Bus.read_adc(user, channel) for AN0-AN7's ten bits.
 *  - The compare match timer requests the transfers of the DMAC channels
 *    whose request source is 1111, 32 compare matches at a time.
 */

enum
{
	SH7709_PORT_A = 0,
	SH7709_PORT_B,
	SH7709_PORT_C,
	SH7709_PORT_D,
	SH7709_PORT_E,
	SH7709_PORT_F,
	SH7709_PORT_G,
	SH7709_PORT_H,
	SH7709_PORT_J,
	SH7709_PORT_K,
	SH7709_PORT_L,
	SH7709_PORT_SC,
	SH7709_PORTS
};

enum
{
	SH7709_SCI = 0,
	SH7709_IRDA = 1,
	SH7709_SCIF = 2
};

#define SH7709_FIFO 16
#define SH7709_P4_SIZE 0x200
#define SH7709_A1_SIZE 0x200

class Sh2;

#define SH7709_DMA_IDLE (-1)
#define SH7709_DMA_GAP (-2)

/* PINT0-15: the pin's level, true high */
struct Sh7709
{
	/* a serial channel: the SCI, or the IrDA channel and the SCIF as UARTs with
	 * 16-byte FIFOs; times are in clock units (Sh7709.ifc a cycle) */
	struct Serial
	{
		uint8_t smr, brr, scr, tdr, rdr, fcr;
		uint16_t ssr, ssr_read;
		uint8_t tx_fifo[SH7709_FIFO], rx_fifo[SH7709_FIFO], rx_err[SH7709_FIFO];
		uint8_t tx_head, tx_count, rx_head, rx_count;
		uint8_t tx_shift;
		bool tx_busy;
		uint64_t tx_timer;
		/* bytes the board has sent, arriving one a frame */
		uint8_t rx_in[SH7709_FIFO];
		uint8_t rx_in_head, rx_in_count;
		uint64_t rx_wait;
		bool dr_armed;
		uint64_t dr_timer;
		/* TxD: its level, the frame's bits still to go out (LSB next) and the
		 * time to the next change */
		bool line;
		uint8_t line_left;
		uint16_t line_bits;
		uint64_t line_timer;
	};

	struct Tmu
	{
		uint32_t tcor, tcnt;
		uint16_t tcr;
		uint64_t phase;
	};

	/* a DMAC channel */
	struct Dma
	{
		uint32_t sar, dar, tcr, chcr;
		/* channel 2's reload: SAR as written, and the units since */
		uint32_t sar_start, units;
		/* a falling edge of DREQ waiting, or a burst it started */
		bool edge;
		bool te_read;
	};

	/* the CPU's own beyond the SH-2's: the bank of R0-R7 that SR.RB does not
	 * select, SSR and SPC, and the exception event registers */
	uint32_t bank[8];
	uint32_t ssr, spc;
	uint32_t expevt, intevt, intevt2, tra;

	/* the clock: a cycle is ifc units, a peripheral clock cycle pfc, a
	 * bus clock (CKIO) cycle bfc */
	uint8_t ifc, pfc, bfc;

	/* interrupt sources requesting, one bit each in the default order */
	uint64_t req;

	/* interrupt controller */
	uint16_t icr0, icr1, icr2, pinter;
	uint16_t ipr[5];
	uint8_t irr0;
	uint8_t irq_pins;
	uint16_t pint_pins;

	/* timers */
	uint8_t tocr, tstr;
	uint32_t tcpr2;
	Tmu tmu[3];

	/* watchdog */
	uint8_t wtcnt, wtcsr;
	uint64_t wdt_phase;

	/* serial channels */
	Serial ser[3];

	/* DMAC: the channel whose unit holds the bus (SH7709_DMA_GAP while the
	 * CPU has its cycle between units, SH7709_DMA_IDLE), the time left of it,
	 * the round robin's first channel, the DREQ pins (true high) */
	Dma dma[4];
	uint16_t dmaor;
	uint8_t dmaor_read;
	uint8_t dreq_pins;
	int8_t dma_bus;
	uint8_t dma_first;
	uint64_t dma_timer;

	/* the compare match timer: its registers, and while it runs (CMSTR's
	 * STR set and a DMAC channel waiting on it) the time of 32 matches in
	 * clock units and how far into them it is; zero while it stops */
	uint16_t cmstr, cmcsr, cmcnt, cmcor;
	uint64_t cmt_period, cmt_phase;

	/* A/D: the data registers as the chip holds them (left-aligned), the
	 * lower byte's latch, the channel converting and the time to its end */
	uint16_t addr[4];
	uint8_t adcsr, adcr, adtemp, adc_ch;
	bool adf_read, adtrg;
	uint64_t adc_timer;

	/* inside a tick, how far into it the serial channel's event is that
	 * calls the board (which may start the A/D through ADTRG, ticked after
	 * the serial channels); zero outside */
	uint64_t tick_at;

	/* ports: control and data registers, A to L and SC */
	uint16_t pcr[SH7709_PORTS];
	uint8_t pdr[SH7709_PORTS];

	/* what only stores: the P4 block from FFFFFE00 and area 1 from 04000000 */
	uint8_t p4[SH7709_P4_SIZE];
	uint8_t a1[SH7709_A1_SIZE];
};

void sh7709_set_pint(Sh2 *cpu, int n, bool level);

/* DREQ0-1 and ADTRG: the pin's level, true high */
void sh7709_dreq(Sh2 *cpu, int channel, bool level);
void sh7709_adtrg(Sh2 *cpu, bool level);

void sh7709_reset(Sh2 *cpu);
uint32_t sh7709_io_read(Sh2 *cpu, uint32_t addr, int width);
void sh7709_io_write(Sh2 *cpu, uint32_t addr, int width, uint32_t data);
void sh7709_tick(Sh2 *cpu, uint32_t cycles);
uint32_t sh7709_horizon(Sh2 *cpu);
void sh7709_irq_changed(Sh2 *cpu, int line, bool state);
void sh7709_nmi_changed(Sh2 *cpu, bool state);
int sh7709_irq_select(Sh2 *cpu, int *out_level);
void sh7709_take_interrupt(Sh2 *cpu, int code, int level);
void sh7709_exception(Sh2 *cpu, uint32_t code, uint32_t ret_pc);
void sh7709_set_sr(Sh2 *cpu, uint32_t sr);
void sh7709_sci_rx(Sh2 *cpu, int channel, uint8_t byte);

/* how many more bytes Sh2::sci_rx takes on a channel now: the line holds
 * SH7709_FIFO, which arrive one a frame apart, and a byte sent to a full line is lost */
int sh7709_sci_rx_room(const Sh2 *cpu, int channel);
void sh7709_state(Sh2 *cpu, core::StateRegistry *reg);

}

#endif
