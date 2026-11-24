#ifndef SCEMU_MEQ_H
#define SCEMU_MEQ_H

#include <stdint.h>
#include <stdbool.h>
#include "core/jit.h"

/* Roland MEQ (TC24SC220AF-007), the mixer and EQ DSP of the S-760, the SP-700 and the JD-800: a program of
 * up to 400 steps run once a sample, 24 voice words in, two serial inputs, three serial outputs.  The
 * program runs only as translated code. */

#define MEQ_VOICES 24
#define MEQ_SERIAL_INPUTS 2
#define MEQ_PORTS 3
#define MEQ_LATCHES 8
#define MEQ_STEPS 400
#define MEQ_DATA_WORDS 128

/* the third port's words as they are latched, `latch` its index in the sample (saturating at
 * MEQ_LATCHES), 24 bits */
typedef void (*meq_port3_fn)(void *user, int latch, uint32_t word);

typedef struct meq
{
	int32_t data[MEQ_DATA_WORDS];
	int32_t voice[MEQ_VOICES];
	int32_t serial[MEQ_SERIAL_INPUTS][2];
	int32_t port[MEQ_PORTS][MEQ_LATCHES];
	int64_t multiplier[MEQ_STEPS];

	uint32_t program[MEQ_STEPS];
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
	meq_port3_fn port3;
	void *port3_user;

	bool dirty;
	uint32_t compiles;
	jit_alloc_t *jit;
	jit_code_t code;
	void (*sample)(struct meq *meq);
} meq_t;

bool meq_init(meq_t *meq, jit_alloc_t *jit);
void meq_release(meq_t *meq);
void meq_reset(meq_t *meq);

/* The board's wiring, set before the first sample.  The voice input whose word a sample's first strobe
 * brings (20 on the S-760 and SP-700); a port whose latches are told apart by their steps, as a
 * demultiplexer timed to the program takes them (port latch n is the word latched at steps[n], zero in a
 * sample without it); a serial input that delivers the right word first; the third port's callback. */
void meq_set_first_voice(meq_t *meq, int voice);
void meq_set_latch_steps(meq_t *meq, int port, const uint16_t steps[MEQ_LATCHES]);
void meq_set_serial_right_first(meq_t *meq, int port, bool right_first);
void meq_set_port3_callback(meq_t *meq, meq_port3_fn fn, void *user);

/* the register file, a 16-bit word at a time (`offset` in words, the board's A1-A3) */
uint16_t meq_read(meq_t *meq, uint32_t offset);
void meq_write(meq_t *meq, uint32_t offset, uint16_t data);

/* the register file on an 8-bit bus: each word as two bytes, most significant first */
uint8_t meq_read8(meq_t *meq, uint32_t offset);
void meq_write8(meq_t *meq, uint32_t offset, uint8_t data);

/* A voice's word for the next sample, 24 bits (the five below the chip's 19 are dropped); a serial input's
 * pair, 24 bits each, left and right. */
void meq_set_voice(meq_t *meq, int voice, int32_t word);
void meq_set_serial(meq_t *meq, int port, int32_t left, int32_t right);

/* one sample; then a port's latches, 24 bits each, in step order (or in the order of its latch steps) */
void meq_run_sample(meq_t *meq);
static inline int32_t meq_output(const meq_t *meq, int port, int latch) { return meq->port[port][latch]; }

/* the word a stream sample in [-1, 1] becomes on a voice or serial input */
static inline int32_t meq_word(float x)
{
	x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
	return (int32_t)(x * 0x7fffff);
}

/* false when there is no translator for the host: the program then does not run and the outputs hold */
bool meq_translated(const meq_t *meq);

struct state_registry;
void meq_state(meq_t *meq, struct state_registry *reg);

#endif
