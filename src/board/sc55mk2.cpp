#include <cstdlib>
#include <cstring>
#include <new>
#include "board/sc55mk2.h"
#include "board/sc55.h"
#include "scemu/scemu_internal.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{
using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Sc55mk2::validate_roms(const scemu_roms_t *roms)
{
	if (!roms || !roms->program_rom)
		return "no program ROM";
	if (roms->program_rom_size != SC55MK2_PROGRAM_ROM_SIZE)
		return "program ROM has the wrong size";
	if (!roms->boot_rom)
		return "no internal ROM";
	if (roms->boot_rom_size != SC55MK2_INTERNAL_ROM_SIZE)
		return "internal ROM has the wrong size";
	return WAVE_SET_SC55MK2.check(roms);
}

/* ---------------------------------------------------------------- wiring */

void Sc55mk2::gp_irq(void *user, bool state)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	b->cpu.set_irq(H8500_IRQ0, state);
}

void Sc55mk2::sub_attention(void *user)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	if (((b->int_enable_ >> 4) & 1) && b->int_trigger_ == 0)
	{
		b->int_trigger_ = 5;
		b->cpu.set_irq(H8500_IRQ1, true);
	}
}

void Sc55mk2::sub_midi_out(void *user, uint8_t byte)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	if (b->midi_out_)
		b->midi_out_(SC_MIDI_IN_A, &byte, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- the GP-4's system registers */

uint8_t Sc55mk2::sysreg_r(uint32_t offset)
{
	if (offset != 2)
		return 0xff;
	const uint8_t trigger = int_trigger_;
	int_trigger_ = 0;
	cpu.set_irq(H8500_IRQ1, false);
	return trigger;
}

void Sc55mk2::sysreg_w(uint32_t offset, uint8_t data)
{
	switch (offset)
	{
	case 1:
	{
		sys_control_ = data;
		const bool on = lcd_powered_ && !(data & 0x01);
		if (hd44780.out.display_on != on)
		{
			hd44780.out.display_on = on;
			hd44780.out.changed = true;
		}
		break;
	}
	case 2:
		int_enable_ = data;
		int_trigger_ = 0;
		cpu.set_irq(H8500_IRQ1, false);
		break;
	case 4:
		hd44780.command(data);
		lcd_powered_ = hd44780.out.display_on;
		hd44780.out.display_on = lcd_powered_ && !(sys_control_ & 0x01);
		break;
	case 5:
		hd44780.data(data);
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_ROM, DEV_SRAM, DEV_GP, DEV_SYSREG, DEV_SUB };

/* the program ROM's A18 is driven by CPU A19, so its address is (A19 << 18) | (A17..A0) */
static int decode(uint32_t address, uint32_t *offset)
{
	const uint32_t page = address >> 16;
	if (address < SC55MK2_INTERNAL_ROM_SIZE)
	{
		*offset = address;
		return DEV_ROM;
	}
	if (address < 0x0e000)
	{
		*offset = address - 0x08000;
		return DEV_SRAM;
	}
	if (address < 0x0e400)
	{
		*offset = address & 0x3f;
		return DEV_GP;
	}
	if (address < 0x0e408)
	{
		*offset = address - 0x0e400;
		return DEV_SYSREG;
	}
	if (address >= 0x0ec00 && address < 0x0ed00)
	{
		*offset = address - 0x0ec00;
		return DEV_SUB;
	}
	if (page == 0x0a || page == 0x0b)
	{
		*offset = address & 0x7fff;
		return DEV_SRAM;
	}
	if ((page >= 1 && page <= 4) || page == 8 || page == 9 || page == 0x0e || page == 0x0f)
	{
		*offset = ((address >> 19) << 18) | (address & 0x3ffff);
		return DEV_ROM;
	}
	return DEV_NONE;
}

const uint8_t *Sc55mk2::rom_of(uint32_t address, uint32_t offset) const
{
	return address < SC55MK2_INTERNAL_ROM_SIZE ? internal_rom.get() + offset : program_rom.get() + offset;
}

uint8_t Sc55mk2::bus_read8(void *user, uint32_t address)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_ROM:    return *b->rom_of(address, offset);
	case DEV_SRAM:   return b->sram[offset];
	case DEV_GP:     return b->gp.read(offset);
	case DEV_SYSREG: return b->sysreg_r(offset);
	case DEV_SUB:    return b->sub.read(offset);
	default:         return 0;
	}
}

