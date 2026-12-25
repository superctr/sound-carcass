#ifndef SCEMU_XV_H
#define SCEMU_XV_H

#include <memory>
#include <array>
#include <cstdint>
#include <cstddef>
#include "core/owned.h"
#include "core/jit.h"
#include "core/bus.h"
#include "core/ring.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland XV tone generator (TC223C660CF): 64 voices, a three-word-row effect DSP, one frame per sample. */

enum
{
	XV_OBJECTS = 64,
	XV_FIFO_DEPTH = 512,
	XV_IRQ_REASONS = 16,
	XV_BUSES = 64,
	XV_SENDS = 6,
	XV_CACHE_CELLS = 16,
	XV_CURSOR_MASK = 0x1f,
	XV_GROUP_CELLS = 4,
	XV_CACHE_LEAD_MIN = 13, XV_CACHE_LEAD_MAX = 16,
	XV_LOOP_START_LAG = 3,
	XV_MARK_REACH = 16,
	XV_LAP_TURNED = 0x0080,
	XV_LOOP_COUNTED = 0x0040,
	XV_FETCH_BACKWARD = 0x0020,
	XV_WRAP_REPORTED = 0x0008,
	XV_FETCH_CLEARS = 0x0013,
	XV_FETCH_FLAGS = 0x00ff,
	XV_ACCUMULATOR_TOP = 0xe000,
	XV_CLOCKS_PER_SAMPLE = 768,
	XV_RATE_CODES = 16,
	XV_CELL_BITS = 24,
	XV_DSP_ROWS = 0x400,
	XV_DSP_ROWS_MAPPED = 0x380,
	XV_DSP_ROW_BUDGET = 768,
	XV_RING_CELLS = 0x200,
	XV_WORK_CELLS = 0x100,
	XV_RECORDS = 192,
	XV_ERAM_CELLS = 1 << 19,
	XV_TAPS = 2 * 768,
	XV_SHARED_RETURN_LAG = 2,
	XV_IORAM_WORDS = 0x100,
	XV_SERIAL_OUTS = 5,
	XV_OUTPUTS = 2 * XV_SERIAL_OUTS,
	XV_BANK_BYTE_WIDE = 1,
	XV_HOST_WORDS = XV_DSP_ROWS / 32
};

constexpr uint32_t XV_PHASE_MASK = 0x1fffffu;
constexpr uint32_t XV_PHASE_LAP = 1u << 21;
constexpr uint32_t XV_ADDRESS_MASK = 0x0fffffffu;
constexpr uint32_t XV_PAGE_MASK = 0x000fffffu;
constexpr uint32_t XV_INDEX_MASK = 0x01ffffffu;

enum
{
	XV_IDENTITY = 0x00, XV_MODE = 0x02, XV_DATA_HIGH = 0x04, XV_DATA_LOW = 0x05, XV_ADDRESS = 0x06, XV_FIFO = 0x08, XV_FIFO_CONTROL = 0x09,
	XV_RUN_MASK = 0x0a, XV_RUN_COMMIT = 0x0e, XV_IRQ_MASK = 0x0f, XV_IRQ_ACK = 0x10, XV_IRQ_VOICE = 0x10, XV_STATUS = 0x1b, XV_SWITCH_INDEX = 0x1c,
	XV_XFER_COMMAND = 0x25, XV_WRITE_ADDRESS = 0x26, XV_WRITE_LENGTH = 0x2a, XV_READ_GO = 0x2d, XV_READ_ADDRESS = 0x2e,
	XV_READ_LENGTH = 0x32, XV_COMMAND_STROBE = 0x36,
	XV_OBJECT_BASE = 0x60, XV_OBJECT_END = 0x100
};

