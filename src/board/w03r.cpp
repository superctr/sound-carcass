#include <algorithm>
#include <cstring>
#include <new>
#include "board/w03r.h"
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

constexpr uint32_t SRAM1_BASE = 0x00000u;
constexpr uint32_t CARD_BASE = 0x08000u;
constexpr uint32_t SRAM2_BASE = 0x10000u;
constexpr uint32_t TG88_BASE = 0x20000u;
constexpr uint32_t DF88_BASE = 0x21000u;
constexpr uint32_t CHIP_SIZE = 0x400u;
constexpr uint32_t MDE_BASE = 0x22000u;
constexpr uint32_t MDE_SIZE = 0x8u;
constexpr uint32_t ROM_BASE = 0x80000u;

/* port 0: the display's E, R/W and RS, the M66312's latch, data and clock (data and clock also select key columns, as
   P06 does), the card's write protect; port 1: the card's window, the mute */
constexpr uint8_t P0_E = 0x01;
constexpr uint8_t P0_RW = 0x02;
constexpr uint8_t P0_RS = 0x04;
constexpr uint8_t P0_LATCH = 0x08;
constexpr uint8_t P0_DATA = 0x10;
constexpr uint8_t P0_CLOCK = 0x20;
constexpr uint8_t P0_CARD_PROTECTED = 0x80;
constexpr uint8_t P1_UNMUTE = 0x40;
/* port T: the battery's comparator, the card's battery and presence, no PCM card; the keys on its upper half */
constexpr uint8_t PT_BATTERY = 0x01;
constexpr uint8_t PT_CARD_BATTERY = 0x02;
constexpr uint8_t PT_CARD = 0x04;
constexpr uint8_t PT_NO_PCM_CARD = 0x08;
constexpr double BATTERY_VOLTS = 3.0;
constexpr double VTH_VOLTS = 5.0;

/* the wave ROMs as the ROM set lists them: 2B9 (IC1), 2B8 (IC2), 3B0 (IC3), 3B1 (IC6), 3B2 (IC7) */
enum { IC1_2B9, IC2_2B8, IC3_3B0, IC6_3B1, IC7_3B2 };
constexpr uint16_t PULLED = 0xffffu;         /* the wave bus with nothing on it, D14-D0 pulled up and EWD15 with D14 */
constexpr uint32_t CARD_FIRST = 8 * W03R_BANK_WORDS;

/* GLOBAL's MIDI filter, EXCL: the factory's setting refuses exclusive messages; its bytes in the SRAM, for the OS whose
   program ROM has this hash (17, 13): the one the OS tests, and the stored one it copies there at each mode change */
constexpr uint8_t MIDI_FILTER_EXCLUSIVE = 0x10;
static const struct { uint64_t os; uint32_t filter, stored; } MIDI_FILTERS[] = {
	{ 0xfc07ded2f42f7924ull, 0x33d6, 0x380e },
	{ 0x592006b5867d6378ull, 0x33d6, 0x380e },
};

constexpr int32_t WORD_SCALE = 16;           /* the converter's 20 bits in a word of 24 */

/* 470K and 0.047 uF at the gates, -12 V and +5 V; 4.7 uF into 100K || 10K, and 10 uF into 100K || 11K behind.
   The service manual's diagram has 4.7 uF into 100K || 100K || 10K (39 ms) and 10 uF into 100K || (1K + 10K || 57K)
   at outputs 1 and 2 (87 ms), and into 100K and the load at 3 and 4 */
constexpr KorgMute::Circuit MUTE = { 470e3 * 0.047e-6, -12.0, 5.0, 3.6, 100e3 * 10e3 / 110e3 * 4.7e-6, 100e3 * 11e3 / 111e3 * 10e-6 };

static const uint32_t CARD_SIZES[] = { W03R_CARD_SIZE, 2 * W03R_CARD_SIZE, 4 * W03R_CARD_SIZE };

