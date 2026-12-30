#include <cstdlib>
#include <cstring>
#include <new>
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

const char *Sc55::validate_roms(const scemu_roms_t *roms)
{
	if (!roms || !roms->program_rom)
		return "no program ROM";
	if (roms->program_rom_size != SC55_PROGRAM_ROM_SIZE)
		return "program ROM has the wrong size";
	if (!roms->boot_rom)
		return "no internal ROM";
	if (roms->boot_rom_size != SC55_INTERNAL_ROM_SIZE)
		return "internal ROM has the wrong size";
	return WAVE_SET_SC55.check(roms);
}

/* ---------------------------------------------------------------- the gate array's interrupts */

/* IRQ1 is edge-triggered, so the gate array drops INTOUT with every acknowledge and raises it
   again while another enabled source is waiting */
void Sc55::update_irq1()
{
	cpu.set_irq(H8500_IRQ1, (int_pending_ & ~int_mask_) != 0);
}

void Sc55::ga_int(int source)
{
	int_pending_ |= 1u << (source - 1);
	update_irq1();
}

/* the number of the lowest enabled source waiting; reading it acknowledges it */
uint8_t Sc55::ga_source()
{
	const uint8_t active = int_pending_ & (uint8_t)~int_mask_;
	if (!active)
		return 0;
	int source = 1;
	while (!(active & (1u << (source - 1))))
		source++;
	int_pending_ &= (uint8_t)~(1u << (source - 1));
	cpu.set_irq(H8500_IRQ1, false);
	update_irq1();
	return source;
}

void Sc55::gp_irq(void *user, bool state)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	b->cpu.set_irq(H8500_IRQ0, state);
}

/* the 8251's RXRDY reaches INT4 through an inverter, and the gate array latches the edge */
void Sc55::usart_changed()
{
	const bool ready = usart.rxrdy();
	if (ready && !rxrdy_)
		ga_int(4);
	rxrdy_ = ready;
}

/* ---------------------------------------------------------------- the gate array's pins and registers */

/* SC3 powers the LCD unit, and the output stage's mute follows the same supply */
bool Sc55::powered() const
{
	return (scan_ & 0x08) != 0;
}

/* the chip's word sits in the 20-bit mix as on the SC-55mkII, full scale 1 << 23 in the word
   the host is handed.  The DAC width this firmware selects adds a constant 1 << 12 to it,
   which the output stage's coupling capacitors never pass */
int32_t Sc55::dac_word(int channel) const
{
	if (!powered())
		return 0;
	int32_t word = gp.output(gp_pair_, channel);
	if ((gp.output_config & 0x30) == 0x30)
		word -= 1 << 12;
	return word * 32;
}

void Sc55::update_display()
{
	const bool on = lcd_powered_ && powered();
	if (hd44780.out.display_on != on)
	{
		hd44780.out.display_on = on;
		hd44780.out.changed = true;
	}
}

/* an access to 0F000-0F0FF drives its low address byte onto SC7-SC0: rows in bits 2-0,
   active low, the LCD supply in bit 3 and the STANDBY, MUTE and ALL lamps in 4-6 */
uint8_t Sc55::scan(uint8_t address)
{
	scan_ = address;
	update_display();
	uint8_t data = 0xff;
	for (int row = 0; row < 3; row++)
		if (!(address & (1u << row)))
			data &= keys_[row];
	return data;
}

uint8_t Sc55::ga_r(uint32_t offset)
{
	return offset == 6 ? ga_source() : 0xff;
}

