#ifndef SCEMU_EE93C46_H
#define SCEMU_EE93C46_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A 93C46 Microwire serial EEPROM, 64 words of 16 bits (ORG tied for x16): CS, SK and DI in, DO out.  The part keeps
 * no clock: the board calls write_pins() with the three levels whenever its port latch changes and reads DO
 * with data_out(), both with `now` in its own time unit, `clock` in Hz given to init converting the programming
 * times.  Inputs are sampled on SK's rising edge while CS is high; CS low ends the command, and a write, erase,
 * write-all or erase-all starts then, if enabled.  When CS goes high again DO reads 0 while busy and 1 when ready,
 * until the next start bit.  A released DO reads 1. */

constexpr uint32_t EE93C46_WORDS = 64u;

constexpr uint32_t EE93C46_WRITE_US = 1750u;
constexpr uint32_t EE93C46_ERASE_US = 1000u;
constexpr uint32_t EE93C46_WRAL_US = 8000u;
constexpr uint32_t EE93C46_ERAL_US = 8000u;

class Ee93c46
{
public:
	/* blank, every word FFFF; `clock` the board's time unit per second */
	void init(uint32_t rate);
	/* the programming times in microseconds */
	void set_times(unsigned write_us, unsigned erase_us, unsigned wral_us, unsigned eral_us);
	/* power-on state: command idle, writes disabled, not busy; the memory kept */
	void reset();
	void write_pins(bool cs_pin, bool sk_pin, bool di_pin, uint64_t now);
	/* DO as the board reads it, a released line 1 */
	bool data_out(uint64_t now) const;
	void state(core::StateRegistry *reg);

	std::array<uint16_t, EE93C46_WORDS> data;

	uint32_t clock;
	uint64_t write_ticks, erase_ticks, wral_ticks, eral_ticks;
	uint64_t busy_until;

	uint8_t cs, sk, di;
	uint8_t phase;
	uint8_t bits;
	uint8_t command;
	uint8_t addr;
	uint8_t op;
	uint16_t shift;
	uint8_t rdpos;
	uint8_t dummy;
	uint8_t dout;
	bool enabled;
	bool armed;
	bool status;
	bool written;            /* set when the memory changes, for the board to save it; the board clears it */
};

}

#endif
