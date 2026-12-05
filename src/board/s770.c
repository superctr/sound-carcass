#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

#define IO_SP 0xc000
#define IO_SP_END 0xc800
#define IO_TVF 0xd000
#define IO_TVF_END 0xd080
#define IO_AES 0xd400
#define IO_AES_END 0xd420
#define IO_MIX 0xd800
#define IO_MIX_END 0xd880
#define IO_FDC 0xe000
#define IO_FDC_END 0xe004
#define IO_SPC 0xe400
#define IO_SPC_END 0xe420
#define IO_VDP 0xe800
#define IO_VDP_END 0xe820
#define IO_PANEL 0xf000
#define IO_PANEL_END 0xf020
#define IO_LCD 0xf400
#define IO_LCD_END 0xf404

#define PANEL_PORT_A 0
#define PANEL_PORT_B 1
#define PANEL_EXT_MODE 3
#define PANEL_EXT 4
#define PANEL_KEYS 5
#define PANEL_LAMPS 8
#define PANEL_DIAL 9
#define PORT_A_MONITOR_OFF 0x04
#define PORT_A_48K 0x20
#define PORT_A_VCXCOM 0x08
#define DIAL_IDLE_READS 4
#define KEY_ROWS 3

#define SYSTEM_ENTRY 0xc000
#define BOOT_SIGNATURE_BYTES 15
#define EEPROM_BOOT_WORD 1
#define EEPROM_CONTROLLER_WORD 0
#define BOOT_FROM_FLOPPY 0x08
#define PSW_I 0x0200
#define DISK_2DD 737280u
#define DISK_2HD 1474560u
#define SYSTEM_FIRST_2DD 0x2400u
#define SYSTEM_FIRST_2HD 0x4800u

/* the boot ROMs whose floppy loader an instant boot takes the place of, by the hash of their first 16 KB */
typedef struct loader
{
	uint64_t id;
	uint16_t entry;
	uint16_t signature;
	bool turbo;
} loader_t;

static const loader_t LOADERS[] =
{
	{ 0xdcb4ca996b7ff422ull, 0x2216, 0x0446, false },   /* S-770 1.12 */
	{ 0xbc323ac709266c1aull, 0x22be, 0x041e, false },   /* S-770 1.00 */
	{ 0xd9f6a9df31d5f12bull, 0x2216, 0x0446, false },   /* S-750 1.02 */
	{ 0x7550a7c921ed07a5ull, 0x2216, 0x0446, true },    /* S-750 Turbo Kit 1.50 */
};

#define LOADER_COUNT ((int)(sizeof(LOADERS) / sizeof(LOADERS[0])))
#define ROM_ID_BYTES 0x4000u

static const uint16_t EEPROM_DEFAULT[64] =
{
	0x0107, 0x0801, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x01ff, 0x0000, 0x0000, 0x0000, 0xff00,
	0x0000, 0x0000, 0x0000, 0x3c7f, 0x0000, 0x0000, 0x0001, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x4f52, 0x616c, 0x646e, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020,
	0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020,
};

void s770_eeprom_default(uint16_t words[64])
{
	memcpy(words, EEPROM_DEFAULT, sizeof(EEPROM_DEFAULT));
}

static const void *boot_rom(const scemu_roms_t *roms, size_t *size)
{
	*size = roms->program_rom ? roms->program_rom_size : roms->boot_rom_size;
	return roms->program_rom ? roms->program_rom : roms->boot_rom;
}

const char *s770_validate_roms(const scemu_roms_t *roms)
{
	size_t size;
	if (!boot_rom(roms, &size) || (size != 0x4000 && size != 0x8000))
		return "the boot ROM must be 16 or 32 KB";
	return NULL;
}

/* ---------------------------------------------------------------- the sample clock */

static void set_rate(s770_t *b, uint32_t rate)
{
	if (rate == b->rate)
		return;
	b->rate = rate;
	sp_set_rate(&b->sp, rate);
	tvf_set_rate(&b->tvf, rate);
	midi_queue_set_rate(&b->midi, rate);
}

/* ---------------------------------------------------------------- wave memory */

static void wave_map(s770_t *b)
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp_set_wave_block(&b->sp, blk, NULL);
	const unsigned blocks = (S770_INTERNAL_MB + b->expansion_mb) * S770_BLOCKS_PER_MB;
	for (unsigned n = 0; n < blocks && S770_WAVE_FIRST_BLOCK + n < SP_WAVE_BLOCKS; n++)
		sp_set_wave_block(&b->sp, S770_WAVE_FIRST_BLOCK + n, b->wave + (size_t)n * SP_BLOCK_WORDS);
}

static const char *fit_wave(s770_t *b, unsigned expansion)
{
	if (b->wave && expansion == b->expansion_mb)
		return NULL;
	uint16_t *words = calloc((size_t)(S770_INTERNAL_MB + expansion) << 19, sizeof(uint16_t));
	if (!words)
		return "out of memory for the wave memory";
	free(b->wave);
	b->wave = words;
	b->expansion_mb = (uint8_t)expansion;
	wave_map(b);
	return NULL;
}

