#include <algorithm>
#include <cstring>
#include <new>
#include "board/m1r.h"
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

constexpr uint32_t CARD_BASE = 0x50000u;
constexpr uint32_t CARD_WINDOW = 0x10000u;
constexpr uint32_t ROM_BASE = 0xe0000u;

constexpr int WAVE_CHIPS = 8;
constexpr uint32_t WAVE_CHIP_SIZE = 0x80000u;
constexpr uint32_t KERNEL_AT = 0x0000u;
constexpr uint32_t VDF_TABLE_AT[2] = { 0x8000u, 0xc000u };

/* the wave space, in words */
constexpr uint32_t PCM_PAGE = 0x300000u;
constexpr uint32_t PCM_IN_PAGE = 0x80000u;

/* the PIO's ports */
enum { PIO_A, PIO_B, PIO_C, PIO_D, PIO_E, PIO_PORTS };
constexpr int PA_KEY_LINE = 0x07;
constexpr int PA_START = 0x40;
constexpr int PB_KEYS = 0x3f;
constexpr int PB_NO_CARD = 0x40;
constexpr int PB_DAMPER_OPEN = 0x80;
constexpr int PE_LCD_DATA = 0x01;
constexpr int PE_LCD_READ = 0x02;
constexpr int PE_LCD_ENABLE = 0x04;
constexpr int PE_PCM_CARD = 0x08;

constexpr int LAMP_COLUMNS = 3;
constexpr int LAMP_ROWS = 5;
/* the program ROM whose MIDI filter's places are known, and EXCL's bit there */
constexpr uint8_t FILTER_EXCL = 0x08;
constexpr uint64_t PROGRAM_HASH = 0x26698218b561f4f6ull;
constexpr uint16_t FILTER_AT[2] = { 0x1447, 0x3947 };

constexpr uint16_t MIDI_LAMP_FRAMES = M1R_SAMPLE_RATE / 25;

constexpr int CONTROL_VALUE = 0;
constexpr int VALUE_MAX = 1023;

constexpr int MUTE_ON = 0x01;

constexpr int32_t WORD_SCALE = 16;           /* the converter's 20 bits in a word of 24 */

/* 470K and 0.047 uF at the gates, -12 V and +5 V; 10 uF into 100K || 10K, and into 100K || 11K behind */
constexpr KorgMute::Circuit MUTE = { 470e3 * 0.047e-6, -12.0, 5.0, 3.0, 100e3 * 10e3 / 110e3 * 10e-6,
	100e3 * 11e3 / 111e3 * 10e-6 };

static const uint32_t CARD_SIZES[] = { M1R_CARD_SIZE };

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_START_STOP, matrix_key(0, 1) }, { SCEMU_BUTTON_SEQ, matrix_key(0, 2) },
	{ SCEMU_BUTTON_PROG, matrix_key(0, 3) }, { SCEMU_BUTTON_COMBI, matrix_key(0, 4) },
	{ SCEMU_BUTTON_INT, matrix_key(0, 5) },
	{ SCEMU_BUTTON_DEC, matrix_key(1, 0) }, { SCEMU_BUTTON_INC, matrix_key(1, 1) },
	{ SCEMU_BUTTON_PART_8, matrix_key(1, 2) }, { SCEMU_BUTTON_PART_7, matrix_key(1, 3) },
	{ SCEMU_BUTTON_PART_6, matrix_key(1, 4) }, { SCEMU_BUTTON_PART_5, matrix_key(1, 5) },
	{ SCEMU_BUTTON_PAGE_DOWN, matrix_key(2, 0) }, { SCEMU_BUTTON_PAGE_UP, matrix_key(2, 1) },
	{ SCEMU_BUTTON_PART_1, matrix_key(2, 2) }, { SCEMU_BUTTON_PART_2, matrix_key(2, 3) },
	{ SCEMU_BUTTON_PART_3, matrix_key(2, 4) }, { SCEMU_BUTTON_PART_4, matrix_key(2, 5) },
	{ SCEMU_BUTTON_EDIT_COMBI, matrix_key(3, 0) }, { SCEMU_BUTTON_EDIT_PROG, matrix_key(3, 1) },
	{ SCEMU_BUTTON_1, matrix_key(3, 2) }, { SCEMU_BUTTON_2, matrix_key(3, 3) },
	{ SCEMU_BUTTON_0, matrix_key(3, 4) }, { SCEMU_BUTTON_CARD, matrix_key(3, 5) },
	{ SCEMU_BUTTON_GLOBAL, matrix_key(4, 1) }, { SCEMU_BUTTON_REC, matrix_key(4, 2) },
	{ SCEMU_BUTTON_3, matrix_key(4, 3) }, { SCEMU_BUTTON_4, matrix_key(4, 4) },
	{ SCEMU_BUTTON_COMPARE, matrix_key(4, 5) },
	{ SCEMU_BUTTON_6, matrix_key(5, 0) }, { SCEMU_BUTTON_5, matrix_key(5, 1) },
	{ SCEMU_BUTTON_7, matrix_key(5, 2) }, { SCEMU_BUTTON_8, matrix_key(5, 3) },
	{ SCEMU_BUTTON_9, matrix_key(5, 4) }, { SCEMU_BUTTON_BANK_HOLD, matrix_key(5, 5) },
};

