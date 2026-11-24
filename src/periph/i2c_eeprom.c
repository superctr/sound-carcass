#include <string.h>
#include "periph/i2c_eeprom.h"
#include "core/state.h"

enum
{
	STATE_IDLE,
	STATE_DEVSEL,
	STATE_ADDRESS,
	STATE_DATAIN,
	STATE_READSELACK,
	STATE_DATAOUT,
	STATE_RESET
};

#define SLAVE_ADDRESS 0xa0

void i2c_eeprom_init(i2c_eeprom_t *e, unsigned size, unsigned page_size)
{
	memset(e, 0, sizeof(*e));
	e->size = (uint16_t)(size > I2C_EEPROM_MAX_SIZE ? I2C_EEPROM_MAX_SIZE : size);
	e->page_size = (uint8_t)(page_size > I2C_EEPROM_MAX_PAGE ? I2C_EEPROM_MAX_PAGE : page_size);
	memset(e->data, 0xff, sizeof(e->data));
	e->sdar = 1;
	e->state = STATE_IDLE;
}

void i2c_eeprom_set_pins(i2c_eeprom_t *e, unsigned pins)
{
	e->device = (uint8_t)((pins & 7) << 1);
}

static unsigned address_mask(const i2c_eeprom_t *e)
{
	return e->size - 1u;
}

static unsigned data_offset(const i2c_eeprom_t *e)
{
	return e->byteaddr & address_mask(e);
}

static bool selected(const i2c_eeprom_t *e)
{
	const unsigned device = SLAVE_ADDRESS | e->device;
	const unsigned mask = 0xfe & ~(address_mask(e) >> 7);
	return (e->devsel & mask) == (device & mask);
}

static void commit_page(i2c_eeprom_t *e)
{
	const unsigned base = data_offset(e);
	const unsigned root = base & ~(e->page_size - 1u);
	for (unsigned i = 0; i < e->page_written; i++)
		e->data[root | ((base + i) & (e->page_size - 1u))] = e->page[i];
	e->page_written = 0;
	e->written = true;
}

void i2c_eeprom_write_sda(i2c_eeprom_t *e, int state)
{
	state &= 1;
	if (e->sdaw == state)
		return;
	e->sdaw = (uint8_t)state;

	/* a change of SDA with SCL high is a start or a stop, unless the memory holds the line low */
	if (!e->scl || !e->sdar)
		return;
	if (e->sdaw)
	{
		if (e->page_written)
			commit_page(e);
		e->state = STATE_IDLE;
	}
	else
	{
		e->state = STATE_DEVSEL;
		e->bits = 0;
	}
}

static void byte_in(i2c_eeprom_t *e)
{
	switch (e->state)
	{
	case STATE_DEVSEL:
		e->devsel = e->shift;
		if (e->devsel == 0)
			e->state = STATE_RESET;
		else if (!selected(e))
			e->state = STATE_IDLE;
		else if (!(e->devsel & 1))
			e->state = STATE_ADDRESS;
		else
			e->state = STATE_READSELACK;
		break;

	case STATE_ADDRESS:
		e->byteaddr = (uint16_t)(e->shift | (((e->devsel & 0xfe) << 7) & address_mask(e)));
		e->page_offset = 0;
		e->page_written = 0;
		e->state = STATE_DATAIN;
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

	if (e->state != STATE_IDLE)
		e->sdar = 0;
}

void i2c_eeprom_write_scl(i2c_eeprom_t *e, int state)
{
	state &= 1;
	if (e->scl == state)
		return;
	e->scl = (uint8_t)state;

	switch (e->state)
	{
	case STATE_DEVSEL:
	case STATE_ADDRESS:
	case STATE_DATAIN:
		if (e->bits < 8)
		{
			if (e->scl)
			{
				e->shift = (uint8_t)((e->shift << 1) | e->sdaw);
				e->bits++;
			}
		}
		else if (e->scl)
			e->bits++;
		else if (e->bits == 8)
			byte_in(e);
		else
		{
			/* the acknowledge clock is over */
			e->bits = 0;
			e->sdar = 1;
		}
		break;

	case STATE_READSELACK:
		e->bits = 0;
		e->state = STATE_DATAOUT;
		break;

	case STATE_DATAOUT:
		if (e->bits < 8)
		{
			if (e->scl)
				e->bits++;
			else
			{
				if (e->bits == 0)
				{
					e->shift = e->data[data_offset(e)];
					e->byteaddr++;
				}
				e->sdar = (e->shift >> 7) & 1;
				e->shift = (uint8_t)(e->shift << 1);
			}
		}
		else if (e->scl)
		{
			/* the master's acknowledge: a high one ends the read */
			if (e->sdaw)
				e->state = STATE_IDLE;
			e->bits = 0;
		}
		else
			e->sdar = 1;
		break;

	case STATE_RESET:
		if (e->scl)
		{
			if (e->bits > 8)
			{
				e->state = STATE_IDLE;
				e->sdar = 1;
			}
			e->bits++;
		}
		break;

	default:
		break;
	}
}

int i2c_eeprom_read_sda(const i2c_eeprom_t *e)
{
	return e->state == STATE_IDLE ? e->sdaw : e->sdar;
}

/* ---------------------------------------------------------------- the state */

void i2c_eeprom_state(i2c_eeprom_t *e, state_registry_t *reg)
{
	state_array(reg, 1, e->data);
	state_array(reg, 2, e->page);
	state_var(reg, 3, e->scl);
	state_var(reg, 4, e->sdaw);
	state_var(reg, 5, e->sdar);
	state_var(reg, 6, e->state);
	state_var(reg, 7, e->bits);
	state_var(reg, 8, e->shift);
	state_var(reg, 9, e->devsel);
	state_var(reg, 10, e->byteaddr);
	state_var(reg, 11, e->page_offset);
	state_var(reg, 12, e->page_written);
}