const char *s770_set_simm(s770_t *b, int slot, unsigned mb)
{
	if (slot != 0)
		return "no such wave memory socket";
	if (mb & 1 || mb > b->expansion_max)
		return b->expansion_max == S750_EXPANSION_MAX ? "the S-750's expansion is 0 to 16 MB in steps of 2"
		                                              : "the S-770's expansion is 0 to 14 MB in steps of 2";
	return fit_wave(b, mb);
}

unsigned s770_simm(const s770_t *b, int slot)
{
	return slot == 0 ? b->expansion_mb : 0;
}

/* ---------------------------------------------------------------- drives */

const char *s770_set_scsi(s770_t *b, int id, bool present, scsi_kind_t kind, const media_t *media)
{
	if (id < 0 || id >= S770_SCSI_UNITS)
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
		scsi_target_set_speed(t, S770_CD_SPEED);
	}
	const char *why = scsi_target_insert(t, media, !fresh);
	if (why)
		return why;
	b->scsi_present[id] = true;
	mb89352_attach(&b->spc, (unsigned)id, t);
	return NULL;
}

const char *s770_set_floppy(s770_t *b, const media_t *media)
{
	return upd765_insert(&b->fdc, 0, media, b->cpu.states);
}

const char *s770_set_system_disk(s770_t *b, const void *image, size_t size)
{
	if (!image)
	{
		free(b->system);
		b->system = NULL;
		b->system_size = 0;
		return NULL;
	}
	if (size != DISK_2DD && size != DISK_2HD)
		return "a system disk is a 720 KB or 1.44 MB image";
	uint8_t *copy = malloc(S770_SYSTEM_BYTES);
	if (!copy)
		return "out of memory for the system disk";
	memcpy(copy, image, S770_SYSTEM_BYTES);
	free(b->system);
	b->system = copy;
	b->system_size = size;
	return NULL;
}

static void spc_dreq(void *user, bool state)
{
	s770_t *b = user;
	s7_ga_dreq(&b->ga, S7_GA_DEVICE_SCSI, state);
}

static void fdc_intrq(void *user, bool state)
{
	s770_t *b = user;
	s7_ga_irq(&b->ga, S7_GA_IRQ_FDC, state);
}

static void fdc_drq(void *user, bool state)
{
	s770_t *b = user;
	b->io_touched = true;
	s7_ga_dreq(&b->ga, S7_GA_DEVICE_FDC, state);
}

static void fdc_motor(void *user, unsigned drive, bool on)
{
	s770_t *b = user;
	if (b->drive_event)
		b->drive_event(b->drive_user, SCEMU_DRIVE_FLOPPY((int)drive), on ? SCEMU_DRIVE_MOTOR_ON : SCEMU_DRIVE_MOTOR_OFF,
		               b->fdc.drive[drive].present, b->frame);
}

static void fdc_step(void *user, unsigned drive)
{
	s770_t *b = user;
	if (b->drive_event)
		b->drive_event(b->drive_user, SCEMU_DRIVE_FLOPPY((int)drive), SCEMU_DRIVE_STEP, b->fdc.drive[drive].present, b->frame);
}

/* ---------------------------------------------------------------- the gate array's side */

static const uint8_t *boot_page(void *user, uint32_t address)
{
	s770_t *b = user;
	return b->boot + (address & (b->boot_size - 1) & ~0xffu);
}

static uint8_t boot_read(void *user, uint32_t address)
{
	s770_t *b = user;
	return b->boot[address & (b->boot_size - 1)];
}

static uint8_t dma_read(void *user, int device)
{
	s770_t *b = user;
	b->io_touched = true;
	if (device == S7_GA_DEVICE_SCSI)
		return mb89352_dma_read(&b->spc, b->cpu.states);
	return upd765_dma_read(&b->fdc, b->cpu.states);
}

static void dma_write(void *user, int device, uint8_t data)
{
	s770_t *b = user;
	b->io_touched = true;
	if (device == S7_GA_DEVICE_SCSI)
		mb89352_dma_write(&b->spc, data, b->cpu.states);
	else
		upd765_dma_write(&b->fdc, data, b->cpu.states);
}

static uint16_t wave_read(void *user)
{
	return sp_wave_data_r(&((s770_t *)user)->sp);
}

static void wave_write(void *user, uint16_t data)
{
	sp_wave_data_w(&((s770_t *)user)->sp, data, 0xffff);
}

static void fdc_tc(void *user, bool state)
{
	s770_t *b = user;
	if (state)
		upd765_tc(&b->fdc, b->cpu.states);
}

static void midi_tx(void *user, uint8_t data)
{
	s770_t *b = user;
	if (b->midi_out)
		b->midi_out(0, &data, 1, b->midi_out_user);
}

static void sp_irq(void *user, bool state)
{
	s770_t *b = user;
	s7_ga_irq(&b->ga, S7_GA_IRQ_SAMPLER, state);
}

static void mix_serial(void *user, int channel, uint32_t word)
{
	s770_t *b = user;
	sp_record_w(&b->sp, (unsigned)channel, word);
}

/* ---------------------------------------------------------------- the panel gate array */

static uint8_t dial_read(s770_t *b)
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
	return up ? 0x03 : 0x02;
}

