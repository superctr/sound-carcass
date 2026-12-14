/* scgui: the playlist, and who runs it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include "scgui/playlist.h"

namespace scemu::scgui
{
using namespace scemu::smf;


const char *const playlist_mode_words[PLAYLIST_MODE_COUNT] = { "list", "brush" };

/* what a mode does with the list's rows and keys; the rows themselves are moved before it is told */
typedef struct playlist_mode_ops
{
	playlist_mode_t id;
	void (*enter)(playlist_t *p, uint64_t now);
	void (*leave)(playlist_t *p, uint64_t now);
	void (*key)(playlist_t *p, playlist_key_t key, uint64_t now);
	void (*choose)(playlist_t *p, int index, uint64_t now);
	void (*inserted)(playlist_t *p, int at, int count, bool was_empty, uint64_t now);
	void (*removed)(playlist_t *p, int index, uint64_t now);
	void (*moved)(playlist_t *p, int from, int to);
	void (*cleared)(playlist_t *p, uint64_t now);
	void (*tick)(playlist_t *p, uint64_t now);
	void (*lost)(playlist_t *p, uint64_t now);
	bool (*playing)(const playlist_t *p);
	bool (*paused)(const playlist_t *p);
} playlist_mode_ops_t;

static const char *path_of(const playlist_t *p, int index)
{
	return index >= 0 && index < p->count ? p->paths[index] : NULL;
}

/* the player holds a row's song, read in when it does not already */
static void hold(playlist_t *p, int index)
{
	const char *path = path_of(p, index);
	if (!path)
		return;
	p->player.load(p->player.user, path);
	p->loaded = index;
}

/* a row followed through a move: where it is now */
static int follow_move(int row, int from, int to)
{
	if (row == from)
		return to;
	if (from < row && row <= to)
		return row - 1;
	if (to <= row && row < from)
		return row + 1;
	return row;
}

/* ---------------------------------------------------------------- the list runs the player */

static void prepare(playlist_t *p, int index)
{
	const char *path = path_of(p, index);
	if (path && p->player.prepare)
		p->player.prepare(p->player.user, path);
}

static void list_play(playlist_t *p, int index)
{
	if (!path_of(p, index))
		return;
	p->current = index;
	p->paused = false;
	hold(p, index);
	p->player.start(p->player.user, 0);
	p->finished = false;
	prepare(p, index + 1);
}

static void list_enter(playlist_t *p, uint64_t now)
{
	p->paused = p->seen.paused;
}

static void list_leave(playlist_t *p, uint64_t now)
{
}

static void list_key(playlist_t *p, playlist_key_t key, uint64_t now)
{
	switch (key)
	{
	case PLAYLIST_PREV:
		if (p->current > 0)
			list_play(p, p->current - 1);
		break;
	case PLAYLIST_NEXT:
		if (p->current + 1 < p->count)
			list_play(p, p->current + 1);
		break;
	case PLAYLIST_TOGGLE:
		/* nothing playing: the row selected, or the first */
		if (p->loaded < 0 || !(p->seen.playing || p->paused))
			list_play(p, p->current >= 0 ? p->current : 0);
		else
		{
			p->paused = !p->paused;
			p->player.pause(p->player.user, p->paused);
		}
		break;
	case PLAYLIST_STOP:
		p->player.unload(p->player.user);
		p->loaded = p->current = -1;
		p->paused = false;
		break;
	}
}

static void list_choose(playlist_t *p, int index, uint64_t now)
{
	list_play(p, index);
}

static void list_inserted(playlist_t *p, int at, int count, bool was_empty, uint64_t now)
{
	if (p->current >= at)
		p->current += count;
	if (was_empty && p->count)
		list_play(p, 0);
}

static void list_removed(playlist_t *p, int index, uint64_t now)
{
	if (index == p->current)
		p->current = -1;
	else if (index < p->current)
		p->current--;
}

static void list_moved(playlist_t *p, int from, int to)
{
	p->current = follow_move(p->current, from, to);
}

static void list_cleared(playlist_t *p, uint64_t now)
{
	p->current = -1;
	p->paused = false;
}

