#include <string.h>
#include "periph/xv_ga.h"
#include "core/state.h"

static bool enabled(const xv_ga_t *ga, int source)
{
	switch (source)
	{
	case XV_GA_SOURCE_KEY:     return ga->regs[XV_GA_ENABLE_LOW] & 0x01;
	case XV_GA_SOURCE_ENCODER: return ga->regs[XV_GA_ENABLE_LOW] & 0x02;
	case XV_GA_SOURCE_TICK:    return ga->regs[XV_GA_ENABLE_HIGH] & 0x01;
	case XV_GA_SOURCE_SENSING: return ga->regs[XV_GA_ENABLE_HIGH] & 0x02;
	default:                   return true;
	}
}

static void update(xv_ga_t *ga, sh2_t *cpu)
{
	sh2_set_irq(cpu, SH2_IRQ0, ga->requests != 0);
}

void xv_ga_raise(xv_ga_t *ga, sh2_t *cpu, int source)
{
	if (!enabled(ga, source))
		return;
	ga->requests |= (uint16_t)(1u << source);
	update(ga, cpu);
}

static void lower(xv_ga_t *ga, sh2_t *cpu, int source)
{
	ga->requests &= (uint16_t)~(1u << source);
	sh2_set_irq(cpu, SH2_IRQ0, false);
	update(ga, cpu);
}

static void key_enqueue(xv_ga_t *ga, uint8_t code)
{
	const uint8_t next = (uint8_t)((ga->tail + 1) % XV_GA_KEY_FIFO);
	if (next == ga->head)
		return;
	ga->fifo[ga->tail] = code;
	ga->tail = next;
}

static void key_deliver(xv_ga_t *ga, sh2_t *cpu)
{
	if (ga->busy || ga->head == ga->tail)
		return;
	ga->key = ga->fifo[ga->head];
	ga->head = (uint8_t)((ga->head + 1) % XV_GA_KEY_FIFO);
	ga->busy = true;
	xv_ga_raise(ga, cpu, XV_GA_SOURCE_KEY);
}

void xv_ga_reset(xv_ga_t *ga)
{
	memset(ga->regs, 0, sizeof(ga->regs));
	memset(ga->key_state, 0, sizeof(ga->key_state));
	ga->requests = 0;
	ga->key = 0;
	ga->head = ga->tail = 0;
	ga->busy = false;
	ga->encoder = 0;
	ga->scan_phase = 0;
	ga->tick_frames = 0;
	ga->sensing_frames = 0;
}

uint8_t xv_ga_read(xv_ga_t *ga, sh2_t *cpu, uint32_t reg, unsigned switch_shift)
{
	switch (reg)
	{
	case XV_GA_SOURCE:
	{
		uint8_t data = 0;
		for (int source = 15; source >= 0; source--)
			if ((ga->requests >> source) & 1)
			{
				data = (uint8_t)source;
				break;
			}
		lower(ga, cpu, data);
		return data;
	}
	case XV_GA_ENCODER:
	{
		const uint8_t data = (uint8_t)ga->encoder;
		ga->encoder = 0;
		return data;
	}
	case XV_GA_KEY:
	{
		const uint8_t data = ga->key;
		ga->busy = false;
		key_deliver(ga, cpu);
		return data;
	}
	case XV_GA_DIRECT_ROW:
		return 0xff;
	case XV_GA_SWITCHES:
		return (uint8_t)~(ga->direct << switch_shift);
	default:
		if (reg < 8)
			return ga->keys[reg];
		return ga->regs[reg];
	}
}

void xv_ga_scan(xv_ga_t *ga, sh2_t *cpu)
{
	int32_t moved = ga->dial < -128 ? -128 : ga->dial > 127 ? 127 : ga->dial;
	ga->dial -= moved;
	if (moved)
	{
		int32_t encoder = ga->encoder + moved;
		ga->encoder = encoder < -128 ? -128 : encoder > 127 ? 127 : encoder;
		xv_ga_raise(ga, cpu, XV_GA_SOURCE_ENCODER);
	}
	for (int row = 0; row < 8; row++)
	{
		const uint8_t now = ga->keys[row];
		const uint8_t changed = (uint8_t)(now ^ ga->key_state[row]);
		ga->key_state[row] = now;
		for (int column = 0; column < 8; column++)
			if ((changed >> column) & 1)
				key_enqueue(ga, (uint8_t)((row << 3) | column | (((now >> column) & 1) ? 0x80 : 0x00)));
	}
	key_deliver(ga, cpu);
}

uint32_t xv_ga_leds(const xv_ga_t *ga)
{
	return (uint32_t)ga->regs[XV_GA_LEDS] | ((uint32_t)ga->regs[XV_GA_LEDS + 1] << 8)
		| ((uint32_t)ga->regs[XV_GA_LEDS + 2] << 16) | ((uint32_t)ga->regs[XV_GA_LEDS + 3] << 24);
}

void xv_ga_key(xv_ga_t *ga, int code, bool down)
{
	const int row = code >> 3;
	const uint8_t mask = (uint8_t)(1u << (code & 7));
	if (down)
		ga->keys[row] |= mask;
	else
		ga->keys[row] &= (uint8_t)~mask;
}

void xv_ga_direct(xv_ga_t *ga, uint8_t mask, bool down)
{
	if (down)
		ga->direct |= mask;
	else
		ga->direct &= (uint8_t)~mask;
}

void xv_ga_state(xv_ga_t *ga, state_registry_t *reg)
{
	state_array(reg, 1, ga->regs);
	state_var(reg, 2, ga->requests);
	state_var(reg, 3, ga->key);
	state_array(reg, 4, ga->fifo);
	state_var(reg, 5, ga->head);
	state_var(reg, 6, ga->tail);
	state_bool(reg, 7, ga->busy);
	state_array(reg, 8, ga->key_state);
	state_array(reg, 9, ga->keys);
	state_var(reg, 10, ga->direct);
	state_var(reg, 11, ga->encoder);
	state_var(reg, 12, ga->dial);
	state_var(reg, 13, ga->scan_phase);
	state_var(reg, 14, ga->tick_frames);
	state_var(reg, 15, ga->sensing_frames);
}
