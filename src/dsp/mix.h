#ifndef SCEMU_MIX_H
#define SCEMU_MIX_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland MIX (TC23SC100AF-502), the S-770's and S-750's output mixer: one word a voice, a 6-bit gain to each
 * side of the stereo pair and an assign to one of six individual outputs.  The host selects a voice with
 * a write to its select register and then writes the word to the data register. */

constexpr int MIX_VOICES = 32;
constexpr int MIX_OUTPUTS = 8;
constexpr int MIX_REGS = 0x40;
constexpr int MIX_FULL_SCALE = 0x7ffff;

/* the outputs in the D/A's order: the stereo pair, then the six individual outputs */
enum { MIX_OUTPUT_LEFT = 0, MIX_OUTPUT_RIGHT = 1, MIX_OUTPUT_INDIVIDUAL = 2 };

/* the word a stream sample in [-1, 1] becomes on a voice input, and on the serial input */
static inline int32_t mix_voice_word(float x)
{
	x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
	return (int32_t)(x * MIX_FULL_SCALE);
}

static inline int32_t mix_serial_word(float x)
{
	return (int32_t)(x * 0x800000);
}

class Mix
{
public:
	/* the serial output's words as they leave, 24 bits, right (channel 0) then left, once a sample while the
	 * chip runs */
	using SerialFn = void (*)(void *user, int channel, uint32_t word);

	void init();
	void reset();
	void set_serial_callback(SerialFn fn, void *user);
	/* the register file, a 16-bit word at a time, `offset` in words (the board's A1-A6) */
	uint16_t read(uint32_t offset) const;
	void write(uint32_t offset, uint16_t data);
	/* A voice's word for the next sample, MIX_FULL_SCALE at full scale; the serial input's pair in 24 bits. */
	void set_input(int which, int32_t word);
	void set_serial_input(int32_t left, int32_t right);
	/* one sample: the eight outputs in 20 bits (MIX_FULL_SCALE at full scale), the serial pair in 24 */
	void run_sample();
	void state(core::StateRegistry *reg);

	std::array<uint16_t, MIX_REGS> regs;
	std::array<uint16_t, MIX_VOICES> voice;
	uint8_t select;

	std::array<int32_t, MIX_VOICES> input;
	int32_t serial_input[2];
	std::array<int32_t, MIX_OUTPUTS> output;
	int32_t serial_output[2];

	SerialFn serial;
	void *serial_user;
};
}

#endif
