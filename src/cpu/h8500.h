#ifndef SCEMU_H8500_H
#define SCEMU_H8500_H

#include <array>
#include <memory>
#include <cstdint>
#include <cstddef>

#include "core/owned.h"

namespace scemu::core
{
class JitAlloc;
class StateRegistry;
}

namespace scemu::cpu
{

/*
 * The Hitachi H8/500 family in maximum mode, big-endian: the H8/510
 * (HD6415108, 24-bit addresses, a 16-bit bus in mode 4 and an 8-bit one in
 * mode 3), the H8/532 (HD6475328, 20-bit
 * addresses, 8-bit bus) and the H8/570 (20-bit addresses, 16-bit bus).  The
 * core owns everything on the chip — CPU, interrupt controller, the SCIs,
 * the A/D converter, the timers, the watchdog, the I/O ports, the on-chip
 * RAM where the part has one, and the H8/570's ISP registers — and reaches
 * the board through H8500::Bus.  The on-chip register file never reaches
 * the bus.  Which part is which is one H8500::Variant; see
 * docs/h8500_notes.md.
 *
 * Time is φ cycles (the crystal halved: 10 MHz on the SC-88 and the JD-990,
 * 12 MHz on the SC-55mkII).  All state is plain data; a snapshot is a copy
 * of the struct with the bus, the variant and the region pointers put
 * back.
 */

/* Memory the core may touch directly, bypassing the bus callbacks: the
 * program ROM and the SRAM.  Any address outside every region goes through
 * the callbacks. */
constexpr int H8500_MAX_REGIONS = 8;

enum
{
	H8500_IRQ0 = 0,
	H8500_IRQ1,
	H8500_IRQ2,
	H8500_IRQ3,
	H8500_NMI = 7
};

enum
{
	H8500_PORT1 = 1, H8500_PORT2, H8500_PORT3, H8500_PORT4,
	H8500_PORT5, H8500_PORT6, H8500_PORT7, H8500_PORT8, H8500_PORT9,
	H8500_PORT10, H8500_PORT11, H8500_PORT12
};

enum
{
	H8500_SCI1 = 0,
	H8500_SCI2 = 1
};

enum
{
	H8500_H8510 = 0,
	H8500_H8532,
	H8500_H8570,
	H8500_H8510_MODE3
};

/* the H8/510's register file; io[] is sized for it and the others' fit
 * inside */
constexpr int H8500_IO_BASE = 0xfe80;
constexpr int H8500_IO_SIZE = 0x180;

constexpr int H8500_MAX_PORTS = 13;
constexpr int H8500_MAX_FRT = 3;
constexpr int H8500_MAX_SCI = 2;
constexpr int H8500_MAX_IRAM = 0x800;

struct h8500_jit;
/* frees a translator's tables; its code is the board's JitAlloc's */
struct H8500JitFree
{
	void operator()(h8500_jit *j) const;
};

class H8500
{
public:
	struct Bus
	{
		uint8_t (*read8)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		uint16_t (*read16)(void *user, uint32_t address);
		void (*write16)(void *user, uint32_t address, uint16_t data);

		/* pins of a port: the value on the input pins, and the data/direction
		 * registers after a write */
		uint8_t (*read_port)(void *user, int port);
		void (*write_port)(void *user, int port, uint8_t data, uint8_t ddr);

		/* a 10-bit conversion result for AN0-AN7 */
		uint16_t (*read_adc)(void *user, int channel);

		/* a byte leaves a serial transmitter, after its bit time */
		void (*sci_tx)(void *user, int channel, uint8_t byte);

		void *user;
	};

	/* What the H8/570's ISP and PWM timer tell the board, called with bus.user:
	 * the CPU wrote byte `offset` (0-63) of the ISP's data registers, set or
	 * cleared ICSR's reset bit (a reset sets it), or cleared ISF bit n; the PWM
	 * timer's output latch changed.  Set after init_model; any may be
	 * nullptr. */
	struct IspHooks
	{
		void (*dr_write)(void *user, int offset, uint8_t data);
		void (*reset)(void *user, bool held);
		void (*ack)(void *user, int n);
		void (*pwm_out)(void *user, uint8_t odl);
	};

	struct Region
	{
		uint32_t base;
		uint32_t size;
		uint8_t *data;
		bool writable;
	};

