#include <type_traits>
#include <cstring>
#include "periph/msx_mouse.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr uint32_t TIMEOUT_US = 2000u;
constexpr int COUNT_MAX = 127;

using namespace scemu::core;

static_assert(std::is_standard_layout_v<MsxMouse> && std::is_trivially_copyable_v<MsxMouse>, "the chip is plain data");

void MsxMouse::init(uint32_t hz)
{
	*this = MsxMouse{};
	clock = hz;
	timeout = (uint64_t)hz * TIMEOUT_US / 1000000u;
	reset();
}

void MsxMouse::reset()
{
	dx = dy = 0;
	strobe = false;
	phase = 3;
	x = y = 0;
	last_edge = 0;
}

void MsxMouse::move(int right, int down)
{
	dx += right;
	dy += down;
}

void MsxMouse::set_buttons(unsigned held)
{
	buttons = held & (MSX_MOUSE_LEFT | MSX_MOUSE_RIGHT);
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

void MsxMouse::write_strobe(bool level, uint64_t now)
{
	if (level == strobe)
		return;
	strobe = level;
	if (now - last_edge > timeout)
		phase = 0;
	else
		phase = (phase + 1) & 3;
	last_edge = now;
	if (phase == 0)
	{
		x = -take(&dx);
		y = -take(&dy);
	}
}

uint8_t MsxMouse::read() const
{
	static const uint8_t SHIFT[4] = { 4, 0, 4, 0 };
	const uint8_t byte = phase < 2 ? x : y;
	const uint8_t nibble = (byte >> SHIFT[phase]) & 0x0f;
	return 0xc0 | nibble | ((~buttons & 3u) << 4);
}

void MsxMouse::state(StateRegistry *reg)
{
	reg->var(1, dx);
	reg->var(2, dy);
	reg->var(3, buttons);
	reg->flag(4, strobe);
	reg->var(5, phase);
	reg->var(6, x);
	reg->var(7, y);
	reg->var(8, last_edge);
}
}
