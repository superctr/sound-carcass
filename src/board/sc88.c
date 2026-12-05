#include <stdlib.h>
#include <string.h>
#include "board/sc88.h"
#include "board/matrix.h"
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

typedef struct rom_layout
{
	size_t program_size;
	bool program_word_swapped;
} rom_layout_t;

static const rom_layout_t LAYOUT[SC_MODEL_COUNT] =
{
	[SC_MODEL_SC88]    = { 0x080000, false },
	[SC_MODEL_SC88VL]  = { 0x080000, true },
	[SC_MODEL_SC88PRO] = { 0x100000, false },
	[SC_MODEL_VEGSPRO] = { 0x100000, true },
	[SC_MODEL_SC880]   = { 0x200000, false },
};

static const sc88_map_t MAP_SC88 = { 0x080000, { 0x008000, 0x0e8000 }, 0x0e0000, 0x0f0000, 0x0fc100, 0 };
static const sc88_map_t MAP_PRO = { 0xc00000, { 0, 0 }, 0xc80000, 0xe00000, 0xefc100, 0xf00000 };

static const wave_set_t *sc88_wave_set(sc_model_t model)
{
	switch (model)
	{
	case SC_MODEL_SC88:
	case SC_MODEL_SC88VL:
		return &WAVE_SET_SC88;
	case SC_MODEL_SC88PRO:
		return &WAVE_SET_SC88PRO;
	default:
		return &WAVE_SET_VEGSPRO;
	}
}

const char *sc88_validate_roms(sc_model_t model, const scemu_roms_t *roms)
{
	if (model < 0 || model >= SC_MODEL_COUNT)
		return "unknown model";
	const rom_layout_t *l = &LAYOUT[model];
	if (!roms || !roms->program_rom)
		return "no program ROM";
	if (roms->program_rom_size != l->program_size)
		return "program ROM has the wrong size";
	return wave_set_check(sc88_wave_set(model), roms);
}

/* ---------------------------------------------------------------- the gate array */

static void ga_update_int(sc88_ga_t *ga)
{
	ga->irq(ga->user, (ga->int_pending & ~ga->int_mask) != 0);
}

void sc88_ga_init(sc88_ga_t *ga, lcd_t *lcd, void (*irq)(void *user, bool state), void *user)
{
	memset(ga, 0, sizeof(*ga));
	ga->lcd = lcd;
	ga->irq = irq;
	ga->user = user;
}

void sc88_ga_reset(sc88_ga_t *ga)
{
	memset(ga->regs, 0, sizeof(ga->regs));
	ga->int_pending = 0;
	ga->int_mask = 0;
	ga->leds = 0;
	ga->lcd_fifo_count = 0;
	ga->lcd_command_pending = false;
	ga->lcd_busy_frames = 0;
	ga_update_int(ga);
}

uint8_t sc88_ga_read(sc88_ga_t *ga, uint32_t offset)
{
	offset &= 0xff;
	if (offset == 0x04)
	{
		const uint8_t active = ga->int_pending & ~ga->int_mask;
		for (int source = 0; source < 8; source++)
		{
			if ((active >> source) & 1)
			{
				ga->int_pending &= (uint8_t)~(1u << source);
				ga_update_int(ga);
				return (uint8_t)(source + 1);
			}
		}
		return 0;
	}
	return ga->regs[offset];
}

static void ga_update_leds(sc88_ga_t *ga)
{
	const uint8_t data = ga->regs[0x00];
	const uint8_t commons = ga->regs[0x01];
	ga->leds = (uint16_t)((commons & 1) ? 0 : data);
	if (commons & 2)
		ga->leds |= 0x100;
}

void sc88_ga_write(sc88_ga_t *ga, uint32_t offset, uint8_t data)
{
	offset &= 0xff;
	ga->regs[offset] = data;
	switch (offset)
	{
	case 0x00:
	case 0x01:
		ga_update_leds(ga);
		break;
	case 0x05:
		ga->int_mask = data;
		ga_update_int(ga);
		break;
	case 0x1e:
	{
		int bytes = ga->lcd_fifo_count;
		if (ga->lcd_command_pending)
		{
			if (ga->glass)
				t6a04_command(ga->glass, ga->regs[0x1f]);
			else
				lcd_command(ga->lcd, ga->regs[0x1f]);
			bytes++;
		}
		for (int i = 0; i < ga->lcd_fifo_count; i++)
		{
			if (ga->glass)
				t6a04_data(ga->glass, ga->lcd_fifo[i]);
			else
				lcd_data(ga->lcd, ga->lcd_fifo[i]);
		}
		ga->lcd_command_pending = false;
		ga->lcd_fifo_count = 0;
		/* the HD44780's 40 us a byte; the SC-880's controller is Roland's own, its time unmeasured, taken as 4 us so
		   that the firmware's own pace sets the refresh */
		const int us = ga->glass ? 4 : 40;
		ga->lcd_busy_frames = (uint32_t)((us * (bytes + 1) * 32 + 999) / 1000);
		break;
	}
	case 0x1f:
		ga->lcd_command_pending = true;
		break;
	default:
		if (offset >= 0x20 && offset <= 0x2c && ga->lcd_fifo_count < 13)
			ga->lcd_fifo[ga->lcd_fifo_count++] = data;
		break;
	}
}

