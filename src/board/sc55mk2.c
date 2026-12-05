#include <stdlib.h>
#include <string.h>
#include "board/sc55mk2.h"
#include "board/sc55.h"
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

const char *sc55mk2_validate_roms(sc_model_t model, const scemu_roms_t *roms)
{
	if (model != SC_MODEL_SC55MK2)
		return "unknown model";
	if (!roms || !roms->program_rom)
		return "no program ROM";
	if (roms->program_rom_size != SC55MK2_PROGRAM_ROM_SIZE)
		return "program ROM has the wrong size";
	if (!roms->boot_rom)
		return "no internal ROM";
	if (roms->boot_rom_size != SC55MK2_INTERNAL_ROM_SIZE)
		return "internal ROM has the wrong size";
	return wave_set_check(&WAVE_SET_SC55MK2, roms);
}

/* ---------------------------------------------------------------- wiring */

static void gp_irq(void *user, bool state)
{
	sc55mk2_t *b = user;
	h8500_set_irq(&b->cpu, H8500_IRQ0, state);
}

static void sub_attention(void *user)
{
	sc55mk2_t *b = user;
	if (((b->int_enable >> 4) & 1) && b->int_trigger == 0)
	{
		b->int_trigger = 5;
		h8500_set_irq(&b->cpu, H8500_IRQ1, true);
	}
}

