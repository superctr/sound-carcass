#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "scemu/scemu_internal.h"
#include "board/jv1080.h"
#include "board/model.h"
#include "board/board_shared.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

namespace scemu::board
{

constexpr int GA_SOURCE_KEY = 0;
constexpr int GA_SOURCE_ENCODER = 1;
constexpr int GA_SOURCE_TICK_B = 5;
constexpr int GA_SOURCE_TICK_C = 8;
constexpr int GA_SOURCE_TICK_A = 9;

constexpr int GA_ROWS = 0x00;
constexpr int GA_LEDS = 0x10;
constexpr int GA_CONFIG = 0x20;
constexpr int GA_LCD_COMMAND = 0x38;
constexpr int GA_LCD_DATA = 0x39;
constexpr int GA_DIRECT_A = 0x3a;
constexpr int GA_DIRECT_B = 0x3b;
constexpr int GA_SOURCE = 0x3c;
constexpr int GA_ENCODER = 0x3d;
constexpr int GA_KEY = 0x3e;

constexpr int PORT_B_PCM = 1;
constexpr int PORT_B_EXP = 2;

constexpr int ADC_HEALTHY_CELL = 620;
constexpr uint32_t JV1080_SYSTEM_TX_EDIT = 0x12u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Jv1080::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != JV1080_BOOT_ROM_SIZE)
		return "mask ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != JV1080_PROGRAM_ROM_SIZE)
		return "program ROM must be 1 MB";
	return WAVE_SET_JV1080.check(roms);
}

bool Jv1080::sram_blank() const
{
	return std::all_of(sram.get(), sram.get() + JV1080_SRAM_SIZE, [](uint8_t b) { return b == 0; });
}

/* ---------------------------------------------------------------- the gate array */

void Jv1080::ga_update()
{
	cpu.set_irq(SH2_IRQ5, ga_.pending != 0);
}

void Jv1080::ga_raise(int source)
{
	ga_.pending |= 1u << source;
	ga_update();
}

void Jv1080::key_queue(uint8_t code)
{
	Jv1080::Ga *ga = &ga_;
	const uint8_t next = (ga->tail + 1) % JV1080_KEY_FIFO;
	if (next == ga->head)
		return;
	ga->fifo[ga->tail] = code;
	ga->tail = next;
	ga_raise(GA_SOURCE_KEY);
}

void Jv1080::ga_reset()
{
	Jv1080::Ga *ga = &ga_;
	std::ranges::fill(ga->config, 0);
	std::ranges::fill(ga->leds, 0);
	std::ranges::fill(ga->scan_state, 0);
	ga->pending = 0;
	ga->port_out = 0;
	ga->encoder_state = ga->dial;
	ga->encoder_delta = 0;
	ga->head = ga->tail = 0;
	ga->tick_a = ga->tick_b = ga->tick_c = 0;
}

uint8_t Jv1080::ga_read(uint32_t reg)
{
	Jv1080::Ga *ga = &ga_;
	switch (reg)
	{
	case GA_ROWS: case GA_ROWS + 1: case GA_ROWS + 2: case GA_ROWS + 3:
		return ga->scan_state[reg - GA_ROWS];
	case GA_DIRECT_A:
		return (~ga->direct[0] & 0xfe) | (ga->port_out & 0x01);
	case GA_DIRECT_B:
		return (uint8_t)~ga->direct[1];
	case GA_SOURCE:
	{
		unsigned source = 0;
		if (ga->pending == 0)
			return 0x0f;
		while (!((ga->pending >> source) & 1))
			source++;
		ga->pending &= (uint16_t)~(1u << source);
		ga_update();
		return source;
	}
	case GA_ENCODER:
	{
		const int16_t delta = ga->encoder_delta;
		ga->encoder_delta = 0;
		return delta < -128 ? -128 : delta > 127 ? 127 : delta;
	}
	case GA_KEY:
	{
		uint8_t code;
		if (ga->head == ga->tail)
			return 0;
		code = ga->fifo[ga->head];
		ga->head = (ga->head + 1) % JV1080_KEY_FIFO;
		if (ga->head != ga->tail)
			ga_raise(GA_SOURCE_KEY);
		return code;
	}
	default:
		if (reg >= GA_LEDS && reg < GA_LEDS + 8)
			return ga->leds[reg & 7];
		if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
			return ga->config[reg - GA_CONFIG];
		return 0;
	}
}

