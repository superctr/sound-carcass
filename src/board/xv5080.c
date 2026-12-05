#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

#define GA_CLOCK 0x38
#define GA_CARD 0x39

#define PE_DEFAULT 0xc100u
#define PE_CARD_IN 0x0040u
#define PE_CARD_WRITABLE 0x0080u
#define CARD_ALE 0x01
#define CARD_NOT_CE 0x02
#define CARD_CLE 0x04
#define CARD_NOT_WP 0x08
#define SRJV80_SLOT_MAX 0x800000u
#define SRX_SLOT_SIZE 0x2000000u

static const uint32_t SRJV80_FIRST[XV5080_SRJV80_SLOTS] = { 0x02000000, 0x02800000, 0x03000000, 0x03800000 };
static const uint32_t SRX_FIRST[XV5080_SRX_SLOTS] = { 0x04000000, 0x07000000, 0x08000000, 0x0b000000 };

const char *xv5080_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != XV5080_BOOT_ROM_SIZE)
		return "mask ROM must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != XV5080_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	return wave_set_check(&WAVE_SET_XV, roms);
}

/* ---------------------------------------------------------------- the wave space */

static void update_rom_id(xv5080_t *b)
{
	uint64_t id = b->base_id;
	for (int n = 0; n < XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS; n++)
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
		return slot >= 0 && slot < XV5080_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < XV5080_SRX_SLOTS ? XV5080_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *xv5080_set_board(xv5080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool srx = kind == SCEMU_SLOT_SRX;
	xv5080_slot_t *s = srx ? &b->srx[slot] : &b->srjv80[slot];
	if (image)
	{
		if (srx ? size != SRX_SLOT_SIZE : (size < 0x200000 || size > SRJV80_SLOT_MAX || (size & 0x7ffff)))
			return srx ? "SRX boards are 32 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	space_unmap(&b->wave, s->first);
	free(s->image);
	s->image = NULL;
	s->size = 0;
	b->board_present[index] = false;
	b->board_id[index] = 0;
	if (image)
	{
		s->image = malloc(size);
		if (!s->image)
			return "out of memory";
		wave_descramble(s->image, image, size, srx ? WAVE_WIRING_SRX : WAVE_WIRING_SRJV80);
		s->size = (uint32_t)size;
		wave_map_board(&b->wave, s->first, srx ? XV5080_SRX_CELLS : XV5080_SRJV80_CELLS, s->image, size, srx);
		b->board_present[index] = true;
		b->board_id[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id(b);
	return NULL;
}

bool xv5080_has_board(const xv5080_t *b, scemu_slot_kind_t kind, int slot)
{
	const int index = slot_index(kind, slot);
	return index >= 0 && b->board_present[index];
}

/* ---------------------------------------------------------------- the SIMMs */

static void simm_map(xv5080_t *b, int slot)
{
	const uint32_t first = XV5080_SIMM_BASE + (uint32_t)slot * XV5080_SIMM_WINDOW;
	space_unmap(&b->wave, first);
	if (!b->simm[slot])
		return;
	space_map_memory(&b->wave, first, XV5080_SIMM_WINDOW, b->simm[slot], (uint32_t)b->simm_mb[slot] << 19, true);
}

const char *xv5080_set_simm(xv5080_t *b, int slot, unsigned mb)
{
	if (slot < 0 || slot >= XV5080_SIMM_SLOTS)
		return "no such SIMM slot";
	if (mb != 0 && mb != 16 && mb != 32 && mb != 64)
		return "a SIMM is 16, 32 or 64 MB";
	if (mb == b->simm_mb[slot])
		return NULL;
	uint16_t *cells = NULL;
	if (mb)
	{
		cells = calloc((size_t)mb << 19, sizeof(uint16_t));
		if (!cells)
			return "out of memory for the SIMM";
	}
	free(b->simm[slot]);
	b->simm[slot] = cells;
	b->simm_mb[slot] = (uint8_t)mb;
	simm_map(b, slot);
	return NULL;
}

unsigned xv5080_simm(const xv5080_t *b, int slot)
{
	return slot >= 0 && slot < XV5080_SIMM_SLOTS ? b->simm_mb[slot] : 0;
}

#define SIMM_PAGE_CELLS 2048u

static bool simm_page_clear(const uint16_t *page)
{
	for (uint32_t n = 0; n < SIMM_PAGE_CELLS; n++)
		if (page[n])
			return false;
	return true;
}

static void simm_put(state_writer_t *w, void *user)
{
	xv5080_t *b = user;
	for (int slot = 0; slot < XV5080_SIMM_SLOTS; slot++)
	{
		put8(w, b->simm_mb[slot]);
		const uint32_t pages = ((uint32_t)b->simm_mb[slot] << 19) / SIMM_PAGE_CELLS;
		uint32_t used = 0;
		for (uint32_t p = 0; p < pages; p++)
			used += !simm_page_clear(b->simm[slot] + (size_t)p * SIMM_PAGE_CELLS);
		put32(w, used);
		for (uint32_t p = 0; p < pages; p++)
		{
			const uint16_t *page = b->simm[slot] + (size_t)p * SIMM_PAGE_CELLS;
			if (simm_page_clear(page))
				continue;
			put32(w, p);
			for (uint32_t n = 0; n < SIMM_PAGE_CELLS; n++)
				put16(w, page[n]);
		}
	}
}

static void simm_get(state_reader_t *r, void *user)
{
	xv5080_t *b = user;
	for (int slot = 0; slot < XV5080_SIMM_SLOTS && r->ok; slot++)
	{
		const unsigned mb = get8(r);
		if (xv5080_set_simm(b, slot, mb))
		{
			r->ok = false;
			return;
		}
		const uint32_t pages = ((uint32_t)mb << 19) / SIMM_PAGE_CELLS;
		if (mb)
			memset(b->simm[slot], 0, ((size_t)mb << 19) * sizeof(uint16_t));
		const uint32_t used = get32(r);
		for (uint32_t n = 0; n < used && r->ok; n++)
		{
			const uint32_t p = get32(r);
			if (p >= pages)
			{
				r->ok = false;
				return;
			}
			uint16_t *page = b->simm[slot] + (size_t)p * SIMM_PAGE_CELLS;
			for (uint32_t c = 0; c < SIMM_PAGE_CELLS; c++)
				page[c] = get16(r);
		}
	}
}

/* ---------------------------------------------------------------- the SCSI units */

const char *xv5080_set_scsi(xv5080_t *b, int id, bool present, scsi_kind_t kind, const media_t *media)
{
	if (id < 0 || id >= XV5080_SCSI_UNITS)
		return "a SCSI unit's ID is 0 to 6";
	scsi_target_t *t = &b->scsi[id];
	if (!present)
	{
		esp53c9x_attach(&b->esp, (unsigned)id, NULL);
		b->scsi_present[id] = false;
		scsi_target_init(t, kind);
		return NULL;
	}
	const bool fresh = !b->scsi_present[id] || t->kind != kind;
	if (fresh)
	{
		esp53c9x_attach(&b->esp, (unsigned)id, NULL);
		scsi_target_init(t, kind);
		scsi_target_set_speed(t, XV5080_CD_SPEED);
	}
	const char *why = scsi_target_insert(t, media, !fresh);
	if (why)
		return why;
	b->scsi_present[id] = true;
	esp53c9x_attach(&b->esp, (unsigned)id, t);
	return NULL;
}

bool xv5080_has_scsi(const xv5080_t *b, int id)
{
	return id >= 0 && id < XV5080_SCSI_UNITS && b->scsi_present[id];
}

void xv5080_set_cd_speed(xv5080_t *b, int id, unsigned speed)
{
	if (id >= 0 && id < XV5080_SCSI_UNITS)
		scsi_target_set_speed(&b->scsi[id], speed);
}

/* ---------------------------------------------------------------- the M38881 window */

static uint8_t ipc_read(const xv5080_t *b, uint32_t offset)
{
	if (b->ipc_ram)
		return b->ipc[offset];
	if (offset == 0xfd)
		return b->ipc[offset] | 0x80;
	return b->ipc[offset];
}

static void ipc_write(xv5080_t *b, uint32_t offset, uint8_t data)
{
	b->ipc[offset] = data;
	if (b->ipc_ram)
		return;
	if (offset >= 0xd8 && offset <= 0xdb)
		memset(&b->ipc[0xdc], 0, 4);
	else if (offset >= 0xc0 && offset < 0xd8 && !(offset & 1))
		b->ipc[offset + 1] = data;
}

static void ipc_reset(xv5080_t *b)
{
	memset(b->ipc, 0, sizeof(b->ipc));
	if (!b->ipc_ram)
		for (int port = 0; port < 12; port++)
			b->ipc[0xc0 + 2 * port] = b->ipc[0xc1 + 2 * port] = 96;
}

void xv5080_set_mame_compat(xv5080_t *b, bool on)
{
	b->ipc_ram = on;
	esp53c9x_set_fast_selection_timeout(&b->esp, on);
}

/* ---------------------------------------------------------------- the gate array */

static void ga_write(xv5080_t *b, uint32_t reg, uint8_t data)
{
	b->ga.regs[reg] = data;
	if (reg == GA_CLOCK)
		xv_set_clock(&b->chip[0], (data & 1) ? XV5080_CLOCK_48K : XV5080_CLOCK_44K);
}

static void ga_frame(xv5080_t *b, uint32_t rate)
{
	xv_ga_t *ga = &b->ga;
	ga->scan_phase += XV5080_SCAN_HZ;
	if (ga->scan_phase >= rate)
	{
		ga->scan_phase -= rate;
		xv_ga_scan(ga, &b->cpu);
	}
	ga->tick_frames += XV5080_TICK_HZ;
	if (ga->tick_frames >= rate)
	{
		ga->tick_frames -= rate;
		xv_ga_raise(ga, &b->cpu, XV_GA_SOURCE_TICK);
	}
}

/* ---------------------------------------------------------------- the chips' wiring */

static void chip0_irq(void *user, bool state)
{
	xv5080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ1, state);
}

static void chip1_irq(void *user, bool state)
{
	xv5080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ2, state);
}

static void esp_irq(void *user, bool state)
{
	xv5080_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ3, state);
}

static void esp_drq(void *user, bool state)
{
	xv5080_t *b = user;
	b->scsi_drq = state;
	sh2_set_dreq(&b->cpu, XV5080_SCSI_DMA, state);
}

static void esp_sync(xv5080_t *b)
{
	const uint64_t now = b->cpu.cycles;
	b->esp_acc += (now - b->esp_mark) * XV5080_ESP_CLOCK;
	b->esp_mark = now;
	const uint64_t clocks = b->esp_acc / XV5080_SH2_CLOCK;
	b->esp_acc -= clocks * XV5080_SH2_CLOCK;
	esp53c9x_advance(&b->esp, clocks);
}

static void esp_dack(xv5080_t *b)
{
	if (b->scsi_drq)
	{
		sh2_set_dreq(&b->cpu, XV5080_SCSI_DMA, false);
		sh2_set_dreq(&b->cpu, XV5080_SCSI_DMA, true);
	}
}

static uint8_t esp_dma_take(xv5080_t *b)
{
	esp_sync(b);
	const uint8_t data = esp53c9x_dma_read(&b->esp);
	esp_dack(b);
	return data;
}

static void esp_dma_give(xv5080_t *b, uint8_t data)
{
	esp_sync(b);
	esp53c9x_dma_write(&b->esp, data);
	esp_dack(b);
}

/* ---------------------------------------------------------------- the memory card */

static uint8_t card_read(xv5080_t *b)
{
	const uint8_t lines = b->ga.regs[GA_CARD];
	if (lines & CARD_NOT_CE)
		return 0xff;
	return smartmedia_read(&b->card, (lines & CARD_NOT_WP) != 0);
}

static void card_write(xv5080_t *b, uint8_t data)
{
	const uint8_t lines = b->ga.regs[GA_CARD];
	if (lines & CARD_NOT_CE)
		return;
	if (lines & CARD_CLE)
		smartmedia_command(&b->card, data, (lines & CARD_NOT_WP) != 0);
	else if (lines & CARD_ALE)
		smartmedia_address(&b->card, data);
	else
		smartmedia_write(&b->card, data);
}

/* ---------------------------------------------------------------- the SH-2's bus */

enum { DEV_NONE, DEV_RAM, DEV_XV0, DEV_XV1, DEV_DMA, DEV_IPC, DEV_SED, DEV_CARD, DEV_ESP, DEV_GA, DEV_SRAM };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address >= 0x00800000 && address < 0x00c00000)
	{
		*offset = address & (XV5080_SRAM_SIZE - 1);
		return DEV_SRAM;
	}
	if (address >= 0x00200000 && address < 0x00280000)
	{
		*offset = address & 0x1ff;
		return DEV_XV0;
	}
	if (address >= 0x00280000 && address < 0x00300000)
	{
		*offset = address & 0x1ff;
		return DEV_XV1;
	}
	if (address >= XV5080_WINDOW_BASE && address < XV5080_WINDOW_BASE + XV5080_WINDOW_SIZE)
	{
		if (address == 0x00500000)
			return DEV_DMA;
		if (address >= 0x00540000 && address < 0x00540100)
		{
			*offset = address & 0xff;
			return DEV_IPC;
		}
		if (address == 0x005c0000 || address == 0x005c0001)
		{
			*offset = address & 1;
			return DEV_SED;
		}
		if (address == 0x00640000)
			return DEV_CARD;
		if (address >= 0x00680000 && address < 0x00680010)
		{
			*offset = address & 15;
			return DEV_ESP;
		}
		if (address >= 0x006c0000 && address < 0x006c1000)
		{
			*offset = address & 0xff;
			return DEV_GA;
		}
		*offset = address - XV5080_WINDOW_BASE;
		return DEV_RAM;
	}
	return DEV_NONE;
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	xv5080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return b->sram[offset];
	case DEV_RAM:  return b->window[offset];
	case DEV_XV0:  return xv_read(&b->chip[0], offset);
	case DEV_XV1:  return xv_read(&b->chip[1], offset);
	case DEV_DMA:  return esp_dma_take(b);
	case DEV_IPC:  return ipc_read(b, offset);
	case DEV_SED:  return offset ? sed1335_status(&b->sed) : sed1335_data_read(&b->sed);
	case DEV_CARD: return card_read(b);
	case DEV_ESP:  esp_sync(b); return esp53c9x_read(&b->esp, offset);
	case DEV_GA:   return xv_ga_read(&b->ga, &b->cpu, offset, 1);
	default:       return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	xv5080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return (uint16_t)((b->sram[offset] << 8) | b->sram[offset + 1]);
	case DEV_RAM:
		if (offset + 1 < XV5080_WINDOW_SIZE)
			return (uint16_t)((b->window[offset] << 8) | b->window[offset + 1]);
		return 0;
	case DEV_NONE: return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (uint16_t)((hi << 8) | bus_read8(user, address + 1));
	}
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	xv5080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data;
		sh2_jit_written(&b->cpu, 0x00800000 + offset, 1);
		break;
	case DEV_RAM:  b->window[offset] = data; break;
	case DEV_XV0:  xv_write(&b->chip[0], offset, data); break;
	case DEV_XV1:  xv_write(&b->chip[1], offset, data); break;
	case DEV_DMA:  esp_dma_give(b, data); break;
	case DEV_IPC:  ipc_write(b, offset, data); break;
	case DEV_SED:
		if (offset)
			sed1335_command(&b->sed, data);
		else
			sed1335_data_write(&b->sed, data);
		b->display_rearm = true;
		break;
	case DEV_ESP:  esp_sync(b); esp53c9x_write(&b->esp, offset, data); break;
	case DEV_CARD: card_write(b, data); break;
	case DEV_GA:   ga_write(b, offset, data); break;
	default:       break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	xv5080_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = (uint8_t)(data >> 8);
		b->sram[offset + 1] = (uint8_t)data;
		sh2_jit_written(&b->cpu, 0x00800000 + offset, 2);
		break;
	case DEV_RAM:
		if (offset + 1 < XV5080_WINDOW_SIZE)
		{
			b->window[offset] = (uint8_t)(data >> 8);
			b->window[offset + 1] = (uint8_t)data;
		}
		break;
	case DEV_NONE: break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
		break;
	}
}

