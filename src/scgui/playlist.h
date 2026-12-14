/* scgui: the playlist, and who runs it.
 *
 * A list of Standard MIDI Files and the song player behind it (scgui/song.h, on the machine's thread; the host reaches
 * it through playlist_player_t).  What the list's keys and rows do depends on its control mode:
 *
 *   list    the list runs the player itself: a row chosen plays, PREV and NEXT play the row before or after, the
 *           pause key holds the song, STOP unloads it, and a song that ends is followed by the
 *           next row.  Files added to an empty list start playing.
 *   brush   the Sound Brush (scgui/brush.h) is in front, and the list is the disk in its slot: the keys are its SONG,
 *           PLAY, PAUSE and STOP, which do what they do on an SB-55 (programs, random and single play, the interval
 *           between songs); each song's title goes to the module's display before it.  Files added to an empty
 *           list start playing here too.
 *
 * A pause in either holds the song alone, all notes off; the machine runs on, playing what else comes on MIDI.
 *
 * A mode takes the list as it stands when it comes in: the song selected, and whether it plays or is paused.
 * No toolkit and no clock of its own: times are the host's, in milliseconds.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_PLAYLIST_H
#define SCGUI_PLAYLIST_H

#include <stdbool.h>
#include <stdint.h>
#include "scgui/song.h"
#include "scgui/brush.h"

namespace scemu::scgui
{

/* the player, as the host runs it */
typedef struct playlist_player
{
	void *user;
	void (*load)(void *user, const char *path);   /* read in, not started; a file that is no song leaves none */
	void (*start)(void *user, uint64_t frame);    /* the song read in, from a frame of its clock */
	void (*pause)(void *user, bool paused);
	void (*stop)(void *user);                     /* silent, the song left where it stopped */
	void (*unload)(void *user);
	void (*seek)(void *user, uint32_t bar);
	void (*tempo)(void *user, double factor);
	/* the Brush in front or not: titles before songs */
	void (*brush)(void *user, bool on);
	/* the Brush's system functions changed, for the host to keep (may be NULL) */
	void (*brush_settings)(void *user);
	/* the Brush's REC: MIDI IN taken down from now, or, off, the take to be kept, written at a tempo (beats a
	 * minute) (may be NULL) */
	void (*record)(void *user, bool on, int tempo);
	/* a song that is to play soon, for the host to have ready: the row after the one started, the Brush's song
	 * through its countdown (may be NULL) */
	void (*prepare)(void *user, const char *path);
} playlist_player_t;

typedef enum playlist_mode { PLAYLIST_LIST, PLAYLIST_BRUSH, PLAYLIST_MODE_COUNT } playlist_mode_t;
extern const char *const playlist_mode_words[PLAYLIST_MODE_COUNT];

/* the list's own keys, in either mode */
typedef enum playlist_key { PLAYLIST_PREV, PLAYLIST_NEXT, PLAYLIST_TOGGLE, PLAYLIST_STOP } playlist_key_t;

struct playlist_mode_ops;

typedef struct playlist
{
	playlist_player_t player;
	const struct playlist_mode_ops *mode;
	char **paths;
	int count, cap;
	int current;              /* the row selected, -1 for none */
	int loaded;               /* the row the player holds, -1 for none */
	bool paused;              /* the list's own pause */
	bool finished;            /* the song had run out at the last tick */
	brush_t brush;
	song_state_t seen;        /* what the player said at the last tick */
	uint64_t generation;      /* counts up on every change a view shows */
} playlist_t;

void playlist_init(playlist_t *p, const playlist_player_t *player);
void playlist_free(playlist_t *p);

/* the mode in front; the list, its selection and its song carried over */
void playlist_set_mode(playlist_t *p, playlist_mode_t mode, uint64_t now);
playlist_mode_t playlist_mode(const playlist_t *p);

/* rows put in before row `at` (past the end, or -1: at the end), removed, moved, all taken out */
void playlist_insert(playlist_t *p, int at, const char *const *paths, int count, uint64_t now);
void playlist_remove(playlist_t *p, int index, uint64_t now);
void playlist_move(playlist_t *p, int from, int to, uint64_t now);
void playlist_clear(playlist_t *p, uint64_t now);
/* a row chosen to play (double-clicked) */
void playlist_choose(playlist_t *p, int index, uint64_t now);
void playlist_key(playlist_t *p, playlist_key_t key, uint64_t now);
/* a key of the Brush's own panel, down or up */
void playlist_brush_key(playlist_t *p, brush_key_t key, bool down, uint64_t now);

/* the time on and what the player says now; every so often, and after every change */
void playlist_tick(playlist_t *p, uint64_t now, const song_state_t *player);

/* the machine started again (another, or the same): nothing is loaded in it any more */
void playlist_lost(playlist_t *p, uint64_t now);

/* whether the list shows as playing, and as paused */
bool playlist_playing(const playlist_t *p);
bool playlist_paused(const playlist_t *p);

}

#endif
