#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "board/xv5080.h"
#include "board/model.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include <new>

namespace scemu::board
{

constexpr uint8_t GA_LP_CLOCK_48K = 0x10;
/* PREVIEW and the encoder's push on the gate array's port 1, active low */
constexpr uint8_t GA_PREVIEW = 0x02;
constexpr uint8_t GA_VALUE = 0x04;

constexpr uint32_t PE_DEFAULT = 0xc100u;
constexpr uint32_t PE_CARD_IN = 0x0040u;
constexpr uint32_t PE_CARD_WRITABLE = 0x0080u;
constexpr uint32_t PE_CARD_READY = 0x0100u;
constexpr int CARD_ALE = 0x01;
constexpr int CARD_NOT_CE = 0x02;
constexpr int CARD_CLE = 0x04;
constexpr int CARD_NOT_WP = 0x08;
constexpr uint32_t SRJV80_SLOT_MAX = 0x800000u;
constexpr uint32_t SRX_SLOT_SIZE = 0x2000000u;
constexpr uint32_t XV_SYSTEM_TX_EDIT = 0x21u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

static const uint32_t SRJV80_FIRST[XV5080_SRJV80_SLOTS] = { 0x02000000, 0x02800000, 0x03000000, 0x03800000 };
static const uint32_t SRX_FIRST[XV5080_SRX_SLOTS] = { 0x04000000, 0x07000000, 0x08000000, 0x0b000000 };

const char *Xv5080::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != XV5080_BOOT_ROM_SIZE)
		return "mask ROM must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != XV5080_PROGRAM_ROM_SIZE)
		return "program flash must be 2 MB";
	return WAVE_SET_XV.check(roms);
}

/* ---------------------------------------------------------------- the wave space */

void Xv5080::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS; n++)
		if (board_present_[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &board_id_[n], sizeof(board_id_[n]));
		}
	rom_id_ = id;
}

static int slot_index(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80)
		return slot >= 0 && slot < XV5080_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < XV5080_SRX_SLOTS ? XV5080_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *Xv5080::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool srx = kind == SCEMU_SLOT_SRX;
	Slot *s = srx ? &srx_[slot] : &srjv80_[slot];
	if (image)
	{
		if (srx ? size != SRX_SLOT_SIZE : (size < 0x200000 || size > SRJV80_SLOT_MAX || (size & 0x7ffff)))
			return srx ? "SRX boards are 32 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	wave.unmap(s->first);
	s->image.reset();
	s->size = 0;
	board_present_[index] = false;
	board_id_[index] = 0;
	if (image)
	{
		s->image.reset(new (std::nothrow) uint8_t[size]);
		if (!s->image)
			return "out of memory";
		wave_descramble(s->image.get(), static_cast<const uint8_t *>(image), size, srx ? WaveWiring::SRX : WaveWiring::SRJV80);
		s->size = size;
		wave_map_board(&wave, s->first, srx ? XV5080_SRX_CELLS : XV5080_SRJV80_CELLS, s->image.get(), size, srx);
		board_present_[index] = true;
		board_id_[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Xv5080::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int index = slot_index(kind, slot);
	return index >= 0 && board_present_[index];
}

/* ---------------------------------------------------------------- the SIMMs */

void Xv5080::simm_map(int slot)
{
	const uint32_t first = XV5080_SIMM_BASE + (uint32_t)slot * XV5080_SIMM_WINDOW;
	wave.unmap(first);
	if (!simm_[slot])
		return;
	wave.map_memory(first, XV5080_SIMM_WINDOW, simm_[slot].get(), (uint32_t)simm_mb_[slot] << 19, true);
}

const char *Xv5080::set_simm(int slot, unsigned mb)
{
	if (slot < 0 || slot >= XV5080_SIMM_SLOTS)
		return "no such SIMM slot";
	if (mb != 0 && mb != 16 && mb != 32 && mb != 64)
		return "a SIMM is 16, 32 or 64 MB";
	if (mb == simm_mb_[slot])
		return nullptr;
	std::unique_ptr<uint16_t[]> cells;
	if (mb)
	{
		cells.reset(new (std::nothrow) uint16_t[(size_t)mb << 19]());
		if (!cells)
			return "out of memory for the SIMM";
	}
	simm_[slot] = std::move(cells);
	simm_mb_[slot] = mb;
	simm_map(slot);
	return nullptr;
}

unsigned Xv5080::simm(int slot) const
{
	return slot >= 0 && slot < XV5080_SIMM_SLOTS ? simm_mb_[slot] : 0;
}

constexpr uint32_t SIMM_PAGE_CELLS = 2048u;

static bool simm_page_clear(const uint16_t *page)
{
	for (uint32_t n = 0; n < SIMM_PAGE_CELLS; n++)
		if (page[n])
			return false;
	return true;
}

void Xv5080::simm_put(StateWriter *w, void *user)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	for (int slot = 0; slot < XV5080_SIMM_SLOTS; slot++)
	{
		w->put8(b->simm_mb_[slot]);
		const uint32_t pages = ((uint32_t)b->simm_mb_[slot] << 19) / SIMM_PAGE_CELLS;
		uint32_t used = 0;
		for (uint32_t p = 0; p < pages; p++)
			used += !simm_page_clear(b->simm_[slot].get() + (size_t)p * SIMM_PAGE_CELLS);
		w->put32(used);
		for (uint32_t p = 0; p < pages; p++)
		{
			const uint16_t *page = b->simm_[slot].get() + (size_t)p * SIMM_PAGE_CELLS;
			if (simm_page_clear(page))
				continue;
			w->put32(p);
			for (uint32_t n = 0; n < SIMM_PAGE_CELLS; n++)
				w->put16(page[n]);
		}
	}
}

void Xv5080::simm_get(StateReader *r, void *user)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	for (int slot = 0; slot < XV5080_SIMM_SLOTS && r->ok; slot++)
	{
		const unsigned mb = r->get8();
		if (b->set_simm(slot, mb))
		{
			r->ok = false;
			return;
		}
		const uint32_t pages = ((uint32_t)mb << 19) / SIMM_PAGE_CELLS;
		if (mb)
			memset(b->simm_[slot].get(), 0, ((size_t)mb << 19) * sizeof(uint16_t));
		const uint32_t used = r->get32();
		for (uint32_t n = 0; n < used && r->ok; n++)
		{
			const uint32_t p = r->get32();
			if (p >= pages)
			{
				r->ok = false;
				return;
			}
			uint16_t *page = b->simm_[slot].get() + (size_t)p * SIMM_PAGE_CELLS;
			for (uint32_t c = 0; c < SIMM_PAGE_CELLS; c++)
				page[c] = r->get16();
		}
	}
}

