#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "board/sd.h"
#include "board/model.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include <new>

namespace scemu::board
{

constexpr uint32_t XV0_BASE = 0x14000000u;
constexpr uint32_t XV1_BASE = 0x15000000u;
constexpr uint32_t XV_WINDOW = 0x200u;
constexpr uint32_t AREA6_A = 0x18000000u;
constexpr uint32_t SD80_UIPC_RX = 0x19000000u;
constexpr uint32_t SD90_USB = 0x18800000u;
constexpr uint32_t AREA6_WINDOW = 0x40u;
constexpr uint32_t SD80_UIPC_TX = 0x18000000u;
constexpr uint32_t IPC_STATUS = 2u;
constexpr int IPC_WAITING = 0x01;
constexpr int IPC_PACKET_START = 0x04;
constexpr int IPC_TAG_MIDI = 0x40;
constexpr int IPC_HOST_ON = 0x00;
constexpr int IPC_HOST_OFF = 0x01;
constexpr uint32_t IPC_ANNOUNCE_FRAMES = 4410u;
constexpr int USB_RUNNING = 0xff;
constexpr int USB_REASON = 0x08;
constexpr int USB_OPEN = 0x09;
constexpr int USB_HOST_REASON = 0x0a;
constexpr int USB_FLAGS = 0x0c;
constexpr int USB_COUNT = 0x0d;
constexpr int USB_DATA = 0x10;
constexpr int USB_MESSAGE_WORDS = 8;
constexpr int USB_REASON_STATE = 1;
constexpr int USB_STATE_CONFIGURED = 6;

constexpr int SD90_SETTINGS_OFFSET = 0x10;
constexpr int SD90_START_UP_MIDI = 0x40;

struct SdSetting
{
	const char *key;
	int bit;
	int width;
	int max;
};

constexpr SdSetting SD_SETTINGS[] = { { "tx_edit", 4, 1, 1 }, { "inst_startup", 15, 2, 2 } };
constexpr uint32_t SD80_RECORD_SIZE = 0x26u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

static const uint8_t SD90_FACTORY_RECORD[0x28] =
{
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf,
	0x02, 0x04, 0x28, 0x5e, 0x7f, 0x3c, 0x00, 0x00,
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf
};

static const uint8_t UIPC_ANNOUNCEMENT[2] = { 0xaa, 0x00 };

const char *Sd80::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != SD80_FLASH_SIZE)
		return "program flash must be 2 MB";
	return WAVE_SET_SD.check(roms);
}

const char *Sd90::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || (roms->program_rom_size != SD90_FLASH_IMAGE_SIZE && roms->program_rom_size != SD90_FLASH_SIZE))
		return "flash must be the 3 MB image or the whole 4 MB part";
	return WAVE_SET_SD.check(roms);
}

/* ---------------------------------------------------------------- the ports */

static bool port_pin(uint32_t data, uint32_t ctrl, int bit)
{
	return ((ctrl >> (2 * bit)) & 3) != 1 || ((data >> bit) & 1);
}

void Sd80::tg_reset_w(bool state)
{
	if (state == tg_reset_)
		return;
	tg_reset_ = state;
	chip[0].reset();
	chip[1].reset();
	if (sd90_)
		mr.reset();
}

bool Sd80::enca() const
{
	return encoder_phase_ != 1 && encoder_phase_ != 2;
}

