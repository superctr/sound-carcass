/* scgui: Recomposer songs converted on a thread of their own.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "scgui/convert.h"
#include "smf/rcm.h"

#define KEPT 16
#define STACK (8u << 20)

namespace scemu::scgui
{
using namespace scemu::smf;


typedef struct entry
{
	char path[1024];
	int loops;
	int64_t mtime, length;     /* the file as it was when it was asked for */
	convert_state_t state;
	bool busy;                 /* the thread has it */
	uint64_t asked;            /* when it was asked for last: the most pressing waiting goes first, the oldest goes */
	uint8_t *bytes;
	size_t size;
	char why[256];
} entry_t;

struct convert
{
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t wake;
	bool quit;
	entry_t entries[KEPT];
	int count;
	uint64_t clock;
};

static void forget(entry_t *e)
{
	free(e->bytes);
	memset(e, 0, sizeof(*e));
}

static entry_t *next_waiting(convert_t *c)
{
	entry_t *best = NULL;
	for (int n = 0; n < c->count; n++)
	{
		entry_t *e = &c->entries[n];
		if (e->state == CONVERT_WAITING && !e->busy && (!best || e->asked > best->asked))
			best = e;
	}
	return best;
}

static void *run(void *user)
{
	convert_t *c = (convert_t *)user;
	pthread_mutex_lock(&c->lock);
	while (!c->quit)
	{
		entry_t *e = next_waiting(c);
		if (!e)
		{
			pthread_cond_wait(&c->wake, &c->lock);
			continue;
		}
		e->busy = true;
		char path[sizeof(e->path)];
		memcpy(path, e->path, sizeof(path));
		const int loops = e->loops;
		pthread_mutex_unlock(&c->lock);
		char why[sizeof(e->why)];
		size_t size;
		uint8_t *bytes = rcm_convert(path, loops, &size, why, sizeof(why));
		pthread_mutex_lock(&c->lock);
		/* the entry stays put while it is busy: nothing forgets or reuses one the thread has */
		e->busy = false;
		e->bytes = bytes;
		e->size = size;
		e->state = bytes ? CONVERT_DONE : CONVERT_FAILED;
		snprintf(e->why, sizeof(e->why), "%s", why);
	}
	pthread_mutex_unlock(&c->lock);
	return NULL;
}

convert_t *convert_open(void)
{
	convert_t *c = (convert_t *)calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	pthread_mutex_init(&c->lock, NULL);
	pthread_cond_init(&c->wake, NULL);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK);
	const int failed = pthread_create(&c->thread, &attr, run, c);
	pthread_attr_destroy(&attr);
	if (failed)
	{
		pthread_cond_destroy(&c->wake);
		pthread_mutex_destroy(&c->lock);
		free(c);
		return NULL;
	}
	return c;
}

void convert_close(convert_t *c)
{
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	c->quit = true;
	pthread_cond_signal(&c->wake);
	pthread_mutex_unlock(&c->lock);
	pthread_join(c->thread, NULL);
	for (int n = 0; n < c->count; n++)
		forget(&c->entries[n]);
	pthread_cond_destroy(&c->wake);
	pthread_mutex_destroy(&c->lock);
	free(c);
}

/* a place for a song asked for: a free one, else the one asked for longest ago that the thread does not have */
static entry_t *room(convert_t *c)
{
	if (c->count < KEPT)
		return &c->entries[c->count++];
	entry_t *oldest = NULL;
	for (int n = 0; n < c->count; n++)
		if (!c->entries[n].busy && (!oldest || c->entries[n].asked < oldest->asked))
			oldest = &c->entries[n];
	if (oldest)
		forget(oldest);
	return oldest;
}

convert_state_t convert_get(convert_t *c, const char *path, int loops, bool urgent, uint8_t **bytes, size_t *size,
                            char *why, size_t why_size)
{
	*bytes = NULL;
	*size = 0;
	if (why_size)
		why[0] = 0;
	struct stat st;
	if (stat(path, &st))
	{
		snprintf(why, why_size, "cannot be read");
		return CONVERT_FAILED;
	}
	if (strlen(path) >= sizeof(c->entries[0].path))
	{
		snprintf(why, why_size, "the path is too long");
		return CONVERT_FAILED;
	}
	pthread_mutex_lock(&c->lock);
	c->clock++;
	entry_t *e = NULL;
	for (int n = 0; n < c->count && !e; n++)
		if (c->entries[n].loops == loops && !strcmp(c->entries[n].path, path))
			e = &c->entries[n];
	/* a file changed since is converted again, once the thread has let go of the old one */
	if (e && !e->busy && (e->mtime != (int64_t)st.st_mtime || e->length != (int64_t)st.st_size))
	{
		free(e->bytes);
		e->bytes = NULL;
		e->size = 0;
		e->state = CONVERT_WAITING;
		e->mtime = (int64_t)st.st_mtime;
		e->length = (int64_t)st.st_size;
	}
	if (!e && (e = room(c)))
	{
		snprintf(e->path, sizeof(e->path), "%s", path);
		e->loops = loops;
		e->mtime = (int64_t)st.st_mtime;
		e->length = (int64_t)st.st_size;
		e->state = CONVERT_WAITING;
	}
	convert_state_t state = CONVERT_WAITING;
	if (e)
	{
		/* the urgent ahead of all asked for before; one asked for ahead of time behind every urgent one */
		e->asked = urgent ? c->clock + (UINT64_C(1) << 62) : c->clock;
		state = e->state;
		if (state == CONVERT_DONE && (*bytes = (uint8_t *)malloc(e->size ? e->size : 1)))
		{
			memcpy(*bytes, e->bytes, e->size);
			*size = e->size;
		}
		else if (state == CONVERT_DONE)
			state = CONVERT_WAITING;
		else if (state == CONVERT_FAILED)
			snprintf(why, why_size, "%s", e->why);
		else
			pthread_cond_signal(&c->wake);
	}
	pthread_mutex_unlock(&c->lock);
	return state;
}
}