/* a song run out is followed by the next row */
static void list_tick(playlist_t *p, uint64_t now)
{
	const bool finished = p->seen.finished;
	if (finished && !p->finished && p->current >= 0 && p->current + 1 < p->count)
		list_play(p, p->current + 1);
	else
		p->finished = finished;
}

static void list_lost(playlist_t *p, uint64_t now)
{
	p->paused = false;
}

static bool list_playing(const playlist_t *p)
{
	return p->loaded >= 0 && p->seen.playing;
}

static bool list_paused(const playlist_t *p)
{
	return p->loaded >= 0 && p->paused;
}

static const playlist_mode_ops_t LIST = {
	PLAYLIST_LIST, list_enter, list_leave, list_key, list_choose, list_inserted, list_removed, list_moved, list_cleared,
	list_tick, list_lost, list_playing, list_paused
};

/* ---------------------------------------------------------------- the Sound Brush runs it */

static void brush_act_load(void *user, int song)
{
	hold((playlist_t *)user, song);
}

static void brush_act_start(void *user, int song, uint64_t frame)
{
	playlist_t *p = (playlist_t *)user;
	if (song != p->loaded || !p->seen.loaded)
		hold(p, song);
	p->player.start(p->player.user, frame);
}

static void brush_act_stop(void *user)
{
	playlist_t *p = (playlist_t *)user;
	p->player.stop(p->player.user);
}

static void brush_act_pause(void *user, bool paused)
{
	playlist_t *p = (playlist_t *)user;
	p->player.pause(p->player.user, paused);
}

static void brush_act_seek(void *user, uint32_t bar)
{
	playlist_t *p = (playlist_t *)user;
	p->player.seek(p->player.user, bar);
}

static void brush_act_tempo(void *user, double factor)
{
	playlist_t *p = (playlist_t *)user;
	p->player.tempo(p->player.user, factor);
}

static void brush_act_eject(void *user)
{
	playlist_clear((playlist_t *)user, ((playlist_t *)user)->brush.now);
}

static void brush_act_settings(void *user)
{
	playlist_t *p = (playlist_t *)user;
	if (p->player.brush_settings)
		p->player.brush_settings(p->player.user);
}

static void brush_act_record(void *user, bool on, int tempo)
{
	playlist_t *p = (playlist_t *)user;
	if (p->player.record)
		p->player.record(p->player.user, on, tempo);
}

static void brush_act_prepare(void *user, int song)
{
	prepare((playlist_t *)user, song);
}

static const brush_actions_t BRUSH_ACTIONS = {
	brush_act_load, brush_act_start, brush_act_stop, brush_act_pause, brush_act_seek, brush_act_tempo,
	brush_act_eject, brush_act_settings, brush_act_record, brush_act_prepare
};

static void brush_follow(playlist_t *p)
{
	p->current = brush_song(&p->brush);
}

static brush_player_t brush_report(const playlist_t *p)
{
	return (brush_player_t){ p->seen.loaded, p->seen.ended, p->seen.bar, p->seen.bars, p->seen.tempo, p->seen.frame,
	                         p->seen.reads };
}

static void brush_enter(playlist_t *p, uint64_t now)
{
	const bool playing = p->current >= 0 && p->loaded == p->current && (p->seen.playing || p->paused);
	brush_attach(&p->brush, p->count, p->current, playing, p->paused, now);
	p->player.brush(p->player.user, true);
	const brush_player_t pl = brush_report(p);
	brush_tick(&p->brush, now, &pl);
	brush_follow(p);
}

static void brush_leave(playlist_t *p, uint64_t now)
{
	p->player.brush(p->player.user, false);
	p->paused = p->brush.paused;
	brush_follow(p);
	/* a song counting down to its start starts now */
	if (p->brush.countdown)
		list_play(p, p->current);
}

static void brush_press(playlist_t *p, brush_key_t key, uint64_t now)
{
	brush_key(&p->brush, key, true, now);
	brush_key(&p->brush, key, false, now);
	const brush_player_t pl = brush_report(p);
	brush_tick(&p->brush, now, &pl);
	brush_follow(p);
}