uint8_t Sd80::knob_a() const
{
	uint8_t data = 0xff;
	for (int i = 0; i < 3; i++)
		if (knob_latched_[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

uint8_t Sd80::knob_b() const
{
	uint8_t data = 0xff;
	for (int i = 0; i < 3; i++)
		if (!knob_up_[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

void Sd80::update_knobs()
{
	const uint8_t a = knob_a();
	for (int i = 1; i <= 3; i++)
		sh7709_set_pint(&cpu, i, (a >> i) & 1);
}

uint32_t Sd80::bus_read_port32(void *user, int port)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	if (!b->sd90_)
	{
		if (port == SH7709_PORT_SC)
			return 0xcfu | (b->enca() ? 0x20u : 0) | (b->encoder_phase_ < 2 ? 0x10u : 0);
		return 0;
	}
	if (port == SH7709_PORT_C)
		return b->knob_a();
	if (port == SH7709_PORT_L)
		return b->knob_b();
	if (port == SH7709_PORT_D)
		return b->dix.cdout_level() ? 0x10u : 0;
	return 0;
}

void Sd80::bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	if (!b->sd90_)
	{
		if (port == SH7709_PORT_C)
		{
			b->tg_reset_w(port_pin(data, ctrl, 4));
			b->dac_reset_ = port_pin(data, ctrl, 5);
		}
		else if (port == SH7709_PORT_D)
			b->amute_ = port_pin(data, ctrl, 6);
		return;
	}
	if (port == SH7709_PORT_C)
	{
		for (int i = 0; i < 3; i++)
			if (((ctrl >> (2 * (5 + i))) & 3) == 1 && !((data >> (5 + i)) & 1))
				b->knob_latched_[i] = false;
		b->update_knobs();
	}
	else if (port == SH7709_PORT_E)
		b->tg_reset_w(port_pin(data, ctrl, 2));
	else if (port == SH7709_PORT_D)
	{
		b->dix.pins(port_pin(data, ctrl, 3), port_pin(data, ctrl, 0), port_pin(data, ctrl, 1));
		b->line_in_ = port_pin(data, ctrl, 7);
	}
	else if (port == SH7709_PORT_SC)
	{
		b->dix_jack_ = port_pin(data, ctrl, 5) ? sd90_digital(SD90_PAIR_OPTICAL) : sd90_digital(SD90_PAIR_COAXIAL);
		b->dix.set_lock(b->digital_rate_[b->dix_jack_] != 0);
	}
}

/* ---------------------------------------------------------------- the 1 kHz steps of the encoders */

void Sd80::step_encoder()
{
	if (!dial_pending_)
		return;
	const int step = dial_pending_ > 0 ? 1 : -1;
	const bool was = enca();
	encoder_phase_ = (encoder_phase_ + step) & 3;
	if (!encoder_phase_)
		dial_pending_ -= step;
	if (was != enca())
		cpu.set_irq(SH2_IRQ5, !enca());
}

void Sd80::step_knobs()
{
	for (int i = 0; i < 3; i++)
	{
		if (!knob_pending_[i] || knob_latched_[i])
			continue;
		knob_up_[i] = knob_pending_[i] > 0;
		knob_pending_[i] += knob_up_[i] ? -1 : 1;
		knob_latched_[i] = true;
	}
	update_knobs();
}

/* ---------------------------------------------------------------- area 6 */

uint8_t Sd80::ipc_read(uint32_t address)
{
	if (address < SD80_UIPC_RX)
		return 0;
	if (uipc_step_ < sizeof(UIPC_ANNOUNCEMENT))
	{
		if (address & IPC_STATUS)
			return 0x01;
		return UIPC_ANNOUNCEMENT[uipc_step_++];
	}
	if (!ipc_waiting_)
		return 0;
	if (address & IPC_STATUS)
		return ipc_status_ | IPC_WAITING;
	ipc_waiting_ = false;
	return ipc_byte_;
}

/* USB mode: the SD-80 with a computer on its USB, the SD-90 as it started */
bool Sd80::usb_mode() const
{
	return sd90_ ? usb_start_ : usb_host_;
}

/* the computer's packets reach the firmware: the SD-80's controller has said a computer is on, the SD-90's that its
 * USB is configured */
bool Sd80::usb_link() const
{
	return sd90_ ? usb_configured_ : ipc_online_;
}

void Sd80::usb_deliver(const uint8_t *packet)
{
	const size_t length = usb_midi_length(packet);
	if (packet[0] >> 4 == 0 && length && usb_mode() && (!sd90_ || usb_link()))
		midi_.send(0, packet + 1, length);
}

void Sd80::ipc_write(uint32_t address, uint8_t data)
{
	if (address - SD80_UIPC_TX >= 4 || uipc_step_ < sizeof(UIPC_ANNOUNCEMENT))
		return;
	if (address & IPC_STATUS)
	{
		ipc_tx_[0] = data;
		ipc_tx_count_ = 1;
	}
	else if (ipc_tx_count_ > 0)
	{
		ipc_tx_[ipc_tx_count_++] = data;
		if (ipc_tx_count_ == 4)
		{
			usb_deliver(ipc_tx_);
			ipc_tx_count_ = 0;
		}
	}
	if (ipc_online_)
		ipc_tx_event_ = true;
}

/* a request on an IRQ pin: the line driven and let go, an edge whichever the firmware's ICR1 senses */
void Sd80::irq_pulse(int line)
{
	cpu.set_irq(line, true);
	cpu.set_irq(line, false);
}

uint32_t Sd80::usb_peek() const
{
	return usb_packets_[usb_head_];
}

void Sd80::usb_pop()
{
	usb_head_ = (usb_head_ + 1) % SD_USB_PACKETS;
	usb_count_--;
}

void Sd80::usb_flush()
{
	usb_head_ = 0;
	usb_count_ = 0;
	memset(usb_in_, 0, sizeof(usb_in_));
}

/* the SD-80's controller, a frame at a time: tells the firmware a computer has come or gone, and hands it the
 * computer's packets a byte at a time, each on IRQ3, while it has taken the one before */
void Sd80::ipc_frame()
{
	if (sd90_ || uipc_step_ < sizeof(UIPC_ANNOUNCEMENT))
		return;
	if (ipc_tx_event_)
	{
		ipc_tx_event_ = false;
		irq_pulse(SH2_IRQ2);
	}
	if (usb_host_ != ipc_online_ && ipc_control_ < 0)
	{
		if (usb_host_ && ipc_announce_ < IPC_ANNOUNCE_FRAMES)
			ipc_announce_++;
		else
		{
			ipc_online_ = usb_host_;
			ipc_announce_ = 0;
			ipc_control_ = usb_host_ ? IPC_HOST_ON : IPC_HOST_OFF;
			if (!usb_host_)
			{
				usb_flush();
				ipc_index_ = 0;
			}
		}
	}
	if (ipc_waiting_)
		return;
	if (ipc_control_ >= 0)
	{
		ipc_status_ = 0;
		ipc_byte_ = ipc_control_;
		ipc_control_ = -1;
	}
	else if (ipc_online_ && usb_count_)
	{
		const uint32_t packet = usb_peek();
		ipc_status_ = IPC_TAG_MIDI | (ipc_index_ ? 0 : IPC_PACKET_START);
		ipc_byte_ = packet >> (24 - 8 * ipc_index_);
		if (++ipc_index_ == 4)
		{
			ipc_index_ = 0;
			usb_pop();
		}
	}
	else
		return;
	ipc_waiting_ = true;
	irq_pulse(SH2_IRQ3);
}

bool Sd80::usb_running() const
{
	return usb_reg_[USB_OPEN] == USB_RUNNING;
}

uint8_t Sd80::usb_read(uint32_t offset) const
{
	if (usb_running())
		switch (offset)
		{
		case USB_REASON:      return usb_reason_;
		case USB_HOST_REASON: return 0;
		case USB_FLAGS:       return 0;
		case USB_COUNT:       return usb_out_count_;
		default:
			if (offset >= USB_DATA)
				return offset - USB_DATA < SD_USB_BUFFER ? usb_out_[offset - USB_DATA] : 0;
			return usb_reg_[offset];
		}
	switch (offset)
	{
	case 0x08: return 1;
	case 0x0a: return 0;
	case 0x0d: return usb_state_;
	case 0x10: return usb_state_ == 3 ? 1 : 0;
	default:   return offset < SD_USB_REGS ? usb_reg_[offset] : 0;
	}
}

/* the host's message: its words to the computer, and reason 3 back once they are taken */
void Sd80::usb_take_message()
{
	const unsigned words = usb_host_count_ < USB_MESSAGE_WORDS ? usb_host_count_ : USB_MESSAGE_WORDS;
	for (unsigned n = 0; n < words; n++)
		usb_deliver(usb_host_buffer_ + 4 * n);
	usb_reply_ = true;
}

void Sd80::usb_write(uint32_t offset, uint8_t data)
{
	if (usb_running())
	{
		if (offset >= USB_DATA)
		{
			if (offset - USB_DATA < SD_USB_BUFFER)
				usb_host_buffer_[offset - USB_DATA] = data;
			return;
		}
		switch (offset)
		{
		case USB_REASON:
			if (!data)
				usb_reason_ = 0;
			break;
		case USB_HOST_REASON:
			if (data == 3)
				usb_take_message();
			break;
		case USB_FLAGS:
			usb_ring_full_ = (data & 1) != 0;
			break;
		case USB_COUNT:
			usb_host_count_ = data;
			break;
		default:
			usb_reg_[offset] = data;
			break;
		}
		return;
	}
	if (offset < SD_USB_REGS)
		usb_reg_[offset] = data;
	if (offset == USB_REASON && data == 0 && usb_state_ < 5)
		usb_state_++;
}

/* the SD-90's controller, a frame at a time: a reason 3 owed, else its USB configured or not as a computer comes or
 * goes in USB mode, else up to eight of the computer's packets as reason 2, each on IRQ2 once the host has cleared the
 * last reason, the packets held while its ring is nearly full */
void Sd80::usb_frame()
{
	if (!sd90_ || !usb_running() || usb_reason_)
		return;
	if (usb_reply_)
	{
		usb_reply_ = false;
		usb_out_count_ = 0;
		usb_reason_ = 3;
	}
	else if ((usb_start_ && usb_host_) != usb_configured_)
	{
		usb_configured_ = !usb_configured_;
		if (!usb_configured_)
			usb_flush();
		usb_out_[0] = usb_configured_ ? 0 : 1;
		usb_out_count_ = USB_STATE_CONFIGURED;
		usb_reason_ = USB_REASON_STATE;
	}
	else if (!usb_ring_full_ && usb_count_)
	{
		unsigned n = 0;
		for (; n < USB_MESSAGE_WORDS && usb_count_; n++)
		{
			const uint32_t packet = usb_peek();
			usb_pop();
			for (int k = 0; k < 4; k++)
				usb_out_[4 * n + k] = packet >> (24 - 8 * k);
		}
		usb_out_count_ = n;
		usb_reason_ = 2;
	}
	else
		return;
	irq_pulse(SH2_IRQ2);
}

/* ---------------------------------------------------------------- the SH-3's bus */

enum { DEV_NONE, DEV_XV0, DEV_XV1, DEV_UIPC, DEV_USB, DEV_MR3, DEV_FLASH };

int Sd80::decode(uint32_t address, uint32_t *offset) const
{
	if (address < flash_size_)
	{
		*offset = address;
		return DEV_FLASH;
	}
	if (address - XV0_BASE < XV_WINDOW)
	{
		*offset = address - XV0_BASE;
		return tg_reset_ ? DEV_NONE : DEV_XV0;
	}
	if (address - XV1_BASE < XV_WINDOW)
	{
		*offset = address - XV1_BASE;
		return tg_reset_ ? DEV_NONE : DEV_XV1;
	}
	if (!sd90_)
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
		return tg_reset_ ? DEV_NONE : DEV_MR3;
	}
	if (address - SD90_USB < AREA6_WINDOW)
	{
		*offset = address - SD90_USB;
		return DEV_USB;
	}
	return DEV_NONE;
}

uint8_t Sd80::bus_read8(void *user, uint32_t address)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_XV0:   return b->chip[0].read(offset);
	case DEV_XV1:   return b->chip[1].read(offset);
	case DEV_UIPC:  return b->ipc_read(offset);
	case DEV_USB:   return b->usb_read(offset);
	case DEV_MR3:   return b->mr.read(offset, 1);
	case DEV_FLASH: return b->fl.read(offset) >> ((offset & 1) ? 0 : 8);
	default:        return 0;
	}
}

uint16_t Sd80::bus_read16(void *user, uint32_t address)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_FLASH: return b->fl.read(offset);
	case DEV_NONE:  return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (hi << 8) | bus_read8(user, address + 1);
	}
	}
}

