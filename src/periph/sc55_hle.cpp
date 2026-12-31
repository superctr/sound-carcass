#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/sc55_hle.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int DP_TX_BLOCK = 0x00;
constexpr int DP_CHANNEL = 0x20;
constexpr int DP_VERSION = 0x28;
constexpr int DP_CONFIG = 0xb0;
constexpr int DP_COMMAND = 0xb9;
constexpr int DP_MAIN_READS = 0x20;

constexpr int REG_FLAGS = 0xc0;
constexpr int REG_FLAGS_END = 0xd8;
constexpr int REG_KEYS = 0xf5;
constexpr int REG_PORT = 0xf6;
constexpr int REG_PORT_DIR = 0xf7;
constexpr int REG_REASON = 0xf8;
constexpr int REG_IPC1 = 0xf9;
constexpr int REG_IPC3 = 0xfb;
constexpr int REG_COLLISION = 0xfe;
constexpr int REG_SEM = 0xff;

constexpr int REASON_CHANNEL = 0x01;
constexpr int REASON_TX_BLOCK = 0x10;
constexpr int REASON_SENSE = 0x20;

constexpr int COMMAND_START = 0x01;
constexpr int COMMAND_TRANSMIT = 0x02;
constexpr int COMMAND_RESET = 0x80;

constexpr int SENSE_TIMEOUT = 50;
constexpr int SENSE_FIRST = 24;
constexpr int SENSE_PERIOD = 25;

constexpr int LED_MASK = 0x70;

static_assert(std::is_standard_layout_v<Sc55Hle> && std::is_trivially_copyable_v<Sc55Hle>, "the chip is plain data");
using namespace scemu::core;


/* ---------------------------------------------------------------- */
/* access flags                                                     */

static void flag_set(Sc55Hle *sub, uint32_t offset)
{
	sub->flags[offset >> 3] |= 1u << (offset & 7);
}

static void flag_clear(Sc55Hle *sub, uint32_t offset)
{
	sub->flags[offset >> 3] &= (uint8_t)~(1u << (offset & 7));
}

static bool flag_test(const Sc55Hle *sub, uint32_t offset)
{
	return ((sub->flags[offset >> 3] >> (offset & 7)) & 1) != 0;
}

static void sub_write(Sc55Hle *sub, uint32_t offset, uint8_t data)
{
	sub->dpram[offset] = data;
	flag_set(sub, offset);
}

static uint8_t sub_read(Sc55Hle *sub, uint32_t offset)
{
	flag_clear(sub, offset);
	return sub->dpram[offset];
}

static void reason_set(Sc55Hle *sub, uint8_t bits)
{
	sub->reason |= bits;
	if (sub->attention)
		sub->attention(sub->user);
}

/* ---------------------------------------------------------------- */
/* the shared output                                                */

static void tx_push(Sc55Hle *sub, uint8_t byte)
{
	if (sub->tx_count >= SC55_HLE_TX_SIZE)
		return;
	sub->tx[(sub->tx_head + sub->tx_count) % SC55_HLE_TX_SIZE] = byte;
	sub->tx_count++;
}

static void tx_filtered(Sc55Hle *sub, uint8_t byte)
{
	if (byte < 0xf8)
	{
		if (byte >= 0x80 && byte <= 0xef)
		{
			if (byte == sub->tx_status)
				return;
			sub->tx_status = byte;
		}
		else if (byte == 0xf0 || byte == 0xf7)
			sub->tx_status = 0;
	}
	tx_push(sub, byte);
}

/* one step of the walk through the transmit block: a byte while its flag is set and the queue
   has room, else the end of the block and its reason */
static void walk_step(Sc55Hle *sub)
{
	if (sub->walk_index < SC55_HLE_TX_BLOCK && flag_test(sub, DP_TX_BLOCK + sub->walk_index))
	{
		if (sub->tx_count >= SC55_HLE_TX_SIZE)
			return;
		tx_filtered(sub, sub_read(sub, DP_TX_BLOCK + sub->walk_index));
		sub->walk_index++;
		sub->walk_frames = sub->walk_byte_reload;
		return;
	}
	sub->walking = false;
	reason_set(sub, REASON_TX_BLOCK);
}

/* ---------------------------------------------------------------- */
/* MIDI input parsing                                               */

static int target_channel(const Sc55Hle *sub, int source)
{
	const uint8_t route = sub->dpram[DP_CONFIG + source];

	if (source == SC55_HLE_COMPUTER)
	{
		if (route == 0x00)
			return -1;
		return (route == 0x07) ? 0 : 1;
	}
	if (route == 0x01)
		return 0;
	if (route == 0x08)
		return -1;
	return 1;
}