/* ---------------------------------------------------------------- the SCSI units */

const char *Xv5080::set_scsi(int id, bool present, ScsiTarget::Kind kind, const Media *media)
{
	if (id < 0 || id >= XV5080_SCSI_UNITS)
		return "a SCSI unit's ID is 0 to 6";
	ScsiTarget *t = &scsi[id];
	if (!present)
	{
		esp.attach(id, nullptr);
		scsi_present_[id] = false;
		t->init(kind);
		return nullptr;
	}
	const bool fresh = !scsi_present_[id] || t->kind != kind;
	if (fresh)
	{
		esp.attach(id, nullptr);
		t->init(kind);
		t->set_speed(XV5080_CD_SPEED);
	}
	const char *why = t->insert(media, !fresh);
	if (why)
		return why;
	scsi_present_[id] = true;
	esp.attach(id, t);
	return nullptr;
}

bool Xv5080::has_scsi(int id) const
{
	return id >= 0 && id < XV5080_SCSI_UNITS && scsi_present_[id];
}

void Xv5080::set_cd_speed(int drive, unsigned speed)
{
	if (drive >= 0 && drive < XV5080_SCSI_UNITS)
		scsi[drive].set_speed(speed);
}

/* ---------------------------------------------------------------- the M38881 window */

uint8_t Xv5080::ipc_read(uint32_t offset) const
{
	if (ipc_ram_)
		return ipc_[offset];
	if (offset == 0xfd)
		return ipc_[offset] | 0x80;
	return ipc_[offset];
}

void Xv5080::ipc_write(uint32_t offset, uint8_t data)
{
	ipc_[offset] = data;
	if (ipc_ram_)
		return;
	if (offset >= 0xd8 && offset <= 0xdb)
		memset(&ipc_[0xdc], 0, 4);
	else if (offset >= 0xc0 && offset < 0xd8 && !(offset & 1))
		ipc_[offset + 1] = data;
}

void Xv5080::ipc_reset()
{
	std::ranges::fill(ipc_, 0);
	if (!ipc_ram_)
		for (int port = 0; port < 12; port++)
			ipc_[0xc0 + 2 * port] = ipc_[0xc1 + 2 * port] = 96;
}

void Xv5080::set_mame_compat(bool on)
{
	ipc_ram_ = on;
	esp.set_fast_selection_timeout(on);
}

/* ---------------------------------------------------------------- the gate array */

/* the LCD port's latches: the card's lines on LP0-3, the clock select on LP4 */
void Xv5080::ga_write(uint32_t reg, uint8_t data)
{
	ga.write(&cpu, reg, data);
	if (reg == TC160G22AF_LP_HIGH)
		chip[0].set_clock((ga.lp & GA_LP_CLOCK_48K) ? XV5080_CLOCK_48K : XV5080_CLOCK_44K);
}

