/* scgui: an XV machine played live, its editor in a window, a playlist in another.
 *
 * The machine runs on a thread of its own ahead of the sound card; the editor (src/editor, drawn in a PUGL window)
 * runs on the main thread on the machine's clock and talks to it as to a unit on MIDI, and reads its memory for the
 * firmware's tables.  The program's MIDI ports (MIDI_IO's) feed the machine and carry what it sends, and its MIDI IN
 * A and B and MIDI OUT can each be tied to one of the host's devices (the settings' midi_in_a, midi_in_b, midi_out,
 * chosen in the editor's status line); what the inputs get goes to the editor too, which follows the parameters a
 * sequencer sets.  The machine is
 * a profile's (conf.h); the editor's MACHINE page changes the profile, makes and chooses others, and the machine is
 * started again in the same window.  Without a profile, or with one whose machine cannot be made, the window opens
 * with no machine and the editor on its ROM sets (the settings', every profile's), to make or choose one.  The window stands while the machine is loaded and booted on a thread of its
 * own, the editor showing how far it is (the "progress" request) and running on the clock until the machine runs.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <assert.h>
#include <stdarg.h>
#include "host/atomic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "scemu/scemu.h"
#include "host/product.h"
#include "host/files.h"
#include "host/glass.h"
#include "host/conf.h"
#include "host/contents.h"
#include "host/drive_sound.h"
#include "host/machine.h"
#include "host/roms.h"
#include "host/library.h"
#include "editor/window.h"
#include "scgui/audio.h"
#include "scgui/routes.h"
#include "scgui/midi_io.h"
#include "host/combos.h"
#include "smf/smf.h"
#include "smf/rcm.h"
#include "scgui/convert.h"
#include "scgui/song.h"
#include "scgui/playlist.h"
#include "scgui/control.h"

/* the sound card's block, the settings' time in frames up to this */
#define BLOCK_MAX 2048u
#define LIST_WIDTH 520             /* the playlist's window as it opens */
#define LIST_HEIGHT 640

