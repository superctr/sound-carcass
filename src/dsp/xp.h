#ifndef SCEMU_XP_H
#define SCEMU_XP_H

#include <memory>
#include <array>
#include <cstdint>
#include <cstddef>
#include "core/owned.h"
#include "core/jit.h"
#include "core/bus.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland XP (MBCS30109): 64-voice PCM engine with a 288-slot effect DSP, one frame per sample. */

constexpr int XP_VOICES = 64;
constexpr int XP_BUS_COUNT = 64;
constexpr int XP_OUTPUT_PORTS = 3;
constexpr int XP_OUTPUTS = XP_OUTPUT_PORTS * 2;
constexpr int XP_REGS = 0x2000;
constexpr int XP_DSP_SLOTS = 288;
constexpr int XP_DSP_BUDGET = 256;
constexpr int XP_IRAM_CELLS = 192;
constexpr int XP_ERAM_SIZE = 0x10000;
constexpr int XP_STROBES = 512;
constexpr int XP_STROBES_STATE = 16;
constexpr uint32_t XP_CLOCK = 24576000u;

enum
{
	XP_PAGE_CONTROL = 0x00, XP_PAGE_ADDRESS = 0x01, XP_PAGE_LOOP = 0x02, XP_PAGE_END = 0x03, XP_PAGE_EXPONENTS = 0x04,
	XP_PAGE_PREDICTOR = 0x0c, XP_PAGE_INCREMENT = 0x0d, XP_PAGE_PHASE = 0x0e, XP_PAGE_SERVICE = 0x10,
	XP_PAGE_RESO_TARGET = 0x11, XP_PAGE_PITCH_TARGET = 0x12, XP_PAGE_TVF_TARGET = 0x13,
	XP_PAGE_TVA2_TARGET = 0x14, XP_PAGE_TVA1_TARGET = 0x15,
	XP_PAGE_RESO_CONTROL = 0x16, XP_PAGE_PITCH_CONTROL = 0x17, XP_PAGE_TVF_CONTROL = 0x18,
	XP_PAGE_TVA2_CONTROL = 0x19, XP_PAGE_TVA1_CONTROL = 0x1a,
	XP_PAGE_PITCH_SEED = 0x1b, XP_PAGE_TVF_SEED = 0x1c, XP_PAGE_TVA2_SEED = 0x1d, XP_PAGE_TVA1_SEED = 0x1e,
	XP_PAGE_FILTER = 0x20, XP_PAGE_RESO_SEED = 0x21, XP_PAGE_CUTOFF = 0x22, XP_PAGE_AMPLITUDE = 0x23,
	XP_PAGE_PITCH_STEP = 0x24, XP_PAGE_TVF_STEP = 0x25, XP_PAGE_TVA1_STEP = 0x26, XP_PAGE_SMOOTH = 0x27,
	XP_PAGE_FILTER_BAND = 0x28, XP_PAGE_FILTER_LOW = 0x29, XP_PAGE_OUTPUT = 0x2a
};

enum
{
	XP_CRAM_BASE = 0x2c00, XP_IRAM_BASE = 0x3000, XP_IRAM3_BASE = 0x3200, XP_IRAM3_TARGET_BASE = 0x3300,
	XP_PRAM_BASE = 0x3400, XP_RUN_MASK = 0x3900, XP_ROM_SELECT = 0x3908, XP_READBACK_LOW = 0x3910,
	XP_READBACK_HIGH = 0x3912, XP_HIGHEST_VOICE = 0x3914, XP_DSP_MODE = 0x3916, XP_IRQ_STATUS = 0x3918,
	XP_IRQ_ACK = 0x391a, XP_STATUS = 0x391c, XP_ROM_PAGE = 0x3920, XP_ROM_BANK = 0x3922,
	XP_SERIAL_CONFIG = 0x3924, XP_DSP_CONFIG = 0x3926, XP_IRAM3_RATE = 0x3928, XP_DIAG_SELECT = 0x3930,
	XP_SERIAL_FORMAT = 0x3932, XP_VOICE_SELECT = 0x3934, XP_VOICE_WINDOW = 0x3940, XP_VOICE_WINDOW_END = 0x39f0,
	XP_SEND_WINDOW = 0x39f8, XP_SEND_BASE = 0x3a00, XP_ROM_WINDOW = 0x3c00
};

