#include <type_traits>
#include <cstring>
#include "periph/st7565.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<St7565> && std::is_trivially_copyable_v<St7565>, "the chip is plain data");
using namespace scemu::core;


enum
{
	CMD_VOLUME_MODE = 0x81,
	CMD_INDICATOR_ON = 0xad,
	CMD_INDICATOR_OFF = 0xac,
	CMD_RMW = 0xe0,
	CMD_END = 0xee,
	CMD_RESET = 0xe2,
	CMD_NOP = 0xe3
};

void St7565::init(unsigned across, unsigned down, int first, int step)
{
	*this = St7565{};
	width = across;
	height = down;
	first_segment = first;
	segment_step = step;
	reset();
}

static void soft_reset(St7565 *s)
{
	s->rmw = false;
	s->indicator = 0;
	s->start_line = 0;
	s->column = 0;
	s->page = 0;
	s->com_reverse = false;
	s->ratio = 0;
	s->volume = 0x20;
	s->pending = 0;
}

void St7565::reset()
{
	display_on = false;
	inverse = false;
	adc_reverse = false;
	power = 0;
	bias = false;
	all_on = false;
	rmw_column = 0;
	holder = 0;
	soft_reset(this);
	generation++;
}

static void set_flag(St7565 *s, bool *flag, bool value)
{
	if (*flag != value)
	{
		*flag = value;
		s->generation++;
	}
}

void St7565::command(uint8_t data)
{
	if (pending == CMD_VOLUME_MODE)
	{
		volume = data & 0x3f;
		pending = 0;
		return;
	}
	if (pending == CMD_INDICATOR_ON)
	{
		indicator = data & 0x03;
		pending = 0;
		return;
	}

	switch (data & 0xf0)
	{
	case 0x00:
		if (!rmw)
			column = (column & 0xf0) | (data & 0x0f);
		return;
	case 0x10:
		if (!rmw)
			column = (column & 0x0f) | ((data & 0x0f) << 4);
		return;
	case 0x20:
		if (data & 0x08)
			power = data & 0x07;
		else
			ratio = data & 0x07;
		return;
	case 0x40:
	case 0x50:
	case 0x60:
	case 0x70:
		if (start_line != (data & 0x3f))
		{
			start_line = data & 0x3f;
			generation++;
		}
		return;
	case 0xb0:
		page = data & 0x0f;
		return;
	case 0xc0:
		set_flag(this, &com_reverse, (data & 0x08) != 0);
		return;
	case 0xf0:
		return;
	default:
		break;
	}

	switch (data)
	{
	case 0xa0: case 0xa1: set_flag(this, &adc_reverse, data & 1); break;
	case 0xa2: case 0xa3: bias = data & 1; break;
	case 0xa4: case 0xa5: set_flag(this, &all_on, data & 1); break;
	case 0xa6: case 0xa7: set_flag(this, &inverse, data & 1); break;
	case 0xae: case 0xaf: set_flag(this, &display_on, data & 1); break;
	case CMD_VOLUME_MODE: pending = CMD_VOLUME_MODE; break;
	case CMD_INDICATOR_ON: pending = CMD_INDICATOR_ON; break;
	case CMD_INDICATOR_OFF: indicator = 0; break;
	case CMD_RMW:
		if (!rmw)
		{
			rmw = true;
			rmw_column = column;
		}
		break;
	case CMD_END:
		if (rmw)
		{
			rmw = false;
			column = rmw_column;
		}
		break;
	case CMD_RESET:
	{
		const uint8_t line = start_line;
		const bool reverse = com_reverse;
		soft_reset(this);
		if (line || reverse)
			generation++;
		break;
	}
	default:
		break;
	}
}

static uint8_t *cell(St7565 *s)
{
	return s->page < ST7565_PAGES && s->column < ST7565_COLUMNS ? &s->ram[s->page * ST7565_COLUMNS + s->column] : nullptr;
}

void St7565::data_write(uint8_t data)
{
	uint8_t *c = cell(this);
	holder = data;
	if (c && *c != data)
	{
		*c = data;
		generation++;
	}
	if (column < ST7565_LAST_COLUMN)
		column++;
}

uint8_t St7565::data_read()
{
	const uint8_t data = holder;
	const uint8_t *c = cell(this);
	holder = c ? *c : 0;
	if (!rmw && column < ST7565_LAST_COLUMN)
		column++;
	return data;
}

uint8_t St7565::status() const
{
	return (adc_reverse ? 0 : 0x40) | (display_on ? 0 : 0x20);
}

void St7565::write(unsigned a0, uint8_t data)
{
	if (a0 & 1)
		data_write(data);
	else
		command(data);
}

uint8_t St7565::read(unsigned a0)
{
	return (a0 & 1) ? data_read() : status();
}

bool St7565::dot(unsigned x, unsigned y) const
{
	if (!display_on || x >= width || y >= height)
		return false;
	if (all_on)
		return true;
	unsigned line;
	if (y < 64)
		line = ((com_reverse ? 63 - y : y) + start_line) & 63;
	else
		line = 64;
	const int segment = first_segment + (int)x * segment_step;
	const int at = adc_reverse ? (int)ST7565_COLUMNS - 1 - segment : segment;
	bool on = false;
	if (at >= 0 && at < (int)ST7565_COLUMNS)
		on = (ram[(line >> 3) * ST7565_COLUMNS + (unsigned)at] >> (line & 7)) & 1;
	return on != inverse;
}

void St7565::render(uint8_t *dots, size_t stride) const
{
	for (unsigned y = 0; y < height; y++)
	{
		uint8_t *row = dots + (size_t)y * stride;
		for (unsigned x = 0; x < width; x++)
			row[x] = dot(x, y) ? 255 : 0;
	}
}

void St7565::state(StateRegistry *reg)
{
	reg->array(1, ram);
	reg->var(2, page);
	reg->var(3, column);
	reg->var(4, rmw_column);
	reg->var(5, start_line);
	reg->var(6, volume);
	reg->var(7, ratio);
	reg->var(8, power);
	reg->var(9, indicator);
	reg->var(10, holder);
	reg->var(11, pending);
	reg->flag(12, display_on);
	reg->flag(13, adc_reverse);
	reg->flag(14, com_reverse);
	reg->flag(15, inverse);
	reg->flag(16, all_on);
	reg->flag(17, bias);
	reg->flag(18, rmw);
	reg->var(19, generation);
}
}
