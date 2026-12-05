#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

#define IO_SP 0xc000
#define IO_SP_END 0xc800
#define IO_TVF 0xd000
#define IO_TVF_END 0xd080
#define IO_MEQ 0xdc00
#define IO_MEQ_END 0xdc0c
#define IO_FDC 0xe000
#define IO_FDC_END 0xe004
#define IO_SPC 0xe400
#define IO_SPC_END 0xe420
#define IO_VDP 0xe800
#define IO_VDP_END 0xe820
#define IO_PANEL 0xf000
#define IO_PANEL_END 0xf020
#define IO_LCD 0xf800
#define IO_LCD_END 0xf804

#define PANEL_PORT_A 0
#define PANEL_PORT_B 1
#define PANEL_EXT_MODE 3
#define PANEL_EXT 4
#define PANEL_KEYS 5
#define PANEL_LAMPS 8
#define PANEL_DIAL 9
#define OPTION_NONE 0xc0
#define P1_VCOSEL 0x20
#define CD_IDENTITY "PLEXTOR CD-ROM PX-4XCS  "
#define P1_RESET 0xff
#define OPTION_OP760 0x00
#define EEPROM_CONTROLLER_WORD 4
#define CONTROLLER_PANEL_LCD 0x00
#define CONTROLLER_MOUSE_CRT 0x01
#define DIAL_IDLE_READS 4
#define CRT_BAR_ROWS 8

#define LOADER 0x42f7
#define LOADER_BANK 0x0790
#define SYSTEM_ENTRY 0xc000
#define BOOT_SIGNATURE 0x5f5a
#define BOOT_SIGNATURE_BYTES 15
#define BOOT_TYPE 'P'
#define EEPROM_BOOT_WORD 4
#define BOOT_FROM_FLOPPY 0x08
#define PSW_I 0x0200
#define ROM_1_0_1 0x8cc44392e96e22b4ull

static const uint32_t RATES[4] = { 44100, 44100, 48000, 32000 };

static const uint16_t EEPROM_DEFAULT[64] =
{
	0x0702, 0x0000, 0x0001, 0x0000, 0x0800, 0x0000, 0x2e31, 0x3030,
	0x6f52, 0x616c, 0x646e, 0x6556, 0x2e72, 0x3120, 0x302e, 0x3631,
	0x0100, 0x00ff, 0x0000, 0x0100, 0x0000, 0x0000, 0x00e1, 0x00e1,
	0x00e1, 0x00e1, 0x0000, 0x0000, 0x0001, 0x0000, 0x0000, 0x0000,
	0x7f08, 0x0000, 0x0001, 0x00ff, 0x0001, 0x3c3c, 0x3c3c, 0x7f7f,
	0x7f7f, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x1918, 0x1b1a, 0x1d1c, 0x1f1e, 0x4f4e, 0x5150, 0x5352, 0x5554,
	0x1110, 0x1312, 0x1514, 0x1716, 0x4746, 0x4948, 0x4b4a, 0x4d4c,
};

static void set_controller(uint16_t words[64], uint8_t controller)
{
	uint16_t *w = &words[EEPROM_CONTROLLER_WORD];
	*w = (uint16_t)((*w & 0xff00) | controller);
}

void s760_eeprom_default(uint16_t words[64], bool option)
{
	memcpy(words, EEPROM_DEFAULT, sizeof(EEPROM_DEFAULT));
	set_controller(words, option ? CONTROLLER_MOUSE_CRT : CONTROLLER_PANEL_LCD);
}

void s760_set_option(s760_t *b, bool fitted)
{
	if (fitted == b->option)
		return;
	b->option = fitted;
	set_controller(b->eeprom.data, fitted ? CONTROLLER_MOUSE_CRT : CONTROLLER_PANEL_LCD);
	b->eeprom.written = true;
}

static const void *boot_rom(const scemu_roms_t *roms, size_t *size)
{
	*size = roms->program_rom ? roms->program_rom_size : roms->boot_rom_size;
	return roms->program_rom ? roms->program_rom : roms->boot_rom;
}

const char *s760_validate_roms(const scemu_roms_t *roms)
{
	size_t size;
	if (!boot_rom(roms, &size) || size != S760_BOOT_ROM_SIZE)
		return "the boot ROM must be 32 KB";
	return NULL;
}

/* ---------------------------------------------------------------- the sample clock */

static void set_rate(s760_t *b, uint32_t rate)
{
	if (rate == b->rate)
		return;
	b->rate = rate;
	sp_set_rate(&b->sp, rate);
	tvf_set_rate(&b->tvf, rate);
	midi_queue_set_rate(&b->midi, rate);
}

/* ---------------------------------------------------------------- wave memory */

static void map_blocks(s760_t *b, unsigned at, uint16_t *words, unsigned count)
{
	for (unsigned n = 0; n < count && at + n < SP_WAVE_BLOCKS; n++)
		sp_set_wave_block(&b->sp, at + n, words + (size_t)n * SP_BLOCK_WORDS);
}

static void wave_map(s760_t *b)
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp_set_wave_block(&b->sp, blk, NULL);
	const bool sel = b->wave_bank & 2, cnt = b->wave_bank & 1;
	uint16_t *const a = b->simm[0], *const bs = b->simm[1];
	const size_t quarter = (size_t)0x10 * SP_BLOCK_WORDS;
	if (b->simm_mb[1] == 16)
		map_blocks(b, 0x00, bs, 0x80);
	else if (b->simm_mb[1] == 8)
		map_blocks(b, 0x40, bs, 0x40);
	if (b->simm_mb[0] == 16 && !sel)
		map_blocks(b, 0x80, a, 0x80);
	else if (b->simm_mb[0] == 16)
	{
		map_blocks(b, 0x80, a, 0x10);
		map_blocks(b, 0xa0, a + 6 * quarter, 0x10);
	}
	else if (b->simm_mb[0] == 8 && sel)
		map_blocks(b, 0x80, a, 0x40);
	else if (b->simm_mb[0] == 8)
	{
		map_blocks(b, 0x80, a, 0x10);
		map_blocks(b, 0xc0, a + 2 * quarter, 0x10);
	}
	if (!cnt && !sel)
		map_blocks(b, 0x70, b->internal, S760_INTERNAL_BLOCKS);
	else if (!cnt)
		for (unsigned at = 0xc0; at < SP_WAVE_BLOCKS; at += S760_INTERNAL_BLOCKS)
			map_blocks(b, at, b->internal, S760_INTERNAL_BLOCKS);
}

