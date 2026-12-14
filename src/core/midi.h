#ifndef CORE_MIDI_H
#define CORE_MIDI_H

#include <cstdint>

namespace scemu::core
{

/* a message's length in bytes from its status byte: one for a system message of no data (and for the exclusive's
 * F0, whose end is F7), zero for a byte that is no status */
static inline int midi_message_length(uint8_t status)
{
	switch (status & 0xf0)
	{
	case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0:
		return 3;
	case 0xc0: case 0xd0:
		return 2;
	case 0xf0:
		return status == 0xf2 ? 3 : status == 0xf1 || status == 0xf3 ? 2 : 1;
	default:
		return 0;
	}
}

}

#endif