static void channel_push(Sc55Hle *sub, int channel, uint8_t byte)
{
	Sc55Hle::Channel *c = &sub->ch[channel];

	if (byte >= 0xf8)
		return;
	if (byte >= 0x80 && byte <= 0xef)
	{
		if (byte == c->last_status)
			return;
		c->last_status = byte;
	}
	else if (byte >= 0xf0)
		c->last_status = 0;

	if (c->count >= SC55_HLE_FIFO_SIZE)
		return;
	c->fifo[(c->head + c->count) % SC55_HLE_FIFO_SIZE] = byte;
	c->count++;
}

static void emit(Sc55Hle *sub, int channel, bool out, uint8_t byte)
{
	if (channel >= 0)
		channel_push(sub, channel, byte);
	if (out)
		tx_filtered(sub, byte);
}

static uint8_t message_length(uint8_t status)
{
	if (status >= 0xf0)
		return (status == 0xf2) ? 2 : 1;
	return (status >= 0xc0 && status <= 0xdf) ? 1 : 2;
}

static void parse(Sc55Hle *sub, int source, uint8_t byte, int channel, bool out)
{
	Sc55Hle::Source *s = &sub->src[source];

	if (byte >= 0xf8)
	{
		emit(sub, channel, out, byte);
		return;
	}

	if (byte >= 0x80)
	{
		s->count = 0;
		switch (byte)
		{
		case 0xf0:
			s->status = byte;
			emit(sub, channel, out, byte);
			break;
		case 0xf4:
		case 0xf5:
			s->status = 0;
			break;
		case 0xf6:
		case 0xf7:
			s->status = 0;
			emit(sub, channel, out, byte);
			break;
		default:
			s->status = byte;
			break;
		}
		return;
	}

	if (s->status == 0)
		return;
	if (s->status == 0xf0)
	{
		emit(sub, channel, out, byte);
		return;
	}

	s->data[s->count++] = byte;
	if (s->count < message_length(s->status))
		return;

	emit(sub, channel, out, s->status);
	for (uint8_t i = 0; i < s->count; i++)
		emit(sub, channel, out, s->data[i]);
	s->count = 0;
	if (s->status >= 0xf0)
		s->status = 0;
}

bool Sc55Hle::ready(int source) const
{
	if (source < 0 || source >= SC55_HLE_SOURCES)
		return true;
	if (!started)
		return false;

	const int channel = target_channel(this, source);
	if (channel < 0)
		return true;
	return ch[channel].count + 3 <= SC55_HLE_FIFO_SIZE;
}

void Sc55Hle::midi_byte(int source, uint8_t byte)
{
	if (source < 0 || source >= SC55_HLE_SOURCES || !started)
		return;

	Source *s = &src[source];
	if (s->sense)
		s->sense = SENSE_TIMEOUT;
	if (byte == 0xfe)
	{
		s->sense = SENSE_TIMEOUT;
		return;
	}

	const uint8_t route = dpram[DP_CONFIG + source];
	if (source == SC55_HLE_COMPUTER && route == 0x00)
		return;

	const bool out = (source == SC55_HLE_COMPUTER) ? (route == 0x07) : (route == 0x08);
	parse(this, source, byte, target_channel(this, source), out);
}

/* ---------------------------------------------------------------- */
/* the port passthrough                                             */

static uint8_t port_pins(const Sc55Hle *sub)
{
	return sub->p0 | (uint8_t)~sub->p0_dir;
}

static uint8_t matrix_r(const Sc55Hle *sub)
{
	const uint8_t strobes = port_pins(sub);
	uint8_t columns = 0xff;

	for (int row = 0; row < 4; row++)
		if (!((strobes >> row) & 1))
			columns &= sub->keys[row];
	return columns;
}

void Sc55Hle::set_key(int row, int bit, bool down)
{
	if (down)
		keys[row & 3] &= (uint8_t)~(1u << (bit & 7));
	else
		keys[row & 3] |= 1u << (bit & 7);
}

uint8_t Sc55Hle::leds() const
{
	const uint8_t lit = ~port_pins(this) & p0_dir & LED_MASK;

	return ((lit >> 6) & 1) | ((lit >> 4) & 2) | ((lit >> 2) & 4);
}

/* ---------------------------------------------------------------- */
/* the system bus interface                                         */

static void restart(Sc55Hle *sub, bool ports);

/* the doorbell takes the semaphore at once; the sub's handler reads the command a little later */
static void doorbell(Sc55Hle *sub)
{
	sub->sem &= 0x7f;
	sub->command_frames = sub->command_reload;
}

