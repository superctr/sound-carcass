#include <type_traits>
#include <cstring>
#include "periph/lcd.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Lcd> && std::is_trivially_copyable_v<Lcd>, "the chip is plain data");
using namespace scemu::core;


static int view_index(const Lcd *lcd, unsigned address)
{
	if (lcd->two_line)
	{
		if (address <= 0x27)
			return address;
		if (address >= 0x40 && address <= 0x67)
			return address - 0x40 + 40;
		return -1;
	}
	return address <= 0x4f ? (int)address : -1;
}

static int cell_address(const Lcd *lcd, int index)
{
	if (lcd->two_line)
		return index < 40 ? index : index - 40 + 0x40;
	return index;
}

static void refresh_cursor(Lcd *lcd)
{
	lcd->out.cursor = lcd->cgram_mode ? 0xff : (uint8_t)view_index(lcd, lcd->address);
	lcd->out.display_shift = lcd->display_shift % (lcd->two_line ? 40 : 80);
	lcd->out.two_line = lcd->two_line;
}

static void refresh_view(Lcd *lcd)
{
	for (int n = 0; n < 80; n++)
		lcd->out.ddram[n] = lcd->ddram[cell_address(lcd, n)];
	refresh_cursor(lcd);
}

void Lcd::init()
{
	*this = Lcd{};
}

void Lcd::reset()
{
	memset(&out, 0, sizeof(out));
	memset(ddram.data(), ' ', sizeof(ddram));
	address = 0;
	cgram_mode = false;
	increment = true;
	entry_shift = false;
	two_line = false;
	display_shift = 0;
	busy_ns = LCD_BUSY_LONG_CYCLES * LCD_CYCLE_NS;
	refresh_view(this);
	out.changed = true;
}

static void busy(Lcd *lcd, unsigned cycles)
{
	lcd->busy_ns = cycles * LCD_CYCLE_NS;
}

static void step(Lcd *lcd, int direction)
{
	if (lcd->cgram_mode)
		lcd->address = (lcd->address + direction) & 0x3f;
	else if (!lcd->two_line && lcd->address == 0x4f && direction > 0)
		lcd->address = 0;
	else if (!lcd->two_line && lcd->address == 0 && direction < 0)
		lcd->address = 0x4f;
	else if (lcd->two_line && lcd->address == 0x27 && direction > 0)
		lcd->address = 0x40;
	else if (lcd->two_line && lcd->address == 0x67 && direction > 0)
		lcd->address = 0;
	else if (lcd->two_line && lcd->address == 0x40 && direction < 0)
		lcd->address = 0x27;
	else if (lcd->two_line && lcd->address == 0 && direction < 0)
		lcd->address = 0x67;
	else
		lcd->address = (lcd->address + direction) & 0x7f;
}

static void shift_display(Lcd *lcd, int direction)
{
	lcd->display_shift = (lcd->display_shift + direction + 80) % 80;
}

void Lcd::command(uint8_t data)
{
	bool visible = false;
	unsigned cycles = LCD_BUSY_SHORT_CYCLES;
	if (data & 0x80)
	{
		cgram_mode = false;
		address = data & 0x7f;
		visible = out.cursor_on || out.blink_on;
	}
	else if (data & 0x40)
	{
		cgram_mode = true;
		address = data & 0x3f;
		visible = out.cursor_on || out.blink_on;
	}
	else if (data & 0x20)
	{
		const bool lines_two = (data & 0x08) != 0;
		const bool font10 = !lines_two && (data & 0x04) != 0;
		visible = lines_two != two_line || font10 != out.font10;
		two_line = lines_two;
		out.font10 = font10;
	}
	else if (data & 0x10)
	{
		const int direction = (data & 0x04) ? 1 : -1;
		if (data & 0x08)
			shift_display(this, -direction);
		else
			step(this, direction);
		visible = true;
	}
	else if (data & 0x08)
	{
		out.display_on = (data & 0x04) != 0;
		out.cursor_on = (data & 0x02) != 0;
		out.blink_on = (data & 0x01) != 0;
		visible = true;
	}
	else if (data & 0x04)
	{
		increment = (data & 0x02) != 0;
		entry_shift = (data & 0x01) != 0;
	}
	else if (data & 0x02)
	{
		address = 0;
		cgram_mode = false;
		display_shift = 0;
		cycles = LCD_BUSY_LONG_CYCLES;
		visible = true;
	}
	else if (data & 0x01)
	{
		memset(ddram.data(), ' ', sizeof(ddram));
		address = 0;
		cgram_mode = false;
		increment = true;
		display_shift = 0;
		cycles = LCD_BUSY_LONG_CYCLES;
		visible = true;
	}
	else
		return;
	busy(this, cycles);
	refresh_view(this);
	if (visible)
		out.changed = true;
}

void Lcd::data(uint8_t data)
{
	const int direction = increment ? 1 : -1;
	if (cgram_mode)
		out.cgram[address & 0x3f] = data;
	else
	{
		const int index = view_index(this, address);
		if (index >= 0)
		{
			ddram[address] = data;
			out.ddram[index] = data;
		}
	}
	step(this, direction);
	if (entry_shift && !cgram_mode)
		shift_display(this, direction);
	busy(this, LCD_BUSY_SHORT_CYCLES);
	refresh_cursor(this);
	out.changed = true;
}

uint8_t Lcd::read_status() const
{
	return (busy_ns ? 0x80 : 0) | (cgram_mode ? address & 0x3f : address);
}

uint8_t Lcd::read_data()
{
	uint8_t data = 0;
	if (cgram_mode)
		data = out.cgram[address & 0x3f];
	else if (view_index(this, address) >= 0)
		data = ddram[address];
	step(this, increment ? 1 : -1);
	busy(this, LCD_BUSY_SHORT_CYCLES);
	refresh_cursor(this);
	if (out.cursor_on || out.blink_on)
		out.changed = true;
	return data;
}

void Lcd::advance(uint32_t ns)
{
	busy_ns = ns >= busy_ns ? 0 : busy_ns - ns;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Lcd *lcd = static_cast<Lcd *>(user);
	refresh_view(lcd);
	lcd->out.changed = true;
	return true;
}

void Lcd::state(StateRegistry *reg)
{
	reg->array(1, ddram);
	reg->array(2, out.cgram);
	reg->flag(3, out.display_on);
	reg->flag(4, out.cursor_on);
	reg->flag(5, out.blink_on);
	reg->var(6, address);
	reg->flag(7, cgram_mode);
	reg->flag(8, increment);
	reg->flag(9, entry_shift);
	reg->flag(10, two_line);
	reg->flag(11, out.font10);
	reg->var(12, display_shift);
	reg->var(13, busy_ns);
	reg->after_load(state_restored, this);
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
}