static void brush_mode_key(playlist_t *p, playlist_key_t key, uint64_t now)
{
	switch (key)
	{
	case PLAYLIST_PREV: brush_press(p, BRUSH_KEY_SONG_LEFT, now); break;
	case PLAYLIST_NEXT: brush_press(p, BRUSH_KEY_SONG_RIGHT, now); break;
	/* PAUSE while a song plays, PLAY when none does, since PAUSE means nothing to the SB-55 then */
	case PLAYLIST_TOGGLE: brush_press(p, brush_playing(&p->brush) ? BRUSH_KEY_PAUSE : BRUSH_KEY_PLAY, now); break;
	case PLAYLIST_STOP: brush_press(p, BRUSH_KEY_STOP, now); break;
	}
}

static void brush_choose(playlist_t *p, int index, uint64_t now)
{
	brush_select(&p->brush, index, true, now);
	brush_follow(p);
}

static void brush_inserted(playlist_t *p, int at, int count, bool was_empty, uint64_t now)
{
	/* files put on an empty list play, as they do when the list runs itself, auto play or not */
	if (was_empty)
	{
		brush_set_disk(&p->brush, p->count, now);
		if (!brush_playing(&p->brush) && !p->brush.standby)
			brush_select(&p->brush, 0, true, now);
	}
	else
		for (int n = 0; n < count; n++)
			brush_insert(&p->brush, at + n);
	brush_follow(p);
}

static void brush_removed(playlist_t *p, int index, uint64_t now)
{
	brush_remove(&p->brush, index, now);
	brush_follow(p);
}

static void brush_moved(playlist_t *p, int from, int to)
{
	brush_move(&p->brush, from, to);
	brush_follow(p);
}

static void brush_cleared(playlist_t *p, uint64_t now)
{
	brush_set_disk(&p->brush, 0, now);
	brush_follow(p);
}

static void brush_mode_tick(playlist_t *p, uint64_t now)
{
	const brush_player_t pl = brush_report(p);
	brush_tick(&p->brush, now, &pl);
	brush_follow(p);
}

static void brush_lost(playlist_t *p, uint64_t now)
{
	brush_stop(&p->brush, now);
	p->player.brush(p->player.user, true);
	brush_follow(p);
}

static bool brush_mode_playing(const playlist_t *p)
{
	return brush_playing(&p->brush);
}

static bool brush_mode_paused(const playlist_t *p)
{
	return p->brush.paused;
}

static const playlist_mode_ops_t BRUSH = {
	PLAYLIST_BRUSH, brush_enter, brush_leave, brush_mode_key, brush_choose, brush_inserted, brush_removed, brush_moved,
	brush_cleared, brush_mode_tick, brush_lost, brush_mode_playing, brush_mode_paused
};

static const playlist_mode_ops_t *const MODES[PLAYLIST_MODE_COUNT] = { &LIST, &BRUSH };

/* ---------------------------------------------------------------- the list */

void playlist_init(playlist_t *p, const playlist_player_t *player)
{
	memset(p, 0, sizeof(*p));
	p->player = *player;
	p->current = p->loaded = -1;
	p->mode = &LIST;
	brush_init(&p->brush, &BRUSH_ACTIONS, p);
}

void playlist_free(playlist_t *p)
{
	for (int n = 0; n < p->count; n++)
		free(p->paths[n]);
	free(p->paths);
	p->paths = NULL;
	p->count = p->cap = 0;
}

void playlist_set_mode(playlist_t *p, playlist_mode_t mode, uint64_t now)
{
	if (mode < 0 || mode >= PLAYLIST_MODE_COUNT || MODES[mode] == p->mode)
		return;
	p->mode->leave(p, now);
	p->mode = MODES[mode];
	p->mode->enter(p, now);
	p->generation++;
}

playlist_mode_t playlist_mode(const playlist_t *p)
{
	return p->mode->id;
}