/* ---------------------------------------------------------------- the chips' wiring */

void Xv5080::chip0_irq(void *user, bool state)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->cpu.set_irq(SH2_IRQ1, state);
}

void Xv5080::chip1_irq(void *user, bool state)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->cpu.set_irq(SH2_IRQ2, state);
}

void Xv5080::esp_irq(void *user, bool state)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->cpu.set_irq(SH2_IRQ3, state);
}

void Xv5080::esp_drq(void *user, bool state)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->scsi_drq_ = state;
	b->cpu.set_dreq(XV5080_SCSI_DMA, state);
}

void Xv5080::esp_sync()
{
	const uint64_t now = cpu.cycles;
	esp_acc_ += (now - esp_mark_) * XV5080_ESP_CLOCK;
	esp_mark_ = now;
	const uint64_t clocks = esp_acc_ / XV5080_SH2_CLOCK;
	esp_acc_ -= clocks * XV5080_SH2_CLOCK;
	esp.advance(clocks);
}

void Xv5080::esp_dack()
{
	if (scsi_drq_)
	{
		cpu.set_dreq(XV5080_SCSI_DMA, false);
		cpu.set_dreq(XV5080_SCSI_DMA, true);
	}
}

uint8_t Xv5080::esp_dma_take()
{
	esp_sync();
	const uint8_t data = esp.dma_read();
	esp_dack();
	return data;
}

void Xv5080::esp_dma_give(uint8_t data)
{
	esp_sync();
	esp.dma_write(data);
	esp_dack();
}

/* ---------------------------------------------------------------- the memory card */

uint8_t Xv5080::card_read()
{
	const uint8_t lines = ga.lp & 0x0f;
	if (lines & CARD_NOT_CE)
		return 0xff;
	return card.read((lines & CARD_NOT_WP) != 0);
}

void Xv5080::card_write(uint8_t data)
{
	const uint8_t lines = ga.lp & 0x0f;
	if (lines & CARD_NOT_CE)
		return;
	if (lines & CARD_CLE)
		card_busy_until_ = std::max(card_busy_until_, cpu.cycles + (uint64_t)card.command(data, (lines & CARD_NOT_WP) != 0) * (XV5080_SH2_CLOCK / 1000000u));
	else if (lines & CARD_ALE)
		card.address(data);
	else
		card.write(data);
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

uint8_t Xv5080::bus_read8(void *user, uint32_t address)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return b->sram[offset];
	case DEV_RAM:  return b->window[offset];
	case DEV_XV0:  return b->chip[0].read(offset);
	case DEV_XV1:  return b->chip[1].read(offset);
	case DEV_DMA:  return b->esp_dma_take();
	case DEV_IPC:  return b->ipc_read(offset);
	case DEV_SED:  return offset ? b->sed.status() : b->sed.data_read();
	case DEV_CARD: return b->card_read();
	case DEV_ESP:  b->esp_sync(); return b->esp.read(offset);
	case DEV_GA:   return b->ga.read(&b->cpu, offset);
	default:       return 0;
	}
}

uint16_t Xv5080::bus_read16(void *user, uint32_t address)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM: return (b->sram[offset] << 8) | b->sram[offset + 1];
	case DEV_RAM:
		if (offset + 1 < XV5080_WINDOW_SIZE)
			return (b->window[offset] << 8) | b->window[offset + 1];
		return 0;
	case DEV_NONE: return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (hi << 8) | bus_read8(user, address + 1);
	}
	}
}

void Xv5080::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data;
		b->cpu.jit_written(0x00800000 + offset, 1);
		break;
	case DEV_RAM:  b->window[offset] = data; break;
	case DEV_XV0:  b->chip[0].write(offset, data); break;
	case DEV_XV1:  b->chip[1].write(offset, data); break;
	case DEV_DMA:  b->esp_dma_give(data); break;
	case DEV_IPC:  b->ipc_write(offset, data); break;
	case DEV_SED:
		if (offset)
			b->sed.write_command(data);
		else
			b->sed.data_write(data);
		b->display_rearm_ = true;
		break;
	case DEV_ESP:  b->esp_sync(); b->esp.write(offset, data); break;
	case DEV_CARD: b->card_write(data); break;
	case DEV_GA:   b->ga_write(offset, data); break;
	default:       break;
	}
}

void Xv5080::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_SRAM:
		b->sram[offset] = data >> 8;
		b->sram[offset + 1] = data;
		b->cpu.jit_written(0x00800000 + offset, 2);
		break;
	case DEV_RAM:
		if (offset + 1 < XV5080_WINDOW_SIZE)
		{
			b->window[offset] = data >> 8;
			b->window[offset + 1] = data;
		}
		break;
	case DEV_NONE: break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