static const char *fit_simm(s760_t *b, int s, unsigned mb)
{
	if (mb == b->simm_mb[s])
		return NULL;
	uint16_t *words = NULL;
	if (mb)
	{
		words = calloc((size_t)mb << 19, sizeof(uint16_t));
		if (!words)
			return "out of memory for the wave memory";
	}
	free(b->simm[s]);
	b->simm[s] = words;
	b->simm_mb[s] = (uint8_t)mb;
	wave_map(b);
	return NULL;
}

const char *s760_set_simm(s760_t *b, int slot, unsigned mb)
{
	if (slot < 0 || slot >= S760_SIMM_SOCKETS)
		return "no such SIMM socket";
	if (mb != 0 && mb != 8 && mb != 16)
		return "a SIMM is 8 or 16 MB";
	return fit_simm(b, slot, mb);
}

unsigned s760_simm(const s760_t *b, int slot)
{
	return slot >= 0 && slot < S760_SIMM_SOCKETS ? b->simm_mb[slot] : 0;
}

/* ---------------------------------------------------------------- drives */

const char *s760_set_scsi(s760_t *b, int id, bool present, scsi_kind_t kind, const media_t *media)
{
	if (id < 0 || id >= S760_SCSI_UNITS)
		return "a SCSI unit's ID is 0 to 6";
	scsi_target_t *t = &b->scsi[id];
	if (!present)
	{
		mb89352_attach(&b->spc, (unsigned)id, NULL);
		b->scsi_present[id] = false;
		scsi_target_init(t, kind);
		return NULL;
	}
	const bool fresh = !b->scsi_present[id] || t->kind != kind;
	if (fresh)
	{
		mb89352_attach(&b->spc, (unsigned)id, NULL);
		scsi_target_init(t, kind);
		scsi_target_set_speed(t, S760_CD_SPEED);
	}
	const char *why = scsi_target_insert(t, media, !fresh);
	if (why)
		return why;
	b->scsi_present[id] = true;
	if (kind == SCSI_CDROM)
		scsi_target_set_identity(t, CD_IDENTITY);
	mb89352_attach(&b->spc, (unsigned)id, t);
	return NULL;
}

const char *s760_set_floppy(s760_t *b, const media_t *media)
{
	return upd765_insert(&b->fdc, 0, media, b->cpu.states);
}

const char *s760_set_system_disk(s760_t *b, const void *image, size_t size)
{
	if (!image)
	{
		free(b->system);
		b->system = NULL;
		return NULL;
	}
	if (size < S760_SYSTEM_BYTES)
		return "a system disk holds at least cylinders 0-56";
	uint8_t *copy = malloc(S760_SYSTEM_BYTES);
	if (!copy)
		return "out of memory for the system disk";
	memcpy(copy, image, S760_SYSTEM_BYTES);
	free(b->system);
	b->system = copy;
	return NULL;
}

static void spc_dreq(void *user, bool state)
{
	s760_t *b = user;
	s7_ga_dreq(&b->ga, S7_GA_DEVICE_SCSI, state);
}

static void fdc_intrq(void *user, bool state)
{
	s760_t *b = user;
	s7_ga_irq(&b->ga, S7_GA_IRQ_FDC, state);
}

static void fdc_drq(void *user, bool state)
{
	s760_t *b = user;
	b->io_touched = true;
	s7_ga_dreq(&b->ga, S7_GA_DEVICE_FDC, state);
}

static void fdc_motor(void *user, unsigned drive, bool on)
{
	s760_t *b = user;
	if (b->drive_event)
		b->drive_event(b->drive_user, SCEMU_DRIVE_FLOPPY((int)drive), on ? SCEMU_DRIVE_MOTOR_ON : SCEMU_DRIVE_MOTOR_OFF,
		               b->fdc.drive[drive].present, b->frame);
}

static void fdc_step(void *user, unsigned drive)
{
	s760_t *b = user;
	if (b->drive_event)
		b->drive_event(b->drive_user, SCEMU_DRIVE_FLOPPY((int)drive), SCEMU_DRIVE_STEP, b->fdc.drive[drive].present, b->frame);
}

/* ---------------------------------------------------------------- the gate array's side */

static const uint8_t *boot_page(void *user, uint32_t address)
{
	s760_t *b = user;
	return b->boot + (address & (S760_BOOT_ROM_SIZE - 1) & ~0xffu);
}

static uint8_t boot_read(void *user, uint32_t address)
{
	s760_t *b = user;
	return b->boot[address & (S760_BOOT_ROM_SIZE - 1)];
}

static uint8_t dma_read(void *user, int device)
{
	s760_t *b = user;
	b->io_touched = true;
	if (device == S7_GA_DEVICE_SCSI)
		return mb89352_dma_read(&b->spc, b->cpu.states);
	return upd765_dma_read(&b->fdc, b->cpu.states);
}

static void dma_write(void *user, int device, uint8_t data)
{
	s760_t *b = user;
	b->io_touched = true;
	if (device == S7_GA_DEVICE_SCSI)
		mb89352_dma_write(&b->spc, data, b->cpu.states);
	else
		upd765_dma_write(&b->fdc, data, b->cpu.states);
}

static uint16_t wave_read(void *user)
{
	return sp_wave_data_r(&((s760_t *)user)->sp);
}

static void wave_write(void *user, uint16_t data)
{
	sp_wave_data_w(&((s760_t *)user)->sp, data, 0xffff);
}

static void fdc_tc(void *user, bool state)
{
	s760_t *b = user;
	if (state)
		upd765_tc(&b->fdc, b->cpu.states);
}

static void midi_tx(void *user, uint8_t data)
{
	s760_t *b = user;
	if (b->midi_out)
		b->midi_out(0, &data, 1, b->midi_out_user);
}

