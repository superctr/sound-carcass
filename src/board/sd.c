#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

#define XV0_BASE 0x14000000u
#define XV1_BASE 0x15000000u
#define XV_WINDOW 0x200u
#define AREA6_A 0x18000000u
#define SD80_UIPC_RX 0x19000000u
#define SD90_USB 0x18800000u
#define AREA6_WINDOW 0x40u
#define SD80_UIPC_TX 0x18000000u
#define IPC_STATUS 2u
#define IPC_WAITING 0x01
#define IPC_PACKET_START 0x04
#define IPC_TAG_MIDI 0x40
#define IPC_HOST_ON 0x00
#define IPC_HOST_OFF 0x01
#define IPC_ANNOUNCE_FRAMES 4410u
#define USB_RUNNING 0xff
#define USB_REASON 0x08
#define USB_OPEN 0x09
#define USB_HOST_REASON 0x0a
#define USB_FLAGS 0x0c
#define USB_COUNT 0x0d
#define USB_DATA 0x10
#define USB_MESSAGE_WORDS 8
#define USB_REASON_STATE 1
#define USB_STATE_CONFIGURED 6

#define SD90_SETTINGS_OFFSET 0x10
#define SD90_START_UP_MIDI 0x40

static const uint8_t SD90_FACTORY_RECORD[0x28] =
{
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf,
	0x02, 0x04, 0x28, 0x5e, 0x7f, 0x3c, 0x00, 0x00,
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf
};

static const uint8_t UIPC_ANNOUNCEMENT[2] = { 0xaa, 0x00 };


const char *sd80_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != SD80_FLASH_SIZE)
		return "program flash must be 2 MB";
	return wave_set_check(&WAVE_SET_SD, roms);
}

const char *sd90_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || (roms->program_rom_size != SD90_FLASH_IMAGE_SIZE && roms->program_rom_size != SD90_FLASH_SIZE))
		return "flash must be the 3 MB image or the whole 4 MB part";
	return wave_set_check(&WAVE_SET_SD, roms);
}

/* ---------------------------------------------------------------- the ports */

static bool port_pin(uint32_t data, uint32_t ctrl, int bit)
{
	return ((ctrl >> (2 * bit)) & 3) != 1 || ((data >> bit) & 1);
}

static void tg_reset_w(sd_t *b, bool state)
{
	if (state == b->tg_reset)
		return;
	b->tg_reset = state;
	xv_reset(&b->chip[0]);
	xv_reset(&b->chip[1]);
	if (b->sd90)
		mr_reset(&b->mr);
}

static bool enca(const sd_t *b)
{
	return b->encoder_phase != 1 && b->encoder_phase != 2;
}