enum
{
	XP_IRQ_RESO_DONE = 0, XP_IRQ_TVF_DONE = 1, XP_IRQ_PITCH_DONE = 2, XP_IRQ_TVA2_DONE = 3,
	XP_IRQ_VOICE_DONE = 4, XP_IRQ_LOOP_REACHED = 5, XP_IRQ_LOOP_ALTERNATE = 6,
	XP_IRQ_FETCH_OVERLOAD = 7, XP_IRQ_MUTE_CHANGED = 8, XP_IRQ_REASONS = 16
};

enum { XP_IDLE, XP_PRELOAD, XP_INITIALIZE, XP_STARTING, XP_RUNNING };

/* the serial ports the `ext=2` strobes clock out on; port A, the six-line bus of the `ext=1` strobes, is below */
enum { XP_PORT_B, XP_PORT_C, XP_PORT_D };

constexpr int XP_PAGES = 0x2c;

/* the multiply input a slot's col[5:4] selects, and what it selects instead when the function is 0 */
enum { XP_INPUT_PREVIOUS, XP_INPUT_ACC, XP_INPUT_R, XP_INPUT_LATCH };
enum { XP_SPECIAL_NOP, XP_SPECIAL_BRANCH, XP_SPECIAL_INDEXED_READ, XP_SPECIAL_PARALLEL };
enum { XP_LIVE_CRAM = 1, XP_LIVE_OFFSET = 2 };

/* what a clock-driven quantity amounts to in one frame at this rate, given its amount in a frame of 32 kHz, and how many frames a span of 32 kHz frames lasts */
static inline uint32_t xp_per_frame(uint32_t at_32k, uint32_t rate) { return (uint32_t)(((uint64_t)at_32k * 32000u + rate / 2) / rate); }
static inline uint32_t xp_frames_for(uint32_t at_32k, uint32_t rate) { const uint32_t n = (uint32_t)(((uint64_t)at_32k * rate + 16000u) / 32000u); return n ? n : 1; }

class Xp
{
public:
	using FrameFn = void (*)(Xp *xp);

	struct Link
	{
		void (*irq)(void *user, bool state);
		/* a word clocked out on port B, C or D: port * 2 + half, the word with the bits the wire does not carry cleared */
		void (*port_out)(void *user, int port, int32_t word);
		/* port A's input: the word taken at the frame's k-th `ext=1` strobe */
		int32_t (*port_a_in)(void *user, int strobe);
		/* port B's input: the word taken at the k-th three-strobe group */
		int32_t (*port_b_in)(void *user, int group);
		void *user;
	};

	/* a voice: its pages (the host window's 32-bit values, the even half high) and what it keeps outside them */
	struct Voice
	{
		std::array<uint32_t, XP_PAGES> page;
		uint8_t phase;
		uint8_t format;
		uint8_t fade_entry;
		uint8_t preloaded;
		uint8_t advanced;
		int32_t sample;
		uint8_t send_count;
		uint8_t send_word[4];
		uint16_t send_level[4];
	};

	/* One decoded program slot, the input of the schedule pass. */
	struct Slot
	{
		uint8_t st;
		uint8_t word;
		uint8_t input;
		uint8_t function;
		uint8_t ext;
		uint8_t eram_op;
		uint8_t eram_second;
		uint16_t eram_offset;
		uint16_t cram;
		int32_t coefficient;
		int32_t raw;
		int32_t logic;
	};

