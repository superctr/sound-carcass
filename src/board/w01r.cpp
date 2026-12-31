#include <algorithm>
#include <cstring>
#include <new>
#include "board/w01r.h"
#include "board/matrix.h"
#include "board/model.h"
#include "core/state.h"
#include "periph/wave_rom.h"
#include "scemu/scemu_internal.h"

namespace scemu::board
{

/* the waveshaper's table, made from recordings of the machine: its ROM is not dumped (w01r_ws89.bin, built in) */
typedef struct { const char *name; const unsigned char *data; size_t size; } editor_file_t;
extern const editor_file_t ws89_bundle[];

using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

constexpr uint32_t SHARED_BASE = 0x40000u;
constexpr uint32_t SRAM_BASE = 0x50000u;
constexpr uint32_t CHIPS_BASE = 0x70000u;
constexpr uint32_t CHIP_WINDOW = 0x4000u;
constexpr uint32_t ROM_BASE = 0x80000u;
enum { CHIP_DF88, CHIP_TG88, CHIP_WS89, CHIP_MDE };

constexpr uint16_t PORT_PPI = 0x40;
constexpr uint16_t PORT_KSP = 0x80;
constexpr uint16_t PORT_LCD_DATA = 0x90;
constexpr uint16_t PORT_LCD_COMMAND = 0x92;
enum { PPI_A, PPI_B, PPI_C, PPI_CONTROL };

constexpr int PA_RACK = 0x08;
constexpr int PA_CARD_PROTECTED = 0x10;
constexpr int PA_CARD_BATTERY = 0x20;
constexpr int PA_CARD = 0x80;
constexpr int PB_CHIPS_RUN = 0x01;
constexpr int PB_MUTE = 0x02;
constexpr int PB_KSP_RUN = 0x04;
constexpr int PC_NO_PCM_CARD = 0x01;
constexpr int PC_OUTPUTS = 0xf0;
constexpr uint32_t GLOBAL_MIDI_FILTER = 0x32;
constexpr uint8_t MIDI_FILTER_EXCLUSIVE = 0x10;

constexpr int PRO_CHIPS = W01R_BANKS;
constexpr size_t PRO_CHIP_SIZE = 0x200000u;
constexpr int RACK_CHIPS = 6;
constexpr size_t RACK_CHIP_SIZE = 0x100000u;
constexpr uint32_t NARROW_BANK = 2;          /* banks 2 and 3 have no low byte in the rack's sockets */
constexpr uint32_t NARROW_BANKS = 2;
constexpr uint16_t PULLED = 0x00ff;          /* the wave bus with nothing on it: the low byte up, the high one down */
constexpr uint32_t CARD_FIRST = 8 * W01R_BANK_WORDS;

constexpr int CHANNEL_VALUE = 2;
constexpr int CHANNEL_BATTERY = 6;
constexpr uint8_t BATTERY_GOOD = 0x99;
constexpr int CONTROL_VALUE = 0;
constexpr int VALUE_MAX = 1023;

constexpr int32_t WORD_SCALE = 16;           /* the converter's 20 bits in a word of 24 */

/* 1M and 0.001 uF at the gates, -5 V and +5 V; 10 uF into 10K || 10K, and into 100K || 11K behind */
constexpr KorgMute::Circuit MUTE = { 1e6 * 0.001e-6, -5.0, 5.0, 3.6, 5e3 * 10e-6, 100e3 * 11e3 / 111e3 * 10e-6 };

static const uint32_t CARD_SIZES[] = { W01R_CARD_SIZE / 2, W01R_CARD_SIZE };

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_7, matrix_key(0, 0) }, { SCEMU_BUTTON_8, matrix_key(0, 1) }, { SCEMU_BUTTON_9, matrix_key(0, 2) },
	{ SCEMU_BUTTON_5, matrix_key(0, 3) }, { SCEMU_BUTTON_4, matrix_key(0, 4) }, { SCEMU_BUTTON_6, matrix_key(0, 5) },
	{ SCEMU_BUTTON_REC, matrix_key(0, 6) },
	{ SCEMU_BUTTON_CARD, matrix_key(1, 0) }, { SCEMU_BUTTON_BANK, matrix_key(1, 1) }, { SCEMU_BUTTON_GLOBAL, matrix_key(1, 2) },
	{ SCEMU_BUTTON_SEQ, matrix_key(1, 3) }, { SCEMU_BUTTON_EDIT_PROG, matrix_key(1, 4) }, { SCEMU_BUTTON_PROG, matrix_key(1, 5) },
	{ SCEMU_BUTTON_EDIT_COMBI, matrix_key(1, 6) }, { SCEMU_BUTTON_COMBI, matrix_key(1, 7) },
	{ SCEMU_BUTTON_PART_4, matrix_key(2, 2) }, { SCEMU_BUTTON_PART_3, matrix_key(2, 3) }, { SCEMU_BUTTON_PART_2, matrix_key(2, 4) },
	{ SCEMU_BUTTON_PART_1, matrix_key(2, 5) }, { SCEMU_BUTTON_PAGE_UP, matrix_key(2, 6) }, { SCEMU_BUTTON_PAGE_DOWN, matrix_key(2, 7) },
	{ SCEMU_BUTTON_PART_6, matrix_key(3, 0) }, { SCEMU_BUTTON_PART_7, matrix_key(3, 1) }, { SCEMU_BUTTON_PART_8, matrix_key(3, 2) },
	{ SCEMU_BUTTON_CURSOR_DOWN, matrix_key(3, 3) }, { SCEMU_BUTTON_DEC, matrix_key(3, 4) }, { SCEMU_BUTTON_INC, matrix_key(3, 5) },
	{ SCEMU_BUTTON_CURSOR_UP, matrix_key(3, 6) }, { SCEMU_BUTTON_PART_5, matrix_key(3, 7) },
	{ SCEMU_BUTTON_COMPARE, matrix_key(4, 0) }, { SCEMU_BUTTON_0, matrix_key(4, 1) }, { SCEMU_BUTTON_BANK_HOLD, matrix_key(4, 2) },
	{ SCEMU_BUTTON_2, matrix_key(4, 3) }, { SCEMU_BUTTON_1, matrix_key(4, 4) }, { SCEMU_BUTTON_3, matrix_key(4, 5) },
	{ SCEMU_BUTTON_START_STOP, matrix_key(4, 6) }, { SCEMU_BUTTON_RESET, matrix_key(4, 7) },
};

