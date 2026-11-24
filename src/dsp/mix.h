#ifndef SCEMU_MIX_H
#define SCEMU_MIX_H

#include <stdint.h>
#include <stdbool.h>

/* Roland MIX (TC23SC100AF-502), the S-770's and S-750's output mixer: one word a voice, a 6-bit gain to each
 * side of the stereo pair and an assign to one of six individual outputs.  The host selects a voice with
 * a write to its select register and then writes the word to the data register. */

#define MIX_VOICES 32
#define MIX_OUTPUTS 8
#define MIX_REGS 0x40
#define MIX_FULL_SCALE 0x7ffff

/* the outputs in the D/A's order: the stereo pair, then the six individual outputs */
enum { MIX_OUTPUT_LEFT = 0, MIX_OUTPUT_RIGHT = 1, MIX_OUTPUT_INDIVIDUAL = 2 };

/* the serial output's words as they leave, 24 bits, right (channel 0) then left, once a sample while the
 * chip runs */
typedef void (*mix_serial_fn)(void *user, int channel, uint32_t word);

typedef struct mix
{
	uint16_t regs[MIX_REGS];
	uint16_t voice[MIX_VOICES];
	uint8_t select;

	int32_t input[MIX_VOICES];
	int32_t serial_input[2];
	int32_t output[MIX_OUTPUTS];
	int32_t serial_output[2];

	mix_serial_fn serial;
	void *serial_user;
} mix_t;

void mix_init(mix_t *mix);
void mix_reset(mix_t *mix);

void mix_set_serial_callback(mix_t *mix, mix_serial_fn fn, void *user);

/* the register file, a 16-bit word at a time, `offset` in words (the board's A1-A6) */
uint16_t mix_read(const mix_t *mix, uint32_t offset);
void mix_write(mix_t *mix, uint32_t offset, uint16_t data);

/* A voice's word for the next sample, MIX_FULL_SCALE at full scale; the serial input's pair in 24 bits. */
void mix_set_input(mix_t *mix, int voice, int32_t word);
void mix_set_serial_input(mix_t *mix, int32_t left, int32_t right);

/* one sample: the eight outputs in 20 bits (MIX_FULL_SCALE at full scale), the serial pair in 24 */
void mix_run_sample(mix_t *mix);
static inline int32_t mix_output(const mix_t *mix, int n) { return mix->output[n]; }
static inline int32_t mix_serial_output(const mix_t *mix, int channel) { return mix->serial_output[channel]; }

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

struct state_registry;
void mix_state(mix_t *mix, struct state_registry *reg);

#endif
