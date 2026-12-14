#include <type_traits>
#include "periph/usb_midi.h"

namespace scemu::periph
{

constexpr int CIN_COMMON2 = 0x02;
constexpr int CIN_COMMON3 = 0x03;
constexpr int CIN_SYSEX = 0x04;
constexpr int CIN_SYSEX_END = 0x05;
constexpr int CIN_SINGLE = 0x0f;

static_assert(std::is_standard_layout_v<UsbMidi> && std::is_trivially_copyable_v<UsbMidi>, "the part is plain data");

static const uint8_t CIN_LENGTH[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };

static bool packet_of(int cable, uint8_t cin, const uint8_t *msg, uint8_t packet[4])
{
	packet[0] = (cable << 4) | cin;
	packet[1] = msg[0];
	packet[2] = msg[1];
	packet[3] = msg[2];
	return true;
}

bool UsbMidi::take(int cable, uint8_t byte, uint8_t packet[4])
{
	if (byte >= 0xf8)
	{
		const uint8_t one[3] = { byte, 0, 0 };
		return packet_of(cable, CIN_SINGLE, one, packet);
	}
	if (byte == 0xf7)
	{
		if (!sysex)
			return false;
		const uint8_t code = CIN_SYSEX_END + count;
		msg[count++] = byte;
		while (count < 3)
			msg[count++] = 0;
		packet_of(cable, code, msg, packet);
		sysex = false;
		count = 0;
		return true;
	}
	if (byte >= 0x80)
	{
		sysex = false;
		count = 0;
		msg[0] = byte;
		msg[1] = 0;
		msg[2] = 0;
		switch (byte)
		{
		case 0xf0:
			sysex = true;
			status = 0;
			count = 1;
			return false;
		case 0xf1:
		case 0xf3:
			status = 0;
			count = 1;
			need = 2;
			cin = CIN_COMMON2;
			return false;
		case 0xf2:
			status = 0;
			count = 1;
			need = 3;
			cin = CIN_COMMON3;
			return false;
		case 0xf6:
			status = 0;
			return packet_of(cable, CIN_SYSEX_END, msg, packet);
		default:
			if (byte >= 0xf4)
			{
				status = 0;
				return false;
			}
			status = byte;
			count = 1;
			need = (byte & 0xe0) == 0xc0 ? 2 : 3;
			cin = byte >> 4;
			return false;
		}
	}
	if (sysex)
	{
		msg[count++] = byte;
		if (count < 3)
			return false;
		count = 0;
		return packet_of(cable, CIN_SYSEX, msg, packet);
	}
	if (count == 0)
	{
		if (!status)
			return false;
		msg[0] = status;
		msg[1] = 0;
		msg[2] = 0;
		count = 1;
	}
	msg[count++] = byte;
	if (count < need)
		return false;
	count = 0;
	return packet_of(cable, cin, msg, packet);
}

size_t usb_midi_length(const uint8_t packet[4])
{
	return CIN_LENGTH[packet[0] & 0x0f];
}
}
