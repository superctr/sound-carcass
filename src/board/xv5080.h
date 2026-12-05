#ifndef SCEMU_XV5080_H
#define SCEMU_XV5080_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "periph/sed1335.h"
#include "periph/esp53c9x.h"
#include "periph/smartmedia.h"
#include "periph/scsi.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/xv_ga.h"
#include "analog/xv_out.h"

/* The XV-5080 board.  One frame of the XV chips' sample clock is the unit of time (44.1 kHz, or 48 kHz when the
 * firmware selects it): the SH7042A runs its share of 33 MHz, the gate array ticks, the SCSI controller runs its
 * share of 25 MHz and chip #0 produces its sample and then #1, which #0's frame clocks. */

#define XV5080_SH2_CLOCK 33000000u
#define XV5080_ESP_CLOCK 25000000u
#define XV5080_CLOCK_44K 16934400u
#define XV5080_CLOCK_48K 18432000u
#define XV5080_DEFAULT_RATE 44100u

#define XV5080_BOOT_ROM_SIZE 0x40000
#define XV5080_PROGRAM_ROM_SIZE 0x200000
#define XV5080_WAVE_ROM_SIZE 0x2000000
#define XV5080_WINDOW_BASE 0x00400000u
#define XV5080_WINDOW_SIZE 0x00400000u
#define XV5080_DRAM_SIZE 0x400000
#define XV5080_SRAM_SIZE 0x40000
#define XV5080_OUTPUTS 4
#define XV5080_MIDI_PORTS 2
#define XV5080_SETTLE_SECONDS 4u
#define XV5080_SCREEN_WIDTH 320
#define XV5080_SCREEN_HEIGHT 80

#define XV5080_SRJV80_SLOTS 4
#define XV5080_SRX_SLOTS 4
#define XV5080_SRJV80_CELLS 0x800000u
#define XV5080_SRX_CELLS 0x1000000u

#define XV5080_DISPLAY_REQUEST_CYCLES 1320u
#define XV5080_DISPLAY_TAKEN_CYCLES 33u
#define XV5080_DISPLAY_PROBE_CYCLES 4u
#define XV5080_ESP_SLICE_CYCLES 64u
#define XV5080_TICK_HZ 1000u
#define XV5080_SCAN_HZ 120u

#define XV5080_IPC_SIZE 0x100

#define XV5080_SIMM_SLOTS 2
#define XV5080_SIMM_BASE 0x0c000000u
#define XV5080_SIMM_WINDOW 0x02000000u
#define XV5080_SCSI_UNITS 7
#define XV5080_CD_SPEED 48
#define XV5080_SCSI_DMA 0

typedef struct xv5080_slot
{
	uint8_t *image;
	uint32_t size;
	uint32_t first;
} xv5080_slot_t;

typedef struct xv5080
{
	jit_alloc_t jit;
	uint64_t base_id;
	uint64_t rom_id;

	uint8_t *boot_rom;
	uint8_t *program_rom;
	uint16_t *wave_cells;
	space_t wave;
	xv5080_slot_t srjv80[XV5080_SRJV80_SLOTS];
	xv5080_slot_t srx[XV5080_SRX_SLOTS];
	uint64_t board_id[XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS];
	bool board_present[XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS];
	uint8_t *window;
	uint8_t *dram;
	uint8_t *sram;

	sh2_t cpu;
	uint32_t cpu_overshoot;
	uint64_t cycle_acc;
	uint64_t esp_acc;
	xv_t chip[2];
	xv_ga_t ga;
	sed1335_t sed;
	esp53c9x_t esp;
	smartmedia_t card;
	uint64_t card_back;                 /* the CPU's cycle the card is sensed again after a state's load or a swap */
	uint16_t *simm[XV5080_SIMM_SLOTS];
	uint8_t simm_mb[XV5080_SIMM_SLOTS];
	scsi_target_t scsi[XV5080_SCSI_UNITS];
	bool scsi_present[XV5080_SCSI_UNITS];
	bool scsi_drq;
	uint64_t esp_mark;

	uint8_t ipc[XV5080_IPC_SIZE];
	bool ipc_ram;

	uint32_t display_cycles;
	bool display_probe;
	bool display_rearm;
	bool damaged;
	uint32_t fixes;              /* SCEMU_FIX_* made to the on-chip ROM */

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint32_t sed_seen;
	scemu_lcd_t lcd_view;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} xv5080_t;

const char *xv5080_validate_roms(const scemu_roms_t *roms);
bool xv5080_init(xv5080_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void xv5080_release(xv5080_t *b);
void xv5080_reset(xv5080_t *b);
void xv5080_run_frame(xv5080_t *b);
bool xv5080_idle(const xv5080_t *b);
const char *xv5080_set_board(xv5080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool xv5080_has_board(const xv5080_t *b, scemu_slot_kind_t kind, int slot);
void xv5080_button(xv5080_t *b, scemu_button_t button, bool down);
void xv5080_dial(xv5080_t *b, int steps);
/* a SIMM slot's module, 16, 32 or 64 MB, or none with 0; a slot whose size changes starts cleared */
const char *xv5080_set_simm(xv5080_t *b, int slot, unsigned mb);
unsigned xv5080_simm(const xv5080_t *b, int slot);
/* a unit at a SCSI ID (0-6): a disk or a CD-ROM drive over its medium (a drive with none is empty), or none */
const char *xv5080_set_scsi(xv5080_t *b, int id, bool present, scsi_kind_t kind, const media_t *media);
bool xv5080_has_scsi(const xv5080_t *b, int id);
void xv5080_set_cd_speed(xv5080_t *b, int id, unsigned speed);
uint32_t xv5080_leds(const xv5080_t *b);
bool xv5080_factory_reset(xv5080_t *b);
uint32_t xv5080_fixes_known(const uint8_t *boot_rom);

/* MAME's two simplifications: the M38881 window as plain RAM (ipc_ram) and a selection nobody takes ending in about
 * 200 us rather than the programmed time (esp53c9x_set_fast_selection_timeout); the traces and the traffic of MAME's machine
 * are compared with them on. */
void xv5080_set_mame_compat(xv5080_t *b, bool on);

struct state_registry;
void xv5080_state_register(xv5080_t *b, struct state_registry *reg);

#endif