void Jv1080::ga_write(uint32_t reg, uint8_t data)
{
	Jv1080::Ga *ga = &ga_;
	if (reg >= GA_LEDS && reg < GA_LEDS + 8)
		ga->leds[reg & 7] = data;
	else if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
		ga->config[reg - GA_CONFIG] = data;
	else if (reg == GA_LCD_COMMAND)
		hd44780.command(data);
	else if (reg == GA_LCD_DATA)
		hd44780.data(data);
	else if (reg == GA_DIRECT_A)
		ga->port_out = data;
}

void Jv1080::ga_scan()
{
	Jv1080::Ga *ga = &ga_;
	for (int line = 0; line < 4; line++)
	{
		const uint8_t state = ga->keys[line];
		const uint8_t changed = state ^ ga->scan_state[line];
		ga->scan_state[line] = state;
		for (int bit = 0; bit < 8; bit++)
			if ((changed >> bit) & 1)
				key_queue((line * 8 + bit) | (((state >> bit) & 1) ? 0x80 : 0x00));
	}
	{
		const int32_t moved = ga->dial_pending < -128 ? -128 : ga->dial_pending > 127 ? 127 : ga->dial_pending;
		ga->dial_pending -= moved;
		ga->dial = ga->dial + moved;
		{
			const int8_t step = ga->dial - ga->encoder_state;
			ga->encoder_state = ga->dial;
			if (step != 0)
			{
				ga->encoder_delta = ga->encoder_delta + step;
				ga_raise(GA_SOURCE_ENCODER);
			}
		}
	}
	ga_raise(GA_SOURCE_TICK_A);
}

void Jv1080::ga_frame()
{
	Jv1080::Ga *ga = &ga_;
	const uint32_t rate = xp.frame_rate;
	if (++ga->tick_a >= xp_frames_for(JV1080_TICK_A_FRAMES, rate))
	{
		ga->tick_a = 0;
		ga_scan();
	}
	if (++ga->tick_b >= xp_frames_for(JV1080_TICK_B_FRAMES, rate))
	{
		ga->tick_b = 0;
		ga_raise(GA_SOURCE_TICK_B);
	}
	if (++ga->tick_c >= xp_frames_for(JV1080_TICK_C_FRAMES, rate))
	{
		ga->tick_c = 0;
		ga_raise(GA_SOURCE_TICK_C);
	}
}

/* ---------------------------------------------------------------- the tone generator's wiring */

void Jv1080::xp_irq(void *user, bool state)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	b->cpu.set_irq(SH2_IRQ7, state);
}

/* ---------------------------------------------------------------- the SH-1's bus */

enum { DEV_NONE, DEV_XP, DEV_GA, DEV_CARD, DEV_CARD_STATUS };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x04000000 && address < 0x04004000)
	{
		*offset = address & 0x3fff;
		return DEV_XP;
	}
	if (address >= 0x04380000 && address < 0x04380040)
	{
		*offset = address & 0x3f;
		return DEV_GA;
	}
	if (address >= 0x02280000 && address < 0x02300000)
	{
		*offset = address & 0xffff;
		return (address & 0x10000) ? DEV_CARD_STATUS : DEV_CARD;
	}
	return DEV_NONE;
}

uint8_t Jv1080::card_status() const
{
	return (card.size ? 0x02 : 0x00) | ((card.size && !card.write_protected) ? 0x01 : 0x00);
}

uint8_t Jv1080::bus_read8(void *user, uint32_t address)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_GA:
		return b->ga_read(offset);
	case DEV_XP:
	{
		const uint16_t word = b->xp.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_CARD:
		return b->card.read(offset);
	case DEV_CARD_STATUS:
		return b->card_status();
	default:
		return 0;
	}
}

uint16_t Jv1080::bus_read16(void *user, uint32_t address)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
		return b->xp.read(offset >> 1, 0xffff);
	return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
}

void Jv1080::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_GA:
		b->ga_write(offset, data);
		break;
	case DEV_XP:
		b->xp.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00);
		break;
	case DEV_CARD:
		b->card.write(offset, data);
		break;
	default:
		break;
	}
}

