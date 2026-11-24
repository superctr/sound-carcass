#ifndef SCEMU_ST7565_H
#define SCEMU_ST7565_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Sitronix ST7565 LCD controller and driver: 65 x 132 dots of display data RAM on the chip, written over its
 * parallel interface.  The panel it drives is a window of its segments and commons: `width` dots across from
 * SEG `first_segment` in steps of `segment_step` (1 or -1), `height` commons from COM0. */

#define ST7565_COLUMNS 132u
#define ST7565_PAGES 9u
#define ST7565_LAST_COLUMN 0x83u

typedef struct st7565
{
	uint8_t ram[ST7565_PAGES * ST7565_COLUMNS];

	uint8_t page;
	uint8_t column;
	uint8_t rmw_column;
	uint8_t start_line;
	uint8_t volume;
	uint8_t ratio;
	uint8_t power;
	uint8_t indicator;
	uint8_t holder;
	uint8_t pending;

	bool display_on;
	bool adc_reverse;
	bool com_reverse;
	bool inverse;
	bool all_on;
	bool bias;
	bool rmw;

	uint32_t generation;

	uint16_t width;
	uint16_t height;
	int16_t first_segment;
	int16_t segment_step;
} st7565_t;

void st7565_init(st7565_t *s, unsigned width, unsigned height, int first_segment, int segment_step);
/* the /RES pin: everything but the display data RAM */
void st7565_reset(st7565_t *s);

/* A0 low is the command register and the status, A0 high the display data */
void st7565_write(st7565_t *s, unsigned a0, uint8_t data);
uint8_t st7565_read(st7565_t *s, unsigned a0);

void st7565_command(st7565_t *s, uint8_t data);
void st7565_data_write(st7565_t *s, uint8_t data);
uint8_t st7565_data_read(st7565_t *s);
uint8_t st7565_status(const st7565_t *s);

/* display off and all points on: the power saver */
static inline bool st7565_power_saver(const st7565_t *s) { return !s->display_on && s->all_on; }

/* What the glass shows: the panel's dots, one byte a dot, rows `stride` bytes apart, 255 a dark dot and 0 a clear
 * one. */
void st7565_render(const st7565_t *s, uint8_t *dots, size_t stride);
/* one dot of the panel */
bool st7565_dot(const st7565_t *s, unsigned x, unsigned y);

struct state_registry;
void st7565_state(st7565_t *s, struct state_registry *reg);

#endif