static uint8_t knob_a(const sd_t *b)
{
	uint8_t data = 0xff;
	for (int i = 0; i < 3; i++)
		if (b->knob_latched[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

static uint8_t knob_b(const sd_t *b)
{
	uint8_t data = 0xff;
	for (int i = 0; i < 3; i++)
		if (!b->knob_up[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

static void update_knobs(sd_t *b)
{
	const uint8_t a = knob_a(b);
	for (int i = 1; i <= 3; i++)
		sh7709_set_pint(&b->cpu, i, (a >> i) & 1);
}

static uint32_t bus_read_port32(void *user, int port)
{
	const sd_t *b = user;
	if (!b->sd90)
	{
		if (port == SH7709_PORT_SC)
			return 0xcfu | (enca(b) ? 0x20u : 0) | (b->encoder_phase < 2 ? 0x10u : 0);
		return 0;
	}
	if (port == SH7709_PORT_C)
		return knob_a(b);
	if (port == SH7709_PORT_L)
		return knob_b(b);
	return 0;
}

static void bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl)
{
	sd_t *b = user;
	if (!b->sd90)
	{
		if (port == SH7709_PORT_C)
		{
			tg_reset_w(b, port_pin(data, ctrl, 4));
			b->dac_reset = port_pin(data, ctrl, 5);
		}
		else if (port == SH7709_PORT_D)
			b->amute = port_pin(data, ctrl, 6);
		return;
	}
	if (port == SH7709_PORT_C)
	{
		for (int i = 0; i < 3; i++)
			if (((ctrl >> (2 * (5 + i))) & 3) == 1 && !((data >> (5 + i)) & 1))
				b->knob_latched[i] = false;
		update_knobs(b);
	}
	else if (port == SH7709_PORT_E)
		tg_reset_w(b, port_pin(data, ctrl, 2));
}

/* ---------------------------------------------------------------- the 1 kHz steps of the encoders */

static void step_encoder(sd_t *b)
{
	if (!b->dial_pending)
		return;
	const int step = b->dial_pending > 0 ? 1 : -1;
	const bool was = enca(b);
	b->encoder_phase = (uint8_t)((b->encoder_phase + step) & 3);
	if (!b->encoder_phase)
		b->dial_pending -= step;
	if (was != enca(b))
		sh2_set_irq(&b->cpu, SH2_IRQ5, !enca(b));
}

static void step_knobs(sd_t *b)
{
	for (int i = 0; i < 3; i++)
	{
		if (!b->knob_pending[i] || b->knob_latched[i])
			continue;
		b->knob_up[i] = b->knob_pending[i] > 0;
		b->knob_pending[i] += b->knob_up[i] ? -1 : 1;
		b->knob_latched[i] = true;
	}
	update_knobs(b);
}

/* ---------------------------------------------------------------- area 6 */

static uint8_t ipc_read(sd_t *b, uint32_t address)
{
	if (address < SD80_UIPC_RX)
		return 0;
	if (b->uipc_step < sizeof(UIPC_ANNOUNCEMENT))
	{
		if (address & IPC_STATUS)
			return 0x01;
		return UIPC_ANNOUNCEMENT[b->uipc_step++];
	}
	if (!b->ipc_waiting)
		return 0;
	if (address & IPC_STATUS)
		return b->ipc_status | IPC_WAITING;
	b->ipc_waiting = false;
	return b->ipc_byte;
}

/* USB mode: the SD-80 with a computer on its USB, the SD-90 as it started */
static bool usb_mode(const sd_t *b)
{
	return b->sd90 ? b->usb_start : b->usb_host;
}

/* the computer's packets reach the firmware: the SD-80's controller has said a computer is on, the SD-90's that its
 * USB is configured */
static bool usb_link(const sd_t *b)
{
	return b->sd90 ? b->usb_configured : b->ipc_online;
}

static void usb_deliver(sd_t *b, const uint8_t *packet)
{
	const size_t length = usb_midi_length(packet);
	if (packet[0] >> 4 == 0 && length && usb_mode(b) && (!b->sd90 || usb_link(b)) && b->midi_out)
		b->midi_out(0, packet + 1, length, b->midi_out_user);
}

static void ipc_write(sd_t *b, uint32_t address, uint8_t data)
{
	if (address - SD80_UIPC_TX >= 4 || b->uipc_step < sizeof(UIPC_ANNOUNCEMENT))
		return;
	if (address & IPC_STATUS)
	{
		b->ipc_tx[0] = data;
		b->ipc_tx_count = 1;
	}
	else if (b->ipc_tx_count > 0)
	{
		b->ipc_tx[b->ipc_tx_count++] = data;
		if (b->ipc_tx_count == 4)
		{
			usb_deliver(b, b->ipc_tx);
			b->ipc_tx_count = 0;
		}
	}
	if (b->ipc_online)
		b->ipc_tx_event = true;
}

/* a request on an IRQ pin: the line driven and let go, an edge whichever the firmware's ICR1 senses */
static void irq_pulse(sd_t *b, int line)
{
	sh2_set_irq(&b->cpu, line, true);
	sh2_set_irq(&b->cpu, line, false);
}

static uint32_t usb_peek(const sd_t *b)
{
	return b->usb_packets[b->usb_head];
}

static void usb_pop(sd_t *b)
{
	b->usb_head = (uint16_t)((b->usb_head + 1) % SD_USB_PACKETS);
	b->usb_count--;
}

static void usb_flush(sd_t *b)
{
	b->usb_head = 0;
	b->usb_count = 0;
	memset(b->usb_in, 0, sizeof(b->usb_in));
}

/* the SD-80's controller, a frame at a time: tells the firmware a computer has come or gone, and hands it the
 * computer's packets a byte at a time, each on IRQ3, while it has taken the one before */
static void ipc_frame(sd_t *b)
{
	if (b->sd90 || b->uipc_step < sizeof(UIPC_ANNOUNCEMENT))
		return;
	if (b->ipc_tx_event)
	{
		b->ipc_tx_event = false;
		irq_pulse(b, SH2_IRQ2);
	}
	if (b->usb_host != b->ipc_online && b->ipc_control < 0)
	{
		if (b->usb_host && b->ipc_announce < IPC_ANNOUNCE_FRAMES)
			b->ipc_announce++;
		else
		{
			b->ipc_online = b->usb_host;
			b->ipc_announce = 0;
			b->ipc_control = b->usb_host ? IPC_HOST_ON : IPC_HOST_OFF;
			if (!b->usb_host)
			{
				usb_flush(b);
				b->ipc_index = 0;
			}
		}
	}
	if (b->ipc_waiting)
		return;
	if (b->ipc_control >= 0)
	{
		b->ipc_status = 0;
		b->ipc_byte = (uint8_t)b->ipc_control;
		b->ipc_control = -1;
	}
	else if (b->ipc_online && b->usb_count)
	{
		const uint32_t packet = usb_peek(b);
		b->ipc_status = (uint8_t)(IPC_TAG_MIDI | (b->ipc_index ? 0 : IPC_PACKET_START));
		b->ipc_byte = (uint8_t)(packet >> (24 - 8 * b->ipc_index));
		if (++b->ipc_index == 4)
		{
			b->ipc_index = 0;
			usb_pop(b);
		}
	}
	else
		return;
	b->ipc_waiting = true;
	irq_pulse(b, SH2_IRQ3);
}

static bool usb_running(const sd_t *b)
{
	return b->usb_reg[USB_OPEN] == USB_RUNNING;
}

static uint8_t usb_read(const sd_t *b, uint32_t offset)
{
	if (usb_running(b))
		switch (offset)
		{
		case USB_REASON:      return b->usb_reason;
		case USB_HOST_REASON: return 0;
		case USB_FLAGS:       return 0;
		case USB_COUNT:       return b->usb_out_count;
		default:
			if (offset >= USB_DATA)
				return offset - USB_DATA < SD_USB_BUFFER ? b->usb_out[offset - USB_DATA] : 0;
			return b->usb_reg[offset];
		}
	switch (offset)
	{
	case 0x08: return 1;
	case 0x0a: return 0;
	case 0x0d: return b->usb_state;
	case 0x10: return b->usb_state == 3 ? 1 : 0;
	default:   return offset < SD_USB_REGS ? b->usb_reg[offset] : 0;
	}
}

/* the host's message: its words to the computer, and reason 3 back once they are taken */
static void usb_take_message(sd_t *b)
{
	const unsigned words = b->usb_host_count < USB_MESSAGE_WORDS ? b->usb_host_count : USB_MESSAGE_WORDS;
	for (unsigned n = 0; n < words; n++)
		usb_deliver(b, b->usb_host_buffer + 4 * n);
	b->usb_reply = true;
}

static void usb_write(sd_t *b, uint32_t offset, uint8_t data)
{
	if (usb_running(b))
	{
		if (offset >= USB_DATA)
		{
			if (offset - USB_DATA < SD_USB_BUFFER)
				b->usb_host_buffer[offset - USB_DATA] = data;
			return;
		}
		switch (offset)
		{
		case USB_REASON:
			if (!data)
				b->usb_reason = 0;
			break;
		case USB_HOST_REASON:
			if (data == 3)
				usb_take_message(b);
			break;
		case USB_FLAGS:
			b->usb_ring_full = (data & 1) != 0;
			break;
		case USB_COUNT:
			b->usb_host_count = data;
			break;
		default:
			b->usb_reg[offset] = data;
			break;
		}
		return;
	}
	if (offset < SD_USB_REGS)
		b->usb_reg[offset] = data;
	if (offset == USB_REASON && data == 0 && b->usb_state < 5)
		b->usb_state++;
}

/* the SD-90's controller, a frame at a time: a reason 3 owed, else its USB configured or not as a computer comes or
 * goes in USB mode, else up to eight of the computer's packets as reason 2, each on IRQ2 once the host has cleared the
 * last reason, the packets held while its ring is nearly full */
static void usb_frame(sd_t *b)
{
	if (!b->sd90 || !usb_running(b) || b->usb_reason)
		return;
	if (b->usb_reply)
	{
		b->usb_reply = false;
		b->usb_out_count = 0;
		b->usb_reason = 3;
	}
	else if ((b->usb_start && b->usb_host) != b->usb_configured)
	{
		b->usb_configured = !b->usb_configured;
		if (!b->usb_configured)
			usb_flush(b);
		b->usb_out[0] = b->usb_configured ? 0 : 1;
		b->usb_out_count = USB_STATE_CONFIGURED;
		b->usb_reason = USB_REASON_STATE;
	}
	else if (!b->usb_ring_full && b->usb_count)
	{
		unsigned n = 0;
		for (; n < USB_MESSAGE_WORDS && b->usb_count; n++)
		{
			const uint32_t packet = usb_peek(b);
			usb_pop(b);
			for (int k = 0; k < 4; k++)
				b->usb_out[4 * n + k] = (uint8_t)(packet >> (24 - 8 * k));
		}
		b->usb_out_count = (uint8_t)n;
		b->usb_reason = 2;
	}
	else
		return;
	irq_pulse(b, SH2_IRQ2);
}

/* ---------------------------------------------------------------- the SH-3's bus */

enum { DEV_NONE, DEV_XV0, DEV_XV1, DEV_UIPC, DEV_USB, DEV_MR3, DEV_FLASH };

static int decode(const sd_t *b, uint32_t address, uint32_t *offset)
{
	if (address < b->flash_size)
	{
		*offset = address;
		return DEV_FLASH;
	}
	if (address - XV0_BASE < XV_WINDOW)
	{
		*offset = address - XV0_BASE;
		return b->tg_reset ? DEV_NONE : DEV_XV0;
	}
	if (address - XV1_BASE < XV_WINDOW)
	{
		*offset = address - XV1_BASE;
		return b->tg_reset ? DEV_NONE : DEV_XV1;
	}
	if (!b->sd90)
	{
		if (address - AREA6_A < 4 || address - SD80_UIPC_RX < 4)
		{
			*offset = address;
			return DEV_UIPC;
		}
		return DEV_NONE;
	}
	if (address - AREA6_A < AREA6_WINDOW)
	{
		*offset = address - AREA6_A;
		return b->tg_reset ? DEV_NONE : DEV_MR3;
	}
	if (address - SD90_USB < AREA6_WINDOW)
	{
		*offset = address - SD90_USB;
		return DEV_USB;
	}
	return DEV_NONE;
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	sd_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_XV0:   return xv_read(&b->chip[0], offset);
	case DEV_XV1:   return xv_read(&b->chip[1], offset);
	case DEV_UIPC:  return ipc_read(b, offset);
	case DEV_USB:   return usb_read(b, offset);
	case DEV_MR3:   return (uint8_t)mr_read(&b->mr, offset, 1);
	case DEV_FLASH: return (uint8_t)(flash_read(&b->fl, offset) >> ((offset & 1) ? 0 : 8));
	default:        return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	sd_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_FLASH: return flash_read(&b->fl, offset);
	case DEV_NONE:  return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (uint16_t)((hi << 8) | bus_read8(user, address + 1));
	}
	}
}

static void flash_bus_write(sd_t *b, uint32_t offset, uint16_t data)
{
	flash_write(&b->fl, offset, data);
	if (sh2_bypass(&b->cpu, b->flash, !flash_in_array(&b->fl)))
		sh2_jit_remap(&b->cpu);
	if (b->fl.erased)
	{
		b->fl.erased = false;
		b->code_flush = true;
	}
	sh2_jit_written(&b->cpu, offset & ~1u, 2);
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	sd_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_XV0:   xv_write(&b->chip[0], offset, data); break;
	case DEV_XV1:   xv_write(&b->chip[1], offset, data); break;
	case DEV_UIPC:  ipc_write(b, offset, data); break;
	case DEV_USB:   usb_write(b, offset, data); break;
	case DEV_MR3:   mr_write(&b->mr, offset, data, 1); break;
	case DEV_FLASH: flash_bus_write(b, offset, (uint16_t)(data * 0x101)); break;
	default:        break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	sd_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_FLASH: flash_bus_write(b, offset, data); break;
	case DEV_MR3:   mr_write(&b->mr, offset, data, 2); break;
	case DEV_NONE:  break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
		break;
	}
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	sd_t *b = user;
	if (b->midi_out && !usb_mode(b) && channel == (b->sd90 ? SH7709_IRDA : SH7709_SCI))
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the chips' wiring */

static void chip0_irq(void *user, bool state)
{
	sd_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ0, state);
}

static void chip1_irq(void *user, bool state)
{
	sd_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ1, state);
}

static uint64_t chip0_switches(void *user)
{
	return ((const sd_t *)user)->switches;
}

static const int8_t SD80_LEDS[3][3] =
{
	{ SCEMU_SD_LED_GS, SCEMU_SD_LED_MIDI, SCEMU_SD_LED_SYSTEM },
	{ SCEMU_SD_LED_NATIVE, SCEMU_SD_LED_USB, SCEMU_SD_LED_EFFECTS },
	{ SCEMU_SD_LED_GM2, SCEMU_SD_LED_PREVIEW, SCEMU_SD_LED_INST_DRUM }
};

static const int8_t SD90_LEDS[32] =
{
	SCEMU_SD_LED_PREVIEW, -1, SCEMU_SD_LED_EFFECTS, SCEMU_SD_LED_INST_DRUM, -1, -1, -1, -1,
	-1, -1, -1, -1, -1, -1, -1, -1,
	SCEMU_SD_LED_SYSTEM, SCEMU_SD_LED_BYPASS, SCEMU_SD_LED_EDIT, SCEMU_SD_LED_SELECT, -1, -1, -1, -1,
	SCEMU_SD_LED_TRACK_DOWN, SCEMU_SD_LED_DIGITAL_IN, SCEMU_SD_LED_LINE_IN, SCEMU_SD_LED_MIC_GUITAR, -1, -1, -1, -1
};

static void chip0_led(void *user, unsigned number, uint8_t level)
{
	sd_t *b = user;
	int led = -1;
	if (b->sd90)
		led = number < 32 ? SD90_LEDS[number] : -1;
	else if ((number >> 3) < 3 && (number & 7) < 3)
		led = SD80_LEDS[number >> 3][number & 7];
	if (led < 0)
		return;
	if (level)
		b->leds |= (uint16_t)(1u << led);
	else
		b->leds &= (uint16_t)~(1u << led);
}

static void chip0_lcd(void *user, unsigned rs, uint8_t data)
{
	sd_t *b = user;
	if (b->sd90)
		st7565_write(&b->glcd, rs, data);
	else if (rs)
		lcd_data(&b->lcd, data);
	else
		lcd_command(&b->lcd, data);
}

/* ---------------------------------------------------------------- lifetime */

bool sd_init(sd_t *b, bool sd90, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	b->sd90 = sd90;
	if (!sd90)
		analog_stage_init(&b->analog, &xv_out_circuits[XV_OUT_SD80], &b->analog_model);
	b->cpu_clock = sd90 ? SD90_CPU_CLOCK : SD80_CPU_CLOCK;
	midi_queue_init(&b->midi, SD_MIDI_PORTS, SD_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_SD, roms, &owned);
	if (!wave)
		return false;
	id = wave_hash_add(id, wave, SD_WAVE_ROM_SIZE);
	b->rom_id = id;

	b->flash_size = sd90 ? SD90_FLASH_SIZE : SD80_FLASH_SIZE;
	b->flash = malloc(b->flash_size);
	b->wave_cells = malloc(SD_WAVE_ROM_SIZE);
	b->sdram = calloc(1, SD_SDRAM_SIZE);
	if (b->wave_cells)
		for (size_t n = 0; n < SD_WAVE_ROM_SIZE / 2; n++)
			b->wave_cells[n] = (uint16_t)(wave[2 * n] | (wave[2 * n + 1] << 8));
	free(owned);
	if (!b->flash || !b->wave_cells || !b->sdram)
		return false;
	const uint8_t *image = roms->program_rom;
	if (sd90)
	{
		memset(b->flash, 0xff, b->flash_size);
		memcpy(b->flash, image, roms->program_rom_size);
	}
	else
		for (uint32_t n = 0; n < b->flash_size; n += 2)
		{
			b->flash[n] = image[n + 1];
			b->flash[n + 1] = image[n];
		}
	space_init(&b->wave, 16, space_pulled_up, b);
	if (!space_map_memory(&b->wave, 0, 0x2000000, b->wave_cells, SD_WAVE_ROM_SIZE / 2, false))
		return false;

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		NULL, NULL, NULL, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_set_model(&b->cpu, SH2_MODEL_SH7709);
	const sh2_bus_ext_t ext = { bus_read_port32, bus_write_port32, NULL, NULL, NULL, NULL };
	sh2_set_bus_ext(&b->cpu, &ext);
	sh2_map(&b->cpu, 0x00000000, b->flash_size, b->flash, false);
	sh2_map(&b->cpu, SD_SDRAM_BASE, SD_SDRAM_SIZE, b->sdram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	flash_init(&b->fl, b->flash, b->flash_size, b->sd90 ? SD90_FLASH_DEVICE : SD80_FLASH_DEVICE);
	flash_set_parameter_blocks(&b->fl, 0x10000);

	xv_link_t link0 = { chip0_irq, chip0_switches, chip0_led, chip0_lcd, b };
	xv_link_t link1 = { chip1_irq, NULL, NULL, NULL, b };
	if (!xv_init(&b->chip[0], &link0, &b->jit, &b->wave.bus, SD_XV_CLOCK) || !xv_init(&b->chip[1], &link1, &b->jit, &b->wave.bus, SD_XV_CLOCK))
		return false;
	xv_set_link(&b->chip[0], &b->chip[1]);
	mr_init(&b->mr, &b->jit);
	lcd_init(&b->lcd);
	st7565_init(&b->glcd, 128, 64, 131, -1);
	return true;
}

void sd_release(sd_t *b)
{
	sh2_jit_detach(&b->cpu);
	mr_release(&b->mr);
	xv_release(&b->chip[1]);
	xv_release(&b->chip[0]);
	free(b->sdram);
	free(b->wave_cells);
	free(b->flash);
	b->sdram = NULL;
	b->wave_cells = NULL;
	b->flash = NULL;
}

static bool settings_record(const uint8_t *record)
{
	return !memcmp(record, SD90_FACTORY_RECORD, 0x10) && !memcmp(record + 0x18, SD90_FACTORY_RECORD, 0x10);
}

/* the newest settings record, NULL with none */
static const uint8_t *newest_record(const sd_t *b)
{
	const uint8_t *newest = NULL;
	for (uint32_t at = 0; at + SD90_RECORD_SIZE <= SD90_SETTINGS_SIZE; at += SD90_RECORD_SIZE)
	{
		const uint8_t *record = b->flash + SD90_SETTINGS + at;
		if (!settings_record(record))
			break;
		newest = record;
	}
	return newest;
}

/* the MIDI Start Up of the newest settings record, USB with none */
static bool usb_start_mode(const sd_t *b)
{
	const uint8_t *record = newest_record(b);
	return !record || !(record[SD90_SETTINGS_OFFSET] & SD90_START_UP_MIDI);
}

void sd_reset(sd_t *b)
{
	analog_stage_reset(&b->analog);
	b->cpu_overshoot = 0;
	b->cycle_acc = 0;
	b->step_acc = 0;
	b->frame = 0;
	b->stable_since = 0;
	b->code_flush = false;
	b->tg_reset = true;
	b->dac_reset = !b->sd90;
	b->amute = !b->sd90;
	b->uipc_step = 0;
	b->usb_state = 0;
	memset(b->usb_reg, 0, sizeof(b->usb_reg));
	usb_flush(b);
	b->ipc_online = false;
	b->ipc_announce = 0;
	b->ipc_control = -1;
	b->ipc_waiting = false;
	b->ipc_status = 0;
	b->ipc_byte = 0;
	b->ipc_index = 0;
	memset(b->ipc_tx, 0, sizeof(b->ipc_tx));
	b->ipc_tx_count = 0;
	b->ipc_tx_event = false;
	b->usb_reason = 0;
	b->usb_out_count = 0;
	memset(b->usb_out, 0, sizeof(b->usb_out));
	b->usb_host_count = 0;
	memset(b->usb_host_buffer, 0, sizeof(b->usb_host_buffer));
	b->usb_ring_full = false;
	b->usb_reply = false;
	b->usb_configured = false;
	mr_release(&b->mr);
	mr_init(&b->mr, &b->jit);
	memset(b->mr3_in, 0, sizeof(b->mr3_in));
	b->encoder_phase = 0;
	b->dial_pending = 0;
	for (int i = 0; i < 3; i++)
	{
		b->knob_pending[i] = 0;
		b->knob_latched[i] = false;
		b->knob_up[i] = false;
	}
	b->leds = 0;
	midi_queue_reset(&b->midi);
	b->usb_start = b->sd90 && usb_start_mode(b);
	flash_reset(&b->fl);
	sh2_bypass(&b->cpu, NULL, false);
	xv_reset(&b->chip[0]);
	xv_reset(&b->chip[1]);
	lcd_reset(&b->lcd);
	st7565_reset(&b->glcd);
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	b->display_seen = b->glcd.generation;
	sh2_reset(&b->cpu);
	sh2_jit_flush(&b->cpu);
}

/* ---------------------------------------------------------------- the frame */

static bool usb_take(sd_t *b, int cable, uint8_t byte)
{
	if (!usb_link(b))
		return true;
	if (b->usb_count >= SD_USB_PACKETS)
		return false;
	uint8_t packet[4];
	if (usb_midi_take(&b->usb_in[cable], cable, byte, packet))
	{
		b->usb_packets[(b->usb_head + b->usb_count) % SD_USB_PACKETS] =
			(uint32_t)packet[0] << 24 | (uint32_t)packet[1] << 16 | (uint32_t)packet[2] << 8 | packet[3];
		b->usb_count++;
	}
	return true;
}

static bool midi_take(void *user, int port, uint8_t byte)
{
	sd_t *b = user;
	if (usb_mode(b))
		return usb_take(b, port, byte);
	const int channel = port == 1 ? SH7709_SCIF : b->sd90 ? SH7709_IRDA : SH7709_SCI;
	if (sh7709_sci_rx_room(&b->cpu, channel) <= 0)
		return false;
	sh2_sci_rx(&b->cpu, channel, byte);
	return true;
}

static bool display_changed(sd_t *b)
{
	if (b->sd90)
	{
		if (b->glcd.generation == b->display_seen)
			return false;
		b->display_seen = b->glcd.generation;
		return true;
	}
	if (!memcmp(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen)))
		return false;
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	return true;
}

void sd_run_frame(sd_t *b)
{
	if (b->sd90 && !b->frame)
		b->usb_start = usb_start_mode(b);
	b->midi.unpaced = usb_mode(b);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	if (!b->sd90)
		lcd_advance(&b->lcd, 1000000000u / SD_RATE);

	b->cycle_acc += b->cpu_clock;
	const uint64_t cycles = b->cycle_acc / SD_RATE;
	b->cycle_acc -= cycles * SD_RATE;
	const int64_t target = (int64_t)cycles - b->cpu_overshoot;
	int64_t ran = 0;
	while (ran < target)
		ran += sh2_run(&b->cpu, (int)(target - ran));
	b->cpu_overshoot = ran > target ? (uint32_t)(ran - target) : 0;
	if (b->code_flush)
	{
		b->code_flush = false;
		sh2_jit_flush(&b->cpu);
	}

	ipc_frame(b);
	usb_frame(b);

	b->step_acc += SD_STEP_HZ;
	if (b->step_acc >= SD_RATE)
	{
		b->step_acc -= SD_RATE;
		if (b->sd90)
			step_knobs(b);
		else
			step_encoder(b);
	}

	xv_run_frame(&b->chip[0]);
	if (b->sd90)
	{
		b->mr3_in[0] = xv_output(&b->chip[0], 0);
		b->mr3_in[1] = xv_output(&b->chip[0], 1);
		for (int lane = 0; lane < 8; lane++)
			mr_set_input(&b->mr, lane, lane < 2 ? b->mr3_in[lane] >> 1 : b->mr3_in[lane]);
		mr_run_sample(&b->mr);
	}

	if (display_changed(b))
		b->stable_since = b->frame;
	if (b->analog.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = xv_output(&b->chip[0], n);
		analog_stage_run(&b->analog, words, xv_sample_rate(&b->chip[0]));
	}
	b->frame++;
}

bool sd_idle(const sd_t *b)
{
	const bool on = b->sd90 ? b->glcd.display_on : b->lcd.out.display_on;
	return on && b->frame - b->stable_since >= (uint64_t)SD_RATE * SD_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t SD80_KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, 1 }, { SCEMU_BUTTON_DRUM, 3 }, { SCEMU_BUTTON_ENTER, 8 }, { SCEMU_BUTTON_CURSOR_RIGHT, 9 },
	{ SCEMU_BUTTON_PART_LEFT, 10 }, { SCEMU_BUTTON_EFFECTS, 11 }, { SCEMU_BUTTON_PREVIEW, 16 }, { SCEMU_BUTTON_SHIFT, 17 },
	{ SCEMU_BUTTON_PART_RIGHT, 18 }, { SCEMU_BUTTON_SYSTEM, 19 },
};

