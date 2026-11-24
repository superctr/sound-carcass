#ifndef SCEMU_GLCD_H
#define SCEMU_GLCD_H

#include <stdint.h>
#include <stdbool.h>

#define GLCD_WIDTH 160
#define GLCD_HEIGHT 64

/* The screen-side copy of the graphic page: 64 lines of 27 bytes, six dots to a byte, bit 7 of byte 0 the leftmost dot
 * of a line; the last two dots of byte 26 hang off the 160 dot panel. */
typedef struct glcd_frame
{
	uint8_t bitmap[64 * 27];
	bool display_on;
	bool changed;
} glcd_frame_t;

/* SED1335F0B graphic LCD controller with 32 KB of its own SRAM, behind the
 * SC-8850's 160 x 64 panel. */

typedef struct glcd
{
	glcd_frame_t out;
	uint8_t vram[0x8000];

	uint8_t command;
	uint8_t param;

	bool display;
	bool sleep;
	bool dirty;

	uint8_t m0, m1, m2, ws, iv, wf;
	uint8_t fx, fy;
	uint16_t cr, tcr, lf, ap;

	uint16_t sad1, sad2, sad3, sad4;
	uint16_t sl1, sl2;

	uint16_t sag;
	uint8_t hdotscr;
	uint8_t mx, dm1, dm3, ov;
	uint8_t fc, fp;
	uint8_t crx, cry, cm;

	uint16_t csr;
	uint8_t csrdir;

	uint32_t flash_count;
	uint32_t flash_period;
	uint32_t flash_phase;
} glcd_t;

void glcd_init(glcd_t *g);
void glcd_reset(glcd_t *g);
uint8_t glcd_read(glcd_t *g, uint32_t offset);
void glcd_write(glcd_t *g, uint32_t offset, uint8_t data);
void glcd_frame(glcd_t *g);
const glcd_frame_t *glcd_out(glcd_t *g);
/* the panel's dots, a byte each, 255 lit, GLCD_WIDTH to a line */
void glcd_bitmap(const glcd_frame_t *f, uint8_t *frame);

struct state_registry;
void glcd_state(glcd_t *g, struct state_registry *reg);

#endif
