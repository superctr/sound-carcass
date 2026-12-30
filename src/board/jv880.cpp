#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "scemu/scemu_internal.h"
#include "board/jv880.h"
#include "board/model.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

namespace scemu::board
{

constexpr int GA_SOURCE_DIAL_DOWN = 3;
constexpr int GA_SOURCE_DIAL_UP = 4;
constexpr int GA_SOURCE_GP = 5;

constexpr int ADC_NO_CELL = 0x3ff;
constexpr int ADC_CELL = 0x266;
constexpr int PORT7_CARD_STATUS = 0x20;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Jv880::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != JV880_INTERNAL_ROM_SIZE)
		return "the H8/532's ROM must be 32 KB";
	if (!roms->program_rom || roms->program_rom_size != JV880_PROGRAM_ROM_SIZE)
		return "program ROM must be 256 KB";
	return WAVE_SET_JV880.check(roms);
}

bool Jv880::sram_blank() const
{
	return std::all_of(sram.get(), sram.get() + JV880_SRAM_SIZE, [](uint8_t b) { return b == 0; });
}

/* ---------------------------------------------------------------- the GP-4's system registers */

void Jv880::ga_int(int source)
{
	if (((ga_enable_ >> (source - 1)) & 1) && ga_trigger_ == 0)
	{
		ga_trigger_ = source;
		cpu.set_irq(H8500_IRQ0, true);
	}
}

void Jv880::gp_irq(void *user, bool state)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	if (state && !b->gp_irq_)
		b->ga_int(GA_SOURCE_GP);
	b->gp_irq_ = state;
}

uint8_t Jv880::ga_read(uint32_t offset)
{
	if (offset != 2)
		return 0;
	const uint8_t trigger = ga_trigger_;
	ga_trigger_ = 0;
	cpu.set_irq(H8500_IRQ0, false);
	return trigger;
}

void Jv880::lamp_scan(uint8_t was_select)
{
	const uint8_t lines = port7_out_ & port7_ddr_ & 0x1f;
	for (int common = 0; common < 2; common++)
	{
		const bool was = !((was_select >> common) & 1), now = !((panel_select_ >> common) & 1);
		if (was && !now)
			lamps_[common] = lamp_lines_[common];
		if (now)
			lamp_lines_[common] = (was ? lamp_lines_[common] : 0) | lines;
	}
}

void Jv880::ga_write(uint32_t offset, uint8_t data)
{
	if (offset == 1)
	{
		const uint8_t was = panel_select_;
		panel_select_ = data;
		lamp_scan(was);
	}
	else if (offset == 2)
	{
		ga_enable_ = data;
		ga_trigger_ = 0;
		cpu.set_irq(H8500_IRQ0, false);
	}
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_RAM, DEV_SRAM, DEV_GP, DEV_GA, DEV_LCD, DEV_CARD };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x0f000 && address < 0x0f400)
	{
		*offset = address & 0x3f;
		return DEV_GP;
	}
	if (address >= 0x0f400 && address < 0x0f404)
	{
		*offset = address & 3;
		return DEV_GA;
	}
	if (address >= 0x0f404 && address < 0x0f406)
	{
		*offset = address & 1;
		return DEV_LCD;
	}
	if (address >= 0x88000 && address < 0x8e000)
	{
		*offset = address - 0x88000;
		return DEV_RAM;
	}
	if ((address >= 0xc0000 && address < 0xc8000) || (address >= 0xd0000 && address < 0xd8000))
	{
		*offset = address & 0x7fff;
		return DEV_SRAM;
	}
	if (address >= 0xe0000 && address < 0xf8000)
	{
		*offset = address - 0xe0000;
		return DEV_CARD;
	}
	return DEV_NONE;
}

bool Jv880::card_status_selected() const
{
	return (port7_out_ & port7_ddr_ & PORT7_CARD_STATUS) != 0;
}

uint8_t Jv880::card_read(uint32_t offset) const
{
	if (card_status_selected())
		return 0xfc | (card.size ? 0x02 : 0x00) | ((card.size && !card.write_protected) ? 0x01 : 0x00);
	return card.read(offset);
}

