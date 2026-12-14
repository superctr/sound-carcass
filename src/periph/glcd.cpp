#include <type_traits>
#include <cstring>
#include "periph/glcd.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int GLCD_LINES = 64;
constexpr int GLCD_STRIDE = 27;
constexpr int GLCD_DOTS_PER_BYTE = 6;
constexpr int GLCD_DOTS = GLCD_STRIDE * GLCD_DOTS_PER_BYTE;
constexpr int GLCD_ROW = GLCD_DOTS + 8;

constexpr int GLCD_VRAM_MASK = 0x7fff;

constexpr int GLCD_CLOCK_KHZ = 10000;
constexpr int GLCD_FRAME_KHZ = 32;

static_assert(std::is_standard_layout_v<Glcd> && std::is_trivially_copyable_v<Glcd>, "the chip is plain data");
using namespace scemu::core;


enum
{
	CMD_SYSTEM_SET = 0x40,
	CMD_MWRITE = 0x42,
	CMD_MREAD = 0x43,
	CMD_SCROLL = 0x44,
	CMD_CSRW = 0x46,
	CMD_CSRR = 0x47,
	CMD_CSRDIR_RIGHT = 0x4c,
	CMD_CSRDIR_LEFT = 0x4d,
	CMD_CSRDIR_UP = 0x4e,
	CMD_CSRDIR_DOWN = 0x4f,
	CMD_SLEEP_IN = 0x53,
	CMD_DISP_OFF = 0x58,
	CMD_DISP_ON = 0x59,
	CMD_HDOT_SCR = 0x5a,
	CMD_OVLAY = 0x5b,
	CMD_CGRAM_ADR = 0x5c,
	CMD_CSRFORM = 0x5d
};

static void frame_period(Glcd *g)
{
	uint32_t p = (uint32_t)9 * g->tcr * g->lf * GLCD_FRAME_KHZ / GLCD_CLOCK_KHZ;
	g->flash_period = p ? p : 1;
	g->flash_count = 0;
}

static bool flash_wanted(const Glcd *g)
{
	if (g->fc >= 2)
		return true;
	return (g->fp & 0x02) != 0 || (g->fp & 0x08) != 0 || (g->fp & 0x20) != 0;
}

static bool cursor_visible(const Glcd *g)
{
	switch (g->fc)
	{
	case 1:
		return true;
	case 2:
		return ((g->flash_phase >> 4) & 1) == 0;
	case 3:
		return ((g->flash_phase >> 5) & 1) == 0;
	default:
		return false;
	}
}

static bool page_visible(const Glcd *g, unsigned attr)
{
	switch (attr)
	{
	case 1:
		return true;
	case 2:
		return ((g->flash_phase >> 4) & 1) == 0;
	case 3:
		return ((g->flash_phase >> 1) & 1) == 0;
	default:
		return false;
	}
}

static uint8_t glyph_row(const Glcd *g, uint8_t code, unsigned row)
{
	unsigned height = g->m2 ? 16u : 8u;
	unsigned index;

	if (g->m0 || row >= height)
		return 0;
	if (code < 0x20)
		index = code;
	else if (code >= 0x80 && code < 0xa0)
		index = 0x20 + (unsigned)(code - 0x80);
	else
		return 0;
	return g->vram[(g->sag + index * height + row) & GLCD_VRAM_MASK];
}

static bool cursor_row(const Glcd *g, unsigned row)
{
	return g->cm ? row <= g->cry : row == g->cry;
}

static void row_text(const Glcd *g, uint8_t *dots, uint16_t base, unsigned row, bool cursor)
{
	for (unsigned cell = 0; cell < g->cr; cell++)
	{
		unsigned x0 = cell * g->fx;
		uint8_t bits;

		if (x0 >= GLCD_ROW)
			break;
		bits = glyph_row(g, g->vram[(base + cell) & GLCD_VRAM_MASK], row);
		for (unsigned x = 0; x < g->fx && x0 + x < GLCD_ROW; x++)
			if (bits & (0x80u >> x))
				dots[x0 + x] = 1;
		if (cursor && (uint16_t)(base + cell) == g->csr && cursor_row(g, row))
			for (unsigned x = 0; x < g->crx && x0 + x < GLCD_ROW; x++)
				dots[x0 + x] = 1;
	}
}