/* the keys by the column P04, P05 or P06 low selects (0 to 2) and the PT line they pull low (4 to 7) */
static const struct { scemu_button_t button; uint8_t column, line; } KEYS[] =
{
	{ SCEMU_BUTTON_EDIT, 0, 6 }, { SCEMU_BUTTON_COMBI, 0, 7 },
	{ SCEMU_BUTTON_DEC, 1, 4 }, { SCEMU_BUTTON_DEC_10, 1, 5 }, { SCEMU_BUTTON_PAGE_DOWN, 1, 6 }, { SCEMU_BUTTON_GLOBAL, 1, 7 },
	{ SCEMU_BUTTON_INC, 2, 4 }, { SCEMU_BUTTON_INC_10, 2, 5 }, { SCEMU_BUTTON_PAGE_UP, 2, 6 }, { SCEMU_BUTTON_PROG, 2, 7 },
};
constexpr int KEY_COUNT = (int)(sizeof(KEYS) / sizeof(KEYS[0]));

const char *W03r::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != W03R_ROM_SIZE)
		return "program ROM must be 256 KB";
	if (roms->wave_chip_count != W03R_WAVE_CHIPS)
		return "wave ROM must be the five chips of 1 MB";
	for (int n = 0; n < W03R_WAVE_CHIPS; n++)
		if (!roms->wave_chip[n] || roms->wave_chip_size[n] != W03R_WAVE_CHIP_SIZE)
			return "wave ROM must be the five chips of 1 MB";
	return nullptr;
}

/* ---------------------------------------------------------------- the memory bus */

uint32_t W03r::card_address(uint32_t address) const
{
	const uint32_t window = (p1_ >> 4) & 3;
	return window * W03R_CARD_SIZE + (address - CARD_BASE);
}

/* the sound chips' 16-bit registers a byte an address, the high byte at the even one */
uint8_t W03r::bus_read8(void *user, uint32_t address)
{
	W03r *b = static_cast<W03r *>(user);
	if (address >= CARD_BASE && address < CARD_BASE + W03R_CARD_SIZE)
	{
		const uint32_t at = b->card_address(address);
		return at < b->card.size ? b->card.read(at) : 0xff;
	}
	if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		return (uint8_t)(b->tg.read((address - TG88_BASE) >> 1) >> (address & 1 ? 0 : 8));
	if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		return (uint8_t)(b->df.read((address - DF88_BASE) >> 1) >> (address & 1 ? 0 : 8));
	return 0xff;
}

void W03r::bus_write8(void *user, uint32_t address, uint8_t data)
{
	W03r *b = static_cast<W03r *>(user);
	const uint16_t word = (uint16_t)(data << 8 | data), mask = address & 1 ? 0x00ff : 0xff00;
	if (address >= CARD_BASE && address < CARD_BASE + W03R_CARD_SIZE)
	{
		const uint32_t at = b->card_address(address);
		if (at < b->card.size)
			b->card.write(at, data);
	}
	else if (address >= TG88_BASE && address < TG88_BASE + CHIP_SIZE)
		b->tg.write((address - TG88_BASE) >> 1, word, mask);
	else if (address >= DF88_BASE && address < DF88_BASE + CHIP_SIZE)
		b->df.write((address - DF88_BASE) >> 1, word, mask);
	else if (address >= MDE_BASE && address < MDE_BASE + MDE_SIZE)
		b->mde.write(address - MDE_BASE, data);
}

/* ---------------------------------------------------------------- the panel */

void W03r::lcd_catch_up()
{
	const uint64_t now = cpu.clock();
	const uint64_t ns = (now - lcd_clock_) * (1000000000u / W03R_CPU_CLOCK);
	hd44780.advance((uint32_t)std::min<uint64_t>(ns, UINT32_MAX));
	lcd_clock_ = now;
}

/* the display takes a write as E falls; the M66312 shifts its data in as its clock rises, and its outputs take the
   register as the latch line rises */
void W03r::port_written(int port, uint8_t pins)
{
	if (port == 0)
	{
		const uint8_t rise = pins & ~p0_, fall = p0_ & ~pins;
		if ((fall & P0_E) && !(p0_ & P0_RW))
		{
			lcd_catch_up();
			if (p0_ & P0_RS)
				hd44780.data(p2_);
			else
				hd44780.command(p2_);
		}
		if (rise & P0_CLOCK)
			shift_ = (shift_ << 1 | ((pins & P0_DATA) ? 1u : 0u)) & 0xffffffu;
		if (rise & P0_LATCH)
			lamps_ = shift_;
		p0_ = pins;
	}
	else if (port == 1)
	{
		p1_ = pins;
		mute.set(!(pins & P1_UNMUTE));
	}
	else
		p2_ = pins;
}