void sc88_ga_frame(sc88_ga_t *ga)
{
	if (ga->lcd_busy_frames && !--ga->lcd_busy_frames)
	{
		ga->int_pending |= 1;
		ga_update_int(ga);
	}
}

/* The SC-88VL lights its glass from P6-0 (LCDBL), and drops it for as long as it is in
   standby; the SC-88 and the SC-88Pro do not drive the line at all. */
static void sc88_update_display(sc88_t *b)
{
	const bool on = b->lcd_powered && b->lcd_lit;
	if (b->lcd.out.display_on != on)
	{
		b->lcd.out.display_on = on;
		b->lcd.out.changed = true;
	}
}

/* A state carries the glass as it was lit, and the CPU's own port latch carries the line,
   so the pair behind it comes back from those two. */
void sc88_display_restored(sc88_t *b)
{
	b->lcd_lit = b->model != SC_MODEL_SC88VL || (b->cpu.port_out[H8500_PORT6] & 1) != 0;
	b->lcd_powered = b->lcd.out.display_on || !b->lcd_lit;
}

/* ---------------------------------------------------------------- wiring */

static void ga_irq(void *user, bool state)
{
	sc88_t *b = user;
	h8500_set_irq(&b->cpu, H8500_IRQ0, state);
}

static void xp_irq(void *user, bool state)
{
	sc88_t *b = user;
	b->xp_int = state;
	h8500_set_irq(&b->cpu, H8500_IRQ1, state);
}

static void sub_irq(void *user, bool state)
{
	sc88_t *b = user;
	h8500_set_irq(&b->cpu, H8500_IRQ2, state);
}

static bool sub_listening(void *user)
{
	sc88_t *b = user;
	return h8500_irq_enabled(&b->cpu, H8500_IRQ2);
}

static void sub_midi_out(void *user, uint8_t byte)
{
	sc88_t *b = user;
	if (b->midi_out)
		b->midi_out(SC_MIDI_IN_A, &byte, 1, b->midi_out_user);
}

/* Port B's SDOB carries the EFX send to the LSP's TRR: the XP's port carries the top 18 bits of its word,
   which are the top 18 of the LSP's; TRS0 comes back eight bits down and inverted */
static void xp_port_out(void *user, int port, int32_t word)
{
	sc88_t *b = user;
	if ((port >> 1) != XP_PORT_B)
		return;
	lsp_serial_write(&b->lsp, port & 1, word);
	if (port & 1)
		lsp_run_sample(&b->lsp);
}

static int32_t xp_port_a_in(void *user, int strobe)
{
	sc88_t *b = user;
	return b->lsp_mute ? 0 : -(lsp_serial_read(&b->lsp, strobe & 1) >> 8);
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_ROM, DEV_SRAM, DEV_XP, DEV_SUB, DEV_GA, DEV_LSP };

