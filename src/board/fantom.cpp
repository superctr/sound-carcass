#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "board/fantom.h"
#include "board/model.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include "core/midi.h"
#include <new>

namespace scemu::board
{

constexpr uint32_t KEYSCAN_BASE = 0x10000000u;
constexpr uint32_t FDC_BASE = 0x14000000u;
constexpr uint32_t XV_BASE = 0x18000000u;
constexpr uint32_t LCDC_BASE = 0x18008000u;
constexpr uint32_t AREA6_END = 0x18010000u;
constexpr uint32_t XV_WINDOW = 0x200u;

constexpr uint32_t SRJV80_SLOT_MAX = 0x800000u;
constexpr uint32_t SRX_SLOT_SIZE = 0x2000000u;
constexpr uint32_t SRJV80_CELLS = 0x800000u;
constexpr uint32_t SRX_CELLS = 0x1000000u;

constexpr int KEY_COUNT = 76;
constexpr int KEY_FIRST_NOTE = 28;
constexpr int TIME_BITS = 14;
/* a key let go, its contacts apart by what the firmware sends as note off velocity 64 */
constexpr uint32_t RELEASE_TRAVEL = 158u;
constexpr uint32_t LCD_SLICE_CYCLES = 16u;
constexpr uint32_t VRAM_CHECK_FRAMES = 441u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

enum { AN_BEND, AN_MOD, AN_DBEAM, AN_AFTER, AN_HOLD, AN_CTL1, AN_CTL2, AN_VR1, AN_VR2, AN_VR3, AN_VR4 };

static const uint32_t SRJV80_FIRST[FANTOM_SRJV80_SLOTS] = { 0x02000000 };
static const uint32_t SRX_FIRST[FANTOM_SRX_SLOTS] = { 0x04000000, 0x0c000000 };

/* the analogue inputs at rest, as MAME's ports but for the hold pedal: the bender and the knobs centred, the pedal jacks
 * empty (full scale), the hold pedal up, at zero, as a Roland pedal gives it (full scale held with Hold Pedal Polarity
 * STANDARD).  The pedals are the jacks' levels; the firmware applies their polarities and Continuous Hold Pedal. */
static const uint16_t ANALOG_REST[FANTOM_ANALOG] = { 0x200, 0, 0, 0, 0, 0x3ff, 0x3ff, 0x200, 0x200, 0x200, 0x200 };

/* The controllers' calibration as a calibrated unit's EEPROM holds it at 3E0, what the test mode writes when the
 * bender and the modulation rest at entry to its A/D test and are swept, and the D-Beam's adjustment is taken at both
 * ends of the KEYBOARD port's reading (CC20 127 at the lower position, 0 at the upper): halfwords, the bender's ends
 * and dead band, the modulation's zero point and top, the D-Beam's two readings.  The rest of the memory is blank. */
constexpr uint32_t CALIBRATION_AT = 0x3e0u;
constexpr uint32_t SYSTEM_RECORD = 0xe000u;
constexpr uint32_t SYSTEM_RECORD_SIZE = 0x56u;
constexpr uint32_t SYSTEM_TX_EDIT = 0x33u;

static const uint8_t SYSTEM_FACTORY_RECORD[SYSTEM_RECORD_SIZE] =
{
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'M', 'I', 'G', 'T', '4', 0x44, 0xbb, 0x50, 0xaf,
	0x01, 0x00, 0x00, 0x00, 0x54, 0xe0, 0x04, 0x00, 0x83, 0xfd, 0x7c, 0x02, 0x04, 0x08, 0x10, 0x20,
	0x40, 0x81, 0x02, 0x04, 0x08, 0x10, 0x00, 0xe1, 0x04, 0x13, 0x58, 0x98, 0x7f, 0x79, 0xfe, 0x47,
	0xfa, 0x9f, 0xc0, 0x7a, 0x10, 0x00, 0x9e, 0x3c, 0xf1, 0xe7, 0x8f, 0x3c, 0x78, 0x00, 0xc0, 0x39,
	0x20, 0xa0, 0x1c, 0x0b, 0x14, 0x00,
	'R', 'o', 'l', 'a', 'n', 'd', ' ', 'M', 'I', 'G', 'T', '4', 0x44, 0xbb, 0x50, 0xaf
};
static const uint8_t CALIBRATION[16] =
{
	0x00, 0x0c, 0x01, 0xa4, 0x02, 0x5c, 0x03, 0xf3, 0x00, 0x66, 0x03, 0x00, 0x00, 0x00, 0x03, 0xff,
};

/* The time between a key's two contacts, in 100 us units, for each velocity, white keys and black keys: the firmware at
 * its default keyboard sensitivity plays the note at that velocity, or at one more or less where no whole number of
 * units gives it. */
static const uint16_t VELOCITY_TRAVEL[2][128] =
{
	{
		678, 678, 658, 622, 592, 565, 538, 513, 490, 469, 448, 429, 411, 394, 379, 364,
		351, 339, 327, 315, 303, 292, 283, 274, 265, 256, 247, 240, 232, 225, 219, 213,
		207, 201, 195, 189, 183, 177, 172, 168, 163, 159, 154, 151, 147, 142, 139, 136,
		132, 127, 124, 121, 118, 115, 112, 109, 106, 103, 100, 97, 95, 94, 91, 88,
		86, 85, 82, 80, 79, 77, 76, 74, 73, 71, 70, 68, 67, 65, 64, 62,
		61, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 47, 46,
		45, 44, 44, 43, 42, 41, 41, 40, 40, 39, 38, 38, 37, 37, 36, 35,
		35, 34, 34, 33, 32, 32, 31, 31, 30, 29, 29, 28, 27, 26, 25, 12,
	},
	{
		711, 711, 696, 667, 640, 615, 591, 567, 543, 519, 495, 472, 451, 430, 409, 390,
		370, 352, 336, 319, 304, 289, 274, 261, 247, 234, 223, 213, 202, 193, 184, 177,
		169, 162, 157, 153, 147, 142, 138, 133, 130, 126, 121, 118, 115, 112, 109, 106,
		103, 100, 97, 94, 91, 88, 86, 85, 82, 79, 76, 74, 73, 70, 68, 67,
		64, 62, 61, 58, 56, 55, 53, 52, 50, 49, 48, 47, 47, 46, 45, 45,
		44, 44, 43, 43, 42, 42, 42, 41, 41, 41, 40, 40, 39, 39, 39, 38,
		38, 38, 37, 37, 36, 36, 36, 35, 35, 35, 34, 34, 33, 33, 33, 32,
		32, 31, 31, 30, 30, 29, 29, 28, 28, 27, 26, 26, 25, 24, 23, 11,
	},
};

const char *Fantom::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != FANTOM_FLASH_SIZE)
		return "program flash must be 4 MB";
	return WAVE_SET_XV.check(roms);
}

