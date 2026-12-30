#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "board/sc8850.h"
#include "board/board_shared.h"
#include "board/matrix.h"
#include "scemu/scemu_internal.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr int GA_SOURCE_UIPC_TX = 2;
constexpr int GA_SOURCE_UIPC_RX = 3;
/* a closed switch pulls its column low, but for the two in column 7 */
constexpr uint8_t GA_PULLED_LOW = 0x7f;

constexpr int PE_MUTE_RELEASE = 0x2000;
constexpr int PA_EVENT = 0x0100;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Sc8850::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != SC8850_BOOT_ROM_SIZE)
		return "boot ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != SC8850_PROGRAM_ROM_SIZE)
		return "program flash must be 1 MB";
	if (!roms->tone_rom || roms->tone_rom_size != SC8850_TONE_ROM_SIZE)
		return "tone flash must be 2 MB";
	return WAVE_SET_SC8850.check(roms);
}

/* ---------------------------------------------------------------- the USB controller's mailboxes */

void Sc8850::uipc_rx_event(void *user)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->ga.raise(&b->cpu, GA_SOURCE_UIPC_RX);
}

void Sc8850::uipc_tx_event(void *user)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->ga.raise(&b->cpu, GA_SOURCE_UIPC_TX);
}

void Sc8850::uipc_midi_out(void *user, int port, const uint8_t *bytes, size_t count)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->midi_.send(port, bytes, count);
}

scemu_computer_switch_t Sc8850::uipc_computer_switch(void *user)
{
	return static_cast<Sc8850 *>(user)->computer_switch_;
}

/* ---------------------------------------------------------------- the chips' wiring */

void Sc8850::master_irq(void *user, bool state)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->cpu.set_irq(SH2_IRQ1, state);
}

void Sc8850::slave_irq(void *user, bool state)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->cpu.set_irq(SH2_IRQ0, state);
}

int32_t Sc8850::master_link_in(void *user, int strobe)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	return b->slave.port_a_word(strobe);
}

int32_t Sc8850::slave_link_in(void *user, int strobe)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	return b->master.port_a_word(strobe);
}

void Sc8850::slave_port_out(void *user, int port, int32_t word)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if ((port >> 1) != XP_PORT_C)
		return;
	b->lsp.serial_write(port & 1, word);
	if (port & 1)
		b->lsp.run_sample();
}

int32_t Sc8850::slave_port_b_in(void *user, int group)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	return -(b->lsp.serial_read(group & 1) >> 8);
}

/* ---------------------------------------------------------------- the SH-2's bus */

enum { DEV_NONE, DEV_DRAM, DEV_GLCD, DEV_UIPC0, DEV_UIPC1, DEV_LSP, DEV_GA, DEV_SLAVE, DEV_MASTER, DEV_PROGRAM_FLASH, DEV_TONE_FLASH };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address & 0x01000000)
	{
		*offset = address & (SC8850_DRAM_SIZE - 1);
		return DEV_DRAM;
	}
	switch ((address >> 22) & 3)
	{
	case 0:
		if ((address & 0xffffff) < SC8850_BOOT_ROM_SIZE)
			return DEV_NONE;
		*offset = address & (SC8850_PROGRAM_ROM_SIZE - 1);
		return DEV_PROGRAM_FLASH;
	case 3:
		*offset = address & (SC8850_TONE_ROM_SIZE - 1);
		return DEV_TONE_FLASH;
	case 1:
		switch ((address >> 18) & 0xf)
		{
		case 0x4: *offset = address & 1; return DEV_GLCD;
		case 0x5: *offset = address & 1; return DEV_UIPC0;
		case 0x6: *offset = address & 1; return DEV_UIPC1;
		case 0x7: *offset = address & 0xf; return DEV_LSP;
		case 0xb: *offset = address & 0xff; return DEV_GA;
		default: return DEV_NONE;
		}
	case 2:
		*offset = address & 0x3fff;
		if ((address & 0xffc000) == 0x00a00000)
			return DEV_SLAVE;
		if ((address & 0xffc000) == 0x00a80000)
			return DEV_MASTER;
		return DEV_NONE;
	default:
		return DEV_NONE;
	}
}

