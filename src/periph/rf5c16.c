#include <string.h>
#include "periph/rf5c16.h"
#include "core/state.h"

enum
{
	REG_TR_LOW = 0,
	REG_TR_HIGH = 1,
	REG_ADDR_LOW = 2,
	REG_ADDR_HIGH = 3,
	REG_MODE = 4,
	REG_DISPLAY = 5,
	REG_CURSOR_X = 6,
	REG_CURSOR_Y = 7,
	REG_CG_BASE = 8,
	REG_FG_BASE = 9,
	REG_BG_BASE_LOW = 10,
	REG_BG_BASE_HIGH = 11,
	REG_FG_COLOURS = 12,
	REG_BG_COLOURS = 13,
	REG_BACKDROP = 14,
	REG_SCROLL = 15
};

enum
{
	MODE_WORD = 0x08,
	MODE_RMW = 0x04,
	MODE_READ = 0x02,
	MASK_BITS = 0xe0
};

enum
{
	FLAG_VBLANK = 0x08,
	FLAG_HBLANK = 0x04,
	FLAG_READY = 0x02,
	FLAG_BITS = 0x0e
};

static uint64_t blank_time(const rf5c16_t *v, uint64_t frame)
{
	const uint64_t dots = (frame + 1) * RF5C16_FRAME_LINES * RF5C16_LINE_DOTS;
	return (dots * v->clock + RF5C16_DOT_CLOCK - 1) / RF5C16_DOT_CLOCK;
}

static void catch_up(rf5c16_t *v, uint64_t now)
{
	if (now < v->blank_at)
		return;
	v->iflag |= FLAG_VBLANK;
	while (v->blank_at <= now)
		v->blank_at = blank_time(v, ++v->frame);
}

void rf5c16_init(rf5c16_t *v, uint32_t clock)
{
	memset(v, 0, sizeof(*v));
	v->clock = clock;
}

void rf5c16_reset(rf5c16_t *v, uint64_t now)
{
	v->imask = 0;
	v->iflag = FLAG_READY;
	if (v->regs[REG_DISPLAY])
		v->generation++;
	v->regs[REG_DISPLAY] = 0;
	v->frame = 0;
	v->blank_at = now + blank_time(v, 0);
}

static void fetch(rf5c16_t *v)
{
	v->tr = v->vram[v->addr];
}

static void store(rf5c16_t *v)
{
	if (v->vram[v->addr] != v->tr)
	{
		v->vram[v->addr] = v->tr;
		v->generation++;
	}
}

static void store_and_step(rf5c16_t *v)
{
	store(v);
	v->addr++;
	if (v->imask & MODE_RMW)
		fetch(v);
}

uint8_t rf5c16_read(rf5c16_t *v, unsigned offset, uint64_t now)
{
	switch (offset & 15)
	{
	case REG_TR_LOW:
	{
		const uint8_t data = (uint8_t)v->tr;
		if (v->imask & MODE_READ)
		{
			v->addr++;
			fetch(v);
		}
		return data;
	}
	case REG_TR_HIGH:
	{
		const uint8_t data = (uint8_t)(v->tr >> 8);
		if ((v->imask & (MODE_READ | MODE_WORD)) == MODE_READ)
		{
			v->addr++;
			fetch(v);
		}
		return data;
	}
	case REG_ADDR_LOW:
		return (uint8_t)v->addr;
	case REG_ADDR_HIGH:
		return (uint8_t)(v->addr >> 8);
	case REG_MODE:
	{
		catch_up(v, now);
		const uint8_t data = (uint8_t)((v->imask & MASK_BITS) | (v->iflag & FLAG_BITS));
		v->iflag &= (uint8_t)~(FLAG_VBLANK | FLAG_HBLANK);
		return data;
	}
	default:
		return 0;
	}
}

