#ifndef SCEMU_BOARD_SD_SHARED_H
#define SCEMU_BOARD_SD_SHARED_H

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include "scemu/scemu.h"
#include "scemu/scemu_internal.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "cpu/sh7709.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "core/state.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/flash.h"
#include "periph/usb_midi.h"
#include "periph/wave_rom.h"
#include "analog/analog.h"

namespace scemu::board
{

/* What the SD-80's and the SD-90's boards share: an SH7709 with two linked XV chips over one wave ROM set, the panel
 * and the display on chip #0's pins, the program in flash, the computer's USB packets queued for the board's own
 * controller.  One frame of the chips' sample clock is the unit of time, 44.1 kHz or the SD-90's 48 kHz: the CPU runs
 * its share of its clock, the panel's 1 kHz step, and chip #0 produces its sample and then #1's. */

#define SD_XV_CLOCK 16934400u
#define SD_XV_CLOCK_48K 18432000u
#define SD_RATE 44100u
#define SD_STEP_HZ 1000u

#define SD_SDRAM_BASE 0x08000000u
#define SD_SDRAM_SIZE 0x400000u
#define SD_WAVE_ROM_SIZE 0x2000000u
#define SD_SETTINGS 0xa000u
#define SD_SETTINGS_SIZE 0x2000u
#define SD_SETTINGS_OFFSET 0x10
/* parts A and B: MIDI IN 1 and 2 in MIDI mode, the USB's cables 0 and 1 in USB mode */
#define SD_MIDI_PORTS 2
#define SD_USB_CABLES 4
#define SD_USB_PACKETS 256
#define SD_KNOBS 3
#define SD_SETTLE_SECONDS 2u

#define SD_USB_REGS 16
#define SD_USB_BUFFER 32

constexpr uint32_t SD_XV0_BASE = 0x14000000u;
constexpr uint32_t SD_XV1_BASE = 0x15000000u;
constexpr uint32_t SD_XV_WINDOW = 0x200u;
constexpr uint32_t SD_AREA6 = 0x18000000u;

enum SdDevice { SD_DEV_NONE, SD_DEV_XV0, SD_DEV_XV1, SD_DEV_FLASH, SD_DEV_UIPC, SD_DEV_USB, SD_DEV_MR3 };

//! A unit setting kept in the flash's settings records: its bits, counted from the record's settings, and its range;
//! `rate` where only a board whose audio clock follows it keeps it.
struct SdSetting
{
	const char *key;
	int bit;
	int width;
	int max;
	bool rate;
};

inline constexpr SdSetting SD_UNIT_SETTINGS[] = { { "tx_edit", 4, 1, 1, false }, { "sample_rate", 14, 1, 1, true },
                                                  { "inst_startup", 15, 2, 2, false } };

inline const SdSetting *sd_setting(const char *key)
{
	for (const SdSetting &s : SD_UNIT_SETTINGS)
		if (!strcmp(s.key, key))
			return &s;
	return nullptr;
}

inline int sd_setting_get(const uint8_t *settings, const SdSetting &s)
{
	int value = 0;
	for (int k = s.bit; k < s.bit + s.width; k++)
		value = value << 1 | (settings[k >> 3] >> (7 - (k & 7)) & 1);
	return value;
}

inline void sd_setting_put(uint8_t *settings, const SdSetting &s, int value)
{
	for (int k = s.bit + s.width - 1; k >= s.bit; k--, value >>= 1)
	{
		const uint8_t bit = (uint8_t)(0x80 >> (k & 7));
		settings[k >> 3] = (uint8_t)(value & 1 ? settings[k >> 3] | bit : settings[k >> 3] & ~bit);
	}
}

//! A port pin's level: the data bit where the pin is an output, else pulled up.
inline bool sd_port_pin(uint32_t data, uint32_t ctrl, int bit)
{
	return ((ctrl >> (2 * bit)) & 3) != 1 || ((data >> bit) & 1);
}

/*! The parts and the state both boards hold, and what of the board they do alike without the model's say.  The board
 *  chunk's items are all here, each machine's own among them, so that both register the same chunk. */
class SdParts : public Board
{
public:
	SdParts(const SdParts &) = delete;
	SdParts &operator=(const SdParts &) = delete;

