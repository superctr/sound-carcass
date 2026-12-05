#ifndef SCEMU_S770_H
#define SCEMU_S770_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "cpu/i80c196kb.h"
#include "dsp/sp.h"
#include "dsp/tvf.h"
#include "dsp/mix.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"
#include "periph/upd765.h"
#include "periph/t6963c.h"
#include "periph/rf5c16.h"
#include "periph/ee93c46.h"
#include "core/midi_queue.h"
#include "periph/s7_ga.h"
#include "periph/s7_ext.h"
#include "analog/s770_out.h"

/* The S-770 board, and the S-750's, its clone without the digital section.  One frame of the sampler chips' clock is
 * the unit of time (44.1 kHz, or 48 kHz when the system selects it on the panel port): the 80C196KB runs the states of
 * its 6 MHz state clock (8 MHz with the Turbo Kit, whose boot ROM says it is fitted) up to the frame's end, the floppy
 * and SCSI controllers their events between, and then the sampler pair, the TVF and the MIX produce the frame.  The
 * CRT is the video chip's picture, its dark colours black (M-LEVEL grounded); the EXT CTRL port takes the mouse or the
 * RC-100. */

#define S770_STATE_CLOCK 6000000u
#define S770_TURBO_STATE_CLOCK 8000000u
#define S770_DEFAULT_RATE 44100u
#define S770_BOOT_ROM_MAX 0x8000u
#define S770_OUTPUTS 5
#define S750_OUTPUTS 4
#define S770_INPUTS 2
#define S750_INPUTS 1
#define S770_MIDI_PORTS 1
#define S770_SCSI_UNITS 7
#define S770_CD_SPEED 2
#define S770_FLOPPY_DRIVES 1
#define S770_SCREEN_WIDTH 240
#define S770_SCREEN_HEIGHT 64
#define S770_LCD_RAM 0x2000u
#define S770_EEPROM_BYTES 128u
#define S770_SETTLE_SECONDS 4u
#define S770_CRT_MIDDLE 0

/* wave memory: 2 MB on the board, at the sampler's block 70, and the expansion boards above it, one socket in 2 MB
 * steps: up to 14 MB on the S-770, 16 MB on the S-750 */
#define S770_WAVE_SOCKETS 1
#define S770_INTERNAL_MB 2u
#define S770_EXPANSION_MAX 14u
#define S750_EXPANSION_MAX 16u
#define S770_WAVE_FIRST_BLOCK 0x70u
#define S770_BLOCKS_PER_MB 8u

/* the system disk an instant boot copies: the boot sector and cylinders 1-55 of a 2DD disk */
#define S770_SYSTEM_BYTES 0x7e000u

typedef struct s770
{
	uint64_t rom_id;
	bool digital;
	uint32_t digital_rate;      /* the signal at the digital input; 0 none */
	bool digital_emphasis;
	uint32_t clock;

	uint8_t *boot;
	uint8_t *cg_rom;
	uint32_t boot_size;
	uint8_t *dram;
	uint16_t *wave;
	uint8_t expansion_mb;
	uint8_t expansion_max;
	uint8_t *system;
	size_t system_size;
	int loader;

	i80c196kb_t cpu;
	s7_ga_t ga;
	sp_t sp;
	tvf_t tvf;
	mix_t mix;
	upd765_t fdc;
	mb89352_t spc;
	scsi_target_t scsi[S770_SCSI_UNITS];
	bool scsi_present[S770_SCSI_UNITS];
	t6963c_t lcd;
	rf5c16_t vdp;
	ee93c46_t eeprom;
	s7_ext_t ext;
	s7_pointer_t pointer;
	bool io_touched;

	uint32_t rate;
	uint32_t state_rest;
	uint64_t frame_end;
	uint8_t panel[16];
	uint16_t aes[16];
	uint8_t key_row;
	uint8_t keys[3];
	int32_t dial_pending;
	uint8_t dial_idle;
	bool trap_armed;
	int32_t in[S770_INPUTS][2];
	int32_t out[S770_OUTPUTS][2];

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint64_t system_since;
	uint32_t lcd_hash;
	bool lcd_page;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
	void (*drive_event)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame);
	void *drive_user;
} s770_t;

const char *s770_validate_roms(const scemu_roms_t *roms);
/* `digital` the S-770's digital section, absent on the S-750 */
bool s770_init(s770_t *b, const scemu_roms_t *roms, const scemu_config_t *config, bool digital);
void s770_release(s770_t *b);
void s770_reset(s770_t *b);
void s770_run_frame(s770_t *b);
/* the sound chips' part of a frame alone: the sampler pair, the TVF and the MIX */
void s770_run_sound(s770_t *b);
bool s770_idle(const s770_t *b);
void s770_button(s770_t *b, scemu_button_t button, bool down);
void s770_dial(s770_t *b, int steps);
/* the wave memory's expansion (socket 0) in MB, 0 to 14 (16 on the S-750) in steps of 2; the system sizes the memory
 * at power-on */
const char *s770_set_simm(s770_t *b, int slot, unsigned mb);
unsigned s770_simm(const s770_t *b, int slot);
const char *s770_set_scsi(s770_t *b, int id, bool present, scsi_kind_t kind, const media_t *media);
const char *s770_set_floppy(s770_t *b, const media_t *media);
/* the system disk the boot ROM's floppy loader takes at once, a copy kept (2DD, or 2HD); NULL for none */
const char *s770_set_system_disk(s770_t *b, const void *image, size_t size);
/* the EEPROM as the system's initialise leaves it, with the controller the mouse */
void s770_eeprom_default(uint16_t words[64]);

struct state_registry;
void s770_state_register(s770_t *b, struct state_registry *reg);

#endif
