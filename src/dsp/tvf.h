#ifndef SCEMU_TVF_H
#define SCEMU_TVF_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland TVF (Fujitsu MB87424A), the JD-800's, JD-990's and S-7xx's filter and amplifier: 32
   channels in pairs, one frame per sample. */

enum
{
	TVF_VOICES = 32,
	TVF_WORDS = 0x40,
	TVF_SAMPLE_FRACTION_BITS = 28,
	TVF_COEFFICIENT_FRACTION_BITS = 28,
	TVF_INPUT_ONE = 1 << 17
};

constexpr int TVF_SAMPLE_ONE = (int32_t)1 << TVF_SAMPLE_FRACTION_BITS;
#define TVF_FULL_SCALE TVF_SAMPLE_ONE

enum
{
	TVF_READBACK_LOW = 0x00, TVF_READBACK_HIGH = 0x01, TVF_STATE_A = 0x02, TVF_STATE_B = 0x03, TVF_DAMPING = 0x04, TVF_FLAGS = 0x05,
	TVF_STATE_C = 0x06, TVF_STATE_D = 0x07,
	TVF_KEY_HIGH = 0x08, TVF_KEY_LOW = 0x09, TVF_VOICES_IN_USE = 0x0a, TVF_SUMMING = 0x0b, TVF_COMMAND = 0x0c,
	TVF_CUTOFF_INITIAL = 0x10, TVF_STATE_E = 0x12, TVF_STATE_F = 0x13, TVF_CUTOFF = 0x18, TVF_AMPLITUDE = 0x1a,
	TVF_SELECT = 0x20, TVF_READBACK_SELECT = 0x24, TVF_SELECT_CURRENT = 0x30
};

enum { TVF_MODE_LPF = 0, TVF_MODE_HPF = 1, TVF_MODE_BPF = 2 };
enum { TVF_PAIR_INDEPENDENT = 0, TVF_PAIR_SUM_THEN_FILTERS = 1, TVF_PAIR_RING_THEN_FILTERS = 2, TVF_PAIR_FILTERS_THEN_RING = 3 };

/* one frame: in[n] is channel n's 18-bit input word, TVF_INPUT_ONE = 1.0 = the bus's full scale;
   tvf->out[n] is channel n at TVF_SAMPLE_ONE full scale, within TVF_FULL_SCALE */

/* an output as MAME's stream carries it to the mixer, rounded to a float */
static inline float tvf_output_float(int32_t out)
{
	return (float)((double)out / TVF_SAMPLE_ONE);
}

class Tvf
{
public:
	struct Ramp
	{
		int32_t value;
		int32_t start;
		int32_t target;
		int32_t elapsed;
		int32_t rate;
		int32_t shift;
	};

	struct Voice
	{
		std::array<uint16_t, TVF_WORDS> regs;
		Ramp cutoff;
		Ramp amplitude;
		int32_t low;
		int32_t band;
	};

	/* `rate` is the frame rate, the chip's clock */
	void init(uint32_t hz);
	void reset();
	void set_rate(uint32_t hz);
	/* the window of 64 words by word offset; the board must run the frames due before an access */
	uint16_t read(unsigned offset) const;
	void write(unsigned offset, uint16_t data);
	void run(const int32_t *in);
	void state(core::StateRegistry *reg);

	uint32_t rate;
	std::array<uint16_t, TVF_WORDS> regs;
	std::array<Voice, TVF_VOICES> voices;
	int32_t result;
	int32_t bus;
	uint32_t readback;
	std::array<int32_t, TVF_VOICES> out;
};

}

#endif
