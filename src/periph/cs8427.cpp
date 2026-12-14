#include <cstring>
#include <type_traits>
#include "periph/cs8427.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int CHIP_WRITE = 0x20;
constexpr int CHIP_READ = 0x21;
constexpr int MAP_INCR = 0x80;
constexpr int REG_CONTROL1 = 0x01;
constexpr int REG_DATA_FLOW = 0x03;
constexpr int REG_CLOCK = 0x04;
constexpr int REG_RX_CS = 0x0f;
constexpr int REG_RX_ERROR = 0x10;
constexpr int REG_RX_MASK = 0x11;
constexpr int MUTESAO = 0x20;
constexpr int SPD_MASK = 0x06;
constexpr int SPD_SERIAL_IN = 0x02;
constexpr int RUN = 0x40;
constexpr int RXD_MASK = 0x03;
constexpr int RXD_AES3 = 0x01;
constexpr int UNLOCK = 0x10;
constexpr int RX_CS_UNUSED = 0x03;

using namespace scemu::core;

static_assert(std::is_standard_layout_v<Cs8427> && std::is_trivially_copyable_v<Cs8427>, "the chip is plain data");


void Cs8427::reset()
{
	const bool lock = locked;
	*this = Cs8427{};
	locked = lock;
	map = 1;
	regs[REG_DATA_FLOW] = 0x0c;
}

static uint8_t reg_read(const Cs8427 *c, uint8_t at)
{
	const unsigned r = at & (CS8427_REGISTERS - 1);
	if (r == REG_RX_ERROR)
		return !c->locked ? (uint8_t)(c->regs[REG_RX_MASK] & UNLOCK) : 0;
	if (r == REG_RX_CS)
		return RX_CS_UNUSED;
	return c->regs[r];
}

static void map_next(Cs8427 *c)
{
	if (c->map & MAP_INCR)
		c->map = MAP_INCR | ((c->map + 1) & (CS8427_REGISTERS - 1));
}

static void byte_in(Cs8427 *c, uint8_t byte)
{
	if (c->bytes == 0)
	{
		c->ignore = byte != CHIP_WRITE && byte != CHIP_READ;
		c->reading = byte == CHIP_READ;
		if (c->reading)
		{
			c->out = reg_read(c, c->map);
			c->out_bits = 0;
		}
	}
	else if (c->ignore || c->reading)
		;
	else if (c->bytes == 1)
		c->map = byte;
	else
	{
		c->regs[c->map & (CS8427_REGISTERS - 1)] = byte;
		map_next(c);
	}
	if (c->bytes < 255)
		c->bytes++;
}

void Cs8427::pins(bool cs, bool cclk, bool cdin)
{
	const bool chosen = !cs;
	if (chosen && !selected)
	{
		shift = bits = bytes = 0;
		reading = false;
	}
	if (!chosen)
		cdout = false;
	if (chosen && cclk && !clock)
	{
		shift = shift << 1 | cdin;
		if (++bits == 8)
		{
			byte_in(this, shift);
			bits = 0;
		}
	}
	else if (chosen && !cclk && clock && reading && bytes >= 1)
	{
		if (out_bits == 8)
		{
			map_next(this);
			out = reg_read(this, map);
			out_bits = 0;
		}
		cdout = out >> (7 - out_bits) & 1;
		out_bits++;
	}
	selected = chosen;
	clock = cclk;
}

bool Cs8427::cdout_level() const { return cdout; }

void Cs8427::set_lock(bool lock) { locked = lock; }

bool Cs8427::receiver_out() const
{
	return (regs[REG_CLOCK] & RUN) && (regs[REG_CLOCK] & RXD_MASK) == RXD_AES3
		&& (regs[REG_DATA_FLOW] & SPD_MASK) != SPD_SERIAL_IN && !(regs[REG_CONTROL1] & MUTESAO);
}

void Cs8427::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->var(2, map);
	reg->var(3, shift);
	reg->var(4, bits);
	reg->var(5, bytes);
	reg->flag(6, selected);
	reg->flag(7, clock);
	reg->flag(8, ignore);
	reg->flag(9, reading);
	reg->flag(10, cdout);
	reg->var(11, out);
	reg->var(12, out_bits);
}
}