void playlist_insert(playlist_t *p, int at, const char *const *paths, int count, uint64_t now)
{
	if (count <= 0)
		return;
	if (p->count + count > p->cap)
	{
		int cap = p->cap ? p->cap : 64;
		while (cap < p->count + count)
			cap *= 2;
		char **grown = (char **)realloc(p->paths, (size_t)cap * sizeof(*grown));
		if (!grown)
			return;
		p->paths = grown;
		p->cap = cap;
	}
	if (at < 0 || at > p->count)
		at = p->count;
	const bool was_empty = p->count == 0;
	int put = 0;
	char **row = (char **)malloc((size_t)count * sizeof(*row));
	if (!row)
		return;
	for (int n = 0; n < count; n++)
		if ((row[put] = strdup(paths[n])))
			put++;
	memmove(p->paths + at + put, p->paths + at, (size_t)(p->count - at) * sizeof(*p->paths));
	memcpy(p->paths + at, row, (size_t)put * sizeof(*row));
	free(row);
	p->count += put;
	if (p->loaded >= at)
		p->loaded += put;
	p->mode->inserted(p, at, put, was_empty, now);
	p->generation++;
}

void playlist_remove(playlist_t *p, int index, uint64_t now)
{
	if (index < 0 || index >= p->count)
		return;
	free(p->paths[index]);
	memmove(p->paths + index, p->paths + index + 1, (size_t)(p->count - index - 1) * sizeof(*p->paths));
	p->count--;
	if (index == p->loaded)
	{
		p->player.unload(p->player.user);
		p->loaded = -1;
		p->paused = false;
	}
	else if (index < p->loaded)
		p->loaded--;
	p->mode->removed(p, index, now);
	p->generation++;
}

void playlist_move(playlist_t *p, int from, int to, uint64_t now)
{
	if (from == to || from < 0 || to < 0 || from >= p->count || to >= p->count)
		return;
	char *moved = p->paths[from];
	if (from < to)
		memmove(p->paths + from, p->paths + from + 1, (size_t)(to - from) * sizeof(*p->paths));
	else
		memmove(p->paths + to + 1, p->paths + to, (size_t)(from - to) * sizeof(*p->paths));
	p->paths[to] = moved;
	p->loaded = follow_move(p->loaded, from, to);
	p->mode->moved(p, from, to);
	p->generation++;
}

void playlist_clear(playlist_t *p, uint64_t now)
{
	p->player.unload(p->player.user);
	p->loaded = -1;
	for (int n = 0; n < p->count; n++)
		free(p->paths[n]);
	p->count = 0;
	p->mode->cleared(p, now);
	p->generation++;
}

void playlist_choose(playlist_t *p, int index, uint64_t now)
{
	if (index < 0 || index >= p->count)
		return;
	p->mode->choose(p, index, now);
	p->generation++;
}

void playlist_key(playlist_t *p, playlist_key_t key, uint64_t now)
{
	p->mode->key(p, key, now);
	p->generation++;
}

void playlist_brush_key(playlist_t *p, brush_key_t key, bool down, uint64_t now)
{
	if (p->mode != &BRUSH)
		return;
	brush_key(&p->brush, key, down, now);
	brush_mode_tick(p, now);
	p->generation++;
}

void playlist_tick(playlist_t *p, uint64_t now, const song_state_t *player)
{
	const song_state_t was = p->seen;
	p->seen = *player;
	const int current = p->current;
	p->mode->tick(p, now);
	if (current != p->current || was.loaded != player->loaded || was.playing != player->playing
	    || was.paused != player->paused || was.bar != player->bar || was.bars != player->bars
	    || (p->mode == &BRUSH && brush_dirty(&p->brush)))
		p->generation++;
}

void playlist_lost(playlist_t *p, uint64_t now)
{
	p->loaded = -1;
	memset(&p->seen, 0, sizeof(p->seen));
	p->mode->lost(p, now);
	p->generation++;
}

bool playlist_playing(const playlist_t *p)
{
	return p->mode->playing(p);
}

bool playlist_paused(const playlist_t *p)
{
	return p->mode->paused(p);
}
}
