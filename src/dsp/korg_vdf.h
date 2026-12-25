#ifndef SCEMU_KORG_VDF_H
#define SCEMU_KORG_VDF_H

#include <array>
#include <cstdint>
#include "dsp/korg_frames.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Korg VDF (Fujitsu MB87404), the M1's, M1R's and M3R's filter and amplifier: 16 voices, two one-pole sections each with
   coefficients from a ROM, linear ramps and the pan to four buses. */

constexpr int KORG_VDF_PASSES = 2;
constexpr int KORG_VDF_TABLE = 0x1000;
constexpr int KORG_VDF_ROM_SIZE = 4 * KORG_VDF_TABLE;

class KorgVdf
{
public:
	struct Ramp
	{
		uint16_t next_rate;
		uint16_t rate;
		uint16_t target;
		int32_t level;
	};

	struct Voice
	{
		Ramp amplitude;
		Ramp cutoff;
		uint16_t pan;
		int32_t x1[KORG_VDF_PASSES];
		int32_t y1[KORG_VDF_PASSES];
	};

	/* `table_rom` is the KORG_VDF_ROM_SIZE bytes of the ROM bank the board selects, read here only.  `osel` is the strap:
	   low, the voices go out one by one to another VDF; high, panned to the buses, to the MDE */
	void init(const uint8_t *table_rom, bool osel);
	/* clears the filters and keeps the rest */
	void reset();
	/* the registers by number, 0-0xff, a byte each, a word taking effect with its high byte; the board must run the frames
	   due before a write to an odd one.  A read is the busy status, never set */
	uint8_t read(unsigned offset) const;
	void write(unsigned offset, uint8_t data);
	/* up to KORG_FRAMES frames: with OSEL low into out, with it high into buses, A to D the left, right, third and fourth
	   output's, a KorgMde's input as it stands */
	void run(const KorgVoices &in, int frames);
	void state(core::StateRegistry *reg);

	bool to_buses;
	std::array<Voice, KORG_VOICES> voices;
	/* the sums of A and C that reach their bus a frame late */
	int32_t late[2];
	uint8_t latch;
	KorgVoices out;
	KorgBuses buses;
	int16_t pole[KORG_VDF_TABLE];
	int16_t gain[KORG_VDF_TABLE];
};

}

#endif
