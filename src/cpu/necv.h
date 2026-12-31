#ifndef SCEMU_NECV_H
#define SCEMU_NECV_H

#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
class IdleProbe;
}

namespace scemu::cpu
{

/*
 * The NEC V-series CPU core of the V25 family: the V20/V30 native instruction
 * set, the V25/V35 additions (register banks, BRKCS, TSKSW, RETRBI, FINT,
 * BTCLR) and, by variant, a part's own additions.  The core is the CPU alone:
 * a chip (cpu/v50.cpp, cpu/v25.cpp) wraps it with its special function registers, interrupt
 * controller and peripherals, and reaches memory and I/O through Necv::Bus.
 *
 * The general registers live where the part keeps them, in a register file
 * of banks of 32 bytes; the V55PI's is 16 banks in its own 512-byte space.
 * Time is the system clock phi.  Instruction times follow the part's timing
 * table for an 8- or 16-bit external bus with the wait states of the block
 * an operand lies in.
 */

constexpr int NECV_PAGE_SHIFT = 12;
constexpr uint32_t NECV_PAGES = 1u << (24 - NECV_PAGE_SHIFT);
constexpr int NECV_RF_SIZE = 512;
constexpr int NECV_BANK_SIZE = 32;

/* register file offsets within a bank */
enum
{
	NECV_DS2 = 0x00, NECV_VPC = 0x02, NECV_DS3 = 0x02, NECV_PSW_SAVE = 0x04, NECV_PC_SAVE = 0x06,
	NECV_DS0 = 0x08, NECV_SS = 0x0a, NECV_PS = 0x0c, NECV_DS1 = 0x0e,
	NECV_IY = 0x10, NECV_IX = 0x12, NECV_BP = 0x14, NECV_SP = 0x16,
	NECV_BW = 0x18, NECV_DW = 0x1a, NECV_CW = 0x1c, NECV_AW = 0x1e
};

/* PSW bits */
enum
{
	NECV_F_CY = 0x0001, NECV_F_IBRK = 0x0002, NECV_F_P = 0x0004, NECV_F_AC = 0x0010,
	NECV_F_Z = 0x0040, NECV_F_S = 0x0080, NECV_F_BRK = 0x0100, NECV_F_IE = 0x0200,
	NECV_F_DIR = 0x0400, NECV_F_V = 0x0800, NECV_F_RB = 0xf000
};

/* software interrupt vectors */
enum
{
	NECV_VEC_DIVIDE = 0, NECV_VEC_BRK = 1, NECV_VEC_NMI = 2, NECV_VEC_BRK3 = 3, NECV_VEC_BRKV = 4,
	NECV_VEC_CHKIND = 5, NECV_VEC_IO = 6, NECV_VEC_FPO = 7
};

class Necv
{
public:
	enum class Variant { V55PI = 0, V30, V25 };

	struct Bus
	{
		/* memory at a physical address (24 bits), outside the mapped pages; fetch8 may be nullptr (read8) */
		uint8_t (*fetch8)(void *user, uint32_t address);
		uint8_t (*read8)(void *user, uint32_t address);
		void (*write8)(void *user, uint32_t address, uint8_t data);
		/* the I/O space */
		uint8_t (*in8)(void *user, uint16_t port);
		void (*out8)(void *user, uint16_t port, uint8_t data);
		/* FINT, and RSTWDT with matching operands */
		void (*fint)(void *user);
		void (*rstwdt)(void *user, uint8_t value);
		void *user;
	};

	void init(Variant kind, const Bus *wiring);
	void reset();
	/* Map memory for direct access, fetches and data: base and size are multiples of 4 KB.  A map
	 * with writable false takes reads only; writes go to the callbacks. */
	void map(uint32_t base, uint32_t size, uint8_t *data, bool writable);
	void map_rom(uint32_t base, uint32_t size, const uint8_t *data);
	void unmap(uint32_t base, uint32_t size);
	/* drops the data accesses of the pages, which then reach the callbacks, and keeps their fetches */
	void unmap_data(uint32_t base, uint32_t size);
	void set_waits(uint32_t base, uint32_t size, unsigned states);
	/* Execute one instruction, its prefixes and one iteration of a repeated one; returns its clocks. */
	int step();
	/* The vectored entry: PSW, PS and the given PC to the stack, IE and BRK cleared, PS:PC from vector n. */
	int vector(unsigned n, uint16_t pc);
	/* The register bank entry of an interrupt or BRKCS: the PSW and the given PC to the new bank's save areas,
	 * IE and BRK cleared, PC from the new bank's vector PC. */
	int bank_entry(unsigned which, uint16_t pc);
	uint16_t psw() const;
	void set_psw(uint16_t psw, bool with_bank);
	uint16_t reg(unsigned offset) const;
	void set_reg(unsigned offset, uint16_t value);
	uint8_t reg8(unsigned index) const;
	uint16_t bank_reg(unsigned which, unsigned offset) const;
	void set_bank_reg(unsigned which, unsigned offset, uint16_t value);
	/* a physical address as the CPU reads it, through the maps or the bus */
	uint8_t read(uint32_t address);
	void write(uint32_t address, uint8_t data);
	void state(core::StateRegistry *reg);

