#ifndef SCEMU_RC100_HLE_H
#define SCEMU_RC100_HLE_H

#include <stdint.h>
#include <stdbool.h>
#include "periph/msx_mouse.h"

/* The RC-100 remote as a byte machine on the EXT CTRL lines, in place of its 8031 and its program.  The host clocks a
 * byte in on CLK 2 (DATA 2 sampled at each of eight edges, the first a rise) and out on CLK 1 (DATA 1 the next bit after
 * each edge, ATN low while bytes wait); the remote runs a 20 ms frame, at whose end it sends at most one key event, the
 * dial's count and the mouse's motion, takes LED words and commands, and answers 80 with its identification (31 with
 * the mouse in its jack, 30 without).  Its key codes are the remote's own, 00-23.  Time is the board's unit, `clock` per
 * second, given as `now`; calls come in time order. */

#define RC100_KEY_COUNT 0x24
#define RC100_KEY_START_STOP 0x20
#define RC100_KEY_REC 0x21
#define RC100_RING 8

typedef struct rc100_hle
{
	uint32_t clock;
	uint64_t frame_len;
	msx_mouse_t *jack;

	uint64_t held;
	uint64_t seen;
	int32_t dial;
	uint8_t buttons_seen;

	bool clk1, clk2, data2;
	bool data1, atn;

	uint8_t tx[RC100_RING];
	uint8_t tx_head, tx_count;
	bool tx_started;
	uint8_t tx_edges;

	uint8_t rx[RC100_RING];
	uint8_t rx_write, rx_read;
	bool rx_active;
	uint8_t rx_edges;
	uint8_t rx_byte;

	uint8_t parse;
	uint8_t msg[4];
	uint8_t command;
	uint8_t param;
	uint16_t leds[2];

	uint8_t mode;
	uint8_t loop;
	uint8_t phase;
	uint64_t at;
	uint8_t ident;
	uint8_t refusal;
	uint8_t p1;
} rc100_hle_t;

void rc100_hle_init(rc100_hle_t *r, uint32_t clock);
/* power-on at `now`: it looks at its jack (`mouse`, or NULL for nothing there) and identifies after its first frame */
void rc100_hle_reset(rc100_hle_t *r, msx_mouse_t *mouse, uint64_t now);

/* the levels of CLK 1, CLK 2 and DATA 2 as the host drives them */
void rc100_hle_lines(rc100_hle_t *r, bool clk1, bool clk2, bool data2, uint64_t now);
/* the port as the host reads it: DATA 1 in bit 0, ATN in bit 1 (low while bytes wait), bits 2-3 low, CLK 1 and CLK 2
 * in bits 4-5, bits 6-7 set */
uint8_t rc100_hle_read(rc100_hle_t *r, uint64_t now);
/* its frames up to `now` */
void rc100_hle_advance(rc100_hle_t *r, uint64_t now);

/* a key by its code, held or let go; START/STOP and REC are the panel switches and foot switches */
void rc100_hle_key(rc100_hle_t *r, unsigned code, bool down);
/* detents of the alpha dial, positive an increment */
void rc100_hle_dial(rc100_hle_t *r, int steps);
/* the LED words as the host last sent them: plane 0 the lamps (bit 0 PLAY to 13 REC), plane 1 the second */
static inline uint16_t rc100_hle_leds(const rc100_hle_t *r, int plane) { return r->leds[plane & 1]; }

struct state_registry;
void rc100_hle_state(rc100_hle_t *r, struct state_registry *reg);

#endif
