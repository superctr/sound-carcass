#include <cstdlib>
#include <cstring>
#include <new>
#include "board/sc8820.h"
#include "board/board_shared.h"
#include "scemu/scemu_internal.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr int PE_MUTE_RELEASE = 0x0200;
constexpr int PE_POWER_LAMP = 0x0010;
constexpr int PE_MAP_KEY = 0x0040;
constexpr int PE_PREVIEW_KEY = 0x0080;
constexpr int PE_ROW0 = 0x8000;
constexpr int PE_ROW1 = 0x4000;
constexpr int PA_ROW2 = 0x8000;
constexpr int PE_COLUMNS = 0x000f;
constexpr int PE_IDLE_PINS = 0x00c0;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Sc8820::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != SC8820_BOOT_ROM_SIZE)
		return "CPU ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != SC8820_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	if (roms->tone_rom || roms->tone_rom_size)
		return "the SC-8820 has no separate tone flash";
	return WAVE_SET_SC8820.check(roms);
}

/* ---------------------------------------------------------------- the panel */

static void panel_update(Sc8820::Panel *p)
{
	static const uint8_t COLUMN_LED[SC8820_PANEL_ROWS][4] =
	{
		{ SCEMU_SC_LED_PART_A2, SCEMU_SC_LED_PART_A1, SCEMU_SC_LED_PART_A4, SCEMU_SC_LED_PART_A3 },
		{ SCEMU_SC_LED_PART_B2, SCEMU_SC_LED_PART_B1, SCEMU_SC_LED_PART_B4, SCEMU_SC_LED_PART_B3 },
		{ SCEMU_SC_LED_MAP, 0, SCEMU_SC_LED_USB, 0 },
	};
	uint32_t leds = 0;
	for (int row = 0; row < SC8820_PANEL_ROWS; row++)
		for (int column = 0; column < 4; column++)
			if (((p->column[row] >> column) & 1) && COLUMN_LED[row][column])
				leds |= 1u << COLUMN_LED[row][column];
	if (!(p->pe & PE_POWER_LAMP))
		leds |= 1u << SCEMU_SC_LED_POWER;
	p->leds = leds;
}

static void panel_sample(Sc8820::Panel *p)
{
	const bool row[SC8820_PANEL_ROWS] = { !(p->pe & PE_ROW0), !(p->pe & PE_ROW1), !(p->pa & PA_ROW2) };
	for (int n = 0; n < SC8820_PANEL_ROWS; n++)
		if (row[n])
			p->column[n] = p->pe & PE_COLUMNS;
	panel_update(p);
}

static void panel_frame(Sc8820::Panel *p)
{
	if (p->written)
	{
		p->written = false;
		return;
	}
	panel_sample(p);
}

/* the keys are the host's, held through a reset as through the power switch */
static void panel_reset(Sc8820::Panel *p)
{
	const bool map_key = p->map_key, preview_key = p->preview_key;
	memset(p, 0, sizeof(*p));
	p->pe = 0xffff;
	p->pa = 0xffff;
	p->map_key = map_key;
	p->preview_key = preview_key;
}

/* ---------------------------------------------------------------- the USB controller's mailboxes */

/* the controller's two events are edges on IRQ2 (a byte waits in UIPC(1)) and IRQ1 (UIPC(0) took
 * the byte), which the CPU latches */
void Sc8820::uipc_rx_event(void *user)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	b->cpu.set_irq(SH2_IRQ2, true);
	b->cpu.set_irq(SH2_IRQ2, false);
}

void Sc8820::uipc_tx_event(void *user)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	b->cpu.set_irq(SH2_IRQ1, true);
	b->cpu.set_irq(SH2_IRQ1, false);
}

void Sc8820::uipc_midi_out(void *user, int port, const uint8_t *bytes, size_t count)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	b->midi_.send(port, bytes, count);
}

scemu_computer_switch_t Sc8820::uipc_computer_switch(void *user)
{
	return static_cast<Sc8820 *>(user)->computer_switch_;
}

/* ---------------------------------------------------------------- the chip's wiring */

