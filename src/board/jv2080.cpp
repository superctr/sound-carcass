#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "scemu/scemu_internal.h"
#include "board/jv2080.h"
#include "board/model.h"
#include "board/board_shared.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

namespace scemu::board
{

constexpr int GA_SOURCE_KEY = 0;
constexpr int GA_SOURCE_ENCODER = 1;
constexpr int GA_SOURCE_TICK_B = 5;
constexpr int GA_SOURCE_TICK_B_TX = 6;
constexpr int GA_SOURCE_TICK_C = 8;
constexpr int GA_SOURCE_TICK_A = 9;

constexpr int GA_ROWS = 0x00;
constexpr int GA_LEDS = 0x10;
constexpr int GA_CONFIG = 0x20;
constexpr int GA_DIRECT_A = 0x3a;
constexpr int GA_DIRECT_B = 0x3b;
constexpr int GA_SOURCE = 0x3c;
constexpr int GA_ENCODER = 0x3d;
constexpr int GA_KEY = 0x3e;

constexpr int GA_LINES = 8;
constexpr int GA_LAMP_ROWS = 4;
constexpr int GA_LAMP_COLUMNS = 6;
constexpr int DIRECT_PREVIEW = 0x02;
constexpr int DIRECT_MIDI_LAMP = 0x04;
constexpr int DIRECT_VALUE = 0x08;

constexpr int ADC_HEALTHY_CELL = 620;
constexpr int ADC_HEALTHY_CARD = 440;

constexpr uint32_t SRAM_BASE = 0x02000000u;
constexpr uint32_t SYSTEM_TX_EDIT = 0x3eu;
constexpr uint8_t SYSTEM_TX_EDIT_BIT = 0x20;
constexpr uint32_t TEXT_BASE = 0x1800u;
constexpr uint32_t TEXT_SIZE = 540u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

/* the sockets A to H on the XP's wave bus, and their sense lines on port B */
static const uint32_t SLOT_BASE[JV2080_SLOTS] =
{
	0x5800000, 0x5000000, 0x3800000, 0x3000000, 0x4000000, 0x4800000, 0x2000000, 0x2800000
};
static const uint8_t SLOT_SENSE[JV2080_SLOTS] = { 7, 6, 5, 4, 0, 1, 2, 3 };

const char *Jv2080::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != JV2080_BOOT_ROM_SIZE)
		return "mask ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != JV2080_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	return WAVE_SET_JV1080.check(roms);
}

bool Jv2080::sram_blank() const
{
	return std::all_of(sram.get(), sram.get() + JV2080_SRAM_SIZE, [](uint8_t b) { return b == 0; });
}

/* ---------------------------------------------------------------- the gate array */

void Jv2080::ga_update()
{
	cpu.set_irq(SH2_IRQ7, ga_.pending != 0);
}

void Jv2080::ga_raise(int source)
{
	ga_.pending |= 1u << source;
	ga_update();
}

void Jv2080::key_queue(uint8_t code)
{
	Jv2080::Ga *ga = &ga_;
	const uint8_t next = (ga->tail + 1) % JV2080_KEY_FIFO;
	if (next == ga->head)
		return;
	ga->fifo[ga->tail] = code;
	ga->tail = next;
	ga_raise(GA_SOURCE_KEY);
}

void Jv2080::ga_reset()
{
	Jv2080::Ga *ga = &ga_;
	std::ranges::fill(ga->config, 0);
	std::ranges::fill(ga->leds, 0);
	std::ranges::fill(ga->scan_state, 0);
	memset(ga->port_out, 0, sizeof(ga->port_out));
	ga->pending = 0;
	ga->encoder_state = ga->dial;
	ga->encoder_delta = 0;
	ga->head = ga->tail = 0;
	ga->tick_a = ga->tick_b = ga->tick_c = 0;
}

uint8_t Jv2080::ga_read(uint32_t reg)
{
	Jv2080::Ga *ga = &ga_;
	switch (reg)
	{
	case GA_DIRECT_A:
		return 0xfe | (ga->port_out[0] & 0x01);
	case GA_DIRECT_B:
		return (uint8_t)~ga->direct;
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
		ga->head = (ga->head + 1) % JV2080_KEY_FIFO;
		if (ga->head != ga->tail)
			ga_raise(GA_SOURCE_KEY);
		return code;
	}
	default:
		if (reg < GA_ROWS + GA_LINES)
			return ga->scan_state[reg - GA_ROWS];
		if (reg >= GA_LEDS && reg < GA_LEDS + 16)
			return ga->leds[reg & 15];
		if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
			return ga->config[reg - GA_CONFIG];
		return 0;
	}
}