uint8_t Sc8850::bus_read8(void *user, uint32_t address)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:  return b->dram[offset];
	case DEV_GLCD:  return b->glcd.read(offset);
	case DEV_UIPC0: return b->uipc.read(0, offset);
	case DEV_UIPC1: return b->uipc.read(1, offset);
	case DEV_LSP:   return b->lsp.read(offset);
	case DEV_GA:    return b->ga.read(&b->cpu, offset);
	case DEV_SLAVE:
	{
		const uint16_t word = b->slave.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_MASTER:
	{
		const uint16_t word = b->master.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_PROGRAM_FLASH:
	{
		const uint16_t word = b->program_flash.read(offset);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_TONE_FLASH:
	{
		const uint16_t word = b->tone_flash.read(offset);
		return (address & 1) ? word : word >> 8;
	}
	default:        return 0;
	}
}

uint16_t Sc8850::bus_read16(void *user, uint32_t address)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:   return (b->dram[offset] << 8) | b->dram[offset + 1];
	case DEV_SLAVE:  return b->slave.read(offset >> 1, 0xffff);
	case DEV_MASTER: return b->master.read(offset >> 1, 0xffff);
	case DEV_PROGRAM_FLASH: return b->program_flash.read(offset);
	case DEV_TONE_FLASH:    return b->tone_flash.read(offset);
	case DEV_NONE:   return 0;
	default:         return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
	}
}

void Sc8850::flash_bus_write(Flash *f, uint32_t offset, uint16_t data)
{
	f->write(offset, data);
	if (cpu.bypass(f->data, !f->in_array()))
		cpu.jit_remap();
	if (f->erased)
	{
		f->erased = false;
		code_flush_pending_ = true;
	}
}

void Sc8850::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = data;
		b->cpu.jit_written(0x01000000 + offset, 1);
		break;
	case DEV_GLCD:   b->glcd.write(offset, data); break;
	case DEV_LSP:    b->lsp.write(offset, data); b->tg_written_ = b->frame_; break;
	case DEV_UIPC0:  b->uipc.write(0, offset, data); break;
	case DEV_UIPC1:  b->uipc.write(1, offset, data); break;
	case DEV_GA:     b->ga.write(&b->cpu, offset, data); break;
	case DEV_SLAVE:  b->slave.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); b->tg_written_ = b->frame_; break;
	case DEV_MASTER: b->master.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); b->tg_written_ = b->frame_; break;
	case DEV_PROGRAM_FLASH: b->flash_bus_write(&b->program_flash, offset, data); break;
	case DEV_TONE_FLASH:    b->flash_bus_write(&b->tone_flash, offset, data); break;
	default: break;
	}
}

void Sc8850::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = data >> 8;
		b->dram[offset + 1] = data;
		b->cpu.jit_written(0x01000000 + offset, 2);
		break;
	case DEV_SLAVE:
		b->slave.write(offset >> 1, data, 0xffff);
		b->tg_written_ = b->frame_;
		break;
	case DEV_MASTER:
		b->master.write(offset >> 1, data, 0xffff);
		b->tg_written_ = b->frame_;
		break;
	case DEV_PROGRAM_FLASH:
		b->flash_bus_write(&b->program_flash, offset, data);
		break;
	case DEV_TONE_FLASH:
		b->flash_bus_write(&b->tone_flash, offset, data);
		break;
	case DEV_NONE:
		break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

uint16_t Sc8850::bus_read_port(void *user, int port)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if (port == SH2_PORT_A)
		return b->ga.presented ? 0x0000 : PA_EVENT;
	return 0;
}

void Sc8850::bus_write_port(void *user, int port, uint16_t data, uint16_t ior)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if (port == SH2_PORT_E && (ior & PE_MUTE_RELEASE))
		b->mute_ = !(data & PE_MUTE_RELEASE);
}

