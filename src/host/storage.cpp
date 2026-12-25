/* The machine's sample transfers as the editor asks for them: storage.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "host/atomic.h"
#include "host/auxmix.h"
#include "host/remote_mode.h"
#include "host/xv_remote.h"
#include "host/storage.h"

namespace scemu::host
{

enum { JOB_NONE, JOB_REMOTE, JOB_XV };
static const char *const JOB_NAMES[] = { "none", "remote", "xv" };
enum { IDLE, BUSY, DONE, FAILED };
static const char *const STATE_NAMES[] = { "idle", "busy", "done", "failed" };

/* the longest a clip is heard */
#define CLIP_SECONDS 60
/* the least a loop is heard for, gone round */
#define LOOP_SECONDS 4

/* a job's machine time between two looks at the transfer, and the most of it a job may take */
#define STEP_MS 1
#define MAX_RUNS 600000u

struct scsamples
{
	scmachine_t *mc;
	sccont_t *contents;
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t wake;
	bool started, stop;
	/* the job asked for, waiting for the thread: its kind, its first word (receive or send; the operation), the rest of
	 * its line, and the lines after */
	int asked;
	char source[32];
	char folder[512];
	char *lines;
	/* the job under way or last done */
	int kind, state;
	uint64_t done, total;
	char file[256], error[300];
	SCEMU_ATOMIC(bool) cancel;
	/* the sample last received by Remote Mode, and its number (-1 for none) */
	scremote_sample_t remote;
	int remote_number;
	/* the XV-5080's last answer, and whether there is one */
	scxvremote_answer_t xv;
	bool xv_kept;
};

/* ---------------------------------------------------------------- the machine run by the job */

static bool machine_usable(scmachine_t *mc)
{
	return mc->m && scmachine_ready(mc) && atomic_load(&mc->power) == SCMACHINE_ON && !atomic_load(&mc->booting);
}

/* the machine a millisecond on, unheard, the lock held; given up between two steps so that the sound goes on */
static bool run_step(void *user)
{
	scsamples_t *s = (scsamples_t *)user;
	scmachine_t *mc = s->mc;
	if (atomic_load(&s->cancel) || !machine_usable(mc))
		return false;
	int32_t *const none[SCEMU_MAX_OUTPUTS] = { NULL };
	const size_t frames = mc->rate ? mc->rate * STEP_MS / 1000 : 44;
	scmachine_render(mc, none, NULL, frames ? frames : 1);
	pthread_mutex_unlock(&mc->lock);
	const struct timespec breath = { 0, 20000 };
	nanosleep(&breath, NULL);
	pthread_mutex_lock(&mc->lock);
	return true;
}

/* ---------------------------------------------------------------- the jobs */

/* what a job hands back: done and total for its progress, the file it is at */
static void progress(scsamples_t *s, uint64_t done, uint64_t total, const char *file)
{
	pthread_mutex_lock(&s->lock);
	s->done = done;
	if (total)
		s->total = total;
	if (file)
		snprintf(s->file, sizeof(s->file), "%s", file);
	pthread_mutex_unlock(&s->lock);
}

