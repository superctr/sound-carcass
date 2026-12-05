#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

#define GA_SOURCE_DIAL_DOWN 3
#define GA_SOURCE_DIAL_UP 4
#define GA_SOURCE_GP 5

#define ADC_NO_CELL 0x3ff
#define ADC_CELL 0x266
#define PORT7_CARD_STATUS 0x20

const char *jv880_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != JV880_INTERNAL_ROM_SIZE)
		return "the H8/532's ROM must be 32 KB";
	if (!roms->program_rom || roms->program_rom_size != JV880_PROGRAM_ROM_SIZE)
		return "program ROM must be 256 KB";
	return wave_set_check(&WAVE_SET_JV880, roms);
}

static bool sram_blank(const jv880_t *b)
{
	for (size_t n = 0; n < JV880_SRAM_SIZE; n++)
		if (b->sram[n])
			return false;
	return true;
}

/* ---------------------------------------------------------------- the GP-4's system registers */

static void ga_int(jv880_t *b, int source)
{
	if (((b->ga_enable >> (source - 1)) & 1) && b->ga_trigger == 0)
	{
		b->ga_trigger = (uint8_t)source;
		h8500_set_irq(&b->cpu, H8500_IRQ0, true);
	}
}

static void gp_irq(void *user, bool state)
{
	jv880_t *b = user;
	if (state && !b->gp_irq)
		ga_int(b, GA_SOURCE_GP);
	b->gp_irq = state;
}

static uint8_t ga_read(jv880_t *b, uint32_t offset)
{
	if (offset != 2)
		return 0;
	const uint8_t trigger = b->ga_trigger;
	b->ga_trigger = 0;
	h8500_set_irq(&b->cpu, H8500_IRQ0, false);
	return trigger;
}

static void lamp_scan(jv880_t *b, uint8_t was_select)
{
	const uint8_t lines = b->port7_out & b->port7_ddr & 0x1f;
	for (int common = 0; common < 2; common++)
	{
		const bool was = !((was_select >> common) & 1), now = !((b->panel_select >> common) & 1);
		if (was && !now)
			b->lamps[common] = b->lamp_lines[common];
		if (now)
			b->lamp_lines[common] = (was ? b->lamp_lines[common] : 0) | lines;
	}
}

static void ga_write(jv880_t *b, uint32_t offset, uint8_t data)
{
	if (offset == 1)
	{
		const uint8_t was = b->panel_select;
		b->panel_select = data;
		lamp_scan(b, was);
	}
	else if (offset == 2)
	{
		b->ga_enable = data;
		b->ga_trigger = 0;
		h8500_set_irq(&b->cpu, H8500_IRQ0, false);
	}
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_RAM, DEV_SRAM, DEV_GP, DEV_GA, DEV_LCD, DEV_CARD };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x0f000 && address < 0x0f400)
	{
		*offset = address & 0x3f;
		return DEV_GP;
	}
	if (address >= 0x0f400 && address < 0x0f404)
	{
		*offset = address & 3;
		return DEV_GA;
	}
	if (address >= 0x0f404 && address < 0x0f406)
	{
		*offset = address & 1;
		return DEV_LCD;
	}
	if (address >= 0x88000 && address < 0x8e000)
	{
		*offset = address - 0x88000;
		return DEV_RAM;
	}
	if ((address >= 0xc0000 && address < 0xc8000) || (address >= 0xd0000 && address < 0xd8000))
	{
		*offset = address & 0x7fff;
		return DEV_SRAM;
	}
	if (address >= 0xe0000 && address < 0xf8000)
	{
		*offset = address - 0xe0000;
		return DEV_CARD;
	}
	return DEV_NONE;
}

static bool card_status_selected(const jv880_t *b)
{
	return (b->port7_out & b->port7_ddr & PORT7_CARD_STATUS) != 0;
}

