#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>
#include "board/sc88.h"
#include "board/matrix.h"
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

static const Sc88Family::Map MAP_SC88 = { 0x080000, { 0x008000, 0x0e8000 }, 0x0e0000, 0x0f0000, 0x0fc100, 0 };
static const Sc88Family::Map MAP_PRO = { 0xc00000, { 0, 0 }, 0xc80000, 0xe00000, 0xefc100, 0xf00000 };

static const Sc88Family::Model SC88 =
{
	0x080000, false, &WAVE_SET_SC88, 0x200000, &MAP_SC88, SC88_SRAM_SIZE, &sc88_out_sc88_phased_circuit,
	false, true, false, false, false, false
};
static const Sc88Family::Model SC88VL =
{
	0x080000, true, &WAVE_SET_SC88, 0x200000, &MAP_SC88, SC88_SRAM_SIZE, &sc55_out_sc88vl_phased_circuit,
	false, true, true, false, false, false
};
static const Sc88Family::Model SC88PRO =
{
	0x100000, false, &WAVE_SET_SC88PRO, 0x400000, &MAP_PRO, SC88_SRAM_SIZE, &sc88_out_sc88pro_phased_circuit,
	true, true, false, true, false, false
};
static const Sc88Family::Model VEGSPRO =
{
	0x100000, true, &WAVE_SET_VEGSPRO, 0x400000, &MAP_PRO, SC88_SRAM_SIZE, nullptr,
	true, false, false, false, false, false
};
static const Sc88Family::Model SC880 =
{
	0x200000, false, &WAVE_SET_VEGSPRO, 0x400000, &MAP_PRO, SC880_SRAM_SIZE, &xv_out_circuits[XV_OUT_SC8850],
	true, true, false, true, true, true
};

Sc88::Sc88() : Sc88Family(SC88) {}
Sc88vl::Sc88vl() : Sc88(SC88VL) {}
Sc88Pro::Sc88Pro() : Sc88Family(SC88PRO) {}
VegsPro::VegsPro() : Sc88Pro(VEGSPRO) {}
Sc880::Sc880() : Sc88Pro(SC880) {}

const char *Sc88Family::validate(const Model &model, const scemu_roms_t *roms)
{
	if (!roms || !roms->program_rom)
		return "no program ROM";
	if (roms->program_rom_size != model.program_size)
		return "program ROM has the wrong size";
	return model.waves->check(roms);
}

const char *Sc88::validate_roms(const scemu_roms_t *roms) { return validate(SC88, roms); }
const char *Sc88vl::validate_roms(const scemu_roms_t *roms) { return validate(SC88VL, roms); }
const char *Sc88Pro::validate_roms(const scemu_roms_t *roms) { return validate(SC88PRO, roms); }
const char *VegsPro::validate_roms(const scemu_roms_t *roms) { return validate(VEGSPRO, roms); }
const char *Sc880::validate_roms(const scemu_roms_t *roms) { return validate(SC880, roms); }

/* ---------------------------------------------------------------- the gate array */

static void ga_update_int(Sc88Family::Ga *ga)
{
	ga->irq(ga->user, (ga->int_pending & ~ga->int_mask) != 0);
}

void Sc88Family::Ga::init(Lcd *display, void (*on_irq)(void *user, bool state), void *owner)
{
	*this = Ga{};
	lcd = display;
	irq = on_irq;
	user = owner;
}

void Sc88Family::Ga::reset()
{
	regs = {};
	int_pending = 0;
	int_mask = 0;
	leds = 0;
	lcd_fifo_count = 0;
	lcd_command_pending = false;
	lcd_busy_frames = 0;
	ga_update_int(this);
}

uint8_t Sc88Family::Ga::read(uint32_t offset)
{
	offset &= 0xff;
	if (offset == 0x04)
	{
		const uint8_t active = int_pending & ~int_mask;
		for (int source = 0; source < 8; source++)
		{
			if ((active >> source) & 1)
			{
				int_pending &= (uint8_t)~(1u << source);
				ga_update_int(this);
				return source + 1;
			}
		}
		return 0;
	}
	return regs[offset];
}

static void ga_update_leds(Sc88Family::Ga *ga)
{
	const uint8_t data = ga->regs[0x00];
	const uint8_t commons = ga->regs[0x01];
	ga->leds = (commons & 1) ? 0 : data;
	if (commons & 2)
		ga->leds |= 0x100;
}

