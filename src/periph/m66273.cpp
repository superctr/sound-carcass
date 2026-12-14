#include <type_traits>
#include <cstring>
#include "periph/m66273.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr uint32_t SCREEN2_BASE = 0x2580u;

using namespace scemu::core;

static_assert(std::is_standard_layout_v<M66273> && std::is_trivially_copyable_v<M66273>, "the chip is plain data");


enum
{
	R1_LCDE = 0x01,
	R1_REV = 0x02,
	R1_DISP = 0x04,
	R1_DIV = 0x38,
	R1_RESET = 0x80,

	R2_8BIT = 0x01,
	R2_GRAY = 0x02,
	R2_DUAL = 0x04,
	R2_SWAP = 0x10,
	R2_MASK = 0x37
};

static void update_timing(M66273 *m);

void M66273::init(uint32_t clock_hz, LineFn on_cse, LineFn on_lcdenb, void *owner)
{
	memset(this, 0, sizeof(*this));
	clock = clock_hz;
	cse_fn = on_cse;
	lcdenb_fn = on_lcdenb;
	user = owner;
	reset();
}

static void set_lcdenb(M66273 *m, bool state)
{
	m->lcdenb = state;
	if (m->lcdenb_fn)
		m->lcdenb_fn(m->user, state);
}

static void set_cse(M66273 *m, bool state)
{
	if (state != m->cse)
	{
		m->cse = state;
		if (m->cse_fn)
			m->cse_fn(m->user, state);
	}
}

static void reset_registers(M66273 *m)
{
	m->r1 = 0;
	m->r2 = 0;
	m->cr = 0x28;
	m->lpw = 0x04;
	m->csw = 0x02;
	m->slt = 0x78;
	m->sa1 = 0;
	m->sa1l = 0;
	m->sa2 = SCREEN2_BASE;
	m->sa2l = SCREEN2_BASE & 0xff;
	m->mt = 0;
	m->idx = 0;
	set_lcdenb(m, false);
	update_timing(m);
}

void M66273::reset()
{
	reset_registers(this);
	generation++;
}

static bool displaying(const M66273 *m)
{
	return (m->r1 & (R1_RESET | R1_DISP)) == R1_DISP;
}

static unsigned lines(const M66273 *m)
{
	return m->slt ? 2u * m->slt : 512u;
}

/* ---------------------------------------------------------------- the timing */

/* A line is CR display characters and LPW sync characters, a character one MAINCLK (two in the four-bit binary
 * modes), MAINCLK MPUCLK divided by R1's DIV, and a frame 2 x SLT lines. */

uint32_t M66273::character_clocks() const
{
	if (!clock)
		return 0;
	unsigned div = (r1 & R1_DIV) >> 3;
	if (div > 4)
		div = 4;
	if (clock >> div == 0)
		return 0;
	const uint32_t per = (r2 & (R2_GRAY | R2_8BIT)) == 0 ? 2 : 1;
	return per << div;
}

uint64_t M66273::frame_clocks() const
{
	if (!displaying(this))
		return 0;
	return (uint64_t)character_clocks() * (cr + lpw) * lines(this);
}

static void update_timing(M66273 *m)
{
	m->timer = 0;
	const uint32_t character = m->character_clocks();
	if (!displaying(m) || !character)
		set_cse(m, false);
	else if (m->csw >= m->lpw)
		set_cse(m, true);
	else
	{
		set_cse(m, true);
		m->timer = (uint64_t)character * m->cr;
		if (!m->timer)
			set_cse(m, false);
	}
}

/* CSE high for the display characters and the last CSW of the sync, low for the LPW - CSW before them */
static void cse_edge(M66273 *m)
{
	const uint64_t character = m->character_clocks();
	if (m->cse)
	{
		set_cse(m, false);
		m->timer = character * (uint64_t)(m->lpw - m->csw);
	}
	else
	{
		set_cse(m, true);
		m->timer = character * (uint64_t)(m->csw + m->cr);
	}
}

void M66273::advance(uint64_t clocks)
{
	while (timer && clocks >= timer)
	{
		clocks -= timer;
		cse_edge(this);
	}
	if (timer)
		timer -= clocks;
}

uint64_t M66273::next_event() const
{
	return timer ? timer : UINT64_MAX;
}

/* ---------------------------------------------------------------- the host interface */

uint8_t M66273::read(uint32_t offset)
{
	offset &= 0x7fff;
	if (offset < M66273_VRAM_SIZE)
		return vram[offset];
	if ((offset & 0x7f00) == 0x5000)
		return reg_read(offset & 0xff);
	return 0xff;
}

void M66273::write(uint32_t offset, uint8_t data)
{
	offset &= 0x7fff;
	if (offset < M66273_VRAM_SIZE)
	{
		vram[offset] = data;
		generation++;
	}
	else if ((offset & 0x7f00) == 0x5000)
		reg_write(offset & 0xff, data);
}

uint8_t M66273::reg_read(unsigned offset)
{
	if (offset & 1)
		return 0xff;

	const unsigned reg = (offset & 0xff) >> 1;
	switch (reg)
	{
	case 0x00: return r1;
	case 0x01: return r2 & R2_MASK;
	case 0x06: return sa1;
	case 0x07: return sa1 >> 8;
	case 0x08: return sa2;
	case 0x09: return sa2 >> 8;
	case 0x0b: return idx;
	case 0x0c: return idx >> 8;
	case 0x0d:
	{
		const uint8_t data = idx < M66273_VRAM_SIZE ? vram[idx] : 0xff;
		idx = (idx + 1) & 0x7fff;
		return data;
	}
	default:
		if (reg >= 0x10 && reg < 0x50)
			return pattern[reg - 0x10];
		return 0xff;
	}
}