void Jv2080::ga_write(uint32_t reg, uint8_t data)
{
	Jv2080::Ga *ga = &ga_;
	if (reg >= GA_LEDS && reg < GA_LEDS + 16)
		ga->leds[reg & 15] = data;
	else if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
		ga->config[reg - GA_CONFIG] = data;
	else if (reg == GA_DIRECT_A || reg == GA_DIRECT_B)
		ga->port_out[reg & 1] = data;
}

void Jv2080::ga_scan()
{
	Jv2080::Ga *ga = &ga_;
	for (int line = 0; line < GA_LINES; line++)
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

void Jv2080::ga_frame()
{
	Jv2080::Ga *ga = &ga_;
	const uint32_t rate = xp.frame_rate;
	if (++ga->tick_a >= xp_frames_for(JV2080_TICK_A_FRAMES, rate))
	{
		ga->tick_a = 0;
		ga_scan();
	}
	if (++ga->tick_b >= xp_frames_for(JV2080_TICK_B_FRAMES, rate))
	{
		ga->tick_b = 0;
		ga_raise(GA_SOURCE_TICK_B);
		ga_raise(GA_SOURCE_TICK_B_TX);
	}
	if (++ga->tick_c >= xp_frames_for(JV2080_TICK_C_FRAMES, rate))
	{
		ga->tick_c = 0;
		ga_raise(GA_SOURCE_TICK_C);
	}
}

/* ---------------------------------------------------------------- the tone generator and the EFX */

void Jv2080::xp_irq(void *user, bool state)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	b->cpu.set_irq(SH2_IRQ6, state);
}

/* port A's six lines: the CSP-2's returns of the three EFX, a stereo pair each */
int32_t Jv2080::xp_port_a_in(void *user, int strobe)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	return strobe < JV2080_EFX_WORDS ? b->csp.serial_read(JV2080_EFX_CHANNEL + (unsigned)strobe) : 0;
}

/* ---------------------------------------------------------------- the SH-1's bus */

enum { DEV_NONE, DEV_XP, DEV_CSP, DEV_SED, DEV_CARD, DEV_CARD_STATUS, DEV_GA };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x04000000 && address < 0x04004000)
	{
		*offset = address & 0x3fff;
		return DEV_XP;
	}
	if (address >= 0x04200000 && address < 0x04204000)
	{
		*offset = address & 0x3fff;
		return DEV_CSP;
	}
	if (address >= 0x04280000 && address < 0x04280002)
	{
		*offset = address & 1;
		return DEV_SED;
	}
	if (address >= 0x04300000 && address < 0x04320000)
	{
		*offset = address & 0xffff;
		return (address & 0x10000) ? DEV_CARD_STATUS : DEV_CARD;
	}
	if (address >= 0x04380000 && address < 0x04380040)
	{
		*offset = address & 0x3f;
		return DEV_GA;
	}
	return DEV_NONE;
}

uint8_t Jv2080::card_status() const
{
	return (card.size ? 0x02 : 0x00) | ((card.size && !card.write_protected) ? 0x01 : 0x00);
}

uint8_t Jv2080::bus_read8(void *user, uint32_t address)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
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
	case DEV_CSP:
		return b->csp.window_read(offset);
	case DEV_SED:
		return offset ? b->sed.status() : b->sed.data_read();
	case DEV_CARD:
		return b->card.read(offset);
	case DEV_CARD_STATUS:
		return b->card_status();
	default:
		return 0;
	}
}

uint16_t Jv2080::bus_read16(void *user, uint32_t address)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
		return b->xp.read(offset >> 1, 0xffff);
	return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
}

void Jv2080::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_GA:
		b->ga_write(offset, data);
		break;
	case DEV_XP:
		b->xp.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00);
		break;
	case DEV_CSP:
		b->csp.window_write(offset, data);
		break;
	case DEV_SED:
		if (offset)
			b->sed.write_command(data);
		else
			b->sed.data_write(data);
		break;
	case DEV_CARD:
		b->card.write(offset, data);
		break;
	default:
		break;
	}
}