static bool chips_are(const scemu_roms_t *roms, int count, size_t size)
{
	if (roms->wave_chip_count != count)
		return false;
	for (int n = 0; n < count; n++)
		if (!roms->wave_chip[n] || roms->wave_chip_size[n] != size)
			return false;
	return true;
}

const char *W01r::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != W01R_ROM_SIZE)
		return "program ROM must be 512 KB";
	if (roms->tone_rom && roms->tone_rom_size != W01R_SHAPES_SIZE)
		return "waveshaper ROM must be 128 KB";
	if (roms->factory_ram && roms->factory_ram_size != W01R_NVRAM_SIZE)
		return "factory memory must be 96 KB";
	if (!chips_are(roms, PRO_CHIPS, PRO_CHIP_SIZE) && !chips_are(roms, RACK_CHIPS, RACK_CHIP_SIZE))
		return "wave ROM must be the 01/W Pro's five 2 MB chips or the rack's six of 1 MB";
	return nullptr;
}

/* ---------------------------------------------------------------- the memory bus */

uint32_t W01r::card_address(uint32_t address) const
{
	const uint32_t bank = (ppi_c_ >> 7 & 1) | (ppi_c_ >> 5 & 2);
	return bank << 15 | (address - SHARED_BASE) >> 1;
}

