/* The line outputs of the machines with delta-sigma D/As, word to jack with the volume fully up: the converter
 * (AK4324, AK4393 or PCM1716) flat through its pass band, and the op-amp stages behind it.  XV-5080 (44.1 or 48 kHz),
 * XV-3080 and XV-5050 (AK4324, differential stage, Sallen-Key at 23.5 kHz); SC-8850 and SC-8820 (an MFB
 * low-pass at 16 kHz); SD-80 (PCM1716, Sallen-Key at 31 kHz); XV-2020 (a differential MFB, flat in band);
 * Fantom FA-76 (AK4393, differential stage, the XV-5080's Sallen-Key, a 20 kHz RC pole in the line tail);
 * S-760 (AK4328 at 44.1, 48 or 32 kHz, a x3.2 stage, flat in band; STEREO OUT A and B through the one table).
 * Linear: where a stage's supply clips at full scale (the SC-8820's and XV-2020's +-5 V boards, near 0 dBFS),
 * the model does not.  The words are the D/A's own at the entry's rate, every output pair of the machine a call,
 * each pair through the same stages; the XV-5080's entry names its 48 kHz one, the S-760's its 48 and 32 kHz.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_XV_OUT_H
#define SCEMU_XV_OUT_H

#include "analog/analog.h"

typedef enum xv_out_machine
{
	XV_OUT_XV5080,
	XV_OUT_XV5080_48K,
	XV_OUT_XV3080,
	XV_OUT_SC8850,
	XV_OUT_SC8820,
	XV_OUT_SD80,
	XV_OUT_XV5050,
	XV_OUT_XV2020,
	XV_OUT_FANTOM,
	XV_OUT_S760,
	XV_OUT_S760_48K,
	XV_OUT_S760_32K,
	XV_OUT_MACHINES
} xv_out_machine_t;

#define XV_OUT_CHANNELS 2            /* a pair; a circuit has its machine's pairs */

/* linear circuits, a machine and rate each: the model is an analog_linear_t */
extern const analog_circuit_t xv_out_circuits[XV_OUT_MACHINES];

#endif
