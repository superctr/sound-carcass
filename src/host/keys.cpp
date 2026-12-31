/* The panels' keys by name, one table for every front end: the names the editor's panels give them
 * (src/editor/panel/<model>.json), which scgui, the plugin and scemu-cli take alike.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>
#include "host/keys.h"

namespace scemu::host
{

typedef struct key_name
{
	const char *name;
	scemu_button_t button;
} key_name_t;

static const key_name_t KEYS[] = {
	{ "exp", SCEMU_BUTTON_EXP }, { "preset", SCEMU_BUTTON_PRESET }, { "card", SCEMU_BUTTON_CARD },
	{ "user", SCEMU_BUTTON_USER }, { "gm", SCEMU_BUTTON_GM }, { "rhythm", SCEMU_BUTTON_RHYTHM },
	{ "patch", SCEMU_BUTTON_PATCH }, { "perform", SCEMU_BUTTON_PERFORM },
	{ "part-a", SCEMU_BUTTON_PART_1 }, { "part-b", SCEMU_BUTTON_PART_2 }, { "part-c", SCEMU_BUTTON_PART_3 },
	{ "part-d", SCEMU_BUTTON_PART_4 }, { "part-e", SCEMU_BUTTON_PART_5 }, { "part-f", SCEMU_BUTTON_PART_6 },
	{ "part-g", SCEMU_BUTTON_PART_7 }, { "part-h", SCEMU_BUTTON_PART_8 },
	{ "part-9", SCEMU_BUTTON_PART_9 }, { "part-10", SCEMU_BUTTON_PART_10 }, { "part-11", SCEMU_BUTTON_PART_11 },
	{ "part-12", SCEMU_BUTTON_PART_12 }, { "part-13", SCEMU_BUTTON_PART_13 }, { "part-14", SCEMU_BUTTON_PART_14 },
	{ "part-15", SCEMU_BUTTON_PART_15 }, { "part-16", SCEMU_BUTTON_PART_16 },
	{ "exit", SCEMU_BUTTON_EXIT }, { "palette", SCEMU_BUTTON_PALETTE }, { "system", SCEMU_BUTTON_SYSTEM },
	{ "utility", SCEMU_BUTTON_UTILITY }, { "part-select", SCEMU_BUTTON_PART_SELECT },
	{ "midi-message", SCEMU_BUTTON_MIDI_MESSAGE }, { "dec", SCEMU_BUTTON_DEC }, { "inc", SCEMU_BUTTON_INC },
	{ "up", SCEMU_BUTTON_CURSOR_UP }, { "down", SCEMU_BUTTON_CURSOR_DOWN }, { "left", SCEMU_BUTTON_CURSOR_LEFT },
	{ "right", SCEMU_BUTTON_CURSOR_RIGHT }, { "patch-finder", SCEMU_BUTTON_PATCH_FINDER },
	{ "effects", SCEMU_BUTTON_EFFECTS_ON_OFF }, { "undo", SCEMU_BUTTON_UNDO }, { "enter", SCEMU_BUTTON_ENTER },
	{ "shift", SCEMU_BUTTON_SHIFT }, { "disk", SCEMU_BUTTON_DISK },
	{ "preview", SCEMU_BUTTON_PREVIEW }, { "value", SCEMU_BUTTON_VALUE },
	{ "f1", SCEMU_BUTTON_F1 }, { "f2", SCEMU_BUTTON_F2 }, { "f3", SCEMU_BUTTON_F3 }, { "f4", SCEMU_BUTTON_F4 },
	{ "f5", SCEMU_BUTTON_F5 }, { "f6", SCEMU_BUTTON_F6 }, { "f7", SCEMU_BUTTON_F7 }, { "f8", SCEMU_BUTTON_F8 },
	{ "parameter", SCEMU_BUTTON_PARAMETER }, { "sound-a", SCEMU_BUTTON_SOUND_A }, { "sound-b", SCEMU_BUTTON_SOUND_B },
	{ "sound-c", SCEMU_BUTTON_SOUND_C }, { "sound-d", SCEMU_BUTTON_SOUND_D }, { "part-range", SCEMU_BUTTON_PAGE },
	{ "user-card", SCEMU_BUTTON_USER_CARD }, { "tone-select", SCEMU_BUTTON_TONE_SELECT }, { "edit", SCEMU_BUTTON_EDIT },
	{ "all", SCEMU_BUTTON_ALL }, { "mute", SCEMU_BUTTON_MUTE }, { "sc55-map", SCEMU_BUTTON_SC55_MAP },
	{ "sc88-map", SCEMU_BUTTON_SC88_MAP }, { "part-left", SCEMU_BUTTON_PART_LEFT }, { "part-right", SCEMU_BUTTON_PART_RIGHT },
	{ "instrument-left", SCEMU_BUTTON_INSTRUMENT_LEFT }, { "instrument-right", SCEMU_BUTTON_INSTRUMENT_RIGHT },
	{ "level-left", SCEMU_BUTTON_LEVEL_LEFT }, { "level-right", SCEMU_BUTTON_LEVEL_RIGHT },
	{ "pan-left", SCEMU_BUTTON_PAN_LEFT }, { "pan-right", SCEMU_BUTTON_PAN_RIGHT },
	{ "reverb-left", SCEMU_BUTTON_REVERB_LEFT }, { "reverb-right", SCEMU_BUTTON_REVERB_RIGHT },
	{ "chorus-left", SCEMU_BUTTON_CHORUS_LEFT }, { "chorus-right", SCEMU_BUTTON_CHORUS_RIGHT },
	{ "key-shift-left", SCEMU_BUTTON_KEY_SHIFT_LEFT }, { "key-shift-right", SCEMU_BUTTON_KEY_SHIFT_RIGHT },
	{ "midi-ch-left", SCEMU_BUTTON_MIDI_CH_LEFT }, { "midi-ch-right", SCEMU_BUTTON_MIDI_CH_RIGHT },
	{ "user-inst", SCEMU_BUTTON_USER_INST }, { "select", SCEMU_BUTTON_SELECT },
	{ "edit1-left", SCEMU_BUTTON_EDIT1_LEFT }, { "edit1-right", SCEMU_BUTTON_EDIT1_RIGHT },
	{ "edit2-left", SCEMU_BUTTON_EDIT2_LEFT }, { "edit2-right", SCEMU_BUTTON_EDIT2_RIGHT },
	{ "edit3-left", SCEMU_BUTTON_EDIT3_LEFT }, { "edit3-right", SCEMU_BUTTON_EDIT3_RIGHT },
	{ "map", SCEMU_BUTTON_MAP }, { "drum", SCEMU_BUTTON_DRUM }, { "solo", SCEMU_BUTTON_SOLO }, { "power", SCEMU_BUTTON_POWER },
	{ "write", SCEMU_BUTTON_WRITE }, { "info", SCEMU_BUTTON_INFO }, { "tone", SCEMU_BUTTON_TONE }, { "mfx", SCEMU_BUTTON_EFFECTS },
	{ "efx", SCEMU_BUTTON_EFFECTS }, { "chorus", SCEMU_BUTTON_CHORUS }, { "rx", SCEMU_BUTTON_RX }, { "category", SCEMU_BUTTON_PATCH_FINDER },
	{ "inst", SCEMU_BUTTON_DRUM }, { "bypass", SCEMU_BUTTON_BYPASS }, { "track-down", SCEMU_BUTTON_TRACK_DOWN },
	{ "digital-in", SCEMU_BUTTON_DIGITAL_IN }, { "line-in", SCEMU_BUTTON_LINE_IN }, { "mic-guitar", SCEMU_BUTTON_MIC_GUITAR },
	{ "mode", SCEMU_BUTTON_MODE }, { "menu", SCEMU_BUTTON_MENU }, { "list", SCEMU_BUTTON_LIST }, { "jump", SCEMU_BUTTON_JUMP },
	{ "stop-play", SCEMU_BUTTON_STOP_PLAY }, { "rec", SCEMU_BUTTON_REC }, { "fwd", SCEMU_BUTTON_FWD }, { "bwd", SCEMU_BUTTON_BWD },
	{ "reset", SCEMU_BUTTON_RESET }, { "arpeggio", SCEMU_BUTTON_ARPEGGIO }, { "dbeam", SCEMU_BUTTON_D_BEAM },
	{ "rtc-1", SCEMU_BUTTON_REALTIME_1 }, { "rtc-2", SCEMU_BUTTON_REALTIME_2 }, { "rtc-3", SCEMU_BUTTON_REALTIME_3 },
	{ "rtc-4", SCEMU_BUTTON_REALTIME_4 }, { "favorite-1", SCEMU_BUTTON_FAVORITE_1 }, { "favorite-2", SCEMU_BUTTON_FAVORITE_2 },
	{ "favorite-3", SCEMU_BUTTON_FAVORITE_3 }, { "favorite-4", SCEMU_BUTTON_FAVORITE_4 }, { "favorite-5", SCEMU_BUTTON_FAVORITE_5 },
	{ "favorite-6", SCEMU_BUTTON_FAVORITE_6 }, { "favorite-7", SCEMU_BUTTON_FAVORITE_7 }, { "favorite-8", SCEMU_BUTTON_FAVORITE_8 },
	{ "tva", SCEMU_BUTTON_TVA }, { "tvf", SCEMU_BUTTON_TVF }, { "pitch", SCEMU_BUTTON_PITCH }, { "lfo", SCEMU_BUTTON_LFO },
	{ "wave", SCEMU_BUTTON_WAVE }, { "control", SCEMU_BUTTON_CONTROL }, { "common", SCEMU_BUTTON_COMMON },
	{ "page-up", SCEMU_BUTTON_PAGE_UP }, { "page-down", SCEMU_BUTTON_PAGE_DOWN },
	{ "partial", SCEMU_BUTTON_PARTIAL }, { "name", SCEMU_BUTTON_NAME }, { "command", SCEMU_BUTTON_COMMAND },
	{ "next", SCEMU_BUTTON_NEXT }, { "previous", SCEMU_BUTTON_PREVIOUS }, { "home", SCEMU_BUTTON_HOME },
	{ "mark", SCEMU_BUTTON_MARK }, { "index", SCEMU_BUTTON_INDEX }, { "graphic", SCEMU_BUTTON_GRAPHIC },
	{ "sound", SCEMU_BUTTON_SOUND }, { "sound-play", SCEMU_BUTTON_SOUND_PLAY },
	{ "reverb", SCEMU_BUTTON_REVERB },
	{ "0", SCEMU_BUTTON_0 }, { "1", SCEMU_BUTTON_1 }, { "2", SCEMU_BUTTON_2 }, { "3", SCEMU_BUTTON_3 }, { "4", SCEMU_BUTTON_4 },
	{ "5", SCEMU_BUTTON_5 }, { "6", SCEMU_BUTTON_6 }, { "7", SCEMU_BUTTON_7 }, { "8", SCEMU_BUTTON_8 }, { "9", SCEMU_BUTTON_9 },
	{ "int", SCEMU_BUTTON_INT }, { "combi", SCEMU_BUTTON_COMBI }, { "prog", SCEMU_BUTTON_PROG }, { "seq", SCEMU_BUTTON_SEQ },
	{ "edit-combi", SCEMU_BUTTON_EDIT_COMBI }, { "edit-prog", SCEMU_BUTTON_EDIT_PROG }, { "global", SCEMU_BUTTON_GLOBAL },
	{ "bank-hold", SCEMU_BUTTON_BANK_HOLD }, { "compare", SCEMU_BUTTON_COMPARE }, { "bank", SCEMU_BUTTON_BANK }, { "start-stop", SCEMU_BUTTON_START_STOP },
};

/* the keys whose names mean another button on a model's panel: the Studio Canvases' EFFECTS and the SD-90's PAGE
 * keys, the Sound Canvases' EFFECTS, and the JD-990's keys under what its panel prints */
