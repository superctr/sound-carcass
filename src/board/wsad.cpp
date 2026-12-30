#include <algorithm>
#include <cstring>
#include <new>
#include "board/wsad.h"
#include "board/matrix.h"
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

constexpr uint32_t BOOT_FIRST = 0xc00000u;
constexpr uint32_t BOOT_END = 0xc80000u;
constexpr uint32_t ROM_BASE = 0xc00000u;
constexpr uint32_t TG88_BASE = 0x080000u;
constexpr uint32_t DF88_BASE = 0x0c0000u;
constexpr uint32_t CHIP_SIZE = 0x400u;
constexpr uint32_t LCD_DATA = 0x100000u;
constexpr uint32_t LCD_COMMAND = 0x104000u;
constexpr uint32_t LCD_END = 0x108000u;
constexpr uint32_t MDE_BASE = 0x140000u;
constexpr uint32_t MDE_SIZE = 0x10u;

/* the TG88's wave space: the chip's bank number with bit 3 turned, and the sockets in banks 8 to 11 */
constexpr uint32_t WAVE_FIRST = 8 * WSAD_BANK_WORDS;
constexpr uint32_t WAVE_BANKS = 4;
constexpr uint32_t NARROW_WORDS = 0x100000u;          /* two 8-bit chips of 512 KB */
constexpr uint32_t WIDE_WORDS = 0x80000u;             /* a 16-bit pair of them */
constexpr uint32_t BASE_WIDE = 1 * WSAD_BANK_WORDS;
constexpr uint32_t EX_NARROW = 2 * WSAD_BANK_WORDS + 0x80000u;
constexpr uint32_t EX_WIDE = 3 * WSAD_BANK_WORDS + 0x80000u;
/* the chips in the order the ROM set lists them: the base's IC8, IC7 (8 bits), IC6, IC5 (low byte, high byte); the
   EX's IC3, IC2 (8 bits), IC4, IC1 (low byte, high byte) */
enum { BASE_LOW_HALF, BASE_HIGH_HALF, BASE_LOW_BYTE, BASE_HIGH_BYTE, EX_LOW_HALF, EX_HIGH_HALF, EX_LOW_BYTE, EX_HIGH_BYTE };

constexpr int KSP_CHANNELS = 6;
constexpr uint8_t BATTERY_GOOD = 0xb2;
constexpr uint8_t STICK_CENTRE = 0x80;
constexpr int CONTROL_MAX = 1023;
/* port 0: P20 COMPARE's lamp, P22 the mute, P23 MIDI INDICATOR's lamp */
constexpr uint8_t PORT0_LAMPS = 0x09;
constexpr uint8_t PORT0_MUTE = 0x04;

constexpr uint32_t ENCODER_CLOCKS = WSAD_CPU_CLOCK / 4000;
constexpr uint64_t NEVER = UINT64_MAX;
constexpr int32_t WORD_SCALE = 16;            /* the converter's 20 bits in a word of 24 */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_ENTER, matrix_key(1, 0) }, { SCEMU_BUTTON_0, matrix_key(1, 1) }, { SCEMU_BUTTON_JUMP, matrix_key(1, 2) },
	{ SCEMU_BUTTON_F2, matrix_key(2, 0) }, { SCEMU_BUTTON_F1, matrix_key(2, 1) }, { SCEMU_BUTTON_DEC, matrix_key(2, 2) },
	{ SCEMU_BUTTON_INC, matrix_key(2, 3) }, { SCEMU_BUTTON_CURSOR_RIGHT, matrix_key(2, 4) }, { SCEMU_BUTTON_CURSOR_DOWN, matrix_key(2, 5) },
	{ SCEMU_BUTTON_CURSOR_LEFT, matrix_key(2, 6) }, { SCEMU_BUTTON_CURSOR_UP, matrix_key(2, 7) },
	{ SCEMU_BUTTON_3, matrix_key(3, 0) }, { SCEMU_BUTTON_MINUS, matrix_key(3, 1) }, { SCEMU_BUTTON_EXIT, matrix_key(3, 2) },
	{ SCEMU_BUTTON_COMPARE, matrix_key(3, 3) }, { SCEMU_BUTTON_F6, matrix_key(3, 4) }, { SCEMU_BUTTON_F5, matrix_key(3, 5) },
	{ SCEMU_BUTTON_F4, matrix_key(3, 6) }, { SCEMU_BUTTON_F3, matrix_key(3, 7) },
	{ SCEMU_BUTTON_7, matrix_key(4, 0) }, { SCEMU_BUTTON_8, matrix_key(4, 1) }, { SCEMU_BUTTON_9, matrix_key(4, 2) },
	{ SCEMU_BUTTON_4, matrix_key(4, 3) }, { SCEMU_BUTTON_5, matrix_key(4, 4) }, { SCEMU_BUTTON_6, matrix_key(4, 5) },
	{ SCEMU_BUTTON_1, matrix_key(4, 6) }, { SCEMU_BUTTON_2, matrix_key(4, 7) },
};