static const matrix_key_t SD90_KEYS[] =
{
	{ SCEMU_BUTTON_ENTER, 0 }, { SCEMU_BUTTON_EXIT, 1 }, { SCEMU_BUTTON_PART_RIGHT, 2 }, { SCEMU_BUTTON_PART_LEFT, 3 },
	{ SCEMU_BUTTON_PREVIEW, 8 }, { SCEMU_BUTTON_SHIFT, 9 }, { SCEMU_BUTTON_EFFECTS, 10 }, { SCEMU_BUTTON_DRUM, 11 },
	{ SCEMU_BUTTON_PAGE_DOWN, 18 }, { SCEMU_BUTTON_PAGE_UP, 19 }, { SCEMU_BUTTON_SYSTEM, 24 }, { SCEMU_BUTTON_BYPASS, 25 },
	{ SCEMU_BUTTON_EDIT, 26 }, { SCEMU_BUTTON_SELECT, 27 }, { SCEMU_BUTTON_TRACK_DOWN, 32 }, { SCEMU_BUTTON_DIGITAL_IN, 33 },
	{ SCEMU_BUTTON_LINE_IN, 34 }, { SCEMU_BUTTON_MIC_GUITAR, 35 }, { SCEMU_BUTTON_ALL, 37 },
};

void sd_button(sd_t *b, scemu_button_t button, bool down)
{
	const int code = b->sd90 ? matrix_find(MATRIX_KEYS(SD90_KEYS), button) : matrix_find(MATRIX_KEYS(SD80_KEYS), button);
	if (code >= 0)
		matrix_set_bits(&b->switches, code, down);
}