static void row_graphics(const Glcd *g, uint8_t *dots, uint16_t base)
{
	for (unsigned cell = 0; cell < g->cr; cell++)
	{
		unsigned x0 = cell * g->fx;
		uint8_t bits;

		if (x0 >= GLCD_ROW)
			break;
		bits = g->vram[(base + cell) & GLCD_VRAM_MASK];
		for (unsigned x = 0; x < g->fx && x0 + x < GLCD_ROW; x++)
			if (bits & (0x80u >> x))
				dots[x0 + x] = 1;
	}
}

static void row_page(const Glcd *g, uint8_t *dots, uint16_t sad, unsigned line, bool graphics, bool cursor)
{
	unsigned fy = g->fy ? g->fy : 1u;

	if (graphics)
		row_graphics(g, dots, sad + line * g->ap);
	else
		row_text(g, dots, sad + (line / fy) * g->ap, line % fy, cursor);
}

static void merge(uint8_t *dst, const uint8_t *src, unsigned mx)
{
	for (unsigned i = 0; i < GLCD_ROW; i++)
		switch (mx)
		{
		case 1:
			dst[i] ^= src[i];
			break;
		case 2:
			dst[i] &= src[i];
			break;
		default:
			dst[i] |= src[i];
			break;
		}
}

static void deliver(Glcd *g, const uint8_t *bitmap, bool changed)
{
	if (memcmp(bitmap, g->out.bitmap.data(), GLCD_LINES * GLCD_STRIDE) != 0)
	{
		memcpy(g->out.bitmap.data(), bitmap, GLCD_LINES * GLCD_STRIDE);
		changed = true;
	}
	if (changed)
		g->out.changed = true;
}

static void compose(Glcd *g)
{
	uint8_t bitmap[GLCD_LINES * GLCD_STRIDE];
	unsigned lines = g->lf < GLCD_LINES ? g->lf : GLCD_LINES;
	unsigned attr1 = g->fp & 3, attr2 = (g->fp >> 2) & 3, attr3 = (g->fp >> 4) & 3;
	bool on = g->display && !g->sleep;
	bool changed = on != g->out.display_on;

	g->dirty = false;
	g->out.display_on = on;
	memset(bitmap, 0, sizeof bitmap);
	if (!on)
	{
		deliver(g, bitmap, changed);
		return;
	}

	for (unsigned y = 0; y < lines; y++)
	{
		uint8_t row[GLCD_ROW], layer[GLCD_ROW];
		bool have = false;

		memset(row, 0, sizeof row);
		if (g->ov)
		{
			if (page_visible(g, attr1))
			{
				row_page(g, row, g->sad1, y, g->dm1, cursor_visible(g));
				have = true;
			}
			if (page_visible(g, attr3))
			{
				memset(layer, 0, sizeof layer);
				row_page(g, layer, g->sad3, y, g->dm3, cursor_visible(g));
				if (have)
					merge(row, layer, g->mx);
				else
					memcpy(row, layer, sizeof row);
				have = true;
			}
		}
		else if (y < g->sl1)
		{
			if (page_visible(g, attr1))
			{
				row_page(g, row, g->sad1, y, g->dm1, cursor_visible(g));
				have = true;
			}
		}
		else
		{
			if (page_visible(g, attr3))
			{
				row_page(g, row, g->sad3, y - g->sl1, g->dm3, cursor_visible(g));
				have = true;
			}
		}

		if (page_visible(g, attr2))
		{
			memset(layer, 0, sizeof layer);
			if (g->ws && y >= g->sl2)
				row_graphics(g, layer, g->sad4 + (y - g->sl2) * g->ap);
			else
				row_graphics(g, layer, g->sad2 + y * g->ap);
			if (have)
				merge(row, layer, g->mx);
			else
				memcpy(row, layer, sizeof row);
		}

		for (unsigned col = 0; col < GLCD_DOTS; col++)
			if (row[col + g->hdotscr])
				bitmap[y * GLCD_STRIDE + col / GLCD_DOTS_PER_BYTE] |= 0x80u >> (col % GLCD_DOTS_PER_BYTE);
	}

	deliver(g, bitmap, changed);
}

static void csr_step(Glcd *g)
{
	switch (g->csrdir)
	{
	case 1:
		g->csr--;
		break;
	case 2:
		g->csr -= g->ap;
		break;
	case 3:
		g->csr += g->ap;
		break;
	default:
		g->csr++;
		break;
	}
}