enum
{
	XV_VOICE_CONTROL = 0x60, XV_VOICE_CONTROL2 = 0x61, XV_ACCUMULATOR = 0x62, XV_EXPONENTS = 0x63,
	XV_PHASE = 0x70, XV_PITCH_STEP = 0x72, XV_LOOP_FRACTION = 0x74, XV_WAVE_SCALE = 0x76,
	XV_SAMPLE_COUNT = 0x78, XV_PITCH_SLOPE = 0x7c, XV_START = 0x80, XV_LOOP_START = 0x82, XV_END = 0x84,
	XV_FILTER_BAND = 0xb0, XV_FILTER_LOW = 0xb2, XV_PAIR_SMOOTH = 0xb4, XV_FILTER_OUTPUT = 0xb4,
	XV_CUTOFF_RAMP = 0x90, XV_RESONANCE_RAMP = 0x92, XV_AMPLITUDE_RAMP = 0x94, XV_BLOCK_CONTROL = 0x96,
	XV_SEND_PORT_A = 0x98, XV_SEND_PORT_B = 0x9a, XV_PITCH_RAMP = 0x9c,
	XV_CUTOFF_SLOPE = 0xa0, XV_RESONANCE_SLOPE = 0xa2, XV_AMPLITUDE_SLOPE = 0xa4, XV_PARAMETER_SLOPE = 0xa6,
	XV_SEND_SLOPE_A = 0xa8, XV_SEND_SLOPE_B = 0xaa,
	XV_CUTOFF = 0xc0, XV_RESONANCE = 0xc1, XV_AMPLITUDE = 0xc2, XV_PAIR_BOOST = 0xc3, XV_FILTER_TYPE = 0xc4,
	XV_VOICE_OUTPUT = 0xe4, XV_SEND_BASE = 0xf0
};

enum
{
	XV_IRQ_FINISHED = 0, XV_IRQ_PITCH_LANDED = 1, XV_IRQ_CUTOFF_LANDED = 2, XV_IRQ_RESONANCE_LANDED = 3,
	XV_IRQ_AMPLITUDE_LANDED = 4, XV_IRQ_PARAMETER_LANDED = 5, XV_IRQ_SEND_A_LANDED = 6, XV_IRQ_SEND_B_LANDED = 7, XV_IRQ_VOICE_MARKER = 8, XV_IRQ_HOST = 10, XV_IRQ_SWITCH = 14
};

enum
{
	XV_RAMP_CURVE = 0x10, XV_RAMP_EVENT = 0x20, XV_RAMP_REUSE = 0x40, XV_RAMP_HOLD = 0x380,
	XV_PITCH_EVENT = 0x80, XV_PITCH_REUSE = 0x100, XV_PITCH_HOLD = 0x200
};

enum
{
	XV_RAMP_STEPS_FIRST = 1, XV_RAMP_SHORT_END = 2, XV_RAMP_CURVE_LANDS = 4,
	XV_USE_COEFFICIENT = 0, XV_USE_SEND = XV_RAMP_SHORT_END, XV_USE_PARAMETER = XV_RAMP_STEPS_FIRST | XV_RAMP_CURVE_LANDS
};

enum
{
	XV_FILTER_LPF = 0, XV_FILTER_BPF = 1, XV_FILTER_HPF = 2, XV_FILTER_PKG = 3, XV_FILTER_NOTCH = 4,
	XV_FILTER_LOW_SHELF = 5, XV_FILTER_PEAK = 6, XV_FILTER_HIGH_SHELF = 7,
	XV_FILTER_HIGH_POLE = 8, XV_FILTER_LOW_POLE = 9, XV_FILTER_TYPES = 10
};

enum
{
	XV_STRUCTURE_NONE = 0, XV_STRUCTURE_SUM = 1, XV_STRUCTURE_BOOST = 2, XV_STRUCTURE_BOOST_FILTERED = 3,
	XV_STRUCTURE_RING = 7, XV_STRUCTURE_RING_CARRIER = 8, XV_STRUCTURE_RING_FILTERED = 9, XV_STRUCTURE_RING_FILTERED_CARRIER = 10,
	XV_STRUCTURE_RING_BOTH = 11, XV_STRUCTURE_RING_BOTH_CARRIER = 12
};
constexpr uint16_t XV_STRUCTURES = 0x1f8e;

enum { XV_FORMAT_WIDE = 0, XV_FORMAT_DPCM = 1, XV_FORMAT_IDLE = 2, XV_FORMAT_FULL = 3 };

enum { XV_MODE_CLEAR = 0x0040, XV_MODE_READ_STEP = 0x2000, XV_MODE_WRITE_STEP = 0x4000, XV_MODE_STEP_DOWN = 0x8000 };

enum { XV_LOOP_NONE = 0, XV_LOOP_FORWARD = 1, XV_LOOP_ALTERNATE = 2, XV_LOOP_HOLD = 3 };
constexpr int8_t XV_UNCOUNTED = -1, XV_COUNTED = 32;
constexpr int16_t XV_NONE_WAITING = -1;
constexpr int XV_FRACTIONS = 128;
constexpr uint32_t XV_CELL_LAP = 1u << 18;
constexpr int XV_CELL_CLOSED_BIT = 20;
constexpr uint32_t XV_CELL_CLOSED = 1u << XV_CELL_CLOSED_BIT;
constexpr uint32_t XV_STEP_MASK = 0x7ffff;
constexpr int32_t XV_PITCH_MASK = 0x3fffff;
constexpr uint32_t XV_HOLD_COUNT = 0x1fffff, XV_SAMPLE_COUNT_MASK = 0x3fffff;

