#ifndef SCEMU_M66273_H
#define SCEMU_M66273_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Mitsubishi M66273FP LCD controller with its 19 200-byte VRAM, reached through the MCS window: the VRAM at 0000-4AFF
 * and the control registers at 5000-509E, a register a byte at an even address.  Time is MPUCLK, which the board feeds
 * it with m66273_advance; CSE and LCDENB go to the board as callbacks.  A dot's grey is its average drive over the
 * sixteen frames of the pattern table, level 0 (never driven) to 16 (always driven). */

#define M66273_VRAM_SIZE 0x4b00u
#define M66273_LEVELS 17

typedef void (*m66273_line_fn)(void *user, bool state);

typedef struct m66273
{
	uint8_t vram[M66273_VRAM_SIZE];
	uint8_t pattern[64];

	uint8_t r1, r2;
	uint8_t cr, lpw, csw, slt;
	uint16_t sa1, sa2;
	uint8_t sa1l, sa2l;
	uint8_t mt;
	uint16_t idx;
	bool cse;
	bool lcdenb;
	uint64_t timer;

	uint32_t clock;
	m66273_line_fn cse_fn, lcdenb_fn;
	void *user;

	uint32_t generation;
} m66273_t;

/* `clock` is MPUCLK in Hz; either callback may be NULL */
void m66273_init(m66273_t *m, uint32_t clock, m66273_line_fn cse_fn, m66273_line_fn lcdenb_fn, void *user);
/* the registers; the VRAM and the pattern table keep what they hold */
void m66273_reset(m66273_t *m);

/* the MCS window, offset 0000-7FFF */
uint8_t m66273_read(m66273_t *m, uint32_t offset);
void m66273_write(m66273_t *m, uint32_t offset, uint8_t data);
/* the control registers alone, offset 00-9E */
uint8_t m66273_reg_read(m66273_t *m, unsigned offset);
void m66273_reg_write(m66273_t *m, unsigned offset, uint8_t data);

/* a whole number of MPUCLK cycles */
void m66273_advance(m66273_t *m, uint64_t clocks);
/* the MPUCLK cycles to CSE's next edge, or UINT64_MAX with none due */
uint64_t m66273_next_event(const m66273_t *m);
/* MPUCLK cycles a character and a frame, zero when the controller does not scan */
uint32_t m66273_character_clocks(const m66273_t *m);
uint64_t m66273_frame_clocks(const m66273_t *m);

static inline bool m66273_cse(const m66273_t *m) { return m->cse; }
static inline bool m66273_lcdenb(const m66273_t *m) { return m->lcdenb; }

/* the screen the registers set up, in dots */
void m66273_size(const m66273_t *m, unsigned *width, unsigned *height);
/* What the glass shows: width x height dots, one byte a dot, 255 x level / 16, rows `stride` bytes apart.  Dots the
 * controller does not scan are level zero, or 16 with REV. */
void m66273_render(const m66273_t *m, uint8_t *frame, size_t stride, unsigned width, unsigned height);

struct state_registry;
void m66273_state(m66273_t *m, struct state_registry *reg);

#endif
