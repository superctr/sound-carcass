#ifndef SCEMU_TC160G22AF_H
#define SCEMU_TC160G22AF_H

#include <array>
#include <cstdint>
#include "cpu/sh2.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The TC160G22AF gate array of the SC-8850, the XV-3080 and the XV-5080: sixteen interrupt sources on one line,
 * the switch matrix and the value encoder, the LED matrix's rows, the LCD port and the P port, and five timers.
 * The board says which interrupt line it drives, whether the LCD port is a display's bus or two latches, and which
 * columns a closed switch pulls low. */

constexpr int TC160G22AF_SOURCE_KEY = 0;
constexpr int TC160G22AF_SOURCE_ENCODER = 1;
constexpr int TC160G22AF_SOURCE_MIDI = 7;

constexpr int TC160G22AF_LEDS = 0x10;
constexpr int TC160G22AF_LP_HIGH = 0x38;
constexpr int TC160G22AF_LP_LOW = 0x39;
constexpr int TC160G22AF_PORT0 = 0x3a;
constexpr int TC160G22AF_PORT1 = 0x3b;

constexpr int TC160G22AF_ROWS = 8;
constexpr int TC160G22AF_FIFO = 64;
constexpr int TC160G22AF_TIMERS = 5;

class Tc160g22af
{
public:
	void reset(cpu::Sh2 *cpu);
	uint8_t read(cpu::Sh2 *cpu, uint32_t reg);
	void write(cpu::Sh2 *cpu, uint32_t reg, uint8_t data);
	/* one frame at `rate` frames a second: the switch scan and the timers */
	void frame(cpu::Sh2 *cpu, uint32_t rate);
	void raise(cpu::Sh2 *cpu, int source);
	/* activity on the MIDI IN pin, which starts timer source 7 again */
	void midi_in();
	void set_key(int code, bool down);
	uint8_t led_row(int row) const { return regs[TC160G22AF_LEDS + row]; }
	void state(core::StateRegistry *reg);

	/* the board's wiring, set before reset */
	int irq;
	bool lcd_bus;
	uint8_t pulled_low;

	/* the inputs */
	std::array<uint8_t, 2> port_in;
	int32_t dial;

	/* the LCD port's pins where it is two latches */
	uint8_t lp;
	bool presented;

	std::array<uint8_t, 0x100> regs;
	uint16_t requests;
	uint8_t source;
	uint8_t keys[TC160G22AF_ROWS];
	uint8_t seen[TC160G22AF_ROWS];
	uint8_t key;
	bool key_waiting;
	std::array<uint8_t, TC160G22AF_FIFO> fifo;
	uint8_t head;
	uint8_t tail;
	int32_t delta;
	uint32_t scan_phase;
	uint32_t timer_phase[TC160G22AF_TIMERS];
};

}

#endif