void Jv2080::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
	{
		b->xp.write(offset >> 1, data, 0xffff);
		return;
	}
	bus_write8(user, address, data >> 8);
	bus_write8(user, address + 1, data);
}

uint16_t Jv2080::bus_read_port(void *user, int port)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	uint16_t data = 0xff00;
	if (port != SH2_PORT_B)
		return 0xffff;
	for (int slot = 0; slot < JV2080_SLOTS; slot++)
		if (b->board_present_[slot])
			data |= 1u << SLOT_SENSE[slot];
	return data;
}

uint16_t Jv2080::bus_read_adc(void *user, int channel)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	if (channel == 0)
		return ADC_HEALTHY_CELL;
	return channel == 1 && b->card.size ? ADC_HEALTHY_CARD : 0;
}

void Jv2080::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the wave boards and the card */

void Jv2080::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < JV2080_SLOTS; n++)
		if (board_present_[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &board_id_[n], sizeof(board_id_[n]));
		}
	rom_id_ = id;
}

const char *Jv2080::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	if (kind != SCEMU_SLOT_SRJV80 || slot < 0 || slot >= JV2080_SLOTS)
		return "no such socket";
	if (image && (size < 0x200000 || size > JV2080_SRJV80_SIZE || (size & 0x7ffff)))
		return "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	const uint32_t base = SLOT_BASE[slot];
	wave_space.unmap(base);
	board_present_[slot] = image != nullptr;
	board_id_[slot] = 0;
	if (image)
	{
		wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRJV80);
		wave_space.map_memory(base, JV2080_SRJV80_SIZE, wave.get() + base, size, false);
		board_id_[slot] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Jv2080::has_board(scemu_slot_kind_t kind, int slot) const
{
	return kind == SCEMU_SLOT_SRJV80 && slot >= 0 && slot < JV2080_SLOTS && board_present_[slot];
}

/* ---------------------------------------------------------------- lifetime */