void Sd80::flash_bus_write(uint32_t offset, uint16_t data)
{
	fl.write(offset, data);
	if (cpu.bypass(flash.get(), !fl.in_array()))
		cpu.jit_remap();
	if (fl.erased)
	{
		fl.erased = false;
		code_flush_ = true;
	}
	cpu.jit_written(offset & ~1u, 2);
}

void Sd80::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_XV0:   b->chip[0].write(offset, data); break;
	case DEV_XV1:   b->chip[1].write(offset, data); break;
	case DEV_UIPC:  b->ipc_write(offset, data); break;
	case DEV_USB:   b->usb_write(offset, data); break;
	case DEV_MR3:   b->mr.write(offset, data, 1); break;
	case DEV_FLASH: b->flash_bus_write(offset, data * 0x101); break;
	default:        break;
	}
}

void Sd80::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_FLASH: b->flash_bus_write(offset, data); break;
	case DEV_MR3:   b->mr.write(offset, data, 2); break;
	case DEV_NONE:  break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

void Sd80::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	if (!b->usb_mode() && channel == (b->sd90_ ? SH7709_IRDA : SH7709_SCI))
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the chips' wiring */

void Sd80::chip0_irq(void *user, bool state)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	b->cpu.set_irq(SH2_IRQ0, state);
}