static void sp_irq(void *user, bool state)
{
	s760_t *b = user;
	s7_ga_irq(&b->ga, S7_GA_IRQ_SAMPLER, state);
}

static void meq_port3(void *user, int latch, uint32_t word)
{
	s760_t *b = user;
	sp_record_w(&b->sp, (unsigned)latch ^ 1, word);
}

/* ---------------------------------------------------------------- the panel gate array */

static uint8_t dial_read(s760_t *b)
{
	if (b->dial_idle)
	{
		b->dial_idle--;
		return 0;
	}
	if (!b->dial_pending)
		return 0;
	const bool up = b->dial_pending > 0;
	b->dial_pending += up ? -1 : 1;
	b->dial_idle = DIAL_IDLE_READS;
	return up ? 0x02 : 0x03;
}

static uint8_t panel_read(s760_t *b, unsigned offset)
{
	switch (offset)
	{
	case PANEL_PORT_B:
		return (uint8_t)((upd765_disk_changed(&b->fdc, 0) ? 0x00 : 0x01) | (upd765_disk_hd(&b->fdc, 0) ? 0x00 : 0x02)
		                 | (b->option ? s7_digital_status(b->digital_rate, b->digital_emphasis) : 0x00));
	case PANEL_KEYS:
	{
		const uint8_t option = b->option ? OPTION_OP760 : OPTION_NONE;
		const uint8_t data = (uint8_t)(((uint8_t)~b->keys[b->key_row & 3] & 0x3f) | option);
		b->key_row++;
		return data;
	}
	case PANEL_EXT:
		return b->option ? s7_ext_read(&b->ext, b->cpu.states) : 0xff;
	case PANEL_DIAL:
		return dial_read(b);
	default:
		return b->panel[offset];
	}
}

static void panel_write(s760_t *b, unsigned offset, uint8_t data)
{
	if (offset == PANEL_PORT_A && ((data >> 4) & 3) != b->wave_bank)
	{
		b->wave_bank = (data >> 4) & 3;
		wave_map(b);
	}
	else if (offset == PANEL_KEYS)
		b->key_row = data;
	else if (offset == PANEL_EXT_MODE && b->option)
		s7_ext_write_mode(&b->ext, data, b->cpu.states);
	else if (offset == PANEL_EXT && b->option)
		s7_ext_write(&b->ext, data, b->cpu.states);
	b->panel[offset] = data;
}

/* ---------------------------------------------------------------- the I/O window */

static uint16_t merge(uint16_t old, uint16_t data, uint16_t mask)
{
	return (uint16_t)((old & ~mask) | (data & mask));
}