namespace scemu::scgui
{
using namespace scemu::editor;
using namespace scemu::host;
using namespace scemu::smf;


static_assert(SCMACHINE_PORTS == EDITOR_PORTS, "the machine's MIDI ports are the editor's");

enum { LOOK_NONE, LOOK_LOOKING, LOOK_DONE };

typedef struct app
{
	/* the machine, its profile and what it was made of; without one (none named, or its machine cannot be made) the
	 * window stands with no machine, the editor on its ROM sets, and problem says why */
	scmachine_t mc;
	/* the sound: the output pairs' devices, the first the machine's clock, and the inputs', as the profile routes them
	 * (routes.h); per pair, what it plays on or why not */
	audio_t *out_stream[SCEMU_MAX_OUTPUTS];
	audio_t *in_stream[SCEMU_MAX_INPUTS];
	routes_t routes;
	char out_note[SCEMU_MAX_OUTPUTS][200], in_note[SCEMU_MAX_INPUTS][200];
	/* the streams' dropouts once the first second has settled them, which the page counts from */
	SCEMU_ATOMIC(uint32_t) out_settled[SCEMU_MAX_OUTPUTS], in_settled[SCEMU_MAX_INPUTS];
	atomic_bool settled;
	midi_io_t *midi;
	pthread_t thread;
	atomic_bool running;
	/* the ROM sets and board images looked for the first time, on a thread of its own (LOOK_*), and what it looks
	 * through: the settings, and the machine's model, ROM folder and board folder as they were when it began */
	pthread_t look_thread;
	bool look_started;
	atomic_int look;
	scgui_settings_t look_settings;
	char look_model[32], look_romdir[1024], look_boards[1024];
	atomic_uint_fast64_t frames; /* rendered */
	/* the machine's time rendered, in microseconds, which a change of its rate does not move (the machine's thread
	 * keeps the remainder); and the rate the streams were last told, the thread's */
	atomic_uint_fast64_t clock_us;
	uint64_t clock_rest;
	uint32_t stream_rate;
	atomic_int gain;             /* the VOLUME knob's, 65536 the whole */
	atomic_int speed;            /* blocks rendered to each one played; 0 as fast as the host can */
	atomic_int actual;           /* the machine's time to the host's over the last half second, in thousandths */
	size_t block;                /* frames to the sound card's block */
	int groups;                  /* the machine's port groups: 2, or the SC-8850's 4 on USB */
	scgui_settings_t settings;
	bool has_machine;
	char problem[2048];
	audio_device_info_t devices[64];   /* the sound cards and inputs, listed once (a listing probes them all) */
	int device_count;
	/* what the MACHINE page asked for that waits for the editor's call to end: "switch NAME", "restart", "reset",
	 * "audio" */
	char pending[1200];
	/* the tab the editor asks to start on again (MACHINE or LIBRARY, as it was on), with a switch, restart or reset */
	char pending_page[16];
	/* a start with another medium than the profile's, for that start alone ("run"): the card in the slot ("card") or the
	 * disk in the floppy drive with no instant boot ("floppy"); the one asked for, and the one the machine runs (its
	 * profile as its file had it in run_file) */
	char next_run[8], next_run_path[1024];
	char run_key[8];
	scgui_profile_t run_file;
	/* the power switch turned on with the profile changed: the keys held through the boot and the timeline after it
	 * ("power 1"'s body), for the machine made again */
	char power_boot[4200];
	/* the song played into the machine (under the lock, fed on the machine's thread), the playlist in front of it
	 * (the main thread's) and its window; a pause holds the song alone, the machine running on */
	song_t song;
	playlist_t list;
	/* Recomposer songs made Standard MIDI Files on a thread of their own; the one the playlist holds while it is
	 * made, with what the playlist has asked of it meanwhile */
	convert_t *convert;
	struct
	{
		bool on;
		char path[1024];
		bool start, paused;
		uint64_t frame;
	} conversion;
	/* a Recomposer song to be written as a Standard MIDI File once it is made: from, to */
	struct
	{
		bool on;
		char from[1024], to[1024];
	} exporting;
	editor_window_t *list_window;
	bool list_wanted;
	double now;                  /* the editor's time, ms */
	/* the Brush's recorder: what the MIDI inputs get from the host's devices, stamped on the frames rendered since
	 * REC (under the lock); once it ends, the take as a file, waiting for the page to say where it goes */
	bool recording;
	smf_take_t *takes;
	size_t take_count, take_cap;
	uint8_t *take_bytes;
	size_t take_used, take_bytes_cap;
	uint64_t take_frames;
	uint8_t *take;
	size_t take_size;
	/* the media library's index, for the LIBRARY tab's MEDIA pages */
	sclib_t *library;
	/* the image whose contents LIBRARY shows */
	sccont_t *contents;
} app_t;

static song_reset_t reset_for(const scgui_profile_t *p);
static void ties_again(app_t *a, bool extra);

/* ---------------------------------------------------------------- the machine's thread */

static void machine_out(void *user, int port, const uint8_t *bytes, size_t count)
{
	app_t *a = (app_t *)user;
	if (a->midi)
		midi_io_write(a->midi, MIDI_IO_OUT, bytes, count);
}

/* ---------------------------------------------------------------- the song and the playlist */

/* a message onto the recording at the frame it came; a take that will not fit is cut short; the lock held */
static void take_down(app_t *a, int port, const uint8_t *bytes, size_t n)
{
	if (a->take_count == a->take_cap)
	{
		const size_t want = a->take_cap ? a->take_cap * 2 : 1024;
		smf_take_t *grown = (smf_take_t *)realloc(a->takes, want * sizeof(*grown));
		if (!grown)
			return;
		a->takes = grown;
		a->take_cap = want;
	}
	if (a->take_used + n > a->take_bytes_cap)
	{
		size_t want = a->take_bytes_cap ? a->take_bytes_cap * 2 : 16384;
		while (want < a->take_used + n)
			want *= 2;
		uint8_t *grown = (uint8_t *)realloc(a->take_bytes, want);
		if (!grown)
			return;
		a->take_bytes = grown;
		a->take_bytes_cap = want;
	}
	a->takes[a->take_count++] = (smf_take_t){ a->take_frames, (uint8_t)port, (uint16_t)n, (uint32_t)a->take_used };
	memcpy(a->take_bytes + a->take_used, bytes, n);
	a->take_used += n;
}

/* the song waits while the machine's wire is behind it */
static bool song_ready(void *user, int port, uint32_t offset)
{
	return scemu_midi_due(((app_t *)user)->mc.m, port, offset);
}

/* the song's events to the machine, to the song's own outputs for a unit beside it, and to the editor; the lock held.
 * Nothing goes anywhere until the machine has room for it. */
static bool song_out(void *user, int port, const uint8_t *bytes, size_t count, uint32_t offset)
{
	app_t *a = (app_t *)user;
	if (!scemu_midi_write(a->mc.m, port, bytes, count, offset))
		return false;
	if (a->midi && port < a->groups)
		midi_io_write(a->midi, MIDI_IO_SONG_A + port, bytes, count);
	/* the editor follows the song as it follows what the inputs hear (written under the lock, as those are) */
	if (port < EDITOR_PORTS)
		scmachine_queue_put(&a->mc.heard[port], bytes, count);
	return true;
}

/* the song, held for a call from the main thread; false while there is no machine to play it */
static bool song_hold(app_t *a)
{
	if (!scmachine_ready(&a->mc))
		return false;
	pthread_mutex_lock(&a->mc.lock);
	return true;
}

static void song_let_go(app_t *a)
{
	pthread_mutex_unlock(&a->mc.lock);
}

/* a file's bytes made the song, in place of the one there; NULL bytes, or bytes that are no song, leave none */
static bool take_song(app_t *a, const char *path, uint8_t *bytes, size_t size)
{
	smf_t smf = { 0 };
	const uint32_t rate = a->mc.rate;
	const bool ok = bytes && smf_parse(&smf, bytes, size, rate, a->settings.song_loops);
	if (song_hold(a))
	{
		if (ok && a->song.rate != rate)
			smf_set_rate(&smf, a->song.rate);
		if (ok)
			song_take(&a->song, &smf, path);
		else
			song_unload(&a->song);
		song_let_go(a);
	}
	else if (ok)
		smf_free(&smf);
	return ok;
}

/* the song being made dropped: what comes of it is kept for another time, not played */
static void conversion_drop(app_t *a)
{
	a->conversion.on = a->conversion.start = a->conversion.paused = false;
}

/* the song being made taken in once it is ready, and started and paused as the playlist asked meanwhile */
static void conversion_poll(app_t *a)
{
	if (!a->conversion.on)
		return;
	uint8_t *bytes;
	size_t size;
	char why[256];
	const convert_state_t state = convert_get(a->convert, a->conversion.path, a->settings.song_loops, true, &bytes, &size,
	                                          why, sizeof(why));
	if (state == CONVERT_WAITING)
		return;
	const bool start = a->conversion.start, paused = a->conversion.paused;
	const uint64_t frame = a->conversion.frame;
	conversion_drop(a);
	if (state == CONVERT_FAILED)
		fprintf(stderr, "%s: %s\n", a->conversion.path, why);
	else if (!take_song(a, a->conversion.path, bytes, size))
		fprintf(stderr, "%s: the converter made no Standard MIDI File\n", a->conversion.path);
	else if (start && song_hold(a))
	{
		song_start(&a->song, frame);
		if (paused)
			song_pause(&a->song, true);
		song_let_go(a);
	}
}

/* the song asked to be written as a Standard MIDI File, once it is made */
static void export_poll(app_t *a)
{
	if (!a->exporting.on || !a->convert)
		return;
	uint8_t *bytes;
	size_t size;
	char why[256];
	const convert_state_t state = convert_get(a->convert, a->exporting.from, a->settings.song_loops, true, &bytes, &size,
	                                          why, sizeof(why));
	if (state == CONVERT_WAITING)
		return;
	a->exporting.on = false;
	if (state == CONVERT_FAILED)
		fprintf(stderr, "%s: %s\n", a->exporting.from, why);
	else if (!scgui_write_file(a->exporting.to, bytes, size))
		fprintf(stderr, "%s: not written\n", a->exporting.to);
	free(bytes);
}

static void player_load(void *user, const char *path)
{
	app_t *a = (app_t *)user;
	if (!scmachine_ready(&a->mc))
		return;
	if (a->convert && rcm_is_song(path))
	{
		if (a->conversion.on && !strcmp(a->conversion.path, path))
			return;
		conversion_drop(a);
		if (song_hold(a))
		{
			song_unload(&a->song);
			song_let_go(a);
		}
		a->conversion.on = true;
		snprintf(a->conversion.path, sizeof(a->conversion.path), "%s", path);
		conversion_poll(a);
		return;
	}
	conversion_drop(a);
	size_t size;
	uint8_t *bytes = smf_read_file(path, &size);
	if (!take_song(a, path, bytes, size))
		fprintf(stderr, "%s: not a Standard MIDI File\n", path);
}

static void player_prepare(void *user, const char *path)
{
	app_t *a = (app_t *)user;
	if (!a->convert || !rcm_is_song(path))
		return;
	uint8_t *bytes;
	size_t size;
	char why[256];
	convert_get(a->convert, path, a->settings.song_loops, false, &bytes, &size, why, sizeof(why));
	free(bytes);
}

static void player_stop(void *user)
{
	app_t *a = (app_t *)user;
	a->conversion.start = false;
	if (song_hold(a))
	{
		song_stop(&a->song);
		song_let_go(a);
	}
}

static void player_unload(void *user)
{
	app_t *a = (app_t *)user;
	conversion_drop(a);
	if (song_hold(a))
	{
		song_unload(&a->song);
		song_let_go(a);
	}
}

static void player_start(void *user, uint64_t frame)
{
	app_t *a = (app_t *)user;
	if (a->conversion.on)
	{
		a->conversion.start = true;
		a->conversion.paused = false;
		a->conversion.frame = frame;
		return;
	}
	if (song_hold(a))
	{
		song_start(&a->song, frame);
		song_let_go(a);
	}
}

static void player_pause(void *user, bool paused)
{
	app_t *a = (app_t *)user;
	if (a->conversion.on)
		a->conversion.paused = paused && a->conversion.start;
	if (song_hold(a))
	{
		song_pause(&a->song, paused);
		song_let_go(a);
	}
}

static void player_seek(void *user, uint32_t bar)
{
	app_t *a = (app_t *)user;
	if (a->conversion.on)
		return;
	if (song_hold(a))
	{
		song_seek_bar(&a->song, bar);
		song_let_go(a);
	}
}

static void player_tempo(void *user, double factor)
{
	app_t *a = (app_t *)user;
	if (song_hold(a))
	{
		song_set_tempo(&a->song, factor);
		song_let_go(a);
	}
}

static void player_brush(void *user, bool on)
{
	app_t *a = (app_t *)user;
	if (song_hold(a))
	{
		a->song.titles = on;
		if (on && a->song.loaded)
			song_send_title(&a->song);
		song_let_go(a);
	}
}

static void player_brush_settings(void *user)
{
	app_t *a = (app_t *)user;
	a->settings.sb55_interval = a->list.brush.interval;
	a->settings.sb55_auto_play = a->list.brush.auto_play;
	a->settings.sb55_auto_rewind = a->list.brush.auto_rewind;
	scgui_settings_save(&a->settings);
}

/* REC on the Brush: the recorder started afresh, or stopped and its take made a file for the page to keep */
static void player_record(void *user, bool on, int tempo)
{
	app_t *a = (app_t *)user;
	if (!song_hold(a))
		return;
	if (on)
	{
		a->take_count = a->take_used = 0;
		a->take_frames = 0;
		a->recording = true;
	}
	else if (a->recording)
	{
		a->recording = false;
		free(a->take);
		a->take = smf_write_takes(a->takes, a->take_count, a->take_bytes, a->take_frames, a->mc.rate, tempo, &a->take_size);
	}
	song_let_go(a);
}

/* the playlist's time on, and what the song does now */
static void list_tick(app_t *a)
{
	conversion_poll(a);
	export_poll(a);
	song_state_t st = { 0 };
	if (song_hold(a))
	{
		song_state(&a->song, &st);
		song_let_go(a);
	}
	if (a->conversion.on && a->conversion.start)
	{
		st.playing = true;
		st.paused = a->conversion.paused;
	}
	playlist_tick(&a->list, (uint64_t)a->now, &st);
}

/* the machine's time moved on by `frames` at the rate the streams have */
static void clock_add(app_t *a, size_t frames)
{
	const uint32_t rate = a->stream_rate ? a->stream_rate : 1;
	a->clock_rest += (uint64_t)frames * 1000000;
	atomic_fetch_add(&a->clock_us, a->clock_rest / rate);
	a->clock_rest %= rate;
	atomic_fetch_add(&a->frames, frames);
}

/* one block of the machine's, or silence where it is off or booting; what comes on MIDI goes in first */
static void render_block(app_t *a, int32_t *const wanted[SCEMU_MAX_OUTPUTS], const int32_t *const ins[SCEMU_MAX_INPUTS],
                         size_t frames, bool on)
{
	uint8_t buf[4096];
	size_t n;
	int which;
	if (!on)
	{
		scmachine_drop_editor(&a->mc);
		while (a->midi && midi_io_read(a->midi, &which, buf, sizeof(buf)))
			;
		clock_add(a, frames);
		return;
	}
	pthread_mutex_lock(&a->mc.lock);
	scmachine_take_editor(&a->mc);
	/* what the machine cannot hold yet stays with the input for the next block: dropped, it would cut an exclusive */
	unsigned full = 0;
	while (a->midi && (n = midi_io_peek(a->midi, full, &which, buf, sizeof(buf))))
	{
		const int port = which - MIDI_IO_IN_A;
		if (!scemu_midi_write(a->mc.m, port, buf, n, 0))
		{
			full |= 1u << which;
			continue;
		}
		midi_io_take(a->midi, which, n);
		if (a->recording)
			take_down(a, port, buf, n);
		if (port < EDITOR_PORTS)
			scmachine_queue_put(&a->mc.heard[port], buf, n);
	}
	scmachine_render(&a->mc, wanted, ins, frames);
	if (a->recording)
		a->take_frames += frames;
	pthread_mutex_unlock(&a->mc.lock);
	clock_add(a, frames);
}

/* the machine's rate changed as it rendered (the XV-5080's master frequency): every stream
 * converts from the next frames at the new one, the blocks follow in time, and the song's clock with them */
static void rate_follow(app_t *a)
{
	const uint32_t rate = a->mc.rate;
	if (!rate || rate == a->stream_rate)
		return;
	pthread_mutex_lock(&a->mc.lock);
	song_set_rate(&a->song, rate);
	/* a take being recorded: what it has so far stamped on the new clock, as the file is written at the rate it ends
	 * at */
	if (a->recording && a->stream_rate)
	{
		const uint64_t was = a->stream_rate;
		for (size_t n = 0; n < a->take_count; n++)
			a->takes[n].frame = (a->takes[n].frame * rate + was / 2) / was;
		a->take_frames = (a->take_frames * rate + was / 2) / was;
	}
	pthread_mutex_unlock(&a->mc.lock);
	size_t block = (size_t)rate * (size_t)a->settings.audio_buffer / 1000;
	if (block > BLOCK_MAX)
		block = BLOCK_MAX;
	for (int s = 0; s < SCEMU_MAX_OUTPUTS; s++)
		audio_set_rate(a->out_stream[s], rate, block);
	for (int s = 0; s < SCEMU_MAX_INPUTS; s++)
		audio_set_rate(a->in_stream[s], rate, block);
	a->block = block;
	a->stream_rate = rate;
}

static void *machine_thread(void *user)
{
	app_t *a = (app_t *)user;
	static int32_t pair_buf[SCEMU_MAX_OUTPUTS][BLOCK_MAX * 2];
	static int32_t in_buf[SCEMU_MAX_INPUTS][BLOCK_MAX * 2];
	static int16_t pcm[SCEMU_MAX_OUTPUTS][BLOCK_MAX * ROUTES_MAX_CHANNELS];
	static int32_t in_pcm[SCEMU_MAX_INPUTS][BLOCK_MAX * ROUTES_MAX_CHANNELS];
	const routes_t *r = &a->routes;
	int16_t *streams[SCEMU_MAX_OUTPUTS];
	const int32_t *in_streams[SCEMU_MAX_INPUTS] = { NULL };
	int32_t *in_pairs[SCEMU_MAX_INPUTS];
	int32_t *wanted[SCEMU_MAX_OUTPUTS] = { NULL }, *const none[SCEMU_MAX_OUTPUTS] = { NULL };
	for (int s = 0; s < SCEMU_MAX_OUTPUTS; s++)
		streams[s] = pcm[s];
	for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
		in_pairs[p] = in_buf[p];
	/* the pairs rendered: those routed to a stream that opened */
	for (int p = 0; p < r->out_count; p++)
		if (r->out[p].stream >= 0 && a->out_stream[r->out[p].stream])
			wanted[p] = pair_buf[p];
	int32_t *first_pair = NULL, *only_first[SCEMU_MAX_OUTPUTS] = { NULL };
	for (int p = 0; p < r->out_count && !first_pair; p++)
		if (wanted[p])
			only_first[p] = first_pair = wanted[p];
	const int32_t *const no_ins[SCEMU_MAX_INPUTS] = { NULL };
	bool started = false;
	uint64_t rendered = 0, mark_us = atomic_load(&a->clock_us);
	struct timespec mark;
	clock_gettime(CLOCK_MONOTONIC, &mark);
	atomic_store(&a->actual, 0);
	while (atomic_load(&a->running))
	{
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		const double held = (double)(now.tv_sec - mark.tv_sec) + (double)(now.tv_nsec - mark.tv_nsec) / 1e9;
		if (held >= 0.5)
		{
			const uint64_t us = atomic_load(&a->clock_us);
			atomic_store(&a->actual, (int)((double)(us - mark_us) / 1000.0 / held + 0.5));
			mark = now;
			mark_us = us;
		}
		/* the queue topped up by what it has room for, a block at most */
		size_t frames = audio_space(a->out_stream[0]);
		if (frames > a->block)
			frames = a->block;
		const int speed = atomic_load(&a->speed);
		const bool on = atomic_load(&a->mc.power) == SCMACHINE_ON;
		if (frames == 0)
		{
			/* unthrottled, the machine runs on unheard while the queue is full */
			if (speed == 0 && on)
			{
				render_block(a, wanted, no_ins, a->block, true);
				continue;
			}
			struct timespec ts = { 0, 1000000 };
			nanosleep(&ts, NULL);
			continue;
		}
		/* sped up, the blocks before the one played go unheard, and hear nothing from the inputs */
		for (int k = 1; k < speed && on; k++)
			render_block(a, wanted, no_ins, frames, true);
		/* the inputs' frames for this block, taken whether or not the machine hears them */
		for (int s = 0; s < r->in_streams; s++)
			if (a->in_stream[s])
			{
				audio_pull(a->in_stream[s], in_pcm[s], frames);
				in_streams[s] = in_pcm[s];
			}
		const int32_t *ins[SCEMU_MAX_INPUTS];
		routes_split(r, in_streams, frames, in_pairs, ins);
		/* switched off, or booting: silence, and what comes on MIDI is lost */
		render_block(a, wanted, ins, frames, on);
		if (on)
			rate_follow(a);
		/* the DAC's 24 bits as 16 on each device's channels, through the VOLUME knob */
		/* a sample played from LIBRARY's contents, heard on the first pair while the machine is off or booting, and
		 * while it runs where the host's own player does not feed it (into which the machine took it as it rendered) */
		const bool heard = sccont_sounding(a->contents) && first_pair && !(on && a->mc.player.external);
		if (heard)
		{
			if (!on)
				memset(first_pair, 0, frames * 2 * sizeof(*first_pair));
			sccont_mix(a->contents, first_pair, frames, a->mc.rate);
		}
		routes_mix(r, on ? wanted : heard ? only_first : none, frames, atomic_load(&a->gain), streams);
		for (int s = 0; s < r->out_streams; s++)
			if (a->out_stream[s])
				audio_push(a->out_stream[s], pcm[s], frames);
		rendered += frames;
		if (!atomic_load(&a->settled) && rendered >= a->mc.rate)
		{
			for (int s = 0; s < r->out_streams; s++)
				atomic_store(&a->out_settled[s], a->out_stream[s] ? audio_underruns(a->out_stream[s]) : 0);
			for (int s = 0; s < r->in_streams; s++)
				atomic_store(&a->in_settled[s], a->in_stream[s] ? audio_underruns(a->in_stream[s]) : 0);
			atomic_store(&a->settled, true);
		}
		/* the streams open paused, and start once the clock's queue is full */
		if (!started && audio_space(a->out_stream[0]) == 0)
		{
			for (int s = 0; s < r->out_streams; s++)
				if (a->out_stream[s])
					audio_pause(a->out_stream[s], false);
			started = true;
		}
	}
	return NULL;
}

/* ---------------------------------------------------------------- the editor's operations */

static void op_midi_send(void *user, int port, const uint8_t *bytes, size_t count)
{
	scmachine_midi_send(&((app_t *)user)->mc, port, bytes, count);
}

static void op_read(void *user, int space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	scmachine_read(&((app_t *)user)->mc, space, address, buffer, count, width);
}

static char *op_board(void *user, int socket)
{
	const app_t *a = (const app_t *)user;
	return scmachine_board_contents(a->mc.boards, a->mc.board_count, socket);
}

static bool op_glass(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	return scmachine_glass(&((app_t *)user)->mc, pitch, clear, version, rgba, width, height);
}

static bool op_video(void *user, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height)
{
	return scmachine_video(&((app_t *)user)->mc, output, generation, rgba, size, width, height);
}

static char *op_machine(void *user, const char *request);

static void op_log(void *user, const char *text)
{
	fprintf(stderr, "[editor] %s\n", text);
}

/* ---------------------------------------------------------------- a snapshot */

/* the machine run on this thread as fast as it goes, the editor beside it, its frame drawn after `after` seconds of
 * the machine's time into a PPM file */
static bool write_ppm(const char *path, const uint8_t *rgba, int width, int height)
{
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return false;
	fprintf(fp, "P6\n%d %d\n255\n", width, height);
	for (size_t i = 0; i < (size_t)width * height; i++)
		fwrite(rgba + i * 4, 1, 3, fp);
	return fclose(fp) == 0;
}

static volatile sig_atomic_t stopping;

/* --control's questions of scgui (control.h): the machine booted, an end asked for */
static int control_booted(void *user, char *why, size_t why_size)
{
	app_t *a = (app_t *)user;
	if (!a->has_machine)
	{
		snprintf(why, why_size, "%s", a->problem[0] ? a->problem : "no machine");
		return -1;
	}
	const int phase = atomic_load(&a->mc.phase);
	if (phase == SCMACHINE_FAILED)
	{
		pthread_mutex_lock(&a->mc.progress_lock);
		snprintf(why, why_size, "%s", a->mc.progress);
		pthread_mutex_unlock(&a->mc.progress_lock);
		return -1;
	}
	return phase == SCMACHINE_READY && atomic_load(&a->mc.power) == SCMACHINE_ON && !atomic_load(&a->mc.booting);
}

static void control_quit(void *user)
{
	stopping = 1;
}

static bool control_busy(void *user, char *why, size_t why_size)
{
	app_t *a = (app_t *)user;
	sclib_state_t st;
	sclib_state(a->library, &st);
	if (st.scanning)
	{
		snprintf(why, why_size, "the library is being walked");
		return true;
	}
	if (atomic_load(&a->look) == LOOK_LOOKING)
	{
		snprintf(why, why_size, "the ROM sets are being looked for");
		return true;
	}
	sctext_t t = { 0 };
	sccont_put_state(a->contents, &t);
	const bool reading = t.s && strstr(t.s, "\"state\":\"reading\"");
	free(t.s);
	if (reading)
		snprintf(why, why_size, "an image's contents are being read");
	return reading;
}

/* --shots DIR: every page (js/pageshots.js) drawn into DIR/<page>.ppm, the machine run as fast as it goes */
static const char SHOTS_ENTRY[] =
	"import './native.js';\n"
	"import './dom.js';\n"
	"import './app.js';\n"
	"import { pageShots } from './pageshots.js';\n"
	"const only = globalThis.__host.options.only;\n"
	"await pageShots(globalThis.xv, only ? only.split(',') : null);\n"
	"globalThis.__result = 'done';\n";

static int shots(app_t *a, editor_window_t *w, const char *dir, int width, int height)
{
	editor_host_t *h = editor_window_host(w);
	int32_t *outs[SCEMU_MAX_OUTPUTS] = { NULL };
	uint8_t buf[4096];
	const size_t block = a->mc.rate / 1000;
	uint64_t frames = 0;
	uint8_t *rgba = (uint8_t *)malloc((size_t)width * height * 4);
	int count = 0;
	while (rgba && !editor_host_done(h) && (double)frames / a->mc.rate < 1800)
	{
		size_t n;
		for (int port = 0; port < EDITOR_PORTS; port++)
			while ((n = scmachine_queue_take(&a->mc.to_machine[port], buf, sizeof(buf))))
				scemu_midi_write(a->mc.m, port, buf, n, 0);
		scemu_render(a->mc.m, outs, block);
		frames += block;
		for (int port = 0; port < EDITOR_PORTS; port++)
			while ((n = scmachine_queue_take(&a->mc.from_machine[port], buf, sizeof(buf))))
				editor_window_receive(w, port, buf, n);
		editor_window_advance(w, 1000.0 * (double)frames / a->mc.rate);
		if (frames % (block * 16) == 0)
			editor_window_pump(w, 0);
		char *name = editor_host_take(h, "__shot");
		if (name)
		{
			char path[4096];
			snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
			if (editor_window_snapshot(w, rgba, width, height) && write_ppm(path, rgba, width, height))
				count++;
			else
				fprintf(stderr, "%s: not drawn\n", name);
			free(name);
			editor_host_call(h, "__shotDone");
		}
	}
	const char *r = editor_host_result(h);
	if (r && strncmp(r, "error", 5))
		fprintf(stderr, "%d pages drawn\n", count);
	else
		fprintf(stderr, "%s\n", r ? r : "not done");
	const int rc = r && !strncmp(r, "done", 4) ? 0 : 1;
	free(rgba);
	editor_window_destroy(w);
	return rc;
}

/* the requests a window of page shots answers: what the pages read, nothing they change */
static char *op_machine_shown(void *user, const char *request)
{
	static const char *const READS[] = { "get", "library", "library-state", "library-view", "library-tree", "library-syx", "cd-in", "floppy-in", "card-in", "pcm-in",
		"software-file", NULL };
	char word[32] = "";
	sscanf(request, "%31s", word);
	for (int i = 0; READS[i]; i++)
		if (!strcmp(word, READS[i]))
			return op_machine(user, request);
	return NULL;
}

static int snapshot(app_t *a, const char *model, const scemu_board_file_t *boards, int count, const char *options,
                    const char *path, double after, int width, int height, const char *dir)
{
	char run[1024], err[256];
	scemu_editor_config(model, boards, count, run, sizeof(run));
	const char *files[] = { "run/config.json", run, NULL, NULL };
	/* every page drawn, the machine's requests that change nothing answered */
	const editor_host_ops_t ops = { .midi_send = op_midi_send, .read = op_read, .log = op_log, .user = a, .glass = op_glass, .machine = dir ? op_machine_shown : op_machine, .video = op_video, .board = op_board };
	editor_window_t *w = editor_window_create(&ops, options, files, PRODUCT_GUI, width, height, 0, dir ? SHOTS_ENTRY : NULL, err, sizeof(err));
	if (!w)
	{
		fprintf(stderr, "%s\n", err);
		return 1;
	}
	if (dir)
		return shots(a, w, dir, width, height);
	int32_t *outs[SCEMU_MAX_OUTPUTS] = { NULL };
	uint8_t buf[4096];
	const size_t block = a->mc.rate / 1000;
	uint64_t frames = 0;
	while ((double)frames / a->mc.rate < after)
	{
		size_t n;
		for (int port = 0; port < EDITOR_PORTS; port++)
			while ((n = scmachine_queue_take(&a->mc.to_machine[port], buf, sizeof(buf))))
				scemu_midi_write(a->mc.m, port, buf, n, 0);
		scemu_render(a->mc.m, outs, block);
		frames += block;
		for (int port = 0; port < EDITOR_PORTS; port++)
			while ((n = scmachine_queue_take(&a->mc.from_machine[port], buf, sizeof(buf))))
				editor_window_receive(w, port, buf, n);
		editor_window_advance(w, 1000.0 * (double)frames / a->mc.rate);
		if (frames % (block * 16) == 0)
			editor_window_pump(w, 0);
	}
	uint8_t *rgba = (uint8_t *)malloc((size_t)width * height * 4);
	int rc = 1;
	if (rgba && editor_window_snapshot(w, rgba, width, height))
		rc = write_ppm(path, rgba, width, height) ? 0 : 1;
	else
		fprintf(stderr, "no snapshot\n");
	free(rgba);
	editor_window_destroy(w);
	return rc;
}

/* ---------------------------------------------------------------- a profile's machine */

static bool exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f)
		fclose(f);
	return f != NULL;
}

/* the machine set up for the player: the song, the program's MIDI ports for its port groups, the ties of the
 * SC-8850's C and D with them; on the loading thread */
static void machine_loaded(void *user)
{
	app_t *a = (app_t *)user;
	const scgui_profile_t *p = &a->mc.profile;
	song_init(&a->song, a->mc.rate, scmachine_groups(p->model), song_out, a);
	a->song.ready = song_ready;
	const int groups = scmachine_groups(p->model);
	if (groups != a->groups)
	{
		a->groups = groups;
		midi_io_set_groups(a->midi, groups);
		if (groups == 4)
			ties_again(a, true);
	}
	a->song.reset = reset_for(p);
	atomic_store(&a->speed, 1);
}

/* the power switch turned off: the song goes, and the playlist hears it; the battery memory is kept in its file */
static void machine_power_off(void *user)
{
	app_t *a = (app_t *)user;
	pthread_mutex_lock(&a->mc.lock);
	song_unload(&a->song);
	scmachine_save(&a->mc);
	pthread_mutex_unlock(&a->mc.lock);
	conversion_drop(a);
	playlist_lost(&a->list, (uint64_t)a->now);
}

/* a sample played from LIBRARY's contents, into the machine where the host's own player feeds it */
static bool machine_audition(void *user, int32_t *pair, size_t frames, uint32_t rate)
{
	app_t *a = (app_t *)user;
	if (!sccont_sounding(a->contents))
		return false;
	memset(pair, 0, frames * 2 * sizeof(*pair));
	sccont_mix(a->contents, pair, frames, rate);
	return true;
}