void rf5c16_write(rf5c16_t *v, unsigned offset, uint8_t data, uint64_t now)
{
	offset &= 15;
	switch (offset)
	{
	case REG_TR_LOW:
		v->tr = (uint16_t)((v->tr & 0xff00) | data);
		if (v->imask & MODE_READ)
			store(v);
		else
			store_and_step(v);
		break;
	case REG_TR_HIGH:
		v->tr = (uint16_t)((v->tr & 0x00ff) | (data << 8));
		if (!(v->imask & (MODE_READ | MODE_WORD)))
			store_and_step(v);
		break;
	case REG_ADDR_LOW:
		v->addr = (uint16_t)((v->addr & 0xff00) | data);
		if (v->imask & (MODE_READ | MODE_RMW))
			fetch(v);
		break;
	case REG_ADDR_HIGH:
		v->addr = (uint16_t)((v->addr & 0x00ff) | (data << 8));
		break;
	case REG_MODE:
		catch_up(v, now);
		v->imask = data;
		break;
	case REG_CURSOR_X:
	{
		const uint16_t x = (uint16_t)((v->regs[REG_CG_BASE] & 3) << 8 | data);
		v->generation += x != v->cursor_x;
		v->cursor_x = x;
		v->regs[offset] = data;
		break;
	}
	case REG_BG_BASE_LOW:
	{
		const uint16_t base = (uint16_t)(v->regs[REG_BG_BASE_HIGH] << 8 | data);
		v->generation += base != v->bbg;
		v->bbg = base;
		v->regs[offset] = data;
		break;
	}
	case REG_BG_BASE_HIGH:
		v->regs[offset] = data;
		break;
	default:
		v->generation += v->regs[offset] != data;
		v->regs[offset] = data;
		break;
	}
}

/* ---------------------------------------------------------------- the picture */

enum
{
	DISPLAY_TEXT80 = 0,
	DISPLAY_GRAPHIC640 = 1,
	DISPLAY_TEXT40 = 2,
	DISPLAY_GRAPHIC320 = 3,
	DISPLAY_FG_ON = 0x20,
	DISPLAY_BG_ON = 0x10,
	CELL_INVERT = 0x0100,
	CELL_BEHIND = 0x0200,
	CELL_MIRROR = 0x0400,
	CELL_FLIP = 0x0800,
	DOT_SET = 0x10,
	CURSOR_COLOUR = 15,
	CURSOR_ARM = 4
};

static const unsigned PITCH[4] = { 40, 64, 80, 128 };

static void cell_row(const rf5c16_t *v, uint16_t code, unsigned y, uint8_t colours, uint8_t out[8])
{
	if (code & CELL_FLIP)
		y = 7 - y;
	const uint16_t row = v->vram[(uint16_t)(((v->regs[REG_CG_BASE] >> 3) << 11) + ((code & 0xff) << 3) + y)];
	const uint8_t first = (uint8_t)(DOT_SET | code >> 12);
	const bool invert = code & CELL_INVERT;
	const uint8_t look[4] = { invert ? first : 0, invert ? 0 : first, (uint8_t)(DOT_SET | (colours & 15)),
	                          (uint8_t)(DOT_SET | colours >> 4) };
	const bool mirror = code & CELL_MIRROR;
	for (unsigned x = 0; x < 8; x++)
		out[mirror ? 7 - x : x] = look[((row >> (15 - x)) & 1) << 1 | ((row >> (7 - x)) & 1)];
}

static void graphic_row(const rf5c16_t *v, uint32_t word, uint8_t out[8])
{
	const uint16_t gr = v->vram[(uint16_t)word], lb = v->vram[(uint16_t)(word + 1)];
	for (unsigned x = 0; x < 8; x++)
	{
		const unsigned b = 7 - x;
		const unsigned c = ((gr >> b) & 1) | ((gr >> (b + 8)) & 1) << 1 | ((lb >> b) & 1) << 2
		                 | ((lb >> (b + 8)) & 1) << 3;
		out[x] = c ? (uint8_t)(DOT_SET | c) : 0;
	}
}

static void put_cursor(const rf5c16_t *v, uint8_t *codes, unsigned scale, int first, int last)
{
	const int cx = v->cursor_x * (int)scale, cy = v->regs[REG_CURSOR_Y];
	if (cy >= first && cy < last)
		for (int i = -CURSOR_ARM * (int)scale; i < (CURSOR_ARM + 1) * (int)scale; i++)
			if (cx + i >= 0 && cx + i < RF5C16_WIDTH)
				codes[(cy - first) * RF5C16_WIDTH + cx + i] = CURSOR_COLOUR;
	for (int i = -CURSOR_ARM; i <= CURSOR_ARM; i++)
		for (int j = 0; j < (int)scale; j++)
			if (cy + i >= first && cy + i < last && cx + j < RF5C16_WIDTH)
				codes[(cy + i - first) * RF5C16_WIDTH + cx + j] = CURSOR_COLOUR;
}

unsigned rf5c16_cursor_scale(const rf5c16_t *v)
{
	return (v->regs[REG_DISPLAY] >> 6) >= DISPLAY_TEXT40 ? 2 : 1;
}

