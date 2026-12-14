#ifndef SCEMU_MSX_MOUSE_H
#define SCEMU_MSX_MOUSE_H

#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A mouse on the MSX general-purpose port, as Roland's MU-1 is: each edge of the strobe line (pin 8) puts the next
 * nibble on pins 1-4, X high, X low, Y high, Y low, the counts taken at the first edge and each sent as the negated
 * motion since the last (right and down positive); a strobe left alone for a while starts the sequence again.  Its
 * buttons pull pins 6 and 7 low.  Time is the board's unit, `clock` per second, given as `now`. */

constexpr uint32_t MSX_MOUSE_LEFT = 1u;
constexpr uint32_t MSX_MOUSE_RIGHT = 2u;

class MsxMouse
{
public:
	void init(uint32_t hz);
	/* the strobe low, the sequence at its start, no motion pending, the buttons kept */
	void reset();
	/* motion in counts, right and down positive, kept until the mouse sends it */
	void move(int right, int down);
	/* MSX_MOUSE_LEFT and MSX_MOUSE_RIGHT, held */
	void set_buttons(unsigned held);
	void write_strobe(bool level, uint64_t now);
	/* pins 1-4 in bits 0-3, pins 6 and 7 in bits 4 and 5 (low while a button is held); bits 6 and 7 read set */
	uint8_t read() const;
	void state(core::StateRegistry *reg);

	uint32_t clock;
	uint64_t timeout;

	int32_t dx, dy;
	uint8_t buttons;

	bool strobe;
	uint8_t phase;
	uint8_t x, y;
	uint64_t last_edge;
};

}

#endif
