#ifndef SCEMU_TVF_H
#define SCEMU_TVF_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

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

#define TVF_SAMPLE_ONE ((int32_t)1 << TVF_SAMPLE_FRACTION_BITS)
#define TVF_FULL_SCALE TVF_SAMPLE_ONE

enum
{
	TVF_READBACK_LOW = 0x00, TVF_READBACK_HIGH = 0x01, TVF_STATE_A = 0x02, TVF_STATE_B = 0x03, TVF_DAMPING = 0x04, TVF_FLAGS = 0x05,
	TVF_STATE_C = 0x06, TVF_STATE_D = 0x07,
	TVF_KEY_HIGH = 0x08, TVF_KEY_LOW = 0x09, TVF_VOICES_IN_USE = 0x0a, TVF_SUMMING = 0x0b, TVF_COMMAND = 0x0c,
	TVF_CUTOFF_INITIAL = 0x10, TVF_STATE_E = 0x12, TVF_STATE_F = 0x13, TVF_CUTOFF = 0x18, TVF_AMPLITUDE = 0x1a,
	TVF_SELECT = 0x20, TVF_READBACK_SELECT = 0x24
};

enum { TVF_MODE_LPF = 0, TVF_MODE_HPF = 1, TVF_MODE_BPF = 2 };
enum { TVF_PAIR_INDEPENDENT = 0, TVF_PAIR_SUM_THEN_FILTERS = 1, TVF_PAIR_RING_THEN_FILTERS = 2, TVF_PAIR_FILTERS_THEN_RING = 3 };

typedef struct tvf_ramp
{
	int32_t value;
	int32_t start;
	int32_t target;
	int32_t elapsed;
	int32_t rate;
	int32_t shift;
} tvf_ramp_t;

typedef struct tvf_voice
{
	uint16_t regs[TVF_WORDS];
	tvf_ramp_t cutoff;
	tvf_ramp_t amplitude;
	int32_t low;
	int32_t band;
} tvf_voice_t;

typedef struct tvf
{
	uint32_t rate;
	uint16_t regs[TVF_WORDS];
	tvf_voice_t voices[TVF_VOICES];
	int32_t result;
	int32_t bus;
	int32_t out[TVF_VOICES];
} tvf_t;

/* `rate` is the frame rate, the chip's clock */
void tvf_init(tvf_t *tvf, uint32_t rate);
void tvf_reset(tvf_t *tvf);
void tvf_set_rate(tvf_t *tvf, uint32_t rate);

/* the window of 64 words by word offset; the board must run the frames due before an access */
uint16_t tvf_read(const tvf_t *tvf, unsigned offset);
void tvf_write(tvf_t *tvf, unsigned offset, uint16_t data);

/* one frame: in[n] is channel n's 18-bit input word, TVF_INPUT_ONE = 1.0 = the bus's full scale;
   tvf->out[n] is channel n at TVF_SAMPLE_ONE full scale, within TVF_FULL_SCALE */
void tvf_run(tvf_t *tvf, const int32_t *in);

/* an output as MAME's stream carries it to the mixer, rounded to a float */
static inline float tvf_output_float(int32_t out)
{
	return (float)((double)out / TVF_SAMPLE_ONE);
}

struct state_registry;
void tvf_state(tvf_t *tvf, struct state_registry *reg);

#endif