/* ---------------------------------------------------------------- the wave space */

void Fantom::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS; n++)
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
		return slot >= 0 && slot < FANTOM_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < FANTOM_SRX_SLOTS ? FANTOM_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *Fantom::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool srx = kind == SCEMU_SLOT_SRX;
	Slot *s = srx ? &srx_[slot] : &srjv80_[slot];
	if (image && (srx ? size != SRX_SLOT_SIZE : (size < 0x200000 || size > SRJV80_SLOT_MAX || (size & 0x7ffff))))
		return srx ? "SRX boards are 32 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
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
		wave_map_board(&wave, s->first, srx ? SRX_CELLS : SRJV80_CELLS, s->image.get(), size, srx);
		board_present_[index] = true;
		board_id_[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	return nullptr;
}

bool Fantom::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int index = slot_index(kind, slot);
	return index >= 0 && board_present_[index];
}

void Fantom::eeprom_default()
{
	memset(eeprom.data.data(), 0xff, FANTOM_EEPROM_SIZE);
	memcpy(eeprom.data.data() + CALIBRATION_AT, CALIBRATION, sizeof(CALIBRATION));
}

/* ---------------------------------------------------------------- the key scan */

void Fantom::keyscan_int()
{
	cpu.set_irq(SH2_IRQ2, fifo_count_ != 0);
}

void Fantom::keyscan_push(uint8_t status, uint8_t key)
{
	if (fifo_count_ >= FANTOM_KEY_FIFO)
		return;
	KeyEvent *e = &fifo_[(fifo_head_ + fifo_count_) % FANTOM_KEY_FIFO];
	e->status = status;
	e->key = key;
	e->time = ticks_ & ((1u << TIME_BITS) - 1);
	fifo_count_++;
	keyscan_int();
}

void Fantom::contact_w(int key, int contact, int state)
{
	const uint8_t mask = 1u << contact;
	const uint8_t contacts = (contacts_[key] & ~mask) | (state ? mask : 0);
	if (contacts == contacts_[key])
		return;
	contacts_[key] = contacts;
	keyscan_push(0x40 | (contacts << 4), key);
}

/* A key's contacts change one after the other, each after the last of that key's still to come: a key let go while
 * its second contact is on its way closes it first, so a press is never left half undone. */
void Fantom::keyscan_queue(uint32_t when, int key, int contact, int state)
{
	if (pending_count_ >= FANTOM_PENDING)
		return;
	Contact *p = &pending_[pending_count_++];
	p->when = when;
	p->key = key;
	p->contact = contact;
	p->state = state;
}

void Fantom::move_key(int key, bool down, uint32_t travel)
{
	if (key < 0 || key >= FANTOM_KEYS)
		return;
	uint32_t at = ticks_;
	for (uint16_t n = 0; n < pending_count_; n++)
		if (pending_[n].key == key && pending_[n].when > at)
			at = pending_[n].when;
	if (at == ticks_)
		contact_w(key, down ? 0 : 1, down);
	else
		keyscan_queue(at, key, down ? 0 : 1, down);
	keyscan_queue(at + travel, key, down ? 1 : 0, down);
}

/* the contacts whose time has come, in the order they were set going; a key's own come in time order */
void Fantom::keyscan_travel()
{
	uint16_t kept = 0;
	for (uint16_t n = 0; n < pending_count_; n++)
	{
		const Contact p = pending_[n];
		if (p.when <= ticks_)
			contact_w(p.key, p.contact, p.state);
		else
			pending_[kept++] = p;
	}
	if (kept != pending_count_)
	{
		memset(pending_ + kept, 0, (size_t)(pending_count_ - kept) * sizeof(pending_[0]));
		pending_count_ = kept;
	}
}

void Fantom::keyscan_frame()
{
	tick_acc_ += FANTOM_KEYSCAN_HZ;
	while (tick_acc_ >= FANTOM_RATE)
	{
		tick_acc_ -= FANTOM_RATE;
		ticks_++;
		if (!(ticks_ & ((1u << TIME_BITS) - 1)))
			keyscan_push(0x04, 0);
		if (pending_count_)
			keyscan_travel();
	}
}

uint16_t Fantom::keyscan_read(uint32_t offset)
{
	if (offset & 2)
		return latch_.time;
	if (fifo_count_)
	{
		latch_ = fifo_[fifo_head_];
		memset(&fifo_[fifo_head_], 0, sizeof(fifo_[0]));
		fifo_head_ = (fifo_head_ + 1) % FANTOM_KEY_FIFO;
		fifo_count_--;
	}
	else
		latch_ = {};
	keyscan_int();
	return (latch_.status << 8) | latch_.key;
}

/* ---------------------------------------------------------------- the KEYBOARD port */

static uint16_t ten_bits(uint8_t value)
{
	return (value * 0x3ffu + 63) / 127;
}