void Glcd::init()
{
	memset(this, 0, sizeof *this);
	reset();
}

void Glcd::reset()
{
	memset(&out, 0, sizeof out);
	command = 0;
	param = 0;
	display = false;
	sleep = false;
	m0 = m1 = m2 = ws = iv = wf = 0;
	fx = 1;
	fy = 1;
	cr = 0;
	tcr = 1;
	lf = 0;
	ap = 0;
	sad1 = sad2 = sad3 = sad4 = 0;
	sl1 = sl2 = 0;
	sag = 0;
	hdotscr = 0;
	mx = dm1 = dm3 = ov = 0;
	fc = fp = 0;
	crx = 1;
	cry = 0;
	cm = 0;
	csr = 0;
	csrdir = 0;
	flash_phase = 0;
	frame_period(this);
	dirty = true;
	out.changed = true;
}

uint8_t Glcd::read(uint32_t offset)
{
	uint8_t data = 0;

	if (offset & 1)
		return 0;
	switch (command)
	{
	case CMD_MREAD:
		data = vram[csr & GLCD_VRAM_MASK];
		csr_step(this);
		break;

	case CMD_CSRR:
		if (param == 0)
			data = csr & 0xff;
		else if (param == 1)
			data = csr >> 8;
		if (param < 2)
			param++;
		break;

	default:
		break;
	}
	return data;
}

static void command_byte(Glcd *g, uint8_t data)
{
	g->command = data;
	g->param = 0;

	switch (data)
	{
	case CMD_SYSTEM_SET:
		g->sleep = false;
		break;

	case CMD_CSRDIR_RIGHT:
	case CMD_CSRDIR_LEFT:
	case CMD_CSRDIR_UP:
	case CMD_CSRDIR_DOWN:
		g->csrdir = data & 3;
		break;

	case CMD_SLEEP_IN:
		g->sleep = true;
		break;

	case CMD_DISP_OFF:
		g->display = false;
		break;

	case CMD_DISP_ON:
		g->display = true;
		g->sleep = false;
		break;

	default:
		break;
	}
	g->dirty = true;
}

static void parameter_byte(Glcd *g, uint8_t data)
{
	switch (g->command)
	{
	case CMD_SYSTEM_SET:
		switch (g->param)
		{
		case 0:
			g->m0 = (data >> 0) & 1;
			g->m1 = (data >> 1) & 1;
			g->m2 = (data >> 2) & 1;
			g->ws = (data >> 3) & 1;
			g->iv = (data >> 5) & 1;
			break;
		case 1:
			g->fx = (data & 0x07) + 1;
			g->wf = (data >> 7) & 1;
			break;
		case 2:
			g->fy = (data & 0x0f) + 1;
			break;
		case 3:
			g->cr = (uint16_t)data + 1;
			break;
		case 4:
			g->tcr = (uint16_t)data + 1;
			frame_period(g);
			break;
		case 5:
			g->lf = (uint16_t)data + 1;
			frame_period(g);
			break;
		case 6:
			g->ap = (g->ap & 0xff00) | data;
			break;
		case 7:
			g->ap = (uint16_t)(data << 8) | (g->ap & 0xff);
			break;
		default:
			break;
		}
		break;

	case CMD_SCROLL:
		switch (g->param)
		{
		case 0:
			g->sad1 = (g->sad1 & 0xff00) | data;
			break;
		case 1:
			g->sad1 = (uint16_t)(data << 8) | (g->sad1 & 0xff);
			break;
		case 2:
			g->sl1 = (uint16_t)data + 1;
			break;
		case 3:
			g->sad2 = (g->sad2 & 0xff00) | data;
			break;
		case 4:
			g->sad2 = (uint16_t)(data << 8) | (g->sad2 & 0xff);
			break;
		case 5:
			g->sl2 = (uint16_t)data + 1;
			break;
		case 6:
			g->sad3 = (g->sad3 & 0xff00) | data;
			break;
		case 7:
			g->sad3 = (uint16_t)(data << 8) | (g->sad3 & 0xff);
			break;
		case 8:
			g->sad4 = (g->sad4 & 0xff00) | data;
			break;
		case 9:
			g->sad4 = (uint16_t)(data << 8) | (g->sad4 & 0xff);
			break;
		default:
			break;
		}
		break;

	case CMD_CSRFORM:
		if (g->param == 0)
		{
			g->crx = (data & 0x0f) + 1;
		}
		else if (g->param == 1)
		{
			g->cry = data & 0x0f;
			g->cm = (data >> 7) & 1;
		}
		break;

	case CMD_CGRAM_ADR:
		if (g->param == 0)
			g->sag = (g->sag & 0xff00) | data;
		else if (g->param == 1)
			g->sag = (uint16_t)(data << 8) | (g->sag & 0xff);
		break;

	case CMD_HDOT_SCR:
		if (g->param == 0)
			g->hdotscr = data & 0x07;
		break;

	case CMD_OVLAY:
		if (g->param == 0)
		{
			g->mx = data & 0x03;
			g->dm1 = (data >> 2) & 1;
			g->dm3 = (data >> 3) & 1;
			g->ov = (data >> 4) & 1;
		}
		break;

	case CMD_DISP_ON:
	case CMD_DISP_OFF:
		if (g->param == 0)
		{
			g->fc = data & 0x03;
			g->fp = data >> 2;
			if (!flash_wanted(g))
			{
				g->flash_phase = 0;
				g->flash_count = 0;
			}
		}
		break;

	case CMD_CSRW:
		if (g->param == 0)
			g->csr = (g->csr & 0xff00) | data;
		else if (g->param == 1)
			g->csr = (uint16_t)(data << 8) | (g->csr & 0xff);
		break;

	case CMD_MWRITE:
		g->vram[g->csr & GLCD_VRAM_MASK] = data;
		csr_step(g);
		break;

	default:
		break;
	}
	if (g->param < 0xff)
		g->param++;
	g->dirty = true;
}

