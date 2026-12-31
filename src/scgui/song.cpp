/* A Standard MIDI File played into a machine, block by block on its clock.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scemu/scemu.h"
#include "scgui/song.h"

#define SECTOR 512   /* the SB-55 reads a track a sector at a time into a buffer of its own */

namespace scemu::scgui
{
using namespace scemu::smf;


const char *const song_reset_words[SONG_RESET_COUNT] = { "none", "gm", "gs", "gm2", "xg", "sc88-single", "sc88-double",
                                                        "sd-native" };
const char *const song_reset_names[SONG_RESET_COUNT] = {
	"Nothing", "GM System On", "GS Reset", "GM2 System On", "XG System On", "SC-88 Single Module mode",
	"SC-88 Double Module mode", "SD Native On"
};

song_reset_t song_reset_named(const char *word, song_reset_t otherwise)
{
	for (int n = 0; n < SONG_RESET_COUNT; n++)
		if (word && !strcmp(word, song_reset_words[n]))
			return (song_reset_t)n;
	return otherwise;
}

const uint8_t *song_reset_message(song_reset_t reset, size_t *size)
{
	static const uint8_t gm_on[] = { 0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7 };
	static const uint8_t gm2_on[] = { 0xf0, 0x7e, 0x7f, 0x09, 0x03, 0xf7 };
	static const uint8_t xg_on[] = { 0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7 };
	static const uint8_t gs_reset[] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7 };
	static const uint8_t mode_single[] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0x00, 0x7f, 0x00, 0x01, 0xf7 };
	static const uint8_t mode_double[] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0x00, 0x7f, 0x01, 0x00, 0xf7 };
	static const uint8_t sd_native[] = { 0xf0, 0x41, 0x10, 0x00, 0x48, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf7 };
	switch (reset)
	{
	case SONG_RESET_GM: *size = sizeof(gm_on); return gm_on;
	case SONG_RESET_GS: *size = sizeof(gs_reset); return gs_reset;
	case SONG_RESET_GM2: *size = sizeof(gm2_on); return gm2_on;
	case SONG_RESET_XG: *size = sizeof(xg_on); return xg_on;
	case SONG_RESET_SC88_SINGLE: *size = sizeof(mode_single); return mode_single;
	case SONG_RESET_SC88_DOUBLE: *size = sizeof(mode_double); return mode_double;
	case SONG_RESET_SD_NATIVE: *size = sizeof(sd_native); return sd_native;
	default: *size = 0; return NULL;
	}
}

/* the parts as a reset leaves them, the tenth channel the drum part */
static void parts_reset(song_t *s)
{
	for (int port = 0; port < SMF_PORTS; port++)
		s->drums[port] = 1u << 9;
}

/* what an exclusive message (its bytes after F0) has done to the parts: a reset, or a GS rhythm part assignment */
static void heard_exclusive(song_t *s, int port, const uint8_t *x, size_t n)
{
	if (n >= 4 && x[0] == 0x7e && x[2] == 0x09 && (x[3] == 0x01 || x[3] == 0x03))
	{
		s->gm_on = s->gm_on || x[3] == 0x01;
		parts_reset(s);
	}
	else if (n >= 7 && x[0] == 0x43 && (x[1] & 0xf0) == 0x10 && x[2] == 0x4c && !x[3] && !x[4] && x[5] == 0x7e)
		parts_reset(s);
	else if (n >= 8 && x[0] == 0x41 && x[2] == 0x42 && x[3] == 0x12)
	{
		if ((x[4] == 0x40 || x[4] == 0x00) && x[5] == 0x00 && x[6] == 0x7f)
			parts_reset(s);
		else if (x[4] == 0x40 && (x[5] & 0xf0) == 0x10 && x[6] == 0x15 && port < SMF_PORTS)
		{
			const int block = x[5] & 0x0f, ch = !block ? 9 : block <= 9 ? block - 1 : block;
			s->drums[port] = (uint16_t)((s->drums[port] & ~(1u << ch)) | (x[7] ? 1u << ch : 0));
		}
	}
}

static bool mapped(const song_t *s)
{
	return s->map == SONG_MAP_BANK_G && s->gm_on;
}

/* the bank select a program change goes after where the song is put on bank G */
static void bank_g(const song_t *s, int port, int ch, uint8_t *out)
{
	out[0] = (uint8_t)(0xb0 | ch);
	out[1] = 0x00;
	out[2] = port < SMF_PORTS && (s->drums[port] >> ch & 1) ? 0x3e : 0x38;
}