static uint16_t bus_read_port(void *user, int port)
{
	const xv5080_t *b = user;
	if (port != SH2_PORT_E)
		return 0xffff;
	uint16_t data = PE_DEFAULT;
	if (smartmedia_present(&b->card) && b->cpu.cycles >= b->card_back)
		data |= b->card.protected_ ? PE_CARD_IN : PE_CARD_IN | PE_CARD_WRITABLE;
	return data;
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
	xv5080_t *b = user;
	if (channel == SH2_SCI0 && b->midi_out)
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the firmware's mistakes mended */

/* SCEMU_FIX_XFER_MASKED: the on-chip ROM's word read (0x1A786) gives the interrupts back between its transfer request
 * and the FIFO reads, and its word write (0x1A89E) between the FIFO pushes and the request.  A task that takes the
 * processor there and moves words through the same tone generator, as the voices' sample header lookup does through
 * tone generator 0 with no lock, leaves its own words in the FIFO: the lookup of a sample memory block reads a
 * sample's name as a block header and follows it into the wave space, holding the parameters' lock, and a write can
 * leave a note's words in the sample memory.  Mended, the
 * level is left at 7 from the request through the reads, and from the pushes through the request. */
#define XFER_READ_RESTORE 0x1a7e8u
#define XFER_WRITE_RESTORE 0x1a8fcu

uint32_t xv5080_fixes_known(const uint8_t *boot_rom)
{
	uint32_t known = 0;
	if (boot_rom[XFER_READ_RESTORE] == 0x40 && boot_rom[XFER_READ_RESTORE + 1] == 0x0e && boot_rom[XFER_READ_RESTORE - 2] == 0x20
	    && boot_rom[XFER_READ_RESTORE - 1] == 0x3b && boot_rom[XFER_READ_RESTORE + 0x22] == 0x40 && boot_rom[XFER_READ_RESTORE + 0x23] == 0x0e
	    && boot_rom[XFER_WRITE_RESTORE] == 0x40 && boot_rom[XFER_WRITE_RESTORE + 1] == 0x0e && boot_rom[XFER_WRITE_RESTORE + 0x0a] == 0x40
	    && boot_rom[XFER_WRITE_RESTORE + 0x0b] == 0x0e)
		known |= SCEMU_FIX_XFER_MASKED;
	return known;
}

static void apply_fixes(xv5080_t *b, uint32_t wanted)
{
	b->fixes = wanted & xv5080_fixes_known(b->boot_rom);
	if (b->fixes & SCEMU_FIX_XFER_MASKED)
	{
		b->boot_rom[XFER_READ_RESTORE] = 0x00;
		b->boot_rom[XFER_READ_RESTORE + 1] = 0x09;
		b->boot_rom[XFER_WRITE_RESTORE] = 0x00;
		b->boot_rom[XFER_WRITE_RESTORE + 1] = 0x09;
	}
}

/* ---------------------------------------------------------------- lifetime */

bool xv5080_init(xv5080_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &xv_out_circuits[XV_OUT_XV5080], &b->analog_model);
	midi_queue_init(&b->midi, XV5080_MIDI_PORTS, XV5080_DEFAULT_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_XV, roms, &owned);
	if (!wave)
		return false;
	id = wave_hash_add(id, wave, XV5080_WAVE_ROM_SIZE);
	b->base_id = id;
	b->rom_id = id;

	b->boot_rom = scemu_copy(roms->boot_rom, XV5080_BOOT_ROM_SIZE);
	b->program_rom = scemu_copy(roms->program_rom, XV5080_PROGRAM_ROM_SIZE);
	b->wave_cells = malloc((size_t)XV5080_WAVE_ROM_SIZE);
	b->window = calloc(1, XV5080_WINDOW_SIZE);
	b->dram = calloc(1, XV5080_DRAM_SIZE);
	b->sram = calloc(1, XV5080_SRAM_SIZE);
	if (b->wave_cells)
		for (size_t n = 0; n < XV5080_WAVE_ROM_SIZE / 2; n++)
			b->wave_cells[n] = (uint16_t)(wave[2 * n] | (wave[2 * n + 1] << 8));
	free(owned);
	if (!b->boot_rom || !b->program_rom || !b->wave_cells || !b->window || !b->dram || !b->sram)
		return false;
	apply_fixes(b, config->fixes);

	space_init(&b->wave, 16, space_pulled_up, b);
	if (!space_map_memory(&b->wave, 0, 0x2000000, b->wave_cells, XV5080_WAVE_ROM_SIZE / 2, false))
		return false;
	for (int n = 0; n < XV5080_SRJV80_SLOTS; n++)
		b->srjv80[n].first = SRJV80_FIRST[n];
	for (int n = 0; n < XV5080_SRX_SLOTS; n++)
		b->srx[n].first = SRX_FIRST[n];

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		bus_read_port, NULL, bus_read_adc, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_set_model(&b->cpu, SH2_MODEL_SH7042A);
	const sh2_bus_ext_t ext = { bus_read_port32, NULL, NULL, NULL, NULL, NULL };
	sh2_set_bus_ext(&b->cpu, &ext);
	sh2_map(&b->cpu, 0x00000000, XV5080_BOOT_ROM_SIZE, b->boot_rom, false);
	sh2_map(&b->cpu, 0x00800000, XV5080_SRAM_SIZE, b->sram, true);
	sh2_map(&b->cpu, 0x00d00000, XV5080_PROGRAM_ROM_SIZE, b->program_rom, false);
	sh2_map(&b->cpu, 0x01000000, XV5080_DRAM_SIZE, b->dram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	xv_link_t link0 = { chip0_irq, NULL, NULL, NULL, b };
	xv_link_t link1 = { chip1_irq, NULL, NULL, NULL, b };
	if (!xv_init(&b->chip[0], &link0, &b->jit, &b->wave.bus, XV5080_CLOCK_44K) || !xv_init(&b->chip[1], &link1, &b->jit, &b->wave.bus, XV5080_CLOCK_44K))
		return false;
	xv_set_link(&b->chip[0], &b->chip[1]);
	sed1335_init(&b->sed);
	esp53c9x_init(&b->esp, XV5080_ESP_CLOCK, esp_irq, b);
	esp53c9x_set_drq(&b->esp, esp_drq);
	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
		scsi_target_init(&b->scsi[id], SCSI_DISK);
	return true;
}

void xv5080_release(xv5080_t *b)
{
	sh2_jit_detach(&b->cpu);
	xv_release(&b->chip[1]);
	xv_release(&b->chip[0]);
	for (int n = 0; n < XV5080_SRJV80_SLOTS; n++)
		free(b->srjv80[n].image);
	for (int n = 0; n < XV5080_SRX_SLOTS; n++)
		free(b->srx[n].image);
	smartmedia_release(&b->card);
	for (int slot = 0; slot < XV5080_SIMM_SLOTS; slot++)
	{
		free(b->simm[slot]);
		b->simm[slot] = NULL;
		b->simm_mb[slot] = 0;
	}
	free(b->sram);
	free(b->dram);
	free(b->window);
	free(b->wave_cells);
	free(b->program_rom);
	free(b->boot_rom);
	memset(b->srjv80, 0, sizeof(b->srjv80));
	memset(b->srx, 0, sizeof(b->srx));
	b->sram = b->dram = b->window = b->program_rom = b->boot_rom = NULL;
	b->wave_cells = NULL;
}

void xv5080_reset(xv5080_t *b)
{
	analog_stage_reset(&b->analog);
	b->cpu_overshoot = 0;
	b->cycle_acc = 0;
	b->esp_acc = 0;
	b->display_cycles = XV5080_DISPLAY_REQUEST_CYCLES;
	b->display_probe = false;
	b->display_rearm = false;
	b->damaged = false;
	b->frame = 0;
	b->stable_since = 0;
	midi_queue_reset(&b->midi);
	ipc_reset(b);
	smartmedia_reset(&b->card);
	b->card_back = 0;
	xv_set_clock(&b->chip[0], XV5080_CLOCK_44K);
	xv_reset(&b->chip[0]);
	xv_reset(&b->chip[1]);
	sed1335_reset(&b->sed);
	b->sed_seen = b->sed.generation;
	esp53c9x_reset(&b->esp);
	b->scsi_drq = false;
	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
		scsi_target_reset(&b->scsi[id]);
	xv_ga_reset(&b->ga);
	sh2_reset(&b->cpu);
	b->esp_mark = b->cpu.cycles;
}

/* ---------------------------------------------------------------- the frame */

static bool text_has(const xv5080_t *b, const char *text)
{
	const size_t length = strlen(text);
	const unsigned rows = ((unsigned)b->sed.lf + 1) / b->sed.fy;
	const unsigned columns = (unsigned)b->sed.cr + 1;
	for (unsigned row = 0; row < rows; row++)
	{
		const unsigned address = b->sed.sad[0] + row * b->sed.ap;
		for (unsigned column = 0; column + length <= columns; column++)
		{
			size_t n = 0;
			while (n < length && b->sed.memory[(address + column + n) & (SED1335_MEMORY_SIZE - 1)] == (uint8_t)text[n])
				n++;
			if (n == length)
				return true;
		}
	}
	return false;
}

static bool midi_take(void *user, int port, uint8_t byte)
{
	xv5080_t *b = user;
	const int channel = port == 1 ? SH2_SCI1 : SH2_SCI0;
	if (b->cpu.sci[channel].rx_pending)
		return false;
	sh2_sci_rx(&b->cpu, channel, byte);
	return true;
}

void xv5080_run_frame(xv5080_t *b)
{
	const uint32_t rate = xv_sample_rate(&b->chip[0]);
	midi_queue_set_rate(&b->midi, rate);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);

	b->cycle_acc += XV5080_SH2_CLOCK;
	const uint64_t cycles = b->cycle_acc / rate;
	b->cycle_acc -= cycles * rate;
	const int64_t target = (int64_t)cycles - b->cpu_overshoot;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		if (slice > b->display_cycles)
			slice = b->display_cycles;
		if (b->display_probe && slice > XV5080_DISPLAY_PROBE_CYCLES)
			slice = XV5080_DISPLAY_PROBE_CYCLES;
		b->display_probe = false;
		const uint64_t event = esp53c9x_next_event(&b->esp);
		if (event != UINT64_MAX)
		{
			uint64_t need = (event * XV5080_SH2_CLOCK + XV5080_ESP_CLOCK - 1) / XV5080_ESP_CLOCK;
			if (need < XV5080_ESP_SLICE_CYCLES)
				need = XV5080_ESP_SLICE_CYCLES;
			if ((uint64_t)slice > need)
				slice = (int64_t)need;
		}
		const int taken = sh2_run(&b->cpu, (int)slice);
		esp_sync(b);
		ran += taken;
		if (b->display_rearm)
		{
			b->display_rearm = false;
			b->display_cycles = XV5080_DISPLAY_TAKEN_CYCLES;
		}
		else if ((int64_t)b->display_cycles <= taken)
		{
			sh2_set_dreq(&b->cpu, 1, true);
			sh2_set_dreq(&b->cpu, 1, false);
			b->display_cycles = XV5080_DISPLAY_REQUEST_CYCLES;
			b->display_probe = true;
		}
		else
			b->display_cycles -= (uint32_t)taken;
	}
	b->cpu_overshoot = ran > target ? (uint32_t)(ran - target) : 0;

	ga_frame(b, rate);
	xv_run_frame(&b->chip[0]);

	if (b->sed.generation != b->sed_seen)
	{
		b->sed_seen = b->sed.generation;
		b->stable_since = b->frame;
		if (text_has(b, "Memory Damaged"))
			b->damaged = true;
	}
	if (b->analog.on)
	{
		int32_t words[8];
		for (int n = 0; n < 8; n++)
			words[n] = xv_output(&b->chip[0], n);
		analog_stage_run(&b->analog, words, xv_sample_rate(&b->chip[0]));
	}
	b->frame++;
}