static uint16_t io_read(void *user, uint16_t address, uint16_t mask)
{
	s760_t *b = user;
	uint16_t data = 0;
	if (address >= IO_SP && address < IO_SP_END)
	{
		data = sp_read(&b->sp, (address - IO_SP) >> 1);
		sp_update_int(&b->sp);
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
		data = tvf_read(&b->tvf, (address - IO_TVF) >> 1);
	else if (address >= IO_MEQ && address < IO_MEQ_END)
		data = meq_read(&b->meq, (address - IO_MEQ) >> 1);
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			data = upd765_read(&b->fdc, (address - IO_FDC) >> 1, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			data = mb89352_read(&b->spc, (address - IO_SPC) >> 1, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (b->option && (mask & 0x00ff))
			data = rf5c16_read(&b->vdp, (address - IO_VDP) >> 1, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			data = panel_read(b, (address - IO_PANEL) >> 1);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
			data = address & 2 ? sed1335_data_read(&b->lcd) : 0x00;
	}
	return data;
}

static void io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	s760_t *b = user;
	if (address >= IO_SP && address < IO_SP_END)
	{
		sp_write(&b->sp, (address - IO_SP) >> 1, data, mask);
		sp_update_int(&b->sp);
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
	{
		const unsigned offset = (address - IO_TVF) >> 1;
		tvf_write(&b->tvf, offset, mask == 0xffff ? data : merge(tvf_read(&b->tvf, offset), data, mask));
	}
	else if (address >= IO_MEQ && address < IO_MEQ_END)
	{
		const unsigned offset = (address - IO_MEQ) >> 1;
		meq_write(&b->meq, offset, mask == 0xffff ? data : merge(meq_read(&b->meq, offset), data, mask));
	}
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			upd765_write(&b->fdc, (address - IO_FDC) >> 1, (uint8_t)data, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			mb89352_write(&b->spc, (address - IO_SPC) >> 1, (uint8_t)data, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (b->option && (mask & 0x00ff))
			rf5c16_write(&b->vdp, (address - IO_VDP) >> 1, (uint8_t)data, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			panel_write(b, (address - IO_PANEL) >> 1, (uint8_t)data);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
		{
			if (address & 2)
				sed1335_command(&b->lcd, (uint8_t)data);
			else
				sed1335_data_write(&b->lcd, (uint8_t)data);
		}
	}
}

/* ---------------------------------------------------------------- the ports */

static uint8_t read_port(void *user, int port)
{
	s760_t *b = ((s7_ga_t *)user)->link.user;
	if (port == 2)
		return (uint8_t)(0x7f | (ee93c46_do(&b->eeprom, b->cpu.states) ? 0x80 : 0x00));
	return 0xff;
}

static uint32_t clock_rate(const s760_t *b)
{
	return (b->p1 & P1_VCOSEL) && b->option && b->digital_rate ? b->digital_rate : RATES[b->p1 >> 6];
}

static void write_port(void *user, int port, uint8_t latch)
{
	s760_t *b = ((s7_ga_t *)user)->link.user;
	if (port != 1)
		return;
	b->p1 = latch;
	set_rate(b, clock_rate(b));
	ee93c46_write_pins(&b->eeprom, latch & 1, (latch >> 1) & 1, (latch >> 2) & 1, b->cpu.states);
}

/* ---------------------------------------------------------------- lifetime */

bool s760_init(s760_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &xv_out_circuits[XV_OUT_S760], &b->analog_model);
	jit_alloc_init(&b->jit, config);
	midi_queue_init(&b->midi, S760_MIDI_PORTS, S760_DEFAULT_RATE);
	b->boot = malloc(S760_BOOT_ROM_SIZE);
	b->dram = calloc(1, S7_GA_DRAM_SIZE);
	b->internal = calloc((size_t)S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS, sizeof(uint16_t));
	if (!b->boot || !b->dram || !b->internal)
		return false;
	size_t size;
	const void *rom = boot_rom(roms, &size);
	memcpy(b->boot, rom, S760_BOOT_ROM_SIZE);

	b->rom_id = wave_hash_add(WAVE_ID_SEED, rom, size);
	b->instant_rom = b->rom_id == ROM_1_0_1;

	const s7_ga_link_t link = { boot_page, boot_read, NULL, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, fdc_tc, midi_tx, b };
	s7_ga_init(&b->ga, &b->cpu, b->dram, S760_STATE_CLOCK, &link);
	i80c196kb_bus_t bus;
	memset(&bus, 0, sizeof(bus));
	s7_ga_bus(&b->ga, &bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	i80c196kb_init(&b->cpu, &bus);

	const sp_link_t sl = { sp_irq, b };
	sp_init(&b->sp, &sl, S760_DEFAULT_RATE, false);
	tvf_init(&b->tvf, S760_DEFAULT_RATE);
	b->rate = S760_DEFAULT_RATE;
	if (!meq_init(&b->meq, &b->jit))
		return false;
	b->meq_ok = true;
	meq_set_serial_right_first(&b->meq, 1, true);
	meq_set_port3_callback(&b->meq, meq_port3, b);

	const upd765_link_t fl = { fdc_intrq, fdc_drq, fdc_motor, fdc_step, b };
	const upd765_config_t fc = { S760_FLOPPY_DRIVES, true, true, 255 };
	upd765_init(&b->fdc, S760_STATE_CLOCK, &fc, &fl);

	const mb89352_link_t ml = { NULL, spc_dreq, b };
	mb89352_init(&b->spc, S760_STATE_CLOCK, 8000000u, &ml);
	for (int id = 0; id < S760_SCSI_UNITS; id++)
		scsi_target_init(&b->scsi[id], SCSI_DISK);

	sed1335_init(&b->lcd);
	sed1335_set_memory_size(&b->lcd, S760_LCD_RAM);
	rf5c16_init(&b->vdp, S760_STATE_CLOCK);
	ee93c46_init(&b->eeprom, S760_STATE_CLOCK);
	s760_eeprom_default(b->eeprom.data, false);
	s7_ext_init(&b->ext, S760_STATE_CLOCK);
	return true;
}

void s760_release(s760_t *b)
{
	if (b->meq_ok)
		meq_release(&b->meq);
	b->meq_ok = false;
	for (int s = 0; s < S760_SIMM_SOCKETS; s++)
	{
		free(b->simm[s]);
		b->simm[s] = NULL;
		b->simm_mb[s] = 0;
	}
	free(b->system);
	free(b->internal);
	free(b->dram);
	free(b->boot);
	b->system = NULL;
	b->internal = NULL;
	b->dram = b->boot = NULL;
}

void s760_reset(s760_t *b)
{
	analog_stage_reset(&b->analog);
	b->frame = 0;
	b->stable_since = 0;
	b->lcd_hash = 0;
	b->lcd_content = false;
	b->crt_generation = 0;
	b->crt_since = 0;
	b->system_since = 0;
	b->state_rest = 0;
	b->p1 = P1_RESET;
	b->key_row = 0;
	b->dial_pending = 0;
	b->dial_idle = 0;
	b->io_touched = false;
	b->trap_armed = true;
	memset(b->panel, 0, sizeof(b->panel));
	memset(b->out, 0, sizeof(b->out));
	midi_queue_reset(&b->midi);

	set_rate(b, S760_DEFAULT_RATE);
	b->wave_bank = 0;
	wave_map(b);
	sp_reset(&b->sp);
	tvf_reset(&b->tvf);
	meq_reset(&b->meq);
	sed1335_reset(&b->lcd);
	ee93c46_reset(&b->eeprom);
	s7_ga_reset(&b->ga);
	b->cpu.states = 0;
	i80c196kb_reset(&b->cpu);
	b->cpu.states = 0;
	set_rate(b, S760_DEFAULT_RATE);
	upd765_reset(&b->fdc, 0);
	mb89352_reset(&b->spc, 0);
	rf5c16_reset(&b->vdp, 0);
	s7_ext_reset(&b->ext, 0);
	b->pointer.pending = false;
	for (int id = 0; id < S760_SCSI_UNITS; id++)
		scsi_target_reset(&b->scsi[id]);
	s7_ga_map(&b->ga);
	b->frame_end = 0;
}

/* ---------------------------------------------------------------- the instant boot */

static bool system_disk_fits(const s760_t *b)
{
	const uint8_t *sector = b->system;
	return !memcmp(sector, b->boot + BOOT_SIGNATURE, BOOT_SIGNATURE_BYTES) && sector[BOOT_SIGNATURE_BYTES] == BOOT_TYPE;
}

static void instant_boot(s760_t *b)
{
	b->trap_armed = false;
	if (!b->system || !b->instant_rom || !system_disk_fits(b))
		return;
	memcpy(b->dram, b->system + S760_SYSTEM_FIRST, S760_SYSTEM_BYTES - S760_SYSTEM_FIRST);
	uint16_t *w = &b->eeprom.data[EEPROM_BOOT_WORD];
	*w = (uint16_t)((*w & 0x00ff) | (BOOT_FROM_FLOPPY << 8));
	b->eeprom.written = true;
	s7_ga_write(&b->ga, 3, 0x0000, 0xffff);
	b->cpu.psw &= (uint16_t)~PSW_I;
	b->cpu.pc = SYSTEM_ENTRY;
}

static bool at_loader(const s760_t *b)
{
	return b->cpu.pc == LOADER && b->ga.regs[1] == LOADER_BANK;
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	s760_t *b = user;
	(void)port;
	return s7_ga_midi_rx(&b->ga, byte);
}

static void run_cpu(s760_t *b, uint64_t target)
{
	i80c196kb_t *cpu = &b->cpu;
	while (cpu->states < target)
	{
		uint64_t limit = target;
		const uint64_t spc = mb89352_next_event(&b->spc), fdc = upd765_next_event(&b->fdc);
		if (spc > cpu->states && spc < limit)
			limit = spc;
		if (fdc > cpu->states && fdc < limit)
			limit = fdc;
		b->io_touched = false;
		if (b->trap_armed)
			while (cpu->states < limit && !b->io_touched)
			{
				if (at_loader(b))
				{
					instant_boot(b);
					break;
				}
				i80c196kb_step(cpu);
			}
		else if (b->pointer.pending)
			while (cpu->states < limit && !b->io_touched && b->pointer.pending)
			{
				s7_pointer_watch(&b->pointer, &b->ga);
				i80c196kb_step(cpu);
			}
		else
			while (cpu->states < limit && !b->io_touched)
				i80c196kb_step(cpu);
		mb89352_advance(&b->spc, cpu->states);
		upd765_advance(&b->fdc, cpu->states);
	}
}

/* a page of the system's has its title bar dark at the top left; the boot ROM's screens and the system's start-up
 * messages have none */
static uint32_t lcd_hash(const s760_t *b, bool *page)
{
	uint8_t dots[S760_SCREEN_WIDTH * S760_SCREEN_HEIGHT];
	sed1335_render(&b->lcd, dots, S760_SCREEN_WIDTH, S760_SCREEN_HEIGHT);
	uint32_t h = 0x811c9dc5u;
	for (size_t n = 0; n < sizeof(dots); n++)
		h = (h ^ dots[n]) * 0x01000193u;
	*page = true;
	for (unsigned x = 0; x < 6; x++)
		*page &= dots[x] != 0;
	return h;
}

/* a page of the system's on the CRT has its menu bar along the top, in more than one colour; the boot ROM's and the
 * start-up's screens have a plain top row */
static bool crt_page(const s760_t *b)
{
	uint8_t codes[CRT_BAR_ROWS * RF5C16_WIDTH];
	rf5c16_render_rows(&b->vdp, codes, 0, CRT_BAR_ROWS);
	unsigned count[16] = { 0 }, most = 0;
	for (size_t n = 0; n < sizeof(codes); n++)
		if (++count[codes[n]] > most)
			most = count[codes[n]];
	return most < sizeof(codes) * 9 / 10;
}

void s760_run_sound(s760_t *b)
{
	sp_run(&b->sp, NULL);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += b->sp.out[v];
	tvf_run(&b->tvf, in);
	for (int v = 0; v < MEQ_VOICES; v++)
		meq_set_voice(&b->meq, v, meq_word(tvf_output_float(b->tvf.out[v]) * 0.5f));
	meq_set_serial(&b->meq, 0, b->in[0][0], b->in[0][1]);
	if (b->option)
		meq_set_serial(&b->meq, 1, b->in[1][0], b->in[1][1]);
	meq_run_sample(&b->meq);
	b->out[0][0] = meq_output(&b->meq, 0, 3);
	b->out[0][1] = meq_output(&b->meq, 0, 1);
	b->out[1][0] = meq_output(&b->meq, 1, 3);
	b->out[1][1] = meq_output(&b->meq, 1, 1);
	b->out[2][0] = meq_output(&b->meq, 0, 0);
	b->out[2][1] = meq_output(&b->meq, 0, 2);
	b->out[3][0] = meq_output(&b->meq, 1, 0);
	b->out[3][1] = meq_output(&b->meq, 1, 2);
}

void s760_run_frame(s760_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	s7_ext_advance(&b->ext, b->cpu.states);
	s7_pointer_apply(&b->pointer, &b->ga, b->frame, b->rate);

	b->state_rest += S760_STATE_CLOCK;
	b->frame_end += b->state_rest / b->rate;
	b->state_rest %= b->rate;
	run_cpu(b, b->frame_end);
	s760_run_sound(b);

	if ((b->frame & 1023) == 0)
	{
		bool content;
		const uint32_t h = lcd_hash(b, &content);
		content = content || (b->option && crt_page(b));
		const uint32_t g = rf5c16_generation(&b->vdp);
		if (g != b->crt_generation)
		{
			b->crt_generation = g;
			b->crt_since = b->frame;
		}
		if (h != b->lcd_hash || !content)
		{
			b->lcd_hash = h;
			b->stable_since = b->frame;
		}
		b->lcd_content = content;
		if (!b->system_since && !s7_ga_boot(b->ga.regs[0]))
			b->system_since = b->frame;
	}
	if (b->analog.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = b->out[n >> 1][n & 1];
		analog_stage_run(&b->analog, words, b->rate);
	}
	b->frame++;
}

/* the system is up: DRAM's program running (window 0000 off the boot ROM), a page of its own drawn on the LCD or the
 * CRT, and both settled */
bool s760_idle(const s760_t *b)
{
	const uint64_t settle = (uint64_t)b->rate * S760_SETTLE_SECONDS;
	return b->lcd_content && b->system_since && b->frame - b->stable_since >= settle
	       && b->frame - b->crt_since >= settle;
}

/* ---------------------------------------------------------------- the panel */

typedef struct panel_key
{
	scemu_button_t button;
	uint8_t row;
	uint8_t bit;
} panel_key_t;

static const panel_key_t KEYS[] =
{
	{ SCEMU_BUTTON_COMMAND, 0, 0 }, { SCEMU_BUTTON_DEC, 0, 1 }, { SCEMU_BUTTON_INC, 0, 2 }, { SCEMU_BUTTON_CURSOR_RIGHT, 0, 3 },
	{ SCEMU_BUTTON_VALUE, 0, 4 }, { SCEMU_BUTTON_PREVIEW, 0, 5 },
	{ SCEMU_BUTTON_MODE, 1, 0 }, { SCEMU_BUTTON_EXIT, 1, 1 }, { SCEMU_BUTTON_CURSOR_UP, 1, 2 },
	{ SCEMU_BUTTON_F1, 2, 0 }, { SCEMU_BUTTON_F3, 2, 1 }, { SCEMU_BUTTON_CURSOR_LEFT, 2, 2 },
	{ SCEMU_BUTTON_F2, 3, 0 }, { SCEMU_BUTTON_SHIFT, 3, 1 }, { SCEMU_BUTTON_CURSOR_DOWN, 3, 2 },
};

void s760_button(s760_t *b, scemu_button_t button, bool down)
{
	for (size_t n = 0; n < sizeof(KEYS) / sizeof(KEYS[0]); n++)
		if (KEYS[n].button == button)
		{
			const uint8_t m = (uint8_t)(1u << KEYS[n].bit);
			b->keys[KEYS[n].row] = down ? (uint8_t)(b->keys[KEYS[n].row] | m) : (uint8_t)(b->keys[KEYS[n].row] & ~m);
		}
}

void s760_dial(s760_t *b, int steps)
{
	b->dial_pending += steps;
}

/* ---------------------------------------------------------------- the factory state */

static bool factory_reset(s760_t *b)
{
	s760_eeprom_default(b->eeprom.data, b->option);
	s760_reset(b);
	const uint64_t limit = 120 * (uint64_t)S760_DEFAULT_RATE;
	do
		s760_run_frame(b);
	while (!s760_idle(b) && b->frame < limit);
	return s760_idle(b);
}

/* ---------------------------------------------------------------- the state */

#define WAVE_PAGE_WORDS 2048u

static bool page_clear(const uint16_t *page)
{
	for (uint32_t n = 0; n < WAVE_PAGE_WORDS; n++)
		if (page[n])
			return false;
	return true;
}

static void put_words(state_writer_t *w, const uint16_t *words, uint32_t mb_words)
{
	const uint32_t pages = mb_words / WAVE_PAGE_WORDS;
	uint32_t used = 0;
	for (uint32_t p = 0; p < pages; p++)
		used += !page_clear(words + (size_t)p * WAVE_PAGE_WORDS);
	put32(w, used);
	for (uint32_t p = 0; p < pages; p++)
	{
		const uint16_t *page = words + (size_t)p * WAVE_PAGE_WORDS;
		if (page_clear(page))
			continue;
		put32(w, p);
		for (uint32_t n = 0; n < WAVE_PAGE_WORDS; n++)
			put16(w, page[n]);
	}
}

static void get_words(state_reader_t *r, uint16_t *words, uint32_t count)
{
	const uint32_t pages = count / WAVE_PAGE_WORDS;
	memset(words, 0, (size_t)count * sizeof(uint16_t));
	const uint32_t used = get32(r);
	for (uint32_t n = 0; n < used && r->ok; n++)
	{
		const uint32_t p = get32(r);
		if (p >= pages)
		{
			r->ok = false;
			return;
		}
		uint16_t *page = words + (size_t)p * WAVE_PAGE_WORDS;
		for (uint32_t c = 0; c < WAVE_PAGE_WORDS; c++)
			page[c] = get16(r);
	}
}

static void wave_put(state_writer_t *w, void *user)
{
	s760_t *b = user;
	put_words(w, b->internal, S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS);
	for (int s = 0; s < S760_SIMM_SOCKETS; s++)
	{
		put8(w, b->simm_mb[s]);
		if (b->simm_mb[s])
			put_words(w, b->simm[s], (uint32_t)b->simm_mb[s] << 19);
	}
}

static void wave_get(state_reader_t *r, void *user)
{
	s760_t *b = user;
	get_words(r, b->internal, S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS);
	for (int s = 0; s < S760_SIMM_SOCKETS && r->ok; s++)
	{
		const unsigned mb = get8(r);
		if ((mb != 0 && mb != 8 && mb != 16) || fit_simm(b, s, mb))
		{
			r->ok = false;
			return;
		}
		if (mb)
			get_words(r, b->simm[s], (uint32_t)mb << 19);
	}
}

static bool state_restored(void *user)
{
	s760_t *b = user;
	const uint32_t rate = b->rate;
	b->rate = 0;
	set_rate(b, rate);
	wave_map(b);
	s7_ga_map(&b->ga);
	b->crt_generation = rf5c16_generation(&b->vdp);
	s7_ext_restored(&b->ext);
	b->pointer.pending = false;
	return true;
}

void s760_state_register(s760_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRD6");
	state_var(reg, 1, b->rate);
	state_var(reg, 2, b->state_rest);
	state_var(reg, 3, b->frame_end);
	state_var(reg, 4, b->p1);
	state_array(reg, 5, b->panel);
	state_var(reg, 6, b->key_row);
	state_array(reg, 7, b->keys);
	state_var(reg, 8, b->wave_bank);
	state_var(reg, 9, b->dial_pending);
	state_var(reg, 10, b->dial_idle);
	state_bool(reg, 11, b->trap_armed);
	state_var(reg, 12, b->frame);
	state_var(reg, 13, b->stable_since);
	state_var(reg, 14, b->lcd_hash);
	state_bool(reg, 15, b->lcd_content);
	state_var(reg, 16, b->crt_since);
	state_var(reg, 17, b->system_since);
	state_bool(reg, 18, b->option);

	state_chunk(reg, "CPU ");
	i80c196kb_state(&b->cpu, reg);

	state_chunk(reg, "DRAM");
	state_block(reg, 1, b->dram, S7_GA_DRAM_SIZE);

	state_chunk(reg, "GA7 ");
	s7_ga_state(&b->ga, reg);

	state_chunk(reg, "EEPR");
	ee93c46_state(&b->eeprom, reg);

	state_chunk(reg, "SP  ");
	sp_state(&b->sp, reg);

	state_chunk(reg, "TVF ");
	tvf_state(&b->tvf, reg);

	state_chunk(reg, "MEQ ");
	meq_state(&b->meq, reg);

	state_chunk(reg, "WAVE");
	state_custom(reg, 1, wave_put, wave_get, b);

	state_chunk(reg, "LCD ");
	sed1335_state(&b->lcd, reg);

	state_chunk(reg, "VDP ");
	rf5c16_state(&b->vdp, reg);

	state_chunk(reg, "EXT ");
	s7_ext_state(&b->ext, reg);

	state_chunk(reg, "FDC ");
	upd765_state(&b->fdc, reg);

	state_chunk(reg, "SPC ");
	mb89352_state(&b->spc, reg);
	for (int id = 0; id < S760_SCSI_UNITS; id++)
	{
		state_chunk_n(reg, "SCS", id);
		scsi_target_state(&b->scsi[id], reg);
	}

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return s760_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return s760_init(b, roms, config); }
static void ops_release(void *b) { s760_release(b); }
static void ops_reset(void *b) { s760_reset(b); }
static void ops_run_frame(void *b) { s760_run_frame(b); }
static bool ops_idle(const void *b) { return s760_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const s760_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const s760_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return ((const s760_t *)b)->rate; }
static int ops_output_count(const void *b) { (void)b; return S760_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const s760_t *b = board;
	if (pair < 0 || pair >= S760_OUTPUTS)
		return 0;
	return b->analog.on && pair < 2 ? b->analog.out[pair * 2 + (channel & 1)] : b->out[pair][channel & 1];
}

static analog_stage_t *ops_analog(void *b) { return &((s760_t *)b)->analog; }

static void ops_input(void *board, int pair, int32_t left, int32_t right)
{
	s760_t *b = board;
	if (pair >= 0 && pair < S760_INPUTS)
	{
		b->in[pair][0] = left;
		b->in[pair][1] = right;
	}
}

static midi_queue_t *ops_midi(void *b) { return &((s760_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	s760_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { s760_button(b, button, down); }
static uint32_t ops_leds(const void *board)
{
	static const uint8_t LAMPS[7] = { SCEMU_S7_LED_COMMAND, SCEMU_S7_LED_COMMAND_RED, SCEMU_S7_LED_MODE, SCEMU_S7_LED_SHIFT,
	                                  SCEMU_S7_LED_F1, SCEMU_S7_LED_F2, SCEMU_S7_LED_F3 };
	const s760_t *b = board;
	uint32_t leds = 0;
	for (int n = 0; n < 7; n++)
		if (b->panel[PANEL_LAMPS] & (1u << n))
			leds |= 1u << LAMPS[n];
	if (!(b->panel[PANEL_PORT_A] & 0x80))
		leds |= 1u << SCEMU_S7_LED_MIDI;
	if (!(b->panel[PANEL_PORT_A] & 0x40))
		leds |= 1u << SCEMU_S7_LED_SCSI;
	if (b->fdc.drive[0].motor)
		leds |= 1u << SCEMU_S7_LED_DRIVE;
	return leds;
}

static bool ops_bitmap(void *board, uint8_t *frame)
{
	s760_t *b = board;
	sed1335_render(&b->lcd, frame, S760_SCREEN_WIDTH, S760_SCREEN_HEIGHT);
	return true;
}

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	(void)board;
	*width = S760_SCREEN_WIDTH;
	*height = S760_SCREEN_HEIGHT;
}

static uint32_t ops_bitmap_generation(const void *board) { return ((const s760_t *)board)->lcd.generation; }
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }
static void ops_dial(void *b, int steps) { s760_dial(b, steps); }
static bool ops_factory_reset(void *b) { return factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return S760_EEPROM_BYTES; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const s760_t *b = board;
	if (size < S760_EEPROM_BYTES)
		return 0;
	uint8_t *p = buffer;
	for (unsigned n = 0; n < EE93C46_WORDS; n++)
	{
		p[2 * n] = (uint8_t)b->eeprom.data[n];
		p[2 * n + 1] = (uint8_t)(b->eeprom.data[n] >> 8);
	}
	return S760_EEPROM_BYTES;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	s760_t *b = board;
	if (size != S760_EEPROM_BYTES)
		return false;
	const uint8_t *p = buffer;
	for (unsigned n = 0; n < EE93C46_WORDS; n++)
		b->eeprom.data[n] = (uint16_t)(p[2 * n] | (p[2 * n + 1] << 8));
	return true;
}

static bool ops_clear_memory(void *board)
{
	s760_t *b = board;
	s760_eeprom_default(b->eeprom.data, b->option);
	return true;
}

static scsi_target_t *ops_cd_drive(void *board, int drive)
{
	s760_t *b = board;
	return drive < S760_SCSI_UNITS && b->scsi_present[drive] && b->scsi[drive].kind == SCSI_CDROM ? &b->scsi[drive] : NULL;
}

static const char *ops_set_digital_input(void *board, uint32_t rate, bool emphasis)
{
	s760_t *b = board;
	if (!s7_digital_rate_ok(rate))
		return "a digital input runs at 44100, 48000 or 32000 Hz";
	b->digital_rate = rate;
	b->digital_emphasis = emphasis;
	if (b->p1 != P1_RESET)
		set_rate(b, clock_rate(b));
	return NULL;
}

static const char *ops_set_option_board(void *board, bool fitted)
{
	s760_set_option(board, fitted);
	return NULL;
}

static bool ops_option_board(const void *board) { return ((const s760_t *)board)->option; }

static int ops_controller(const void *board) { return ((const s760_t *)board)->eeprom.data[EEPROM_CONTROLLER_WORD] & 0xff; }

static void ops_set_controller(void *board, int controller)
{
	s760_t *b = board;
	set_controller(b->eeprom.data, (uint8_t)controller);
	b->eeprom.written = true;
}

static const scemu_video_output_t VIDEO[] = { { "CRT", "crt", 4, 3 } };

static const scemu_video_output_t *ops_video_outputs(const void *board, int *count)
{
	*count = ((const s760_t *)board)->option ? 1 : 0;
	return VIDEO;
}

static void ops_video_size(const void *board, int output, int *width, int *height)
{
	(void)board;
	(void)output;
	*width = RF5C16_WIDTH;
	*height = RF5C16_HEIGHT;
}

static void ops_video(void *board, int output, uint8_t *rgba)
{
	(void)output;
	rf5c16_render_rgba(&((s760_t *)board)->vdp, S760_CRT_MIDDLE, rgba);
}

static uint32_t ops_video_generation(const void *board, int output)
{
	(void)output;
	return rf5c16_generation(&((const s760_t *)board)->vdp);
}

static const char *ops_set_ext_port(void *board, scemu_ext_port_t device)
{
	s760_t *b = board;
	if ((unsigned)device > SCEMU_EXT_PORT_REMOTE_MOUSE)
		return "no such device for the port";
	s7_ext_plug(&b->ext, device, b->cpu.states);
	return NULL;
}

static scemu_ext_port_t ops_ext_port(const void *b) { return ((const s760_t *)b)->ext.device; }
static void ops_mouse(void *b, int dx, int dy, unsigned buttons) { s7_ext_mouse(&((s760_t *)b)->ext, dx, dy, buttons); }

static bool ops_pointer_set(void *board, int output, int x, int y)
{
	s760_t *b = board;
	return b->option && output == 0 && s7_pointer_set_dots(&b->pointer, &b->ga, &b->vdp, b->frame, b->rate, x, y);
}

static bool ops_pointer_get(void *board, int *output, int *x, int *y)
{
	s760_t *b = board;
	*output = 0;
	return b->option && s7_pointer_get_dots(&b->pointer, &b->ga, &b->vdp, b->frame, b->rate, x, y);
}

static void ops_remote_key(void *b, scemu_remote_key_t key, bool down) { s7_ext_remote_key(&((s760_t *)b)->ext, key, down); }
static void ops_remote_dial(void *b, int steps) { s7_ext_remote_dial(&((s760_t *)b)->ext, steps); }
static void ops_set_drive_events(void *board, void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
                                 void *user)
{
	s760_t *b = board;
	b->drive_event = fn;
	b->drive_user = user;
}
static uint32_t ops_remote_leds(const void *b) { return s7_ext_remote_leds(&((const s760_t *)b)->ext); }

static void ops_state_register(void *board, state_registry_t *reg) { s760_state_register(board, reg); }
static const char *ops_set_simm(void *b, int slot, unsigned mb) { return s760_set_simm(b, slot, mb); }
static unsigned ops_simm(const void *b, int slot) { return s760_simm(b, slot); }

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return s760_set_floppy(board, kind == SCEMU_MEDIUM_NONE ? NULL : media);
	if (kind == SCEMU_MEDIUM_NONE)
		return s760_set_scsi(board, drive, false, SCSI_DISK, NULL);
	return s760_set_scsi(board, drive, true, kind == SCEMU_MEDIUM_CDROM ? SCSI_CDROM : SCSI_DISK, media);
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	const s760_t *b = board;
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return upd765_has_disk(&b->fdc, 0) ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
	if (drive < 0 || drive >= S760_SCSI_UNITS || !b->scsi_present[drive])
		return SCEMU_MEDIUM_NONE;
	return b->scsi[drive].kind == SCSI_CDROM ? SCEMU_MEDIUM_CDROM : SCEMU_MEDIUM_DISK;
}

static void ops_set_cd_speed(void *board, int drive, unsigned speed)
{
	s760_t *b = board;
	if (drive >= 0 && drive < S760_SCSI_UNITS)
		scsi_target_set_speed(&b->scsi[drive], speed);
}

static const char *ops_set_system_disk(void *b, const void *image, size_t size) { return s760_set_system_disk(b, image, size); }

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot ROM at 100000 (mirrored); the wave space a
 * word an address, as MAME's share holds it: the 2 MB on the board, socket A from 100000, socket B from 900000 */
static uint16_t wave_word(const s760_t *b, uint32_t a)
{
	if (a < 0x100000u)
		return b->internal[a];
	const int s = a < 0x900000u ? 0 : 1;
	const uint32_t o = a - (s ? 0x900000u : 0x100000u);
	return b->simm[s] && o < ((uint32_t)b->simm_mb[s] << 19) ? b->simm[s][o] : 0;
}

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	s760_t *b = board;
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		if (space == SCEMU_SPACE_WAVE)
		{
			const uint16_t word = wave_word(b, a);
			if (width == 16)
			{
				buffer[2 * n] = (uint8_t)word;
				buffer[2 * n + 1] = (uint8_t)(word >> 8);
			}
			else
				buffer[n] = (uint8_t)word;
		}
		else
		{
			const uint32_t p = a & 0x1fffff;
			buffer[n] = p < S7_GA_DRAM_SIZE ? b->dram[p] : b->boot[p & (S760_BOOT_ROM_SIZE - 1)];
		}
	}
}

const scemu_board_ops_t s760_board_ops =
{
	.validate_roms = ops_validate_roms, .init = ops_init, .release = ops_release, .reset = ops_reset,
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id, .sample_rate = ops_sample_rate,
	.output_count = ops_output_count, .output = ops_output, .analog = ops_analog, .input = ops_input, .set_digital_input = ops_set_digital_input, .cd_drive = ops_cd_drive,
	.midi = ops_midi, .set_midi_out = ops_set_midi_out, .button = ops_button, .leds = ops_leds,
	.bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation, .display_kind = ops_display_kind,
	.dial = ops_dial, .factory_reset = ops_factory_reset,
	.nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set,
	.state_register = ops_state_register, .read = ops_read,
	.set_simm = ops_set_simm, .simm = ops_simm, .set_medium = ops_set_medium, .medium = ops_medium,
	.set_cd_speed = ops_set_cd_speed,
	.bitmap_size = ops_bitmap_size, .clear_memory = ops_clear_memory, .set_system_disk = ops_set_system_disk,
	.set_option_board = ops_set_option_board, .option_board = ops_option_board,
	.controller = ops_controller, .set_controller = ops_set_controller,
	.video_outputs = ops_video_outputs, .video_size = ops_video_size, .video = ops_video,
	.video_generation = ops_video_generation,
	.set_ext_port = ops_set_ext_port, .ext_port = ops_ext_port, .mouse = ops_mouse, .pointer_set = ops_pointer_set,
	.pointer_get = ops_pointer_get, .remote_key = ops_remote_key, .remote_dial = ops_remote_dial, .remote_leds = ops_remote_leds, .set_drive_events = ops_set_drive_events,
};
