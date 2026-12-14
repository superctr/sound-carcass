#ifndef PERIPH_UIPC_H
#define PERIPH_UIPC_H

#include <array>
#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "periph/usb_midi.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The M37640 USB controller as the SH-2 sees it: two byte-wide mailboxes,
 * UIPC(0) going out and UIPC(1) coming back, each with data at +0 and status
 * at +1.  A high-level emulation of the controller's application: the
 * power-on handshake, the tagged byte stream in, the four byte packets out,
 * and the four port groups packed as USB-MIDI event packets.  The board
 * decides how the controller's two events reach the CPU. */

constexpr int UIPC_PORTS = 4;
constexpr int UIPC_RX = 1024;

class Uipc
{
public:
	/* One port group's wire bytes on their way into four byte packets. */
	typedef UsbMidi In;

	struct Link
	{
		/* a byte has been put into UIPC(1); waiting() says whether one still is */
		void (*rx_event)(void *user);
		/* UIPC(0) has taken the byte written to it */
		void (*tx_event)(void *user);
		/* a packet the firmware sent, with the port group it left by */
		void (*midi_out)(void *user, int port, const uint8_t *bytes, size_t count);
		/* the rear COMPUTER switch: a host is on the bus in its USB position */
		scemu_computer_switch_t (*computer_switch)(void *user);
		void *user;
	};

	void init(const Link *wiring, bool reports);
	void reset();
	uint8_t read(int channel, uint32_t offset);
	void write(int channel, uint32_t offset, uint8_t data);
	void frame();
	void take_midi(int port, uint8_t byte);
	/* a byte for the computer's port: true once it is dealt with (taken, or dropped while the controller is not online),
	 * false to offer it again */
	bool offer(int port, uint8_t byte);
	void state(core::StateRegistry *reg);
	bool can_take() const { return rx_count + 4 <= UIPC_RX; }
	bool waiting() const { return rx_count != 0; }

	Link link;
	/* the SC-8820's controller has the switch on its own pins and reports it in the handshake */
	bool reports_switch;
	std::array<In, UIPC_PORTS> in;
	uint16_t rx[UIPC_RX];
	uint16_t rx_head;
	uint16_t rx_count;
	uint8_t tx[4];
	uint8_t tx_count;
	uint8_t boot;
	bool running;
	bool host;
	bool online;
	uint32_t announce;
	uint32_t poll;
};

/* the switch put a host on the bus; the host has announced itself; a byte waits in UIPC(1);
 * there is room for one more packet */
}

#endif
