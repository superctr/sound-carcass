#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "scemu/scemu_internal.h"
#include "board/xv3080.h"
#include "board/model.h"
#include "board/board_shared.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include "periph/tc160g22af.h"

namespace scemu::board
{

/* PREVIEW and the encoder's push on the gate array's port 1, active low */
constexpr uint8_t GA_PREVIEW = 0x01;
constexpr uint8_t GA_VALUE = 0x02;
constexpr uint32_t XV_SYSTEM_TX_EDIT = 0x21u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Xv3080::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != XV3080_BOOT_ROM_SIZE)
		return "mask ROM must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != XV3080_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	return WAVE_SET_XV.check(roms);
}

/* ---------------------------------------------------------------- the gate array */

/* the LCD on the gate array's display bus, instruction at 0x38 and data at 0x39 */
void Xv3080::ga_write(uint32_t reg, uint8_t data)
{
	ga.write(&cpu, reg, data);
	if (reg == TC160G22AF_LP_HIGH)
		hd44780.command(data);
	else if (reg == TC160G22AF_LP_LOW)
		hd44780.data(data);
}

/* ---------------------------------------------------------------- the chips' wiring */

void Xv3080::master_irq(void *user, bool state)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	b->cpu.set_irq(SH2_IRQ1, state);
}

void Xv3080::slave_irq(void *user, bool state)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	b->cpu.set_irq(SH2_IRQ2, state);
}

int32_t Xv3080::master_link_in(void *user, int strobe)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	return b->slave.port_a_word(strobe);
}

int32_t Xv3080::slave_link_in(void *user, int strobe)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	return b->master.port_a_word(strobe);
}

/* ---------------------------------------------------------------- the SH-2's bus */

constexpr int CARD_LINES = 0x3a;
constexpr int CARD_IN = 0x01;
constexpr int CARD_WRITABLE = 0x02;
constexpr int CARD_READY = 0x04;
constexpr int CARD_ALE = 0x01;
constexpr int CARD_CLE = 0x02;
constexpr int CARD_NOT_WP = 0x04;
constexpr int CARD_CE = 0x08;

enum { DEV_NONE, DEV_XP0, DEV_XP1, DEV_GA, DEV_SRAM, DEV_RAM, DEV_CARD_LATCH, DEV_CARD };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x00800000 && address < 0x00c00000)
	{
		*offset = address & (XV3080_SRAM_SIZE - 1);
		return DEV_SRAM;
	}
	if (address >= 0x00200000 && address < 0x00280000)
	{
		*offset = address & 0x3fff;
		return DEV_XP0;
	}
	if (address >= 0x00280000 && address < 0x00300000)
	{
		*offset = address & 0x3fff;
		return DEV_XP1;
	}
	if (address >= 0x006c0000 && address < 0x006c1000)
	{
		*offset = address & 0xff;
		return DEV_GA;
	}
	if (address == 0x00600000)
		return DEV_CARD_LATCH;
	if (address == 0x00640000)
		return DEV_CARD;
	if (address >= 0x00600000 && address < 0x00680000)
	{
		*offset = address - 0x00400000;
		return DEV_RAM;
	}
	return DEV_NONE;
}

uint8_t Xv3080::card_lines() const
{
	uint8_t lines = 0xf8;
	if (card.present && cpu.cycles >= card_back_)
		lines |= CARD_IN | (card.protected_ ? 0 : CARD_WRITABLE) | (cpu.cycles < card_busy_until_ ? 0 : CARD_READY);
	return lines;
}

void Xv3080::card_write(uint8_t data)
{
	const uint8_t latch = card_latch_;
	if (!(latch & CARD_CE))
		return;
	if (latch & CARD_CLE)
		card_busy_until_ = std::max(card_busy_until_, cpu.cycles + (uint64_t)card.command(data, (latch & CARD_NOT_WP) != 0) * (XV3080_SH2_CLOCK / 1000000u));
	else if (latch & CARD_ALE)
		card.address(data);
	else
		card.write(data);
}