void Sc55::ga_w(uint32_t offset, uint8_t data)
{
	switch (offset)
	{
	case 4:
		hd44780.data(data);
		lcd_done_ = SC55_LCD_DONE_FRAMES;
		break;
	case 5:
		hd44780.command(data);
		lcd_powered_ = hd44780.out.display_on;
		update_display();
		lcd_done_ = SC55_LCD_DONE_FRAMES;
		break;
	case 7:
		int_mask_ = data;
		update_irq1();
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_ROM, DEV_SRAM, DEV_USART, DEV_GP, DEV_SCAN, DEV_GA };

/* the program ROM decodes A17-A0; the SRAM takes A14-A0 */
static int decode(uint32_t address, uint32_t *offset)
{
	const uint32_t page = address >> 16;
	if (page == 0)
	{
		if (address < SC55_INTERNAL_ROM_SIZE)
		{
			*offset = address;
			return DEV_ROM;
		}
		if (address < 0x0d000)
		{
			*offset = address & 0x7fff;
			return DEV_SRAM;
		}
		if (address < 0x0d002)
		{
			*offset = address & 1;
			return DEV_USART;
		}
		if (address >= 0x0e000 && address < 0x0e040)
		{
			*offset = address & 0x3f;
			return DEV_GP;
		}
		if (address >= 0x0f000 && address < 0x0f100)
		{
			*offset = address & 0xff;
			return DEV_SCAN;
		}
		if (address >= 0x0f100 && address < 0x0f200)
		{
			*offset = address & 0xff;
			return DEV_GA;
		}
		return DEV_NONE;
	}
	if (page < 8)
	{
		*offset = address & 0x3ffff;
		return DEV_ROM;
	}
	return DEV_NONE;
}

uint8_t Sc55::bus_read8(void *user, uint32_t address)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_ROM:
		return address < SC55_INTERNAL_ROM_SIZE ? b->internal_rom[offset] : b->program_rom[offset];
	case DEV_SRAM:
		return b->sram[offset];
	case DEV_USART:
	{
		const uint8_t data = b->usart.read(offset);
		b->usart_changed();
		return data;
	}
	case DEV_GP:
		return b->gp.read(offset);
	case DEV_SCAN:
		return b->scan(offset);
	case DEV_GA:
		return b->ga_r(offset);
	default:
		return 0xff;
	}
}

void Sc55::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data;
		break;
	case DEV_USART:
		b->usart.write(offset, data);
		b->usart_changed();
		break;
	case DEV_GP:
		b->gp.write(offset, data);
		b->gp_written_ = b->frame_;
		break;
	case DEV_SCAN:
		b->scan(offset);
		break;
	case DEV_GA:
		b->ga_w(offset, data);
		break;
	default:
		break;
	}
}

uint16_t Sc55::bus_read16(void *user, uint32_t address)
{
	return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
}

void Sc55::bus_write16(void *user, uint32_t address, uint16_t data)
{
	bus_write8(user, address, data >> 8);
	bus_write8(user, address + 1, data);
}

/* port 7 is tied to ground */
uint8_t Sc55::bus_read_port(void *user, int port)
{
	(void)user;
	return port == H8500_PORT7 ? 0x00 : 0xff;
}

/* AN0-AN6 are the remote decoder's data lines, idle low; AN7 the backup battery at 3.2 V */
uint16_t Sc55::bus_read_adc(void *user, int channel)
{
	(void)user;
	return channel == 7 ? 0x2a0 : 0;
}

/* MIDI OUT is the SCI's transmitter */
void Sc55::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	if (channel == H8500_SCI1 && b->midi_out_)
		b->midi_out_(SC_MIDI_IN_A, &byte, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- lifetime */

bool Sc55::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(SC55_MIDI_PORTS, SC55_SAMPLE_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	internal_rom.reset(new (std::nothrow) uint8_t[SC55_INTERNAL_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[SC55_PROGRAM_ROM_SIZE]);
	if (!internal_rom || !program_rom)
		return false;
	memcpy(internal_rom.get(), roms->boot_rom, SC55_INTERNAL_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, SC55_PROGRAM_ROM_SIZE);

	if (!wave.take(&WAVE_SET_SC55, roms))
		return false;
	rom_id_ = wave_hash_add(id, wave.data, wave.size);

	H8500::Bus bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init_model(&bus, H8500_H8532);
	cpu.map(0x00000, SC55_INTERNAL_ROM_SIZE, internal_rom.get(), false);
	cpu.map(0x08000, 0x5000, sram.data(), true);
	cpu.map(0x10000, 0x30000, program_rom.get() + 0x10000, false);
	cpu.map(0x40000, SC55_PROGRAM_ROM_SIZE, program_rom.get(), false);
#ifdef SCEMU_H8500_JIT
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter || (getenv("SCEMU_H8500_JIT") && !atoi(getenv("SCEMU_H8500_JIT"))))
		cpu.jit_enabled = false;
#endif

	Gp::Link link = { gp_irq, this };
	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, wave.size, wave.data, 0);
	gp.init(&link, false, &wave_space.bus);
	analog_out.init(&sc55_out_circuits[SC55_OUT_SC55], &analog_model_);

	hd44780.init();
	memset(keys_, 0xff, sizeof(keys_));
	return true;
}

