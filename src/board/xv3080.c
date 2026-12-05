#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include "periph/xv_ga.h"

#define GA_LCD_COMMAND 0x38
#define GA_LCD_DATA 0x39

const char *xv3080_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != XV3080_BOOT_ROM_SIZE)
		return "mask ROM must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != XV3080_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	return wave_set_check(&WAVE_SET_XV, roms);
}

/* ---------------------------------------------------------------- the gate array */

static void ga_write(xv3080_t *b, uint32_t reg, uint8_t data)
{
	b->ga.regs[reg] = data;
	switch (reg)
	{
	case GA_LCD_COMMAND:
		lcd_command(&b->lcd, data);
		break;
	case GA_LCD_DATA:
		lcd_data(&b->lcd, data);
		break;
	default:
		break;
	}
}

static void ga_frame(xv3080_t *b)
{
	xv_ga_t *ga = &b->ga;
	const uint32_t rate = xp_frame_rate(&b->master);
	ga->scan_phase += XV3080_SCAN_HZ;
	if (ga->scan_phase >= rate)
	{
		ga->scan_phase -= rate;
		xv_ga_scan(ga, &b->cpu);
	}
	if (++ga->tick_frames >= xp_frames_for(XV3080_TICK_FRAMES, rate))
	{
		ga->tick_frames = 0;
		xv_ga_raise(ga, &b->cpu, XV_GA_SOURCE_TICK);
	}
	if (++ga->sensing_frames >= xp_frames_for(XV3080_SENSING_FRAMES, rate))
	{
		ga->sensing_frames = 0;
		xv_ga_raise(ga, &b->cpu, XV_GA_SOURCE_SENSING);
	}
}

/* ---------------------------------------------------------------- the chips' wiring */

static void master_irq(void *user, bool state)
{
	xv3080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ1, state);
}

static void slave_irq(void *user, bool state)
{
	xv3080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ2, state);
}

static int32_t master_link_in(void *user, int strobe)
{
	xv3080_t *b = user;
	return xp_port_a_out(&b->slave, strobe);
}

static int32_t slave_link_in(void *user, int strobe)
{
	xv3080_t *b = user;
	return xp_port_a_out(&b->master, strobe);
}

/* ---------------------------------------------------------------- the SH-2's bus */

#define CARD_LINES 0x3a
#define CARD_IN 0x01
#define CARD_WRITABLE 0x02
#define CARD_READY 0x04
#define CARD_ALE 0x01
#define CARD_CLE 0x02
#define CARD_NOT_WP 0x04
#define CARD_CE 0x08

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

static uint8_t card_lines(const xv3080_t *b)
{
	uint8_t lines = 0xf8;
	if (smartmedia_present(&b->card) && b->cpu.cycles >= b->card_back)
		lines |= (uint8_t)(CARD_IN | CARD_READY | (b->card.protected_ ? 0 : CARD_WRITABLE));
	return lines;
}