	//! A computer on the USB, at any time: the SD-80 in USB mode, the SD-90's USB configured in USB mode.
	void set_usb_host(bool on)
	{
		usb_host_ = on;
		if (!on)
			usb_flush();
	}
	void set_computer_switch(scemu_computer_switch_t sw) override { set_usb_host(sw == SCEMU_COMPUTER_MAC); }
	bool has_clear_memory() const override { return true; }
	bool has_factory_reset() const override { return true; }
	//! The save memory cleared, and the machine started again from it to its play page.
	bool factory_reset() override
	{
		clear_memory();
		reset();
		const uint64_t limit = (uint64_t)sample_rate() * 60;
		do
			run_frame();
		while (!idle() && frame_ < limit);
		return idle();
	}
	uint32_t leds() const override { return leds_; }
	uint64_t frame() const override { return frame_; }
	uint64_t rom_id() const override { return rom_id_; }
	uint32_t sample_rate() const override { return chip[0].sample_rate(); }
	analog::Stage *analog() override { return &analog_out; }
	core::MidiQueue *midi() override { return &midi_.queue; }
	void set_midi_out(scemu_midi_out_fn fn, void *user) override { midi_.set_out(fn, user); }
	size_t nvram_size() const override { return flash_size_; }
	size_t nvram_get(void *buffer, size_t size) const override
	{
		if (size < flash_size_)
			return 0;
		memcpy(buffer, flash.get(), flash_size_);
		return flash_size_;
	}
	bool nvram_set(const void *buffer, size_t size) override
	{
		if (size != flash_size_)
			return false;
		memcpy(flash.get(), buffer, flash_size_);
		cpu.jit_flush();
		return true;
	}
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override
	{
		if (space == SCEMU_SPACE_PROGRAM)
		{
			scemu_peek_cpu(&cpu, address & 0x1fffffffu, buffer, count);
			return;
		}
		wave.peek(address, buffer, count, width);
	}

	/* for the tests */
	uint32_t cpu_clock() const { return cpu_clock_; }
	bool usb_host() const { return usb_host_; }
	bool usb_start() const { return usb_start_; }
	uint64_t switches() const { return switches_; }

	std::unique_ptr<uint8_t[]> flash;
	std::unique_ptr<uint16_t[]> wave_cells;
	std::unique_ptr<uint8_t[]> sdram;
	core::Space wave{};
	cpu::Sh2 cpu{};
	dsp::Xv chip[2]{};
	periph::Flash fl{};
	analog::Stage analog_out{};

protected:
	SdParts() = default;

	//! TG RESET: both chips reset on its every change; whether it changed.
	bool tg_reset_w(bool state)
	{
		if (state == tg_reset_)
			return false;
		tg_reset_ = state;
		chip[0].reset();
		chip[1].reset();
		return true;
	}

	//! A request on an IRQ pin: the line driven and let go, an edge whichever the firmware's ICR1 senses.
	void irq_pulse(int line)
	{
		cpu.set_irq(line, true);
		cpu.set_irq(line, false);
	}

	uint32_t usb_peek() const { return usb_packets_[usb_head_]; }
	void usb_pop()
	{
		usb_head_ = (usb_head_ + 1) % SD_USB_PACKETS;
		usb_count_--;
	}
	void usb_flush()
	{
		usb_head_ = 0;
		usb_count_ = 0;
		memset(usb_in_, 0, sizeof(usb_in_));
	}

	void flash_bus_write(uint32_t offset, uint16_t data)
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

	void state_board(core::StateRegistry *reg)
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