void Sd80::chip1_irq(void *user, bool state)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	b->cpu.set_irq(SH2_IRQ1, state);
}

uint64_t Sd80::chip0_switches(void *user)
{
	return static_cast<const Sd80 *>(user)->switches_;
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

void Sd80::chip0_led(void *user, unsigned number, uint8_t level)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	int led = -1;
	if (b->sd90_)
		led = number < 32 ? SD90_LEDS[number] : -1;
	else if ((number >> 3) < 3 && (number & 7) < 3)
		led = SD80_LEDS[number >> 3][number & 7];
	if (led < 0)
		return;
	if (level)
		b->leds_ |= 1u << led;
	else
		b->leds_ &= (uint16_t)~(1u << led);
}

void Sd80::chip0_lcd(void *user, unsigned rs, uint8_t data)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	if (b->sd90_)
		b->glcd.write(rs, data);
	else if (rs)
		b->hd44780.data(data);
	else
		b->hd44780.command(data);
}

/* ---------------------------------------------------------------- lifetime */

bool Sd80::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	const bool sd90 = sd90_;
	if (!sd90)
		analog_out.init(&xv_out_circuits[XV_OUT_SD80], &analog_model_);
	cpu_clock_ = sd90 ? SD90_CPU_CLOCK : SD80_CPU_CLOCK;
	midi_.init(&cpu, SD_MIDI_PORTS, SD_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_SD, roms))
		return false;
	const uint8_t *set = waves.data;
	id = wave_hash_add(id, set, SD_WAVE_ROM_SIZE);
	rom_id_ = id;

	flash_size_ = sd90 ? SD90_FLASH_SIZE : SD80_FLASH_SIZE;
	flash.reset(new (std::nothrow) uint8_t[flash_size_]);
	wave_cells.reset(new (std::nothrow) uint16_t[SD_WAVE_ROM_SIZE / 2]);
	sdram.reset(new (std::nothrow) uint8_t[SD_SDRAM_SIZE]());
	if (wave_cells)
		for (size_t n = 0; n < SD_WAVE_ROM_SIZE / 2; n++)
			wave_cells[n] = set[2 * n] | (set[2 * n + 1] << 8);
	if (!flash || !wave_cells || !sdram)
		return false;
	const uint8_t *image = static_cast<const uint8_t *>(roms->program_rom);
	if (sd90)
	{
		memset(flash.get(), 0xff, flash_size_);
		memcpy(flash.get(), image, roms->program_rom_size);
	}
	else
		for (uint32_t n = 0; n < flash_size_; n += 2)
		{
			flash[n] = image[n + 1];
			flash[n + 1] = image[n];
		}
	wave.init(16, space_pulled_up, this);
	if (!wave.map_memory(0, 0x2000000, wave_cells.get(), SD_WAVE_ROM_SIZE / 2, false))
		return false;

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		nullptr, nullptr, nullptr, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.set_model(SH2_MODEL_SH7709);
	const Sh2::BusExt ext = { bus_read_port32, bus_write_port32, nullptr, nullptr, nullptr, nullptr };
	cpu.set_bus_ext(&ext);
	cpu.map(0x00000000, flash_size_, flash.get(), false);
	cpu.map(SD_SDRAM_BASE, SD_SDRAM_SIZE, sdram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	fl.init(flash.get(), flash_size_, sd90_ ? SD90_FLASH_DEVICE : SD80_FLASH_DEVICE);
	fl.set_parameter_blocks(0x10000);

	Xv::Link link0 = { chip0_irq, chip0_switches, chip0_led, chip0_lcd, this };
	Xv::Link link1 = { chip1_irq, nullptr, nullptr, nullptr, this };
	if (!chip[0].init(&link0, &jit_, &wave.bus, SD_XV_CLOCK) || !chip[1].init(&link1, &jit_, &wave.bus, SD_XV_CLOCK))
		return false;
	chip[0].set_link(&chip[1]);
	mr.init(&jit_);
	hd44780.init();
	glcd.init(128, 64, 131, -1);
	return true;
}

static bool settings_record(const uint8_t *record)
{
	return !memcmp(record, SD90_FACTORY_RECORD, 0x10) && !memcmp(record + 0x18, SD90_FACTORY_RECORD, 0x10);
}

/* the newest settings record, nullptr with none */
const uint8_t *Sd80::newest_record() const
{
	const uint8_t *newest = nullptr;
	for (uint32_t at = 0; at + SD90_RECORD_SIZE <= SD90_SETTINGS_SIZE; at += SD90_RECORD_SIZE)
	{
		const uint8_t *record = flash.get() + SD90_SETTINGS + at;
		if (!settings_record(record))
			break;
		newest = record;
	}
	return newest;
}