bool Fantom::held(int key) const
{
	return (kbd_held_[key >> 3] >> (key & 7)) & 1;
}

void Fantom::set_held(int key, bool on)
{
	if (on)
		kbd_held_[key >> 3] |= 1u << (key & 7);
	else
		kbd_held_[key >> 3] &= (uint8_t)~(1u << (key & 7));
}

void Fantom::keyboard_note(uint8_t note, uint8_t velocity)
{
	const int key = note - KEY_FIRST_NOTE;
	if (key < 0 || key >= KEY_COUNT)
		return;
	if (velocity && !held(key))
	{
		set_held(key, true);
		static const uint16_t BLACK = 0x54a;
		move_key(key, true, VELOCITY_TRAVEL[(BLACK >> (note % 12)) & 1][velocity]);
	}
	else if (!velocity && held(key))
	{
		set_held(key, false);
		move_key(key, false, RELEASE_TRAVEL);
	}
}

void Fantom::keyboard_control(uint8_t control, uint8_t value)
{
	switch (control)
	{
	case 1:  analog_[AN_MOD] = ten_bits(value); break;
	case 4:  analog_[AN_CTL1] = ten_bits(value); break;
	case 11: analog_[AN_CTL2] = ten_bits(value); break;
	case 16: case 17: case 18: case 19:
		analog_[AN_VR1 + control - 16] = ten_bits(value);
		break;
	case 20: analog_[AN_DBEAM] = ten_bits(value); break;
	case 64: analog_[AN_HOLD] = ten_bits(value); break;
	case 123:
		for (int key = 0; key < KEY_COUNT; key++)
			if (held(key))
				keyboard_note(key + KEY_FIRST_NOTE, 0);
		break;
	default: break;
	}
}

void Fantom::keyboard_midi(uint8_t byte)
{
	if (byte >= 0xf8)
		return;
	if (byte & 0x80)
	{
		kbd_status_ = byte < 0xf0 ? byte : 0;
		kbd_count_ = 0;
		return;
	}
	if (!kbd_status_)
		return;
	kbd_data_[kbd_count_++] = byte;
	const uint8_t kind = kbd_status_ & 0xf0;
	const int need = midi_message_length(kind) - 1;
	if (kbd_count_ < need)
		return;
	kbd_count_ = 0;
	switch (kind)
	{
	case 0x80: keyboard_note(kbd_data_[0], 0); break;
	case 0x90: keyboard_note(kbd_data_[0], kbd_data_[1]); break;
	case 0xb0: keyboard_control(kbd_data_[0], kbd_data_[1]); break;
	case 0xd0: analog_[AN_AFTER] = ten_bits(kbd_data_[0]); break;
	case 0xe0: analog_[AN_BEND] = ((kbd_data_[1] << 7) | kbd_data_[0]) >> 4; break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the ports and the A/D inputs */

uint32_t Fantom::bus_read_port32(void *user, int port)
{
	Fantom *b = static_cast<Fantom *>(user);
	if (port == SH7709_PORT_C)
		return 0x3fu | ((uint32_t)b->eeprom.read_sda() << 7);
	if (port == SH7709_PORT_F)
	{
		/* ENCA, ENCB through a turn from rest: 11, 01, 00, 10 */
		static const uint8_t phases[4] = { 0x3, 0x1, 0x0, 0x2 };
		return 0xfcu | phases[b->encoder_phase_];
	}
	/* PTE1, the flash's ready line */
	if (port == SH7709_PORT_E)
		return b->fl.busy() ? 0 : 0x02u;
	return 0;
}

void Fantom::bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl)
{
	Fantom *b = static_cast<Fantom *>(user);
	if (port == SH7709_PORT_C)
	{
		const bool sda_out = ((ctrl >> 14) & 3) == 1;
		const bool scl_out = ((ctrl >> 12) & 3) == 1;
		b->eeprom.write_sda(sda_out ? (int)((data >> 7) & 1) : 1);
		b->eeprom.write_scl(scl_out ? (int)((data >> 6) & 1) : 1);
	}
	else if (port == SH7709_PORT_E)
		b->fl.set_vid(((ctrl >> 6) & 3) == 1 && ((data >> 3) & 1));
	else if (port == SH7709_PORT_D)
	{
		b->adsel_ = (data >> 7) & 1;
		const bool lit = !((ctrl & 3) == 1 && !(data & 1));
		if (lit != b->backlight_)
		{
			b->backlight_ = lit;
			b->lcd_generation_++;
		}
	}
}

/* PTD0 switches the backlight's inverter: dark while it drives low, lit from reset, while the pin is an input */
bool Fantom::backlight() const
{
	return backlight_;
}

uint16_t Fantom::bus_read_adc(void *user, int channel)
{
	Fantom *b = static_cast<Fantom *>(user);
	switch (channel)
	{
	case 5:  return b->analog_[b->adsel_ ? AN_CTL2 : AN_CTL1];
	case 6:  return b->analog_[b->adsel_ ? AN_VR2 : AN_VR1];
	case 7:  return b->analog_[b->adsel_ ? AN_VR4 : AN_VR3];
	default: return b->analog_[channel & 7];
	}
}

/* the SCI's TxD drives the D-Beam's emitter and, inverted, ADTRG */
void Fantom::bus_sci_txd(void *user, int channel, bool level)
{
	Fantom *b = static_cast<Fantom *>(user);
	if (channel == SH7709_SCI)
		sh7709_adtrg(&b->cpu, !level);
}

void Fantom::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Fantom *b = static_cast<Fantom *>(user);
	if (channel == SH7709_IRDA)
		b->midi_.send(0, &byte, 1);
}

/* ---------------------------------------------------------------- the M66273 in step with the CPU */

