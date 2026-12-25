/* The samplers' input knobs as their circuits have them: a knob's gain at its place 0-127, the input stage's clip
 * ahead of the last knob, and the host's level: a full-scale host sine stands for +4 dBu at the jack.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_INPUT_KNOBS_H
#define SCEMU_INPUT_KNOBS_H

namespace scemu::host
{

#define SCEMU_INPUT_KNOB_TOP 127
#define SCEMU_INPUT_HOST_DBU 4.0          /* a full-scale host sine at the jack, dBu */

/* the gains along a model's input path from the host's words to the A/D's: pre, then a clip at clip (re full scale;
 * 0 none), then post; the words are then held to hold (re full scale), 1 where the A/D follows */
typedef struct scemu_input_path
{
	double pre, clip, post, hold;
} scemu_input_path_t;

/* whether a model's knob (its profile key: rec_level, rec_level_l, rec_level_r, sens) follows a law here */
bool scemu_input_knob(const char *model, const char *key);
/* the place a knob stands without the profile's key: where the host's words reach the A/D as they come, or nearest */
int scemu_input_knob_rest(const char *model, const char *key);
/* the A/D's full scale at the jack, dBu of a sine, at the model's reference (its attenuators at the top, its gains least) */
double scemu_input_full_scale_dbu(const char *model);
/* a channel's path: the places of the model's knobs by key (rec_level or rec_level_l / _r, sens), -1 where the profile
 * has none; a path of ones while every knob is at rest */
scemu_input_path_t scemu_input_path(const char *model, int post_place, int pre_place);
/* a knob's gain re the reference at a place (0-127): the law alone, without the host's level */
double scemu_input_knob_law(const char *model, const char *key, int place);

}

#endif
