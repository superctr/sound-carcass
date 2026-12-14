/* The VOLUME knob (host/volume.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>
#include "host/volume.h"

namespace scemu::host
{

/* the model's fixed gain, and 64 times what is left of the gain that brings its sine to its family's
 * (docs/volume.md) */
static const struct
{
	const char *model;
	double fixed;
	int position;
} models[] = {
	{ "sc55", 1, 65 }, { "sc55mk2", 1, 63 }, { "sc88", 1, 64 }, { "sc88vl", 1, 64 }, { "sc88pro", 1, 64 },
	{ "vegspro", 1, 64 }, { "sc880", 1, 64 }, { "sc8820", 1, 70 }, { "sc8850", 1.41421356237, 62 },
	{ "jv1080", 2, 74 }, { "jv2080", 1, 64 }, { "xv3080", 1, 64 }, { "xv5080", 1, 64 }, { "fantom", 1, 64 },
	{ "sd80", 1, 64 }, { "sd90", 1, 64 },
	{ "jv880", 1, 64 },
	{ "jd990", 1, 64 },
	{ "s760", 1, 64 }, { "sp700", 1, 64 }, { "s770", 2, 64 }, { "s750", 2, 64 },
};

static int place(const char *model)
{
	for (int n = 0; model && n < (int)(sizeof(models) / sizeof(models[0])); n++)
		if (!strcmp(models[n].model, model))
			return n;
	return -1;
}

int scemu_volume_default(const char *model)
{
	const int n = place(model);
	return n < 0 ? SCEMU_VOLUME_UNITY : models[n].position;
}

double scemu_volume_gain(const char *model, double position)
{
	const int n = place(model);
	if (!(position > 0))
		position = 0;
	if (position > SCEMU_VOLUME_TOP)
		position = SCEMU_VOLUME_TOP;
	return (n < 0 ? 1 : models[n].fixed) * position / SCEMU_VOLUME_UNITY;
}
}
