#ifndef SCEMU_SP700_H
#define SCEMU_SP700_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "cpu/i80c196kb.h"
#include "dsp/sp.h"
#include "dsp/tvf.h"
#include "dsp/meq.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"
#include "periph/flash.h"
#include "periph/t6963c.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/s7_ga.h"
#include "analog/jd800_out.h"

/* The SP-700 board.  One frame of the sampler chips' clock is the unit of time (44.1 kHz until the firmware selects
 * 48 kHz): the 80C196KB runs the states of its 8 MHz state clock up to the frame's end, the SCSI controller its
 * events between, and then the sampler pair, the TVF and the MEQ produce the frame. */

#define SP700_STATE_CLOCK 8000000u
#define SP700_DEFAULT_RATE 44100u
#define SP700_BOOT_SPACE 0x100000u
#define SP700_IC55_SIZE 0x20000u
#define SP700_IC54_SIZE 0x40000u
#define SP700_IC55_BASE 0xa0000u
#define SP700_IC54_BASE 0xc0000u
#define SP700_FLASH_BASE 0x40000u
#define SP700_FLASH_SIZE 0x20000u
#define SP700_OUTPUTS 4
#define SP700_MIDI_PORTS 1
#define SP700_SCSI_UNITS 7
#define SP700_CD_SPEED 4
#define SP700_SCREEN_WIDTH 240
#define SP700_SCREEN_HEIGHT 64
#define SP700_LCD_RAM 0x2000u
#define SP700_SETTLE_SECONDS 1u

/* wave memory: 8 MB on the board, then three SIM-8 sockets of 8 MB at fixed places after it */
#define SP700_WAVE_SOCKETS 3
#define SP700_WAVE_MB 8u
#define SP700_WAVE_BLOCKS_PER_MB 8u

/* the encoder's detents reach Timer2 this far apart */
#define SP700_DIAL_STATES 160000u
/* MAME's stand-in for the PWM into HSI.0: a level change every 128 states from reset */
#define SP700_MAME_HSI_STATES 128u

typedef struct sp700
{
	jit_alloc_t jit;
	uint64_t rom_id;

	uint8_t *boot;
	uint8_t *dram;
	uint8_t *flash_data;
	uint16_t *wave[1 + SP700_WAVE_SOCKETS];
	uint8_t wave_mb[1 + SP700_WAVE_SOCKETS];

	i80c196kb_t cpu;
	s7_ga_t ga;
	sp_t sp;
	tvf_t tvf;
	meq_t meq;
	bool meq_ok;
	flash_t flash;
	t6963c_t lcd;
	mb89352_t spc;
	scsi_target_t scsi[SP700_SCSI_UNITS];
	bool scsi_present[SP700_SCSI_UNITS];
	bool io_touched;

	uint32_t rate;
	uint32_t state_rest;
	uint64_t frame_end;
	uint8_t p1;
	uint8_t lamps[4];
	uint8_t keys[4];
	int32_t dial_pending;
	uint64_t dial_next;
	bool mame_compat;
	bool hsi_level;
	uint64_t hsi_next;
	uint16_t aes[16];
	int32_t out[SP700_OUTPUTS][2];
	analog_linear_t analog_model;
	analog_stage_t analog;

	uint64_t frame;
	uint64_t stable_since;
	uint32_t lcd_hash;
	bool lcd_content;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} sp700_t;

const char *sp700_validate_roms(const scemu_roms_t *roms);
bool sp700_init(sp700_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void sp700_release(sp700_t *b);
void sp700_reset(sp700_t *b);
void sp700_run_frame(sp700_t *b);
bool sp700_idle(const sp700_t *b);
void sp700_button(sp700_t *b, scemu_button_t button, bool down);
void sp700_dial(sp700_t *b, int steps);
/* a SIM-8 socket (0-2): 8 MB, or none with 0; the firmware sizes the memory at power-on */
const char *sp700_set_simm(sp700_t *b, int slot, unsigned mb);
unsigned sp700_simm(const sp700_t *b, int slot);
const char *sp700_set_scsi(sp700_t *b, int id, bool present, scsi_kind_t kind, const media_t *media);
/* MAME's stand-in for the panel scan's clock: HSI.0 from a timer that starts at reset rather than the PWM output;
 * MAME's traces are compared with it on */
void sp700_set_mame_compat(sp700_t *b, bool on);

struct state_registry;
void sp700_state_register(sp700_t *b, struct state_registry *reg);

#endif
