#include <string.h>
#include "periph/ee93c46.h"
#include "core/state.h"

enum
{
	PHASE_IDLE,
	PHASE_COMMAND,
	PHASE_READ,
	PHASE_DATA,
	PHASE_DONE
};

enum
{
	OP_WRITE,
	OP_ERASE,
	OP_WRAL,
	OP_ERAL
};

static uint64_t ticks(uint32_t clock, unsigned us)
{
	return ((uint64_t)us * clock + 999999u) / 1000000u;
}

static void compute_times(ee93c46_t *e, unsigned w, unsigned er, unsigned wa, unsigned ea)
{
	e->write_ticks = ticks(e->clock, w);
	e->erase_ticks = ticks(e->clock, er);
	e->wral_ticks = ticks(e->clock, wa);
	e->eral_ticks = ticks(e->clock, ea);
}

void ee93c46_init(ee93c46_t *e, uint32_t clock)
{
	memset(e, 0, sizeof(*e));
	memset(e->data, 0xff, sizeof(e->data));
	e->clock = clock;
	compute_times(e, EE93C46_WRITE_US, EE93C46_ERASE_US, EE93C46_WRAL_US, EE93C46_ERAL_US);
	e->dout = 1;
}

void ee93c46_set_times(ee93c46_t *e, unsigned write_us, unsigned erase_us, unsigned wral_us, unsigned eral_us)
{
	compute_times(e, write_us, erase_us, wral_us, eral_us);
}

void ee93c46_reset(ee93c46_t *e)
{
	e->cs = e->sk = e->di = 0;
	e->phase = PHASE_IDLE;
	e->bits = 0;
	e->armed = false;
	e->status = false;
	e->enabled = false;
	e->busy_until = 0;
	e->dout = 1;
}

static void decode(ee93c46_t *e)
{
	e->op = e->command >> 6 & 3;
	e->addr = e->command & 0x3f;
	e->bits = 0;
	e->shift = 0;
	switch (e->command >> 6 & 3)
	{
	case 2:
		e->phase = PHASE_READ;
		e->dummy = 1;
		e->dout = 0;
		e->rdpos = 0;
		break;
	case 1:
		e->op = OP_WRITE;
		e->phase = PHASE_DATA;
		break;
	case 3:
		e->op = OP_ERASE;
		e->phase = PHASE_DONE;
		e->armed = true;
		break;
	default:
		switch (e->addr >> 4)
		{
		case 3:
			e->enabled = true;
			e->phase = PHASE_DONE;
			break;
		case 0:
			e->enabled = false;
			e->phase = PHASE_DONE;
			break;
		case 1:
			e->op = OP_WRAL;
			e->phase = PHASE_DATA;
			break;
		default:
			e->op = OP_ERAL;
			e->phase = PHASE_DONE;
			e->armed = true;
			break;
		}
		break;
	}
}

static void clock_bit(ee93c46_t *e, bool di, uint64_t now)
{
	switch (e->phase)
	{
	case PHASE_IDLE:
		if (!di)
			break;
		if (e->status && now < e->busy_until)
			break;
		e->status = false;
		e->phase = PHASE_COMMAND;
		e->bits = 0;
		e->command = 0;
		e->dout = 1;
		break;
	case PHASE_COMMAND:
		e->command = (uint8_t)(e->command << 1 | di);
		if (++e->bits == 8)
			decode(e);
		break;
	case PHASE_READ:
		if (e->dummy)
			e->dummy = 0;
		else if (e->rdpos == 16)
		{
			e->addr = (e->addr + 1) & 0x3f;
			e->rdpos = 0;
		}
		e->dout = e->data[e->addr] >> (15 - e->rdpos) & 1;
		e->rdpos++;
		break;
	case PHASE_DATA:
		e->shift = (uint16_t)(e->shift << 1 | di);
		if (++e->bits == 16)
		{
			e->phase = PHASE_DONE;
			e->armed = true;
		}
		break;
	default:
		break;
	}
}

static void program(ee93c46_t *e, uint64_t now)
{
	if (!e->armed)
		return;
	e->armed = false;
	if (!e->enabled)
		return;
	uint64_t duration = 0;
	switch (e->op)
	{
	case OP_WRITE:
		e->data[e->addr] = e->shift;
		duration = e->write_ticks;
		break;
	case OP_ERASE:
		e->data[e->addr] = 0xffff;
		duration = e->erase_ticks;
		break;
	case OP_WRAL:
		for (unsigned i = 0; i < EE93C46_WORDS; i++)
			e->data[i] = e->shift;
		duration = e->wral_ticks;
		break;
	default:
		for (unsigned i = 0; i < EE93C46_WORDS; i++)
			e->data[i] = 0xffff;
		duration = e->eral_ticks;
		break;
	}
	e->written = true;
	e->status = true;
	e->busy_until = now + duration;
}

void ee93c46_write_pins(ee93c46_t *e, bool cs, bool sk, bool di, uint64_t now)
{
	bool rising = sk && !e->sk;
	e->sk = sk;
	e->di = di;
	if (!cs)
	{
		if (e->cs)
		{
			e->cs = 0;
			program(e, now);
			e->phase = PHASE_IDLE;
			e->bits = 0;
			e->dout = 1;
		}
		return;
	}
	if (!e->cs)
	{
		e->cs = 1;
		e->phase = PHASE_IDLE;
		e->bits = 0;
		return;
	}
	if (rising)
		clock_bit(e, di, now);
}

bool ee93c46_do(const ee93c46_t *e, uint64_t now)
{
	if (!e->cs)
		return true;
	if (e->phase == PHASE_IDLE && e->status)
		return now >= e->busy_until;
	return e->dout;
}

void ee93c46_state(ee93c46_t *e, state_registry_t *reg)
{
	state_array(reg, 1, e->data);
	state_var(reg, 2, e->busy_until);
	state_var(reg, 3, e->cs);
	state_var(reg, 4, e->sk);
	state_var(reg, 5, e->di);
	state_var(reg, 6, e->phase);
	state_var(reg, 7, e->bits);
	state_var(reg, 8, e->command);
	state_var(reg, 9, e->addr);
	state_var(reg, 10, e->op);
	state_var(reg, 11, e->shift);
	state_var(reg, 12, e->rdpos);
	state_var(reg, 13, e->dummy);
	state_var(reg, 14, e->dout);
	state_bool(reg, 15, e->enabled);
	state_bool(reg, 16, e->armed);
	state_bool(reg, 17, e->status);
}
