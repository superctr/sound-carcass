#ifndef SCEMU_S760_H
#define SCEMU_S760_H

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
#include "periph/upd765.h"
#include "periph/sed1335.h"
#include "periph/rf5c16.h"
#include "periph/ee93c46.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/s7_ga.h"
#include "periph/s7_ext.h"
#include "analog/xv_out.h"

/* The S-760 board.  One frame of the sampler chips' clock is the unit of time (44.1 kHz until the firmware selects
 * another on P1): the 80C196KB runs the states of its 8 MHz state clock up to the frame's end, the floppy and SCSI
 * controllers their events between, and then the sampler pair, the TVF and the MEQ produce the frame.  The OP-760-1
 * option board, when fitted, brings the video chip and its CRT (its dark colours black, M-LEVEL grounded) and the EXT
 * CTRL port for the mouse or the RC-100, and its digital input, the MEQ's second serial input. */

#define S760_STATE_CLOCK 8000000u
#define S760_DEFAULT_RATE 44100u
#define S760_BOOT_ROM_SIZE 0x8000u
#define S760_OUTPUTS 4
#define S760_INPUTS 2
#define S760_MIDI_PORTS 1
#define S760_SCSI_UNITS 7
#define S760_CD_SPEED 4
#define S760_FLOPPY_DRIVES 1
#define S760_SCREEN_WIDTH 160
#define S760_SCREEN_HEIGHT 64
#define S760_LCD_RAM 0x2000u
#define S760_EEPROM_BYTES 128u
#define S760_SETTLE_SECONDS 1u
#define S760_CRT_MIDDLE 0

/* wave memory: 2 MB on the board and two 72-pin SIMM sockets of 8 or 16 MB, socket A (IC88) and socket B (IC87), which
 * the bank F000 selects places */
#define S760_SIMM_SOCKETS 2
#define S760_INTERNAL_BLOCKS 16u
#define S760_BLOCKS_PER_MB 8u

/* the system disk an instant boot copies: the boot sector and cylinders 1-56 */
#define S760_SYSTEM_BYTES 0x100800u
#define S760_SYSTEM_FIRST 0x4800u

typedef struct s760
{
	jit_alloc_t jit;
	uint64_t rom_id;

	uint8_t *boot;
	uint8_t *dram;
	uint16_t *internal;
	uint16_t *simm[S760_SIMM_SOCKETS];
	uint8_t simm_mb[S760_SIMM_SOCKETS];
	uint8_t *system;
	bool instant_rom;

	i80c196kb_t cpu;
	s7_ga_t ga;
	sp_t sp;
	tvf_t tvf;
	meq_t meq;
	bool meq_ok;
	upd765_t fdc;
	mb89352_t spc;
	scsi_target_t scsi[S760_SCSI_UNITS];
	bool scsi_present[S760_SCSI_UNITS];
	sed1335_t lcd;
	bool option;
	rf5c16_t vdp;
	ee93c46_t eeprom;
	s7_ext_t ext;
	s7_pointer_t pointer;
	bool io_touched;

	uint32_t rate;
	uint32_t state_rest;
	uint64_t frame_end;
	uint8_t p1;
	uint32_t digital_rate;      /* the signal at the OP-760-1's digital input; 0 none */
	bool digital_emphasis;
	uint8_t panel[16];
	uint8_t key_row;
	uint8_t keys[4];
	uint8_t wave_bank;
	int32_t dial_pending;
	uint8_t dial_idle;
	bool trap_armed;
	int32_t in[S760_INPUTS][2];
	int32_t out[S760_OUTPUTS][2];

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint64_t system_since;
	uint32_t lcd_hash;
	bool lcd_content;
	uint32_t crt_generation;
	uint64_t crt_since;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
	void (*drive_event)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame);
	void *drive_user;
} s760_t;

const char *s760_validate_roms(const scemu_roms_t *roms);
bool s760_init(s760_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void s760_release(s760_t *b);
void s760_reset(s760_t *b);
void s760_run_frame(s760_t *b);
/* the sound chips' part of a frame alone: the sampler pair, the TVF and the MEQ */
void s760_run_sound(s760_t *b);
bool s760_idle(const s760_t *b);
void s760_button(s760_t *b, scemu_button_t button, bool down);
void s760_dial(s760_t *b, int steps);
/* a SIMM socket (0 socket A, IC88; 1 socket B, IC87): 8 or 16 MB, or none with 0; the firmware sizes the memory at power-on */
const char *s760_set_simm(s760_t *b, int slot, unsigned mb);
unsigned s760_simm(const s760_t *b, int slot);
const char *s760_set_scsi(s760_t *b, int id, bool present, scsi_kind_t kind, const media_t *media);
const char *s760_set_floppy(s760_t *b, const media_t *media);
/* the system disk the boot ROM's floppy loader takes at once, a copy kept; NULL for none */
const char *s760_set_system_disk(s760_t *b, const void *image, size_t size);
/* the OP-760-1 fitted or taken out, for the next power-on; the EEPROM's Controller follows it */
void s760_set_option(s760_t *b, bool fitted);
/* the EEPROM as the system's initialise leaves it, with the Controller Mouse+CRT with the OP-760-1, else Panel+LCD */
void s760_eeprom_default(uint16_t words[64], bool option);

struct state_registry;
void s760_state_register(s760_t *b, struct state_registry *reg);

#endif