static uint8_t card_read(const jv880_t *b, uint32_t offset)
{
	if (card_status_selected(b))
		return (uint8_t)(0xfc | (b->data_card_size ? 0x02 : 0x00) | ((b->data_card_size && !b->data_card_protected) ? 0x01 : 0x00));
	return b->data_card_size ? b->data_card[offset & (b->data_card_size - 1)] : 0xff;
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	jv880_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_RAM:  return b->ram[offset];
	case DEV_SRAM: return b->sram[offset];
	case DEV_GP:   return gp_read(&b->gp, (uint8_t)offset);
	case DEV_GA:   return ga_read(b, offset);
	case DEV_LCD:  return offset ? lcd_read_data(&b->lcd) : lcd_read_status(&b->lcd);
	case DEV_CARD: return card_read(b, offset);
	default:       return 0;
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	jv880_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_RAM:  b->ram[offset] = data; break;
	case DEV_SRAM: b->sram[offset] = data; break;
	case DEV_GP:   gp_write(&b->gp, (uint8_t)offset, data); break;
	case DEV_GA:   ga_write(b, offset, data); break;
	case DEV_CARD:
		if (!card_status_selected(b) && b->data_card_size && !b->data_card_protected)
		{
			b->data_card[offset & (b->data_card_size - 1)] = data;
			b->data_card_writes++;
		}
		break;
	case DEV_LCD:
		if (offset)
			lcd_data(&b->lcd, data);
		else
			lcd_command(&b->lcd, data);
		break;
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
	const jv880_t *b = user;
	if (port != H8500_PORT7)
		return 0xff;
	uint8_t pins = 0xff;
	if (!b->socket_present[JV880_SOCKET_PCM] || (b->frame < b->pcm_out_until && b->pcm_out_until - b->frame <= JV880_SAMPLE_RATE / 2))
		pins &= (uint8_t)~0x40;
	if (!b->socket_present[JV880_SOCKET_EXP])
		pins &= (uint8_t)~0x80;
	for (int row = 0; row < 3; row++)
		if (!((b->panel_select >> (2 + row)) & 1))
			pins &= (uint8_t)~b->keys[row];
	return pins;
}

static void bus_write_port(void *user, int port, uint8_t data, uint8_t ddr)
{
	jv880_t *b = user;
	if (port == H8500_PORT7)
	{
		b->port7_out = data;
		b->port7_ddr = ddr;
		lamp_scan(b, b->panel_select);
	}
}

static uint16_t bus_read_adc(void *user, int channel)
{
	const jv880_t *b = user;
	if (channel == 0)
		return b->data_card_size ? ADC_CELL : ADC_NO_CELL;
	return channel == 1 ? ADC_CELL : 0;
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	jv880_t *b = user;
	if (channel == H8500_SCI1 && b->midi_out)
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the expansion board and the cards */

static void update_rom_id(jv880_t *b)
{
	uint64_t id = b->base_id;
	for (int n = 0; n < JV880_SOCKETS; n++)
		if (b->socket_present[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &b->socket_id[n], sizeof(b->socket_id[n]));
		}
	b->rom_id = id;
}

static int socket_of(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80 && slot == 0)
		return JV880_SOCKET_EXP;
	if (kind == SCEMU_SLOT_PCM && slot == 0)
		return JV880_SOCKET_PCM;
	return -1;
}

/* the board's or the card's mask ROM reads through the same wiring as the internal ones; a card smaller than its
   chip select repeats through it */