const char *Wsad::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != WSAD_ROM_SIZE)
		return "program ROM must be 256 KB";
	if (roms->wave_chip_count != WSAD_WAVE_CHIPS)
		return "wave ROM must be the eight chips of 512 KB, the base's and the EX's";
	for (int n = 0; n < WSAD_WAVE_CHIPS; n++)
		if (!roms->wave_chip[n] || roms->wave_chip_size[n] != WSAD_WAVE_CHIP_SIZE)
			return "wave ROM must be the eight chips of 512 KB, the base's and the EX's";
	return nullptr;
}

/* ---------------------------------------------------------------- the memory bus */

/* the program ROM is at 0 until the first access to its own place, then the RAM */
void Wsad::boot(uint32_t address)
{
	if (booted_ || address < BOOT_FIRST || address >= BOOT_END)
		return;
	booted_ = true;
	map_memory();
}

void Wsad::map_memory()
{
	cpu.unmap(0, WSAD_RAM_SIZE);
	cpu.unmap(ROM_BASE, WSAD_ROM_SIZE);
	if (booted_)
	{
		cpu.map(0, WSAD_RAM_SIZE, ram.get(), true);
		cpu.map(ROM_BASE, WSAD_ROM_SIZE, program_rom.get(), false);
	}
	else
		cpu.map(0, WSAD_RAM_SIZE, program_rom.get(), false);
}

uint16_t Wsad::chip_read(uint32_t address)
{
	if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		return tg.read((address - TG88_BASE) >> 1);
	if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		return df.read((address - DF88_BASE) >> 1);
	if (address >= LCD_DATA && address < LCD_COMMAND)
		return (uint16_t)(t6963c.data_read() << 8);
	if (address >= LCD_COMMAND && address < LCD_END)
		return (uint16_t)(t6963c.status() << 8);
	return 0;
}

void Wsad::chip_write(uint32_t address, uint16_t data, uint16_t mask)
{
	if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		tg.write((address - TG88_BASE) >> 1, data, mask);
	else if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		df.write((address - DF88_BASE) >> 1, data, mask);
	else if (address >= LCD_DATA && address < LCD_COMMAND)
	{
		if (mask & 0xff00)
			t6963c.data_write((uint8_t)(data >> 8));
	}
	else if (address >= LCD_COMMAND && address < LCD_END)
	{
		if (mask & 0xff00)
			t6963c.command((uint8_t)(data >> 8));
	}
	else if (address >= MDE_BASE && address < MDE_BASE + MDE_SIZE)
	{
		if (mask & 0x00ff)
			mde.write((address - MDE_BASE) >> 1, (uint8_t)data);
	}
}