	/* Everything that differs between the parts, as plain data: where each
	 * module's registers sit in the register file (offsets from io_base, -1
	 * for a module or register the part does not have), which vector each one
	 * raises, and the vector -> IPR slot table.  Even slots are bits 6-4 of
	 * IPR[slot/2], odd slots bits 2-0; -1 is a source with no programmable
	 * priority.  mirror is a second page the on-chip RAM and register file are
	 * decoded in, 0 for none; ep_pair is a word LDC/STC of EP moving the EP:DP
	 * pair. */
	struct Variant
	{
		uint32_t addr_mask;
		uint16_t io_base, io_size;
		uint16_t ram_base, ram_size;
		uint16_t rom_size;
		uint32_t mirror;
		bool bus8;
		bool ep_pair;
		uint8_t mode;
		int16_t wcr_reg, arbt_reg, ar3t_reg;

		int port_count;
		int16_t port_ddr[H8500_MAX_PORTS];
		int16_t port_dr[H8500_MAX_PORTS];
		uint8_t port_ddr_fixed[H8500_MAX_PORTS];
		uint8_t port_ddr_reset[H8500_MAX_PORTS];
		uint8_t port_mask[H8500_MAX_PORTS];

		int frt_count;
		uint8_t frt_reg[H8500_MAX_FRT];
		uint8_t frt_vector[H8500_MAX_FRT];
		bool frt_temp;

		int16_t tmr_reg;
		uint8_t tmr_vector;

		int sci_count;
		uint8_t sci_reg[H8500_MAX_SCI];
		uint8_t sci_vector[H8500_MAX_SCI];

		uint8_t adc_reg, adc_vector;

		int16_t wdt_reg;
		uint8_t wdt_vector;

		uint8_t ipr_reg;

		int16_t pwm_reg;
		uint8_t pwm_vector;
		int16_t isp_reg, isp_ctl_reg;
		uint8_t isp_vector;
		int16_t sys_reg;

		int irq_pin_count;
		uint8_t irq_vector[4];
		int16_t ctl_reg[2];
		uint8_t ctl_write[2], ctl_read[2];
		uint8_t irq_ctl, irq_ctl_shift;
		uint8_t nmi_ctl, nmi_ctl_bit;

		signed char vector_slot[64];
	};

	/* init is the H8/510; init_model picks the part. */
	void init(const Bus *wiring);
	void init_model(const Bus *wiring, int model);
	void map(uint32_t base, uint32_t size, uint8_t *data, bool writable);
	void reset();
	/* Execute one instruction (or take a pending interrupt, or idle one cycle in
	 * SLEEP); returns the φ cycles it took. */
	int step();
	/* Run until at least `budget` φ cycles have elapsed; returns the number
	 * actually run, so the caller can carry the overshoot. */
	int run(int budget);
	/* The FTI pin of free-running timer n changed level: on the edge TCSR's IEDG
	 * selects, ICR takes the count and ICF is set. */
	void frt_input(int n, bool level);
	/* External interrupt pins, level: IRQ0-IRQ2 and NMI. */
	void set_irq(int line, bool state);
	/* Whether the pin IRQ0-IRQ3 is enabled (IRQCR): an edge on a disabled pin is not latched. */
	bool irq_enabled(int line) const;
	/* A whole byte arrives at a serial receiver. */
	void sci_rx(int channel, uint8_t byte);
	/* The core reads and writes its own register file through these; the board
	 * uses them for tests and for the boot snapshot. */
	uint8_t io_read(uint16_t address);
	void io_write(uint16_t address, uint8_t data);
	/* The H8/570's ISP, from the sub-processor's side: raise ISF bit n (an
	 * interrupt when its IEF bit is set), set or clear ICF bit n, the I/O flag
	 * images IOF2:IOF1:IOF0, and the data registers byte by byte (offset 0-63,
	 * DR0 high byte first; a write from this side is not reported through
	 * isp.dr_write).  The rest is what the CPU has set. */
	void isp_raise(int n);
	void isp_set_icf(int n, bool state);
	void isp_set_iof(uint32_t iof);
	uint8_t isp_dr(int offset) const;
	void isp_dr_write(int offset, uint8_t data);
	uint16_t isp_isf() const;
	uint16_t isp_ief() const;
	uint16_t isp_icf() const;
	uint8_t isp_ipr() const;
	bool isp_reset_held() const;
	/* The dynamic translator: attached to a core after its regions are mapped,
	 * it takes over run while jit_enabled is set.  Translated code is
	 * taken from the read-only regions only and cached for the life of the
	 * attachment, so remapping a region means detaching and attaching again. */
	bool jit_attach(core::JitAlloc *alloc);
	void jit_detach();
	void jit_flush();
	size_t jit_code_size() const;
	size_t jit_block_count() const;
	/* blocks run, instructions handed to the interpreter, interrupts taken, peripheral flushes */
	void jit_stats(uint64_t out[4]) const;
	void state(core::StateRegistry *reg);
	/* The core's internals a translator drives: the bus, one instruction of
	 * the interpreter, the interrupt controller and the peripheral clock, and
	 * what an access or a fetch costs. */
	uint8_t mem_read8(uint32_t addr);
	void mem_write8(uint32_t addr, uint8_t data);
	uint16_t mem_read16(uint32_t addr);
	void mem_write16(uint32_t addr, uint16_t data);
	int32_t onchip(uint32_t addr) const;
	int exec_one();
	void peripherals_tick(uint32_t elapsed);
	uint32_t tick_horizon();
	int irq_select(int *out_level);
	void take_interrupt(int vector, int level);
	void exception(int vector, uint16_t ret_pc, int level);
	int fetch_area(uint32_t addr) const;
	uint32_t access_states(uint32_t addr, int word) const;
	int jit_run(int budget);

