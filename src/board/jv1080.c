#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

#define GA_SOURCE_KEY 0
#define GA_SOURCE_ENCODER 1
#define GA_SOURCE_TICK_B 5
#define GA_SOURCE_TICK_C 8
#define GA_SOURCE_TICK_A 9

#define GA_ROWS 0x00
#define GA_LEDS 0x10
#define GA_CONFIG 0x20
#define GA_LCD_COMMAND 0x38
#define GA_LCD_DATA 0x39
#define GA_DIRECT_A 0x3a
#define GA_DIRECT_B 0x3b
#define GA_SOURCE 0x3c
#define GA_ENCODER 0x3d
#define GA_KEY 0x3e

#define PORT_B_PCM 1
#define PORT_B_EXP 2

#define ADC_HEALTHY_CELL 620

const char *jv1080_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != JV1080_BOOT_ROM_SIZE)
		return "mask ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != JV1080_PROGRAM_ROM_SIZE)
		return "program ROM must be 1 MB";
	return wave_set_check(&WAVE_SET_JV1080, roms);
}

static bool sram_blank(const jv1080_t *b)
{
	for (size_t n = 0; n < JV1080_SRAM_SIZE; n++)
		if (b->sram[n])
			return false;
	return true;
}

/* ---------------------------------------------------------------- the gate array */

static void ga_update(jv1080_t *b)
{
	sh2_set_irq(&b->cpu, SH2_IRQ5, b->ga.pending != 0);
}

static void ga_raise(jv1080_t *b, int source)
{
	b->ga.pending |= (uint16_t)(1u << source);
	ga_update(b);
}

static void key_queue(jv1080_t *b, uint8_t code)
{
	jv1080_ga_t *ga = &b->ga;
	const uint8_t next = (uint8_t)((ga->tail + 1) % JV1080_KEY_FIFO);
	if (next == ga->head)
		return;
	ga->fifo[ga->tail] = code;
	ga->tail = next;
	ga_raise(b, GA_SOURCE_KEY);
}

static void ga_reset(jv1080_t *b)
{
	jv1080_ga_t *ga = &b->ga;
	memset(ga->config, 0, sizeof(ga->config));
	memset(ga->leds, 0, sizeof(ga->leds));
	memset(ga->scan_state, 0, sizeof(ga->scan_state));
	ga->pending = 0;
	ga->port_out = 0;
	ga->encoder_state = ga->dial;
	ga->encoder_delta = 0;
	ga->head = ga->tail = 0;
	ga->tick_a = ga->tick_b = ga->tick_c = 0;
}

static uint8_t ga_read(jv1080_t *b, uint32_t reg)
{
	jv1080_ga_t *ga = &b->ga;
	switch (reg)
	{
	case GA_ROWS: case GA_ROWS + 1: case GA_ROWS + 2: case GA_ROWS + 3:
		return ga->scan_state[reg - GA_ROWS];
	case GA_DIRECT_A:
		return (uint8_t)((~ga->direct[0] & 0xfe) | (ga->port_out & 0x01));
	case GA_DIRECT_B:
		return (uint8_t)~ga->direct[1];
	case GA_SOURCE:
	{
		unsigned source = 0;
		if (ga->pending == 0)
			return 0x0f;
		while (!((ga->pending >> source) & 1))
			source++;
		ga->pending &= (uint16_t)~(1u << source);
		ga_update(b);
		return (uint8_t)source;
	}
	case GA_ENCODER:
	{
		const int16_t delta = ga->encoder_delta;
		ga->encoder_delta = 0;
		return (uint8_t)(delta < -128 ? -128 : delta > 127 ? 127 : delta);
	}
	case GA_KEY:
	{
		uint8_t code;
		if (ga->head == ga->tail)
			return 0;
		code = ga->fifo[ga->head];
		ga->head = (uint8_t)((ga->head + 1) % JV1080_KEY_FIFO);
		if (ga->head != ga->tail)
			ga_raise(b, GA_SOURCE_KEY);
		return code;
	}
	default:
		if (reg >= GA_LEDS && reg < GA_LEDS + 8)
			return ga->leds[reg & 7];
		if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
			return ga->config[reg - GA_CONFIG];
		return 0;
	}
}