static const key_name_t SD_KEYS[] = {
	{ "effects", SCEMU_BUTTON_EFFECTS }, { "up", SCEMU_BUTTON_PAGE_UP }, { "down", SCEMU_BUTTON_PAGE_DOWN },
};
static const key_name_t SC_KEYS[] = {
	{ "effects", SCEMU_BUTTON_EFFECTS },
};
/* the Fantom's FAVORITE keys by the function keys they also are */
static const key_name_t FANTOM_KEYS[] = {
	{ "f1", SCEMU_BUTTON_FAVORITE_1 }, { "f2", SCEMU_BUTTON_FAVORITE_2 },
	{ "f3", SCEMU_BUTTON_FAVORITE_3 }, { "f4", SCEMU_BUTTON_FAVORITE_4 },
	{ "f5", SCEMU_BUTTON_FAVORITE_5 }, { "f6", SCEMU_BUTTON_FAVORITE_6 },
	{ "f7", SCEMU_BUTTON_FAVORITE_7 }, { "f8", SCEMU_BUTTON_FAVORITE_8 },
	{ "enter", SCEMU_BUTTON_FAVORITE_8 },
};
static const key_name_t JD_KEYS[] = {
	{ "system-setup", SCEMU_BUTTON_SYSTEM }, { "user-int", SCEMU_BUTTON_USER },
	{ "preset-a", SCEMU_BUTTON_SOUND_A }, { "preset-b", SCEMU_BUTTON_SOUND_B },
	{ "tone-switch-1", SCEMU_BUTTON_PART_1 }, { "tone-switch-2", SCEMU_BUTTON_PART_2 },
	{ "tone-switch-3", SCEMU_BUTTON_PART_3 }, { "tone-switch-4", SCEMU_BUTTON_PART_4 },
	{ "tone-select-1", SCEMU_BUTTON_PART_5 }, { "tone-select-2", SCEMU_BUTTON_PART_6 },
	{ "tone-select-3", SCEMU_BUTTON_PART_7 }, { "tone-select-4", SCEMU_BUTTON_PART_8 },
};