enum { XV_END_NEVER = 0, XV_END_AT_END = 2 };

enum { XV_SPACE_IRAM = 0x0000, XV_SPACE_PRAM = 0x1000, XV_SPACE_IORAM = 0x2000, XV_SPACE_RECORDS = 0x3000, XV_SPACE_CACHE = 0x3400, XV_SPACE_CACHE_END = 0x3800 };

enum { XV_OUT_SDO4 = 0, XV_OUT_SDO5 = 1, XV_OUT_SDO6 = 2, XV_OUT_SDO7 = 3, XV_OUT_SDO3 = 4 };

enum
{
	XV_IBUS_STATIC = 0x200, XV_IBUS_IRAM_END = 0x280, XV_IBUS_MIX = 0x280, XV_IBUS_TRANSPORT = 0x2c0, XV_IBUS_STAGING = 0x300,
	XV_IBUS_BANK = 0x380, XV_IBUS_BANK_END = 0x3c0, XV_IBUS_SERIAL_CELLS = 0x40,
	XV_IBUS_HIGH_QUARTER = 0x3d5, XV_IBUS_HIGH_HALF = 0x3d6, XV_HIGH_CELLS = 0x40
};

//! Whether a mode-5 predicated row's argument (W1 bits 7:4) raises interrupt reason 10: 2 and 6 do.
static inline bool xv_host_argument(uint16_t w1)
{
	const int argument = (w1 >> 4) & 0xf;
	return argument == 2 || argument == 6;
}

//! The constant cells above the parameter bank: a quarter, a half, zero elsewhere.
static inline int32_t xv_high_cell(int address)
{
	return address == XV_IBUS_HIGH_QUARTER ? 0x20'0000 : address == XV_IBUS_HIGH_HALF ? 0x40'0000 : 0;
}

enum
{
	XV_IO_FAMILY = 0x300, XV_IO_SET_TRANSMIT = 0x100, XV_IO_SET_RECEIVE = 0x200,
	XV_IO_TRANSMIT = 0x080, XV_IO_RECEIVE = 0x090, XV_IO_RECEIVE_AUX = 0x0a0, XV_IO_SDO3 = 0x0b0,
	XV_IO_SDO4 = 0x0c0, XV_IO_SDO7 = 0x0f0, XV_IO_END = 0x3ff
};

enum { XV_MEM_NONE = 0, XV_MEM_STORE_P = 1, XV_MEM_STORE_A = 2, XV_MEM_STORE_B = 3, XV_MEM_READ_R = 4, XV_MEM_READ_S = 5, XV_MEM_READ_M = 6, XV_MEM_READ_C = 7 };

enum { XV_LEFT_ZERO = 0, XV_LEFT_R = 1, XV_LEFT_S = 2, XV_LEFT_M = 3, XV_LEFT_A = 4, XV_LEFT_B = 5, XV_LEFT_MAG_A = 6, XV_LEFT_MAG_B = 7 };
enum { XV_RIGHT_ZERO = 0, XV_RIGHT_A = 1, XV_RIGHT_B = 2, XV_RIGHT_R = 3, XV_RIGHT_K23 = 4, XV_RIGHT_K19 = 5, XV_RIGHT_K15 = 6, XV_RIGHT_P = 7 };

enum { XV_SOURCE_R = 0, XV_SOURCE_S = 1, XV_SOURCE_M = 2, XV_SOURCE_C = 3, XV_SOURCE_A = 4, XV_SOURCE_B = 5, XV_SOURCE_P = 6, XV_SOURCE_ZERO = 7 };

enum { XV_ROW_PLAIN = 0, XV_ROW_PREDICATED = 1, XV_ROW_BRANCH = 2, XV_ROW_JUMP = 3 };

enum
{
	XV_PREDICATE_WRITE = 0, XV_PREDICATE_LEFT = 1, XV_PREDICATE_RIGHT = 2, XV_PREDICATE_SHIFT = 3, XV_PREDICATE_SPECIAL = 4,
	XV_PREDICATE_HOST = 5, XV_PREDICATE_SOURCE = 6, XV_PREDICATE_COEFFICIENT = 7, XV_PREDICATE_PARAMETER = 8, XV_PREDICATE_PARAMETER_STORE = 11
};

