#include <algorithm>
#include <cstring>
#include <new>
#include "board/wssr.h"
#include "board/model.h"
#include "core/state.h"
#include "periph/wave_rom.h"
#include "scemu/scemu_internal.h"

namespace scemu::board
{

using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

constexpr uint32_t ROM_BASE = WS_ROM_BASE;
constexpr uint32_t CARD_BASE = 0x080000u;
constexpr uint32_t TG88_BASE = 0x100000u;
constexpr uint32_t DF88_BASE = 0x180000u;
constexpr uint32_t CHIP_SIZE = 0x400u;
constexpr uint32_t PPI_BASE = 0x200000u;
constexpr uint32_t PPI_SIZE = 0x8u;
constexpr uint32_t MDE_BASE = 0x280000u;
constexpr uint32_t MDE_SIZE = 0x10u;

/* the PCM card from the TG88's bank 8 (its bank register's 8, turned), over eight banks: 01/W cards of up to 16 MB */
constexpr uint32_t PCM_CARD_FIRST = 0;
constexpr uint32_t PCM_CARD_WINDOW = 8 * WS_BANK_WORDS;
/* the chips in the order the ROM set lists them: 814 (the EX's 16-bit chip), 815 (the base's), 816 (the EX's 8-bit
   one, its halves the other way round), 817 (the base's) */
enum { IC1_814, IC2_815, IC3_816, IC4_817 };
constexpr uint32_t HALF_CHIP = 0x80000u;

/* port B: the lamps' bits, the display's lines, the mute */
constexpr uint8_t PB_LAMPS = 0x0f;
constexpr uint8_t PB_PERF = 0x02;
constexpr uint8_t PB_RS = 0x10;
constexpr uint8_t PB_RW = 0x20;
constexpr uint8_t PB_E = 0x40;
constexpr uint8_t PB_MUTE = 0x80;
constexpr int KEY_ROWS = 4;
constexpr int KEY_COLUMNS = 4;

static const struct { scemu_button_t button; uint8_t index; } KEYS[] =
{
	{ SCEMU_BUTTON_DEC, 0 }, { SCEMU_BUTTON_PAGE_DOWN, 1 }, { SCEMU_BUTTON_MIDI, 2 }, { SCEMU_BUTTON_WRITE, 3 },
	{ SCEMU_BUTTON_INC, 4 }, { SCEMU_BUTTON_PAGE_UP, 5 }, { SCEMU_BUTTON_EDIT, 6 }, { SCEMU_BUTTON_MULTI, 7 },
	{ SCEMU_BUTTON_CURSOR_DOWN, 8 }, { SCEMU_BUTTON_CURSOR_RIGHT, 9 }, { SCEMU_BUTTON_PERFORM, 10 }, { SCEMU_BUTTON_BANK, 11 },
	{ SCEMU_BUTTON_CURSOR_UP, 12 }, { SCEMU_BUTTON_CURSOR_LEFT, 13 },
};

const char *Wssr::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != WSSR_ROM_SIZE)
		return "program ROM must be 512 KB";
	if (roms->wave_chip_count != WSSR_WAVE_CHIPS)
		return "wave ROM must be the four chips of 1 MB";
	for (int n = 0; n < WSSR_WAVE_CHIPS; n++)
		if (!roms->wave_chip[n] || roms->wave_chip_size[n] != WSSR_WAVE_CHIP_SIZE)
			return "wave ROM must be the four chips of 1 MB";
	return nullptr;
}

/* ---------------------------------------------------------------- the memory bus */

void Wssr::boot(uint32_t address)
{
	if (booted_ || address < WS_BOOT_FIRST || address >= WS_BOOT_END)
		return;
	booted_ = true;
	map_memory();
}

void Wssr::map_memory()
{
	cpu.unmap(0, WS_RAM_SIZE);
	cpu.unmap(ROM_BASE, WSSR_ROM_SIZE);
	if (booted_)
	{
		cpu.map(0, WS_RAM_SIZE, ram.get(), true);
		cpu.map(ROM_BASE, WSSR_ROM_SIZE, program_rom.get(), false);
	}
	else
		cpu.map(0, WS_RAM_SIZE, program_rom.get(), false);
}