bool xv5080_idle(const xv5080_t *b)
{
	return b->sed.display_on && b->frame - b->stable_since >= (uint64_t)xv_sample_rate(&b->chip[0]) * XV5080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t KEYS[] =
{
	{ SCEMU_BUTTON_EXP, 0x00 }, { SCEMU_BUTTON_PRESET, 0x01 }, { SCEMU_BUTTON_CARD, 0x02 }, { SCEMU_BUTTON_USER, 0x03 },
	{ SCEMU_BUTTON_GM, 0x04 }, { SCEMU_BUTTON_RHYTHM, 0x05 }, { SCEMU_BUTTON_PATCH, 0x06 }, { SCEMU_BUTTON_PERFORM, 0x07 },
	{ SCEMU_BUTTON_PART_8, 0x08 }, { SCEMU_BUTTON_PART_7, 0x09 }, { SCEMU_BUTTON_PART_6, 0x0a }, { SCEMU_BUTTON_PART_5, 0x0b },
	{ SCEMU_BUTTON_PART_4, 0x0c }, { SCEMU_BUTTON_PART_3, 0x0d }, { SCEMU_BUTTON_PART_2, 0x0e }, { SCEMU_BUTTON_PART_1, 0x0f },
	{ SCEMU_BUTTON_PART_16, 0x10 }, { SCEMU_BUTTON_PART_15, 0x11 }, { SCEMU_BUTTON_PART_14, 0x12 }, { SCEMU_BUTTON_PART_13, 0x13 },
	{ SCEMU_BUTTON_PART_12, 0x14 }, { SCEMU_BUTTON_PART_11, 0x15 }, { SCEMU_BUTTON_PART_10, 0x16 }, { SCEMU_BUTTON_PART_9, 0x17 },
	{ SCEMU_BUTTON_PART_SELECT, 0x18 }, { SCEMU_BUTTON_MIDI_MESSAGE, 0x19 }, { SCEMU_BUTTON_DEC, 0x1a },
	{ SCEMU_BUTTON_CURSOR_UP, 0x1b }, { SCEMU_BUTTON_CURSOR_RIGHT, 0x1c }, { SCEMU_BUTTON_INC, 0x1d },
	{ SCEMU_BUTTON_PATCH_FINDER, 0x1f }, { SCEMU_BUTTON_CURSOR_LEFT, 0x22 }, { SCEMU_BUTTON_CURSOR_DOWN, 0x23 },
	{ SCEMU_BUTTON_EFFECTS, 0x24 }, { SCEMU_BUTTON_EFFECTS_ON_OFF, 0x24 }, { SCEMU_BUTTON_DISK, 0x25 },
	{ SCEMU_BUTTON_UNDO, 0x26 }, { SCEMU_BUTTON_SHIFT, 0x27 }, { SCEMU_BUTTON_EXIT, 0x28 },
	{ SCEMU_BUTTON_F6, 0x29 }, { SCEMU_BUTTON_F5, 0x2a }, { SCEMU_BUTTON_F4, 0x2b }, { SCEMU_BUTTON_F3, 0x2c },
	{ SCEMU_BUTTON_F2, 0x2d }, { SCEMU_BUTTON_F1, 0x2e }, { SCEMU_BUTTON_SYSTEM, 0x2f }, { SCEMU_BUTTON_UTILITY, 0x2f },
};

void xv5080_button(xv5080_t *b, scemu_button_t button, bool down)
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

void xv5080_dial(xv5080_t *b, int steps)
{
	b->ga.dial += steps;
}

uint32_t xv5080_leds(const xv5080_t *b)
{
	return xv_ga_leds(&b->ga);
}

/* ---------------------------------------------------------------- factory initialization from the panel */

static void run_seconds(xv5080_t *b, double seconds)
{
	const uint64_t end = b->frame + (uint64_t)(seconds * xv_sample_rate(&b->chip[0]));
	while (b->frame < end)
		xv5080_run_frame(b);
}

static bool tap(xv5080_t *b, scemu_button_t button)
{
	const uint32_t seen = b->sed.generation;
	xv5080_button(b, button, true);
	run_seconds(b, 0.2);
	xv5080_button(b, button, false);
	run_seconds(b, 1.0);
	return b->sed.generation != seen;
}

bool xv5080_factory_reset(xv5080_t *b)
{
	static const scemu_button_t SEQUENCE[] =
	{
		SCEMU_BUTTON_UTILITY, SCEMU_BUTTON_UTILITY, SCEMU_BUTTON_F6, SCEMU_BUTTON_F6, SCEMU_BUTTON_F1,
		SCEMU_BUTTON_F6, SCEMU_BUTTON_DEC, SCEMU_BUTTON_F6
	};
	for (size_t n = 0; n < sizeof(SEQUENCE) / sizeof(SEQUENCE[0]); n++)
		if (!tap(b, SEQUENCE[n]))
			return false;
	xv5080_button(b, SCEMU_BUTTON_F6, true);
	run_seconds(b, 0.2);
	xv5080_button(b, SCEMU_BUTTON_F6, false);
	const uint64_t rate = xv_sample_rate(&b->chip[0]);
	const uint64_t limit = b->frame + 60 * rate;
	const uint64_t earliest = b->frame + 6 * rate;
	do
		xv5080_run_frame(b);
	while (!(xv5080_idle(b) && b->frame >= earliest) && b->frame < limit);
	if (b->frame >= limit)
		return false;
	b->damaged = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return xv5080_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return xv5080_init(b, roms, config); }
static void ops_release(void *b) { xv5080_release(b); }
static void ops_reset(void *b) { xv5080_reset(b); }
static void ops_run_frame(void *b) { xv5080_run_frame(b); }
static bool ops_idle(const void *b) { return xv5080_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const xv5080_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const xv5080_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xv_sample_rate(&((const xv5080_t *)b)->chip[0]); }
static int ops_output_count(const void *b) { (void)b; return XV5080_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const xv5080_t *b = board;
	return b->analog.on ? b->analog.out[pair * 2 + channel] : xv_output(&b->chip[0], pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((xv5080_t *)b)->analog; }

static const char *ops_set_board(void *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	return xv5080_set_board(b, kind, slot, image, size);
}

static bool ops_has_board(const void *b, scemu_slot_kind_t kind, int slot) { return xv5080_has_board(b, kind, slot); }

/* a card put in where one was: out for a second first, so the firmware mounts the new one */
static const char *card_insert(xv5080_t *b, const media_t *media, const void *image, size_t size, bool write_protected)
{
	const bool was = smartmedia_present(&b->card);
	const char *why = media ? smartmedia_insert(&b->card, media, write_protected) : smartmedia_insert_copy(&b->card, image, size, write_protected);
	if (!why && was)
		b->card_back = b->cpu.cycles + XV5080_SH2_CLOCK;
	return why;
}

static const char *ops_set_data_card(void *board, const void *image, size_t size, bool write_protected)
{
	return card_insert(board, NULL, image, size, write_protected);
}

static void ops_set_data_card_protect(void *board, bool write_protected)
{
	xv5080_t *b = board;
	b->card.protected_ = smartmedia_present(&b->card) && (write_protected || !media_writable(&b->card.media));
}

static bool ops_has_data_card(const void *b) { return smartmedia_present(&((const xv5080_t *)b)->card); }
static bool ops_data_card_protected(const void *b) { return ((const xv5080_t *)b)->card.protected_; }

static uint32_t ops_data_card_writes(const void *b) { return ((const xv5080_t *)b)->card.writes; }

static size_t ops_data_card_get(const void *board, void *buffer, size_t size)
{
	return smartmedia_get(&((const xv5080_t *)board)->card, buffer, size);
}

static midi_queue_t *ops_midi(void *b) { return &((xv5080_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	xv5080_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { xv5080_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return xv5080_leds(b); }

static const scemu_lcd_t *ops_lcd(void *board)
{
	xv5080_t *b = board;
	memset(&b->lcd_view, 0, sizeof(b->lcd_view));
	memset(b->lcd_view.ddram, ' ', sizeof(b->lcd_view.ddram));
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { (void)board; }

static bool ops_bitmap(void *board, uint8_t *frame)
{
	xv5080_t *b = board;
	sed1335_render(&b->sed, frame, XV5080_SCREEN_WIDTH, XV5080_SCREEN_HEIGHT);
	return true;
}

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	(void)board;
	*width = XV5080_SCREEN_WIDTH;
	*height = XV5080_SCREEN_HEIGHT;
}

static uint32_t ops_bitmap_generation(const void *board) { return ((const xv5080_t *)board)->sed.generation; }
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }
static void ops_dial(void *b, int steps) { xv5080_dial(b, steps); }
static uint32_t ops_fixes_known(const void *rom, size_t size) { (void)rom; (void)size; return SCEMU_FIX_XFER_MASKED; }
static uint32_t ops_fixes(const void *b) { return ((const xv5080_t *)b)->fixes; }
static bool ops_memory_damaged(const void *b) { return ((const xv5080_t *)b)->damaged; }
static bool ops_factory_reset(void *b) { return xv5080_factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return XV5080_SRAM_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const xv5080_t *b = board;
	if (size < XV5080_SRAM_SIZE)
		return 0;
	memcpy(buffer, b->sram, XV5080_SRAM_SIZE);
	return XV5080_SRAM_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	xv5080_t *b = board;
	if (size != XV5080_SRAM_SIZE)
		return false;
	memcpy(b->sram, buffer, XV5080_SRAM_SIZE);
	sh2_jit_written(&b->cpu, 0x00800000, XV5080_SRAM_SIZE);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	xv5080_t *b = user;
	sh2_jit_flush(&b->cpu);
	xv_set_clock(&b->chip[0], (b->ga.regs[GA_CLOCK] & 1) ? XV5080_CLOCK_48K : XV5080_CLOCK_44K);
	b->sed_seen = b->sed.generation;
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
	xv5080_t *b = user;
	b->card_back = b->cpu.cycles + XV5080_SH2_CLOCK;
}

void xv5080_state_register(xv5080_t *b, state_registry_t *reg)
{
	state_flags(reg, (b->ipc_ram ? 1u : 0u) | (b->esp.fast_selection_timeout ? 2u : 0u));

	state_chunk(reg, "BRD5");
	state_var(reg, 1, b->cpu_overshoot);
	state_var(reg, 2, b->cycle_acc);
	state_var(reg, 3, b->esp_acc);
	state_var(reg, 4, b->esp_mark);
	state_bool(reg, 5, b->scsi_drq);
	state_var(reg, 6, b->display_cycles);
	state_bool(reg, 7, b->display_probe);
	state_bool(reg, 8, b->display_rearm);
	state_bool(reg, 9, b->damaged);
	state_var(reg, 10, b->frame);
	state_var(reg, 11, b->stable_since);
	state_array(reg, 12, b->ipc);

	state_chunk(reg, "SH2 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "WIN ");
	state_block(reg, 1, b->window, XV5080_WINDOW_SIZE);

	state_chunk(reg, "DRAM");
	state_block(reg, 1, b->dram, XV5080_DRAM_SIZE);

	state_chunk(reg, "SRAM");
	state_block(reg, 1, b->sram, XV5080_SRAM_SIZE);

	state_chunk(reg, "XV1 ");
	xv_state(&b->chip[0], reg);

	state_chunk(reg, "XV2 ");
	xv_state(&b->chip[1], reg);

	state_chunk(reg, "GA5 ");
	xv_ga_state(&b->ga, reg);

	state_chunk(reg, "SED ");
	sed1335_state(&b->sed, reg);

	state_chunk(reg, "ESP ");
	esp53c9x_state(&b->esp, reg);

	state_chunk(reg, "SMC ");
	smartmedia_state(&b->card, reg);

	state_chunk(reg, "CARD");
	state_custom(reg, 1, card_back_put, card_back_get, b);

	state_chunk(reg, "SIMM");
	state_custom(reg, 1, simm_put, simm_get, b);

	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
	{
		state_chunk_n(reg, "SCS", id);
		scsi_target_state(&b->scsi[id], reg);
	}

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { xv5080_state_register(board, reg); }
static const char *ops_set_simm(void *b, int slot, unsigned mb) { return xv5080_set_simm(b, slot, mb); }
static unsigned ops_simm(const void *b, int slot) { return xv5080_simm(b, slot); }
static void ops_set_cd_speed(void *b, int id, unsigned speed) { xv5080_set_cd_speed(b, id, speed); }

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	if (drive == SCEMU_DRIVE_CARD)
		return card_insert(board, kind == SCEMU_MEDIUM_NONE ? NULL : media, NULL, 0, false);
	if (kind == SCEMU_MEDIUM_NONE)
		return xv5080_set_scsi(board, drive, false, SCSI_DISK, NULL);
	return xv5080_set_scsi(board, drive, true, kind == SCEMU_MEDIUM_CDROM ? SCSI_CDROM : SCSI_DISK, media);
}

static scsi_target_t *ops_cd_drive(void *board, int drive)
{
	xv5080_t *b = board;
	return drive < XV5080_SCSI_UNITS && b->scsi_present[drive] && b->scsi[drive].kind == SCSI_CDROM ? &b->scsi[drive] : NULL;
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	const xv5080_t *b = board;
	if (drive == SCEMU_DRIVE_CARD)
		return smartmedia_present(&b->card) ? SCEMU_MEDIUM_SMARTMEDIA : SCEMU_MEDIUM_NONE;
	if (!xv5080_has_scsi(b, drive))
		return SCEMU_MEDIUM_NONE;
	return b->scsi[drive].kind == SCSI_CDROM ? SCEMU_MEDIUM_CDROM : SCEMU_MEDIUM_DISK;
}

/* the wave space a cell an address, as MAME's Lua reads its 16-bit space: a cell low byte first, or its low byte */
static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	xv5080_t *b = board;
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&b->cpu, address, buffer, count);
		return;
	}
	space_peek(&b->wave, address, buffer, count, width);
}

const scemu_board_ops_t xv5080_board_ops =
{
	ops_validate_roms, ops_init, ops_release, ops_reset, ops_run_frame, ops_idle, ops_frame, ops_rom_id, ops_sample_rate,
	ops_output_count, ops_output, ops_set_board, ops_has_board,
	ops_set_data_card, ops_set_data_card_protect, ops_has_data_card, ops_data_card_protected, ops_data_card_get,
	ops_midi, ops_set_midi_out, ops_button, ops_leds, ops_lcd, ops_lcd_ack, ops_bitmap, ops_bitmap_generation, ops_display_kind,
	ops_dial, ops_memory_damaged, ops_factory_reset,
	ops_nvram_size, ops_nvram_get, ops_nvram_set,
	ops_state_register,
	ops_read,
	ops_set_simm, ops_simm, ops_set_medium, ops_medium, ops_set_cd_speed,
	ops_fixes_known, ops_fixes,
	.bitmap_size = ops_bitmap_size,
	.data_card_writes = ops_data_card_writes,
	.cd_drive = ops_cd_drive,
	.analog = ops_analog,
};
