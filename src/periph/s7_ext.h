#ifndef SCEMU_S7_EXT_H
#define SCEMU_S7_EXT_H

#include "core/geometry.h"
#include <optional>
#include <cstdint>
#include "scemu/scemu.h"
#include "periph/msx_mouse.h"
#include "periph/rc100_hle.h"
#include "periph/s7_ga.h"
#include "periph/rf5c16.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The S-7xx's EXT CTRL port as the panel gate array has it: F006 the mode (bits 0 and 1 make pins 6 and 7 outputs, the
 * RC-100's clocks), F008 the lines (bits 0-3 pins 1-4, bits 4-5 pins 6-7, bit 6 pin 8, the strobe or DATA 2), and what
 * is plugged into it: nothing, the MU-1 mouse, the RC-100, or the RC-100 with the mouse in its jack.  Time is the
 * board's state clock. */

/* look for the routine (where it was, then where the known systems have it, then everywhere), at most once a second
 * of `frame` at `rate` while it is not found; false while the system has not got one */
class S7Ext
{
public:
	void init(uint32_t clock);
	/* power-on: the lines released, the device's own reset */
	void reset(uint64_t now);
	void plug(scemu_ext_port_t plugged, uint64_t now);
	void write_mode(uint8_t data, uint64_t now);
	void write(uint8_t data, uint64_t now);
	uint8_t read(uint64_t now);
	/* the remote's frames up to `now` */
	void advance(uint64_t now);
	/* the host's mouse and remote: motion and buttons (SCEMU_MOUSE_*), the remote's keys, dial and LEDs */
	void move_mouse(int dx, int dy, unsigned buttons);
	void remote_key(scemu_remote_key_t key, bool down);
	void remote_dial(int steps);
	uint32_t remote_leds() const;
	void state(core::StateRegistry *reg);
	/* after a state's load: the remote's jack from the device */
	void restored();

	scemu_ext_port_t device;
	MsxMouse mouse;
	Rc100Hle remote;
	uint8_t mode;
	uint8_t latch;
	bool pin6, pin7, pin8;
};

/* The firmware's pointer: the routine that moves it by the mouse's deltas (its opening and the four clamps after it)
 * found in DRAM, its registers (X a word, Y a byte) and the clamps' limits.  A position given is written into the
 * registers as the CPU reaches the routine's opening, so the routine adds the deltas to it and clamps it as it does a
 * mouse's; where the routine has not run for a tenth of a second (the firmware not polling a mouse), at a frame's start
 * outside it. */
class S7Pointer
{
public:
	bool locate(const S7Ga *ga, uint64_t frame, uint32_t rate);
	/* a position in the firmware's units, clamped to its limits now; false where the routine is not known */
	bool set(S7Ga *ga, int px, int py, uint64_t frame);
	std::optional<core::Point> get(const S7Ga *ga) const;
	/* before each instruction while a position is pending */
	void watch(S7Ga *ga);
	/* at a frame's start: a position pending too long written there */
	void apply(S7Ga *ga, uint64_t frame, uint32_t rate);
	/* the same in the video chip's picture dots (its cursor's units), the routine looked for first */
	bool set_dots(S7Ga *ga, const Rf5c16 *vdp, uint64_t frame, uint32_t rate, int px, int py);
	std::optional<core::Point> get_dots(S7Ga *ga, const Rf5c16 *vdp, uint64_t frame, uint32_t rate);

	bool found;
	uint32_t at;
	uint8_t x_reg, y_reg;
	uint16_t limit[4];
	uint64_t searched;
	bool pending;
	uint64_t since;
	uint16_t x;
	uint8_t y;
};

}

#endif