static bool is_chip(uint32_t address)
{
	return (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE) || (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		|| (address >= PPI_BASE && address < PPI_BASE + PPI_SIZE) || (address >= MDE_BASE && address < MDE_BASE + MDE_SIZE);
}

uint16_t Wssr::chip_read(uint32_t address)
{
	if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		return tg.read((address - TG88_BASE) >> 1);
	if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		return df.read((address - DF88_BASE) >> 1);
	if (address >= PPI_BASE && address < PPI_BASE + PPI_SIZE)
		return (uint16_t)(ppi.read((int)((address - PPI_BASE) >> 1)) << 8);
	return 0;
}

void Wssr::chip_write(uint32_t address, uint16_t data, uint16_t mask)
{
	if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		tg.write((address - TG88_BASE) >> 1, data, mask);
	else if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		df.write((address - DF88_BASE) >> 1, data, mask);
	else if (address >= PPI_BASE && address < PPI_BASE + PPI_SIZE)
	{
		if (mask & 0xff00)
			ppi.write((int)((address - PPI_BASE) >> 1), (uint8_t)(data >> 8));
	}
	else if (address >= MDE_BASE && address < MDE_BASE + MDE_SIZE)
	{
		if (mask & 0x00ff)
			mde.write((address - MDE_BASE) >> 1, (uint8_t)data);
	}
}

uint8_t Wssr::bus_read8(void *user, uint32_t address)
{
	Wssr *b = static_cast<Wssr *>(user);
	b->boot(address);
	if (address >= ROM_BASE && address < ROM_BASE + WSSR_ROM_SIZE)
		return b->program_rom[address - ROM_BASE];
	if (ws_prog_card_at(address, CARD_BASE))
		return ws_prog_card_read8(b->card, address, CARD_BASE);
	if (is_chip(address))
	{
		if ((address & 1) && address >= PPI_BASE && address < PPI_BASE + PPI_SIZE)
			return 0;
		return (uint8_t)(b->chip_read(address & ~1u) >> (address & 1 ? 0 : 8));
	}
	return 0;
}

void Wssr::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Wssr *b = static_cast<Wssr *>(user);
	b->boot(address);
	if (ws_prog_card_at(address, CARD_BASE))
		ws_prog_card_write8(b->card, address, CARD_BASE, data);
	else if (is_chip(address))
		b->chip_write(address & ~1u, (uint16_t)(data << 8 | data), address & 1 ? 0x00ff : 0xff00);
}

uint16_t Wssr::bus_read16(void *user, uint32_t address)
{
	Wssr *b = static_cast<Wssr *>(user);
	b->boot(address);
	if (address >= ROM_BASE && address < ROM_BASE + WSSR_ROM_SIZE)
		return (uint16_t)(b->program_rom[address - ROM_BASE] << 8 | b->program_rom[address - ROM_BASE + 1]);
	if (ws_prog_card_at(address, CARD_BASE))
		return (uint16_t)(ws_prog_card_read8(b->card, address, CARD_BASE) << 8);
	return is_chip(address) ? b->chip_read(address) : 0;
}

void Wssr::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Wssr *b = static_cast<Wssr *>(user);
	b->boot(address);
	if (ws_prog_card_at(address, CARD_BASE))
		ws_prog_card_write8(b->card, address, CARD_BASE, (uint8_t)(data >> 8));
	else if (is_chip(address))
		b->chip_write(address, data, 0xffff);
}

