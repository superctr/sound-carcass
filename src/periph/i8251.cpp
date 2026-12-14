#include <type_traits>
#include "periph/i8251.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<I8251> && std::is_trivially_copyable_v<I8251>, "the chip is plain data");
using namespace scemu::core;


void I8251::reset()
{
	next = I8251::Next::MODE;
	mode = 0;
	command = 0;
	status = I8251_TXEMPTY | I8251_TXRDY;
	rx_data = 0;
}

uint8_t I8251::read(int cd)
{
	if (cd)
		return status;
	status &= ~I8251_RXRDY;
	return rx_data;
}

/* a mode with no baud rate factor is synchronous and takes one or two sync characters after it */
static void write_mode(I8251 *u, uint8_t data)
{
	u->mode = data;
	if (data & 0x03)
		u->next = I8251::Next::COMMAND;
	else
		u->next = (data & 0x80) ? I8251::Next::SYNC2 : I8251::Next::SYNC1;
}

static void write_command(I8251 *u, uint8_t data)
{
	u->command = data;
	if (data & 0x10)
		u->status &= (uint8_t)~(I8251_PE | I8251_OE | I8251_FE);
	if (data & 0x40)
		u->next = I8251::Next::MODE;
}

void I8251::write(int cd, uint8_t data)
{
	if (!cd)
		return;
	switch (next)
	{
	case I8251::Next::MODE:
		write_mode(this, data);
		break;
	case I8251::Next::SYNC1:
		next = I8251::Next::SYNC2;
		break;
	case I8251::Next::SYNC2:
		next = I8251::Next::COMMAND;
		break;
	case I8251::Next::COMMAND:
		write_command(this, data);
		break;
	}
}

void I8251::receive(uint8_t byte)
{
	if (!(command & 0x04))
		return;
	if (status & I8251_RXRDY)
		status |= I8251_OE;
	rx_data = byte;
	status |= I8251_RXRDY;
}

bool I8251::rxrdy() const
{
	return (status & I8251_RXRDY) != 0;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	const I8251 *u = static_cast<const I8251 *>(user);
	return u->next <= I8251::Next::COMMAND;
}

void I8251::state(StateRegistry *reg)
{
	reg->var(1, next);
	reg->var(2, mode);
	reg->var(3, command);
	reg->var(4, status);
	reg->var(5, rx_data);
	reg->after_load(state_restored, this);
}
}