void Jv1080::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
	{
		b->xp.write(offset >> 1, data, 0xffff);
		return;
	}
	bus_write8(user, address, data >> 8);
	bus_write8(user, address + 1, data);
}

uint16_t Jv1080::bus_read_port(void *user, int port)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	uint16_t data = 0xffff;
	if (port != SH2_PORT_B)
		return data;
	if (!b->board_present_[SCEMU_SRJV80_SLOTS] || (b->frame_ < b->pcm_out_until_ && b->pcm_out_until_ - b->frame_ <= JV1080_SAMPLE_RATE / 2))
		data &= (uint16_t)~(1u << PORT_B_PCM);
	for (int slot = 0; slot < SCEMU_SRJV80_SLOTS; slot++)
		if (!b->board_present_[slot])
			data &= (uint16_t)~(1u << (PORT_B_EXP + slot));
	return data;
}

uint16_t Jv1080::bus_read_adc(void *user, int channel)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	if (channel == 0)
		return b->card.size ? ADC_HEALTHY_CELL : 0;
	return channel == 1 ? ADC_HEALTHY_CELL : 0;
}

void Jv1080::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the wave boards and the cards */

void Jv1080::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < JV1080_BOARDS; n++)
		if (board_present_[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &board_id_[n], sizeof(board_id_[n]));
		}
	rom_id_ = id;
}

static int slot_index(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80)
		return slot >= 0 && slot < SCEMU_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_PCM)
		return slot == 0 ? SCEMU_SRJV80_SLOTS : -1;
	return -1;
}

const char *Jv1080::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool pcm = kind == SCEMU_SLOT_PCM;
	const size_t base = pcm ? JV1080_PCM_BASE : JV1080_SRJV80_BASE + (size_t)slot * JV1080_SRJV80_STRIDE;
	const size_t window = pcm ? JV1080_PCM_SIZE : JV1080_SRJV80_SIZE;
	if (image)
	{
		if (pcm ? (size < 0x100000 || size > 0x200000 || (size & 0x7ffff)) : (size < 0x200000 || size > JV1080_SRJV80_SIZE || (size & 0x7ffff)))
			return pcm ? "PCM cards are 1 or 2 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	wave_space.unmap(base);
	if (pcm && image && board_present_[index])
		pcm_out_until_ = frame_ + JV1080_SAMPLE_RATE / 2;
	board_present_[index] = image != nullptr;
	board_id_[index] = 0;
	if (image)
	{
		wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRJV80);
		wave_space.map_memory(base, window, wave.get() + base, size, false);
		board_id_[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Jv1080::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int index = slot_index(kind, slot);
	return index >= 0 && board_present_[index];
}

/* ---------------------------------------------------------------- lifetime */

bool Jv1080::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&jv1080_out_jv1080_phased_circuit, &analog_model_);
	display_period_ = JV1080_DISPLAY_REQUEST_CYCLES;
	midi_.init(&cpu, JV1080_MIDI_PORTS, JV1080_SAMPLE_RATE);
	jit_.init(config);

	boot_rom.reset(new (std::nothrow) uint8_t[JV1080_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[JV1080_PROGRAM_ROM_SIZE]);
	wave.reset(new (std::nothrow) uint8_t[JV1080_WAVE_SPACE_SIZE]());
	ram.reset(new (std::nothrow) uint8_t[JV1080_RAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[JV1080_SRAM_SIZE]());
	if (!boot_rom || !program_rom || !wave || !ram || !sram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, JV1080_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, JV1080_PROGRAM_ROM_SIZE);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_JV1080, roms))
		return false;
	const uint8_t *set = waves.data;
	memcpy(wave.get(), set, JV1080_WAVE_ROM_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, wave.get(), JV1080_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.set_model(SH2_MODEL_SH7034);
	cpu.map(0x00000000, JV1080_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(0x01000000, JV1080_RAM_SIZE, ram.get(), true);
	cpu.map(0x02000000, JV1080_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.map(0x02380000, JV1080_SRAM_SIZE, sram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xp::Link link = { xp_irq, nullptr, nullptr, nullptr, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, 1u << 24, wave.get(), JV1080_WAVE_ROM_SIZE, false);
	if (!xp.init(&link, &jit_, &wave_space.bus))
		return false;
	xp.state_strobes = XP_STROBES;
	hd44780.init();
	return true;
}

void Jv1080::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_quarters_ = 0;
	display_cycles_ = display_period_;
	frame_ = 0;
	pcm_out_until_ = 0;
	stable_since_ = 0;
	std::ranges::fill(lcd_seen_, 0);
	midi_.queue.reset();
	xp.reset();
	hd44780.reset();
	ga_reset();
	cpu.reset();
	blank_sram_ = sram_blank();
}

/* ---------------------------------------------------------------- the frame */

void Jv1080::run_frame()
{
	const uint32_t rate = xp.frame_rate;
	midi_.deliver(frame_, rate);
	hd44780.advance(1000000000u / rate);

	cycle_quarters_ += xp_per_frame(JV1080_CYCLE_QUARTERS_PER_FRAME, rate);
	const int64_t target = (int64_t)(cycle_quarters_ >> 2) - cpu_overshoot_;
	cycle_quarters_ &= 3;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		if (slice > display_cycles_)
			slice = display_cycles_;
		const int taken = cpu.run(slice);
		ran += taken;
		uint32_t left = taken;
		while (left >= display_cycles_)
		{
			left -= display_cycles_;
			display_cycles_ = display_period_;
			cpu.set_dreq(0, true);
			cpu.set_dreq(0, false);
		}
		display_cycles_ -= left;
	}
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;

	ga_frame();
	xp.run_frame();

	if (memcmp(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_)) != 0)
	{
		memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
	}
	if (analog_out.on)
	{
		int32_t words[JV1080_OUT_JV1080_CHANNELS];
		for (int n = 0; n < JV1080_OUT_JV1080_CHANNELS; n++)
			words[n] = xp.output(n);
		analog_out.run(words, xp.frame_rate);
	}
	frame_++;
}