uint16_t W01r::chip_read(uint32_t address)
{
	const unsigned reg = (address & (CHIP_WINDOW - 1)) >> 1;
	switch ((address - CHIPS_BASE) / CHIP_WINDOW)
	{
	case CHIP_DF88: return reg < 0x200 ? df.read(reg) : 0;
	case CHIP_TG88: return reg < 0x200 ? tg.read(reg) : 0;
	default:        return 0;
	}
}

void W01r::chip_write(uint32_t address, uint16_t data, uint16_t mask)
{
	const unsigned reg = (address & (CHIP_WINDOW - 1)) >> 1;
	switch ((address - CHIPS_BASE) / CHIP_WINDOW)
	{
	case CHIP_DF88:
		if (reg < 0x200)
			df.write(reg, data, mask);
		break;
	case CHIP_TG88:
		if (reg < 0x200)
			tg.write(reg, data, mask);
		break;
	case CHIP_WS89:
		if (reg < 0x40 && (mask & 0xff))
			ws.write(reg, (uint8_t)data);
		break;
	default:
		if (reg < 8 && (mask & 0xff))
			mde.write(reg, (uint8_t)data);
		break;
	}
}

uint8_t W01r::bus_read8(void *user, uint32_t address)
{
	W01r *b = static_cast<W01r *>(user);
	if (address >= CHIPS_BASE && address < ROM_BASE)
		return (uint8_t)(b->chip_read(address & ~1u) >> (address & 1 ? 8 : 0));
	if (address >= SHARED_BASE && address < SRAM_BASE)
		return address & 1 ? b->card.size ? b->card.read(b->card_address(address)) : 0xff : b->sequencer[(address - SHARED_BASE) >> 1];
	return 0xff;
}

void W01r::bus_write8(void *user, uint32_t address, uint8_t data)
{
	W01r *b = static_cast<W01r *>(user);
	if (address >= CHIPS_BASE && address < ROM_BASE)
		b->chip_write(address & ~1u, (uint16_t)(data << 8 | data), address & 1 ? 0xff00 : 0x00ff);
	else if (address >= SHARED_BASE && address < SRAM_BASE)
	{
		if (address & 1)
			b->card.write(b->card_address(address), data);
		else
			b->sequencer[(address - SHARED_BASE) >> 1] = data;
	}
}

uint16_t W01r::bus_read16(void *user, uint32_t address)
{
	if (address >= CHIPS_BASE && address < ROM_BASE)
		return static_cast<W01r *>(user)->chip_read(address);
	return (uint16_t)(bus_read8(user, address) | bus_read8(user, address + 1) << 8);
}

void W01r::bus_write16(void *user, uint32_t address, uint16_t data)
{
	if (address >= CHIPS_BASE && address < ROM_BASE)
	{
		static_cast<W01r *>(user)->chip_write(address, data, 0xffff);
		return;
	}
	bus_write8(user, address, (uint8_t)data);
	bus_write8(user, address + 1, (uint8_t)(data >> 8));
}

/* ---------------------------------------------------------------- I/O */

uint8_t W01r::io_read(uint16_t port)
{
	switch (port)
	{
	case PORT_PPI + 2 * PPI_A:
		return PA_RACK | (card.size ? PA_CARD | PA_CARD_BATTERY : 0) | (card.size && card.write_protected ? PA_CARD_PROTECTED : 0);
	case PORT_PPI + 2 * PPI_B:
		return ppi_b_;
	case PORT_PPI + 2 * PPI_C:
		return (uint8_t)((ppi_c_ & PC_OUTPUTS) | (pcm_ ? 0 : PC_NO_PCM_CARD));
	case PORT_KSP:
	{
		const uint8_t data = ksp.read(cpu.clock());
		cpu.set_intp(3, ksp.request);
		return data;
	}
	case PORT_LCD_DATA:
		return t6963c.data_read();
	case PORT_LCD_COMMAND:
		return t6963c.status();
	default:
		return 0;
	}
}

