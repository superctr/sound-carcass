#ifndef SCEMU_MIDI_QUEUE_H
#define SCEMU_MIDI_QUEUE_H

#include <cstdint>
#include <type_traits>

namespace scemu::core
{

/* The MIDI bytes a host has handed a board, held per port until their frame,
 * and delivered one byte per wire time per port from then on. */

constexpr int MIDI_QUEUE_PORTS = 4;
constexpr int MIDI_QUEUE_SIZE = 65536;
constexpr int MIDI_QUEUE_DEFAULT_BAUD = 31250;

class StateRegistry;
class MidiQueue
{
public:
	/* a byte the board can take now, or false to leave it queued */
	using TakeFn = bool (*)(void *user, int port, uint8_t byte);

	struct Event
	{
		uint32_t frame;
		uint8_t byte;
	};

	void init(int port_count, uint32_t rate);
	void set_rate(uint32_t rate);
	void reset();
	void push(int port, uint8_t byte, uint32_t frame);
	/* the bytes a port can still take, and whether it holds none */
	uint32_t room(int port) const;
	bool empty(int port) const;
	/* the frames the wire needs to deliver what a port holds; zero where the board takes bytes as fast as it can */
	uint32_t backlog(int port) const;
	void deliver(uint32_t frame, TakeFn take, void *user);
	void state(StateRegistry *reg);
	/* a port's slot: a port past the last wraps round, as a host's port groups do on a board with fewer */
	int slot(int port) const { return (int)((unsigned)port % (unsigned)ports); }

	int ports;
	Event events[MIDI_QUEUE_PORTS][MIDI_QUEUE_SIZE];
	uint32_t head[MIDI_QUEUE_PORTS];
	uint32_t count[MIDI_QUEUE_PORTS];
	uint32_t credit[MIDI_QUEUE_PORTS];
	uint32_t baud;
	uint32_t byte_units;   /* ten bits at the board's frame rate */
	bool unpaced;          /* the board's, each frame: a link such as USB, as fast as the board takes the bytes */
	uint32_t drops;
};

static_assert(std::is_standard_layout_v<MidiQueue> && std::is_trivially_copyable_v<MidiQueue>);

}

#endif