void Wssr::bus_txd(void *user, int channel, bool level)
{
	Wssr *b = static_cast<Wssr *>(user);
	if (channel == 0 && b->midi_line_.out(level) && b->midi_out_)
		b->midi_out_(0, &b->midi_line_.out_byte, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- the panel */

void Wssr::lcd_catch_up()
{
	const uint64_t now = cpu.clock();
	const uint64_t ns = (now - lcd_clock_) * (1000000000u / WS_CPU_CLOCK);
	hd44780.advance((uint32_t)std::min<uint64_t>(ns, UINT32_MAX));
	lcd_clock_ = now;
}

/* port B: RS and R/W, then E; the display takes a write as E falls */
void Wssr::panel_write(uint8_t data)
{
	const bool was = (panel_ & PB_E) != 0, enable = (data & PB_E) != 0;
	lcd_catch_up();
	if (was && !enable && !(panel_ & PB_RW))
	{
		if (panel_ & PB_RS)
			hd44780.data(db_);
		else
			hd44780.command(db_);
	}
	panel_ = data;
}

/* port C's lower half: the columns of the rows driven low on its upper half, a key down pulling its column low */
uint8_t Wssr::keys_read() const
{
	uint8_t columns = 0x0f;
	for (int row = 0; row < KEY_ROWS; row++)
		if (!(rows_ >> (row + 4) & 1))
			columns &= (uint8_t)~(keys_ >> (row * KEY_COLUMNS) & 0x0f);
	return columns;
}

uint8_t Wssr::ppi_in(void *user, int port)
{
	Wssr *b = static_cast<Wssr *>(user);
	if (port == I8255::PORT_C)
		return b->keys_read();
	if (port != I8255::PORT_A || !(b->panel_ & PB_E) || !(b->panel_ & PB_RW))
		return 0xff;
	b->lcd_catch_up();
	return b->panel_ & PB_RS ? b->hd44780.read_data() : b->hd44780.read_status();
}

void Wssr::ppi_out(void *user, int port, uint8_t data)
{
	Wssr *b = static_cast<Wssr *>(user);
	if (port == I8255::PORT_A)
		b->db_ = data;
	else if (port == I8255::PORT_B)
		b->panel_write(data);
	else
		b->rows_ = data;
}

void Wssr::button(scemu_button_t button, bool down)
{
	for (const auto &k : KEYS)
		if (k.button == button)
			keys_ = (uint16_t)(down ? keys_ | 1u << k.index : keys_ & ~(1u << k.index));
}

uint32_t Wssr::leds() const
{
	return (uint32_t)(panel_ & PB_LAMPS) | (panel_ & PB_PERF ? 0 : 1u << SCEMU_WSSR_LED_MULTI);
}

/* ---------------------------------------------------------------- the cards */

/* DCD0 low with a PROG card in, DCD1 low with a PCM card */
void Wssr::card_lines()
{
	cpu.set_dcd(0, card.size == 0);
	cpu.set_dcd(1, !waves_.card());
}

const char *Wssr::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	if (kind != SCEMU_SLOT_PCM || slot != 0)
		return "no such socket";
	const char *error = waves_.set_card(image, size);
	if (!error)
		card_lines();
	return error;
}

bool Wssr::has_board(scemu_slot_kind_t kind, int slot) const { return kind == SCEMU_SLOT_PCM && slot == 0 && waves_.card(); }

/* ---------------------------------------------------------------- lifetime */

Wssr::Wssr() : card(WS_PROG_CARD_SIZES, 1, "PROG cards are 32 KB")
{
}

constexpr WsMidiDefaults MIDI_DEFAULTS[] = {
	{ 0x5b90230b135bf9ffull, 0x448d, 0x4499 },
};

bool Wssr::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(1, WS_SAMPLE_RATE);
	jit_.init(config);
	program_rom.reset(new (std::nothrow) uint8_t[WSSR_ROM_SIZE]);
	ram.reset(new (std::nothrow) uint8_t[WS_RAM_SIZE]());
	if (!program_rom || !ram || !waves_.init(PCM_CARD_FIRST, PCM_CARD_WINDOW, 2 * (size_t)PCM_CARD_WINDOW, "PCM cards are up to 16 MB"))
		return false;
	memcpy(program_rom.get(), roms->program_rom, WSSR_ROM_SIZE);

	const auto chip = [roms](int n) { return static_cast<const uint8_t *>(roms->wave_chip[n]); };
	const uint32_t whole = (uint32_t)WSSR_WAVE_CHIP_SIZE;
	waves_.narrow(WsWaves::BASE_NARROW, chip(IC4_817), whole);
	waves_.wide(WsWaves::BASE_WIDE, chip(IC2_815), whole / 2);
	waves_.narrow(WsWaves::EX_NARROW, chip(IC3_816) + HALF_CHIP, HALF_CHIP);
	waves_.narrow(WsWaves::EX_NARROW + HALF_CHIP, chip(IC3_816), HALF_CHIP);
	waves_.wide(WsWaves::EX_WIDE, chip(IC1_814), whole / 2);

	rom_id_ = wave_hash_add(WAVE_ID_SEED, roms->program_rom, WSSR_ROM_SIZE);
	midi_defaults_ = ws_midi_defaults_for(MIDI_DEFAULTS, roms->program_rom, WSSR_ROM_SIZE);
	for (int n = 0; n < WSSR_WAVE_CHIPS; n++)
		rom_id_ = wave_hash_add(rom_id_, roms->wave_chip[n], WSSR_WAVE_CHIP_SIZE);

	H16::Bus bus{};
	bus.read8 = bus_read8;
	bus.write8 = bus_write8;
	bus.read16 = bus_read16;
	bus.write16 = bus_write16;
	bus.txd = bus_txd;
	bus.user = this;
	cpu.init(&bus);

	I8255::Pins pins{};
	pins.in = ppi_in;
	pins.out = ppi_out;
	pins.user = this;
	ppi.init(pins);

	df.set_shift(6);
	hd44780.init();
	analog_out.init(&analog::korg_out_circuits[analog::KORG_OUT_WSAD], &analog_model_);
	return mde.init(&jit_);
}