uint8_t Xv3080::bus_read8(void *user, uint32_t address)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return b->sram[offset];
	case DEV_RAM:  return b->ram[offset];
	case DEV_CARD_LATCH: return b->card_latch_;
	case DEV_CARD: return (b->card_latch_ & CARD_CE) ? b->card.read((b->card_latch_ & CARD_NOT_WP) != 0) : 0xff;
	case DEV_GA:   return offset == CARD_LINES ? b->card_lines() : b->ga.read(&b->cpu, offset);
	case DEV_XP0:
	{
		const uint16_t word = b->master.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_XP1:
	{
		const uint16_t word = b->slave.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	default:       return 0;
	}
}

uint16_t Xv3080::bus_read16(void *user, uint32_t address)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return (b->sram[offset] << 8) | b->sram[offset + 1];
	case DEV_XP0:  return b->master.read(offset >> 1, 0xffff);
	case DEV_XP1:  return b->slave.read(offset >> 1, 0xffff);
	case DEV_NONE: return 0;
	default:       return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
	}
}

void Xv3080::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data;
		b->cpu.jit_written(0x00800000 + offset, 1);
		break;
	case DEV_RAM:  b->ram[offset] = data; break;
	case DEV_CARD_LATCH: b->card_latch_ = data; break;
	case DEV_CARD: b->card_write(data); break;
	case DEV_GA:   b->ga_write(offset, data); break;
	case DEV_XP0:  b->master.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); break;
	case DEV_XP1:  b->slave.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); break;
	default:       break;
	}
}

void Xv3080::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data >> 8;
		b->sram[offset + 1] = data;
		b->cpu.jit_written(0x00800000 + offset, 2);
		break;
	case DEV_XP0:  b->master.write(offset >> 1, data, 0xffff); break;
	case DEV_XP1:  b->slave.write(offset >> 1, data, 0xffff); break;
	case DEV_NONE: break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

static uint16_t bus_read_port(void *user, int port)
{
	(void)user;
	return port == SH2_PORT_E ? 0xc000 : 0xffff;
}

static uint32_t bus_read_port32(void *user, int port)
{
	(void)user;
	(void)port;
	return 0xffffffffu;
}

static uint16_t bus_read_adc(void *user, int channel)
{
	(void)user;
	(void)channel;
	return 0x266;
}

void Xv3080::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the wave boards */

void Xv3080::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS; n++)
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
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < XV3080_SRX_SLOTS ? SCEMU_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *Xv3080::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool srx = kind == SCEMU_SLOT_SRX;
	const size_t base = srx ? XV3080_SRX_BASE + (size_t)slot * XV3080_SRX_SIZE : XV3080_SRJV80_BASE + (size_t)slot * XV3080_SRJV80_SIZE;
	const size_t window = srx ? XV3080_SRX_SIZE : XV3080_SRJV80_SIZE;
	if (image)
	{
		if (srx ? size != XV3080_SRX_SIZE : (size < 0x200000 || size > XV3080_SRJV80_SIZE || (size & 0x7ffff)))
			return srx ? "SRX boards are 32 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	wave_space.unmap(base);
	board_present_[index] = image != nullptr;
	board_id_[index] = 0;
	if (image)
	{
		if (srx)
			wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRX);
		else
			wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRJV80);
		wave_space.map_memory(base, window, wave.get() + base, size, false);
		board_id_[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Xv3080::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int index = slot_index(kind, slot);
	return index >= 0 && board_present_[index];
}

/* ---------------------------------------------------------------- the firmware's mistakes mended */

/* SCEMU_FIX_TIMER_RELINK: version 1.11's routine that starts a software timer, at 0xE1AC40, linked the timer last on
 * the list whether or not it stood there already.  In its place, the same in fewer bytes but for that: one on the
 * list (its next not itself) is left where it is, its ticks 0, or 1 where it is the one the list is running (the
 * list's +16), so that the run keeps it rather than taking it off; the pool words at 0xE1AD74-0xE1AD80 are the
 * routine's own. */
constexpr uint32_t TIMER_START_AT = 0x11ac40u;