uint16_t Sc8850::bus_read_adc(void *user, int channel)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if (channel != 0)
		return 0;
	switch (b->computer_switch_)
	{
	case SCEMU_COMPUTER_PC1: return 0x180;
	case SCEMU_COMPUTER_PC2: return 0x280;
	case SCEMU_COMPUTER_MAC: return 0x3ff;
	default:                 return 0x000;
	}
}

void Sc8850::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(SC_MIDI_IN_A, &byte, 1);
}

/* ---------------------------------------------------------------- lifetime */

bool Sc8850::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_SC8850], &analog_model_);
	midi_.init(&cpu, SC8850_MIDI_PORTS, SC8850_SAMPLE_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, roms->tone_rom, roms->tone_rom_size);

	boot_rom.reset(new (std::nothrow) uint8_t[SC8850_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[SC8850_PROGRAM_ROM_SIZE]);
	tone_rom.reset(new (std::nothrow) uint8_t[SC8850_TONE_ROM_SIZE]);
	dram.reset(new (std::nothrow) uint8_t[SC8850_DRAM_SIZE]());
	if (!boot_rom || !program_rom || !tone_rom || !dram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, SC8850_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, SC8850_PROGRAM_ROM_SIZE);
	memcpy(tone_rom.get(), roms->tone_rom, SC8850_TONE_ROM_SIZE);
	program_flash.init(program_rom.get(), SC8850_PROGRAM_ROM_SIZE, SC8850_PROGRAM_FLASH_DEVICE);
	tone_flash.init(tone_rom.get(), SC8850_TONE_ROM_SIZE, SC8850_TONE_FLASH_DEVICE);

	if (!wave_.take(&WAVE_SET_SC8850, roms))
		return false;
	rom_id_ = wave_hash_add(id, wave_.data, wave_.size);

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	ga.irq = SH2_IRQ2;
	ga.lcd_bus = false;
	ga.pulled_low = GA_PULLED_LOW;
	ga.port_in = { 0xff, 0xff };
	cpu.map(0x00000000, SC8850_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(0x00200000, SC8850_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.map(0x00d00000, SC8850_TONE_ROM_SIZE, tone_rom.get(), false);
	cpu.map(0x01000000, SC8850_DRAM_SIZE, dram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xp::Link master_link = { master_irq, nullptr, master_link_in, nullptr, this };
	Xp::Link slave_link = { slave_irq, slave_port_out, slave_link_in, slave_port_b_in, this };
	wave_space.init(8, space_pulled_up, this);
	wave_map_selects(&wave_space, wave_.data, wave_.size, 0x400000);
	if (!master.init(&master_link, &jit_, &wave_space.bus))
		return false;
	if (!slave.init(&slave_link, &jit_, &wave_space.bus))
		return false;
	if (!lsp.init(&jit_))
		return false;
	glcd.init();
	Uipc::Link uipc_link = { uipc_rx_event, uipc_tx_event, uipc_midi_out, uipc_computer_switch, this };
	uipc.init(&uipc_link, false);
	return true;
}

void Sc8850::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	mute_ = true;
	frame_ = 0;
	tg_written_ = 0;
	code_flush_pending_ = false;
	uipc.reset();
	midi_.queue.reset();
	master.reset();
	slave.reset();
	lsp.reset();
	glcd.reset();
	program_flash.reset();
	tone_flash.reset();
	cpu.bypass(nullptr, false);
	cpu.jit_remap();
	ga.reset(&cpu);
	cpu.reset();
}

/* ---------------------------------------------------------------- the frame */

bool Sc8850::midi_take(void *user, int port, uint8_t byte)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	if (b->uipc.host)
		return b->uipc.offer(port, byte);
	if (port >= 2)
		return true;
	return b->midi_.receive(port, byte);
}

void Sc8850::deliver_midi()
{
	midi_.queue.unpaced = uipc.host;
	midi_.queue.deliver(frame_, midi_take, this);
}

void Sc8850::run_frame()
{
	const uint32_t rate = master.frame_rate;
	midi_.queue.set_rate(rate);
	deliver_midi();

	const int cycles = xp_per_frame(SC8850_SH2_CYCLES_PER_FRAME, rate) - cpu_overshoot_;
	const int ran = cpu.run(cycles);
	if (code_flush_pending_)
	{
		code_flush_pending_ = false;
		cpu.jit_flush();
	}
	cpu_overshoot_ = ran > cycles ? (uint32_t)(ran - cycles) : 0;

	ga.frame(&cpu, rate);
	if (uipc.waiting())
		ga.raise(&cpu, GA_SOURCE_UIPC_RX);
	uipc.frame();
	master.run_frame();
	slave.run_frame();
	glcd.frame();
	if (analog_out.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = master.output(2 + n);
		analog_out.run(words, master.frame_rate);
	}
	frame_++;
	if (glcd.out.changed)
	{
		glcd.out.changed = false;
		generation_++;
	}
}

bool Sc8850::idle() const
{
	return !mute_ && frame_ - tg_written_ >= SC8850_IDLE_FRAMES;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_MAP, matrix_key(0, 0) }, { SCEMU_BUTTON_F4, matrix_key(0, 1) },
	{ SCEMU_BUTTON_F3, matrix_key(0, 2) },
	{ SCEMU_BUTTON_F2, matrix_key(0, 3) }, { SCEMU_BUTTON_F1, matrix_key(0, 4) },
	{ SCEMU_BUTTON_VALUE, matrix_key(0, 7) },
	{ SCEMU_BUTTON_EDIT, matrix_key(1, 0) }, { SCEMU_BUTTON_DRUM, matrix_key(1, 1) },
	{ SCEMU_BUTTON_EFFECTS, matrix_key(1, 2) },
	{ SCEMU_BUTTON_SHIFT, matrix_key(1, 3) }, { SCEMU_BUTTON_PREVIEW, matrix_key(1, 7) },
	{ SCEMU_BUTTON_PART_LEFT, matrix_key(2, 0) }, { SCEMU_BUTTON_CURSOR_DOWN, matrix_key(2, 1) },
	{ SCEMU_BUTTON_EXIT, matrix_key(2, 2) },
	{ SCEMU_BUTTON_SOLO, matrix_key(2, 3) },
	{ SCEMU_BUTTON_PART_RIGHT, matrix_key(3, 0) }, { SCEMU_BUTTON_CURSOR_UP, matrix_key(3, 1) },
	{ SCEMU_BUTTON_ENTER, matrix_key(3, 2) },
	{ SCEMU_BUTTON_MUTE, matrix_key(3, 3) }, { SCEMU_BUTTON_DEC, matrix_key(3, 4) },
	{ SCEMU_BUTTON_INC, matrix_key(3, 5) },
};

