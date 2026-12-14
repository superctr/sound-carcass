#ifndef SCEMU_EP_H
#define SCEMU_EP_H

#include <array>
#include <cstdint>
#include <cstddef>
#include "core/bus.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland EP (Fujitsu MB87731A), the JD-800's and JD-990's PCM sample player: 32 voices over a byte-wide wave space
   of 24 address bits, one output word per voice, one frame per sample. */

enum
{
	EP_VOICES = 32,
	EP_WORDS = 0x40,
	EP_OUTPUT_ONE = 1 << 17
};

constexpr uint32_t EP_ADDRESS_MASK = 0x00ffffffu;
constexpr uint32_t EP_PAGE_MASK = 0x000fffffu;

enum
{
	EP_CONFIG = 0x00, EP_VOICES_IN_USE = 0x01, EP_READ_DATA = 0x02, EP_IRQ_VOICE = 0x04,
	EP_STOP_HIGH = 0x06, EP_STOP_LOW = 0x07, EP_END_HIGH = 0x08, EP_END_LOW = 0x09, EP_LOOP_HIGH = 0x0a, EP_LOOP_LOW = 0x0b,
	EP_START_HIGH = 0x0c, EP_START_LOW = 0x0d, EP_KEY_LOW = 0x0e, EP_KEY_HIGH = 0x0f,
	EP_PITCH = 0x17, EP_GATE = 0x19, EP_WAVE = 0x1d, EP_READ_LOW = 0x1e, EP_READ_HIGH = 0x1f,
	EP_RESET = 0x2f, EP_SELECT = 0x3e
};

class Ep
{
public:
	struct Link
	{
		void (*irq)(void *user, bool state);
		void *user;
	};

	struct Voice
	{
		std::array<uint16_t, EP_WORDS> regs;
		uint32_t address;
		uint16_t phase;
		int32_t predictor;
		bool backward;
		bool running;
		bool wrapped;
	};

	/* `wave_bus` is the wave space the board decodes, read a byte at a time; the board owns it.  link.irq is called when
	   the interrupt line changes, irq its state */
	void init(const Link *wiring, const core::Bus *wave_bus);
	void reset();
	/* the window of 64 words by word offset; the board must run the frames due before an access.  read takes the
	   interrupt's voice as the CPU does, peek leaves it */
	uint16_t read(unsigned offset);
	uint16_t peek(unsigned offset) const;
	void write(unsigned offset, uint16_t data);
	/* a voice's pitch word from a second bus master, the select left alone */
	void voice_pitch_w(unsigned voice, uint16_t data);
	/* a voice's read set back to a start pair (its 0018 and 001A words) from a second bus master, as the key-on sets it */
	void voice_restart(unsigned voice, uint16_t start_high, uint16_t start_low);
	/* one frame: out[n] is voice n's word, EP_OUTPUT_ONE the TVF's input full scale, so it is Tvf::run's in[n] as it
	   stands */
	void run();
	void state(core::StateRegistry *reg);

	Link link;
	const core::Bus *wave;
	std::array<uint16_t, EP_WORDS> regs;
	std::array<Voice, EP_VOICES> voices;
	uint32_t key_mask;
	uint32_t irq_pending;
	bool irq;
	std::array<int32_t, EP_VOICES> out;
	int16_t interp_weights[3][128];
};

}

#endif
