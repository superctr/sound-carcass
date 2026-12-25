/* An image's contents listed for the media library's contents pane.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <math.h>
#include <pthread.h>
#include "host/atomic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/auxmix.h"
#include "host/contents.h"
#include "host/library.h"
#include "synthfs/synthfs.h"

namespace scemu::host
{

enum { NONE, READING, READY, FAILED };

/* the longest a sample is played from its start */
#define PLAY_SECONDS 60
/* a sample's level against the machine's */
#define PLAY_GAIN AUXMIX_GAIN(181)

struct sccont
{
	pthread_mutex_t lock;
	pthread_cond_t wake;
	pthread_t thread;
	bool started, stop;
	char path[1024];
	uint32_t asked, done;   /* the readings asked for and the last one finished */
	int state;
	uint32_t serial;
	char error[300], format[48], label[64];
	char *entries;          /* the entries' JSON array */
	size_t count;
	/* a sample played: the one asked for, decoded by the thread into a clip the audio thread's player takes */
	uint32_t play_asked, play_done, heard;
	long play_index;        /* -1: stop */
	auxmix_player_t player;
};

/* a node's type as the pane's entries name it */
static const char *kind_word(syfs_key type)
{
	const char *name = type == SYFS_TYPE_DIRECTORY ? "folder" : type == SYFS_TYPE_RHYTHM_SET ? "rhythm" : syfs_name(type);
	return name ? name : "other";
}

static int64_t prop(syfs_image *fs, syfs_node n, syfs_key key, int64_t none)
{
	int64_t v = none;
	syfs_get_int(fs, n, key, &v);
	return v;
}

/* every node of the image in its order, an entry each by its place there; malloc'd */
static syfs_node *nodes_of(syfs_image *fs, size_t *count)
{
	const size_t n = syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, NULL, 0);
	syfs_node *nodes = (syfs_node *)malloc((n ? n : 1) * sizeof(*nodes));
	*count = nodes ? syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, nodes, n) : 0;
	if (*count > n)
		*count = n;
	return nodes;
}

