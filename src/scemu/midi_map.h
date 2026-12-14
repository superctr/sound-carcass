#ifndef SCEMU_MIDI_MAP_H
#define SCEMU_MIDI_MAP_H

#include <cstdint>
#include <cstddef>

namespace scemu
{

/* Rewrites a MIDI stream so that every part plays from one instrument map
 * whatever the song asks for: bank select LSB values are replaced, a
 * program change on a part that has not had one gets it first, and a
 * reset (GS, GM, XG, SC-88 mode set) is followed by the selection and a
 * program change on all sixteen parts. */

constexpr int MIDI_MAP_PORTS = 2;
constexpr int MIDI_MAP_MAX_OUT = 96;

class MidiMap
{
public:
	struct Port
	{
		uint8_t status;
		uint8_t data[2];
		uint8_t need;
		uint8_t have;
		bool in_sysex;
		uint8_t sysex[12];
		uint8_t sysex_len;
		uint16_t selected;
	};

	void reset(uint8_t which);
	/* The selection for all parts of a port; returns the number of bytes. */
	size_t preset(int number, uint8_t *out);
	/* One input byte in, the bytes to send out (0 to MIDI_MAP_MAX_OUT). */
	size_t filter(int number, uint8_t byte, uint8_t *out);

	uint8_t map;
	Port port[MIDI_MAP_PORTS];
};

}

#endif