/* the newest settings record of the model's own tag, the SD-80's or the SD-90's, nullptr with none */
uint8_t *Sd80::own_record() const
{
	static const uint8_t SD80_TAG[0x10] = { 'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '8', 0x44, 0xbb, 0x50, 0xaf };
	const uint8_t *tag = sd90_ ? SD90_FACTORY_RECORD : SD80_TAG;
	const uint32_t size = sd90_ ? SD90_RECORD_SIZE : SD80_RECORD_SIZE;
	uint8_t *newest = nullptr;
	for (uint32_t at = 0; at + size <= SD90_SETTINGS_SIZE; at += size)
	{
		uint8_t *record = flash.get() + SD90_SETTINGS + at;
		if (memcmp(record, tag, 0x10) || memcmp(record + size - 0x10, tag, 0x10))
			break;
		newest = record;
	}
	return newest;
}

static const SdSetting *sd_setting(const char *key)
{
	for (const SdSetting &s : SD_SETTINGS)
		if (!strcmp(s.key, key))
			return &s;
	return nullptr;
}

static int settings_get(const uint8_t *settings, const SdSetting &s)
{
	int value = 0;
	for (int k = s.bit; k < s.bit + s.width; k++)
		value = value << 1 | (settings[k >> 3] >> (7 - (k & 7)) & 1);
	return value;
}

static void settings_put(uint8_t *settings, const SdSetting &s, int value)
{
	for (int k = s.bit + s.width - 1; k >= s.bit; k--, value >>= 1)
	{
		const uint8_t bit = (uint8_t)(0x80 >> (k & 7));
		settings[k >> 3] = (uint8_t)(value & 1 ? settings[k >> 3] | bit : settings[k >> 3] & ~bit);
	}
}

int Sd80::unit_setting(const char *key) const
{
	const SdSetting *s = sd_setting(key);
	if (!s)
		return -1;
	const uint8_t *record = own_record();
	if (!record && sd90_)
		record = SD90_FACTORY_RECORD;
	return record ? settings_get(record + SD90_SETTINGS_OFFSET, *s) : -1;
}

const char *Sd80::set_unit_setting(const char *key, int value)
{
	const SdSetting *s = sd_setting(key);
	if (!s)
		return "the machine keeps no such setting";
	if (value < 0 || value > s->max)
		return "the value is out of the setting's range";
	uint8_t *record = own_record();
	if (!record && sd90_)
	{
		record = flash.get() + SD90_SETTINGS;
		memcpy(record, SD90_FACTORY_RECORD, SD90_RECORD_SIZE);
	}
	if (!record)
		return "the flash holds no settings record";
	settings_put(record + SD90_SETTINGS_OFFSET, *s, value);
	cpu.jit_flush();
	return nullptr;
}

/* the MIDI Start Up of the newest settings record, USB with none */
bool Sd80::usb_start_mode() const
{
	const uint8_t *record = newest_record();
	return !record || !(record[SD90_SETTINGS_OFFSET] & SD90_START_UP_MIDI);
}

void Sd80::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_acc_ = 0;
	step_acc_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	code_flush_ = false;
	tg_reset_ = true;
	dac_reset_ = true;
	amute_ = true;
	uipc_step_ = 0;
	usb_state_ = 0;
	std::ranges::fill(usb_reg_, 0);
	usb_flush();
	ipc_online_ = false;
	ipc_announce_ = 0;
	ipc_control_ = -1;
	ipc_waiting_ = false;
	ipc_status_ = 0;
	ipc_byte_ = 0;
	ipc_index_ = 0;
	std::ranges::fill(ipc_tx_, 0);
	ipc_tx_count_ = 0;
	ipc_tx_event_ = false;
	usb_reason_ = 0;
	usb_out_count_ = 0;
	std::ranges::fill(usb_out_, 0);
	usb_host_count_ = 0;
	std::ranges::fill(usb_host_buffer_, 0);
	usb_ring_full_ = false;
	usb_reply_ = false;
	usb_configured_ = false;
	mr.drop_code();
	mr.init(&jit_);
	std::ranges::fill(mr3_in_, 0);
	memset(digital_in_, 0, sizeof(digital_in_));
	memset(analog_in_, 0, sizeof(analog_in_));
	dix.reset();
	dix.set_lock(digital_rate_[dix_jack_] != 0);
	encoder_phase_ = 0;
	dial_pending_ = 0;
	for (int i = 0; i < 3; i++)
	{
		knob_pending_[i] = 0;
		knob_latched_[i] = false;
		knob_up_[i] = false;
	}
	leds_ = 0;
	midi_.queue.reset();
	usb_start_ = false;
	fl.reset();
	cpu.bypass(nullptr, false);
	chip[0].reset();
	chip[1].reset();
	hd44780.reset();
	glcd.reset();
	memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
	display_seen_ = glcd.generation;
	cpu.reset();
	cpu.jit_flush();
}

void Sd90::reset()
{
	Sd80::reset();
	dac_reset_ = false;
	amute_ = false;
	usb_start_ = usb_start_mode();
}

/* ---------------------------------------------------------------- the frame */

bool Sd80::usb_take(int cable, uint8_t byte)
{
	if (!usb_link())
		return true;
	if (usb_count_ >= SD_USB_PACKETS)
		return false;
	uint8_t packet[4];
	if (usb_in_[cable].take(cable, byte, packet))
	{
		usb_packets_[(usb_head_ + usb_count_) % SD_USB_PACKETS] =
			(uint32_t)packet[0] << 24 | (uint32_t)packet[1] << 16 | (uint32_t)packet[2] << 8 | packet[3];
		usb_count_++;
	}
	return true;
}

bool Sd80::midi_take(void *user, int port, uint8_t byte)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	if (b->usb_mode())
		return b->usb_take(port, byte);
	const int channel = port == 1 ? SH7709_SCIF : b->sd90_ ? SH7709_IRDA : SH7709_SCI;
	if (sh7709_sci_rx_room(&b->cpu, channel) <= 0)
		return false;
	b->cpu.sci_rx(channel, byte);
	return true;
}