static const uint8_t timer_start_v111[76] =
{
	0x4f, 0x22, 0x00, 0x02, 0x93, 0x96, 0x7f, 0xf4, 0x1f, 0x42, 0x40, 0x09, 0x1f, 0x51, 0x40, 0x09,
	0xc9, 0x0f, 0x2f, 0x01, 0x00, 0x02, 0x20, 0x39, 0xcb, 0x70, 0x40, 0x0e, 0x55, 0xf2, 0xb1, 0x50,
	0x54, 0xf1, 0xe0, 0x00, 0x52, 0xf1, 0x03, 0x02, 0x81, 0x24, 0x60, 0xf1, 0x92, 0x82, 0x60, 0x0d,
	0xc9, 0x0f, 0x40, 0x08, 0x40, 0x08, 0x23, 0x29, 0x20, 0x3b, 0x40, 0x0e, 0xd4, 0x3f, 0xd3, 0x40,
	0x43, 0x0b, 0xe5, 0x02, 0x7f, 0x0c, 0x4f, 0x26, 0x00, 0x0b, 0x00, 0x09,
};

static const uint16_t timer_start_fixed[38] =
{
	0x0302,         /* stc sr,r3: the level as it was */
	0x9197,         /* mov.w @(0xe1ad74),r1 */
	0x6033, 0x2019, /* mov r3,r0; and r1,r0 */
	0xcb70, 0x400e, /* or #0x70,r0; ldc r0,sr: level 7 */
	0x5051, 0x3500, /* mov.l @(4,r5),r0; cmp/eq r0,r5: off the list */
	0x8b06,         /* bf on */
	0x6642, 0x2562, /* mov.l @r4,r6; mov.l r6,@r5: linked last */
	0x1541, 0x2452,
	0x1651,
	0xa003, 0xe000, /* bra ticks; mov #0,r0 */
	0x5044, 0x3500, /* on: mov.l @(16,r4),r0; cmp/eq r0,r5 */
	0x0029,         /* movt r0 */
	0x8154,         /* ticks: mov.w r0,@(8,r5) */
	0x430e,         /* ldc r3,sr */
	0xd444, 0xd344, /* the task's block and the post, from the pool */
	0x432b, 0xe502, /* jmp @r3; mov #2,r5 */
	0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009,
};

uint32_t Xv3080::fixes_known(const void *rom, size_t size)
{
	uint32_t known = 0;
	if (size == XV3080_PROGRAM_ROM_SIZE && !memcmp(static_cast<const uint8_t *>(rom) + TIMER_START_AT, timer_start_v111, sizeof(timer_start_v111)))
		known |= SCEMU_FIX_TIMER_RELINK;
	return known;
}

void Xv3080::apply_fixes(uint32_t wanted)
{
	fixes_ = wanted & fixes_known(program_rom.get(), XV3080_PROGRAM_ROM_SIZE);
	if (fixes_ & SCEMU_FIX_TIMER_RELINK)
		for (size_t n = 0; n < sizeof(timer_start_fixed) / sizeof(timer_start_fixed[0]); n++)
		{
			program_rom[TIMER_START_AT + 2 * n] = timer_start_fixed[n] >> 8;
			program_rom[TIMER_START_AT + 2 * n + 1] = timer_start_fixed[n];
		}
}

/* ---------------------------------------------------------------- lifetime */