void W01r::io_write(uint16_t port, uint8_t data)
{
	switch (port)
	{
	case PORT_PPI + 2 * PPI_B:
		ppi_b_ = data;
		ppi_out();
		break;
	case PORT_PPI + 2 * PPI_C:
		ppi_c_ = data;
		break;
	case PORT_PPI + 2 * PPI_CONTROL:
		if (data & 0x80)
		{
			ppi_b_ = ppi_c_ = 0;
			ppi_out();
		}
		else
		{
			const uint8_t bit = (uint8_t)(1u << ((data >> 1) & 7));
			ppi_c_ = data & 1 ? ppi_c_ | bit : ppi_c_ & ~bit;
		}
		break;
	case PORT_KSP:
		ksp.write(data);
		break;
	case PORT_LCD_DATA:
		t6963c.data_write(data);
		break;
	case PORT_LCD_COMMAND:
		t6963c.command(data);
		break;
	default:
		break;
	}
}

void W01r::ppi_out()
{
	if (!(ppi_b_ & PB_CHIPS_RUN))
	{
		tg.reset();
		df.reset();
	}
	mute.set((ppi_b_ & PB_MUTE) != 0);
	ksp.run((ppi_b_ & PB_KSP_RUN) != 0, cpu.clock());
	cpu.set_intp(3, ksp.request);
}

uint8_t W01r::bus_in8(void *user, uint16_t port) { return static_cast<W01r *>(user)->io_read(port); }
void W01r::bus_out8(void *user, uint16_t port, uint8_t data) { static_cast<W01r *>(user)->io_write(port, data); }

void W01r::bus_tout(void *user, int counter, bool level)
{
	if (counter == 2)
		static_cast<W01r *>(user)->cpu.set_intp(2, level);
}

void W01r::bus_uart_tx(void *user, uint8_t data)
{
	W01r *b = static_cast<W01r *>(user);
	if (b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- the panel */

void W01r::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(ksp.switches.data(), code, down);
}

void W01r::control_set(int number, int value)
{
	if (number != CONTROL_VALUE)
		return;
	value_ = (uint16_t)std::clamp(value, 0, VALUE_MAX);
	ksp.analog[CHANNEL_VALUE] = (uint8_t)(value_ >> 2);
}

int W01r::control_get(int number) const { return number == CONTROL_VALUE ? value_ : -1; }
uint32_t W01r::leds() const { return ksp.lamps; }

/* ---------------------------------------------------------------- the wave ROMs and the cards */

void W01r::map_waves()
{
	for (uint32_t bank = 0; bank < (uint32_t)W01R_BANKS; bank++)
		wave_space_.unmap(bank * W01R_BANK_WORDS);
	for (uint32_t bank = 0; bank < (uint32_t)W01R_BANKS; bank++)
	{
		const bool narrow = bank >= NARROW_BANK && bank < NARROW_BANK + NARROW_BANKS;
		const uint16_t *words = nullptr;
		if (pro_waves_ || bank < NARROW_BANK)
			words = pro_.get() + bank * W01R_BANK_WORDS;
		else if (narrow)
			words = rack_.get() + (bank - NARROW_BANK) * W01R_BANK_WORDS;
		if (words)
			wave_space_.map_memory(bank * W01R_BANK_WORDS, W01R_BANK_WORDS, words, 0);
	}
}

void W01r::update_rom_id()
{
	rom_id_ = base_id_;
	if (pro_waves_)
		rom_id_ = wave_hash_add(rom_id_, "pro", 3);
	if (pcm_)
		rom_id_ = wave_hash_add(rom_id_, &pcm_id_, sizeof(pcm_id_));
}

const char *W01r::set_option_board(bool fitted)
{
	if (fitted == pro_waves_)
		return nullptr;
	if (!has_pro_)
		return "the 01/W Pro's wave ROMs are not there";
	pro_waves_ = fitted;
	map_waves();
	update_rom_id();
	return nullptr;
}

/* a PCM card's 16-bit words, low byte first, up to 16 MB; one smaller than the window repeats through it */
const char *W01r::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	if (kind != SCEMU_SLOT_PCM || slot != 0)
		return "no such socket";
	if (image && (size < 0x40 || size > (size_t)2 * W01R_CARD_BANKS * W01R_BANK_WORDS))
		return "PCM cards are up to 16 MB";
	wave_space_.unmap(CARD_FIRST);
	pcm_.reset();
	pcm_words_ = 0;
	if (image)
	{
		uint32_t words = W01R_BANK_WORDS;
		while (words < size / 2)
			words *= 2;
		pcm_.reset(new (std::nothrow) uint16_t[words]);
		if (!pcm_)
			return "out of memory";
		std::fill_n(pcm_.get(), words, PULLED);
		const uint8_t *bytes = static_cast<const uint8_t *>(image);
		for (size_t n = 0; n < size / 2; n++)
			pcm_[n] = (uint16_t)(bytes[2 * n] | bytes[2 * n + 1] << 8);
		pcm_words_ = words;
		pcm_id_ = wave_hash_add(WAVE_ID_SEED, image, size);
		wave_space_.map_memory(CARD_FIRST, W01R_CARD_BANKS * W01R_BANK_WORDS, static_cast<const void *>(pcm_.get()), words);
	}
	update_rom_id();
	return nullptr;
}