static uint8_t panel_read(s770_t *b, unsigned offset)
{
	switch (offset)
	{
	case PANEL_PORT_B:
		return (uint8_t)((upd765_disk_changed(&b->fdc, 0) ? 0x00 : 0x01) | (upd765_disk_hd(&b->fdc, 0) ? 0x00 : 0x02)
		                 | (b->digital ? s7_digital_status(b->digital_rate, b->digital_emphasis) : 0x00));
	case PANEL_KEYS:
	{
		const unsigned row = b->key_row & 3;
		const uint8_t data = row < KEY_ROWS ? (uint8_t)~b->keys[row] : 0xff;
		b->key_row++;
		return data;
	}
	case PANEL_EXT:
		return s7_ext_read(&b->ext, b->cpu.states);
	case PANEL_DIAL:
		return dial_read(b);
	default:
		return b->panel[offset];
	}
}

static uint32_t clock_rate(const s770_t *b)
{
	const uint8_t a = b->panel[PANEL_PORT_A];
	return (a & PORT_A_VCXCOM) && b->digital && b->digital_rate ? b->digital_rate : a & PORT_A_48K ? 48000 : 44100;
}

static void panel_write(s770_t *b, unsigned offset, uint8_t data)
{
	if (offset == PANEL_KEYS)
		b->key_row = data;
	else if (offset == PANEL_EXT_MODE)
		s7_ext_write_mode(&b->ext, data, b->cpu.states);
	else if (offset == PANEL_EXT)
		s7_ext_write(&b->ext, data, b->cpu.states);
	b->panel[offset] = data;
	if (offset == PANEL_PORT_A)
		set_rate(b, clock_rate(b));
}

/* ---------------------------------------------------------------- the I/O window */

static uint16_t merge(uint16_t old, uint16_t data, uint16_t mask)
{
	return (uint16_t)((old & ~mask) | (data & mask));
}

static uint16_t io_read(void *user, uint16_t address, uint16_t mask)
{
	s770_t *b = user;
	uint16_t data = 0;
	if (address >= IO_SP && address < IO_SP_END)
	{
		data = sp_read(&b->sp, (address - IO_SP) >> 1);
		sp_update_int(&b->sp);
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
		data = tvf_read(&b->tvf, (address - IO_TVF) >> 1);
	else if (address >= IO_MIX && address < IO_MIX_END)
		data = mix_read(&b->mix, (address - IO_MIX) >> 1);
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
		if (mask & 0x00ff)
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
			data = address & 2 ? t6963c_status(&b->lcd) : t6963c_data_read(&b->lcd);
	}
	return data;
}

static void io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	s770_t *b = user;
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
	else if (address >= IO_AES && address < IO_AES_END)
	{
		const unsigned offset = (address - IO_AES) >> 1;
		b->aes[offset] = merge(b->aes[offset], data, mask);
	}
	else if (address >= IO_MIX && address < IO_MIX_END)
	{
		const unsigned offset = (address - IO_MIX) >> 1;
		mix_write(&b->mix, offset, mask == 0xffff ? data : merge(mix_read(&b->mix, offset), data, mask));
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
		if (mask & 0x00ff)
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
				t6963c_command(&b->lcd, (uint8_t)data);
			else
				t6963c_data_write(&b->lcd, (uint8_t)data);
		}
	}
}

/* ---------------------------------------------------------------- the ports */

static uint8_t read_port(void *user, int port)
{
	s770_t *b = ((s7_ga_t *)user)->link.user;
	if (port == 2)
		return (uint8_t)(0x7f | (ee93c46_do(&b->eeprom, b->cpu.states) ? 0x80 : 0x00));
	return 0xff;
}

static void write_port(void *user, int port, uint8_t latch)
{
	s770_t *b = ((s7_ga_t *)user)->link.user;
	if (port == 1)
		ee93c46_write_pins(&b->eeprom, latch & 1, (latch >> 1) & 1, (latch >> 2) & 1, b->cpu.states);
}

/* ---------------------------------------------------------------- lifetime */

