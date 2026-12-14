/* The VOLUME knob, the same for every machine and front end: its position 0 to 127, the gain that position over 64,
 * so silence at 0, the machine's own level at 64 (0 dB) and twice it at the top (+5.95 dB).  After the knob a model
 * far under its family has a fixed gain of its own, and each model starts at the position that puts it level with
 * the rest of its family (docs/volume.md).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_VOLUME_H
#define SCEMU_VOLUME_H

namespace scemu::host
{

#define SCEMU_VOLUME_TOP 127
#define SCEMU_VOLUME_UNITY 64

/* the model's starting position; SCEMU_VOLUME_UNITY for one not in the table */
int scemu_volume_default(const char *model);
/* the model's gain at a position: its own fixed gain, times 1.0 at SCEMU_VOLUME_UNITY */
double scemu_volume_gain(const char *model, double position);

}

#endif