void Sc8850::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), sc_button(button));
	if (code >= 0)
		ga.set_key(code, down);
}

void Sc8850::dial(int steps)
{
	ga.dial += steps;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sc8850::type = { Sc8850::validate_roms, nullptr, Sc8850::create };

std::unique_ptr<Board> Sc8850::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc8850> b(new (std::nothrow) Sc8850());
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

uint64_t Sc8850::frame() const
{
	return frame_;
}
uint64_t Sc8850::rom_id() const
{
	return rom_id_;
}
uint32_t Sc8850::sample_rate() const
{
	return master.frame_rate;
}
int Sc8850::output_count() const
{
	return 2;
}

/* the master's two DACs: SDOC carries OUTPUT 1 as words 2 and 3, SDOD OUTPUT 2 as 4 and 5 */
int32_t Sc8850::output(int pair, int channel) const
{
	if (mute_)
		return 0;
	return analog_out.on ? analog_out.out[pair * 2 + channel] : master.output(2 + pair * 2 + channel);
}

analog::Stage *Sc8850::analog()
{
	return &analog_out;
}

MidiQueue *Sc8850::midi()
{
	return &midi_.queue;
}
void Sc8850::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}
void Sc8850::set_computer_switch(scemu_computer_switch_t sw)
{
	computer_switch_ = sw;
}
/* the five lamps on the gate array's LCD port, lit while low */
uint32_t Sc8850::leds() const
{
	const uint8_t lp = ga.lp;
	uint32_t leds = 0;
	if (!(lp & 0x01))
		leds |= 1u << SCEMU_SC_LED_EDIT;
	if (!(lp & 0x02))
		leds |= 1u << SCEMU_SC_LED_DRUM;
	if (!(lp & 0x04))
		leds |= 1u << SCEMU_SC_LED_EFFECTS;
	if (!(lp & 0x10))
		leds |= 1u << SCEMU_SC_LED_SOLO;
	if (!(lp & 0x20))
		leds |= 1u << SCEMU_SC_LED_MUTE;
	return leds;
}
const scemu_lcd_t *Sc8850::lcd()
{
	graphic_.display_on = glcd.out.display_on;
	return &graphic_;
}
bool Sc8850::bitmap(uint8_t *frame)
{
	glcd_bitmap(&glcd.out, frame);
	return true;
}
uint32_t Sc8850::bitmap_generation() const
{
	return generation_;
}
core::Size Sc8850::bitmap_size() const
{
	return { GLCD_WIDTH, GLCD_HEIGHT };
}
scemu_display_kind_t Sc8850::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}

