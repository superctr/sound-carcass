#ifndef SCEMU_KORG_WS89_H
#define SCEMU_KORG_WS89_H

#include <array>
#include <cstdint>
#include "dsp/korg_frames.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Korg WS89 (Fujitsu MB635107), the 01/W's and 01R/W's waveshaper: 32 voices, each through one of 64 curves from a ROM and a
   DC blocker, or past both. */

constexpr int KORG_WS89_CURVES = 64;
constexpr int KORG_WS89_CURVE = 1024;
constexpr int KORG_WS89_TABLE = KORG_WS89_CURVES * KORG_WS89_CURVE;

class KorgWs89
{
public:
	struct Voice
	{
		uint8_t shape;
		int32_t last;
		int32_t state;
	};

	/* `curves` is the ROM's KORG_WS89_TABLE words, which the board keeps; every voice is bypassed at power-on, and a
	   machine's reset leaves the chip as it is */
	void init(const uint16_t *curves);
	/* the registers by number, 0-0x3f, a byte each, write only; the board must run the frames due before a write */
	void write(unsigned offset, uint8_t data);
	/* up to KORG_FRAMES frames in place: a KorgTg88's out, then a KorgDf88's input */
	void run(Korg01wVoices &words, int frames);
	void state(core::StateRegistry *reg);

	const uint16_t *table;
	std::array<Voice, KORG_01W_VOICES> voices;
};

}

#endif