	core::JitAlloc jit_{};
	uint64_t rom_id_{};
	uint32_t cpu_clock_{};
	uint32_t flash_size_{};

	uint32_t cpu_overshoot_{};
	uint64_t cycle_acc_{};
	bool code_flush_{};

	bool tg_reset_{};
	bool dac_reset_{};
	bool amute_{};

	uint8_t uipc_step_{};

	uint8_t usb_state_{};
	uint8_t usb_reg_[SD_USB_REGS]{};

	/* the computer's side of the USB: a computer on it, on the SD-80 USB mode, on the SD-90 also USB as the MIDI Start
	 * Up a fresh memory is given; the packets it sends, oldest first */
	bool usb_host_{};
	/* the SD-90 in USB mode, as its settings record had it when the machine started */
	bool usb_start_{};
	periph::UsbMidi usb_in_[SD_USB_CABLES]{};
	uint32_t usb_packets_[SD_USB_PACKETS]{};
	uint16_t usb_head_{};
	uint16_t usb_count_{};

	/* the SD-80's mailboxes once the handshake is over: whether the firmware has been told of a computer, the frames
	 * before it is, the byte waiting in UIPC(1) with its status, the packet going out through UIPC(0) */
	bool ipc_online_{};
	uint32_t ipc_announce_{};
	int16_t ipc_control_{};
	bool ipc_waiting_{};
	uint8_t ipc_status_{};
	uint8_t ipc_byte_{};
	uint8_t ipc_index_{};
	uint8_t ipc_tx_[4]{};
	uint8_t ipc_tx_count_{};
	bool ipc_tx_event_{};

	/* the SD-90's window once the link runs: the controller's reason and message, the host's message, the host's
	 * ring nearly full, a reason 3 owed */
	uint8_t usb_reason_{};
	uint8_t usb_out_count_{};
	uint8_t usb_out_[SD_USB_BUFFER]{};
	uint8_t usb_host_count_{};
	uint8_t usb_host_buffer_[SD_USB_BUFFER]{};
	bool usb_ring_full_{};
	bool usb_reply_{};
	/* the SD-90's controller has told the firmware its USB is configured: a computer on it in USB mode */
	bool usb_configured_{};

	uint64_t switches_{};
	uint16_t leds_{};
	uint32_t step_acc_{};
	/* the SD-80's VALUE encoder */
	int32_t dial_pending_{};
	uint8_t encoder_phase_{};
	/* the SD-90's knobs V1-V3 */
	int32_t knob_pending_[SD_KNOBS]{};
	bool knob_latched_[SD_KNOBS]{};
	bool knob_up_[SD_KNOBS]{};

	uint64_t frame_{};
	uint64_t stable_since_{};
	Sh2Midi midi_{};
};

/*! The board both machines are, `Self` the machine's own (deriving from this): its lifetime, the frame, the SH-3's bus
 *  and ports as far as both have them, MIDI and USB MIDI in, the unit settings and the state.  Self gives, by name:
 *  the constants `CPU_CLOCK`, `FLASH_SIZE`, `FLASH_DEVICE`, `MIDI_SCI` (the serial channel of MIDI IN 1 and OUT),
 *  `RECORD_SIZE`, `RATE_SELECT` (the audio clock follows the Sample Rate setting); the settings record's tag and the
 *  record a blank memory reads as (`record_tag`, `factory_record`); the flash taken from the image (`load_flash`);
 *  its own parts' init and reset (`init_parts`, `reset_parts`); the frame's own parts (`frame_begin`, `frame_link`,
 *  `frame_step`, `frame_mix`, `display_changed`); area 6 (`decode_area6`, `area6_read`, `area6_write`,
 *  `area6_write16`); the ports (`port_read`, `port_write`); USB mode, the link and whether the computer's packets reach
 *  the firmware (`usb_mode`, `usb_link`, `usb_open`); chip #0's lamps and display (`led`, `lcd_write`); its state's
 *  own chunks (`state_parts`, `restored`). */
template <class Self>
class SdBoard : public SdParts
{
public:
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
	{
		std::unique_ptr<Self> b(new (std::nothrow) Self());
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

	void reset() override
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
		encoder_phase_ = 0;
		dial_pending_ = 0;
		for (int i = 0; i < SD_KNOBS; i++)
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
		self().reset_parts();
		cpu.reset();
		cpu.jit_flush();
	}