bool s770_init(s770_t *b, const scemu_roms_t *roms, const scemu_config_t *config, bool digital)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &s770_out_circuit, &b->analog_model);
	b->digital = digital;
	b->expansion_max = digital ? S770_EXPANSION_MAX : S750_EXPANSION_MAX;
	size_t size;
	const void *rom = boot_rom(roms, &size);
	b->boot_size = (uint32_t)size;
	b->boot = malloc(size);
	b->dram = calloc(1, S7_GA_DRAM_SIZE);
	if (!b->boot || !b->dram || fit_wave(b, 0))
		return false;
	memcpy(b->boot, rom, size);

	b->rom_id = wave_hash_add(WAVE_ID_SEED, rom, size);
	const uint64_t id = wave_hash_add(WAVE_ID_SEED, rom, ROM_ID_BYTES);
	b->loader = -1;
	for (int n = 0; n < LOADER_COUNT; n++)
		if (LOADERS[n].id == id)
			b->loader = n;
	b->clock = b->loader >= 0 && LOADERS[b->loader].turbo ? S770_TURBO_STATE_CLOCK : S770_STATE_CLOCK;
	midi_queue_init(&b->midi, S770_MIDI_PORTS, S770_DEFAULT_RATE);

	const s7_ga_link_t link = { boot_page, boot_read, NULL, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, fdc_tc, midi_tx, b };
	s7_ga_init(&b->ga, &b->cpu, b->dram, b->clock, &link);
	i80c196kb_bus_t bus;
	memset(&bus, 0, sizeof(bus));
	s7_ga_bus(&b->ga, &bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	i80c196kb_init(&b->cpu, &bus);

	const sp_link_t sl = { sp_irq, b };
	sp_init(&b->sp, &sl, S770_DEFAULT_RATE, true);
	tvf_init(&b->tvf, S770_DEFAULT_RATE);
	b->rate = S770_DEFAULT_RATE;
	mix_init(&b->mix);
	mix_set_serial_callback(&b->mix, mix_serial, b);
	wave_map(b);

	const upd765_link_t fl = { fdc_intrq, fdc_drq, fdc_motor, fdc_step, b };
	const upd765_config_t fc = { S770_FLOPPY_DRIVES, true, true, 255 };
	upd765_init(&b->fdc, b->clock, &fc, &fl);

	const mb89352_link_t ml = { NULL, spc_dreq, b };
	mb89352_init(&b->spc, b->clock, 8000000u, &ml);
	for (int id_ = 0; id_ < S770_SCSI_UNITS; id_++)
		scsi_target_init(&b->scsi[id_], SCSI_DISK);

	t6963c_init(&b->lcd, S770_LCD_RAM, 6, 40, 8);
	if (roms->lcd_rom && roms->lcd_rom_size == T6963C_CG_ROM_SIZE && (b->cg_rom = malloc(T6963C_CG_ROM_SIZE)))
	{
		memcpy(b->cg_rom, roms->lcd_rom, T6963C_CG_ROM_SIZE);
		t6963c_set_cg_rom(&b->lcd, b->cg_rom);
	}
	rf5c16_init(&b->vdp, b->clock);
	ee93c46_init(&b->eeprom, b->clock);
	s770_eeprom_default(b->eeprom.data);
	s7_ext_init(&b->ext, b->clock);
	return true;
}

void s770_release(s770_t *b)
{
	free(b->wave);
	free(b->cg_rom);
	free(b->system);
	free(b->dram);
	free(b->boot);
	b->wave = NULL;
	b->cg_rom = NULL;
	b->system = NULL;
	b->dram = b->boot = NULL;
}

void s770_reset(s770_t *b)
{
	analog_stage_reset(&b->analog);
	b->frame = 0;
	b->stable_since = 0;
	b->lcd_hash = 0;
	b->lcd_page = false;
	b->system_since = 0;
	b->state_rest = 0;
	b->key_row = 0;
	b->dial_pending = 0;
	b->dial_idle = 0;
	b->io_touched = false;
	b->trap_armed = b->loader >= 0;
	memset(b->panel, 0, sizeof(b->panel));
	memset(b->aes, 0, sizeof(b->aes));
	memset(b->out, 0, sizeof(b->out));
	midi_queue_reset(&b->midi);

	set_rate(b, S770_DEFAULT_RATE);
	wave_map(b);
	sp_reset(&b->sp);
	tvf_reset(&b->tvf);
	mix_reset(&b->mix);
	t6963c_reset(&b->lcd);
	ee93c46_reset(&b->eeprom);
	s7_ga_reset(&b->ga);
	b->cpu.states = 0;
	i80c196kb_reset(&b->cpu);
	b->cpu.states = 0;
	rf5c16_reset(&b->vdp, 0);
	s7_ext_reset(&b->ext, 0);
	b->pointer.pending = false;
	upd765_reset(&b->fdc, 0);
	b->fdc.drive[0].changed = false;
	mb89352_reset(&b->spc, 0);
	for (int id = 0; id < S770_SCSI_UNITS; id++)
		scsi_target_reset(&b->scsi[id]);
	s7_ga_map(&b->ga);
	b->frame_end = 0;
}

/* ---------------------------------------------------------------- the instant boot */

static bool system_disk_fits(const s770_t *b)
{
	const uint8_t *sector = b->system;
	const uint8_t type = sector[BOOT_SIGNATURE_BYTES];
	return !memcmp(sector, b->boot + LOADERS[b->loader].signature, BOOT_SIGNATURE_BYTES) && (type == '0' || type == '1');
}

static void instant_boot(s770_t *b)
{
	b->trap_armed = false;
	if (!b->system || b->loader < 0 || !system_disk_fits(b))
		return;
	const uint32_t first = b->system_size == DISK_2HD ? SYSTEM_FIRST_2HD : SYSTEM_FIRST_2DD;
	memcpy(b->dram, b->system + first, S770_SYSTEM_BYTES - first);
	uint16_t *w = &b->eeprom.data[EEPROM_BOOT_WORD];
	*w = (uint16_t)((*w & 0x00ff) | (BOOT_FROM_FLOPPY << 8));
	b->eeprom.written = true;
	s7_ga_write(&b->ga, 3, 0x0000, 0xffff);
	b->cpu.psw &= (uint16_t)~PSW_I;
	b->cpu.pc = SYSTEM_ENTRY;
}

static bool at_loader(const s770_t *b)
{
	return b->cpu.pc == LOADERS[b->loader].entry && s7_ga_boot(b->ga.regs[0]);
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	s770_t *b = user;
	(void)port;
	return s7_ga_midi_rx(&b->ga, byte);
}