bool Jv2080::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&sc88_out_jv2080_phased_circuit, &analog_model_);
	midi_.init(&cpu, JV2080_MIDI_PORTS, JV2080_SAMPLE_RATE);
	jit_.init(config);

	boot_rom.reset(new (std::nothrow) uint8_t[JV2080_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[JV2080_PROGRAM_ROM_SIZE]);
	wave.reset(new (std::nothrow) uint8_t[JV2080_WAVE_SPACE_SIZE]());
	ram.reset(new (std::nothrow) uint8_t[JV2080_RAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[JV2080_SRAM_SIZE]());
	if (!boot_rom || !program_rom || !wave || !ram || !sram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, JV2080_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, JV2080_PROGRAM_ROM_SIZE);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_JV1080, roms))
		return false;
	const uint8_t *set = waves.data;
	memcpy(wave.get(), set, JV2080_WAVE_ROM_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, wave.get(), JV2080_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.set_model(SH2_MODEL_SH7034);
	cpu.map(0x00000000, JV2080_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(0x01000000, JV2080_RAM_SIZE, ram.get(), true);
	cpu.map(SRAM_BASE, JV2080_SRAM_SIZE, sram.get(), true);
	cpu.map(0x06000000, JV2080_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.set_fetch_states(JV2080_FLASH_AREA, JV2080_FLASH_STATES);
	cpu.set_data_states(JV2080_DRAM_AREA, JV2080_DRAM_CYCLE, JV2080_DRAM_CYCLE, JV2080_DRAM_CYCLE + JV2080_DRAM_PAGE);
	cpu.set_data_states(JV2080_SRAM_AREA, JV2080_SRAM_CYCLE, 2 * JV2080_SRAM_CYCLE, 4 * JV2080_SRAM_CYCLE);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xp::Link link = { xp_irq, nullptr, xp_port_a_in, nullptr, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, 1u << 24, wave.get(), JV2080_WAVE_ROM_SIZE, false);
	if (!xp.init(&link, &jit_, &wave_space.bus))
		return false;
	xp.state_strobes = XP_STROBES;
	if (!csp.init(&jit_, CSP_ERAM_MAX))
		return false;
	csp.set_eram_bits(JV2080_CSP_ERAM_BITS);
	sed.init();
	sed.set_memory_size(JV2080_SED_MEMORY);
	return true;
}

void Jv2080::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_quarters_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	midi_.queue.reset();
	xp.reset();
	csp.reset();
	sed.reset();
	sed_seen_ = sed.generation;
	ga_reset();
	cpu.reset();
	cpu.set_dreq(0, true);
	blank_sram_ = sram_blank();
}

/* ---------------------------------------------------------------- the frame */

void Jv2080::run_frame()
{
	const uint32_t rate = xp.frame_rate;
	midi_.deliver(frame_, rate);

	cycle_quarters_ += xp_per_frame(JV2080_CYCLE_QUARTERS_PER_FRAME, rate);
	const int64_t target = (int64_t)(cycle_quarters_ >> 2) - cpu_overshoot_;
	cycle_quarters_ &= 3;
	int64_t ran = 0;
	while (ran < target)
		ran += cpu.run(target - ran);
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;

	ga_frame();
	xp.run_frame();
	for (int n = 0; n < JV2080_EFX_WORDS; n++)
		csp.serial_write(JV2080_EFX_CHANNEL + (unsigned)n, xp.port_a_word(n));
	csp.run_sample(JV2080_CSP_SLOTS);

	if (sed.generation != sed_seen_)
	{
		sed_seen_ = sed.generation;
		stable_since_ = frame_;
	}
	if (analog_out.on)
	{
		int32_t words[JV2080_OUTPUTS * 2];
		for (int n = 0; n < JV2080_OUTPUTS * 2; n++)
			words[n] = xp.output(n);
		analog_out.run(words, xp.frame_rate);
	}
	frame_++;
}

bool Jv2080::idle() const
{
	return sed.display_on && frame_ - stable_since_ >= (uint64_t)xp.frame_rate * JV2080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, 0x00 }, { SCEMU_BUTTON_CURSOR_DOWN, 0x01 }, { SCEMU_BUTTON_CURSOR_RIGHT, 0x02 },
	{ SCEMU_BUTTON_RX, 0x03 }, { SCEMU_BUTTON_PAGE, 0x04 }, { SCEMU_BUTTON_PATCH_FINDER, 0x05 }, { SCEMU_BUTTON_REVERB, 0x06 },
	{ SCEMU_BUTTON_DEC, 0x08 }, { SCEMU_BUTTON_CURSOR_UP, 0x09 }, { SCEMU_BUTTON_INC, 0x0a }, { SCEMU_BUTTON_PART_8, 0x0b },
	{ SCEMU_BUTTON_PART_4, 0x0c }, { SCEMU_BUTTON_EXP, 0x0d }, { SCEMU_BUTTON_CHORUS, 0x0e }, { SCEMU_BUTTON_SYSTEM, 0x0f },
	{ SCEMU_BUTTON_F6, 0x10 }, { SCEMU_BUTTON_EXIT, 0x11 }, { SCEMU_BUTTON_F5, 0x12 }, { SCEMU_BUTTON_PART_7, 0x13 },
	{ SCEMU_BUTTON_PART_3, 0x14 }, { SCEMU_BUTTON_PRESET, 0x15 }, { SCEMU_BUTTON_EFFECTS, 0x16 }, { SCEMU_BUTTON_RHYTHM, 0x17 },
	{ SCEMU_BUTTON_F3, 0x18 }, { SCEMU_BUTTON_F2, 0x19 }, { SCEMU_BUTTON_F4, 0x1a }, { SCEMU_BUTTON_PART_6, 0x1b },
	{ SCEMU_BUTTON_PART_2, 0x1c }, { SCEMU_BUTTON_CARD, 0x1d }, { SCEMU_BUTTON_UNDO, 0x1e }, { SCEMU_BUTTON_PATCH, 0x1f },
	{ SCEMU_BUTTON_UTILITY, 0x20 }, { SCEMU_BUTTON_F1, 0x21 }, { SCEMU_BUTTON_PART_5, 0x23 }, { SCEMU_BUTTON_PART_1, 0x24 },
	{ SCEMU_BUTTON_USER, 0x25 }, { SCEMU_BUTTON_SHIFT, 0x26 }, { SCEMU_BUTTON_PERFORM, 0x27 },
};