static void sub_midi_out(void *user, uint8_t byte)
{
	sc55mk2_t *b = user;
	if (b->midi_out)
		b->midi_out(SC_MIDI_IN_A, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the GP-4's system registers */

static uint8_t sysreg_r(sc55mk2_t *b, uint32_t offset)
{
	if (offset != 2)
		return 0xff;
	const uint8_t trigger = b->int_trigger;
	b->int_trigger = 0;
	h8500_set_irq(&b->cpu, H8500_IRQ1, false);
	return trigger;
}

static void sysreg_w(sc55mk2_t *b, uint32_t offset, uint8_t data)
{
	switch (offset)
	{
	case 1:
	{
		b->sys_control = data;
		const bool on = b->lcd_powered && !(data & 0x01);
		if (b->lcd.out.display_on != on)
		{
			b->lcd.out.display_on = on;
			b->lcd.out.changed = true;
		}
		break;
	}
	case 2:
		b->int_enable = data;
		b->int_trigger = 0;
		h8500_set_irq(&b->cpu, H8500_IRQ1, false);
		break;
	case 4:
		lcd_command(&b->lcd, data);
		b->lcd_powered = b->lcd.out.display_on;
		b->lcd.out.display_on = b->lcd_powered && !(b->sys_control & 0x01);
		break;
	case 5:
		lcd_data(&b->lcd, data);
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

static const uint8_t *rom_of(const sc55mk2_t *b, uint32_t address, uint32_t offset)
{
	return address < SC55MK2_INTERNAL_ROM_SIZE ? b->internal_rom + offset : b->program_rom + offset;
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	sc55mk2_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_ROM:    return *rom_of(b, address, offset);
	case DEV_SRAM:   return b->sram[offset];
	case DEV_GP:     return gp_read(&b->gp, (uint8_t)offset);
	case DEV_SYSREG: return sysreg_r(b, offset);
	case DEV_SUB:    return sc55_hle_read(&b->sub, offset);
	default:         return 0;
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	sc55mk2_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:   b->sram[offset] = data; break;
	case DEV_GP:     gp_write(&b->gp, (uint8_t)offset, data); b->gp_written = b->frame; break;
	case DEV_SYSREG: sysreg_w(b, offset, data); break;
	case DEV_SUB:    sc55_hle_write(&b->sub, offset, data); break;
	default: break;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	return (uint16_t)((bus_read8(user, address) << 8) | bus_read8(user, address + 1));
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	bus_write8(user, address, (uint8_t)(data >> 8));
	bus_write8(user, address + 1, (uint8_t)data);
}

static uint8_t bus_read_port(void *user, int port)
{
	(void)user;
	return port == H8500_PORT9 ? 0x02 : 0xff;
}

/* the four positions of the rear selector as the resistor ladder presents them */
static const uint8_t COMPUTER_LADDER[4] = { 3, 1, 2, 0 };

static uint16_t bus_read_adc(void *user, int channel)
{
	sc55mk2_t *b = user;
	if (channel != 7)
		return 0;
	switch ((b->sys_control >> 2) & 7)
	{
	case 0: return 0x2a0;
	case 2: return (uint16_t)(COMPUTER_LADDER[b->computer_switch & 3] * 0x155);
	default: return 0;
	}
}

/* ---------------------------------------------------------------- lifetime */

bool sc55mk2_init(sc55mk2_t *b, sc_model_t model, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	b->model = model;
	midi_queue_init(&b->midi, SC55MK2_MIDI_PORTS, SC55MK2_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);

	b->internal_rom = malloc(SC55MK2_INTERNAL_ROM_SIZE);
	b->program_rom = malloc(SC55MK2_PROGRAM_ROM_SIZE);
	if (!b->internal_rom || !b->program_rom)
		return false;
	memcpy(b->internal_rom, roms->boot_rom, SC55MK2_INTERNAL_ROM_SIZE);
	memcpy(b->program_rom, roms->program_rom, SC55MK2_PROGRAM_ROM_SIZE);

	const wave_set_t *wave = &WAVE_SET_SC55MK2;
	b->wave_rom_size = wave->size;
	if (!(b->wave_rom = wave_set_take(wave, roms, &b->wave_owned)))
		return false;
	b->rom_id = wave_hash_add(id, b->wave_rom, b->wave_rom_size);

	h8500_bus_t bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, NULL, bus_read_adc, NULL, b
	};
	h8500_init_model(&b->cpu, &bus, H8500_H8532);
	h8500_map(&b->cpu, 0x00000, SC55MK2_INTERNAL_ROM_SIZE, b->internal_rom, false);
	h8500_map(&b->cpu, 0x08000, 0x6000, b->sram, true);
	h8500_map(&b->cpu, 0x10000, 0x30000, b->program_rom + 0x10000, false);
	h8500_map(&b->cpu, 0x40000, 0x10000, b->program_rom, false);
	h8500_map(&b->cpu, 0x80000, 0x20000, b->program_rom + 0x40000, false);
	h8500_map(&b->cpu, 0xa0000, SC55MK2_SRAM_SIZE, b->sram, true);
	h8500_map(&b->cpu, 0xe0000, 0x20000, b->program_rom + 0x60000, false);
#ifdef SCEMU_H8500_JIT
	h8500_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter || (getenv("SCEMU_H8500_JIT") && !atoi(getenv("SCEMU_H8500_JIT"))))
		b->cpu.jit_enabled = false;
#endif

	gp_link_t link = { gp_irq, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	space_map_memory(&b->wave_space, 0, (uint32_t)b->wave_rom_size, (void *)b->wave_rom, 0, false);
	gp_init(&b->gp, &link, true, &b->wave_space.bus);
	analog_stage_init(&b->analog, &sc55_out_circuits[SC55_OUT_SC55MK2], &b->analog_model);

	lcd_init(&b->lcd);
	sc55_hle_init(&b->sub, SC55MK2_SAMPLE_RATE, sub_attention, sub_midi_out, b);
	return true;
}

void sc55mk2_release(sc55mk2_t *b)
{
	h8500_jit_detach(&b->cpu);
	free(b->wave_owned);
	free(b->program_rom);
	free(b->internal_rom);
	b->wave_rom = NULL;
	b->wave_owned = NULL;
	b->program_rom = NULL;
	b->internal_rom = NULL;
}

static bool sram_blank(const sc55mk2_t *b)
{
	for (size_t n = 0; n < SC55MK2_SRAM_SIZE; n++)
		if (b->sram[n])
			return false;
	return true;
}

void sc55mk2_reset(sc55mk2_t *b)
{
	b->cpu_quarter_cycles = 0;
	b->gp_pair = 1;
	b->sys_control = 0x03;
	b->int_enable = 0;
	b->int_trigger = 0;
	b->gp_written = 0;
	b->lcd_powered = false;
	b->frame = 0;
	analog_stage_reset(&b->analog);
	midi_queue_reset(&b->midi);
	gp_reset(&b->gp);
	lcd_reset(&b->lcd);
	sc55_hle_reset(&b->sub);
	h8500_reset(&b->cpu);

	/* a machine whose battery SRAM has never been written runs the panel's own factory
	   setup, unless its host asks for it itself */
	b->factory = SC55MK2_FACTORY_NONE;
	b->factory_frames = 0;
	if (!b->factory_on_request && sram_blank(b))
		sc55mk2_factory_start(b);
}

void sc55mk2_factory_start(sc55mk2_t *b)
{
	b->factory = SC55MK2_FACTORY_PROMPT;
	b->factory_frames = 0;
	sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_LEFT, true);
	sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_RIGHT, true);
}

/* ---------------------------------------------------------------- the frame */

/* the rear selector decides which port the machine listens on: the MIDI position
   puts MIDI IN 1 on the sub's UART 2, the other three make the computer port the input */
static bool midi_take(void *user, int port, uint8_t byte)
{
	sc55mk2_t *b = user;
	const int source = (port == 0 && b->computer_switch != SCEMU_COMPUTER_MIDI)
		? SC55_HLE_COMPUTER : (port == 0 ? SC55_HLE_MIDI1 : SC55_HLE_MIDI2);
	if (!sc55_hle_ready(&b->sub, source))
		return false;
	sc55_hle_midi_byte(&b->sub, source, byte);
	return true;
}

/* the analog mute released and the chip left alone: the machine has finished whatever
   it was doing */
static bool settled(const sc55mk2_t *b)
{
	return !(b->sys_control & 0x02) && b->frame - b->gp_written >= SC55MK2_IDLE_FRAMES;
}

bool sc55mk2_idle(const sc55mk2_t *b)
{
	return b->factory == SC55MK2_FACTORY_NONE && settled(b);
}

/* a battery SRAM handed to the machine replaces the blank one the setup was for */
static void factory_cancel(sc55mk2_t *b)
{
	if (b->factory == SC55MK2_FACTORY_PROMPT)
	{
		sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_LEFT, false);
		sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_RIGHT, false);
	}
	if (b->factory == SC55MK2_FACTORY_CONFIRM)
		sc55mk2_button(b, SCEMU_BUTTON_ALL, false);
	b->factory = SC55MK2_FACTORY_NONE;
	b->factory_frames = 0;
}