void Sc55mk2::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:   b->sram[offset] = data; break;
	case DEV_GP:     b->gp.write(offset, data); b->gp_written_ = b->frame_; break;
	case DEV_SYSREG: b->sysreg_w(offset, data); break;
	case DEV_SUB:    b->sub.write(offset, data); break;
	default: break;
	}
}

uint16_t Sc55mk2::bus_read16(void *user, uint32_t address)
{
	return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
}

void Sc55mk2::bus_write16(void *user, uint32_t address, uint16_t data)
{
	bus_write8(user, address, data >> 8);
	bus_write8(user, address + 1, data);
}

uint8_t Sc55mk2::bus_read_port(void *user, int port)
{
	(void)user;
	return port == H8500_PORT9 ? 0x02 : 0xff;
}

/* the four positions of the rear selector as the resistor ladder presents them */
static const uint8_t COMPUTER_LADDER[4] = { 3, 1, 2, 0 };

uint16_t Sc55mk2::bus_read_adc(void *user, int channel)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	if (channel != 7)
		return 0;
	switch ((b->sys_control_ >> 2) & 7)
	{
	case 0: return 0x2a0;
	case 2: return COMPUTER_LADDER[b->computer_switch_ & 3] * 0x155;
	default: return 0;
	}
}

/* ---------------------------------------------------------------- lifetime */

bool Sc55mk2::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(SC55MK2_MIDI_PORTS, SC55MK2_SAMPLE_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	internal_rom.reset(new (std::nothrow) uint8_t[SC55MK2_INTERNAL_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[SC55MK2_PROGRAM_ROM_SIZE]);
	if (!internal_rom || !program_rom)
		return false;
	memcpy(internal_rom.get(), roms->boot_rom, SC55MK2_INTERNAL_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, SC55MK2_PROGRAM_ROM_SIZE);

	if (!wave.take(&WAVE_SET_SC55MK2, roms))
		return false;
	rom_id_ = wave_hash_add(id, wave.data, wave.size);

	H8500::Bus bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, nullptr, bus_read_adc, nullptr, this
	};
	cpu.init_model(&bus, H8500_H8532);
	cpu.map(0x00000, SC55MK2_INTERNAL_ROM_SIZE, internal_rom.get(), false);
	cpu.map(0x08000, 0x6000, sram.data(), true);
	cpu.map(0x10000, 0x30000, program_rom.get() + 0x10000, false);
	cpu.map(0x40000, 0x10000, program_rom.get(), false);
	cpu.map(0x80000, 0x20000, program_rom.get() + 0x40000, false);
	cpu.map(0xa0000, SC55MK2_SRAM_SIZE, sram.data(), true);
	cpu.map(0xe0000, 0x20000, program_rom.get() + 0x60000, false);
#ifdef SCEMU_H8500_JIT
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter || (getenv("SCEMU_H8500_JIT") && !atoi(getenv("SCEMU_H8500_JIT"))))
		cpu.jit_enabled = false;
#endif

	Gp::Link link = { gp_irq, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, wave.size, wave.data, 0);
	gp.init(&link, true, &wave_space.bus);
	analog_out.init(&sc55_out_circuits[SC55_OUT_SC55MK2], &analog_model_);

	hd44780.init();
	sub.init(SC55MK2_SAMPLE_RATE, sub_attention, sub_midi_out, this);
	return true;
}

void Sc55mk2::reset()
{
	cpu_quarter_cycles_ = 0;
	gp_pair_ = 1;
	sys_control_ = 0x03;
	int_enable_ = 0;
	int_trigger_ = 0;
	gp_written_ = 0;
	lcd_powered_ = false;
	frame_ = 0;
	analog_out.reset();
	midi_.reset();
	gp.reset();
	hd44780.reset();
	sub.reset();
	cpu.reset();
	factory_ = Sc55mk2::Factory::NONE;
	factory_frames_ = 0;
}

void Sc55mk2::factory_start()
{
	factory_ = Sc55mk2::Factory::PROMPT;
	factory_frames_ = 0;
	panel_key(SCEMU_BUTTON_INSTRUMENT_LEFT, true);
	panel_key(SCEMU_BUTTON_INSTRUMENT_RIGHT, true);
}