	Bus bus;
	Variant variant;
	const uint8_t *fetch_page[NECV_PAGES];
	const uint8_t *read_page[NECV_PAGES];
	uint8_t *write_page[NECV_PAGES];
	/* the wait states (T) of a bus cycle, a 4 KB page each */
	uint8_t waits[NECV_PAGES];
	bool bus8;
	/* the clocks of a bus cycle without wait states */
	uint8_t bus_states;

	uint8_t rf[NECV_RF_SIZE];
	uint8_t bank;
	uint16_t pc;
	uint8_t cy, p, ac, z, s, v, dir, ie, brk, ibrk;
	bool halted;
	bool stopped;
	bool no_irq;
	uint64_t cycles;

	/* the instruction in progress */
	uint16_t op_pc;
	int8_t seg;
	uint8_t xseg;
	uint8_t xlast;
	bool iram;
	uint8_t rep;
	uint32_t clk;
	uint32_t fetched;
	uint32_t fetch_wait;

	/* the idle probe the chip around the core runs (core/idle.h), told of every access while it probes;
	 * nullptr without one */
	core::IdleProbe *idle;
	size_t idle_regs(uint8_t *out) const;

	/* opcodes the core does not execute, for tests and logs */
	uint32_t unknown;
	uint8_t unknown_op[2];
	uint32_t unknown_at;
};

/*
 * The V30, the CPU of the V50: the V20/V30 instructions alone, on a 16-bit
 * external bus of four-clock cycles.  Instruction times follow the V50's
 * timing table; a word at an odd address takes two bus cycles.  The 8080
 * emulation mode is not executed.
 */
class V30 : public Necv
{
public:
	/* a word at an even address as one bus cycle; a nullptr has it made of the two bytes */
	struct Wide
	{
		uint16_t (*read16)(void *user, uint32_t address);
		void (*write16)(void *user, uint32_t address, uint16_t data);
		uint16_t (*in16)(void *user, uint16_t port);
		void (*out16)(void *user, uint16_t port, uint16_t data);
	};

	void init(const Necv::Bus *wiring, const Wide *words);
	void reset();
	int step();
	int vector(unsigned n, uint16_t pc);
	void set_psw(uint16_t psw, bool with_bank);
	uint16_t read16(uint32_t address);
	void write16(uint32_t address, uint16_t data);
	void state(core::StateRegistry *reg);

	Wide wide;
	/* a repeated block instruction between two iterations */
	bool repeating;
	/* the last instruction was EI, which holds off maskable interrupts alone */
	bool no_int;

	/* the bus clocks of the last instruction's data and of its own bytes */
	uint32_t data_clocks;
	uint32_t fetch_clocks;
};

/*
 * The CPU of the V25 and V25+ (uPD70320, uPD70325): the V25 family's instructions without the V55PI's own, eight
 * register banks in the chip's internal RAM (rf's first 256 bytes, bank 0 at its start), the PSW's bit 15 always set
 * and the user flags F0 and F1 at bits 3 and 5, the I/O instruction trap on vector 19, BTCLR on the special function
 * registers where the chip's IDB puts them.  An external bus cycle is two clocks and its wait states.  Instruction
 * times follow the V25's timing table, its column for the internal RAM enabled or disabled, with the wait states of
 * every external data access the table counts; the internal data area has none.  The chip (cpu/v25.cpp) keeps
 * sfr_base, ram_enabled and io_waits and serves FLAG from f0 and f1.
 */
class Necv25 : public Necv
{
public:
	void init(const Necv::Bus *wiring);
	void reset();
	int step();
	int vector(unsigned n, uint16_t pc);
	int bank_entry(unsigned which, uint16_t pc);
	uint16_t psw() const;
	void set_psw(uint16_t psw, bool with_bank);
	void state(core::StateRegistry *reg);

	/* the special function registers' first address, xxF00 */
	uint32_t sfr_base;
	uint8_t f0, f1;
	/* PRC's RAMEN, and the I/O space's wait states */
	bool ram_enabled;
	uint8_t io_waits;
	/* a repeated block instruction between two iterations */
	bool repeating;

	/* the instruction in progress: the wait states of its data accesses, those of its writes apart, and whether the
	 * table has its writes posted while the internal RAM is disabled */
	uint32_t waited, write_waits;
	bool posted;
};

}

#endif