const char *jv880_set_board(jv880_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int socket = socket_of(kind, slot);
	if (socket < 0)
		return "no such socket";
	const bool pcm = socket == JV880_SOCKET_PCM;
	const size_t base = pcm ? JV880_PCM_BASE : JV880_EXP_BASE;
	const size_t window = pcm ? JV880_PCM_SIZE : JV880_EXP_SIZE;
	if (image)
	{
		if (pcm ? (size != 0x100000 && size != 0x200000) : (size < 0x200000 || size > JV880_EXP_SIZE || (size & 0x7ffff)))
			return pcm ? "PCM cards are 1 or 2 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	space_unmap(&b->wave_space, (uint32_t)base);
	if (pcm && image && b->socket_present[socket])
		b->pcm_out_until = b->frame + JV880_SAMPLE_RATE / 2;
	b->socket_present[socket] = image != NULL;
	b->socket_id[socket] = 0;
	if (image)
	{
		wave_descramble(b->wave + base, image, size, WAVE_WIRING_SRJV80);
		space_map_memory(&b->wave_space, (uint32_t)base, (uint32_t)window, b->wave + base, (uint32_t)size, false);
		b->socket_id[socket] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id(b);
	return NULL;
}

bool jv880_has_board(const jv880_t *b, scemu_slot_kind_t kind, int slot)
{
	const int socket = socket_of(kind, slot);
	return socket >= 0 && b->socket_present[socket];
}

const char *jv880_set_data_card(jv880_t *b, const void *image, size_t size, bool write_protected)
{
	if (image && size != JV880_DATA_CARD_SIZE)
		return "the JV-880 takes an M-256E memory card, 32 KB";
	memset(b->data_card, 0xff, sizeof(b->data_card));
	b->data_card_size = image ? (uint32_t)size : 0;
	b->data_card_protected = image && write_protected;
	if (image)
		memcpy(b->data_card, image, size);
	return NULL;
}

/* ---------------------------------------------------------------- lifetime */

bool jv880_init(jv880_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	memset(b->data_card, 0xff, sizeof(b->data_card));
	midi_queue_init(&b->midi, JV880_MIDI_PORTS, JV880_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	b->internal_rom = scemu_copy(roms->boot_rom, JV880_INTERNAL_ROM_SIZE);
	b->program_rom = scemu_copy(roms->program_rom, JV880_PROGRAM_ROM_SIZE);
	b->wave = calloc(1, JV880_WAVE_SPACE_SIZE);
	b->ram = calloc(1, JV880_RAM_SIZE);
	b->ext_ram = calloc(1, JV880_EXT_RAM_SIZE);
	b->sram = calloc(1, JV880_SRAM_SIZE);
	if (!b->internal_rom || !b->program_rom || !b->wave || !b->ram || !b->ext_ram || !b->sram)
		return false;
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_JV880, roms, &owned);
	if (!wave)
		return false;
	memcpy(b->wave, wave, JV880_WAVE_ROM_SIZE);
	free(owned);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, b->wave, JV880_WAVE_ROM_SIZE);
	b->base_id = id;
	b->rom_id = id;

	h8500_bus_t bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, b
	};
	h8500_init_model(&b->cpu, &bus, H8500_H8532);
	h8500_map(&b->cpu, 0x00000, JV880_INTERNAL_ROM_SIZE, b->internal_rom, false);
	h8500_map(&b->cpu, 0x08000, JV880_RAM_SIZE, b->ram, true);
	h8500_map(&b->cpu, 0x10000, 0x30000, b->program_rom + 0x10000, false);
	h8500_map(&b->cpu, 0x40000, 0x10000, b->program_rom, false);
	h8500_map(&b->cpu, 0xa0000, JV880_EXT_RAM_SIZE, b->ext_ram, true);
	h8500_map(&b->cpu, 0xc0000, JV880_SRAM_SIZE, b->sram, true);
	h8500_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	gp_link_t link = { gp_irq, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	space_map_memory(&b->wave_space, 0, JV880_WAVE_ROM_SIZE, b->wave, 0, false);
	gp_init(&b->gp, &link, true, &b->wave_space.bus);
	analog_stage_init(&b->analog, &jv880_out_main_circuit, &b->analog_model);
	lcd_init(&b->lcd);
	return true;
}

void jv880_release(jv880_t *b)
{
	h8500_jit_detach(&b->cpu);
	free(b->sram);
	free(b->ext_ram);
	free(b->ram);
	free(b->wave);
	free(b->program_rom);
	free(b->internal_rom);
	b->sram = b->ext_ram = b->ram = b->wave = b->program_rom = b->internal_rom = NULL;
}

void jv880_reset(jv880_t *b)
{
	b->cpu_quarters = 0;
	b->gp_half_clocks = 0;
	b->cpu_overshoot = 0;
	b->gp_pair = 0;
	analog_stage_reset(&b->analog);
	b->ga_enable = 0;
	b->ga_trigger = 0;
	b->panel_select = 0xff;
	b->gp_irq = false;
	b->port7_out = 0;
	b->port7_ddr = 0;
	memset(b->lamp_lines, 0, sizeof(b->lamp_lines));
	memset(b->lamps, 0, sizeof(b->lamps));
	b->dial_frames = 0;
	b->frame = 0;
	b->pcm_out_until = 0;
	b->stable_since = 0;
	memset(b->lcd_seen, 0, sizeof(b->lcd_seen));
	midi_queue_reset(&b->midi);
	gp_reset(&b->gp);
	lcd_reset(&b->lcd);
	h8500_set_irq(&b->cpu, H8500_IRQ0, false);
	h8500_reset(&b->cpu);
	b->blank_sram = sram_blank(b);
}

/* ---------------------------------------------------------------- the frame */

uint32_t jv880_sample_rate(const jv880_t *b)
{
	(void)b;
	return JV880_SAMPLE_RATE;
}

static bool midi_take(void *user, int port, uint8_t byte)
{
	jv880_t *b = user;
	(void)port;
	if (b->cpu.sci[H8500_SCI1].rx_pending)
		return false;
	h8500_sci_rx(&b->cpu, H8500_SCI1, byte);
	return true;
}

static void dial_poll(jv880_t *b)
{
	if (b->dial_pending > 0)
	{
		b->dial_pending--;
		ga_int(b, GA_SOURCE_DIAL_UP);
	}
	else if (b->dial_pending < 0)
	{
		b->dial_pending++;
		ga_int(b, GA_SOURCE_DIAL_DOWN);
	}
}

void jv880_run_frame(jv880_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	lcd_advance(&b->lcd, 1000000000u / JV880_SAMPLE_RATE);

	if (++b->dial_frames >= JV880_DIAL_FRAMES)
	{
		b->dial_frames = 0;
		dial_poll(b);
	}

	b->cpu_quarters += JV880_H8_QUARTERS_PER_FRAME;
	const int32_t cycles = (int32_t)(b->cpu_quarters >> 2) - b->cpu_overshoot;
	b->cpu_quarters &= 3;
	if (cycles > 0)
	{
		const int ran = h8500_run(&b->cpu, cycles);
		b->cpu_overshoot = ran > cycles ? ran - cycles : 0;
	}
	else
		b->cpu_overshoot = -cycles;

	if (b->gp_pair + 1 < gp_pairs(&b->gp))
		b->gp_pair++;
	b->gp_half_clocks += JV880_GP_HALF_CLOCKS_PER_FRAME;
	while (b->gp_half_clocks >= 2 * gp_frame_clocks(&b->gp))
	{
		b->gp_half_clocks -= 2 * gp_frame_clocks(&b->gp);
		gp_run_frame(&b->gp);
		b->gp_pair = 0;
	}
	if (b->analog.on)
	{
		const int32_t words[2] = { gp_output(&b->gp, b->gp_pair, 0) * 32, gp_output(&b->gp, b->gp_pair, 1) * 32 };
		analog_stage_run(&b->analog, words, JV880_SAMPLE_RATE);
	}

	if (memcmp(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen)) != 0)
	{
		memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
		b->stable_since = b->frame;
	}
	b->frame++;
}