void Sc88Family::Ga::write(uint32_t offset, uint8_t data)
{
	offset &= 0xff;
	regs[offset] = data;
	switch (offset)
	{
	case 0x00:
	case 0x01:
		ga_update_leds(this);
		break;
	case 0x05:
		int_mask = data;
		ga_update_int(this);
		break;
	case 0x1e:
	{
		int bytes = lcd_fifo_count;
		if (lcd_command_pending)
		{
			if (glass)
				glass->command(regs[0x1f]);
			else
				lcd->command(regs[0x1f]);
			bytes++;
		}
		for (int i = 0; i < lcd_fifo_count; i++)
		{
			if (glass)
				glass->data(lcd_fifo[i]);
			else
				lcd->data(lcd_fifo[i]);
		}
		lcd_command_pending = false;
		lcd_fifo_count = 0;
		/* the HD44780's 40 us a byte; the SC-880's controller is Roland's own, its time unmeasured, taken as 4 us so
		   that the firmware's own pace sets the refresh */
		const int us = glass ? 4 : 40;
		lcd_busy_frames = (us * (bytes + 1) * 32 + 999) / 1000;
		break;
	}
	case 0x1f:
		lcd_command_pending = true;
		break;
	default:
		if (offset >= 0x20 && offset <= 0x2c && lcd_fifo_count < 13)
			lcd_fifo[lcd_fifo_count++] = data;
		break;
	}
}

void Sc88Family::Ga::frame()
{
	if (lcd_busy_frames && !--lcd_busy_frames)
	{
		int_pending |= 1;
		ga_update_int(this);
	}
}

static_assert(std::is_standard_layout_v<Sc88Family::Ga> && std::is_trivially_copyable_v<Sc88Family::Ga>, "the gate array is plain data");

/* The SC-88VL lights its glass from P6-0 (LCDBL), and drops it for as long as it is in
   standby; the SC-88 and the SC-88Pro do not drive the line at all. */
void Sc88Family::update_display()
{
	const bool on = lcd_powered_ && lcd_lit_;
	if (hd44780.out.display_on != on)
	{
		hd44780.out.display_on = on;
		hd44780.out.changed = true;
	}
}

/* A state carries the glass as it was lit, and the CPU's own port latch carries the line,
   so the pair behind it comes back from those two. */
void Sc88Family::display_restored()
{
	lcd_lit_ = !lcd_line_ || (cpu.port_out[H8500_PORT6] & 1) != 0;
	lcd_powered_ = hd44780.out.display_on || !lcd_lit_;
}

/* ---------------------------------------------------------------- wiring */

void Sc88Family::ga_irq(void *user, bool state)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	b->cpu.set_irq(H8500_IRQ0, state);
}

void Sc88Family::xp_irq(void *user, bool state)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	b->xp_int_ = state;
	b->cpu.set_irq(H8500_IRQ1, state);
}

void Sc88Family::sub_irq(void *user, bool state)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	b->cpu.set_irq(H8500_IRQ2, state);
}

bool Sc88Family::sub_listening(void *user)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	return b->cpu.irq_enabled(H8500_IRQ2);
}

void Sc88Family::sub_midi_out(void *user, uint8_t byte)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if (b->midi_out_)
		b->midi_out_(SC_MIDI_IN_A, &byte, 1, b->midi_out_user_);
}

/* Port B's SDOB carries the EFX send to the LSP's TRR: the XP's port carries the top 18 bits of its word,
   which are the top 18 of the LSP's; TRS0 comes back eight bits down and inverted */
void Sc88Family::xp_port_out(void *user, int port, int32_t word)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if ((port >> 1) != XP_PORT_B)
		return;
	b->lsp.serial_write(port & 1, word);
	if (port & 1)
		b->lsp.run_sample();
}

int32_t Sc88Family::xp_port_a_in(void *user, int strobe)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	return b->lsp_mute_ ? 0 : -(b->lsp.serial_read(strobe & 1) >> 8);
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_ROM, DEV_SRAM, DEV_XP, DEV_SUB, DEV_GA, DEV_LSP };

int Sc88Family::decode(uint32_t address, uint32_t *offset) const
{
	const Map *m = &map_;
	for (int n = 0; n < 2; n++)
	{
		if (m->sram_alias[n] && address >= m->sram_alias[n] && address < m->sram_alias[n] + 0x8000)
		{
			*offset = 0x8000 + (address - m->sram_alias[n]);
			return DEV_SRAM;
		}
	}
	if (address < program_rom_size_)
	{
		*offset = address;
		return DEV_ROM;
	}
	if (address >= m->sram_base && address < m->sram_base + sram_size_)
	{
		*offset = address - m->sram_base;
		return DEV_SRAM;
	}
	if (address >= m->xp_base && address < m->xp_base + 0x4000)
	{
		*offset = address - m->xp_base;
		return DEV_XP;
	}
	if (has_panel_ && address >= m->sub_base && address < m->sub_base + 0x100)
	{
		*offset = address - m->sub_base;
		return DEV_SUB;
	}
	if (address >= m->ga_base && address < m->ga_base + 0x100)
	{
		*offset = address - m->ga_base;
		return DEV_GA;
	}
	if (has_lsp_ && address >= m->lsp_base && address < m->lsp_base + 0x100)
	{
		*offset = address - m->lsp_base;
		return DEV_LSP;
	}
	return DEV_NONE;
}