static int decode(const sc88_t *b, uint32_t address, uint32_t *offset)
{
	const sc88_map_t *m = &b->map;
	for (int n = 0; n < 2; n++)
	{
		if (m->sram_alias[n] && address >= m->sram_alias[n] && address < m->sram_alias[n] + 0x8000)
		{
			*offset = 0x8000 + (address - m->sram_alias[n]);
			return DEV_SRAM;
		}
	}
	if (address < b->program_rom_size)
	{
		*offset = address;
		return DEV_ROM;
	}
	if (address >= m->sram_base && address < m->sram_base + b->sram_size)
	{
		*offset = address - m->sram_base;
		return DEV_SRAM;
	}
	if (address >= m->xp_base && address < m->xp_base + 0x4000)
	{
		*offset = address - m->xp_base;
		return DEV_XP;
	}
	if (b->has_panel && address >= m->sub_base && address < m->sub_base + 0x100)
	{
		*offset = address - m->sub_base;
		return DEV_SUB;
	}
	if (address >= m->ga_base && address < m->ga_base + 0x100)
	{
		*offset = address - m->ga_base;
		return DEV_GA;
	}
	if (b->has_lsp && address >= m->lsp_base && address < m->lsp_base + 0x100)
	{
		*offset = address - m->lsp_base;
		return DEV_LSP;
	}
	return DEV_NONE;
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	sc88_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_ROM:  return (uint16_t)((b->program_rom[offset] << 8) | b->program_rom[offset + 1]);
	case DEV_SRAM: return (uint16_t)((b->sram[offset] << 8) | b->sram[offset + 1]);
	case DEV_XP:   return xp_read(&b->xp, offset >> 1, 0xffff);
	case DEV_SUB:  return (uint16_t)((sc88_hle_read(&b->sub, offset) << 8) | sc88_hle_read(&b->sub, offset + 1));
	case DEV_GA:   return (uint16_t)((sc88_ga_read(&b->ga, offset) << 8) | sc88_ga_read(&b->ga, offset + 1));
	case DEV_LSP:  return (uint16_t)((lsp_host_read(&b->lsp, offset) << 8) | lsp_host_read(&b->lsp, offset + 1));
	default:       return 0;
	}
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	sc88_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_ROM:  return b->program_rom[offset];
	case DEV_SRAM: return b->sram[offset];
	case DEV_XP:
	{
		const uint16_t word = xp_read(&b->xp, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_SUB:  return sc88_hle_read(&b->sub, offset);
	case DEV_GA:   return sc88_ga_read(&b->ga, offset);
	case DEV_LSP:  return lsp_host_read(&b->lsp, offset);
	default:       return 0;
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	sc88_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_SRAM: b->sram[offset] = data; break;
	case DEV_XP:   xp_write(&b->xp, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00); break;
	case DEV_SUB:  sc88_hle_write(&b->sub, offset, data); break;
	case DEV_GA:
		if (offset == 0x1e && !b->ga.glass)
		{
			b->lcd.out.display_on = b->lcd_powered;   /* the controller's own bit takes the commands */
			sc88_ga_write(&b->ga, offset, data);
			b->lcd_powered = b->lcd.out.display_on;
			sc88_update_display(b);
			break;
		}
		sc88_ga_write(&b->ga, offset, data);
		break;
	case DEV_LSP:  lsp_host_write(&b->lsp, offset, data); break;
	default: break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	sc88_t *b = user;
	uint32_t offset;
	switch (decode(b, address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = (uint8_t)(data >> 8);
		b->sram[offset + 1] = (uint8_t)data;
		break;
	case DEV_XP:
		xp_write(&b->xp, offset >> 1, data, 0xffff);
		break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
		break;
	}
}

static uint8_t bus_read_port(void *user, int port)
{
	sc88_t *b = user;
	if (port == H8500_PORT8)
		return b->xp_int ? 0xfd : 0xff;
	if (port == H8500_PORT5)
		return 0x2d;
	return 0xff;
}

static void bus_write_port(void *user, int port, uint8_t data, uint8_t ddr)
{
	sc88_t *b = user;
	switch (port)
	{
	case H8500_PORT3:
		if (ddr & 0x80)
		{
			const bool low = !(data & 0x80);
			if (low && !b->lsp_mute && b->lsp_falls < 255)
				b->lsp_falls++;
			b->lsp_mute = low;
		}
		break;
	case H8500_PORT6:
		if ((ddr & 0x01) && b->model == SC_MODEL_SC88VL)
		{
			b->lcd_lit = (data & 0x01) != 0;
			sc88_update_display(b);
		}
		break;
	case H8500_PORT4:
		if ((ddr & 0x04) && b->has_panel)
			b->mute = !(data & 0x04);
		if (ddr & 0x01)
			sc88_hle_reset_w(&b->sub, (data & 0x01) != 0);
		break;
	default:
		break;
	}
}

static uint16_t bus_read_adc(void *user, int channel)
{
	sc88_t *b = user;
	if (channel == 0)
		return 0x2a0;
	return b->computer_switch != SCEMU_COMPUTER_MIDI ? 0x3ff : 0;
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	sc88_t *b = user;
	if (!b->has_panel && channel == H8500_SCI1 && b->midi_out)
		b->midi_out(SC_MIDI_IN_A, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- lifetime */

bool sc88_init(sc88_t *b, sc_model_t model, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	b->model = model;
	midi_queue_init(&b->midi, SC88_MIDI_PORTS, SC88_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	const bool sc88 = (model == SC_MODEL_SC88 || model == SC_MODEL_SC88VL);
	b->map = sc88 ? MAP_SC88 : MAP_PRO;
	b->has_lsp = !sc88;
	b->has_panel = (model != SC_MODEL_VEGSPRO);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	b->sram_size = model == SC_MODEL_SC880 ? SC880_SRAM_SIZE : SC88_SRAM_SIZE;
	b->sram = calloc(1, b->sram_size);
	if (!b->sram)
		return false;

	const rom_layout_t *l = &LAYOUT[model];
	b->program_rom_size = l->program_size;
	b->program_rom = malloc(b->program_rom_size);
	if (!b->program_rom)
		return false;
	memcpy(b->program_rom, roms->program_rom, b->program_rom_size);
	if (l->program_word_swapped)
	{
		for (size_t n = 0; n + 1 < b->program_rom_size; n += 2)
		{
			uint8_t t = b->program_rom[n];
			b->program_rom[n] = b->program_rom[n + 1];
			b->program_rom[n + 1] = t;
		}
	}

	const wave_set_t *wave = sc88_wave_set(model);
	b->wave_rom_size = wave->size;
	if (!(b->wave_rom = wave_set_take(wave, roms, &b->wave_owned)))
		return false;
	b->rom_id = wave_hash_add(id, b->wave_rom, b->wave_rom_size);

	h8500_bus_t bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, b
	};
	h8500_init(&b->cpu, &bus);
	if (sc88)
	{
		h8500_map(&b->cpu, 0x000000, 0x8000, b->program_rom, false);
		h8500_map(&b->cpu, 0x008000, 0x8000, b->sram + 0x8000, true);
		h8500_map(&b->cpu, 0x010000, (uint32_t)b->program_rom_size - 0x10000, b->program_rom + 0x10000, false);
	}
	else
		h8500_map(&b->cpu, 0x000000, (uint32_t)b->program_rom_size, b->program_rom, false);
	h8500_map(&b->cpu, b->map.sram_base, (uint32_t)b->sram_size, b->sram, true);
#ifdef SCEMU_H8500_JIT
	h8500_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter || (getenv("SCEMU_H8500_JIT") && !atoi(getenv("SCEMU_H8500_JIT"))))
		b->cpu.jit_enabled = false;
#endif

	xp_link_t link = { xp_irq, b->has_lsp ? xp_port_out : NULL, b->has_lsp ? xp_port_a_in : NULL, NULL, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	wave_map_selects(&b->wave_space, b->wave_rom, b->wave_rom_size, model == SC_MODEL_SC88 || model == SC_MODEL_SC88VL ? 0x200000 : 0x400000);
	if (model == SC_MODEL_SC88VL)
		analog_stage_init(&b->analog, &sc55_out_circuits[SC55_OUT_SC88VL], &b->analog_model);
	else if (model == SC_MODEL_SC88)
		analog_stage_init(&b->analog, &sc88_out_circuits[SC88_OUT_SC88], &b->analog_model);
	else if (model == SC_MODEL_SC88PRO || model == SC_MODEL_SC880)
		analog_stage_init(&b->analog, &sc88_out_sc88pro_circuit, &b->analog_model);
	if (!xp_init(&b->xp, &link, &b->jit, &b->wave_space.bus))
		return false;

	if (b->has_lsp)
	{
		if (!lsp_init(&b->lsp, &b->jit))
			return false;
	}

	lcd_init(&b->lcd);
	sc88_ga_init(&b->ga, &b->lcd, ga_irq, b);
	if (model == SC_MODEL_SC880)
		b->ga.glass = &b->glass;
	sc88_hle_init(&b->sub, sub_irq, sub_midi_out, b);
	b->sub.listening = sub_listening;
	b->sub.xg = (model == SC_MODEL_SC88PRO || model == SC_MODEL_SC880);
	b->sub.strobes_low = (model == SC_MODEL_SC880);
	b->sub.raw_45 = (model == SC_MODEL_SC880);
	/* the SC-88VL's main board straps return SD7 to strobe SSC2, which selects its own chord table */
	if (model == SC_MODEL_SC88VL)
		sc88_hle_set_key(&b->sub, 2, 7, true);
	return true;
}

void sc88_release(sc88_t *b)
{
	h8500_jit_detach(&b->cpu);
	if (b->has_lsp)
		lsp_release(&b->lsp);
	xp_release(&b->xp);
	free(b->wave_owned);
	free(b->program_rom);
	free(b->sram);
	b->wave_rom = NULL;
	b->wave_owned = NULL;
	b->program_rom = NULL;
	b->sram = NULL;
}

void sc88_reset(sc88_t *b)
{
	b->cpu_half_cycles = 0;
	b->xp_int = false;
	b->mute = b->has_panel;
	b->lsp_mute = true;
	b->lsp_falls = 0;
	b->lcd_lit = true;
	b->lcd_powered = false;
	b->frame = 0;
	analog_stage_reset(&b->analog);
	midi_queue_reset(&b->midi);
	xp_reset(&b->xp);
	if (b->has_lsp)
		lsp_reset(&b->lsp);
	lcd_reset(&b->lcd);
	t6a04_reset(&b->glass);
	sc88_ga_reset(&b->ga);
	sc88_hle_reset(&b->sub);
	h8500_reset(&b->cpu);
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	sc88_t *b = user;
	if (b->has_panel)
	{
		if (!sc88_hle_ready(&b->sub))
			return false;
		sc88_hle_midi_byte(&b->sub, port, byte);
		return true;
	}
	if (b->cpu.sci[port].rx_pending)
		return false;
	h8500_sci_rx(&b->cpu, port, byte);
	return true;
}

void sc88_deliver_midi(sc88_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
}

/* one DAC on SDOC, the frame half picking left or right; the Pro's OUTPUT2 is the pair after it, on SDOD */
static int32_t dac_word(const sc88_t *b, int pair, int channel)
{
	if (b->mute)
		return 0;
	return xp_output(&b->xp, (pair ? 4 : 2) + channel);
}

void sc88_run_frame(sc88_t *b)
{
	const uint32_t rate = xp_frame_rate(&b->xp);
	midi_queue_set_rate(&b->midi, rate);
	sc88_deliver_midi(b);
	lcd_advance(&b->lcd, 1000000000u / rate);

	b->cpu_half_cycles += xp_per_frame(SC88_H8_HALF_CYCLES_PER_FRAME, rate);
	int cycles = (int)(b->cpu_half_cycles >> 1);
	b->cpu_half_cycles &= 1;
	int ran = h8500_run(&b->cpu, cycles);
	if (ran > cycles)
		b->cpu_half_cycles -= (uint32_t)(ran - cycles) * 2;

	if (b->has_panel)
	{
		sc88_hle_frame(&b->sub);
		sc88_ga_frame(&b->ga);
	}
	xp_run_frame(&b->xp);
	if (b->analog.on)
	{
		const int32_t words[4] = { dac_word(b, 0, 0), dac_word(b, 0, 1), dac_word(b, 1, 0), dac_word(b, 1, 1) };
		analog_stage_run(&b->analog, words, rate);
	}
	b->frame++;
}

bool sc88_idle(const sc88_t *b)
{
	return b->has_panel ? !b->mute : b->lsp_falls >= 2;
}

void sc88_queue_midi(sc88_t *b, int port, uint8_t byte, uint32_t frame_offset)
{
	midi_queue_push(&b->midi, port, byte, (uint32_t)b->frame + frame_offset);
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

void sc88_button(sc88_t *b, scemu_button_t button, bool down)
{
	/* the SC-88VL's POWER/STANDBY key is SW401, the position its siblings leave free */
	if (button == SCEMU_BUTTON_POWER && b->model == SC_MODEL_SC88VL)
	{
		sc88_hle_set_key(&b->sub, 0, 0, down);
		return;
	}
	if (!b->has_panel)
		return;
	for (size_t n = 0; n < sizeof(KEYS) / sizeof(KEYS[0]); n++)
		if (KEYS[n].button == button)
			sc88_hle_set_key(&b->sub, KEYS[n].row, KEYS[n].bit, down);
}

void sc88_matrix_key(sc88_t *b, int row, int bit, bool down)
{
	if (b->has_panel)
		sc88_hle_set_key(&b->sub, row, bit, down);
}

/* ---------------------------------------------------------------- the board as the API sees it */

static void ops_release(void *b) { sc88_release(b); }
static void ops_reset(void *b) { sc88_reset(b); }
static bool ops_idle(const void *b) { return sc88_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const sc88_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const sc88_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xp_frame_rate(&((const sc88_t *)b)->xp); }
static int ops_output_count(const void *b) { return ((const sc88_t *)b)->has_lsp ? 2 : 1; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const sc88_t *b = board;
	return b->analog.on && pair * 2 < b->analog.circuit->outputs ? b->analog.out[pair * 2 + channel] : dac_word(b, pair, channel);
}

static analog_stage_t *ops_analog(void *b) { return &((sc88_t *)b)->analog; }

static midi_queue_t *ops_midi(void *b) { return &((sc88_t *)b)->midi; }
static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	sc88_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}
static void ops_set_active_sensing(void *board, bool on)
{
	((sc88_t *)board)->sub.sense_out_on = on;
}
static void ops_button(void *b, scemu_button_t button, bool down) { sc88_button(b, sc_button(button), down); }
static void ops_set_computer_switch(void *b, scemu_computer_switch_t sw) { ((sc88_t *)b)->computer_switch = sw; }
/* The eight data lines are the same lamps on all three, and the second common is not:
   the SC-88Pro's drives its lens's red die, the SC-88VL's its STANDBY lamp, and the
   SC-88 leaves it parked. */
static uint32_t ops_leds(const void *board)
{
	const sc88_t *b = board;
	if (b->model == SC_MODEL_SC880)
		return b->ga.regs[0x00] | (uint32_t)(~b->ga.regs[0x01] & 3) << 8;
	const uint32_t leds = b->ga.leds;
	if (b->model == SC_MODEL_SC88PRO)
		return leds;
	const uint32_t standby = (b->model == SC_MODEL_SC88VL && (leds & 0x100)) ? 1u << SCEMU_SC_LED_STANDBY : 0;
	return (leds & 0xff) | standby;
}
static const scemu_lcd_t *ops_lcd(void *b) { return &((sc88_t *)b)->lcd.out; }
static void ops_lcd_ack(void *b) { ((sc88_t *)b)->lcd.out.changed = false; }
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_CANVAS; }

static size_t ops_nvram_size(const void *b) { return ((const sc88_t *)b)->sram_size; }
static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const sc88_t *b = board;
	if (size < b->sram_size)
		return 0;
	memcpy(buffer, b->sram, b->sram_size);
	return b->sram_size;
}
static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	sc88_t *b = board;
	if (size != b->sram_size)
		return false;
	memcpy(b->sram, buffer, b->sram_size);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	sc88_t *b = user;
	sc88_display_restored(b);
	h8500_set_irq(&b->cpu, H8500_IRQ1, b->xp_int);
	return true;
}

static void ops_state_register(void *board, state_registry_t *reg)
{
	sc88_t *b = board;
	state_flags(reg, b->has_lsp ? 1 : 0);

	state_chunk(reg, "BRD ");
	state_var(reg, 1, b->cpu_half_cycles);
	state_bool(reg, 2, b->xp_int);
	state_bool(reg, 3, b->mute);
	state_bool(reg, 4, b->lsp_mute);
	state_var(reg, 5, b->lsp_falls);
	state_var(reg, 6, b->computer_switch);
	state_var(reg, 7, b->frame);

	state_chunk(reg, "SRAM");
	state_block(reg, 1, b->sram, b->sram_size);

	state_chunk(reg, "CPU ");
	h8500_state(&b->cpu, reg);

	state_chunk(reg, "XP  ");
	xp_state(&b->xp, reg);

	if (b->has_lsp)
	{
		state_chunk(reg, "LSP ");
		lsp_state(&b->lsp, reg);
	}

	state_chunk(reg, "GA  ");
	state_array(reg, 1, b->ga.regs);
	state_var(reg, 2, b->ga.int_pending);
	state_var(reg, 3, b->ga.int_mask);
	state_var(reg, 4, b->ga.leds);
	state_array(reg, 5, b->ga.lcd_fifo);
	state_var(reg, 6, b->ga.lcd_fifo_count);
	state_bool(reg, 7, b->ga.lcd_command_pending);
	state_var(reg, 8, b->ga.lcd_busy_frames);

	state_chunk(reg, "LCD ");
	lcd_state(&b->lcd, reg);

	if (b->ga.glass)
	{
		state_chunk(reg, "GLAS");
		t6a04_state(&b->glass, reg);
	}

	state_chunk(reg, "SUB ");
	sc88_hle_state(&b->sub, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

/* ---------------------------------------------------------------- the SC-880's panel */

/* a dial pulse held this long, and as long again between two: the firmware loses steps below about 50 ms */
#define DIAL_PULSE_MS 60

/* each detent a pulse on VALUE+ or VALUE-, held and then let go */
static void dial_frame(sc88_t *b)
{
	const uint32_t pulse = xp_frame_rate(&b->xp) * DIAL_PULSE_MS / 1000;
	if (b->dial_frames)
	{
		if (--b->dial_frames == pulse)
		{
			sc88_matrix_key(b, 0, 4, false);
			sc88_matrix_key(b, 1, 4, false);
		}
		return;
	}
	if (!b->dial_steps)
		return;
	const bool up = b->dial_steps > 0;
	b->dial_steps += up ? -1 : 1;
	sc88_matrix_key(b, up ? 0 : 1, 4, true);
	b->dial_frames = 2 * pulse;
}

static void ops_run_frame(void *board)
{
	sc88_t *b = board;
	sc88_run_frame(b);
	if (b->model != SC_MODEL_SC880)
		return;
	dial_frame(b);
	if (b->glass.changed)
	{
		b->glass.changed = false;
		b->generation++;
	}
}

static void sc880_dial(void *b, int steps) { ((sc88_t *)b)->dial_steps += steps; }

/* each key's strobe row and return bit.  The VALUE dial reaches it as two keys, a pulse on either a step, and VALUE+
 * and VALUE- are INC and DEC here. */
static const matrix_key_t SC880_KEYS[] = {
	{ SCEMU_BUTTON_WRITE, MATRIX_KEY(0, 0) }, { SCEMU_BUTTON_ENTER, MATRIX_KEY(0, 1) },
	{ SCEMU_BUTTON_INFO, MATRIX_KEY(0, 2) }, { SCEMU_BUTTON_EXIT, MATRIX_KEY(0, 3) },
	{ SCEMU_BUTTON_INC, MATRIX_KEY(0, 4) }, { SCEMU_BUTTON_PREVIEW, MATRIX_KEY(0, 6) },
	{ SCEMU_BUTTON_VALUE, MATRIX_KEY(0, 7) },
	{ SCEMU_BUTTON_TONE, MATRIX_KEY(1, 0) }, { SCEMU_BUTTON_SYSTEM, MATRIX_KEY(1, 1) },
	{ SCEMU_BUTTON_RHYTHM, MATRIX_KEY(1, 2) }, { SCEMU_BUTTON_UTILITY, MATRIX_KEY(1, 3) },
	{ SCEMU_BUTTON_DEC, MATRIX_KEY(1, 4) },
	{ SCEMU_BUTTON_PERFORM, MATRIX_KEY(2, 0) }, { SCEMU_BUTTON_EFFECTS, MATRIX_KEY(2, 1) },
	{ SCEMU_BUTTON_EFFECTS_ON_OFF, MATRIX_KEY(2, 1) },
	{ SCEMU_BUTTON_PATCH, MATRIX_KEY(2, 2) }, { SCEMU_BUTTON_EDIT, MATRIX_KEY(2, 3) },
	{ SCEMU_BUTTON_CURSOR_RIGHT, MATRIX_KEY(2, 4) },
	{ SCEMU_BUTTON_PART_LEFT, MATRIX_KEY(3, 0) }, { SCEMU_BUTTON_CURSOR_LEFT, MATRIX_KEY(3, 1) },
	{ SCEMU_BUTTON_CURSOR_UP, MATRIX_KEY(3, 2) },
	{ SCEMU_BUTTON_CURSOR_DOWN, MATRIX_KEY(3, 3) }, { SCEMU_BUTTON_PART_RIGHT, MATRIX_KEY(3, 4) },
};

static void sc880_button(void *b, scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(SC880_KEYS), button);
	if (code >= 0)
		sc88_matrix_key(b, code >> 3, code & 7, down);
}

static const scemu_lcd_t *sc880_lcd(void *board)
{
	sc88_t *b = board;
	b->graphic.display_on = b->glass.display_on;
	return &b->graphic;
}

/* the glass: 34 lines of 17 bytes, the first two its digits' commons, the dots below them */
#define GLASS_COLUMNS 17
#define GLASS_DIGIT_LINES 2
#define GLASS_LINES 34
#define GLASS_DIGITS 25

static bool sc880_bitmap(void *board, uint8_t *frame)
{
	const t6a04_t *g = &((const sc88_t *)board)->glass;
	for (int line = GLASS_DIGIT_LINES; line < GLASS_LINES; line++)
		for (int col = 0; col < GLASS_COLUMNS; col++)
		{
			const uint8_t dots = g->display_on ? t6a04_shown(g, line, col) : 0;
			uint8_t *out = frame + (size_t)(line - GLASS_DIGIT_LINES) * GLASS_COLUMNS * 8 + col * 8;
			for (int x = 0; x < 8; x++)
				out[x] = dots & (0x80 >> x) ? 255 : 0;
		}
	return true;
}

static void sc880_bitmap_size(const void *b, int *width, int *height)
{
	(void)b;
	*width = GLASS_COLUMNS * 8;
	*height = GLASS_LINES - GLASS_DIGIT_LINES;
}

static uint32_t sc880_bitmap_generation(const void *b) { return ((const sc88_t *)b)->generation; }
static scemu_display_kind_t sc880_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }

/* Two digit slots a byte column, the high nibble first, its four columns segments a g c b on line 0 and f e d and the
 * eighth on line 1; byte columns 0, 4, 8 and 12 and the last column's low half reach no digit (inferred: every digit
 * seen lit fits it) */
static int sc880_segments(const void *board, uint8_t *digits, int max)
{
	const t6a04_t *g = &((const sc88_t *)board)->glass;
	int n = 0;
	for (int col = 0; col < GLASS_COLUMNS; col++)
	{
		if (!(col & 3) && col != GLASS_COLUMNS - 1)
			continue;
		for (int half = 0; half < 2 && n < GLASS_DIGITS; half++)
		{
			const int shift = half ? 0 : 4;
			const uint8_t c0 = g->display_on ? (uint8_t)(t6a04_shown(g, 0, col) >> shift) : 0;
			const uint8_t c1 = g->display_on ? (uint8_t)(t6a04_shown(g, 1, col) >> shift) : 0;
			const uint8_t d = (uint8_t)(((c0 >> 3) & 1) | ((c0 & 1) << 1) | (((c0 >> 1) & 1) << 2) | (((c1 >> 1) & 1) << 3)
				| (((c1 >> 2) & 1) << 4) | (((c1 >> 3) & 1) << 5) | (((c0 >> 2) & 1) << 6) | ((c1 & 1) << 7));
			if (n < max)
				digits[n] = d;
			n++;
		}
	}
	return n;
}

/* the CPU's mapped memory (the program ROM and the SRAM), a byte an address; no wave space */
static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	(void)width;
	sc88_t *b = board;
	if (space != SCEMU_SPACE_PROGRAM)
		return;
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		for (int r = 0; r < b->cpu.region_count; r++)
		{
			const h8500_region_t *g = &b->cpu.regions[r];
			if (a >= g->base && a - g->base < g->size)
			{
				buffer[n] = g->data[a - g->base];
				break;
			}
		}
	}
}