uint8_t Jv880::bus_read8(void *user, uint32_t address)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_RAM:  return b->ram[offset];
	case DEV_SRAM: return b->sram[offset];
	case DEV_GP:   return b->gp.read(offset);
	case DEV_GA:   return b->ga_read(offset);
	case DEV_LCD:  return offset ? b->hd44780.read_data() : b->hd44780.read_status();
	case DEV_CARD: return b->card_read(offset);
	default:       return 0;
	}
}

void Jv880::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_RAM:  b->ram[offset] = data; break;
	case DEV_SRAM: b->sram[offset] = data; break;
	case DEV_GP:   b->gp.write(offset, data); break;
	case DEV_GA:   b->ga_write(offset, data); break;
	case DEV_CARD:
		if (!b->card_status_selected())
			b->card.write(offset, data);
		break;
	case DEV_LCD:
		if (offset)
			b->hd44780.data(data);
		else
			b->hd44780.command(data);
		break;
	default: break;
	}
}

uint16_t Jv880::bus_read16(void *user, uint32_t address)
{
	return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
}

void Jv880::bus_write16(void *user, uint32_t address, uint16_t data)
{
	bus_write8(user, address, data >> 8);
	bus_write8(user, address + 1, data);
}

uint8_t Jv880::bus_read_port(void *user, int port)
{
	const Jv880 *b = static_cast<const Jv880 *>(user);
	if (port != H8500_PORT7)
		return 0xff;
	uint8_t pins = 0xff;
	if (!b->socket_present_[JV880_SOCKET_PCM] || (b->frame_ < b->pcm_out_until_ && b->pcm_out_until_ - b->frame_ <= JV880_SAMPLE_RATE / 2))
		pins &= ~0x40;
	if (!b->socket_present_[JV880_SOCKET_EXP])
		pins &= ~0x80;
	for (int row = 0; row < 3; row++)
		if (!((b->panel_select_ >> (2 + row)) & 1))
			pins &= ~b->keys_[row];
	return pins;
}

void Jv880::bus_write_port(void *user, int port, uint8_t data, uint8_t ddr)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	if (port == H8500_PORT7)
	{
		b->port7_out_ = data;
		b->port7_ddr_ = ddr;
		b->lamp_scan(b->panel_select_);
	}
}

uint16_t Jv880::bus_read_adc(void *user, int channel)
{
	const Jv880 *b = static_cast<const Jv880 *>(user);
	if (channel == 0)
		return b->card.size ? ADC_CELL : ADC_NO_CELL;
	return channel == 1 ? ADC_CELL : 0;
}

void Jv880::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	if (channel == H8500_SCI1 && b->midi_out_)
		b->midi_out_(0, &byte, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- the expansion board and the cards */

void Jv880::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < JV880_SOCKETS; n++)
		if (socket_present_[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &socket_id_[n], sizeof(socket_id_[n]));
		}
	rom_id_ = id;
}

static int socket_of(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80 && slot == 0)
		return JV880_SOCKET_EXP;
	if (kind == SCEMU_SLOT_PCM && slot == 0)
		return JV880_SOCKET_PCM;
	return -1;
}

/* the board's or the card's mask ROM reads through the same wiring as the internal ones; a card smaller than its
   chip select repeats through it */
const char *Jv880::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int socket = socket_of(kind, slot);
	if (socket < 0)
		return "no such socket";
	const bool pcm = socket == JV880_SOCKET_PCM;
	const size_t base = pcm ? JV880_PCM_BASE : JV880_EXP_BASE;
	const size_t window = pcm ? JV880_PCM_SIZE : JV880_EXP_SIZE;
	if (image)
	{
		if (pcm ? (size != 0x100000 && size != 0x200000) : (size < 0x200000 || size > JV880_EXP_SIZE || (size & 0x7ffff)))
			return pcm ? "PCM cards are 1 or 2 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	wave_space.unmap(base);
	if (pcm && image && socket_present_[socket])
		pcm_out_until_ = frame_ + JV880_SAMPLE_RATE / 2;
	socket_present_[socket] = image != nullptr;
	socket_id_[socket] = 0;
	if (image)
	{
		wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRJV80);
		wave_space.map_memory(base, window, wave.get() + base, size, false);
		socket_id_[socket] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Jv880::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int socket = socket_of(kind, slot);
	return socket >= 0 && socket_present_[socket];
}