uint16_t Sc88Family::bus_read16(void *user, uint32_t address)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_ROM:  return (b->program_rom[offset] << 8) | b->program_rom[offset + 1];
	case DEV_SRAM: return (b->sram[offset] << 8) | b->sram[offset + 1];
	case DEV_XP:   return b->xp.read(offset >> 1, 0xffff);
	case DEV_SUB:  return (b->sub.read(offset) << 8) | b->sub.read(offset + 1);
	case DEV_GA:   return (b->ga.read(offset) << 8) | b->ga.read(offset + 1);
	case DEV_LSP:  return (b->lsp.read(offset) << 8) | b->lsp.read(offset + 1);
	default:       return 0;
	}
}

uint8_t Sc88Family::bus_read8(void *user, uint32_t address)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_ROM:  return b->program_rom[offset];
	case DEV_SRAM: return b->sram[offset];
	case DEV_XP:
	{
		const uint16_t word = b->xp.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_SUB:  return b->sub.read(offset);
	case DEV_GA:   return b->ga.read(offset);
	case DEV_LSP:  return b->lsp.read(offset);
	default:       return 0;
	}
}

void Sc88Family::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_SRAM: b->sram[offset] = data; break;
	case DEV_XP:   b->xp.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); break;
	case DEV_SUB:  b->sub.write(offset, data); break;
	case DEV_GA:
		if (offset == 0x1e && !b->ga.glass)
		{
			b->hd44780.out.display_on = b->lcd_powered_;   /* the controller's own bit takes the commands */
			b->ga.write(offset, data);
			b->lcd_powered_ = b->hd44780.out.display_on;
			b->update_display();
			break;
		}
		b->ga.write(offset, data);
		break;
	case DEV_LSP:  b->lsp.write(offset, data); break;
	default: break;
	}
}

void Sc88Family::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data >> 8;
		b->sram[offset + 1] = data;
		break;
	case DEV_XP:
		b->xp.write(offset >> 1, data, 0xffff);
		break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

uint8_t Sc88Family::bus_read_port(void *user, int port)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if (port == H8500_PORT8)
		return b->xp_int_ ? 0xfd : 0xff;
	if (port == H8500_PORT5)
		return 0x2d;
	if (port == H8500_PORT6)
		return b->dial_phase_ ? 0xff : 0xfe;
	return 0xff;
}

void Sc88Family::bus_write_port(void *user, int port, uint8_t data, uint8_t ddr)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	switch (port)
	{
	case H8500_PORT3:
		if (ddr & 0x80)
		{
			const bool low = !(data & 0x80);
			if (low && !b->lsp_mute_ && b->lsp_falls_ < 255)
				b->lsp_falls_++;
			b->lsp_mute_ = low;
		}
		break;
	case H8500_PORT6:
		if ((ddr & 0x01) && b->lcd_line_)
		{
			b->lcd_lit_ = (data & 0x01) != 0;
			b->update_display();
		}
		break;
	case H8500_PORT4:
		if ((ddr & 0x04) && b->has_panel_)
			b->mute_ = !(data & 0x04);
		if (ddr & 0x01)
			b->sub.reset_w((data & 0x01) != 0);
		break;
	default:
		break;
	}
}

uint16_t Sc88Family::bus_read_adc(void *user, int channel)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if (channel == 0)
		return 0x2a0;
	return b->computer_switch_ != SCEMU_COMPUTER_MIDI ? 0x3ff : 0;
}

void Sc88Family::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if (!b->has_panel_ && channel == H8500_SCI1 && b->midi_out_)
		b->midi_out_(SC_MIDI_IN_A, &byte, 1, b->midi_out_user_);
}

/* ---------------------------------------------------------------- lifetime */

