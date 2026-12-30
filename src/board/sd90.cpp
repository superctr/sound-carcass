#include <algorithm>
#include <cstring>
#include "board/sd90.h"
#include "board/model.h"
#include "board/matrix.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr uint32_t USB_WINDOW_BASE = 0x18800000u;
constexpr uint32_t AREA6_WINDOW = 0x40u;
constexpr int USB_RUNNING = 0xff;
constexpr int USB_REASON = 0x08;
constexpr int USB_OPEN = 0x09;
constexpr int USB_HOST_REASON = 0x0a;
constexpr int USB_FLAGS = 0x0c;
constexpr int USB_COUNT = 0x0d;
constexpr int USB_DATA = 0x10;
constexpr int USB_CONFIG_RATE = 0x11;
constexpr int USB_STATE_CONFIG = 4;
constexpr int USB_MESSAGE_WORDS = 8;
constexpr int USB_REASON_STATE = 1;
constexpr int USB_STATE_CONFIGURED = 6;
constexpr int START_UP_MIDI = 0x40;

using namespace scemu::cpu;
using namespace scemu::periph;

static const uint8_t SD90_FACTORY_RECORD[SD90_RECORD_SIZE] =
{
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf,
	0x02, 0x04, 0x28, 0x5e, 0x7f, 0x3c, 0x00, 0x00,
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'D', 'M', 'Z', '0', '7', 0x44, 0xbb, 0x50, 0xaf
};

const char *Sd90::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || (roms->program_rom_size != SD90_FLASH_IMAGE_SIZE && roms->program_rom_size != SD90_FLASH_SIZE))
		return "flash must be the 3 MB image or the whole 4 MB part";
	return WAVE_SET_SD.check(roms);
}

const uint8_t *Sd90::record_tag()
{
	return SD90_FACTORY_RECORD;
}

const uint8_t *Sd90::factory_record()
{
	return SD90_FACTORY_RECORD;
}

/* ---------------------------------------------------------------- the ports */