/* ---------------------------------------------------------------- lifetime */

bool Jv880::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(JV880_MIDI_PORTS, JV880_SAMPLE_RATE);
	jit_.init(config);

	internal_rom.reset(new (std::nothrow) uint8_t[JV880_INTERNAL_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[JV880_PROGRAM_ROM_SIZE]);
	wave.reset(new (std::nothrow) uint8_t[JV880_WAVE_SPACE_SIZE]());
	ram.reset(new (std::nothrow) uint8_t[JV880_RAM_SIZE]());
	ext_ram.reset(new (std::nothrow) uint8_t[JV880_EXT_RAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[JV880_SRAM_SIZE]());
	if (!internal_rom || !program_rom || !wave || !ram || !ext_ram || !sram)
		return false;
	memcpy(internal_rom.get(), roms->boot_rom, JV880_INTERNAL_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, JV880_PROGRAM_ROM_SIZE);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_JV880, roms))
		return false;
	const uint8_t *set = waves.data;
	memcpy(wave.get(), set, JV880_WAVE_ROM_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, wave.get(), JV880_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	H8500::Bus bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, this
	};
	cpu.init_model(&bus, H8500_H8532);
	cpu.map(0x00000, JV880_INTERNAL_ROM_SIZE, internal_rom.get(), false);
	cpu.map(0x08000, JV880_RAM_SIZE, ram.get(), true);
	cpu.map(0x10000, 0x30000, program_rom.get() + 0x10000, false);
	cpu.map(0x40000, 0x10000, program_rom.get(), false);
	cpu.map(0xa0000, JV880_EXT_RAM_SIZE, ext_ram.get(), true);
	cpu.map(0xc0000, JV880_SRAM_SIZE, sram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Gp::Link link = { gp_irq, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, JV880_WAVE_ROM_SIZE, wave.get(), 0, false);
	gp.init(&link, true, &wave_space.bus);
	analog_out.init(&jv880_out_main_circuit, &analog_model_);
	hd44780.init();
	return true;
}

void Jv880::reset()
{
	cpu_quarters_ = 0;
	gp_half_clocks_ = 0;
	cpu_overshoot_ = 0;
	gp_pair_ = 0;
	analog_out.reset();
	ga_enable_ = 0;
	ga_trigger_ = 0;
	panel_select_ = 0xff;
	gp_irq_ = false;
	port7_out_ = 0;
	port7_ddr_ = 0;
	std::ranges::fill(lamp_lines_, 0);
	std::ranges::fill(lamps_, 0);
	dial_frames_ = 0;
	frame_ = 0;
	pcm_out_until_ = 0;
	stable_since_ = 0;
	std::ranges::fill(lcd_seen_, 0);
	midi_.reset();
	gp.reset();
	hd44780.reset();
	cpu.set_irq(H8500_IRQ0, false);
	cpu.reset();
	blank_sram_ = sram_blank();
}

/* ---------------------------------------------------------------- the frame */

bool Jv880::midi_take(void *user, int port, uint8_t byte)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	(void)port;
	if (b->cpu.sci[H8500_SCI1].rx_pending)
		return false;
	b->cpu.sci_rx(H8500_SCI1, byte);
	return true;
}

void Jv880::dial_poll()
{
	if (dial_pending_ > 0)
	{
		dial_pending_--;
		ga_int(GA_SOURCE_DIAL_UP);
	}
	else if (dial_pending_ < 0)
	{
		dial_pending_++;
		ga_int(GA_SOURCE_DIAL_DOWN);
	}
}

