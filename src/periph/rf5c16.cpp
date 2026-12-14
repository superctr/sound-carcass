#include <type_traits>
#include <cstring>
#include "periph/rf5c16.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Rf5c16> && std::is_trivially_copyable_v<Rf5c16>, "the chip is plain data");
using namespace scemu::core;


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

static uint64_t blank_time(const Rf5c16 *v, uint64_t frame)
{
	const uint64_t dots = (frame + 1) * RF5C16_FRAME_LINES * RF5C16_LINE_DOTS;
	return (dots * v->clock + RF5C16_DOT_CLOCK - 1) / RF5C16_DOT_CLOCK;
}

static void catch_up(Rf5c16 *v, uint64_t now)
{
	if (now < v->blank_at)
		return;
	v->iflag |= FLAG_VBLANK;
	while (v->blank_at <= now)
		v->blank_at = blank_time(v, ++v->frame);
}

void Rf5c16::init(uint32_t rate)
{
	memset(this, 0, sizeof(*this));
	clock = rate;
}

void Rf5c16::reset(uint64_t now)
{
	imask = 0;
	iflag = FLAG_READY;
	if (regs[REG_DISPLAY])
		generation++;
	regs[REG_DISPLAY] = 0;
	frame = 0;
	blank_at = now + blank_time(this, 0);
}

static void fetch(Rf5c16 *v)
{
	v->tr = v->vram[v->addr];
}

static void store(Rf5c16 *v)
{
	if (v->vram[v->addr] != v->tr)
	{
		v->vram[v->addr] = v->tr;
		v->generation++;
	}
}

static void store_and_step(Rf5c16 *v)
{
	store(v);
	v->addr++;
	if (v->imask & MODE_RMW)
		fetch(v);
}

uint8_t Rf5c16::read(unsigned offset, uint64_t now)
{
	switch (offset & 15)
	{
	case REG_TR_LOW:
	{
		const uint8_t data = tr;
		if (imask & MODE_READ)
		{
			addr++;
			fetch(this);
		}
		return data;
	}
	case REG_TR_HIGH:
	{
		const uint8_t data = tr >> 8;
		if ((imask & (MODE_READ | MODE_WORD)) == MODE_READ)
		{
			addr++;
			fetch(this);
		}
		return data;
	}
	case REG_ADDR_LOW:
		return addr;
	case REG_ADDR_HIGH:
		return addr >> 8;
	case REG_MODE:
	{
		catch_up(this, now);
		const uint8_t data = (imask & MASK_BITS) | (iflag & FLAG_BITS);
		iflag &= (uint8_t)~(FLAG_VBLANK | FLAG_HBLANK);
		return data;
	}
	default:
		return 0;
	}
}

