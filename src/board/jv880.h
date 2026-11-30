#ifndef SCEMU_JV880_H
#define SCEMU_JV880_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "scemu/scemu.h"
#include "cpu/h8500.h"
#include "dsp/gp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/jv880_out.h"

/* The JV-880 board.  One output pair of the GP-4 as the firmware sets it up (28 voices at double rate,
 * 64 kHz) is the unit of time: the H8/532 runs its 156.25 cycles, and the chip runs the frames its
 * 362.5 clocks complete, whatever its voice count, so the time before the firmware sets it is right too. */

#define JV880_SAMPLE_RATE 64000u
/* phi is 10 MHz, the chip's clock 23.2 MHz */
#define JV880_H8_QUARTERS_PER_FRAME 625u
#define JV880_GP_HALF_CLOCKS_PER_FRAME 725u

#define JV880_INTERNAL_ROM_SIZE 0x8000
#define JV880_PROGRAM_ROM_SIZE 0x40000
#define JV880_WAVE_ROM_SIZE 0x400000
#define JV880_WAVE_SPACE_SIZE 0x1000000
/* 2 MB chip selects: the internal ROMs on 0 and 1, the PCM card on 2, the expansion board's four on 3 to 6 */
#define JV880_PCM_BASE 0x400000u
#define JV880_PCM_SIZE 0x200000u
#define JV880_EXP_BASE 0x600000u
#define JV880_EXP_SIZE 0x800000u
#define JV880_SOCKET_EXP 0
#define JV880_SOCKET_PCM 1
#define JV880_SOCKETS 2
#define JV880_RAM_SIZE 0x6000
#define JV880_EXT_RAM_SIZE 0x20000
#define JV880_SRAM_SIZE 0x8000
#define JV880_DATA_CARD_SIZE 0x8000u
#define JV880_MIDI_PORTS 1
#define JV880_SETTLE_SECONDS 4u

/* the DATA dial is polled every 2 ms */
#define JV880_DIAL_FRAMES 128u

typedef struct jv880
{
	jit_alloc_t jit;
	uint64_t base_id;
	uint64_t rom_id;
	uint64_t socket_id[JV880_SOCKETS];
	bool socket_present[JV880_SOCKETS];
	uint64_t pcm_out_until;          /* the frame up to which the PCM slot reads empty, after one card replaces another */

	uint8_t *internal_rom;
	uint8_t *program_rom;
	uint8_t *wave;
	uint8_t *ram;
	uint8_t *ext_ram;
	uint8_t *sram;
	bool blank_sram;

	h8500_t cpu;
	uint32_t cpu_quarters;
	uint32_t gp_half_clocks;
	int32_t cpu_overshoot;
	space_t wave_space;              /* the wave ROMs' bus as the board answers it */
	gp_t gp;
	int gp_pair;
	jv880_out_t analog_model;
	analog_stage_t analog;
	lcd_t lcd;
	scemu_lcd_t lcd_view;

	uint8_t ga_enable;
	uint8_t ga_trigger;
	uint8_t panel_select;
	bool gp_irq;
	uint8_t keys[3];
	uint8_t port7_out;
	uint8_t port7_ddr;
	uint8_t lamp_lines[2];
	uint8_t lamps[2];
	uint8_t data_card[JV880_DATA_CARD_SIZE];
	uint32_t data_card_size;
	uint32_t data_card_writes;
	bool data_card_protected;
	int32_t dial_pending;
	uint32_t dial_frames;

	uint64_t frame;
	uint64_t stable_since;
	uint8_t lcd_seen[80];
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} jv880_t;

const char *jv880_validate_roms(const scemu_roms_t *roms);
bool jv880_init(jv880_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void jv880_release(jv880_t *b);
void jv880_reset(jv880_t *b);
void jv880_run_frame(jv880_t *b);
bool jv880_idle(const jv880_t *b);
const char *jv880_set_board(jv880_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool jv880_has_board(const jv880_t *b, scemu_slot_kind_t kind, int slot);
const char *jv880_set_data_card(jv880_t *b, const void *image, size_t size, bool write_protected);
uint32_t jv880_sample_rate(const jv880_t *b);
void jv880_button(jv880_t *b, scemu_button_t button, bool down);
void jv880_dial(jv880_t *b, int steps);
bool jv880_factory_reset(jv880_t *b);

struct state_registry;
void jv880_state_register(jv880_t *b, struct state_registry *reg);

#endif
