#include <type_traits>
#include <cstring>
#include "periph/t6963c.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<T6963c> && std::is_trivially_copyable_v<T6963c>, "the chip is plain data");
using namespace scemu::core;


enum { AUTO_NONE, AUTO_WRITE, AUTO_READ };

constexpr int MODE_EXTERNAL_CG = 0x08;
constexpr int DISPLAY_TEXT = 0x04;
constexpr int DISPLAY_GRAPHIC = 0x08;

constexpr int STATUS_READY = 0x03;
constexpr int STATUS_AUTO_READ = 0x04;
constexpr int STATUS_AUTO_WRITE = 0x08;
constexpr int STATUS_CONTROLLER = 0x20;
constexpr int STATUS_ERROR = 0x40;
constexpr int STATUS_DISPLAY = 0x80;

static uint8_t ram_read(const T6963c *c, unsigned address)
{
	return c->memory[address & c->ram_mask];
}

static void ram_write(T6963c *c, unsigned address, uint8_t value)
{
	c->memory[address & c->ram_mask] = value;
	c->generation++;
}

static unsigned width_mask(const T6963c *c)
{
	return (1u << c->font_width) - 1;
}

static bool attribute_active(const T6963c *c)
{
	return (c->mode & 7) == 4 && (c->display & (DISPLAY_TEXT | DISPLAY_GRAPHIC)) == (DISPLAY_TEXT | DISPLAY_GRAPHIC);
}

static unsigned glyph_row(const T6963c *c, uint8_t code, unsigned row)
{
	if (!(c->mode & MODE_EXTERNAL_CG) && code < 0x80)
		return c->cg_rom ? c->cg_rom[(unsigned)code * 8 + row] : 0;
	return ram_read(c, ((unsigned)c->offset << 11) + (unsigned)code * 8 + row);
}

static unsigned text_cell(const T6963c *c, unsigned col, unsigned line)
{
	const unsigned row = line / 8;
	const unsigned address = c->text_home + row * c->text_area + col;
	unsigned bits = glyph_row(c, ram_read(c, address), line % 8) & width_mask(c);
	if (attribute_active(c))
	{
		switch (ram_read(c, c->graphic_home + row * c->text_area + col) & 7)
		{
		case 5: bits ^= width_mask(c); break;
		case 3: bits = 0; break;
		}
	}
	return bits;
}

static unsigned composed_cell(const T6963c *c, unsigned col, unsigned line)
{
	const bool text = (c->display & DISPLAY_TEXT) && col < c->text_area;
	const bool graphic = (c->display & DISPLAY_GRAPHIC) && !attribute_active(c) && col < c->graphic_area;
	const unsigned t = text ? text_cell(c, col, line) : 0;
	const unsigned g = graphic ? ram_read(c, c->graphic_home + line * c->graphic_area + col) & width_mask(c) : 0;
	if (!text || !graphic)
		return t | g;
	switch (c->mode & 7)
	{
	case 1: return t ^ g;
	case 3: return t & g;
	default: return t | g;
	}
}

static bool in_graphic_area(const T6963c *c, unsigned *line, unsigned *col)
{
	if (c->columns != c->graphic_area || !c->graphic_area || c->ap < c->graphic_home)
		return false;
	const unsigned offset = c->ap - c->graphic_home;
	if (offset >= (unsigned)c->graphic_area * c->rows * 8)
		return false;
	*line = offset / c->graphic_area;
	*col = offset % c->graphic_area;
	return true;
}

static void screen_peek(T6963c *c)
{
	unsigned line, col;
	c->error = !in_graphic_area(c, &line, &col);
	if (c->error)
		return;
	c->data[1] = composed_cell(c, col, line);
}

static void screen_copy(T6963c *c)
{
	unsigned line, col;
	c->error = !in_graphic_area(c, &line, &col) || attribute_active(c) || col != 0;
	if (c->error)
		return;
	uint8_t copy[256];
	for (unsigned i = 0; i < c->columns; i++)
		copy[i] = composed_cell(c, i, line);
	for (unsigned i = 0; i < c->columns; i++)
		ram_write(c, c->ap + i, copy[i]);
}

static void data_command(T6963c *c, uint8_t cmd)
{
	const unsigned kind = cmd & 7;
	if (kind > 5)
		return;
	if (kind & 1)
		c->data[1] = ram_read(c, c->ap);
	else if (kind == 0 || kind == 2 || kind == 4)
		ram_write(c, c->ap, c->data[1]);
	if (kind < 2)
		c->ap++;
	else if (kind < 4)
		c->ap--;
}

void T6963c::set_cg_rom(const uint8_t *rom)
{
	cg_rom = rom;
	generation++;
}

