#ifndef SCEMU_RF5C16_H
#define SCEMU_RF5C16_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Ricoh RF5C16A CRT controller: the transfer register and the auto-incrementing address counter into its 64K words of
 * VRAM (write, read and read-modify-write, a byte or a word at a time), the interrupt flags with the vertical blank of
 * a 912-dot, 262-line frame at 14.31818 MHz (the beam at the blank's start, line 200, at reset, the first flag a frame
 * later), and the picture: the four display modes (80 x 25 text or 640 x 200 graphics alone; a 40 x 25 text plane
 * over 40 x 25 text or 320 x 200 graphics), the cells' colours and attributes, the dot scroll, the backdrop and the
 * crosshair cursor.  Time is the board's clock, given at init, as `now` on every call. */

#define RF5C16_VRAM_WORDS 0x10000u
#define RF5C16_DOT_CLOCK 14318181u
#define RF5C16_LINE_DOTS 912u
#define RF5C16_FRAME_LINES 262u
#define RF5C16_WIDTH 640
#define RF5C16_HEIGHT 200

typedef struct rf5c16
{
	uint16_t vram[RF5C16_VRAM_WORDS];
	uint16_t tr;
	uint16_t addr;
	uint8_t imask;
	uint8_t iflag;
	uint8_t regs[16];
	uint16_t cursor_x;
	uint16_t bbg;

	uint32_t clock;
	uint64_t frame;
	uint64_t blank_at;
	uint32_t generation;
} rf5c16_t;

/* `clock` the board's time unit in Hz */
void rf5c16_init(rf5c16_t *v, uint32_t clock);
/* the RESET pin at `now`: transfers stopped, the flags idle, the display mode cleared, VRAM kept */
void rf5c16_reset(rf5c16_t *v, uint64_t now);

/* the sixteen registers by A0-A3 */
uint8_t rf5c16_read(rf5c16_t *v, unsigned offset, uint64_t now);
void rf5c16_write(rf5c16_t *v, unsigned offset, uint8_t data, uint64_t now);

/* The picture of the display window, RF5C16_WIDTH x RF5C16_HEIGHT dots, rows from the top: a colour code a dot as the
 * L/d, B, G and R pins drive it (bits 3 to 0), the cursor's dots white (15).  A 40-column mode's dot is two. */
void rf5c16_render(const rf5c16_t *v, uint8_t *codes);
/* rows `first` to `last` (not included) of it alone, the first at codes[0] */
void rf5c16_render_rows(const rf5c16_t *v, uint8_t *codes, unsigned first, unsigned last);
/* the picture as RGBA bytes: a component on is 255 in a light colour (L/d set) and `middle` in a dark one, the M-LEVEL
 * pin's level; off is 0; alpha 255 */
void rf5c16_render_rgba(const rf5c16_t *v, uint8_t middle, uint8_t *rgba);
/* the dots of the picture a cursor X unit is (two in a 40-column mode, else one), and the crosshair's centre in the
 * picture's dots, its leftmost where a unit is two */
unsigned rf5c16_cursor_scale(const rf5c16_t *v);
void rf5c16_cursor(const rf5c16_t *v, int *x, int *y);
/* changes whenever the picture may have */
static inline uint32_t rf5c16_generation(const rf5c16_t *v) { return v->generation; }

struct state_registry;
void rf5c16_state(rf5c16_t *v, struct state_registry *reg);

#endif
