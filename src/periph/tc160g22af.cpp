#include <algorithm>
#include <type_traits>
#include "periph/tc160g22af.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Tc160g22af> && std::is_trivially_copyable_v<Tc160g22af>, "the chip is plain data");
using namespace scemu::core;
using namespace scemu::cpu;

constexpr int ENABLE_LOW = 0x3e;
constexpr int ENABLE_HIGH = 0x3f;
constexpr int SOURCE = 0x40;
constexpr int ENCODER = 0x42;
constexpr int KEY = 0x43;

constexpr int FIRST_TIMER = 7;
constexpr uint32_t TIMER_MS[TC160G22AF_TIMERS] = { 512, 256, 20, 10, 1 };
constexpr uint32_t SCAN_MS = 1;

static uint8_t level(const Tc160g22af *ga, int row)
{
	return ga->keys[row] ^ ga->pulled_low;
}

static void present(Tc160g22af *ga, Sh2 *cpu)
{
	const uint16_t enabled = ga->requests & (uint16_t)(ga->regs[ENABLE_LOW] | (ga->regs[ENABLE_HIGH] << 8));
	if (ga->presented || !enabled)
		return;
	ga->source = 0;
	while (!((enabled >> ga->source) & 1))
		ga->source++;
	ga->presented = true;
	cpu->set_irq(ga->irq, true);
}

static void take(Tc160g22af *ga, Sh2 *cpu)
{
	ga->requests &= (uint16_t)~(1u << ga->source);
	ga->presented = false;
	cpu->set_irq(ga->irq, false);
	present(ga, cpu);
}

/* a data register read: the source taken if it is the one presented, else only its request */
static void take_source(Tc160g22af *ga, Sh2 *cpu, int source)
{
	if (ga->presented && ga->source == source)
		take(ga, cpu);
	else
		ga->requests &= (uint16_t)~(1u << source);
}

static void deliver_key(Tc160g22af *ga, Sh2 *cpu)
{
	if (ga->key_waiting || ga->head == ga->tail)
		return;
	ga->key = ga->fifo[ga->head];
	ga->head = (ga->head + 1) % TC160G22AF_FIFO;
	ga->key_waiting = true;
	ga->raise(cpu, TC160G22AF_SOURCE_KEY);
}

static void scan(Tc160g22af *ga, Sh2 *cpu)
{
	if (ga->dial)
	{
		ga->delta += ga->dial;
		ga->dial = 0;
		ga->raise(cpu, TC160G22AF_SOURCE_ENCODER);
	}
	for (int row = 0; row < TC160G22AF_ROWS; row++)
	{
		const uint8_t now = level(ga, row);
		const uint8_t changed = now ^ ga->seen[row];
		ga->seen[row] = now;
		for (int column = 0; column < 8; column++)
		{
			if (!((changed >> column) & 1))
				continue;
			const uint8_t next = (ga->tail + 1) % TC160G22AF_FIFO;
			if (next == ga->head)
				continue;
			ga->fifo[ga->tail] = (uint8_t)((((now >> column) & 1) << 7) | (row << 3) | column);
			ga->tail = next;
		}
	}
	deliver_key(ga, cpu);
}

void Tc160g22af::reset(Sh2 *cpu)
{
	regs = {};
	requests = 0;
	source = 0;
	presented = false;
	key = 0;
	key_waiting = false;
	head = tail = 0;
	for (int row = 0; row < TC160G22AF_ROWS; row++)
		seen[row] = level(this, row);
	delta = 0;
	lp = 0;
	scan_phase = 0;
	std::ranges::fill(timer_phase, 0);
	cpu->set_irq(irq, false);
}

void Tc160g22af::raise(Sh2 *cpu, int number)
{
	requests |= (uint16_t)(1u << number);
	present(this, cpu);
}

void Tc160g22af::midi_in()
{
	timer_phase[TC160G22AF_SOURCE_MIDI - FIRST_TIMER] = 0;
}

uint8_t Tc160g22af::read(Sh2 *cpu, uint32_t reg)
{
	switch (reg)
	{
	case TC160G22AF_PORT0:
		return port_in[0];
	case TC160G22AF_PORT1:
		return port_in[1];
	case SOURCE:
	{
		const uint8_t data = source;
		if (presented && source > TC160G22AF_SOURCE_ENCODER)
			take(this, cpu);
		return data;
	}
	case ENCODER:
	{
		const int32_t data = std::clamp<int32_t>(delta, -128, 127);
		delta -= data;
		take_source(this, cpu, TC160G22AF_SOURCE_ENCODER);
		return (uint8_t)data;
	}
	case KEY:
	{
		const uint8_t data = key;
		key_waiting = false;
		take_source(this, cpu, TC160G22AF_SOURCE_KEY);
		deliver_key(this, cpu);
		return data;
	}
	default:
		if (reg < TC160G22AF_ROWS)
			return level(this, (int)reg);
		return regs[reg];
	}
}

void Tc160g22af::write(Sh2 *cpu, uint32_t reg, uint8_t data)
{
	regs[reg] = data;
	switch (reg)
	{
	case ENABLE_LOW:
	case ENABLE_HIGH:
		present(this, cpu);
		break;
	case TC160G22AF_LP_HIGH:
		if (!lcd_bus)
			lp = (uint8_t)((lp & 0x0f) | (data << 4));
		break;
	case TC160G22AF_LP_LOW:
		if (!lcd_bus)
			lp = (uint8_t)((lp & 0xf0) | (data & 0x0f));
		break;
	default:
		break;
	}
}

void Tc160g22af::frame(Sh2 *cpu, uint32_t rate)
{
	scan_phase += 1000;
	if (scan_phase >= SCAN_MS * rate)
	{
		scan_phase -= SCAN_MS * rate;
		scan(this, cpu);
	}
	for (int timer = 0; timer < TC160G22AF_TIMERS; timer++)
	{
		timer_phase[timer] += 1000;
		if (timer_phase[timer] >= TIMER_MS[timer] * rate)
		{
			timer_phase[timer] -= TIMER_MS[timer] * rate;
			raise(cpu, FIRST_TIMER + timer);
		}
	}
}

void Tc160g22af::set_key(int code, bool down)
{
	const int row = code >> 3;
	const uint8_t mask = (uint8_t)(1u << (code & 7));
	if (down)
		keys[row] |= mask;
	else
		keys[row] &= (uint8_t)~mask;
}

void Tc160g22af::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->var(2, requests);
	reg->var(3, source);
	reg->flag(4, presented);
	reg->array(5, keys);
	reg->array(6, seen);
	reg->var(7, key);
	reg->flag(8, key_waiting);
	reg->array(9, fifo);
	reg->var(10, head);
	reg->var(11, tail);
	reg->var(12, dial);
	reg->var(13, delta);
	reg->var(14, lp);
	reg->array(15, port_in);
	reg->var(16, scan_phase);
	reg->array(17, timer_phase);
}

}