bool W01r::has_board(scemu_slot_kind_t kind, int slot) const { return kind == SCEMU_SLOT_PCM && slot == 0 && pcm_; }

/* ---------------------------------------------------------------- lifetime */

W01r::W01r() : card(CARD_SIZES, 2, "memory cards are 32 or 64 KB")
{
}

static uint32_t pulled(void *user, uint32_t address)
{
	(void)user, (void)address;
	return PULLED;
}

bool W01r::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(1, W01R_SAMPLE_RATE);
	jit_.init(config);
	const bool pro = chips_are(roms, PRO_CHIPS, PRO_CHIP_SIZE);
	const uint32_t full = pro ? W01R_BANKS : NARROW_BANK;
	program_rom.reset(new (std::nothrow) uint8_t[W01R_ROM_SIZE]);
	dram.reset(new (std::nothrow) uint8_t[W01R_DRAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[W01R_SRAM_SIZE]());
	sequencer.reset(new (std::nothrow) uint8_t[W01R_SEQUENCER_SIZE]());
	shapes_.reset(new (std::nothrow) uint16_t[KORG_WS89_TABLE]);
	pro_.reset(new (std::nothrow) uint16_t[full * W01R_BANK_WORDS]);
	rack_.reset(new (std::nothrow) uint16_t[NARROW_BANKS * W01R_BANK_WORDS]);
	if (!program_rom || !dram || !sram || !sequencer || !shapes_ || !pro_ || !rack_)
		return false;
	memcpy(program_rom.get(), roms->program_rom, W01R_ROM_SIZE);

	const auto byte = [roms](int chip, uint32_t n) { return static_cast<const uint8_t *>(roms->wave_chip[chip])[n]; };
	if (pro)
	{
		for (uint32_t bank = 0; bank < full; bank++)
			for (uint32_t n = 0; n < W01R_BANK_WORDS; n++)
				pro_[bank * W01R_BANK_WORDS + n] = (uint16_t)(byte((int)bank, 2 * n) | byte((int)bank, 2 * n + 1) << 8);
		for (uint32_t n = 0; n < NARROW_BANKS * W01R_BANK_WORDS; n++)
			rack_[n] = pro_[NARROW_BANK * W01R_BANK_WORDS + n] | PULLED;
	}
	else
	{
		/* IC47 to IC52: the low bytes of banks 0 and 1, their high bytes, and the high bytes of banks 2 and 3 */
		for (uint32_t bank = 0; bank < NARROW_BANK; bank++)
			for (uint32_t n = 0; n < W01R_BANK_WORDS; n++)
				pro_[bank * W01R_BANK_WORDS + n] = (uint16_t)(byte((int)bank, n) | byte((int)bank + 2, n) << 8);
		for (uint32_t bank = 0; bank < NARROW_BANKS; bank++)
			for (uint32_t n = 0; n < W01R_BANK_WORDS; n++)
				rack_[bank * W01R_BANK_WORDS + n] = (uint16_t)(byte((int)bank + 4, n) << 8 | PULLED);
	}

	const uint8_t *shapes = roms->tone_rom ? static_cast<const uint8_t *>(roms->tone_rom) : ws89_bundle[0].data;
	for (int n = 0; n < KORG_WS89_TABLE; n++)
		shapes_[n] = (uint16_t)(shapes[2 * n] | shapes[2 * n + 1] << 8);
	if (roms->lcd_rom && roms->lcd_rom_size == T6963C_CG_ROM_SIZE)
	{
		cg_rom_.reset(new (std::nothrow) uint8_t[T6963C_CG_ROM_SIZE]);
		if (!cg_rom_)
			return false;
		memcpy(cg_rom_.get(), roms->lcd_rom, T6963C_CG_ROM_SIZE);
	}
	if (roms->factory_ram)
	{
		factory_.reset(new (std::nothrow) uint8_t[W01R_NVRAM_SIZE]);
		if (!factory_)
			return false;
		memcpy(factory_.get(), roms->factory_ram, W01R_NVRAM_SIZE);
	}
	blank_ram_ = true;

	base_id_ = wave_hash_add(WAVE_ID_SEED, roms->program_rom, W01R_ROM_SIZE);
	base_id_ = wave_hash_add(base_id_, pro_.get(), (size_t)2 * NARROW_BANK * W01R_BANK_WORDS);
	base_id_ = wave_hash_add(base_id_, rack_.get(), (size_t)2 * NARROW_BANKS * W01R_BANK_WORDS);
	base_id_ = wave_hash_add(base_id_, shapes, W01R_SHAPES_SIZE);
	has_pro_ = pro;
	update_rom_id();

	V50::Bus bus{};
	bus.read8 = bus_read8;
	bus.write8 = bus_write8;
	bus.read16 = bus_read16;
	bus.write16 = bus_write16;
	bus.in8 = bus_in8;
	bus.out8 = bus_out8;
	bus.tout = bus_tout;
	bus.uart_tx = bus_uart_tx;
	bus.user = this;
	cpu.init(&bus);
	cpu.cpu.map(0x00000, W01R_DRAM_SIZE, dram.get(), true);
	cpu.cpu.map(SRAM_BASE, W01R_SRAM_SIZE, sram.get(), true);
	cpu.cpu.map_rom(ROM_BASE, W01R_ROM_SIZE, program_rom.get());

	wave_space_.init(16, pulled, this);
	map_waves();
	mute.init(MUTE, W01R_SAMPLE_RATE);
	analog_out.init(&analog::korg_out_circuits[analog::KORG_OUT_01RW], &analog_model_);
	ksp.init(W01R_CPU_CLOCK);
	ksp.analog[CHANNEL_BATTERY] = BATTERY_GOOD;
	ksp.analog[CHANNEL_VALUE] = (uint8_t)(value_ >> 2);
	t6963c.init(T6963C_MEMORY_SIZE, 6, W01R_SCREEN_WIDTH / 6, W01R_SCREEN_HEIGHT / 8);
	t6963c.set_cg_rom(cg_rom_.get());
	return mde.init(&jit_);
}

