#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"
#include "core/midi.h"

#define KEYSCAN_BASE 0x10000000u
#define FDC_BASE 0x14000000u
#define XV_BASE 0x18000000u
#define LCDC_BASE 0x18008000u
#define AREA6_END 0x18010000u
#define XV_WINDOW 0x200u

#define SRJV80_SLOT_MAX 0x800000u
#define SRX_SLOT_SIZE 0x2000000u
#define SRJV80_CELLS 0x800000u
#define SRX_CELLS 0x1000000u

#define KEY_COUNT 76
#define KEY_FIRST_NOTE 28
#define TIME_BITS 14
/* a key let go, its contacts apart by what the firmware sends as note off velocity 64 */
#define RELEASE_TRAVEL 158u
#define LCD_SLICE_CYCLES 16u
#define VRAM_CHECK_FRAMES 441u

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
#define CALIBRATION_AT 0x3e0u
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

const char *fantom_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != FANTOM_FLASH_SIZE)
		return "program flash must be 4 MB";
	return wave_set_check(&WAVE_SET_XV, roms);
}

/* ---------------------------------------------------------------- the wave space */

static void update_rom_id(fantom_t *b)
{
	uint64_t id = b->base_id;
	for (int n = 0; n < FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS; n++)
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
		return slot >= 0 && slot < FANTOM_SRJV80_SLOTS ? slot : -1;
	if (kind == SCEMU_SLOT_SRX)
		return slot >= 0 && slot < FANTOM_SRX_SLOTS ? FANTOM_SRJV80_SLOTS + slot : -1;
	return -1;
}

const char *fantom_set_board(fantom_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int index = slot_index(kind, slot);
	if (index < 0)
		return "no such socket";
	const bool srx = kind == SCEMU_SLOT_SRX;
	fantom_slot_t *s = srx ? &b->srx[slot] : &b->srjv80[slot];
	if (image && (srx ? size != SRX_SLOT_SIZE : (size < 0x200000 || size > SRJV80_SLOT_MAX || (size & 0x7ffff))))
		return srx ? "SRX boards are 32 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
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
		wave_map_board(&b->wave, s->first, srx ? SRX_CELLS : SRJV80_CELLS, s->image, size, srx);
		b->board_present[index] = true;
		b->board_id[index] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id(b);
	return NULL;
}

bool fantom_has_board(const fantom_t *b, scemu_slot_kind_t kind, int slot)
{
	const int index = slot_index(kind, slot);
	return index >= 0 && b->board_present[index];
}

static void eeprom_default(fantom_t *b)
{
	memset(b->eeprom.data, 0xff, FANTOM_EEPROM_SIZE);
	memcpy(b->eeprom.data + CALIBRATION_AT, CALIBRATION, sizeof(CALIBRATION));
}

/* ---------------------------------------------------------------- the key scan */

static void keyscan_int(fantom_t *b)
{
	sh2_set_irq(&b->cpu, SH2_IRQ2, b->fifo_count != 0);
}

static void keyscan_push(fantom_t *b, uint8_t status, uint8_t key)
{
	if (b->fifo_count >= FANTOM_KEY_FIFO)
		return;
	fantom_key_event_t *e = &b->fifo[(b->fifo_head + b->fifo_count) % FANTOM_KEY_FIFO];
	e->status = status;
	e->key = key;
	e->time = (uint16_t)(b->ticks & ((1u << TIME_BITS) - 1));
	b->fifo_count++;
	keyscan_int(b);
}

static void contact_w(fantom_t *b, int key, int contact, int state)
{
	const uint8_t mask = (uint8_t)(1u << contact);
	const uint8_t contacts = (uint8_t)((b->contacts[key] & ~mask) | (state ? mask : 0));
	if (contacts == b->contacts[key])
		return;
	b->contacts[key] = contacts;
	keyscan_push(b, (uint8_t)(0x40 | (contacts << 4)), (uint8_t)key);
}

/* A key's contacts change one after the other, each after the last of that key's still to come: a key let go while
 * its second contact is on its way closes it first, so a press is never left half undone. */
static void keyscan_queue(fantom_t *b, uint32_t when, int key, int contact, int state)
{
	if (b->pending_count >= FANTOM_PENDING)
		return;
	fantom_contact_t *p = &b->pending[b->pending_count++];
	p->when = when;
	p->key = (uint8_t)key;
	p->contact = (uint8_t)contact;
	p->state = (uint8_t)state;
}

void fantom_key(fantom_t *b, int key, bool down, uint32_t travel)
{
	if (key < 0 || key >= FANTOM_KEYS)
		return;
	uint32_t at = b->ticks;
	for (uint16_t n = 0; n < b->pending_count; n++)
		if (b->pending[n].key == key && b->pending[n].when > at)
			at = b->pending[n].when;
	if (at == b->ticks)
		contact_w(b, key, down ? 0 : 1, down);
	else
		keyscan_queue(b, at, key, down ? 0 : 1, down);
	keyscan_queue(b, at + travel, key, down ? 1 : 0, down);
}