static bool is_chip(uint32_t address)
{
	return (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE) || (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		|| (address >= LCD_DATA && address < LCD_END) || (address >= MDE_BASE && address < MDE_BASE + MDE_SIZE);
}

uint8_t Wsad::bus_read8(void *user, uint32_t address)
{
	Wsad *b = static_cast<Wsad *>(user);
	b->boot(address);
	if (address >= ROM_BASE && address < ROM_BASE + WSAD_ROM_SIZE)
		return b->program_rom[address - ROM_BASE];
	if (is_chip(address))
	{
		if ((address & 1) && address >= LCD_DATA && address < LCD_END)
			return 0;
		return (uint8_t)(b->chip_read(address & ~1u) >> (address & 1 ? 0 : 8));
	}
	return 0;
}

void Wsad::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Wsad *b = static_cast<Wsad *>(user);
	b->boot(address);
	if (is_chip(address))
		b->chip_write(address & ~1u, (uint16_t)(data << 8 | data), address & 1 ? 0x00ff : 0xff00);
}

uint16_t Wsad::bus_read16(void *user, uint32_t address)
{
	Wsad *b = static_cast<Wsad *>(user);
	b->boot(address);
	if (address >= ROM_BASE && address < ROM_BASE + WSAD_ROM_SIZE)
		return (uint16_t)(b->program_rom[address - ROM_BASE] << 8 | b->program_rom[address - ROM_BASE + 1]);
	return is_chip(address) ? b->chip_read(address) : 0;
}

void Wsad::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Wsad *b = static_cast<Wsad *>(user);
	b->boot(address);
	if (is_chip(address))
		b->chip_write(address, data, 0xffff);
}

/* ---------------------------------------------------------------- the serial lines */

void Wsad::ksp_lines()
{
	cpu.set_irq(H16_IRQ0, ksp.request);
	cpu.set_rxd(1, ksp.rxd);
}

void Wsad::bus_txd(void *user, int channel, bool level)
{
	Wsad *b = static_cast<Wsad *>(user);
	if (channel == 1)
	{
		b->ksp.bit(level, b->cpu.clock());
		b->ksp_lines();
		return;
	}
	/* MIDI OUT: a start bit, eight data bits, the stop bit left with the line at rest */
	if (b->midi_out_bits_ == 0)
	{
		if (!level)
		{
			b->midi_out_bits_ = 1;
			b->midi_out_byte_ = 0;
		}
		return;
	}
	b->midi_out_byte_ = (uint8_t)(b->midi_out_byte_ | (level ? 1 : 0) << (b->midi_out_bits_ - 1));
	if (++b->midi_out_bits_ <= 8)
		return;
	b->midi_out_bits_ = 0;
	if (b->midi_out_)
		b->midi_out_(0, &b->midi_out_byte_, 1, b->midi_out_user_);
}

void Wsad::bus_rts(void *user, int channel, bool level)
{
	Wsad *b = static_cast<Wsad *>(user);
	if (channel != 1)
		return;
	b->ksp.run(level, b->cpu.clock());
	b->cpu.set_irq(H16_IRQ0, b->ksp.request);
}

/* ---------------------------------------------------------------- the panel */

void Wsad::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(ksp.switches.data(), code, down);
}

void Wsad::dial(int steps)
{
	dial_pending_ = std::clamp(dial_pending_ + steps, -0x10000, 0x10000);
	if (dial_pending_ && encoder_due_ == NEVER)
		encoder_due_ = (cpu.clock() / ENCODER_CLOCKS + 1) * ENCODER_CLOCKS;
}

/* a quarter of a detent each 250 us, the two lines in Gray code: ENC1 on CTS1, ENC2 on CTS0 */
void Wsad::encoder_step()
{
	static const uint8_t GRAY[4] = { 0, 1, 3, 2 };
	if (dial_pending_ == 0)
		return;
	const bool up = dial_pending_ > 0;
	encoder_phase_ = (uint8_t)(encoder_phase_ + (up ? 1 : -1));
	if ((encoder_phase_ & 3) == 0)
		dial_pending_ += up ? -1 : 1;
	const uint8_t lines = GRAY[encoder_phase_ & 3];
	cpu.set_cts(1, lines & 1);
	cpu.set_cts(0, (lines >> 1) & 1);
}

