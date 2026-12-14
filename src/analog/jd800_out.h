/* The JD-800's output stage (service notes p.25) and the SP-700's (p.7): the PCM61's I/V, the 4051 and its
 * holds, the 4502-069 LC module with its lift into an NE5532 stage, and the tails to the jacks, the volumes fully
 * up.  The JD-800: a frame's words MIX L, MIX R, DIRECT L, DIRECT R in and those four jacks out, MIX through the
 * MIX sum, VR1 and the return amplifier; a DIRECT jack left empty, as the board ships, sends its channel into the
 * MIX sum, and with plugs in both it does not (the plugged circuit).  The SP-700: the eight words A L, A R,
 * B L ... D R in slot order and the eight jacks, STEREO OUT A through VR1 and a follower, B-D direct, at 48 kHz
 * and at 44.1 kHz, where the frame is longer and the last slot's gate with it.  Every
 * output is the circuit's latency late, the slots' skew within the frame kept.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_JD800_OUT_H
#define SCEMU_JD800_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

constexpr int JD800_OUT_CHANNELS = 4;
constexpr int SP700_OUT_CHANNELS = 8;

/* linear circuits: the model is a Linear */
extern const Circuit jd800_out_circuit, jd800_out_plugged_circuit, sp700_out_circuit;

}

#endif