uint16_t Xv5080::bus_read_port(void *user, int port)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	if (port != SH2_PORT_E)
		return 0xffff;
	uint16_t data = PE_DEFAULT;
	if (b->card.present && b->cpu.cycles >= b->card_back_)
		data |= b->card.protected_ ? PE_CARD_IN : PE_CARD_IN | PE_CARD_WRITABLE;
	if (b->card.present && b->cpu.cycles < b->card_busy_until_)
		data &= ~PE_CARD_READY;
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

void Xv5080::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	if (channel == SH2_SCI0)
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the firmware's mistakes mended */

/* SCEMU_FIX_XFER_MASKED: the on-chip ROM's word read (0x1A786) gives the interrupts back between its transfer request
 * and the FIFO reads, and its word write (0x1A89E) between the FIFO pushes and the request.  A task that takes the
 * processor there and moves words through the same tone generator, as the voices' sample header lookup does through
 * tone generator 0 with no lock, leaves its own words in the FIFO: the lookup of a sample memory block reads a
 * sample's name as a block header and follows it into the wave space, holding the parameters' lock, and a write can
 * leave a note's words in the sample memory.  Mended, the
 * level is left at 7 from the request through the reads, and from the pushes through the request. */
constexpr uint32_t XFER_READ_RESTORE = 0x1a7e8u;
constexpr uint32_t XFER_WRITE_RESTORE = 0x1a8fcu;

static uint32_t fixes_in(const uint8_t *boot_rom)
{
	uint32_t known = 0;
	if (boot_rom[XFER_READ_RESTORE] == 0x40 && boot_rom[XFER_READ_RESTORE + 1] == 0x0e && boot_rom[XFER_READ_RESTORE - 2] == 0x20
	    && boot_rom[XFER_READ_RESTORE - 1] == 0x3b && boot_rom[XFER_READ_RESTORE + 0x22] == 0x40 && boot_rom[XFER_READ_RESTORE + 0x23] == 0x0e
	    && boot_rom[XFER_WRITE_RESTORE] == 0x40 && boot_rom[XFER_WRITE_RESTORE + 1] == 0x0e && boot_rom[XFER_WRITE_RESTORE + 0x0a] == 0x40
	    && boot_rom[XFER_WRITE_RESTORE + 0x0b] == 0x0e)
		known |= SCEMU_FIX_XFER_MASKED;
	return known;
}

void Xv5080::apply_fixes(uint32_t wanted)
{
	fixes_ = wanted & fixes_in(boot_rom.get());
	if (fixes_ & SCEMU_FIX_XFER_MASKED)
	{
		boot_rom[XFER_READ_RESTORE] = 0x00;
		boot_rom[XFER_READ_RESTORE + 1] = 0x09;
		boot_rom[XFER_WRITE_RESTORE] = 0x00;
		boot_rom[XFER_WRITE_RESTORE + 1] = 0x09;
	}
}

/* ---------------------------------------------------------------- lifetime */