bool Sc88Family::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	const Model *model = model_;
	midi_.init(SC88_MIDI_PORTS, SC88_SAMPLE_RATE);
	jit_.init(config);

	map_ = *model->map;
	has_lsp_ = model->lsp;
	has_panel_ = model->panel;
	lcd_line_ = model->lcd_line;

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	sram_size_ = model->sram_size;
	sram.reset(new (std::nothrow) uint8_t[sram_size_]());
	if (!sram)
		return false;

	program_rom_size_ = model->program_size;
	program_rom.reset(new (std::nothrow) uint8_t[program_rom_size_]);
	if (!program_rom)
		return false;
	memcpy(program_rom.get(), roms->program_rom, program_rom_size_);
	if (model->program_word_swapped)
	{
		for (size_t n = 0; n + 1 < program_rom_size_; n += 2)
		{
			uint8_t t = program_rom[n];
			program_rom[n] = program_rom[n + 1];
			program_rom[n + 1] = t;
		}
	}

	if (!wave.take(model->waves, roms))
		return false;
	rom_id_ = wave_hash_add(id, wave.data, wave.size);

	H8500::Bus bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	if (model->map == &MAP_SC88)
	{
		cpu.map(0x000000, 0x8000, program_rom.get(), false);
		cpu.map(0x008000, 0x8000, sram.get() + 0x8000, true);
		cpu.map(0x010000, (uint32_t)program_rom_size_ - 0x10000, program_rom.get() + 0x10000, false);
	}
	else
		cpu.map(0x000000, program_rom_size_, program_rom.get(), false);
	cpu.map(map_.sram_base, sram_size_, sram.get(), true);
#ifdef SCEMU_H8500_JIT
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter || (getenv("SCEMU_H8500_JIT") && !atoi(getenv("SCEMU_H8500_JIT"))))
		cpu.jit_enabled = false;
#endif

	Xp::Link link = { xp_irq, has_lsp_ ? xp_port_out : nullptr, has_lsp_ ? xp_port_a_in : nullptr, nullptr, this };
	wave_space.init(8, space_pulled_up, this);
	wave_map_selects(&wave_space, wave.data, wave.size, model->wave_select);
	if (model->circuit)
		analog_out.init(model->circuit, model->circuit->phases > 1 ? (void *)&analog_phased_ : (void *)&analog_model_);
	if (!xp.init(&link, &jit_, &wave_space.bus))
		return false;

	if (has_lsp_)
	{
		if (!lsp.init(&jit_))
			return false;
	}

	hd44780.init();
	ga.init(&hd44780, ga_irq, this);
	sub.init(sub_irq, sub_midi_out, this);
	sub.listening = sub_listening;
	sub.xg = model->xg;
	sub.strobes_low = model->strobes_low;
	sub.raw_45 = model->raw_45;
	return true;
}

void Sc88Family::reset()
{
	cpu_half_cycles_ = 0;
	xp_int_ = false;
	mute_ = has_panel_;
	lsp_mute_ = true;
	lsp_falls_ = 0;
	lcd_lit_ = true;
	lcd_powered_ = false;
	frame_ = 0;
	analog_out.reset();
	midi_.reset();
	xp.reset();
	if (has_lsp_)
		lsp.reset();
	hd44780.reset();
	glass.reset();
	ga.reset();
	sub.reset();
	cpu.reset();
}

/* ---------------------------------------------------------------- the frame */

bool Sc88Family::midi_take(void *user, int port, uint8_t byte)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	if (b->has_panel_)
	{
		if (!b->sub.ready())
			return false;
		b->sub.midi_byte(port, byte);
		return true;
	}
	if (b->cpu.sci[port].rx_pending)
		return false;
	b->cpu.sci_rx(port, byte);
	return true;
}

void Sc88Family::deliver_midi()
{
	midi_.deliver(frame_, midi_take, this);
}

/* one DAC on SDOC, the frame half picking left or right; the Pro's OUTPUT2 is the pair after it, on SDOD */
int32_t Sc88Family::dac_word(int pair, int channel) const
{
	if (mute_)
		return 0;
	return xp.output((pair ? 4 : 2) + channel);
}

void Sc88Family::run_frame()
{
	const uint32_t rate = xp.frame_rate;
	midi_.set_rate(rate);
	deliver_midi();
	hd44780.advance(1000000000u / rate);

	cpu_half_cycles_ += xp_per_frame(SC88_H8_HALF_CYCLES_PER_FRAME, rate);
	int cycles = cpu_half_cycles_ >> 1;
	cpu_half_cycles_ &= 1;
	int ran = cpu.run(cycles);
	if (ran > cycles)
		cpu_half_cycles_ -= (uint32_t)(ran - cycles) * 2;

	if (has_panel_)
	{
		sub.frame();
		ga.frame();
	}
	xp.run_frame();
	if (analog_out.on)
	{
		const int32_t words[4] = { dac_word(0, 0), dac_word(0, 1), dac_word(1, 0), dac_word(1, 1) };
		analog_out.run(words, rate);
	}
	frame_++;
}

bool Sc88Family::idle() const
{
	return has_panel_ ? !mute_ : lsp_falls_ >= 2;
}