	Bus bus;
	IspHooks isp;
	const Variant *var;
	Region regions[H8500_MAX_REGIONS];
	int region_count;

	/* CPU */
	uint16_t pc;
	uint16_t sr;
	uint8_t cp, dp, ep, tp, br;
	uint16_t r[8];
	bool sleeping;

	/* interrupts */
	uint8_t irq_lines;
	uint8_t irq_req;
	uint32_t irq_pend[3];
	bool no_irq;

	/* on-chip register file and the peripherals behind it; io_kind/io_unit
	 * say which module owns each byte of it, filled in from the variant */
	std::array<uint8_t, H8500_IO_SIZE> io;
	std::array<uint8_t, H8500_IO_SIZE> io_kind;
	std::array<uint8_t, H8500_IO_SIZE> io_unit;
	std::array<uint8_t, H8500_MAX_IRAM> iram;
	uint16_t frt_count[H8500_MAX_FRT];
	uint32_t frt_prescale[H8500_MAX_FRT];
	uint8_t frt_temp[H8500_MAX_FRT];
	uint8_t tmr_count;
	uint32_t tmr_prescale;
	uint32_t wdt_prescale;
	uint32_t adc_busy;
	uint8_t adc_channel;
	struct
	{
		uint8_t rx_byte;
		bool rx_pending;
		uint32_t tx_timer;
		uint8_t tx_shift;
		uint8_t ssr_read;
		bool tx_busy;
		bool tdr_new;
	} sci[2];
	uint16_t port_out[H8500_MAX_PORTS];
	uint16_t pwm_count;
	uint8_t pwm_temp;
	uint8_t pwm_prescale;

	/* time; bus_states is what the operand accesses of the instruction in
	 * flight cost beyond the tables.  The bus: waits are the wait states WCR
	 * puts on a 3-state access, byte_top the last address of the H8/510's
	 * 16-bit area (ARBT) and slow_base the first of its 3-state one (AR3T);
	 * bus_gen counts their changes */
	uint64_t cycles;
	uint32_t bus_states;
	uint8_t waits;
	uint32_t byte_top, slow_base;
	uint32_t bus_gen;

	/* the dynamic translator (h8500_jit.c), when attached */
	core::Owned<h8500_jit, H8500JitFree> jit;
	bool jit_enabled;
	bool irq_ready;
	uint32_t jit_pending;
	uint32_t jit_limit;
	uint64_t jit_deadline;
};

const H8500::Variant *h8500_variant(int model);

#ifndef SCEMU_H8500_JIT
inline bool H8500::jit_attach(core::JitAlloc *) { return false; }
inline void H8500::jit_detach() {}
inline void H8500::jit_flush() {}
inline size_t H8500::jit_code_size() const { return 0; }
inline size_t H8500::jit_block_count() const { return 0; }
inline void H8500::jit_stats(uint64_t out[4]) const { out[0] = out[1] = out[2] = out[3] = 0; }
inline int H8500::jit_run(int budget) { int ran = 0; while (ran < budget) ran += step(); return ran; }
#endif

}

#endif
