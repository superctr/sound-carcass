#include <string.h>
#include "periph/t6963c.h"
#include "core/state.h"

enum { AUTO_NONE, AUTO_WRITE, AUTO_READ };

#define MODE_EXTERNAL_CG 0x08
#define DISPLAY_TEXT 0x04
#define DISPLAY_GRAPHIC 0x08

#define STATUS_READY 0x03
#define STATUS_AUTO_READ 0x04
#define STATUS_AUTO_WRITE 0x08
#define STATUS_CONTROLLER 0x20
#define STATUS_ERROR 0x40
#define STATUS_DISPLAY 0x80

static uint8_t ram_read(const t6963c_t *c, unsigned address)
{
	return c->memory[address & c->ram_mask];
}

static void ram_write(t6963c_t *c, unsigned address, uint8_t value)
{
	c->memory[address & c->ram_mask] = value;
	c->generation++;
}

static unsigned width_mask(const t6963c_t *c)
{
	return (1u << c->font_width) - 1;
}

static bool attribute_active(const t6963c_t *c)
{
	return (c->mode & 7) == 4 && (c->display & (DISPLAY_TEXT | DISPLAY_GRAPHIC)) == (DISPLAY_TEXT | DISPLAY_GRAPHIC);
}

static unsigned glyph_row(const t6963c_t *c, uint8_t code, unsigned row)
{
	if (!(c->mode & MODE_EXTERNAL_CG) && code < 0x80)
		return c->cg_rom ? c->cg_rom[(unsigned)code * 8 + row] : 0;
	return ram_read(c, ((unsigned)c->offset << 11) + (unsigned)code * 8 + row);
}

static unsigned text_cell(const t6963c_t *c, unsigned col, unsigned line)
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

static unsigned composed_cell(const t6963c_t *c, unsigned col, unsigned line)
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

static bool in_graphic_area(const t6963c_t *c, unsigned *line, unsigned *col)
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

static void screen_peek(t6963c_t *c)
{
	unsigned line, col;
	c->error = !in_graphic_area(c, &line, &col);
	if (c->error)
		return;
	c->data[1] = (uint8_t)composed_cell(c, col, line);
}

static void screen_copy(t6963c_t *c)
{
	unsigned line, col;
	c->error = !in_graphic_area(c, &line, &col) || attribute_active(c) || col != 0;
	if (c->error)
		return;
	uint8_t copy[256];
	for (unsigned i = 0; i < c->columns; i++)
		copy[i] = (uint8_t)composed_cell(c, i, line);
	for (unsigned i = 0; i < c->columns; i++)
		ram_write(c, c->ap + i, copy[i]);
}

static void data_command(t6963c_t *c, uint8_t cmd)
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

void t6963c_set_cg_rom(t6963c_t *c, const uint8_t *rom)
{
	c->cg_rom = rom;
	c->generation++;
}

void t6963c_reset(t6963c_t *c)
{
	c->data[0] = c->data[1] = 0;
	c->auto_mode = AUTO_NONE;
	c->error = false;
	c->ap = 0;
	c->text_home = c->graphic_home = 0;
	c->text_area = c->graphic_area = 0;
	c->offset = 0;
	c->cursor_x = c->cursor_y = 0;
	c->cursor_lines = 1;
	c->mode = 0;
	c->display = 0;
	c->generation++;
}

void t6963c_init(t6963c_t *c, unsigned ram_size, unsigned font_width, unsigned columns, unsigned rows)
{
	memset(c, 0, sizeof(*c));
	if (ram_size > T6963C_MEMORY_SIZE)
		ram_size = T6963C_MEMORY_SIZE;
	c->ram_mask = (uint16_t)(ram_size - 1);
	c->font_width = font_width == 8 ? 8 : 6;
	c->columns = (uint8_t)columns;
	c->rows = (uint8_t)rows;
	t6963c_reset(c);
}

void t6963c_data_write(t6963c_t *c, uint8_t data)
{
	if (c->auto_mode == AUTO_WRITE)
	{
		ram_write(c, c->ap++, data);
		return;
	}
	c->data[0] = c->data[1];
	c->data[1] = data;
}

