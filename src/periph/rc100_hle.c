#include <string.h>
#include "periph/rc100_hle.h"
#include "core/state.h"

#define FRAME_US 20000u
#define PROBE_MOUSE_US 5800u
#define PROBE_NONE_US 8800u
#define STROBE_STEP 8u

#define MSG_PRESS 0x40
#define MSG_IDENT 0x30
#define MSG_REFUSED 0x36
#define MSG_PORT 0x37
#define MSG_DIAL 0x80
#define MSG_POINTER 0xc0
#define CMD_SET_PORT 0x86
#define KEY_MOUSE_LEFT 0x22
#define KEY_MOUSE_RIGHT 0x23
#define NO_KEY 0xff

enum { LOOP_KEYS, LOOP_MOUSE };
enum { PHASE_FRAME, PHASE_DRAIN, PHASE_COMMAND, PHASE_PROBE };
enum { PARSE_IDLE, PARSE_LEDS = 1, PARSE_PARAM = 4 };

static const uint8_t MATRIX[32] =
{
	0x14, 0x15, 0x16, 0x17, 0x18, 0x1d, 0x1e, 0x1f,
	0x00, 0x0a, 0x10, 0x0b, 0x0c, 0x01, 0x02, 0x03,
	0x0d, 0x0e, 0x0f, 0x12, 0x11, 0x04, 0x05, 0x06,
	0x13, 0x1b, 0x19, 0x1a, 0x1c, 0x07, 0x08, 0x09,
};

static uint64_t ticks(const rc100_hle_t *r, unsigned us)
{
	return (uint64_t)r->clock * us / 1000000u;
}

void rc100_hle_init(rc100_hle_t *r, uint32_t clock)
{
	memset(r, 0, sizeof(*r));
	r->clock = clock;
	r->frame_len = ticks(r, FRAME_US);
}

static bool sending(const rc100_hle_t *r)
{
	return r->tx_count != 0;
}

static void probe(rc100_hle_t *r, uint64_t now)
{
	r->mode = r->jack ? 1 : 0;
	r->phase = PHASE_PROBE;
	r->at = now + ticks(r, r->jack ? PROBE_MOUSE_US : PROBE_NONE_US);
}

void rc100_hle_reset(rc100_hle_t *r, msx_mouse_t *mouse, uint64_t now)
{
	const uint32_t clock = r->clock;
	const uint64_t held = r->held;
	memset(r, 0, sizeof(*r));
	r->clock = clock;
	r->frame_len = ticks(r, FRAME_US);
	r->jack = mouse;
	r->held = held;
	r->clk1 = r->clk2 = r->data2 = true;
	r->p1 = 0xff;
	probe(r, now);
}

/* ---------------------------------------------------------------- sending */

static void present(rc100_hle_t *r)
{
	r->data1 = (r->tx[r->tx_head] >> (7 - r->tx_edges)) & 1;
}

static void queue(rc100_hle_t *r, uint8_t byte)
{
	if (r->tx_count >= RC100_RING)
		return;
	r->tx[(r->tx_head + r->tx_count) % RC100_RING] = byte;
	r->tx_count++;
}

static void start_sending(rc100_hle_t *r)
{
	if (!sending(r) || r->atn)
		return;
	r->tx_started = false;
	r->tx_edges = 0;
	present(r);
	r->atn = true;
}

/* ---------------------------------------------------------------- the main loop */

static void begin_frame(rc100_hle_t *r, uint64_t now, int loop)
{
	r->loop = (uint8_t)loop;
	r->phase = PHASE_FRAME;
	r->at = now + r->frame_len;
}

static void enter_mode(rc100_hle_t *r, uint64_t now)
{
	r->ident = (uint8_t)(MSG_IDENT | r->mode);
	r->p1 = r->mode ? 0xbf : 0xff;
	begin_frame(r, now, r->mode ? LOOP_MOUSE : LOOP_KEYS);
}

static uint8_t port_pins(const rc100_hle_t *r)
{
	const uint8_t jack = r->jack ? (uint8_t)(msx_mouse_read(r->jack) | 0x80) : 0xff;
	return (uint8_t)(r->p1 & jack);
}

static uint8_t key_event(rc100_hle_t *r)
{
	static const uint8_t SWITCHES[2] = { RC100_KEY_START_STOP, RC100_KEY_REC };
	for (int n = 0; n < 2; n++)
	{
		const uint64_t bit = 1ull << SWITCHES[n];
		if ((r->held ^ r->seen) & bit)
		{
			r->seen ^= bit;
			return (uint8_t)(SWITCHES[n] | (r->held & bit ? MSG_PRESS : 0));
		}
	}
	for (int n = 0; n < 32; n++)
	{
		const uint64_t bit = 1ull << MATRIX[n];
		if ((r->held ^ r->seen) & bit)
		{
			r->seen ^= bit;
			return (uint8_t)(MATRIX[n] | (r->held & bit ? MSG_PRESS : 0));
		}
	}
	return NO_KEY;
}

