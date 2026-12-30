#ifndef SCEMU_KORG_TG88_H
#define SCEMU_KORG_TG88_H

#include <array>
#include <cstdint>
#include "core/bus.h"
#include "dsp/korg_frames.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Korg TG88 (Fujitsu MB87726), the 01/W family's tone generator: 32 voices of 16-bit words, 8 taps of interpolation and a
   linear level ramp each. */

constexpr int KORG_TG88_TAPS = 8;
constexpr int KORG_TG88_PHASES = 4096;
constexpr int KORG_TG88_VOICE_REGISTERS = 16;

class KorgTg88
{
public:
	struct Voice
	{
		uint32_t start;
		uint32_t address;
		uint16_t fraction;
		int32_t level;
		uint16_t target;
		int16_t rate;
		uint8_t pending;
		bool looped;
		bool active;
		/* at the next step, back to the start: its source voice has wrapped */
		bool restart;
	};

	/* `wave_bus` is the wave space the board decodes, 16 banks of 1M 16-bit words, 0-7 the ROMs' and 8-15 the card's; a
	   voice stays in one bank, and one the bus has in page16 plays without its callbacks */
	void init(const core::Bus *wave_bus);
	/* stops the voices and keeps the rest */
	void reset();
	/* the registers by word, 0-0x1ff, `data` and `mask` in the bus's lanes; the board must run the frames due before an
	   access.  A read has no side effects; that of a word of the wave space goes through the bus */
	uint16_t read(unsigned offset) const;
	void write(unsigned offset, uint16_t data, uint16_t mask = 0xffff);
	/* up to KORG_FRAMES frames into out, for a KorgWs89 */
	void run(int frames);
	/* frames from `first` on, the voices one after another */
	void run_voices(int first, int frames);
	void state(core::StateRegistry *reg);

	const core::Bus *wave;
	std::array<uint16_t, KORG_01W_VOICES * KORG_TG88_VOICE_REGISTERS> registers;
	std::array<Voice, KORG_01W_VOICES> voices;
	Korg01wVoices out;
	/* the weights of a phase, the oldest word's first */
	int16_t kernel[KORG_TG88_PHASES][KORG_TG88_TAPS];
};

}

#endif
