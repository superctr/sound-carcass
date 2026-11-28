#ifndef SCEMU_SP_H
#define SCEMU_SP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Roland SP-AG / SP-IP (Fujitsu MB87422 / MB87423A) sampler pair: 32 voices over the board's wave
   DRAM, the host's port into that DRAM, and one output per voice, one frame per sample.  A voice
   interpolates four words, the window and the weights the same in either direction, and scales the
   result by its level, C602 the current level blended each frame toward C604, the target. */

enum
{
	SP_VOICES = 32,
	SP_WAVE_BLOCKS = 0x100,
	SP_BLOCK_WORDS = 0x10000,
	SP_EVENTS = 64,
	SP_POS_FRACTION = 14,
	SP_ONE = 1 << 17
};

typedef struct sp_link
{
	void (*irq)(void *user, bool state);
	void *user;
} sp_link_t;

typedef struct sp_voice
{
	uint32_t end;
	uint16_t pitch;
	uint32_t loop_start;
	uint32_t loop_end;
	uint32_t level;
	int64_t pos;
	uint32_t state;
	bool on;
	bool looped;
	bool ended;
} sp_voice_t;

typedef struct sp
{
	sp_link_t link;
	uint32_t rate;
	bool record_inputs;
	uint16_t *blocks[SP_WAVE_BLOCKS];

	sp_voice_t voices[SP_VOICES];
	uint16_t key[2];
	uint16_t regs[16];
	uint8_t sel_block;
	uint8_t sel_voice;
	uint8_t sel_word;
	uint32_t state_port;

	uint8_t events[SP_EVENTS];
	uint8_t event_head;
	uint8_t event_count;
	bool int_state;
	bool int_pending;

	uint32_t wave_addr;
	uint16_t wave_latch;

	int32_t record_in[2];
	uint8_t record_got;
	int16_t record_history[2][5];
	uint8_t level_channel;

	int32_t out[SP_VOICES];
	int16_t interp_weights[3][128];
} sp_t;

/* `rate` is the frame rate, the chip's clock; `record_inputs` takes serial input 1 through sp_run's
   argument, and sp_record_w is then serial input 2, taken while C004 bit 1 selects it */
void sp_init(sp_t *sp, const sp_link_t *link, uint32_t rate, bool record_inputs);
void sp_reset(sp_t *sp);
void sp_set_rate(sp_t *sp, uint32_t rate);

/* the wave memory the board decodes, in blocks of 64K words; a block without memory (NULL) reads
   open bus.  The board owns the memory and sets the table again after a state's load. */
void sp_set_wave_block(sp_t *sp, unsigned block, uint16_t *words);

/* the window at C000-C7FF by word offset; the board must run the frames due before an access */
uint16_t sp_read(sp_t *sp, unsigned offset);
uint16_t sp_peek(const sp_t *sp, unsigned offset);
void sp_write(sp_t *sp, unsigned offset, uint16_t data, uint16_t mem_mask);

/* the wave memory port for the board's DMA: a read returns the fetched word and fetches the next, a
   write stores and then advances */
uint16_t sp_wave_data_r(sp_t *sp);
void sp_wave_data_w(sp_t *sp, uint16_t data, uint16_t mem_mask);

/* the recording input, a 24-bit word per channel: 0 the frame's first word (voice 20), 1 the second
   (voice 4), in either order */
void sp_record_w(sp_t *sp, unsigned channel, uint32_t data);

/* an interrupt change left pending by an access, raised after it; sp_run does it at its end */
void sp_update_int(sp_t *sp);

/* one frame: `record` is serial input 1 (two signed 24-bit words, voice 20's first) with record_inputs, else NULL;
   sp->out[n] is voice n at SP_ONE full scale */
void sp_run(sp_t *sp, const int32_t *record);

struct state_registry;
void sp_state(sp_t *sp, struct state_registry *reg);

#endif