static void song_feeding(void *user, size_t frames)
{
	song_feed(&((app_t *)user)->song, frames);
}

static void machine_close(app_t *a)
{
	scmachine_close(&a->mc);
	song_free(&a->song);
}

/* a device of the listing by name, which way; its index, or `missing` */
static int device_named(const app_t *a, const char *name, bool input, int missing)
{
	for (int i = 0; i < a->device_count; i++)
		if (!strcmp(a->devices[i].name, name) && (input ? a->devices[i].inputs >= 1 : a->devices[i].outputs >= 2))
			return a->devices[i].index;
	return missing;
}

static const char *device_title(const app_t *a, int device, bool input)
{
	if (device == ROUTE_DEFAULT)
		return input ? "the default input" : "the default output";
	for (int i = 0; i < a->device_count; i++)
		if (a->devices[i].index == device)
			return a->devices[i].name;
	return "?";
}

/* the profile's routes as a plan (a->routes), with each pair's note: a device it names that is not there leaves an
 * output on the settings' sound card and an input off; `fallback` puts every output on channels 1-2 of the default */
static void routes_wanted(app_t *a, bool fallback)
{
	scgui_route_t out[SCEMU_MAX_OUTPUTS], in[SCEMU_MAX_INPUTS];
	route_want_t want_out[SCEMU_MAX_OUTPUTS], want_in[SCEMU_MAX_INPUTS];
	const int n_out = scgui_profile_routes(&a->mc.profile, false, out, SCEMU_MAX_OUTPUTS);
	const int n_in = scgui_profile_routes(&a->mc.profile, true, in, SCEMU_MAX_INPUTS);
	for (int p = 0; p < n_out; p++)
	{
		a->out_note[p][0] = 0;
		want_out[p].channel = out[p].channel;
		if (out[p].off)
			want_out[p].device = ROUTE_OFF;
		else if (fallback)
			want_out[p] = (route_want_t){ ROUTE_DEFAULT, 0 };
		else if (!out[p].device[0])
			want_out[p].device = a->settings.audio_device;
		else if ((want_out[p].device = device_named(a, out[p].device, false, ROUTE_OFF)) == ROUTE_OFF)
		{
			want_out[p].device = a->settings.audio_device;
			snprintf(a->out_note[p], sizeof(a->out_note[p]), "%.120s is not there", out[p].device);
		}
	}
	for (int p = 0; p < n_in; p++)
	{
		a->in_note[p][0] = 0;
		want_in[p].channel = in[p].channel;
		if (in[p].off)
			want_in[p].device = ROUTE_OFF;
		else if (!in[p].device[0])
			want_in[p].device = ROUTE_DEFAULT;
		else if ((want_in[p].device = device_named(a, in[p].device, true, ROUTE_OFF)) == ROUTE_OFF)
			snprintf(a->in_note[p], sizeof(a->in_note[p]), "%.120s is not there", in[p].device);
	}
	routes_plan(&a->routes, want_out, n_out, want_in, n_in, fallback ? ROUTE_DEFAULT : a->settings.audio_device, a->devices,
	            a->device_count);
}

static void sound_close(app_t *a)
{
	for (int s = 0; s < SCEMU_MAX_OUTPUTS; s++)
	{
		audio_close(a->out_stream[s]);
		a->out_stream[s] = NULL;
	}
	for (int s = 0; s < SCEMU_MAX_INPUTS; s++)
	{
		audio_close(a->in_stream[s]);
		a->in_stream[s] = NULL;
	}
}

/* each pair's note: where it plays, unless something went wrong on the way */
static void routes_noted(app_t *a)
{
	const routes_t *r = &a->routes;
	for (int p = 0; p < r->out_count + r->in_count; p++)
	{
		const bool input = p >= r->out_count;
		const route_pair_t *rp = input ? &r->in[p - r->out_count] : &r->out[p];
		char *note = input ? a->in_note[p - r->out_count] : a->out_note[p];
		const size_t size = sizeof(a->out_note[0]);
		char was[200];
		snprintf(was, sizeof(was), "%s", note);
		if (rp->stream < 0)
		{
			if (!was[0])
				snprintf(note, size, "off");
			continue;
		}
		const audio_t *st = input ? a->in_stream[rp->stream] : a->out_stream[rp->stream];
		const int dev = input ? r->in_device[rp->stream] : r->out_device[rp->stream];
		if (!st)
		{
			if (!was[0])
				snprintf(note, size, "%.120s would not open", device_title(a, dev, input));
			continue;
		}
		char where[200];
		if (rp->mono)
			snprintf(where, sizeof(where), "%.120s, channel %d", audio_device_name(st), rp->channel + 1);
		else
			snprintf(where, sizeof(where), "%.120s, channels %d-%d", audio_device_name(st), rp->channel + 1, rp->channel + 2);
		if (rp->moved)
			snprintf(note, size, "%.150s (it has too few channels for those asked)", where);
		else if (was[0])
			snprintf(note, size, "%.150s (%.40s)", where, was);
		else
			snprintf(note, size, "%.190s", where);
	}
}

static bool sound_start(app_t *a, char *err, size_t err_size)
{
	a->stream_rate = a->mc.rate;
	a->block = (size_t)a->mc.rate * (size_t)a->settings.audio_buffer / 1000;
	if (a->block > BLOCK_MAX)
		a->block = BLOCK_MAX;
	/* the devices listed again and held to that listing while the streams open, so that the names find them */
	const bool held = audio_hold();
	a->device_count = audio_list_all(a->devices, 64);
	/* the outputs' devices, the first the machine's clock; that one failing, everything mixed on the default output */
	for (int attempt = 0; attempt < 2; attempt++)
	{
		routes_wanted(a, attempt == 1);
		const routes_t *r = &a->routes;
		a->out_stream[0] = audio_open_channels(a->mc.rate, 0, r->out_device[0], a->block, r->out_channels[0], false, false,
		                                       err, err_size);
		if (a->out_stream[0])
			break;
		if (attempt == 1 || (r->out_device[0] == ROUTE_DEFAULT && r->out_channels[0] == 2))
		{
			if (held)
				audio_release();
			return false;
		}
		fprintf(stderr, "no sound on %s: %s; mixed on the default output\n", device_title(a, r->out_device[0], false), err);
	}
	const routes_t *r = &a->routes;
	char why[256];
	for (int s = 1; s < r->out_streams; s++)
		if (!(a->out_stream[s] = audio_open_channels(a->mc.rate, 0, r->out_device[s], a->block, r->out_channels[s], true, false,
		                                             why, sizeof(why))))
			fprintf(stderr, "no sound on %s: %s\n", device_title(a, r->out_device[s], false), why);
	for (int s = 0; s < r->in_streams; s++)
	{
		if (!(a->in_stream[s] = audio_open_input(a->mc.rate, 0, r->in_device[s], a->block, r->in_channels[s], why, sizeof(why))))
			fprintf(stderr, "no input from %s: %s\n", device_title(a, r->in_device[s], true), why);
		else
			audio_pause(a->in_stream[s], false);
	}
	if (held)
		audio_release();
	routes_noted(a);
	atomic_store(&a->settled, false);
	atomic_store(&a->frames, 0);
	atomic_store(&a->clock_us, 0);
	a->clock_rest = 0;
	atomic_store(&a->running, true);
	pthread_create(&a->thread, NULL, machine_thread, a);
	return true;
}

static void sound_stop(app_t *a)
{
	atomic_store(&a->running, false);
	pthread_join(a->thread, NULL);
	sound_close(a);
}

/* ---------------------------------------------------------------- the host's MIDI devices */

/* the settings' name of each port of the machine's, and of the playlist's song outputs */
static const struct { const char *which; int port; bool out; } TIES[] = {
	{ "a", MIDI_IO_IN_A, false }, { "b", MIDI_IO_IN_B, false }, { "c", MIDI_IO_IN_C, false }, { "d", MIDI_IO_IN_D, false },
	{ "out", MIDI_IO_OUT, true }, { "song-a", MIDI_IO_SONG_A, true }, { "song-b", MIDI_IO_SONG_B, true },
	{ "song-c", MIDI_IO_SONG_C, true }, { "song-d", MIDI_IO_SONG_D, true },
};
#define TIE_COUNT ((int)(sizeof(TIES) / sizeof(TIES[0])))

static int tie_index(const char *which)
{
	for (int i = 0; i < TIE_COUNT; i++)
		if (!strcmp(which, TIES[i].which))
			return i;
	return -1;
}

static char *tie_name(app_t *a, const char *which)
{
	scgui_settings_t *s = &a->settings;
	char *const names[TIE_COUNT] = { s->midi_in_a, s->midi_in_b, s->midi_in_c, s->midi_in_d, s->midi_out, s->song_out_a,
	                                 s->song_out_b, s->song_out_c, s->song_out_d };
	const int i = tie_index(which);
	return i < 0 ? NULL : names[i];
}

/* a port of the machine's tied to the host's device of that name, or untied for ""; false where there is none */
static bool tie(app_t *a, const char *which, const char *name)
{
	const int t = tie_index(which);
	if (!a->midi || t < 0)
		return false;
	const bool out = TIES[t].out;
	const int port = TIES[t].port;
	int id = -1;
	if (name[0])
	{
		midi_port_info_t list[64];
		const int n = midi_io_list(a->midi, list, 64);
		for (int i = 0; i < n && id < 0; i++)
			if (!strcmp(list[i].name, name) && (out ? list[i].writable : list[i].readable))
				id = out ? list[i].out_id : list[i].in_id;
		if (id < 0)
			return false;
	}
	return out ? midi_io_connect_output(a->midi, port, id) : midi_io_connect_input(a->midi, port, id);
}

/* the devices tied in the settings, to the ports the machine's port groups have; `extra` those of groups C and D alone */
static void ties_again(app_t *a, bool extra)
{
	for (int i = 0; i < TIE_COUNT; i++)
	{
		const char *w = TIES[i].which;
		const bool cd = !strcmp(w, "c") || !strcmp(w, "d") || !strcmp(w, "song-c") || !strcmp(w, "song-d");
		if ((extra && !cd) || (cd && a->groups < 4))
			continue;
		if (tie_name(a, w)[0] && !tie(a, w, tie_name(a, w)))
			fprintf(stderr, "MIDI: no device \"%s\" now\n", tie_name(a, w));
	}
}

/* ---------------------------------------------------------------- the MACHINE page's requests */

/* the first look through the ROM and board folders, its answer thrown away: what it read is kept (host/roms.h's
 * places, the board images seen), so that the window's own looks after it read nothing that has not changed */
static void *look_thread(void *arg)
{
	app_t *a = (app_t *)arg;
	/* the files' CRCs read first, without holding the ROM finder's places, which the window and the machine's load
	 * take too */
	size_t count;
	const scemu_model_info_t *models = scemu_models(&count);
	for (size_t m = 0; m < count; m++)
		if (product_offers(&models[m]))
		{
			char dir[1024];
			scgui_settings_romdir(&a->look_settings, models[m].name, dir, sizeof(dir));
			roms_warm(dir);
		}
	sctext_t t = { 0 };
	scmachine_put_romsets(&t, &a->look_settings, true);
	char versions[8][16];
	if (a->look_model[0])
		scemu_program_versions(a->look_model, a->look_romdir, versions, 8);
	bool first = true;
	scmachine_find_boards(&t, a->look_boards, 3, &first);
	free(t.s);
	atomic_store(&a->look, LOOK_DONE);
	return NULL;
}

/* whether the folders have been looked through once; the look begun where it has not */
static bool looked_once(app_t *a, const char *boards)
{
	int state = atomic_load(&a->look);
	if (state == LOOK_NONE)
	{
		a->look_settings = a->settings;
		snprintf(a->look_model, sizeof(a->look_model), "%s", a->mc.profile.model);
		snprintf(a->look_romdir, sizeof(a->look_romdir), "%s", a->mc.romdir);
		snprintf(a->look_boards, sizeof(a->look_boards), "%s", boards);
		atomic_store(&a->look, LOOK_LOOKING);
		a->look_started = !pthread_create(&a->look_thread, NULL, look_thread, a);
		if (!a->look_started)
			atomic_store(&a->look, LOOK_DONE);
		state = atomic_load(&a->look);
	}
	return state == LOOK_DONE;
}

static void look_join(app_t *a)
{
	if (a->look_started)
		pthread_join(a->look_thread, NULL);
}

/* with `look` the ROM sets as found, the program ROM's versions and the board images found, which looks through the
 * ROM and board folders: left until the page asks where a machine stands, made of the set as it was found last.  The
 * first look of a machine that stands is made on a thread of its own: until it is done the answer is as without
 * `look`, and says "looking" */
static char *answer_get(app_t *a, bool look)
{
	const scgui_profile_t *p = &a->mc.profile;
	char boards[1024];
	if (a->has_machine)
		scgui_profile_board_dir(p, &a->settings, boards, sizeof(boards));
	else
		scgui_settings_board_dir(&a->settings, boards, sizeof(boards));
	bool looking = false;
	if (look && a->has_machine && atomic_load(&a->mc.phase) != SCMACHINE_FAILED && !looked_once(a, boards))
	{
		look = false;
		looking = true;
	}
	look = look || !a->has_machine || atomic_load(&a->mc.phase) == SCMACHINE_FAILED;
	sctext_t t = { 0 };
	sctext_put(&t, "{\"machine\":%s,\"running\":%s,\"looking\":%s,\"problem\":", a->has_machine ? "true" : "false",
	    scmachine_ready(&a->mc) ? "true" : "false", looking ? "true" : "false");
	sctext_str(&t, a->problem);
	sctext_put(&t, ",\"romsets\":");
	scmachine_put_romsets(&t, &a->settings, look);
	sctext_put(&t, ",\"samples\":[");
	for (int n = 0; n < a->settings.sample_count; n++)
	{
		if (n)
			sctext_put(&t, ",");
		sctext_str(&t, a->settings.samples[n]);
	}
	sctext_put(&t, "]");
	/* the sound library's folders of system exclusive files, as they are walked (the settings' own, else the default) */
	{
		static char sysex[SCGUI_SYSEX_DIRS][1024];
		const int n_sysex = scgui_sysex_dirs(&a->settings, sysex, SCGUI_SYSEX_DIRS);
		sctext_put(&t, ",\"sysex\":[");
		for (int n = 0; n < n_sysex; n++)
		{
			if (n)
				sctext_put(&t, ",");
			sctext_str(&t, sysex[n]);
		}
		sctext_put(&t, "],\"sysex_own\":%s", a->settings.sysex_count ? "true" : "false");
	}
	sctext_put(&t, ",\"mame_samples\":");
	sctext_str(&t, a->settings.mame_samples);
	char dir[1024], err[2048];
	if (a->has_machine)
	{
		/* the profile the machine was made of, and its file as it is now (written since, or not), with the ROM set
		 * that and the settings name now */
		scgui_profile_t file;
		sctext_put(&t, ",\"profile\":");
		scmachine_put_profile(&t, p, true);
		/* a start with another medium: the key the machine runs with in place of its file's */
		if (a->run_key[0])
		{
			sctext_put(&t, ",\"run\":{\"key\":\"%s\",\"path\":", a->run_key);
			sctext_str(&t, !strcmp(a->run_key, "card") ? p->data_card : p->floppy);
			sctext_put(&t, "}");
		}
		if (scgui_profile_load(&file, p->path, err, sizeof(err)))
		{
			sctext_put(&t, ",\"file\":");
			scmachine_put_profile(&t, &file, false);
			scgui_profile_romdir(&file, &a->settings, dir, sizeof(dir));
			sctext_put(&t, ",\"romdir_now\":");
			sctext_str(&t, dir);
		}
		sctext_put(&t, ",\"romdir\":");
		sctext_str(&t, a->mc.romdir);
		/* the fixes the set's program can take, and those the machine runs with */
		sctext_put(&t, ",\"fixes_known\":%u,\"fixes\":%u", (unsigned)scemu_files_fixes_known(p->model, a->mc.romdir, a->mc.rom_paths, a->mc.rom_path_count),
		    scmachine_ready(&a->mc) ? (unsigned)scemu_fixes(a->mc.m) : 0u);
		/* the program ROM's versions found for the model, newest first */
		char versions[8][16];
		const int n_versions = look ? scemu_program_versions(p->model, a->mc.romdir, versions, 8) : 0;
		sctext_put(&t, ",\"versions\":[");
		for (int v = 0; v < n_versions; v++)
			sctext_put(&t, "%s\"%s\"", v ? "," : "", versions[v]);
		sctext_put(&t, "]");
		sctext_put(&t, ",\"nvram_file\":");
		sctext_str(&t, a->mc.nvram);
		sctext_put(&t, ",\"nvram_kept\":%s", exists(a->mc.nvram) ? "true" : "false");
	}
	else
		sctext_put(&t, ",\"profile\":null");
	static char names[16384];
	scgui_profiles_dir(dir, sizeof(dir));
	sctext_put(&t, ",\"dir\":");
	sctext_str(&t, dir);
	/* where NEW… starts: the player's folders for the cards and the disks it makes */
	sctext_put(&t, ",\"cards\":");
	sctext_str(&t, scgui_cards_dir(dir, sizeof(dir)) ? dir : "");
	sctext_put(&t, ",\"disks\":");
	sctext_str(&t, scgui_disks_dir(dir, sizeof(dir)) ? dir : "");
	scgui_profile_list(names, sizeof(names));
	sctext_put(&t, ",\"profiles\":[");
	bool first = true;
	for (char *name = strtok(names, "\n"); name; name = strtok(NULL, "\n"))
	{
		char path[1024];
		scgui_profile_t q;
		q.foreign = false;
		const bool ok = scgui_profile_file(name, path, sizeof(path)) && scgui_profile_load(&q, path, err, sizeof(err));
		if (!ok && q.foreign)
			continue;
		sctext_put(&t, "%s{\"name\":", first ? "" : ",");
		sctext_str(&t, name);
		int boards = 0;
		char nvram[1024] = "";
		if (ok)
		{
			for (int i = 0; i < SCGUI_BOARDS; i++)
				boards += q.board[i][0] != 0;
			scgui_profile_nvram(&q, nvram, sizeof(nvram));
		}
		sctext_put(&t, ",\"model\":\"%s\",\"current\":%s,\"boards\":%d,\"memory\":%s}", ok ? q.model : "",
		    a->has_machine && !strcmp(path, p->path) ? "true" : "false", boards, nvram[0] && exists(nvram) ? "true" : "false");
		first = false;
	}
	sctext_put(&t, "],\"board_dir\":");
	sctext_str(&t, boards);
	sctext_put(&t, ",\"found\":[");
	bool first_board = true;
	if (look)
		scmachine_find_boards(&t, boards, 3, &first_board);
	sctext_put(&t, "],\"audio\":{\"device\":%d,\"buffer\":%d,\"buffers\":[%d,%d]", a->settings.audio_device,
	    a->settings.audio_buffer, SCGUI_BUFFER_MIN, SCGUI_BUFFER_MAX);
	/* the time from the machine to the jack, while it plays */
	if (atomic_load(&a->running) && a->out_stream[0])
		sctext_put(&t, ",\"latency\":%.1f", audio_latency(a->out_stream[0]) * 1000);
	sctext_put(&t, ",\"devices\":[");
	for (int i = 0; i < a->device_count; i++)
	{
		const audio_device_info_t *d = &a->devices[i];
		sctext_put(&t, "%s{\"index\":%d,\"default\":%s,\"default_input\":%s,\"outputs\":%d,\"inputs\":%d,\"name\":", i ? "," : "",
		    d->index, d->is_default ? "true" : "false", d->is_default_input ? "true" : "false", d->outputs, d->inputs);
		sctext_str(&t, d->name);
		sctext_put(&t, "}");
	}
	sctext_put(&t, "]");
	/* the machine's audio pairs as the profile routes them, and where each plays now */
	if (a->has_machine)
		for (int way = 0; way < 2; way++)
		{
			int count;
			scgui_route_t routes[SCEMU_MAX_OUTPUTS];
			const scemu_model_info_t *info = scemu_model_info(p->model);
			const int n = scgui_profile_routes(p, way == 1, routes, SCEMU_MAX_OUTPUTS);
			count = info ? way ? info->input_count : info->output_count : 0;
			sctext_put(&t, ",\"%s\":[", way ? "inputs" : "outputs");
			for (int k = 0; k < n && k < count; k++)
			{
				const scemu_pair_t *pair = way ? &info->inputs[k] : &info->outputs[k];
				const bool sounding = atomic_load(&a->running);
				sctext_put(&t, "%s{\"key\":", k ? "," : "");
				sctext_str(&t, pair->key);
				sctext_put(&t, ",\"name\":");
				sctext_str(&t, pair->name);
				sctext_put(&t, ",\"mixed\":%s,\"off\":%s,\"channel\":%d,\"gain\":%d,\"device\":", pair->mixed ? "true" : "false",
				    routes[k].off ? "true" : "false", routes[k].channel, routes[k].gain);
				sctext_str(&t, routes[k].device);
				sctext_put(&t, ",\"now\":");
				sctext_str(&t, sounding ? way ? a->in_note[k] : a->out_note[k] : "");
				/* the times its device ran short (or over) since it opened */
				const route_pair_t *rp = way ? &a->routes.in[k] : &a->routes.out[k];
				const audio_t *st = !sounding || rp->stream < 0 ? NULL : way ? a->in_stream[rp->stream] : a->out_stream[rp->stream];
				const uint32_t settled = st ? atomic_load(way ? &a->in_settled[rp->stream] : &a->out_settled[rp->stream]) : 0;
				const bool past = atomic_load(&a->settled);
				sctext_put(&t, ",\"dropouts\":%u}", st && past ? (unsigned)(audio_underruns(st) - settled) : 0u);
			}
			sctext_put(&t, "]");
		}
	/* a CD-ROM drive's sound in the main output, on a machine with a SCSI bus */
	const scemu_model_info_t *model = a->has_machine ? scemu_model_info(p->model) : NULL;
	if (model && model->sockets.scsi_ids)
		sctext_put(&t, ",\"cd_gain\":%d", p->cd_gain < 0 ? SCGUI_GAIN_UNITY : p->cd_gain);
	sctext_put(&t, "},\"rate\":%u}", (unsigned)a->mc.rate);
	return t.s;
}