static void ga_write(jv1080_t *b, uint32_t reg, uint8_t data)
{
	jv1080_ga_t *ga = &b->ga;
	if (reg >= GA_LEDS && reg < GA_LEDS + 8)
		ga->leds[reg & 7] = data;
	else if (reg >= GA_CONFIG && reg < GA_CONFIG + 16)
		ga->config[reg - GA_CONFIG] = data;
	else if (reg == GA_LCD_COMMAND)
		lcd_command(&b->lcd, data);
	else if (reg == GA_LCD_DATA)
		lcd_data(&b->lcd, data);
	else if (reg == GA_DIRECT_A)
		ga->port_out = data;
}

static void ga_scan(jv1080_t *b)
{
	jv1080_ga_t *ga = &b->ga;
	for (int line = 0; line < 4; line++)
	{
		const uint8_t state = ga->keys[line];
		const uint8_t changed = (uint8_t)(state ^ ga->scan_state[line]);
		ga->scan_state[line] = state;
		for (int bit = 0; bit < 8; bit++)
			if ((changed >> bit) & 1)
				key_queue(b, (uint8_t)((line * 8 + bit) | (((state >> bit) & 1) ? 0x80 : 0x00)));
	}
	{
		const int32_t moved = ga->dial_pending < -128 ? -128 : ga->dial_pending > 127 ? 127 : ga->dial_pending;
		ga->dial_pending -= moved;
		ga->dial = (uint8_t)(ga->dial + moved);
		{
			const int8_t step = (int8_t)(ga->dial - ga->encoder_state);
			ga->encoder_state = ga->dial;
			if (step != 0)
			{
				ga->encoder_delta = (int16_t)(ga->encoder_delta + step);
				ga_raise(b, GA_SOURCE_ENCODER);
			}
		}
	}
	ga_raise(b, GA_SOURCE_TICK_A);
}

static void ga_frame(jv1080_t *b)
{
	jv1080_ga_t *ga = &b->ga;
	const uint32_t rate = xp_frame_rate(&b->xp);
	if (++ga->tick_a >= xp_frames_for(JV1080_TICK_A_FRAMES, rate))
	{
		ga->tick_a = 0;
		ga_scan(b);
	}
	if (++ga->tick_b >= xp_frames_for(JV1080_TICK_B_FRAMES, rate))
	{
		ga->tick_b = 0;
		ga_raise(b, GA_SOURCE_TICK_B);
	}
	if (++ga->tick_c >= xp_frames_for(JV1080_TICK_C_FRAMES, rate))
	{
		ga->tick_c = 0;
		ga_raise(b, GA_SOURCE_TICK_C);
	}
}

/* ---------------------------------------------------------------- the tone generator's wiring */

static void xp_irq(void *user, bool state)
{
	jv1080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ7, state);
}

/* ---------------------------------------------------------------- the SH-1's bus */

enum { DEV_NONE, DEV_XP, DEV_GA, DEV_CARD, DEV_CARD_STATUS };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x04000000 && address < 0x04004000)
	{
		*offset = address & 0x3fff;
		return DEV_XP;
	}
	if (address >= 0x04380000 && address < 0x04380040)
	{
		*offset = address & 0x3f;
		return DEV_GA;
	}
	if (address >= 0x02280000 && address < 0x02300000)
	{
		*offset = address & 0xffff;
		return (address & 0x10000) ? DEV_CARD_STATUS : DEV_CARD;
	}
	return DEV_NONE;
}