/* the contacts whose time has come, in the order they were set going; a key's own come in time order */
static void keyscan_travel(fantom_t *b)
{
	uint16_t kept = 0;
	for (uint16_t n = 0; n < b->pending_count; n++)
	{
		const fantom_contact_t p = b->pending[n];
		if (p.when <= b->ticks)
			contact_w(b, p.key, p.contact, p.state);
		else
			b->pending[kept++] = p;
	}
	if (kept != b->pending_count)
	{
		memset(b->pending + kept, 0, (size_t)(b->pending_count - kept) * sizeof(b->pending[0]));
		b->pending_count = kept;
	}
}

static void keyscan_frame(fantom_t *b)
{
	b->tick_acc += FANTOM_KEYSCAN_HZ;
	while (b->tick_acc >= FANTOM_RATE)
	{
		b->tick_acc -= FANTOM_RATE;
		b->ticks++;
		if (!(b->ticks & ((1u << TIME_BITS) - 1)))
			keyscan_push(b, 0x04, 0);
		if (b->pending_count)
			keyscan_travel(b);
	}
}

static uint16_t keyscan_read(fantom_t *b, uint32_t offset)
{
	if (offset & 2)
		return b->latch.time;
	if (b->fifo_count)
	{
		b->latch = b->fifo[b->fifo_head];
		memset(&b->fifo[b->fifo_head], 0, sizeof(b->fifo[0]));
		b->fifo_head = (uint8_t)((b->fifo_head + 1) % FANTOM_KEY_FIFO);
		b->fifo_count--;
	}
	else
		memset(&b->latch, 0, sizeof(b->latch));
	keyscan_int(b);
	return (uint16_t)((b->latch.status << 8) | b->latch.key);
}

/* ---------------------------------------------------------------- the KEYBOARD port */

static uint16_t ten_bits(uint8_t value)
{
	return (uint16_t)((value * 0x3ffu + 63) / 127);
}

static bool held(const fantom_t *b, int key)
{
	return (b->kbd_held[key >> 3] >> (key & 7)) & 1;
}

static void set_held(fantom_t *b, int key, bool on)
{
	if (on)
		b->kbd_held[key >> 3] |= (uint8_t)(1u << (key & 7));
	else
		b->kbd_held[key >> 3] &= (uint8_t)~(1u << (key & 7));
}

static void keyboard_note(fantom_t *b, uint8_t note, uint8_t velocity)
{
	const int key = note - KEY_FIRST_NOTE;
	if (key < 0 || key >= KEY_COUNT)
		return;
	if (velocity && !held(b, key))
	{
		set_held(b, key, true);
		static const uint16_t BLACK = 0x54a;
		fantom_key(b, key, true, VELOCITY_TRAVEL[(BLACK >> (note % 12)) & 1][velocity]);
	}
	else if (!velocity && held(b, key))
	{
		set_held(b, key, false);
		fantom_key(b, key, false, RELEASE_TRAVEL);
	}
}

static void keyboard_control(fantom_t *b, uint8_t control, uint8_t value)
{
	switch (control)
	{
	case 1:  b->analog[AN_MOD] = ten_bits(value); break;
	case 4:  b->analog[AN_CTL1] = ten_bits(value); break;
	case 11: b->analog[AN_CTL2] = ten_bits(value); break;
	case 16: case 17: case 18: case 19:
		b->analog[AN_VR1 + control - 16] = ten_bits(value);
		break;
	case 20: b->analog[AN_DBEAM] = ten_bits(value); break;
	case 64: b->analog[AN_HOLD] = ten_bits(value); break;
	case 123:
		for (int key = 0; key < KEY_COUNT; key++)
			if (held(b, key))
				keyboard_note(b, (uint8_t)(key + KEY_FIRST_NOTE), 0);
		break;
	default: break;
	}
}