#define COUNT(a) (int)(sizeof(a) / sizeof((a)[0]))

/* each model's own names for its keys, by its series (a series of "SC-" names every Sound Canvas) or by its name; and
 * the names that mean a button beside its own, never given as its name */
typedef struct model_keys
{
	const char *series;
	const char *model;
	const key_name_t *keys;
	int count;
} model_keys_t;

#define KEYS(series, model, keys) { series, model, keys, COUNT(keys) }

static const key_name_t M1_KEYS[] = {
	{ "a", SCEMU_BUTTON_PART_1 }, { "b", SCEMU_BUTTON_PART_2 }, { "c", SCEMU_BUTTON_PART_3 }, { "d", SCEMU_BUTTON_PART_4 },
	{ "e", SCEMU_BUTTON_PART_5 }, { "f", SCEMU_BUTTON_PART_6 }, { "g", SCEMU_BUTTON_PART_7 }, { "h", SCEMU_BUTTON_PART_8 },
	{ "page-minus", SCEMU_BUTTON_PAGE_DOWN }, { "page-plus", SCEMU_BUTTON_PAGE_UP }, { "up", SCEMU_BUTTON_INC },
	{ "down", SCEMU_BUTTON_DEC },
};

static const key_name_t W01_KEYS[] = {
	{ "a", SCEMU_BUTTON_PART_1 }, { "b", SCEMU_BUTTON_PART_2 }, { "c", SCEMU_BUTTON_PART_3 }, { "d", SCEMU_BUTTON_PART_4 },
	{ "e", SCEMU_BUTTON_PART_5 }, { "f", SCEMU_BUTTON_PART_6 }, { "g", SCEMU_BUTTON_PART_7 }, { "h", SCEMU_BUTTON_PART_8 },
	{ "page-minus", SCEMU_BUTTON_PAGE_DOWN }, { "page-plus", SCEMU_BUTTON_PAGE_UP }, { "value-up", SCEMU_BUTTON_INC },
	{ "value-down", SCEMU_BUTTON_DEC }, { "cursor-up", SCEMU_BUTTON_CURSOR_UP }, { "cursor-down", SCEMU_BUTTON_CURSOR_DOWN }, { "int-card", SCEMU_BUTTON_CARD }, { "tens-hold", SCEMU_BUTTON_BANK_HOLD },
	{ "rec-write", SCEMU_BUTTON_REC },
};

