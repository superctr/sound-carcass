/* The JD-990's output stage (service notes p.13, p.15): the PCM61P's I/V, the 4051 and its eight holds, the
 * multiple-feedback low-pass with its bass shelf, and the tails to MIX OUT and DIRECT OUT 1-3, the volume fully
 * up.  A frame's eight words MIX L, R, DIRECT 1 L ... 3 R in, the eight jacks out.  Output k is the circuit's
 * latency less k / 8 frames late: the eight slots of the frame are not kept apart.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_JD990_OUT_H
#define SCEMU_JD990_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

constexpr int JD990_OUT_CHANNELS = 8;

/* a linear circuit: its model is a Linear */
extern const Circuit jd990_out_circuit;

}

#endif