void T6963c::reset()
{
	data[0] = data[1] = 0;
	auto_mode = AUTO_NONE;
	error = false;
	ap = 0;
	text_home = graphic_home = 0;
	text_area = graphic_area = 0;
	offset = 0;
	cursor_x = cursor_y = 0;
	cursor_lines = 1;
	mode = 0;
	display = 0;
	generation++;
}

void T6963c::init(unsigned ram_size, unsigned dot_width, unsigned text_columns, unsigned text_rows)
{
	*this = T6963c{};
	if (ram_size > T6963C_MEMORY_SIZE)
		ram_size = T6963C_MEMORY_SIZE;
	ram_mask = ram_size - 1;
	font_width = dot_width == 8 ? 8 : 6;
	columns = text_columns;
	rows = text_rows;
	reset();
}

void T6963c::data_write(uint8_t value)
{
	if (auto_mode == AUTO_WRITE)
	{
		ram_write(this, ap++, value);
		return;
	}
	data[0] = data[1];
	data[1] = value;
}

uint8_t T6963c::data_read()
{
	if (auto_mode == AUTO_READ)
		return ram_read(this, ap++);
	return data[1];
}

uint8_t T6963c::status() const
{
	uint8_t status = STATUS_READY | STATUS_CONTROLLER;
	if (auto_mode == AUTO_READ)
		status |= STATUS_AUTO_READ;
	if (auto_mode == AUTO_WRITE)
		status |= STATUS_AUTO_WRITE;
	if (error)
		status |= STATUS_ERROR;
	if (display & 0x0f)
		status |= STATUS_DISPLAY;
	return status;
}

void T6963c::command(uint8_t cmd)
{
	if (auto_mode != AUTO_NONE)
	{
		if (cmd == 0xb2)
			auto_mode = AUTO_NONE;
		return;
	}

	const uint8_t d1 = data[0], d2 = data[1];
	generation++;

	switch (cmd)
	{
	case 0x21: cursor_x = d1 & 0x7f; cursor_y = d2 & 0x1f; return;
	case 0x22: offset = d1 & 0x1f; return;
	case 0x24: ap = d1 | (d2 << 8); return;
	case 0x40: text_home = d1 | (d2 << 8); return;
	case 0x41: text_area = d1; return;
	case 0x42: graphic_home = d1 | (d2 << 8); return;
	case 0x43: graphic_area = d1; return;
	case 0xb0: auto_mode = AUTO_WRITE; return;
	case 0xb1: auto_mode = AUTO_READ; return;
	case 0xb2: return;
	case 0xe0: screen_peek(this); return;
	case 0xe8: screen_copy(this); return;
	}

	switch (cmd >> 3)
	{
	case 0x10:
	case 0x11:
		switch (cmd & 7)
		{
		case 0: case 1: case 3: case 4: mode = cmd & 0x0f; break;
		}
		break;
	case 0x12:
	case 0x13:
		display = cmd & 0x0f;
		break;
	case 0x14:
		cursor_lines = (cmd & 7) + 1;
		break;
	case 0x18:
		data_command(this, cmd);
		break;
	case 0x1e:
	case 0x1f:
	{
		const uint8_t bit = 1u << (cmd & 7);
		const uint8_t value = ram_read(this, ap);
		ram_write(this, ap, (cmd & 8) ? (value | bit) : (value & (uint8_t)~bit));
		break;
	}
	}
}

void T6963c::render(uint8_t *dots, unsigned width, unsigned height) const
{
	memset(dots, 0, (size_t)width * height);
	if (!(display & (DISPLAY_TEXT | DISPLAY_GRAPHIC)))
		return;
	const unsigned cols = width / font_width;
	for (unsigned y = 0; y < height; y++)
	{
		uint8_t *out = dots + (size_t)y * width;
		for (unsigned col = 0; col < cols; col++)
		{
			const unsigned bits = composed_cell(this, col, y);
			for (unsigned x = 0; x < font_width; x++)
				out[col * font_width + x] = (bits >> (font_width - 1 - x)) & 1 ? 255 : 0;
		}
	}
}

void T6963c::state(StateRegistry *reg)
{
	reg->array(1, memory);
	reg->array(2, data);
	reg->var(3, auto_mode);
	reg->flag(4, error);
	reg->var(5, ap);
	reg->var(6, text_home);
	reg->var(7, graphic_home);
	reg->var(8, text_area);
	reg->var(9, graphic_area);
	reg->var(10, offset);
	reg->var(11, cursor_x);
	reg->var(12, cursor_y);
	reg->var(13, cursor_lines);
	reg->var(14, mode);
	reg->var(15, display);
	reg->var(16, generation);
}
}
