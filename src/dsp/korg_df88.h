#ifndef SCEMU_KORG_DF88_H
#define SCEMU_KORG_DF88_H

#include <array>
#include <cstdint>
#include "dsp/korg_frames.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Korg DF88 (Fujitsu MB87727), the 01/W family's filter and amplifier: 32 voices, each with a treble emphasis, a four-pole
   lowpass, linear ramps and the pan to four buses. */

constexpr int KORG_DF88_POLES = 4;
constexpr int KORG_DF88_BANKS = 8;

class KorgDf88
{
public:
	struct Ramp
	{
		uint16_t target;
		int32_t level;
	};

	struct Voice
	{
		Ramp amplitude;
		Ramp pole;
		/* the last two words in, the newest first */
		int32_t input[2];
		int32_t state[KORG_DF88_POLES];
	};

	void init();
	/* the SFT0-2 strap: the buses' words are the sums >> (8 - shift); kept through init */
	void set_shift(uint8_t pins) { shift = pins & 7; }
	/* clears the filters and keeps the rest */
	void reset();
	/* the registers by word, `data` and `mask` in the bus's lanes: 0-0xff the voices', 0x180 the read port's (read also at 0),
	   0x1e0 its busy status, never set.  Banks 2 and 6 read the running amplitude and pole.  The board must run the frames
	   due before a write below 0x100 or a read; a read has no side effects */
	uint16_t read(unsigned offset) const;
	void write(unsigned offset, uint16_t data, uint16_t mask = 0xffff);
	/* up to KORG_FRAMES frames into buses, A to D the left, right, third and fourth output's, a KorgMde's input as it
	   stands */
	void run(const Korg01wVoices &in, int frames);
	void state(core::StateRegistry *reg);

	/* by bank, then by voice */
	std::array<std::array<uint16_t, KORG_01W_VOICES>, KORG_DF88_BANKS> registers;
	std::array<Voice, KORG_01W_VOICES> voices;
	uint16_t address;
	/* the sums that reach their bus a frame late */
	int32_t late[KORG_BUSES];
	KorgBuses buses;
	uint8_t shift = 7;
};

}

#endif