void Wssr::power_chips()
{
	tg.init(&waves_.space.bus);
	df.init();
	mde.power_on();
}


void Wssr::reset()
{
	blank_ram_ = std::all_of(ram.get(), ram.get() + WS_RAM_SIZE, [](uint8_t b) { return b == 0; });
	if (!blank_ram_)
		ws_midi_defaults(ram.get(), midi_defaults_);
	defaults_pending_ = blank_ram_;
	cpu.cycles = 0;
	cpu.reset();
	booted_ = false;
	map_memory();
	power_chips();
	hd44780.reset();
	lcd_clock_ = 0;
	panel_ = 0;
	rows_ = 0;
	db_ = 0;
	ppi.reset();
	card_lines();
	cpu.set_cts(0, true);
	cpu.set_cts(1, true);
	out = {};
	analog_out.reset();
	midi_line_.reset();
	frame_ = 0;
	stable_since_ = 0;
	lcd_seen_ = {};
	midi_.reset();
}

/* ---------------------------------------------------------------- the frame */

bool Wssr::midi_take(void *user, int port, uint8_t byte)
{
	(void)port;
	return static_cast<Wssr *>(user)->midi_line_.take(byte);
}

void Wssr::run_frame()
{
	midi_.deliver((uint32_t)frame_, midi_take, this);
	midi_line_.frame(cpu);
	card_lines();

	const uint64_t until = (frame_ + 1) * WS_FRAME_CLOCKS;
	while (cpu.clock() < until)
		cpu.run((int)std::max<uint64_t>(until - cpu.clock(), 1));

	if (!analog_out.on)
		ws_chips_frame(tg, df, mde, out, muted());
	else
	{
		ws_chips_frame(tg, df, mde, out, false);
		analog_out.run(out.data(), WS_SAMPLE_RATE);
		for (int p = 0; p < analog::KORG_OUT_PHASES; p++)
			for (size_t i = 0; i < out.size(); i++)
				phased[p][i] = muted() ? 0 : analog_out.out[p * out.size() + i];
		out = phased[analog::KORG_OUT_PHASES - 1];
	}

	if (!hd44780.out.display_on || muted())
		stable_since_ = frame_;
	if ((frame_ & 1023) == 0 && memcmp(lcd_seen_.data(), hd44780.out.ddram, sizeof(lcd_seen_)) != 0)
	{
		memcpy(lcd_seen_.data(), hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
	}
	frame_++;
	if (defaults_pending_ && idle())
	{
		ws_midi_defaults(ram.get(), midi_defaults_);
		defaults_pending_ = false;
	}
}

/* the display lit, still and past the logo, and the outputs open, for a second */
bool Wssr::idle() const
{
	return !lcd_shows(&hd44780.out, "TION SR") && frame_ - stable_since_ >= (uint64_t)WS_SAMPLE_RATE * WS_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the state */

bool Wssr::state_restored(void *user)
{
	Wssr *b = static_cast<Wssr *>(user);
	const uint64_t ahead = b->cpu.clock() - b->frame_ * WS_FRAME_CLOCKS;
	if (ahead >= WS_CPU_CLOCK || !b->midi_line_.whole() || !b->card.whole() || b->lcd_clock_ > b->cpu.clock())
		return false;
	b->map_memory();
	b->blank_ram_ = false;
	b->defaults_pending_ = false;
	return true;
}

void Wssr::state_register(StateRegistry *reg)
{
	reg->chunk("BDSR");
	reg->flag(1, booted_);
	reg->var(2, keys_);
	reg->var(3, panel_);
	reg->var(4, rows_);
	reg->var(5, midi_line_.in_shift);
	reg->var(6, midi_line_.in_bits);
	reg->var(7, midi_line_.out_bits);
	reg->var(8, midi_line_.out_byte);
	reg->var(9, frame_);
	reg->var(10, stable_since_);
	reg->array(11, lcd_seen_);
	reg->array(12, out);
	reg->var(13, db_);
	reg->var(14, lcd_clock_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), WS_RAM_SIZE);

	ws_prog_card_state(reg, card);

	reg->chunk("TG88");
	tg.state(reg);
	reg->chunk("DF88");
	df.state(reg);
	reg->chunk("MDE ");
	mde.state(reg);

	reg->chunk("PPI ");
	ppi.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Wssr::type = { Wssr::validate_roms, nullptr, Wssr::create };

std::unique_ptr<Board> Wssr::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Wssr> b(new (std::nothrow) Wssr());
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

uint64_t Wssr::frame() const { return frame_; }

analog::Stage *Wssr::analog() { return &analog_out; }
uint64_t Wssr::rom_id() const { return waves_.id(rom_id_); }
uint32_t Wssr::sample_rate() const { return WS_SAMPLE_RATE; }
int Wssr::output_count() const { return 2; }

int32_t Wssr::output(int pair, int channel) const
{
	return pair < 0 || pair > 1 ? 0 : out[2 * pair + (channel & 1)];
}

int Wssr::output_phases() const { return analog_out.on ? analog::KORG_OUT_PHASES : 1; }

int32_t Wssr::output_at(int pair, int channel, int phase) const
{
	return pair < 0 || pair > 1 ? 0 : phased[phase][2 * pair + (channel & 1)];
}

MidiQueue *Wssr::midi() { return &midi_; }

void Wssr::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

const scemu_lcd_t *Wssr::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void Wssr::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t Wssr::display_kind() const { return SCEMU_DISPLAY_CHARACTER; }
size_t Wssr::nvram_size() const { return WS_RAM_SIZE; }

size_t Wssr::nvram_get(void *buffer, size_t size) const
{
	if (size < WS_RAM_SIZE)
		return 0;
	memcpy(buffer, ram.get(), WS_RAM_SIZE);
	return WS_RAM_SIZE;
}

bool Wssr::nvram_set(const void *buffer, size_t size)
{
	if (size != WS_RAM_SIZE)
		return false;
	memcpy(ram.get(), buffer, WS_RAM_SIZE);
	if (!std::all_of(ram.get(), ram.get() + WS_RAM_SIZE, [](uint8_t b) { return b == 0; }))
		ws_midi_defaults(ram.get(), midi_defaults_);
	return true;
}

void Wssr::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		waves_.space.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0xffffff;
		buffer[n] = ws_prog_card_at(a, CARD_BASE) ? ws_prog_card_read8(card, a, CARD_BASE)
			: ws_peek(ram.get(), program_rom.get(), WSSR_ROM_SIZE, booted_, a);
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_WSSR[] = { { "OUTPUT 1/L 2/R", "out", true, false }, { "OUTPUT 3 4", "out34", true, false } };

const scemu_jack_t OUT_JACKS_WSSR[] = {
	{ "OUTPUT 1/L", "out-1", 0, 0, -1 },
	{ "OUTPUT 2/R", "out-2", 0, 1, -1 },
	{ "OUTPUT 3", "out-3", 1, 0, -1 },
	{ "OUTPUT 4", "out-4", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 40, { SCEMU_MODEL("wssr", "Wavestation SR", "Wavestation"), .emulated = true, .headless = false,
		  .sockets = { .pcm_card = true, .data_card = true, .data_card_kind = "PROG card" },
		  SCEMU_PAIRS(OUT_WSSR, 2), SCEMU_OUT_JACKS(OUT_JACKS_WSSR), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE),
		  SCEMU_ANALOG(analog::standard_variants), .maker = "Korg" },
	  &Wssr::type, 47, 0, WS_PROG_CARD_SIZE, false, true, false },
};

}

extern const Models wssr_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