void fantom_keyboard_midi(fantom_t *b, uint8_t byte)
{
	if (byte >= 0xf8)
		return;
	if (byte & 0x80)
	{
		b->kbd_status = byte < 0xf0 ? byte : 0;
		b->kbd_count = 0;
		return;
	}
	if (!b->kbd_status)
		return;
	b->kbd_data[b->kbd_count++] = byte;
	const uint8_t kind = b->kbd_status & 0xf0;
	const int need = midi_message_length(kind) - 1;
	if (b->kbd_count < need)
		return;
	b->kbd_count = 0;
	switch (kind)
	{
	case 0x80: keyboard_note(b, b->kbd_data[0], 0); break;
	case 0x90: keyboard_note(b, b->kbd_data[0], b->kbd_data[1]); break;
	case 0xb0: keyboard_control(b, b->kbd_data[0], b->kbd_data[1]); break;
	case 0xd0: b->analog[AN_AFTER] = ten_bits(b->kbd_data[0]); break;
	case 0xe0: b->analog[AN_BEND] = (uint16_t)(((b->kbd_data[1] << 7) | b->kbd_data[0]) >> 4); break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the ports and the A/D inputs */

static uint32_t bus_read_port32(void *user, int port)
{
	const fantom_t *b = user;
	if (port == SH7709_PORT_C)
		return 0x3fu | ((uint32_t)i2c_eeprom_read_sda(&b->eeprom) << 7);
	if (port == SH7709_PORT_F)
	{
		/* ENCA, ENCB through a turn from rest: 11, 01, 00, 10 */
		static const uint8_t phases[4] = { 0x3, 0x1, 0x0, 0x2 };
		return 0xfcu | phases[b->encoder_phase];
	}
	/* PTE1, the flash's ready line */
	if (port == SH7709_PORT_E)
		return flash_busy(&b->fl) ? 0 : 0x02u;
	return 0;
}

static void bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl)
{
	fantom_t *b = user;
	if (port == SH7709_PORT_C)
	{
		const bool sda_out = ((ctrl >> 14) & 3) == 1;
		const bool scl_out = ((ctrl >> 12) & 3) == 1;
		i2c_eeprom_write_sda(&b->eeprom, sda_out ? (int)((data >> 7) & 1) : 1);
		i2c_eeprom_write_scl(&b->eeprom, scl_out ? (int)((data >> 6) & 1) : 1);
	}
	else if (port == SH7709_PORT_E)
		flash_set_vid(&b->fl, ((ctrl >> 6) & 3) == 1 && ((data >> 3) & 1));
	else if (port == SH7709_PORT_D)
	{
		b->adsel = (data >> 7) & 1;
		const bool lit = !((ctrl & 3) == 1 && !(data & 1));
		if (lit != b->backlight)
		{
			b->backlight = lit;
			b->lcd_generation++;
		}
	}
}

/* PTD0 switches the backlight's inverter: dark while it drives low, lit from reset, while the pin is an input */
bool fantom_backlight(const fantom_t *b)
{
	return b->backlight;
}

static uint16_t bus_read_adc(void *user, int channel)
{
	const fantom_t *b = user;
	switch (channel)
	{
	case 5:  return b->analog[b->adsel ? AN_CTL2 : AN_CTL1];
	case 6:  return b->analog[b->adsel ? AN_VR2 : AN_VR1];
	case 7:  return b->analog[b->adsel ? AN_VR4 : AN_VR3];
	default: return b->analog[channel & 7];
	}
}

/* the SCI's TxD drives the D-Beam's emitter and, inverted, ADTRG */
static void bus_sci_txd(void *user, int channel, bool level)
{
	fantom_t *b = user;
	if (channel == SH7709_SCI)
		sh7709_adtrg(&b->cpu, !level);
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	fantom_t *b = user;
	if (b->midi_out && channel == SH7709_IRDA)
		b->midi_out(0, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- the M66273 in step with the CPU */

static void lcd_sync(fantom_t *b)
{
	const uint64_t now = b->cpu.cycles;
	b->lcd_acc += (now - b->lcd_mark) * FANTOM_LCD_CLOCK;
	b->lcd_mark = now;
	const uint64_t clocks = b->lcd_acc / FANTOM_CPU_CLOCK;
	b->lcd_acc -= clocks * FANTOM_CPU_CLOCK;
	if (clocks)
		m66273_advance(&b->lcdc, clocks);
}

/* XLCDCCSE through IC15 is DREQ1: the request stands while CSE is low */
static void lcd_cse(void *user, bool state)
{
	fantom_t *b = user;
	sh7709_dreq(&b->cpu, 1, state);
}

/* ---------------------------------------------------------------- the floppy controller */

/* INTRQ is IRQ3; DRQ is DREQ0, low while the controller requests */
static void fdc_intrq(void *user, bool state)
{
	fantom_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ3, state);
}

static void fdc_drq(void *user, bool state)
{
	fantom_t *b = user;
	sh7709_dreq(&b->cpu, 0, !state);
}

/* DACK0 in a single address transfer: the FIFO's byte */
static uint32_t bus_dma_device_read(void *user, int channel, int width)
{
	fantom_t *b = user;
	(void)width;
	return channel == 0 ? fdc37c78_dma_read(&b->fdc, b->cpu.cycles) : 0;
}

static void bus_dma_device_write(void *user, int channel, int width, uint32_t data)
{
	fantom_t *b = user;
	(void)width;
	if (channel == 0)
		fdc37c78_dma_write(&b->fdc, (uint8_t)data, b->cpu.cycles);
}

const char *fantom_set_floppy(fantom_t *b, const media_t *media)
{
	return fdc37c78_insert(&b->fdc, media, b->cpu.cycles);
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

static uint8_t lcdc_read(fantom_t *b, uint32_t offset)
{
	if (offset >= M66273_VRAM_SIZE)
		lcd_sync(b);
	return m66273_read(&b->lcdc, offset);
}

static void lcdc_write(fantom_t *b, uint32_t offset, uint8_t data)
{
	if (offset >= M66273_VRAM_SIZE)
		lcd_sync(b);
	m66273_write(&b->lcdc, offset, data);
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	fantom_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH:   return (uint8_t)(flash_read(&b->fl, offset) >> ((offset & 1) ? 0 : 8));
	case DEV_KEYSCAN: return (uint8_t)(keyscan_read(b, offset & ~1u) >> ((offset & 1) ? 0 : 8));
	case DEV_FDC:     return fdc37c78_read(&b->fdc, offset, b->cpu.cycles);
	case DEV_XV:      return xv_read(&b->chip, offset);
	case DEV_LCDC:    return lcdc_read(b, offset);
	default:          return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	fantom_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH:   return flash_read(&b->fl, offset);
	case DEV_KEYSCAN: return keyscan_read(b, offset);
	case DEV_NONE:    return 0;
	default:
	{
		const unsigned hi = bus_read8(user, address);
		return (uint16_t)((hi << 8) | bus_read8(user, address + 1));
	}
	}
}

static void flash_bypass(fantom_t *b)
{
	if (sh2_bypass(&b->cpu, b->flash, !flash_in_array(&b->fl)))
		sh2_jit_remap(&b->cpu);
	if (b->fl.erased)
	{
		b->fl.erased = false;
		b->code_flush = true;
	}
}

static void flash_bus_write(fantom_t *b, uint32_t offset, uint16_t data)
{
	flash_write(&b->fl, offset, data);
	flash_bypass(b);
	sh2_jit_written(&b->cpu, offset & ~1u, 2);
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	fantom_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH: flash_bus_write(b, offset, (uint16_t)(data * 0x101)); break;
	case DEV_FDC:   fdc37c78_write(&b->fdc, offset, data, b->cpu.cycles); break;
	case DEV_XV:    xv_write(&b->chip, offset, data); break;
	case DEV_LCDC:  lcdc_write(b, offset, data); break;
	default:        break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	fantom_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_FLASH: flash_bus_write(b, offset, data); break;
	case DEV_NONE:  break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
		break;
	}
}

/* ---------------------------------------------------------------- the XV's wiring */

static void xv_irq(void *user, bool state)
{
	fantom_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ0, state);
}