	void run_frame() override
	{
		self().frame_begin();
		const uint32_t rate = chip[0].sample_rate();
		midi_.queue.set_rate(rate);
		midi_.queue.unpaced = self().usb_mode();
		midi_.queue.deliver(frame_, midi_take, &self());

		cycle_acc_ += Self::CPU_CLOCK;
		const uint64_t cycles = cycle_acc_ / rate;
		cycle_acc_ -= cycles * rate;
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

		self().frame_link();

		step_acc_ += SD_STEP_HZ;
		if (step_acc_ >= rate)
		{
			step_acc_ -= rate;
			self().frame_step();
		}

		chip[0].run_frame();
		self().frame_mix();

		if (self().display_changed())
			stable_since_ = frame_;
		if (analog_out.on)
		{
			int32_t words[4];
			for (int n = 0; n < 4; n++)
				words[n] = chip[0].output(n);
			analog_out.run(words, rate);
		}
		frame_++;
	}

	int unit_setting(const char *key) const override
	{
		const SdSetting *s = sd_setting(key);
		if (!s || (s->rate && !Self::RATE_SELECT))
			return -1;
		const uint8_t *record = own_record();
		if (!record)
			record = Self::factory_record();
		return record ? sd_setting_get(record + SD_SETTINGS_OFFSET, *s) : -1;
	}

	const char *set_unit_setting(const char *key, int value) override
	{
		const SdSetting *s = sd_setting(key);
		if (!s || (s->rate && !Self::RATE_SELECT))
			return "the machine keeps no such setting";
		if (value < 0 || value > s->max)
			return "the value is out of the setting's range";
		uint8_t *record = own_record();
		if (!record && Self::factory_record())
		{
			record = flash.get() + SD_SETTINGS;
			memcpy(record, Self::factory_record(), Self::RECORD_SIZE);
		}
		if (!record)
			return "the flash holds no settings record";
		sd_setting_put(record + SD_SETTINGS_OFFSET, *s, value);
		cpu.jit_flush();
		return nullptr;
	}

	void state_register(core::StateRegistry *reg) override
	{
		state_board(reg);
		self().state_parts(reg);
		reg->chunk("MIDI");
		midi_.queue.state(reg);
		reg->after_load(state_restored, &self());
	}

protected:
	SdBoard() = default;
	Self &self() { return static_cast<Self &>(*this); }
	const Self &self() const { return static_cast<const Self &>(*this); }