void W01r::power_chips()
{
	tg.init(&wave_space_.bus);
	ws.init(shapes_.get());
	df.init();
	mde.power_on();
}

/* GLOBAL's MIDI filter, EXCL: the factory's setting takes no exclusive messages.  A blank memory is left to the OS,
   which fills it at the first power-on, so whether it is one is asked of its bytes; it is set once that boot is done */
bool W01r::blank() const
{
	return std::all_of(sram.get(), sram.get() + W01R_SRAM_SIZE, [](uint8_t b) { return b == 0; });
}

void W01r::enable_exclusive()
{
	sram[GLOBAL_MIDI_FILTER] |= MIDI_FILTER_EXCLUSIVE;
}

void W01r::reset()
{
	blank_ram_ = blank();
	if (!blank_ram_)
		enable_exclusive();
	defaults_pending_ = blank_ram_;
	memset(dram.get(), 0, W01R_DRAM_SIZE);
	cpu.cpu.cycles = 0;
	cpu.reset();
	power_chips();
	mute.reset();
	analog_out.reset();
	ksp.power_on();
	cpu.set_intp(3, false);
	t6963c.reset();
	ppi_b_ = ppi_c_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	screen_seen_ = 0;
	midi_.reset();
}

/* ---------------------------------------------------------------- the frame */

