#include <string.h>
#include "core/midi_queue.h"
#include "core/state.h"

void midi_queue_init(midi_queue_t *q, int ports, uint32_t rate)
{
	memset(q, 0, sizeof(*q));
	q->ports = ports;
	q->baud = MIDI_QUEUE_DEFAULT_BAUD;
	q->byte_units = 10 * rate;
}

void midi_queue_set_rate(midi_queue_t *q, uint32_t rate)
{
	q->byte_units = 10 * rate;
}

void midi_queue_reset(midi_queue_t *q)
{
	memset(q->head, 0, sizeof(q->head));
	memset(q->count, 0, sizeof(q->count));
	memset(q->credit, 0, sizeof(q->credit));
	q->drops = 0;
}

void midi_queue_push(midi_queue_t *q, int port, uint8_t byte, uint32_t frame)
{
	port &= q->ports - 1;
	if (q->count[port] >= MIDI_QUEUE_SIZE)
	{
		q->drops++;
		return;
	}
	const uint32_t slot = (q->head[port] + q->count[port]) % MIDI_QUEUE_SIZE;
	q->events[port][slot].frame = frame;
	q->events[port][slot].byte = byte;
	q->count[port]++;
}

uint32_t midi_queue_room(const midi_queue_t *q, int port)
{
	return MIDI_QUEUE_SIZE - q->count[port & (q->ports - 1)];
}

bool midi_queue_empty(const midi_queue_t *q, int port)
{
	return !q->count[port & (q->ports - 1)];
}

void midi_queue_deliver(midi_queue_t *q, uint32_t frame, midi_queue_take_fn take, void *user)
{
	const bool paced = q->baud && !q->unpaced;
	for (int port = 0; port < q->ports; port++)
	{
		if (paced && q->credit[port] < q->byte_units)
			q->credit[port] += q->baud;
		while (q->count[port] && (!paced || q->credit[port] >= q->byte_units))
		{
			const midi_queue_event_t *e = &q->events[port][q->head[port]];
			if (e->frame > frame)
				break;
			if (!take(user, port, e->byte))
				break;
			q->head[port] = (q->head[port] + 1) % MIDI_QUEUE_SIZE;
			q->count[port]--;
			if (paced)
				q->credit[port] -= q->byte_units;
		}
	}
}

/* ---------------------------------------------------------------- the state */

/* the bytes queued but not yet delivered, from the head */
static void put_events(state_writer_t *w, void *user)
{
	const midi_queue_t *q = user;
	for (int port = 0; port < q->ports; port++)
	{
		put32(w, q->credit[port]);
		put32(w, q->count[port]);
		for (uint32_t n = 0; n < q->count[port]; n++)
		{
			const midi_queue_event_t *e = &q->events[port][(q->head[port] + n) % MIDI_QUEUE_SIZE];
			put32(w, e->frame);
			put8(w, e->byte);
		}
	}
}

static void get_events(state_reader_t *r, void *user)
{
	midi_queue_t *q = user;
	for (int port = 0; port < q->ports; port++)
	{
		q->credit[port] = get32(r);
		const uint32_t count = get32(r);
		if (count > MIDI_QUEUE_SIZE)
		{
			r->ok = false;
			return;
		}
		q->head[port] = 0;
		q->count[port] = count;
		for (uint32_t n = 0; n < count; n++)
		{
			q->events[port][n].frame = get32(r);
			q->events[port][n].byte = get8(r);
		}
	}
}

void midi_queue_state(midi_queue_t *q, state_registry_t *reg)
{
	state_custom(reg, 1, put_events, get_events, q);
	state_var(reg, STATE_HINT(2), q->drops);
}
