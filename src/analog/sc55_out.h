/* The line outputs of the GP and XP Sound Canvases and their kin, word to jack with the volume fully up: the
 * resistor-string D/A (uPD6376 or uPD63200) held a word, and the op-amp stages behind it.  Linear: where a
 * board's single supply clips its last stage at full volume (SC-55 from about -13 dBFS, SCC-1 from -8), the
 * model does not.  The words are the D/A's own at the entry's rate, a pair a call: a GP machine's two a frame,
 * an XP's one.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_SC55_OUT_H
#define SCEMU_SC55_OUT_H

#include "analog/analog.h"

typedef enum sc55_out_machine
{
	SC55_OUT_SC55,
	SC55_OUT_JV30,
	SC55_OUT_SCC1,
	SC55_OUT_SC55MK2,
	SC55_OUT_SC88VL,
	SC55_OUT_JV50,
	SC55_OUT_MACHINES
} sc55_out_machine_t;

#define SC55_OUT_CHANNELS 2

/* linear circuits, a machine each: the model is an analog_linear_t */
extern const analog_circuit_t sc55_out_circuits[SC55_OUT_MACHINES];

#endif