uint8_t t6963c_data_read(t6963c_t *c)
{
	if (c->auto_mode == AUTO_READ)
		return ram_read(c, c->ap++);
	return c->data[1];
}

uint8_t t6963c_status(const t6963c_t *c)
{
	uint8_t status = STATUS_READY | STATUS_CONTROLLER;
	if (c->auto_mode == AUTO_READ)
		status |= STATUS_AUTO_READ;
	if (c->auto_mode == AUTO_WRITE)
		status |= STATUS_AUTO_WRITE;
	if (c->error)
		status |= STATUS_ERROR;
	if (c->display & 0x0f)
		status |= STATUS_DISPLAY;
	return status;
}

void t6963c_command(t6963c_t *c, uint8_t cmd)
{
	if (c->auto_mode != AUTO_NONE)
	{
		if (cmd == 0xb2)
			c->auto_mode = AUTO_NONE;
		return;
	}

	const uint8_t d1 = c->data[0], d2 = c->data[1];
	c->generation++;

	switch (cmd)
	{
	case 0x21: c->cursor_x = d1 & 0x7f; c->cursor_y = d2 & 0x1f; return;
	case 0x22: c->offset = d1 & 0x1f; return;
	case 0x24: c->ap = (uint16_t)(d1 | (d2 << 8)); return;
	case 0x40: c->text_home = (uint16_t)(d1 | (d2 << 8)); return;
	case 0x41: c->text_area = d1; return;
	case 0x42: c->graphic_home = (uint16_t)(d1 | (d2 << 8)); return;
	case 0x43: c->graphic_area = d1; return;
	case 0xb0: c->auto_mode = AUTO_WRITE; return;
	case 0xb1: c->auto_mode = AUTO_READ; return;
	case 0xb2: return;
	case 0xe0: screen_peek(c); return;
	case 0xe8: screen_copy(c); return;
	}

	switch (cmd >> 3)
	{
	case 0x10:
	case 0x11:
		switch (cmd & 7)
		{
		case 0: case 1: case 3: case 4: c->mode = cmd & 0x0f; break;
		}
		break;
	case 0x12:
	case 0x13:
		c->display = cmd & 0x0f;
		break;
	case 0x14:
		c->cursor_lines = (cmd & 7) + 1;
		break;
	case 0x18:
		data_command(c, cmd);
		break;
	case 0x1e:
	case 0x1f:
	{
		const uint8_t bit = (uint8_t)(1u << (cmd & 7));
		const uint8_t value = ram_read(c, c->ap);
		ram_write(c, c->ap, (cmd & 8) ? (value | bit) : (value & (uint8_t)~bit));
		break;
	}
	}
}

void t6963c_render(const t6963c_t *c, uint8_t *dots, unsigned width, unsigned height)
{
	memset(dots, 0, (size_t)width * height);
	if (!(c->display & (DISPLAY_TEXT | DISPLAY_GRAPHIC)))
		return;
	const unsigned cols = width / c->font_width;
	for (unsigned y = 0; y < height; y++)
	{
		uint8_t *out = dots + (size_t)y * width;
		for (unsigned col = 0; col < cols; col++)
		{
			const unsigned bits = composed_cell(c, col, y);
			for (unsigned x = 0; x < c->font_width; x++)
				out[col * c->font_width + x] = (bits >> (c->font_width - 1 - x)) & 1 ? 255 : 0;
		}
	}
}

void t6963c_state(t6963c_t *c, state_registry_t *reg)
{
	state_array(reg, 1, c->memory);
	state_array(reg, 2, c->data);
	state_var(reg, 3, c->auto_mode);
	state_bool(reg, 4, c->error);
	state_var(reg, 5, c->ap);
	state_var(reg, 6, c->text_home);
	state_var(reg, 7, c->graphic_home);
	state_var(reg, 8, c->text_area);
	state_var(reg, 9, c->graphic_area);
	state_var(reg, 10, c->offset);
	state_var(reg, 11, c->cursor_x);
	state_var(reg, 12, c->cursor_y);
	state_var(reg, 13, c->cursor_lines);
	state_var(reg, 14, c->mode);
	state_var(reg, 15, c->display);
	state_var(reg, 16, c->generation);
}
