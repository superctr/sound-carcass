#ifndef SCEMU_FANTOM_H
#define SCEMU_FANTOM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "periph/m66273.h"
#include "periph/flash.h"
#include "periph/i2c_eeprom.h"
#include "periph/fdc37c78.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

/* The Fantom (FA-76) board: an SH7709A with one XV, the 320 x 240 glass on an M66273, the key scan chip, the
 * analogue controls and the floppy drive on an FDC37C78.  One frame of the XV's 44.1 kHz is the unit of time: the CPU
 * runs its share of 132 MHz, the M66273 its share of 12 MHz in step with it, the key scan counts 100 us units and the
 * encoder plays a phase every 2 ms. */

#define FANTOM_CPU_CLOCK 132000000u
#define FANTOM_LCD_CLOCK 12000000u
#define FANTOM_XV_CLOCK 16934400u
#define FANTOM_RATE 44100u
#define FANTOM_KEYSCAN_HZ 10000u
#define FANTOM_ENCODER_HZ 500u

#define FANTOM_FLASH_SIZE 0x400000u
#define FANTOM_USER_BASE 0x200000u
#define FANTOM_SETTINGS_BASE 0xC000u
#define FANTOM_SETTINGS_SIZE 0x4000u
#define FANTOM_SDRAM_BASE 0x0c000000u
#define FANTOM_SDRAM_SIZE 0x1000000u
#define FANTOM_WAVE_ROM_SIZE 0x2000000u
#define FANTOM_EEPROM_SIZE I2C_EEPROM_24C08_SIZE
#define FANTOM_OUTPUTS 2
#define FANTOM_MIDI_PORTS 2
#define FANTOM_SETTLE_SECONDS 2u

#define FANTOM_SRJV80_SLOTS 1
#define FANTOM_SRX_SLOTS 2

#define FANTOM_KEYS 88
#define FANTOM_KEY_FIFO 64
#define FANTOM_PENDING 256
#define FANTOM_ANALOG 11

typedef struct fantom_slot
{
	uint8_t *image;
	uint32_t size;
	uint32_t first;
} fantom_slot_t;

/* an event of the key scan chip's FIFO: status, key and 14-bit stamp */
typedef struct fantom_key_event
{
	uint8_t status;
	uint8_t key;
	uint16_t time;
} fantom_key_event_t;

/* a contact due to change at a tick of the key scan's count */
typedef struct fantom_contact
{
	uint64_t when;
	uint8_t key;
	uint8_t contact;
	uint8_t state;
} fantom_contact_t;

typedef struct fantom
{
	jit_alloc_t jit;
	uint64_t base_id;
	uint64_t rom_id;

	uint8_t *flash;
	uint16_t *wave_cells;
	space_t wave;
	fantom_slot_t srjv80[FANTOM_SRJV80_SLOTS];
	fantom_slot_t srx[FANTOM_SRX_SLOTS];
	uint64_t board_id[FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS];
	bool board_present[FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS];
	uint8_t *sdram;

	sh2_t cpu;
	uint32_t cpu_overshoot;
	uint64_t cycle_acc;
	xv_t chip;
	flash_t fl;
	bool code_flush;
	uint64_t flash_ns;
	i2c_eeprom_t eeprom;
	m66273_t lcdc;
	uint64_t lcd_mark;
	uint64_t lcd_acc;
	fdc37c78_t fdc;

	/* the key scan: its FIFO, the latch the last read took, each key's two contacts, the contacts due to change,
	 * its count of 100 us units and the frame accumulator behind it */
	fantom_key_event_t fifo[FANTOM_KEY_FIFO];
	uint8_t fifo_head, fifo_count;
	fantom_key_event_t latch;
	uint8_t contacts[FANTOM_KEYS];
	fantom_contact_t pending[FANTOM_PENDING];
	uint16_t pending_count;
	uint64_t ticks;
	uint32_t tick_acc;

	/* the KEYBOARD port: its message being parsed, the keys it holds down, the analogue inputs (MAME's AN0-AN10) */
	uint8_t kbd_status;
	uint8_t kbd_data[2];
	uint8_t kbd_count;
	uint8_t kbd_held[FANTOM_KEYS / 8 + 1];
	uint16_t analog[FANTOM_ANALOG];
	bool adsel;
	bool backlight;                  /* PTD0, not in the state: the port's registers are */

	uint64_t switches;
	uint32_t leds;
	bool lamps_set;
	uint32_t encoder_acc;
	int32_t dial_pending;
	uint8_t encoder_phase;

	uint64_t frame;
	analog_linear_t stage_model;
	analog_stage_t stage;
	uint64_t stable_since;
	uint32_t lcd_generation;
	uint8_t vram_seen[M66273_VRAM_SIZE];
	scemu_lcd_t lcd_view;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} fantom_t;

const char *fantom_validate_roms(const scemu_roms_t *roms);
bool fantom_init(fantom_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void fantom_release(fantom_t *b);
void fantom_reset(fantom_t *b);
void fantom_run_frame(fantom_t *b);
bool fantom_idle(const fantom_t *b);
const char *fantom_set_board(fantom_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool fantom_has_board(const fantom_t *b, scemu_slot_kind_t kind, int slot);
void fantom_button(fantom_t *b, scemu_button_t button, bool down);
void fantom_dial(fantom_t *b, int steps);
uint32_t fantom_leds(const fantom_t *b);
bool fantom_backlight(const fantom_t *b);
/* a key of the keyboard (0 E1 to 75 G7) down or up, its contacts `travel` units of 100 us apart */
void fantom_key(fantom_t *b, int key, bool down, uint32_t travel);
/* a byte of the KEYBOARD port's MIDI */
void fantom_keyboard_midi(fantom_t *b, uint8_t byte);
/* a disk in the floppy drive, or none with NULL; an error where it is not a floppy's size */
const char *fantom_set_floppy(fantom_t *b, const media_t *media);
/* the save memory blank, as a new unit's: the EEPROM and the flash's top half all FF */
bool fantom_clear_memory(fantom_t *b);

struct state_registry;
void fantom_state_register(fantom_t *b, struct state_registry *reg);

#endif