/* Matrix position of each button: strobe row and return bit. */
static const struct { scemu_button_t button; uint8_t row, bit; } KEYS[] = {
	{ SCEMU_BUTTON_ALL, 0, 6 }, { SCEMU_BUTTON_MUTE, 0, 5 }, { SCEMU_BUTTON_SC55_MAP, 0, 2 },
	{ SCEMU_BUTTON_SC88_MAP, 0, 1 }, { SCEMU_BUTTON_PREVIEW, 0, 7 }, { SCEMU_BUTTON_PART_LEFT, 2, 6 },
	{ SCEMU_BUTTON_PART_RIGHT, 1, 6 }, { SCEMU_BUTTON_INSTRUMENT_LEFT, 0, 3 },
	{ SCEMU_BUTTON_INSTRUMENT_RIGHT, 0, 4 }, { SCEMU_BUTTON_LEVEL_LEFT, 2, 4 }, { SCEMU_BUTTON_LEVEL_RIGHT, 2, 5 },
	{ SCEMU_BUTTON_PAN_LEFT, 1, 4 }, { SCEMU_BUTTON_PAN_RIGHT, 1, 5 }, { SCEMU_BUTTON_REVERB_LEFT, 2, 2 },
	{ SCEMU_BUTTON_REVERB_RIGHT, 2, 3 }, { SCEMU_BUTTON_CHORUS_LEFT, 1, 2 }, { SCEMU_BUTTON_CHORUS_RIGHT, 1, 3 },
	{ SCEMU_BUTTON_KEY_SHIFT_LEFT, 2, 0 }, { SCEMU_BUTTON_KEY_SHIFT_RIGHT, 2, 1 },
	{ SCEMU_BUTTON_MIDI_CH_LEFT, 1, 0 }, { SCEMU_BUTTON_MIDI_CH_RIGHT, 1, 1 }, { SCEMU_BUTTON_USER_INST, 3, 0 },
	{ SCEMU_BUTTON_SELECT, 3, 1 }, { SCEMU_BUTTON_EDIT1_LEFT, 3, 2 }, { SCEMU_BUTTON_EDIT1_RIGHT, 3, 3 },
	{ SCEMU_BUTTON_EDIT2_LEFT, 3, 4 }, { SCEMU_BUTTON_EDIT2_RIGHT, 3, 5 }, { SCEMU_BUTTON_EDIT3_LEFT, 3, 6 },
	{ SCEMU_BUTTON_EDIT3_RIGHT, 3, 7 }
};

void Sc88Family::button(scemu_button_t button, bool down)
{
	button = sc_button(button);
	if (!has_panel_)
		return;
	for (size_t n = 0; n < sizeof(KEYS) / sizeof(KEYS[0]); n++)
		if (KEYS[n].button == button)
			sub.set_key(KEYS[n].row, KEYS[n].bit, down);
}

/* the SC-88VL's POWER/STANDBY key is SW401, the position its siblings leave free */
void Sc88vl::button(scemu_button_t button, bool down)
{
	if (sc_button(button) == SCEMU_BUTTON_POWER)
	{
		sub.set_key(0, 0, down);
		return;
	}
	Sc88::button(button, down);
}

void Sc88Family::matrix_key(int row, int bit, bool down)
{
	if (has_panel_)
		sub.set_key(row, bit, down);
}

/* ---------------------------------------------------------------- the board as the API sees it */

template <class B> std::unique_ptr<B> Sc88Family::make(const scemu_roms_t *roms, const scemu_config_t *config,
                                                        const char **error)
{
	std::unique_ptr<B> b(new (std::nothrow) B());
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

const BoardType Sc88::type = { Sc88::validate_roms, nullptr, Sc88::create };
const BoardType Sc88vl::type = { Sc88vl::validate_roms, nullptr, Sc88vl::create };
const BoardType Sc88Pro::type = { Sc88Pro::validate_roms, nullptr, Sc88Pro::create };
const BoardType VegsPro::type = { VegsPro::validate_roms, nullptr, VegsPro::create };
const BoardType Sc880::type = { Sc880::validate_roms, nullptr, Sc880::create };

std::unique_ptr<Board> Sc88::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<Sc88>(roms, config, error);
}

std::unique_ptr<Board> Sc88vl::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc88vl> b = make<Sc88vl>(roms, config, error);
	/* the SC-88VL's main board straps return SD7 to strobe SSC2, which selects its own chord table */
	if (b)
		b->sub.set_key(2, 7, true);
	return b;
}

std::unique_ptr<Board> Sc88Pro::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<Sc88Pro>(roms, config, error);
}

