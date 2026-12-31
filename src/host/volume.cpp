/* The VOLUME knob (host/volume.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>
#include "host/volume.h"

namespace scemu::host
{

/* the gain that brings a model level with its family (docs/volume.md); 1 for one not here */
static const struct
{
	const char *model;
	double fixed;
} models[] = {
	{ "sc55", 1.015625 }, { "sc55mk2", 0.984375 }, { "sc8820", 1.09375 }, { "sc8850", 1.37001953125 },
	{ "jv1080", 2.3125 },
	{ "s770", 2 }, { "s750", 2 },
	{ "01rw", 0.3828125 }, { "03rw", 0.4140625 }, { "wsad", 0.53125 }, { "wssr", 0.515625 },
};

double scemu_volume_gain(const char *model, double position)
{
	double fixed = 1;
	for (const auto &m : models)
		if (model && !strcmp(m.model, model))
			fixed = m.fixed;
	if (!(position > 0))
		position = 0;
	if (position > SCEMU_VOLUME_TOP)
		position = SCEMU_VOLUME_TOP;
	return fixed * position / SCEMU_VOLUME_UNITY;
}
}