/* the VOLUME knob's place in the profile playing, and its gain taken */
static int volume_of(const scgui_profile_t *p)
{
	return p->volume >= 0 ? p->volume : scemu_volume_default(p->model);
}

static void set_volume(app_t *a, int volume)
{
	atomic_store(&a->gain, (int)(scemu_volume_gain(a->mc.profile.model, volume) * 65536 + 0.5));
}

/* ---------------------------------------------------------------- the playlist's requests */

/* the resets each model takes */
typedef uint32_t resets_mask_t;
#define R(x) (1u << SONG_RESET_##x)
static const struct { const char *model; resets_mask_t resets; } RESETS_OF[] = {
	{ "sc55", R(GM) | R(GS) }, { "sc55mk2", R(GM) | R(GS) },
	{ "sc88", R(GM) | R(GS) | R(SC88_SINGLE) | R(SC88_DOUBLE) }, { "sc88vl", R(GM) | R(GS) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "sc88pro", R(GM) | R(GS) | R(XG) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "vegspro", R(GM) | R(GS) | R(XG) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "sc880", R(GM) | R(GS) | R(XG) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "sc8820", R(GM) | R(GS) | R(GM2) | R(XG) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "sc8850", R(GM) | R(GS) | R(GM2) | R(XG) | R(SC88_SINGLE) | R(SC88_DOUBLE) },
	{ "sd80", R(GM) | R(GS) | R(GM2) | R(XG) | R(SD_NATIVE) }, { "sd90", R(GM) | R(GS) | R(GM2) | R(XG) | R(SD_NATIVE) },
	{ "jv1080", R(GM) }, { "jv2080", R(GM) }, { "xv3080", R(GM) | R(GS) | R(GM2) }, { "xv5080", R(GM) | R(GS) | R(GM2) },
	{ "fantom", R(GM) | R(GS) | R(GM2) },
};
#undef R

static bool takes_reset(const char *model, song_reset_t reset)
{
	if (reset == SONG_RESET_NONE)
		return true;
	for (size_t n = 0; n < sizeof(RESETS_OF) / sizeof(RESETS_OF[0]); n++)
		if (!strcmp(RESETS_OF[n].model, model))
			return (RESETS_OF[n].resets >> reset) & 1;
	return false;
}

/* the reset the profile names where its model takes it, else the model's own: a GS reset on a Sound Canvas, none on
 * another */
static song_reset_t reset_for(const scgui_profile_t *p)
{
	const song_reset_t own = scmachine_sound_canvas(p->model) ? SONG_RESET_GS : SONG_RESET_NONE;
	const song_reset_t named = song_reset_named(p->reset, own);
	return takes_reset(p->model, named) ? named : own;
}

static const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}


/* One of the keys the playlist's, the MIDI page's and the panel's own controls keep in the profile (reset, map,
 * active_sensing, usb, analog, analog_variant)
 * written into its file as it is, which may hold the MACHINE page's changes the machine does not run yet, and taken by
 * the machine at once; NULL, or why not */
static const char *keep_in_profile(app_t *a, const char *key, const char *value)
{
	if (!a->has_machine)
		return "no profile is playing";
	char why[256], text[256];
	scgui_profile_t file, taken;
	if (!scgui_profile_load(&file, a->mc.profile.path, why, sizeof(why)))
		file = a->mc.profile;
	const scgui_profile_t was = file;
	snprintf(text, sizeof(text), "model = %s\n%s = %s\n", file.model, key, value);
	if (!scgui_profile_parse(&taken, file.path, text, why, sizeof(why)) || why[0])
		return !strcmp(key, "reset") ? "no such reset" : !strcmp(key, "map") ? "no such map"
		       : !strcmp(key, "analog_variant") ? "no such variant" : "yes or no";
	if (!strcmp(key, "reset"))
		snprintf(file.reset, sizeof(file.reset), "%s", taken.reset);
	else if (!strcmp(key, "map"))
		snprintf(file.map, sizeof(file.map), "%s", !strcmp(taken.map, "native") ? "" : taken.map);
	else if (!strcmp(key, "usb"))
		file.usb = taken.usb;
	else if (!strcmp(key, "analog"))
		file.no_analog = taken.no_analog;
	else if (!strcmp(key, "analog_variant"))
		snprintf(file.analog_variant, sizeof(file.analog_variant), "%s", taken.analog_variant);
	else
		file.no_sensing = taken.no_sensing;
	if (memcmp(&file, &was, sizeof(file)) && !scgui_profile_save(&file))
		return "the profile could not be written";
	snprintf(a->mc.profile.reset, sizeof(a->mc.profile.reset), "%s", file.reset);
	snprintf(a->mc.profile.map, sizeof(a->mc.profile.map), "%s", file.map);
	a->mc.profile.no_sensing = file.no_sensing;
	const bool analog = a->mc.profile.no_analog != file.no_analog || strcmp(a->mc.profile.analog_variant, file.analog_variant);
	a->mc.profile.no_analog = file.no_analog;
	snprintf(a->mc.profile.analog_variant, sizeof(a->mc.profile.analog_variant), "%s", file.analog_variant);
	if (song_hold(a))
	{
		a->song.reset = reset_for(&a->mc.profile);
		scemu_set_map(a->mc.m, scmachine_map_named(a->mc.profile.map));
		scemu_set_active_sensing(a->mc.m, !a->mc.profile.no_sensing);
		if (analog)
			scmachine_take_analog(&a->mc);
		if (a->mc.profile.usb != file.usb)
		{
			a->mc.profile.usb = file.usb;
			scemu_set_computer_switch(a->mc.m, file.usb ? SCEMU_COMPUTER_MAC : SCEMU_COMPUTER_MIDI);
		}
		song_let_go(a);
	}
	else
		a->mc.profile.usb = file.usb;
	return NULL;
}

/* the media library's folders: the settings', the profile playing's */
static void library_roots(app_t *a)
{
	if (!a->library)
		return;
	static char roots[SCLIB_ROOTS][1024];
	const char *list[SCLIB_ROOTS];
	const int n = sclib_roots_of(&a->settings, a->has_machine ? &a->mc.profile : NULL, roots, SCLIB_ROOTS);
	for (int i = 0; i < n; i++)
		list[i] = roots[i];
	char sets[1024];
	scgui_settings_roms(&a->settings, sets, sizeof(sets));
	sclib_set_sets(a->library, sets);
	sclib_set_roots(a->library, list, n);
}

/* the disc a CD-ROM drive took kept at its SCSI ID in the profile's file and the profile playing: "cd:PATH", or "cd"
 * for the drive empty */
static void keep_disc(app_t *a, int id, const char *path)
{
	char why[256], spec[sizeof(a->mc.profile.scsi[0])];
	if ((size_t)snprintf(spec, sizeof(spec), "%s%.1018s", path[0] ? "cd:" : "cd", path) >= sizeof(spec))
		return;
	scgui_profile_t *file = (scgui_profile_t *)malloc(sizeof(*file));
	if (!file)
		return;
	if (!scgui_profile_load(file, a->mc.profile.path, why, sizeof(why)))
		*file = a->mc.profile;
	if (strcmp(file->scsi[id], spec))
	{
		memcpy(file->scsi[id], spec, sizeof(spec));
		scgui_profile_save(file);
	}
	memcpy(a->mc.profile.scsi[id], spec, sizeof(spec));
	free(file);
}

/* "card PATH": the card in the slot of the running machine changed (an XV's SmartMedia card, a JV's DATA card), the one there written back first
 * (unless protected), PATH's put in (a blank card where there is no such file yet) and kept in the profile; "card"
 * alone takes it out.  "card-in": { path }, "" an empty slot */
static char *card_request(app_t *a, const char *word, const char *path)
{
	if (!scmachine_ready(&a->mc))
		return sctext_answer("the machine is not running");
	const scemu_model_info_t *info = scemu_model_info(a->mc.profile.model);
	if (!info || !info->sockets.data_card_kind)
		return sctext_answer("the machine has no card slot");
	if (!strcmp(word, "card-in"))
	{
		sctext_t t = { 0 };
		pthread_mutex_lock(&a->mc.lock);
		const bool in = scemu_has_data_card(a->mc.m);
		pthread_mutex_unlock(&a->mc.lock);
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, in ? a->mc.card : "");
		sctext_put(&t, "}");
		return t.s;
	}
	pthread_mutex_lock(&a->mc.lock);
	const char *why_not = scmachine_card_insert(&a->mc, path, a->mc.profile.data_card_protect);
	char err[1200] = "";
	if (why_not)
		snprintf(err, sizeof(err), "%s", why_not);
	pthread_mutex_unlock(&a->mc.lock);
	if (err[0])
		return sctext_answer(err);
	char why[256];
	scgui_profile_t *file = (scgui_profile_t *)malloc(sizeof(*file));
	if (file)
	{
		if (!scgui_profile_load(file, a->mc.profile.path, why, sizeof(why)))
			*file = a->mc.profile;
		snprintf(file->data_card, sizeof(file->data_card), "%s", path);
		scgui_profile_save(file);
		free(file);
	}
	snprintf(a->mc.profile.data_card, sizeof(a->mc.profile.data_card), "%s", path);
	/* the card a start took for itself alone is out: the slot is the profile's again */
	if (!strcmp(a->run_key, "card"))
	{
		snprintf(a->run_file.data_card, sizeof(a->run_file.data_card), "%s", path);
		if (!scmachine_profile_changed(&a->run_file, &a->mc.profile))
			a->run_key[0] = 0;
	}
	return sctext_answer(NULL);
}

/* "pcm PATH": the PCM card in the slot of the running machine changed (the JVs' SO-PCM1 cards, whose sense line the firmware watches), PATH's
 * put in and kept in the profile; "pcm" alone takes it out.  "pcm-in": { path }, "" an empty slot */
static char *pcm_request(app_t *a, const char *word, const char *path)
{
	if (!scmachine_ready(&a->mc))
		return sctext_answer("the machine is not running");
	const scemu_model_info_t *info = scemu_model_info(a->mc.profile.model);
	if (!info || !info->sockets.pcm_card)
		return sctext_answer("the machine has no PCM card slot");
	if (!strcmp(word, "pcm-in"))
	{
		char now[1100] = "";
		pthread_mutex_lock(&a->mc.lock);
		const bool in = scemu_has_board(a->mc.m, SCEMU_SLOT_PCM, 0);
		pthread_mutex_unlock(&a->mc.lock);
		if (in && a->mc.profile.pcm_card[0])
			scgui_profile_place(&a->mc.profile, a->mc.profile.pcm_card, now, sizeof(now));
		sctext_t t = { 0 };
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, now);
		sctext_put(&t, "}");
		return t.s;
	}
	if (strlen(path) >= sizeof(a->mc.profile.pcm_card))
		return sctext_answer("the path is too long");
	size_t size = 0;
	void *image = path[0] ? scemu_file_load(path, &size) : NULL;
	if (path[0] && !image)
		return sctext_answer("the card's image cannot be read");
	pthread_mutex_lock(&a->mc.lock);
	const bool ok = scemu_set_board(a->mc.m, SCEMU_SLOT_PCM, 0, image, size);
	char err[300] = "";
	if (!ok)
		snprintf(err, sizeof(err), "%s", scemu_error(a->mc.m));
	pthread_mutex_unlock(&a->mc.lock);
	free(image);
	if (!ok)
		return sctext_answer(err);
	char why[256];
	scgui_profile_t *file = (scgui_profile_t *)malloc(sizeof(*file));
	if (file)
	{
		if (!scgui_profile_load(file, a->mc.profile.path, why, sizeof(why)))
			*file = a->mc.profile;
		snprintf(file->pcm_card, sizeof(file->pcm_card), "%s", path);
		scgui_profile_save(file);
		free(file);
	}
	snprintf(a->mc.profile.pcm_card, sizeof(a->mc.profile.pcm_card), "%s", path);
	return sctext_answer(NULL);
}

/* the playing profile's battery memory handed to the library as it is now, in the CPU's order */
static void library_live_memory(app_t *a)
{
	size_t size = 0;
	uint8_t *bytes = a->has_machine && a->mc.nvram[0] ? scmachine_nvram(&a->mc, &size) : NULL;
	sclib_live_memory(bytes ? a->mc.nvram : NULL, bytes, size);
}

/* the media library's requests: "library-state", "library PAGE", "library-scan", "library-show PATH", "library-view"; NULL for
 * another */
