#ifndef SCEMU_KORG_TG_H
#define SCEMU_KORG_TG_H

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

/* Korg TG I and TG II (Fujitsu MB87402, MB87403A), the M1's, M1R's and M3R's tone generator: 16 voices of 16-bit words,
   8 taps of interpolation from a ROM. */

constexpr int KORG_TG_TAPS = 8;
constexpr int KORG_TG_PHASES = 4096;
constexpr int KORG_TG_KERNEL_SIZE = KORG_TG_PHASES * KORG_TG_TAPS;

class KorgTg
{
public:
	struct Voice
	{
		uint32_t pitch;
		uint32_t address;
		uint32_t loop;
		uint32_t end;
		uint32_t start;
		bool looped;
		bool active;
	};

	/* `wave_bus` is the wave space the board decodes, 24 address bits of 16-bit words; a voice stays in one 1M-word page
	   of it, and one the bus has in page16 plays without its callbacks.  `kernel_rom` is the interpolation ROM's first
	   KORG_TG_KERNEL_SIZE bytes, read here only */
	void init(const core::Bus *wave_bus, const uint8_t *kernel_rom);
	/* stops the voices and keeps the rest */
	void reset();
	/* the registers by number, 0-0x1ff, a byte each; the board must run the frames due before an access.  A read has no
	   side effects */
	uint8_t read(unsigned offset) const;
	void write(unsigned offset, uint8_t data);
	/* up to KORG_FRAMES frames into out, a KorgVdf's input as it stands */
	void run(int frames);
	void state(core::StateRegistry *reg);

	const core::Bus *wave;
	std::array<Voice, KORG_VOICES> voices;
	uint32_t host_address;
	uint16_t host_data;
	KorgVoices out;
	/* the weights of a phase, the oldest word's first */
	int16_t kernel[KORG_TG_PHASES][KORG_TG_TAPS];
};

}

#endif