bool Xv5080::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_XV5080], &analog_model_);
	midi_.init(&cpu, XV5080_MIDI_PORTS, XV5080_DEFAULT_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_XV, roms))
		return false;
	const uint8_t *set = waves.data;
	id = wave_hash_add(id, set, XV5080_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	boot_rom.reset(new (std::nothrow) uint8_t[XV5080_BOOT_ROM_SIZE]);
	program_rom.reset(new (std::nothrow) uint8_t[XV5080_PROGRAM_ROM_SIZE]);
	wave_cells.reset(new (std::nothrow) uint16_t[XV5080_WAVE_ROM_SIZE / 2]);
	window.reset(new (std::nothrow) uint8_t[XV5080_WINDOW_SIZE]());
	dram.reset(new (std::nothrow) uint8_t[XV5080_DRAM_SIZE]());
	sram.reset(new (std::nothrow) uint8_t[XV5080_SRAM_SIZE]());
	if (wave_cells)
		for (size_t n = 0; n < XV5080_WAVE_ROM_SIZE / 2; n++)
			wave_cells[n] = set[2 * n] | (set[2 * n + 1] << 8);
	if (!boot_rom || !program_rom || !wave_cells || !window || !dram || !sram)
		return false;
	memcpy(boot_rom.get(), roms->boot_rom, XV5080_BOOT_ROM_SIZE);
	memcpy(program_rom.get(), roms->program_rom, XV5080_PROGRAM_ROM_SIZE);
	apply_fixes(config->fixes);

	wave.init(16, space_pulled_up, this);
	if (!wave.map_memory(0, 0x2000000, wave_cells.get(), XV5080_WAVE_ROM_SIZE / 2, false))
		return false;
	for (int n = 0; n < XV5080_SRJV80_SLOTS; n++)
		srjv80_[n].first = SRJV80_FIRST[n];
	for (int n = 0; n < XV5080_SRX_SLOTS; n++)
		srx_[n].first = SRX_FIRST[n];

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		bus_read_port, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.idle.enable();
	ga.irq = SH2_IRQ0;
	ga.lcd_bus = false;
	ga.pulled_low = 0;
	ga.port_in = { 0xff, 0xff };
	cpu.set_model(SH2_MODEL_SH7042A);
	const Sh2::BusExt ext = { bus_read_port32, nullptr, nullptr, nullptr, nullptr, nullptr };
	cpu.set_bus_ext(&ext);
	cpu.map(0x00000000, XV5080_BOOT_ROM_SIZE, boot_rom.get(), false);
	cpu.map(0x00800000, XV5080_SRAM_SIZE, sram.get(), true);
	cpu.map(0x00d00000, XV5080_PROGRAM_ROM_SIZE, program_rom.get(), false);
	cpu.map(0x01000000, XV5080_DRAM_SIZE, dram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	Xv::Link link0 = { chip0_irq, nullptr, nullptr, nullptr, this };
	Xv::Link link1 = { chip1_irq, nullptr, nullptr, nullptr, this };
	if (!chip[0].init(&link0, &jit_, &wave.bus, XV5080_CLOCK_44K) || !chip[1].init(&link1, &jit_, &wave.bus, XV5080_CLOCK_44K))
		return false;
	chip[0].set_link(&chip[1]);
	sed.init();
	esp.init(XV5080_ESP_CLOCK, esp_irq, this);
	esp.set_drq(esp_drq);
	const ScsiHost::Port hp = esp.host_port();
	initiator.init(XV5080_ESP_CLOCK, &hp);
	esp.attach_host(&initiator);
	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
		scsi[id].init(ScsiTarget::Kind::DISK);
	return true;
}

void Xv5080::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_acc_ = 0;
	esp_acc_ = 0;
	display_cycles_ = XV5080_DISPLAY_REQUEST_CYCLES;
	display_probe_ = false;
	display_rearm_ = false;
	damaged_ = false;
	frame_ = 0;
	stable_since_ = 0;
	midi_.queue.reset();
	ipc_reset();
	card.reset();
	card_back_ = 0;
	card_busy_until_ = 0;
	chip[0].set_clock(XV5080_CLOCK_44K);
	chip[0].reset();
	chip[1].reset();
	sed.reset();
	sed_seen_ = sed.generation;
	initiator.abort();
	esp.reset();
	scsi_drq_ = false;
	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
	{
		scsi[id].reset();
		scsi[id].stopped = false;
	}
	ga.reset(&cpu);
	cpu.reset();
	esp_mark_ = cpu.cycles;
}

/* ---------------------------------------------------------------- the frame */

bool Xv5080::text_has(const char *text) const
{
	const size_t length = strlen(text);
	const unsigned rows = ((unsigned)sed.lf + 1) / sed.fy;
	const unsigned columns = (unsigned)sed.cr + 1;
	for (unsigned row = 0; row < rows; row++)
	{
		const unsigned address = sed.sad[0] + row * sed.ap;
		for (unsigned column = 0; column + length <= columns; column++)
		{
			size_t n = 0;
			while (n < length && sed.memory[(address + column + n) & (SED1335_MEMORY_SIZE - 1)] == (uint8_t)text[n])
				n++;
			if (n == length)
				return true;
		}
	}
	return false;
}

bool Xv5080::midi_take(void *user, int port, uint8_t byte)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	return b->midi_.receive(port == 1 ? SH2_SCI1 : SH2_SCI0, byte);
}

void Xv5080::run_frame()
{
	const uint32_t rate = chip[0].sample_rate();
	midi_.queue.set_rate(rate);
	midi_.queue.deliver(frame_, midi_take, this);
	if (initiator.busy())
	{
		esp_sync();
		initiator.service(esp.elapsed);
	}

	cycle_acc_ += XV5080_SH2_CLOCK;
	const uint64_t cycles = cycle_acc_ / rate;
	cycle_acc_ -= cycles * rate;
	const int64_t target = (int64_t)cycles - cpu_overshoot_;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		if (slice > display_cycles_)
			slice = display_cycles_;
		if (display_probe_ && slice > XV5080_DISPLAY_PROBE_CYCLES)
			slice = XV5080_DISPLAY_PROBE_CYCLES;
		display_probe_ = false;
		const uint64_t event = esp.next_event();
		if (event != UINT64_MAX)
		{
			uint64_t need = (event * XV5080_SH2_CLOCK + XV5080_ESP_CLOCK - 1) / XV5080_ESP_CLOCK;
			if (need < XV5080_ESP_SLICE_CYCLES)
				need = XV5080_ESP_SLICE_CYCLES;
			if ((uint64_t)slice > need)
				slice = need;
		}
		const int taken = cpu.run(slice);
		esp_sync();
		ran += taken;
		if (display_rearm_)
		{
			display_rearm_ = false;
			display_cycles_ = XV5080_DISPLAY_TAKEN_CYCLES;
		}
		else if ((int64_t)display_cycles_ <= taken)
		{
			cpu.set_dreq(1, true);
			cpu.set_dreq(1, false);
			display_cycles_ = XV5080_DISPLAY_REQUEST_CYCLES;
			display_probe_ = true;
		}
		else
			display_cycles_ -= taken;
	}
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;

	ga.frame(&cpu, rate);
	chip[0].run_frame();

	if (sed.generation != sed_seen_)
	{
		sed_seen_ = sed.generation;
		stable_since_ = frame_;
		if (text_has("Memory Damaged"))
			damaged_ = true;
	}
	if (analog_out.on)
	{
		int32_t words[8];
		for (int n = 0; n < 8; n++)
			words[n] = chip[0].output(n);
		analog_out.run(words, chip[0].sample_rate());
	}
	frame_++;
}