static void command(Sc55Hle *sub)
{
	const uint8_t command = sub->dpram[DP_COMMAND];
	if (command & COMMAND_RESET)
	{
		restart(sub, false);
		return;
	}

	if (command & COMMAND_START)
	{
		sub->started = true;
		sub->sensing = sub->dpram[DP_CONFIG + 3] == 0x04
				|| sub->dpram[DP_CONFIG + 4] == 0x04
				|| sub->dpram[DP_CONFIG + 5] == 0x04;
		sub->sense_div = SENSE_FIRST;
		sub->tick_frames = sub->tick_reload;
	}
	if (command & COMMAND_TRANSMIT)
	{
		sub->walking = true;
		sub->walk_index = 0;
		sub->walk_frames = sub->walk_start_reload;
	}

	sub_write(sub, DP_COMMAND, 0x00);
	sub->sem |= 0x80;
}

uint8_t Sc55Hle::read(uint32_t offset)
{
	offset &= 0xff;

	if (offset < SC55_HLE_DPRAM_SIZE)
	{
		if (offset >= DP_MAIN_READS)
			flag_clear(this, offset);
		return dpram[offset];
	}
	if (offset < REG_FLAGS_END)
		return flags[offset - REG_FLAGS];

	switch (offset)
	{
	case REG_KEYS:
		return matrix_r(this);
	case REG_PORT:
		return port_pins(this);
	case REG_PORT_DIR:
		return p0_dir;
	case REG_REASON:
	{
		const uint8_t value = reason;
		reason = 0;
		return value;
	}
	case REG_IPC1:
	case REG_IPC1 + 1:
	case REG_IPC3:
	case REG_COLLISION:
		return 0x00;
	case REG_SEM:
		return sem;
	default:
		return 0xff;
	}
}

void Sc55Hle::write(uint32_t offset, uint8_t data)
{
	offset &= 0xff;

	if (offset < SC55_HLE_DPRAM_SIZE)
	{
		dpram[offset] = data;
		flag_set(this, offset);
		return;
	}

	switch (offset)
	{
	case REG_PORT:
		p0 = data;
		break;
	case REG_PORT_DIR:
		p0_dir = data;
		break;
	case REG_REASON:
		doorbell(this);
		break;
	case REG_SEM:
	{
		const uint8_t bit = 1u << (data & 7);
		if (data & 0x80)
			sem |= bit;
		else
			sem &= ~bit;
		break;
	}
	default:
		break;
	}
}

/* ---------------------------------------------------------------- */
/* time                                                             */

static void tick(Sc55Hle *sub)
{
	if (!sub->started)
		return;

	if (sub->sensing && sub->sense_div && !--sub->sense_div)
	{
		sub->sense_div = SENSE_PERIOD;
		if (sub->sense_out_on && !sub->tx_count)
			tx_push(sub, 0xfe);
	}

	for (int i = 0; i < SC55_HLE_SOURCES; i++)
	{
		Sc55Hle::Source *s = &sub->src[i];
		if (s->sense && !--s->sense)
			reason_set(sub, REASON_SENSE << i);
	}
}

static void deliver(Sc55Hle *sub)
{
	for (int i = 0; i < SC55_HLE_CHANNELS; i++)
	{
		Sc55Hle::Channel *c = &sub->ch[i];
		const uint32_t offset = DP_CHANNEL + (uint32_t)i;

		if (!c->count || flag_test(sub, offset))
			continue;
		sub_write(sub, offset, c->fifo[c->head]);
		c->head = (c->head + 1) % SC55_HLE_FIFO_SIZE;
		c->count--;
		reason_set(sub, REASON_CHANNEL << i);
	}
}

void Sc55Hle::frame()
{
	if (boot_frames && !--boot_frames)
	{
		dpram[DP_VERSION + 0] = '1';
		dpram[DP_VERSION + 1] = '0';
		dpram[DP_VERSION + 2] = '1';
		sem = 0x80;
	}
	if (boot_frames)
		return;

	if (tick_frames && !--tick_frames)
	{
		tick_frames = tick_reload;
		tick(this);
	}

	deliver(this);

	if (command_frames && !--command_frames)
	{
		command(this);
		if (boot_frames)
			return;
	}

	if (walking)
	{
		if (walk_frames)
			walk_frames--;
		if (!walk_frames)
			walk_step(this);
	}

	if (tx_frames)
		tx_frames--;
	if (!tx_frames && tx_count)
	{
		const uint8_t byte = tx[tx_head];
		tx_head = (tx_head + 1) % SC55_HLE_TX_SIZE;
		tx_count--;
		tx_frames = tx_reload;
		if (midi_out)
			midi_out(user, byte);
	}
}

/* ---------------------------------------------------------------- */
/* life cycle                                                       */

/* the port latch and its direction are shared hardware the main CPU owns, so only a
   power-on reset clears them; the sub's own reset (command bit 7) leaves them alone */
