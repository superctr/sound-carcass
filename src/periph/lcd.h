#ifndef SCEMU_LCD_H
#define SCEMU_LCD_H

#include <stdint.h>
#include <stdbool.h>
#include "scemu/scemu.h"

/* HD44780 controller behind the RCM2024T glass, on its 8-bit interface. */

#define LCD_DDRAM_SIZE 0x80
#define LCD_CYCLE_NS 3704u
#define LCD_BUSY_SHORT_CYCLES 10u
#define LCD_BUSY_LONG_CYCLES 410u

typedef struct lcd
{
	scemu_lcd_t out;
	uint8_t ddram[LCD_DDRAM_SIZE];
	uint8_t address;
	bool cgram_mode;
	bool increment;
	bool entry_shift;
	bool two_line;
	uint8_t display_shift;
	uint32_t busy_ns;
} lcd_t;

void lcd_init(lcd_t *lcd);
void lcd_reset(lcd_t *lcd);
void lcd_command(lcd_t *lcd, uint8_t data);
void lcd_data(lcd_t *lcd, uint8_t data);
uint8_t lcd_read_status(const lcd_t *lcd);
uint8_t lcd_read_data(lcd_t *lcd);
void lcd_advance(lcd_t *lcd, uint32_t ns);

/* the display's two lines of 40 as text, a character outside printable ASCII shown as '?' */
void lcd_text(const scemu_lcd_t *out, char line1[41], char line2[41]);
/* whether either line holds the text */
bool lcd_shows(const scemu_lcd_t *out, const char *text);

struct state_registry;
void lcd_state(lcd_t *lcd, struct state_registry *reg);

#endif