void Glcd::write(uint32_t offset, uint8_t data)
{
	if (offset & 1)
		command_byte(this, data);
	else
		parameter_byte(this, data);
}

void Glcd::frame()
{
	if (flash_wanted(this) && ++flash_count >= flash_period)
	{
		flash_count = 0;
		flash_phase++;
		dirty = true;
	}
	if (dirty)
		compose(this);
}

const Glcd::Frame *Glcd::screen()
{
	if (dirty)
		compose(this);
	return &out;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Glcd *g = static_cast<Glcd *>(user);
	g->dirty = true;
	g->out = {};
	g->screen();
	g->out.changed = true;
	return true;
}

void Glcd::state(StateRegistry *reg)
{
	reg->array(1, vram);
	reg->var(2, command);
	reg->var(3, param);
	reg->flag(4, display);
	reg->flag(5, sleep);
	reg->var(6, m0);
	reg->var(7, m1);
	reg->var(8, m2);
	reg->var(9, ws);
	reg->var(10, iv);
	reg->var(11, wf);
	reg->var(12, fx);
	reg->var(13, fy);
	reg->var(14, cr);
	reg->var(15, tcr);
	reg->var(16, lf);
	reg->var(17, ap);
	reg->var(18, sad1);
	reg->var(19, sad2);
	reg->var(20, sad3);
	reg->var(21, sad4);
	reg->var(22, sl1);
	reg->var(23, sl2);
	reg->var(24, sag);
	reg->var(25, hdotscr);
	reg->var(26, mx);
	reg->var(27, dm1);
	reg->var(28, dm3);
	reg->var(29, ov);
	reg->var(30, fc);
	reg->var(31, fp);
	reg->var(32, crx);
	reg->var(33, cry);
	reg->var(34, cm);
	reg->var(35, csr);
	reg->var(36, csrdir);
	reg->var(37, flash_count);
	reg->var(38, flash_period);
	reg->var(39, flash_phase);
	reg->after_load(state_restored, this);
}

void glcd_bitmap(const Glcd::Frame *f, uint8_t *frame)
{
	for (int row = 0; row < GLCD_HEIGHT; row++)
	{
		const uint8_t *line = f->bitmap.data() + (size_t)row * 27;
		uint8_t *out = frame + (size_t)row * GLCD_WIDTH;
		for (int col = 0; col < GLCD_WIDTH; col++)
			out[col] = f->display_on && line[col / 6] & (0x80 >> (col % 6)) ? 255 : 0;
	}
}
}
