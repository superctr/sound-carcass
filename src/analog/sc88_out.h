/* The line outputs of the SC-88, the SC-88Pro (OUTPUT 1 and OUTPUT 2) and the JV-2080 (MIX and DIRECT), word to
 * jack with the volume fully up: a PCM69A current D/A held a word, its I/V stage and the op-amp stages behind it
 * (on the SC-88Pro and the JV-2080 a third-order low-pass, on the JV-2080 a bass shelf as well).  Linear: where
 * the JV-2080's stages clip (DIRECT and MIX from about -4 dBFS, its phones from -13), the model does not.  The
 * words are the D/A's own, 32 kHz, one a channel a frame, a pair a call.
 *
 * The boards' circuits give two samples a word (SC88_OUT_PHASES), at the frame's start and half a frame on: the
 * signal at the jack to 32 kHz, the hold's images above 16 kHz in it.  The entries at one sample a word stay beside
 * them, the SC-880's stand-in among them.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_SC88_OUT_H
#define SCEMU_SC88_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

enum Sc88OutMachine
{
	SC88_OUT_SC88,
	SC88_OUT_SC88PRO,
	SC88_OUT_SC88PRO2,
	SC88_OUT_JV2080,
	SC88_OUT_JV2080DIR,
	SC88_OUT_MACHINES
};

constexpr int SC88_OUT_CHANNELS = 2;

/* linear circuits, an output pair each: the model is a Linear */
extern const Circuit sc88_out_circuits[SC88_OUT_MACHINES];
/* the SC-88Pro's OUTPUT 1 and OUTPUT 2 as one circuit: four words in, four jacks out.  It stands in for the
 * SC-880's, whose own circuit is not read */
extern const Circuit sc88_out_sc88pro_circuit;
/* the JV-2080's MIX, OUTPUT 1 and OUTPUT 2 as one circuit: six words in, six jacks out */
extern const Circuit sc88_out_jv2080_circuit;

/* samples a word of the boards' circuits */
constexpr int SC88_OUT_PHASES = 2;

/* the SC-88's pair, the SC-88Pro's two and the JV-2080's three at two samples a word: the model is a Phased */
extern const Circuit sc88_out_sc88_phased_circuit;
extern const Circuit sc88_out_sc88pro_phased_circuit;
extern const Circuit sc88_out_jv2080_phased_circuit;

}

#endif