bool Xv3080::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_XV3080], &analog_model_);
	midi_.init(&cpu, XV3080_MIDI_PORTS, XV3080_SAMPLE_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_XV, roms))
		return false;
	const uint8_t *set = waves.data;
	id = wave_hash_add(id, set, XV3080_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	boot_rom.reset(new (std::nothrow) uint8_t[XV3080_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[XV3080_PROGRAM_ROM_SIZE]);
	wave.reset(new (std::nothrow) uint8_t[XV3080_WAVE_SPACE_SIZE]());
	ram.reset(new (std::nothrow) uint8_t[XV3080_RAM_SIZE]());
	dram.reset(new (std::nothrow) uint8_t[XV3080_DRAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[XV3080_SRAM_SIZE]());
	if (wave)
		memcpy(wave.get(), set, XV3080_WAVE_ROM_SIZE);
	if (!boot_rom || !program_rom || !wave || !ram || !dram || !sram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, XV3080_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, XV3080_PROGRAM_ROM_SIZE);
	apply_fixes(config->fixes);

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	ga.irq = SH2_IRQ0;
	ga.lcd_bus = true;
	ga.pulled_low = 0;
	ga.port_in = { 0xff, 0xff };
	cpu.set_model(SH2_MODEL_SH7042A);
	const Sh2::BusExt ext = { bus_read_port32, nullptr, nullptr, nullptr, nullptr, nullptr };
	cpu.set_bus_ext(&ext);
	cpu.map(0x00000000, XV3080_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(0x00400000, 0x200000, ram.get(), true);
	cpu.map(0x00680000, 0x40000, ram.get() + 0x280000, true);
	cpu.map(0x006c1000, 0x13f000, ram.get() + 0x2c1000, true);
	cpu.map(0x00800000, XV3080_SRAM_SIZE, sram.get(), true);
	cpu.map(0x00d00000, XV3080_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.map(0x01000000, XV3080_DRAM_SIZE, dram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xp::Link master_link = { master_irq, nullptr, master_link_in, nullptr, this };
	Xp::Link slave_link = { slave_irq, nullptr, slave_link_in, nullptr, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, XV3080_WAVE_ROM_SIZE, wave.get(), 0, false);
	if (!master.init(&master_link, &jit_, &wave_space.bus))
		return false;
	if (!slave.init(&slave_link, &jit_, &wave_space.bus))
		return false;
	master.state_strobes = XP_STROBES;
	slave.state_strobes = XP_STROBES;
	hd44780.init();
	return true;
}

void Xv3080::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_quarters_ = 0;
	display_cycles_ = XV3080_DISPLAY_REQUEST_CYCLES;
	frame_ = 0;
	stable_since_ = 0;
	damaged_ = false;
	std::ranges::fill(lcd_seen_, 0);
	midi_.queue.reset();
	card_latch_ = 0;
	card.reset();
	card_back_ = 0;
	card_busy_until_ = 0;
	master.reset();
	slave.reset();
	hd44780.reset();
	ga.reset(&cpu);
	cpu.reset();
}

/* ---------------------------------------------------------------- the frame */

void Xv3080::run_frame()
{
	const uint32_t rate = master.frame_rate;
	const uint32_t taken = midi_.taken;
	midi_.deliver(frame_, rate);
	if (midi_.taken != taken)
		ga.midi_in();
	hd44780.advance(1000000000u / rate);

	cycle_quarters_ += xp_per_frame(XV3080_CYCLE_QUARTERS_PER_FRAME, rate);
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
		if ((int64_t)display_cycles_ <= taken)
		{
			cpu.set_dreq(0, true);
			cpu.set_dreq(0, false);
			display_cycles_ += XV3080_DISPLAY_REQUEST_CYCLES;
		}
		display_cycles_ -= taken;
	}
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;

	ga.frame(&cpu, rate);
	master.run_frame();
	slave.run_frame();

	if (memcmp(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_)) != 0)
	{
		memcpy(lcd_seen_, hd44780.out.ddram, sizeof(lcd_seen_));
		stable_since_ = frame_;
		if (lcd_shows(&hd44780.out, "Memory Damaged"))
			damaged_ = true;
	}
	if (analog_out.on)
	{
		int32_t words[6];
		for (int n = 0; n < 6; n++)
			words[n] = master.output(n);
		analog_out.run(words, master.frame_rate);
	}
	frame_++;
}

bool Xv3080::idle() const
{
	return hd44780.out.display_on && frame_ - stable_since_ >= (uint64_t)master.frame_rate * XV3080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_EXP, 0x00 }, { SCEMU_BUTTON_PRESET, 0x01 }, { SCEMU_BUTTON_CARD, 0x02 }, { SCEMU_BUTTON_USER, 0x03 },
	{ SCEMU_BUTTON_GM, 0x04 }, { SCEMU_BUTTON_RHYTHM, 0x05 }, { SCEMU_BUTTON_PATCH, 0x06 }, { SCEMU_BUTTON_PERFORM, 0x07 },
	{ SCEMU_BUTTON_PART_1, 0x0f }, { SCEMU_BUTTON_PART_2, 0x0e }, { SCEMU_BUTTON_PART_3, 0x0d }, { SCEMU_BUTTON_PART_4, 0x0c },
	{ SCEMU_BUTTON_PART_5, 0x0b }, { SCEMU_BUTTON_PART_6, 0x0a }, { SCEMU_BUTTON_PART_7, 0x09 }, { SCEMU_BUTTON_PART_8, 0x08 },
	{ SCEMU_BUTTON_EXIT, 0x10 }, { SCEMU_BUTTON_PALETTE, 0x11 }, { SCEMU_BUTTON_SYSTEM, 0x16 }, { SCEMU_BUTTON_UTILITY, 0x17 },
	{ SCEMU_BUTTON_PART_SELECT, 0x18 }, { SCEMU_BUTTON_MIDI_MESSAGE, 0x19 }, { SCEMU_BUTTON_DEC, 0x1a },
	{ SCEMU_BUTTON_CURSOR_UP, 0x1b }, { SCEMU_BUTTON_CURSOR_RIGHT, 0x1c }, { SCEMU_BUTTON_INC, 0x1d },
	{ SCEMU_BUTTON_PATCH_FINDER, 0x1f }, { SCEMU_BUTTON_CURSOR_LEFT, 0x22 }, { SCEMU_BUTTON_CURSOR_DOWN, 0x23 },
	{ SCEMU_BUTTON_EFFECTS_ON_OFF, 0x24 }, { SCEMU_BUTTON_UNDO, 0x25 }, { SCEMU_BUTTON_ENTER, 0x26 }, { SCEMU_BUTTON_SHIFT, 0x27 },
	{ SCEMU_BUTTON_TVA, 0x28 }, { SCEMU_BUTTON_TVF, 0x29 }, { SCEMU_BUTTON_PITCH, 0x2a }, { SCEMU_BUTTON_LFO, 0x2b },
	{ SCEMU_BUTTON_WAVE, 0x2c }, { SCEMU_BUTTON_CONTROL, 0x2d }, { SCEMU_BUTTON_EFFECTS, 0x2e }, { SCEMU_BUTTON_COMMON, 0x2f },
	{ SCEMU_BUTTON_F1, 0x2f }, { SCEMU_BUTTON_F2, 0x2e }, { SCEMU_BUTTON_F3, 0x2d }, { SCEMU_BUTTON_F4, 0x2c },
	{ SCEMU_BUTTON_F5, 0x2b }, { SCEMU_BUTTON_F6, 0x2a }, { SCEMU_BUTTON_F7, 0x29 }, { SCEMU_BUTTON_F8, 0x28 },
};

void Xv3080::button(scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_VALUE)
	{
		const uint8_t mask = button == SCEMU_BUTTON_PREVIEW ? GA_PREVIEW : GA_VALUE;
		ga.port_in[1] = down ? (uint8_t)(ga.port_in[1] & ~mask) : (uint8_t)(ga.port_in[1] | mask);
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		ga.set_key(code, down);
}

void Xv3080::dial(int steps)
{
	ga.dial += steps;
}

uint32_t Xv3080::leds() const
{
	return (uint32_t)ga.led_row(0) | ((uint32_t)ga.led_row(1) << 8) | ((uint32_t)ga.led_row(2) << 16)
		| ((uint32_t)ga.led_row(3) << 24);
}

/* ---------------------------------------------------------------- factory initialization from the panel */

bool Xv3080::factory_reset()
{
	PanelScript panel(*this);
	panel.tap(SCEMU_BUTTON_UTILITY);
	if (!panel.wait_for("WRITE", 3) || !lcd_shows(&hd44780.out, "COPY"))
		return false;
	for (int n = 0; n < 5; n++)
		panel.tap(SCEMU_BUTTON_CURSOR_RIGHT);
	if (!panel.wait_for("FACTORY", 3))
		return false;
	for (int n = 0; n < 3; n++)
		panel.tap(SCEMU_BUTTON_CURSOR_RIGHT);
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("[ENTER]", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("Protect", 3) && !panel.wait_for("PROTECT", 3))
		return false;
	panel.tap(SCEMU_BUTTON_DEC);
	if (!panel.wait_for("OFF", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("[ENTER]", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	if (!panel.wait_for("Sure", 3))
		return false;
	panel.tap(SCEMU_BUTTON_ENTER);
	const uint64_t limit = frame_ + 60 * (uint64_t)master.frame_rate;
	do
		run_frame();
	while (!(idle() && lcd_shows(&hd44780.out, "PLAY")) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	damaged_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Xv3080::type = { Xv3080::validate_roms, Xv3080::fixes_known, Xv3080::create };

std::unique_ptr<Board> Xv3080::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Xv3080> b(new (std::nothrow) Xv3080());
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

uint64_t Xv3080::frame() const
{
	return frame_;
}
uint64_t Xv3080::rom_id() const
{
	return rom_id_;
}
uint32_t Xv3080::fixes() const
{
	return fixes_;
}
uint32_t Xv3080::sample_rate() const
{
	return master.frame_rate;
}
int Xv3080::output_count() const
{
	return XV3080_OUTPUTS;
}

int32_t Xv3080::output(int pair, int channel) const
{
	return analog_out.on ? analog_out.out[pair * 2 + channel] : master.output(pair * 2 + channel);
}

analog::Stage *Xv3080::analog()
{
	return &analog_out;
}

/* a card put in where one was: out for a second first, so the firmware mounts the new one */
const char *Xv3080::card_insert(const Media *media, const void *image, size_t size, bool write_protected)
{
	const bool was = card.present;
	const char *why = media ? card.insert(media, write_protected) : card.insert_copy(image, size, write_protected);
	if (!why && was)
		card_back_ = cpu.cycles + XV3080_SH2_CLOCK;
	return why;
}

const char *Xv3080::set_data_card(const void *image, size_t size, bool write_protected)
{
	return card_insert(nullptr, image, size, write_protected);
}

void Xv3080::set_data_card_protect(bool write_protected)
{
	card.protected_ = card.present && (write_protected || !card.media.writable());
}

bool Xv3080::has_data_card() const
{
	return card.present;
}
bool Xv3080::data_card_protected() const
{
	return card.protected_;
}

uint32_t Xv3080::data_card_writes() const
{
	return card.writes;
}

size_t Xv3080::data_card_get(void *buffer, size_t size) const
{
	return card.get(buffer, size);
}

const char *Xv3080::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	(void)drive;
	return card_insert(kind == SCEMU_MEDIUM_NONE ? nullptr : media, nullptr, 0, false);
}

scemu_medium_kind_t Xv3080::medium(int drive) const
{
	(void)drive;
	return card.present ? SCEMU_MEDIUM_SMARTMEDIA : SCEMU_MEDIUM_NONE;
}

MidiQueue *Xv3080::midi()
{
	return &midi_.queue;
}

void Xv3080::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Xv3080::lcd()
{
	lcd_view_ = hd44780.out;
	return &lcd_view_;
}

void Xv3080::lcd_ack()
{
	hd44780.out.changed = false;
}
scemu_display_kind_t Xv3080::display_kind() const
{
	return SCEMU_DISPLAY_CHARACTER;
}
bool Xv3080::memory_damaged() const
{
	return damaged_;
}
size_t Xv3080::nvram_size() const
{
	return XV3080_SRAM_SIZE;
}

size_t Xv3080::nvram_get(void *buffer, size_t size) const
{
	if (size < XV3080_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), XV3080_SRAM_SIZE);
	return XV3080_SRAM_SIZE;
}

bool Xv3080::nvram_set(const void *buffer, size_t size)
{
	if (size != XV3080_SRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, XV3080_SRAM_SIZE);
	cpu.jit_written(0x00800000, XV3080_SRAM_SIZE);
	return true;
}

int Xv3080::unit_setting(const char *key) const
{
	return !strcmp(key, "tx_edit") ? (sram[XV_SYSTEM_TX_EDIT] & 0x80) != 0 : -1;
}

const char *Xv3080::set_unit_setting(const char *key, int value)
{
	if (strcmp(key, "tx_edit"))
		return "the machine keeps no such setting";
	if (value < 0 || value > 1)
		return "the value is out of the setting's range";
	sram[XV_SYSTEM_TX_EDIT] = (uint8_t)(value ? sram[XV_SYSTEM_TX_EDIT] | 0x80 : sram[XV_SYSTEM_TX_EDIT] & ~0x80);
	cpu.jit_written(0x00800000 + XV_SYSTEM_TX_EDIT, 1);
	return nullptr;
}

/* ---------------------------------------------------------------- the state */

bool Xv3080::state_restored(void *user)
{
	Xv3080 *b = static_cast<Xv3080 *>(user);
	b->cpu.jit_flush();
	memcpy(b->lcd_seen_, b->hd44780.out.ddram, sizeof(b->lcd_seen_));
	return true;
}

/* a state holds no card: loaded, the slot is empty for a second, so the firmware mounts the card in it now */
void Xv3080::card_back_put(StateWriter *w, void *user)
{
	(void)w;
	(void)user;
}

void Xv3080::card_back_get(StateReader *r, void *user)
{
	(void)r;
	Xv3080 *b = static_cast<Xv3080 *>(user);
	b->card_back_ = b->cpu.cycles + XV3080_SH2_CLOCK;
	b->card_busy_until_ = 0;
}

void Xv3080::state_register(StateRegistry *reg)
{
	reg->chunk("BRD3");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_quarters_);
	reg->var(3, display_cycles_);
	reg->var(4, frame_);
	reg->var(5, stable_since_);
	reg->flag(6, damaged_);

	reg->chunk("SH2 ");
	cpu.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), XV3080_RAM_SIZE);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), XV3080_DRAM_SIZE);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), XV3080_SRAM_SIZE);

	reg->chunk("XP1 ");
	master.state(reg);

	reg->chunk("XP2 ");
	slave.state(reg);

	reg->chunk("TGA ");
	ga.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("SMC ");
	card.state(reg);

	reg->chunk("CARD");
	reg->custom(1, card_back_put, card_back_get, this);
	reg->var(2, card_latch_);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

