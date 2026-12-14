#include <type_traits>
#include <cstring>
#include "periph/rc100_hle.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr uint32_t FRAME_US = 20000u;
constexpr uint32_t PROBE_MOUSE_US = 5800u;
constexpr uint32_t PROBE_NONE_US = 8800u;
constexpr uint32_t STROBE_STEP = 8u;

constexpr int MSG_PRESS = 0x40;
constexpr int MSG_IDENT = 0x30;
constexpr int MSG_REFUSED = 0x36;
constexpr int MSG_PORT = 0x37;
constexpr int MSG_DIAL = 0x80;
constexpr int MSG_POINTER = 0xc0;
constexpr int CMD_SET_PORT = 0x86;
constexpr int KEY_MOUSE_LEFT = 0x22;
constexpr int KEY_MOUSE_RIGHT = 0x23;
constexpr int NO_KEY = 0xff;

using namespace scemu::core;

static_assert(std::is_standard_layout_v<Rc100Hle> && std::is_trivially_copyable_v<Rc100Hle>, "the chip is plain data");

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

static uint64_t ticks(const Rc100Hle *r, unsigned us)
{
	return (uint64_t)r->clock * us / 1000000u;
}

void Rc100Hle::init(uint32_t hz)
{
	*this = Rc100Hle{};
	clock = hz;
	frame_len = ticks(this, FRAME_US);
}

static bool sending(const Rc100Hle *r)
{
	return r->tx_count != 0;
}

static void probe(Rc100Hle *r, uint64_t now)
{
	r->mode = r->jack ? 1 : 0;
	r->phase = PHASE_PROBE;
	r->at = now + ticks(r, r->jack ? PROBE_MOUSE_US : PROBE_NONE_US);
}

void Rc100Hle::reset(MsxMouse *mouse, uint64_t now)
{
	const uint32_t hz = clock;
	const uint64_t keys = held;
	*this = Rc100Hle{};
	clock = hz;
	frame_len = ticks(this, FRAME_US);
	jack = mouse;
	held = keys;
	clk1 = clk2 = data2 = true;
	p1 = 0xff;
	probe(this, now);
}

/* ---------------------------------------------------------------- sending */

static void present(Rc100Hle *r)
{
	r->data1 = (r->tx[r->tx_head] >> (7 - r->tx_edges)) & 1;
}

static void queue(Rc100Hle *r, uint8_t byte)
{
	if (r->tx_count >= RC100_RING)
		return;
	r->tx[(r->tx_head + r->tx_count) % RC100_RING] = byte;
	r->tx_count++;
}

static void start_sending(Rc100Hle *r)
{
	if (!sending(r) || r->atn)
		return;
	r->tx_started = false;
	r->tx_edges = 0;
	present(r);
	r->atn = true;
}

/* ---------------------------------------------------------------- the main loop */

static void begin_frame(Rc100Hle *r, uint64_t now, int loop)
{
	r->loop = loop;
	r->phase = PHASE_FRAME;
	r->at = now + r->frame_len;
}

static void enter_mode(Rc100Hle *r, uint64_t now)
{
	r->ident = MSG_IDENT | r->mode;
	r->p1 = r->mode ? 0xbf : 0xff;
	begin_frame(r, now, r->mode ? LOOP_MOUSE : LOOP_KEYS);
}

static uint8_t port_pins(const Rc100Hle *r)
{
	const uint8_t jack = r->jack ? (uint8_t)(r->jack->read() | 0x80) : 0xff;
	return r->p1 & jack;
}

static uint8_t key_event(Rc100Hle *r)
{
	static const uint8_t SWITCHES[2] = { RC100_KEY_START_STOP, RC100_KEY_REC };
	for (int n = 0; n < 2; n++)
	{
		const uint64_t bit = 1ull << SWITCHES[n];
		if ((r->held ^ r->seen) & bit)
		{
			r->seen ^= bit;
			return SWITCHES[n] | (r->held & bit ? MSG_PRESS : 0);
		}
	}
	for (int n = 0; n < 32; n++)
	{
		const uint64_t bit = 1ull << MATRIX[n];
		if ((r->held ^ r->seen) & bit)
		{
			r->seen ^= bit;
			return MATRIX[n] | (r->held & bit ? MSG_PRESS : 0);
		}
	}
	return NO_KEY;
}

static uint8_t button_event(Rc100Hle *r, uint8_t pins)
{
	static const uint8_t KEYS[2] = { KEY_MOUSE_LEFT, KEY_MOUSE_RIGHT };
	for (int n = 0; n < 2; n++)
	{
		const uint8_t bit = 1u << n;
		const bool down = !(pins & (0x10 << n));
		if (down != ((r->buttons_seen & bit) != 0))
		{
			r->buttons_seen ^= bit;
			return KEYS[n] | (down ? MSG_PRESS : 0);
		}
	}
	return NO_KEY;
}

static int8_t clamp8(int32_t n)
{
	return n > 127 ? 127 : n < -128 ? -128 : n;
}

static void command(Rc100Hle *r, uint64_t now);