	bool init(const scemu_roms_t *roms, const scemu_config_t *config)
	{
		cpu_clock_ = Self::CPU_CLOCK;
		midi_.init(&cpu, SD_MIDI_PORTS, SD_RATE);
		jit_.init(config);

		uint64_t id = periph::WAVE_ID_SEED;
		id = periph::wave_hash_add(id, roms->program_rom, roms->program_rom_size);
		WaveImage waves;
		if (!waves.take(&periph::WAVE_SET_SD, roms))
			return false;
		const uint8_t *set = waves.data;
		id = periph::wave_hash_add(id, set, SD_WAVE_ROM_SIZE);
		rom_id_ = id;

		flash_size_ = Self::FLASH_SIZE;
		flash.reset(new (std::nothrow) uint8_t[flash_size_]);
		wave_cells.reset(new (std::nothrow) uint16_t[SD_WAVE_ROM_SIZE / 2]);
		sdram.reset(new (std::nothrow) uint8_t[SD_SDRAM_SIZE]());
		if (wave_cells)
			for (size_t n = 0; n < SD_WAVE_ROM_SIZE / 2; n++)
				wave_cells[n] = set[2 * n] | (set[2 * n + 1] << 8);
		if (!flash || !wave_cells || !sdram)
			return false;
		self().load_flash(static_cast<const uint8_t *>(roms->program_rom), roms->program_rom_size);
		wave.init(16, core::space_pulled_up, this);
		if (!wave.map_memory(0, 0x2000000, wave_cells.get(), SD_WAVE_ROM_SIZE / 2, false))
			return false;

		cpu::Sh2::Bus bus =
		{
			bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
			nullptr, nullptr, nullptr, bus_sci_tx, &self()
		};
		cpu.init(&bus);
		cpu.set_model(cpu::SH2_MODEL_SH7709);
		const cpu::Sh2::BusExt ext = { bus_read_port32, bus_write_port32, nullptr, nullptr, nullptr, nullptr };
		cpu.set_bus_ext(&ext);
		cpu.map(0x00000000, flash_size_, flash.get(), false);
		cpu.map(SD_SDRAM_BASE, SD_SDRAM_SIZE, sdram.get(), true);
		cpu.jit_attach(&jit_);
		if (config->sh2_interpreter)
			cpu.jit_enabled = false;

		fl.init(flash.get(), flash_size_, Self::FLASH_DEVICE);
		fl.set_parameter_blocks(0x10000);

		dsp::Xv::Link link0 = { chip0_irq, chip0_switches, chip0_led, chip0_lcd, &self() };
		dsp::Xv::Link link1 = { chip1_irq, nullptr, nullptr, nullptr, &self() };
		if (!chip[0].init(&link0, &jit_, &wave.bus, SD_XV_CLOCK) || !chip[1].init(&link1, &jit_, &wave.bus, SD_XV_CLOCK))
			return false;
		chip[0].set_link(&chip[1]);
		return self().init_parts();
	}

	//! The computer's packet to the firmware, as MIDI on part A, where it reaches it.
	void usb_deliver(const uint8_t *packet)
	{
		const size_t length = periph::usb_midi_length(packet);
		if (packet[0] >> 4 == 0 && length && self().usb_open())
			midi_.send(0, packet + 1, length);
	}

	//! The settings record at the block's start, where a save rewrites it, nullptr if it is not the machine's own.
	uint8_t *own_record() const
	{
		const uint8_t *tag = Self::record_tag();
		uint8_t *record = flash.get() + SD_SETTINGS;
		return memcmp(record, tag, 0x10) || memcmp(record + Self::RECORD_SIZE - 0x10, tag, 0x10) ? nullptr : record;
	}

private:
	int decode(uint32_t address, uint32_t *offset) const
	{
		if (address < flash_size_)
		{
			*offset = address;
			return SD_DEV_FLASH;
		}
		if (address - SD_XV0_BASE < SD_XV_WINDOW)
		{
			*offset = address - SD_XV0_BASE;
			return tg_reset_ ? SD_DEV_NONE : SD_DEV_XV0;
		}
		if (address - SD_XV1_BASE < SD_XV_WINDOW)
		{
			*offset = address - SD_XV1_BASE;
			return tg_reset_ ? SD_DEV_NONE : SD_DEV_XV1;
		}
		return self().decode_area6(address, offset);
	}

	static uint8_t bus_read8(void *user, uint32_t address)
	{
		Self *b = static_cast<Self *>(user);
		uint32_t offset;
		switch (const int dev = b->decode(address, &offset))
		{
		case SD_DEV_XV0:   return b->chip[0].read(offset);
		case SD_DEV_XV1:   return b->chip[1].read(offset);
		case SD_DEV_FLASH: return b->fl.read(offset) >> ((offset & 1) ? 0 : 8);
		case SD_DEV_NONE:  return 0;
		default:           return b->area6_read(dev, offset);
		}
	}