	/* The datapath registers that live across slots and frames. */
	struct DspState
	{
		int32_t acc;
		int32_t product;
		int32_t r;
		int32_t input;
		int32_t now;
		int32_t latch;
		int32_t gain;
		int32_t payback;
		int32_t payback_next;
		int32_t pend[2];
		uint8_t now_valid;
		uint16_t cursor;
		int32_t port_a_in;
		int32_t port_b_in;
		int32_t port_a_return[XP_STROBES];
		int32_t port_b_pair[2];
		int32_t cycle;
		int32_t land_valid;
		int32_t strobe_a;
		int32_t strobe_bcd;
		int32_t position;
	};

	/* The schedule pass: what a straight-line frame holds at each slot, resolved from the program alone. */
	struct Sched
	{
		uint8_t lands;
		uint8_t now_valid;
		uint8_t gain_load;
		uint8_t strobe_a;     /* the ordinal of an `ext=1` strobe, else 0xff */
		uint8_t strobe_bcd;   /* the ordinal of an `ext=2` strobe, else 0xff */
		uint8_t position;     /* the word position a strobe clocks out */
	};

	bool init(const Link *wiring, core::JitAlloc *alloc, const core::Bus *wave_bus);
	void reset();
	/* The host window: offset is the word index in the 16 KB window. */
	uint16_t read(uint32_t offset, uint16_t mask);
	void write(uint32_t offset, uint16_t data, uint16_t mask);
	void run_frame();
	/* the host-visible register file in scemu's layout, XP_REGS words */
	void regs_image(uint16_t *out) const;
	/* the DSP words as the frame just run addressed them, and the mixer bank the next frame reads, for the tests */
	int32_t iram_word(int word) const;
	int32_t bus_word(int n) const;
	void set_bus_word(int n, int32_t value);
	/* the program as the schedule pass sees it, for the tests */
	void decode_program();
	void schedule();
	void state(core::StateRegistry *reg);
	/* what port A clocked out at the last frame's k-th strobe */
	int32_t port_a_word(int strobe) const { return port_a_out[strobe & (XP_STROBES - 1)]; }
	/* a port's word for the stream: port * 2 + half */
	int32_t output(int channel) const { return port_word[(channel >> 1) % XP_OUTPUT_PORTS][channel & 1]; }

	Link link;
	const core::Bus *wave;              /* the wave ROMs' bus: the region byte above twenty address lines */

	std::array<uint16_t, XP_REGS> regs;
	std::array<Voice, XP_VOICES> voices;
	std::array<uint8_t, XP_VOICES> still;
	uint64_t named_words;
	uint64_t send_mask;
	bool sends_dirty;
	uint64_t run_mask;
	uint64_t run_pending;
	uint32_t read_latch;
	uint16_t write_latch;
	uint32_t frame_counter;
	uint16_t irq_event;
	bool irq_active;
	bool irq_frame_used;
	bool int_state;
	int32_t exp_table[257];

	std::array<Slot, XP_DSP_SLOTS> slots;
	Sched sched[XP_DSP_SLOTS];
	DspState dsp;
	std::array<int32_t, XP_IRAM_CELLS> iram;
	core::Owned<int32_t[]> eram;
	std::array<uint8_t, 64> iram_ramping;
	bool dsp_enabled;
	bool program_dirty;
	bool branching;
	std::array<uint8_t, XP_DSP_SLOTS> live;   /* XP_LIVE_CRAM, XP_LIVE_OFFSET: what the code reads from the slot */
	uint16_t strobe_slots[XP_DSP_SLOTS];
	int strobe_count;
	uint32_t compiles;
	uint8_t parity;
	int32_t port_word[XP_OUTPUT_PORTS][2];
	std::array<int32_t, XP_STROBES> port_a_out;
	uint32_t state_strobes;
	uint32_t frame_rate;

	core::JitAlloc *jit;
	core::JitCode code[2];
	FrameFn frame[2];
	int16_t interp_weights[3][128];
};
}

#endif
