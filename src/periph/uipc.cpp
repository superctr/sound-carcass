#include <type_traits>
#include <cstring>
#include "periph/uipc.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int UIPC_STATUS_RX = 0x01;
constexpr int UIPC_PACKET_START = 0x04;
constexpr int UIPC_TAG_MIDI = 0x50;
constexpr int UIPC_TAG_SWITCH = 0x90;
constexpr int UIPC_HOST_ONLINE = 0x00;
constexpr int UIPC_ANNOUNCE_FRAMES = 3200;
constexpr int UIPC_POLL_FRAMES = 32;

static_assert(std::is_standard_layout_v<Uipc> && std::is_trivially_copyable_v<Uipc>, "the chip is plain data");
using namespace scemu::core;


/* the power-on handshake: a controller that is there and already running its application */
static const uint8_t BOOT[][2] =
{
	{ 0xe0, 0x00 }, { 0xf0, 0x00 }, { 0x00, 0xfb }, { 0x00, 0xfc }, { 0x00, 0xfd }, { 0x00, 0xff }
};

/* the same with the rear switch reported, tagged 9, before the ff */
static const uint8_t BOOT_SWITCH[][2] =
{
	{ 0xe0, 0x00 }, { 0xf0, 0x00 }, { 0x00, 0xfb }, { 0x00, 0xfc }, { 0x00, 0xfd },
	{ UIPC_TAG_SWITCH, 0x00 }, { 0x00, 0xff }
};

#define BOOT_STEPS (sizeof BOOT / sizeof BOOT[0])
#define BOOT_SWITCH_STEPS (sizeof BOOT_SWITCH / sizeof BOOT_SWITCH[0])

void Uipc::init(const Link *wiring, bool reports)
{
	*this = Uipc{};
	link = *wiring;
	reports_switch = reports;
}

void Uipc::reset()
{
	Link kept = link;
	const bool reports = reports_switch;
	*this = Uipc{};
	link = kept;
	reports_switch = reports;
}

static scemu_computer_switch_t computer_switch(const Uipc *u)
{
	return u->link.computer_switch ? u->link.computer_switch(u->link.user) : SCEMU_COMPUTER_MIDI;
}

/* what the SC-8820's controller reports for each position of its switch */
static uint8_t switch_byte(scemu_computer_switch_t sw)
{
	switch (sw)
	{
	case SCEMU_COMPUTER_PC1: return 3;
	case SCEMU_COMPUTER_PC2: return 2;
	case SCEMU_COMPUTER_MAC: return 0;
	default:                 return 1;
	}
}

static uint8_t boot_steps(const Uipc *u)
{
	return u->reports_switch ? BOOT_SWITCH_STEPS : BOOT_STEPS;
}

static uint16_t boot_word(const Uipc *u, uint8_t step)
{
	if (!u->reports_switch)
		return (BOOT[step][0] << 8) | BOOT[step][1];
	const uint8_t status = BOOT_SWITCH[step][0];
	const uint8_t data = status == UIPC_TAG_SWITCH ? switch_byte(computer_switch(u)) : BOOT_SWITCH[step][1];
	return (status << 8) | data;
}

static void rx_event(Uipc *u)
{
	if (u->link.rx_event)
		u->link.rx_event(u->link.user);
}

static void tx_event(Uipc *u)
{
	if (u->link.tx_event)
		u->link.tx_event(u->link.user);
}

static bool peek(const Uipc *u, uint16_t *value)
{
	if (u->boot < boot_steps(u))
	{
		*value = boot_word(u, u->boot);
		return true;
	}
	if (!u->rx_count)
		return false;
	*value = u->rx[u->rx_head];
	return true;
}

static void push(Uipc *u, uint8_t status, uint8_t byte)
{
	if (u->rx_count >= UIPC_RX)
		return;
	u->rx[(u->rx_head + u->rx_count) % UIPC_RX] = (status << 8) | byte;
	u->rx_count++;
	rx_event(u);
}

