/* The Sound Canvas boards' own terms, beside scemu's: which machine of a board's family it is and the MIDI ports by
 * name.  The SC-8850 takes the CPU's own 64 KB ROM as boot_rom and its 2 MB tone parameter flash as tone_rom,
 * program_rom its 1 MB program flash; the SC-8820 the 64 KB CPU ROM too, its 2 MB flash (program and tone parameters
 * in one) as program_rom and no tone_rom.  The SC-55mkII and the SC-55 take their H8/532's 32 KB internal ROM as
 * boot_rom.  The wave sets are periph/wave_rom.c's.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef BOARD_SC_H
#define BOARD_SC_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "scemu/scemu.h"
#include "core/state.h"
#include "core/midi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The machines by number, as the boards tell them apart. */
typedef enum sc_model
{
	SC_MODEL_SC88,
	SC_MODEL_SC88VL,
	SC_MODEL_SC88PRO,
	SC_MODEL_VEGSPRO,
	SC_MODEL_SC8850,
	SC_MODEL_SC55MK2,
	SC_MODEL_SC8820,
	SC_MODEL_SC55,
	SC_MODEL_SC880,
	SC_MODEL_COUNT
} sc_model_t;

/* MIDI ports.  The Pro's front panel jack is a switch onto port B.  The SC-8850 adds C and D, which only its USB port
 * carries.  The SC-8820 has one MIDI IN jack, port A; its USB carries A and B. */
enum { SC_MIDI_IN_A = 0, SC_MIDI_IN_B = 1, SC_MIDI_IN_C = 2, SC_MIDI_IN_D = 3 };

/* the panels' EFFECTS key, which the API also calls EFFECTS ON/OFF */
static inline scemu_button_t sc_button(scemu_button_t button)
{
	return button == SCEMU_BUTTON_EFFECTS_ON_OFF ? SCEMU_BUTTON_EFFECTS : button;
}

#ifdef __cplusplus
}
#endif

#endif