void Rf5c16::write(unsigned offset, uint8_t data, uint64_t now)
{
	offset &= 15;
	switch (offset)
	{
	case REG_TR_LOW:
		tr = (tr & 0xff00) | data;
		if (imask & MODE_READ)
			store(this);
		else
			store_and_step(this);
		break;
	case REG_TR_HIGH:
		tr = (tr & 0x00ff) | (data << 8);
		if (!(imask & (MODE_READ | MODE_WORD)))
			store_and_step(this);
		break;
	case REG_ADDR_LOW:
		addr = (addr & 0xff00) | data;
		if (imask & (MODE_READ | MODE_RMW))
			fetch(this);
		break;
	case REG_ADDR_HIGH:
		addr = (addr & 0x00ff) | (data << 8);
		break;
	case REG_MODE:
		catch_up(this, now);
		imask = data;
		break;
	case REG_CURSOR_X:
	{
		const uint16_t x = (regs[REG_CG_BASE] & 3) << 8 | data;
		generation += x != cursor_x;
		cursor_x = x;
		regs[offset] = data;
		break;
	}
	case REG_BG_BASE_LOW:
	{
		const uint16_t base = regs[REG_BG_BASE_HIGH] << 8 | data;
		generation += base != bbg;
		bbg = base;
		regs[offset] = data;
		break;
	}
	case REG_BG_BASE_HIGH:
		regs[offset] = data;
		break;
	default:
		generation += regs[offset] != data;
		regs[offset] = data;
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

static void cell_row(const Rf5c16 *v, uint16_t code, unsigned y, uint8_t colours, uint8_t out[8])
{
	if (code & CELL_FLIP)
		y = 7 - y;
	const uint16_t row = v->vram[(uint16_t)(((v->regs[REG_CG_BASE] >> 3) << 11) + ((code & 0xff) << 3) + y)];
	const uint8_t first = DOT_SET | code >> 12;
	const bool invert = code & CELL_INVERT;
	const uint8_t look[4] = { (uint8_t)(invert ? first : 0), (uint8_t)(invert ? 0 : first), (uint8_t)(DOT_SET | (colours & 15)),
	                          (uint8_t)(DOT_SET | colours >> 4) };
	const bool mirror = code & CELL_MIRROR;
	for (unsigned x = 0; x < 8; x++)
		out[mirror ? 7 - x : x] = look[((row >> (15 - x)) & 1) << 1 | ((row >> (7 - x)) & 1)];
}

static void graphic_row(const Rf5c16 *v, uint32_t word, uint8_t out[8])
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

static void put_cursor(const Rf5c16 *v, uint8_t *codes, unsigned scale, int first, int last)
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

unsigned Rf5c16::cursor_scale() const
{
	return (regs[REG_DISPLAY] >> 6) >= DISPLAY_TEXT40 ? 2 : 1;
}

core::Point Rf5c16::cursor() const
{
	return { cursor_x * (int)cursor_scale(), regs[REG_CURSOR_Y] };
}

void Rf5c16::render(uint8_t *codes) const
{
	render_rows(codes, 0, RF5C16_HEIGHT);
}

void Rf5c16::render_rows(uint8_t *codes, unsigned first, unsigned last) const
{
	const uint8_t display = regs[REG_DISPLAY];
	const unsigned mode = display >> 6, pitch = PITCH[display & 3];
	const bool narrow = mode >= DISPLAY_TEXT40, graphic = mode & 1;
	const bool fg_on = narrow && (display & DISPLAY_FG_ON), bg_on = display & DISPLAY_BG_ON;
	const unsigned sh = regs[REG_SCROLL] & 7, sv = (regs[REG_SCROLL] >> 4) & 7;
	const uint16_t fg_base = (regs[REG_FG_BASE] >> 2) << 10;
	const uint8_t backdrop = regs[REG_BACKDROP] & 15;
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
				const uint16_t code = vram[(uint16_t)(fg_base + (y >> 3) * 40 + c)];
				cell_row(this, code, y & 7, regs[REG_FG_COLOURS], fg + 8 * c);
				behind[c] = code & CELL_BEHIND;
			}
		if (bg_on)
			for (unsigned c = 0; c < bg_cells; c++)
			{
				if (graphic)
					graphic_row(this, bbg + by * pitch * 2 + c * 2, bg + 8 * c);
				else
					cell_row(this, vram[(uint16_t)(bbg + (by >> 3) * pitch + c)], by & 7, regs[REG_BG_COLOURS],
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
	put_cursor(this, codes, narrow ? 2 : 1, first, last);
}

void Rf5c16::render_rgba(uint8_t middle, uint8_t *rgba) const
{
	const size_t count = (size_t)RF5C16_WIDTH * RF5C16_HEIGHT;
	const uint8_t *codes = rgba + 3 * count;
	render(rgba + 3 * count);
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
	(static_cast<Rf5c16 *>(user))->generation++;
	return true;
}

void Rf5c16::state(StateRegistry *reg)
{
	reg->array(1, vram);
	reg->var(2, tr);
	reg->var(3, addr);
	reg->var(4, imask);
	reg->var(5, iflag);
	reg->array(6, regs);
	reg->var(7, frame);
	reg->var(8, blank_at);
	reg->var(9, cursor_x);
	reg->var(10, bbg);
	reg->after_load(state_loaded, this);
}
}
