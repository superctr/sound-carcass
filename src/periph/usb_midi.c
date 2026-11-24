#include "periph/usb_midi.h"

#define CIN_COMMON2 0x02
#define CIN_COMMON3 0x03
#define CIN_SYSEX 0x04
#define CIN_SYSEX_END 0x05
#define CIN_SINGLE 0x0f

static const uint8_t CIN_LENGTH[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };

static bool packet_of(int cable, uint8_t cin, const uint8_t *msg, uint8_t packet[4])
{
	packet[0] = (uint8_t)((cable << 4) | cin);
	packet[1] = msg[0];
	packet[2] = msg[1];
	packet[3] = msg[2];
	return true;
}

bool usb_midi_take(usb_midi_in_t *in, int cable, uint8_t byte, uint8_t packet[4])
{
	if (byte >= 0xf8)
	{
		const uint8_t one[3] = { byte, 0, 0 };
		return packet_of(cable, CIN_SINGLE, one, packet);
	}
	if (byte == 0xf7)
	{
		if (!in->sysex)
			return false;
		const uint8_t cin = (uint8_t)(CIN_SYSEX_END + in->count);
		in->msg[in->count++] = byte;
		while (in->count < 3)
			in->msg[in->count++] = 0;
		packet_of(cable, cin, in->msg, packet);
		in->sysex = false;
		in->count = 0;
		return true;
	}
	if (byte >= 0x80)
	{
		in->sysex = false;
		in->count = 0;
		in->msg[0] = byte;
		in->msg[1] = 0;
		in->msg[2] = 0;
		switch (byte)
		{
		case 0xf0:
			in->sysex = true;
			in->status = 0;
			in->count = 1;
			return false;
		case 0xf1:
		case 0xf3:
			in->status = 0;
			in->count = 1;
			in->need = 2;
			in->cin = CIN_COMMON2;
			return false;
		case 0xf2:
			in->status = 0;
			in->count = 1;
			in->need = 3;
			in->cin = CIN_COMMON3;
			return false;
		case 0xf6:
			in->status = 0;
			return packet_of(cable, CIN_SYSEX_END, in->msg, packet);
		default:
			if (byte >= 0xf4)
			{
				in->status = 0;
				return false;
			}
			in->status = byte;
			in->count = 1;
			in->need = (byte & 0xe0) == 0xc0 ? 2 : 3;
			in->cin = (uint8_t)(byte >> 4);
			return false;
		}
	}
	if (in->sysex)
	{
		in->msg[in->count++] = byte;
		if (in->count < 3)
			return false;
		in->count = 0;
		return packet_of(cable, CIN_SYSEX, in->msg, packet);
	}
	if (in->count == 0)
	{
		if (!in->status)
			return false;
		in->msg[0] = in->status;
		in->msg[1] = 0;
		in->msg[2] = 0;
		in->count = 1;
	}
	in->msg[in->count++] = byte;
	if (in->count < in->need)
		return false;
	in->count = 0;
	return packet_of(cable, in->cin, in->msg, packet);
}

size_t usb_midi_length(const uint8_t packet[4])
{
	return CIN_LENGTH[packet[0] & 0x0f];
}