	static uint16_t bus_read16(void *user, uint32_t address)
	{
		Self *b = static_cast<Self *>(user);
		uint32_t offset;
		switch (b->decode(address, &offset))
		{
		case SD_DEV_FLASH: return b->fl.read(offset);
		case SD_DEV_NONE:  return 0;
		default:
		{
			const unsigned hi = bus_read8(user, address);
			return (hi << 8) | bus_read8(user, address + 1);
		}
		}
	}

	static void bus_write8(void *user, uint32_t address, uint8_t data)
	{
		Self *b = static_cast<Self *>(user);
		uint32_t offset;
		switch (const int dev = b->decode(address, &offset))
		{
		case SD_DEV_XV0:   b->chip[0].write(offset, data); break;
		case SD_DEV_XV1:   b->chip[1].write(offset, data); break;
		case SD_DEV_FLASH: b->flash_bus_write(offset, data * 0x101); break;
		case SD_DEV_NONE:  break;
		default:           b->area6_write(dev, offset, data); break;
		}
	}

	static void bus_write16(void *user, uint32_t address, uint16_t data)
	{
		Self *b = static_cast<Self *>(user);
		uint32_t offset;
		switch (const int dev = b->decode(address, &offset))
		{
		case SD_DEV_FLASH: b->flash_bus_write(offset, data); break;
		case SD_DEV_NONE:  break;
		default:
			if (b->area6_write16(dev, offset, data))
				break;
			bus_write8(user, address, data >> 8);
			bus_write8(user, address + 1, data);
			break;
		}
	}

	static uint32_t bus_read_port32(void *user, int port) { return static_cast<Self *>(user)->port_read(port); }
	static void bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl)
	{
		static_cast<Self *>(user)->port_write(port, data, ctrl);
	}

	static void bus_sci_tx(void *user, int channel, uint8_t byte)
	{
		Self *b = static_cast<Self *>(user);
		if (!b->usb_mode() && channel == Self::MIDI_SCI)
			b->midi_.send(0, &byte, 1);
	}

	static void chip0_irq(void *user, bool state) { static_cast<Self *>(user)->cpu.set_irq(cpu::SH2_IRQ0, state); }
	static void chip1_irq(void *user, bool state) { static_cast<Self *>(user)->cpu.set_irq(cpu::SH2_IRQ1, state); }
	static uint64_t chip0_switches(void *user) { return static_cast<const Self *>(user)->switches_; }
	static void chip0_led(void *user, unsigned number, uint8_t level)
	{
		Self *b = static_cast<Self *>(user);
		const int led = Self::led(number);
		if (led < 0)
			return;
		if (level)
			b->leds_ |= 1u << led;
		else
			b->leds_ &= (uint16_t)~(1u << led);
	}
	static void chip0_lcd(void *user, unsigned rs, uint8_t data) { static_cast<Self *>(user)->lcd_write(rs, data); }

	//! A byte from the computer on USB cable `cable`, a packet queued once whole; false while the queue is full.
	bool usb_take(int cable, uint8_t byte)
	{
		if (!self().usb_link())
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

	static bool midi_take(void *user, int port, uint8_t byte)
	{
		Self *b = static_cast<Self *>(user);
		if (b->usb_mode())
			return b->usb_take(port, byte);
		const int channel = port == 1 ? cpu::SH7709_SCIF : Self::MIDI_SCI;
		if (cpu::sh7709_sci_rx_room(&b->cpu, channel) <= 0)
			return false;
		b->cpu.sci_rx(channel, byte);
		return true;
	}

	static bool state_restored(void *user)
	{
		Self *b = static_cast<Self *>(user);
		b->cpu.bypass(b->flash.get(), !b->fl.in_array());
		b->cpu.jit_flush();
		b->restored();
		return true;
	}
};

}

#endif