uint8_t Sd90::knob_a() const
{
	uint8_t data = 0xff;
	for (int i = 0; i < SD_KNOBS; i++)
		if (knob_latched_[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

uint8_t Sd90::knob_b() const
{
	uint8_t data = 0xff;
	for (int i = 0; i < SD_KNOBS; i++)
		if (!knob_up_[i])
			data &= (uint8_t)~(2 << i);
	return data;
}

void Sd90::update_knobs()
{
	const uint8_t a = knob_a();
	for (int i = 1; i <= SD_KNOBS; i++)
		sh7709_set_pint(&cpu, i, (a >> i) & 1);
}

uint32_t Sd90::port_read(int port) const
{
	if (port == SH7709_PORT_C)
		return knob_a();
	if (port == SH7709_PORT_L)
		return knob_b();
	if (port == SH7709_PORT_D)
		return dix.cdout_level() ? 0x10u : 0;
	return 0;
}

void Sd90::port_write(int port, uint32_t data, uint32_t ctrl)
{
	if (port == SH7709_PORT_C)
	{
		for (int i = 0; i < SD_KNOBS; i++)
			if (((ctrl >> (2 * (5 + i))) & 3) == 1 && !((data >> (5 + i)) & 1))
				knob_latched_[i] = false;
		update_knobs();
	}
	else if (port == SH7709_PORT_E)
	{
		if (tg_reset_w(sd_port_pin(data, ctrl, 2)))
			mr.reset();
	}
	else if (port == SH7709_PORT_D)
	{
		dix.pins(sd_port_pin(data, ctrl, 3), sd_port_pin(data, ctrl, 0), sd_port_pin(data, ctrl, 1));
		line_in_ = sd_port_pin(data, ctrl, 7);
	}
	else if (port == SH7709_PORT_SC)
	{
		dix_jack_ = sd_port_pin(data, ctrl, 5) ? sd90_digital(SD90_PAIR_OPTICAL) : sd90_digital(SD90_PAIR_COAXIAL);
		dix.set_lock(digital_rate_[dix_jack_] != 0);
	}
}

/* ---------------------------------------------------------------- the 1 kHz steps of the knobs */

void Sd90::step_knobs()
{
	for (int i = 0; i < SD_KNOBS; i++)
	{
		if (!knob_pending_[i] || knob_latched_[i])
			continue;
		knob_up_[i] = knob_pending_[i] > 0;
		knob_pending_[i] += knob_up_[i] ? -1 : 1;
		knob_latched_[i] = true;
	}
	update_knobs();
}

/* ---------------------------------------------------------------- area 6: the MR3 and the USB controller's window */

int Sd90::decode_area6(uint32_t address, uint32_t *offset) const
{
	if (address - SD_AREA6 < AREA6_WINDOW)
	{
		*offset = address - SD_AREA6;
		return tg_reset_ ? SD_DEV_NONE : SD_DEV_MR3;
	}
	if (address - USB_WINDOW_BASE < AREA6_WINDOW)
	{
		*offset = address - USB_WINDOW_BASE;
		return SD_DEV_USB;
	}
	return SD_DEV_NONE;
}

uint8_t Sd90::area6_read(int dev, uint32_t offset)
{
	return dev == SD_DEV_USB ? usb_read(offset) : mr.read(offset, 1);
}

void Sd90::area6_write(int dev, uint32_t offset, uint8_t data)
{
	if (dev == SD_DEV_USB)
		usb_write(offset, data);
	else
		mr.write(offset, data, 1);
}

bool Sd90::area6_write16(int dev, uint32_t offset, uint16_t data)
{
	if (dev != SD_DEV_MR3)
		return false;
	mr.write(offset, data, 2);
	return true;
}

bool Sd90::usb_running() const
{
	return usb_reg_[USB_OPEN] == USB_RUNNING;
}

uint8_t Sd90::usb_read(uint32_t offset) const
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
void Sd90::usb_take_message()
{
	const unsigned words = usb_host_count_ < USB_MESSAGE_WORDS ? usb_host_count_ : USB_MESSAGE_WORDS;
	for (unsigned n = 0; n < words; n++)
		usb_deliver(usb_host_buffer_ + 4 * n);
	usb_reply_ = true;
}

void Sd90::usb_write(uint32_t offset, uint8_t data)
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
	if (offset == USB_CONFIG_RATE && usb_state_ == USB_STATE_CONFIG)
		usb_rate_48k_ = data != 0;
	if (offset == USB_REASON && data == 0 && usb_state_ < 5)
	{
		if (usb_state_ == USB_STATE_CONFIG)
			set_rate(usb_rate_48k_);
		usb_state_++;
	}
}

/* the audio clock, which the USB controller holds at the rate it was given at its start: both chips' clock and so
 * the frame, the MR3's sample with it */
void Sd90::set_rate(bool rate_48k)
{
	rate_48k_ = rate_48k;
	chip[0].set_clock(rate_48k ? SD_XV_CLOCK_48K : SD_XV_CLOCK);
}

/* the controller, a frame at a time: a reason 3 owed, else its USB configured or not as a computer comes or goes in
 * USB mode, else up to eight of the computer's packets as reason 2, each on IRQ2 once the host has cleared the last
 * reason, the packets held while its ring is nearly full */
void Sd90::usb_frame()
{
	if (!usb_running() || usb_reason_)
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

/* ---------------------------------------------------------------- chip #0's lamps */

static const int8_t SD90_LEDS[32] =
{
	SCEMU_SD_LED_PREVIEW, -1, SCEMU_SD_LED_EFFECTS, SCEMU_SD_LED_INST_DRUM, -1, -1, -1, -1,
	-1, -1, -1, -1, -1, -1, -1, -1,
	SCEMU_SD_LED_SYSTEM, SCEMU_SD_LED_BYPASS, SCEMU_SD_LED_EDIT, SCEMU_SD_LED_SELECT, -1, -1, -1, -1,
	SCEMU_SD_LED_TRACK_DOWN, SCEMU_SD_LED_DIGITAL_IN, SCEMU_SD_LED_LINE_IN, SCEMU_SD_LED_MIC_GUITAR, -1, -1, -1, -1
};

int Sd90::led(unsigned number)
{
	return number < 32 ? SD90_LEDS[number] : -1;
}

/* ---------------------------------------------------------------- lifetime */

/* the image, the rest of the part erased */
void Sd90::load_flash(const uint8_t *image, size_t size)
{
	memset(flash.get(), 0xff, flash_size_);
	memcpy(flash.get(), image, size);
}

bool Sd90::init_parts()
{
	mr.init(&jit_);
	glcd.init(128, 64, 131, -1);
	return true;
}

/* the MIDI Start Up of the settings record, USB with none */
bool Sd90::usb_start_mode() const
{
	const uint8_t *record = own_record();
	return !record || !(record[SD_SETTINGS_OFFSET] & START_UP_MIDI);
}

void Sd90::reset_parts()
{
	mr.drop_code();
	mr.init(&jit_);
	std::ranges::fill(mr3_in_, 0);
	memset(digital_in_, 0, sizeof(digital_in_));
	memset(analog_in_, 0, sizeof(analog_in_));
	dix.reset();
	dix.set_lock(digital_rate_[dix_jack_] != 0);
	glcd.reset();
	display_seen_ = glcd.generation;
	dac_reset_ = false;
	amute_ = false;
	usb_start_ = usb_start_mode();
	usb_rate_48k_ = false;
	set_rate(false);
}

/* ---------------------------------------------------------------- the frame */

void Sd90::frame_begin()
{
	if (!frame_)
		usb_start_ = usb_start_mode();
}

void Sd90::frame_link()
{
	usb_frame();
}

void Sd90::frame_step()
{
	step_knobs();
}

void Sd90::frame_mix()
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

bool Sd90::display_changed()
{
	if (glcd.generation == display_seen_)
		return false;
	display_seen_ = glcd.generation;
	return true;
}

bool Sd90::idle() const
{
	return glcd.display_on && frame_ - stable_since_ >= (uint64_t)sample_rate() * SD_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey SD90_KEYS[] =
{
	{ SCEMU_BUTTON_ENTER, 0 }, { SCEMU_BUTTON_EXIT, 1 }, { SCEMU_BUTTON_PART_RIGHT, 2 }, { SCEMU_BUTTON_PART_LEFT, 3 },
	{ SCEMU_BUTTON_PREVIEW, 8 }, { SCEMU_BUTTON_SHIFT, 9 }, { SCEMU_BUTTON_EFFECTS, 10 }, { SCEMU_BUTTON_DRUM, 11 },
	{ SCEMU_BUTTON_PAGE_DOWN, 18 }, { SCEMU_BUTTON_PAGE_UP, 19 }, { SCEMU_BUTTON_SYSTEM, 24 }, { SCEMU_BUTTON_BYPASS, 25 },
	{ SCEMU_BUTTON_EDIT, 26 }, { SCEMU_BUTTON_SELECT, 27 }, { SCEMU_BUTTON_TRACK_DOWN, 32 }, { SCEMU_BUTTON_DIGITAL_IN, 33 },
	{ SCEMU_BUTTON_LINE_IN, 34 }, { SCEMU_BUTTON_MIC_GUITAR, 35 },
};

/* ALL: PART L and PART R together */
void Sd90::button(scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_ALL)
	{
		Sd90::button(SCEMU_BUTTON_PART_LEFT, down);
		Sd90::button(SCEMU_BUTTON_PART_RIGHT, down);
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(SD90_KEYS), button);
	if (code >= 0)
		matrix_set_bits(&switches_, code, down);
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

bool Sd90::clear_memory()
{
	memset(flash.get() + SD90_PARAMETER_BASE, 0xff, SD90_PARAMETER_SIZE);
	cpu.jit_flush();
	return true;
}

/* the settings record rewritten in place with the MIDI Start Up given, made from the factory's with none */
bool Sd90::save_start_up(bool usb)
{
	uint8_t *record = own_record();
	if (!record)
	{
		memset(flash.get() + SD_SETTINGS, 0xff, SD_SETTINGS_SIZE);
		record = flash.get() + SD_SETTINGS;
		memcpy(record, SD90_FACTORY_RECORD, SD90_RECORD_SIZE);
	}
	record[SD_SETTINGS_OFFSET] = (record[SD_SETTINGS_OFFSET] & ~START_UP_MIDI) | (usb ? 0 : START_UP_MIDI);
	cpu.jit_flush();
	return true;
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

const scemu_lcd_t *Sd90::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	lcd_view_.display_on = glcd.display_on;
	return &lcd_view_;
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

scemu_display_kind_t Sd90::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}

core::Size Sd90::bitmap_size() const
{
	return { glcd.width, glcd.height };
}

/* ---------------------------------------------------------------- the state */

void Sd90::state_parts(core::StateRegistry *reg)
{
	reg->chunk("MR3 ");
	mr.state(reg);

	reg->chunk("LCD ");
	glcd.state(reg);

	reg->chunk("DIX ");
	dix.state(reg);
	reg->var(20, dix_jack_);
	reg->flag(21, line_in_);
	reg->block(23, &analog_in_[0][0], 4);
	reg->flag(core::state_hint(24), usb_rate_48k_);
	reg->flag(core::state_hint(25), rate_48k_);
}

void Sd90::restored()
{
	set_rate(rate_48k_);
	display_seen_ = glcd.generation;
	dix.set_lock(digital_rate_[dix_jack_] != 0);
}

const BoardType Sd90::type = { Sd90::validate_roms, nullptr, Sd90::create };

namespace
{

const scemu_pair_t OUT_SD90[] = { { "OUTPUT 1", "out1", true, false }, { "OUTPUT 2", "out2", false, false }, { "DIGITAL OUT", "digital", false, true },
                                         { "REC OUT", "rec", false, false } };
const scemu_pair_t IN_SD90[] = { { "LINE IN", "line", true, false }, { "MIC/GUITAR", "mic", true, false },
                                        { "OPTICAL IN", "digital", true, true }, { "COAXIAL IN", "coaxial", true, true }, { "USB", "usb", true, true } };
/* LINE IN on the rear, MIC/GUITAR on the front, a single jack its pair's left channel */
const scemu_jack_t JACKS_SD90[] = { { "INPUT L (LINE IN)", "in-l", 0, 0, -1 }, { "INPUT R (LINE IN)", "in-r", 0, 1, -1 },
                                    { "MIC/GUITAR", "mic-guitar", 1, 0, -1 } };
const scemu_midi_port_t MIDI_IN_SD90[] = { { "PART A", "a" }, { "PART B", "b" } };

const Model MODELS[] = {
	{ 12, { SCEMU_MODEL("sd90", "SD-90", "SD"), .emulated = true, SCEMU_PAIRS(OUT_SD90, 4), .inputs = IN_SD90, .input_count = 5, SCEMU_JACKS(JACKS_SD90), SCEMU_OUT_JACKS(OUT_JACKS_TWO), SCEMU_MIDI(MIDI_IN_SD90, MIDI_OUT_ONE),
		  .usb = true, .cd_input = true },
	  &Sd90::type, 20, 0, 0, true, false, false },
};

}

extern const Models sd90_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
