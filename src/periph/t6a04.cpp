#include <type_traits>
#include <cstring>
#include "periph/t6a04.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<T6a04> && std::is_trivially_copyable_v<T6a04>, "the chip is plain data");
using namespace scemu::core;


void T6a04::reset()
{
	*this = T6a04{};
	word8 = true;
	counter = 1;
	changed = true;
}

void T6a04::command(uint8_t byte)
{
	if (byte >= 0xc0)
		contrast = byte & 0x3f;
	else if (byte >= 0x80)
		x = byte & 0x3f;
	else if (byte >= 0x40)
	{
		z = byte & 0x3f;
		changed = true;
	}
	else if (byte >= 0x20)
		y = byte & 0x1f;
	else if (byte >= 0x10 && byte <= 0x13)
		opa1 = byte & 3;
	else if (byte >= 0x08 && byte <= 0x0b)
		opa2 = byte & 3;
	else if (byte >= 0x04 && byte <= 0x07)
		counter = byte & 3;
	else if (byte == 0x02 || byte == 0x03)
	{
		display_on = byte & 1;
		changed = true;
	}
	else if (byte <= 0x01)
		word8 = byte & 1;
}

void T6a04::data(uint8_t byte)
{
	if (memory[x][y] != byte)
	{
		memory[x][y] = byte;
		changed = true;
	}
	const int step = (counter & 1) ? 1 : -1;
	if (counter & 2)
		y = (y + step) & (T6A04_COLUMNS - 1);
	else
		x = (x + step) & (T6A04_LINES - 1);
}

uint8_t T6a04::shown(int line, int column) const
{
	return memory[(z + line) & (T6A04_LINES - 1)][column & (T6A04_COLUMNS - 1)];
}

void T6a04::state(StateRegistry *reg)
{
	reg->block(1, &memory[0][0], sizeof(memory));
	reg->var(2, x);
	reg->var(3, y);
	reg->var(4, z);
	reg->var(5, counter);
	reg->var(6, contrast);
	reg->var(7, opa1);
	reg->var(8, opa2);
	reg->flag(9, word8);
	reg->flag(10, display_on);
}
}
