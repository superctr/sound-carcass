#include <algorithm>
#include <cstring>
#include "core/midi_queue.h"
#include "core/state.h"

namespace scemu::core
{

void MidiQueue::init(int port_count, uint32_t rate)
{
	memset(this, 0, sizeof(*this));
	ports = port_count;
	baud = MIDI_QUEUE_DEFAULT_BAUD;
	byte_units = 10 * rate;
}

void MidiQueue::set_rate(uint32_t rate)
{
	byte_units = 10 * rate;
}

void MidiQueue::reset()
{
	std::ranges::fill(head, 0);
	std::ranges::fill(count, 0);
	std::ranges::fill(credit, 0);
	drops = 0;
}

void MidiQueue::push(int port, uint8_t byte, uint32_t frame)
{
	port &= ports - 1;
	if (count[port] >= MIDI_QUEUE_SIZE)
	{
		drops++;
		return;
	}
	const uint32_t slot = (head[port] + count[port]) % MIDI_QUEUE_SIZE;
	events[port][slot].frame = frame;
	events[port][slot].byte = byte;
	count[port]++;
}

uint32_t MidiQueue::room(int port) const
{
	return MIDI_QUEUE_SIZE - count[port & (ports - 1)];
}

bool MidiQueue::empty(int port) const
{
	return !count[port & (ports - 1)];
}

uint32_t MidiQueue::backlog(int port) const
{
	if (!baud || unpaced)
		return 0;
	return (uint32_t)((uint64_t)count[port & (ports - 1)] * byte_units / baud);
}

void MidiQueue::deliver(uint32_t frame, TakeFn take, void *user)
{
	const bool paced = baud && !unpaced;
	for (int port = 0; port < ports; port++)
	{
		if (paced && credit[port] < byte_units)
			credit[port] += baud;
		while (count[port] && (!paced || credit[port] >= byte_units))
		{
			const MidiQueue::MidiQueue::Event *e = &events[port][head[port]];
			if (e->frame > frame)
				break;
			if (!take(user, port, e->byte))
				break;
			head[port] = (head[port] + 1) % MIDI_QUEUE_SIZE;
			count[port]--;
			if (paced)
				credit[port] -= byte_units;
		}
	}
}

/* ---------------------------------------------------------------- the state */

/* the bytes queued but not yet delivered, from the head */
static void put_events(StateWriter *w, void *user)
{
	const MidiQueue *q = static_cast<const MidiQueue *>(user);
	for (int port = 0; port < q->ports; port++)
	{
		w->put32(q->credit[port]);
		w->put32(q->count[port]);
		for (uint32_t n = 0; n < q->count[port]; n++)
		{
			const MidiQueue::MidiQueue::Event *e = &q->events[port][(q->head[port] + n) % MIDI_QUEUE_SIZE];
			w->put32(e->frame);
			w->put8(e->byte);
		}
	}
}

static void get_events(StateReader *r, void *user)
{
	MidiQueue *q = static_cast<MidiQueue *>(user);
	for (int port = 0; port < q->ports; port++)
	{
		q->credit[port] = r->get32();
		const uint32_t count = r->get32();
		if (count > MIDI_QUEUE_SIZE)
		{
			r->ok = false;
			return;
		}
		q->head[port] = 0;
		q->count[port] = count;
		for (uint32_t n = 0; n < count; n++)
		{
			q->events[port][n].frame = r->get32();
			q->events[port][n].byte = r->get8();
		}
	}
}

void MidiQueue::state(StateRegistry *reg)
{
	reg->custom(1, put_events, get_events, this);
	reg->var(state_hint(2), drops);
}
}