void song_init(song_t *s, uint32_t rate, int ports, song_sink_fn sink, void *user)
{
	memset(s, 0, sizeof(*s));
	s->sink = sink;
	s->user = user;
	s->rate = rate;
	s->ports = ports;
	s->reset = SONG_RESET_NONE;
	s->tail = 2.0;
	s->tempo = 1.0;
	parts_reset(s);
}

static void quiet(song_t *s);

/* started and not paused since: what it played may still sound, run out or not (a song can end with notes on) */
static bool sounding(const song_t *s)
{
	return s->loaded && s->started && !s->paused;
}

static void drop(song_t *s)
{
	if (s->loaded)
		smf_free(&s->smf);
	free(s->track_sectors);
	s->track_sectors = NULL;
	free(s->sysex);
	s->sysex = NULL;
	s->loaded = s->playing = s->paused = s->started = s->chase_pending = s->reset_due = false;
	s->pos = s->end = s->lead = 0;
	s->frac = 0;
	s->next = 0;
	s->reads = 0;
	s->title_length = 0;
	s->path[0] = 0;
	s->lead_left = 0;
	s->sysex_sent = 0;
}

void song_unload(song_t *s)
{
	if (sounding(s))
		quiet(s);
	drop(s);
}

void song_free(song_t *s)
{
	drop(s);
}

/* to every port group, in the block `offset` frames on */
static void send_all(song_t *s, const uint8_t *msg, size_t size, uint32_t offset)
{
	for (int port = 0; port < s->ports; port++)
		s->sink(s->user, port, msg, size, offset);
}

/* every note and every sound off on every part, and an eighth of a second for the machine to act on it */
static void quiet(song_t *s)
{
	for (int port = 0; port < s->ports; port++)
		for (int ch = 0; ch < 16; ch++)
		{
			const uint8_t off[6] = { (uint8_t)(0xb0 | ch), 0x7b, 0x00, (uint8_t)(0xb0 | ch), 0x78, 0x00 };
			s->sink(s->user, port, off, sizeof(off), 0);
		}
	s->quiet = s->rate / 8;
	s->sysex_sent = 0;
}

void song_take(song_t *s, smf_t *smf, const char *path)
{
	song_unload(s);
	s->smf = *smf;
	memset(smf, 0, sizeof(*smf));
	s->loaded = true;
	s->track_sectors = (uint32_t *)calloc(s->smf.tracks ? s->smf.tracks : 1, sizeof(uint32_t));
	size_t longest = 1;
	for (size_t n = 0; n < s->smf.count; n++)
		if (s->smf.events[n].status[0] == 0xf0 && s->smf.events[n].bytes && s->smf.events[n].length > longest)
			longest = s->smf.events[n].length;
	s->sysex = (uint8_t *)malloc(longest);
	size_t size;
	s->lead = song_reset_message(s->reset, &size) ? s->rate / 4 : 0;
	s->end = (uint64_t)s->smf.last_frame + s->lead + (uint64_t)(s->tail * s->rate);
	s->title_length = (uint8_t)smf_display_title(&s->smf, path, s->title, sizeof(s->title));
	snprintf(s->path, sizeof(s->path), "%s", path);
}

/* The title as the Sound Canvas display message, the name's own bytes, neither padded nor cut short of 32. */
static void send_title(song_t *s, uint32_t offset)
{
	if (!s->loaded || !s->title_length)
		return;
	uint8_t msg[8 + 32 + 2] = { 0xf0, 0x41, 0x10, 0x45, 0x12, 0x10, 0x00, 0x00 };
	unsigned sum = 0x10;
	for (unsigned n = 0; n < s->title_length; n++)
	{
		msg[8 + n] = (uint8_t)s->title[n];
		sum += msg[8 + n];
	}
	msg[8 + s->title_length] = (uint8_t)((128 - sum % 128) % 128);
	msg[9 + s->title_length] = 0xf7;
	send_all(s, msg, 10u + s->title_length, offset);
}

void song_send_title(song_t *s)
{
	send_title(s, 0);
}

