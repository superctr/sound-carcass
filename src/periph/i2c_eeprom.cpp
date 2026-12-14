#include <type_traits>
#include <cstring>
#include "periph/i2c_eeprom.h"
#include "core/state.h"

namespace scemu::periph
{
using namespace scemu::core;

static_assert(std::is_standard_layout_v<I2cEeprom> && std::is_trivially_copyable_v<I2cEeprom>, "the chip is plain data");


enum
{
	STATE_IDLE,
	STATE_DEVSEL,
	STATE_ADDRESS,
	STATE_DATAIN,
	STATE_READSELACK,
	STATE_DATAOUT,
	STATE_RESET,
	STATE_ADDRESS_LOW
};

/* the parts with two address bytes */
constexpr uint32_t WIDE_FROM = 0x1000u;
/* a state's first items, as the one-byte parts have always saved them */
constexpr uint32_t NARROW_DATA = 0x800u;
constexpr uint32_t NARROW_PAGE = 16u;

constexpr int SLAVE_ADDRESS = 0xa0;

void I2cEeprom::init(unsigned bytes, unsigned page_bytes)
{
	*this = I2cEeprom{};
	size = bytes > I2C_EEPROM_MAX_SIZE ? I2C_EEPROM_MAX_SIZE : bytes;
	page_size = page_bytes > I2C_EEPROM_MAX_PAGE ? I2C_EEPROM_MAX_PAGE : page_bytes;
	data.fill(0xff);
	sdar = 1;
	phase = STATE_IDLE;
}

void I2cEeprom::set_pins(unsigned pins)
{
	device = (pins & 7) << 1;
}

static unsigned address_mask(const I2cEeprom *e)
{
	return e->size - 1u;
}

static unsigned data_offset(const I2cEeprom *e)
{
	return e->byteaddr & address_mask(e);
}

static bool selected(const I2cEeprom *e)
{
	const unsigned device = SLAVE_ADDRESS | e->device;
	const unsigned mask = e->size >= WIDE_FROM ? 0xfe : 0xfe & ~(address_mask(e) >> 7);
	return (e->devsel & mask) == (device & mask);
}

static void commit_page(I2cEeprom *e)
{
	const unsigned base = data_offset(e);
	const unsigned root = base & ~(e->page_size - 1u);
	for (unsigned i = 0; i < e->page_written; i++)
		e->data[root | ((base + i) & (e->page_size - 1u))] = e->page[i];
	e->page_written = 0;
	e->written = true;
}

void I2cEeprom::write_sda(int level)
{
	level &= 1;
	if (sdaw == level)
		return;
	sdaw = level;

	/* a change of SDA with SCL high is a start or a stop, unless the memory holds the line low */
	if (!scl || !sdar)
		return;
	if (sdaw)
	{
		if (page_written)
			commit_page(this);
		phase = STATE_IDLE;
	}
	else
	{
		phase = STATE_DEVSEL;
		bits = 0;
	}
}

static void byte_in(I2cEeprom *e)
{
	switch (e->phase)
	{
	case STATE_DEVSEL:
		e->devsel = e->shift;
		if (e->devsel == 0)
			e->phase = STATE_RESET;
		else if (!selected(e))
			e->phase = STATE_IDLE;
		else if (!(e->devsel & 1))
			e->phase = STATE_ADDRESS;
		else
			e->phase = STATE_READSELACK;
		break;

	case STATE_ADDRESS:
		if (e->size >= WIDE_FROM)
		{
			e->byteaddr = (e->shift << 8) & address_mask(e);
			e->phase = STATE_ADDRESS_LOW;
			break;
		}
		e->byteaddr = e->shift | (((e->devsel & 0xfe) << 7) & address_mask(e));
		e->page_offset = 0;
		e->page_written = 0;
		e->phase = STATE_DATAIN;
		break;

	case STATE_ADDRESS_LOW:
		e->byteaddr = e->byteaddr | e->shift;
		e->page_offset = 0;
		e->page_written = 0;
		e->phase = STATE_DATAIN;
		break;

	case STATE_DATAIN:
		if (e->page_size)
		{
			e->page[e->page_offset] = e->shift;
			if (++e->page_offset == e->page_size)
				e->page_offset = 0;
			if (e->page_written < e->page_size)
				e->page_written++;
		}
		else
		{
			e->data[data_offset(e)] = e->shift;
			e->byteaddr++;
			e->written = true;
		}
		break;
	}

	if (e->phase != STATE_IDLE)
		e->sdar = 0;
}

void I2cEeprom::write_scl(int level)
{
	level &= 1;
	if (scl == level)
		return;
	scl = level;

	switch (phase)
	{
	case STATE_DEVSEL:
	case STATE_ADDRESS:
	case STATE_ADDRESS_LOW:
	case STATE_DATAIN:
		if (bits < 8)
		{
			if (scl)
			{
				shift = (shift << 1) | sdaw;
				bits++;
			}
		}
		else if (scl)
			bits++;
		else if (bits == 8)
			byte_in(this);
		else
		{
			/* the acknowledge clock is over */
			bits = 0;
			sdar = 1;
		}
		break;

	case STATE_READSELACK:
		bits = 0;
		phase = STATE_DATAOUT;
		break;

	case STATE_DATAOUT:
		if (bits < 8)
		{
			if (scl)
				bits++;
			else
			{
				if (bits == 0)
				{
					shift = data[data_offset(this)];
					byteaddr++;
				}
				sdar = (shift >> 7) & 1;
				shift = shift << 1;
			}
		}
		else if (scl)
		{
			/* the master's acknowledge: a high one ends the read */
			if (sdaw)
				phase = STATE_IDLE;
			bits = 0;
		}
		else
			sdar = 1;
		break;

	case STATE_RESET:
		if (scl)
		{
			if (bits > 8)
			{
				phase = STATE_IDLE;
				sdar = 1;
			}
			bits++;
		}
		break;

	default:
		break;
	}
}

int I2cEeprom::read_sda() const
{
	return phase == STATE_IDLE ? sdaw : sdar;
}

/* ---------------------------------------------------------------- the state */

void I2cEeprom::state(StateRegistry *reg)
{
	reg->block(1, data.data(), NARROW_DATA);
	reg->block(2, page.data(), NARROW_PAGE);
	if (size > NARROW_DATA)
		reg->block(13, data.data() + NARROW_DATA, I2C_EEPROM_MAX_SIZE - NARROW_DATA);
	if (page_size > NARROW_PAGE)
		reg->block(14, page.data() + NARROW_PAGE, I2C_EEPROM_MAX_PAGE - NARROW_PAGE);
	reg->var(3, scl);
	reg->var(4, sdaw);
	reg->var(5, sdar);
	reg->var(6, phase);
	reg->var(7, bits);
	reg->var(8, shift);
	reg->var(9, devsel);
	reg->var(10, byteaddr);
	reg->var(11, page_offset);
	reg->var(12, page_written);
}
}
