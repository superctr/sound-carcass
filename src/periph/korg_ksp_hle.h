#ifndef SCEMU_KORG_KSP_HLE_H
#define SCEMU_KORG_KSP_HLE_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A stand-in for the program of the 01R/W's panel processor (an M37450's mask ROM, not dumped), from the main CPU's side
 * of the line between them: each interrupt swaps a byte.  It reports switches and analog inputs, all of them after a
 * reset and then those that change, and takes the lamps' columns and the display's contrast. */

constexpr int KORG_KSP_LINES = 5;
constexpr int KORG_KSP_CHANNELS = 8;
constexpr int KORG_KSP_LAMP_COLUMNS = 4;

class KorgKspHle
{
public:
	/* `clock` the rate of the times given and returned */
	void init(uint32_t clock);
	/* power-on: held in reset, the lamps dark */
	void power_on();
	/* its RESET pin, let go or held, at a time */
	void run(bool on, uint64_t now);
	/* the byte the CPU takes, its own last written one going the other way */
	uint8_t read(uint64_t now);
	void write(uint8_t data) { input = data; }
	/* when it next asks for the CPU, UINT64_MAX for never; poll at that time raises the line */
	uint64_t next() const { return due; }
	void poll(uint64_t now);
	void state(core::StateRegistry *reg);

	/* the panel: pressed switches, a bit a switch of a line, and the analog inputs, set by the board */
	std::array<uint8_t, KORG_KSP_LINES> switches;
	std::array<uint8_t, KORG_KSP_CHANNELS> analog;
	/* the line to the CPU's interrupt */
	bool request;
	/* bit 4 * column + lamp, lit; the contrast as last sent, 0 to 13 */
	uint16_t lamps;
	uint8_t contrast;

private:
	void queue(uint8_t data);
	void scan(bool all);
	static bool state_restored(void *user);

	uint32_t start_, gap_;
	uint64_t due;
	bool running_;
	uint8_t input;
	uint8_t column_;
	std::array<uint8_t, KORG_KSP_LINES> switches_seen_;
	std::array<uint8_t, KORG_KSP_CHANNELS> analog_seen_;
	std::array<uint8_t, 256> queue_;
	uint8_t head_, tail_;
};

}

#endif
