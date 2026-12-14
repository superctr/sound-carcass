#ifndef PERIPH_JD990_HLE_H
#define PERIPH_JD990_HLE_H

#include <cstdint>
#include <cstddef>
#include "cpu/h8500.h"
#include "dsp/ep.h"
#include "periph/sed1335.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The program of the JD-990's ISP, the H8/570's sub-processor, high-level: the firmware's 1 ms tick, the demo songs'
 * tick, the display transfer from the work RAM into the LCD controller, the panel scan and the lamps, the encoder, the
 * active-sensing timer, the tones' LFO phases, the FXM pitch switching and the tones' sync.  It works on the CPU's ISP
 * registers, the 64 kB work RAM and the EP, and its periods are counted in 44.1 kHz frames. */

constexpr uint32_t JD990_HLE_FRAME_RATE = 44100u;
constexpr int JD990_HLE_COLUMNS = 8;
constexpr int JD990_HLE_LAMP_COLUMNS = 5;
constexpr int JD990_HLE_VOICES = 24;

class Jd990Hle
{
public:
	void init(cpu::H8500 *h8, uint8_t *work_ram, Sed1335 *sed, dsp::Ep *pcm);
	void reset();
	/* the CPU's side, from the H8/570's hooks: a data register byte written, the ISP's reset held or released */
	void dr_write(int offset, uint8_t data);
	void held(bool hold);
	/* CTRL5, which stops the panel scan while it is high */
	void ctrl5(bool high);
	/* the PCM card's sense line changed: a card put in or taken out */
	void card(bool in);
	/* one frame's worth of the program */
	void frame();
	void state(core::StateRegistry *reg);

	cpu::H8500 *cpu;
	uint8_t *ram;
	Sed1335 *lcd;
	dsp::Ep *ep;

	bool running;
	uint32_t tick_phase;
	uint32_t fxm_phase;
	uint8_t control;
	uint8_t scan_column;
	bool scan_held;
	uint8_t resume_ticks;
	uint8_t scan_state[JD990_HLE_COLUMNS];
	uint16_t sense_ticks;
	bool sense_counting;
	uint8_t fxm_count[JD990_HLE_VOICES];
	uint8_t fxm_side[JD990_HLE_VOICES];
	uint8_t lfo_tick;
	uint8_t song_tick;

	/* the panel: a column's switches a byte, pressed 1; the encoder's steps not yet delivered */
	uint8_t keys[JD990_HLE_COLUMNS];
	int32_t encoder;
	/* the lamp latch as last scanned out: bit 4 * column + line */
	uint32_t lamps;
};

}

#endif
