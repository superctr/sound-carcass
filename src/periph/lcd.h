#ifndef SCEMU_LCD_H
#define SCEMU_LCD_H

#include <array>
#include <cstdint>
#include "scemu/scemu.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* HD44780 controller behind the RCM2024T glass, on its 8-bit interface. */

constexpr int LCD_DDRAM_SIZE = 0x80;
constexpr uint32_t LCD_CYCLE_NS = 3704u;
constexpr uint32_t LCD_BUSY_SHORT_CYCLES = 10u;
constexpr uint32_t LCD_BUSY_LONG_CYCLES = 410u;

/* the display's two lines of 40 as text, a character outside printable ASCII shown as '?' */
class Lcd
{
public:
	void init();
	void reset();
	void command(uint8_t data);
	void data(uint8_t data);
	uint8_t read_status() const;
	uint8_t read_data();
	void advance(uint32_t ns);
	void state(core::StateRegistry *reg);

	scemu_lcd_t out;
	std::array<uint8_t, LCD_DDRAM_SIZE> ddram;
	uint8_t address;
	bool cgram_mode;
	bool increment;
	bool entry_shift;
	bool two_line;
	uint8_t display_shift;
	uint32_t busy_ns;
};

void lcd_text(const scemu_lcd_t *out, char line1[41], char line2[41]);
/* whether either line holds the text */
bool lcd_shows(const scemu_lcd_t *out, const char *text);

}

#endif
