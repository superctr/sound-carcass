#include <string.h>
#include "periph/msx_mouse.h"
#include "core/state.h"

#define TIMEOUT_US 2000u
#define COUNT_MAX 127

void msx_mouse_init(msx_mouse_t *m, uint32_t clock)
{
	memset(m, 0, sizeof(*m));
	m->clock = clock;
	m->timeout = (uint64_t)clock * TIMEOUT_US / 1000000u;
	msx_mouse_reset(m);
}

void msx_mouse_reset(msx_mouse_t *m)
{
	m->dx = m->dy = 0;
	m->strobe = false;
	m->phase = 3;
	m->x = m->y = 0;
	m->last_edge = 0;
}

void msx_mouse_move(msx_mouse_t *m, int dx, int dy)
{
	m->dx += dx;
	m->dy += dy;
}

void msx_mouse_buttons(msx_mouse_t *m, unsigned buttons)
{
	m->buttons = (uint8_t)(buttons & (MSX_MOUSE_LEFT | MSX_MOUSE_RIGHT));
}

static int32_t take(int32_t *pending)
{
	int32_t n = *pending;
	if (n > COUNT_MAX)
		n = COUNT_MAX;
	if (n < -COUNT_MAX)
		n = -COUNT_MAX;
	*pending -= n;
	return n;
}

void msx_mouse_strobe(msx_mouse_t *m, bool level, uint64_t now)
{
	if (level == m->strobe)
		return;
	m->strobe = level;
	if (now - m->last_edge > m->timeout)
		m->phase = 0;
	else
		m->phase = (uint8_t)((m->phase + 1) & 3);
	m->last_edge = now;
	if (m->phase == 0)
	{
		m->x = (uint8_t)-take(&m->dx);
		m->y = (uint8_t)-take(&m->dy);
	}
}

uint8_t msx_mouse_read(const msx_mouse_t *m)
{
	static const uint8_t SHIFT[4] = { 4, 0, 4, 0 };
	const uint8_t byte = m->phase < 2 ? m->x : m->y;
	const uint8_t nibble = (uint8_t)((byte >> SHIFT[m->phase]) & 0x0f);
	return (uint8_t)(0xc0 | nibble | ((~m->buttons & 3u) << 4));
}

void msx_mouse_state(msx_mouse_t *m, state_registry_t *reg)
{
	state_var(reg, 1, m->dx);
	state_var(reg, 2, m->dy);
	state_var(reg, 3, m->buttons);
	state_bool(reg, 4, m->strobe);
	state_var(reg, 5, m->phase);
	state_var(reg, 6, m->x);
	state_var(reg, 7, m->y);
	state_var(reg, 8, m->last_edge);
}
