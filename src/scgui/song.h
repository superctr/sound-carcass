/* A Standard MIDI File played into a machine, block by block on its clock.
 *
 * The song is the host's to load and to start; the machine's thread feeds it before each block it renders, and the
 * events go out at their frames in the block through the host's sink, to the machine and to whatever else the host
 * sends a song to.  Starting a song sends the reset chosen before it, then the song a quarter of a second later; a
 * start anywhere but the beginning first sends what the song set before that point (song_chase).  Pausing and
 * stopping sound all notes off and wait an eighth of a second for the machine to act on it before anything else
 * goes.  What the machine's queue cannot hold yet, or what its wire would take too late (the host's `ready`), waits: the
 * song's clock stands at that event until the wire has taken enough, as a sequencer's stands at a busy cable, and
 * everything after it goes that much later.  Nothing here
 * takes a lock: the host calls everything from one thread at a time.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_SONG_H
#define SCGUI_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "smf/smf.h"

namespace scemu::scgui
{

/* the message sent before each song */
typedef enum song_reset
{
	SONG_RESET_NONE, SONG_RESET_GM, SONG_RESET_GS, SONG_RESET_GM2, SONG_RESET_XG, SONG_RESET_SC88_SINGLE,
	SONG_RESET_SC88_DOUBLE, SONG_RESET_SD_NATIVE, SONG_RESET_COUNT
} song_reset_t;

/* the words for them, as settings and requests spell them, and the names a person reads */
extern const char *const song_reset_words[SONG_RESET_COUNT];
extern const char *const song_reset_names[SONG_RESET_COUNT];
song_reset_t song_reset_named(const char *word, song_reset_t otherwise);
/* the message itself, NULL for none */
const uint8_t *song_reset_message(song_reset_t reset, size_t *size);

/* Where a song's programs are played from.  SONG_MAP_BANK_G is for a 16-track GM module that keeps its GM programs
 * in a bank of their own beside its others, the 03R/W's bank G in its MULTI mode: once a GM System On has gone to
 * it (the reset's or the song's own), the song's bank selects are left out and each program change goes after the
 * bank select that picks the bank, G01-G128 (MSB 38), on a drum part the drum kit G129 (MSB 3E): the tenth channel,
 * or one a GS rhythm part assignment of the song's made one. */
typedef enum song_map
{
	SONG_MAP_NATIVE, SONG_MAP_BANK_G
} song_map_t;

/* messages out on a port of the machine's, `offset` frames into the block about to be rendered: false when the
 * machine could not hold them yet, and then nothing of them went */
typedef bool (*song_sink_fn)(void *user, int port, const uint8_t *bytes, size_t count, uint32_t offset);
/* whether an event of the song's due `offset` frames into the block may go now; false holds the song's clock */
typedef bool (*song_ready_fn)(void *user, int port, uint32_t offset);

typedef struct song
{
	song_sink_fn sink;
	song_ready_fn ready;      /* the host's, after song_init; NULL for always */
	void *user;
	uint32_t rate;
	int ports;                /* the machine's port groups; events for others are left out */
	song_reset_t reset;
	song_map_t map;
	bool gm_on;               /* a GM System On has gone since the song started */
	uint16_t drums[SMF_PORTS];/* the drum parts the song has made, a bit a channel */
	double tail;              /* seconds after the last event before the song is over */
	bool titles;              /* the title to the display before the song, as the Sound Brush sends it */
	/* the song */
	smf::smf_t smf;
	bool loaded, playing, paused;
	bool started;             /* started at least once since it was loaded */
	bool chase_pending;
	size_t chase_at;          /* the next event the chase has still to send */
	uint8_t chase_sent;       /* the ports the chase's channel state has gone to */
	uint8_t *sysex;           /* an exclusive with its F0, put together to go in one piece, or where the machine's queue
	                           * could never hold it in several, */
	size_t sysex_sent;        /* and what has gone of it */
	uint64_t pos, end, lead;  /* on the song's clock, in frames, the lead before its first event included */
	double frac;              /* the part of a frame the tempo factor left over */
	double tempo;             /* the factor: 1 the song's own */
	size_t next;
	uint32_t *track_sectors;  /* per track, the sectors a reader would have read so far */
	uint64_t reads;
	char title[32];
	uint8_t title_length;
	char path[1024];
	/* the machine given time to act on the notes off: frames still to render before anything else goes */
	uint32_t quiet;
	bool reset_due;           /* the reset waits for the quiet, the song for the reset */
	uint32_t lead_left;
} song_t;

/* what the host shows of it */
typedef struct song_state
{
	bool loaded, playing, paused;
	bool ended;               /* past its last event since it was started (the tail may still ring) */
	bool finished;            /* past its tail and stopped */
	uint32_t bar, bars;       /* the bar the position is in and the one the song ends in, from 1; 0 without a song */
	double tempo;             /* the song's own at the position, beats a minute */
	double position, length;  /* seconds */
	uint64_t frame;           /* the position, to start from again */
	uint64_t reads;
} song_state_t;

void song_init(song_t *s, uint32_t rate, int ports, song_sink_fn sink, void *user);
/* the song let go without a word to the machine (which may be gone) */
void song_free(song_t *s);

/* A song read in place of the one there, not started: `smf` loaded by the caller for this rate, taken over (it is
 * the song's to free from now on). */
void song_take(song_t *s, smf::smf_t *smf, const char *path);
/* the song gone, all notes off first where it may still sound */
void song_unload(song_t *s);
/* the loaded song from a frame of its clock (0 its start); the reset, the title where titles are sent, then the song */
void song_start(song_t *s, uint64_t frame);
/* held where it is, all notes off; on again from there */
void song_pause(song_t *s, bool paused);
/* all notes off, the song left loaded where it stopped */
void song_stop(song_t *s);
/* to the start of a bar from 1 (past the last, the end), playing or not */
void song_seek_bar(song_t *s, uint32_t bar);
void song_set_tempo(song_t *s, double factor);
/* the machine's rate moved: the song's clock, its events and its place on it at the new one */
void song_set_rate(song_t *s, uint32_t rate);
/* the title to the display now, where the song has one */
void song_send_title(song_t *s);
/* The events of the next `frames` sent, before the machine renders them.  The machine runs on meanwhile however the
 * song stands. */
void song_feed(song_t *s, size_t frames);

void song_state(const song_t *s, song_state_t *out);

}

#endif