void Sc55::reset()
{
	cpu_quarter_cycles_ = 0;
	gp_pair_ = 1;
	scan_ = 0xf7;
	int_mask_ = 0xff;
	int_pending_ = 0;
	lcd_done_ = 0;
	rxrdy_ = false;
	gp_written_ = 0;
	lcd_powered_ = false;
	frame_ = 0;
	analog_out.reset();
	midi_.reset();
	gp.reset();
	hd44780.reset();
	usart.reset();
	cpu.reset();
	cpu.set_irq(H8500_IRQ0, false);
	cpu.set_irq(H8500_IRQ1, false);
}

/* ---------------------------------------------------------------- the frame */

/* IN 1 is the SCI's receiver; IN 2 the 8251, which takes what the wire brings and loses a
   byte it has no room or no receiver for */
bool Sc55::midi_take(void *user, int port, uint8_t byte)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	if (port == 0)
	{
		if (b->cpu.sci[H8500_SCI1].rx_pending)
			return false;
		b->cpu.sci_rx(H8500_SCI1, byte);
		return true;
	}
	b->usart.receive(byte);
	b->usart_changed();
	return true;
}

bool Sc55::idle() const
{
	return powered() && frame_ - gp_written_ >= SC55_IDLE_FRAMES;
}

void Sc55::run_frame()
{
	midi_.deliver(frame_, midi_take, this);
	hd44780.advance(1000000000u / SC55_SAMPLE_RATE);

	cpu_quarter_cycles_ += SC55_H8_QUARTER_CYCLES_PER_FRAME;
	int cycles = cpu_quarter_cycles_ >> 2;
	cpu_quarter_cycles_ &= 3;
	int ran = cpu.run(cycles);
	if (ran > cycles)
		cpu_quarter_cycles_ -= (uint32_t)(ran - cycles) * 4;

	if (lcd_done_ && !--lcd_done_)
		ga_int(1);

	gp_pair_ ^= 1;
	if (gp_pair_ == 0)
		gp.run_frame();
	if (analog_out.on)
	{
		const int32_t words[2] = { dac_word(0), dac_word(1) };
		analog_out.run(words, SC55_SAMPLE_RATE);
	}

	frame_++;
}

/* each key the SC-55's panel has, by strobe row and return bit; the SC-55mkII's matrix, key for key */
const MatrixKey SC55_PANEL[] =
{
	{ SCEMU_BUTTON_ALL, matrix_key(0, 6) }, { SCEMU_BUTTON_MUTE, matrix_key(0, 5) },
	{ SCEMU_BUTTON_PART_LEFT, matrix_key(2, 6) }, { SCEMU_BUTTON_PART_RIGHT, matrix_key(1, 6) },
	{ SCEMU_BUTTON_INSTRUMENT_LEFT, matrix_key(0, 3) }, { SCEMU_BUTTON_INSTRUMENT_RIGHT, matrix_key(0, 4) },
	{ SCEMU_BUTTON_LEVEL_LEFT, matrix_key(2, 4) }, { SCEMU_BUTTON_LEVEL_RIGHT, matrix_key(2, 5) },
	{ SCEMU_BUTTON_PAN_LEFT, matrix_key(1, 4) }, { SCEMU_BUTTON_PAN_RIGHT, matrix_key(1, 5) },
	{ SCEMU_BUTTON_REVERB_LEFT, matrix_key(2, 2) }, { SCEMU_BUTTON_REVERB_RIGHT, matrix_key(2, 3) },
	{ SCEMU_BUTTON_CHORUS_LEFT, matrix_key(1, 2) }, { SCEMU_BUTTON_CHORUS_RIGHT, matrix_key(1, 3) },
	{ SCEMU_BUTTON_KEY_SHIFT_LEFT, matrix_key(2, 0) }, { SCEMU_BUTTON_KEY_SHIFT_RIGHT, matrix_key(2, 1) },
	{ SCEMU_BUTTON_MIDI_CH_LEFT, matrix_key(1, 0) }, { SCEMU_BUTTON_MIDI_CH_RIGHT, matrix_key(1, 1) },
	{ SCEMU_BUTTON_POWER, matrix_key(0, 0) },
};
const size_t SC55_PANEL_KEYS = sizeof(SC55_PANEL) / sizeof(SC55_PANEL[0]);