static void factory_step(sc55mk2_t *b)
{
	switch (b->factory)
	{
	case SC55MK2_FACTORY_PROMPT:
		if (!settled(b))
			break;
		sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_LEFT, false);
		sc55mk2_button(b, SCEMU_BUTTON_INSTRUMENT_RIGHT, false);
		sc55mk2_button(b, SCEMU_BUTTON_ALL, true);
		b->factory_frames = SC55MK2_KEY_FRAMES;
		b->factory = SC55MK2_FACTORY_CONFIRM;
		break;
	case SC55MK2_FACTORY_CONFIRM:
		if (--b->factory_frames)
			break;
		sc55mk2_button(b, SCEMU_BUTTON_ALL, false);
		b->factory_frames = SC55MK2_SAMPLE_RATE;
		b->factory = SC55MK2_FACTORY_REBUILD;
		break;
	case SC55MK2_FACTORY_REBUILD:
		if (!settled(b))
		{
			b->factory_frames = SC55MK2_IDLE_FRAMES;
			b->factory = SC55MK2_FACTORY_SETTLE;
		}
		else if (!--b->factory_frames)
			b->factory = SC55MK2_FACTORY_NONE;
		break;
	case SC55MK2_FACTORY_SETTLE:
		if (!settled(b))
			b->factory_frames = SC55MK2_IDLE_FRAMES;
		else if (!--b->factory_frames)
			b->factory = SC55MK2_FACTORY_NONE;
		break;
	case SC55MK2_FACTORY_NONE:
		break;
	}
}

/* the chip's word sits in the 20-bit mix left-aligned by the output stage's shift, so
   full scale is 1 << 18 there and 1 << 23 in the word the host is handed */
static int32_t dac_word(const sc55mk2_t *b, int channel)
{
	if (b->sys_control & 0x02)
		return 0;
	return gp_output(&b->gp, b->gp_pair, channel) * 32;
}

void sc55mk2_run_frame(sc55mk2_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	lcd_advance(&b->lcd, 1000000000u / SC55MK2_SAMPLE_RATE);

	b->cpu_quarter_cycles += SC55MK2_H8_QUARTER_CYCLES_PER_FRAME;
	int cycles = (int)(b->cpu_quarter_cycles >> 2);
	b->cpu_quarter_cycles &= 3;
	int ran = h8500_run(&b->cpu, cycles);
	if (ran > cycles)
		b->cpu_quarter_cycles -= (uint32_t)(ran - cycles) * 4;

	sc55_hle_frame(&b->sub);

	b->gp_pair ^= 1;
	if (b->gp_pair == 0)
		gp_run_frame(&b->gp);
	if (b->analog.on)
	{
		const int32_t words[2] = { dac_word(b, 0), dac_word(b, 1) };
		analog_stage_run(&b->analog, words, SC55MK2_SAMPLE_RATE);
	}

	b->frame++;

	if (b->factory != SC55MK2_FACTORY_NONE)
		factory_step(b);
}