void Jv2080::button(scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_VALUE)
	{
		const uint8_t mask = button == SCEMU_BUTTON_PREVIEW ? DIRECT_PREVIEW : DIRECT_VALUE;
		if (down)
			ga_.direct |= mask;
		else
			ga_.direct &= ~mask;
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(ga_.keys, code, down);
}

void Jv2080::dial(int steps)
{
	ga_.dial_pending += steps;
}

/* the lamps as the matrix has them, six a row: bit 6 * row + column; bit 24 the MIDI MESSAGE lamp */
uint32_t Jv2080::leds() const
{
	uint32_t leds = 0;
	for (int row = 0; row < GA_LAMP_ROWS; row++)
		leds |= (uint32_t)(ga_.leds[row] & ((1u << GA_LAMP_COLUMNS) - 1)) << (row * GA_LAMP_COLUMNS);
	if (!(ga_.port_out[1] & DIRECT_MIDI_LAMP))
		leds |= 1u << 24;
	return leds;
}

/* ---------------------------------------------------------------- factory preset from the panel */

bool Jv2080::screen_shows(const char *text) const
{
	const size_t len = strlen(text);
	for (uint32_t at = 0; at + len <= TEXT_SIZE; at++)
		if (!memcmp(sed.memory.data() + ((TEXT_BASE + at) & (JV2080_SED_MEMORY - 1)), text, len) && TEXT_BASE + at + len <= JV2080_SED_MEMORY)
			return true;
	return false;
}

bool Jv2080::panel_shows(void *user, const char *text)
{
	return static_cast<const Jv2080 *>(user)->screen_shows(text);
}

bool Jv2080::factory_reset()
{
	PanelScript panel(*this, panel_shows, this);
	panel.tap(SCEMU_BUTTON_UTILITY);
	if (!panel.wait_for("Menu 1", 3))
		return false;
	panel.tap(SCEMU_BUTTON_F6);
	panel.tap(SCEMU_BUTTON_F6);
	if (!panel.wait_for("<Menu 3>", 3))
		return false;
	panel.tap(SCEMU_BUTTON_F1);
	if (!panel.wait_for("Press [Execute]", 3))
		return false;
	panel.tap(SCEMU_BUTTON_F6);
	if (panel.wait_for("Write Protect", 2))
	{
		panel.tap(SCEMU_BUTTON_DEC);
		panel.tap(SCEMU_BUTTON_F6);
		panel.tap(SCEMU_BUTTON_F6);
	}
	const uint64_t limit = frame_ + 60 * (uint64_t)xp.frame_rate;
	do
		run_frame();
	while (!(idle() && screen_shows("Play") && !screen_shows("Factory")) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	blank_sram_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Jv2080::type = { Jv2080::validate_roms, nullptr, Jv2080::create };

std::unique_ptr<Board> Jv2080::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Jv2080> b(new (std::nothrow) Jv2080());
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

uint64_t Jv2080::frame() const
{
	return frame_;
}
uint64_t Jv2080::rom_id() const
{
	return rom_id_;
}
uint32_t Jv2080::sample_rate() const
{
	return xp.frame_rate;
}
int Jv2080::output_count() const
{
	return JV2080_OUTPUTS;
}

int32_t Jv2080::output(int pair, int channel) const
{
	return analog_out.on ? analog_out.out[pair * 2 + channel] : xp.output(pair * 2 + channel);
}

int Jv2080::output_phases() const
{
	return analog_out.on && xp.frame_rate == (uint32_t)analog_out.circuit->rate ? analog_out.circuit->phases : 1;
}

int32_t Jv2080::output_at(int pair, int channel, int phase) const
{
	return analog_out.aside ? output(pair, channel) : analog_out.out[phase * analog_out.circuit->outputs + pair * 2 + channel];
}

analog::Stage *Jv2080::analog()
{
	return &analog_out;
}

MidiQueue *Jv2080::midi()
{
	return &midi_.queue;
}

void Jv2080::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Jv2080::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	return &lcd_view_;
}

bool Jv2080::bitmap(uint8_t *frame)
{
	sed.render(frame, JV2080_SCREEN_WIDTH, JV2080_SCREEN_HEIGHT);
	return true;
}

core::Size Jv2080::bitmap_size() const
{
	return { JV2080_SCREEN_WIDTH, JV2080_SCREEN_HEIGHT };
}

uint32_t Jv2080::bitmap_generation() const
{
	return sed.generation;
}
scemu_display_kind_t Jv2080::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}
bool Jv2080::memory_damaged() const
{
	return blank_sram_;
}
size_t Jv2080::nvram_size() const
{
	return JV2080_SRAM_SIZE;
}