static char *library_request(app_t *a, const char *request, const char *word, const char *arg)
{
	if (strcmp(word, "library") && strncmp(word, "library-", 8))
		return NULL;
	if (!a->library)
		return sctext_answer("no library");
	sctext_t t = { 0 };
	if (!strcmp(word, "library-state"))
		sclib_put_state(a->library, &t);
	else if (!strcmp(word, "library"))
	{
		/* the Profiles page lists the playing profile's memory as it is now */
		if (!strcmp(arg, "profiles"))
			library_live_memory(a);
		sclib_put_items(a->library, &t, a->mc.profile.model, arg, a->has_machine ? a->mc.profile.name : NULL);
	}
	else if (!strcmp(word, "library-memory"))
	{
		/* "library-memory": the running machine's battery memory taken as it is now, for its profile's contents;
		 * "library-memory save": written to its file at once, as it is when the machine stops */
		if (!strcmp(arg, "save"))
		{
			size_t size = 0;
			uint8_t *bytes = a->has_machine && a->mc.nvram[0] ? scmachine_nvram(&a->mc, &size) : NULL;
			if (bytes && a->mc.profile.nvram_mame)
				scemu_nvram_mame_order(a->mc.m, bytes, size);
			const bool ok = bytes && scgui_write_file(a->mc.nvram, bytes, size);
			free(bytes);
			if (!ok)
				return sctext_answer(a->has_machine && a->mc.nvram[0] ? "the memory's file cannot be written" : "no machine with a memory is running");
		}
		library_live_memory(a);
		return sctext_answer(NULL);
	}
	else if (!strcmp(word, "library-scan"))
	{
		library_roots(a);
		sclib_scan(a->library);
		return sctext_answer(NULL);
	}
	else if (!strcmp(word, "library-copy"))
	{
		/* "library-copy PATH\nTO" */
		const char *from = request + strlen("library-copy"), *nl = strchr(request, '\n');
		while (*from == ' ')
			from++;
		if (!nl || nl < from)
			return sctext_answer("library-copy PATH, and on the next line where to");
		char src[1024], err[1100];
		snprintf(src, sizeof(src), "%.*s", (int)(nl - from), from);
		return sctext_answer(sclib_copy(a->library, src, nl + 1, err, sizeof(err)) ? NULL : err);
	}
	else if (!strcmp(word, "library-new"))
	{
		/* "library-new FORMAT BYTES\nPATH", and on a third line the volume's name where it is given one */
		char format[16] = "", path[1024];
		unsigned long long bytes = 0;
		const char *nl = strchr(request, '\n'), *nl2 = nl ? strchr(nl + 1, '\n') : NULL;
		const size_t n = nl ? (nl2 ? (size_t)(nl2 - nl - 1) : strlen(nl + 1)) : 0;
		if (!nl || n >= sizeof(path) || sscanf(request, "%*s %15s %llu", format, &bytes) < 1)
			return sctext_answer("library-new FORMAT BYTES, and on the next line where");
		memcpy(path, nl + 1, n);
		path[n] = 0;
		char err[1100];
		return sctext_answer(sclib_make(a->library, path, format, bytes, a->mc.profile.model, nl2 ? nl2 + 1 : NULL, err, sizeof(err)) ? NULL : err);
	}
	else if (!strcmp(word, "library-export"))
	{
		/* "library-export wav|raw INDEX\nIMAGE\nTO" */
		char as[8] = "", from[1024], err[1100];
		long index = -1;
		const char *nl = strchr(request, '\n'), *nl2 = nl ? strchr(nl + 1, '\n') : NULL;
		if (!nl2 || sscanf(request, "%*s %7s %ld", as, &index) < 1 || (size_t)(nl2 - nl - 1) >= sizeof(from))
			return sctext_answer("a conversion and an entry, then on two lines the image and where");
		memcpy(from, nl + 1, (size_t)(nl2 - nl - 1));
		from[nl2 - nl - 1] = 0;
		const bool ok = sclib_export(a->library, from, index, as, nl2 + 1, err, sizeof(err));
		return sctext_answer(ok ? NULL : err);
	}
	else if (!strcmp(word, "library-syx"))
	{
		/* "library-syx INDEX\nIMAGE": the entry's system exclusive messages, in hex */
		char err[300] = "";
		const char *nl = strchr(request, '\n');
		if (!nl || !nl[1])
			return sctext_answer("an entry, then on the next line the image");
		if (!sclib_put_syx(nl + 1, atol(arg), &t, err, sizeof(err)))
			return sctext_answer(err);
	}
	else if (!strcmp(word, "library-view") || !strcmp(word, "library-reread") || !strcmp(word, "library-tree")
	         || !strcmp(word, "library-play") || !strcmp(word, "library-stop"))
	{
		/* "library-view PATH" the image whose contents are listed (no path: none), "library-reread" read anew,
		 * "library-tree" its entries, "library-play INDEX" one of them heard until "library-stop" */
		if (!a->contents)
			return sctext_answer("no contents");
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		if (!strcmp(word, "library-tree"))
		{
			sccont_put_entries(a->contents, &t);
			return t.s;
		}
		if (!strcmp(word, "library-play") || !strcmp(word, "library-stop"))
		{
			sccont_play(a->contents, word[8] == 'p' && *path ? atol(path) : -1);
			return sctext_answer(NULL);
		}
		if (!strcmp(word, "library-view"))
			sccont_view(a->contents, path, false);
		else
			sccont_view(a->contents, NULL, true);
		sccont_put_state(a->contents, &t);
	}
	else if (!strcmp(word, "library-show"))
	{
		const char *path = request + strlen("library-show");
		while (*path == ' ')
			path++;
		if (!*path)
			return sctext_answer("no path");
		scemu_show_folder(path);
		return sctext_answer(NULL);
	}
	else
		return sctext_answer("no such request");
	return t.s;
}

static void keep_page(app_t *a, const char *page);

/* The Software page's requests: "software-file\nPATH" (a file from elsewhere as the page lists it: a system disk the
 * model boots); "run card|floppy [TAB]\nPATH"
 * (the machine started again with that card in the slot, an empty line none, or that disk in the floppy drive and no
 * instant boot, for that start alone: the profile's file is not changed).  NULL for another */
static char *software_request(app_t *a, const char *request, const char *word, const char *arg)
{
	const char *nl = strchr(request, '\n');
	if (!strcmp(word, "software-file"))
	{
		/* "software-file\nPATH": a file from elsewhere as the Software page lists it, for the model playing */
		const char *path = nl ? nl + 1 : "";
		const char *model = a->has_machine ? a->mc.profile.model : "";
		sctext_t t = { 0 };
		struct stat st;
		if (!path[0] || stat(path, &st))
			return sctext_answer("no such file");
		const char *slash = strrchr(path, '/');
		uint8_t s0[512] = { 0 };
		FILE *f = fopen(path, "rb");
		const size_t n = f ? fread(s0, 1, sizeof(s0), f) : 0;
		if (f)
			fclose(f);
		sclib_system_t sys;
		if (!sclib_system_disk(s0, n, &sys) || !sclib_system_takes(model, sys.type))
			return sctext_answer("not a system disk this machine boots");
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, path);
		sctext_put(&t, ",\"system\":");
		sctext_str(&t, sys.name);
		sctext_put(&t, ",\"version\":");
		sctext_str(&t, sys.version);
		sctext_put(&t, ",\"for\":\"%s\",\"size\":%llu,\"folder\":", sys.type == 'P' ? "S-760" : "S-770, S-750", (unsigned long long)st.st_size);
		char folder[1024];
		snprintf(folder, sizeof(folder), "%.*s", slash ? (int)(slash - path) : 0, path);
		sctext_str(&t, folder);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "run"))
	{
		char first[64] = "", tab[16] = "";
		snprintf(first, sizeof(first), "%.*s", (int)strcspn(request, "\n"), request);
		sscanf(first, "%*s %*s %15s", tab);
		if (!a->has_machine)
			return sctext_answer("no profile is playing");
		if (strcmp(arg, "card") && strcmp(arg, "floppy"))
			return sctext_answer("run card|floppy [TAB], and on the next line the image");
		const scemu_model_info_t *info = scemu_model_info(a->mc.profile.model);
		if (!info || (!strcmp(arg, "card") ? !info->sockets.data_card_kind : !info->sockets.floppy_drives))
			return sctext_answer(!strcmp(arg, "card") ? "the machine has no card slot" : "the machine has no floppy drive");
		const char *path = nl ? nl + 1 : "";
		if (strlen(path) >= sizeof(a->next_run_path) || (path[0] && !exists(path)))
			return sctext_answer("no such image");
		snprintf(a->next_run, sizeof(a->next_run), "%s", arg);
		snprintf(a->next_run_path, sizeof(a->next_run_path), "%s", path);
		snprintf(a->pending, sizeof(a->pending), "restart");
		keep_page(a, tab);
		return sctext_answer(NULL);
	}
	return NULL;
}

/* "route output|input KEY off|N [DEVICE]": an audio pair of the machine's routed, off or from channel N (from 1) and the
 * one after it of the host's device by name (none the settings' sound card, or for an input the default input), kept in
 * the profile's file and in the profile played; NULL, or why not */
static const char *route_request(app_t *a, const char *request)
{
	if (!a->has_machine)
		return "no profile is playing";
	char way[16] = "", key[16] = "", channel[16] = "";
	int used = 0;
	if (sscanf(request, "%*s %15s %15s %15s %n", way, key, channel, &used) < 3)
		return "route output|input KEY off|CHANNEL [DEVICE]";
	scgui_route_t r = { 0 };
	r.input = !strcmp(way, "input");
	if (!r.input && strcmp(way, "output"))
		return "an output or an input";
	snprintf(r.key, sizeof(r.key), "%s", key);
	r.off = !strcmp(channel, "off");
	r.channel = r.off ? 0 : atoi(channel) - 1;
	if (!r.off && (r.channel < 0 || r.channel + 2 > ROUTES_MAX_CHANNELS))
		return "no such channels";
	snprintf(r.device, sizeof(r.device), "%s", used ? request + used : "");
	char *nl = strchr(r.device, '\n');
	if (nl)
		*nl = 0;
	char why[256];
	scgui_profile_t file;
	if (!scgui_profile_load(&file, a->mc.profile.path, why, sizeof(why)))
		file = a->mc.profile;
	if (!scgui_profile_set_route(&file, &r) || !scgui_profile_set_route(&a->mc.profile, &r))
		return "the machine has no such pair";
	if (!scgui_profile_save(&file))
		return "the profile could not be written";
	return NULL;
}

/* "playlist": the list and the song, { mode, songs, current, loaded, playing, paused, title (as the module's display
 * shows it), name (the song's own, Shift JIS made UTF-8), bar, bars, position,
 * length, reset, resets, map, maps (whether the model takes one), converting (the song held is still being made a
 * Standard MIDI File), generation } */
static char *answer_playlist(app_t *a)
{
	song_state_t st = { 0 };
	char title[64] = "", name[sizeof(a->song.smf.name)] = "";
	if (song_hold(a))
	{
		song_state(&a->song, &st);
		snprintf(title, sizeof(title), "%.*s", a->song.title_length, a->song.title);
		if (a->song.loaded)
			snprintf(name, sizeof(name), "%s", a->song.smf.name);
		song_let_go(a);
	}
	const playlist_t *p = &a->list;
	sctext_t t = { 0 };
	sctext_put(&t, "{\"mode\":\"%s\",\"songs\":[", playlist_mode_words[playlist_mode(p)]);
	for (int n = 0; n < p->count; n++)
	{
		sctext_put(&t, "%s{\"name\":", n ? "," : "");
		sctext_str(&t, base_name(p->paths[n]));
		sctext_put(&t, ",\"path\":");
		sctext_str(&t, p->paths[n]);
		sctext_put(&t, "}");
	}
	sctext_put(&t, "],\"current\":%d,\"loaded\":%d,\"playing\":%s,\"paused\":%s,\"title\":", p->current, p->loaded,
	    playlist_playing(p) ? "true" : "false", playlist_paused(p) ? "true" : "false");
	sctext_str(&t, title);
	sctext_put(&t, ",\"name\":");
	sctext_str(&t, name);
	sctext_put(&t, ",\"bar\":%u,\"bars\":%u,\"position\":%.3f,\"length\":%.3f,\"reset\":\"%s\",\"resets\":[", st.bar,
	    st.bars, st.position, st.length, song_reset_words[a->has_machine ? reset_for(&a->mc.profile) : SONG_RESET_NONE]);
	for (int n = 0, first = 1; n < SONG_RESET_COUNT; n++)
		if (a->has_machine && takes_reset(a->mc.profile.model, (song_reset_t)n))
		{
			sctext_put(&t, "%s{\"word\":\"%s\",\"name\":\"%s\"}", first ? "" : ",", song_reset_words[n], song_reset_names[n]);
			first = 0;
		}
	sctext_put(&t, "],\"map\":\"%s\",\"maps\":%s,\"converting\":%s,\"generation\":%llu}",
	    a->mc.profile.map[0] ? a->mc.profile.map : "native",
	    a->has_machine && scmachine_sound_canvas(a->mc.profile.model) ? "true" : "false", a->conversion.on ? "true" : "false",
	    (unsigned long long)p->generation);
	return t.s;
}

/* the SB-55's keys by the drawing's names, in brush_key_t's order */
static const char *const BRUSH_KEYS[BRUSH_KEY_COUNT] = {
	"power", "eject", "song-left", "song-right", "prog", "set", "tempo-left", "tempo-right", "rnd", "clear", "pause", "rec",
	"single", "rept", "stop", "play", "rew", "ff"
};

/* "brush": the Sound Brush in front of the playlist, { mode, digits (three segment masks, leftmost first), lamps (a bit
 * each of brush_lamp_t), disk (a song on the list), standby, recording, take (a recording waits to be kept) };
 * "brush-key NAME 0|1" a key of its panel; "brush save PATH" the take written there and put on the list; "brush
 * discard" the take dropped */
static char *brush_request(app_t *a, const char *request)
{
	char word[16] = "", arg[1024] = "", down[4] = "";
	sscanf(request, "%15s %1023s %3s", word, arg, down);
	playlist_t *p = &a->list;
	if (!strcmp(word, "brush-key"))
	{
		int k = 0;
		while (k < BRUSH_KEY_COUNT && strcmp(arg, BRUSH_KEYS[k]))
			k++;
		if (k == BRUSH_KEY_COUNT)
			return sctext_answer("no such key");
		playlist_brush_key(p, (brush_key_t)k, down[0] == '1', (uint64_t)a->now);
	}
	else if (!strcmp(arg, "save") || !strcmp(arg, "discard"))
	{
		if (!strcmp(arg, "save"))
		{
			const char *path = request + strlen("brush save");
			while (*path == ' ')
				path++;
			if (!a->take || !path[0] || !scgui_write_file(path, a->take, a->take_size))
				return sctext_answer("the recording could not be written");
			playlist_insert(p, -1, &path, 1, (uint64_t)a->now);
		}
		free(a->take);
		a->take = NULL;
	}
	const uint8_t *d = brush_digits(&p->brush);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"mode\":\"%s\",\"digits\":[%u,%u,%u],\"lamps\":%u,\"disk\":%s,\"standby\":%s,\"recording\":%s,\"take\":%s}",
	    playlist_mode_words[playlist_mode(p)], d[0], d[1], d[2], brush_lamps(&p->brush), p->count ? "true" : "false",
	    p->brush.standby ? "true" : "false", a->recording ? "true" : "false", a->take ? "true" : "false");
	return t.s;
}

/* "playlist WORD ...": add [AT] with a path a line, remove I, move FROM TO, clear, choose I, key prev|next|toggle|stop,
 * mode list|brush, reset WORD, map WORD (both kept in the profile, and the machine's now), folder I, show, export I with
 * a path on the next line (row I's Recomposer song written there as a Standard MIDI File, once it is made) */
static char *playlist_request(app_t *a, const char *request)
{
	char word[16] = "", arg[64] = "", arg2[64] = "", first[256];
	snprintf(first, sizeof(first), "%.*s", (int)strcspn(request, "\n"), request);
	sscanf(first, "playlist %15s %63s %63s", word, arg, arg2);
	playlist_t *p = &a->list;
	const uint64_t now = (uint64_t)a->now;
	if (!word[0])
		return answer_playlist(a);
	if (!strcmp(word, "add"))
	{
		const char *line = strchr(request, '\n');
		const char *paths[512];
		char *copy = line ? strdup(line + 1) : NULL;
		int count = 0;
		for (char *save = NULL, *path = copy ? strtok_r(copy, "\n", &save) : NULL; path && count < 512;
		     path = strtok_r(NULL, "\n", &save))
		{
			struct stat st;
			if (!stat(path, &st) && S_ISREG(st.st_mode))
				paths[count++] = path;
		}
		playlist_insert(p, arg[0] ? atoi(arg) : -1, paths, count, now);
		free(copy);
	}
	else if (!strcmp(word, "remove"))
		playlist_remove(p, atoi(arg), now);
	else if (!strcmp(word, "move"))
		playlist_move(p, atoi(arg), atoi(arg2), now);
	else if (!strcmp(word, "clear"))
		playlist_clear(p, now);
	else if (!strcmp(word, "choose"))
		playlist_choose(p, atoi(arg), now);
	else if (!strcmp(word, "key"))
	{
		static const char *const KEYS_[] = { "prev", "next", "toggle", "stop" };
		int k = 0;
		while (k < 4 && strcmp(arg, KEYS_[k]))
			k++;
		if (k == 4)
			return sctext_answer("no such key");
		playlist_key(p, (playlist_key_t)k, now);
	}
	else if (!strcmp(word, "mode"))
	{
		int m = 0;
		while (m < PLAYLIST_MODE_COUNT && strcmp(arg, playlist_mode_words[m]))
			m++;
		if (m == PLAYLIST_MODE_COUNT)
			return sctext_answer("no such mode");
		playlist_set_mode(p, (playlist_mode_t)m, now);
	}
	else if (!strcmp(word, "reset") || !strcmp(word, "map"))
	{
		if (!strcmp(word, "reset") && a->has_machine && !takes_reset(a->mc.profile.model, song_reset_named(arg, SONG_RESET_COUNT)))
			return sctext_answer("the machine does not take that reset");
		const char *why = keep_in_profile(a, word, arg);
		if (why)
			return sctext_answer(why);
	}
	else if (!strcmp(word, "folder"))
	{
		if (atoi(arg) >= 0 && atoi(arg) < p->count)
			scemu_show_folder(p->paths[atoi(arg)]);
	}
	else if (!strcmp(word, "show"))
		a->list_wanted = true;
	else if (!strcmp(word, "export"))
	{
		/* "export I" and on the next line where the Recomposer song in row I goes as a Standard MIDI File */
		const char *line = strchr(request, '\n');
		const int row = atoi(arg);
		if (row < 0 || row >= p->count || !rcm_is_song(p->paths[row]))
			return sctext_answer("no Recomposer song there");
		if (!line || !line[1])
			return sctext_answer("no file to write");
		if (!a->convert)
			return sctext_answer("no converter");
		a->exporting.on = true;
		snprintf(a->exporting.from, sizeof(a->exporting.from), "%s", p->paths[row]);
		snprintf(a->exporting.to, sizeof(a->exporting.to), "%.*s", (int)strcspn(line + 1, "\n"), line + 1);
	}
	else
		return sctext_answer("no such request");
	list_tick(a);
	return answer_playlist(a);
}