void sc55mk2_button(sc55mk2_t *b, scemu_button_t button, bool down)
{
	const int code = matrix_find(SC55_PANEL, SC55_PANEL_KEYS, button);
	if (code >= 0)
		sc55_hle_set_key(&b->sub, code >> 3, code & 7, down);
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return sc55mk2_validate_roms(SC_MODEL_SC55MK2, roms); }
static bool ops_init(void *board, const scemu_roms_t *roms, const scemu_config_t *config)
{
	sc55mk2_t *b = board;
	if (!sc55mk2_init(b, SC_MODEL_SC55MK2, roms, config))
		return false;
	b->factory_on_request = true;
	return true;
}
static void ops_release(void *b) { sc55mk2_release(b); }
static void ops_reset(void *b) { sc55mk2_reset(b); }
static void ops_run_frame(void *b) { sc55mk2_run_frame(b); }
static bool ops_idle(const void *b) { return sc55mk2_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const sc55mk2_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const sc55mk2_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { (void)b; return SC55MK2_SAMPLE_RATE; }
static int ops_output_count(const void *b) { (void)b; return 1; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const sc55mk2_t *b = board;
	if (pair != 0)
		return 0;
	return b->analog.on ? b->analog.out[channel] : dac_word(b, channel);
}

static analog_stage_t *ops_analog(void *b) { return &((sc55mk2_t *)b)->analog; }

static midi_queue_t *ops_midi(void *b) { return &((sc55mk2_t *)b)->midi; }
static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	sc55mk2_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}


static void ops_set_active_sensing(void *board, bool on)
{
	((sc55mk2_t *)board)->sub.sense_out_on = on;
}
static void ops_button(void *b, scemu_button_t button, bool down) { sc55mk2_button(b, sc_button(button), down); }
static void ops_set_computer_switch(void *b, scemu_computer_switch_t sw) { ((sc55mk2_t *)b)->computer_switch = sw; }

static uint32_t ops_leds(const void *board)
{
	const sc55mk2_t *b = board;
	const uint8_t lamps = sc55_hle_leds(&b->sub);
	return (uint32_t)((((lamps >> 0) & 1u) << SCEMU_SC_LED_ALL)
		| (((lamps >> 1) & 1u) << SCEMU_SC_LED_MUTE)
		| (((lamps >> 2) & 1u) << SCEMU_SC_LED_STANDBY));
}

static const scemu_lcd_t *ops_lcd(void *b) { return &((sc55mk2_t *)b)->lcd.out; }
static void ops_lcd_ack(void *b) { ((sc55mk2_t *)b)->lcd.out.changed = false; }
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_CANVAS; }
static void ops_power_cycled(void *b) { sc55mk2_factory_start(b); }

static size_t ops_nvram_size(const void *b) { (void)b; return SC55MK2_SRAM_SIZE; }
static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	if (size < SC55MK2_SRAM_SIZE)
		return 0;
	memcpy(buffer, ((const sc55mk2_t *)board)->sram, SC55MK2_SRAM_SIZE);
	return SC55MK2_SRAM_SIZE;
}
static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	sc55mk2_t *b = board;
	if (size != SC55MK2_SRAM_SIZE)
		return false;
	memcpy(b->sram, buffer, SC55MK2_SRAM_SIZE);
	factory_cancel(b);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	sc55mk2_t *b = user;
	h8500_set_irq(&b->cpu, H8500_IRQ0, b->gp.irq_pending);
	h8500_set_irq(&b->cpu, H8500_IRQ1, b->int_trigger != 0);
	return true;
}

static void ops_state_register(void *board, state_registry_t *reg)
{
	sc55mk2_t *b = board;

	state_chunk(reg, "BRD3");
	state_var(reg, 1, b->cpu_quarter_cycles);
	state_var(reg, 2, b->gp_pair);
	state_var(reg, 3, b->sys_control);
	state_var(reg, 4, b->int_enable);
	state_var(reg, 5, b->int_trigger);
	state_bool(reg, 6, b->lcd_powered);
	state_var(reg, 7, b->factory);
	state_var(reg, 8, b->factory_frames);
	state_var(reg, 9, b->gp_written);
	state_var(reg, 10, b->computer_switch);
	state_var(reg, 11, b->frame);

	state_chunk(reg, "SRAM");
	state_array(reg, 1, b->sram);

	state_chunk(reg, "CPU ");
	h8500_state(&b->cpu, reg);

	state_chunk(reg, "GP  ");
	gp_state(&b->gp, reg);

	state_chunk(reg, "LCD ");
	lcd_state(&b->lcd, reg);

	state_chunk(reg, "SUB3");
	sc55_hle_state(&b->sub, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

const scemu_board_ops_t sc55mk2_board_ops =
{
	.validate_roms = ops_validate_roms, .init = ops_init, .release = ops_release, .reset = ops_reset,
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id, .sample_rate = ops_sample_rate,
	.output_count = ops_output_count, .output = ops_output, .midi = ops_midi, .set_midi_out = ops_set_midi_out,
	.button = ops_button, .leds = ops_leds, .set_computer_switch = ops_set_computer_switch,
	.nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set,
	.state_register = ops_state_register,
	.lcd = ops_lcd, .lcd_ack = ops_lcd_ack, .display_kind = ops_display_kind,
	.analog = ops_analog,
	.set_active_sensing = ops_set_active_sensing, .power_cycled = ops_power_cycled,
};
