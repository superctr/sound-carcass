#include <type_traits>
#include <cstring>
#include "periph/ee93c46.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Ee93c46> && std::is_trivially_copyable_v<Ee93c46>, "the chip is plain data");
using namespace scemu::core;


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

static void compute_times(Ee93c46 *e, unsigned w, unsigned er, unsigned wa, unsigned ea)
{
	e->write_ticks = ticks(e->clock, w);
	e->erase_ticks = ticks(e->clock, er);
	e->wral_ticks = ticks(e->clock, wa);
	e->eral_ticks = ticks(e->clock, ea);
}

void Ee93c46::init(uint32_t rate)
{
	*this = Ee93c46{};
	data.fill(0xffff);
	clock = rate;
	compute_times(this, EE93C46_WRITE_US, EE93C46_ERASE_US, EE93C46_WRAL_US, EE93C46_ERAL_US);
	dout = 1;
}

void Ee93c46::set_times(unsigned write_us, unsigned erase_us, unsigned wral_us, unsigned eral_us)
{
	compute_times(this, write_us, erase_us, wral_us, eral_us);
}

void Ee93c46::reset()
{
	cs = sk = di = 0;
	phase = PHASE_IDLE;
	bits = 0;
	armed = false;
	status = false;
	enabled = false;
	busy_until = 0;
	dout = 1;
}

static void decode(Ee93c46 *e)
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

static void clock_bit(Ee93c46 *e, bool di, uint64_t now)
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
		e->command = e->command << 1 | di;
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
		e->shift = e->shift << 1 | di;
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

static void program(Ee93c46 *e, uint64_t now)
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
		e->data.fill(e->shift);
		duration = e->wral_ticks;
		break;
	default:
		e->data.fill(0xffff);
		duration = e->eral_ticks;
		break;
	}
	e->written = true;
	e->status = true;
	e->busy_until = now + duration;
}

void Ee93c46::write_pins(bool cs_pin, bool sk_pin, bool di_pin, uint64_t now)
{
	bool rising = sk_pin && !sk;
	sk = sk_pin;
	di = di_pin;
	if (!cs_pin)
	{
		if (cs)
		{
			cs = 0;
			program(this, now);
			phase = PHASE_IDLE;
			bits = 0;
			dout = 1;
		}
		return;
	}
	if (!cs)
	{
		cs = 1;
		phase = PHASE_IDLE;
		bits = 0;
		return;
	}
	if (rising)
		clock_bit(this, di_pin, now);
}

bool Ee93c46::data_out(uint64_t now) const
{
	if (!cs)
		return true;
	if (phase == PHASE_IDLE && status)
		return now >= busy_until;
	return dout;
}

void Ee93c46::state(StateRegistry *reg)
{
	reg->array(1, data);
	reg->var(2, busy_until);
	reg->var(3, cs);
	reg->var(4, sk);
	reg->var(5, di);
	reg->var(6, phase);
	reg->var(7, bits);
	reg->var(8, command);
	reg->var(9, addr);
	reg->var(10, op);
	reg->var(11, shift);
	reg->var(12, rdpos);
	reg->var(13, dummy);
	reg->var(14, dout);
	reg->flag(15, enabled);
	reg->flag(16, armed);
	reg->flag(17, status);
}
}
