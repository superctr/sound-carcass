#ifndef SCEMU_S7_EXT_H
#define SCEMU_S7_EXT_H

#include <stdint.h>
#include <stdbool.h>
#include "scemu/scemu.h"
#include "periph/msx_mouse.h"
#include "periph/rc100_hle.h"
#include "periph/s7_ga.h"
#include "periph/rf5c16.h"

/* The S-7xx's EXT CTRL port as the panel gate array has it: F006 the mode (bits 0 and 1 make pins 6 and 7 outputs, the
 * RC-100's clocks), F008 the lines (bits 0-3 pins 1-4, bits 4-5 pins 6-7, bit 6 pin 8, the strobe or DATA 2), and what
 * is plugged into it: nothing, the MU-1 mouse, the RC-100, or the RC-100 with the mouse in its jack.  Time is the
 * board's state clock. */

typedef struct s7_ext
{
	scemu_ext_port_t device;
	msx_mouse_t mouse;
	rc100_hle_t remote;
	uint8_t mode;
	uint8_t latch;
	bool pin6, pin7, pin8;
} s7_ext_t;

void s7_ext_init(s7_ext_t *e, uint32_t clock);
/* power-on: the lines released, the device's own reset */
void s7_ext_reset(s7_ext_t *e, uint64_t now);
void s7_ext_plug(s7_ext_t *e, scemu_ext_port_t device, uint64_t now);

void s7_ext_write_mode(s7_ext_t *e, uint8_t data, uint64_t now);
void s7_ext_write(s7_ext_t *e, uint8_t data, uint64_t now);
uint8_t s7_ext_read(s7_ext_t *e, uint64_t now);
/* the remote's frames up to `now` */
void s7_ext_advance(s7_ext_t *e, uint64_t now);

/* the host's mouse and remote: motion and buttons (SCEMU_MOUSE_*), the remote's keys, dial and LEDs */
void s7_ext_mouse(s7_ext_t *e, int dx, int dy, unsigned buttons);
void s7_ext_remote_key(s7_ext_t *e, scemu_remote_key_t key, bool down);
void s7_ext_remote_dial(s7_ext_t *e, int steps);
uint32_t s7_ext_remote_leds(const s7_ext_t *e);

struct state_registry;
void s7_ext_state(s7_ext_t *e, struct state_registry *reg);
/* after a state's load: the remote's jack from the device */
void s7_ext_restored(s7_ext_t *e);

/* The firmware's pointer: the routine that moves it by the mouse's deltas (its opening and the four clamps after it)
 * found in DRAM, its registers (X a word, Y a byte) and the clamps' limits.  A position given is written into the
 * registers as the CPU reaches the routine's opening, so the routine adds the deltas to it and clamps it as it does a
 * mouse's; where the routine has not run for a tenth of a second (the firmware not polling a mouse), at a frame's start
 * outside it. */
typedef struct s7_pointer
{
	bool found;
	uint32_t at;
	uint8_t x_reg, y_reg;
	uint16_t limit[4];
	uint64_t searched;
	bool pending;
	uint64_t since;
	uint16_t x;
	uint8_t y;
} s7_pointer_t;

/* look for the routine (where it was, then where the known systems have it, then everywhere), at most once a second
 * of `frame` at `rate` while it is not found; false while the system has not got one */
bool s7_pointer_locate(s7_pointer_t *p, const s7_ga_t *ga, uint64_t frame, uint32_t rate);
/* a position in the firmware's units, clamped to its limits now; false where the routine is not known */
bool s7_pointer_set(s7_pointer_t *p, s7_ga_t *ga, int x, int y, uint64_t frame);
bool s7_pointer_get(const s7_pointer_t *p, const s7_ga_t *ga, int *x, int *y);
/* before each instruction while a position is pending */
void s7_pointer_watch(s7_pointer_t *p, s7_ga_t *ga);
/* at a frame's start: a position pending too long written there */
void s7_pointer_apply(s7_pointer_t *p, s7_ga_t *ga, uint64_t frame, uint32_t rate);
/* the same in the video chip's picture dots (its cursor's units), the routine looked for first */
bool s7_pointer_set_dots(s7_pointer_t *p, s7_ga_t *ga, const rf5c16_t *vdp, uint64_t frame, uint32_t rate, int x, int y);
bool s7_pointer_get_dots(s7_pointer_t *p, s7_ga_t *ga, const rf5c16_t *vdp, uint64_t frame, uint32_t rate, int *x, int *y);

#endif
