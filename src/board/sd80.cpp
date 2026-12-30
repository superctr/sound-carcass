#include <cstring>
#include "board/sd80.h"
#include "board/model.h"
#include "board/matrix.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr uint32_t UIPC_TX = 0x18000000u;
constexpr uint32_t UIPC_RX = 0x19000000u;
constexpr uint32_t IPC_STATUS = 2u;
constexpr int IPC_WAITING = 0x01;
constexpr int IPC_PACKET_START = 0x04;
constexpr int IPC_TAG_MIDI = 0x40;
constexpr int IPC_HOST_ON = 0x00;
constexpr int IPC_HOST_OFF = 0x01;
constexpr uint32_t IPC_ANNOUNCE_FRAMES = 4410u;

using namespace scemu::cpu;
using namespace scemu::periph;

static const uint8_t UIPC_ANNOUNCEMENT[2] = { 0xaa, 0x00 };

const char *Sd80::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != SD80_FLASH_SIZE)
		return "program flash must be 2 MB";
	return WAVE_SET_SD.check(roms);
}

const uint8_t *Sd80::record_tag()
{
	static const uint8_t TAG[0x10] = { 'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '8', 0x44, 0xbb, 0x50, 0xaf };
	return TAG;
}

/* ---------------------------------------------------------------- the ports */

uint32_t Sd80::port_read(int port) const
{
	if (port == SH7709_PORT_SC)
		return 0xcfu | (enca() ? 0x20u : 0) | (encoder_phase_ < 2 ? 0x10u : 0);
	return 0;
}

void Sd80::port_write(int port, uint32_t data, uint32_t ctrl)
{
	if (port == SH7709_PORT_C)
	{
		tg_reset_w(sd_port_pin(data, ctrl, 4));
		dac_reset_ = sd_port_pin(data, ctrl, 5);
	}
	else if (port == SH7709_PORT_D)
		amute_ = sd_port_pin(data, ctrl, 6);
}

/* ---------------------------------------------------------------- the 1 kHz steps of the encoder */

bool Sd80::enca() const
{
	return encoder_phase_ != 1 && encoder_phase_ != 2;
}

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

/* ---------------------------------------------------------------- area 6: the USB controller's mailboxes */

int Sd80::decode_area6(uint32_t address, uint32_t *offset) const
{
	if (address - UIPC_TX < 4 || address - UIPC_RX < 4)
	{
		*offset = address;
		return SD_DEV_UIPC;
	}
	return SD_DEV_NONE;
}

uint8_t Sd80::area6_read(int dev, uint32_t offset)
{
	(void)dev;
	return ipc_read(offset);
}

void Sd80::area6_write(int dev, uint32_t offset, uint8_t data)
{
	(void)dev;
	ipc_write(offset, data);
}

uint8_t Sd80::ipc_read(uint32_t address)
{
	if (address < UIPC_RX)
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

void Sd80::ipc_write(uint32_t address, uint8_t data)
{
	if (address - UIPC_TX >= 4 || uipc_step_ < sizeof(UIPC_ANNOUNCEMENT))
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

/* the controller, a frame at a time: tells the firmware a computer has come or gone, and hands it the computer's
 * packets a byte at a time, each on IRQ3, while it has taken the one before */
void Sd80::ipc_frame()
{
	if (uipc_step_ < sizeof(UIPC_ANNOUNCEMENT))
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

/* ---------------------------------------------------------------- chip #0's lamps and display */

static const int8_t SD80_LEDS[3][3] =
{
	{ SCEMU_SD_LED_GS, SCEMU_SD_LED_MIDI, SCEMU_SD_LED_SYSTEM },
	{ SCEMU_SD_LED_NATIVE, SCEMU_SD_LED_USB, SCEMU_SD_LED_EFFECTS },
	{ SCEMU_SD_LED_GM2, SCEMU_SD_LED_PREVIEW, SCEMU_SD_LED_INST_DRUM }
};

int Sd80::led(unsigned number)
{
	return (number >> 3) < 3 && (number & 7) < 3 ? SD80_LEDS[number >> 3][number & 7] : -1;
}

void Sd80::lcd_write(unsigned rs, uint8_t data)
{
	if (rs)
		hd44780.data(data);
	else
		hd44780.command(data);
}

/* ---------------------------------------------------------------- lifetime */

/* the dump with its words swapped */
void Sd80::load_flash(const uint8_t *image, size_t size)
{
	(void)size;
	for (uint32_t n = 0; n < flash_size_; n += 2)
	{
		flash[n] = image[n + 1];
		flash[n + 1] = image[n];
	}
}

bool Sd80::init_parts()
{
	analog_out.init(&analog::xv_out_circuits[analog::XV_OUT_SD80], &analog_model_);
	hd44780.init();
	return true;
}

void Sd80::reset_parts()
{
	hd44780.reset();
	memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
}

/* ---------------------------------------------------------------- the frame */

void Sd80::frame_begin()
{
	hd44780.advance(1000000000u / SD_RATE);
}

void Sd80::frame_link()
{
	ipc_frame();
}

void Sd80::frame_step()
{
	step_encoder();
}

bool Sd80::display_changed()
{
	if (!memcmp(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_)))
		return false;
	memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
	return true;
}

bool Sd80::idle() const
{
	return hd44780.out.display_on && frame_ - stable_since_ >= (uint64_t)SD_RATE * SD_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey SD80_KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, 1 }, { SCEMU_BUTTON_DRUM, 3 }, { SCEMU_BUTTON_ENTER, 8 }, { SCEMU_BUTTON_CURSOR_RIGHT, 9 },
	{ SCEMU_BUTTON_PART_LEFT, 10 }, { SCEMU_BUTTON_EFFECTS, 11 }, { SCEMU_BUTTON_PREVIEW, 16 }, { SCEMU_BUTTON_SHIFT, 17 },
	{ SCEMU_BUTTON_PART_RIGHT, 18 }, { SCEMU_BUTTON_SYSTEM, 19 },
};

void Sd80::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(SD80_KEYS), button);
	if (code >= 0)
		matrix_set_bits(&switches_, code, down);
}