std::unique_ptr<Board> VegsPro::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<VegsPro>(roms, config, error);
}

std::unique_ptr<Board> Sc880::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc880> b = make<Sc880>(roms, config, error);
	if (b)
		b->ga.glass = &b->glass;
	return b;
}

uint64_t Sc88Family::frame() const { return frame_; }
uint64_t Sc88Family::rom_id() const { return rom_id_; }
uint32_t Sc88Family::sample_rate() const { return xp.frame_rate; }
int Sc88Family::output_count() const { return has_lsp_ ? 2 : 1; }

int32_t Sc88Family::output(int pair, int channel) const
{
	return analog_out.on && pair * 2 < analog_out.circuit->outputs ? analog_out.out[pair * 2 + channel] : dac_word(pair, channel);
}

bool Sc88Family::phased() const { return analog_out.on && analog_out.circuit->phases > 1 && xp.frame_rate == (uint32_t)analog_out.circuit->rate; }

int Sc88Family::output_phases() const { return phased() ? analog_out.circuit->phases : 1; }

int32_t Sc88Family::output_at(int pair, int channel, int phase) const
{
	if (analog_out.aside)
		return output(pair, channel);
	const int outputs = analog_out.circuit->outputs;
	return pair * 2 < outputs ? analog_out.out[phase * outputs + pair * 2 + channel] : dac_word(pair, channel);
}

analog::Stage *Sc88Family::analog() { return &analog_out; }

MidiQueue *Sc88Family::midi() { return &midi_; }

void Sc88Family::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

void Sc88Family::set_active_sensing(bool on)
{
	sub.sense_out_on = on;
}

void Sc88Family::set_computer_switch(scemu_computer_switch_t sw) { computer_switch_ = sw; }

/* The eight data lines are the same lamps on all three, and the second common is not:
   the SC-88Pro's drives its lens's red die, the SC-88VL's its STANDBY lamp, and the
   SC-88 leaves it parked. */
uint32_t Sc88Family::leds() const { return ga.leds & 0xff; }
uint32_t Sc88Pro::leds() const { return ga.leds; }
uint32_t VegsPro::leds() const { return Sc88Family::leds(); }

uint32_t Sc88vl::leds() const
{
	const uint32_t lamps = ga.leds;
	return (lamps & 0xff) | ((lamps & 0x100) ? 1u << SCEMU_SC_LED_STANDBY : 0);
}

uint32_t Sc880::leds() const { return ga.regs[0x00] | (uint32_t)(~ga.regs[0x01] & 3) << 8; }

const scemu_lcd_t *Sc88Family::lcd() { return &hd44780.out; }
void Sc88Family::lcd_ack() { hd44780.out.changed = false; }
scemu_display_kind_t Sc88Family::display_kind() const { return SCEMU_DISPLAY_CANVAS; }

size_t Sc88Family::nvram_size() const { return sram_size_; }

size_t Sc88Family::nvram_get(void *buffer, size_t size) const
{
	if (size < sram_size_)
		return 0;
	memcpy(buffer, sram.get(), sram_size_);
	return sram_size_;
}

bool Sc88Family::nvram_set(const void *buffer, size_t size)
{
	if (size != sram_size_)
		return false;
	memcpy(sram.get(), buffer, sram_size_);
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Sc88Family::state_restored(void *user)
{
	Sc88Family *b = static_cast<Sc88Family *>(user);
	b->display_restored();
	b->cpu.set_irq(H8500_IRQ1, b->xp_int_);
	return true;
}

void Sc88Family::state_register(StateRegistry *reg)
{
	reg->add_flags(has_lsp_ ? 1 : 0);

	reg->chunk("BRD ");
	reg->var(1, cpu_half_cycles_);
	reg->flag(2, xp_int_);
	reg->flag(3, mute_);
	reg->flag(4, lsp_mute_);
	reg->var(5, lsp_falls_);
	reg->var(6, computer_switch_);
	reg->var(7, frame_);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), sram_size_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("XP  ");
	xp.state(reg);

	if (has_lsp_)
	{
		reg->chunk("LSP ");
		lsp.state_register(reg);
	}

	reg->chunk("GA  ");
	reg->array(1, ga.regs);
	reg->var(2, ga.int_pending);
	reg->var(3, ga.int_mask);
	reg->var(4, ga.leds);
	reg->array(5, ga.lcd_fifo);
	reg->var(6, ga.lcd_fifo_count);
	reg->flag(7, ga.lcd_command_pending);
	reg->var(8, ga.lcd_busy_frames);

	reg->chunk("LCD ");
	hd44780.state(reg);

	if (ga.glass)
	{
		reg->chunk("GLAS");
		glass.state(reg);
	}

	reg->chunk("SUB ");
	sub.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* the CPU's mapped memory (the program ROM and the SRAM), a byte an address; no wave space */
void Sc88Family::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	(void)width;
	if (space != SCEMU_SPACE_PROGRAM)
		return;
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		for (int r = 0; r < cpu.region_count; r++)
		{
			const H8500::Region *g = &cpu.regions[r];
			if (a >= g->base && a - g->base < g->size)
			{
				buffer[n] = g->data[a - g->base];
				break;
			}
		}
	}
}