void rf5c16_cursor(const rf5c16_t *v, int *x, int *y)
{
	*x = v->cursor_x * (int)rf5c16_cursor_scale(v);
	*y = v->regs[REG_CURSOR_Y];
}

void rf5c16_render(const rf5c16_t *v, uint8_t *codes)
{
	rf5c16_render_rows(v, codes, 0, RF5C16_HEIGHT);
}

void rf5c16_render_rows(const rf5c16_t *v, uint8_t *codes, unsigned first, unsigned last)
{
	const uint8_t display = v->regs[REG_DISPLAY];
	const unsigned mode = display >> 6, pitch = PITCH[display & 3];
	const bool narrow = mode >= DISPLAY_TEXT40, graphic = mode & 1;
	const bool fg_on = narrow && (display & DISPLAY_FG_ON), bg_on = display & DISPLAY_BG_ON;
	const unsigned sh = v->regs[REG_SCROLL] & 7, sv = (v->regs[REG_SCROLL] >> 4) & 7;
	const uint16_t fg_base = (uint16_t)((v->regs[REG_FG_BASE] >> 2) << 10);
	const uint8_t backdrop = v->regs[REG_BACKDROP] & 15;
	const unsigned dots = narrow ? RF5C16_WIDTH / 2 : RF5C16_WIDTH, bg_cells = dots / 8 + 1;
	uint8_t fg[RF5C16_WIDTH / 2], bg[RF5C16_WIDTH + 8];
	bool behind[RF5C16_WIDTH / 16];

	for (unsigned y = first; y < last; y++)
	{
		uint8_t *row = codes + (y - first) * RF5C16_WIDTH;
		const unsigned by = y + sv;
		if (fg_on)
			for (unsigned c = 0; c < RF5C16_WIDTH / 16; c++)
			{
				const uint16_t code = v->vram[(uint16_t)(fg_base + (y >> 3) * 40 + c)];
				cell_row(v, code, y & 7, v->regs[REG_FG_COLOURS], fg + 8 * c);
				behind[c] = code & CELL_BEHIND;
			}
		if (bg_on)
			for (unsigned c = 0; c < bg_cells; c++)
			{
				if (graphic)
					graphic_row(v, v->bbg + by * pitch * 2 + c * 2, bg + 8 * c);
				else
					cell_row(v, v->vram[(uint16_t)(v->bbg + (by >> 3) * pitch + c)], by & 7, v->regs[REG_BG_COLOURS],
					         bg + 8 * c);
			}
		for (unsigned dx = 0; dx < dots; dx++)
		{
			const uint8_t f = fg_on ? fg[dx] : 0;
			uint8_t col = f && !behind[dx >> 3] ? f : 0;
			if (!col && bg_on)
				col = bg[dx + sh];
			if (!col)
				col = f;
			const uint8_t code = col ? (uint8_t)(col & 15) : backdrop;
			if (narrow)
				row[2 * dx] = row[2 * dx + 1] = code;
			else
				row[dx] = code;
		}
	}
	put_cursor(v, codes, narrow ? 2 : 1, (int)first, (int)last);
}

void rf5c16_render_rgba(const rf5c16_t *v, uint8_t middle, uint8_t *rgba)
{
	const size_t count = (size_t)RF5C16_WIDTH * RF5C16_HEIGHT;
	const uint8_t *codes = rgba + 3 * count;
	rf5c16_render(v, rgba + 3 * count);
	uint8_t pens[16][4];
	for (unsigned c = 0; c < 16; c++)
	{
		const uint8_t on = c & 8 ? 0xff : middle;
		pens[c][0] = c & 1 ? on : 0;
		pens[c][1] = c & 2 ? on : 0;
		pens[c][2] = c & 4 ? on : 0;
		pens[c][3] = 0xff;
	}
	for (size_t n = 0; n < count; n++)
		memcpy(rgba + 4 * n, pens[codes[n]], 4);
}

static bool state_loaded(void *user)
{
	((rf5c16_t *)user)->generation++;
	return true;
}

void rf5c16_state(rf5c16_t *v, state_registry_t *reg)
{
	state_array(reg, 1, v->vram);
	state_var(reg, 2, v->tr);
	state_var(reg, 3, v->addr);
	state_var(reg, 4, v->imask);
	state_var(reg, 5, v->iflag);
	state_array(reg, 6, v->regs);
	state_var(reg, 7, v->frame);
	state_var(reg, 8, v->blank_at);
	state_var(reg, 9, v->cursor_x);
	state_var(reg, 10, v->bbg);
	state_after_load(reg, state_loaded, v);
}