/* ---------------------------------------------------------------- the models */

#define SC88_OPS(name, model, ...)                                                                                     \
	static const char *name##_ops_validate(const scemu_roms_t *roms) { return sc88_validate_roms(model, roms); }          \
	static bool name##_ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config)                          \
	{                                                                                                                 \
		return sc88_init(b, model, roms, config);                                                                     \
	}                                                                                                                 \
	const scemu_board_ops_t name##_board_ops = {                                                                      \
		.validate_roms = name##_ops_validate, .init = name##_ops_init, .release = ops_release, .reset = ops_reset,           \
		.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id,                       \
		.sample_rate = ops_sample_rate, .output_count = ops_output_count, .output = ops_output, .midi = ops_midi,     \
		.set_midi_out = ops_set_midi_out, .set_active_sensing = ops_set_active_sensing, .leds = ops_leds,             \
		.set_computer_switch = ops_set_computer_switch, .lcd_ack = ops_lcd_ack, .nvram_size = ops_nvram_size,         \
		.nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set, .state_register = ops_state_register,                  \
		.read = ops_read, .analog = ops_analog, __VA_ARGS__                                                                                 \
	};

#define CANVAS .button = ops_button, .lcd = ops_lcd, .display_kind = ops_display_kind

SC88_OPS(sc88, SC_MODEL_SC88, CANVAS)
SC88_OPS(sc88vl, SC_MODEL_SC88VL, CANVAS)
SC88_OPS(sc88pro, SC_MODEL_SC88PRO, CANVAS)
SC88_OPS(vegspro, SC_MODEL_VEGSPRO, CANVAS)
SC88_OPS(sc880, SC_MODEL_SC880, .button = sc880_button, .lcd = sc880_lcd, .display_kind = sc880_display_kind,
	.bitmap = sc880_bitmap, .bitmap_size = sc880_bitmap_size, .bitmap_generation = sc880_bitmap_generation,
	.segments = sc880_segments, .dial = sc880_dial)