void Fantom::lcd_sync()
{
	const uint64_t now = cpu.cycles;
	lcd_acc_ += (now - lcd_mark_) * FANTOM_LCD_CLOCK;
	lcd_mark_ = now;
	const uint64_t clocks = lcd_acc_ / FANTOM_CPU_CLOCK;
	lcd_acc_ -= clocks * FANTOM_CPU_CLOCK;
	if (clocks)
		lcdc.advance(clocks);
}

/* XLCDCCSE through IC15 is DREQ1: the request stands while CSE is low */
void Fantom::lcd_cse(void *user, bool state)
{
	Fantom *b = static_cast<Fantom *>(user);
	sh7709_dreq(&b->cpu, 1, state);
}

/* ---------------------------------------------------------------- the floppy controller */

/* INTRQ is IRQ3; DRQ is DREQ0, low while the controller requests */
void Fantom::fdc_intrq(void *user, bool state)
{
	Fantom *b = static_cast<Fantom *>(user);
	b->cpu.set_irq(SH2_IRQ3, state);
}

void Fantom::fdc_drq(void *user, bool state)
{
	Fantom *b = static_cast<Fantom *>(user);
	sh7709_dreq(&b->cpu, 0, !state);
}

/* DACK0 in a single address transfer: the FIFO's byte */
uint32_t Fantom::bus_dma_device_read(void *user, int channel, int width)
{
	Fantom *b = static_cast<Fantom *>(user);
	(void)width;
	return channel == 0 ? b->fdc.dma_read(b->cpu.cycles) : 0;
}

void Fantom::bus_dma_device_write(void *user, int channel, int width, uint32_t data)
{
	Fantom *b = static_cast<Fantom *>(user);
	(void)width;
	if (channel == 0)
		b->fdc.dma_write(data, b->cpu.cycles);
}

const char *Fantom::set_floppy(const Media *media)
{
	return fdc.insert(media, cpu.cycles);
}

/* ---------------------------------------------------------------- the SH-3's bus */

enum { DEV_NONE, DEV_FLASH, DEV_KEYSCAN, DEV_FDC, DEV_XV, DEV_LCDC };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address < FANTOM_FLASH_SIZE)
	{
		*offset = address;
		return DEV_FLASH;
	}
	if (address - KEYSCAN_BASE < 4)
	{
		*offset = address - KEYSCAN_BASE;
		return DEV_KEYSCAN;
	}
	if (address - FDC_BASE < 8)
	{
		*offset = address - FDC_BASE;
		return DEV_FDC;
	}
	if (address - XV_BASE < LCDC_BASE - XV_BASE)
	{
		*offset = address & (XV_WINDOW - 1);
		return DEV_XV;
	}
	if (address - LCDC_BASE < AREA6_END - LCDC_BASE)
	{
		*offset = address - LCDC_BASE;
		return DEV_LCDC;
	}
	return DEV_NONE;
}

uint8_t Fantom::lcdc_read(uint32_t offset)
{
	if (offset >= M66273_VRAM_SIZE)
		lcd_sync();
	return lcdc.read(offset);
}

void Fantom::lcdc_write(uint32_t offset, uint8_t data)
{
	if (offset >= M66273_VRAM_SIZE)
		lcd_sync();
	lcdc.write(offset, data);
}

uint8_t Fantom::bus_read8(void *user, uint32_t address)
{
	Fantom *b = static_cast<Fantom *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH:   return b->fl.read(offset) >> ((offset & 1) ? 0 : 8);
	case DEV_KEYSCAN: return b->keyscan_read(offset & ~1u) >> ((offset & 1) ? 0 : 8);
	case DEV_FDC:     return b->fdc.read(offset, b->cpu.cycles);
	case DEV_XV:      return b->chip.read(offset);
	case DEV_LCDC:    return b->lcdc_read(offset);
	default:          return 0;
	}
}

uint16_t Fantom::bus_read16(void *user, uint32_t address)
{
	Fantom *b = static_cast<Fantom *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH:   return b->fl.read(offset);
	case DEV_KEYSCAN: return b->keyscan_read(offset);
	case DEV_NONE:    return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (hi << 8) | bus_read8(user, address + 1);
	}
	}
}

void Fantom::flash_bypass()
{
	if (cpu.bypass(flash.get(), !fl.in_array()))
		cpu.jit_remap();
	if (fl.erased)
	{
		fl.erased = false;
		code_flush_ = true;
	}
}

void Fantom::flash_bus_write(uint32_t offset, uint16_t data)
{
	fl.write(offset, data);
	flash_bypass();
	cpu.jit_written(offset & ~1u, 2);
}

void Fantom::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Fantom *b = static_cast<Fantom *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH: b->flash_bus_write(offset, data * 0x101); break;
	case DEV_FDC:   b->fdc.write(offset, data, b->cpu.cycles); break;
	case DEV_XV:    b->chip.write(offset, data); break;
	case DEV_LCDC:  b->lcdc_write(offset, data); break;
	default:        break;
	}
}

void Fantom::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Fantom *b = static_cast<Fantom *>(user);
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH: b->flash_bus_write(offset, data); break;
	case DEV_NONE:  break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

/* ---------------------------------------------------------------- the XV's wiring */

void Fantom::xv_irq(void *user, bool state)
{
	Fantom *b = static_cast<Fantom *>(user);
	b->cpu.set_irq(SH2_IRQ0, state);
}

uint64_t Fantom::xv_switches(void *user)
{
	return static_cast<const Fantom *>(user)->switches_;
}

/* the lamps on the scan strobes LS0-LS3 and the lines LD0-LD2; BEAT is two colours on line 0 of strobes 0 and 1 */
static const int8_t LEDS[4][3] =
{
	{ SCEMU_FANTOM_LED_BEAT_A, SCEMU_FANTOM_LED_RTC2, SCEMU_FANTOM_LED_ARPEGGIO },
	{ SCEMU_FANTOM_LED_BEAT_B, SCEMU_FANTOM_LED_RTC3, SCEMU_FANTOM_LED_RHYTHM },
	{ SCEMU_FANTOM_LED_REC, SCEMU_FANTOM_LED_RTC4, SCEMU_FANTOM_LED_PLAY },
	{ -1, SCEMU_FANTOM_LED_RTC1, SCEMU_FANTOM_LED_D_BEAM }
};