/* Requests, a line each and what follows: "get" and "get sets" (with the ROM sets and board images looked for); "save" and the profile's text; "switch NAME [TAB]"; "create NAME MODEL";
 * "create NAME MODEL FROM" (the battery SRAM a copy of FROM's); "romsets" and the settings' ROM set keys (roms, rom_MODEL, boards) as the file holds them, written; "romsets-check"
 * and the same, the ROM sets they would name ({ romsets }, as "get" has them);
 * "delete NAME" (and its battery SRAM, when no other profile keeps the same file); "restart [TAB]"; "reset [TAB]" (the machine started again from a factory reset; TAB, MACHINE or LIBRARY, the editor's tab to start on again, as "switch" takes it too); "nvram" (kept now);
 * "audio N"; "route output|input KEY off|N [DEVICE]" (route_request); "protect 0|1" (the DATA card's switch); "progress" (the machine's load: { state: loading, ready or failed,
 * text }); "midi" (the host's MIDI devices, { inputs, outputs, a, b, out } with those tied to MIDI IN A and B and
 * MIDI OUT, c and d the SC-8850's C and D, song_a to song_d the playlist's song outputs, groups the machine's port groups,
 * sensing whether its MIDI OUT sends active sensing, loops the times the playlist's songs play a loop); "song-loops N"
 * (that, 1 to 99, kept in the settings, for the songs read in from then on); "midi-tie a|b|c|d|out|song-a..song-d NAME" (one tied, kept in the
 * settings; no name unties); "sensing 0|1" (active sensing, kept in the profile); "analog [0|1]" and "analog-variant NAME" (the analog output
 * stage's model on or off and its variant, kept in the profile and taken at once: { analog }, as scmachine_put_analog has it); "usb 0|1" (a computer on an SD's USB or not, kept in the
 * profile; taken at once, the computer plugged in or out); "midi"'s ports are the machine's names for what A to D reach, and usb whether a
 * computer is on an SD's USB (null for another); "key NAME 1|0" (a panel key
 * pressed or let go); "dial N" (the VALUE dial turned N detents, positive clockwise); "lamps" (the lamp
 * drives as scemu_leds has them, and of the glass whether the display is on and the Sound Canvases' L and R marks lit:
 * { lamps, display, marks, power }, with remote (scemu_remote_leds) on a machine with a port for the RC-100 and floppy
 * (a disk in the drive) on one with a drive, card and protect (a card in the slot, its switch at PROTECT) on one with a card slot, pcm (a PCM card in its slot) on one with that, and on a glass with a row of segment digits (the SC-880's) segments, a byte a digit as
 * scemu_segments has them); "mode" (the sound mode as the firmware keeps it in RAM, scemu_mode: { mode: patch,
 * performance, rhythm, gm, multitimbre or null where the firmware is not one scemu knows, patch, performance and
 * rhythm: the patch mode's patch, the performance mode's performance and the rhythm mode's set where the unit reports
 * none of them over MIDI, scemu_slot, else null }); "timeline" and lines "MS NAME 0|1" (panel keys pressed and let go on the machine's
 * clock, MS from now); "power [0|1 [TAB]]" (the power switch: { power: on, off or booting }; switched off, the battery
 * memory kept in its file; switched on, the body a line "hold NAME ..." of keys held through the boot and a timeline as
 * "timeline" has it, from the boot's end, and where the profile's file has changed since the machine was made, the
 * machine made again of it as "restart TAB" makes it); "combos"
 * (the panel's button combinations: { combos }); "volume [N]" (the VOLUME knob, 0 to 127 with 64 the machine's own level, kept in the profile: { volume }); "view
 * [panel full|compact|none | editor 0|1]" (the panel shown, compact a sampler's CRT beside its RC-100, and the editor shown below it, kept in the settings:
 * { panel, editor }); "keys" (the key bindings' file: { path, text }, text null when there is none); "keys-write" and the file's whole text on the lines after (written); "playlist ..." (the
 * playlist and its song: playlist_request).  "midi-tie" also takes song-a and song-b, the devices the playlist's song
 * goes to as well; "brush ..." and "brush-key ..." the Sound Brush's (brush_request).  The media library's
 * (host/library.h): "library-state" ({ generation, scanning, done, total, read_at }), "library PAGE" (expansions,
 * disks, cds, floppies or cards: { generation, items }, the files the playing model takes, each with its path, name, type,
 * contents, size, folder, read, blank, kind and card, and the other profiles naming it), "library-scan" (a pass of the
 * folders), "library-copy PATH\nTO" (a copy made on a thread of its own, its progress in library-state), "library-new FORMAT BYTES\nPATH" (a new
 * image, blank or formatted, made on that thread: sclib_make) and "library-show PATH" (the file's folder in the desktop's file manager).  "cd ID [PATH]" keeps the disc
 * the drive took in the profile (keep_disc); "card [PATH]" and "card-in" are the SmartMedia slot's (card_request).  "pcm [PATH]" and "pcm-in" are the PCM card slot's (pcm_request).  The answer is JSON: "get"'s state, else { ok } or { error }. */
/* the tab a switch, restart or reset asks the editor to start on again: MACHINE or LIBRARY, else none (the
 * machine's own mode's) */
static void keep_page(app_t *a, const char *page)
{
	snprintf(a->pending_page, sizeof(a->pending_page), "%s", !strcmp(page, "MACHINE") || !strcmp(page, "LIBRARY") ? page : "");
}

/* whether the profile's file asks for another machine than the one running: its keys changed (the MACHINE page's
 * WRITE), or the ROM set it and the settings name now */
static bool profile_changed(app_t *a)
{
	char why[256], dir[1024];
	scgui_profile_t *file = (scgui_profile_t *)malloc(sizeof(*file));
	if (!file)
		return false;
	bool changed = false;
	if (scgui_profile_load(file, a->mc.profile.path, why, sizeof(why)))
	{
		scgui_profile_romdir(file, &a->settings, dir, sizeof(dir));
		changed = scmachine_profile_changed(a->run_key[0] ? &a->run_file : &a->mc.profile, file) || (dir[0] && strcmp(dir, a->mc.romdir));
	}
	free(file);
	return changed;
}

/* "power 1 [TAB]" with the machine off and its profile changed: the machine made again of the profile, as
 * "restart" makes it, its battery memory kept on the way; the keys held through the boot follow once it stands.
 * The panel sends none for a model whose power key is the firmware's standby key (its map's soft power). */
static char *power_rebuild(app_t *a, const char *request)
{
	char first[64] = "", word[16] = "", arg[16] = "", tab[16] = "";
	snprintf(first, sizeof(first), "%.*s", (int)strcspn(request, "\n"), request);
	sscanf(first, "%15s %15s %15s", word, arg, tab);
	if (strcmp(word, "power") || arg[0] != '1' || !a->has_machine || !scmachine_ready(&a->mc)
	    || atomic_load(&a->mc.power) != SCMACHINE_OFF || !profile_changed(a))
		return NULL;
	/* the body kept where it holds a key or times one: "hold NAME ...", then the timeline's lines */
	const char *body = strchr(request, '\n');
	a->power_boot[0] = 0;
	if (body)
	{
		const char *keys = body + 1;
		if (!strncmp(keys, "hold", 4))
			keys += 4;
		if (keys[strspn(keys, " \r\n\t")])
			snprintf(a->power_boot, sizeof(a->power_boot), "%s", body + 1);
	}
	snprintf(a->pending, sizeof(a->pending), "restart");
	keep_page(a, tab);
	atomic_store(&a->mc.power, SCMACHINE_BOOTING);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"power\":\"booting\"}");
	return t.s;
}