static void card_write(xv3080_t *b, uint8_t data)
{
	const uint8_t latch = b->card_latch;
	if (!(latch & CARD_CE))
		return;
	if (latch & CARD_CLE)
		smartmedia_command(&b->card, data, (latch & CARD_NOT_WP) != 0);
	else if (latch & CARD_ALE)
		smartmedia_address(&b->card, data);
	else
		smartmedia_write(&b->card, data);
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	xv3080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return b->sram[offset];
	case DEV_RAM:  return b->ram[offset];
	case DEV_CARD_LATCH: return b->card_latch;
	case DEV_CARD: return (b->card_latch & CARD_CE) ? smartmedia_read(&b->card, (b->card_latch & CARD_NOT_WP) != 0) : 0xff;
	case DEV_GA:   return offset == CARD_LINES ? card_lines(b) : xv_ga_read(&b->ga, &b->cpu, offset, 0);
	case DEV_XP0:
	{
		const uint16_t word = xp_read(&b->master, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_XP1:
	{
		const uint16_t word = xp_read(&b->slave, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	default:       return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	xv3080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return (uint16_t)((b->sram[offset] << 8) | b->sram[offset + 1]);
	case DEV_XP0:  return xp_read(&b->master, offset >> 1, 0xffff);
	case DEV_XP1:  return xp_read(&b->slave, offset >> 1, 0xffff);
	case DEV_NONE: return 0;
	default:       return (uint16_t)((bus_read8(user, address) << 8) | bus_read8(user, address + 1));
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	xv3080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data;
		sh2_jit_written(&b->cpu, 0x00800000 + offset, 1);
		break;
	case DEV_RAM:  b->ram[offset] = data; break;
	case DEV_CARD_LATCH: b->card_latch = data; break;
	case DEV_CARD: card_write(b, data); break;
	case DEV_GA:   ga_write(b, offset, data); break;
	case DEV_XP0:  xp_write(&b->master, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00); break;
	case DEV_XP1:  xp_write(&b->slave, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00); break;
	default:       break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	xv3080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = (uint8_t)(data >> 8);
		b->sram[offset + 1] = (uint8_t)data;
		sh2_jit_written(&b->cpu, 0x00800000 + offset, 2);
		break;
	case DEV_XP0:  xp_write(&b->master, offset >> 1, data, 0xffff); break;
	case DEV_XP1:  xp_write(&b->slave, offset >> 1, data, 0xffff); break;
	case DEV_NONE: break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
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

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	xv3080_t *b = user;
	if (channel == SH2_SCI0 && b->midi_out)
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the wave boards */

static void update_rom_id(xv3080_t *b)
{
	uint64_t id = b->base_id;
	for (int n = 0; n < SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS; n++)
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
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < XV3080_SRX_SLOTS ? SCEMU_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *xv3080_set_board(xv3080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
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
	space_unmap(&b->wave_space, (uint32_t)base);
	b->board_present[index] = image != NULL;
	b->board_id[index] = 0;
	if (image)
	{
		if (srx)
			wave_descramble(b->wave + base, image, size, WAVE_WIRING_SRX);
		else
			wave_descramble(b->wave + base, image, size, WAVE_WIRING_SRJV80);
		space_map_memory(&b->wave_space, (uint32_t)base, (uint32_t)window, b->wave + base, (uint32_t)size, false);
		b->board_id[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id(b);
	return NULL;
}

bool xv3080_has_board(const xv3080_t *b, scemu_slot_kind_t kind, int slot)
{
	const int index = slot_index(kind, slot);
	return index >= 0 && b->board_present[index];
}

/* ---------------------------------------------------------------- the firmware's mistakes mended */

/* SCEMU_FIX_TIMER_RELINK: version 1.11's routine that starts a software timer, at 0xE1AC40, linked the timer last on
 * the list whether or not it stood there already.  In its place, the same in fewer bytes but for that: one on the
 * list (its next not itself) is left where it is, its ticks 0, or 1 where it is the one the list is running (the
 * list's +16), so that the run keeps it rather than taking it off; the pool words at 0xE1AD74-0xE1AD80 are the
 * routine's own. */
#define TIMER_START_AT 0x11ac40u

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

uint32_t xv3080_fixes_known(const uint8_t *program_rom, size_t size)
{
	uint32_t known = 0;
	if (size == XV3080_PROGRAM_ROM_SIZE && !memcmp(program_rom + TIMER_START_AT, timer_start_v111, sizeof(timer_start_v111)))
		known |= SCEMU_FIX_TIMER_RELINK;
	return known;
}

static void apply_fixes(xv3080_t *b, uint32_t wanted)
{
	b->fixes = wanted & xv3080_fixes_known(b->program_rom, XV3080_PROGRAM_ROM_SIZE);
	if (b->fixes & SCEMU_FIX_TIMER_RELINK)
		for (size_t n = 0; n < sizeof(timer_start_fixed) / sizeof(timer_start_fixed[0]); n++)
		{
			b->program_rom[TIMER_START_AT + 2 * n] = (uint8_t)(timer_start_fixed[n] >> 8);
			b->program_rom[TIMER_START_AT + 2 * n + 1] = (uint8_t)timer_start_fixed[n];
		}
}

/* ---------------------------------------------------------------- lifetime */

bool xv3080_init(xv3080_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &xv_out_circuits[XV_OUT_XV3080], &b->analog_model);
	midi_queue_init(&b->midi, XV3080_MIDI_PORTS, XV3080_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_XV, roms, &owned);
	if (!wave)
		return false;
	id = wave_hash_add(id, wave, XV3080_WAVE_ROM_SIZE);
	b->base_id = id;
	b->rom_id = id;

	b->boot_rom = scemu_copy(roms->boot_rom, XV3080_BOOT_ROM_SIZE);
	b->program_rom = scemu_copy(roms->program_rom, XV3080_PROGRAM_ROM_SIZE);
	b->wave = calloc(1, XV3080_WAVE_SPACE_SIZE);
	b->ram = calloc(1, XV3080_RAM_SIZE);
	b->dram = calloc(1, XV3080_DRAM_SIZE);
	b->sram = calloc(1, XV3080_SRAM_SIZE);
	if (b->wave)
		memcpy(b->wave, wave, XV3080_WAVE_ROM_SIZE);
	free(owned);
	if (!b->boot_rom || !b->program_rom || !b->wave || !b->ram || !b->dram || !b->sram)
		return false;
	apply_fixes(b, config->fixes);

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		bus_read_port, NULL, bus_read_adc, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_set_model(&b->cpu, SH2_MODEL_SH7042A);
	const sh2_bus_ext_t ext = { bus_read_port32, NULL, NULL, NULL, NULL, NULL };
	sh2_set_bus_ext(&b->cpu, &ext);
	sh2_map(&b->cpu, 0x00000000, XV3080_BOOT_ROM_SIZE, b->boot_rom, false);
	sh2_map(&b->cpu, 0x00400000, 0x200000, b->ram, true);
	sh2_map(&b->cpu, 0x00680000, 0x40000, b->ram + 0x280000, true);
	sh2_map(&b->cpu, 0x006c1000, 0x13f000, b->ram + 0x2c1000, true);
	sh2_map(&b->cpu, 0x00800000, XV3080_SRAM_SIZE, b->sram, true);
	sh2_map(&b->cpu, 0x00d00000, XV3080_PROGRAM_ROM_SIZE, b->program_rom, false);
	sh2_map(&b->cpu, 0x01000000, XV3080_DRAM_SIZE, b->dram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	xp_link_t master_link = { master_irq, NULL, master_link_in, NULL, b };
	xp_link_t slave_link = { slave_irq, NULL, slave_link_in, NULL, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	space_map_memory(&b->wave_space, 0, XV3080_WAVE_ROM_SIZE, b->wave, 0, false);
	if (!xp_init(&b->master, &master_link, &b->jit, &b->wave_space.bus))
		return false;
	if (!xp_init(&b->slave, &slave_link, &b->jit, &b->wave_space.bus))
		return false;
	b->master.state_strobes = XP_STROBES;
	b->slave.state_strobes = XP_STROBES;
	lcd_init(&b->lcd);
	return true;
}

void xv3080_release(xv3080_t *b)
{
	sh2_jit_detach(&b->cpu);
	xp_release(&b->slave);
	xp_release(&b->master);
	smartmedia_release(&b->card);
	free(b->sram);
	free(b->dram);
	free(b->ram);
	free(b->wave);
	free(b->program_rom);
	free(b->boot_rom);
	b->sram = b->dram = b->ram = b->wave = b->program_rom = b->boot_rom = NULL;
}

void xv3080_reset(xv3080_t *b)
{
	analog_stage_reset(&b->analog);
	b->cpu_overshoot = 0;
	b->cycle_quarters = 0;
	b->display_cycles = XV3080_DISPLAY_REQUEST_CYCLES;
	b->frame = 0;
	b->stable_since = 0;
	b->damaged = false;
	memset(b->lcd_seen, 0, sizeof(b->lcd_seen));
	midi_queue_reset(&b->midi);
	b->card_latch = 0;
	smartmedia_reset(&b->card);
	b->card_back = 0;
	xp_reset(&b->master);
	xp_reset(&b->slave);
	lcd_reset(&b->lcd);
	xv_ga_reset(&b->ga);
	sh2_reset(&b->cpu);
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	xv3080_t *b = user;
	(void)port;
	if (b->cpu.sci[SH2_SCI0].rx_pending)
		return false;
	sh2_sci_rx(&b->cpu, SH2_SCI0, byte);
	return true;
}

void xv3080_run_frame(xv3080_t *b)
{
	const uint32_t rate = xp_frame_rate(&b->master);
	midi_queue_set_rate(&b->midi, rate);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	lcd_advance(&b->lcd, 1000000000u / rate);

	b->cycle_quarters += xp_per_frame(XV3080_CYCLE_QUARTERS_PER_FRAME, rate);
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
		if ((int64_t)b->display_cycles <= taken)
		{
			sh2_set_dreq(&b->cpu, 0, true);
			sh2_set_dreq(&b->cpu, 0, false);
			b->display_cycles += XV3080_DISPLAY_REQUEST_CYCLES;
		}
		b->display_cycles -= (uint32_t)taken;
	}
	b->cpu_overshoot = ran > target ? (uint32_t)(ran - target) : 0;

	ga_frame(b);
	xp_run_frame(&b->master);
	xp_run_frame(&b->slave);

	if (memcmp(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen)) != 0)
	{
		memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
		b->stable_since = b->frame;
		if (lcd_shows(&b->lcd.out, "Memory Damaged"))
			b->damaged = true;
	}
	if (b->analog.on)
	{
		int32_t words[6];
		for (int n = 0; n < 6; n++)
			words[n] = xp_output(&b->master, n);
		analog_stage_run(&b->analog, words, xp_frame_rate(&b->master));
	}
	b->frame++;
}

bool xv3080_idle(const xv3080_t *b)
{
	return b->lcd.out.display_on && b->frame - b->stable_since >= (uint64_t)xp_frame_rate(&b->master) * XV3080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t KEYS[] =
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

void xv3080_button(xv3080_t *b, scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_VALUE)
	{
		xv_ga_direct(&b->ga, button == SCEMU_BUTTON_PREVIEW ? 0x01 : 0x02, down);
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		xv_ga_key(&b->ga, (uint8_t)code, down);
}

void xv3080_dial(xv3080_t *b, int steps)
{
	b->ga.dial += steps;
}

uint32_t xv3080_leds(const xv3080_t *b)
{
	return xv_ga_leds(&b->ga);
}

/* ---------------------------------------------------------------- factory initialization from the panel */

static void run_seconds(xv3080_t *b, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * xp_frame_rate(&b->master));
	while (b->frame < end)
		xv3080_run_frame(b);
}

static bool wait_for(xv3080_t *b, const char *text, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * xp_frame_rate(&b->master));
	while (!lcd_shows(&b->lcd.out, text))
	{
		if (b->frame >= end)
			return false;
		run_seconds(b, 0.1);
	}
	return true;
}

static void tap(xv3080_t *b, scemu_button_t button)
{
	xv3080_button(b, button, true);
	run_seconds(b, 0.2);
	xv3080_button(b, button, false);
	run_seconds(b, 0.6);
}

bool xv3080_factory_reset(xv3080_t *b)
{
	tap(b, SCEMU_BUTTON_UTILITY);
	if (!wait_for(b, "WRITE", 3) || !lcd_shows(&b->lcd.out, "COPY"))
		return false;
	for (int n = 0; n < 5; n++)
		tap(b, SCEMU_BUTTON_CURSOR_RIGHT);
	if (!wait_for(b, "FACTORY", 3))
		return false;
	for (int n = 0; n < 3; n++)
		tap(b, SCEMU_BUTTON_CURSOR_RIGHT);
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "[ENTER]", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "Protect", 3) && !wait_for(b, "PROTECT", 3))
		return false;
	tap(b, SCEMU_BUTTON_DEC);
	if (!wait_for(b, "OFF", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "[ENTER]", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	if (!wait_for(b, "Sure", 3))
		return false;
	tap(b, SCEMU_BUTTON_ENTER);
	const uint64_t limit = b->frame + 60 * (uint64_t)xp_frame_rate(&b->master);
	do
		xv3080_run_frame(b);
	while (!(xv3080_idle(b) && lcd_shows(&b->lcd.out, "PLAY")) && b->frame < limit);
	if (b->frame >= limit)
		return false;
	b->damaged = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return xv3080_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return xv3080_init(b, roms, config); }
static void ops_release(void *b) { xv3080_release(b); }
static void ops_reset(void *b) { xv3080_reset(b); }
static void ops_run_frame(void *b) { xv3080_run_frame(b); }
static bool ops_idle(const void *b) { return xv3080_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const xv3080_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const xv3080_t *)b)->rom_id; }
static uint32_t ops_fixes_known(const void *rom, size_t size) { return xv3080_fixes_known(rom, size); }
static uint32_t ops_fixes(const void *b) { return ((const xv3080_t *)b)->fixes; }
static uint32_t ops_sample_rate(const void *b) { return xp_frame_rate(&((const xv3080_t *)b)->master); }
static int ops_output_count(const void *b) { (void)b; return XV3080_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const xv3080_t *b = board;
	return b->analog.on ? b->analog.out[pair * 2 + channel] : xp_output(&b->master, pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((xv3080_t *)b)->analog; }

static const char *ops_set_board(void *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	return xv3080_set_board(b, kind, slot, image, size);
}

static bool ops_has_board(const void *b, scemu_slot_kind_t kind, int slot) { return xv3080_has_board(b, kind, slot); }

/* a card put in where one was: out for a second first, so the firmware mounts the new one */
static const char *card_insert(xv3080_t *b, const media_t *media, const void *image, size_t size, bool write_protected)
{
	const bool was = smartmedia_present(&b->card);
	const char *why = media ? smartmedia_insert(&b->card, media, write_protected) : smartmedia_insert_copy(&b->card, image, size, write_protected);
	if (!why && was)
		b->card_back = b->cpu.cycles + XV3080_SH2_CLOCK;
	return why;
}

static const char *ops_set_data_card(void *board, const void *image, size_t size, bool write_protected)
{
	return card_insert(board, NULL, image, size, write_protected);
}

static void ops_set_data_card_protect(void *board, bool write_protected)
{
	xv3080_t *b = board;
	b->card.protected_ = smartmedia_present(&b->card) && (write_protected || !media_writable(&b->card.media));
}

static bool ops_has_data_card(const void *b) { return smartmedia_present(&((const xv3080_t *)b)->card); }
static bool ops_data_card_protected(const void *b) { return ((const xv3080_t *)b)->card.protected_; }

static uint32_t ops_data_card_writes(const void *b) { return ((const xv3080_t *)b)->card.writes; }

static size_t ops_data_card_get(const void *board, void *buffer, size_t size)
{
	return smartmedia_get(&((const xv3080_t *)board)->card, buffer, size);
}

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	(void)drive;
	return card_insert(board, kind == SCEMU_MEDIUM_NONE ? NULL : media, NULL, 0, false);
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	(void)drive;
	return smartmedia_present(&((const xv3080_t *)board)->card) ? SCEMU_MEDIUM_SMARTMEDIA : SCEMU_MEDIUM_NONE;
}

static midi_queue_t *ops_midi(void *b) { return &((xv3080_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	xv3080_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { xv3080_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return xv3080_leds(b); }
static const scemu_lcd_t *ops_lcd(void *board)
{
	xv3080_t *b = board;
	b->lcd_view = b->lcd.out;
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { ((xv3080_t *)board)->lcd.out.changed = false; }
static scemu_display_kind_t ops_display_kind(const void *board) { (void)board; return SCEMU_DISPLAY_CHARACTER; }
static void ops_dial(void *b, int steps) { xv3080_dial(b, steps); }
static bool ops_memory_damaged(const void *b) { return ((const xv3080_t *)b)->damaged; }
static bool ops_factory_reset(void *b) { return xv3080_factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return XV3080_SRAM_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const xv3080_t *b = board;
	if (size < XV3080_SRAM_SIZE)
		return 0;
	memcpy(buffer, b->sram, XV3080_SRAM_SIZE);
	return XV3080_SRAM_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	xv3080_t *b = board;
	if (size != XV3080_SRAM_SIZE)
		return false;
	memcpy(b->sram, buffer, XV3080_SRAM_SIZE);
	sh2_jit_written(&b->cpu, 0x00800000, XV3080_SRAM_SIZE);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	xv3080_t *b = user;
	sh2_jit_flush(&b->cpu);
	memcpy(b->lcd_seen, b->lcd.out.ddram, sizeof(b->lcd_seen));
	return true;
}

/* a state holds no card: loaded, the slot is empty for a second, so the firmware mounts the card in it now */
static void card_back_put(state_writer_t *w, void *user)
{
	(void)w;
	(void)user;
}

static void card_back_get(state_reader_t *r, void *user)
{
	(void)r;
	xv3080_t *b = user;
	b->card_back = b->cpu.cycles + XV3080_SH2_CLOCK;
}

void xv3080_state_register(xv3080_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRD3");
	state_var(reg, 1, b->cpu_overshoot);
	state_var(reg, 2, b->cycle_quarters);
	state_var(reg, 3, b->display_cycles);
	state_var(reg, 4, b->frame);
	state_var(reg, 5, b->stable_since);
	state_bool(reg, 6, b->damaged);

	state_chunk(reg, "SH2 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "RAM ");
	state_block(reg, 1, b->ram, XV3080_RAM_SIZE);

	state_chunk(reg, "DRAM");
	state_block(reg, 1, b->dram, XV3080_DRAM_SIZE);

	state_chunk(reg, "SRAM");
	state_block(reg, 1, b->sram, XV3080_SRAM_SIZE);

	state_chunk(reg, "XP1 ");
	xp_state(&b->master, reg);

	state_chunk(reg, "XP2 ");
	xp_state(&b->slave, reg);

	state_chunk(reg, "GA3 ");
	xv_ga_state(&b->ga, reg);

	state_chunk(reg, "LCD ");
	lcd_state(&b->lcd, reg);

	state_chunk(reg, "SMC ");
	smartmedia_state(&b->card, reg);

	state_chunk(reg, "CARD");
	state_custom(reg, 1, card_back_put, card_back_get, b);
	state_var(reg, 2, b->card_latch);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { xv3080_state_register(board, reg); }

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	xv3080_t *b = board;
	if (space == SCEMU_SPACE_PROGRAM)
		scemu_peek_cpu(&b->cpu, address, buffer, count);
	else
		space_peek(&b->wave_space, address, buffer, count, width);
}

const scemu_board_ops_t xv3080_board_ops =
{
	ops_validate_roms, ops_init, ops_release, ops_reset, ops_run_frame, ops_idle, ops_frame, ops_rom_id, ops_sample_rate,
	ops_output_count, ops_output, ops_set_board, ops_has_board,
	ops_set_data_card, ops_set_data_card_protect, ops_has_data_card, ops_data_card_protected, ops_data_card_get,
	ops_midi, ops_set_midi_out, ops_button, ops_leds, ops_lcd, ops_lcd_ack, NULL, NULL, ops_display_kind, ops_dial, ops_memory_damaged, ops_factory_reset,
	ops_nvram_size, ops_nvram_get, ops_nvram_set,
	ops_state_register,
	ops_read,
	NULL, NULL, ops_set_medium, ops_medium, NULL,
	ops_fixes_known, ops_fixes,
	.data_card_writes = ops_data_card_writes,
	.analog = ops_analog,
};