uint8_t W03r::keys_read() const
{
	const uint16_t down = keys_ | held_;
	uint8_t lines = 0xf0;
	for (int n = 0; n < KEY_COUNT; n++)
		if ((down >> n & 1) && !(p0_ >> (4 + KEYS[n].column) & 1))
			lines &= (uint8_t)~(1u << KEYS[n].line);
	return lines;
}

uint8_t W03r::pt_read(unsigned vref) const
{
	const double threshold = VTH_VOLTS * vref / 16;
	uint8_t pt = keys_read();
	if (BATTERY_VOLTS > threshold)
		pt |= PT_BATTERY;
	if (card.size)
		pt |= PT_CARD | (BATTERY_VOLTS > threshold ? PT_CARD_BATTERY : 0);
	else
		pt |= PT_CARD_BATTERY;
	if (!pcm_)
		pt |= PT_NO_PCM_CARD;
	return pt;
}

uint8_t W03r::bus_read_port(void *user, int port)
{
	W03r *b = static_cast<W03r *>(user);
	switch (port)
	{
	case 0: return (uint8_t)((b->p0_ & ~P0_CARD_PROTECTED) | (b->card.size && !b->card.write_protected ? 0 : P0_CARD_PROTECTED));
	case 1: return b->p1_;
	default:
		if (!(b->p0_ & P0_E) || !(b->p0_ & P0_RW))
			return b->p2_;
		b->lcd_catch_up();
		return b->p0_ & P0_RS ? b->hd44780.read_data() : b->hd44780.read_status();
	}
}

void W03r::bus_write_port(void *user, int port, uint8_t latch, uint8_t outputs)
{
	static_cast<W03r *>(user)->port_written(port, (uint8_t)((latch & outputs) | ~outputs));
}

uint8_t W03r::bus_read_pt(void *user, unsigned vref) { return static_cast<const W03r *>(user)->pt_read(vref); }