/* ---------------------------------------------------------------- the frame */

/* the rear selector decides which port the machine listens on: the MIDI position
   puts MIDI IN 1 on the sub's UART 2, the other three make the computer port the input */
bool Sc55mk2::midi_take(void *user, int port, uint8_t byte)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	const int source = (port == 0 && b->computer_switch_ != SCEMU_COMPUTER_MIDI)
		? SC55_HLE_COMPUTER : (port == 0 ? SC55_HLE_MIDI1 : SC55_HLE_MIDI2);
	if (!b->sub.ready(source))
		return false;
	b->sub.midi_byte(source, byte);
	return true;
}

/* the analog mute released and the chip left alone: the machine has finished whatever
   it was doing */
bool Sc55mk2::settled() const
{
	return !(sys_control_ & 0x02) && frame_ - gp_written_ >= SC55MK2_IDLE_FRAMES;
}

bool Sc55mk2::idle() const
{
	return factory_ == Sc55mk2::Factory::NONE && settled();
}

/* a battery SRAM handed to the machine replaces the blank one the setup was for */
void Sc55mk2::factory_cancel()
{
	if (factory_ == Sc55mk2::Factory::PROMPT)
	{
		panel_key(SCEMU_BUTTON_INSTRUMENT_LEFT, false);
		panel_key(SCEMU_BUTTON_INSTRUMENT_RIGHT, false);
	}
	if (factory_ == Sc55mk2::Factory::CONFIRM)
		panel_key(SCEMU_BUTTON_ALL, false);
	factory_ = Sc55mk2::Factory::NONE;
	factory_frames_ = 0;
}

void Sc55mk2::factory_step()
{
	switch (factory_)
	{
	case Sc55mk2::Factory::PROMPT:
		if (!settled())
			break;
		panel_key(SCEMU_BUTTON_INSTRUMENT_LEFT, false);
		panel_key(SCEMU_BUTTON_INSTRUMENT_RIGHT, false);
		panel_key(SCEMU_BUTTON_ALL, true);
		factory_frames_ = SC55MK2_KEY_FRAMES;
		factory_ = Sc55mk2::Factory::CONFIRM;
		break;
	case Sc55mk2::Factory::CONFIRM:
		if (--factory_frames_)
			break;
		panel_key(SCEMU_BUTTON_ALL, false);
		factory_frames_ = SC55MK2_SAMPLE_RATE;
		factory_ = Sc55mk2::Factory::REBUILD;
		break;
	case Sc55mk2::Factory::REBUILD:
		if (!settled())
		{
			factory_frames_ = SC55MK2_IDLE_FRAMES;
			factory_ = Sc55mk2::Factory::SETTLE;
		}
		else if (!--factory_frames_)
			factory_ = Sc55mk2::Factory::NONE;
		break;
	case Sc55mk2::Factory::SETTLE:
		if (!settled())
			factory_frames_ = SC55MK2_IDLE_FRAMES;
		else if (!--factory_frames_)
			factory_ = Sc55mk2::Factory::NONE;
		break;
	case Sc55mk2::Factory::NONE:
		break;
	}
}

/* the chip's word sits in the 20-bit mix left-aligned by the output stage's shift, so
   full scale is 1 << 18 there and 1 << 23 in the word the host is handed */
int32_t Sc55mk2::dac_word(int channel) const
{
	if (sys_control_ & 0x02)
		return 0;
	return gp.output(gp_pair_, channel) * 32;
}

void Sc55mk2::run_frame()
{
	midi_.deliver(frame_, midi_take, this);
	hd44780.advance(1000000000u / SC55MK2_SAMPLE_RATE);

	cpu_quarter_cycles_ += SC55MK2_H8_QUARTER_CYCLES_PER_FRAME;
	int cycles = cpu_quarter_cycles_ >> 2;
	cpu_quarter_cycles_ &= 3;
	int ran = cpu.run(cycles);
	if (ran > cycles)
		cpu_quarter_cycles_ -= (uint32_t)(ran - cycles) * 4;

	sub.frame();

	gp_pair_ ^= 1;
	if (gp_pair_ == 0)
		gp.run_frame();
	if (analog_out.on)
	{
		const int32_t words[2] = { dac_word(0), dac_word(1) };
		analog_out.run(words, SC55MK2_SAMPLE_RATE);
	}

	frame_++;

	if (factory_ != Sc55mk2::Factory::NONE)
		factory_step();
}