void sd_dial(sd_t *b, int steps)
{
	if (b->sd90)
		sd_knob(b, 0, steps);
	else
		b->dial_pending += steps;
}

void sd_knob(sd_t *b, int knob, int steps)
{
	if (b->sd90 && knob >= 0 && knob < SD_KNOBS)
		b->knob_pending[knob] += steps;
}

int sd_knob_count(const sd_t *b)
{
	return b->sd90 ? SD_KNOBS : 0;
}

void sd_set_usb_host(sd_t *b, bool on)
{
	b->usb_host = on;
	if (!on)
		usb_flush(b);
}

bool sd_clear_memory(sd_t *b)
{
	if (!b->sd90)
		return true;
	memset(b->flash + SD90_PARAMETER_BASE, 0xff, SD90_PARAMETER_SIZE);
	sh2_jit_flush(&b->cpu);
	return true;
}

/* a settings record appended with the MIDI Start Up given, the rest the newest record's or the factory's; the block
 * erased first when it is full */
bool sd_save_start_up(sd_t *b, bool usb)
{
	if (!b->sd90)
		return false;
	uint8_t record[SD90_RECORD_SIZE];
	const uint8_t *newest = newest_record(b);
	memcpy(record, newest ? newest : SD90_FACTORY_RECORD, sizeof(record));
	record[SD90_SETTINGS_OFFSET] = (uint8_t)((record[SD90_SETTINGS_OFFSET] & ~SD90_START_UP_MIDI) | (usb ? 0 : SD90_START_UP_MIDI));
	uint32_t at = newest ? (uint32_t)(newest - (b->flash + SD90_SETTINGS)) + SD90_RECORD_SIZE : 0;
	if (at + SD90_RECORD_SIZE > SD90_SETTINGS_SIZE)
	{
		memset(b->flash + SD90_SETTINGS, 0xff, SD90_SETTINGS_SIZE);
		at = 0;
	}
	memcpy(b->flash + SD90_SETTINGS + at, record, sizeof(record));
	sh2_jit_flush(&b->cpu);
	return true;
}