void W03r::bus_uart_tx(void *user, int channel, uint8_t data)
{
	W03r *b = static_cast<W03r *>(user);
	if (channel == 0 && b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

/* a key let go sooner than this after it went down stays down so long: the program reads the keys between its own work */
constexpr uint64_t KEY_HOLD = W03R_SAMPLE_RATE / 8;

void W03r::button(scemu_button_t button, bool down)
{
	for (int n = 0; n < KEY_COUNT; n++)
		if (KEYS[n].button == button)
		{
			const uint16_t bit = (uint16_t)(1u << n);
			if (down)
			{
				keys_ |= bit;
				letting_go_ &= (uint16_t)~bit;
				down_at_[n] = frame_;
			}
			else if (frame_ - down_at_[n] < KEY_HOLD)
				letting_go_ |= bit;
			else
				keys_ &= (uint16_t)~bit;
		}
}

/* the M66312's 24 outputs: bit 0 COMBI, then EDIT, PROG, GLOBAL, INT and PAGE-; bits 8 to 23 the MIDI module's dots */
uint32_t W03r::leds() const { return lamps_; }

/* ---------------------------------------------------------------- the PCM card */

/* a PCM card's 16-bit words, low byte first, up to 16 MB, from the TG88's bank 8; one smaller than the window repeats */
const char *W03r::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	if (kind != SCEMU_SLOT_PCM || slot != 0)
		return "no such socket";
	if (image && (size < 0x40 || size > (size_t)2 * W03R_CARD_BANKS * W03R_BANK_WORDS))
		return "PCM cards are up to 16 MB";
	wave_space_.unmap(CARD_FIRST);
	pcm_.reset();
	if (image)
	{
		uint32_t words = W03R_BANK_WORDS;
		while (words < size / 2)
			words *= 2;
		pcm_.reset(new (std::nothrow) uint16_t[words]);
		if (!pcm_)
			return "out of memory";
		std::fill_n(pcm_.get(), words, PULLED);
		const uint8_t *bytes = static_cast<const uint8_t *>(image);
		for (size_t n = 0; n < size / 2; n++)
			pcm_[n] = (uint16_t)(bytes[2 * n] | bytes[2 * n + 1] << 8);
		pcm_id_ = wave_hash_add(WAVE_ID_SEED, image, size);
		wave_space_.map_memory(CARD_FIRST, W03R_CARD_BANKS * W03R_BANK_WORDS, static_cast<const void *>(pcm_.get()), words);
	}
	rom_id_ = pcm_ ? wave_hash_add(base_id_, &pcm_id_, sizeof(pcm_id_)) : base_id_;
	return nullptr;
}

bool W03r::has_board(scemu_slot_kind_t kind, int slot) const { return kind == SCEMU_SLOT_PCM && slot == 0 && pcm_; }

/* ---------------------------------------------------------------- lifetime */

W03r::W03r() : card(CARD_SIZES, 3, "memory cards are 32, 64 or 128 KB")
{
}

static uint32_t pulled(void *user, uint32_t address)
{
	(void)user, (void)address;
	return PULLED;
}

bool W03r::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(1, W03R_SAMPLE_RATE);
	jit_.init(config);
	program_rom.reset(new (std::nothrow) uint8_t[W03R_ROM_SIZE]);
	sram.reset(new (std::nothrow) uint8_t[W03R_NVRAM_SIZE]());
	banks_.reset(new (std::nothrow) uint16_t[W03R_BANKS * W03R_BANK_WORDS]);
	if (!program_rom || !sram || !banks_)
		return false;
	memcpy(program_rom.get(), roms->program_rom, W03R_ROM_SIZE);

	/* bank 0 16 bits: IC3 the high byte, IC7 the low one with its O1 on no pin; banks 1 and 2 12 bits: IC2 and IC1 the
	   high bytes, IC6's high and low nibbles, D3-D0 pulled up; EWD15 tied to D14, which the host reads as bit 0 */
	const auto chip = [roms](int n) { return static_cast<const uint8_t *>(roms->wave_chip[n]); };
	for (uint32_t n = 0; n < W03R_BANK_WORDS; n++)
	{
		const uint16_t w0 = (uint16_t)(chip(IC3_3B0)[n] << 8 | (chip(IC7_3B2)[n] & 0xfe));
		const uint16_t w1 = (uint16_t)(chip(IC2_2B8)[n] << 8 | (chip(IC6_3B1)[n] & 0xf0) | 0x0e);
		const uint16_t w2 = (uint16_t)(chip(IC1_2B9)[n] << 8 | (chip(IC6_3B1)[n] & 0x0f) << 4 | 0x0e);
		banks_[n] = (uint16_t)(w0 | w0 >> 15);
		banks_[W03R_BANK_WORDS + n] = (uint16_t)(w1 | w1 >> 15);
		banks_[2 * W03R_BANK_WORDS + n] = (uint16_t)(w2 | w2 >> 15);
	}
	blank_ram_ = true;

	base_id_ = wave_hash_add(WAVE_ID_SEED, roms->program_rom, W03R_ROM_SIZE);
	for (const auto &f : MIDI_FILTERS)
		if (f.os == base_id_)
		{
			midi_filter_ = f.filter;
			midi_filter_stored_ = f.stored;
		}
	for (int n = 0; n < W03R_WAVE_CHIPS; n++)
		base_id_ = wave_hash_add(base_id_, roms->wave_chip[n], W03R_WAVE_CHIP_SIZE);
	rom_id_ = base_id_;

	V25::Bus bus{};
	bus.read8 = bus_read8;
	bus.write8 = bus_write8;
	bus.read_port = bus_read_port;
	bus.write_port = bus_write_port;
	bus.read_pt = bus_read_pt;
	bus.uart_tx = bus_uart_tx;
	bus.user = this;
	cpu.init(&bus);
	cpu.cpu.map(SRAM1_BASE, W03R_SRAM_SIZE, sram.get(), true);
	cpu.cpu.map(SRAM2_BASE, W03R_SRAM_SIZE, sram.get() + W03R_SRAM_SIZE, true);
	cpu.cpu.map_rom(ROM_BASE, W03R_ROM_SIZE, program_rom.get());
	cpu.cpu.map_rom(ROM_BASE + W03R_ROM_SIZE, W03R_ROM_SIZE, program_rom.get());

	wave_space_.init(16, pulled, this);
	for (uint32_t bank = 0; bank < (uint32_t)W03R_BANKS; bank++)
		wave_space_.map_memory(bank * W03R_BANK_WORDS, W03R_BANK_WORDS, static_cast<const void *>(banks_.get() + bank * W03R_BANK_WORDS), 0);
	mute.init(MUTE, W03R_SAMPLE_RATE);
	analog_out.init(&analog::korg_out_circuits[analog::KORG_OUT_03RW], &analog_model_);
	hd44780.init();
	return mde.init(&jit_);
}