static void run_cpu(s770_t *b, uint64_t target)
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

/* a page of the system's has its function keys' labels along the bottom, light on a dark bar; the boot ROM's screens
 * and the system's start-up messages leave the bottom rows light (the chip's dots set) */
static uint32_t lcd_hash(const s770_t *b, bool *page)
{
	uint8_t dots[S770_SCREEN_WIDTH * S770_SCREEN_HEIGHT];
	t6963c_render(&b->lcd, dots, S770_SCREEN_WIDTH, S770_SCREEN_HEIGHT);
	uint32_t h = 0x811c9dc5u;
	for (size_t n = 0; n < sizeof(dots); n++)
		h = (h ^ dots[n]) * 0x01000193u;
	const size_t bar = 8 * S770_SCREEN_WIDTH;
	size_t dark = 0;
	for (size_t n = 0; n < bar; n++)
		dark += !dots[sizeof(dots) - bar + n];
	*page = dark > bar / 2 && dark < bar;
	return h;
}

void s770_run_sound(s770_t *b)
{
	const int32_t record[2] = { b->in[0][0], b->in[0][1] };
	sp_run(&b->sp, record);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += b->sp.out[v];
	tvf_run(&b->tvf, in);
	for (int v = 0; v < MIX_VOICES; v++)
		mix_set_input(&b->mix, v, mix_voice_word(tvf_output_float(b->tvf.out[v]) * 0.25f));
	if (b->digital)
		mix_set_serial_input(&b->mix, b->in[1][0], b->in[1][1]);
	mix_run_sample(&b->mix);
	const bool monitor = !(b->panel[PANEL_PORT_A] & PORT_A_MONITOR_OFF);
	for (int c = 0; c < 2; c++)
		b->out[0][c] = mix_output(&b->mix, MIX_OUTPUT_LEFT + c) * 16 + (monitor ? (int32_t)((int64_t)b->in[0][c] * 125 / 1024) : 0);
	for (int p = 0; p < 3; p++)
		for (int c = 0; c < 2; c++)
			b->out[1 + p][c] = (int32_t)((int64_t)mix_output(&b->mix, MIX_OUTPUT_INDIVIDUAL + 2 * p + c) * 16 * 22 / 39);
	if (b->digital)
		for (int c = 0; c < 2; c++)
			b->out[4][c] = mix_serial_output(&b->mix, c);
}

void s770_run_frame(s770_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	s7_ext_advance(&b->ext, b->cpu.states);
	s7_pointer_apply(&b->pointer, &b->ga, b->frame, b->rate);

	b->state_rest += b->clock;
	b->frame_end += b->state_rest / b->rate;
	b->state_rest %= b->rate;
	run_cpu(b, b->frame_end);
	s770_run_sound(b);

	if ((b->frame & 1023) == 0)
	{
		bool page;
		const uint32_t h = lcd_hash(b, &page);
		if (h != b->lcd_hash || !page)
		{
			b->lcd_hash = h;
			b->stable_since = b->frame;
		}
		b->lcd_page = page;
		if (!b->system_since && !s7_ga_boot(b->ga.regs[0]))
			b->system_since = b->frame;
	}
	if (b->analog.on)
	{
		int32_t words[8];
		for (int n = 0; n < 8; n++)
			words[n] = b->out[n >> 1][n & 1];
		analog_stage_run(&b->analog, words, b->rate);
	}
	b->frame++;
}

/* the system is up: DRAM's program running (window 0000 off the boot ROM), a page of its own drawn and settled */
bool s770_idle(const s770_t *b)
{
	return b->lcd_page && b->system_since && b->frame - b->stable_since >= (uint64_t)b->rate * S770_SETTLE_SECONDS;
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
	{ SCEMU_BUTTON_CURSOR_RIGHT, 0, 0 }, { SCEMU_BUTTON_CURSOR_DOWN, 0, 1 }, { SCEMU_BUTTON_CURSOR_LEFT, 0, 2 },
	{ SCEMU_BUTTON_INC, 0, 3 }, { SCEMU_BUTTON_CURSOR_UP, 0, 4 }, { SCEMU_BUTTON_DEC, 0, 5 },
	{ SCEMU_BUTTON_EXIT, 1, 0 }, { SCEMU_BUTTON_F5, 1, 1 }, { SCEMU_BUTTON_F4, 1, 2 }, { SCEMU_BUTTON_F3, 1, 3 },
	{ SCEMU_BUTTON_F2, 1, 4 }, { SCEMU_BUTTON_F1, 1, 5 }, { SCEMU_BUTTON_JUMP, 1, 6 },
	{ SCEMU_BUTTON_INDEX, 2, 0 }, { SCEMU_BUTTON_MARK, 2, 1 }, { SCEMU_BUTTON_COMMAND, 2, 2 },
	{ SCEMU_BUTTON_GRAPHIC, 2, 3 }, { SCEMU_BUTTON_SOUND_PLAY, 2, 4 }, { SCEMU_BUTTON_SYSTEM, 2, 5 },
	{ SCEMU_BUTTON_SOUND, 2, 6 }, { SCEMU_BUTTON_PERFORM, 2, 7 },
};

