#ifndef SCEMU_XV3080_H
#define SCEMU_XV3080_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "periph/smartmedia.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/xv_ga.h"
#include "analog/xv_out.h"

/* The XV-3080 board.  One frame of the XPs' sample clock is the unit of time: the SH7042A
 * runs its 1031 and a quarter cycles, the gate array ticks, XP #0 produces its sample and
 * then XP #1, which #0's frame clocks. */

#define XV3080_SAMPLE_RATE 32000u
#define XV3080_SH2_CLOCK 33000000u
#define XV3080_CYCLE_QUARTERS_PER_FRAME 4125u

#define XV3080_BOOT_ROM_SIZE 0x40000
#define XV3080_PROGRAM_ROM_SIZE 0x200000
#define XV3080_WAVE_ROM_SIZE 0x2000000
#define XV3080_WAVE_SPACE_SIZE 0x8000000
#define XV3080_RAM_SIZE 0x400000
#define XV3080_DRAM_SIZE 0x200000
#define XV3080_SRAM_SIZE 0x40000
#define XV3080_OUTPUTS 3
#define XV3080_MIDI_PORTS 1
#define XV3080_SETTLE_SECONDS 4u

#define XV3080_SRJV80_BASE 0x2000000u
#define XV3080_SRJV80_SIZE 0x800000u
#define XV3080_SRX_SLOTS 2
#define XV3080_SRX_BASE 0x4000000u
#define XV3080_SRX_SIZE 0x2000000u

#define XV3080_DISPLAY_REQUEST_CYCLES 1320u
#define XV3080_TICK_FRAMES 32u
#define XV3080_SENSING_FRAMES 3200u
#define XV3080_SCAN_HZ 120u

typedef xv_ga_t xv3080_ga_t;

typedef struct xv3080
{
	jit_alloc_t jit;
	uint32_t fixes;              /* SCEMU_FIX_* made to the program */
	uint64_t base_id;
	uint64_t rom_id;

	uint8_t *boot_rom;
	uint8_t *program_rom;
	uint8_t *wave;
	uint64_t board_id[SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS];
	bool board_present[SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS];
	uint8_t *ram;
	uint8_t *dram;
	uint8_t *sram;

	sh2_t cpu;
	uint32_t cpu_overshoot;
	uint32_t cycle_quarters;
	uint32_t display_cycles;
	space_t wave_space;              /* the wave ROMs' bus as the board answers it */
	xp_t master;
	xp_t slave;
	lcd_t lcd;
	scemu_lcd_t lcd_view;
	xv3080_ga_t ga;
	smartmedia_t card;
	uint64_t card_back;                 /* the CPU's cycle the card is sensed again after a state's load or a swap */
	uint8_t card_latch;

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint8_t lcd_seen[80];
	bool damaged;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} xv3080_t;

const char *xv3080_validate_roms(const scemu_roms_t *roms);
bool xv3080_init(xv3080_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
uint32_t xv3080_fixes_known(const uint8_t *program_rom, size_t size);
void xv3080_release(xv3080_t *b);
void xv3080_reset(xv3080_t *b);
void xv3080_run_frame(xv3080_t *b);
bool xv3080_idle(const xv3080_t *b);
const char *xv3080_set_board(xv3080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool xv3080_has_board(const xv3080_t *b, scemu_slot_kind_t kind, int slot);
void xv3080_button(xv3080_t *b, scemu_button_t button, bool down);
void xv3080_dial(xv3080_t *b, int steps);
uint32_t xv3080_leds(const xv3080_t *b);
bool xv3080_factory_reset(xv3080_t *b);

struct state_registry;
void xv3080_state_register(xv3080_t *b, struct state_registry *reg);

#endif