void Jv880::run_frame()
{
	midi_.deliver(frame_, midi_take, this);
	hd44780.advance(1000000000u / JV880_SAMPLE_RATE);

	if (++dial_frames_ >= JV880_DIAL_FRAMES)
	{
		dial_frames_ = 0;
		dial_poll();
	}

	cpu_quarters_ += JV880_H8_QUARTERS_PER_FRAME;
	const int32_t cycles = (int32_t)(cpu_quarters_ >> 2) - cpu_overshoot_;
	cpu_quarters_ &= 3;
	if (cycles > 0)
	{
		const int ran = cpu.run(cycles);
		cpu_overshoot_ = ran > cycles ? ran - cycles : 0;
	}
	else
		cpu_overshoot_ = -cycles;

	if (gp_pair_ + 1 < gp.pairs())
		gp_pair_++;
	gp_half_clocks_ += JV880_GP_HALF_CLOCKS_PER_FRAME;
	while (gp_half_clocks_ >= 2 * gp.frame_clocks())
	{
		gp_half_clocks_ -= 2 * gp.frame_clocks();
		gp.run_frame();
		gp_pair_ = 0;
	}
	if (analog_out.on)
	{
		const int32_t words[2] = { gp.output(gp_pair_, 0) * 32, gp.output(gp_pair_, 1) * 32 };
		analog_out.run(words, JV880_SAMPLE_RATE);
	}

	if (memcmp(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_)) != 0)
	{
		memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
	}
	frame_++;
}

bool Jv880::idle() const
{
	return hd44780.out.display_on && frame_ - stable_since_ >= (uint64_t)sample_rate() * JV880_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, matrix_key(0, 0) }, { SCEMU_BUTTON_CURSOR_RIGHT, matrix_key(0, 1) },
	{ SCEMU_BUTTON_TONE_SELECT, matrix_key(0, 2) },
	{ SCEMU_BUTTON_PART_1, matrix_key(0, 3) }, { SCEMU_BUTTON_VALUE, matrix_key(0, 4) },
	{ SCEMU_BUTTON_PART_2, matrix_key(1, 0) }, { SCEMU_BUTTON_PART_3, matrix_key(1, 1) },
	{ SCEMU_BUTTON_PART_4, matrix_key(1, 2) }, { SCEMU_BUTTON_ENTER, matrix_key(1, 2) },
	{ SCEMU_BUTTON_UTILITY, matrix_key(1, 3) }, { SCEMU_BUTTON_PREVIEW, matrix_key(1, 4) },
	{ SCEMU_BUTTON_PERFORM, matrix_key(2, 0) }, { SCEMU_BUTTON_EDIT, matrix_key(2, 1) },
	{ SCEMU_BUTTON_SYSTEM, matrix_key(2, 2) }, { SCEMU_BUTTON_RHYTHM, matrix_key(2, 3) },
};

void Jv880::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(keys_, code, down);
}

void Jv880::dial(int steps)
{
	dial_pending_ += steps;
}

uint32_t Jv880::leds() const
{
	return (uint32_t)lamps_[0] | ((uint32_t)lamps_[1] << 5);
}

/* ---------------------------------------------------------------- factory preset from the panel */