void Xv3080::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_PROGRAM)
		scemu_peek_cpu(&cpu, address, buffer, count);
	else
		wave_space.peek(address, buffer, count, width);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_XV[] = { { "OUTPUT A (MIX)", "a", true, false }, { "OUTPUT B", "b", true, false }, { "OUTPUT C", "c", true, false }, { "OUTPUT D", "d", true, false } };

/* OUTPUT A's jacks cross-wired through their contacts, the others' crossed out */
const scemu_jack_t OUT_JACKS_XV3080[] = {
	{ "A L (MONO)", "out-a-l", 0, 0, 1, 0.50019 },
	{ "A R", "out-a-r", 0, 1, 0, 0.50019 },
	{ "B L", "out-b-l", 1, 0, -1 },
	{ "B R", "out-b-r", 1, 1, -1 },
	{ "C L", "out-c-l", 2, 0, -1 },
	{ "C R", "out-c-r", 2, 1, -1 }
};

const Model MODELS[] = {
	{ 18, { SCEMU_MODEL("xv3080", "XV-3080", "XV"), .emulated = true, .headless = false,
		  .sockets = { SCEMU_SRJV80_SLOTS, XV3080_SRX_SLOTS, false, true, "SmartMedia" }, SCEMU_PAIRS(OUT_XV, 3), SCEMU_OUT_JACKS(OUT_JACKS_XV3080), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE),
		  SCEMU_ANALOG(analog::standard_variants), .fixes = SCEMU_FIX_TIMER_RELINK },
	  &Xv3080::type, 0, 32, 0, false, false, false },
};

}

extern const Models xv3080_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
