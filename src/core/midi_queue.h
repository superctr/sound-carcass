#ifndef SCEMU_MIDI_QUEUE_H
#define SCEMU_MIDI_QUEUE_H

#include <stdint.h>
#include <stdbool.h>

/* The MIDI bytes a host has handed a board, held per port until their frame,
 * and delivered one byte per wire time per port from then on. */

#define MIDI_QUEUE_PORTS 4
#define MIDI_QUEUE_SIZE 16384
#define MIDI_QUEUE_DEFAULT_BAUD 31250

typedef struct midi_queue_event
{
	uint32_t frame;
	uint8_t byte;
} midi_queue_event_t;

typedef struct midi_queue
{
	int ports;
	midi_queue_event_t events[MIDI_QUEUE_PORTS][MIDI_QUEUE_SIZE];
	uint32_t head[MIDI_QUEUE_PORTS];
	uint32_t count[MIDI_QUEUE_PORTS];
	uint32_t credit[MIDI_QUEUE_PORTS];
	uint32_t baud;
	uint32_t byte_units;   /* ten bits at the board's frame rate */
	bool unpaced;          /* the board's, each frame: a link such as USB, as fast as the board takes the bytes */
	uint32_t drops;
} midi_queue_t;

/* a byte the board can take now, or false to leave it queued */
typedef bool (*midi_queue_take_fn)(void *user, int port, uint8_t byte);

void midi_queue_init(midi_queue_t *q, int ports, uint32_t rate);
void midi_queue_set_rate(midi_queue_t *q, uint32_t rate);
void midi_queue_reset(midi_queue_t *q);
void midi_queue_push(midi_queue_t *q, int port, uint8_t byte, uint32_t frame);
/* the bytes a port can still take, and whether it holds none */
uint32_t midi_queue_room(const midi_queue_t *q, int port);
bool midi_queue_empty(const midi_queue_t *q, int port);
void midi_queue_deliver(midi_queue_t *q, uint32_t frame, midi_queue_take_fn take, void *user);

struct state_registry;
void midi_queue_state(midi_queue_t *q, struct state_registry *reg);

#endif
