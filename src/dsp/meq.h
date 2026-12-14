#ifndef SCEMU_MEQ_H
#define SCEMU_MEQ_H

#include <array>
#include <cstdint>
#include "core/jit.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland MEQ (TC24SC220AF-007), the mixer and EQ DSP of the S-760, the SP-700 and the JD-800: a program of
 * up to 400 steps run once a sample, 24 voice words in, two serial inputs, three serial outputs.  The
 * program runs only as translated code. */

constexpr int MEQ_VOICES = 24;
constexpr int MEQ_SERIAL_INPUTS = 2;
constexpr int MEQ_PORTS = 3;
constexpr int MEQ_LATCHES = 8;
constexpr int MEQ_STEPS = 400;
constexpr int MEQ_DATA_WORDS = 128;

/* the word a stream sample in [-1, 1] becomes on a voice or serial input */
static inline int32_t meq_word(float x)
{
	x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
	return (int32_t)(x * 0x7fffff);
}

class Meq
{
public:
	/* the third port's words as they are latched, `latch` its index in the sample (saturating at
	 * MEQ_LATCHES), 24 bits */
	using Port3Fn = void (*)(void *user, int latch, uint32_t word);

	bool init(core::JitAlloc *alloc);
	void reset();
	/* The board's wiring, set before the first sample.  The voice input whose word a sample's first strobe
	 * brings (20 on the S-760 and SP-700); a port whose latches are told apart by their steps, as a
	 * demultiplexer timed to the program takes them (port latch n is the word latched at steps[n], zero in a
	 * sample without it); a serial input that delivers the right word first; the third port's callback. */
	void set_first_voice(int first);
	void set_latch_steps(int which, const uint16_t steps[MEQ_LATCHES]);
	void set_serial_right_first(int which, bool right_first);
	void set_port3_callback(Port3Fn fn, void *user);
	/* the register file, a 16-bit word at a time (`offset` in words, the board's A1-A3) */
	uint16_t read(uint32_t offset);
	void write(uint32_t offset, uint16_t value);
	/* the register file on an 8-bit bus: each word as two bytes, most significant first */
	uint8_t read8(uint32_t offset);
	void write8(uint32_t offset, uint8_t value);
	/* A voice's word for the next sample, 24 bits (the five below the chip's 19 are dropped); a serial input's
	 * pair, 24 bits each, left and right. */
	void set_voice(int index, int32_t word);
	void set_serial(int which, int32_t left, int32_t right);
	/* one sample; then a port's latches, 24 bits each, in step order (or in the order of its latch steps) */
	void run_sample();
	/* false when there is no translator for the host: the program then does not run and the outputs hold */
	bool translated() const;
	void state(core::StateRegistry *reg);
	int32_t output(int which, int latch) const { return port[which][latch]; }

	std::array<int32_t, MEQ_DATA_WORDS> data;
	std::array<int32_t, MEQ_VOICES> voice;
	int32_t serial[MEQ_SERIAL_INPUTS][2];
	int32_t port[MEQ_PORTS][MEQ_LATCHES];
	int64_t multiplier[MEQ_STEPS];

	std::array<uint32_t, MEQ_STEPS> program;
	uint16_t coef[MEQ_STEPS];
	uint32_t latch;
	uint16_t config[2];
	uint8_t byte_hi[8];

	int64_t result;
	int32_t read_l;
	int32_t read_q;
	int32_t voice_latch;
	int32_t voice_word;
	int32_t stored;
	int32_t r2;
	int32_t r2_before;

	uint32_t port3_word[MEQ_STEPS];
	uint8_t port3_latch[MEQ_STEPS];
	int port3_count;

	int first_voice;
	bool latch_steps_set[MEQ_PORTS];
	uint16_t latch_steps[MEQ_PORTS][MEQ_LATCHES];
	bool serial_right_first[MEQ_SERIAL_INPUTS];
	Port3Fn port3;
	void *port3_user;

	bool dirty;
	uint32_t compiles;
	core::JitAlloc *jit;
	core::JitCode code;
	void (*sample)(Meq *meq);
};
}

#endif
