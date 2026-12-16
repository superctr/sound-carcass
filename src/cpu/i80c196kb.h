#ifndef SCEMU_I80C196KB_H
#define SCEMU_I80C196KB_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::cpu
{

/*
 * The Intel 80C196KB, little-endian, 16-bit address space.  The core owns the
 * whole chip: the CPU, the register file and the SFRs in 00-FF (with the
 * register windows WSR selects), the interrupt controller, Timer1 and Timer2,
 * the HSI unit with its FIFO, the HSO unit with its CAM, the PWM output, the
 * A/D converter, the serial port, the watchdog and ports 0-2.  It reaches the
 * board through I80c196kb::Bus.
 *
 * Time is state times (the crystal halved: 8 MHz on a 16 MHz S-760 or SP-700,
 * 6 MHz on the 12 MHz S-770).  Instruction times are those of a 16-bit bus
 * without wait states.  Timer1 counts every eight states from reset.
 *
 * Two address spaces leave the chip: instruction fetches (the INST pin high:
 * opcodes and the operand bytes that follow them) and data accesses (operands,
 * the stack, the interrupt vectors and the CCB).  A board that does not decode
 * INST maps the same memory into both.  Data addresses 00-FF never leave the
 * chip; instruction fetches there do.
 *
 * Memory the core may touch directly is mapped in 256-byte pages, separately
 * for fetches, data reads and data writes; any other address goes through the
 * callbacks.  Words are little-endian and aligned: the core clears bit 0 of
 * every word address, as the chip's own word accesses do.
 */

class I80c196kb
{
public:
	struct Bus
	{
		/* instruction stream, for addresses outside the fetch pages */
		uint8_t (*fetch)(void *user, uint16_t address);

		/* data space, for addresses 0100-FFFF outside the data pages; read16
		 * and write16 get an even address and may be nullptr (two byte accesses) */
		uint8_t (*read8)(void *user, uint16_t address);
		uint16_t (*read16)(void *user, uint16_t address);
		void (*write8)(void *user, uint16_t address, uint8_t data);
		void (*write16)(void *user, uint16_t address, uint16_t data);

		/* the levels on the pins of port 0, 1 or 2 (nullptr reads FF) */
		uint8_t (*read_port)(void *user, int port);
		/* port 1 or 2's latch after a write */
		void (*write_port)(void *user, int port, uint8_t latch);

		/* a 10-bit conversion of ACH0-ACH7 */
		uint16_t (*read_adc)(void *user, int channel);

		/* HSO.0-HSO.5 after a change */
		void (*hso)(void *user, uint8_t pins);

		/* a frame leaves the serial port; ninth is the ninth data bit in modes
		 * 2 and 3 (TB8 or the parity bit) */
		void (*serial_tx)(void *user, uint8_t data, bool ninth);

		/* the chip pulled RESET low: the RST instruction, IDLPD with a bad key,
		 * or the watchdog.  The core has already reset itself. */
		void (*reset_out)(void *user);

		/* For tests: when set, every SFR byte a CPU access reads (00-17) is
		 * passed through it after the core's own side effects. */
		uint8_t (*sfr_read)(void *user, uint8_t address, uint8_t value);

		void *user;
	};

	/* pins the board drives; edges are taken at the current time */
	enum Pin
	{
		EXTINT = 0,   /* P2.2: EXTINT1, and EXTINT when IOC1.1 is clear */
		ACH7,         /* P0.7: EXTINT when IOC1.1 is set */
		NMI,
		HSI0,
		HSI1,
		HSI2,
		HSI3,
		T2CLK,        /* P2.3 */
		T2RST,        /* P2.4 */
		T2UPDN,       /* P2.6: Timer2 counts down while high, with IOC2.1 */
		T2CAP,        /* P2.7: rising edges capture Timer2 */
		PIN_COUNT
	};

	/* interrupt sources, as the vector numbers: 0-7 through 2000-200E, 8-15
	 * through 2030-203E */
	enum Interrupt
	{
		INT_TIMER = 0,
		INT_AD,
		INT_HSI_DATA,
		INT_HSO,
		INT_HSI0,
		INT_SWT,
		INT_SERIAL,
		INT_EXTINT,
		INT_TI,
		INT_RI,
		INT_HSI4,
		INT_T2CAP,
		INT_T2OVF,
		INT_EXTINT1,
		INT_HSI_FULL,
		INT_NMI
	};

	static constexpr int PAGES = 256;

	struct Cam
	{
		uint8_t command;
		uint16_t time;
		uint64_t due;           /* Timer1 entries: the state its match falls on */
	};

	void init(const Bus *wiring);

	/* Map memory for direct access.  base and size are multiples of 256; data
	 * maps the bytes the CPU sees at base.  Fetch and data maps are separate;
	 * a data map with writable false takes reads only, and writes to it go to
	 * the callbacks.  Pages below 0100 never apply to data accesses. */
	void map_fetch(uint16_t base, uint32_t size, const uint8_t *data);
	void map_data(uint16_t base, uint32_t size, uint8_t *data, bool writable);
	void unmap(uint16_t base, uint32_t size);

	/* The RESET pin: every SFR to its reset value, the CCB read from 2018 and
	 * execution from 2080.  The register file keeps its contents. */
	void reset();

	/* Execute one instruction (or take an interrupt, or idle up to the next
	 * peripheral event); returns the states it took. */
	int step();

	/* Run until at least `states` have elapsed; returns the number actually run,
	 * so the caller can carry the overshoot. */
	int run(int budget);

	/* A pin's level, Pin. */
	void set_pin(int pin, bool level);
	/* HSI.0-HSI.3 at once, bit per pin: pins changing together share one FIFO entry. */
	void set_hsi(uint8_t levels);
	/* Wire the PWM output (P2.5) to HSI pins, bit per pin; the core times those
	 * edges itself.  Zero disconnects. */
	void pwm_to_hsi(uint8_t hsi_pins);
	/* The PWM output's level now: P2.5 when IOC1.0 selects it. */
	bool pwm_level() const;

	/* A whole frame arrives at the serial receiver (modes 1-3). */
	void serial_rx(uint8_t data, bool ninth);

	/* Timer1 and Timer2 now. */
	uint16_t timer1_count() const;
	uint16_t timer2_count() const;

	/* The SFRs as an instruction reads and writes them (with side effects, in
	 * the current window), and the whole 00-FF space the same way. */
	uint8_t sfr_read(uint8_t address);
	void sfr_write(uint8_t address, uint8_t data);

	/* Take interrupt `source` now, whatever the masks say, as the interrupt
	 * controller would; for replaying a trace.  Returns the states it took. */
	int interrupt(int source);

	void state(core::StateRegistry *registry);

	Bus bus;
	const uint8_t *fetch_page[PAGES];
	const uint8_t *read_page[PAGES];
	uint8_t *write_page[PAGES];

	/* CPU; reg[] is the whole 00-FF space, 18-FF the register file */
	uint16_t pc;
	uint16_t psw;           /* the low byte is INT_MASK */
	std::array<uint8_t, 256> reg;
	uint8_t wsr;
	uint8_t ccr;
	uint8_t int_pend, int_pend1, int_mask1;
	bool no_irq;            /* the next instruction runs before any interrupt */
	bool idle, powerdown;
	uint16_t pins;          /* the I80C196KB_* levels, bit per pin */

	/* Timer1 counts (states - t1_origin) / 8 plus t1_add */
	uint64_t t1_origin;
	uint16_t t1_add;
	uint64_t t1_ovf;        /* the state Timer1 next wraps to zero */
	uint16_t timer2, t2_capture;
	uint8_t ioc0, ioc1, ioc2;
	uint8_t ios0, ios1, ios2;

	/* HSI: the holding register and the FIFO behind it */
	uint8_t hsi_mode;
	uint8_t hsi_status;     /* event bits of the holding register */
	uint16_t hsi_time;
	bool hsi_held;
	uint8_t hsi_count;
	uint16_t hsi_fifo_time[7];
	uint8_t hsi_fifo_bits[7];
	uint8_t hsi_div[4];

	/* HSO: the holding register and the CAM */
	uint8_t hso_command;
	uint16_t hso_time;
	uint8_t hso_hold_command;
	uint16_t hso_hold_time;
	bool hso_held;
	uint64_t hso_load;      /* the state the holding register enters the CAM */
	std::array<Cam, 8> cam;
	uint8_t cam_used;       /* bit per entry */

	/* PWM: the counter runs from t1_origin, a period of 256 or 512 states;
	 * a write to PWM_CONTROL at pwm_written takes over from pwm_latch at the
	 * next period */
	uint8_t pwm_control, pwm_latch;
	uint64_t pwm_written;
	uint8_t pwm_hsi;        /* HSI pins the PWM output drives */
	uint64_t pwm_next;      /* the next edge, when pwm_hsi is set */

	/* A/D */
	uint8_t ad_command;
	uint16_t ad_result;
	uint64_t ad_done;       /* 0 while idle */

	/* serial port */
	uint8_t sp_con, sp_stat;
	uint8_t sbuf_rx, sbuf_tx;
	uint16_t baud;
	bool baud_high;
	uint8_t tx_shift;
	bool tx_ninth;
	bool tx_busy, tx_pending;
	uint64_t tx_ti, tx_end;  /* TI at the stop bit, the line free after it */

	/* watchdog: armed by 1E E1, expires 65536 states after the last clear */
	uint8_t wdt_last;
	bool wdt_armed;
	uint64_t wdt_clear;

	/* ports */
	uint8_t port1, port2;
	uint8_t port_driven[3]; /* pins the board drives over a quasi-bidirectional latch */

	/* time */
	uint64_t states;
	uint64_t next_event;
};

}

#endif
