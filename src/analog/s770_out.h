/* The S-770's and S-750's output stage (one analog board) and the DJ-70's and DJ-70mkII's: one 20-bit D/A
 * (PCM64P; the DJ-70's PCM54HP) shared in time by eight slots, its I/V (AD847), a 4051 that hands each slot's
 * word to its own 5.6 nF hold and M5238 follower, the 4502-069 LC module with its lift into an NE5532 stage,
 * and the tails to the jacks, the volumes fully up.  A frame's eight words in the 4051's order (X0 STEREO L,
 * X1 STEREO R, X2-X7 INDIVIDUAL 1-6; on the DJ-70s X2 the cue the PHONES take, X3-X7 not heard).  The S-770's
 * outputs are the eight jacks, the DJ-70's STEREO L, R and PHONES (linear: its amplifier clips above about
 * -12 dBFS, the model does not).  The MIX's slots and gates run on a clock of 800 times the rate, so each
 * rate has its own entry: the S-770 at 44.1, 48 and 32 kHz (the last locked to a digital input), the DJ-70s
 * at 44.1 kHz.  Every output is the circuit's latency late, the slots' skew within the frame kept.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_S770_OUT_H
#define SCEMU_S770_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

constexpr int S770_OUT_SLOTS = 8;
constexpr int S770_OUT_CHANNELS = 8;
constexpr int DJ70_OUT_CHANNELS = 3;

/* linear circuits: the model is a Linear.  The S-750 takes the S-770's */
extern const Circuit s770_out_circuit, dj70_out_circuit;

}

#endif