/* ---------------------------------------------------------------- the SC-880's panel */

/* a dial pulse held this long, and as long again between two: the firmware loses steps below about 50 ms */
constexpr int DIAL_PULSE_MS = 60;

/* each detent a pulse on IRQ3 with the direction on port 6 bit 0, held and then let go */
void Sc880::dial_frame()
{
	const uint32_t pulse = xp.frame_rate * DIAL_PULSE_MS / 1000;
	if (dial_frames_)
	{
		if (--dial_frames_ == pulse)
		{
			cpu.set_irq(H8500_IRQ3, false);
		}
		return;
	}
	if (!dial_steps_)
		return;
	const bool up = dial_steps_ > 0;
	dial_steps_ += up ? -1 : 1;
	dial_phase_ = up;
	cpu.set_irq(H8500_IRQ3, true);
	dial_frames_ = 2 * pulse;
}

void Sc880::run_frame()
{
	Sc88Pro::run_frame();
	dial_frame();
	if (glass.changed)
	{
		glass.changed = false;
		generation_++;
	}
}

void Sc880::dial(int steps) { dial_steps_ += steps; }

/* each key's strobe row and return bit; VALUE+ and VALUE- are INC and DEC here, and the dial's turn is not a key */
static const MatrixKey SC880_KEYS[] = {
	{ SCEMU_BUTTON_WRITE, matrix_key(0, 0) }, { SCEMU_BUTTON_ENTER, matrix_key(0, 1) },
	{ SCEMU_BUTTON_INFO, matrix_key(0, 2) }, { SCEMU_BUTTON_EXIT, matrix_key(0, 3) },
	{ SCEMU_BUTTON_INC, matrix_key(0, 4) }, { SCEMU_BUTTON_PREVIEW, matrix_key(0, 6) },
	{ SCEMU_BUTTON_VALUE, matrix_key(0, 7) },
	{ SCEMU_BUTTON_TONE, matrix_key(1, 0) }, { SCEMU_BUTTON_SYSTEM, matrix_key(1, 1) },
	{ SCEMU_BUTTON_RHYTHM, matrix_key(1, 2) }, { SCEMU_BUTTON_UTILITY, matrix_key(1, 3) },
	{ SCEMU_BUTTON_DEC, matrix_key(1, 4) },
	{ SCEMU_BUTTON_PERFORM, matrix_key(2, 0) }, { SCEMU_BUTTON_EFFECTS, matrix_key(2, 1) },
	{ SCEMU_BUTTON_EFFECTS_ON_OFF, matrix_key(2, 1) },
	{ SCEMU_BUTTON_PATCH, matrix_key(2, 2) }, { SCEMU_BUTTON_EDIT, matrix_key(2, 3) },
	{ SCEMU_BUTTON_CURSOR_RIGHT, matrix_key(2, 4) },
	{ SCEMU_BUTTON_PART_LEFT, matrix_key(3, 0) }, { SCEMU_BUTTON_CURSOR_LEFT, matrix_key(3, 1) },
	{ SCEMU_BUTTON_CURSOR_UP, matrix_key(3, 2) },
	{ SCEMU_BUTTON_CURSOR_DOWN, matrix_key(3, 3) }, { SCEMU_BUTTON_PART_RIGHT, matrix_key(3, 4) },
};

void Sc880::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(SC880_KEYS), button);
	if (code >= 0)
		matrix_key(code >> 3, code & 7, down);
}

const scemu_lcd_t *Sc880::lcd()
{
	graphic_.display_on = glass.display_on;
	return &graphic_;
}

/* the glass: 34 lines of 17 bytes, the first two its digits' commons, the dots below them */
constexpr int GLASS_COLUMNS = 17;
constexpr int GLASS_DIGIT_LINES = 2;
constexpr int GLASS_LINES = 34;
constexpr int GLASS_DIGITS = 25;