void s770_button(s770_t *b, scemu_button_t button, bool down)
{
	for (size_t n = 0; n < sizeof(KEYS) / sizeof(KEYS[0]); n++)
		if (KEYS[n].button == button)
		{
			const uint8_t m = (uint8_t)(1u << KEYS[n].bit);
			b->keys[KEYS[n].row] = down ? (uint8_t)(b->keys[KEYS[n].row] | m) : (uint8_t)(b->keys[KEYS[n].row] & ~m);
		}
}

void s770_dial(s770_t *b, int steps)
{
	b->dial_pending += steps;
}

/* ---------------------------------------------------------------- the factory state */

static bool factory_reset(s770_t *b)
{
	s770_eeprom_default(b->eeprom.data);
	s770_reset(b);
	const uint64_t limit = 120 * (uint64_t)S770_DEFAULT_RATE;
	do
		s770_run_frame(b);
	while (!s770_idle(b) && b->frame < limit);
	return s770_idle(b);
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

static void wave_put(state_writer_t *w, void *user)
{
	s770_t *b = user;
	const uint32_t pages = (uint32_t)((S770_INTERNAL_MB + b->expansion_mb) << 19) / WAVE_PAGE_WORDS;
	put8(w, b->expansion_mb);
	uint32_t used = 0;
	for (uint32_t p = 0; p < pages; p++)
		used += !page_clear(b->wave + (size_t)p * WAVE_PAGE_WORDS);
	put32(w, used);
	for (uint32_t p = 0; p < pages; p++)
	{
		const uint16_t *page = b->wave + (size_t)p * WAVE_PAGE_WORDS;
		if (page_clear(page))
			continue;
		put32(w, p);
		for (uint32_t n = 0; n < WAVE_PAGE_WORDS; n++)
			put16(w, page[n]);
	}
}

static void wave_get(state_reader_t *r, void *user)
{
	s770_t *b = user;
	const unsigned mb = get8(r);
	if (mb & 1 || mb > b->expansion_max || fit_wave(b, mb))
	{
		r->ok = false;
		return;
	}
	const uint32_t words = (uint32_t)((S770_INTERNAL_MB + mb) << 19), pages = words / WAVE_PAGE_WORDS;
	memset(b->wave, 0, (size_t)words * sizeof(uint16_t));
	const uint32_t used = get32(r);
	for (uint32_t n = 0; n < used && r->ok; n++)
	{
		const uint32_t p = get32(r);
		if (p >= pages)
		{
			r->ok = false;
			return;
		}
		uint16_t *page = b->wave + (size_t)p * WAVE_PAGE_WORDS;
		for (uint32_t c = 0; c < WAVE_PAGE_WORDS; c++)
			page[c] = get16(r);
	}
}

static bool state_restored(void *user)
{
	s770_t *b = user;
	const uint32_t rate = b->rate;
	b->rate = 0;
	set_rate(b, rate);
	wave_map(b);
	s7_ga_map(&b->ga);
	s7_ext_restored(&b->ext);
	b->pointer.pending = false;
	return true;
}

void s770_state_register(s770_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRD7");
	state_var(reg, 1, b->rate);
	state_var(reg, 2, b->state_rest);
	state_var(reg, 3, b->frame_end);
	state_array(reg, 4, b->panel);
	state_array(reg, 5, b->aes);
	state_var(reg, 6, b->key_row);
	state_array(reg, 7, b->keys);
	state_var(reg, 8, b->dial_pending);
	state_var(reg, 9, b->dial_idle);
	state_bool(reg, 10, b->trap_armed);
	state_var(reg, 11, b->frame);
	state_var(reg, 12, b->stable_since);
	state_var(reg, 13, b->lcd_hash);
	state_bool(reg, 14, b->lcd_page);
	state_var(reg, 15, b->system_since);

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

	state_chunk(reg, "MIX ");
	mix_state(&b->mix, reg);

	state_chunk(reg, "WAVE");
	state_custom(reg, 1, wave_put, wave_get, b);

	state_chunk(reg, "LCD ");
	t6963c_state(&b->lcd, reg);

	state_chunk(reg, "VDP ");
	rf5c16_state(&b->vdp, reg);

	state_chunk(reg, "EXT ");
	s7_ext_state(&b->ext, reg);

	state_chunk(reg, "FDC ");
	upd765_state(&b->fdc, reg);

	state_chunk(reg, "SPC ");
	mb89352_state(&b->spc, reg);
	for (int id = 0; id < S770_SCSI_UNITS; id++)
	{
		state_chunk_n(reg, "SCS", id);
		scsi_target_state(&b->scsi[id], reg);
	}

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return s770_validate_roms(roms); }
static bool ops_init_s770(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return s770_init(b, roms, config, true); }
static bool ops_init_s750(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return s770_init(b, roms, config, false); }
static void ops_release(void *b) { s770_release(b); }
static void ops_reset(void *b) { s770_reset(b); }
static void ops_run_frame(void *b) { s770_run_frame(b); }
static bool ops_idle(const void *b) { return s770_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const s770_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const s770_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return ((const s770_t *)b)->rate; }
static int ops_output_count(const void *b) { return ((const s770_t *)b)->digital ? S770_OUTPUTS : S750_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const s770_t *b = board;
	if (pair < 0 || pair >= ops_output_count(b))
		return 0;
	return b->analog.on && pair < S770_OUT_SLOTS / 2 ? b->analog.out[pair * 2 + (channel & 1)] : b->out[pair][channel & 1];
}

static analog_stage_t *ops_analog(void *b) { return &((s770_t *)b)->analog; }

static const char *ops_set_digital_input(void *board, uint32_t rate, bool emphasis)
{
	s770_t *b = board;
	if (!b->digital)
		return "the S-750 has no digital input";
	if (!s7_digital_rate_ok(rate))
		return "a digital input runs at 44100, 48000 or 32000 Hz";
	b->digital_rate = rate;
	b->digital_emphasis = emphasis;
	if (b->panel[PANEL_PORT_A] & PORT_A_VCXCOM)
		set_rate(b, clock_rate(b));
	return NULL;
}

static void ops_input(void *board, int pair, int32_t left, int32_t right)
{
	s770_t *b = board;
	if (pair >= 0 && pair < (b->digital ? S770_INPUTS : S750_INPUTS))
	{
		b->in[pair][0] = left;
		b->in[pair][1] = right;
	}
}

static midi_queue_t *ops_midi(void *b) { return &((s770_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	s770_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { s770_button(b, button, down); }

static uint32_t ops_leds(const void *board)
{
	static const int8_t LAMPS[8] = { SCEMU_S7_LED_JUMP, SCEMU_S7_LED_GRAPHIC, SCEMU_S7_LED_SYSTEM, SCEMU_S7_LED_SOUND,
	                                 SCEMU_S7_LED_PERFORM, -1, SCEMU_S7_LED_MIDI, SCEMU_S7_LED_SCSI };
	const s770_t *b = board;
	uint32_t leds = 0;
	for (int n = 0; n < 8; n++)
		if (LAMPS[n] >= 0 && (b->panel[PANEL_LAMPS] & (1u << n)))
			leds |= 1u << LAMPS[n];
	if (b->fdc.drive[0].motor)
		leds |= 1u << SCEMU_S7_LED_DRIVE;
	return leds;
}

/* the module shows a set dot clear and an unset one dark */
static bool ops_bitmap(void *board, uint8_t *frame)
{
	s770_t *b = board;
	t6963c_render(&b->lcd, frame, S770_SCREEN_WIDTH, S770_SCREEN_HEIGHT);
	for (size_t n = 0; n < (size_t)S770_SCREEN_WIDTH * S770_SCREEN_HEIGHT; n++)
		frame[n] = (uint8_t)~frame[n];
	return true;
}

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	(void)board;
	*width = S770_SCREEN_WIDTH;
	*height = S770_SCREEN_HEIGHT;
}

static uint32_t ops_bitmap_generation(const void *board) { return ((const s770_t *)board)->lcd.generation; }

static const scemu_video_output_t VIDEO[] = { { "CRT", "crt", 4, 3 } };

static const scemu_video_output_t *ops_video_outputs(const void *board, int *count)
{
	(void)board;
	*count = 1;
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
	rf5c16_render_rgba(&((s770_t *)board)->vdp, S770_CRT_MIDDLE, rgba);
}

static uint32_t ops_video_generation(const void *board, int output)
{
	(void)output;
	return rf5c16_generation(&((const s770_t *)board)->vdp);
}

static const char *ops_set_ext_port(void *board, scemu_ext_port_t device)
{
	s770_t *b = board;
	if ((unsigned)device > SCEMU_EXT_PORT_REMOTE_MOUSE)
		return "no such device for the port";
	s7_ext_plug(&b->ext, device, b->cpu.states);
	return NULL;
}

static scemu_ext_port_t ops_ext_port(const void *b) { return ((const s770_t *)b)->ext.device; }
static void ops_mouse(void *b, int dx, int dy, unsigned buttons) { s7_ext_mouse(&((s770_t *)b)->ext, dx, dy, buttons); }

static bool ops_pointer_set(void *board, int output, int x, int y)
{
	s770_t *b = board;
	return output == 0 && s7_pointer_set_dots(&b->pointer, &b->ga, &b->vdp, b->frame, b->rate, x, y);
}

static bool ops_pointer_get(void *board, int *output, int *x, int *y)
{
	s770_t *b = board;
	*output = 0;
	return s7_pointer_get_dots(&b->pointer, &b->ga, &b->vdp, b->frame, b->rate, x, y);
}

static void ops_remote_key(void *b, scemu_remote_key_t key, bool down) { s7_ext_remote_key(&((s770_t *)b)->ext, key, down); }
static void ops_remote_dial(void *b, int steps) { s7_ext_remote_dial(&((s770_t *)b)->ext, steps); }
static void ops_set_drive_events(void *board, void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
                                 void *user)
{
	s770_t *b = board;
	b->drive_event = fn;
	b->drive_user = user;
}
static uint32_t ops_remote_leds(const void *b) { return s7_ext_remote_leds(&((const s770_t *)b)->ext); }

static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }
static void ops_dial(void *b, int steps) { s770_dial(b, steps); }
static bool ops_factory_reset(void *b) { return factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return S770_EEPROM_BYTES; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const s770_t *b = board;
	if (size < S770_EEPROM_BYTES)
		return 0;
	uint8_t *p = buffer;
	for (unsigned n = 0; n < EE93C46_WORDS; n++)
	{
		p[2 * n] = (uint8_t)b->eeprom.data[n];
		p[2 * n + 1] = (uint8_t)(b->eeprom.data[n] >> 8);
	}
	return S770_EEPROM_BYTES;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	s770_t *b = board;
	if (size != S770_EEPROM_BYTES)
		return false;
	const uint8_t *p = buffer;
	for (unsigned n = 0; n < EE93C46_WORDS; n++)
		b->eeprom.data[n] = (uint16_t)(p[2 * n] | (p[2 * n + 1] << 8));
	return true;
}

static bool ops_clear_memory(void *board)
{
	s770_t *b = board;
	s770_eeprom_default(b->eeprom.data);
	return true;
}

static int ops_controller(const void *board) { return ((const s770_t *)board)->eeprom.data[EEPROM_CONTROLLER_WORD] >> 8; }

static void ops_set_controller(void *board, int controller)
{
	s770_t *b = board;
	uint16_t *w = &b->eeprom.data[EEPROM_CONTROLLER_WORD];
	*w = (uint16_t)((*w & 0x00ff) | (controller << 8));
	b->eeprom.written = true;
}

static void ops_state_register(void *board, state_registry_t *reg) { s770_state_register(board, reg); }
static const char *ops_set_simm(void *b, int slot, unsigned mb) { return s770_set_simm(b, slot, mb); }
static unsigned ops_simm(const void *b, int slot) { return s770_simm(b, slot); }

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return s770_set_floppy(board, kind == SCEMU_MEDIUM_NONE ? NULL : media);
	if (kind == SCEMU_MEDIUM_NONE)
		return s770_set_scsi(board, drive, false, SCSI_DISK, NULL);
	return s770_set_scsi(board, drive, true, kind == SCEMU_MEDIUM_CDROM ? SCSI_CDROM : SCSI_DISK, media);
}

static scsi_target_t *ops_cd_drive(void *board, int drive)
{
	s770_t *b = board;
	return drive < S770_SCSI_UNITS && b->scsi_present[drive] && b->scsi[drive].kind == SCSI_CDROM ? &b->scsi[drive] : NULL;
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	const s770_t *b = board;
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return upd765_has_disk(&b->fdc, 0) ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
	if (drive < 0 || drive >= S770_SCSI_UNITS || !b->scsi_present[drive])
		return SCEMU_MEDIUM_NONE;
	return b->scsi[drive].kind == SCSI_CDROM ? SCEMU_MEDIUM_CDROM : SCEMU_MEDIUM_DISK;
}

static void ops_set_cd_speed(void *board, int drive, unsigned speed)
{
	s770_t *b = board;
	if (drive >= 0 && drive < S770_SCSI_UNITS)
		scsi_target_set_speed(&b->scsi[drive], speed);
}

static const char *ops_set_system_disk(void *b, const void *image, size_t size) { return s770_set_system_disk(b, image, size); }

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot ROM at 100000 (mirrored); the wave space a
 * word an address, as MAME's share holds it: the board's 2 MB and the expansion above it from word 0 */
static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	s770_t *b = board;
	const uint32_t wave_words = (uint32_t)((S770_INTERNAL_MB + b->expansion_mb) << 19);
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		if (space == SCEMU_SPACE_WAVE)
		{
			const uint16_t word = a < wave_words ? b->wave[a] : 0;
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
			buffer[n] = p < S7_GA_DRAM_SIZE ? b->dram[p] : b->boot[p & (b->boot_size - 1)];
		}
	}
}