static const key_name_t WS_KEYS[] = {
	{ "soft-1", SCEMU_BUTTON_F1 }, { "soft-2", SCEMU_BUTTON_F2 }, { "soft-3", SCEMU_BUTTON_F3 }, { "soft-4", SCEMU_BUTTON_F4 },
	{ "soft-5", SCEMU_BUTTON_F5 }, { "soft-6", SCEMU_BUTTON_F6 }, { "cursor-up", SCEMU_BUTTON_CURSOR_UP },
	{ "cursor-down", SCEMU_BUTTON_CURSOR_DOWN }, { "cursor-left", SCEMU_BUTTON_CURSOR_LEFT }, { "cursor-right", SCEMU_BUTTON_CURSOR_RIGHT },
	{ "jump-mark", SCEMU_BUTTON_JUMP }, { "minus", SCEMU_BUTTON_MINUS },
	{ "perf", SCEMU_BUTTON_PERFORM }, { "multi", SCEMU_BUTTON_MULTI }, { "page-plus", SCEMU_BUTTON_PAGE_UP },
	{ "page-minus", SCEMU_BUTTON_PAGE_DOWN }, { "plus-yes", SCEMU_BUTTON_INC }, { "minus-no", SCEMU_BUTTON_DEC },
	{ "write-compare", SCEMU_BUTTON_WRITE }, { "midi-global", SCEMU_BUTTON_MIDI },
};

