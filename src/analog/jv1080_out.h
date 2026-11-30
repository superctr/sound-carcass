/* The line outputs of the JV-1080 and the XP-50, word to jack with the volume fully up: the uPD63200 held a word
 * at 32 kHz and the op-amp stages behind it, each a third-order low-pass peaking near 17 kHz with a bass shelf.
 * JV-1080: three D/As, MIX (through the volume), DIRECT 1 and DIRECT 2 (not), the frame's six words MIX L, R,
 * DIRECT 1 L, R, DIRECT 2 L, R in and the six jacks out.  XP-50: one D/A, L and R.  Linear: where the bass shelf
 * lifts a word within about 3 dB of full scale past the op-amps' swing (below about 80 Hz on the JV-1080's
 * +-12 V, 60 Hz on the XP-50's +-15 V, whatever the volume on the JV-1080), the model does not clip.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_JV1080_OUT_H
#define SCEMU_JV1080_OUT_H

#include "analog/analog.h"

typedef enum jv1080_out_machine
{
	JV1080_OUT_JV1080,
	JV1080_OUT_XP50,
	JV1080_OUT_MACHINES
} jv1080_out_machine_t;

#define JV1080_OUT_JV1080_CHANNELS 6
#define JV1080_OUT_XP50_CHANNELS 2

/* linear circuits, a machine each: the model is an analog_linear_t */
extern const analog_circuit_t jv1080_out_circuits[JV1080_OUT_MACHINES];

#endif
