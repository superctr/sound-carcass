#ifndef SCEMU_USB_MIDI_H
#define SCEMU_USB_MIDI_H

#include <cstdint>
#include <cstddef>

namespace scemu::periph
{

/* USB-MIDI event packets: four bytes, the cable number and the code index (CIN) in the first, the message in the
 * other three.  One cable's wire bytes on their way into packets, running status and sysex included, and a packet's
 * message back out. */

class UsbMidi
{
public:
	/* a wire byte on `cable`; true with the packet it completes in `packet` */
	bool take(int cable, uint8_t byte, uint8_t packet[4]);

	uint8_t msg[3];
	uint8_t count;
	uint8_t need;
	uint8_t cin;
	uint8_t status;
	bool sysex;
};

/* how many of a packet's three message bytes it carries: 0 for a code index that carries none */
size_t usb_midi_length(const uint8_t packet[4]);

}

#endif