size_t Sc8850::nvram_size() const
{
	return SC8850_NVRAM_SIZE;
}

size_t Sc8850::nvram_get(void *buffer, size_t size) const
{
	if (size < SC8850_NVRAM_SIZE)
		return 0;
	memcpy(buffer, program_rom.get() + SC8850_NVRAM_BASE, SC8850_NVRAM_SIZE);
	return SC8850_NVRAM_SIZE;
}

bool Sc8850::nvram_set(const void *buffer, size_t size)
{
	if (size != SC8850_NVRAM_SIZE)
		return false;
	memcpy(program_rom.get() + SC8850_NVRAM_BASE, buffer, SC8850_NVRAM_SIZE);
	cpu.jit_flush();
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Sc8850::state_restored(void *user)
{
	Sc8850 *b = static_cast<Sc8850 *>(user);
	b->cpu.bypass(b->program_flash.data, !b->program_flash.in_array());
	b->cpu.bypass(b->tone_flash.data, !b->tone_flash.in_array());
	b->cpu.jit_flush();
	return true;
}

void Sc8850::state_register(StateRegistry *reg)
{
	reg->chunk("BRD2");
	reg->var(1, cpu_overshoot_);
	reg->flag(2, mute_);
	reg->var(3, computer_switch_);
	reg->var(4, frame_);
	reg->var(5, tg_written_);

	reg->chunk("SH2 ");
	cpu.state(reg);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), SC8850_DRAM_SIZE);

	reg->chunk("XP1 ");
	master.state(reg);

	reg->chunk("XP2 ");
	slave.state(reg);

	reg->chunk("LSP ");
	lsp.state_register(reg);

	reg->chunk("TGA ");
	ga.state(reg);

	reg->chunk("GLCD");
	glcd.state(reg);

	reg->chunk("FLS", 0);
	program_flash.state(reg);
	reg->chunk("FLS", 1);
	tone_flash.state(reg);
	reg->chunk("NVRM");
	reg->block(1, program_rom.get() + SC8850_NVRAM_BASE, SC8850_NVRAM_SIZE);

	reg->chunk("UIPC");
	uipc.state(reg);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_midi_port_t MIDI_IN_AD[] = { { "MIDI IN A", "a" }, { "MIDI IN B", "b" }, { "MIDI IN C", "c" }, { "MIDI IN D", "d" } };

const Model MODELS[] = {
	{ 10, { SCEMU_MODEL("sc8850", "SC-8850", "SC-8850"), .emulated = true, SCEMU_PAIRS(OUT_TWO, 2), SCEMU_OUT_JACKS(OUT_JACKS_TWO), SCEMU_MIDI(MIDI_IN_AD, MIDI_OUT_ONE),
		  SCEMU_ANALOG(analog::standard_variants), .usb = true, .usb_midi_inputs = 2 },
	  &Sc8850::type, 15, 0, 0, true, false, true },
};

}

extern const Models sc8850_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