bool W01r::midi_take(void *user, int port, uint8_t byte)
{
	W01r *b = static_cast<W01r *>(user);
	(void)port;
	if (b->cpu.uart_rx_full())
		return false;
	b->cpu.uart_rx(byte);
	return true;
}

void W01r::run_frame()
{
	midi_.deliver((uint32_t)frame_, midi_take, this);
	const uint64_t until = (frame_ + 1) * W01R_FRAME_CLOCKS;
	while (cpu.clock() < until)
	{
		const uint64_t now = cpu.clock();
		if (now >= ksp.next())
		{
			ksp.poll(now);
			cpu.set_intp(3, ksp.request);
		}
		cpu.run(std::min(until, std::max(ksp.next(), now + 1)));
	}

	tg.run(1);
	ws.run(tg.out, 1);
	df.run(tg.out, 1);
	mde.run(df.buses, 1);
	std::array<int32_t, KORG_MUTE_CHANNELS> words;
	for (int n = 0; n < KORG_MUTE_CHANNELS; n++)
		words[n] = mde.out.word[n][0] * WORD_SCALE;
	if (analog_out.on)
	{
		analog_out.run(words.data(), W01R_SAMPLE_RATE);
		mute.run_phases(analog_out.out, analog::KORG_OUT_PHASES);
	}
	else
		mute.run(words);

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
	if (defaults_pending_ && idle())
	{
		enable_exclusive();
		defaults_pending_ = false;
	}
}

