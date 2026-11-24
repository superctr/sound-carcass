#include <string.h>
#include "periph/st7565.h"
#include "core/state.h"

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

void st7565_init(st7565_t *s, unsigned width, unsigned height, int first_segment, int segment_step)
{
	memset(s, 0, sizeof(*s));
	s->width = (uint16_t)width;
	s->height = (uint16_t)height;
	s->first_segment = (int16_t)first_segment;
	s->segment_step = (int16_t)segment_step;
	st7565_reset(s);
}

static void soft_reset(st7565_t *s)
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

void st7565_reset(st7565_t *s)
{
	s->display_on = false;
	s->inverse = false;
	s->adc_reverse = false;
	s->power = 0;
	s->bias = false;
	s->all_on = false;
	s->rmw_column = 0;
	s->holder = 0;
	soft_reset(s);
	s->generation++;
}

static void set_flag(st7565_t *s, bool *flag, bool value)
{
	if (*flag != value)
	{
		*flag = value;
		s->generation++;
	}
}

void st7565_command(st7565_t *s, uint8_t data)
{
	if (s->pending == CMD_VOLUME_MODE)
	{
		s->volume = data & 0x3f;
		s->pending = 0;
		return;
	}
	if (s->pending == CMD_INDICATOR_ON)
	{
		s->indicator = data & 0x03;
		s->pending = 0;
		return;
	}

	switch (data & 0xf0)
	{
	case 0x00:
		if (!s->rmw)
			s->column = (uint8_t)((s->column & 0xf0) | (data & 0x0f));
		return;
	case 0x10:
		if (!s->rmw)
			s->column = (uint8_t)((s->column & 0x0f) | ((data & 0x0f) << 4));
		return;
	case 0x20:
		if (data & 0x08)
			s->power = data & 0x07;
		else
			s->ratio = data & 0x07;
		return;
	case 0x40:
	case 0x50:
	case 0x60:
	case 0x70:
		if (s->start_line != (data & 0x3f))
		{
			s->start_line = data & 0x3f;
			s->generation++;
		}
		return;
	case 0xb0:
		s->page = data & 0x0f;
		return;
	case 0xc0:
		set_flag(s, &s->com_reverse, (data & 0x08) != 0);
		return;
	case 0xf0:
		return;
	default:
		break;
	}

	switch (data)
	{
	case 0xa0: case 0xa1: set_flag(s, &s->adc_reverse, data & 1); break;
	case 0xa2: case 0xa3: s->bias = data & 1; break;
	case 0xa4: case 0xa5: set_flag(s, &s->all_on, data & 1); break;
	case 0xa6: case 0xa7: set_flag(s, &s->inverse, data & 1); break;
	case 0xae: case 0xaf: set_flag(s, &s->display_on, data & 1); break;
	case CMD_VOLUME_MODE: s->pending = CMD_VOLUME_MODE; break;
	case CMD_INDICATOR_ON: s->pending = CMD_INDICATOR_ON; break;
	case CMD_INDICATOR_OFF: s->indicator = 0; break;
	case CMD_RMW:
		if (!s->rmw)
		{
			s->rmw = true;
			s->rmw_column = s->column;
		}
		break;
	case CMD_END:
		if (s->rmw)
		{
			s->rmw = false;
			s->column = s->rmw_column;
		}
		break;
	case CMD_RESET:
	{
		const uint8_t line = s->start_line;
		const bool reverse = s->com_reverse;
		soft_reset(s);
		if (line || reverse)
			s->generation++;
		break;
	}
	default:
		break;
	}
}

static uint8_t *cell(st7565_t *s)
{
	return s->page < ST7565_PAGES && s->column < ST7565_COLUMNS ? &s->ram[s->page * ST7565_COLUMNS + s->column] : NULL;
}

void st7565_data_write(st7565_t *s, uint8_t data)
{
	uint8_t *c = cell(s);
	s->holder = data;
	if (c && *c != data)
	{
		*c = data;
		s->generation++;
	}
	if (s->column < ST7565_LAST_COLUMN)
		s->column++;
}

uint8_t st7565_data_read(st7565_t *s)
{
	const uint8_t data = s->holder;
	const uint8_t *c = cell(s);
	s->holder = c ? *c : 0;
	if (!s->rmw && s->column < ST7565_LAST_COLUMN)
		s->column++;
	return data;
}

uint8_t st7565_status(const st7565_t *s)
{
	return (uint8_t)((s->adc_reverse ? 0 : 0x40) | (s->display_on ? 0 : 0x20));
}

void st7565_write(st7565_t *s, unsigned a0, uint8_t data)
{
	if (a0 & 1)
		st7565_data_write(s, data);
	else
		st7565_command(s, data);
}

uint8_t st7565_read(st7565_t *s, unsigned a0)
{
	return (a0 & 1) ? st7565_data_read(s) : st7565_status(s);
}

bool st7565_dot(const st7565_t *s, unsigned x, unsigned y)
{
	if (!s->display_on || x >= s->width || y >= s->height)
		return false;
	if (s->all_on)
		return true;
	unsigned line;
	if (y < 64)
		line = ((s->com_reverse ? 63 - y : y) + s->start_line) & 63;
	else
		line = 64;
	const int segment = s->first_segment + (int)x * s->segment_step;
	const int column = s->adc_reverse ? (int)ST7565_COLUMNS - 1 - segment : segment;
	bool on = false;
	if (column >= 0 && column < (int)ST7565_COLUMNS)
		on = (s->ram[(line >> 3) * ST7565_COLUMNS + (unsigned)column] >> (line & 7)) & 1;
	return on != s->inverse;
}

void st7565_render(const st7565_t *s, uint8_t *dots, size_t stride)
{
	for (unsigned y = 0; y < s->height; y++)
	{
		uint8_t *row = dots + (size_t)y * stride;
		for (unsigned x = 0; x < s->width; x++)
			row[x] = st7565_dot(s, x, y) ? 255 : 0;
	}
}

void st7565_state(st7565_t *s, state_registry_t *reg)
{
	state_array(reg, 1, s->ram);
	state_var(reg, 2, s->page);
	state_var(reg, 3, s->column);
	state_var(reg, 4, s->rmw_column);
	state_var(reg, 5, s->start_line);
	state_var(reg, 6, s->volume);
	state_var(reg, 7, s->ratio);
	state_var(reg, 8, s->power);
	state_var(reg, 9, s->indicator);
	state_var(reg, 10, s->holder);
	state_var(reg, 11, s->pending);
	state_bool(reg, 12, s->display_on);
	state_bool(reg, 13, s->adc_reverse);
	state_bool(reg, 14, s->com_reverse);
	state_bool(reg, 15, s->inverse);
	state_bool(reg, 16, s->all_on);
	state_bool(reg, 17, s->bias);
	state_bool(reg, 18, s->rmw);
	state_var(reg, 19, s->generation);
}
