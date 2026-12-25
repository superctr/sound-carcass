#ifndef SCEMU_LSP_H
#define SCEMU_LSP_H

#include <memory>
#include <array>
#include <cstdint>
#include "core/owned.h"
#include "core/jit.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland/Boss LSP (MB87837): the insertion-effect DSP, one 384-word program pass per sample. */

constexpr int LSP_PROGRAM_SIZE = 384;
constexpr int LSP_PROGRAM_BASE = 0x080;
constexpr int LSP_ADDRESS_MASK = 0x1ff;
constexpr int LSP_IRAM_SIZE = 0x80;
constexpr int LSP_ERAM_SIZE = 0x10000;

enum
{
	LSP_SLOT_JUMP_NEGATIVE = 0x0d, LSP_SLOT_JUMP_POSITIVE = 0x0e, LSP_SLOT_JUMP = 0x0f,
	LSP_SLOT_ERAM_WRITE = 0x10, LSP_SLOT_SKIP = 0x12, LSP_SLOT_TAP = 0x13, LSP_SLOT_MULTIPLIER = 0x14,
	LSP_SLOT_STORE_76 = 0x16, LSP_SLOT_AUDIO_OUT = 0x18, LSP_SLOT_ERAM_READ = 0x1a, LSP_SLOT_AUDIO_IN = 0x1e
};

enum
{
	LSP_HOST_ADDRESS_LOW = 0x00, LSP_HOST_ADDRESS_HIGH = 0x01, LSP_HOST_DATA_LOW = 0x02,
	LSP_HOST_DATA_MID = 0x03, LSP_HOST_DATA_HIGH = 0x04, LSP_HOST_CONFIGURE = 0x06,
	LSP_HOST_READ_LOW = 0x08, LSP_HOST_READ_HIGH = 0x09
};

enum
{
	LSP_OP_MAC_A = 0, LSP_OP_SET_A = 1, LSP_OP_MAC_B = 2, LSP_OP_SET_B = 3,
	LSP_OP_MUL = 4, LSP_OP_ABS = 5, LSP_OP_SPECIAL_A = 6, LSP_OP_SPECIAL_B = 7
};

/* The internal RAM is kept twice in a row, with a guard block either side, so that the compiled
 * code addresses it from the buffer position without wrapping: iram[n] and iram_mirror[n] are
 * always equal. */
class Lsp
{
public:
	using SampleFn = void (*)(Lsp *lsp);

	/* hist[n][k] is accumulator n as it stood k slots before the last one of the sample.  handed is the
	 * value the last special handled; hand what the slot that ran last fed the multiplier (from << 8 |
	 * offset: internal memory, a bit-set constant or handed), after_low whether it was a low half, run the
	 * offset field of the first low half of the current run; jump the condition latch. */
	struct State
	{
		int32_t acc[2];
		int32_t hist[2][3];
		int32_t handed;
		int32_t eram_read;
		int32_t multiplier[2];
		int32_t eram_latch;
		int32_t audio_in;
		uint16_t eram_address;
		uint16_t tap;
		uint16_t eram_pos;
		uint16_t slot;
		uint16_t hand;
		uint8_t after_low;
		uint8_t run;
		uint8_t jump;
		uint8_t buffer_pos;
	};

	bool init(core::JitAlloc *alloc);
	void reset();
	/* the external RAM's word: block float (the default), or the 20-bit linear word */
	void set_eram_block_float(bool on);
	uint8_t read(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	void serial_write(int channel, int32_t value);
	int32_t serial_read(int channel) const;
	void run_sample();
	void state_register(core::StateRegistry *reg);

	std::array<uint32_t, LSP_PROGRAM_SIZE> program;
	union
	{
		int32_t iram_window[4 * LSP_IRAM_SIZE];
		struct
		{
			int32_t iram_below[LSP_IRAM_SIZE];
			int32_t iram[LSP_IRAM_SIZE];
			int32_t iram_mirror[LSP_IRAM_SIZE];
			int32_t iram_above[LSP_IRAM_SIZE];
		};
	};
	core::Owned<int32_t[]> eram;
	/* the command of each of the last sixteen slots, by slot & 15, with what it opened in bits 4:3 */
	uint8_t eram_cmd[16];
	State state;
	uint16_t configuration;
	bool running;
	bool dirty;
	bool eram_block_float;

	/* A program word whose coefficient the host has patched while the program ran is
	 * compiled to read that byte from `program` instead of carrying it as an immediate;
	 * `cell` records which words the live code reads that way. */
	std::array<uint8_t, LSP_PROGRAM_SIZE> patched;
	std::array<uint8_t, LSP_PROGRAM_SIZE> cell;

	int32_t serial_in[2];
	int32_t serial_out[2];
	int32_t audio_out;

	uint32_t host_data;
	uint32_t host_read;
	uint16_t host_address;

	uint32_t compiles;
	uint32_t blocks;
	uint32_t dynamic_blocks;

	core::JitAlloc *jit;
	core::JitCode code[2];
	int live;
	SampleFn sample;
};

}

#endif