void M66273::reg_write(unsigned offset, uint8_t data)
{
	if (offset & 1)
		return;

	const unsigned reg = (offset & 0xff) >> 1;
	switch (reg)
	{
	case 0x00:
	{
		const uint8_t old = r1;
		if (data & R1_RESET)
		{
			reset_registers(this);
			r1 = R1_RESET;
		}
		else
			r1 = data;
		if ((old ^ r1) & R1_LCDE)
			set_lcdenb(this, r1 & R1_LCDE);
		update_timing(this);
		break;
	}
	case 0x01: r2 = data & R2_MASK; update_timing(this); break;
	case 0x02: cr = data; update_timing(this); break;
	case 0x03: lpw = data; update_timing(this); break;
	case 0x04: csw = data; update_timing(this); break;
	case 0x05: slt = data; update_timing(this); break;
	case 0x06: sa1l = data; break;
	case 0x07: sa1 = (((data & 0x7f) << 8) | sa1l) & 0x7ffe; break;
	case 0x08: sa2l = data; break;
	case 0x09: sa2 = (((data & 0x7f) << 8) | sa2l) & 0x7ffe; break;
	case 0x0a: mt = data; break;
	case 0x0b: idx = (idx & 0x7f00) | data; break;
	case 0x0c: idx = (idx & 0x00ff) | ((data & 0x7f) << 8); break;
	case 0x0d:
		if (idx < M66273_VRAM_SIZE)
			vram[idx] = data;
		idx = (idx + 1) & 0x7fff;
		break;
	default:
		/* the pattern table takes nothing while the display is on */
		if (reg >= 0x10 && reg < 0x50 && !(r1 & R1_DISP))
			pattern[reg - 0x10] = data;
		break;
	}
	generation++;
}

/* ---------------------------------------------------------------- the display */

core::Size M66273::size() const
{
	return { int(cr * ((r2 & R2_GRAY) ? 4u : 8u)), int(lines(this) * ((r2 & R2_DUAL) ? 2u : 1u)) };
}

static uint8_t shade(int level)
{
	return 255 * level / (M66273_LEVELS - 1);
}

void M66273::render(uint8_t *frame, size_t stride, unsigned width, unsigned height) const
{
	const bool rev = r1 & R1_REV;
	const uint8_t blank = shade(rev ? M66273_LEVELS - 1 : 0);
	if (!displaying(this) || !cr)
	{
		for (unsigned y = 0; y < height; y++)
			memset(frame + y * stride, blank, width);
		return;
	}

	/* each intermediate level's duty at each dot of the 4 x 4 matrix, over its sixteen frames */
	uint8_t duty[2][4][4];
	for (int table = 0; table < 2; table++)
		for (int line = 0; line < 4; line++)
			for (int dot = 0; dot < 4; dot++)
			{
				int count = 0;
				for (int f = 0; f < 16; f++)
					count += (pattern[table * 32 + f * 2 + (line >> 1)] >> ((line & 1) * 4 + 3 - dot)) & 1;
				duty[table][line][dot] = count;
			}

	uint8_t levels[M66273_LEVELS];
	for (int l = 0; l < M66273_LEVELS; l++)
		levels[l] = shade(rev ? M66273_LEVELS - 1 - l : l);

	const bool gray = r2 & R2_GRAY;
	const bool dual = r2 & R2_DUAL;
	const unsigned swap = (r2 & R2_SWAP) ? 1 : 0;
	const unsigned n = lines(this);
	const unsigned screen_height = n * (dual ? 2 : 1);

	for (unsigned y = 0; y < height; y++)
	{
		uint8_t *dest = frame + y * stride;
		if (y >= screen_height)
		{
			memset(dest, blank, width);
			continue;
		}
		const bool second = dual && y >= n;
		const unsigned row = second ? y - n : y;
		const unsigned base = !dual ? 0 : second ? SCREEN2_BASE : 0;
		const unsigned size = !dual ? M66273_VRAM_SIZE : second ? M66273_VRAM_SIZE - SCREEN2_BASE : SCREEN2_BASE;
		const unsigned start = ((second ? sa2 : sa1) - base) + row * cr;

		for (unsigned x = 0; x < width; x++)
		{
			const unsigned ch = gray ? x >> 2 : x >> 3;
			if (ch >= cr)
			{
				dest[x] = blank;
				continue;
			}
			const uint8_t byte = vram[base + (((start + ch) % size) ^ swap)];
			int level;
			if (gray)
			{
				const int c = (byte >> (6 - 2 * (x & 3))) & 3;
				level = c == 0 ? 0 : c == 3 ? M66273_LEVELS - 1 : duty[c - 1][row & 3][x & 3];
			}
			else
				level = (byte >> (7 - (x & 7))) & 1 ? M66273_LEVELS - 1 : 0;
			dest[x] = levels[level];
		}
	}
}

/* ---------------------------------------------------------------- the state */

void M66273::state(StateRegistry *reg)
{
	reg->array(1, vram);
	reg->array(2, pattern);
	reg->var(3, r1);
	reg->var(4, r2);
	reg->var(5, cr);
	reg->var(6, lpw);
	reg->var(7, csw);
	reg->var(8, slt);
	reg->var(9, sa1);
	reg->var(10, sa2);
	reg->var(11, sa1l);
	reg->var(12, sa2l);
	reg->var(13, mt);
	reg->var(14, idx);
	reg->flag(15, cse);
	reg->flag(16, lcdenb);
	reg->var(17, timer);
	reg->var(18, generation);
}
}