bool Sd80::display_changed()
{
	if (sd90_)
	{
		if (glcd.generation == display_seen_)
			return false;
		display_seen_ = glcd.generation;
		return true;
	}
	if (!memcmp(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_)))
		return false;
	memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
	return true;
}

void Sd80::run_frame()
{
	if (sd90_ && !frame_)
		usb_start_ = usb_start_mode();
	midi_.queue.unpaced = usb_mode();
	midi_.queue.deliver(frame_, midi_take, this);
	if (!sd90_)
		hd44780.advance(1000000000u / SD_RATE);

	cycle_acc_ += cpu_clock_;
	const uint64_t cycles = cycle_acc_ / SD_RATE;
	cycle_acc_ -= cycles * SD_RATE;
	const int64_t target = (int64_t)cycles - cpu_overshoot_;
	int64_t ran = 0;
	while (ran < target)
		ran += cpu.run(target - ran);
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;
	if (code_flush_)
	{
		code_flush_ = false;
		cpu.jit_flush();
	}

	ipc_frame();
	usb_frame();

	step_acc_ += SD_STEP_HZ;
	if (step_acc_ >= SD_RATE)
	{
		step_acc_ -= SD_RATE;
		if (sd90_)
			step_knobs();
		else
			step_encoder();
	}

	chip[0].run_frame();
	if (sd90_)
	{
		mr3_in_[0] = chip[0].output(0);
		mr3_in_[1] = chip[0].output(1);
		/* LINE IN, or the mono MIC/GUITAR jack on both lanes */
		mr3_in_[2] = line_in_ ? analog_in_[0][0] : analog_in_[1][0];
		mr3_in_[3] = line_in_ ? analog_in_[0][1] : analog_in_[1][0];
		const bool digital = dix.receiver_out() && digital_rate_[dix_jack_];
		mr3_in_[4] = digital ? digital_in_[dix_jack_][0] : 0;
		mr3_in_[5] = digital ? digital_in_[dix_jack_][1] : 0;
		mr3_in_[6] = digital_rate_[sd90_digital(SD90_PAIR_USB)] ? digital_in_[sd90_digital(SD90_PAIR_USB)][0] : 0;
		mr3_in_[7] = digital_rate_[sd90_digital(SD90_PAIR_USB)] ? digital_in_[sd90_digital(SD90_PAIR_USB)][1] : 0;
		for (int lane = 0; lane < 8; lane++)
			mr.set_input(lane, lane < 2 ? mr3_in_[lane] >> 1 : mr3_in_[lane]);
		mr.run_sample();
	}

	if (display_changed())
		stable_since_ = frame_;
	if (analog_out.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = chip[0].output(n);
		analog_out.run(words, chip[0].sample_rate());
	}
	frame_++;
}

bool Sd80::idle() const
{
	return hd44780.out.display_on && frame_ - stable_since_ >= (uint64_t)SD_RATE * SD_SETTLE_SECONDS;
}

bool Sd90::idle() const
{
	return glcd.display_on && frame_ - stable_since_ >= (uint64_t)SD_RATE * SD_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey SD80_KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, 1 }, { SCEMU_BUTTON_DRUM, 3 }, { SCEMU_BUTTON_ENTER, 8 }, { SCEMU_BUTTON_CURSOR_RIGHT, 9 },
	{ SCEMU_BUTTON_PART_LEFT, 10 }, { SCEMU_BUTTON_EFFECTS, 11 }, { SCEMU_BUTTON_PREVIEW, 16 }, { SCEMU_BUTTON_SHIFT, 17 },
	{ SCEMU_BUTTON_PART_RIGHT, 18 }, { SCEMU_BUTTON_SYSTEM, 19 },
};

static const MatrixKey SD90_KEYS[] =
{
	{ SCEMU_BUTTON_ENTER, 0 }, { SCEMU_BUTTON_EXIT, 1 }, { SCEMU_BUTTON_PART_RIGHT, 2 }, { SCEMU_BUTTON_PART_LEFT, 3 },
	{ SCEMU_BUTTON_PREVIEW, 8 }, { SCEMU_BUTTON_SHIFT, 9 }, { SCEMU_BUTTON_EFFECTS, 10 }, { SCEMU_BUTTON_DRUM, 11 },
	{ SCEMU_BUTTON_PAGE_DOWN, 18 }, { SCEMU_BUTTON_PAGE_UP, 19 }, { SCEMU_BUTTON_SYSTEM, 24 }, { SCEMU_BUTTON_BYPASS, 25 },
	{ SCEMU_BUTTON_EDIT, 26 }, { SCEMU_BUTTON_SELECT, 27 }, { SCEMU_BUTTON_TRACK_DOWN, 32 }, { SCEMU_BUTTON_DIGITAL_IN, 33 },
	{ SCEMU_BUTTON_LINE_IN, 34 }, { SCEMU_BUTTON_MIC_GUITAR, 35 }, { SCEMU_BUTTON_ALL, 37 },
};

void Sd80::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(SD80_KEYS), button);
	if (code >= 0)
		matrix_set_bits(&switches_, code, down);
}

void Sd90::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(SD90_KEYS), button);
	if (code >= 0)
		matrix_set_bits(&switches_, code, down);
}

void Sd80::dial(int steps)
{
	dial_pending_ += steps;
}

void Sd90::dial(int steps)
{
	knob(0, steps);
}

void Sd90::knob(int which, int steps)
{
	if (which >= 0 && which < SD_KNOBS)
		knob_pending_[which] += steps;
}

int Sd90::knob_count() const
{
	return SD_KNOBS;
}

void Sd80::set_usb_host(bool on)
{
	usb_host_ = on;
	if (!on)
		usb_flush();
}