#define S770_OPS \
	.validate_roms = ops_validate_roms, .release = ops_release, .reset = ops_reset, \
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id, .sample_rate = ops_sample_rate, \
	.output_count = ops_output_count, .output = ops_output, .analog = ops_analog, .input = ops_input, .set_digital_input = ops_set_digital_input, \
	.midi = ops_midi, .set_midi_out = ops_set_midi_out, .button = ops_button, .leds = ops_leds, \
	.bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation, .display_kind = ops_display_kind, \
	.dial = ops_dial, .factory_reset = ops_factory_reset, \
	.nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set, \
	.state_register = ops_state_register, .read = ops_read, \
	.set_simm = ops_set_simm, .simm = ops_simm, .set_medium = ops_set_medium, .medium = ops_medium, .cd_drive = ops_cd_drive, \
	.set_cd_speed = ops_set_cd_speed, \
	.bitmap_size = ops_bitmap_size, .clear_memory = ops_clear_memory, .set_system_disk = ops_set_system_disk, \
	.video_outputs = ops_video_outputs, .video_size = ops_video_size, .video = ops_video, \
	.video_generation = ops_video_generation, \
	.set_ext_port = ops_set_ext_port, .ext_port = ops_ext_port, .mouse = ops_mouse, .pointer_set = ops_pointer_set, \
	.pointer_get = ops_pointer_get, .remote_key = ops_remote_key, .remote_dial = ops_remote_dial, .remote_leds = ops_remote_leds, .set_drive_events = ops_set_drive_events, \
	.controller = ops_controller, .set_controller = ops_set_controller

const scemu_board_ops_t s770_board_ops = { .init = ops_init_s770, S770_OPS };
const scemu_board_ops_t s750_board_ops = { .init = ops_init_s750, S770_OPS };
