#include <string.h>
#include "periph/m66273.h"
#include "core/state.h"

#define SCREEN2_BASE 0x2580u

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

static void update_timing(m66273_t *m);

void m66273_init(m66273_t *m, uint32_t clock, m66273_line_fn cse_fn, m66273_line_fn lcdenb_fn, void *user)
{
	memset(m, 0, sizeof(*m));
	m->clock = clock;
	m->cse_fn = cse_fn;
	m->lcdenb_fn = lcdenb_fn;
	m->user = user;
	m66273_reset(m);
}

static void set_lcdenb(m66273_t *m, bool state)
{
	m->lcdenb = state;
	if (m->lcdenb_fn)
		m->lcdenb_fn(m->user, state);
}

static void set_cse(m66273_t *m, bool state)
{
	if (state != m->cse)
	{
		m->cse = state;
		if (m->cse_fn)
			m->cse_fn(m->user, state);
	}
}

static void reset_registers(m66273_t *m)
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

void m66273_reset(m66273_t *m)
{
	reset_registers(m);
	m->generation++;
}

static bool displaying(const m66273_t *m)
{
	return (m->r1 & (R1_RESET | R1_DISP)) == R1_DISP;
}

static unsigned lines(const m66273_t *m)
{
	return m->slt ? 2u * m->slt : 512u;
}

/* ---------------------------------------------------------------- the timing */

/* A line is CR display characters and LPW sync characters, a character one MAINCLK (two in the four-bit binary
 * modes), MAINCLK MPUCLK divided by R1's DIV, and a frame 2 x SLT lines. */

uint32_t m66273_character_clocks(const m66273_t *m)
{
	if (!m->clock)
		return 0;
	unsigned div = (m->r1 & R1_DIV) >> 3;
	if (div > 4)
		div = 4;
	if (m->clock >> div == 0)
		return 0;
	const uint32_t per = (m->r2 & (R2_GRAY | R2_8BIT)) == 0 ? 2 : 1;
	return per << div;
}

uint64_t m66273_frame_clocks(const m66273_t *m)
{
	if (!displaying(m))
		return 0;
	return (uint64_t)m66273_character_clocks(m) * (m->cr + m->lpw) * lines(m);
}

