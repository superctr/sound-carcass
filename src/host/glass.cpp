#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "host/glass.h"
#include "host/lcd_font.h"

namespace scemu::host
{

typedef enum { GLASS_NONE, GLASS_CHARACTER, GLASS_BITMAP, GLASS_CANVAS } glass_kind_t;

/* a model's glass; clear is for a glass that shows its lit dots alone over the panel's own, which has the unlit ones,
 * and faint how much of its lit colour a clear glass's unlit dot shows where the panel has none of its own */
typedef struct glass_def
{
	const char *model;
	glass_kind_t kind;
	int columns, dots_w, dots_h;
	float dot;
	uint8_t on[3], off[3];
	bool clear;
	float faint;
} glass_def_t;

/* the colours are read off the photographs' backlit glasses; the dot is nine tenths of its pitch, a character module's
 * usual, and the Sound Canvases' as their panels draw it */
#define XV_ON { 0x2a, 0x34, 0x10 }
#define XV_OFF { 0xb8, 0xc6, 0x60 }
#define SC_SEG { 0x20, 0x10, 0x00 }
static const glass_def_t GLASSES[] = {
	{ "wssr", GLASS_CHARACTER, 16, 0, 0, 0.9f, { 0x2a, 0x33, 0x12 }, { 0x2a, 0x33, 0x12 }, true, 0.1f },
	{ "xv3080", GLASS_CHARACTER, 40, 0, 0, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "xv5080", GLASS_BITMAP, 0, 320, 80, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "jv2080", GLASS_BITMAP, 0, 320, 80, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "jv1080", GLASS_CHARACTER, 40, 0, 0, 0.9f, { 0x58, 0xf7, 0x00 }, { 0x06, 0x08, 0x3c }, false, 0 },
	{ "jv880", GLASS_CHARACTER, 24, 0, 0, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "jd990", GLASS_BITMAP, 0, 320, 80, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "sc55", GLASS_CANVAS, 0, 0, 0, 5.0f / 6, SC_SEG, SC_SEG, true, 0 },
	{ "sc55mk2", GLASS_CANVAS, 0, 0, 0, 5.0f / 6, SC_SEG, SC_SEG, true, 0 },
	{ "sc88", GLASS_CANVAS, 0, 0, 0, 5.0f / 6, SC_SEG, SC_SEG, true, 0 },
	{ "sc88vl", GLASS_CANVAS, 0, 0, 0, 5.0f / 6, SC_SEG, SC_SEG, true, 0 },
	{ "sc88pro", GLASS_CANVAS, 0, 0, 0, 5.0f / 6, SC_SEG, SC_SEG, true, 0 },
	{ "sc8850", GLASS_BITMAP, 0, 160, 64, 1.0f, SC_SEG, SC_SEG, true, 0 },
	{ "sc880", GLASS_BITMAP, 0, 136, 32, 0.9f, { 0x1c, 0x35, 0x12 }, { 0x1c, 0x35, 0x12 }, true, 0.12f },
	{ "sd80", GLASS_CHARACTER, 20, 0, 0, 0.9f, { 0x14, 0x18, 0x38 }, { 0x14, 0x18, 0x38 }, true, 0 },
	{ "sd90", GLASS_BITMAP, 0, 128, 64, 0.9f, { 0xe8, 0xec, 0xff }, { 0xe8, 0xec, 0xff }, true, 0 },
	{ "fantom", GLASS_BITMAP, 0, 320, 240, 0.9f, { 0xe8, 0xf4, 0xc0 }, { 0x06, 0x08, 0x38 }, false, 0 },
	{ "sp700", GLASS_BITMAP, 0, 240, 64, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "s760", GLASS_BITMAP, 0, 160, 64, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "s770", GLASS_BITMAP, 0, 240, 64, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "s750", GLASS_BITMAP, 0, 240, 64, 0.9f, XV_ON, XV_OFF, false, 0 },
	{ "m1r", GLASS_CHARACTER, 40, 0, 0, 0.9f, { 0x1d, 0x24, 0x30 }, { 0x1d, 0x24, 0x30 }, true, 0.1f },
	{ "01rw", GLASS_BITMAP, 0, 240, 64, 0.9f, { 0x0c, 0x4a, 0x50 }, { 0x0c, 0x4a, 0x50 }, true, 0 },
	{ "03rw", GLASS_CHARACTER, 16, 0, 0, 0.9f, { 0x2a, 0x33, 0x12 }, { 0x2a, 0x33, 0x12 }, true, 0.1f },
	{ "wsad", GLASS_BITMAP, 0, 240, 64, 0.9f, { 0x2b, 0x46, 0x58 }, { 0x2b, 0x46, 0x58 }, true, 0 },
};

/* how strongly an unlit dot shows on an opaque glass */
#define GHOST 0.11f
/* how much of its colour a glass keeps with its backlight off, by the light falling on it */
#define UNLIT 0.12f

/* the Sound Canvases' glass in sixths of a dot pitch: its window, the two text columns and the four text rows,
 * a cell's pitch, the sixteen level bars (the first's left edge, the top segment, their pitches and size) */
#define SC_UNITS 6
#define SC_W 720
#define SC_H 272
static const int SC_COL[2] = { 24, 143 }, SC_ROW[4] = { 14, 78, 142, 206 };
#define SC_CELL 35
#define SC_BAR_X 283
#define SC_BAR_Y 74
#define SC_BAR_PX 26
#define SC_BAR_PY 11
#define SC_BAR_W 24
#define SC_BAR_H 9

static const glass_def_t *glass_of(const char *model)
{
	for (size_t n = 0; model && n < sizeof(GLASSES) / sizeof(GLASSES[0]); n++)
		if (!strcmp(model, GLASSES[n].model))
			return &GLASSES[n];
	return NULL;
}

/* the size at `pitch` pixels a dot pitch: a character glass its cells six dots apart and its lines nine, without the
 * gap after the last */
static void size_at(const glass_def_t *g, int pitch, int *width, int *height)
{
	*width = *height = 0;
	if (!g)
		return;
	if (g->kind == GLASS_CHARACTER)
	{
		*width = (g->columns * 6 - 1) * pitch;
		*height = (2 * 9 - 1) * pitch;
	}
	else if (g->kind == GLASS_BITMAP)
	{
		*width = g->dots_w * pitch;
		*height = g->dots_h * pitch;
	}
	else if (g->kind == GLASS_CANVAS)
	{
		*width = (SC_W * pitch + SC_UNITS / 2) / SC_UNITS;
		*height = (SC_H * pitch + SC_UNITS / 2) / SC_UNITS;
	}
}

/* the pitch asked for, or the largest under it whose glass fits */
static int pitch_for(const glass_def_t *g, int pitch)
{
	pitch = pitch < 1 ? 1 : pitch > SCEMU_GLASS_PITCH_MAX ? SCEMU_GLASS_PITCH_MAX : pitch;
	for (;; pitch--)
	{
		int w, h;
		size_at(g, pitch, &w, &h);
		if (pitch == 1 || (long)w * h <= SCEMU_GLASS_PIXELS)
			return pitch;
	}
}

void scemu_glass_size(const char *model, int *width, int *height)
{
	size_at(glass_of(model), 1, width, height);
}

/* the frame being drawn: how lit each pixel is, 0 to 1 */
typedef struct canvas
{
	float *lit;
	int w, h;
} canvas_t;

/* a dot from x0 to x1 and y0 to y1 in pixels, `v` lit, each pixel lit as much as the dot covers it */
static void dot(canvas_t *c, float x0, float y0, float x1, float y1, float v)
{
	const int i0 = x0 < 0 ? 0 : (int)floorf(x0), i1 = (int)ceilf(x1) > c->w ? c->w : (int)ceilf(x1);
	const int j0 = y0 < 0 ? 0 : (int)floorf(y0), j1 = (int)ceilf(y1) > c->h ? c->h : (int)ceilf(y1);
	for (int j = j0; j < j1; j++)
	{
		const float cy = fminf(y1, (float)j + 1) - fmaxf(y0, (float)j);
		for (int i = i0; i < i1; i++)
		{
			const float cx = fminf(x1, (float)i + 1) - fmaxf(x0, (float)i);
			float *p = &c->lit[j * c->w + i];
			*p = fminf(1.0f, *p + v * cx * cy);
		}
	}
}

/* a dot of a regular matrix, column x and row y, centred in its pitch */
static void grid_dot(canvas_t *c, const glass_def_t *g, int pitch, int x, int y, float v)
{
	const float side = g->dot * (float)pitch, inset = ((float)pitch - side) / 2;
	dot(c, (float)(x * pitch) + inset, (float)(y * pitch) + inset, (float)(x * pitch) + inset + side,
	    (float)(y * pitch) + inset + side, v);
}

/* the frame in the glass's colours: an opaque glass mixed from its unlit to its lit colour, a clear one its lit
 * colour as opaque as the pixel is lit */
/* a glass whose backlight is off is dark all over, over a panel drawing's glass too */
static void paint(const canvas_t *c, const glass_def_t *g, bool clear, bool lit, uint8_t *rgba)
{
	clear = (clear || g->clear) && lit;
	const float light = lit ? 1.0f : UNLIT;
	for (int i = 0; i < c->w * c->h; i++)
	{
		const float v = c->lit[i];
		uint8_t *p = rgba + 4 * i;
		for (int k = 0; k < 3; k++)
			p[k] = clear ? g->on[k] : (uint8_t)lroundf((g->off[k] + (g->on[k] - g->off[k]) * v) * light);
		p[3] = clear ? (uint8_t)lroundf(255 * v) : 0xff;
	}
}

static bool canvas_open(canvas_t *c, const glass_def_t *g, int pitch)
{
	size_at(g, pitch, &c->w, &c->h);
	c->lit = c->w > 0 && c->h > 0 ? (float *)calloc((size_t)c->w * c->h, sizeof(float)) : NULL;
	return c->lit != NULL;
}

/* a character's rows, the cursor's underscore in its eighth row and the blink the whole cell dark in its phase */
static const uint8_t *cell_rows(const scemu_lcd_t *lcd, uint8_t code, bool under, bool block, uint8_t *rows, int lines)
{
	if (code < 16)
		memcpy(rows, lcd->cgram + (code & 7) * 8, 8);
	else
	{
		memcpy(rows, lcd_font_glyph(code), 7);
		rows[7] = lcd_font_eighth_row(code);
	}
	for (int y = lines; y < 8; y++)
		rows[y] = 0;
	if (block)
		memset(rows, 0x1f, 8);
	else if (under)
		rows[7] = 0x1f;
	return rows;
}

static void draw_character(canvas_t *c, const glass_def_t *g, int pitch, const scemu_lcd_t *lcd, bool blink)
{
	const int cursor_row = lcd->cursor < 80 ? lcd->cursor / 40 : -1;
	const int cursor_col = lcd->cursor < 80 ? (lcd->cursor % 40 - lcd->display_shift + 40) % 40 : -1;
	for (int row = 0; row < 2; row++)
		for (int col = 0; col < g->columns; col++)
		{
			const uint8_t code = lcd->ddram[row * 40 + (col + lcd->display_shift) % 40];
			const bool here = row == cursor_row && col == cursor_col;
			uint8_t rows[8];
			cell_rows(lcd, code, here && lcd->cursor_on, here && lcd->blink_on && blink, rows, 8);
			for (int y = 0; y < 8; y++)
				for (int x = 0; x < 5; x++)
				{
					const bool on = lcd->display_on && (rows[y] & (0x10 >> x));
					grid_dot(c, g, pitch, col * 6 + x, row * 9 + y, on ? 1.0f : GHOST);
				}
		}
}

/* a dot as hard as it is driven, from the unlit dot's ghost (a clear glass's faint one) to fully lit */
static void draw_bitmap(canvas_t *c, const glass_def_t *g, int pitch, const uint8_t *frame, int stride, int rows)
{
	const float unlit = g->clear ? g->faint : GHOST;
	for (int y = 0; y < g->dots_h; y++)
		for (int x = 0; x < g->dots_w; x++)
		{
			const uint8_t level = x < stride && y < rows ? frame[y * stride + x] : 0;
			if (level || unlit > 0)
				grid_dot(c, g, pitch, x, y, level == 255 ? 1.0f : unlit + (1.0f - unlit) * (float)level / 255);
		}
}

/* sixths of a pitch in pixels: where a cell or a bar starts, exactly, as the panel drawings' glass has them at any
 * size (its dots' edges covering their pixels in part) */
static float units(int n, int pitch)
{
	return (float)(n * pitch) / SC_UNITS;
}

/* the cell `cell` of line `line`: the first line's three part digits and its sixteen characters of instrument name in
 * the two columns, the second's six fields of three */
static void sc_cell_origin(int line, int cell, int pitch, float *x, float *y)
{
	static const uint8_t field_col[6] = { 0, 1, 1, 0, 0, 1 };
	static const uint8_t field_row[6] = { 1, 1, 2, 2, 3, 3 };
	if (line == 0)
	{
		*x = cell < 3 ? units(SC_COL[0], pitch) + cell * units(SC_CELL, pitch)
		              : units(SC_COL[1], pitch) + (cell - 3) * units(SC_CELL, pitch);
		*y = units(SC_ROW[0], pitch);
	}
	else
	{
		*x = units(SC_COL[field_col[cell / 3]], pitch) + (cell % 3) * units(SC_CELL, pitch);
		*y = units(SC_ROW[field_row[cell / 3]], pitch);
	}
}

static void draw_canvas(canvas_t *c, const glass_def_t *g, int pitch, const scemu_lcd_t *lcd)
{
	if (!lcd->display_on)
		return;
	const float side = g->dot * (float)pitch;
	uint8_t rows[8];
	for (int line = 0; line < 2; line++)
		for (int cell = 0; cell < (line ? 18 : 19); cell++)
		{
			cell_rows(lcd, lcd->ddram[line * 40 + cell], false, false, rows, 7);
			float x, y;
			sc_cell_origin(line, cell, pitch, &x, &y);
			for (int r = 0; r < 7; r++)
				for (int col = 0; col < 5; col++)
					if (rows[r] & (0x10 >> col))
						dot(c, x + (float)(col * pitch), y + (float)(r * pitch), x + (float)(col * pitch) + side,
						    y + (float)(r * pitch) + side, 1.0f);
		}
	const float bar_w = (float)(SC_BAR_W * pitch) / SC_UNITS, bar_h = (float)(SC_BAR_H * pitch) / SC_UNITS;
	for (int line = 0; line < 2; line++)
		for (int cell = 20; cell < 24; cell++)
		{
			cell_rows(lcd, lcd->ddram[line * 40 + cell], false, false, rows, 8);
			for (int r = 0; r < 8; r++)
				for (int col = 0; col < 5; col++)
				{
					const int bar = (cell - 20) * 5 + col;
					if (bar >= 16 || !(rows[r] & (0x10 >> col)))
						continue;
					const float x = units(SC_BAR_X, pitch) + (float)bar * units(SC_BAR_PX, pitch);
					const float y = units(SC_BAR_Y, pitch) + (float)(line * 8 + r) * units(SC_BAR_PY, pitch);
					dot(c, x, y, x + bar_w, y + bar_h, 1.0f);
				}
		}
}

void scemu_glass_blank(const char *model, int pitch, bool clear, uint8_t *rgba, int *width, int *height)
{
	const glass_def_t *g = glass_of(model);
	canvas_t c;
	*width = *height = 0;
	if (!g || !canvas_open(&c, g, pitch = pitch_for(g, pitch)))
		return;
	if (g->kind == GLASS_CHARACTER)
	{
		scemu_lcd_t lcd = { .display_on = false, .cursor = 0xff };
		draw_character(&c, g, pitch, &lcd, false);
	}
	else if (g->kind == GLASS_BITMAP)
		draw_bitmap(&c, g, pitch, NULL, 0, 0);
	paint(&c, g, clear, true, rgba);
	*width = c.w;
	*height = c.h;
	free(c.lit);
}

bool scemu_glass_state(scemu_t *m, const char *model, bool *display_on, bool *marks)
{
	const glass_def_t *g = glass_of(model);
	*display_on = *marks = false;
	if (!g)
		return false;
	const scemu_lcd_t *lcd = scemu_lcd(m);
	*display_on = g->kind == GLASS_BITMAP && !g->clear ? true : lcd->display_on;
	if (g->kind == GLASS_CANVAS && lcd->display_on)
	{
		uint8_t rows[8];
		*marks = (cell_rows(lcd, lcd->ddram[40 + 18], false, false, rows, 7)[0] & 0x01) != 0;
	}
	return true;
}

bool scemu_glass(scemu_t *m, const char *model, bool blink, int pitch, bool clear, uint8_t *rgba, int *width,
                 int *height)
{
	const glass_def_t *g = glass_of(model);
	if (!g)
		return false;
	uint8_t *frame = NULL;
	int stride = 0, rows = 0;
	if (g->kind == GLASS_BITMAP)
	{
		frame = (uint8_t *)malloc(SCEMU_BITMAP_PIXELS);
		if (!frame || !scemu_bitmap(m, frame))
		{
			free(frame);
			return false;
		}
		scemu_bitmap_size(m, &stride, &rows);
	}
	canvas_t c;
	if (!canvas_open(&c, g, pitch = pitch_for(g, pitch)))
	{
		free(frame);
		return false;
	}
	scemu_lcd_t lcd = *scemu_lcd(m);
	if (g->kind == GLASS_CHARACTER)
		draw_character(&c, g, pitch, &lcd, blink);
	else if (g->kind == GLASS_BITMAP)
		draw_bitmap(&c, g, pitch, frame, stride, rows);
	else
		draw_canvas(&c, g, pitch, &lcd);
	paint(&c, g, clear, scemu_backlight(m), rgba);
	*width = c.w;
	*height = c.h;
	free(c.lit);
	free(frame);
	return true;
}
}