static const key_name_t W03_KEYS[] = {
	{ "page-minus", SCEMU_BUTTON_PAGE_DOWN }, { "page-plus", SCEMU_BUTTON_PAGE_UP }, { "plus-1", SCEMU_BUTTON_INC },
	{ "minus-1", SCEMU_BUTTON_DEC }, { "plus-10", SCEMU_BUTTON_INC_10 }, { "minus-10", SCEMU_BUTTON_DEC_10 },
};

static const model_keys_t OWN_KEYS[] =
{
	KEYS("SD", NULL, SD_KEYS), KEYS("SC-", NULL, SC_KEYS), KEYS(NULL, "jd990", JD_KEYS),
	KEYS("M1", NULL, M1_KEYS), KEYS(NULL, "03rw", W03_KEYS), KEYS("01/W", NULL, W01_KEYS),
	KEYS("Wavestation", NULL, WS_KEYS),
};

static const model_keys_t ALIASES[] =
{
	KEYS(NULL, "fantom", FANTOM_KEYS),
};

static const key_name_t *keys_of(const model_keys_t *table, size_t size, const char *model, int *count)
{
	const scemu_model_info_t *info = model ? scemu_model_info(model) : NULL;
	for (size_t n = 0; model && n < size; n++)
		if (table[n].model ? !strcmp(model, table[n].model)
		                   : info && !strncmp(info->series, table[n].series, strlen(table[n].series)))
		{
			*count = table[n].count;
			return table[n].keys;
		}
	*count = 0;
	return NULL;
}

static const key_name_t *own_keys(const char *model, int *count)
{
	return keys_of(OWN_KEYS, COUNT(OWN_KEYS), model, count);
}

static const key_name_t *aliases(const char *model, int *count)
{
	return keys_of(ALIASES, COUNT(ALIASES), model, count);
}

int scemu_key_named(const char *model, const char *name)
{
	int count;
	const key_name_t *also = aliases(model, &count);
	for (int i = 0; i < count; i++)
		if (!strcmp(also[i].name, name))
			return (int)also[i].button;
	const key_name_t *own = own_keys(model, &count);
	for (int i = 0; i < count; i++)
		if (!strcmp(own[i].name, name))
			return (int)own[i].button;
	for (int i = 0; i < COUNT(KEYS); i++)
		if (!strcmp(KEYS[i].name, name))
			return (int)KEYS[i].button;
	return -1;
}

const char *scemu_key_name(const char *model, scemu_button_t button)
{
	int count;
	const key_name_t *own = own_keys(model, &count);
	for (int i = 0; i < count; i++)
		if (own[i].button == button)
			return own[i].name;
	for (int i = 0; i < COUNT(KEYS); i++)
		if (KEYS[i].button == button)
			return KEYS[i].name;
	return "";
}

const char *scemu_key_at(int n)
{
	return n >= 0 && n < COUNT(KEYS) ? KEYS[n].name : NULL;
}

const char *scemu_key_of_at(const char *model, int n)
{
	int count, more;
	const key_name_t *own = own_keys(model, &count);
	const key_name_t *also = aliases(model, &more);
	if (n >= 0 && n < count)
		return own[n].name;
	return n >= count && n < count + more ? also[n - count].name : NULL;
}

/* ---------------------------------------------------------------- the port for a mouse or a remote */

static const char *const EXT_PORTS[] = { "none", "mouse", "rc100", "rc100+mouse" };

int scemu_ext_port_named(const char *name)
{
	for (int i = 0; i < COUNT(EXT_PORTS); i++)
		if (!strcmp(EXT_PORTS[i], name))
			return i;
	return -1;
}

const char *scemu_ext_port_name(scemu_ext_port_t device)
{
	return (unsigned)device < (unsigned)COUNT(EXT_PORTS) ? EXT_PORTS[device] : "";
}

/* the RC-100's keys, in scemu_remote_key_t's order */
static const char *const REMOTE_KEYS[SCEMU_REMOTE_KEY_COUNT] = {
	"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "enter", "inc", "dec", "right", "left", "up", "down", "del", "ins",
	"play", "edit", "disk", "midi", "func", "utility", "menu", "sub-menu", "command", "execute", "f1", "f2", "f3",
	"start-stop", "rec",
};

int scemu_remote_key_named(const char *name)
{
	for (int i = 0; i < SCEMU_REMOTE_KEY_COUNT; i++)
		if (!strcmp(REMOTE_KEYS[i], name))
			return i;
	return -1;
}

const char *scemu_remote_key_at(int n)
{
	return n >= 0 && n < SCEMU_REMOTE_KEY_COUNT ? REMOTE_KEYS[n] : NULL;
}
}