/* a node's entry, -1 none: the nodes are in rising order */
static long index_of(const syfs_node *nodes, size_t count, syfs_node n)
{
	size_t lo = 0, hi = count;
	while (lo < hi)
	{
		const size_t mid = lo + (hi - lo) / 2;
		if (nodes[mid] < n)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo < count && nodes[lo] == n ? (long)lo : -1L;
}

/* a node's wave as its properties tell it */
typedef struct wave
{
	uint32_t rate, channels;
	int key, loop;          /* loop: 0 none, 1 forward, 2 alternate */
	uint64_t frames, start, end, loop_start, loop_end;
} wave_t;

static bool wave_of(syfs_image *fs, syfs_node n, wave_t *w)
{
	int64_t rate;
	if (!syfs_get_int(fs, n, SYFS_PROP_RATE, &rate))
		return false;
	const syfs_key loop = (syfs_key)prop(fs, n, SYFS_PROP_LOOP, SYFS_NONE);
	w->rate = (uint32_t)rate;
	w->channels = (uint32_t)prop(fs, n, SYFS_PROP_CHANNELS, 1);
	w->key = (int)prop(fs, n, SYFS_PROP_KEY, -1);
	w->loop = loop == SYFS_LOOP_ALTERNATE ? 2 : loop == SYFS_LOOP_FORWARD ? 1 : 0;
	w->frames = (uint64_t)prop(fs, n, SYFS_PROP_FRAMES, 0);
	w->start = (uint64_t)prop(fs, n, SYFS_PROP_START, 0);
	w->end = (uint64_t)prop(fs, n, SYFS_PROP_END, 0);
	w->loop_start = (uint64_t)prop(fs, n, SYFS_PROP_LOOP_START, 0);
	w->loop_end = (uint64_t)prop(fs, n, SYFS_PROP_LOOP_END, 0);
	return true;
}

/* the open image's entries as a JSON array */
static char *list(syfs_image *fs, size_t *count)
{
	sctext_t t = { 0 };
	size_t n;
	syfs_node *nodes = nodes_of(fs, &n);
	sctext_put(&t, "[");
	for (size_t i = 0; i < n; i++)
	{
		syfs_info e;
		if (!syfs_node_info(fs, nodes[i], &e))
			memset(&e, 0, sizeof(e)), e.name = "";
		sctext_put(&t, "%s{\"k\":\"%s\",\"p\":%ld,\"n\":", i ? "," : "", kind_word(e.type), index_of(nodes, n, e.parent));
		sctext_str(&t, e.name);
		char tag[16];
		if (syfs_get_str(fs, nodes[i], SYFS_PROP_TAG, tag, sizeof(tag)) && tag[0])
		{
			sctext_put(&t, ",\"t\":");
			sctext_str(&t, tag);
		}
		if (e.size)
			sctext_put(&t, ",\"b\":%llu", (unsigned long long)e.size);
		/* what it can be written out as: "raw" its own file, "wav" its wave */
		char exports[64] = "";
		if (syfs_get_str(fs, nodes[i], SYFS_PROP_EXPORTS, exports, sizeof(exports)) && exports[0])
		{
			sctext_put(&t, ",\"x\":");
			sctext_str(&t, exports);
		}
		wave_t s;
		/* a disc's track by its number, for the drive to play */
		if (e.type == SYFS_TYPE_TRACK)
			sctext_put(&t, ",\"track\":%u", e.number + 1);
		if ((e.type == SYFS_TYPE_SAMPLE || e.type == SYFS_TYPE_TONE || e.type == SYFS_TYPE_WAVE || e.type == SYFS_TYPE_FILE
		     || e.type == SYFS_TYPE_TRACK) && wave_of(fs, nodes[i], &s))
			sctext_put(&t, ",\"r\":%u,\"f\":%llu,\"key\":%d,\"loop\":%d", s.rate, (unsigned long long)(s.end > s.start ? s.end - s.start : s.frames),
			           s.key, s.loop);
		/* what it sounds at middle C, where it is not a wave itself */
		const long at = e.type == SYFS_TYPE_PATCH || e.type == SYFS_TYPE_PARTIAL || e.type == SYFS_TYPE_PROGRAM
		                ? index_of(nodes, n, syfs_at_key(fs, nodes[i], 60)) : -1L;
		if (at >= 0)
			sctext_put(&t, ",\"at\":%ld", at);
		syfs_node few[64], *used = few;
		size_t uses = syfs_list(fs, nodes[i], SYFS_REL_USES, few, 64);
		if (uses > 64 && (used = (syfs_node *)malloc(uses * sizeof(*used))))
			uses = syfs_list(fs, nodes[i], SYFS_REL_USES, used, uses);
		else if (uses > 64)
			uses = 0;
		bool any = false;
		for (size_t u = 0; u < uses; u++)
		{
			const long at_u = index_of(nodes, n, used[u]);
			if (at_u < 0)
				continue;
			sctext_put(&t, "%s%ld", any ? "," : ",\"u\":[", at_u);
			any = true;
		}
		if (any)
			sctext_put(&t, "]");
		if (used != few)
			free(used);
		sctext_put(&t, "}");
	}
	sctext_put(&t, "]");
	free(nodes);
	*count = n;
	return t.s;
}

/* entry i's wave from its start, for as long as is played, and its loop where that is whole within it */
static bool decode(syfs_image *fs, size_t i, auxmix_clip_t *k)
{
	wave_t s;
	syfs_info e;
	size_t count;
	memset(k, 0, sizeof(*k));
	syfs_node *nodes = nodes_of(fs, &count);
	syfs_node n = nodes && i < count ? nodes[i] : SYFS_NO_NODE;
	free(nodes);
	if (!syfs_node_info(fs, n, &e))
		return false;
	/* a patch, a partial or a program is the sample it sounds at middle C, and a board's wave its split there */
	const syfs_key kind = e.type;
	const bool at_c = kind == SYFS_TYPE_PATCH || kind == SYFS_TYPE_PARTIAL || kind == SYFS_TYPE_PROGRAM;
	if (at_c && (n = syfs_at_key(fs, n, 60)) == SYFS_NO_NODE)
		return false;
	if (!wave_of(fs, n, &s) || !s.rate)
		return false;
	const uint64_t end = s.end > s.start ? s.end : s.frames;
	uint64_t frames = end > s.start ? end - s.start : 0;
	if (frames > (uint64_t)s.rate * PLAY_SECONDS)
		frames = (uint64_t)s.rate * PLAY_SECONDS;
	k->channels = s.channels > 0 ? (int)s.channels : 1;
	k->rate = s.rate;
	/* heard at middle C, as the key would play it */
	if ((at_c || kind == SYFS_TYPE_WAVE) && s.key >= 0)
		k->rate = (uint32_t)(s.rate * pow(2.0, (60 - s.key) / 12.0) + 0.5);
	k->pcm = frames ? (int16_t *)malloc(frames * (size_t)k->channels * sizeof(int16_t)) : NULL;
	if (!k->pcm)
		return false;
	const size_t frame = (size_t)k->channels * sizeof(int16_t);
	k->frames = (uint32_t)(syfs_read(fs, n, SYFS_AS_S16, s.start * frame, k->pcm, (size_t)frames * frame) / frame);
	if (s.loop && s.loop_start >= s.start && s.loop_end > s.loop_start + 1 && s.loop_end - s.start <= k->frames)
	{
		k->loop = s.loop == 2 ? AUXMIX_ALTERNATE : AUXMIX_FORWARD;
		k->loop_start = (uint32_t)(s.loop_start - s.start);
		k->loop_end = (uint32_t)(s.loop_end - s.start);
		/* a board's wave is a tone generator's, of differences: its way back is upside down about the turn, and it
		 * turns a frame before its loop's first, where its two halves meet */
		const syfs_key f = (syfs_key)prop(fs, SYFS_ROOT, SYFS_PROP_FORMAT, SYFS_NONE);
		k->summed = k->loop == AUXMIX_ALTERNATE && (f == SYFS_FORMAT_SRJV80 || f == SYFS_FORMAT_SRX);
		if (k->summed && k->loop_start > 0)
			k->loop_start--;
	}
	if (k->frames)
		return true;
	free(k->pcm);
	k->pcm = NULL;
	return false;
}

static void *run(void *user)
{
	sccont_t *c = (sccont_t *)user;
	sclib_image_t *im = NULL;
	pthread_mutex_lock(&c->lock);
	while (!c->stop)
	{
		if (c->done == c->asked && c->play_done != c->play_asked)
		{
			/* the sample asked for last, decoded with the lock let go, and played if none was asked for since */
			const uint32_t asked = c->play_asked;
			const long index = c->play_index;
			auxmix_clip_t *k = (auxmix_clip_t *)calloc(1, sizeof(*k));
			pthread_mutex_unlock(&c->lock);
			if (k && !(im && index >= 0 && decode(sclib_image_fs(im), (size_t)index, k)))
			{
				free(k);
				k = NULL;
			}
			pthread_mutex_lock(&c->lock);
			c->play_done = asked;
			if (asked != c->play_asked || c->done != c->asked)
			{
				if (k)
					free(k->pcm);
				free(k);
			}
			else if (k)
				auxmix_player_offer(&c->player, k);
			else
				auxmix_player_let_go(&c->player);
			continue;
		}
		if (c->done == c->asked)
		{
			pthread_cond_wait(&c->wake, &c->lock);
			continue;
		}
		/* another image: what plays is of the one closed */
		auxmix_player_let_go(&c->player);
		const uint32_t asked = c->asked;
		char path[1024];
		snprintf(path, sizeof(path), "%s", c->path);
		pthread_mutex_unlock(&c->lock);
		char error[300] = "", format[48] = "", label[64] = "";
		char *entries = NULL;
		size_t count = 0;
		sclib_image_close(im);
		im = path[0] ? sclib_image_open(path, error, sizeof(error)) : NULL;
		if (im)
		{
			syfs_image *fs = sclib_image_fs(im);
			const syfs_key f = (syfs_key)prop(fs, SYFS_ROOT, SYFS_PROP_FORMAT, SYFS_NONE);
			snprintf(format, sizeof(format), "%s", f && syfs_title(f) ? syfs_title(f) : "unknown");
			syfs_get_str(fs, SYFS_ROOT, SYFS_PROP_LABEL, label, sizeof(label));
			entries = list(fs, &count);
		}
		else if (path[0] && !error[0])
			snprintf(error, sizeof(error), "The image cannot be read.");
		pthread_mutex_lock(&c->lock);
		c->done = asked;
		if (asked != c->asked)
		{
			free(entries);
			continue;
		}
		free(c->entries);
		c->entries = entries;
		c->count = count;
		memcpy(c->error, error, sizeof(c->error));
		memcpy(c->format, format, sizeof(c->format));
		memcpy(c->label, label, sizeof(c->label));
		c->state = !path[0] ? NONE : entries ? READY : FAILED;
		c->serial++;
		pthread_cond_broadcast(&c->wake);
	}
	pthread_mutex_unlock(&c->lock);
	sclib_image_close(im);
	return NULL;
}

sccont_t *sccont_create(void)
{
	sccont_t *c = (sccont_t *)calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	pthread_mutex_init(&c->lock, NULL);
	pthread_cond_init(&c->wake, NULL);
	c->started = !pthread_create(&c->thread, NULL, run, c);
	return c;
}

void sccont_destroy(sccont_t *c)
{
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	c->stop = true;
	pthread_cond_broadcast(&c->wake);
	pthread_mutex_unlock(&c->lock);
	if (c->started)
		pthread_join(c->thread, NULL);
	pthread_mutex_destroy(&c->lock);
	pthread_cond_destroy(&c->wake);
	free(c->entries);
	auxmix_player_free(&c->player);
	free(c);
}

void sccont_view(sccont_t *c, const char *path, bool again)
{
	pthread_mutex_lock(&c->lock);
	if (!path)
		path = again ? c->path : "";
	if (again || strcmp(path, c->path))
	{
		if (path != c->path)
			snprintf(c->path, sizeof(c->path), "%s", path);
		c->asked++;
		c->state = path[0] ? READING : NONE;
		if (!again || !path[0])
		{
			free(c->entries);
			c->entries = NULL;
			c->count = 0;
			c->format[0] = c->label[0] = 0;
		}
		c->error[0] = 0;
		pthread_cond_broadcast(&c->wake);
	}
	pthread_mutex_unlock(&c->lock);
}

void sccont_wait(sccont_t *c)
{
	pthread_mutex_lock(&c->lock);
	while (c->started && c->done != c->asked)
		pthread_cond_wait(&c->wake, &c->lock);
	pthread_mutex_unlock(&c->lock);
}

void sccont_put_state(sccont_t *c, sctext_t *t)
{
	static const char *const STATES[] = { "none", "reading", "ready", "error" };
	pthread_mutex_lock(&c->lock);
	sctext_put(t, "{\"path\":");
	sctext_str(t, c->path);
	sctext_put(t, ",\"state\":\"%s\",\"serial\":%u,\"count\":%zu,\"heard\":%u,\"error\":", STATES[c->state], c->serial, c->count, c->heard);
	sctext_str(t, c->error);
	sctext_put(t, ",\"format\":");
	sctext_str(t, c->format);
	sctext_put(t, ",\"label\":");
	sctext_str(t, c->label);
	sctext_put(t, "}");
	pthread_mutex_unlock(&c->lock);
}

void sccont_put_entries(sccont_t *c, sctext_t *t)
{
	pthread_mutex_lock(&c->lock);
	sctext_put(t, "{\"serial\":%u,\"entries\":", c->serial);
	sctext_put(t, "%s", c->entries ? c->entries : "[]");
	sctext_put(t, "}");
	pthread_mutex_unlock(&c->lock);
}

void sccont_play(sccont_t *c, long index)
{
	pthread_mutex_lock(&c->lock);
	if (index < 0)
	{
		/* let go: what sounds fades, and one still being decoded is not played */
		auxmix_player_let_go(&c->player);
		c->play_index = -1;
		c->play_done = ++c->play_asked;
	}
	else
	{
		c->play_index = index;
		c->play_asked++;
		c->heard++;
		pthread_cond_broadcast(&c->wake);
	}
	pthread_mutex_unlock(&c->lock);
}

void sccont_play_clip(sccont_t *c, auxmix_clip_t *k)
{
	pthread_mutex_lock(&c->lock);
	c->heard++;
	auxmix_player_offer(&c->player, k);
	pthread_mutex_unlock(&c->lock);
}

void sccont_mix(sccont_t *c, int32_t *out, size_t frames, uint32_t rate)
{
	if (c)
		auxmix_player_add(&c->player, out, frames, rate, PLAY_GAIN);
}

bool sccont_sounding(sccont_t *c)
{
	return c && auxmix_player_sounding(&c->player);
}
}