bool Sc880::bitmap(uint8_t *frame)
{
	for (int line = GLASS_DIGIT_LINES; line < GLASS_LINES; line++)
		for (int col = 0; col < GLASS_COLUMNS; col++)
		{
			const uint8_t dots = glass.display_on ? glass.shown(line, col) : 0;
			uint8_t *out = frame + (size_t)(line - GLASS_DIGIT_LINES) * GLASS_COLUMNS * 8 + col * 8;
			for (int x = 0; x < 8; x++)
				out[x] = dots & (0x80 >> x) ? 255 : 0;
		}
	return true;
}

core::Size Sc880::bitmap_size() const
{
	return { GLASS_COLUMNS * 8, GLASS_LINES - GLASS_DIGIT_LINES };
}

uint32_t Sc880::bitmap_generation() const { return generation_; }
scemu_display_kind_t Sc880::display_kind() const { return SCEMU_DISPLAY_GRAPHIC; }

/* Two digit slots a byte column, the high nibble first, its four columns segments a g c b on line 0 and f e d and the
 * eighth on line 1; byte columns 0, 4, 8 and 12 and the last column's low half reach no digit (inferred: every digit
 * seen lit fits it) */
int Sc880::segments(uint8_t *digits, int max) const
{
	int n = 0;
	for (int col = 0; col < GLASS_COLUMNS; col++)
	{
		if (!(col & 3) && col != GLASS_COLUMNS - 1)
			continue;
		for (int half = 0; half < 2 && n < GLASS_DIGITS; half++)
		{
			const int shift = half ? 0 : 4;
			const uint8_t c0 = glass.display_on ? (uint8_t)(glass.shown(0, col) >> shift) : 0;
			const uint8_t c1 = glass.display_on ? (uint8_t)(glass.shown(1, col) >> shift) : 0;
			const uint8_t d = ((c0 >> 3) & 1) | ((c0 & 1) << 1) | (((c0 >> 1) & 1) << 2) | (((c1 >> 1) & 1) << 3)
				| (((c1 >> 2) & 1) << 4) | (((c1 >> 3) & 1) << 5) | (((c0 >> 2) & 1) << 6) | ((c1 & 1) << 7);
			if (n < max)
				digits[n] = d;
			n++;
		}
	}
	return n;
}

/* ---------------------------------------------------------------- the models */

namespace
{

#define SC_ONE SCEMU_PAIRS(OUT_ONE, 1), SCEMU_OUT_JACKS(OUT_JACKS_LR), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)
/* the SC-880's phone jacks: its board not read, taken as the SC-88Pro's, without contacts */
const scemu_jack_t OUT_JACKS_SC880[] = { { "OUTPUT 1 L (MONO)", "out-1-l", 0, 0, -1 }, { "OUTPUT 1 R", "out-1-r", 0, 1, -1 },
                                         { "OUTPUT 2 L (MONO)", "out-2-l", 1, 0, -1 }, { "OUTPUT 2 R", "out-2-r", 1, 1, -1 } };

#define SC_TWO(jacks) SCEMU_PAIRS(OUT_TWO, 2), SCEMU_OUT_JACKS(jacks), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)
#define SC_TWO_HEADLESS SCEMU_PAIRS(OUT_TWO, 2), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)

const Model MODELS[] = {
	{ 3, { SCEMU_MODEL("sc88", "SC-88", "SC-88"), .emulated = true, SC_ONE, SCEMU_ANALOG(analog::standard_variants) },
	  &Sc88::type, 10, 0, 0, true, false, true },
	{ 4, { SCEMU_MODEL("sc88vl", "SC-88VL", "SC-88"), .emulated = true, SC_ONE, SCEMU_ANALOG(analog::standard_variants) },
	  &Sc88vl::type, 11, 0, 0, true, false, true },
	{ 5, { SCEMU_MODEL("xpgs", "XP-GS", "SC-88"), .emulated = false, .headless = true },
	  nullptr, 17, 0, 0, false, false, false },
	{ 6, { SCEMU_MODEL("sc88pro", "SC-88Pro", "SC-88Pro"), .emulated = true, SC_TWO(OUT_JACKS_TWO), SCEMU_ANALOG(analog::standard_variants) },
	  &Sc88Pro::type, 12, 0, 0, true, false, true },
	{ 7, { SCEMU_MODEL("vegspro", "VE-GS Pro", "SC-88Pro"), .emulated = true, .headless = true, SC_TWO_HEADLESS },
	  &VegsPro::type, 13, 0, 0, true, false, true },
	{ 8, { SCEMU_MODEL("sc880", "SC-880", "SC-88Pro"), .emulated = true, SC_TWO(OUT_JACKS_SC880), SCEMU_ANALOG(analog::standard_variants) },
	  &Sc880::type, 18, 0, 0, true, false, true },
};

#undef SC_ONE
#undef SC_TWO
#undef SC_TWO_HEADLESS

}

extern const Models sc88_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