size_t Jv2080::nvram_get(void *buffer, size_t size) const
{
	if (size < JV2080_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), JV2080_SRAM_SIZE);
	return JV2080_SRAM_SIZE;
}

bool Jv2080::nvram_set(const void *buffer, size_t size)
{
	if (size != JV2080_SRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, JV2080_SRAM_SIZE);
	cpu.jit_written(SRAM_BASE, JV2080_SRAM_SIZE);
	blank_sram_ = sram_blank();
	return true;
}

int Jv2080::unit_setting(const char *key) const
{
	return !strcmp(key, "tx_edit") ? (sram[SYSTEM_TX_EDIT] & SYSTEM_TX_EDIT_BIT) != 0 : -1;
}

const char *Jv2080::set_unit_setting(const char *key, int value)
{
	if (strcmp(key, "tx_edit"))
		return "the machine keeps no such setting";
	if (value < 0 || value > 1)
		return "the value is out of the setting's range";
	sram[SYSTEM_TX_EDIT] = (uint8_t)(value ? sram[SYSTEM_TX_EDIT] | SYSTEM_TX_EDIT_BIT : sram[SYSTEM_TX_EDIT] & ~SYSTEM_TX_EDIT_BIT);
	cpu.jit_written(SRAM_BASE + SYSTEM_TX_EDIT, 1);
	return nullptr;
}

/* ---------------------------------------------------------------- the state */

bool Jv2080::state_restored(void *user)
{
	Jv2080 *b = static_cast<Jv2080 *>(user);
	b->cpu.jit_flush();
	b->sed_seen_ = b->sed.generation;
	return true;
}

void Jv2080::state_register(StateRegistry *reg)
{
	reg->chunk("BRDJ");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_quarters_);
	reg->var(4, frame_);
	reg->var(5, stable_since_);

	reg->chunk("SH1 ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), JV2080_RAM_SIZE);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), JV2080_SRAM_SIZE);
	reg->flag(2, blank_sram_);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("XP  ");
	xp.state(reg);

	reg->chunk("CSP ");
	csp.state(reg);

	reg->chunk("GAJ ");
	reg->array(1, ga_.config);
	reg->array(2, ga_.leds);
	reg->var(3, ga_.pending);
	reg->array(4, ga_.scan_state);
	reg->array(5, ga_.port_out);
	reg->var(6, ga_.encoder_state);
	reg->var(7, ga_.encoder_delta);
	reg->array(8, ga_.fifo);
	reg->var(9, ga_.head);
	reg->var(10, ga_.tail);
	reg->array(11, ga_.keys);
	reg->var(12, ga_.direct);
	reg->var(13, ga_.dial);
	reg->var(14, ga_.dial_pending);
	reg->var(15, ga_.tick_a);
	reg->var(16, ga_.tick_b);
	reg->var(17, ga_.tick_c);

	reg->chunk("SED ");
	sed.state(reg);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

void Jv2080::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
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
const scemu_jack_t OUT_JACKS_JV2080[] = {
	{ "MIX L (MONO)", "mix-l", 0, 0, 1, 0.50054 },
	{ "MIX R", "mix-r", 0, 1, 0, 0.50054 },
	{ "DIRECT 1 L", "direct-1-l", 1, 0, 3, 0.50054 },
	{ "DIRECT 1 R", "direct-1-r", 1, 1, 2, 0.50054 },
	{ "DIRECT 2 L", "direct-2-l", 2, 0, 5, 0.50054 },
	{ "DIRECT 2 R", "direct-2-r", 2, 1, 4, 0.50054 }
};

const Model MODELS[] = {
	{ 16, { SCEMU_MODEL("jv2080", "JV-2080", "JV"), .emulated = true, .headless = false, .sockets = { JV2080_SLOTS, 0, false, true, "M-512E" },
		  SCEMU_PAIRS(OUT_JV1080, 3), SCEMU_OUT_JACKS(OUT_JACKS_JV2080), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants) },
	  &Jv2080::type, 6, 0, JV2080_DATA_CARD_MAX, false, false, false },
};

}

extern const Models jv2080_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