/* a lamp is lit at any brightness the firmware gives it */
void Fantom::xv_led(void *user, unsigned number, uint8_t level)
{
	Fantom *b = static_cast<Fantom *>(user);
	const unsigned strobe = number >> 3, line = number & 7;
	if (strobe >= 4 || line >= 3 || LEDS[strobe][line] < 0)
		return;
	const uint32_t bit = 1u << LEDS[strobe][line];
	b->leds_ = level ? b->leds_ | bit : b->leds_ & ~bit;
	b->led_level_[LEDS[strobe][line]] = level;
	if (!b->lamps_set_)
		b->stable_since_ = b->frame_;
	b->lamps_set_ = true;
}

/* ---------------------------------------------------------------- lifetime */

bool Fantom::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_FANTOM], &stage_model_);
	midi_.init(&cpu, FANTOM_MIDI_PORTS, FANTOM_RATE);
	jit_.init(config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	WaveImage waves;
	if (!waves.take(&WAVE_SET_XV, roms))
		return false;
	const uint8_t *set = waves.data;
	id = wave_hash_add(id, set, FANTOM_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;

	flash.reset(new (std::nothrow) uint8_t[FANTOM_FLASH_SIZE]);
	wave_cells.reset(new (std::nothrow) uint16_t[FANTOM_WAVE_ROM_SIZE / 2]);
	sdram.reset(new (std::nothrow) uint8_t[FANTOM_SDRAM_SIZE]());
	if (wave_cells)
		for (size_t n = 0; n < FANTOM_WAVE_ROM_SIZE / 2; n++)
			wave_cells[n] = set[2 * n] | (set[2 * n + 1] << 8);
	if (!flash || !wave_cells || !sdram)
		return false;
	memcpy(flash.get(), roms->program_rom, FANTOM_FLASH_SIZE);
	wave.init(16, space_pulled_up, this);
	if (!wave.map_memory(0, 0x2000000, wave_cells.get(), FANTOM_WAVE_ROM_SIZE / 2, false))
		return false;
	for (int n = 0; n < FANTOM_SRJV80_SLOTS; n++)
		srjv80_[n].first = SRJV80_FIRST[n];
	for (int n = 0; n < FANTOM_SRX_SLOTS; n++)
		srx_[n].first = SRX_FIRST[n];

	Sh2::Bus bus =
	{
		bus_read8, bus_read16, nullptr, bus_write8, bus_write16, nullptr,
		nullptr, nullptr, bus_read_adc, bus_sci_tx, this
	};
	cpu.init(&bus);
	cpu.idle.enable();
	cpu.set_model(SH2_MODEL_SH7709);
	const Sh2::BusExt ext = { bus_read_port32, bus_write_port32, bus_dma_device_read, bus_dma_device_write, nullptr, bus_sci_txd };
	cpu.set_bus_ext(&ext);
	cpu.map(0x00000000, FANTOM_FLASH_SIZE, flash.get(), false);
	cpu.map(FANTOM_SDRAM_BASE, FANTOM_SDRAM_SIZE, sdram.get(), true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	fl.init_amd(flash.get(), FANTOM_FLASH_SIZE, FLASH_TOSHIBA, FLASH_TC58FVB321);
	fl.set_parameter_blocks(0x10000);
	eeprom.init(I2C_EEPROM_24C08_SIZE, I2C_EEPROM_24C08_PAGE);
	eeprom_default();
	lcdc.init(FANTOM_LCD_CLOCK, lcd_cse, nullptr, this);
	const Fdc37c78::Link fdc_link = { fdc_intrq, fdc_drq, this };
	fdc.init(FANTOM_CPU_CLOCK, &fdc_link);

	Xv::Link link = { xv_irq, xv_switches, xv_led, nullptr, this };
	return chip.init(&link, &jit_, &wave.bus, FANTOM_XV_CLOCK);
}

void Fantom::keyscan_reset()
{
	fifo_head_ = 0;
	fifo_count_ = 0;
	memset(fifo_, 0, sizeof(fifo_));
	latch_ = {};
	std::ranges::fill(contacts_, 0);
	memset(pending_, 0, sizeof(pending_));
	pending_count_ = 0;
	ticks_ = 0;
	tick_acc_ = 0;
}

void Fantom::reset()
{
	analog_out.reset();
	cpu_overshoot_ = 0;
	cycle_acc_ = 0;
	flash_ns_ = 0;
	frame_ = 0;
	stable_since_ = 0;
	code_flush_ = false;
	keyscan_reset();
	kbd_status_ = 0;
	kbd_count_ = 0;
	std::ranges::fill(kbd_held_, 0);
	memcpy(analog_, ANALOG_REST, sizeof(analog_));
	adsel_ = false;
	backlight_ = true;
	leds_ = 0;
	memset(led_level_, 0, sizeof(led_level_));
	lamps_set_ = false;
	encoder_acc_ = 0;
	dial_pending_ = 0;
	encoder_phase_ = 0;
	midi_.queue.reset();
	fl.reset();
	cpu.bypass(nullptr, false);
	chip.reset();
	cpu.reset();
	cpu.jit_flush();
	keyscan_int();
	lcdc.reset();
	fdc.reset(cpu.cycles);
	cpu.set_irq(SH2_IRQ3, false);
	sh7709_dreq(&cpu, 0, true);
	lcd_mark_ = cpu.cycles;
	lcd_acc_ = 0;
	sh7709_dreq(&cpu, 1, lcdc.cse);
	memcpy(vram_seen_, lcdc.vram.data(), sizeof(vram_seen_));
	lcd_generation_++;
}

/* ---------------------------------------------------------------- the frame */

bool Fantom::midi_take(void *user, int port, uint8_t byte)
{
	Fantom *b = static_cast<Fantom *>(user);
	(void)port;
	if (sh7709_sci_rx_room(&b->cpu, SH7709_IRDA) <= 0)
		return false;
	b->cpu.sci_rx(SH7709_IRDA, byte);
	return true;
}

/* the KEYBOARD port's bytes due, all at once */
void Fantom::keyboard_frame()
{
	MidiQueue *q = &midi_.queue;
	while (q->count[1] && q->events[1][q->head[1]].frame <= (uint32_t)frame_)
	{
		keyboard_midi(q->events[1][q->head[1]].byte);
		q->head[1] = (q->head[1] + 1) % MIDI_QUEUE_SIZE;
		q->count[1]--;
	}
}

void Fantom::step_encoder()
{
	if (dial_pending_ > 0)
	{
		encoder_phase_ = (encoder_phase_ + 1) & 3;
		if (!encoder_phase_)
			dial_pending_--;
	}
	else if (dial_pending_ < 0)
	{
		encoder_phase_ = (encoder_phase_ - 1) & 3;
		if (!encoder_phase_)
			dial_pending_++;
	}
}

/* what the glass shows, looked at every 10 ms: the VRAM and the registers that place it */
void Fantom::watch_display()
{
	if (frame_ % VRAM_CHECK_FRAMES)
		return;
	if (!memcmp(vram_seen_, lcdc.vram.data(), sizeof(vram_seen_)))
		return;
	memcpy(vram_seen_, lcdc.vram.data(), sizeof(vram_seen_));
	lcd_generation_++;
	stable_since_ = frame_;
}

void Fantom::run_frame()
{
	keyboard_frame();
	midi_.queue.deliver(frame_, midi_take, this);
	keyscan_frame();

	cycle_acc_ += FANTOM_CPU_CLOCK;
	const uint64_t cycles = cycle_acc_ / FANTOM_RATE;
	cycle_acc_ -= cycles * FANTOM_RATE;
	const int64_t target = (int64_t)cycles - cpu_overshoot_;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		const uint64_t event = lcdc.next_event();
		if (event != UINT64_MAX)
		{
			const uint64_t owed = event * FANTOM_CPU_CLOCK;
			uint64_t need = owed > lcd_acc_ ? (owed - lcd_acc_ + FANTOM_LCD_CLOCK - 1) / FANTOM_LCD_CLOCK : 1;
			if (need < LCD_SLICE_CYCLES)
				need = LCD_SLICE_CYCLES;
			if ((uint64_t)slice > need)
				slice = need;
		}
		const uint64_t fdc_event = fdc.next_event();
		if (fdc_event != UINT64_MAX)
		{
			const uint64_t need = fdc_event > cpu.cycles ? fdc_event - cpu.cycles : 1;
			if ((uint64_t)slice > need)
				slice = need;
		}
		ran += cpu.run(slice);
		lcd_sync();
		if (cpu.cycles >= fdc_event)
			fdc.advance(cpu.cycles);
	}
	cpu_overshoot_ = ran > target ? (uint32_t)(ran - target) : 0;
	if (code_flush_)
	{
		code_flush_ = false;
		cpu.jit_flush();
	}

	flash_ns_ += 1000000000ull;
	const uint64_t ns = flash_ns_ / FANTOM_RATE;
	flash_ns_ -= ns * FANTOM_RATE;
	if (fl.busy() && fl.advance(ns))
		flash_bypass();

	encoder_acc_ += FANTOM_ENCODER_HZ;
	if (encoder_acc_ >= FANTOM_RATE)
	{
		encoder_acc_ -= FANTOM_RATE;
		step_encoder();
	}

	chip.run_frame();
	watch_display();
	if (analog_out.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = chip.output(n);
		analog_out.run(words, chip.sample_rate());
	}
	frame_++;
}

/* settled: the glass still since the lamps were set, which the firmware does as it leaves its splash */
bool Fantom::idle() const
{
	return lcdc.lcdenb && lamps_set_ && frame_ - stable_since_ >= (uint64_t)FANTOM_RATE * FANTOM_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

/* the switch matrix as the XV numbers it: strobe SS0-SS3 times eight, plus the data line SD0-SD7 */
static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_REALTIME_4, 0 }, { SCEMU_BUTTON_STOP_PLAY, 1 }, { SCEMU_BUTTON_REC, 2 }, { SCEMU_BUTTON_MODE, 3 },
	{ SCEMU_BUTTON_MENU, 4 }, { SCEMU_BUTTON_LIST, 5 }, { SCEMU_BUTTON_FAVORITE_1, 6 }, { SCEMU_BUTTON_FAVORITE_5, 7 },
	{ SCEMU_BUTTON_REALTIME_3, 8 }, { SCEMU_BUTTON_FWD, 9 }, { SCEMU_BUTTON_RHYTHM, 10 }, { SCEMU_BUTTON_DEC, 11 },
	{ SCEMU_BUTTON_CURSOR_LEFT, 12 }, { SCEMU_BUTTON_SHIFT, 13 }, { SCEMU_BUTTON_FAVORITE_2, 14 }, { SCEMU_BUTTON_FAVORITE_6, 15 },
	{ SCEMU_BUTTON_REALTIME_2, 16 }, { SCEMU_BUTTON_BWD, 17 }, { SCEMU_BUTTON_ARPEGGIO, 18 }, { SCEMU_BUTTON_CURSOR_UP, 19 },
	{ SCEMU_BUTTON_CURSOR_DOWN, 20 }, { SCEMU_BUTTON_JUMP, 21 }, { SCEMU_BUTTON_FAVORITE_3, 22 }, { SCEMU_BUTTON_FAVORITE_7, 23 },
	{ SCEMU_BUTTON_REALTIME_1, 24 }, { SCEMU_BUTTON_RESET, 25 }, { SCEMU_BUTTON_D_BEAM, 26 }, { SCEMU_BUTTON_INC, 27 },
	{ SCEMU_BUTTON_CURSOR_RIGHT, 28 }, { SCEMU_BUTTON_EXIT, 29 }, { SCEMU_BUTTON_FAVORITE_4, 30 }, { SCEMU_BUTTON_FAVORITE_8, 31 },
};