static void end_frame(Rc100Hle *r, uint64_t now)
{
	uint8_t key = NO_KEY;
	int8_t dx = 0, dy = 0;
	if (r->loop == LOOP_MOUSE && r->jack)
	{
		uint8_t nib[4];
		for (int n = 0; n < 4; n++)
		{
			r->jack->write_strobe(!(n & 1), now + n * STROBE_STEP);
			nib[n] = r->jack->read() & 0x0f;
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
		queue(r, clamp8(r->dial));
	}
	if (dx || dy)
	{
		queue(r, MSG_POINTER);
		queue(r, dx);
		queue(r, dy);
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

static void command(Rc100Hle *r, uint64_t now)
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
		queue(r, port_pins(r) & 0x7f);
		start_sending(r);
		begin_frame(r, now, LOOP_KEYS);
		break;
	case 6:
		r->p1 = (r->param & 0x7f) | (r->p1 & 0x80);
		if (r->jack)
			r->jack->write_strobe((r->p1 >> 6) & 1, now);
		begin_frame(r, now, LOOP_KEYS);
		break;
	default:
		begin_frame(r, now, LOOP_KEYS);
		break;
	}
}

/* ---------------------------------------------------------------- receiving */

static void take(Rc100Hle *r, uint8_t byte)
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
			r->leds[0] = ((r->msg[0] << 8) | r->msg[1]) & 0x7fff;
			r->leds[1] = ((r->msg[2] << 8) | r->msg[3]) & 0x7fff;
			r->parse = PARSE_IDLE;
		}
		break;
	}
}

static bool polling(const Rc100Hle *r)
{
	return r->phase == PHASE_FRAME || r->phase == PHASE_DRAIN;
}

static void drain_rx(Rc100Hle *r)
{
	while (polling(r) && r->rx_read != r->rx_write)
	{
		take(r, r->rx[r->rx_read]);
		r->rx_read = (r->rx_read + 1) % RC100_RING;
	}
}

/* ---------------------------------------------------------------- time */

void Rc100Hle::advance(uint64_t now)
{
	for (;;)
	{
		drain_rx(this);
		if (phase == PHASE_PROBE && now >= at)
			enter_mode(this, at);
		else if (phase == PHASE_FRAME && now >= at)
		{
			if (sending(this))
				phase = PHASE_DRAIN;
			else
				end_frame(this, at);
		}
		else
			return;
	}
}

static void sent(Rc100Hle *r, uint64_t now)
{
	if (r->phase == PHASE_DRAIN)
		end_frame(r, now);
	else if (r->phase == PHASE_COMMAND)
		command(r, now);
}

/* ---------------------------------------------------------------- the lines */

static void clock_out(Rc100Hle *r, bool rise, uint64_t now)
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
	r->tx_head = (r->tx_head + 1) % RC100_RING;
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

static void clock_in(Rc100Hle *r, bool rise)
{
	if (!r->rx_active)
	{
		if (!rise)
			return;
		r->rx_active = true;
		r->rx_edges = 0;
		r->rx_byte = 0;
	}
	r->rx_byte = (r->rx_byte << 1) | r->data2;
	if (++r->rx_edges < 8)
		return;
	r->rx_active = false;
	r->rx[r->rx_write] = r->rx_byte;
	r->rx_write = (r->rx_write + 1) % RC100_RING;
	drain_rx(r);
}

void Rc100Hle::lines(bool clk1_in, bool clk2_in, bool data2_in, uint64_t now)
{
	advance(now);
	data2 = data2_in;
	if (clk2_in != clk2)
	{
		clk2 = clk2_in;
		clock_in(this, clk2_in);
	}
	if (clk1_in != clk1)
	{
		clk1 = clk1_in;
		clock_out(this, clk1_in, now);
	}
	advance(now);
}

uint8_t Rc100Hle::read(uint64_t now)
{
	advance(now);
	return 0xc0 | (clk2 ? 0x20 : 0) | (clk1 ? 0x10 : 0) | (atn ? 0 : 0x02) | (data1 ? 0x01 : 0);
}

void Rc100Hle::key(unsigned code, bool down)
{
	if (code >= RC100_KEY_COUNT || code == KEY_MOUSE_LEFT || code == KEY_MOUSE_RIGHT)
		return;
	if (down)
		held |= 1ull << code;
	else
		held &= ~(1ull << code);
}

void Rc100Hle::turn_dial(int steps)
{
	dial += steps;
}

void Rc100Hle::state(StateRegistry *reg)
{
	reg->var(1, held);
	reg->var(2, seen);
	reg->var(3, dial);
	reg->var(4, buttons_seen);
	reg->flag(5, clk1);
	reg->flag(6, clk2);
	reg->flag(7, data2);
	reg->flag(8, data1);
	reg->flag(9, atn);
	reg->array(10, tx);
	reg->var(11, tx_head);
	reg->var(12, tx_count);
	reg->flag(13, tx_started);
	reg->var(14, tx_edges);
	reg->array(15, rx);
	reg->var(16, rx_write);
	reg->var(17, rx_read);
	reg->flag(18, rx_active);
	reg->var(19, rx_edges);
	reg->var(20, rx_byte);
	reg->var(21, parse);
	reg->array(22, msg);
	reg->var(23, command);
	reg->var(24, param);
	reg->array(25, leds);
	reg->var(26, mode);
	reg->var(27, loop);
	reg->var(28, phase);
	reg->var(29, at);
	reg->var(30, ident);
	reg->var(31, refusal);
	reg->var(32, p1);
}
}