void Uipc::take_midi(int port, uint8_t byte)
{
	uint8_t packet[4];
	if (!in[port].take(port, byte, packet))
		return;
	push(this, UIPC_TAG_MIDI | UIPC_PACKET_START, packet[0]);
	push(this, UIPC_TAG_MIDI, packet[1]);
	push(this, UIPC_TAG_MIDI, packet[2]);
	push(this, UIPC_TAG_MIDI, packet[3]);
}

static void deliver(Uipc *u)
{
	const int port = u->tx[0] >> 4, length = usb_midi_length(u->tx);
	if (!length || port >= UIPC_PORTS || !u->link.midi_out)
		return;
	u->link.midi_out(u->link.user, port, u->tx + 1, length);
}

uint8_t Uipc::read(int channel, uint32_t offset)
{
	uint16_t head;
	if (channel == 0)
		return 0x00;
	if (!peek(this, &head))
		return 0x00;
	if (offset)
		return (head >> 8) | UIPC_STATUS_RX;
	if (boot < boot_steps(this))
	{
		if (++boot == boot_steps(this))
		{
			running = true;
			host = computer_switch(this) == SCEMU_COMPUTER_MAC;
			announce = UIPC_ANNOUNCE_FRAMES;
		}
	}
	else
	{
		rx_head = (rx_head + 1) % UIPC_RX;
		rx_count--;
	}
	return head;
}

void Uipc::write(int channel, uint32_t offset, uint8_t data)
{
	if (channel != 0 || !running)
		return;
	if (offset)
	{
		tx[0] = data;
		tx_count = 1;
	}
	else if (tx_count > 0 && tx_count < 4)
	{
		tx[tx_count++] = data;
		if (tx_count == 4)
		{
			deliver(this);
			tx_count = 0;
		}
	}
	if (online)
		tx_event(this);
}

void Uipc::frame()
{
	if (!running || !host)
		return;
	if (!online)
	{
		if (announce)
		{
			announce--;
			return;
		}
		online = true;
		push(this, 0x00, UIPC_HOST_ONLINE);
		return;
	}
	if (++poll >= UIPC_POLL_FRAMES)
	{
		poll = 0;
		tx_event(this);
	}
}

/* ---------------------------------------------------------------- the state */

/* the mailbox queue from its head, so a load starts it at zero */
static void put_rx(StateWriter *w, void *user)
{
	const Uipc *u = static_cast<const Uipc *>(user);
	w->put16(u->rx_count);
	for (uint16_t n = 0; n < u->rx_count; n++)
		w->put16(u->rx[(u->rx_head + n) % UIPC_RX]);
}

static void get_rx(StateReader *r, void *user)
{
	Uipc *u = static_cast<Uipc *>(user);
	const uint16_t count = r->get16();
	if (count > UIPC_RX)
	{
		r->ok = false;
		return;
	}
	u->rx_head = 0;
	u->rx_count = count;
	for (uint16_t n = 0; n < count; n++)
		u->rx[n] = r->get16();
}

void Uipc::state(StateRegistry *reg)
{
	reg->custom(1, put_rx, get_rx, this);
	reg->array(2, tx);
	reg->var(3, tx_count);
	reg->var(4, boot);
	reg->flag(5, running);
	reg->flag(6, host);
	reg->flag(7, online);
	for (int n = 0; n < 3; n++)
		reg->field(1000 + n, in.data(), UIPC_PORTS, &in[0].msg[n]);
	reg->field(9, in.data(), UIPC_PORTS, &in[0].count);
	reg->field(10, in.data(), UIPC_PORTS, &in[0].need);
	reg->field(11, in.data(), UIPC_PORTS, &in[0].cin);
	reg->field(12, in.data(), UIPC_PORTS, &in[0].status);
	reg->flag_field(13, in.data(), UIPC_PORTS, &in[0].sysex);
	reg->var(14, announce);
	reg->var(15, poll);
}

bool Uipc::offer(int port, uint8_t byte)
{
	if (!online)
		return true;
	if (!this->can_take())
		return false;
	take_midi(port, byte);
	return true;
}
}