void W03r::power_chips()
{
	tg.init(&wave_space_.bus);
	df.init();
	mde.power_on();
}

bool W03r::blank() const
{
	return std::all_of(sram.get(), sram.get() + W03R_NVRAM_SIZE, [](uint8_t b) { return b == 0; });
}

/* exclusive messages taken, for an editor, over a memory the OS has filled */
void W03r::enable_exclusive()
{
	if (midi_filter_)
	{
		sram[midi_filter_] |= MIDI_FILTER_EXCLUSIVE;
		sram[midi_filter_stored_] |= MIDI_FILTER_EXCLUSIVE;
	}
}

void W03r::reset()
{
	blank_ram_ = blank();
	if (!blank_ram_)
		enable_exclusive();
	defaults_pending_ = blank_ram_;
	cpu.cpu.cycles = 0;
	cpu.reset();
	cpu.set_p1(0x0f);
	power_chips();
	mute.reset();
	analog_out.reset();
	hd44780.reset();
	lcd_clock_ = 0;
	p0_ = p1_ = p2_ = 0xff;
	mute.set(true);
	shift_ = lamps_ = 0;
	keys_ = held_ = letting_go_ = 0;
	down_at_ = {};
	restore_ = Restore::none;
	restore_at_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	lcd_seen_ = {};
	midi_.reset();
}

/* ---------------------------------------------------------------- the frame */

bool W03r::midi_take(void *user, int port, uint8_t byte)
{
	W03r *b = static_cast<W03r *>(user);
	(void)port;
	if (b->cpu.uart_rx_full(0))
		return false;
	b->cpu.uart_rx(0, byte);
	return true;
}