bool Jv880::factory_reset()
{
	PanelScript panel(*this);
	const auto turn_to = [&](int steps, const char *text)
	{
		dial(steps);
		return panel.wait_for(text, 3);
	};
	panel.tap(SCEMU_BUTTON_UTILITY);
	if (!panel.wait_for("Util:", 3) || !turn_to(8, "Memory protect"))
		return false;
	panel.tap(SCEMU_BUTTON_CURSOR_RIGHT);
	if (!turn_to(-1, "OFF"))
		return false;
	panel.tap(SCEMU_BUTTON_CURSOR_LEFT);
	if (!turn_to(1, "Factory preset"))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("Are you sure?", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("Complete", 10))
		return false;
	const uint64_t limit = frame_ + 60 * (uint64_t)JV880_SAMPLE_RATE;
	do
		run_frame();
	while (!(idle() && lcd_shows(&hd44780.out, "Perf")) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	blank_sram_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Jv880::type = { Jv880::validate_roms, nullptr, Jv880::create };

std::unique_ptr<Board> Jv880::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Jv880> b(new (std::nothrow) Jv880());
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

uint64_t Jv880::frame() const { return frame_; }
uint64_t Jv880::rom_id() const { return rom_id_; }
uint32_t Jv880::sample_rate() const { return JV880_SAMPLE_RATE; }
int Jv880::output_count() const { return 1; }

int32_t Jv880::output(int pair, int channel) const
{
	if (pair != 0)
		return 0;
	if (analog_out.on)
		return analog_out.out[channel];
	return gp.output(gp_pair_, channel) * 32;
}

analog::Stage *Jv880::analog() { return &analog_out; }

MidiQueue *Jv880::midi() { return &midi_; }

void Jv880::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

const scemu_lcd_t *Jv880::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void Jv880::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t Jv880::display_kind() const { return SCEMU_DISPLAY_CHARACTER; }
bool Jv880::memory_damaged() const { return blank_sram_; }
size_t Jv880::nvram_size() const { return JV880_SRAM_SIZE; }

size_t Jv880::nvram_get(void *buffer, size_t size) const
{
	if (size < JV880_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), JV880_SRAM_SIZE);
	return JV880_SRAM_SIZE;
}

bool Jv880::nvram_set(const void *buffer, size_t size)
{
	if (size != JV880_SRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, JV880_SRAM_SIZE);
	blank_sram_ = sram_blank();
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Jv880::state_restored(void *user)
{
	Jv880 *b = static_cast<Jv880 *>(user);
	b->cpu.set_irq(H8500_IRQ0, b->ga_trigger_ != 0);
	memcpy(b->lcd_seen_, b->hd44780.out.ddram, sizeof(b->lcd_seen_));
	return true;
}

void Jv880::state_register(StateRegistry *reg)
{
	reg->chunk("BRD8");
	reg->var(1, cpu_quarters_);
	reg->var(2, gp_half_clocks_);
	reg->var(3, cpu_overshoot_);
	reg->var(4, gp_pair_);
	reg->var(5, ga_enable_);
	reg->var(6, ga_trigger_);
	reg->var(7, panel_select_);
	reg->flag(8, gp_irq_);
	reg->array(9, keys_);
	reg->var(10, port7_out_);
	reg->var(11, port7_ddr_);
	reg->array(12, lamp_lines_);
	reg->array(13, lamps_);
	reg->var(14, dial_pending_);
	reg->var(15, dial_frames_);
	reg->var(16, frame_);
	reg->var(17, stable_since_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), JV880_RAM_SIZE);
	reg->block(2, ext_ram.get(), JV880_EXT_RAM_SIZE);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), JV880_SRAM_SIZE);
	reg->flag(2, blank_sram_);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("GP  ");
	gp.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

void Jv880::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		uint8_t v = 0;
		for (int r = 0; r < cpu.region_count; r++)
		{
			const H8500::Region *g = &cpu.regions[r];
			if (a >= g->base && a - g->base < g->size)
			{
				v = g->data[a - g->base];
				break;
			}
		}
		uint32_t offset;
		const int dev = decode(a, &offset);
		if (dev == DEV_RAM)
			v = ram[offset];
		else if (dev == DEV_SRAM)
			v = sram[offset];
		buffer[n] = v;
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_JV880[] = { { "MIX OUT", "mix", true, false } };

/* MAIN's jacks cross-wired through their contacts; SUB is not a pair of the library's */
const scemu_jack_t OUT_JACKS_JV880[] = {
	{ "MAIN L (MONO)", "out-main-l", 0, 0, 1, 0.50047 },
	{ "MAIN R", "out-main-r", 0, 1, 0, 0.50047 }
};

const Model MODELS[] = {
	{ 13, { SCEMU_MODEL("jv880", "JV-880", "JV"), .emulated = true, .headless = false, .sockets = { 1, 0, true, true, "M-256E" }, SCEMU_PAIRS(OUT_JV880, 1),
		  SCEMU_OUT_JACKS(OUT_JACKS_JV880), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants) },
	  &Jv880::type, 3, 0, JV880_DATA_CARD_SIZE, true, false, false },
};

}

extern const Models jv880_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