/* a hex digit's value, -1 for another character (the string's end among them) */
static int hex_value(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void remote_progress(void *user, uint32_t done, uint32_t total)
{
	progress((scsamples_t *)user, done, total, NULL);
}

/* hex digits into bytes, the line's whole length: false where it is not that many */
static bool hex_bytes(const char *p, uint8_t *out, size_t n)
{
	for (size_t k = 0; k < n; k++)
	{
		const int hi = hex_value(p[2 * k]), lo = hi < 0 ? -1 : hex_value(p[2 * k + 1]);
		if (lo < 0)
			return false;
		out[k] = (uint8_t)(hi << 4 | lo);
	}
	return !p[2 * n] || p[2 * n] == '\n';
}

/* an S-760's sample by Remote Mode: "receive" or "send" in how, "N [ID]" in what; to send, the record's line and the
 * segments' line in hex */
static bool remote_job(scsamples_t *s, const char *how, const char *what, char *lines, char *err, size_t err_size)
{
	scmachine_t *mc = s->mc;
	unsigned number = 0;
	int target = -1;
	if (sscanf(what, "%u %d", &number, &target) < 1)
	{
		snprintf(err, err_size, "a sample number");
		return false;
	}
	scremote_sample_t sample = {};
	const bool send = !strcmp(how, "send");
	if (send)
	{
		char *wave = lines ? strchr(lines, '\n') : NULL;
		const size_t digits = wave ? strcspn(wave + 1, "\n") : 0;
		sample.segments = (uint32_t)(digits / (2 * SCREMOTE_SEGMENT));
		sample.wave = (uint8_t *)malloc(sample.segments ? (size_t)sample.segments * SCREMOTE_SEGMENT : 1);
		if (!wave || !sample.wave || digits % (2 * SCREMOTE_SEGMENT) || !hex_bytes(lines, sample.record, SCREMOTE_RECORD)
		    || !hex_bytes(wave + 1, sample.wave, (size_t)sample.segments * SCREMOTE_SEGMENT))
		{
			scremote_free(&sample);
			snprintf(err, err_size, "the record's 48 bytes and then whole segments, in hex a line each");
			return false;
		}
	}
	snprintf(s->file, sizeof(s->file), "sample %u", number);
	pthread_mutex_lock(&mc->lock);
	bool ok = machine_usable(mc);
	if (!ok)
		snprintf(err, err_size, "the machine is not running");
	else
	{
		const scremote_job_t job = { mc->m, target, run_step, remote_progress, s, MAX_RUNS };
		ok = send ? scremote_send(&job, number, &sample, err, err_size) : scremote_receive(&job, number, &sample, err, err_size);
	}
	pthread_mutex_unlock(&mc->lock);
	if (ok && !send)
	{
		pthread_mutex_lock(&s->lock);
		scremote_free(&s->remote);
		s->remote = sample;
		s->remote_number = (int)number;
		pthread_mutex_unlock(&s->lock);
		sample = scremote_sample_t{};
	}
	scremote_free(&sample);
	return ok;
}

/* one request to an XV-5080's sample memory: the operation in hex in op, "NUMBER OFFSET COUNT [ID]" in what, the
 * payload in hex on the line after */
static bool xv_job(scsamples_t *s, const char *op, const char *what, char *lines, char *err, size_t err_size)
{
	scmachine_t *mc = s->mc;
	char *end = NULL;
	const unsigned long code = strtoul(op, &end, 16);
	unsigned number = 0;
	unsigned long offset = 0, count = 0;
	int target = -1;
	if (!*op || *end || code > 0xff || sscanf(what, "%u %lu %lu %d", &number, &offset, &count, &target) < 3)
	{
		snprintf(err, err_size, "an operation in hex, then a number, an offset and a count");
		return false;
	}
	const size_t digits = lines ? strcspn(lines, "\n") : 0;
	uint8_t *payload = (uint8_t *)malloc(digits / 2 + 1);
	if (!payload || digits % 2 || digits / 2 > SCXVREMOTE_PAYLOAD || (digits && !hex_bytes(lines, payload, digits / 2)))
	{
		free(payload);
		snprintf(err, err_size, "the payload in hex on one line, %u bytes at most", SCXVREMOTE_PAYLOAD);
		return false;
	}
	snprintf(s->file, sizeof(s->file), "request %02lx", code);
	scxvremote_answer_t answer = {};
	pthread_mutex_lock(&mc->lock);
	bool ok = machine_usable(mc);
	if (!ok)
		snprintf(err, err_size, "the machine is not running");
	else
	{
		const scremote_job_t job = { mc->m, target, run_step, NULL, s, MAX_RUNS };
		ok = scxvremote_request(&job, (uint8_t)code, number, (uint32_t)offset, (uint32_t)count, payload, digits / 2, &answer,
		                        err, err_size);
	}
	pthread_mutex_unlock(&mc->lock);
	free(payload);
	if (ok)
	{
		pthread_mutex_lock(&s->lock);
		scxvremote_free(&s->xv);
		s->xv = answer;
		s->xv_kept = true;
		pthread_mutex_unlock(&s->lock);
	}
	return ok;
}

/* the job; false with why */
static bool job(scsamples_t *s, int kind, const char *source, const char *folder, char *lines, char *err, size_t err_size)
{
	if (kind == JOB_REMOTE)
		return remote_job(s, source, folder, lines, err, err_size);
	if (kind == JOB_XV)
		return xv_job(s, source, folder, lines, err, err_size);
	snprintf(err, err_size, "no such job");
	return false;
}

static void *thread_main(void *user)
{
	scsamples_t *s = (scsamples_t *)user;
	pthread_mutex_lock(&s->lock);
	while (!s->stop)
	{
		if (!s->asked)
		{
			pthread_cond_wait(&s->wake, &s->lock);
			continue;
		}
		const int kind = s->asked;
		char source[32], folder[512];
		memcpy(source, s->source, sizeof(source));
		memcpy(folder, s->folder, sizeof(folder));
		char *lines = s->lines;
		s->lines = NULL;
		s->asked = JOB_NONE;
		s->kind = kind;
		s->state = BUSY;
		s->done = s->total = 0;
		s->file[0] = s->error[0] = 0;
		atomic_store(&s->cancel, false);
		pthread_mutex_unlock(&s->lock);
		char err[300] = "";
		const bool ok = job(s, kind, source, folder, lines, err, sizeof(err));
		free(lines);
		pthread_mutex_lock(&s->lock);
		s->state = ok ? DONE : FAILED;
		snprintf(s->error, sizeof(s->error), "%s", ok ? "" : err[0] ? err : "not done");
	}
	pthread_mutex_unlock(&s->lock);
	return NULL;
}

scsamples_t *scsamples_create(scmachine_t *mc, sccont_t *contents)
{
	scsamples_t *s = (scsamples_t *)calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->mc = mc;
	s->contents = contents;
	s->remote_number = -1;
	pthread_mutex_init(&s->lock, NULL);
	pthread_cond_init(&s->wake, NULL);
	atomic_store(&s->cancel, false);
	s->started = pthread_create(&s->thread, NULL, thread_main, s) == 0;
	return s;
}

void scsamples_stop(scsamples_t *s)
{
	if (!s)
		return;
	pthread_mutex_lock(&s->lock);
	/* a job asked for and not yet taken up is dropped */
	if (s->asked)
		s->state = IDLE;
	s->asked = JOB_NONE;
	free(s->lines);
	s->lines = NULL;
	atomic_store(&s->cancel, true);
	while (s->state == BUSY)
	{
		pthread_mutex_unlock(&s->lock);
		const struct timespec wait = { 0, 1000000 };
		nanosleep(&wait, NULL);
		pthread_mutex_lock(&s->lock);
	}
	s->state = IDLE;
	s->kind = JOB_NONE;
	pthread_mutex_unlock(&s->lock);
}

void scsamples_destroy(scsamples_t *s)
{
	if (!s)
		return;
	scsamples_stop(s);
	pthread_mutex_lock(&s->lock);
	s->stop = true;
	pthread_cond_broadcast(&s->wake);
	pthread_mutex_unlock(&s->lock);
	if (s->started)
		pthread_join(s->thread, NULL);
	free(s->lines);
	scremote_free(&s->remote);
	scxvremote_free(&s->xv);
	pthread_cond_destroy(&s->wake);
	pthread_mutex_destroy(&s->lock);
	free(s);
}

bool scsamples_busy(scsamples_t *s)
{
	if (!s)
		return false;
	pthread_mutex_lock(&s->lock);
	const bool busy = s->state == BUSY || s->asked;
	pthread_mutex_unlock(&s->lock);
	return busy;
}

/* ---------------------------------------------------------------- the requests */

/* a job asked for: refused while another is under way */
static char *ask(scsamples_t *s, int kind, const char *source, const char *folder, const char *lines)
{
	pthread_mutex_lock(&s->lock);
	if (s->state == BUSY || s->asked)
	{
		pthread_mutex_unlock(&s->lock);
		return sctext_answer("another transfer is under way");
	}
	s->asked = kind;
	snprintf(s->source, sizeof(s->source), "%.31s", source);
	snprintf(s->folder, sizeof(s->folder), "%s", folder);
	free(s->lines);
	s->lines = lines ? strdup(lines) : NULL;
	/* the state reads busy from the moment it is asked, so that a poll does not see the last job's end */
	s->kind = kind;
	s->state = BUSY;
	s->done = s->total = 0;
	s->file[0] = s->error[0] = 0;
	pthread_cond_broadcast(&s->wake);
	pthread_mutex_unlock(&s->lock);
	return sctext_answer(NULL);
}

static char *state(scsamples_t *s)
{
	sctext_t t = { 0 };
	pthread_mutex_lock(&s->lock);
	sctext_put(&t, "{\"job\":{\"kind\":\"%s\",\"state\":\"%s\",\"done\":%llu,\"total\":%llu,\"file\":", JOB_NAMES[s->kind],
	           STATE_NAMES[s->state], (unsigned long long)s->done, (unsigned long long)s->total);
	sctext_str(&t, s->file);
	sctext_put(&t, ",\"error\":");
	sctext_str(&t, s->error);
	sctext_put(&t, "}");
	pthread_mutex_unlock(&s->lock);
	sctext_put(&t, ",\"sounding\":%s}", sccont_sounding(s->contents) ? "true" : "false");
	return t.s;
}

/* the sample last received by Remote Mode: its number, record and segments in hex, or null */
static char *remote_data(scsamples_t *s)
{
	pthread_mutex_lock(&s->lock);
	if (s->remote_number < 0)
	{
		pthread_mutex_unlock(&s->lock);
		return strdup("null");
	}
	const size_t wave = (size_t)s->remote.segments * SCREMOTE_SEGMENT;
	const size_t size = 2 * (SCREMOTE_RECORD + wave) + 96;
	char *out = (char *)malloc(size);
	if (out)
	{
		static const char HEX[] = "0123456789abcdef";
		int n = snprintf(out, size, "{\"number\":%d,\"segments\":%u,\"record\":\"", s->remote_number, s->remote.segments);
		char *p = out + n;
		for (size_t k = 0; k < SCREMOTE_RECORD; k++)
			*p++ = HEX[s->remote.record[k] >> 4], *p++ = HEX[s->remote.record[k] & 15];
		p += sprintf(p, "\",\"wave\":\"");
		for (size_t k = 0; k < wave; k++)
			*p++ = HEX[s->remote.wave[k] >> 4], *p++ = HEX[s->remote.wave[k] & 15];
		strcpy(p, "\"}");
	}
	pthread_mutex_unlock(&s->lock);
	return out;
}

/* the XV-5080's last answer: its header's fields and its payload in hex, or null */
static char *xv_data(scsamples_t *s)
{
	pthread_mutex_lock(&s->lock);
	if (!s->xv_kept)
	{
		pthread_mutex_unlock(&s->lock);
		return strdup("null");
	}
	const size_t size = 2 * (size_t)s->xv.size + 112;
	char *out = (char *)malloc(size);
	if (out)
	{
		static const char HEX[] = "0123456789abcdef";
		int n = snprintf(out, size, "{\"op\":%u,\"code\":%u,\"number\":%u,\"counter\":%u,\"payload\":\"", s->xv.op, s->xv.code,
		                 s->xv.number, s->xv.counter);
		char *p = out + n;
		for (size_t k = 0; k < s->xv.size; k++)
			*p++ = HEX[s->xv.payload[k] >> 4], *p++ = HEX[s->xv.payload[k] & 15];
		strcpy(p, "\"}");
	}
	pthread_mutex_unlock(&s->lock);
	return out;
}

/* the word after the request's own, and where the rest of its first line starts */
static const char *after_word(const char *request, char *word, size_t size)
{
	const char *p = request;
	while (*p && *p != ' ' && *p != '\n')
		p++;
	while (*p == ' ')
		p++;
	size_t n = 0;
	while (p[n] && p[n] != ' ' && p[n] != '\n')
		n++;
	snprintf(word, size, "%.*s", (int)(n < size ? n : size - 1), p);
	p += n;
	while (*p == ' ')
		p++;
	return p;
}

/* the rest of a line, up to its end */
static void line_of(const char *p, char *out, size_t size)
{
	const size_t n = strcspn(p, "\n");
	snprintf(out, size, "%.*s", (int)(n < size ? n : size - 1), p);
}

/* frames FROM to TO of a wave (the whole without them) heard on the contents' player, CLIP_SECONDS at most; a loop
 * FROM-TO heard from half a second before it and gone round until LOOP_SECONDS are heard */
static char *play_clip(scsamples_t *s, const int16_t *pcm, long long frames, int channels, int rate, long long from,
	long long to, bool looped)
{
	if (!s->contents)
		return sctext_answer("nothing here plays samples");
	if (from < 0 || to > frames || to <= from)
		from = 0, to = frames, looped = false;
	if (to <= from || rate <= 0 || channels <= 0)
		return sctext_answer("no frames");
	if (to - from > (long long)rate * CLIP_SECONDS)
		to = from + (long long)rate * CLIP_SECONDS;
	auxmix_clip_t *k = (auxmix_clip_t *)calloc(1, sizeof(*k));
	const size_t frame = (size_t)channels * sizeof(int16_t);
	const long long pre = looped ? (from > rate / 2 ? from - rate / 2 : 0) : from;
	long long total = to - pre;
	if (looped)
		while (total < (long long)rate * LOOP_SECONDS)
			total += to - from;
	if (k)
		k->pcm = (int16_t *)malloc((size_t)total * frame);
	if (!k || !k->pcm)
	{
		free(k);
		return sctext_answer("out of memory");
	}
	memcpy(k->pcm, pcm + (size_t)pre * channels, (size_t)(to - pre) * frame);
	for (long long at = to - pre; at < total; at += to - from)
		memcpy(k->pcm + (size_t)at * channels, pcm + (size_t)from * channels, (size_t)(to - from) * frame);
	k->frames = (uint32_t)total;
	k->rate = (uint32_t)rate;
	k->channels = channels;
	k->loop = AUXMIX_ONCE;
	sccont_play_clip(s->contents, k);
	return sctext_answer(NULL);
}

/* "samples-hear RATE [FROM TO [loop]]\nHEX": mono 16-bit frames given in hex (little-endian), heard as play_clip */
static char *hear(scsamples_t *s, const char *args, const char *nl)
{
	int rate = 0;
	long long from = 0, to = 0;
	char how[8] = "";
	const int got = sscanf(args, " %d %lld %lld %7s", &rate, &from, &to, how);
	if (got < 1 || !nl)
		return sctext_answer("a rate, then the frames in hex");
	const char *hex = nl + 1;
	size_t n = strcspn(hex, "\n") / 4;
	int16_t *pcm = n ? (int16_t *)malloc(n * sizeof(int16_t)) : NULL;
	if (!pcm)
		return sctext_answer(n ? "out of memory" : "no frames");
	for (size_t i = 0; i < n; i++)
	{
		unsigned b0 = 0, b1 = 0;
		sscanf(hex + 4 * i, "%2x%2x", &b0, &b1);
		pcm[i] = (int16_t)(uint16_t)(b0 | b1 << 8);
	}
	char *r = play_clip(s, pcm, (long long)n, 1, rate, got >= 3 ? from : 0, got >= 3 ? to : 0, got == 4 && !strcmp(how, "loop"));
	free(pcm);
	return r;
}

char *scsamples_request(scsamples_t *s, const char *request)
{
	char word[24] = "";
	sscanf(request, "%23s", word);
	if (strncmp(word, "samples-", 8))
		return NULL;
	if (!s)
		return sctext_answer("no samples here");
	scmachine_t *mc = s->mc;
	const char *nl = strchr(request, '\n');
	char arg[512];
	const char *after = after_word(request, arg, sizeof(arg));
	if (!strcmp(word, "samples-state"))
		return state(s);
	if (!strcmp(word, "samples-remote-data"))
		return remote_data(s);
	if (!strcmp(word, "samples-xv-data"))
		return xv_data(s);
	if (!strcmp(word, "samples-cancel"))
	{
		atomic_store(&s->cancel, true);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "samples-hear"))
		return hear(s, request + strlen(word), nl);
	if (!strcmp(word, "samples-stop"))
	{
		sccont_play(s->contents, -1);
		return sctext_answer(NULL);
	}
	if (!mc->m || !scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	if (!strcmp(word, "samples-remote"))
	{
		/* "samples-remote receive N [ID]", "samples-remote send N [ID]\nRECORD\nSEGMENTS" */
		char what[64];
		line_of(after, what, sizeof(what));
		if (strcmp(arg, "receive") && strcmp(arg, "send"))
			return sctext_answer("receive or send, then a sample number");
		if (!strcmp(arg, "send") && !nl)
			return sctext_answer("the record and the segments in hex, a line each");
		return ask(s, JOB_REMOTE, arg, what, nl ? nl + 1 : NULL);
	}
	if (!strcmp(word, "samples-xv"))
	{
		/* "samples-xv OP NUMBER OFFSET COUNT [ID]", the payload in hex on the line after */
		char what[64];
		line_of(after, what, sizeof(what));
		return ask(s, JOB_XV, arg, what, nl ? nl + 1 : NULL);
	}
	return sctext_answer("no such request");
}

}