static char *op_machine(void *user, const char *request)
{
	app_t *a = (app_t *)user;
	char word[24] = "", arg[256] = "", arg2[64] = "", err[2048];
	sscanf(request, "%23s %255s %63s", word, arg, arg2);
	char *got = power_rebuild(a, request);
	if (got)
		return got;
	got = library_request(a, request, word, arg);
	if (got)
		return got;
	got = scmachine_folder_request(request);
	if (got)
		return got;
	got = software_request(a, request, word, arg);
	if (got)
		return got;
	if (!strcmp(word, "card") || !strcmp(word, "card-in"))
	{
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		return card_request(a, word, path);
	}
	if (!strcmp(word, "pcm") || !strcmp(word, "pcm-in"))
	{
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		return pcm_request(a, word, path);
	}
	got = scmachine_request(&a->mc, request);
	/* a disc the drive took is kept in the profile */
	if (got && !strcmp(word, "cd") && a->has_machine && !strstr(got, "\"error\""))
	{
		int id = -1, at = 0;
		if (sscanf(request, "%*s %d %n", &id, &at) >= 1 && id >= 0 && id < SCGUI_SCSI_IDS)
			keep_disc(a, id, at ? request + at : "");
	}
	/* an input's knob turned: kept in the profile's file as it is, as the volume is */
	if (got && !strcmp(word, "level") && arg2[0] && !strstr(got, "\"error\"") && a->has_machine)
	{
		char why[256];
		scgui_profile_t file;
		if (!scgui_profile_load(&file, a->mc.profile.path, why, sizeof(why)))
			file = a->mc.profile;
		if (memcmp(file.levels, a->mc.profile.levels, sizeof(file.levels)))
		{
			memcpy(file.levels, a->mc.profile.levels, sizeof(file.levels));
			scgui_profile_save(&file);
		}
	}
	if (got)
		return got;
	if (!strcmp(word, "get"))
		return answer_get(a, !strncmp(request, "get sets", 8));
	if (!strcmp(word, "playlist"))
		return playlist_request(a, request);
	if (!strcmp(word, "usb"))
	{
		if (!a->has_machine || !scmachine_studio_canvas(a->mc.profile.model))
			return sctext_answer("the machine has no USB of its own to play it over");
		return sctext_answer(keep_in_profile(a, "usb", arg[0] == '1' ? "yes" : "no"));
	}
	if (!strcmp(word, "song-loops"))
	{
		char text[96], why[256];
		snprintf(text, sizeof(text), "song_loops = %s\n", arg[0] ? arg : "?");
		scgui_settings_take(&a->settings, text, why, sizeof(why));
		if (why[0])
			return sctext_answer(strchr(why, ':') ? strrchr(why, ':') + 2 : why);
		scgui_settings_save(&a->settings);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "sensing"))
	{
		const char *why = keep_in_profile(a, "active_sensing", arg[0] == '1' ? "yes" : "no");
		return sctext_answer(why);
	}
	if (!strcmp(word, "analog") || !strcmp(word, "analog-variant"))
	{
		if (!a->has_machine)
			return sctext_answer("no profile is playing");
		const scemu_model_info_t *info = scemu_model_info(a->mc.profile.model);
		if (arg[0])
		{
			if (!info || !info->analog_variant_count)
				return sctext_answer("the model has no analog output stage here");
			bool known = word[6] == 0;
			for (int k = 0; !known && k < info->analog_variant_count; k++)
				known = !strcmp(arg, info->analog_variants[k]);
			if (!known)
				return sctext_answer("no such variant");
			const char *why = word[6] ? keep_in_profile(a, "analog_variant", !strcmp(arg, info->analog_variants[0]) ? "" : arg)
			                          : keep_in_profile(a, "analog", arg[0] == '1' ? "yes" : "no");
			if (why)
				return sctext_answer(why);
		}
		sctext_t t = { 0 };
		scmachine_put_analog(&t, a->mc.profile.model, &a->mc.profile, a->mc.no_analog);
		return t.s;
	}
	if (!strcmp(word, "brush") || !strcmp(word, "brush-key"))
		return brush_request(a, request);
	if (!strcmp(word, "midi"))
	{
		/* the host's devices that can feed the machine and that it can feed, and those tied */
		midi_port_info_t list[64];
		const int n = a->midi ? midi_io_list(a->midi, list, 64) : 0;
		sctext_t t = { 0 };
		for (int side = 0; side < 2; side++)
		{
			sctext_put(&t, side ? "],\"outputs\":[" : "{\"inputs\":[");
			bool first = true;
			for (int i = 0; i < n; i++)
				if (side ? list[i].writable : list[i].readable)
				{
					sctext_put(&t, first ? "" : ",");
					sctext_str(&t, list[i].name);
					first = false;
				}
		}
		sctext_put(&t, "],\"a\":");
		sctext_str(&t, a->settings.midi_in_a);
		sctext_put(&t, ",\"b\":");
		sctext_str(&t, a->settings.midi_in_b);
		sctext_put(&t, ",\"out\":");
		sctext_str(&t, a->settings.midi_out);
		sctext_put(&t, ",\"song_a\":");
		sctext_str(&t, a->settings.song_out_a);
		sctext_put(&t, ",\"song_b\":");
		sctext_str(&t, a->settings.song_out_b);
		sctext_put(&t, ",\"c\":");
		sctext_str(&t, a->settings.midi_in_c);
		sctext_put(&t, ",\"d\":");
		sctext_str(&t, a->settings.midi_in_d);
		sctext_put(&t, ",\"song_c\":");
		sctext_str(&t, a->settings.song_out_c);
		sctext_put(&t, ",\"song_d\":");
		sctext_str(&t, a->settings.song_out_d);
		/* the machine's MIDI inputs that A to D reach, by its names for them, and whether a computer is on an SD's USB */
		sctext_put(&t, ",\"ports\":[");
		const scemu_model_info_t *info = a->has_machine ? scemu_model_info(a->mc.profile.model) : NULL;
		const int ports = info ? info->midi_input_count : 0;
		const scemu_midi_port_t *names = info ? info->midi_inputs : NULL;
		for (int g = 0; g < a->groups && names; g++)
		{
			sctext_put(&t, g ? "," : "");
			sctext_str(&t, g < ports ? names[g].name : "");
		}
		sctext_put(&t, "],\"usb\":%s", !a->has_machine || !scmachine_studio_canvas(a->mc.profile.model) ? "null" : a->mc.profile.usb ? "true" : "false");
		sctext_put(&t, ",\"groups\":%d,\"sensing\":%s,\"loops\":%d}", a->groups,
		    a->has_machine && !a->mc.profile.no_sensing ? "true" : "false", a->settings.song_loops);
		return t.s;
	}
	if (!strcmp(word, "midi-tie"))
	{
		/* "midi-tie a|b|out NAME", the name to the end of the line, none for none */
		char *field = tie_name(a, arg);
		if (!field)
			return sctext_answer("no such port");
		const char *name = request + strlen("midi-tie ") + strlen(arg);
		while (*name == ' ')
			name++;
		if (!tie(a, arg, name))
		{
			/* a device tied to another port cannot be opened twice */
			for (int i = 0; name[0] && i < TIE_COUNT; i++)
				if (strcmp(TIES[i].which, arg) && TIES[i].out == TIES[tie_index(arg)].out && !strcmp(tie_name(a, TIES[i].which), name))
					return sctext_answer("that device is tied to another port already");
			return sctext_answer("no such device");
		}
		snprintf(field, sizeof(a->settings.midi_in_a), "%s", name);
		scgui_settings_save(&a->settings);
		return sctext_answer(NULL);
	}
	/* scgui's own work for the editor under way, for a test's waits (js/scripting.js's app.idle): { busy: why or "" } */
	/* "looking": whether the first look through the ROM and board folders is under way ({ looking }) */
	if (!strcmp(word, "looking"))
	{
		sctext_t t = { 0 };
		sctext_put(&t, "{\"looking\":%s}", atomic_load(&a->look) == LOOK_LOOKING ? "true" : "false");
		return t.s;
	}
	if (!strcmp(word, "busy"))
	{
		char why[300] = "";
		sctext_t t = { 0 };
		sctext_put(&t, "{\"busy\":");
		sctext_str(&t, control_busy(a, why, sizeof(why)) ? why : "");
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "view"))
	{
		if (!strcmp(arg, "panel") && (!strcmp(arg2, "full") || !strcmp(arg2, "sb55") || !strcmp(arg2, "compact") || !strcmp(arg2, "crt") || !strcmp(arg2, "none")))
			snprintf(a->settings.panel, sizeof(a->settings.panel), "%s", arg2);
		else if (!strcmp(arg, "editor") && (!strcmp(arg2, "0") || !strcmp(arg2, "1")))
			a->settings.editor = arg2[0] == '1';
		else if (arg[0])
			return sctext_answer("no such view");
		if (arg[0])
			scgui_settings_save(&a->settings);
		sctext_t t = { 0 };
		sctext_put(&t, "{\"panel\":\"%s\",\"editor\":%s}", a->settings.panel, a->settings.editor ? "true" : "false");
		return t.s;
	}
	if (!strcmp(word, "keys-write"))
	{
		const char *text = strchr(request, '\n');
		return sctext_answer(text && scgui_keys_save(text + 1) ? NULL : "the key bindings could not be written");
	}
	if (!strcmp(word, "keys"))
	{
		char path[1024];
		if (!scgui_keys_path(path, sizeof(path)))
			return sctext_answer("no home");
		size_t size;
		char *text = (char *)scemu_file_load(path, &size);
		sctext_t t = { 0 };
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, path);
		sctext_put(&t, ",\"text\":");
		if (text)
		{
			char *z = (char *)realloc(text, size + 1);
			if (z)
			{
				z[size] = 0;
				sctext_str(&t, z);
			}
			else
				sctext_put(&t, "null");
			free(z ? z : text);
		}
		else
			sctext_put(&t, "null");
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "speed"))
	{
		/* the emulation's speed, for a while: never kept, and back to 1 with the next machine */
		if (arg[0])
		{
			const int v = !strcmp(arg, "max") ? 0 : atoi(arg);
			if (v != 0 && v != 1 && v != 2 && v != 4 && v != 8)
				return sctext_answer("speed is 1, 2, 4, 8 or max");
			atomic_store(&a->speed, v);
		}
		sctext_t t = { 0 };
		const int v = atomic_load(&a->speed);
		const int actual = atomic_load(&a->actual);
		if (v)
			sctext_put(&t, "{\"speed\":%d,\"actual\":%d.%02d}", v, actual / 1000, actual % 1000 / 10);
		else
			sctext_put(&t, "{\"speed\":\"max\",\"actual\":%d.%02d}", actual / 1000, actual % 1000 / 10);
		return t.s;
	}
	if (!strcmp(word, "volume"))
	{
		if (!a->has_machine)
			return sctext_answer("no profile is playing");
		if (arg[0])
		{
			const int v = atoi(arg) < 0 ? 0 : atoi(arg) > SCEMU_VOLUME_TOP ? SCEMU_VOLUME_TOP : atoi(arg);
			set_volume(a, v);
			/* kept in the profile's file as it is, which may hold the MACHINE page's changes not run yet */
			char why[256];
			scgui_profile_t file;
			if (!scgui_profile_load(&file, a->mc.profile.path, why, sizeof(why)))
				file = a->mc.profile;
			a->mc.profile.volume = v;
			if (file.volume != v)
			{
				file.volume = v;
				scgui_profile_save(&file);
			}
		}
		sctext_t t = { 0 };
		sctext_put(&t, "{\"volume\":%d}", volume_of(&a->mc.profile));
		return t.s;
	}
	if (!strcmp(word, "romsets") || !strcmp(word, "romsets-check"))
	{
		const char *body = strchr(request, '\n');
		scgui_settings_t s = a->settings;
		s.roms[0] = s.boards[0] = 0;
		for (int m = 0; m < SCGUI_MODELS; m++)
			s.rom[m][0] = 0;
		s.file_count = 0;
		scgui_settings_take(&s, body ? body + 1 : "", err, sizeof(err));
		if (err[0])
			return sctext_answer(err);
		if (word[7] == '-')
		{
			sctext_t t = { 0 };
			sctext_put(&t, "{\"romsets\":");
			scmachine_put_romsets(&t, &s, true);
			sctext_put(&t, "}");
			return t.s;
		}
		a->settings = s;
		library_roots(a);
		return sctext_answer(scgui_settings_save(&a->settings) ? NULL : "the settings could not be written");
	}
	if (!strcmp(word, "mame-samples"))
	{
		const char *body = strchr(request, '\n');
		const char *path = body ? body + 1 : "";
		if (strlen(path) >= sizeof(a->settings.mame_samples))
			return sctext_answer("the path is too long");
		if (path[0])
		{
			drive_sound_t *ds = (drive_sound_t *)calloc(1, sizeof(*ds));
			char place[1024], why[1200];
			scgui_settings_place(path, place, sizeof(place));
			const bool ok = ds && drive_sound_load(ds, place, why, sizeof(why));
			if (ds)
				drive_sound_free(ds);
			free(ds);
			if (!ok)
				return sctext_answer("MAME's floppy samples (35_spin_loaded.wav and the rest) are not there");
		}
		snprintf(a->settings.mame_samples, sizeof(a->settings.mame_samples), "%s", path);
		return sctext_answer(scgui_settings_save(&a->settings) ? NULL : "the settings could not be written");
	}
	/* "samples" or "sysex", then a folder a line: the list of either, every profile's */
	if (!strcmp(word, "samples") || !strcmp(word, "sysex"))
	{
		const bool sysex = !strcmp(word, "sysex");
		const char *body = strchr(request, '\n');
		scgui_settings_t *s = (scgui_settings_t *)malloc(sizeof(*s));
		if (!s)
			return sctext_answer("out of memory");
		*s = a->settings;
		if (sysex)
			s->sysex_count = 0;
		else
			s->sample_count = 0;
		sctext_t text = { 0 };
		for (const char *line = body ? body + 1 : ""; *line;)
		{
			const char *end = strchr(line, '\n');
			const int len = end ? (int)(end - line) : (int)strlen(line);
			if (len)
			{
				sctext_put(&text, sysex ? "sysex = " : "samples = ");
				char path[1024];
				snprintf(path, sizeof(path), "%.*s", len, line);
				sctext_str(&text, path);
				sctext_put(&text, "\n");
			}
			line += len + (end ? 1 : 0);
		}
		scgui_settings_take(s, text.s ? text.s : "", err, sizeof(err));
		free(text.s);
		if (!err[0])
			a->settings = *s;
		free(s);
		if (err[0])
			return sctext_answer(err);
		library_roots(a);
		return sctext_answer(scgui_settings_save(&a->settings) ? NULL : "the settings could not be written");
	}
	if (!strcmp(word, "save"))
	{
		if (!a->has_machine)
			return sctext_answer("no profile is playing");
		const char *body = strchr(request, '\n');
		scgui_profile_t p;
		if (!body || !scgui_profile_parse(&p, a->mc.profile.path, body + 1, err, sizeof(err)))
			return sctext_answer(body ? err : "no profile");
		if (strcmp(p.model, a->mc.profile.model))
			return sctext_answer("a profile keeps its model: its battery SRAM is no other model's");
		if (err[0])
			return sctext_answer(err);
		/* the reset before each song and the instrument map are the playlist's to change: kept as they are */
		snprintf(p.reset, sizeof(p.reset), "%s", a->mc.profile.reset);
		snprintf(p.map, sizeof(p.map), "%s", a->mc.profile.map);
		p.no_sensing = a->mc.profile.no_sensing;
		p.usb = a->mc.profile.usb;
		/* the analog output stage is the panel's and the Hardware page's own control, taken at once */
		p.no_analog = a->mc.profile.no_analog;
		snprintf(p.analog_variant, sizeof(p.analog_variant), "%s", a->mc.profile.analog_variant);
		/* and the audio pairs' routes, the Audio page's */
		memcpy(p.route, a->mc.profile.route, sizeof(p.route));
		p.route_count = a->mc.profile.route_count;
		if (!scgui_profile_save(&p))
			return sctext_answer("the profile could not be written");
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "switch"))
	{
		char path[1024];
		scgui_profile_t p;
		if (!scgui_profile_file(arg, path, sizeof(path)) || !scgui_profile_load(&p, path, err, sizeof(err)))
			return sctext_answer(err[0] ? err : "no such profile");
		snprintf(a->pending, sizeof(a->pending), "switch %s", arg);
		keep_page(a, arg2);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "create"))
	{
		scgui_profile_t p = { 0 };
		if (!scgui_profile_name_ok(arg))
			return sctext_answer("a profile's name is letters, digits, '-', '_' and '.'");
		const scemu_model_info_t *info = scemu_model_info(arg2);
		if (!product_offers(info))
			return sctext_answer("no such model");
		snprintf(p.model, sizeof(p.model), "%s", info->name);
		if (!scgui_profile_file(arg, p.path, sizeof(p.path)) || exists(p.path))
			return sctext_answer("there is a profile of that name");
		snprintf(p.name, sizeof(p.name), "%s", arg);
		p.has_model = true;
		if (info->sockets.data_card && info->sockets.data_card_kind && !strncmp(info->sockets.data_card_kind, "M-", 2))
		{
			/* its DATA card in the player's cards folder, else beside the profile */
			char cards[900];
			if (scgui_cards_dir(cards, sizeof(cards)))
				snprintf(p.data_card, sizeof(p.data_card), "%s/%s.card", cards, arg);
			else
				snprintf(p.data_card, sizeof(p.data_card), "%s.card", arg);
		}
		p.fix_timer_relink = (scemu_model_info(p.model)->fixes & SCEMU_FIX_TIMER_RELINK) != 0;
		p.fix_xfer_masked = (scemu_model_info(p.model)->fixes & SCEMU_FIX_XFER_MASKED) != 0;
		p.fix_dt1_dp = (scemu_model_info(p.model)->fixes & SCEMU_FIX_DT1_DP) != 0;
		p.volume = -1;
		/* the knobs and the CD's gain where the input is taken as it comes, as a file without their keys has them */
		p.cd_gain = -1;
		for (int k = 0; k < SCGUI_LEVELS; k++)
			p.levels[k] = -1;
		p.usb = scemu_model_info(p.model)->usb;
		if (scmachine_sound_canvas(p.model))
			snprintf(p.reset, sizeof(p.reset), "gs");
		/* "create NAME MODEL FROM": the battery SRAM a copy of another profile's of the model, the one playing's
		 * kept first */
		char from[128] = "", source[1024] = "";
		sscanf(request, "%*s %*s %*s %127s", from);
		if (from[0])
		{
			char path[1024];
			scgui_profile_t q;
			if (!scgui_profile_file(from, path, sizeof(path)) || !scgui_profile_load(&q, path, err, sizeof(err)))
				return sctext_answer("no such profile to copy the memory of");
			if (strcmp(q.model, p.model))
				return sctext_answer("the memory copied is another model's");
			if (scmachine_ready(&a->mc) && !strcmp(path, a->mc.profile.path))
			{
				pthread_mutex_lock(&a->mc.lock);
				scmachine_save(&a->mc);
				pthread_mutex_unlock(&a->mc.lock);
			}
			scgui_profile_nvram(&q, source, sizeof(source));
			if (!exists(source))
				return sctext_answer("that profile's memory is not saved yet");
			p.nvram_mame = q.nvram_mame;
		}
		if (!scgui_profile_save(&p))
			return sctext_answer("the profile could not be written");
		if (source[0])
		{
			char nvram[1024];
			size_t size;
			void *data = scemu_file_load(source, &size);
			scgui_profile_nvram(&p, nvram, sizeof(nvram));
			const bool ok = data && scgui_write_file(nvram, data, size);
			free(data);
			if (!ok)
				return sctext_answer("the profile is made, but its memory was not copied");
		}
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "delete"))
	{
		char path[1024];
		if (!scgui_profile_name_ok(arg) || !scgui_profile_file(arg, path, sizeof(path)) || !exists(path))
			return sctext_answer("no such profile");
		if (a->has_machine && !strcmp(path, a->mc.profile.path))
			return sctext_answer("the profile playing is not deleted: choose another first");
		/* its battery SRAM goes with it, unless another profile keeps the same file */
		scgui_profile_t q;
		char nvram[1024] = "", names[16384];
		if (scgui_profile_load(&q, path, err, sizeof(err)))
			scgui_profile_nvram(&q, nvram, sizeof(nvram));
		scgui_profile_list(names, sizeof(names));
		for (char *name = strtok(names, "\n"); name && nvram[0]; name = strtok(NULL, "\n"))
		{
			char other[1024], file[1024];
			scgui_profile_t o;
			if (scgui_profile_file(name, other, sizeof(other)) && strcmp(other, path)
			    && scgui_profile_load_any(&o, other, err, sizeof(err)))
			{
				scgui_profile_nvram(&o, file, sizeof(file));
				if (!strcmp(file, nvram))
					nvram[0] = 0;
			}
		}
		if (remove(path))
			return sctext_answer("the profile could not be deleted");
		if (nvram[0] && exists(nvram) && remove(nvram))
			return sctext_answer("the profile is deleted, but not its memory file");
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "restart") || !strcmp(word, "reset"))
	{
		snprintf(a->pending, sizeof(a->pending), "%s", word);
		keep_page(a, arg);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "nvram"))
	{
		if (!scmachine_ready(&a->mc))
			return sctext_answer("the machine is not running");
		if (!a->mc.nvram[0])
			return sctext_answer("the profile keeps no battery SRAM (nvram)");
		pthread_mutex_lock(&a->mc.lock);
		scmachine_save(&a->mc);
		pthread_mutex_unlock(&a->mc.lock);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "route"))
	{
		const char *why = route_request(a, request);
		if (!why)
			snprintf(a->pending, sizeof(a->pending), "audio");
		return sctext_answer(why);
	}
	if (!strcmp(word, "buffer"))
	{
		const int ms = atoi(arg);
		if (ms < SCGUI_BUFFER_MIN || ms > SCGUI_BUFFER_MAX)
			return sctext_answer("not a buffer the sound card takes");
		a->settings.audio_buffer = ms;
		scgui_settings_save(&a->settings);
		snprintf(a->pending, sizeof(a->pending), "audio");
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "audio"))
	{
		a->settings.audio_device = atoi(arg);
		scgui_settings_save(&a->settings);
		snprintf(a->pending, sizeof(a->pending), "audio");
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "protect"))
	{
		if (!scmachine_ready(&a->mc) || !scemu_has_data_card(a->mc.m))
			return sctext_answer("no DATA card");
		const bool on = atoi(arg) != 0;
		pthread_mutex_lock(&a->mc.lock);
		scemu_set_data_card_protect(a->mc.m, on);
		pthread_mutex_unlock(&a->mc.lock);
		a->mc.profile.data_card_protect = on;
		return sctext_answer(scgui_profile_save(&a->mc.profile) ? NULL : "the profile could not be written");
	}
	return sctext_answer("no such request");
}

/* ---------------------------------------------------------------- the program */

/* The playlist's window: opened when the editor asks for it, and kept over machines started again, on the editor's
 * time; closed by the user, it goes until asked for again. */
static const char LIST_ENTRY[] =
	"import './native.js';\n"
	"import './dom.js';\n"
	"import './playlist.js';\n";

static void list_window(app_t *a, const editor_host_ops_t *ops, const char *options, const char *const *files)
{
	if (a->list_wanted)
	{
		a->list_wanted = false;
		char err[512];
		if (!a->list_window)
		{
			a->list_window = editor_window_create(ops, options, files, "Playlist", LIST_WIDTH, LIST_HEIGHT, 0, LIST_ENTRY, err, sizeof(err));
			if (!a->list_window)
				fprintf(stderr, "no playlist: %s\n", err);
		}
		if (a->list_window)
			editor_window_show(a->list_window);
	}
	if (!a->list_window)
		return;
	editor_window_advance(a->list_window, a->now);
	editor_window_pump(a->list_window, 0);
	if (editor_window_closed(a->list_window))
	{
		editor_window_destroy(a->list_window);
		a->list_window = NULL;
	}
}

static void usage(const char *argv0)
{
	char settings[1024], dir[1024];
	fprintf(stderr, "usage: %s [PROFILE] [--page MODE/PAGE] [--panel full|sb55|compact|crt|none] [--shot FILE.ppm [--after SECONDS]] [--shots DIR [--only MODE/PAGE,...]] [--size WxH]\n"
	                "       [--control DIR] [--eval LINE]... [--slow-boot] [--no-analog]\n"
	                "PROFILE is NAME for %s/NAME.conf, or a file; by default the one %s names.\n"
	                "--control DIR drives the window from DIR/cmd for tests, each command answered in DIR/out: press TEXT, find TEXT, wait idle|boot|text TEXT,\n"
	                "  shot NAME, click X Y, dbl X Y, wheel X Y DY, text STRING, key NAME, req REQUEST, quit (src/scgui/control.h); any other\n"
	                "  line is JavaScript run in the editor (app.help() lists what it can do), answered with its value, a promise waited for.\n"
	                "--eval LINE runs a line of JavaScript as a control line is run, after the window opens, one after the other, each\n"
	                "  answered on standard output (and before DIR/cmd's with --control).\n"
	                "--slow-boot lets the machine boot as it plays, from power on, rather than restoring its state or booting it ahead.\n"
	                "--no-analog leaves the analog output stages' models out whatever a profile says: the outputs are the D/A's words.\n"
	                "--size WxH draws a test window at that size (1600x1000 by default).\n"
	                "A profile's keys are in src/host/conf.h; the editor's MACHINE page changes it and makes others.\n",
	        argv0, scgui_profiles_dir(dir, sizeof(dir)) ? dir : "~/.config/scemu/profiles",
	        scgui_settings_path(settings, sizeof(settings)) ? settings : "~/.config/scemu/settings.conf");
}