bool Xv5080::idle() const
{
	return sed.display_on && frame_ - stable_since_ >= (uint64_t)chip[0].sample_rate() * XV5080_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const MatrixKey KEYS[] =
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

void Xv5080::button(scemu_button_t button, bool down)
{
	if (button == SCEMU_BUTTON_PREVIEW || button == SCEMU_BUTTON_VALUE)
	{
		const uint8_t mask = button == SCEMU_BUTTON_PREVIEW ? GA_PREVIEW : GA_VALUE;
		ga.port_in[1] = down ? (uint8_t)(ga.port_in[1] & ~mask) : (uint8_t)(ga.port_in[1] | mask);
		return;
	}
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		ga.set_key(code, down);
}

void Xv5080::dial(int steps)
{
	ga.dial += steps;
}

uint32_t Xv5080::leds() const
{
	return (uint32_t)ga.led_row(0) | ((uint32_t)ga.led_row(1) << 8) | ((uint32_t)ga.led_row(2) << 16)
		| ((uint32_t)ga.led_row(3) << 24);
}

/* ---------------------------------------------------------------- factory initialization from the panel */

void Xv5080::run_seconds(double seconds)
{
	const uint64_t end = frame_ + (uint64_t)(seconds * chip[0].sample_rate());
	while (frame_ < end)
		run_frame();
}

bool Xv5080::tap(scemu_button_t key)
{
	const uint32_t seen = sed.generation;
	button(key, true);
	run_seconds(0.2);
	button(key, false);
	run_seconds(1.0);
	return sed.generation != seen;
}

bool Xv5080::factory_reset()
{
	static const scemu_button_t SEQUENCE[] =
	{
		SCEMU_BUTTON_UTILITY, SCEMU_BUTTON_UTILITY, SCEMU_BUTTON_F6, SCEMU_BUTTON_F6, SCEMU_BUTTON_F1,
		SCEMU_BUTTON_F6, SCEMU_BUTTON_DEC, SCEMU_BUTTON_F6
	};
	for (size_t n = 0; n < sizeof(SEQUENCE) / sizeof(SEQUENCE[0]); n++)
		if (!tap(SEQUENCE[n]))
			return false;
	button(SCEMU_BUTTON_F6, true);
	run_seconds(0.2);
	button(SCEMU_BUTTON_F6, false);
	const uint64_t rate = chip[0].sample_rate();
	const uint64_t limit = frame_ + 60 * rate;
	const uint64_t earliest = frame_ + 6 * rate;
	do
		run_frame();
	while (!(idle() && frame_ >= earliest) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	damaged_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Xv5080::type = { Xv5080::validate_roms, Xv5080::fixes_known, Xv5080::create };

std::unique_ptr<Board> Xv5080::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Xv5080> b(new (std::nothrow) Xv5080());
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

uint64_t Xv5080::frame() const
{
	return frame_;
}
uint64_t Xv5080::rom_id() const
{
	return rom_id_;
}
uint32_t Xv5080::sample_rate() const
{
	return chip[0].sample_rate();
}
int Xv5080::output_count() const
{
	return XV5080_OUTPUTS;
}

/* OUTPUT A (MIX) to D on SDO4 to SDO7; the S/P DIF outputs on SDO3, which carries OUTPUT A's words */
int32_t Xv5080::output(int pair, int channel) const
{
	if (pair == XV5080_OUTPUTS - 1)
		return chip[0].output(XV_OUT_SDO3 * 2 + channel);
	return analog_out.on ? analog_out.out[pair * 2 + channel] : chip[0].output(pair * 2 + channel);
}

analog::Stage *Xv5080::analog()
{
	return &analog_out;
}

/* a card put in where one was: out for a second first, so the firmware mounts the new one */
const char *Xv5080::card_insert(const Media *media, const void *image, size_t size, bool write_protected)
{
	const bool was = card.present;
	const char *why = media ? card.insert(media, write_protected) : card.insert_copy(image, size, write_protected);
	if (!why && was)
		card_back_ = cpu.cycles + XV5080_SH2_CLOCK;
	return why;
}

const char *Xv5080::set_data_card(const void *image, size_t size, bool write_protected)
{
	return card_insert(nullptr, image, size, write_protected);
}

void Xv5080::set_data_card_protect(bool write_protected)
{
	card.protected_ = card.present && (write_protected || !card.media.writable());
}

bool Xv5080::has_data_card() const
{
	return card.present;
}
bool Xv5080::data_card_protected() const
{
	return card.protected_;
}

uint32_t Xv5080::data_card_writes() const
{
	return card.writes;
}

size_t Xv5080::data_card_get(void *buffer, size_t size) const
{
	return card.get(buffer, size);
}

MidiQueue *Xv5080::midi()
{
	return &midi_.queue;
}

void Xv5080::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Xv5080::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	return &lcd_view_;
}

bool Xv5080::bitmap(uint8_t *frame)
{
	sed.render(frame, XV5080_SCREEN_WIDTH, XV5080_SCREEN_HEIGHT);
	return true;
}

core::Size Xv5080::bitmap_size() const
{
	return { XV5080_SCREEN_WIDTH, XV5080_SCREEN_HEIGHT };
}

uint32_t Xv5080::bitmap_generation() const
{
	return sed.generation;
}
scemu_display_kind_t Xv5080::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}
uint32_t Xv5080::fixes_known(const void *rom, size_t size)
{
	(void)rom;
	(void)size;
	return SCEMU_FIX_XFER_MASKED;
}
uint32_t Xv5080::fixes() const
{
	return fixes_;
}
bool Xv5080::memory_damaged() const
{
	return damaged_;
}
size_t Xv5080::nvram_size() const
{
	return XV5080_SRAM_SIZE;
}

size_t Xv5080::nvram_get(void *buffer, size_t size) const
{
	if (size < XV5080_SRAM_SIZE)
		return 0;
	memcpy(buffer, sram.get(), XV5080_SRAM_SIZE);
	return XV5080_SRAM_SIZE;
}

bool Xv5080::nvram_set(const void *buffer, size_t size)
{
	if (size != XV5080_SRAM_SIZE)
		return false;
	memcpy(sram.get(), buffer, XV5080_SRAM_SIZE);
	cpu.jit_written(0x00800000, XV5080_SRAM_SIZE);
	return true;
}

int Xv5080::unit_setting(const char *key) const
{
	return !strcmp(key, "tx_edit") ? (sram[XV_SYSTEM_TX_EDIT] & 0x80) != 0 : -1;
}

const char *Xv5080::set_unit_setting(const char *key, int value)
{
	if (strcmp(key, "tx_edit"))
		return "the machine keeps no such setting";
	if (value < 0 || value > 1)
		return "the value is out of the setting's range";
	sram[XV_SYSTEM_TX_EDIT] = (uint8_t)(value ? sram[XV_SYSTEM_TX_EDIT] | 0x80 : sram[XV_SYSTEM_TX_EDIT] & ~0x80);
	cpu.jit_written(0x00800000 + XV_SYSTEM_TX_EDIT, 1);
	return nullptr;
}

/* ---------------------------------------------------------------- the state */

bool Xv5080::state_restored(void *user)
{
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->cpu.jit_flush();
	b->chip[0].set_clock((b->ga.lp & GA_LP_CLOCK_48K) ? XV5080_CLOCK_48K : XV5080_CLOCK_44K);
	b->sed_seen_ = b->sed.generation;
	for (ScsiTarget &t : b->scsi)
		t.restored();
	return true;
}

/* a state holds no card: loaded, the slot is empty for a second, so the firmware mounts the card in it now */
void Xv5080::card_back_put(StateWriter *w, void *user)
{
	(void)w;
	(void)user;
}

void Xv5080::card_back_get(StateReader *r, void *user)
{
	(void)r;
	Xv5080 *b = static_cast<Xv5080 *>(user);
	b->card_back_ = b->cpu.cycles + XV5080_SH2_CLOCK;
	b->card_busy_until_ = 0;
}

void Xv5080::state_register(StateRegistry *reg)
{
	reg->add_flags((ipc_ram_ ? 1u : 0u) | (esp.fast_selection_timeout ? 2u : 0u));

	reg->chunk("BRD5");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_acc_);
	reg->var(3, esp_acc_);
	reg->var(4, esp_mark_);
	reg->flag(5, scsi_drq_);
	reg->var(6, display_cycles_);
	reg->flag(7, display_probe_);
	reg->flag(8, display_rearm_);
	reg->flag(9, damaged_);
	reg->var(10, frame_);
	reg->var(11, stable_since_);
	reg->array(12, ipc_);

	reg->chunk("SH2 ");
	cpu.state(reg);

	reg->chunk("WIN ");
	reg->block(1, window.get(), XV5080_WINDOW_SIZE);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), XV5080_DRAM_SIZE);

	reg->chunk("SRAM");
	reg->block(1, sram.get(), XV5080_SRAM_SIZE);

	reg->chunk("XV1 ");
	chip[0].state(reg);

	reg->chunk("XV2 ");
	chip[1].state(reg);

	reg->chunk("TGA ");
	ga.state(reg);

	reg->chunk("SED ");
	sed.state(reg);

	reg->chunk("ESP ");
	esp.state(reg);

	reg->chunk("SMC ");
	card.state(reg);

	reg->chunk("CARD");
	reg->custom(1, card_back_put, card_back_get, this);

	reg->chunk("SIMM");
	reg->custom(1, simm_put, simm_get, this);

	for (int id = 0; id < XV5080_SCSI_UNITS; id++)
	{
		reg->chunk("SCS", id);
		scsi[id].state(reg);
	}

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