static uint8_t button_event(rc100_hle_t *r, uint8_t pins)
{
	static const uint8_t KEYS[2] = { KEY_MOUSE_LEFT, KEY_MOUSE_RIGHT };
	for (int n = 0; n < 2; n++)
	{
		const uint8_t bit = (uint8_t)(1u << n);
		const bool down = !(pins & (0x10 << n));
		if (down != ((r->buttons_seen & bit) != 0))
		{
			r->buttons_seen ^= bit;
			return (uint8_t)(KEYS[n] | (down ? MSG_PRESS : 0));
		}
	}
	return NO_KEY;
}

static int8_t clamp8(int32_t n)
{
	return (int8_t)(n > 127 ? 127 : n < -128 ? -128 : n);
}

static void command(rc100_hle_t *r, uint64_t now);

static void end_frame(rc100_hle_t *r, uint64_t now)
{
	uint8_t key = NO_KEY;
	int8_t dx = 0, dy = 0;
	if (r->loop == LOOP_MOUSE && r->jack)
	{
		uint8_t nib[4];
		for (int n = 0; n < 4; n++)
		{
			msx_mouse_strobe(r->jack, !(n & 1), now + n * STROBE_STEP);
			nib[n] = msx_mouse_read(r->jack) & 0x0f;
		}
		r->p1 &= 0xbf;
		dx = (int8_t)-(int8_t)((nib[0] << 4) | nib[1]);
		dy = (int8_t)-(int8_t)((nib[2] << 4) | nib[3]);
		key = button_event(r, port_pins(r));
	}
	if (key == NO_KEY)
		key = key_event(r);

	if (r->refusal)
		queue(r, r->refusal);
	if (r->ident)
		queue(r, r->ident);
	if (key != NO_KEY)
		queue(r, key);
	if (r->dial)
	{
		queue(r, MSG_DIAL);
		queue(r, (uint8_t)clamp8(r->dial));
	}
	if (dx || dy)
	{
		queue(r, MSG_POINTER);
		queue(r, (uint8_t)dx);
		queue(r, (uint8_t)dy);
	}
	r->refusal = r->ident = 0;
	r->dial = 0;
	start_sending(r);

	if (r->command)
	{
		r->phase = PHASE_COMMAND;
		r->at = now;
		if (!sending(r))
			command(r, now);
	}
	else
		begin_frame(r, now, r->loop);
}

static void command(rc100_hle_t *r, uint64_t now)
{
	const uint8_t c = r->command & 0x7f;
	r->command = 0;
	switch (c)
	{
	case 0:
		probe(r, now);
		break;
	case 2:
		enter_mode(r, now);
		break;
	case 3:
	case 4:
		r->refusal = MSG_REFUSED;
		enter_mode(r, now);
		break;
	case 5:
		queue(r, MSG_PORT);
		queue(r, (uint8_t)(port_pins(r) & 0x7f));
		start_sending(r);
		begin_frame(r, now, LOOP_KEYS);
		break;
	case 6:
		r->p1 = (uint8_t)((r->param & 0x7f) | (r->p1 & 0x80));
		if (r->jack)
			msx_mouse_strobe(r->jack, (r->p1 >> 6) & 1, now);
		begin_frame(r, now, LOOP_KEYS);
		break;
	default:
		begin_frame(r, now, LOOP_KEYS);
		break;
	}
}

/* ---------------------------------------------------------------- receiving */

static void take(rc100_hle_t *r, uint8_t byte)
{
	switch (r->parse)
	{
	case PARSE_IDLE:
		if (!(byte & 0x80))
		{
			r->msg[0] = byte;
			r->parse = PARSE_LEDS;
		}
		else if (byte == CMD_SET_PORT)
			r->parse = PARSE_PARAM;
		else
			r->command = byte;
		break;
	case PARSE_PARAM:
		r->param = byte;
		r->command = CMD_SET_PORT;
		r->parse = PARSE_IDLE;
		break;
	default:
		r->msg[r->parse++] = byte;
		if (r->parse == 4)
		{
			r->leds[0] = (uint16_t)(((r->msg[0] << 8) | r->msg[1]) & 0x7fff);
			r->leds[1] = (uint16_t)(((r->msg[2] << 8) | r->msg[3]) & 0x7fff);
			r->parse = PARSE_IDLE;
		}
		break;
	}
}

static bool polling(const rc100_hle_t *r)
{
	return r->phase == PHASE_FRAME || r->phase == PHASE_DRAIN;
}

static void drain_rx(rc100_hle_t *r)
{
	while (polling(r) && r->rx_read != r->rx_write)
	{
		take(r, r->rx[r->rx_read]);
		r->rx_read = (uint8_t)((r->rx_read + 1) % RC100_RING);
	}
}