void Wsad::control_set(int number, int value)
{
	if (number < WSAD_CONTROL_JOYSTICK_X || number > WSAD_CONTROL_PEDAL_1)
		return;
	controls_[number - WSAD_CONTROL_JOYSTICK_X] = (uint16_t)std::clamp(value, 0, CONTROL_MAX);
	ksp.analog[number] = (uint8_t)(controls_[number - WSAD_CONTROL_JOYSTICK_X] >> 2);
}

int Wsad::control_get(int number) const
{
	return number < WSAD_CONTROL_JOYSTICK_X || number > WSAD_CONTROL_PEDAL_1 ? -1 : controls_[number - WSAD_CONTROL_JOYSTICK_X];
}

uint32_t Wsad::leds() const { return ksp.port[0] & PORT0_LAMPS; }

/* ---------------------------------------------------------------- lifetime */

static uint32_t silent(void *user, uint32_t address)
{
	(void)user, (void)address;
	return 0;
}

bool Wsad::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(1, WSAD_SAMPLE_RATE);
	jit_.init(config);
	program_rom.reset(new (std::nothrow) uint8_t[WSAD_ROM_SIZE]);
	ram.reset(new (std::nothrow) uint8_t[WSAD_RAM_SIZE]());
	waves_.reset(new (std::nothrow) uint16_t[WAVE_BANKS * WSAD_BANK_WORDS]());
	if (!program_rom || !ram || !waves_)
		return false;
	memcpy(program_rom.get(), roms->program_rom, WSAD_ROM_SIZE);

	const auto chip = [roms](int n) { return static_cast<const uint8_t *>(roms->wave_chip[n]); };
	const auto narrow = [this, chip](uint32_t at, int low, int high) {
		for (uint32_t n = 0; n < NARROW_WORDS; n++)
			waves_[at + n] = (uint16_t)((n < WSAD_WAVE_CHIP_SIZE ? chip(low)[n] : chip(high)[n - WSAD_WAVE_CHIP_SIZE]) << 8);
	};
	const auto wide = [this, chip](uint32_t at, int low, int high) {
		for (uint32_t n = 0; n < WIDE_WORDS; n++)
			waves_[at + n] = (uint16_t)(chip(high)[n] << 8 | chip(low)[n]);
	};
	narrow(0, BASE_LOW_HALF, BASE_HIGH_HALF);
	wide(BASE_WIDE, BASE_LOW_BYTE, BASE_HIGH_BYTE);
	narrow(EX_NARROW, EX_LOW_HALF, EX_HIGH_HALF);
	wide(EX_WIDE, EX_LOW_BYTE, EX_HIGH_BYTE);

	if (roms->lcd_rom && roms->lcd_rom_size == T6963C_CG_ROM_SIZE)
	{
		cg_rom_.reset(new (std::nothrow) uint8_t[T6963C_CG_ROM_SIZE]);
		if (!cg_rom_)
			return false;
		memcpy(cg_rom_.get(), roms->lcd_rom, T6963C_CG_ROM_SIZE);
	}

	rom_id_ = wave_hash_add(WAVE_ID_SEED, roms->program_rom, WSAD_ROM_SIZE);
	for (int n = 0; n < WSAD_WAVE_CHIPS; n++)
		rom_id_ = wave_hash_add(rom_id_, roms->wave_chip[n], WSAD_WAVE_CHIP_SIZE);

	H16::Bus bus{};
	bus.read8 = bus_read8;
	bus.write8 = bus_write8;
	bus.read16 = bus_read16;
	bus.write16 = bus_write16;
	bus.txd = bus_txd;
	bus.rts = bus_rts;
	bus.user = this;
	cpu.init(&bus);

	wave_space_.init(16, silent, this);
	wave_space_.map_memory(WAVE_FIRST, WAVE_BANKS * WSAD_BANK_WORDS, static_cast<const void *>(waves_.get()), 0);
	df.set_shift(7);
	ksp.init(WSAD_CPU_CLOCK, KSP_CHANNELS);
	controls_ = { 512, 512, 0, 0 };
	t6963c.init(T6963C_MEMORY_SIZE, 6, WSAD_SCREEN_WIDTH / 6, WSAD_SCREEN_HEIGHT / 8);
	t6963c.set_cg_rom(cg_rom_.get());
	return mde.init(&jit_);
}