const char *Xv5080::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	if (drive == SCEMU_DRIVE_CARD)
		return card_insert(kind == SCEMU_MEDIUM_NONE ? nullptr : media, nullptr, 0, false);
	if (kind == SCEMU_MEDIUM_NONE)
		return set_scsi(drive, false, ScsiTarget::Kind::DISK, nullptr);
	return set_scsi(drive, true, kind == SCEMU_MEDIUM_CDROM ? ScsiTarget::Kind::CDROM : ScsiTarget::Kind::DISK, media);
}

ScsiTarget *Xv5080::cd_drive(int drive)
{
	return drive < XV5080_SCSI_UNITS && scsi_present_[drive] && scsi[drive].kind == ScsiTarget::Kind::CDROM ? &scsi[drive] : nullptr;
}

scemu_medium_kind_t Xv5080::medium(int drive) const
{
	if (drive == SCEMU_DRIVE_CARD)
		return card.present ? SCEMU_MEDIUM_SMARTMEDIA : SCEMU_MEDIUM_NONE;
	if (!has_scsi(drive))
		return SCEMU_MEDIUM_NONE;
	return scsi[drive].kind == ScsiTarget::Kind::CDROM ? SCEMU_MEDIUM_CDROM : SCEMU_MEDIUM_DISK;
}

