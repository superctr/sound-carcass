#include "periph/i8255.h"
#include "core/state.h"

namespace scemu::periph
{

namespace
{

constexpr uint8_t MODE_SET = 0x80;
constexpr uint8_t A_INPUT = 0x10;
constexpr uint8_t C_UPPER_INPUT = 0x08;
constexpr uint8_t B_INPUT = 0x02;
constexpr uint8_t C_LOWER_INPUT = 0x01;
constexpr uint8_t RESET_MODE = 0x9b;
constexpr uint8_t FLOATING = 0xff;

}

void I8255::init(const Pins &pins)
{
	*this = I8255{};
	pins_ = pins;
}

bool I8255::input(int port) const
{
	return (control & (port == PORT_A ? A_INPUT : B_INPUT)) != 0;
}

void I8255::reset()
{
	set_mode(RESET_MODE);
}

void I8255::set_mode(uint8_t data)
{
	control = data;
	output = {};
	for (int port = PORT_A; port <= PORT_B; port++)
		pins_.out(pins_.user, port, input(port) ? FLOATING : output[port]);
	output_c();
}

void I8255::output_c()
{
	const uint8_t upper = control & C_UPPER_INPUT ? FLOATING & 0xf0 : output[PORT_C] & 0xf0;
	const uint8_t lower = control & C_LOWER_INPUT ? FLOATING & 0x0f : output[PORT_C] & 0x0f;
	pins_.out(pins_.user, PORT_C, (uint8_t)(upper | lower));
}

uint8_t I8255::read(int offset)
{
	switch (offset & 3)
	{
	case PORT_A:
	case PORT_B:
		return input(offset & 3) ? pins_.in(pins_.user, offset & 3) : output[offset & 3];
	case PORT_C:
	{
		const uint8_t in = (uint8_t)((control & C_UPPER_INPUT ? 0xf0 : 0) | (control & C_LOWER_INPUT ? 0x0f : 0));
		return (uint8_t)((output[PORT_C] & ~in) | (in ? pins_.in(pins_.user, PORT_C) & in : 0));
	}
	default:
		return control;
	}
}

void I8255::write(int offset, uint8_t data)
{
	switch (offset & 3)
	{
	case PORT_A:
	case PORT_B:
		if (!input(offset & 3))
		{
			output[offset & 3] = data;
			pins_.out(pins_.user, offset & 3, data);
		}
		break;
	case PORT_C:
		output[PORT_C] = data;
		output_c();
		break;
	default:
		if (data & MODE_SET)
			set_mode(data);
		else
		{
			const uint8_t bit = (uint8_t)(1u << ((data >> 1) & 7));
			output[PORT_C] = (uint8_t)(data & 1 ? output[PORT_C] | bit : output[PORT_C] & ~bit);
			output_c();
		}
		break;
	}
}

void I8255::state(core::StateRegistry *reg)
{
	reg->var(1, control);
	reg->array(2, output);
}

}