void Fantom::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set_bits(&switches_, code, down);
}

void Fantom::dial(int steps)
{
	dial_pending_ += steps;
}

uint32_t Fantom::leds() const
{
	return leds_;
}

void Fantom::led_levels(uint8_t *levels, int count) const
{
	for (int n = 0; n < count; n++)
		levels[n] = n >= SCEMU_FANTOM_LED_COUNT || !((leds_ >> n) & 1) ? 0 : led_level_[n] ? led_level_[n] : 15;
}

bool Fantom::clear_memory()
{
	eeprom_default();
	memset(flash.get() + FANTOM_USER_BASE, 0xff, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	memset(flash.get() + FANTOM_SETTINGS_BASE, 0xff, FANTOM_SETTINGS_SIZE);
	cpu.jit_flush();
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Fantom::type = { Fantom::validate_roms, nullptr, Fantom::create };

std::unique_ptr<Board> Fantom::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Fantom> b(new (std::nothrow) Fantom());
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

uint64_t Fantom::frame() const
{
	return frame_;
}
uint64_t Fantom::rom_id() const
{
	return rom_id_;
}
uint32_t Fantom::sample_rate() const
{
	return chip.sample_rate();
}
int Fantom::output_count() const
{
	return FANTOM_OUTPUTS;
}

int32_t Fantom::output(int pair, int channel) const
{
	return analog_out.on ? analog_out.out[pair * 2 + channel] : chip.output(pair * 2 + channel);
}

analog::Stage *Fantom::analog()
{
	return &analog_out;
}

const char *Fantom::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	(void)drive;
	(void)kind;
	return set_floppy(media);
}

scemu_medium_kind_t Fantom::medium(int drive) const
{
	(void)drive;
	return fdc.has_disk() ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
}

MidiQueue *Fantom::midi()
{
	return &midi_.queue;
}

void Fantom::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_.set_out(fn, user);
}