/* the wave ROM's eight byte-wide chips, the low bytes' four first, or the same end to end in one image */
static bool waves_fit(const scemu_roms_t *roms)
{
	if (roms->wave_rom)
		return roms->wave_rom_size == WAVE_CHIPS * WAVE_CHIP_SIZE;
	if (roms->wave_chip_count != WAVE_CHIPS)
		return false;
	for (int n = 0; n < WAVE_CHIPS; n++)
		if (!roms->wave_chip[n] || roms->wave_chip_size[n] != WAVE_CHIP_SIZE)
			return false;
	return true;
}

static const uint8_t *wave_chip(const scemu_roms_t *roms, int n)
{
	return roms->wave_rom ? static_cast<const uint8_t *>(roms->wave_rom) + n * WAVE_CHIP_SIZE
		: static_cast<const uint8_t *>(roms->wave_chip[n]);
}

const char *M1r::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != M1R_ROM_SIZE)
		return "program ROM must be 128 KB";
	if (!roms->tone_rom || roms->tone_rom_size != M1R_TABLE_SIZE)
		return "table ROM must be 64 KB";
	if (roms->factory_ram && roms->factory_ram_size != M1R_RAM_SIZE)
		return "factory memory must be 64 KB";
	if (!waves_fit(roms))
		return "wave ROM must be eight 512 KB chips";
	return nullptr;
}

/* ---------------------------------------------------------------- memory */

uint8_t M1r::bus_read8(void *user, uint32_t address)
{
	const M1r *b = static_cast<const M1r *>(user);
	if (address >= CARD_BASE && address < CARD_BASE + CARD_WINDOW && !(address & 1) && b->card.size)
		return b->card.read((address - CARD_BASE) >> 1);
	return 0xff;
}

void M1r::bus_write8(void *user, uint32_t address, uint8_t data)
{
	M1r *b = static_cast<M1r *>(user);
	if (address >= CARD_BASE && address < CARD_BASE + CARD_WINDOW && !(address & 1) && b->card.size)
		b->card.write((address - CARD_BASE) >> 1, data);
}

/* ---------------------------------------------------------------- I/O: the chips on the even ports */

uint8_t M1r::io_read(uint16_t port)
{
	if (port & 1)
		return 0xff;
	if (port >= 0x0100 && port < 0x0500)
		return vdf[port >= 0x0300].read((((port - 0x0100) & 0x1ff) >> 1) ^ 0x80);
	if (port >= 0x0800 && port < 0x080e)
		return 0;
	if (port == 0x0900)
		return adc_;
	if (port >= 0x0a00 && port < 0x0a10)
		return pio_read((port - 0x0a00) >> 1);
	if (port >= 0x1000 && port < 0x1400)
		return tg.read((port - 0x1000) >> 1);
	return 0xff;
}

void M1r::io_write(uint16_t port, uint8_t data)
{
	if (port & 1)
		return;
	if (port >= 0x0100 && port < 0x0500)
		vdf[port >= 0x0300].write((((port - 0x0100) & 0x1ff) >> 1) ^ 0x80, data);
	else if (port >= 0x0500 && port < 0x0510)
		mde.write((port - 0x0500) >> 1, data);
	else if (port == 0x080e)
		mute.set((data & MUTE_ON) != 0);
	else if (port >= 0x0a00 && port < 0x0a10)
		pio_write((port - 0x0a00) >> 1, data);
	else if (port >= 0x1000 && port < 0x1400)
		tg.write((port - 0x1000) >> 1, data);
}

uint8_t M1r::bus_in8(void *user, uint16_t port)
{
	return static_cast<M1r *>(user)->io_read(port);
}