bool jv880_idle(const jv880_t *b)
{
	return b->lcd.out.display_on && b->frame - b->stable_since >= (uint64_t)jv880_sample_rate(b) * JV880_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_LEFT, MATRIX_KEY(0, 0) }, { SCEMU_BUTTON_CURSOR_RIGHT, MATRIX_KEY(0, 1) },
	{ SCEMU_BUTTON_TONE_SELECT, MATRIX_KEY(0, 2) },
	{ SCEMU_BUTTON_PART_1, MATRIX_KEY(0, 3) }, { SCEMU_BUTTON_VALUE, MATRIX_KEY(0, 4) },
	{ SCEMU_BUTTON_PART_2, MATRIX_KEY(1, 0) }, { SCEMU_BUTTON_PART_3, MATRIX_KEY(1, 1) },
	{ SCEMU_BUTTON_PART_4, MATRIX_KEY(1, 2) }, { SCEMU_BUTTON_ENTER, MATRIX_KEY(1, 2) },
	{ SCEMU_BUTTON_UTILITY, MATRIX_KEY(1, 3) }, { SCEMU_BUTTON_PREVIEW, MATRIX_KEY(1, 4) },
	{ SCEMU_BUTTON_PERFORM, MATRIX_KEY(2, 0) }, { SCEMU_BUTTON_EDIT, MATRIX_KEY(2, 1) },
	{ SCEMU_BUTTON_SYSTEM, MATRIX_KEY(2, 2) }, { SCEMU_BUTTON_RHYTHM, MATRIX_KEY(2, 3) },
};