static void update_timing(m66273_t *m)
{
	m->timer = 0;
	const uint32_t character = m66273_character_clocks(m);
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
static void cse_edge(m66273_t *m)
{
	const uint64_t character = m66273_character_clocks(m);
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

void m66273_advance(m66273_t *m, uint64_t clocks)
{
	while (m->timer && clocks >= m->timer)
	{
		clocks -= m->timer;
		cse_edge(m);
	}
	if (m->timer)
		m->timer -= clocks;
}

uint64_t m66273_next_event(const m66273_t *m)
{
	return m->timer ? m->timer : UINT64_MAX;
}

/* ---------------------------------------------------------------- the host interface */

uint8_t m66273_read(m66273_t *m, uint32_t offset)
{
	offset &= 0x7fff;
	if (offset < M66273_VRAM_SIZE)
		return m->vram[offset];
	if ((offset & 0x7f00) == 0x5000)
		return m66273_reg_read(m, offset & 0xff);
	return 0xff;
}

void m66273_write(m66273_t *m, uint32_t offset, uint8_t data)
{
	offset &= 0x7fff;
	if (offset < M66273_VRAM_SIZE)
	{
		m->vram[offset] = data;
		m->generation++;
	}
	else if ((offset & 0x7f00) == 0x5000)
		m66273_reg_write(m, offset & 0xff, data);
}

uint8_t m66273_reg_read(m66273_t *m, unsigned offset)
{
	if (offset & 1)
		return 0xff;

	const unsigned reg = (offset & 0xff) >> 1;
	switch (reg)
	{
	case 0x00: return m->r1;
	case 0x01: return m->r2 & R2_MASK;
	case 0x06: return (uint8_t)m->sa1;
	case 0x07: return (uint8_t)(m->sa1 >> 8);
	case 0x08: return (uint8_t)m->sa2;
	case 0x09: return (uint8_t)(m->sa2 >> 8);
	case 0x0b: return (uint8_t)m->idx;
	case 0x0c: return (uint8_t)(m->idx >> 8);
	case 0x0d:
	{
		const uint8_t data = m->idx < M66273_VRAM_SIZE ? m->vram[m->idx] : 0xff;
		m->idx = (m->idx + 1) & 0x7fff;
		return data;
	}
	default:
		if (reg >= 0x10 && reg < 0x50)
			return m->pattern[reg - 0x10];
		return 0xff;
	}
}

void m66273_reg_write(m66273_t *m, unsigned offset, uint8_t data)
{
	if (offset & 1)
		return;

	const unsigned reg = (offset & 0xff) >> 1;
	switch (reg)
	{
	case 0x00:
	{
		const uint8_t old = m->r1;
		if (data & R1_RESET)
		{
			reset_registers(m);
			m->r1 = R1_RESET;
		}
		else
			m->r1 = data;
		if ((old ^ m->r1) & R1_LCDE)
			set_lcdenb(m, m->r1 & R1_LCDE);
		update_timing(m);
		break;
	}
	case 0x01: m->r2 = data & R2_MASK; update_timing(m); break;
	case 0x02: m->cr = data; update_timing(m); break;
	case 0x03: m->lpw = data; update_timing(m); break;
	case 0x04: m->csw = data; update_timing(m); break;
	case 0x05: m->slt = data; update_timing(m); break;
	case 0x06: m->sa1l = data; break;
	case 0x07: m->sa1 = (uint16_t)((((data & 0x7f) << 8) | m->sa1l) & 0x7ffe); break;
	case 0x08: m->sa2l = data; break;
	case 0x09: m->sa2 = (uint16_t)((((data & 0x7f) << 8) | m->sa2l) & 0x7ffe); break;
	case 0x0a: m->mt = data; break;
	case 0x0b: m->idx = (uint16_t)((m->idx & 0x7f00) | data); break;
	case 0x0c: m->idx = (uint16_t)((m->idx & 0x00ff) | ((data & 0x7f) << 8)); break;
	case 0x0d:
		if (m->idx < M66273_VRAM_SIZE)
			m->vram[m->idx] = data;
		m->idx = (m->idx + 1) & 0x7fff;
		break;
	default:
		/* the pattern table takes nothing while the display is on */
		if (reg >= 0x10 && reg < 0x50 && !(m->r1 & R1_DISP))
			m->pattern[reg - 0x10] = data;
		break;
	}
	m->generation++;
}

/* ---------------------------------------------------------------- the display */

void m66273_size(const m66273_t *m, unsigned *width, unsigned *height)
{
	*width = m->cr * ((m->r2 & R2_GRAY) ? 4u : 8u);
	*height = lines(m) * ((m->r2 & R2_DUAL) ? 2u : 1u);
}

static uint8_t shade(int level)
{
	return (uint8_t)(255 * level / (M66273_LEVELS - 1));
}

void m66273_render(const m66273_t *m, uint8_t *frame, size_t stride, unsigned width, unsigned height)
{
	const bool rev = m->r1 & R1_REV;
	const uint8_t blank = shade(rev ? M66273_LEVELS - 1 : 0);
	if (!displaying(m) || !m->cr)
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
					count += (m->pattern[table * 32 + f * 2 + (line >> 1)] >> ((line & 1) * 4 + 3 - dot)) & 1;
				duty[table][line][dot] = (uint8_t)count;
			}

	uint8_t levels[M66273_LEVELS];
	for (int l = 0; l < M66273_LEVELS; l++)
		levels[l] = shade(rev ? M66273_LEVELS - 1 - l : l);

	const bool gray = m->r2 & R2_GRAY;
	const bool dual = m->r2 & R2_DUAL;
	const unsigned swap = (m->r2 & R2_SWAP) ? 1 : 0;
	const unsigned n = lines(m);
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
		const unsigned start = ((second ? m->sa2 : m->sa1) - base) + row * m->cr;

		for (unsigned x = 0; x < width; x++)
		{
			const unsigned ch = gray ? x >> 2 : x >> 3;
			if (ch >= m->cr)
			{
				dest[x] = blank;
				continue;
			}
			const uint8_t byte = m->vram[base + (((start + ch) % size) ^ swap)];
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

void m66273_state(m66273_t *m, state_registry_t *reg)
{
	state_array(reg, 1, m->vram);
	state_array(reg, 2, m->pattern);
	state_var(reg, 3, m->r1);
	state_var(reg, 4, m->r2);
	state_var(reg, 5, m->cr);
	state_var(reg, 6, m->lpw);
	state_var(reg, 7, m->csw);
	state_var(reg, 8, m->slt);
	state_var(reg, 9, m->sa1);
	state_var(reg, 10, m->sa2);
	state_var(reg, 11, m->sa1l);
	state_var(reg, 12, m->sa2l);
	state_var(reg, 13, m->mt);
	state_var(reg, 14, m->idx);
	state_bool(reg, 15, m->cse);
	state_bool(reg, 16, m->lcdenb);
	state_var(reg, 17, m->timer);
	state_var(reg, 18, m->generation);
}