bool Sd80::lcd_shows(const char *text) const
{
	const size_t n = strlen(text);
	for (size_t i = 0; i + n <= sizeof(hd44780.out.ddram); i++)
		if (!memcmp(hd44780.out.ddram + i, text, n))
			return true;
	return false;
}

void Sd80::run_seconds(double seconds)
{
	const uint64_t end = frame_ + (uint64_t)(seconds * sample_rate());
	while (frame_ < end)
		run_frame();
}

void Sd80::tap(scemu_button_t key)
{
	button(key, true);
	run_seconds(0.2);
	button(key, false);
	run_seconds(0.5);
}

bool Sd80::factory_reset()
{
	memset(flash.get() + SD80_SETTINGS_BEGIN, 0xff, SD80_SETTINGS_END - SD80_SETTINGS_BEGIN);
	memset(flash.get() + SD80_USER_BEGIN, 0xff, SD80_FLASH_SIZE - SD80_USER_BEGIN);
	cpu.jit_flush();
	reset();
	const uint64_t rate = sample_rate();
	uint64_t limit = frame_ + 60 * rate;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	if (!idle())
		return false;
	tap(SCEMU_BUTTON_SYSTEM);
	for (int page = 0; page < 80 && !lcd_shows("Factory Reset"); page++)
		tap(SCEMU_BUTTON_CURSOR_RIGHT);
	if (!lcd_shows("Factory Reset"))
		return false;
	tap(SCEMU_BUTTON_ENTER);
	tap(SCEMU_BUTTON_ENTER);
	limit = frame_ + 120 * rate;
	while ((lcd_shows("Executing") || !idle()) && frame_ < limit)
		run_frame();
	if (!idle())
		return false;
	run_seconds(15);
	reset();
	limit = frame_ + 60 * rate;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

void Sd80::dial(int steps)
{
	dial_pending_ += steps;
}

/* ---------------------------------------------------------------- the board as the API sees it */

int32_t Sd80::output(int pair, int channel) const
{
	if (dac_reset_ || amute_)
		return 0;
	return analog_out.on ? analog_out.out[pair * 2 + channel] : chip[0].output(pair * 2 + channel);
}

const scemu_lcd_t *Sd80::lcd()
{
	lcd_view_ = {};
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void Sd80::lcd_ack()
{
	hd44780.out.changed = false;
}

/* ---------------------------------------------------------------- the state */

void Sd80::state_parts(core::StateRegistry *reg)
{
	reg->chunk("LCD ");
	hd44780.state(reg);
}

void Sd80::restored()
{
	memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
}

const BoardType Sd80::type = { Sd80::validate_roms, nullptr, Sd80::create };

namespace
{

const scemu_midi_port_t MIDI_IN_SD80[] = { { "PART A", "a" }, { "PART B", "b" } };

/* each pair's jacks cross-wired through their contacts: a lone plug carries the pair's sum */
const scemu_jack_t OUT_JACKS_SD80[] = {
	{ "OUTPUT 1 L (MONO)", "out1-l", 0, 0, 1, 0.50023 },
	{ "OUTPUT 1 R", "out1-r", 0, 1, 0, 0.50023 },
	{ "OUTPUT 2 L (MONO)", "out2-l", 1, 0, 3, 0.50023 },
	{ "OUTPUT 2 R", "out2-r", 1, 1, 2, 0.50023 }
};

const Model MODELS[] = {
	{ 11, { SCEMU_MODEL("sd80", "SD-80", "SD"), .emulated = true, SCEMU_PAIRS(OUT_TWO, 2), SCEMU_OUT_JACKS(OUT_JACKS_SD80), SCEMU_MIDI(MIDI_IN_SD80, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .usb = true },
	  &Sd80::type, 19, 0, 0, true, false, false },
};

}

extern const Models sd80_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