static void stop(int signal)
{
	stopping = 1;
}

/* the editor's start options: a page, a list of pages to draw */
static void make_options(char *options, size_t size, const char *page, const char *only, const char *panel)
{
	snprintf(options, size, "{\"run\":\"1\"");
	if (panel)
		snprintf(options + strlen(options), size - strlen(options), ",\"panel\":\"%s\"", panel);
	if (page)
	{
		const char *slash = strchr(page, '/');
		const int mode_len = slash ? (int)(slash - page) : (int)strlen(page);
		snprintf(options + strlen(options), size - strlen(options), ",\"mode\":\"%.*s\"", mode_len, page);
		if (slash)
			snprintf(options + strlen(options), size - strlen(options), ",\"sub\":\"%s\"", slash + 1);
	}
	if (only)
		snprintf(options + strlen(options), size - strlen(options), ",\"only\":\"%s\"", only);
	snprintf(options + strlen(options), size - strlen(options), "}");
}

/* the window without a machine, the editor's model the one given: the editor on its ROM sets, saying why */
static void no_machine(app_t *a, const char *model, const char *why)
{
	a->has_machine = false;
	if (why)
		snprintf(a->problem, sizeof(a->problem), "%s", why);
	char name[sizeof(a->mc.profile.model)];
	snprintf(name, sizeof(name), "%s", model);
	memset(&a->mc.profile, 0, sizeof(a->mc.profile));
	snprintf(a->mc.profile.model, sizeof(a->mc.profile.model), "%s", name);
	a->mc.romdir[0] = a->mc.nvram[0] = a->mc.card[0] = 0;
	a->mc.board_count = 0;
	scemu_editor_config(name, NULL, 0, a->mc.run, sizeof(a->mc.run));
}

static bool load_profile(app_t *a, const char *profile, char *err, size_t err_size)
{
	char path[1024];
	if (!scgui_profile_file(profile, path, sizeof(path)))
	{
		snprintf(err, err_size, "no profile %s", profile);
		return false;
	}
	if (!scgui_profile_load(&a->mc.profile, path, err, err_size))
		return false;
	fputs(err, stderr);
	return true;
}

int main(int argc, char **argv)
{
	static app_t a;
	atomic_store(&a.speed, 1);
	const char *profile = NULL, *shot = NULL, *page = NULL, *shot_dir = NULL, *only = NULL;
	double after = 10;
	const char *panel = NULL, *control_dir = NULL;
	const char *evals[64];
	int eval_count = 0;
	int size_w = 1600, size_h = 1000;
	bool slow_boot = false, no_analog = false;
	for (int n = 1; n < argc; n++)
	{
		const bool more = n + 1 < argc;
		if (n == 1 && argv[n][0] != '-')
			profile = argv[n];
		else if (!strcmp(argv[n], "--shot") && more)
			shot = argv[++n];
		else if (!strcmp(argv[n], "--panel") && more)
			panel = argv[++n];
		else if (!strcmp(argv[n], "--after") && more)
			after = atof(argv[++n]);
		else if (!strcmp(argv[n], "--page") && more)
			page = argv[++n];
		else if (!strcmp(argv[n], "--shots") && more)
			shot_dir = argv[++n];
		else if (!strcmp(argv[n], "--only") && more)
			only = argv[++n];
		else if (!strcmp(argv[n], "--control") && more)
			control_dir = argv[++n];
		else if (!strcmp(argv[n], "--eval") && more && eval_count < 64)
			evals[eval_count++] = argv[++n];
		else if (!strcmp(argv[n], "--no-analog"))
			no_analog = true;
		else if (!strcmp(argv[n], "--slow-boot"))
			slow_boot = true;
		else if (!strcmp(argv[n], "--size") && more && sscanf(argv[n + 1], "%dx%d", &size_w, &size_h) == 2 && size_w > 0 && size_h > 0)
			n++;
		else
		{
			usage(argv[0]);
			return 2;
		}
	}
	char err[4096], options[4096];
	const bool tests = shot || shot_dir;
	scgui_settings_load(&a.settings, err, sizeof(err));
	roms_found_take(a.settings.rom_found);
	fputs(err, stderr);
	/* a test draws at the default size (or the one asked for) and view whatever the settings say */
	if (tests)
	{
		a.settings.width = size_w;
		a.settings.height = size_h;
		snprintf(a.settings.panel, sizeof(a.settings.panel), "compact");
		a.settings.editor = true;
	}
	if (!profile)
		profile = a.settings.profile[0] ? a.settings.profile : NULL;
	/* none named: the first there is, of this program's */
	static char names[16384];
	if (!profile && scgui_profile_list(names, sizeof(names)))
		for (char *name = strtok(names, "\n"); name && !profile; name = strtok(NULL, "\n"))
		{
			char path[1024], why[512];
			scgui_profile_t *q = (scgui_profile_t *)calloc(1, sizeof(*q));
			if (q && !(scgui_profile_file(name, path, sizeof(path)) && !scgui_profile_load(q, path, why, sizeof(why)) && q->foreign))
				profile = name;
			free(q);
		}
	if (tests && !profile)
	{
		fprintf(stderr, "no profile: name one, or write one and name it in the settings (profile = NAME)\n\n");
		usage(argv[0]);
		return 2;
	}
	a.library = sclib_create(NULL);
	a.contents = sccont_create();
	const scmachine_hooks_t hooks = { .user = &a, .midi_out = machine_out, .feed = song_feeding, .loaded = machine_loaded,
	                                  .power_off = machine_power_off, .audition = machine_audition };
	scmachine_init(&a.mc, &a.settings, &hooks);
	a.mc.slow_boot = slow_boot;
	a.mc.no_analog = no_analog;
	const bool loaded_profile = profile && load_profile(&a, profile, err, sizeof(err));
	/* the settings' ROM sets the first profile's own the first time, where the settings name none */
	bool any = a.settings.roms[0] != 0;
	for (int m = 0; m < SCGUI_MODELS; m++)
		any = any || a.settings.rom[m][0];
	if (loaded_profile && !any && a.mc.profile.roms[0] && !tests)
	{
		scgui_profile_place(&a.mc.profile, a.mc.profile.roms, a.settings.roms, sizeof(a.settings.roms));
		scgui_settings_save(&a.settings);
	}
	if (loaded_profile && scmachine_plan(&a.mc, err, sizeof(err)))
	{
		a.has_machine = true;
		set_volume(&a, volume_of(&a.mc.profile));
	}
	else if (tests)
	{
		fprintf(stderr, "%s\n", err);
		return 1;
	}
	else
	{
		if (profile)
			fprintf(stderr, "%s\n", err);
		no_machine(&a, loaded_profile ? a.mc.profile.model : "xv5080", profile ? err : "No profile yet.");
	}
	library_roots(&a);
	make_options(options, sizeof(options), page, only, panel);
	/* the playlist, which the editor asks after in the tests' windows too */
	a.convert = convert_open();
	const playlist_player_t player = { &a, player_load, player_start, player_pause, player_stop, player_unload,
	                                   player_seek, player_tempo, player_brush, player_brush_settings, player_record,
	                                   player_prepare };
	playlist_init(&a.list, &player);
	a.list.brush.interval = a.settings.sb55_interval;
	a.list.brush.auto_play = a.settings.sb55_auto_play;
	a.list.brush.auto_rewind = a.settings.sb55_auto_rewind;
	if (tests)
	{
		if (!scmachine_open(&a.mc, false, err, sizeof(err)))
		{
			fprintf(stderr, "%s\n", err);
			return 1;
		}
	{
		const int rc = snapshot(&a, a.mc.profile.model, a.mc.boards, a.mc.board_count, options, shot, after, a.settings.width, a.settings.height, shot_dir);
		sccont_destroy(a.contents);
		sclib_destroy(a.library);
		return rc;
	}
	}

	a.midi = midi_io_open(PRODUCT_NAME, 2);
	/* the devices tied last time, where they are still there */
	a.groups = 2;
	ties_again(&a, false);
	a.device_count = audio_list_all(a.devices, 64);
	signal(SIGINT, stop);
	signal(SIGTERM, stop);
	editor_window_t *w = NULL;
	const control_ops_t control_ops = { &a, op_machine, control_booted, control_quit, control_busy };
	control_t *control = control_dir || eval_count ? control_open(control_dir, &control_ops) : NULL;
	for (int n = 0; control && n < eval_count; n++)
		control_add(control, evals[n]);
	const editor_host_ops_t ops = { .midi_send = op_midi_send, .read = op_read, .log = op_log, .user = &a, .glass = op_glass, .machine = op_machine, .video = op_video, .board = op_board,
		                            .scripting = control_dir || eval_count };
	static const char *files[] = { "run/config.json", NULL, NULL, NULL };
	uint8_t buf[4096];
	bool reset = false;
	for (;;)
	{
		/* the profile played is the one started next time */
		const char *named = a.mc.profile.path;
		char dir[1024];
		const size_t dn = scgui_profiles_dir(dir, sizeof(dir)) ? strlen(dir) : 0;
		if (dn && !strncmp(named, dir, dn) && named[dn] == '/')
			named = a.mc.profile.name;
		if (a.has_machine && strcmp(a.settings.profile, named))
		{
			snprintf(a.settings.profile, sizeof(a.settings.profile), "%s", named);
			scgui_settings_save(&a.settings);
		}
		files[1] = a.mc.run;
		library_roots(&a);
		char title[200];
		if (a.has_machine)
			snprintf(title, sizeof(title), "%s - %s", a.mc.profile.name, scemu_model_title(a.mc.profile.model));
		else
			snprintf(title, sizeof(title), PRODUCT_GUI);
		/* the machine loaded and booted behind the window, which stands meanwhile: the editor shows how far it is */
		if (a.has_machine)
			scmachine_start(&a.mc, reset);
		else
		{
			atomic_store(&a.mc.phase, SCMACHINE_NONE);
			scmachine_progress(&a.mc, "%s", a.problem);
		}
		const bool ok = w ? editor_window_restart(w, options, files, title, err, sizeof(err))
		                  : (w = editor_window_create(&ops, options, files, title, a.settings.width, a.settings.height, 0, NULL, err, sizeof(err)))
		                    && editor_window_show(w);
		if (!ok)
		{
			fprintf(stderr, "no editor: %s\n", w ? err : err[0] ? err : "the window would not open");
			if (a.has_machine)
				scmachine_join(&a.mc);
			machine_close(&a);
			break;
		}
		a.pending[0] = 0;
		/* the editor's time: the clock's until the machine runs, then the machine's on from there; on from where the
		 * machine before left it, as the playlist's window and the list keep theirs over a start again */
		struct timespec t0, t;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		const double base = a.now;
		double ready_at = 0;
		bool loaded = !a.has_machine, sounding = false;
		while (!editor_window_closed(w) && !stopping)
		{
			clock_gettime(CLOCK_MONOTONIC, &t);
			const double wall = base + 1000.0 * (double)(t.tv_sec - t0.tv_sec) + (double)(t.tv_nsec - t0.tv_nsec) / 1e6;
			if (!loaded && atomic_load(&a.mc.phase) != SCMACHINE_LOADING)
			{
				scmachine_join(&a.mc);
				loaded = true;
				if (scmachine_ready(&a.mc))
				{
					/* where its ROM set was found, for the next start */
					static char found[sizeof(a.settings.rom_found)];
					roms_found_text(a.mc.profile.model, a.mc.romdir, found, sizeof(found));
					if (strcmp(found, a.settings.rom_found))
					{
						snprintf(a.settings.rom_found, sizeof(a.settings.rom_found), "%s", found);
						scgui_settings_save(&a.settings);
					}
					conversion_drop(&a);
					playlist_lost(&a.list, (uint64_t)a.now);
					if (sound_start(&a, err, sizeof(err)))
						sounding = true;
					else
					{
						fprintf(stderr, "no sound: %s\n", err);
						scmachine_progress(&a.mc, "No sound: %.1100s", err);
					}
					ready_at = wall;
					/* switched on with the profile changed and keys held: booted again with them, on the machine
					 * made anew */
					if (a.power_boot[0])
					{
						char on[sizeof(a.power_boot) + 16];
						snprintf(on, sizeof(on), "power 1\n%s", a.power_boot);
						free(scmachine_request(&a.mc, "power 0"));
						free(scmachine_request(&a.mc, on));
					}
				}
				a.power_boot[0] = 0;
			}
			size_t n;
			for (int port = 0; port < EDITOR_PORTS; port++)
				while ((n = scmachine_queue_take(&a.mc.from_machine[port], buf, sizeof(buf))))
					editor_window_receive(w, port, buf, n);
			for (int port = 0; port < EDITOR_PORTS; port++)
				while ((n = scmachine_queue_take(&a.mc.heard[port], buf, sizeof(buf))))
					editor_window_heard(w, port, buf, n);
			a.now = sounding ? ready_at + (double)atomic_load(&a.clock_us) / 1000.0 : wall;
			editor_window_advance(w, a.now);
			list_tick(&a);
			list_window(&a, &ops, options, files);
			editor_window_pump(w, 1.0 / 120);
			if (control)
				control_run(control, w, a.list_window);
			/* what the MACHINE page asks waits for the load */
			if (!loaded)
				continue;
			if (!strcmp(a.pending, "audio"))
			{
				/* another sound card: the machine plays on */
				a.pending[0] = 0;
				if (!sounding)
					continue;
				const uint64_t at = atomic_load(&a.frames), at_us = atomic_load(&a.clock_us);
				sound_stop(&a);
				sounding = false;
				if (!sound_start(&a, err, sizeof(err)))
				{
					fprintf(stderr, "no sound: %s\n", err);
					a.settings.audio_device = -1;
					if (!sound_start(&a, err, sizeof(err)))
						break;
				}
				sounding = true;
				atomic_store(&a.frames, at);
				atomic_store(&a.clock_us, at_us);
			}
			else if (a.pending[0])
				break;
		}
		if (!loaded)
			scmachine_join(&a.mc);
		if (sounding)
			sound_stop(&a);
		/* a restart (APPLY, or the power switch with the profile changed) takes the settings wanted with it */
		if (!strcmp(a.pending, "restart"))
			scmachine_apply_wanted(&a.mc);
		machine_close(&a);
		if (editor_window_closed(w) || stopping || !a.pending[0])
			break;
		/* started again: the same profile (read again, as the page may have changed it) or another, on MACHINE or
		 * LIBRARY where the editor asked (keep_page), else on the machine's mode; one that cannot be made leaves the one
		 * before, or no machine */
		char next[1200];
		snprintf(next, sizeof(next), "%s", !strncmp(a.pending, "switch ", 7) ? a.pending + 7 : a.has_machine ? a.mc.profile.path : "");
		reset = !strcmp(a.pending, "reset");
		const scgui_profile_t was = a.mc.profile;
		const bool had = a.has_machine;
		make_options(options, sizeof(options), a.pending_page[0] ? a.pending_page : NULL, NULL, NULL);
		a.pending_page[0] = 0;
		for (int port = 0; port < EDITOR_PORTS; port++)
			while (scmachine_queue_take(&a.mc.from_machine[port], buf, sizeof(buf)) || scmachine_queue_take(&a.mc.to_machine[port], buf, sizeof(buf))
			       || scmachine_queue_take(&a.mc.heard[port], buf, sizeof(buf)))
				;
		a.problem[0] = 0;
		/* a start with another medium, for this start alone */
		a.run_key[0] = 0;
		if (next[0] && a.next_run[0] && load_profile(&a, next, err, sizeof(err)))
		{
			a.run_file = a.mc.profile;
			if (!strcmp(a.next_run, "card"))
				snprintf(a.mc.profile.data_card, sizeof(a.mc.profile.data_card), "%s", a.next_run_path);
			else
			{
				snprintf(a.mc.profile.floppy, sizeof(a.mc.profile.floppy), "%s", a.next_run_path);
				a.mc.profile.system_disk[0] = 0;
			}
			snprintf(a.run_key, sizeof(a.run_key), "%s", a.next_run);
		}
		a.next_run[0] = 0;
		if (next[0] && (a.run_key[0] || load_profile(&a, next, err, sizeof(err))) && scmachine_plan(&a.mc, err, sizeof(err)))
		{
			a.has_machine = true;
			set_volume(&a, volume_of(&a.mc.profile));
		}
		else
		{
			char why[2048];
			snprintf(why, sizeof(why), "%s", next[0] ? err : "No profile yet.");
			fprintf(stderr, "%s\n", why);
			a.mc.profile = was;
			reset = false;
			if (!had || !scmachine_plan(&a.mc, err, sizeof(err)))
				no_machine(&a, a.mc.profile.model, why);
			else
				snprintf(a.problem, sizeof(a.problem), "%s", why);
		}
	}
	control_close(control);
	if (a.list_window)
		editor_window_destroy(a.list_window);
	if (w)
		editor_window_destroy(w);
	playlist_free(&a.list);
	convert_close(a.convert);
	free(a.takes);
	free(a.take_bytes);
	free(a.take);
	look_join(&a);
	sccont_destroy(a.contents);
	sclib_destroy(a.library);
	if (a.midi)
		midi_io_close(a.midi);
	return 0;
}
}

int main(int argc, char **argv)
{
	return scemu::scgui::main(argc, argv);
}