static uint8_t card_status(const jv1080_t *b)
{
	return (uint8_t)((b->data_card_size ? 0x02 : 0x00) | ((b->data_card_size && !b->data_card_protected) ? 0x01 : 0x00));
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	jv1080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_GA:
		return ga_read(b, offset);
	case DEV_XP:
	{
		const uint16_t word = xp_read(&b->xp, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_CARD:
		return b->data_card_size ? b->data_card[offset & (b->data_card_size - 1)] : 0xff;
	case DEV_CARD_STATUS:
		return card_status(b);
	default:
		return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	jv1080_t *b = user;
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
		return xp_read(&b->xp, offset >> 1, 0xffff);
	return (uint16_t)((bus_read8(user, address) << 8) | bus_read8(user, address + 1));
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	jv1080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_GA:
		ga_write(b, offset, data);
		break;
	case DEV_XP:
		xp_write(&b->xp, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00);
		break;
	case DEV_CARD:
		if (b->data_card_size && !b->data_card_protected)
		{
			b->data_card[offset & (b->data_card_size - 1)] = data;
			b->data_card_writes++;
		}
		break;
	default:
		break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	jv1080_t *b = user;
	uint32_t offset;
	if (decode(address, &offset) == DEV_XP)
	{
		xp_write(&b->xp, offset >> 1, data, 0xffff);
		return;
	}
	bus_write8(user, address, (uint8_t)(data >> 8));
	bus_write8(user, address + 1, (uint8_t)data);
}

static uint16_t bus_read_port(void *user, int port)
{
	const jv1080_t *b = user;
	uint16_t data = 0xffff;
	if (port != SH2_PORT_B)
		return data;
	if (!b->board_present[SCEMU_SRJV80_SLOTS] || (b->frame < b->pcm_out_until && b->pcm_out_until - b->frame <= JV1080_SAMPLE_RATE / 2))
		data &= (uint16_t)~(1u << PORT_B_PCM);
	for (int slot = 0; slot < SCEMU_SRJV80_SLOTS; slot++)
		if (!b->board_present[slot])
			data &= (uint16_t)~(1u << (PORT_B_EXP + slot));
	return data;
}

static uint16_t bus_read_adc(void *user, int channel)
{
	const jv1080_t *b = user;
	if (channel == 0)
		return b->data_card_size ? ADC_HEALTHY_CELL : 0;
	return channel == 1 ? ADC_HEALTHY_CELL : 0;
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	jv1080_t *b = user;
	if (channel == SH2_SCI0 && b->midi_out)
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the wave boards and the cards */

static void update_rom_id(jv1080_t *b)
{
	uint64_t id = b->base_id;
	for (int n = 0; n < JV1080_BOARDS; n++)
		if (b->board_present[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &b->board_id[n], sizeof(b->board_id[n]));
		}
	b->rom_id = id;
}

static int slot_index(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80)
		return slot >= 0 && slot < SCEMU_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_PCM)
		return slot == 0 ? SCEMU_SRJV80_SLOTS : -1;
	return -1;
}

const char *jv1080_set_board(jv1080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool pcm = kind == SCEMU_SLOT_PCM;
	const size_t base = pcm ? JV1080_PCM_BASE : JV1080_SRJV80_BASE + (size_t)slot * JV1080_SRJV80_STRIDE;
	const size_t window = pcm ? JV1080_PCM_SIZE : JV1080_SRJV80_SIZE;
	if (image)
	{
		if (pcm ? (size < 0x100000 || size > 0x200000 || (size & 0x7ffff)) : (size < 0x200000 || size > JV1080_SRJV80_SIZE || (size & 0x7ffff)))
			return pcm ? "PCM cards are 1 or 2 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	space_unmap(&b->wave_space, (uint32_t)base);
	if (pcm && image && b->board_present[index])
		b->pcm_out_until = b->frame + JV1080_SAMPLE_RATE / 2;
	b->board_present[index] = image != NULL;
	b->board_id[index] = 0;
	if (image)
	{
		wave_descramble(b->wave + base, image, size, WAVE_WIRING_SRJV80);
		space_map_memory(&b->wave_space, (uint32_t)base, (uint32_t)window, b->wave + base, (uint32_t)size, false);
		b->board_id[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id(b);
	return NULL;
}

bool jv1080_has_board(const jv1080_t *b, scemu_slot_kind_t kind, int slot)
{
	const int index = slot_index(kind, slot);
	return index >= 0 && b->board_present[index];
}

const char *jv1080_set_data_card(jv1080_t *b, const void *image, size_t size, bool write_protected)
{
	if (image && size != 0x8000 && size != JV1080_DATA_CARD_MAX)
		return "memory cards are 32 KB (M-256E) or 64 KB (M-512E)";
	memset(b->data_card, 0xff, sizeof(b->data_card));
	b->data_card_size = image ? (uint32_t)size : 0;
	b->data_card_protected = image && write_protected;
	if (image)
		memcpy(b->data_card, image, size);
	return NULL;
}

/* ---------------------------------------------------------------- lifetime */

bool jv1080_init(jv1080_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &jv1080_out_circuits[JV1080_OUT_JV1080], &b->analog_model);
	memset(b->data_card, 0xff, sizeof(b->data_card));
	b->display_period = JV1080_DISPLAY_REQUEST_CYCLES;
	midi_queue_init(&b->midi, JV1080_MIDI_PORTS, JV1080_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	b->boot_rom = scemu_copy(roms->boot_rom, JV1080_BOOT_ROM_SIZE);
	b->program_rom = scemu_copy(roms->program_rom, JV1080_PROGRAM_ROM_SIZE);
	b->wave = calloc(1, JV1080_WAVE_SPACE_SIZE);
	b->ram = calloc(1, JV1080_RAM_SIZE);
	b->sram = calloc(1, JV1080_SRAM_SIZE);
	if (!b->boot_rom || !b->program_rom || !b->wave || !b->ram || !b->sram)
		return false;
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_JV1080, roms, &owned);
	if (!wave)
		return false;
	memcpy(b->wave, wave, JV1080_WAVE_ROM_SIZE);
	free(owned);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, b->wave, JV1080_WAVE_ROM_SIZE);
	b->base_id = id;
	b->rom_id = id;

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		bus_read_port, NULL, bus_read_adc, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_set_model(&b->cpu, SH2_MODEL_SH7034);
	sh2_map(&b->cpu, 0x00000000, JV1080_BOOT_ROM_SIZE, b->boot_rom, false);
	sh2_map(&b->cpu, 0x01000000, JV1080_RAM_SIZE, b->ram, true);
	sh2_map(&b->cpu, 0x02000000, JV1080_PROGRAM_ROM_SIZE, b->program_rom, false);
	sh2_map(&b->cpu, 0x02380000, JV1080_SRAM_SIZE, b->sram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	xp_link_t link = { xp_irq, NULL, NULL, NULL, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	space_map_memory(&b->wave_space, 0, 1u << 24, b->wave, JV1080_WAVE_ROM_SIZE, false);
	if (!xp_init(&b->xp, &link, &b->jit, &b->wave_space.bus))
		return false;
	b->xp.state_strobes = XP_STROBES;
	lcd_init(&b->lcd);
	return true;
}

void jv1080_release(jv1080_t *b)
{
	sh2_jit_detach(&b->cpu);
	xp_release(&b->xp);
	free(b->sram);
	free(b->ram);
	free(b->wave);
	free(b->program_rom);
	free(b->boot_rom);
	b->sram = b->ram = b->wave = b->program_rom = b->boot_rom = NULL;
}

void jv1080_reset(jv1080_t *b)
{
	analog_stage_reset(&b->analog);
	b->cpu_overshoot = 0;
	b->cycle_quarters = 0;
	b->display_cycles = b->display_period;
	b->frame = 0;
	b->pcm_out_until = 0;
	b->stable_since = 0;
	memset(b->lcd_seen, 0, sizeof(b->lcd_seen));
	midi_queue_reset(&b->midi);
	xp_reset(&b->xp);
	lcd_reset(&b->lcd);
	ga_reset(b);
	sh2_reset(&b->cpu);
	b->blank_sram = sram_blank(b);
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	jv1080_t *b = user;
	(void)port;
	if (b->cpu.sci[SH2_SCI0].rx_pending)
		return false;
	sh2_sci_rx(&b->cpu, SH2_SCI0, byte);
	return true;
}

void jv1080_run_frame(jv1080_t *b)
{
	const uint32_t rate = xp_frame_rate(&b->xp);
	midi_queue_set_rate(&b->midi, rate);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	lcd_advance(&b->lcd, 1000000000u / rate);

	b->cycle_quarters += xp_per_frame(JV1080_CYCLE_QUARTERS_PER_FRAME, rate);
	const int64_t target = (int64_t)(b->cycle_quarters >> 2) - b->cpu_overshoot;
	b->cycle_quarters &= 3;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		if (slice > b->display_cycles)
			slice = b->display_cycles;
		const int taken = sh2_run(&b->cpu, (int)slice);
		ran += taken;
		uint32_t left = (uint32_t)taken;
		while (left >= b->display_cycles)
		{
			left -= b->display_cycles;
			b->display_cycles = b->display_period;
			sh2_set_dreq(&b->cpu, 0, true);
			sh2_set_dreq(&b->cpu, 0, false);
		}
		b->display_cycles -= left;
	}
	b->cpu_overshoot = ran > target ? (uint32_t)(ran - target) : 0;

	ga_frame(b);
	xp_run_frame(&b->xp);

	if (memcmp(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen)) != 0)
	{
		memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
		b->stable_since = b->frame;
	}
	if (b->analog.on)
	{
		int32_t words[JV1080_OUT_JV1080_CHANNELS];
		for (int n = 0; n < JV1080_OUT_JV1080_CHANNELS; n++)
			words[n] = xp_output(&b->xp, n);
		analog_stage_run(&b->analog, words, xp_frame_rate(&b->xp));
	}
	b->frame++;
}

bool jv1080_idle(const jv1080_t *b)
{
	return b->lcd.out.display_on && b->frame - b->stable_since >= (uint64_t)xp_frame_rate(&b->xp) * JV1080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t KEYS[] =
{
	{ SCEMU_BUTTON_PALETTE, 0x00 }, { SCEMU_BUTTON_F1, 0x01 }, { SCEMU_BUTTON_F4, 0x02 }, { SCEMU_BUTTON_F7, 0x03 },
	{ SCEMU_BUTTON_UTILITY, 0x04 }, { SCEMU_BUTTON_SOUND_B, 0x05 }, { SCEMU_BUTTON_PERFORM, 0x06 }, { SCEMU_BUTTON_USER_CARD, 0x07 },
	{ SCEMU_BUTTON_PARAMETER, 0x08 }, { SCEMU_BUTTON_F2, 0x09 }, { SCEMU_BUTTON_F5, 0x0a }, { SCEMU_BUTTON_F8, 0x0b },
	{ SCEMU_BUTTON_EFFECTS_ON_OFF, 0x0c }, { SCEMU_BUTTON_SOUND_C, 0x0d }, { SCEMU_BUTTON_PATCH, 0x0e }, { SCEMU_BUTTON_PRESET, 0x0f },
	{ SCEMU_BUTTON_PAGE, 0x10 }, { SCEMU_BUTTON_F3, 0x11 }, { SCEMU_BUTTON_F6, 0x12 }, { SCEMU_BUTTON_SYSTEM, 0x13 },
	{ SCEMU_BUTTON_SOUND_A, 0x14 }, { SCEMU_BUTTON_SOUND_D, 0x15 }, { SCEMU_BUTTON_RHYTHM, 0x16 }, { SCEMU_BUTTON_EXP, 0x17 },
	{ SCEMU_BUTTON_CURSOR_DOWN, 0x18 }, { SCEMU_BUTTON_CURSOR_LEFT, 0x19 }, { SCEMU_BUTTON_CURSOR_UP, 0x1b },
	{ SCEMU_BUTTON_CURSOR_RIGHT, 0x1c }, { SCEMU_BUTTON_SHIFT, 0x1d }, { SCEMU_BUTTON_EXIT, 0x1e }, { SCEMU_BUTTON_ENTER, 0x1f },
};

void jv1080_button(jv1080_t *b, scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_INC || button == SCEMU_BUTTON_DEC || button == SCEMU_BUTTON_VALUE)
	{
		const int reg = button == SCEMU_BUTTON_VALUE;
		const uint8_t mask = button == SCEMU_BUTTON_PREVIEW ? 0x02 : button == SCEMU_BUTTON_INC ? 0x04 :
			button == SCEMU_BUTTON_DEC ? 0x08 : 0x01;
		if (down)
			b->ga.direct[reg] |= mask;
		else
			b->ga.direct[reg] &= (uint8_t)~mask;
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(b->ga.keys, code, down);
}

void jv1080_dial(jv1080_t *b, int steps)
{
	b->ga.dial_pending += steps;
}

uint32_t jv1080_leds(const jv1080_t *b)
{
	return (uint32_t)b->ga.leds[0] | ((uint32_t)b->ga.leds[1] << 8) | ((uint32_t)b->ga.leds[2] << 16) |
		((uint32_t)(b->ga.port_out & 0x01) << 24);
}

/* ---------------------------------------------------------------- factory preset from the panel */

static void run_seconds(jv1080_t *b, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * xp_frame_rate(&b->xp));
	while (b->frame < end)
		jv1080_run_frame(b);
}

static bool wait_for(jv1080_t *b, const char *text, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * xp_frame_rate(&b->xp));
	while (!lcd_shows(&b->lcd.out, text))
	{
		if (b->frame >= end)
			return false;
		run_seconds(b, 0.1);
	}
	return true;
}

static void tap(jv1080_t *b, scemu_button_t button)
{
	jv1080_button(b, button, true);
	run_seconds(b, 0.2);
	jv1080_button(b, button, false);
	run_seconds(b, 0.6);
}

bool jv1080_factory_reset(jv1080_t *b)
{
	tap(b, SCEMU_BUTTON_UTILITY);
	if (!wait_for(b, "WRITE", 3) || !lcd_shows(&b->lcd.out, "COPY"))
		return false;
	tap(b, SCEMU_BUTTON_F7);
	if (!wait_for(b, "Internal", 3))
		return false;
	tap(b, SCEMU_BUTTON_DEC);
	tap(b, SCEMU_BUTTON_EXIT);
	tap(b, SCEMU_BUTTON_UTILITY);
	if (!wait_for(b, "WRITE", 3))
		return false;
	tap(b, SCEMU_BUTTON_CURSOR_DOWN);
	if (!wait_for(b, "FACTORY", 3))
		return false;
	tap(b, SCEMU_BUTTON_F7);
	if (!wait_for(b, "Press ENTER", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "COMPLETE", 10))
		return false;
	const uint64_t limit = b->frame + 60 * (uint64_t)xp_frame_rate(&b->xp);
	do
		jv1080_run_frame(b);
	while (!(jv1080_idle(b) && lcd_shows(&b->lcd.out, "PLAY")) && b->frame < limit);
	if (b->frame >= limit)
		return false;
	b->blank_sram = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return jv1080_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return jv1080_init(b, roms, config); }
static void ops_release(void *b) { jv1080_release(b); }
static void ops_reset(void *b) { jv1080_reset(b); }
static void ops_run_frame(void *b) { jv1080_run_frame(b); }
static bool ops_idle(const void *b) { return jv1080_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const jv1080_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const jv1080_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xp_frame_rate(&((const jv1080_t *)b)->xp); }
static int ops_output_count(const void *b) { (void)b; return JV1080_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const jv1080_t *b = board;
	return b->analog.on ? b->analog.out[pair * 2 + channel] : xp_output(&b->xp, pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((jv1080_t *)b)->analog; }

static const char *ops_set_board(void *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	return jv1080_set_board(b, kind, slot, image, size);
}

static bool ops_has_board(const void *b, scemu_slot_kind_t kind, int slot) { return jv1080_has_board(b, kind, slot); }

static const char *ops_set_data_card(void *b, const void *image, size_t size, bool write_protected)
{
	return jv1080_set_data_card(b, image, size, write_protected);
}

static void ops_set_data_card_protect(void *board, bool write_protected)
{
	jv1080_t *b = board;
	b->data_card_protected = b->data_card_size && write_protected;
}

static bool ops_has_data_card(const void *b) { return ((const jv1080_t *)b)->data_card_size != 0; }
static bool ops_data_card_protected(const void *b) { return ((const jv1080_t *)b)->data_card_protected; }

static uint32_t ops_data_card_writes(const void *b) { return ((const jv1080_t *)b)->data_card_writes; }

static size_t ops_data_card_get(const void *board, void *buffer, size_t size)
{
	const jv1080_t *b = board;
	if (!buffer)
		return b->data_card_size;
	if (!b->data_card_size || size < b->data_card_size)
		return 0;
	memcpy(buffer, b->data_card, b->data_card_size);
	return b->data_card_size;
}

static midi_queue_t *ops_midi(void *b) { return &((jv1080_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	jv1080_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { jv1080_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return jv1080_leds(b); }

static const scemu_lcd_t *ops_lcd(void *board)
{
	jv1080_t *b = board;
	b->lcd_view = b->lcd.out;
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { ((jv1080_t *)board)->lcd.out.changed = false; }
static scemu_display_kind_t ops_display_kind(const void *board) { (void)board; return SCEMU_DISPLAY_CHARACTER; }
static void ops_dial(void *b, int steps) { jv1080_dial(b, steps); }
static bool ops_memory_damaged(const void *b) { return ((const jv1080_t *)b)->blank_sram; }
static bool ops_factory_reset(void *b) { return jv1080_factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return JV1080_SRAM_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const jv1080_t *b = board;
	if (size < JV1080_SRAM_SIZE)
		return 0;
	memcpy(buffer, b->sram, JV1080_SRAM_SIZE);
	return JV1080_SRAM_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	jv1080_t *b = board;
	if (size != JV1080_SRAM_SIZE)
		return false;
	memcpy(b->sram, buffer, JV1080_SRAM_SIZE);
	sh2_jit_written(&b->cpu, 0x02380000, JV1080_SRAM_SIZE);
	b->blank_sram = sram_blank(b);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	jv1080_t *b = user;
	sh2_jit_flush(&b->cpu);
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	return true;
}

void jv1080_state_register(jv1080_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRDJ");
	state_var(reg, 1, b->cpu_overshoot);
	state_var(reg, 2, b->cycle_quarters);
	state_var(reg, 3, b->display_cycles);
	state_var(reg, 4, b->frame);
	state_var(reg, 5, b->stable_since);

	state_chunk(reg, "SH1 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "RAM ");
	state_block(reg, 1, b->ram, JV1080_RAM_SIZE);

	state_chunk(reg, "SRAM");
	state_block(reg, 1, b->sram, JV1080_SRAM_SIZE);
	state_bool(reg, 2, b->blank_sram);

	state_chunk(reg, "CARD");
	state_var(reg, 1, b->data_card_size);
	state_bool(reg, 2, b->data_card_protected);
	state_array(reg, 3, b->data_card);

	state_chunk(reg, "XP  ");
	xp_state(&b->xp, reg);

	state_chunk(reg, "GAJ ");
	state_array(reg, 1, b->ga.config);
	state_array(reg, 2, b->ga.leds);
	state_var(reg, 3, b->ga.pending);
	state_array(reg, 4, b->ga.scan_state);
	state_var(reg, 5, b->ga.port_out);
	state_var(reg, 6, b->ga.encoder_state);
	state_var(reg, 7, b->ga.encoder_delta);
	state_array(reg, 8, b->ga.fifo);
	state_var(reg, 9, b->ga.head);
	state_var(reg, 10, b->ga.tail);
	state_array(reg, 11, b->ga.keys);
	state_array(reg, 12, b->ga.direct);
	state_var(reg, 13, b->ga.dial);
	state_var(reg, 14, b->ga.dial_pending);
	state_var(reg, 15, b->ga.tick_a);
	state_var(reg, 16, b->ga.tick_b);
	state_var(reg, 17, b->ga.tick_c);

	state_chunk(reg, "LCD ");
	lcd_state(&b->lcd, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { jv1080_state_register(board, reg); }

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	jv1080_t *b = board;
	if (space == SCEMU_SPACE_PROGRAM)
		scemu_peek_cpu(&b->cpu, address, buffer, count);
	else
		space_peek(&b->wave_space, address, buffer, count, width);
}

const scemu_board_ops_t jv1080_board_ops =
{
	ops_validate_roms, ops_init, ops_release, ops_reset, ops_run_frame, ops_idle, ops_frame, ops_rom_id, ops_sample_rate,
	ops_output_count, ops_output, ops_set_board, ops_has_board,
	ops_set_data_card, ops_set_data_card_protect, ops_has_data_card, ops_data_card_protected, ops_data_card_get,
	ops_midi, ops_set_midi_out, ops_button, ops_leds, ops_lcd, ops_lcd_ack, NULL, NULL, ops_display_kind, ops_dial, ops_memory_damaged, ops_factory_reset,
	ops_nvram_size, ops_nvram_get, ops_nvram_set,
	ops_state_register,
	ops_read,
	NULL, NULL, NULL, NULL, NULL,
	NULL, NULL,
	.data_card_writes = ops_data_card_writes,
	.analog = ops_analog,
};