void jv880_button(jv880_t *b, scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(b->keys, code, down);
}

void jv880_dial(jv880_t *b, int steps)
{
	b->dial_pending += steps;
}

static uint32_t jv880_leds(const jv880_t *b)
{
	return (uint32_t)b->lamps[0] | ((uint32_t)b->lamps[1] << 5);
}

/* ---------------------------------------------------------------- factory preset from the panel */

static void run_seconds(jv880_t *b, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * jv880_sample_rate(b));
	while (b->frame < end)
		jv880_run_frame(b);
}

static bool wait_for(jv880_t *b, const char *text, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * jv880_sample_rate(b));
	while (!lcd_shows(&b->lcd.out, text))
	{
		if (b->frame >= end)
			return false;
		run_seconds(b, 0.1);
	}
	return true;
}

static void tap(jv880_t *b, scemu_button_t button)
{
	jv880_button(b, button, true);
	run_seconds(b, 0.2);
	jv880_button(b, button, false);
	run_seconds(b, 0.6);
}

static bool turn_to(jv880_t *b, int steps, const char *text)
{
	jv880_dial(b, steps);
	return wait_for(b, text, 3);
}

bool jv880_factory_reset(jv880_t *b)
{
	tap(b, SCEMU_BUTTON_UTILITY);
	if (!wait_for(b, "Util:", 3) || !turn_to(b, 8, "Memory protect"))
		return false;
	tap(b, SCEMU_BUTTON_CURSOR_RIGHT);
	if (!turn_to(b, -1, "OFF"))
		return false;
	tap(b, SCEMU_BUTTON_CURSOR_LEFT);
	if (!turn_to(b, 1, "Factory preset"))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "Are you sure?", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "Complete", 10))
		return false;
	const uint64_t limit = b->frame + 60 * (uint64_t)JV880_SAMPLE_RATE;
	do
		jv880_run_frame(b);
	while (!(jv880_idle(b) && lcd_shows(&b->lcd.out, "Perf")) && b->frame < limit);
	if (b->frame >= limit)
		return false;
	b->blank_sram = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return jv880_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return jv880_init(b, roms, config); }
static void ops_release(void *b) { jv880_release(b); }
static void ops_reset(void *b) { jv880_reset(b); }
static void ops_run_frame(void *b) { jv880_run_frame(b); }
static bool ops_idle(const void *b) { return jv880_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const jv880_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const jv880_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return jv880_sample_rate(b); }
static int ops_output_count(const void *b) { (void)b; return 1; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const jv880_t *b = board;
	if (pair != 0)
		return 0;
	if (b->analog.on)
		return b->analog.out[channel];
	return gp_output(&b->gp, b->gp_pair, channel) * 32;
}

static analog_stage_t *ops_analog(void *b) { return &((jv880_t *)b)->analog; }

static const char *ops_set_board(void *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	return jv880_set_board(b, kind, slot, image, size);
}

static bool ops_has_board(const void *b, scemu_slot_kind_t kind, int slot) { return jv880_has_board(b, kind, slot); }

static const char *ops_set_data_card(void *b, const void *image, size_t size, bool write_protected)
{
	return jv880_set_data_card(b, image, size, write_protected);
}

static void ops_set_data_card_protect(void *board, bool write_protected)
{
	jv880_t *b = board;
	b->data_card_protected = b->data_card_size && write_protected;
}

static bool ops_has_data_card(const void *b) { return ((const jv880_t *)b)->data_card_size != 0; }
static bool ops_data_card_protected(const void *b) { return ((const jv880_t *)b)->data_card_protected; }

static uint32_t ops_data_card_writes(const void *b) { return ((const jv880_t *)b)->data_card_writes; }