void W03r::run_frame()
{
	midi_.deliver((uint32_t)frame_, midi_take, this);
	cpu.run((frame_ + 1) * W03R_FRAME_CLOCKS);

	tg.run(1);
	df.run(tg.out, 1);
	mde.run(df.buses, 1);
	std::array<int32_t, KORG_MUTE_CHANNELS> words;
	for (int n = 0; n < KORG_MUTE_CHANNELS; n++)
		words[n] = mde.out.word[n][0] * WORD_SCALE;
	if (analog_out.on)
	{
		analog_out.run(words.data(), W03R_SAMPLE_RATE);
		mute.run_phases(analog_out.out, analog::KORG_OUT_PHASES);
	}
	else
		mute.run(words);

	if (!hd44780.out.display_on || mute.muted)
		stable_since_ = frame_;
	/* the play pages blink the bank and number at the first line's start: the rest of the display is watched */
	if ((frame_ & 1023) == 0 && memcmp(lcd_seen_.data() + 3, hd44780.out.ddram + 3, sizeof(lcd_seen_) - 3) != 0)
	{
		memcpy(lcd_seen_.data(), hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
	}
	frame_++;
	for (int n = 0; letting_go_ && n < KEY_COUNT; n++)
		if ((letting_go_ >> n & 1) && frame_ - down_at_[n] >= KEY_HOLD)
		{
			keys_ &= (uint16_t)~(1u << n);
			letting_go_ &= (uint16_t)~(1u << n);
		}
	if (restore_ != Restore::none && restore_ != Restore::done)
		restore_step();
	if (defaults_pending_ && idle())
	{
		enable_exclusive();
		defaults_pending_ = false;
	}
}

/* the display lit, still and past the logo, and the outputs open, for a second */
bool W03r::idle() const
{
	return (restore_ == Restore::none || restore_ == Restore::done) && !lcd_shows(&hd44780.out, "KORG")
		&& frame_ - stable_since_ >= (uint64_t)W03R_SAMPLE_RATE * W03R_SETTLE_SECONDS;
}

/* The factory sounds come back at the end of the test mode: +1 and -1 held at power-on
   start it without its first checks; T0 asks for each key in turn by name on the second line (any key first), then +1
   for each MIDI channel's dot, and the tests after it each go on with +1; the last restores the sounds and starts the
   program again, its logo the end.  The keys go down for a press time and up for as long, each after the last. */
constexpr uint64_t RESTORE_PRESS = W03R_SAMPLE_RATE / 16;
constexpr uint64_t RESTORE_LIMIT = 90ull * W03R_SAMPLE_RATE;

static int key_index(scemu_button_t button)
{
	for (int n = 0; n < KEY_COUNT; n++)
		if (KEYS[n].button == button)
			return n;
	return 0;
}

void W03r::restore_step()
{
	char line1[41], line2[41];
	lcd_text(&hd44780.out, line1, line2);
	if (frame_ > RESTORE_LIMIT)
	{
		held_ = 0;
		restore_ = Restore::done;
		return;
	}
	if (restore_ == Restore::tests)
	{
		held_ = (uint16_t)(1u << key_index(SCEMU_BUTTON_INC) | 1u << key_index(SCEMU_BUTTON_DEC));
		if (strncmp(line1, "T0:SW/LED", 9) == 0)
		{
			held_ = 0;
			restore_ = Restore::keys;
			restore_at_ = frame_ + RESTORE_PRESS;
		}
		return;
	}
	if (frame_ < restore_at_)
		return;
	restore_at_ = frame_ + RESTORE_PRESS;
	if (held_)
	{
		held_ = 0;
		return;
	}
	if (strstr(line1, "KORG"))
	{
		restore_ = Restore::done;
		return;
	}
	static const struct { const char *name; scemu_button_t button; } ASKED[] = {
		{ "COMBI", SCEMU_BUTTON_COMBI }, { "EDIT", SCEMU_BUTTON_EDIT }, { "PROG", SCEMU_BUTTON_PROG },
		{ "GLOBAL", SCEMU_BUTTON_GLOBAL }, { "PAGE+", SCEMU_BUTTON_PAGE_UP }, { "PAGE-", SCEMU_BUTTON_PAGE_DOWN },
		{ "+10", SCEMU_BUTTON_INC_10 }, { "-10", SCEMU_BUTTON_DEC_10 }, { "+1", SCEMU_BUTTON_INC }, { "-1", SCEMU_BUTTON_DEC },
	};
	const char *asked = line2 + strspn(line2, " ");
	const size_t length = strcspn(asked, " ");
	scemu_button_t key = SCEMU_BUTTON_INC;
	const bool t0 = strncmp(line1, "T0:", 3) == 0;
	if (t0 && length == 0)
		key = SCEMU_BUTTON_COMBI;
	for (const auto &k : ASKED)
		if (t0 && length == strlen(k.name) && strncmp(asked, k.name, length) == 0)
			key = k.button;
	held_ = (uint16_t)(1u << key_index(key));
}

/* ---------------------------------------------------------------- the factory state */

/* the memory cleared, then the test mode run to its end, which puts the factory sounds back */
bool W03r::factory_reset()
{
	std::fill_n(sram.get(), W03R_NVRAM_SIZE, 0);
	reset();
	restore_ = Restore::tests;
	defaults_pending_ = true;
	do
		run_frame();
	while (!idle() && frame_ < RESTORE_LIMIT + 10ull * W03R_SAMPLE_RATE);
	blank_ram_ = false;
	return idle() && !blank();
}

/* ---------------------------------------------------------------- the state */

bool W03r::state_restored(void *user)
{
	W03r *b = static_cast<W03r *>(user);
	const uint64_t ahead = b->cpu.clock() - b->frame_ * W03R_FRAME_CLOCKS;
	if (ahead >= W03R_CPU_CLOCK || !b->card.whole() || b->lcd_clock_ > b->cpu.clock())
		return false;
	b->mute.settle();
	b->blank_ram_ = false;
	b->defaults_pending_ = false;
	return true;
}

void W03r::state_register(StateRegistry *reg)
{
	reg->chunk("BD03");
	reg->var(1, p0_);
	reg->var(2, p1_);
	reg->var(3, p2_);
	reg->var(4, shift_);
	reg->var(5, lamps_);
	reg->var(6, keys_);
	reg->var(7, held_);
	reg->var(8, lcd_clock_);
	reg->var(9, frame_);
	reg->var(10, stable_since_);
	reg->array(11, lcd_seen_);
	reg->flag(12, mute.muted);
	reg->var(13, restore_);
	reg->var(14, restore_at_);
	reg->var(16, letting_go_);
	reg->array(17, down_at_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, sram.get(), W03R_NVRAM_SIZE);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("TG88");
	tg.state(reg);
	reg->chunk("DF88");
	df.state(reg);
	reg->chunk("MDE ");
	mde.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType W03r::type = { W03r::validate_roms, nullptr, W03r::create };

std::unique_ptr<Board> W03r::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<W03r> b(new (std::nothrow) W03r());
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

uint64_t W03r::frame() const { return frame_; }
uint64_t W03r::rom_id() const { return rom_id_; }
uint32_t W03r::sample_rate() const { return W03R_SAMPLE_RATE; }
int W03r::output_count() const { return 2; }

analog::Stage *W03r::analog() { return &analog_out; }

/* the jacks carry the words inverted */
int32_t W03r::output(int pair, int channel) const
{
	return pair < 0 || pair > 1 ? 0 : -mute.out[2 * pair + (channel & 1)];
}

int W03r::output_phases() const { return analog_out.on ? analog::KORG_OUT_PHASES : 1; }

int32_t W03r::output_at(int pair, int channel, int phase) const
{
	return pair < 0 || pair > 1 ? 0 : -mute.phased[phase][2 * pair + (channel & 1)];
}

MidiQueue *W03r::midi() { return &midi_; }

void W03r::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

const scemu_lcd_t *W03r::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void W03r::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t W03r::display_kind() const { return SCEMU_DISPLAY_CHARACTER; }
size_t W03r::nvram_size() const { return W03R_NVRAM_SIZE; }

/* the SRAM at 00000, then the one at 10000 */
size_t W03r::nvram_get(void *buffer, size_t size) const
{
	if (size < W03R_NVRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), W03R_NVRAM_SIZE);
	return W03R_NVRAM_SIZE;
}

bool W03r::nvram_set(const void *buffer, size_t size)
{
	if (size != W03R_NVRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, W03R_NVRAM_SIZE);
	if (!blank())
		enable_exclusive();
	return true;
}

void W03r::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space_.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0xfffff;
		if (a < W03R_SRAM_SIZE)
			buffer[n] = sram[a];
		else if (a >= SRAM2_BASE && a < SRAM2_BASE + W03R_SRAM_SIZE)
			buffer[n] = sram[W03R_SRAM_SIZE + a - SRAM2_BASE];
		else if (a >= ROM_BASE)
			buffer[n] = program_rom[(a - ROM_BASE) & (W03R_ROM_SIZE - 1)];
		else if (a >= CARD_BASE && a < CARD_BASE + W03R_CARD_SIZE)
		{
			const uint32_t at = card_address(a);
			buffer[n] = at < card.size ? card.read(at) : 0xff;
		}
		else
			buffer[n] = 0xff;
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_03RW[] = { { "OUTPUT 1/L 2/R", "out", true, false }, { "OUTPUT 3 4", "out34", true, false } };

const scemu_jack_t OUT_JACKS_03RW[] = {
	{ "OUTPUT 1/L", "out-1", 0, 0, -1 },
	{ "OUTPUT 2/R", "out-2", 0, 1, -1 },
	{ "OUTPUT 3", "out-3", 1, 0, -1 },
	{ "OUTPUT 4", "out-4", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 38, { SCEMU_MODEL("03rw", "03R/W", "01/W"), .emulated = true, .headless = false,
		  .sockets = { .pcm_card = true, .data_card = true, .data_card_kind = "MCR-03" },
		  SCEMU_PAIRS(OUT_03RW, 2), SCEMU_OUT_JACKS(OUT_JACKS_03RW), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .maker = "Korg" },
	  &W03r::type, 49, 0, W03R_CARD_SIZE, true, false, false },
};

}

extern const Models w03r_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