bool Sd80::clear_memory()
{
	return true;
}

bool Sd90::clear_memory()
{
	memset(flash.get() + SD90_PARAMETER_BASE, 0xff, SD90_PARAMETER_SIZE);
	cpu.jit_flush();
	return true;
}

/* a settings record appended with the MIDI Start Up given, the rest the newest record's or the factory's; the block
 * erased first when it is full */
bool Sd90::save_start_up(bool usb)
{
	uint8_t record[SD90_RECORD_SIZE];
	const uint8_t *newest = newest_record();
	memcpy(record, newest ? newest : SD90_FACTORY_RECORD, sizeof(record));
	record[SD90_SETTINGS_OFFSET] = (record[SD90_SETTINGS_OFFSET] & ~SD90_START_UP_MIDI) | (usb ? 0 : SD90_START_UP_MIDI);
	uint32_t at = newest ? (uint32_t)(newest - (flash.get() + SD90_SETTINGS)) + SD90_RECORD_SIZE : 0;
	if (at + SD90_RECORD_SIZE > SD90_SETTINGS_SIZE)
	{
		memset(flash.get() + SD90_SETTINGS, 0xff, SD90_SETTINGS_SIZE);
		at = 0;
	}
	memcpy(flash.get() + SD90_SETTINGS + at, record, sizeof(record));
	cpu.jit_flush();
	return true;
}

uint32_t Sd80::leds() const
{
	return leds_;
}

void Sd90::input(int pair, int32_t left, int32_t right)
{
	if (pair < 0 || pair >= SD90_INPUTS)
		return;
	if (pair >= SD90_PAIR_OPTICAL)
	{
		digital_in_[sd90_digital(pair)][0] = left;
		digital_in_[sd90_digital(pair)][1] = right;
		return;
	}
	analog_in_[pair][0] = left;
	analog_in_[pair][1] = right;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sd80::type = { Sd80::validate_roms, nullptr, Sd80::create };
const BoardType Sd90::type = { Sd90::validate_roms, nullptr, Sd90::create };

template <class B> std::unique_ptr<B> Sd80::make(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<B> b(new (std::nothrow) B());
	if (!b)
	{
		*error = "out of memory";
		return nullptr;
	}
	if (!b->init(roms, config))
	{
		*error = "machine initialisation failed";
		return nullptr;
	}
	return b;
}

std::unique_ptr<Board> Sd80::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<Sd80>(roms, config, error);
}

std::unique_ptr<Board> Sd90::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<Sd90>(roms, config, error);
}

uint64_t Sd80::frame() const
{
	return frame_;
}
uint64_t Sd80::rom_id() const
{
	return rom_id_;
}
uint32_t Sd80::sample_rate() const
{
	return chip[0].sample_rate();
}
int Sd80::output_count() const
{
	return SD80_OUTPUTS;
}

int Sd90::output_count() const
{
	return SD90_OUTPUTS;
}

/* OPTICAL IN or COAXIAL IN: the receiver locks at the rates it takes; USB IN: the computer streaming at the system
 * rate; the frames come at the machine's rate */
const char *Sd90::set_digital_input(int pair, uint32_t rate, bool emphasis)
{
	(void)emphasis;
	if (pair == SD90_PAIR_USB ? rate && rate != 44100 && rate != 48000
	                          : rate && rate != 32000 && rate != 44100 && rate != 48000 && rate != 88200 && rate != 96000)
		return pair == SD90_PAIR_USB ? "the computer's audio runs at 44100 or 48000 Hz"
		                             : "a digital input runs at 32000, 44100, 48000, 88200 or 96000 Hz";
	digital_rate_[sd90_digital(pair)] = rate;
	dix.set_lock(digital_rate_[dix_jack_] != 0);
	return nullptr;
}

int32_t Sd90::output(int pair, int channel) const
{
	return mr.output_word(pair * 2 + channel);
}

int32_t Sd80::output(int pair, int channel) const
{
	if (dac_reset_ || amute_)
		return 0;
	return analog_out.on ? analog_out.out[pair * 2 + channel] : chip[0].output(pair * 2 + channel);
}

analog::Stage *Sd80::analog()
{
	return &analog_out;
}

MidiQueue *Sd80::midi()
{
	return &midi_.queue;
}

void Sd80::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Sd80::lcd()
{
	lcd_view_ = {};
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

const scemu_lcd_t *Sd90::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	lcd_view_.display_on = glcd.display_on;
	return &lcd_view_;
}

void Sd80::lcd_ack()
{
	hd44780.out.changed = false;
}

bool Sd90::bitmap(uint8_t *frame)
{
	glcd.render(frame, glcd.width);
	return true;
}

uint32_t Sd90::bitmap_generation() const
{
	return glcd.generation;
}

scemu_display_kind_t Sd80::display_kind() const
{
	return SCEMU_DISPLAY_CHARACTER;
}

scemu_display_kind_t Sd90::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}

core::Size Sd80::bitmap_size() const
{
	return { 0, 0 };
}

core::Size Sd90::bitmap_size() const
{
	return { glcd.width, glcd.height };
}

void Sd80::set_computer_switch(scemu_computer_switch_t sw)
{
	set_usb_host(sw == SCEMU_COMPUTER_MAC);
}