static uint64_t xv_switches(void *user)
{
	return ((const fantom_t *)user)->switches;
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
static void xv_led(void *user, unsigned number, uint8_t level)
{
	fantom_t *b = user;
	const unsigned strobe = number >> 3, line = number & 7;
	if (strobe >= 4 || line >= 3 || LEDS[strobe][line] < 0)
		return;
	const uint32_t bit = 1u << LEDS[strobe][line];
	b->leds = level ? b->leds | bit : b->leds & ~bit;
	if (!b->lamps_set)
		b->stable_since = b->frame;
	b->lamps_set = true;
}

/* ---------------------------------------------------------------- lifetime */

bool fantom_init(fantom_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->stage, &xv_out_circuits[XV_OUT_FANTOM], &b->stage_model);
	midi_queue_init(&b->midi, FANTOM_MIDI_PORTS, FANTOM_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	uint8_t *owned;
	const uint8_t *wave = wave_set_take(&WAVE_SET_XV, roms, &owned);
	if (!wave)
		return false;
	id = wave_hash_add(id, wave, FANTOM_WAVE_ROM_SIZE);
	b->base_id = id;
	b->rom_id = id;

	b->flash = malloc(FANTOM_FLASH_SIZE);
	b->wave_cells = malloc(FANTOM_WAVE_ROM_SIZE);
	b->sdram = calloc(1, FANTOM_SDRAM_SIZE);
	if (b->wave_cells)
		for (size_t n = 0; n < FANTOM_WAVE_ROM_SIZE / 2; n++)
			b->wave_cells[n] = (uint16_t)(wave[2 * n] | (wave[2 * n + 1] << 8));
	free(owned);
	if (!b->flash || !b->wave_cells || !b->sdram)
		return false;
	memcpy(b->flash, roms->program_rom, FANTOM_FLASH_SIZE);
	space_init(&b->wave, 16, space_pulled_up, b);
	if (!space_map_memory(&b->wave, 0, 0x2000000, b->wave_cells, FANTOM_WAVE_ROM_SIZE / 2, false))
		return false;
	for (int n = 0; n < FANTOM_SRJV80_SLOTS; n++)
		b->srjv80[n].first = SRJV80_FIRST[n];
	for (int n = 0; n < FANTOM_SRX_SLOTS; n++)
		b->srx[n].first = SRX_FIRST[n];

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		NULL, NULL, bus_read_adc, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_set_model(&b->cpu, SH2_MODEL_SH7709);
	const sh2_bus_ext_t ext = { bus_read_port32, bus_write_port32, bus_dma_device_read, bus_dma_device_write, NULL, bus_sci_txd };
	sh2_set_bus_ext(&b->cpu, &ext);
	sh2_map(&b->cpu, 0x00000000, FANTOM_FLASH_SIZE, b->flash, false);
	sh2_map(&b->cpu, FANTOM_SDRAM_BASE, FANTOM_SDRAM_SIZE, b->sdram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	flash_init_amd(&b->fl, b->flash, FANTOM_FLASH_SIZE, FLASH_TOSHIBA, FLASH_TC58FVB321);
	flash_set_parameter_blocks(&b->fl, 0x10000);
	i2c_eeprom_init(&b->eeprom, I2C_EEPROM_24C08_SIZE, I2C_EEPROM_24C08_PAGE);
	eeprom_default(b);
	m66273_init(&b->lcdc, FANTOM_LCD_CLOCK, lcd_cse, NULL, b);
	const fdc37c78_link_t fdc_link = { fdc_intrq, fdc_drq, b };
	fdc37c78_init(&b->fdc, FANTOM_CPU_CLOCK, &fdc_link);

	xv_link_t link = { xv_irq, xv_switches, xv_led, NULL, b };
	return xv_init(&b->chip, &link, &b->jit, &b->wave.bus, FANTOM_XV_CLOCK);
}

void fantom_release(fantom_t *b)
{
	sh2_jit_detach(&b->cpu);
	xv_release(&b->chip);
	for (int n = 0; n < FANTOM_SRJV80_SLOTS; n++)
		free(b->srjv80[n].image);
	for (int n = 0; n < FANTOM_SRX_SLOTS; n++)
		free(b->srx[n].image);
	memset(b->srjv80, 0, sizeof(b->srjv80));
	memset(b->srx, 0, sizeof(b->srx));
	free(b->sdram);
	free(b->wave_cells);
	free(b->flash);
	b->sdram = NULL;
	b->wave_cells = NULL;
	b->flash = NULL;
}

static void keyscan_reset(fantom_t *b)
{
	b->fifo_head = 0;
	b->fifo_count = 0;
	memset(b->fifo, 0, sizeof(b->fifo));
	memset(&b->latch, 0, sizeof(b->latch));
	memset(b->contacts, 0, sizeof(b->contacts));
	memset(b->pending, 0, sizeof(b->pending));
	b->pending_count = 0;
	b->ticks = 0;
	b->tick_acc = 0;
}

void fantom_reset(fantom_t *b)
{
	analog_stage_reset(&b->stage);
	b->cpu_overshoot = 0;
	b->cycle_acc = 0;
	b->flash_ns = 0;
	b->frame = 0;
	b->stable_since = 0;
	b->code_flush = false;
	keyscan_reset(b);
	b->kbd_status = 0;
	b->kbd_count = 0;
	memset(b->kbd_held, 0, sizeof(b->kbd_held));
	memcpy(b->analog, ANALOG_REST, sizeof(b->analog));
	b->adsel = false;
	b->backlight = true;
	b->leds = 0;
	b->lamps_set = false;
	b->encoder_acc = 0;
	b->dial_pending = 0;
	b->encoder_phase = 0;
	midi_queue_reset(&b->midi);
	flash_reset(&b->fl);
	sh2_bypass(&b->cpu, NULL, false);
	xv_reset(&b->chip);
	sh2_reset(&b->cpu);
	sh2_jit_flush(&b->cpu);
	keyscan_int(b);
	m66273_reset(&b->lcdc);
	fdc37c78_reset(&b->fdc, b->cpu.cycles);
	sh2_set_irq(&b->cpu, SH2_IRQ3, false);
	sh7709_dreq(&b->cpu, 0, true);
	b->lcd_mark = b->cpu.cycles;
	b->lcd_acc = 0;
	sh7709_dreq(&b->cpu, 1, m66273_cse(&b->lcdc));
	memcpy(b->vram_seen, b->lcdc.vram, sizeof(b->vram_seen));
	b->lcd_generation++;
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	fantom_t *b = user;
	(void)port;
	if (sh7709_sci_rx_room(&b->cpu, SH7709_IRDA) <= 0)
		return false;
	sh2_sci_rx(&b->cpu, SH7709_IRDA, byte);
	return true;
}

/* the KEYBOARD port's bytes due, all at once */
static void keyboard_frame(fantom_t *b)
{
	midi_queue_t *q = &b->midi;
	while (q->count[1] && q->events[1][q->head[1]].frame <= (uint32_t)b->frame)
	{
		fantom_keyboard_midi(b, q->events[1][q->head[1]].byte);
		q->head[1] = (q->head[1] + 1) % MIDI_QUEUE_SIZE;
		q->count[1]--;
	}
}

static void step_encoder(fantom_t *b)
{
	if (b->dial_pending > 0)
	{
		b->encoder_phase = (uint8_t)((b->encoder_phase + 1) & 3);
		if (!b->encoder_phase)
			b->dial_pending--;
	}
	else if (b->dial_pending < 0)
	{
		b->encoder_phase = (uint8_t)((b->encoder_phase - 1) & 3);
		if (!b->encoder_phase)
			b->dial_pending++;
	}
}

/* what the glass shows, looked at every 10 ms: the VRAM and the registers that place it */
static void watch_display(fantom_t *b)
{
	if (b->frame % VRAM_CHECK_FRAMES)
		return;
	if (!memcmp(b->vram_seen, b->lcdc.vram, sizeof(b->vram_seen)))
		return;
	memcpy(b->vram_seen, b->lcdc.vram, sizeof(b->vram_seen));
	b->lcd_generation++;
	b->stable_since = b->frame;
}

void fantom_run_frame(fantom_t *b)
{
	keyboard_frame(b);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
	keyscan_frame(b);

	b->cycle_acc += FANTOM_CPU_CLOCK;
	const uint64_t cycles = b->cycle_acc / FANTOM_RATE;
	b->cycle_acc -= cycles * FANTOM_RATE;
	const int64_t target = (int64_t)cycles - b->cpu_overshoot;
	int64_t ran = 0;
	while (ran < target)
	{
		int64_t slice = target - ran;
		const uint64_t event = m66273_next_event(&b->lcdc);
		if (event != UINT64_MAX)
		{
			const uint64_t owed = event * FANTOM_CPU_CLOCK;
			uint64_t need = owed > b->lcd_acc ? (owed - b->lcd_acc + FANTOM_LCD_CLOCK - 1) / FANTOM_LCD_CLOCK : 1;
			if (need < LCD_SLICE_CYCLES)
				need = LCD_SLICE_CYCLES;
			if ((uint64_t)slice > need)
				slice = (int64_t)need;
		}
		const uint64_t fdc_event = fdc37c78_next_event(&b->fdc);
		if (fdc_event != UINT64_MAX)
		{
			const uint64_t need = fdc_event > b->cpu.cycles ? fdc_event - b->cpu.cycles : 1;
			if ((uint64_t)slice > need)
				slice = (int64_t)need;
		}
		ran += sh2_run(&b->cpu, (int)slice);
		lcd_sync(b);
		if (b->cpu.cycles >= fdc_event)
			fdc37c78_advance(&b->fdc, b->cpu.cycles);
	}
	b->cpu_overshoot = ran > target ? (uint32_t)(ran - target) : 0;
	if (b->code_flush)
	{
		b->code_flush = false;
		sh2_jit_flush(&b->cpu);
	}

	b->flash_ns += 1000000000ull;
	const uint64_t ns = b->flash_ns / FANTOM_RATE;
	b->flash_ns -= ns * FANTOM_RATE;
	if (flash_busy(&b->fl) && flash_advance(&b->fl, ns))
		flash_bypass(b);

	b->encoder_acc += FANTOM_ENCODER_HZ;
	if (b->encoder_acc >= FANTOM_RATE)
	{
		b->encoder_acc -= FANTOM_RATE;
		step_encoder(b);
	}

	xv_run_frame(&b->chip);
	watch_display(b);
	if (b->stage.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = xv_output(&b->chip, n);
		analog_stage_run(&b->stage, words, xv_sample_rate(&b->chip));
	}
	b->frame++;
}

/* settled: the glass still since the lamps were set, which the firmware does as it leaves its splash */
bool fantom_idle(const fantom_t *b)
{
	return b->lcdc.lcdenb && b->lamps_set && b->frame - b->stable_since >= (uint64_t)FANTOM_RATE * FANTOM_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

/* the switch matrix as the XV numbers it: strobe SS0-SS3 times eight, plus the data line SD0-SD7 */
static const matrix_key_t KEYS[] =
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

void fantom_button(fantom_t *b, scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set_bits(&b->switches, code, down);
}

void fantom_dial(fantom_t *b, int steps)
{
	b->dial_pending += steps;
}

uint32_t fantom_leds(const fantom_t *b)
{
	return b->leds;
}

bool fantom_clear_memory(fantom_t *b)
{
	eeprom_default(b);
	memset(b->flash + FANTOM_USER_BASE, 0xff, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	memset(b->flash + FANTOM_SETTINGS_BASE, 0xff, FANTOM_SETTINGS_SIZE);
	sh2_jit_flush(&b->cpu);
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return fantom_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return fantom_init(b, roms, config); }
static void ops_release(void *b) { fantom_release(b); }
static void ops_reset(void *b) { fantom_reset(b); }
static void ops_run_frame(void *b) { fantom_run_frame(b); }
static bool ops_idle(const void *b) { return fantom_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const fantom_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const fantom_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xv_sample_rate(&((const fantom_t *)b)->chip); }
static int ops_output_count(const void *b) { (void)b; return FANTOM_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const fantom_t *b = board;
	return b->stage.on ? b->stage.out[pair * 2 + channel] : xv_output(&b->chip, pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((fantom_t *)b)->stage; }

static const char *ops_set_board(void *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	return fantom_set_board(b, kind, slot, image, size);
}

static bool ops_has_board(const void *b, scemu_slot_kind_t kind, int slot) { return fantom_has_board(b, kind, slot); }

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	(void)drive;
	(void)kind;
	return fantom_set_floppy(board, media);
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	(void)drive;
	return fdc37c78_has_disk(&((const fantom_t *)board)->fdc) ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
}

static midi_queue_t *ops_midi(void *b) { return &((fantom_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	fantom_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { fantom_button(b, button, down); }
static uint32_t ops_leds(const void *b) { return fantom_leds(b); }

static const scemu_lcd_t *ops_lcd(void *board)
{
	fantom_t *b = board;
	memset(&b->lcd_view, 0, sizeof(b->lcd_view));
	memset(b->lcd_view.ddram, ' ', sizeof(b->lcd_view.ddram));
	b->lcd_view.display_on = b->lcdc.lcdenb;
	return &b->lcd_view;
}

static void ops_lcd_ack(void *board) { (void)board; }

/* the panel is switched on by LCDENB; dark without it, as MAME draws it */
static bool ops_bitmap(void *board, uint8_t *frame)
{
	fantom_t *b = board;
	if (!b->lcdc.lcdenb)
		memset(frame, 0, (size_t)SCEMU_BITMAP_MAX_WIDTH * SCEMU_BITMAP_MAX_HEIGHT);
	else
		m66273_render(&b->lcdc, frame, SCEMU_BITMAP_MAX_WIDTH, SCEMU_BITMAP_MAX_WIDTH, SCEMU_BITMAP_MAX_HEIGHT);
	return true;
}

static uint32_t ops_bitmap_generation(const void *board)
{
	const fantom_t *b = board;
	return b->lcd_generation * 2 + b->lcdc.lcdenb;
}

static bool ops_backlight(const void *b) { return fantom_backlight(b); }
static scemu_display_kind_t ops_display_kind(const void *board) { (void)board; return SCEMU_DISPLAY_GRAPHIC; }

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	(void)board;
	*width = SCEMU_BITMAP_MAX_WIDTH;
	*height = SCEMU_BITMAP_MAX_HEIGHT;
}

static void ops_dial(void *b, int steps) { fantom_dial(b, steps); }
static bool ops_clear_memory(void *b) { return fantom_clear_memory(b); }

/* the memory blank, and the machine started again from it to its play page */
static bool ops_factory_reset(void *board)
{
	fantom_t *b = board;
	fantom_clear_memory(b);
	fantom_reset(b);
	const uint64_t limit = (uint64_t)FANTOM_RATE * 60;
	do
		fantom_run_frame(b);
	while (!fantom_idle(b) && b->frame < limit);
	return fantom_idle(b);
}

/* the memory: the EEPROM's 1 KB, the flash's top half, where the firmware keeps its user data, then the boot block's
 * last two sectors, its settings (the system's at 00E000); a memory without them, as saved before, still loads */
#define FANTOM_NVRAM_OLD (FANTOM_EEPROM_SIZE + FANTOM_FLASH_SIZE - FANTOM_USER_BASE)

static size_t ops_nvram_size(const void *board)
{
	(void)board;
	return FANTOM_NVRAM_OLD + FANTOM_SETTINGS_SIZE;
}

static bool ops_nvram_fits(const void *board, size_t size)
{
	return size == ops_nvram_size(board) || size == FANTOM_NVRAM_OLD;
}

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const fantom_t *b = board;
	if (size < ops_nvram_size(b))
		return 0;
	uint8_t *d = buffer;
	memcpy(d, b->eeprom.data, FANTOM_EEPROM_SIZE);
	memcpy(d + FANTOM_EEPROM_SIZE, b->flash + FANTOM_USER_BASE, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	memcpy(d + FANTOM_NVRAM_OLD, b->flash + FANTOM_SETTINGS_BASE, FANTOM_SETTINGS_SIZE);
	return ops_nvram_size(b);
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	fantom_t *b = board;
	if (!ops_nvram_fits(b, size))
		return false;
	const uint8_t *d = buffer;
	memcpy(b->eeprom.data, d, FANTOM_EEPROM_SIZE);
	memcpy(b->flash + FANTOM_USER_BASE, d + FANTOM_EEPROM_SIZE, FANTOM_FLASH_SIZE - FANTOM_USER_BASE);
	if (size > FANTOM_NVRAM_OLD)
		memcpy(b->flash + FANTOM_SETTINGS_BASE, d + FANTOM_NVRAM_OLD, FANTOM_SETTINGS_SIZE);
	else
		memset(b->flash + FANTOM_SETTINGS_BASE, 0xff, FANTOM_SETTINGS_SIZE);
	sh2_jit_flush(&b->cpu);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	fantom_t *b = user;
	sh2_bypass(&b->cpu, b->flash, !flash_in_array(&b->fl));
	sh2_jit_flush(&b->cpu);
	b->backlight = !((b->cpu.z.pcr[SH7709_PORT_D] & 3) == 1 && !(b->cpu.z.pdr[SH7709_PORT_D] & 1));
	b->lcd_mark = b->cpu.cycles;
	b->lcd_generation++;
	return true;
}

void fantom_state_register(fantom_t *b, state_registry_t *reg)
{
	state_chunk(reg, "BRFA");
	state_var(reg, 1, b->cpu_overshoot);
	state_var(reg, 2, b->cycle_acc);
	state_var(reg, 3, b->flash_ns);
	state_var(reg, 4, b->lcd_acc);
	state_field(reg, 5, b->fifo, FANTOM_KEY_FIFO, status);
	state_field(reg, 6, b->fifo, FANTOM_KEY_FIFO, key);
	state_field(reg, 7, b->fifo, FANTOM_KEY_FIFO, time);
	state_var(reg, 8, b->fifo_head);
	state_var(reg, 9, b->fifo_count);
	state_var(reg, 10, b->latch.status);
	state_var(reg, 11, b->latch.key);
	state_var(reg, 12, b->latch.time);
	state_array(reg, 13, b->contacts);
	state_field(reg, 14, b->pending, FANTOM_PENDING, when);
	state_field(reg, 15, b->pending, FANTOM_PENDING, key);
	state_field(reg, 16, b->pending, FANTOM_PENDING, contact);
	state_field(reg, 17, b->pending, FANTOM_PENDING, state);
	state_var(reg, 18, b->pending_count);
	state_var(reg, 19, b->ticks);
	state_var(reg, 20, b->tick_acc);
	state_var(reg, 21, b->kbd_status);
	state_array(reg, 22, b->kbd_data);
	state_var(reg, 23, b->kbd_count);
	state_array(reg, 24, b->kbd_held);
	state_array(reg, 25, b->analog);
	state_bool(reg, 26, b->adsel);
	state_var(reg, 27, b->switches);
	state_var(reg, 28, b->leds);
	state_bool(reg, 29, b->lamps_set);
	state_var(reg, 30, b->encoder_acc);
	state_var(reg, 31, b->dial_pending);
	state_var(reg, 32, b->encoder_phase);
	state_var(reg, 33, b->frame);
	state_var(reg, 34, b->stable_since);
	state_array(reg, 35, b->vram_seen);

	state_chunk(reg, "SH3 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "SDRM");
	state_block(reg, 1, b->sdram, FANTOM_SDRAM_SIZE);

	state_chunk(reg, "FLSD");
	state_block(reg, 1, b->flash, FANTOM_FLASH_SIZE);
	state_chunk(reg, "FLSH");
	flash_state(&b->fl, reg);

	state_chunk(reg, "EEPR");
	i2c_eeprom_state(&b->eeprom, reg);

	state_chunk(reg, "XV1 ");
	xv_state(&b->chip, reg);

	state_chunk(reg, "LCDC");
	m66273_state(&b->lcdc, reg);

	state_chunk(reg, "FDC ");
	fdc37c78_state(&b->fdc, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

static void ops_state_register(void *board, state_registry_t *reg) { fantom_state_register(board, reg); }

static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	fantom_t *b = board;
	if (space == SCEMU_SPACE_PROGRAM)
	{
		scemu_peek_cpu(&b->cpu, address & 0x1fffffffu, buffer, count);
		return;
	}
	space_peek(&b->wave, address, buffer, count, width);
}

const scemu_board_ops_t fantom_board_ops =
{
	.validate_roms = ops_validate_roms, .init = ops_init, .release = ops_release, .reset = ops_reset,
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id,
	.sample_rate = ops_sample_rate, .output_count = ops_output_count, .output = ops_output, .analog = ops_analog,
	.set_board = ops_set_board, .has_board = ops_has_board, .midi = ops_midi,
	.set_midi_out = ops_set_midi_out, .button = ops_button, .leds = ops_leds, .lcd = ops_lcd,
	.lcd_ack = ops_lcd_ack, .bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation,
	.display_kind = ops_display_kind, .backlight = ops_backlight, .dial = ops_dial, .factory_reset = ops_factory_reset,
	.nvram_size = ops_nvram_size, .nvram_fits = ops_nvram_fits, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set,
	.state_register = ops_state_register, .read = ops_read, .bitmap_size = ops_bitmap_size,
	.clear_memory = ops_clear_memory, .set_medium = ops_set_medium, .medium = ops_medium,
};