void Sc55mk2::panel_key(scemu_button_t button, bool down)
{
	const int code = matrix_find(SC55_PANEL, SC55_PANEL_KEYS, button);
	if (code >= 0)
		sub.set_key(code >> 3, code & 7, down);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sc55mk2::type = { Sc55mk2::validate_roms, nullptr, Sc55mk2::create };

std::unique_ptr<Board> Sc55mk2::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc55mk2> b(new (std::nothrow) Sc55mk2());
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

uint64_t Sc55mk2::frame() const { return frame_; }
uint64_t Sc55mk2::rom_id() const { return rom_id_; }
uint32_t Sc55mk2::sample_rate() const { return SC55MK2_SAMPLE_RATE; }
int Sc55mk2::output_count() const { return 1; }

int32_t Sc55mk2::output(int pair, int channel) const
{
	if (pair != 0)
		return 0;
	return analog_out.on ? analog_out.out[channel] : dac_word(channel);
}

analog::Stage *Sc55mk2::analog() { return &analog_out; }

MidiQueue *Sc55mk2::midi() { return &midi_; }

void Sc55mk2::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

void Sc55mk2::set_active_sensing(bool on) { sub.sense_out_on = on; }
void Sc55mk2::button(scemu_button_t button, bool down) { panel_key(sc_button(button), down); }
void Sc55mk2::set_computer_switch(scemu_computer_switch_t sw) { computer_switch_ = sw; }

uint32_t Sc55mk2::leds() const
{
	const uint8_t lamps = sub.leds();
	return (((lamps >> 0) & 1u) << SCEMU_SC_LED_ALL)
		| (((lamps >> 1) & 1u) << SCEMU_SC_LED_MUTE)
		| (((lamps >> 2) & 1u) << SCEMU_SC_LED_STANDBY);
}

const scemu_lcd_t *Sc55mk2::lcd() { return &hd44780.out; }
void Sc55mk2::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t Sc55mk2::display_kind() const { return SCEMU_DISPLAY_CANVAS; }
void Sc55mk2::power_cycled() { factory_start(); }

size_t Sc55mk2::nvram_size() const { return SC55MK2_SRAM_SIZE; }

size_t Sc55mk2::nvram_get(void *buffer, size_t size) const
{
	if (size < SC55MK2_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.data(), SC55MK2_SRAM_SIZE);
	return SC55MK2_SRAM_SIZE;
}

bool Sc55mk2::nvram_set(const void *buffer, size_t size)
{
	if (size != SC55MK2_SRAM_SIZE)
		return false;
	memcpy(sram.data(), buffer, SC55MK2_SRAM_SIZE);
	factory_cancel();
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Sc55mk2::state_restored(void *user)
{
	Sc55mk2 *b = static_cast<Sc55mk2 *>(user);
	b->cpu.set_irq(H8500_IRQ0, b->gp.irq_pending);
	b->cpu.set_irq(H8500_IRQ1, b->int_trigger_ != 0);
	return true;
}

void Sc55mk2::state_register(StateRegistry *reg)
{
	reg->chunk("BRD3");
	reg->var(1, cpu_quarter_cycles_);
	reg->var(2, gp_pair_);
	reg->var(3, sys_control_);
	reg->var(4, int_enable_);
	reg->var(5, int_trigger_);
	reg->flag(6, lcd_powered_);
	reg->var(7, factory_);
	reg->var(8, factory_frames_);
	reg->var(9, gp_written_);
	reg->var(10, computer_switch_);
	reg->var(11, frame_);

	reg->chunk("SRAM");
	reg->array(1, sram);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("GP  ");
	gp.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("SUB3");
	sub.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the models */

namespace
{

#define SC_ONE SCEMU_PAIRS(OUT_ONE, 1), SCEMU_OUT_JACKS(OUT_JACKS_LR), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)

const Model MODELS[] = {
	{ 1, { SCEMU_MODEL("sc55mk2", "SC-55mkII", "SC-55"), .emulated = true, SC_ONE, SCEMU_ANALOG(analog::standard_variants) },
	  &Sc55mk2::type, 9, 0, 0, true, false, true },
};

#undef SC_ONE

}

extern const Models sc55mk2_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