void Sc8820::xp_irq(void *user, bool state)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	b->cpu.set_irq(SH2_IRQ0, state);
}

/* the one chip puts the insertion effect on the lines the SC-8850 keeps for the link between its
 * two: the send leaves on port B and the return comes back on port A */
void Sc8820::xp_port_out(void *user, int port, int32_t word)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	if ((port >> 1) != XP_PORT_B)
		return;
	b->lsp.serial_write(port & 1, word);
	if (port & 1)
		b->lsp.run_sample();
}

int32_t Sc8820::xp_port_a_in(void *user, int strobe)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	return -(b->lsp.serial_read(strobe & 1) >> 8);
}

/* ---------------------------------------------------------------- the SH-2's bus */

enum { DEV_NONE, DEV_DRAM, DEV_UIPC0, DEV_UIPC1, DEV_LSP, DEV_XP, DEV_FLASH };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address & 0x01000000)
	{
		*offset = address & (SC8820_DRAM_SIZE - 1);
		return DEV_DRAM;
	}
	if (address - SC8820_PROGRAM_ROM_BASE < SC8820_PROGRAM_ROM_SIZE)
	{
		*offset = address - SC8820_PROGRAM_ROM_BASE;
		return DEV_FLASH;
	}
	switch ((address >> 22) & 3)
	{
	case 1:
		switch ((address >> 18) & 0xf)
		{
		case 0x4: *offset = address & 0xf; return DEV_LSP;
		case 0x5: *offset = address & 1; return DEV_UIPC0;
		case 0x6: *offset = address & 1; return DEV_UIPC1;
		default: return DEV_NONE;
		}
	case 2:
		*offset = address & 0x3fff;
		return (address & 0xffc000) == 0x00900000 ? DEV_XP : DEV_NONE;
	default:
		return DEV_NONE;
	}
}

uint8_t Sc8820::bus_read8(void *user, uint32_t address)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:  return b->dram[offset];
	case DEV_UIPC0: return b->uipc.read(0, offset);
	case DEV_UIPC1: return b->uipc.read(1, offset);
	case DEV_LSP:   return b->lsp.read(offset);
	case DEV_XP:
	{
		const uint16_t word = b->xp.read(offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (address & 1) ? word : word >> 8;
	}
	case DEV_FLASH:
	{
		const uint16_t word = b->flash.read(offset);
		return (address & 1) ? word : word >> 8;
	}
	default:        return 0;
	}
}

uint16_t Sc8820::bus_read16(void *user, uint32_t address)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:  return (b->dram[offset] << 8) | b->dram[offset + 1];
	case DEV_XP:    return b->xp.read(offset >> 1, 0xffff);
	case DEV_FLASH: return b->flash.read(offset);
	case DEV_NONE:  return 0;
	default:        return (bus_read8(user, address) << 8) | bus_read8(user, address + 1);
	}
}

void Sc8820::flash_bus_write(uint32_t offset, uint16_t data)
{
	Flash *f = &flash;
	f->write(offset, data);
	if (cpu.bypass(f->data, !f->in_array()))
		cpu.jit_remap();
	if (f->erased)
	{
		f->erased = false;
		code_flush_pending_ = true;
	}
}

void Sc8820::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = data;
		b->cpu.jit_written(0x01000000 + offset, 1);
		break;
	case DEV_LSP:   b->lsp.write(offset, data); b->tg_written_ = b->frame_; break;
	case DEV_UIPC0: b->uipc.write(0, offset, data); break;
	case DEV_UIPC1: b->uipc.write(1, offset, data); break;
	case DEV_XP:    b->xp.write(offset >> 1, data * 0x101, (address & 1) ? 0x00ff : 0xff00); b->tg_written_ = b->frame_; break;
	case DEV_FLASH: b->flash_bus_write(offset, data); break;
	default: break;
	}
}

void Sc8820::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = data >> 8;
		b->dram[offset + 1] = data;
		b->cpu.jit_written(0x01000000 + offset, 2);
		break;
	case DEV_XP:
		b->xp.write(offset >> 1, data, 0xffff);
		b->tg_written_ = b->frame_;
		break;
	case DEV_FLASH:
		b->flash_bus_write(offset, data);
		break;
	case DEV_NONE:
		break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