void Sc55::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(SC55_PANEL, SC55_PANEL_KEYS, sc_button(button));
	if (code >= 0)
		matrix_set(keys_, code, !down);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sc55::type = { Sc55::validate_roms, nullptr, Sc55::create };

std::unique_ptr<Board> Sc55::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc55> b(new (std::nothrow) Sc55());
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

uint64_t Sc55::frame() const { return frame_; }
uint64_t Sc55::rom_id() const { return rom_id_; }
uint32_t Sc55::sample_rate() const { return SC55_SAMPLE_RATE; }
int Sc55::output_count() const { return 1; }

int32_t Sc55::output(int pair, int channel) const
{
	if (pair != 0)
		return 0;
	return analog_out.on ? analog_out.out[channel] : dac_word(channel);
}

analog::Stage *Sc55::analog() { return &analog_out; }

MidiQueue *Sc55::midi() { return &midi_; }

void Sc55::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

uint32_t Sc55::leds() const
{
	const uint8_t lamps = ~scan_;
	return (((lamps >> 6) & 1u) << SCEMU_SC_LED_ALL)
		| (((lamps >> 5) & 1u) << SCEMU_SC_LED_MUTE)
		| (((lamps >> 4) & 1u) << SCEMU_SC_LED_STANDBY);
}

const scemu_lcd_t *Sc55::lcd() { return &hd44780.out; }
void Sc55::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t Sc55::display_kind() const { return SCEMU_DISPLAY_CANVAS; }

size_t Sc55::nvram_size() const { return SC55_SRAM_SIZE; }

size_t Sc55::nvram_get(void *buffer, size_t size) const
{
	if (size < SC55_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.data(), SC55_SRAM_SIZE);
	return SC55_SRAM_SIZE;
}

bool Sc55::nvram_set(const void *buffer, size_t size)
{
	if (size != SC55_SRAM_SIZE)
		return false;
	memcpy(sram.data(), buffer, SC55_SRAM_SIZE);
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Sc55::state_restored(void *user)
{
	Sc55 *b = static_cast<Sc55 *>(user);
	b->cpu.set_irq(H8500_IRQ0, b->gp.irq_pending);
	b->cpu.set_irq(H8500_IRQ1, (b->int_pending_ & ~b->int_mask_) != 0);
	return true;
}

void Sc55::state_register(StateRegistry *reg)
{
	reg->chunk("BRD4");
	reg->var(1, cpu_quarter_cycles_);
	reg->var(2, gp_pair_);
	reg->flag(3, lcd_powered_);
	reg->var(4, scan_);
	reg->var(5, int_mask_);
	reg->var(6, int_pending_);
	reg->var(7, lcd_done_);
	reg->array(8, keys_);
	reg->var(9, gp_written_);
	reg->var(10, frame_);
	reg->flag(11, rxrdy_);

	reg->chunk("SRAM");
	reg->array(1, sram);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("GP  ");
	gp.state(reg);

	reg->chunk("LCD ");
	hd44780.state(reg);

	reg->chunk("USRT");
	usart.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the models */

namespace
{

#define SC_ONE SCEMU_PAIRS(OUT_ONE, 1), SCEMU_OUT_JACKS(OUT_JACKS_LR), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)

const Model MODELS[] = {
	{ 0, { SCEMU_MODEL("sc55", "SC-55", "SC-55"), .emulated = true, SC_ONE, SCEMU_ANALOG(analog::standard_variants) },
	  &Sc55::type, 8, 0, 0, true, false, true },
	{ 2, { SCEMU_MODEL("scc1", "SCC-1", "SC-55"), .emulated = false, .headless = true },
	  nullptr, 16, 0, 0, false, false, false },
};

#undef SC_ONE

}

extern const Models sc55_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