uint32_t sd_leds(const sd_t *b)
{
	return b->leds;
}

void sd_input(sd_t *b, int pair, int32_t left, int32_t right)
{
	if (!b->sd90 || pair < 0 || pair >= SD90_INPUTS)
		return;
	b->mr3_in[2 + 2 * pair] = left;
	b->mr3_in[3 + 2 * pair] = right;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops80_validate_roms(const scemu_roms_t *roms) { return sd80_validate_roms(roms); }
static const char *ops90_validate_roms(const scemu_roms_t *roms) { return sd90_validate_roms(roms); }
static bool ops80_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return sd_init(b, false, roms, config); }
static bool ops90_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return sd_init(b, true, roms, config); }
static void ops_release(void *b) { sd_release(b); }
static void ops_reset(void *b) { sd_reset(b); }
static void ops_run_frame(void *b) { sd_run_frame(b); }
static bool ops_idle(const void *b) { return sd_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const sd_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const sd_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xv_sample_rate(&((const sd_t *)b)->chip[0]); }
static int ops_output_count(const void *b) { return ((const sd_t *)b)->sd90 ? SD90_OUTPUTS : SD80_OUTPUTS; }
static void ops_input(void *b, int pair, int32_t left, int32_t right) { sd_input(b, pair, left, right); }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const sd_t *b = board;
	if (b->sd90)
		return mr_output(&b->mr, pair * 2 + channel);
	if (b->dac_reset || b->amute)
		return 0;
	return b->analog.on ? b->analog.out[pair * 2 + channel] : xv_output(&b->chip[0], pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((sd_t *)b)->analog; }