/* the wave space a cell an address, as MAME's Lua reads its 16-bit space: a cell low byte first, or its low byte */
void Xv5080::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&cpu, address, buffer, count);
		return;
	}
	wave.peek(address, buffer, count, width);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_XV[] = { { "OUTPUT A (MIX)", "a", true, false }, { "OUTPUT B", "b", true, false }, { "OUTPUT C", "c", true, false }, { "OUTPUT D", "d", true, false },
                                { "DIGITAL OUT", "digital", false, true } };

/* OUTPUT A's jacks cross-wired through their contacts, the others' crossed out */
const scemu_jack_t OUT_JACKS_XV5080[] = {
	{ "A L (MONO)", "out-a-l", 0, 0, 1, 0.50019 },
	{ "A R", "out-a-r", 0, 1, 0, 0.50019 },
	{ "B L", "out-b-l", 1, 0, -1 },
	{ "B R", "out-b-r", 1, 1, -1 },
	{ "C L", "out-c-l", 2, 0, -1 },
	{ "C R", "out-c-r", 2, 1, -1 },
	{ "D L", "out-d-l", 3, 0, -1 },
	{ "D R", "out-d-r", 3, 1, -1 }
};

const Model MODELS[] = {
	{ 19, { SCEMU_MODEL("xv5050", "XV-5050", "XV") },
	  nullptr, 7, 0, 0, false, false, false },
	{ 20, { SCEMU_MODEL("xv5080", "XV-5080", "XV"), .emulated = true, .headless = false,
		  .sockets = { XV5080_SRJV80_SLOTS, XV5080_SRX_SLOTS, false, true, "SmartMedia", XV5080_SIMM_SLOTS, XV5080_SCSI_UNITS, XV5080_CD_SPEED },
		  SCEMU_PAIRS(OUT_XV, XV5080_OUTPUTS), SCEMU_OUT_JACKS(OUT_JACKS_XV5080), SCEMU_MIDI(MIDI_IN_AB, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .fixes = SCEMU_FIX_XFER_MASKED },
	  &Xv5080::type, 2, 32, 0, false, false, false },
};

}

extern const Models xv5080_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
