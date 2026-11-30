#ifndef SCEMU_JV1080_H
#define SCEMU_JV1080_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/jv1080_out.h"

/* The JV-1080 board.  One frame of the XP's sample clock is the unit of time: the SH7034
 * runs its 625 cycles, the gate array ticks, and the XP produces its sample. */

#define JV1080_SAMPLE_RATE 32000u
#define JV1080_SH1_CLOCK 20000000u
#define JV1080_CYCLE_QUARTERS_PER_FRAME 2500u

#define JV1080_BOOT_ROM_SIZE 0x10000
#define JV1080_PROGRAM_ROM_SIZE 0x100000
#define JV1080_WAVE_ROM_SIZE 0x800000
#define JV1080_WAVE_SPACE_SIZE 0x8000000
#define JV1080_RAM_SIZE 0x20000
#define JV1080_SRAM_SIZE 0x10000
#define JV1080_OUTPUTS 3
#define JV1080_MIDI_PORTS 1
#define JV1080_SETTLE_SECONDS 4u

#define JV1080_PCM_BASE 0x1000000u
#define JV1080_PCM_SIZE 0x800000u
#define JV1080_SRJV80_BASE 0x2000000u
#define JV1080_SRJV80_STRIDE 0x1000000u
#define JV1080_SRJV80_SIZE 0x800000u
#define JV1080_BOARDS (SCEMU_SRJV80_SLOTS + SCEMU_PCM_SLOTS)

#define JV1080_DISPLAY_REQUEST_CYCLES 800u
#define JV1080_TICK_A_FRAMES 32u
#define JV1080_TICK_B_FRAMES 128u
#define JV1080_TICK_C_FRAMES 320u
#define JV1080_KEY_FIFO 16
#define JV1080_DATA_CARD_MAX 0x10000u

typedef struct jv1080_ga
{
	uint8_t config[16];
	uint8_t leds[8];
	uint16_t pending;
	uint8_t scan_state[4];
	uint8_t port_out;
	uint8_t encoder_state;
	int16_t encoder_delta;
	uint8_t fifo[JV1080_KEY_FIFO];
	uint8_t head;
	uint8_t tail;
	uint8_t keys[4];
	uint8_t direct[2];
	uint8_t dial;
	int32_t dial_pending;
	uint32_t tick_a;
	uint32_t tick_b;
	uint32_t tick_c;
} jv1080_ga_t;

typedef struct jv1080
{
	jit_alloc_t jit;
	uint64_t base_id;
	uint64_t rom_id;

	uint8_t *boot_rom;
	uint8_t *program_rom;
	uint8_t *wave;
	uint64_t board_id[JV1080_BOARDS];
	bool board_present[JV1080_BOARDS];
	uint64_t pcm_out_until;          /* the frame up to which the PCM slot reads empty, after one card replaces another */
	uint8_t *ram;
	uint8_t *sram;
	bool blank_sram;

	uint8_t data_card[JV1080_DATA_CARD_MAX];
	uint32_t data_card_size;
	uint32_t data_card_writes;
	bool data_card_protected;

	sh2_t cpu;
	uint32_t cpu_overshoot;
	uint32_t cycle_quarters;
	uint32_t display_cycles;
	uint32_t display_period;
	space_t wave_space;              /* the wave ROMs' bus as the board answers it */
	xp_t xp;
	lcd_t lcd;
	scemu_lcd_t lcd_view;
	jv1080_ga_t ga;

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint8_t lcd_seen[80];
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} jv1080_t;

const char *jv1080_validate_roms(const scemu_roms_t *roms);
bool jv1080_init(jv1080_t *b, const scemu_roms_t *roms, const scemu_config_t *config);
void jv1080_release(jv1080_t *b);
void jv1080_reset(jv1080_t *b);
void jv1080_run_frame(jv1080_t *b);
bool jv1080_idle(const jv1080_t *b);
const char *jv1080_set_board(jv1080_t *b, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool jv1080_has_board(const jv1080_t *b, scemu_slot_kind_t kind, int slot);
const char *jv1080_set_data_card(jv1080_t *b, const void *image, size_t size, bool write_protected);
void jv1080_button(jv1080_t *b, scemu_button_t button, bool down);
void jv1080_dial(jv1080_t *b, int steps);
uint32_t jv1080_leds(const jv1080_t *b);
bool jv1080_factory_reset(jv1080_t *b);

struct state_registry;
void jv1080_state_register(jv1080_t *b, struct state_registry *reg);

#endif
