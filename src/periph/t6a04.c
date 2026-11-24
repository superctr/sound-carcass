#include <string.h>
#include "periph/t6a04.h"

void t6a04_reset(t6a04_t *c)
{
	memset(c, 0, sizeof(*c));
	c->word8 = true;
	c->counter = 1;
	c->changed = true;
}

void t6a04_command(t6a04_t *c, uint8_t byte)
{
	if (byte >= 0xc0)
		c->contrast = byte & 0x3f;
	else if (byte >= 0x80)
		c->x = byte & 0x3f;
	else if (byte >= 0x40)
	{
		c->z = byte & 0x3f;
		c->changed = true;
	}
	else if (byte >= 0x20)
		c->y = byte & 0x1f;
	else if (byte >= 0x10 && byte <= 0x13)
		c->opa1 = byte & 3;
	else if (byte >= 0x08 && byte <= 0x0b)
		c->opa2 = byte & 3;
	else if (byte >= 0x04 && byte <= 0x07)
		c->counter = byte & 3;
	else if (byte == 0x02 || byte == 0x03)
	{
		c->display_on = byte & 1;
		c->changed = true;
	}
	else if (byte <= 0x01)
		c->word8 = byte & 1;
}

void t6a04_data(t6a04_t *c, uint8_t byte)
{
	if (c->memory[c->x][c->y] != byte)
	{
		c->memory[c->x][c->y] = byte;
		c->changed = true;
	}
	const int step = (c->counter & 1) ? 1 : -1;
	if (c->counter & 2)
		c->y = (uint8_t)((c->y + step) & (T6A04_COLUMNS - 1));
	else
		c->x = (uint8_t)((c->x + step) & (T6A04_LINES - 1));
}

uint8_t t6a04_shown(const t6a04_t *c, int line, int column)
{
	return c->memory[(c->z + line) & (T6A04_LINES - 1)][column & (T6A04_COLUMNS - 1)];
}

void t6a04_state(t6a04_t *c, state_registry_t *reg)
{
	state_block(reg, 1, &c->memory[0][0], sizeof(c->memory));
	state_var(reg, 2, c->x);
	state_var(reg, 3, c->y);
	state_var(reg, 4, c->z);
	state_var(reg, 5, c->counter);
	state_var(reg, 6, c->contrast);
	state_var(reg, 7, c->opa1);
	state_var(reg, 8, c->opa2);
	state_bool(reg, 9, c->word8);
	state_bool(reg, 10, c->display_on);
}
