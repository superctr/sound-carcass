/* The VOLUME knob, the same for every machine and front end: its position 0 to 127, the gain that position over 64,
 * so silence at 0, the machine's level at 64, its middle, where it starts, and twice that at the top (+5.95 dB).
 * Before the knob a model has a fixed gain that puts it level with the rest of its family (docs/volume.md).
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

/* the model's gain at a position: its own fixed gain, times 1.0 at SCEMU_VOLUME_UNITY */
double scemu_volume_gain(const char *model, double position);

}

#endif