static void restart(Sc55Hle *sub, bool ports)
{
	sub->dpram = {};
	std::ranges::fill(sub->flags, 0);
	sub->reason = 0;
	sub->sem = 0x00;
	sub->boot_frames = sub->boot_reload;
	if (ports)
	{
		sub->p0 = 0;
		sub->p0_dir = 0;
	}
	sub->started = false;

	memset(sub->src, 0, sizeof(sub->src));
	sub->ch = {};
	sub->tx = {};
	sub->tx_head = sub->tx_count = 0;
	sub->tx_status = 0;
	sub->tx_frames = 0;
	sub->command_frames = 0;
	sub->walking = false;
	sub->walk_index = 0;
	sub->walk_frames = 0;

	sub->tick_frames = sub->tick_reload;
	sub->sense_div = 0;
	sub->sensing = false;
}

void Sc55Hle::reset()
{
	restart(this, true);
}

void Sc55Hle::init(uint32_t rate, void (*on_attention)(void *user), void (*on_midi_out)(void *user, uint8_t byte), void *owner)
{
	*this = Sc55Hle{};
	attention = on_attention;
	midi_out = on_midi_out;
	user = owner;

	tick_reload = rate / 100;
	if (!tick_reload)
		tick_reload = 1;
	tx_reload = rate / 3125;
	if (!tx_reload)
		tx_reload = 1;
	boot_reload = rate * 24 / 10000;
	if (!boot_reload)
		boot_reload = 1;
	command_reload = std::max<uint32_t>(rate / 50000, 1);
	walk_start_reload = std::max<uint32_t>(rate / 10000, 1);
	walk_byte_reload = std::max<uint32_t>(rate * 65 / 1000000, 1);

	memset(keys, 0xff, sizeof(keys));
	restart(this, true);
}

/* ---------------------------------------------------------------- the state */

/* a channel's bytes from its head, so a load starts it at zero */
static void put_fifos(StateWriter *w, void *user)
{
	const Sc55Hle *sub = static_cast<const Sc55Hle *>(user);
	for (int n = 0; n < SC55_HLE_CHANNELS; n++)
	{
		const Sc55Hle::Channel *ch = &sub->ch[n];
		w->put16(ch->count);
		for (uint16_t i = 0; i < ch->count; i++)
			w->put8(ch->fifo[(ch->head + i) % SC55_HLE_FIFO_SIZE]);
		w->put8(ch->last_status);
	}
	w->put8(sub->tx_count);
	for (uint8_t i = 0; i < sub->tx_count; i++)
		w->put8(sub->tx[(sub->tx_head + i) % SC55_HLE_TX_SIZE]);
}

static void get_fifos(StateReader *r, void *user)
{
	Sc55Hle *sub = static_cast<Sc55Hle *>(user);
	for (int n = 0; n < SC55_HLE_CHANNELS; n++)
	{
		Sc55Hle::Channel *ch = &sub->ch[n];
		const uint16_t count = r->get16();
		if (count > SC55_HLE_FIFO_SIZE)
		{
			r->ok = false;
			return;
		}
		ch->head = 0;
		ch->count = count;
		for (uint16_t i = 0; i < count; i++)
			ch->fifo[i] = r->get8();
		ch->last_status = r->get8();
	}
	const uint8_t count = r->get8();
	if (count > SC55_HLE_TX_SIZE)
	{
		r->ok = false;
		return;
	}
	sub->tx_head = 0;
	sub->tx_count = count;
	for (uint8_t i = 0; i < count; i++)
		sub->tx[i] = r->get8();
}

void Sc55Hle::state(StateRegistry *reg)
{
	reg->array(1, dpram);
	reg->array(2, flags);
	reg->var(3, reason);
	reg->var(4, sem);
	reg->var(5, p0);
	reg->var(6, p0_dir);
	reg->array(7, keys);
	reg->flag(8, started);

	reg->field(9, src, SC55_HLE_SOURCES, &src[0].status);
	reg->field(10, src, SC55_HLE_SOURCES, &src[0].data[0]);
	reg->field(11, src, SC55_HLE_SOURCES, &src[0].data[1]);
	reg->field(12, src, SC55_HLE_SOURCES, &src[0].count);
	reg->field(13, src, SC55_HLE_SOURCES, &src[0].sense);

	reg->custom(14, put_fifos, get_fifos, this);
	reg->var(15, tx_status);
	reg->var(16, tx_frames);
	reg->var(17, boot_frames);
	reg->var(18, tick_frames);
	reg->var(19, sense_div);
	reg->flag(20, sensing);
	reg->var(21, command_frames);
	reg->flag(22, walking);
	reg->var(23, walk_index);
	reg->var(24, walk_frames);
}
}