void Wsad::power_chips()
{
	tg.init(&wave_space_.bus);
	df.init();
	mde.power_on();
}

void Wsad::reset()
{
	blank_ram_ = std::all_of(ram.get(), ram.get() + WSAD_RAM_SIZE, [](uint8_t b) { return b == 0; });
	cpu.cycles = 0;
	cpu.reset();
	booted_ = false;
	map_memory();
	cpu.set_dcd(0, true);
	cpu.set_dcd(1, true);
	power_chips();
	ksp.power_on();
	ksp.analog = { BATTERY_GOOD, BATTERY_GOOD, 0, 0, 0, 0, 0, 0 };
	for (int n = WSAD_CONTROL_JOYSTICK_X; n <= WSAD_CONTROL_PEDAL_1; n++)
		control_set(n, controls_[n - WSAD_CONTROL_JOYSTICK_X]);
	cpu.set_irq(H16_IRQ0, false);
	t6963c.reset();
	dial_pending_ = 0;
	encoder_due_ = NEVER;
	out = {};
	midi_in_shift_ = 0;
	midi_in_bits_ = 0;
	midi_out_bits_ = 0;
	midi_out_byte_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	screen_seen_ = 0;
	midi_.reset();
}

/* ---------------------------------------------------------------- the frame */

/* a byte into the shifter: the start bit, eight data bits, the stop bit, a frame each */
bool Wsad::midi_take(void *user, int port, uint8_t byte)
{
	Wsad *b = static_cast<Wsad *>(user);
	(void)port;
	if (b->midi_in_bits_)
		return false;
	b->midi_in_shift_ = (uint16_t)(byte << 1 | 0x200);
	b->midi_in_bits_ = 10;
	return true;
}

void Wsad::run_frame()
{
	midi_.deliver((uint32_t)frame_, midi_take, this);
	if (midi_in_bits_)
	{
		cpu.set_rxd(0, midi_in_shift_ & 1);
		midi_in_shift_ >>= 1;
		midi_in_bits_--;
	}

	const uint64_t until = (frame_ + 1) * WSAD_FRAME_CLOCKS;
	while (cpu.clock() < until)
	{
		const uint64_t now = cpu.clock();
		if (now >= ksp.next())
		{
			ksp.ready(now);
			ksp_lines();
		}
		if (now >= encoder_due_)
		{
			encoder_step();
			encoder_due_ = dial_pending_ ? encoder_due_ + ENCODER_CLOCKS : NEVER;
		}
		const uint64_t next = std::min({ until, ksp.next(), encoder_due_ });
		cpu.run((int)std::max<uint64_t>(next - now, 1));
	}

	tg.run(1);
	df.run(tg.out, 1);
	mde.run(df.buses, 1);
	const bool muted = (ksp.port[0] & PORT0_MUTE) != 0;
	for (int n = 0; n < 4; n++)
		out[n] = muted ? 0 : mde.out.word[n][0] * WORD_SCALE;

	if ((frame_ & 1023) == 0)
	{
		uint32_t sum = t6963c.display;
		for (uint8_t dots : t6963c.memory)
			sum = (sum ^ dots) * 0x01000193u;
		if (sum != screen_seen_)
		{
			screen_seen_ = sum;
			stable_since_ = frame_;
		}
	}
	frame_++;
}