/* ---------------------------------------------------------------- time */

void rc100_hle_advance(rc100_hle_t *r, uint64_t now)
{
	for (;;)
	{
		drain_rx(r);
		if (r->phase == PHASE_PROBE && now >= r->at)
			enter_mode(r, r->at);
		else if (r->phase == PHASE_FRAME && now >= r->at)
		{
			if (sending(r))
				r->phase = PHASE_DRAIN;
			else
				end_frame(r, r->at);
		}
		else
			return;
	}
}

static void sent(rc100_hle_t *r, uint64_t now)
{
	if (r->phase == PHASE_DRAIN)
		end_frame(r, now);
	else if (r->phase == PHASE_COMMAND)
		command(r, now);
}

/* ---------------------------------------------------------------- the lines */

static void clock_out(rc100_hle_t *r, bool rise, uint64_t now)
{
	if (!r->atn)
		return;
	if (!r->tx_started)
	{
		if (!rise)
			return;
		r->tx_started = true;
	}
	if (++r->tx_edges < 8)
	{
		present(r);
		return;
	}
	r->tx_head = (uint8_t)((r->tx_head + 1) % RC100_RING);
	r->tx_count--;
	r->tx_edges = 0;
	if (sending(r))
	{
		present(r);
		return;
	}
	r->atn = false;
	r->tx_started = false;
	sent(r, now);
}

static void clock_in(rc100_hle_t *r, bool rise)
{
	if (!r->rx_active)
	{
		if (!rise)
			return;
		r->rx_active = true;
		r->rx_edges = 0;
		r->rx_byte = 0;
	}
	r->rx_byte = (uint8_t)((r->rx_byte << 1) | r->data2);
	if (++r->rx_edges < 8)
		return;
	r->rx_active = false;
	r->rx[r->rx_write] = r->rx_byte;
	r->rx_write = (uint8_t)((r->rx_write + 1) % RC100_RING);
	drain_rx(r);
}

void rc100_hle_lines(rc100_hle_t *r, bool clk1, bool clk2, bool data2, uint64_t now)
{
	rc100_hle_advance(r, now);
	r->data2 = data2;
	if (clk2 != r->clk2)
	{
		r->clk2 = clk2;
		clock_in(r, clk2);
	}
	if (clk1 != r->clk1)
	{
		r->clk1 = clk1;
		clock_out(r, clk1, now);
	}
	rc100_hle_advance(r, now);
}

uint8_t rc100_hle_read(rc100_hle_t *r, uint64_t now)
{
	rc100_hle_advance(r, now);
	return (uint8_t)(0xc0 | (r->clk2 ? 0x20 : 0) | (r->clk1 ? 0x10 : 0) | (r->atn ? 0 : 0x02) | (r->data1 ? 0x01 : 0));
}

void rc100_hle_key(rc100_hle_t *r, unsigned code, bool down)
{
	if (code >= RC100_KEY_COUNT || code == KEY_MOUSE_LEFT || code == KEY_MOUSE_RIGHT)
		return;
	if (down)
		r->held |= 1ull << code;
	else
		r->held &= ~(1ull << code);
}

void rc100_hle_dial(rc100_hle_t *r, int steps)
{
	r->dial += steps;
}

void rc100_hle_state(rc100_hle_t *r, state_registry_t *reg)
{
	state_var(reg, 1, r->held);
	state_var(reg, 2, r->seen);
	state_var(reg, 3, r->dial);
	state_var(reg, 4, r->buttons_seen);
	state_bool(reg, 5, r->clk1);
	state_bool(reg, 6, r->clk2);
	state_bool(reg, 7, r->data2);
	state_bool(reg, 8, r->data1);
	state_bool(reg, 9, r->atn);
	state_array(reg, 10, r->tx);
	state_var(reg, 11, r->tx_head);
	state_var(reg, 12, r->tx_count);
	state_bool(reg, 13, r->tx_started);
	state_var(reg, 14, r->tx_edges);
	state_array(reg, 15, r->rx);
	state_var(reg, 16, r->rx_write);
	state_var(reg, 17, r->rx_read);
	state_bool(reg, 18, r->rx_active);
	state_var(reg, 19, r->rx_edges);
	state_var(reg, 20, r->rx_byte);
	state_var(reg, 21, r->parse);
	state_array(reg, 22, r->msg);
	state_var(reg, 23, r->command);
	state_var(reg, 24, r->param);
	state_array(reg, 25, r->leds);
	state_var(reg, 26, r->mode);
	state_var(reg, 27, r->loop);
	state_var(reg, 28, r->phase);
	state_var(reg, 29, r->at);
	state_var(reg, 30, r->ident);
	state_var(reg, 31, r->refusal);
	state_var(reg, 32, r->p1);
}
