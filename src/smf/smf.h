/* Standard MIDI File reader.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SMF_SMF_H
#define SMF_SMF_H

#include <stddef.h>
#include <stdint.h>

namespace scemu::smf
{

typedef struct smf_event
{
	uint64_t tick;
	uint32_t order;
	uint32_t frame;
	uint16_t length;
	uint8_t tempo_change;
	uint8_t port;
	uint16_t track;           /* the track it came from, from 0 */
	uint32_t offset;          /* the byte offset in that track just past it: what a reader has consumed */
	const uint8_t *bytes;
	uint8_t status[3];
	uint32_t tempo;
} smf_event_t;

/* a time signature: from this tick on, bars are `beats` of a `1 << beat_log2`th note */
typedef struct smf_meter
{
	uint64_t tick;
	uint8_t beats, beat_log2;
} smf_meter_t;

/* the tempo map resolved: from this tick, at this many seconds, `tempo` microseconds a quarter note */
typedef struct smf_tempo
{
	uint64_t tick;
	double seconds;
	uint32_t tempo;
} smf_tempo_t;

typedef struct smf
{
	uint8_t *data;
	smf_event_t *events;
	size_t count, capacity;
	uint16_t division;
	uint32_t last_frame;
	uint64_t last_tick;       /* the end of the track, or of the last one in a type 1 file */
	char name[128];
	/* the sequence name as the file spells it, for a display that takes bytes: the first
	 * track's name at its first tick, neither decoded nor padded, cut at 32 bytes */
	char raw_name[32];
	uint8_t raw_name_length;  /* 0 when the file names no sequence */
	uint8_t ports;
	uint16_t tracks;          /* the tracks the file holds */
	smf_meter_t *meters;
	size_t meter_count;
	smf_tempo_t *tempos;
	size_t tempo_count;
	/* the first loopStart and loopEnd markers, by the ticks they were at in the file */
	uint8_t has_loop_start, has_loop_end;
	uint64_t loop_start, loop_end;
} smf_t;

/* the SC-8850 takes four port groups over USB; every other machine two */
#define SMF_PORTS 4
#define SMF_PORT_UNSET 0xff

/* the most events a loop's passes may add to a song */
#define SMF_UNROLLED_MAX (1u << 22)

/* A file's whole bytes, the caller's to free, with their count in *size; NULL where it cannot be read. */
uint8_t *smf_read_file(const char *path, size_t *size);
/* The file in `data` read for a sample rate, `data` taken over (freed here when it is no Standard MIDI File).  A loop
 * between the markers loopStart and loopEnd (or the end, with no loopEnd) plays `loops` times, its passes laid end to
 * end, and the song after it; 1 or less plays the file as it stands.  Returns 0 for no Standard MIDI File. */
int smf_parse(smf_t *s, uint8_t *data, size_t size, uint32_t rate, int loops);
/* the file at a path, its markers' loop played once */
int smf_load(smf_t *s, const char *path, uint32_t rate);
/* every event's frame again, for another sample rate */
void smf_set_rate(smf_t *s, uint32_t rate);
void smf_free(smf_t *s);

/* The song's title for a display that takes ASCII, at most `size` characters: the sequence name
 * the file spells, when it spells one and the display can show every character of it, else the
 * file's own name without its directory or its extension, a question mark for each character it
 * cannot show.  Returns the length written. */
size_t smf_display_title(const smf_t *s, const char *path, char *out, size_t size);

/* Bars are counted from 1 at the start, from the time signatures (4/4 before the first, and
 * when there are none); a tick is in the bar it falls in, so the end of a song of four whole
 * bars is in bar 5.  smf_tick_of_bar gives the first tick of a bar. */
uint32_t smf_bar_at_tick(const smf_t *s, uint64_t tick);
uint64_t smf_tick_of_bar(const smf_t *s, uint32_t bar);
/* the sample clock (at the rate the file was loaded for) against the tempo map */
uint64_t smf_frame_at_tick(const smf_t *s, uint64_t tick, uint32_t rate);
uint64_t smf_tick_at_frame(const smf_t *s, uint64_t frame, uint32_t rate);
/* microseconds a quarter note in force at a tick (500000 before any tempo event) */
uint32_t smf_tempo_at_tick(const smf_t *s, uint64_t tick);

/* A take: what a MIDI input delivered, stamped on the sample clock from the start of the
 * recording.  A chunk holds whole messages, possibly several, with running status and real-time
 * bytes as the wire had them. */
typedef struct smf_take
{
	uint64_t frame;
	uint8_t port;
	uint16_t length;
	uint32_t at;              /* into the bytes the takes share */
} smf_take_t;

/* The takes, in time order, as a type 1 file at `tempo` beats a minute in 4/4 and 480 ticks a
 * quarter: a conductor track, then a track per port that took anything, each opened with its
 * port event; `frames` is the recording's length, where every track ends, after a note off for
 * every note still held there and a pedal up for every sustain still down.  Returns the file's
 * bytes, the caller's to free, with their count in *size; NULL with no message in the takes. */
uint8_t *smf_write_takes(const smf_take_t *takes, size_t count, const uint8_t *bytes, uint64_t frames, uint32_t rate,
                         int tempo, size_t *size);

}

#endif
