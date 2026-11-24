#include <string.h>
#include "periph/lcd.h"
#include "core/state.h"

static int view_index(const lcd_t *lcd, unsigned address)
{
	if (lcd->two_line)
	{
		if (address <= 0x27)
			return (int)address;
		if (address >= 0x40 && address <= 0x67)
			return (int)(address - 0x40 + 40);
		return -1;
	}
	return address <= 0x4f ? (int)address : -1;
}

static int cell_address(const lcd_t *lcd, int index)
{
	if (lcd->two_line)
		return index < 40 ? index : index - 40 + 0x40;
	return index;
}

static void refresh_cursor(lcd_t *lcd)
{
	lcd->out.cursor = lcd->cgram_mode ? 0xff : (uint8_t)view_index(lcd, lcd->address);
	lcd->out.display_shift = (uint8_t)(lcd->display_shift % (lcd->two_line ? 40 : 80));
	lcd->out.two_line = lcd->two_line;
}

static void refresh_view(lcd_t *lcd)
{
	for (int n = 0; n < 80; n++)
		lcd->out.ddram[n] = lcd->ddram[cell_address(lcd, n)];
	refresh_cursor(lcd);
}

void lcd_init(lcd_t *lcd)
{
	memset(lcd, 0, sizeof(*lcd));
}

void lcd_reset(lcd_t *lcd)
{
	memset(&lcd->out, 0, sizeof(lcd->out));
	memset(lcd->ddram, ' ', sizeof(lcd->ddram));
	lcd->address = 0;
	lcd->cgram_mode = false;
	lcd->increment = true;
	lcd->entry_shift = false;
	lcd->two_line = false;
	lcd->display_shift = 0;
	lcd->busy_ns = LCD_BUSY_LONG_CYCLES * LCD_CYCLE_NS;
	refresh_view(lcd);
	lcd->out.changed = true;
}

static void busy(lcd_t *lcd, unsigned cycles)
{
	lcd->busy_ns = cycles * LCD_CYCLE_NS;
}

static void step(lcd_t *lcd, int direction)
{
	if (lcd->cgram_mode)
		lcd->address = (uint8_t)((lcd->address + direction) & 0x3f);
	else if (!lcd->two_line && lcd->address == 0x4f && direction > 0)
		lcd->address = 0;
	else if (!lcd->two_line && lcd->address == 0 && direction < 0)
		lcd->address = 0x4f;
	else
		lcd->address = (uint8_t)((lcd->address + direction) & 0x7f);
}

static void shift_display(lcd_t *lcd, int direction)
{
	lcd->display_shift = (uint8_t)((lcd->display_shift + direction + 80) % 80);
}

void lcd_command(lcd_t *lcd, uint8_t data)
{
	bool visible = false;
	unsigned cycles = LCD_BUSY_SHORT_CYCLES;
	if (data & 0x80)
	{
		lcd->cgram_mode = false;
		lcd->address = data & 0x7f;
		visible = lcd->out.cursor_on || lcd->out.blink_on;
	}
	else if (data & 0x40)
	{
		lcd->cgram_mode = true;
		lcd->address = data & 0x3f;
		visible = lcd->out.cursor_on || lcd->out.blink_on;
	}
	else if (data & 0x20)
	{
		const bool two_line = (data & 0x08) != 0;
		const bool font10 = !two_line && (data & 0x04) != 0;
		visible = two_line != lcd->two_line || font10 != lcd->out.font10;
		lcd->two_line = two_line;
		lcd->out.font10 = font10;
	}
	else if (data & 0x10)
	{
		const int direction = (data & 0x04) ? 1 : -1;
		if (data & 0x08)
			shift_display(lcd, -direction);
		else
			step(lcd, direction);
		visible = true;
	}
	else if (data & 0x08)
	{
		lcd->out.display_on = (data & 0x04) != 0;
		lcd->out.cursor_on = (data & 0x02) != 0;
		lcd->out.blink_on = (data & 0x01) != 0;
		visible = true;
	}
	else if (data & 0x04)
	{
		lcd->increment = (data & 0x02) != 0;
		lcd->entry_shift = (data & 0x01) != 0;
	}
	else if (data & 0x02)
	{
		lcd->address = 0;
		lcd->cgram_mode = false;
		lcd->display_shift = 0;
		cycles = LCD_BUSY_LONG_CYCLES;
		visible = true;
	}
	else if (data & 0x01)
	{
		memset(lcd->ddram, ' ', sizeof(lcd->ddram));
		lcd->address = 0;
		lcd->cgram_mode = false;
		lcd->increment = true;
		lcd->display_shift = 0;
		cycles = LCD_BUSY_LONG_CYCLES;
		visible = true;
	}
	else
		return;
	busy(lcd, cycles);
	refresh_view(lcd);
	if (visible)
		lcd->out.changed = true;
}