bool Jv1080::idle() const
{
	return hd44780.out.display_on && frame_ - stable_since_ >= (uint64_t)xp.frame_rate * JV1080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_PALETTE, 0x00 }, { SCEMU_BUTTON_F1, 0x01 }, { SCEMU_BUTTON_F4, 0x02 }, { SCEMU_BUTTON_F7, 0x03 },
	{ SCEMU_BUTTON_UTILITY, 0x04 }, { SCEMU_BUTTON_SOUND_B, 0x05 }, { SCEMU_BUTTON_PERFORM, 0x06 }, { SCEMU_BUTTON_USER_CARD, 0x07 },
	{ SCEMU_BUTTON_PARAMETER, 0x08 }, { SCEMU_BUTTON_F2, 0x09 }, { SCEMU_BUTTON_F5, 0x0a }, { SCEMU_BUTTON_F8, 0x0b },
	{ SCEMU_BUTTON_EFFECTS_ON_OFF, 0x0c }, { SCEMU_BUTTON_SOUND_C, 0x0d }, { SCEMU_BUTTON_PATCH, 0x0e }, { SCEMU_BUTTON_PRESET, 0x0f },
	{ SCEMU_BUTTON_PAGE, 0x10 }, { SCEMU_BUTTON_F3, 0x11 }, { SCEMU_BUTTON_F6, 0x12 }, { SCEMU_BUTTON_SYSTEM, 0x13 },
	{ SCEMU_BUTTON_SOUND_A, 0x14 }, { SCEMU_BUTTON_SOUND_D, 0x15 }, { SCEMU_BUTTON_RHYTHM, 0x16 }, { SCEMU_BUTTON_EXP, 0x17 },
	{ SCEMU_BUTTON_CURSOR_DOWN, 0x18 }, { SCEMU_BUTTON_CURSOR_LEFT, 0x19 }, { SCEMU_BUTTON_CURSOR_UP, 0x1b },
	{ SCEMU_BUTTON_CURSOR_RIGHT, 0x1c }, { SCEMU_BUTTON_SHIFT, 0x1d }, { SCEMU_BUTTON_EXIT, 0x1e }, { SCEMU_BUTTON_ENTER, 0x1f },
};