/* the save memory cleared, and the machine started again from it to its play page */
bool Sd80::factory_reset()
{
	clear_memory();
	reset();
	const uint64_t limit = (uint64_t)SD_RATE * 60;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

size_t Sd80::nvram_size() const
{
	return flash_size_;
}

size_t Sd80::nvram_get(void *buffer, size_t size) const
{
	if (size < flash_size_)
		return 0;
	memcpy(buffer, flash.get(), flash_size_);
	return flash_size_;
}

bool Sd80::nvram_set(const void *buffer, size_t size)
{
	if (size != flash_size_)
		return false;
	memcpy(flash.get(), buffer, flash_size_);
	cpu.jit_flush();
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Sd80::state_restored(void *user)
{
	Sd80 *b = static_cast<Sd80 *>(user);
	b->cpu.bypass(b->flash.get(), !b->fl.in_array());
	b->cpu.jit_flush();
	memcpy(b->lcd_seen_, b->hd44780.out.ddram, sizeof(b->lcd_seen_));
	b->display_seen_ = b->glcd.generation;
	if (b->sd90_)
		b->dix.set_lock(b->digital_rate_[b->dix_jack_] != 0);
	return true;
}

void Sd80::state_board(StateRegistry *reg)
{
	reg->chunk("BRSD");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_acc_);
	reg->flag(3, tg_reset_);
	reg->flag(4, dac_reset_);
	reg->flag(5, amute_);
	reg->var(6, uipc_step_);
	reg->var(7, usb_state_);
	reg->flag(8, usb_start_);
	reg->array(9, usb_reg_);
	for (int n = 0; n < 3; n++)
		reg->field(1000 + n, usb_in_, SD_USB_CABLES, &usb_in_[0].msg[n]);
	reg->field(11, usb_in_, SD_USB_CABLES, &usb_in_[0].count);
	reg->field(12, usb_in_, SD_USB_CABLES, &usb_in_[0].need);
	reg->field(13, usb_in_, SD_USB_CABLES, &usb_in_[0].cin);
	reg->field(14, usb_in_, SD_USB_CABLES, &usb_in_[0].status);
	reg->flag_field(15, usb_in_, SD_USB_CABLES, &usb_in_[0].sysex);
	reg->array(16, usb_packets_);
	reg->var(17, usb_head_);
	reg->var(18, usb_count_);
	reg->flag(19, ipc_online_);
	reg->var(20, ipc_announce_);
	reg->var(21, ipc_control_);
	reg->flag(22, ipc_waiting_);
	reg->var(23, ipc_status_);
	reg->var(24, ipc_byte_);
	reg->var(25, ipc_index_);
	reg->array(26, ipc_tx_);
	reg->var(27, ipc_tx_count_);
	reg->flag(28, ipc_tx_event_);
	reg->var(29, usb_reason_);
	reg->var(30, usb_out_count_);
	reg->array(31, usb_out_);
	reg->var(32, usb_host_count_);
	reg->array(33, usb_host_buffer_);
	reg->flag(34, usb_ring_full_);
	reg->flag(35, usb_reply_);
	reg->flag(36, usb_configured_);
	reg->var(37, switches_);
	reg->var(38, leds_);
	reg->var(39, step_acc_);
	reg->var(40, dial_pending_);
	reg->var(41, encoder_phase_);
	reg->array(42, knob_pending_);
	reg->array(43, knob_latched_);
	reg->array(44, knob_up_);
	reg->var(45, frame_);
	reg->var(46, stable_since_);

	reg->chunk("SH3 ");
	cpu.state(reg);

	reg->chunk("SDRM");
	reg->block(1, sdram.get(), SD_SDRAM_SIZE);

	reg->chunk("FLSD");
	reg->block(1, flash.get(), flash_size_);
	reg->chunk("FLSH");
	fl.state(reg);

	reg->chunk("XV1 ");
	chip[0].state(reg);

	reg->chunk("XV2 ");
	chip[1].state(reg);
}

void Sd80::state_end(StateRegistry *reg)
{
	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

void Sd80::state_register(StateRegistry *reg)
{
	state_board(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	state_end(reg);
}

void Sd90::state_register(StateRegistry *reg)
{
	state_board(reg);

	reg->chunk("MR3 ");
	mr.state(reg);

	reg->chunk("LCD ");
	glcd.state(reg);

	reg->chunk("DIX ");
	dix.state(reg);
	reg->var(20, dix_jack_);
	reg->flag(21, line_in_);
	reg->block(23, &analog_in_[0][0], 4);

	state_end(reg);
}

void Sd80::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&cpu, address & 0x1fffffffu, buffer, count);
		return;
	}
	wave.peek(address, buffer, count, width);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_SD90[] = { { "OUTPUT 1", "out1", true, false }, { "OUTPUT 2", "out2", false, false }, { "DIGITAL OUT", "digital", false, true },
                                         { "REC OUT", "rec", false, false } };
const scemu_pair_t IN_SD90[] = { { "LINE IN", "line", true, false }, { "MIC/GUITAR", "mic", true, false },
                                        { "OPTICAL IN", "digital", true, true }, { "COAXIAL IN", "coaxial", true, true }, { "USB", "usb", true, true } };
const scemu_midi_port_t MIDI_IN_SD[] = { { "PART A", "a" }, { "PART B", "b" } };

const Model MODELS[] = {
	{ 11, { SCEMU_MODEL("sd80", "SD-80", "SD"), .emulated = true, SCEMU_PAIRS(OUT_TWO, 2), SCEMU_MIDI(MIDI_IN_SD, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .usb = true },
	  &Sd80::type, 19, 0, 0, true, false, false },
	{ 12, { SCEMU_MODEL("sd90", "SD-90", "SD"), .emulated = true, SCEMU_PAIRS(OUT_SD90, 4), .inputs = IN_SD90, .input_count = 5, SCEMU_MIDI(MIDI_IN_SD, MIDI_OUT_ONE),
		  .usb = true, .cd_input = true },
	  &Sd90::type, 20, 0, 0, true, false, false },
};

}

extern const Models sd_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
