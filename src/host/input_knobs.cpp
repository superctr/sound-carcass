/* The samplers' input knobs (host/input_knobs.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <math.h>
#include <string.h>
#include "host/input_knobs.h"

namespace scemu::host
{

enum Law
{
	LAW_NONE,
	LAW_S770_REC,
	LAW_S770_SENS,
	LAW_S760_REC,
};

static const struct
{
	const char *model;
	double full_scale_dbu;
	Law post, pre;
	const char *post_keys[2];
	double clip_db;
} MODELS[] = {
	{ "s770", -1.18, LAW_S770_REC, LAW_S770_SENS, { "rec_level_l", "rec_level_r" }, 17.4 },
	{ "s750", -1.18, LAW_S770_REC, LAW_S770_SENS, { "rec_level_l", "rec_level_r" }, 17.4 },
	{ "s760", -15.04, LAW_S760_REC, LAW_NONE, { "rec_level", nullptr }, 36.7 },
};

static int model_of(const char *model)
{
	for (size_t n = 0; model && n < sizeof(MODELS) / sizeof(MODELS[0]); n++)
		if (!strcmp(model, MODELS[n].model))
			return (int)n;
	return -1;
}

/* a pot of r with rs above it, its wiper into rl (0 none): the wiper's share of the source at t along the travel */
static double divider(double t, double r, double rs, double rl)
{
	double lower = t * r;
	if (rl > 0)
		lower = lower * rl / (lower + rl);
	return lower / (rs + (1 - t) * r + lower);
}

/* a non-inverting stage with rf from its output to its inverting input, which takes the wiper of a divider (top from
 * the output, bottom to ground) through a capacitor: lower the divider's resistance below the wiper, upper above */
static double shunt_gain(double lower, double upper, double rf)
{
	const double k = lower / (lower + upper), rth = lower * upper / (lower + upper);
	return (rth + rf) / (rth + k * rf);
}

static double law_raw(Law law, double x)
{
	switch (law)
	{
	case LAW_S770_REC: return divider(x, 10e3, 0, 47e3);
	case LAW_S770_SENS: return shunt_gain(3000 * (1 - x) + 12, 3300 + 3000 * x, 47e3);
	case LAW_S760_REC: return x;
	default: return 1;
	}
}

/* the law re its reference: an attenuator's top, a gain control's least */
static double law_at(Law law, int place)
{
	const double x = (double)(place < 0 ? 0 : place > SCEMU_INPUT_KNOB_TOP ? SCEMU_INPUT_KNOB_TOP : place) / SCEMU_INPUT_KNOB_TOP;
	const double ref = law == LAW_S770_SENS ? law_raw(law, 0) : law_raw(law, 1);
	return law_raw(law, x) / ref;
}

/* the host's level against the A/D's full scale at the reference */
static double host_level(int n)
{
	return pow(10, (SCEMU_INPUT_HOST_DBU - MODELS[n].full_scale_dbu) / 20);
}

static Law law_of(int n, const char *key)
{
	if (n < 0 || !key)
		return LAW_NONE;
	for (const char *k : MODELS[n].post_keys)
		if (k && !strcmp(k, key))
			return MODELS[n].post;
	return MODELS[n].pre != LAW_NONE && !strcmp(key, "sens") ? MODELS[n].pre : LAW_NONE;
}

bool scemu_input_knob(const char *model, const char *key)
{
	return law_of(model_of(model), key) != LAW_NONE;
}

int scemu_input_knob_rest(const char *model, const char *key)
{
	const int n = model_of(model);
	const Law law = law_of(n, key);
	if (law == LAW_NONE || law == MODELS[n].pre)
		return 0;
	const double want = -20 * log10(host_level(n));
	int best = SCEMU_INPUT_KNOB_TOP;
	double off = 1e9;
	for (int p = 1; p <= SCEMU_INPUT_KNOB_TOP; p++)
	{
		const double d = fabs(20 * log10(law_at(law, p)) - want);
		if (d < off)
			off = d, best = p;
	}
	return best;
}

double scemu_input_full_scale_dbu(const char *model)
{
	const int n = model_of(model);
	return n < 0 ? 0 : MODELS[n].full_scale_dbu;
}

double scemu_input_knob_law(const char *model, const char *key, int place)
{
	const Law law = law_of(model_of(model), key);
	return law == LAW_NONE ? 1 : law_at(law, place);
}

scemu_input_path_t scemu_input_path(const char *model, int post_place, int pre_place)
{
	const int n = model_of(model);
	scemu_input_path_t path = { 1, 0, 1, 1 };
	if (n < 0)
		return path;
	const double clip = MODELS[n].clip_db > 0 ? pow(10, MODELS[n].clip_db / 20) : 0;
	const double pre = pre_place < 0 || MODELS[n].pre == LAW_NONE ? 1 : law_at(MODELS[n].pre, pre_place);
	if (post_place < 0)
	{
		/* the last knob at rest takes the host's level away again, exactly */
		path.pre = pre;
		path.clip = pre == 1 ? 0 : clip / host_level(n);
		return path;
	}
	path.pre = host_level(n) * pre;
	path.clip = clip;
	path.post = law_at(MODELS[n].post, post_place);
	return path;
}

}