enum { XV_SPECIAL_MAX = 0, XV_SPECIAL_MIN = 1, XV_SPECIAL_FEEDBACK = 2, XV_SPECIAL_NORMALIZE = 3, XV_SPECIAL_AND = 4, XV_SPECIAL_OR = 5, XV_SPECIAL_XOR = 6, XV_SPECIAL_COPY = 7 };

enum
{
	XV_XFER_WRITE, XV_XFER_READ, XV_XFER_RETURN, XV_XFER_TAP_FIRST, XV_XFER_TAP_SECOND, XV_XFER_TAP_FRACTION,
	XV_XFER_TAP_FIRST_RETURN, XV_XFER_TAP_SECOND_RETURN
};

/* ---------------------------------------------------------------- the chip */

typedef struct xv_recompiler xv_recompiler_t;

/* frees a recompiler's memory; its compiled code is the allocator's */
struct XvRecompilerFree
{
	void operator()(xv_recompiler_t *rc) const;
};

class Xv
{
public:
	struct Link
	{
		void (*irq)(void *user, bool state);
		uint64_t (*switches)(void *user);
		void (*led)(void *user, unsigned number, uint8_t level);
		void (*lcd)(void *user, unsigned rs, uint8_t data);
		void *user;
	};

	struct DspState
	{
		int32_t acc[2];
		int64_t product;
		int32_t latch[4];
		int32_t flag;
		int32_t last;
		uint8_t flag_carry;
		uint8_t last_carry;
		uint8_t last_hold;
		uint8_t product_shift;
		uint32_t steps;
		uint32_t tap_count;
		uint32_t late_count;
		uint32_t cursor;
		uint32_t work_phase;
	};

	struct Fields
	{
		uint8_t left;
		uint8_t right;
		uint8_t source;
		uint8_t shift;
		bool negate_left;
		bool negate_right;
		bool clamp;
		bool multiply;
		bool cell_coefficient;
		int32_t immediate;
	};

	struct Row
	{
		uint16_t w0;
		uint16_t w1;
		uint16_t operand;
		uint8_t kind;
		uint8_t condition;
		uint8_t predicate;
		uint8_t argument;
		uint16_t target;
		int16_t displacement;
		bool gated;
		bool special;
		bool hold;
		bool wrap;
		bool to_b;
		bool inert;
		uint8_t mode;
		uint16_t address;
		bool second;
		uint8_t mode2;
		uint16_t address2;
		int32_t coefficient;
		Fields fields[2];
	};

	struct Transfer
	{
		uint16_t slot;
		uint8_t kind;
		uint16_t cell;
		uint16_t shared;
		uint32_t offset;
	};

	struct IoReceive
	{
		uint16_t cell;
		int16_t index;
	};