void lcd_data(lcd_t *lcd, uint8_t data)
{
	const int direction = lcd->increment ? 1 : -1;
	if (lcd->cgram_mode)
		lcd->out.cgram[lcd->address & 0x3f] = data;
	else
	{
		const int index = view_index(lcd, lcd->address);
		if (index >= 0)
		{
			lcd->ddram[lcd->address] = data;
			lcd->out.ddram[index] = data;
		}
	}
	step(lcd, direction);
	if (lcd->entry_shift && !lcd->cgram_mode)
		shift_display(lcd, direction);
	busy(lcd, LCD_BUSY_SHORT_CYCLES);
	refresh_cursor(lcd);
	lcd->out.changed = true;
}

uint8_t lcd_read_status(const lcd_t *lcd)
{
	return (uint8_t)((lcd->busy_ns ? 0x80 : 0) | (lcd->cgram_mode ? lcd->address & 0x3f : lcd->address));
}

uint8_t lcd_read_data(lcd_t *lcd)
{
	uint8_t data = 0;
	if (lcd->cgram_mode)
		data = lcd->out.cgram[lcd->address & 0x3f];
	else if (view_index(lcd, lcd->address) >= 0)
		data = lcd->ddram[lcd->address];
	step(lcd, lcd->increment ? 1 : -1);
	busy(lcd, LCD_BUSY_SHORT_CYCLES);
	refresh_cursor(lcd);
	if (lcd->out.cursor_on || lcd->out.blink_on)
		lcd->out.changed = true;
	return data;
}

void lcd_advance(lcd_t *lcd, uint32_t ns)
{
	lcd->busy_ns = ns >= lcd->busy_ns ? 0 : lcd->busy_ns - ns;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	lcd_t *lcd = user;
	refresh_view(lcd);
	lcd->out.changed = true;
	return true;
}

void lcd_state(lcd_t *lcd, state_registry_t *reg)
{
	state_array(reg, 1, lcd->ddram);
	state_array(reg, 2, lcd->out.cgram);
	state_bool(reg, 3, lcd->out.display_on);
	state_bool(reg, 4, lcd->out.cursor_on);
	state_bool(reg, 5, lcd->out.blink_on);
	state_var(reg, 6, lcd->address);
	state_bool(reg, 7, lcd->cgram_mode);
	state_bool(reg, 8, lcd->increment);
	state_bool(reg, 9, lcd->entry_shift);
	state_bool(reg, 10, lcd->two_line);
	state_bool(reg, 11, lcd->out.font10);
	state_var(reg, 12, lcd->display_shift);
	state_var(reg, 13, lcd->busy_ns);
	state_after_load(reg, state_restored, lcd);
}

void lcd_text(const scemu_lcd_t *out, char line1[41], char line2[41])
{
	char *lines[2] = { line1, line2 };
	for (int row = 0; row < 2; row++)
	{
		for (int n = 0; n < 40; n++)
		{
			const uint8_t c = out->ddram[row * 40 + n];
			lines[row][n] = c >= 0x20 && c < 0x7f ? (char)c : '?';
		}
		lines[row][40] = '\0';
	}
}

bool lcd_shows(const scemu_lcd_t *out, const char *text)
{
	char line1[41], line2[41];
	lcd_text(out, line1, line2);
	return strstr(line1, text) || strstr(line2, text);
}
