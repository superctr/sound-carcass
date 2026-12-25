#ifndef SCEMU_CSP_H
#define SCEMU_CSP_H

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

/* Roland CSP (TC6088AF): the effect DSP, one pass of up to 1024 program words per sample. */

constexpr int CSP_PROGRAM_SIZE = 1024;
constexpr int CSP_IRAM_SIZE = 512;
constexpr int CSP_ERAM_MAX = 0x40000;
constexpr int CSP_ERAM_DEFAULT = 0x20000;
constexpr int CSP_SERIAL = 32;
constexpr int CSP_SC = 32;
constexpr int CSP_DELAY_SLOTS = 2;
constexpr int CSP_FADER_FULL = 0x7ff;
constexpr int CSP_VARIANTS = 4;
constexpr int CSP_PROGRAMS = 4;

/* the jump slots: six stores from 0x172 test accA, six from 0x17a accB; the first of each always jumps */
constexpr int CSP_JUMP_A = 0x172;
constexpr int CSP_JUMP_B = 0x17a;

/* Internal RAM word w is kept at iram[w] when w >= iram_pos and at iram[w + 512] below it, so the
 * compiled code addresses it from &iram[iram_pos] without wrapping. */
class Csp
{
public:
	using SampleFn = void (*)(Csp *csp);

	/* The structural part of the state a sample starts from: what the compiled code takes as constants, the gates
	 * still open from the last pass (bit n: opened n + 1 slots before the next word). */
	struct Entry
	{
		uint16_t gate_open;
	};

	struct Variant
	{
		core::JitCode code;
		Entry entry;
		uint32_t blocks;
		uint32_t generic_blocks;
		uint32_t age;
		bool any;
	};

	/* words: the external RAM the board fits, a power of two up to CSP_ERAM_MAX */
	bool init(core::JitAlloc *alloc, uint32_t words);
	void reset();
	/* how many of the data word's 24 bits the board's external RAM keeps, from the top; the rest read as zero */
	void set_eram_bits(unsigned bits);
	/* the board's host is little-endian, its window reaching this one with each four-byte group reversed: the configuration
	 * word takes effect with the write of its least significant byte (0x805 here), the last such a host writes, where a
	 * big-endian host's takes effect with its most significant (0x807) */
	void set_little_endian_host(bool little);
	/* how many executed slots of a pass the host sees the readback register's stores in; a store later in the pass shows at
	 * the next one's start.  Zero (the default): the whole pass */
	void set_readback_window(unsigned slots);
	/* the host window, in the JD-990's byte order; the status byte's bit 0 is set once muted with the fader at zero */
	uint8_t window_read(uint32_t offset);
	void window_write(uint32_t offset, uint8_t data);
	/* the SC parallel bus: a pass's nth read takes word n; a board that does not drive it reads 0x800000 */
	void sc_write(unsigned channel, int32_t sample);
	void serial_write(unsigned channel, int32_t sample);
	int32_t serial_read(unsigned channel) const;
	/* one sample of at most `slots` program words (1024 when the board does not bound it); none while configuration bit 8
	 * holds the program, nor in a load (bit 0) while the host is writing it; in a load the serial outputs read zero */
	void run_sample(unsigned slots);
	int32_t iram_read(unsigned index) const;
	int32_t acc(unsigned n) const;
	void state(core::StateRegistry *reg);

	std::array<uint32_t, CSP_PROGRAM_SIZE> program;
	uint16_t coefficient[CSP_PROGRAM_SIZE];
	std::array<int32_t, 2 * CSP_IRAM_SIZE> iram;
	core::Owned<int32_t[]> eram;
	uint32_t eram_words;
	uint32_t eram_mask;
	int32_t eram_word_mask;

	int32_t hist[2][3];
	int32_t multiplier[2];
	int32_t tap;
	int32_t tap_latch;
	int32_t eram_read;
	int32_t eram_write;
	int32_t eram_data;
	/* the gates open at a sample's ends, bit n opened n + 1 slots before the next word; in the compiled code each
	 * gate's sign is a byte of gate_sign, and a pass that ends there leaves which byte each one has in gate_exit */
	uint16_t gate_open;
	uint16_t gate_negative;
	uint8_t gate_sign[8];
	uint64_t gate_exit;
	uint8_t gate_masks;
	int32_t fader_factor;
	uint16_t fader;
	uint8_t parallel_pos;
	uint16_t iram_pos;
	uint32_t eram_pos;
	uint32_t slot;
	int32_t condition;
	uint32_t reselect;

	std::array<int32_t, CSP_SERIAL> serial_in;
	std::array<int32_t, CSP_SERIAL> serial_out;
	int32_t parallel_in[CSP_SC];

	uint32_t configuration;
	uint32_t configuration_staged;
	bool little_endian_host;
	uint8_t enable;
	uint32_t host_read;
	uint32_t readback;
	uint32_t readback_visible;
	uint32_t readback_window;
	uint8_t readback_pending;
	bool load_written;

	/* A coefficient the host patched while the program ran is compiled to be read from
	 * `coefficient` instead of carried as an immediate; `cell` records which words the live
	 * code reads that way. */
	std::array<uint8_t, CSP_PROGRAM_SIZE> patched;
	std::array<uint8_t, CSP_PROGRAM_SIZE> cell;
	/* The same for a program word whose external-RAM address nibble alone the host rewrote while it ran. */
	std::array<uint8_t, CSP_PROGRAM_SIZE> nibble_patched;
	uint8_t nibble_cell[CSP_PROGRAM_SIZE];
	bool dirty;

	/* The programs compiled lately, each with its variants at variant[set * CSP_VARIANTS]: a program the host
	 * returns to runs its compiled code again.  A key holds per word the program word, whether its coefficient is
	 * read from `coefficient`, and otherwise the coefficient it carries; its last word the slot budget and the board's settings. */
	core::Owned<uint64_t[]> keys;
	uint64_t *key;
	uint32_t key_hash[CSP_PROGRAMS];
	uint32_t key_age[CSP_PROGRAMS];
	int set;

	uint32_t compiles;
	uint32_t blocks;
	uint32_t counted_blocks;
	uint32_t generic_blocks;
	uint32_t budget;
	uint32_t clock;

	core::JitAlloc *jit;
	Variant variant[CSP_PROGRAMS * CSP_VARIANTS];
	int live;
};

}

#endif
