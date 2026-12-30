#ifndef SCEMU_H16_H
#define SCEMU_H16_H

#include <csetjmp>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::cpu
{

/*
 * The Hitachi HD641016 (H16): the CPU, its 1 KB of on-chip RAM that holds the
 * register banks, and the units on the chip: the interrupt controller, two
 * 16-bit timers, two serial channels (ASCI), four DMA channels, and the
 * registers of the chip select, peripheral and memory controllers.  The core
 * reaches the board through H16::Bus, a 24-bit space on a 16-bit big-endian
 * bus; the on-chip RAM and registers never reach it.
 *
 * Time is the CPU's cycle, half the frequency at EXTAL (10 MHz on a 20 MHz
 * crystal).
 */

enum
{
	H16_IRQ0 = 0,
	H16_IRQ1,
	H16_DREQ0,
	H16_DREQ1,
	H16_DREQ2,
	H16_DREQ3
};

constexpr int H16_PAGE_SHIFT = 12;
constexpr uint32_t H16_PAGES = 1u << (24 - H16_PAGE_SHIFT);

class H16
{
public:
	struct Bus
	{
		/* the external space; read16 and write16 are a word at an even address in one bus cycle, and two bytes
		 * where they are nullptr; fetch8 an instruction byte, read8 where it is nullptr */
		uint8_t (*read8)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		uint16_t (*read16)(void *user, uint32_t address);
		void (*write16)(void *user, uint32_t address, uint16_t data);
		uint8_t (*fetch8)(void *user, uint32_t address);
		/* the pins the chip drives: TXD0/TXD1, RTS0/RTS1, TOUT1/TOUT2 (channel 0 or 1) */
		void (*txd)(void *user, int channel, bool level);
		void (*rts)(void *user, int channel, bool level);
		void (*tout)(void *user, int timer, bool level);
		/* the vector an external device gives in the acknowledge cycle of IRQ0 (level 6) or IRQ1 (level 5);
		 * 0x0f where it is nullptr */
		uint8_t (*iack)(void *user, int level);
		void *user;
	};

	struct Operand
	{
		enum : uint8_t { REG, MEM, IMM };
		uint8_t type;
		uint32_t *reg;
		uint32_t value;
	};

	struct Timer
	{
		uint16_t ucr, ccra, ccrb, cntr, str;
		uint8_t str_read;
		uint32_t prescale;
		bool output;
		uint8_t matches;
	};

	struct Asci
	{
		uint8_t st[4], ie[3], md[3];
		uint8_t ctl, tmc, rxs, txs;
		uint8_t rx_buffer, tx_buffer;
		bool tx_full, tx_enabled, rx_enabled;
		uint16_t tx_shift;
		uint8_t tx_bits;
		bool tx_active;
		uint8_t tx_mp;
		uint32_t tx_clock;
		uint16_t rx_shift;
		uint8_t rx_bits, rx_state;
		uint32_t rx_clock;
		bool rxd, cts, dcd;
		uint8_t mp_search;
	};

	struct Dmac
	{
		uint32_t madr, dadr;
		uint16_t etcr, ntcr, chcra, chcrb;
		bool request, chcra_read, end_flag;
	};

	void init(const Bus *wiring);
	/* Map memory for direct access, fetches and data, high byte first: base and size are multiples of 4 KB.
	 * A map with writable false takes reads only; writes go to the callbacks. */
	void map(uint32_t base, uint32_t size, uint8_t *data, bool writable);
	void unmap(uint32_t base, uint32_t size);
	/* the RES pin: the registers to their reset values; the vectors are read when the CPU next runs */
	void reset();
	/* Execute one instruction (with the DMA transfers before it and an exception or interrupt after it), or
	 * sleep up to the next event; returns its cycles.  A string instruction runs to its end or to an interrupt. */
	int step();
	/* Run until at least `budget` cycles have elapsed; returns the number run.  A string instruction stops
	 * between elements at the end of the budget, as for an interrupt, and resumes on the next run. */
	int run(int budget);
	uint64_t clock() const { return cycles; }
	/* the budget a step runs with */
	static constexpr int32_t STEP_BUDGET = 1 << 30;

	/* the pins: NMI (asserted on the edge), IRQ0 and IRQ1 (asserted low), DREQ0-DREQ3 (a request each assert) */
	void set_nmi(bool asserted);
	void set_irq(int line, bool asserted);
	void dreq(int channel);
	/* the serial channels' inputs: RXD, CTS and DCD levels */
	void set_rxd(int channel, bool level);
	void set_cts(int channel, bool level);
	void set_dcd(int channel, bool level);

	/* the registers as a debugger shows them: R0-R15 of the current global bank (R15 the user stack pointer) */
	uint32_t reg(int n) const { return ram[global_base() + (n & 15)]; }
	void set_reg(int n, uint32_t value) { ram[global_base() + (n & 15)] = value; }
	/* an on-chip register as an instruction reaches it, H'000-H'1FF from the start of the area */
	uint16_t io_read16(uint32_t offset);
	void io_write16(uint32_t offset, uint16_t data, uint16_t mask);
	/* the same read as a debugger makes it, leaving every flag and buffer as it is */
	uint16_t io_peek16(uint32_t offset);
	void state(core::StateRegistry *reg);

	Bus bus;
	const uint8_t *read_page[H16_PAGES];
	uint8_t *write_page[H16_PAGES];

	uint32_t ram[256];
	uint32_t pc, ppc, ssp, bsp, ebr, rbr, ibr, cbnr;
	uint16_t sr;
	uint8_t bmr, gbnr, vbnr;
	bool sleeping, reset_pending, trace_pending;
	uint8_t last_access;
	bool in_dma;

	/* interrupts */
	uint16_t ipr[3];
	uint16_t icr;
	uint8_t irq_pins, irq_latch;
	bool nmi_pending;
	uint8_t int_level, int_vector;

	/* chip select, wait state, peripheral and memory controllers */
	uint16_t abr[12];
	uint16_t pcr0, mcr;

	Timer timer[2];
	Asci asci[2];
	Dmac dmac[4];
	uint16_t opcr;
	uint8_t dma_requests;

	/* time: cycles run, and the budget left of the current run */
	uint64_t cycles;
	int32_t icount;

	/* for tests and logs: instructions executed, cycles spent on DMA, accesses to registers the chip does not have */
	uint64_t instructions;
	uint64_t dma_cycles;
	uint32_t unknown;

private:
	enum : uint8_t
	{
		VEC_ILLEGAL = 4,
		VEC_ZERO_DIVIDE = 5,
		VEC_TRAP = 7,
		VEC_PRIVILEGE = 8,
		VEC_TRACE = 9,
		VEC_UNIMPL_C0 = 10,
		VEC_UNIMPL_C8 = 11,
		VEC_ACCESS_LEVEL = 12,
		VEC_BANK_MODE = 13,
		VEC_IRQ1 = 29,
		VEC_IRQ0 = 30,
		VEC_NMI = 31,
		VEC_TRAPA = 32
	};

	uint8_t global_bank_mask() const { return (bmr & 0x10) ? 7 : (2 << (bmr & 3)) - 1; }
	bool ring_mode() const { return (bmr & 0x13) == 0x10; }
	bool supervisor() const { return (sr & 0x2000) != 0; }
	bool privileged_access() const { return supervisor() || in_dma; }
	uint32_t global_base() const { return 0xf0 - ((gbnr & global_bank_mask()) << 4); }
	static uint32_t ring_base(uint32_t n) { return 0x70 - ((n & 7) << 4); }
	uint32_t &greg(int n) { return (n == 15 && supervisor()) ? ssp : ram[global_base() + n]; }
	uint32_t &bank_reg(int bank, int n);
	uint32_t &usp() { return ram[global_base() + 15]; }

	int area_of(uint32_t addr) const;
	uint8_t read8(uint32_t addr);
	uint16_t read16(uint32_t addr);
	uint32_t read32(uint32_t addr);
	void write8(uint32_t addr, uint8_t data);
	void write16(uint32_t addr, uint16_t data);
	void write32(uint32_t addr, uint32_t data);
	uint8_t ext_read8(uint32_t addr);
	uint16_t ext_read16(uint32_t addr);
	void ext_write8(uint32_t addr, uint8_t data);
	void ext_write16(uint32_t addr, uint16_t data);
	uint32_t read_sz(int sz, uint32_t addr);
	void write_sz(int sz, uint32_t addr, uint32_t data);
	uint8_t ram_read8(uint32_t offs);
	void ram_write8(uint32_t offs, uint8_t data);
	bool ram_bank_area(uint32_t offs) const;
	[[noreturn]] void access_violation(bool read);

	uint8_t fetch8();
	uint16_t fetch16();
	uint32_t fetch32();
	uint32_t fetch_sz(int sz);
	void push32(uint32_t data);
	uint16_t pop16();
	uint32_t pop32();

	Operand decode_ea(uint8_t ea, int sz, int bank, bool &abit);
	Operand decode_ea(uint8_t ea, int sz) { bool a; return decode_ea(ea, sz, 0, a); }
	Operand decode_dst(int sz, bool abit);
	uint32_t get_op(const Operand &op, int sz);
	void set_op(const Operand &op, int sz, uint32_t data);
	uint32_t ea_address(const Operand &op);
	[[noreturn]] void fault(uint8_t vector, uint8_t access, uint32_t at);
	[[noreturn]] void illegal() { fault(VEC_ILLEGAL, 0, pc); }
	[[noreturn]] void illegal_at(uint32_t at) { fault(VEC_ILLEGAL, 0, at); }
	[[noreturn]] void privilege() { fault(VEC_PRIVILEGE, 0, ppc); }
	[[noreturn]] void bank_mode_violation() { fault(VEC_BANK_MODE, 0, pc); }
	void require_supervisor() { if (!supervisor()) privilege(); }

	void set_nz(int sz, uint32_t r);
	uint32_t do_add(int sz, uint32_t s, uint32_t d, uint32_t c, bool x);
	uint32_t do_sub(int sz, uint32_t s, uint32_t d, uint32_t c, bool x, bool cmp);
	bool condition(int cc) const;

	void iterate();
	void finish(bool aborted);
	void execute_one();
	void execute_two_operand(uint8_t op);
	void op_shift(int sz, int kind, uint32_t count, const Operand &dst);
	void op_bit(int sz, int kind, uint32_t bitno, const Operand &dst);
	void op_string(uint8_t op);
	void op_bitfield(uint8_t op);
	void op_muldiv(uint8_t op);
	void op_cr(uint8_t op);
	void op_decimal(uint8_t op);
	void op_cgbn(uint8_t op);
	void op_pgbn(uint8_t op);
	void op_icbn();
	void op_dcbn();
	void take_exception(uint8_t vector, uint32_t at);
	void take_bus_exception(uint8_t vector, uint32_t at, uint8_t access);
	void check_interrupts();
	void set_sr(uint16_t data);
	uint32_t read_cr(uint8_t cr);
	void write_cr(uint8_t cr, uint32_t data);
	static int cr_size(uint8_t cr);
	bool interrupt_due() const { return nmi_pending || int_level > ((sr >> 8) & 7); }

	void peripherals_reset();
	void advance_peripherals(uint32_t elapsed);
	uint32_t cycles_to_next_event() const;
	void update_interrupts();
	void dma_service();
	bool dma_transfer(int ch);
	void dma_request(int ch);
	void dma_end(int ch);
	void timer_advance(int ch, uint32_t ticks);
	void timer_match(int ch, bool a);
	uint32_t timer_divider(int ch) const;
	uint32_t asci_bit_cycles(int ch) const;
	uint32_t asci_brg_cycles(int ch) const;
	void asci_advance(int ch, uint32_t elapsed);
	void asci_tx_start(int ch);
	void asci_tx_bit(int ch);
	void asci_rx_bit(int ch, bool bit);
	void asci_rx_char(int ch);
	void asci_command(int ch, uint8_t data);
	void asci_reset(int ch);
	bool asci_sync(int ch) const { return (asci[ch].md[0] & 0xe0) == 0xc0; }
	bool asci_rxint(int ch) const;
	bool asci_txint(int ch) const;
	void txd(int ch, bool level) { if (bus.txd) bus.txd(bus.user, ch, level); }
	void rts(int ch, bool level) { if (bus.rts) bus.rts(bus.user, ch, level); }
	void tout(int ch, bool level) { if (bus.tout) bus.tout(bus.user, ch, level); }

	uint16_t ipr_r(uint32_t offset);
	void ipr_w(uint32_t offset, uint16_t data, uint16_t mask);
	uint8_t asci_r(uint32_t offset);
	void asci_w(uint32_t offset, uint8_t data);
	uint16_t timer_r(uint32_t offset);
	void timer_w(uint32_t offset, uint16_t data, uint16_t mask);
	uint16_t dmac_r(uint32_t offset);
	void dmac_w(uint32_t offset, uint16_t data, uint16_t mask);
	void opcr_w(uint16_t data, uint16_t mask);
	uint8_t io_read8(uint32_t offset);
	void io_write8(uint32_t offset, uint8_t data);

	/* the instruction in flight: the budget before it, whether it was traced, whether it holds off interrupts */
	int32_t insn_before;
	bool insn_trace, insn_inhibit;
	bool peeking;
	uint8_t abort_vector, abort_access;
	uint32_t abort_pc;
	std::jmp_buf abort_jmp;
};

}

#endif