static size_t ops_data_card_get(const void *board, void *buffer, size_t size)
{
	const jv880_t *b = board;
	if (!buffer)
		return b->data_card_size;
	if (!b->data_card_size || size < b->data_card_size)
		return 0;
	memcpy(buffer, b->data_card, b->data_card_size);
	return b->data_card_size;
}

static midi_queue_t *ops_midi(void *b) { return &((jv880_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	jv880_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { jv880_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return jv880_leds(b); }

static const scemu_lcd_t *ops_lcd(void *board)
{
	jv880_t *b = board;
	b->lcd_view = b->lcd.out;
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { ((jv880_t *)board)->lcd.out.changed = false; }
static scemu_display_kind_t ops_display_kind(const void *board) { (void)board; return SCEMU_DISPLAY_CHARACTER; }
static void ops_dial(void *b, int steps) { jv880_dial(b, steps); }
static bool ops_memory_damaged(const void *b) { return ((const jv880_t *)b)->blank_sram; }
static bool ops_factory_reset(void *b) { return jv880_factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return JV880_SRAM_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const jv880_t *b = board;
	if (size < JV880_SRAM_SIZE)
		return 0;
	memcpy(buffer, b->sram, JV880_SRAM_SIZE);
	return JV880_SRAM_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	jv880_t *b = board;
	if (size != JV880_SRAM_SIZE)
		return false;
	memcpy(b->sram, buffer, JV880_SRAM_SIZE);
	b->blank_sram = sram_blank(b);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	jv880_t *b = user;
	h8500_set_irq(&b->cpu, H8500_IRQ0, b->ga_trigger != 0);
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	return true;
}

void jv880_state_register(jv880_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRD8");
	state_var(reg, 1, b->cpu_quarters);
	state_var(reg, 2, b->gp_half_clocks);
	state_var(reg, 3, b->cpu_overshoot);
	state_var(reg, 4, b->gp_pair);
	state_var(reg, 5, b->ga_enable);
	state_var(reg, 6, b->ga_trigger);
	state_var(reg, 7, b->panel_select);
	state_bool(reg, 8, b->gp_irq);
	state_array(reg, 9, b->keys);
	state_var(reg, 10, b->port7_out);
	state_var(reg, 11, b->port7_ddr);
	state_array(reg, 12, b->lamp_lines);
	state_array(reg, 13, b->lamps);
	state_var(reg, 14, b->dial_pending);
	state_var(reg, 15, b->dial_frames);
	state_var(reg, 16, b->frame);
	state_var(reg, 17, b->stable_since);

	state_chunk(reg, "CPU ");
	h8500_state(&b->cpu, reg);

	state_chunk(reg, "RAM ");
	state_block(reg, 1, b->ram, JV880_RAM_SIZE);
	state_block(reg, 2, b->ext_ram, JV880_EXT_RAM_SIZE);

	state_chunk(reg, "SRAM");
	state_block(reg, 1, b->sram, JV880_SRAM_SIZE);
	state_bool(reg, 2, b->blank_sram);

	state_chunk(reg, "CARD");
	state_var(reg, 1, b->data_card_size);
	state_bool(reg, 2, b->data_card_protected);
	state_array(reg, 3, b->data_card);

	state_chunk(reg, "GP  ");
	gp_state(&b->gp, reg);

	state_chunk(reg, "LCD ");
	lcd_state(&b->lcd, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { jv880_state_register(board, reg); }

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	jv880_t *b = board;
	if (space == SCEMU_SPACE_WAVE)
	{
		space_peek(&b->wave_space, address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		uint8_t v = 0;
		for (int r = 0; r < b->cpu.region_count; r++)
		{
			const h8500_region_t *g = &b->cpu.regions[r];
			if (a >= g->base && a - g->base < g->size)
			{
				v = g->data[a - g->base];
				break;
			}
		}
		uint32_t offset;
		const int dev = decode(a, &offset);
		if (dev == DEV_RAM)
			v = b->ram[offset];
		else if (dev == DEV_SRAM)
			v = b->sram[offset];
		buffer[n] = v;
	}
}

const scemu_board_ops_t jv880_board_ops =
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
