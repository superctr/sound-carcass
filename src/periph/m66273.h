#ifndef SCEMU_M66273_H
#define SCEMU_M66273_H

#include "core/geometry.h"
#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* Mitsubishi M66273FP LCD controller with its 19 200-byte VRAM, reached through the MCS window: the VRAM at 0000-4AFF
 * and the control registers at 5000-509E, a register a byte at an even address.  Time is MPUCLK, which the board feeds
 * it with advance(); CSE and LCDENB go to the board as callbacks.  A dot's grey is its average drive over the
 * sixteen frames of the pattern table, level 0 (never driven) to 16 (always driven). */

constexpr uint32_t M66273_VRAM_SIZE = 0x4b00u;
constexpr int M66273_LEVELS = 17;

class M66273
{
public:
	using LineFn = void (*)(void *user, bool state);

	/* `clock_hz` is MPUCLK in Hz; either callback may be nullptr */
	void init(uint32_t clock_hz, LineFn on_cse, LineFn on_lcdenb, void *owner);
	/* the registers; the VRAM and the pattern table keep what they hold */
	void reset();
	/* the MCS window, offset 0000-7FFF */
	uint8_t read(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	/* the control registers alone, offset 00-9E */
	uint8_t reg_read(unsigned offset);
	void reg_write(unsigned offset, uint8_t data);
	/* a whole number of MPUCLK cycles */
	void advance(uint64_t clocks);
	/* the MPUCLK cycles to CSE's next edge, or UINT64_MAX with none due */
	uint64_t next_event() const;
	/* MPUCLK cycles a character and a frame, zero when the controller does not scan */
	uint32_t character_clocks() const;
	uint64_t frame_clocks() const;
	/* the screen the registers set up, in dots */
	core::Size size() const;
	/* What the glass shows: width x height dots, one byte a dot, 255 x level / 16, rows `stride` bytes apart.  Dots the
	 * controller does not scan are level zero, or 16 with REV. */
	void render(uint8_t *frame, size_t stride, unsigned width, unsigned height) const;
	void state(core::StateRegistry *reg);

	std::array<uint8_t, M66273_VRAM_SIZE> vram;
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
	LineFn cse_fn, lcdenb_fn;
	void *user;

	uint32_t generation;
};
}

#endif