void Jv1080::button(scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_INC || button == SCEMU_BUTTON_DEC || button == SCEMU_BUTTON_VALUE)
	{
		const int reg = button == SCEMU_BUTTON_VALUE;
		const uint8_t mask = button == SCEMU_BUTTON_PREVIEW ? 0x02 : button == SCEMU_BUTTON_INC ? 0x04 :
			button == SCEMU_BUTTON_DEC ? 0x08 : 0x01;
		if (down)
			ga_.direct[reg] |= mask;
		else
			ga_.direct[reg] &= ~mask;
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(ga_.keys, code, down);
}

void Jv1080::dial(int steps)
{
	ga_.dial_pending += steps;
}

uint32_t Jv1080::leds() const
{
	return (uint32_t)ga_.leds[0] | ((uint32_t)ga_.leds[1] << 8) | ((uint32_t)ga_.leds[2] << 16) |
		((uint32_t)(ga_.port_out & 0x01) << 24);
}

/* ---------------------------------------------------------------- factory preset from the panel */

bool Jv1080::factory_reset()
{
	PanelScript panel(*this);
	panel.tap(SCEMU_BUTTON_UTILITY);
	if (!panel.wait_for("WRITE", 3) || !lcd_shows(&hd44780.out, "COPY"))
		return false;
	panel.tap(SCEMU_BUTTON_F7);
	if (!panel.wait_for("Internal", 3))
		return false;
	panel.tap(SCEMU_BUTTON_DEC);
	panel.tap(SCEMU_BUTTON_EXIT);
	panel.tap(SCEMU_BUTTON_UTILITY);
	if (!panel.wait_for("WRITE", 3))
		return false;
	panel.tap(SCEMU_BUTTON_CURSOR_DOWN);
	if (!panel.wait_for("FACTORY", 3))
		return false;
	panel.tap(SCEMU_BUTTON_F7);
	if (!panel.wait_for("Press ENTER", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("COMPLETE", 10))
		return false;
	const uint64_t limit = frame_ + 60 * (uint64_t)xp.frame_rate;
	do
		run_frame();
	while (!(idle() && lcd_shows(&hd44780.out, "PLAY")) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	blank_sram_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Jv1080::type = { Jv1080::validate_roms, nullptr, Jv1080::create };

std::unique_ptr<Board> Jv1080::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Jv1080> b(new (std::nothrow) Jv1080());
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

uint64_t Jv1080::frame() const
{
	return frame_;
}
uint64_t Jv1080::rom_id() const
{
	return rom_id_;
}
uint32_t Jv1080::sample_rate() const
{
	return xp.frame_rate;
}
int Jv1080::output_count() const
{
	return JV1080_OUTPUTS;
}

int32_t Jv1080::output(int pair, int channel) const
{
	return analog_out.on ? analog_out.out[pair * 2 + channel] : xp.output(pair * 2 + channel);
}

int Jv1080::output_phases() const
{
	return analog_out.on && xp.frame_rate == (uint32_t)analog_out.circuit->rate ? analog_out.circuit->phases : 1;
}

int32_t Jv1080::output_at(int pair, int channel, int phase) const
{
	return analog_out.aside ? output(pair, channel) : analog_out.out[phase * analog_out.circuit->outputs + pair * 2 + channel];
}

analog::Stage *Jv1080::analog()
{
	return &analog_out;
}

MidiQueue *Jv1080::midi()
{
	return &midi_.queue;
}

void Jv1080::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Jv1080::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void Jv1080::lcd_ack()
{
	hd44780.out.changed = false;
}
scemu_display_kind_t Jv1080::display_kind() const
{
	return SCEMU_DISPLAY_CHARACTER;
}
bool Jv1080::memory_damaged() const
{
	return blank_sram_;
}
size_t Jv1080::nvram_size() const
{
	return JV1080_SRAM_SIZE;
}

size_t Jv1080::nvram_get(void *buffer, size_t size) const
{
	if (size < JV1080_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), JV1080_SRAM_SIZE);
	return JV1080_SRAM_SIZE;
}

bool Jv1080::nvram_set(const void *buffer, size_t size)
{
	if (size != JV1080_SRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, JV1080_SRAM_SIZE);
	cpu.jit_written(0x02380000, JV1080_SRAM_SIZE);
	blank_sram_ = sram_blank();
	return true;
}

int Jv1080::unit_setting(const char *key) const
{
	return !strcmp(key, "tx_edit") ? (sram[JV1080_SYSTEM_TX_EDIT] & 0x04) != 0 : -1;
}

const char *Jv1080::set_unit_setting(const char *key, int value)
{
	if (strcmp(key, "tx_edit"))
		return "the machine keeps no such setting";
	if (value < 0 || value > 1)
		return "the value is out of the setting's range";
	sram[JV1080_SYSTEM_TX_EDIT] = (uint8_t)(value ? sram[JV1080_SYSTEM_TX_EDIT] | 0x04 : sram[JV1080_SYSTEM_TX_EDIT] & ~0x04);
	cpu.jit_written(0x02380000 + JV1080_SYSTEM_TX_EDIT, 1);
	return nullptr;
}

/* ---------------------------------------------------------------- the state */

bool Jv1080::state_restored(void *user)
{
	Jv1080 *b = static_cast<Jv1080 *>(user);
	b->cpu.jit_flush();
	memcpy(b->lcd_seen_, b->hd44780.out.ddram, sizeof(b->lcd_seen_));
	return true;
}

void Jv1080::state_register(StateRegistry *reg)
{
	reg->chunk("BRDJ");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_quarters_);
	reg->var(3, display_cycles_);
	reg->var(4, frame_);
	reg->var(5, stable_since_);

	reg->chunk("SH1 ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), JV1080_RAM_SIZE);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), JV1080_SRAM_SIZE);
	reg->flag(2, blank_sram_);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("XP  ");
	xp.state(reg);

	reg->chunk("GAJ ");
	reg->array(1, ga_.config);
	reg->array(2, ga_.leds);
	reg->var(3, ga_.pending);
	reg->array(4, ga_.scan_state);
	reg->var(5, ga_.port_out);
	reg->var(6, ga_.encoder_state);
	reg->var(7, ga_.encoder_delta);
	reg->array(8, ga_.fifo);
	reg->var(9, ga_.head);
	reg->var(10, ga_.tail);
	reg->array(11, ga_.keys);
	reg->array(12, ga_.direct);
	reg->var(13, ga_.dial);
	reg->var(14, ga_.dial_pending);
	reg->var(15, ga_.tick_a);
	reg->var(16, ga_.tick_b);
	reg->var(17, ga_.tick_c);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

void Jv1080::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_PROGRAM)
		scemu_peek_cpu(&cpu, address, buffer, count);
	else
		wave_space.peek(address, buffer, count, width);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_JV1080[] = { { "MIX OUT", "mix", true, false }, { "DIRECT OUT 1", "direct1", true, false }, { "DIRECT OUT 2", "direct2", true, false } };

/* each pair's jacks cross-wired through their contacts */
const scemu_jack_t OUT_JACKS_JV1080[] = {
	{ "MIX OUT L (MONO)", "mix-l", 0, 0, 1, 0.50027 },
	{ "MIX OUT R", "mix-r", 0, 1, 0, 0.50027 },
	{ "OUTPUT 1 L", "out-1-l", 1, 0, 3, 0.50027 },
	{ "OUTPUT 1 R", "out-1-r", 1, 1, 2, 0.50027 },
	{ "OUTPUT 2 L", "out-2-l", 2, 0, 5, 0.50027 },
	{ "OUTPUT 2 R", "out-2-r", 2, 1, 4, 0.50027 }
};

const Model MODELS[] = {
	{ 14, { SCEMU_MODEL("jv1080", "JV-1080", "JV"), .emulated = true, .headless = false, .sockets = { SCEMU_SRJV80_SLOTS, 0, true, true, "M-512E" },
		  SCEMU_PAIRS(OUT_JV1080, 3), SCEMU_OUT_JACKS(OUT_JACKS_JV1080), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants) },
	  &Jv1080::type, 1, 0, JV1080_DATA_CARD_MAX, false, false, false },
	{ 15, { SCEMU_MODEL("jv1010", "JV-1010", "JV") },
	  nullptr, 5, 0, 0, false, false, false },
};

}

extern const Models jv1080_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