bool W01r::idle() const
{
	return t6963c.display && ksp.lamps && !mute.muted && frame_ - stable_since_ >= (uint64_t)W01R_SAMPLE_RATE * W01R_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the factory state */

bool W01r::factory_reset()
{
	if (!factory_ || !nvram_set(factory_.get(), W01R_NVRAM_SIZE))
		return false;
	reset();
	const uint64_t limit = 20 * (uint64_t)W01R_SAMPLE_RATE;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* ---------------------------------------------------------------- the state */

bool W01r::state_restored(void *user)
{
	W01r *b = static_cast<W01r *>(user);
	const uint64_t ahead = b->cpu.clock() - b->frame_ * W01R_FRAME_CLOCKS;
	if (ahead >= W01R_CPU_CLOCK || !b->card.whole())
		return false;
	b->mute.settle();
	b->blank_ram_ = false;
	b->defaults_pending_ = false;
	return true;
}

void W01r::state_register(StateRegistry *reg)
{
	reg->chunk("BD01");
	reg->var(1, ppi_b_);
	reg->var(2, ppi_c_);
	reg->var(3, value_);
	reg->var(4, frame_);
	reg->var(5, stable_since_);
	reg->var(6, screen_seen_);
	reg->flag(7, mute.muted);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, dram.get(), W01R_DRAM_SIZE);
	reg->block(2, sram.get(), W01R_SRAM_SIZE);
	reg->block(3, sequencer.get(), W01R_SEQUENCER_SIZE);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("TG88");
	tg.state(reg);
	reg->chunk("WS89");
	ws.state(reg);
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

const BoardType W01r::type = { W01r::validate_roms, nullptr, W01r::create };

std::unique_ptr<Board> W01r::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<W01r> b(new (std::nothrow) W01r());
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

uint64_t W01r::frame() const { return frame_; }
uint64_t W01r::rom_id() const { return rom_id_; }
uint32_t W01r::sample_rate() const { return W01R_SAMPLE_RATE; }
int W01r::output_count() const { return 2; }

analog::Stage *W01r::analog() { return &analog_out; }

/* the jacks carry the words inverted */
int32_t W01r::output(int pair, int channel) const
{
	return pair < 0 || pair > 1 ? 0 : -mute.out[2 * pair + (channel & 1)];
}

int W01r::output_phases() const { return analog_out.on ? analog::KORG_OUT_PHASES : 1; }

int32_t W01r::output_at(int pair, int channel, int phase) const
{
	return pair < 0 || pair > 1 ? 0 : -mute.phased[phase][2 * pair + (channel & 1)];
}

MidiQueue *W01r::midi() { return &midi_; }

void W01r::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

scemu_display_kind_t W01r::display_kind() const { return SCEMU_DISPLAY_GRAPHIC; }

bool W01r::bitmap(uint8_t *frame)
{
	t6963c.render(frame, W01R_SCREEN_WIDTH, W01R_SCREEN_HEIGHT);
	return true;
}

uint32_t W01r::bitmap_generation() const { return t6963c.generation; }
core::Size W01r::bitmap_size() const { return { W01R_SCREEN_WIDTH, W01R_SCREEN_HEIGHT }; }
size_t W01r::nvram_size() const { return W01R_NVRAM_SIZE; }

/* the system's 64 KB, then the sequencer's 32 */
size_t W01r::nvram_get(void *buffer, size_t size) const
{
	if (size < W01R_NVRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), W01R_SRAM_SIZE);
	memcpy(static_cast<uint8_t *>(buffer) + W01R_SRAM_SIZE, sequencer.get(), W01R_SEQUENCER_SIZE);
	return W01R_NVRAM_SIZE;
}

bool W01r::nvram_set(const void *buffer, size_t size)
{
	if (size != W01R_NVRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, W01R_SRAM_SIZE);
	memcpy(sequencer.get(), static_cast<const uint8_t *>(buffer) + W01R_SRAM_SIZE, W01R_SEQUENCER_SIZE);
	blank_ram_ = blank();
	if (!blank_ram_)
		enable_exclusive();
	return true;
}

void W01r::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space_.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0xfffff;
		if (a < W01R_DRAM_SIZE)
			buffer[n] = dram[a];
		else if (a >= ROM_BASE)
			buffer[n] = program_rom[a - ROM_BASE];
		else if (a >= SRAM_BASE && a < SRAM_BASE + W01R_SRAM_SIZE)
			buffer[n] = sram[a - SRAM_BASE];
		else
			buffer[n] = bus_read8(this, a);
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_01RW[] = { { "OUTPUT 1/L 2/R", "out", true, false }, { "OUTPUT 3 4", "out34", true, false } };

const scemu_jack_t OUT_JACKS_01RW[] = {
	{ "OUTPUT 1/L", "out-1", 0, 0, -1 },
	{ "OUTPUT 2/R", "out-2", 0, 1, -1 },
	{ "OUTPUT 3", "out-3", 1, 0, -1 },
	{ "OUTPUT 4", "out-4", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 38, { SCEMU_MODEL("01rw", "01R/W", "01/W"), .emulated = true, .headless = false,
		  .sockets = { .pcm_card = true, .data_card = true, .data_card_kind = "SRC-512", .option_board = "01/W Pro wave ROMs", .option_board_out = true },
		  SCEMU_PAIRS(OUT_01RW, 2), SCEMU_OUT_JACKS(OUT_JACKS_01RW), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .maker = "Korg" },
	  &W01r::type, 38, 0, W01R_CARD_SIZE, true, false, false },
};

}

extern const Models w01r_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