	bool init(const Link *wiring, core::JitAlloc *alloc, const core::Bus *wave_bus, uint32_t clock_hz);
	void reset();
	/* the chip whose transport slots this one's are linked to; run_frame on this one runs the other's frame too */
	void set_link(Xv *partner);
	/* the clock on the CKI pin; a linked chip takes its master's */
	void set_clock(uint32_t hz);
	uint32_t internal_clock() const;
	uint32_t sample_rate() const;
	/* the 512 byte window, byte wide; peek reads without the side effects a read has */
	uint8_t read(uint32_t offset);
	uint8_t peek(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	/* one output sample, the linked chip's included; the five serial outputs' left and right words follow */
	void run_frame();
	/* the voices' pass of a frame, into the mix of buses `claimed` names */
	void run_voices(int64_t *mix, uint64_t &claimed);
	int32_t output(int channel) const;
	/* the panel scanner's pass over the switch lines, which run_frame makes every 4 ms of sample time */
	void scan_switches();
	void frame();
	void serial_out();
	void exchange();
	void run_dsp(const int64_t *mix, uint64_t claimed);
	/* a word of the internal RAM by its own address: the ring's 512, then the static cells */
	uint32_t iram_r(uint16_t address) const;
	int32_t cell_r(uint16_t at) const;
	void cell_w(uint16_t at, int32_t value);
	bool running(int voice) const { return (run_mask >> voice) & 1; }
	void state(core::StateRegistry *reg);

	Link link;
	const core::Bus *wave;             /* the wave bus, a 16-bit cell an address */
	core::JitAlloc *jit;
	core::Owned<xv_recompiler_t, XvRecompilerFree> recompiler;
	uint32_t clock;
	Xv *other;
	Xv *master;
	uint32_t scan_phase;

	core::Owned<uint32_t[]> space;
	core::WindowRing<uint32_t, XV_RING_CELLS> ring;
	std::array<uint32_t, XV_IBUS_IRAM_END - XV_IBUS_STATIC> iram_static;
	std::array<int32_t, 2 * XV_WORK_CELLS> work;
	int32_t *bus;
	int32_t *bus_other;
	DspState dsp;
	uint8_t ramp_phase;

	std::array<uint16_t, 0x100> regs;
	uint16_t object_regs[XV_OBJECTS][XV_OBJECT_END - XV_OBJECT_BASE];
	uint32_t cache[XV_OBJECTS][XV_CACHE_CELLS];
	uint16_t address;
	uint16_t high_latch;
	uint16_t bus_latch;
	uint32_t read_latch;
	bool run_pending;
	uint16_t row_stage[2];
	std::array<uint16_t, XV_FIFO_DEPTH> fifo;
	int fifo_write;
	int fifo_read;
	int scan_select;
	int scan_read;
	int scan_write;
	int led_select;
	std::array<uint16_t, 16> led;
	uint16_t scan[16];
	uint64_t switch_state;
	uint64_t switch_changed;
	uint8_t switch_index;
	uint16_t irq_enable;
	uint16_t irq_pending;
	uint8_t irq_voice[XV_IRQ_REASONS];
	int16_t finished_waiting;
	bool int_state;
	uint64_t run_mask;
	std::array<int8_t, XV_OBJECTS> mark;
	std::array<uint8_t, 4> fetch_mode{ XV_LOOP_FORWARD, XV_LOOP_FORWARD, XV_LOOP_ALTERNATE, XV_LOOP_HOLD };

	std::array<Row, XV_DSP_ROWS> rows;
	int rows_end;
	core::Owned<int32_t[]> eram;
	int32_t *eram_cells;
	uint32_t eram_mask;
	uint32_t address_mask;
	uint8_t byte_wide_bank;
	/* the cells above the parameter bank, constants */
	std::array<int32_t, XV_HIGH_CELLS> high_cells;
	/* the mode-5 rows whose condition held in the sample, a bit a row, and those waiting for reason 10; the row
	 * presented, which word 0x1a reads */
	std::array<uint32_t, XV_HOST_WORDS> host_fired;
	std::array<uint32_t, XV_HOST_WORDS> host_waiting;
	uint32_t host_any;
	uint16_t host_row;
	void fill_constants() { for (int n = 0; n < XV_HIGH_CELLS; n++) high_cells[n] = xv_high_cell(XV_IBUS_BANK_END + n); }
	std::array<int32_t, XV_IBUS_BANK_END - XV_IBUS_BANK> bank;
	std::array<int32_t, XV_IBUS_BANK_END - XV_IBUS_BANK> bank_next;
	uint64_t bank_live;
	uint8_t threshold;
	std::array<uint16_t, XV_TAPS> tap_cell;
	std::array<int32_t, XV_TAPS> tap_delay;
	std::array<uint16_t, XV_TAPS> tap_slot;
	uint16_t late_cell[2];
	Transfer transfers[2 * XV_RECORDS];
	int transfer_count;
	bool transfers_stale;
	Transfer tap_events[5 * XV_TAPS];
	int32_t fetched[XV_RECORDS];
	int32_t tap_fetched[XV_TAPS][2];
	int16_t return_order[2][XV_WORK_CELLS];
	uint16_t io_transmit[XV_IORAM_WORDS];
	int io_transmit_count;
	IoReceive io_receive[XV_IORAM_WORDS];
	int io_receive_count;
	int16_t io_out[XV_OUTPUTS];
	bool io_stale;
	std::array<int32_t, XV_OUTPUTS> out;
	int16_t tap_weights[XV_FRACTIONS + 1][4];
};

uint8_t xv_ramp_threshold(uint8_t phase);
uint32_t xv_bank_slot(int index);

int32_t xv_ramp(int32_t current, int32_t target, uint16_t *control, int32_t *slope, int use, bool event_free, uint8_t threshold, int32_t limit = 0xffff);

/* the effect DSP's rows translated through sljit (xv_drc.c); none where the host has no translator, and then the DSP
   does not run and the serial outputs are zero */
xv_recompiler_t *xv_recompiler_create(Xv *device, core::JitAlloc *jit);
void xv_recompiler_release(xv_recompiler_t *rc);
void xv_recompiler_reset(xv_recompiler_t *rc);
void xv_recompiler_touched(xv_recompiler_t *rc, int row);
bool xv_recompiler_run(xv_recompiler_t *rc);
bool xv_recompiler_failed(const xv_recompiler_t *rc);

}

#endif