uint16_t Sc8820::bus_read_port(void *user, int port)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	if (port != SH2_PORT_E)
		return 0;
	return PE_IDLE_PINS & ~(b->panel_.map_key ? PE_MAP_KEY : 0) & ~(b->panel_.preview_key ? PE_PREVIEW_KEY : 0);
}

void Sc8820::bus_write_port(void *user, int port, uint16_t data, uint16_t ior)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	if (port == SH2_PORT_E)
	{
		if (ior & PE_MUTE_RELEASE)
			b->mute_ = !(data & PE_MUTE_RELEASE);
		b->panel_.pe = (data & ior) | ~ior;
		b->panel_.written = true;
		panel_update(&b->panel_);
	}
	else if (port == SH2_PORT_A)
	{
		b->panel_.pa = (data & ior) | ~ior;
		b->panel_.written = true;
	}
}

void Sc8820::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(SC_MIDI_IN_A, &byte, 1);
}

/* ---------------------------------------------------------------- lifetime */

bool Sc8820::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_SC8820], &analog_model_);
	midi_.init(&cpu, SC8820_MIDI_PORTS, SC8820_SAMPLE_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	boot_rom.reset(new (std::nothrow) uint8_t[SC8820_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[SC8820_PROGRAM_ROM_SIZE]);
	dram.reset(new (std::nothrow) uint8_t[SC8820_DRAM_SIZE]());
	if (!boot_rom || !program_rom || !dram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, SC8820_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, SC8820_PROGRAM_ROM_SIZE);
	flash.init(program_rom.get(), SC8820_PROGRAM_ROM_SIZE, SC8820_FLASH_DEVICE);

	if (!wave_.take(&WAVE_SET_SC8820, roms))
		return false;
	rom_id_ = wave_hash_add(id, wave_.data, wave_.size);

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, bus_write_port, nullptr, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.map(0x00000000, SC8820_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(SC8820_PROGRAM_ROM_BASE, SC8820_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.map(0x01000000, SC8820_DRAM_SIZE, dram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xp::Link link = { xp_irq, xp_port_out, xp_port_a_in, nullptr, this };
	wave_space.init(8, space_pulled_up, this);
	wave_map_selects(&wave_space, wave_.data, wave_.size, 0x1000000);
	if (!xp.init(&link, &jit_, &wave_space.bus))
		return false;
	if (!lsp.init(&jit_))
		return false;
	Uipc::Link uipc_link = { uipc_rx_event, uipc_tx_event, uipc_midi_out, uipc_computer_switch, this };
	uipc.init(&uipc_link, true);
	return true;
}

void Sc8820::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	mute_ = true;
	frame_ = 0;
	tg_written_ = 0;
	code_flush_pending_ = false;
	uipc.reset();
	midi_.queue.reset();
	xp.reset();
	lsp.reset();
	flash.reset();
	panel_reset(&panel_);
	cpu.bypass(nullptr, false);
	cpu.jit_remap();
	cpu.reset();
}

/* ---------------------------------------------------------------- the frame */

/* the one jack is port A; on the USB position the controller carries A and B, and whatever else
 * is offered goes where the firmware puts a cable it has no group for */
bool Sc8820::midi_take(void *user, int port, uint8_t byte)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	if (b->uipc.host)
		return b->uipc.offer(port, byte);
	if (port != SC_MIDI_IN_A)
		return true;
	return b->midi_.receive(SH2_SCI0, byte);
}

void Sc8820::deliver_midi()
{
	midi_.queue.unpaced = uipc.host;
	midi_.queue.deliver(frame_, midi_take, this);
}

void Sc8820::run_frame()
{
	const uint32_t rate = xp.frame_rate;
	midi_.queue.set_rate(rate);
	deliver_midi();

	const int cycles = xp_per_frame(SC8820_SH2_CYCLES_PER_FRAME, rate) - cpu_overshoot_;
	const int ran = cpu.run(cycles);
	if (code_flush_pending_)
	{
		code_flush_pending_ = false;
		cpu.jit_flush();
	}
	cpu_overshoot_ = ran > cycles ? (uint32_t)(ran - cycles) : 0;

	panel_frame(&panel_);
	uipc.frame();
	xp.run_frame();
	if (analog_out.on)
	{
		int32_t words[2];
		for (int n = 0; n < 2; n++)
			words[n] = xp.output(4 + n);
		analog_out.run(words, xp.frame_rate);
	}
	frame_++;
}

bool Sc8820::idle() const
{
	return !mute_ && frame_ - tg_written_ >= SC8820_IDLE_FRAMES;
}

void Sc8820::button(scemu_button_t button, bool down)
{
	button = sc_button(button);
	if (button == SCEMU_BUTTON_MAP)
		panel_.map_key = down;
	else if (button == SCEMU_BUTTON_PREVIEW)
		panel_.preview_key = down;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sc8820::type = { Sc8820::validate_roms, nullptr, Sc8820::create };

std::unique_ptr<Board> Sc8820::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sc8820> b(new (std::nothrow) Sc8820());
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

uint64_t Sc8820::frame() const
{
	return frame_;
}
uint64_t Sc8820::rom_id() const
{
	return rom_id_;
}
uint32_t Sc8820::sample_rate() const
{
	return xp.frame_rate;
}
int Sc8820::output_count() const
{
	return 1;
}

/* the chip's program puts the one DAC on words 4 and 5 */
int32_t Sc8820::output(int pair, int channel) const
{
	(void)pair;
	if (mute_)
		return 0;
	return analog_out.on ? analog_out.out[channel] : xp.output(4 + channel);
}

analog::Stage *Sc8820::analog()
{
	return &analog_out;
}

MidiQueue *Sc8820::midi()
{
	return &midi_.queue;
}
void Sc8820::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}
void Sc8820::set_computer_switch(scemu_computer_switch_t sw)
{
	computer_switch_ = sw;
}
uint32_t Sc8820::leds() const
{
	return panel_.leds;
}

/* the flash is never written by the firmware: no settings memory */
size_t Sc8820::nvram_size() const
{
	return 0;
}
size_t Sc8820::nvram_get(void *buffer, size_t size) const
{
	(void)buffer;
	(void)size;
	return 0;
}
bool Sc8820::nvram_set(const void *buffer, size_t size)
{
	(void)buffer;
	(void)size;
	return false;
}

/* ---------------------------------------------------------------- the state */

bool Sc8820::state_restored(void *user)
{
	Sc8820 *b = static_cast<Sc8820 *>(user);
	b->cpu.bypass(b->flash.data, !b->flash.in_array());
	b->cpu.jit_flush();
	return true;
}

void Sc8820::state_register(StateRegistry *reg)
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
	reg->block(1, dram.get(), SC8820_DRAM_SIZE);

	reg->chunk("XP  ");
	xp.state(reg);

	reg->chunk("LSP ");
	lsp.state_register(reg);

	reg->chunk("FLSH");
	flash.state(reg);

	reg->chunk("UIPC");
	uipc.state(reg);

	reg->chunk("PNL2");
	reg->var(1, panel_.pe);
	reg->var(2, panel_.pa);
	reg->flag(3, panel_.written);
	reg->array(4, panel_.column);
	reg->flag(5, panel_.map_key);
	reg->flag(6, panel_.preview_key);
	reg->var(7, panel_.leds);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the models */

namespace
{

#define SC_ONE SCEMU_PAIRS(OUT_ONE, 1), SCEMU_OUT_JACKS(OUT_JACKS_LR), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE)

const Model MODELS[] = {
	{ 9, { SCEMU_MODEL("sc8820", "SC-8820", "SC-8850"), .emulated = true, SC_ONE, SCEMU_ANALOG(analog::standard_variants), .usb = true, .usb_midi_inputs = 1 },
	  &Sc8820::type, 14, 0, 0, true, false, true },
};

#undef SC_ONE

}

extern const Models sc8820_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
