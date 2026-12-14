#ifndef SCEMU_ST7565_H
#define SCEMU_ST7565_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* Sitronix ST7565 LCD controller and driver: 65 x 132 dots of display data RAM on the chip, written over its
 * parallel interface.  The panel it drives is a window of its segments and commons: `width` dots across from
 * SEG `first_segment` in steps of `segment_step` (1 or -1), `height` commons from COM0. */

constexpr uint32_t ST7565_COLUMNS = 132u;
constexpr uint32_t ST7565_PAGES = 9u;
constexpr uint32_t ST7565_LAST_COLUMN = 0x83u;

class St7565
{
public:
	void init(unsigned across, unsigned down, int first, int step);
	/* the /RES pin: everything but the display data RAM */
	void reset();
	/* A0 low is the command register and the status, A0 high the display data */
	void write(unsigned a0, uint8_t data);
	uint8_t read(unsigned a0);
	void command(uint8_t data);
	void data_write(uint8_t data);
	uint8_t data_read();
	uint8_t status() const;
	/* What the glass shows: the panel's dots, one byte a dot, rows `stride` bytes apart, 255 a dark dot and 0 a clear
	 * one. */
	void render(uint8_t *dots, size_t stride) const;
	/* one dot of the panel */
	bool dot(unsigned x, unsigned y) const;
	void state(core::StateRegistry *reg);
	/* display off and all points on: the power saver */
	bool power_saver() const { return !display_on && all_on; }

	std::array<uint8_t, ST7565_PAGES * ST7565_COLUMNS> ram;

	uint8_t page;
	uint8_t column;
	uint8_t rmw_column;
	uint8_t start_line;
	uint8_t volume;
	uint8_t ratio;
	uint8_t power;
	uint8_t indicator;
	uint8_t holder;
	uint8_t pending;

	bool display_on;
	bool adc_reverse;
	bool com_reverse;
	bool inverse;
	bool all_on;
	bool bias;
	bool rmw;

	uint32_t generation;

	uint16_t width;
	uint16_t height;
	int16_t first_segment;
	int16_t segment_step;
};
}

#endif