static midi_queue_t *ops_midi(void *b) { return &((sd_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	sd_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { sd_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return sd_leds(b); }

static const scemu_lcd_t *ops_lcd(void *board)
{
	sd_t *b = board;
	memset(&b->lcd_view, 0, sizeof(b->lcd_view));
	if (b->sd90)
	{
		memset(b->lcd_view.ddram, ' ', sizeof(b->lcd_view.ddram));
		b->lcd_view.display_on = b->glcd.display_on;
		return &b->lcd_view;
	}
	b->lcd_view = b->lcd.out;
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { ((sd_t *)board)->lcd.out.changed = false; }

static bool ops_bitmap(void *board, uint8_t *frame)
{
	sd_t *b = board;
	if (!b->sd90)
		return false;
	st7565_render(&b->glcd, frame, b->glcd.width);
	return true;
}

static uint32_t ops_bitmap_generation(const void *board)
{
	const sd_t *b = board;
	return b->sd90 ? b->glcd.generation : 0;
}

static scemu_display_kind_t ops_display_kind(const void *board)
{
	return ((const sd_t *)board)->sd90 ? SCEMU_DISPLAY_GRAPHIC : SCEMU_DISPLAY_CHARACTER;
}

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	const sd_t *b = board;
	*width = b->sd90 ? b->glcd.width : 0;
	*height = b->sd90 ? b->glcd.height : 0;
}

static void ops_dial(void *b, int steps) { sd_dial(b, steps); }
static void ops_knob(void *b, int knob, int steps) { sd_knob(b, knob, steps); }
static int ops_knob_count(const void *b) { return sd_knob_count(b); }
static void ops_set_computer_switch(void *b, scemu_computer_switch_t sw) { sd_set_usb_host(b, sw == SCEMU_COMPUTER_MAC); }
static bool ops_clear_memory(void *b) { return sd_clear_memory(b); }
static bool ops_save_start_up(void *b, bool usb) { return sd_save_start_up(b, usb); }

/* the save memory cleared, and the machine started again from it to its play page */
static bool ops_factory_reset(void *board)
{
	sd_t *b = board;
	sd_clear_memory(b);
	sd_reset(b);
	const uint64_t limit = (uint64_t)SD_RATE * 60;
	do
		sd_run_frame(b);
	while (!sd_idle(b) && b->frame < limit);
	return sd_idle(b);
}

static size_t ops_nvram_size(const void *board)
{
	const sd_t *b = board;
	return b->flash_size;
}

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const sd_t *b = board;
	if (size < b->flash_size)
		return 0;
	memcpy(buffer, b->flash, b->flash_size);
	return b->flash_size;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	sd_t *b = board;
	if (size != b->flash_size)
		return false;
	memcpy(b->flash, buffer, b->flash_size);
	sh2_jit_flush(&b->cpu);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	sd_t *b = user;
	sh2_bypass(&b->cpu, b->flash, !flash_in_array(&b->fl));
	sh2_jit_flush(&b->cpu);
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	b->display_seen = b->glcd.generation;
	return true;
}

void sd_state_register(sd_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRSD");
	state_var(reg, 1, b->cpu_overshoot);
	state_var(reg, 2, b->cycle_acc);
	state_bool(reg, 3, b->tg_reset);
	state_bool(reg, 4, b->dac_reset);
	state_bool(reg, 5, b->amute);
	state_var(reg, 6, b->uipc_step);
	state_var(reg, 7, b->usb_state);
	state_bool(reg, 8, b->usb_start);
	state_array(reg, 9, b->usb_reg);
	for (int n = 0; n < 3; n++)
		state_field(reg, 1000 + n, b->usb_in, SD_USB_CABLES, msg[n]);
	state_field(reg, 11, b->usb_in, SD_USB_CABLES, count);
	state_field(reg, 12, b->usb_in, SD_USB_CABLES, need);
	state_field(reg, 13, b->usb_in, SD_USB_CABLES, cin);
	state_field(reg, 14, b->usb_in, SD_USB_CABLES, status);
	state_bool_field(reg, 15, b->usb_in, SD_USB_CABLES, sysex);
	state_array(reg, 16, b->usb_packets);
	state_var(reg, 17, b->usb_head);
	state_var(reg, 18, b->usb_count);
	state_bool(reg, 19, b->ipc_online);
	state_var(reg, 20, b->ipc_announce);
	state_var(reg, 21, b->ipc_control);
	state_bool(reg, 22, b->ipc_waiting);
	state_var(reg, 23, b->ipc_status);
	state_var(reg, 24, b->ipc_byte);
	state_var(reg, 25, b->ipc_index);
	state_array(reg, 26, b->ipc_tx);
	state_var(reg, 27, b->ipc_tx_count);
	state_bool(reg, 28, b->ipc_tx_event);
	state_var(reg, 29, b->usb_reason);
	state_var(reg, 30, b->usb_out_count);
	state_array(reg, 31, b->usb_out);
	state_var(reg, 32, b->usb_host_count);
	state_array(reg, 33, b->usb_host_buffer);
	state_bool(reg, 34, b->usb_ring_full);
	state_bool(reg, 35, b->usb_reply);
	state_bool(reg, 36, b->usb_configured);
	state_var(reg, 37, b->switches);
	state_var(reg, 38, b->leds);
	state_var(reg, 39, b->step_acc);
	state_var(reg, 40, b->dial_pending);
	state_var(reg, 41, b->encoder_phase);
	state_array(reg, 42, b->knob_pending);
	state_array(reg, 43, b->knob_latched);
	state_array(reg, 44, b->knob_up);
	state_var(reg, 45, b->frame);
	state_var(reg, 46, b->stable_since);

	state_chunk(reg, "SH3 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "SDRM");
	state_block(reg, 1, b->sdram, SD_SDRAM_SIZE);

	state_chunk(reg, "FLSD");
	state_block(reg, 1, b->flash, b->flash_size);
	state_chunk(reg, "FLSH");
	flash_state(&b->fl, reg);

	state_chunk(reg, "XV1 ");
	xv_state(&b->chip[0], reg);

	state_chunk(reg, "XV2 ");
	xv_state(&b->chip[1], reg);

	if (b->sd90)
	{
		state_chunk(reg, "MR3 ");
		mr_state(&b->mr, reg);
	}

	state_chunk(reg, "LCD ");
	if (b->sd90)
		st7565_state(&b->glcd, reg);
	else
		lcd_state(&b->lcd, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { sd_state_register(board, reg); }

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	sd_t *b = board;
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&b->cpu, address & 0x1fffffffu, buffer, count);
		return;
	}
	space_peek(&b->wave, address, buffer, count, width);
}

#define SD_OPS(validate_fn, init_fn, input_fn)                                                                                       \
	{                                                                                                                  \
		.validate_roms = validate_fn, .init = init_fn, .release = ops_release, .reset = ops_reset,                           \
		.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id,                        \
		.sample_rate = ops_sample_rate, .output_count = ops_output_count, .output = ops_output, .analog = ops_analog, .midi = ops_midi,     \
		.set_midi_out = ops_set_midi_out, .button = ops_button, .leds = ops_leds, .lcd = ops_lcd,                      \
		.lcd_ack = ops_lcd_ack, .bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation,                      \
		.display_kind = ops_display_kind, .dial = ops_dial, .nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, \
		.nvram_set = ops_nvram_set, .state_register = ops_state_register, .read = ops_read,                            \
		.bitmap_size = ops_bitmap_size, .input = input_fn, .knob = ops_knob, .knob_count = ops_knob_count,             \
		.set_computer_switch = ops_set_computer_switch, .clear_memory = ops_clear_memory,                              \
		.save_start_up = ops_save_start_up, .factory_reset = ops_factory_reset,                                        \
	}

const scemu_board_ops_t sd80_board_ops = SD_OPS(ops80_validate_roms, ops80_init, NULL);
const scemu_board_ops_t sd90_board_ops = SD_OPS(ops90_validate_roms, ops90_init, ops_input);