bool Wsad::idle() const
{
	return t6963c.display && !(ksp.port[0] & PORT0_MUTE) && frame_ - stable_since_ >= (uint64_t)WSAD_SAMPLE_RATE * WSAD_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the state */

bool Wsad::state_restored(void *user)
{
	Wsad *b = static_cast<Wsad *>(user);
	const uint64_t ahead = b->cpu.clock() - b->frame_ * WSAD_FRAME_CLOCKS;
	if (ahead >= WSAD_CPU_CLOCK || b->midi_in_bits_ > 10 || b->midi_out_bits_ > 8
		|| (b->encoder_due_ != NEVER && b->encoder_due_ > b->cpu.clock() + ENCODER_CLOCKS))
		return false;
	b->map_memory();
	b->blank_ram_ = false;
	return true;
}

void Wsad::state_register(StateRegistry *reg)
{
	reg->chunk("BDWS");
	reg->flag(1, booted_);
	reg->var(2, dial_pending_);
	reg->var(3, encoder_phase_);
	reg->array(4, controls_);
	reg->var(5, midi_in_shift_);
	reg->var(6, midi_in_bits_);
	reg->var(7, midi_out_bits_);
	reg->var(8, midi_out_byte_);
	reg->var(9, frame_);
	reg->var(10, stable_since_);
	reg->var(11, screen_seen_);
	reg->array(12, out);
	reg->var(13, encoder_due_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), WSAD_RAM_SIZE);

	reg->chunk("TG88");
	tg.state(reg);
	reg->chunk("DF88");
	df.state(reg);
	reg->chunk("MDE ");
	mde.state(reg);

	reg->chunk("KSP ");
	ksp.state(reg);

	reg->chunk("LCD ");
	t6963c.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Wsad::type = { Wsad::validate_roms, nullptr, Wsad::create };

std::unique_ptr<Board> Wsad::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Wsad> b(new (std::nothrow) Wsad());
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

uint64_t Wsad::frame() const { return frame_; }
uint64_t Wsad::rom_id() const { return rom_id_; }
uint32_t Wsad::sample_rate() const { return WSAD_SAMPLE_RATE; }
int Wsad::output_count() const { return 2; }

int32_t Wsad::output(int pair, int channel) const
{
	return pair < 0 || pair > 1 ? 0 : out[2 * pair + (channel & 1)];
}

MidiQueue *Wsad::midi() { return &midi_; }

void Wsad::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

scemu_display_kind_t Wsad::display_kind() const { return SCEMU_DISPLAY_GRAPHIC; }

bool Wsad::bitmap(uint8_t *frame)
{
	t6963c.render(frame, WSAD_SCREEN_WIDTH, WSAD_SCREEN_HEIGHT);
	return true;
}

uint32_t Wsad::bitmap_generation() const { return t6963c.generation; }
core::Size Wsad::bitmap_size() const { return { WSAD_SCREEN_WIDTH, WSAD_SCREEN_HEIGHT }; }
size_t Wsad::nvram_size() const { return WSAD_RAM_SIZE; }

size_t Wsad::nvram_get(void *buffer, size_t size) const
{
	if (size < WSAD_RAM_SIZE)
		return 0;
	memcpy(buffer, ram.get(), WSAD_RAM_SIZE);
	return WSAD_RAM_SIZE;
}

bool Wsad::nvram_set(const void *buffer, size_t size)
{
	if (size != WSAD_RAM_SIZE)
		return false;
	memcpy(ram.get(), buffer, WSAD_RAM_SIZE);
	return true;
}

void Wsad::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space_.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0xffffff;
		if (a < WSAD_RAM_SIZE)
			buffer[n] = booted_ ? ram[a] : program_rom[a];
		else if (a >= ROM_BASE && a < ROM_BASE + WSAD_ROM_SIZE)
			buffer[n] = program_rom[a - ROM_BASE];
		else
			buffer[n] = 0;
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_WSAD[] = { { "OUTPUT 1/L 2/R", "out", true, false }, { "OUTPUT 3 4", "out34", true, false } };

const scemu_jack_t OUT_JACKS_WSAD[] = {
	{ "OUTPUT 1/L", "out-1", 0, 0, -1 },
	{ "OUTPUT 2/R", "out-2", 0, 1, -1 },
	{ "OUTPUT 3", "out-3", 1, 0, -1 },
	{ "OUTPUT 4", "out-4", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 39, { SCEMU_MODEL("wsad", "Wavestation A/D", "Wavestation"), .emulated = true, .headless = false,
		  SCEMU_PAIRS(OUT_WSAD, 2), SCEMU_OUT_JACKS(OUT_JACKS_WSAD), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), .maker = "Korg" },
	  &Wsad::type, 46, 0, 0, false, true, false },
};

}

extern const Models wsad_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