const scemu_lcd_t *Fantom::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	lcd_view_.display_on = lcdc.lcdenb;
	return &lcd_view_;
}

/* the panel is switched on by LCDENB; dark without it, as MAME draws it */
bool Fantom::bitmap(uint8_t *frame)
{
	if (!lcdc.lcdenb)
		memset(frame, 0, (size_t)SCEMU_BITMAP_MAX_WIDTH * SCEMU_BITMAP_MAX_HEIGHT);
	else
		lcdc.render(frame, SCEMU_BITMAP_MAX_WIDTH, SCEMU_BITMAP_MAX_WIDTH, SCEMU_BITMAP_MAX_HEIGHT);
	return true;
}

uint32_t Fantom::bitmap_generation() const
{
	return lcd_generation_ * 2 + lcdc.lcdenb;
}

scemu_display_kind_t Fantom::display_kind() const
{
	return SCEMU_DISPLAY_GRAPHIC;
}

core::Size Fantom::bitmap_size() const
{
	return { SCEMU_BITMAP_MAX_WIDTH, SCEMU_BITMAP_MAX_HEIGHT };
}

/* the memory blank, and the machine started again from it to its play page */
bool Fantom::factory_reset()
{
	clear_memory();
	reset();
	const uint64_t limit = (uint64_t)FANTOM_RATE * 60;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* the memory: the EEPROM's 1 KB, the flash's top half, where the firmware keeps its user data, then the boot block's
 * last two sectors, its settings (the system's at 00E000); a memory without them, as saved before, still loads */
constexpr uint32_t FANTOM_NVRAM_OLD = FANTOM_EEPROM_SIZE + FANTOM_FLASH_SIZE - FANTOM_USER_BASE;

size_t Fantom::nvram_size() const
{
	return FANTOM_NVRAM_OLD + FANTOM_SETTINGS_SIZE;
}

bool Fantom::nvram_fits(size_t size) const
{
	return size == nvram_size() || size == FANTOM_NVRAM_OLD;
}

size_t Fantom::nvram_get(void *buffer, size_t size) const
{
	if (size < nvram_size())
		return 0;
	uint8_t *d = static_cast<uint8_t *>(buffer);
	memcpy(d, eeprom.data.data(), FANTOM_EEPROM_SIZE);
	memcpy(d + FANTOM_EEPROM_SIZE, flash.get() + FANTOM_USER_BASE, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	memcpy(d + FANTOM_NVRAM_OLD, flash.get() + FANTOM_SETTINGS_BASE, FANTOM_SETTINGS_SIZE);
	return nvram_size();
}

bool Fantom::nvram_set(const void *buffer, size_t size)
{
	if (!nvram_fits(size))
		return false;
	const uint8_t *d = static_cast<const uint8_t *>(buffer);
	memcpy(eeprom.data.data(), d, FANTOM_EEPROM_SIZE);
	memcpy(flash.get() + FANTOM_USER_BASE, d + FANTOM_EEPROM_SIZE, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	if (size > FANTOM_NVRAM_OLD)
		memcpy(flash.get() + FANTOM_SETTINGS_BASE, d + FANTOM_NVRAM_OLD, FANTOM_SETTINGS_SIZE);
	else
		memset(flash.get() + FANTOM_SETTINGS_BASE, 0xff, FANTOM_SETTINGS_SIZE);
	cpu.jit_flush();
	return true;
}

static bool system_record(const uint8_t *record)
{
	return !memcmp(record, SYSTEM_FACTORY_RECORD, 0x10) && !memcmp(record + SYSTEM_RECORD_SIZE - 0x10, SYSTEM_FACTORY_RECORD, 0x10);
}

int Fantom::unit_setting(const char *key) const
{
	if (strcmp(key, "tx_edit"))
		return -1;
	const uint8_t *record = flash.get() + SYSTEM_RECORD;
	return ((system_record(record) ? record : SYSTEM_FACTORY_RECORD)[SYSTEM_TX_EDIT] & 0x80) != 0;
}

const char *Fantom::set_unit_setting(const char *key, int value)
{
	if (strcmp(key, "tx_edit"))
		return "the machine keeps no such setting";
	if (value < 0 || value > 1)
		return "the value is out of the setting's range";
	uint8_t *record = flash.get() + SYSTEM_RECORD;
	if (!system_record(record))
		memcpy(record, SYSTEM_FACTORY_RECORD, SYSTEM_RECORD_SIZE);
	record[SYSTEM_TX_EDIT] = (uint8_t)(value ? record[SYSTEM_TX_EDIT] | 0x80 : record[SYSTEM_TX_EDIT] & ~0x80);
	cpu.jit_flush();
	return nullptr;
}

/* ---------------------------------------------------------------- the state */

bool Fantom::state_restored(void *user)
{
	Fantom *b = static_cast<Fantom *>(user);
	b->cpu.bypass(b->flash.get(), !b->fl.in_array());
	b->cpu.jit_flush();
	b->backlight_ = !((b->cpu.z.pcr[SH7709_PORT_D] & 3) == 1 && !(b->cpu.z.pdr[SH7709_PORT_D] & 1));
	b->lcd_mark_ = b->cpu.cycles;
	b->lcd_generation_++;
	return true;
}

void Fantom::state_register(StateRegistry *reg)
{
	reg->chunk("BRFA");
	reg->var(1, cpu_overshoot_);
	reg->var(2, cycle_acc_);
	reg->var(3, flash_ns_);
	reg->var(4, lcd_acc_);
	reg->field(5, fifo_, FANTOM_KEY_FIFO, &fifo_[0].status);
	reg->field(6, fifo_, FANTOM_KEY_FIFO, &fifo_[0].key);
	reg->field(7, fifo_, FANTOM_KEY_FIFO, &fifo_[0].time);
	reg->var(8, fifo_head_);
	reg->var(9, fifo_count_);
	reg->var(10, latch_.status);
	reg->var(11, latch_.key);
	reg->var(12, latch_.time);
	reg->array(13, contacts_);
	reg->field(14, pending_, FANTOM_PENDING, &pending_[0].when);
	reg->field(15, pending_, FANTOM_PENDING, &pending_[0].key);
	reg->field(16, pending_, FANTOM_PENDING, &pending_[0].contact);
	reg->field(17, pending_, FANTOM_PENDING, &pending_[0].state);
	reg->var(18, pending_count_);
	reg->var(19, ticks_);
	reg->var(20, tick_acc_);
	reg->var(21, kbd_status_);
	reg->array(22, kbd_data_);
	reg->var(23, kbd_count_);
	reg->array(24, kbd_held_);
	reg->array(25, analog_);
	reg->flag(26, adsel_);
	reg->var(27, switches_);
	reg->var(28, leds_);
	reg->flag(29, lamps_set_);
	reg->var(30, encoder_acc_);
	reg->var(31, dial_pending_);
	reg->var(32, encoder_phase_);
	reg->var(33, frame_);
	reg->var(34, stable_since_);
	reg->array(35, vram_seen_);
	reg->array(state_hint(36), led_level_);

	reg->chunk("SH3 ");
	cpu.state(reg);

	reg->chunk("SDRM");
	reg->block(1, sdram.get(), FANTOM_SDRAM_SIZE);

	reg->chunk("FLSD");
	reg->block(1, flash.get(), FANTOM_FLASH_SIZE);
	reg->chunk("FLSH");
	fl.state(reg);

	reg->chunk("EEPR");
	eeprom.state(reg);

	reg->chunk("XV1 ");
	chip.state(reg);

	reg->chunk("LCDC");
	lcdc.state(reg);

	reg->chunk("FDC ");
	fdc.state(reg);

	reg->chunk("MIDI");
	midi_.queue.state(reg);

	reg->after_load(state_restored, this);
}

void Fantom::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&cpu, address & 0x1fffffffu, buffer, count);
		return;
	}
	wave.peek(address, buffer, count, width);
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_FANTOM[] = { { "OUTPUT A", "a", true, false }, { "OUTPUT B", "b", true, false } };
const scemu_midi_port_t MIDI_IN_FANTOM[] = { { "MIDI IN", "in" }, { "KEYBOARD", "keys" } };

/* OUTPUT A R's contacts join its tail to L's tip and ring while it is empty */
const scemu_jack_t OUT_JACKS_FANTOM[] = {
	{ "OUTPUT A (MIX) L (MONO)", "out-a-l", 0, 0, 1, 0.50019 },
	{ "OUTPUT A (MIX) R", "out-a-r", 0, 1, -1 },
	{ "OUTPUT B L", "out-b-l", 1, 0, -1 },
	{ "OUTPUT B R", "out-b-r", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 21, { SCEMU_MODEL("fantom", "Fantom", "Fantom"), .emulated = true, .headless = false,
		  .sockets = { .srjv80 = FANTOM_SRJV80_SLOTS, .srx = FANTOM_SRX_SLOTS, .floppy_drives = 1 }, SCEMU_PAIRS(OUT_FANTOM, 2),
		  SCEMU_OUT_JACKS(OUT_JACKS_FANTOM), SCEMU_MIDI(MIDI_IN_FANTOM, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants) },
	  &Fantom::type, 21, 0, 0, true, false, false },
};

}

extern const Models fantom_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