/* the first event at or after a position on the song's clock */
static size_t event_at(const song_t *s, uint64_t pos)
{
	size_t lo = 0, hi = s->smf.count;
	while (lo < hi)
	{
		const size_t mid = lo + (hi - lo) / 2;
		if ((uint64_t)s->smf.events[mid].frame + s->lead < pos)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

/* the port an event goes to, -1 for one that goes nowhere */
static int event_port(const song_t *s, const smf_event_t *e)
{
	if (e->tempo_change || (e->port != SMF_PORT_UNSET && e->port >= s->ports))
		return -1;
	return e->port == SMF_PORT_UNSET ? 0 : e->port;
}

/* false when the machine could not hold the event yet */
static bool emit_event(song_t *s, const smf_event_t *e, uint32_t offset)
{
	const int port = event_port(s, e);
	if (port < 0)
		return true;
	if (s->ready && !s->ready(s->user, port, offset))
		return false;
	if (e->status[0] == 0xf0 && e->bytes)
	{
		if (!s->sysex)
			return true;
		s->sysex[0] = 0xf0;
		memcpy(s->sysex + 1, e->bytes, e->length - 1u);
		while (s->sysex_sent < e->length)
		{
			const size_t rest = e->length - s->sysex_sent, n = rest < SCEMU_MIDI_WRITE_MAX ? rest : SCEMU_MIDI_WRITE_MAX;
			if (!s->sink(s->user, port, s->sysex + s->sysex_sent, n, offset))
				return false;
			s->sysex_sent += n;
		}
		s->sysex_sent = 0;
		heard_exclusive(s, port, e->bytes, e->length - 1u);
		return true;
	}
	if (e->bytes)
		return s->sink(s->user, port, e->bytes, e->length, offset);
	const int kind = e->status[0] & 0xf0, ch = e->status[0] & 0x0f;
	if (mapped(s) && kind == 0xb0 && (!e->status[1] || e->status[1] == 32))
		return true;
	if (mapped(s) && kind == 0xc0)
	{
		uint8_t msg[5];
		bank_g(s, port, ch, msg);
		msg[3] = e->status[0];
		msg[4] = e->status[1];
		return s->sink(s->user, port, msg, sizeof(msg), offset);
	}
	return s->sink(s->user, port, e->status, e->length, offset);
}

void song_start(song_t *s, uint64_t frame)
{
	if (!s->loaded)
		return;
	if (sounding(s))
		quiet(s);
	const uint64_t end = (uint64_t)s->smf.last_frame + s->lead;
	s->pos = frame < end ? frame : end;
	s->frac = 0;
	s->next = event_at(s, s->pos);
	s->chase_pending = s->pos > s->lead;
	s->chase_at = 0;
	s->chase_sent = 0;
	s->playing = s->started = true;
	s->paused = false;
	s->reset_due = true;
	s->gm_on = false;
	parts_reset(s);
}

void song_pause(song_t *s, bool paused)
{
	if (paused && s->playing && !s->paused)
		quiet(s);
	s->paused = paused;
}

void song_stop(song_t *s)
{
	/* playing or run out: a song that ends without its note offs is still sounding */
	if (s->loaded && !s->paused)
		quiet(s);
	s->playing = s->paused = s->reset_due = false;
}

static bool ended(const song_t *s)
{
	return s->loaded && s->pos >= (uint64_t)s->smf.last_frame + s->lead;
}

void song_seek_bar(song_t *s, uint32_t bar)
{
	if (!s->loaded)
		return;
	const uint64_t last = smf_bar_at_tick(&s->smf, s->smf.last_tick);
	const uint64_t tick = bar > last ? s->smf.last_tick : smf_tick_of_bar(&s->smf, bar);
	const uint64_t frame = smf_frame_at_tick(&s->smf, tick, s->rate) + s->lead;
	/* past the last event the run is over: a seek there is a rewind for the next start, and the tail rings on rather
	 * than the song playing again from the bar */
	if (s->playing && ended(s))
		s->playing = false;
	if (s->playing && !s->paused)
		quiet(s);
	s->pos = frame;
	s->frac = 0;
	s->next = event_at(s, s->pos);
	s->chase_pending = true;
	s->chase_at = 0;
	s->chase_sent = 0;
}

void song_set_tempo(song_t *s, double factor)
{
	s->tempo = factor < 0.01 ? 0.01 : factor > 20 ? 20 : factor;
}

void song_set_rate(song_t *s, uint32_t rate)
{
	if (!rate || rate == s->rate)
		return;
	const uint32_t was = s->rate;
	s->rate = rate;
	s->pos = (s->pos * rate + was / 2) / was;
	s->quiet = (uint32_t)(((uint64_t)s->quiet * rate + was / 2) / was);
	if (!s->loaded)
		return;
	smf_set_rate(&s->smf, rate);
	s->lead = s->lead ? rate / 4 : 0;
	s->end = (uint64_t)s->smf.last_frame + s->lead + (uint64_t)(s->tail * rate);
}

/* What the song has set before the position, sent at once, so a song joined part way through sounds as it would from
 * the start: every system exclusive in order, then per channel the bank and program, each controller's last value,
 * the last registered or non-registered parameter with its data, the pitch bend and the channel pressure.  Notes are
 * left out, as the Sound Brush's MIDI Update leaves them out.  What the machine cannot hold yet waits for the next
 * block: false until all of it has gone. */
typedef struct chased
{
	int16_t cc[SMF_PORTS][16][128];
	int16_t prog[SMF_PORTS][16], bend[SMF_PORTS][16], press[SMF_PORTS][16];
	int16_t param[SMF_PORTS][16][2], data[SMF_PORTS][16][2];
	int8_t param_kind[SMF_PORTS][16];   /* 0 none, 1 RPN, 2 NRPN, the last selected */
} chased_t;

static void collect(const song_t *s, chased_t *c)
{
	memset(c, 0xff, sizeof(*c));
	memset(c->param_kind, 0, sizeof(c->param_kind));
	for (size_t n = 0; n < s->next; n++)
	{
		const smf_event_t *e = &s->smf.events[n];
		const int port = event_port(s, e);
		if (port < 0 || e->bytes)
			continue;
		const int kind = e->status[0] & 0xf0, ch = e->status[0] & 0x0f;
		if (kind == 0xb0)
		{
			const int number = e->status[1], value = e->status[2];
			if (number == 101 || number == 100 || number == 99 || number == 98)
			{
				const int rpn = number >= 100 ? 1 : 2;
				if (c->param_kind[port][ch] != rpn)
				{
					c->param[port][ch][0] = c->param[port][ch][1] = -1;
					c->data[port][ch][0] = c->data[port][ch][1] = -1;
				}
				c->param_kind[port][ch] = (int8_t)rpn;
				c->param[port][ch][number & 1] = (int16_t)value;   /* 101 and 99 are the MSB */
				c->data[port][ch][0] = c->data[port][ch][1] = -1;
			}
			else if (number == 6 || number == 38)
				c->data[port][ch][number == 6 ? 0 : 1] = (int16_t)value;
			else
				c->cc[port][ch][number] = (int16_t)value;
		}
		else if (kind == 0xc0)
			c->prog[port][ch] = e->status[1];
		else if (kind == 0xe0)
			c->bend[port][ch] = (int16_t)(e->status[1] | (e->status[2] << 7));
		else if (kind == 0xd0)
			c->press[port][ch] = e->status[1];
	}
}

/* a port's channel state as its messages, at most per channel the two banks and the program, 126 controllers, a
 * parameter's four, the bend and the pressure */
#define STATE_BYTES (16 * (3 + 3 + 2 + 126 * 3 + 4 * 3 + 3 + 2))

static void put_state(uint8_t *out, size_t *size, const uint8_t *msg, size_t length)
{
	memcpy(out + *size, msg, length);
	*size += length;
}

static size_t state_of(const song_t *s, const chased_t *c, int port, uint8_t *out)
{
	size_t size = 0;
	for (int ch = 0; ch < 16; ch++)
	{
		uint8_t msg[3] = { (uint8_t)(0xb0 | ch), 0, 0 };
		for (int bank = 0; bank < 2 && !mapped(s); bank++)
			if (c->cc[port][ch][bank ? 32 : 0] >= 0)
			{
				msg[1] = bank ? 32 : 0;
				msg[2] = (uint8_t)c->cc[port][ch][msg[1]];
				put_state(out, &size, msg, 3);
			}
		if (c->prog[port][ch] >= 0)
		{
			if (mapped(s))
			{
				bank_g(s, port, ch, msg);
				put_state(out, &size, msg, 3);
			}
			const uint8_t pc[2] = { (uint8_t)(0xc0 | ch), (uint8_t)c->prog[port][ch] };
			put_state(out, &size, pc, 2);
		}
		for (int number = 1; number < 128; number++)
			if (number != 32 && c->cc[port][ch][number] >= 0)
			{
				msg[1] = (uint8_t)number;
				msg[2] = (uint8_t)c->cc[port][ch][number];
				put_state(out, &size, msg, 3);
			}
		if (c->param_kind[port][ch] && (c->data[port][ch][0] >= 0 || c->data[port][ch][1] >= 0))
		{
			const uint8_t msb = c->param_kind[port][ch] == 1 ? 101 : 99;
			for (int half = 0; half < 2; half++)
				if (c->param[port][ch][half] >= 0)
				{
					msg[1] = (uint8_t)(msb - half);
					msg[2] = (uint8_t)c->param[port][ch][half];
					put_state(out, &size, msg, 3);
				}
			for (int half = 0; half < 2; half++)
				if (c->data[port][ch][half] >= 0)
				{
					msg[1] = half ? 38 : 6;
					msg[2] = (uint8_t)c->data[port][ch][half];
					put_state(out, &size, msg, 3);
				}
		}
		if (c->bend[port][ch] >= 0)
		{
			const uint8_t pb[3] = { (uint8_t)(0xe0 | ch), (uint8_t)(c->bend[port][ch] & 0x7f), (uint8_t)(c->bend[port][ch] >> 7) };
			put_state(out, &size, pb, 3);
		}
		if (c->press[port][ch] >= 0)
		{
			const uint8_t cp[2] = { (uint8_t)(0xd0 | ch), (uint8_t)c->press[port][ch] };
			put_state(out, &size, cp, 2);
		}
	}
	return size;
}

static bool chase(song_t *s, uint32_t offset)
{
	for (; s->chase_at < s->next; s->chase_at++)
	{
		const smf_event_t *e = &s->smf.events[s->chase_at];
		if (!e->bytes)
			continue;
		if (!emit_event(s, e, offset))
			return false;
	}
	static chased_t c;
	static uint8_t state[STATE_BYTES];
	collect(s, &c);
	for (int port = 0; port < s->ports && port < SMF_PORTS; port++)
	{
		if (s->chase_sent & (1u << port))
			continue;
		const size_t size = state_of(s, &c, port, state);
		if (size && !s->sink(s->user, port, state, size, offset))
			return false;
		s->chase_sent |= (uint8_t)(1u << port);
	}
	s->chase_pending = false;
	return true;
}

/* the events up to `until` on the song's clock, `base` frames into the block; the tempo factor stretches their place.
 * Where one will not fit the clock stands at it: the position the clock reached. */
static uint64_t feed_events(song_t *s, uint64_t until, uint32_t base)
{
	while (s->next < s->smf.count && s->smf.events[s->next].frame + s->lead < until)
	{
		const smf_event_t *e = &s->smf.events[s->next];
		const uint64_t at = e->frame + s->lead;
		if (s->track_sectors && e->track < s->smf.tracks)
		{
			uint32_t *had = &s->track_sectors[e->track];
			const uint32_t need = e->offset ? (e->offset - 1) / SECTOR + 1 : 1;
			if (!*had)
				*had = 1;
			if (need > *had)
			{
				s->reads += need - *had;
				*had = need;
			}
		}
		const double ahead = at > s->pos ? (double)(at - s->pos) / s->tempo : 0;
		if (!emit_event(s, e, base + (uint32_t)ahead))
			return at > s->pos ? at : s->pos;
		s->next++;
	}
	return until;
}

void song_feed(song_t *s, size_t frames)
{
	uint32_t base = 0;
	if (s->quiet)
	{
		const uint32_t q = s->quiet < frames ? s->quiet : (uint32_t)frames;
		s->quiet -= q;
		base = q;
		if (s->quiet)
			return;
	}
	if (!s->playing || s->paused || base >= frames)
		return;
	if (s->reset_due)
	{
		size_t size;
		const uint8_t *msg = song_reset_message(s->reset, &size);
		if (msg)
		{
			send_all(s, msg, size, base);
			heard_exclusive(s, 0, msg + 1, size - 1);
		}
		/* the reset cleared the display the title had written */
		if (s->titles && msg)
			send_title(s, base);
		s->reset_due = false;
	}
	if (s->chase_pending && !chase(s, base))
		return;
	const double advance = (double)(frames - base) * s->tempo + s->frac;
	const uint64_t whole = (uint64_t)advance;
	s->frac = advance - (double)whole;
	const uint64_t reached = feed_events(s, s->pos + whole, base);
	if (reached != s->pos + whole)
		s->frac = 0;
	s->pos = reached;
	if (s->pos >= s->end)
		s->playing = false;
}

void song_state(const song_t *s, song_state_t *out)
{
	memset(out, 0, sizeof(*out));
	out->loaded = s->loaded;
	out->playing = s->playing;
	out->paused = s->paused;
	out->ended = s->started && ended(s);
	out->finished = s->loaded && s->started && !s->playing && s->pos >= s->end;
	out->position = s->rate ? (double)s->pos / s->rate : 0;
	out->length = s->loaded && s->rate ? (double)s->end / s->rate : 0;
	out->frame = s->pos;
	out->reads = s->reads;
	if (s->loaded)
	{
		const uint64_t tick = smf_tick_at_frame(&s->smf, s->pos > s->lead ? s->pos - s->lead : 0, s->rate);
		out->bar = smf_bar_at_tick(&s->smf, tick);
		out->bars = smf_bar_at_tick(&s->smf, s->smf.last_tick);
		out->tempo = 6e7 / smf_tempo_at_tick(&s->smf, tick);
	}
}
}