void M1r::bus_out8(void *user, uint16_t port, uint8_t data)
{
	static_cast<M1r *>(user)->io_write(port, data);
}

void M1r::bus_tout(void *user, int counter, bool level)
{
	if (counter == 2)
		static_cast<M1r *>(user)->cpu.set_intp(2, level);
}

void M1r::bus_uart_tx(void *user, uint8_t data)
{
	M1r *b = static_cast<M1r *>(user);
	if (b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- the panel */

uint8_t M1r::keys_selected() const
{
	const int line = pio_latch_[PIO_A] & ~pio_input_[PIO_A] & PA_KEY_LINE;
	return line < M1R_KEY_LINES ? keys_[line] : 0;
}

/* the converter's channels: the joystick at rest, after touch, the two pedals open, the VALUE knob and the two batteries */
uint8_t M1r::converter(int channel) const
{
	switch (channel)
	{
	case 0: case 1: return 0x80;
	case 2: return 0x00;
	case 3: case 4: return 0xff;
	case 5: return (uint8_t)(value_ >> 2);
	case 6: return 0x80;
	default: return 0x99;
	}
}

uint8_t M1r::pio_read(int port)
{
	if (port >= PIO_PORTS)
		return 0;
	uint8_t pins = 0;
	if (port == PIO_B)
		pins = PB_DAMPER_OPEN | (card.size ? 0 : PB_NO_CARD) | (~keys_selected() & PB_KEYS);
	else if (port == PIO_D)
		pins = lcd_bus_;
	else if (port == PIO_E)
		pins = pcm_present_ ? PE_PCM_CARD : 0;
	return (pins & pio_input_[port]) | (pio_latch_[port] & ~pio_input_[port]);
}

void M1r::pio_write(int port, uint8_t data)
{
	if (port < PIO_PORTS)
	{
		pio_latch_[port] = port == PIO_E ? data & 0x0f : data;
		pio_out(port);
	}
	else if (port == 6)
		for (int n = PIO_A; n <= PIO_D; n++)
			pio_input_[n] = (uint8_t)(((data >> (2 * n)) & 1 ? 0x0f : 0) | ((data >> (2 * n + 1)) & 1 ? 0xf0 : 0));
	else if (port == 7)
		pio_input_[PIO_E] = (data & 0x0f) | 0xf0;
}

void M1r::pio_out(int port)
{
	const uint8_t lines = pio_latch_[port] & ~pio_input_[port];
	if (port == PIO_A)
	{
		const bool start = (lines & PA_START) != 0;
		if (adc_start_ && !start)
			adc_ = converter((lines >> 3) & 7);
		adc_start_ = start;
	}
	else if (port == PIO_C)
	{
		for (int column = 0; column < LAMP_COLUMNS; column++)
			if (!((lines >> column) & 1))
			{
				const int at = column * LAMP_ROWS;
				lamps_ = (uint16_t)((lamps_ & ~(0x1f << at)) | ((lines >> 3) & 0x1f) << at);
			}
	}
	else if (port == PIO_E)
	{
		const bool enable = (lines & PE_LCD_ENABLE) != 0;
		const bool data = (lines & PE_LCD_DATA) != 0;
		if (enable && !lcd_enable_ && (lines & PE_LCD_READ))
			lcd_bus_ = data ? hd44780.read_data() : hd44780.read_status();
		else if (!enable && lcd_enable_ && !(lines & PE_LCD_READ))
		{
			const uint8_t byte = pio_latch_[PIO_D] & ~pio_input_[PIO_D];
			if (data)
				hd44780.data(byte);
			else
				hd44780.command(byte);
		}
		lcd_enable_ = enable;
	}
}

void M1r::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(keys_, code, down);
}

void M1r::control_set(int number, int value)
{
	if (number == CONTROL_VALUE)
		value_ = (uint16_t)std::clamp(value, 0, VALUE_MAX);
}

int M1r::control_get(int number) const
{
	return number == CONTROL_VALUE ? value_ : -1;
}

uint32_t M1r::leds() const { return lamps_ | (midi_lamp_ ? 1u << SCEMU_M1R_LED_MIDI : 0); }

/* ---------------------------------------------------------------- the cards */

void M1r::update_rom_id()
{
	rom_id_ = pcm_present_ ? wave_hash_add(base_id_, &pcm_id_, sizeof(pcm_id_)) : base_id_;
}

/* a PCM card's 16-bit words, low byte first, up to 1 MB; a file whose header's KORG is under a one-byte mask is
   unmasked.  A card smaller than the window repeats through it */
const char *M1r::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	if (kind != SCEMU_SLOT_PCM || slot != 0)
		return "no such socket";
	if (image && (size < 0x40 || size > 2 * M1R_PCM_CARD_WORDS))
		return "PCM cards are up to 1 MB";
	uint16_t *const words = card_page.get() + PCM_IN_PAGE;
	std::fill_n(words, M1R_PCM_CARD_WORDS, 0xffff);
	pcm_present_ = image != nullptr;
	pcm_id_ = 0;
	if (image)
	{
		const uint8_t *bytes = static_cast<const uint8_t *>(image);
		uint8_t mask = bytes[0] ^ 'K';
		if ((bytes[1] ^ mask) != 'O' || (bytes[2] ^ mask) != 'R' || (bytes[3] ^ mask) != 'G')
			mask = 0;
		for (size_t n = 0; n < size / 2; n++)
			words[n] = (uint16_t)((bytes[2 * n] ^ mask) | (bytes[2 * n + 1] ^ mask) << 8);
		const size_t part = size > M1R_PCM_CARD_WORDS ? M1R_PCM_CARD_WORDS : M1R_PCM_CARD_WORDS / 2;
		for (size_t n = part; n < M1R_PCM_CARD_WORDS; n++)
			words[n] = words[n - part];
		pcm_id_ = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool M1r::has_board(scemu_slot_kind_t kind, int slot) const
{
	return kind == SCEMU_SLOT_PCM && slot == 0 && pcm_present_;
}

/* ---------------------------------------------------------------- lifetime */

M1r::M1r() : card(CARD_SIZES, 1, "memory cards are 32 KB")
{
}

static uint32_t grounded(void *user, uint32_t address)
{
	(void)user, (void)address;
	return 0;
}

bool M1r::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(1, M1R_SAMPLE_RATE);
	jit_.init(config);
	program_rom.reset(new (std::nothrow) uint8_t[M1R_ROM_SIZE]);
	ram.reset(new (std::nothrow) uint8_t[M1R_RAM_SIZE]());
	tables.reset(new (std::nothrow) uint8_t[M1R_TABLE_SIZE]);
	wave.reset(new (std::nothrow) uint16_t[M1R_WAVE_WORDS]);
	card_page.reset(new (std::nothrow) uint16_t[PCM_IN_PAGE + M1R_PCM_CARD_WORDS]());
	if (!program_rom || !ram || !tables || !wave || !card_page)
		return false;
	memcpy(program_rom.get(), roms->program_rom, M1R_ROM_SIZE);
	memcpy(tables.get(), roms->tone_rom, M1R_TABLE_SIZE);
	std::fill_n(card_page.get() + PCM_IN_PAGE, M1R_PCM_CARD_WORDS, 0xffff);
	filter_at_ = scemu_program_hash(roms->program_rom, M1R_ROM_SIZE) == PROGRAM_HASH ? FILTER_AT : nullptr;
	if (roms->factory_ram)
	{
		factory_.reset(new (std::nothrow) uint8_t[M1R_RAM_SIZE]);
		if (!factory_)
			return false;
		memcpy(factory_.get(), roms->factory_ram, M1R_RAM_SIZE);
	}
	blank_ram_ = true;

	base_id_ = wave_hash_add(WAVE_ID_SEED, roms->program_rom, M1R_ROM_SIZE);
	base_id_ = wave_hash_add(base_id_, roms->tone_rom, M1R_TABLE_SIZE);
	for (int n = 0; n < WAVE_CHIPS; n++)
		base_id_ = wave_hash_add(base_id_, wave_chip(roms, n), WAVE_CHIP_SIZE);
	for (int bank = 0; bank < WAVE_CHIPS / 2; bank++)
	{
		const uint8_t *low = wave_chip(roms, bank), *high = wave_chip(roms, bank + WAVE_CHIPS / 2);
		for (uint32_t n = 0; n < WAVE_CHIP_SIZE; n++)
			wave[bank * WAVE_CHIP_SIZE + n] = (uint16_t)(low[n] | high[n] << 8);
	}
	update_rom_id();

	V50::Bus bus{};
	bus.read8 = bus_read8;
	bus.write8 = bus_write8;
	bus.in8 = bus_in8;
	bus.out8 = bus_out8;
	bus.tout = bus_tout;
	bus.uart_tx = bus_uart_tx;
	bus.user = this;
	cpu.init(&bus);
	idle_.enable();
	cpu.idle_attach(&idle_);
	cpu.cpu.map(0x00000, M1R_RAM_SIZE, ram.get(), true);
	cpu.cpu.map_rom(ROM_BASE, M1R_ROM_SIZE, program_rom.get());

	wave_space_.init(16, grounded, this);
	wave_space_.map_memory(0, M1R_WAVE_WORDS, wave.get(), 0, false);
	wave_space_.map_memory(PCM_PAGE, PCM_IN_PAGE + M1R_PCM_CARD_WORDS, card_page.get(), 0, false);
	mute.init(MUTE, M1R_SAMPLE_RATE);
	analog_out.init(&analog::korg_out_circuits[analog::KORG_OUT_M1], &analog_model_);
	hd44780.init();
	return mde.init(&jit_);
}

void M1r::power_chips()
{
	tg.init(&wave_space_.bus, tables.get() + KERNEL_AT);
	vdf[0].init(tables.get() + VDF_TABLE_AT[0], false);
	vdf[1].init(tables.get() + VDF_TABLE_AT[1], true);
	mde.power_on();
}

/* MIDI FILTERING's EXCL, for an editor, over a memory the OS has filled: at each reset and load, and once a blank
   memory's first boot is done */
bool M1r::blank() const
{
	return std::all_of(ram.get(), ram.get() + M1R_RAM_SIZE, [](uint8_t b) { return b == 0; });
}

void M1r::enable_exclusive()
{
	if (filter_at_)
		for (int n = 0; n < 2; n++)
			ram[filter_at_[n]] |= FILTER_EXCL;
}

void M1r::reset()
{
	defaults_pending_ = blank();
	if (!defaults_pending_)
		enable_exclusive();
	cpu.cpu.cycles = 0;
	cpu.reset();
	power_chips();
	mute.reset();
	analog_out.reset();
	hd44780.reset();
	std::ranges::fill(pio_latch_, 0);
	std::ranges::fill(pio_input_, 0xff);
	lamps_ = 0;
	midi_lamp_ = 0;
	adc_ = 0;
	adc_start_ = false;
	lcd_enable_ = false;
	lcd_bus_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	lcd_seen_ = {};
	midi_.reset();
}

/* ---------------------------------------------------------------- the frame */

bool M1r::midi_take(void *user, int port, uint8_t byte)
{
	M1r *b = static_cast<M1r *>(user);
	(void)port;
	if (b->cpu.uart_rx_full())
		return false;
	b->cpu.uart_rx(byte);
	b->midi_lamp_ = MIDI_LAMP_FRAMES;
	return true;
}

void M1r::run_frame()
{
	midi_.deliver((uint32_t)frame_, midi_take, this);
	if (midi_lamp_)
		midi_lamp_--;
	cpu.run((frame_ + 1) * M1R_FRAME_CLOCKS);
	hd44780.advance(1000000000u / M1R_SAMPLE_RATE);

	tg.run(1);
	vdf[0].run(tg.out, 1);
	vdf[1].run(vdf[0].out, 1);
	mde.run(vdf[1].buses, 1);
	std::array<int32_t, KORG_MUTE_CHANNELS> words;
	for (int n = 0; n < KORG_MUTE_CHANNELS; n++)
		words[n] = mde.out.word[n][0] * WORD_SCALE;
	if (analog_out.on)
	{
		analog_out.run(words.data(), M1R_SAMPLE_RATE);
		mute.run_phases(analog_out.out, analog::KORG_OUT_PHASES);
	}
	else
		mute.run(words);

	if ((frame_ & 1023) == 0 && memcmp(lcd_seen_.data(), hd44780.out.ddram, sizeof(lcd_seen_)) != 0)
	{
		memcpy(lcd_seen_.data(), hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
	}
	frame_++;
	if (defaults_pending_ && idle())
	{
		enable_exclusive();
		defaults_pending_ = false;
	}
}

bool M1r::idle() const
{
	return hd44780.out.display_on && !mute.muted && !lcd_shows(&hd44780.out, "KORG  Music Workstation") &&
		frame_ - stable_since_ >= (uint64_t)M1R_SAMPLE_RATE * M1R_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the factory state */

bool M1r::factory_reset()
{
	if (!factory_)
		return false;
	memcpy(ram.get(), factory_.get(), M1R_RAM_SIZE);
	blank_ram_ = false;
	reset();
	const uint64_t limit = 20 * (uint64_t)M1R_SAMPLE_RATE;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* ---------------------------------------------------------------- the state */

bool M1r::state_restored(void *user)
{
	M1r *b = static_cast<M1r *>(user);
	const uint64_t ahead = b->cpu.clock() - b->frame_ * M1R_FRAME_CLOCKS;
	if (ahead >= (uint64_t)M1R_SAMPLE_RATE * M1R_FRAME_CLOCKS || !b->card.whole())
		return false;
	b->mute.settle();
	b->blank_ram_ = false;
	b->defaults_pending_ = false;
	return true;
}

void M1r::state_register(StateRegistry *reg)
{
	reg->chunk("BDM1");
	reg->array(1, pio_latch_);
	reg->array(2, pio_input_);
	reg->array(3, keys_);
	reg->var(4, lamps_);
	reg->var(5, value_);
	reg->var(6, adc_);
	reg->flag(7, adc_start_);
	reg->flag(8, lcd_enable_);
	reg->var(9, lcd_bus_);
	reg->var(10, frame_);
	reg->var(11, stable_since_);
	reg->array(12, lcd_seen_);
	reg->flag(13, mute.muted);
	reg->var(14, midi_lamp_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), M1R_RAM_SIZE);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("TG  ");
	tg.state(reg);
	for (int n = 0; n < 2; n++)
	{
		reg->chunk("VDF", n);
		vdf[n].state(reg);
	}
	reg->chunk("MDE ");
	mde.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType M1r::type = { M1r::validate_roms, nullptr, M1r::create };

std::unique_ptr<Board> M1r::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<M1r> b(new (std::nothrow) M1r());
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

uint64_t M1r::frame() const { return frame_; }
uint64_t M1r::rom_id() const { return rom_id_; }
uint32_t M1r::sample_rate() const { return M1R_SAMPLE_RATE; }
int M1r::output_count() const { return 2; }

analog::Stage *M1r::analog() { return &analog_out; }

int32_t M1r::output(int pair, int channel) const
{
	return pair < 0 || pair > 1 ? 0 : mute.out[2 * pair + (channel & 1)];
}

int M1r::output_phases() const { return analog_out.on ? analog::KORG_OUT_PHASES : 1; }

int32_t M1r::output_at(int pair, int channel, int phase) const
{
	return pair < 0 || pair > 1 ? 0 : mute.phased[phase][2 * pair + (channel & 1)];
}

MidiQueue *M1r::midi() { return &midi_; }

void M1r::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

const scemu_lcd_t *M1r::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void M1r::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t M1r::display_kind() const { return SCEMU_DISPLAY_CHARACTER; }
size_t M1r::nvram_size() const { return M1R_RAM_SIZE; }

size_t M1r::nvram_get(void *buffer, size_t size) const
{
	if (size < M1R_RAM_SIZE)
		return 0;
	memcpy(buffer, ram.get(), M1R_RAM_SIZE);
	return M1R_RAM_SIZE;
}

bool M1r::nvram_set(const void *buffer, size_t size)
{
	if (size != M1R_RAM_SIZE)
		return false;
	memcpy(ram.get(), buffer, M1R_RAM_SIZE);
	blank_ram_ = blank();
	if (!blank_ram_)
		enable_exclusive();
	return true;
}

void M1r::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space_.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0xfffff;
		buffer[n] = a < M1R_RAM_SIZE ? ram[a] : a >= ROM_BASE ? program_rom[a - ROM_BASE] : bus_read8(this, a);
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_M1R[] = { { "OUTPUT 1/L 2/R", "out", true, false }, { "OUTPUT 3 4", "out34", true, false } };

const scemu_jack_t OUT_JACKS_M1R[] = {
	{ "OUTPUT 1/L", "out-1", 0, 0, -1 },
	{ "OUTPUT 2/R", "out-2", 0, 1, -1 },
	{ "OUTPUT 3", "out-3", 1, 0, -1 },
	{ "OUTPUT 4", "out-4", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 37, { SCEMU_MODEL("m1r", "M1R", "M1"), .emulated = true, .headless = false, .sockets = { 0, 0, true, true, "MCR-03" }, SCEMU_PAIRS(OUT_M1R, 2),
		  SCEMU_OUT_JACKS(OUT_JACKS_M1R), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .maker = "Korg" },
	  &M1r::type, 37, 0, M1R_CARD_SIZE, true, false, false },
};

}

extern const Models m1r_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
