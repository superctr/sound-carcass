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

namespace scemu::analog
{

enum Sc55OutMachine
{
	SC55_OUT_SC55,
	SC55_OUT_JV30,
	SC55_OUT_SCC1,
	SC55_OUT_SC55MK2,
	SC55_OUT_SC88VL,
	SC55_OUT_JV50,
	SC55_OUT_MACHINES
};

constexpr int SC55_OUT_CHANNELS = 2;

/* linear circuits, a machine each: the model is a Linear */
extern const Circuit sc55_out_circuits[SC55_OUT_MACHINES];

/* samples a word of the SC-88VL's board circuit */
constexpr int SC55_OUT_PHASES = 2;

/* the SC-88VL at two samples a word, at the frame's start and half a frame on: the signal at the jack to 32 kHz, the
 * hold's images above 16 kHz in it.  The model is a Phased */
extern const Circuit sc55_out_sc88vl_phased_circuit;

}

#endif
