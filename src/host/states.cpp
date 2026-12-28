/* scgui's state files (states.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include "host/states.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "host/files.h"

#ifdef _WIN32
#define seek64 _fseeki64
#else
#define seek64 fseeko
#endif

#define TAIL_MAGIC "SCGUIMD1"
#define TAIL_MAX (64 * 1024)

namespace scemu::host
{

bool scstate_dir(char *out, size_t size)
{
	char dir[1024];
	if (!scgui_profiles_dir(dir, sizeof(dir)))
		return false;
	char *slash = strrchr(dir, '/');
	if (slash)
		*slash = 0;
	return (size_t)snprintf(out, size, "%s/states", dir) < size;
}

/* a file's time, to the nanosecond where the system keeps it */
static int64_t time_of(const struct stat *st)
{
#ifdef _WIN32
	return (int64_t)st->st_mtime;
#else
	return (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}

static struct
{
	char path[1024];
	uint64_t size, hash;
	int64_t time;
} cache[8];
static int cache_next;
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;

bool scstate_hash(const char *path, bool cached, uint64_t *size, uint64_t *hash)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return false;
	*size = (uint64_t)st.st_size;
	if (cached)
	{
		pthread_mutex_lock(&cache_lock);
		for (int n = 0; n < 8; n++)
			if (!strcmp(cache[n].path, path) && cache[n].size == *size && cache[n].time == time_of(&st))
			{
				*hash = cache[n].hash;
				pthread_mutex_unlock(&cache_lock);
				return true;
			}
		pthread_mutex_unlock(&cache_lock);
	}
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	enum { CHUNK = 1 << 20 };
	uint8_t *buf = (uint8_t *)malloc(CHUNK);
	uint64_t h = 0x243f6a8885a308d3ull ^ *size, total = 0;
	size_t got;
	while (buf && (got = fread(buf, 1, CHUNK, f)) > 0)
	{
		const size_t whole = got & ~(size_t)7;
		for (size_t i = 0; i < whole; i += 8)
		{
			uint64_t w;
			memcpy(&w, buf + i, 8);
			h = (h ^ w) * 0x9e3779b97f4a7c15ull;
			h ^= h >> 32;
		}
		if (got > whole)
		{
			uint64_t w = 0;
			memcpy(&w, buf + whole, got - whole);
			h = (h ^ w) * 0x9e3779b97f4a7c15ull;
			h ^= h >> 32;
		}
		total += got;
	}
	const bool ok = buf && !ferror(f) && total == *size;
	free(buf);
	fclose(f);
	if (!ok)
		return false;
	*hash = h;
	if (cached)
	{
		pthread_mutex_lock(&cache_lock);
		snprintf(cache[cache_next].path, sizeof(cache[0].path), "%s", path);
		cache[cache_next].size = *size;
		cache[cache_next].time = time_of(&st);
		cache[cache_next].hash = h;
		cache_next = (cache_next + 1) % 8;
		pthread_mutex_unlock(&cache_lock);
	}
	return true;
}

int scstate_media(const scgui_profile_t *p, const char (*in)[1024], bool disks, scstate_medium_t *out)
{
	scemu_medium_file_t media[SCGUI_MEDIA];
	int count = scgui_profile_media(p, media);
	if (in && !p->floppy[0] && in[SCEMU_DRIVE_FLOPPY(0)][0] && count < SCGUI_MEDIA)
	{
		scemu_medium_file_t lit = { SCEMU_DRIVE_FLOPPY(0), SCEMU_MEDIUM_FLOPPY, NULL };
		media[count++] = lit;
	}
	for (int k = 0; k < count; k++)
	{
		scstate_medium_t *m = &out[k];
		memset(m, 0, sizeof(*m));
		m->drive = media[k].drive;
		m->kind = media[k].kind;
		if (in ? !in[m->drive][0] : !media[k].path)
			continue;
		m->present = true;
		if (in)
			snprintf(m->path, sizeof(m->path), "%s", in[m->drive]);
		else
			scgui_profile_place(p, media[k].path, m->path, sizeof(m->path));
		if (m->kind != SCEMU_MEDIUM_DISK || disks)
			scstate_hash(m->path, m->kind == SCEMU_MEDIUM_CDROM, &m->size, &m->hash);
	}
	return count;
}

static const char *kind_word(scemu_medium_kind_t kind)
{
	return kind == SCEMU_MEDIUM_CDROM ? "cd" : kind == SCEMU_MEDIUM_FLOPPY ? "fd" : kind == SCEMU_MEDIUM_MO ? "mo" : kind == SCEMU_MEDIUM_SYQUEST ? "sq" : "hd";
}

/* the drive as the tail names it: "scsi4", "floppy0" */
static void drive_key(int drive, char *out, size_t size)
{
	if (drive >= SCEMU_DRIVE_FLOPPY(0))
		snprintf(out, size, "floppy%d", (drive - SCEMU_DRIVE_FLOPPY(0)) & 7);
	else
		snprintf(out, size, "scsi%d", drive & 7);
}

/* the drive as a sentence names it: "SCSI 4", "the floppy drive" */
static void drive_name(int drive, char *out, size_t size)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		snprintf(out, size, "the floppy drive");
	else if (drive > SCEMU_DRIVE_FLOPPY(0))
		snprintf(out, size, "floppy drive %d", drive - SCEMU_DRIVE_FLOPPY(0) + 1);
	else
		snprintf(out, size, "SCSI %d", drive);
}

bool scstate_write(const char *path, const void *state, size_t size, const char *profile,
                   const scstate_medium_t *media, int count)
{
	char *tail = (char *)malloc(TAIL_MAX);
	if (!tail)
		return false;
	size_t n = (size_t)snprintf(tail, TAIL_MAX, "profile = %s\n", profile);
	for (int k = 0; k < count && n < TAIL_MAX; k++)
	{
		const scstate_medium_t *m = &media[k];
		char key[24];
		drive_key(m->drive, key, sizeof(key));
		if (m->present)
			n += (size_t)snprintf(tail + n, TAIL_MAX - n, "%s = %s %" PRIu64 " %016" PRIx64 " %s\n", key, kind_word(m->kind),
			                      m->size, m->hash, m->path);
		else
			n += (size_t)snprintf(tail + n, TAIL_MAX - n, "%s = %s\n", key, kind_word(m->kind));
	}
	if (n >= TAIL_MAX - 12)
	{
		free(tail);
		return false;
	}
	const uint32_t len = (uint32_t)n;
	for (int b = 0; b < 4; b++)
		tail[n + b] = (char)(uint8_t)(len >> (8 * b));
	memcpy(tail + n + 4, TAIL_MAGIC, 8);
	n += 12;

	uint8_t *whole = (uint8_t *)malloc(size + n);
	bool ok = false;
	if (whole)
	{
		memcpy(whole, state, size);
		memcpy(whole + size, tail, n);
		ok = scgui_write_file(path, whole, size + n);
		free(whole);
	}
	free(tail);
	return ok;
}

/* "scsiN = KIND [SIZE HASH PATH]", "floppyN = fd [SIZE HASH PATH]" */
static void read_medium(scstate_info_t *info, int drive, const char *value)
{
	if (drive < 0 || drive >= SCEMU_DRIVES || info->media_count >= SCGUI_MEDIA)
		return;
	scstate_medium_t *m = &info->media[info->media_count];
	memset(m, 0, sizeof(*m));
	m->drive = drive;
	if (!strncmp(value, "cd", 2) && drive < SCEMU_SCSI_IDS)
		m->kind = SCEMU_MEDIUM_CDROM;
	else if (!strncmp(value, "hd", 2) && drive < SCEMU_SCSI_IDS)
		m->kind = SCEMU_MEDIUM_DISK;
	else if (!strncmp(value, "mo", 2) && drive < SCEMU_SCSI_IDS)
		m->kind = SCEMU_MEDIUM_MO;
	else if (!strncmp(value, "sq", 2) && drive < SCEMU_SCSI_IDS)
		m->kind = SCEMU_MEDIUM_SYQUEST;
	else if (!strncmp(value, "fd", 2) && drive >= SCEMU_DRIVE_FLOPPY(0))
		m->kind = SCEMU_MEDIUM_FLOPPY;
	else
		return;
	int at = 0;
	if (sscanf(value + 2, " %" SCNu64 " %" SCNx64 " %n", &m->size, &m->hash, &at) == 2 && at > 0)
	{
		m->present = true;
		snprintf(m->path, sizeof(m->path), "%s", value + 2 + at);
	}
	info->media_count++;
}

bool scstate_read_info(const char *path, scstate_info_t *info)
{
	memset(info, 0, sizeof(*info));
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	uint8_t head[64];
	const char *model = NULL;
	const size_t got = fread(head, 1, sizeof(head), f);
	if (!scemu_state_info(head, got, &model, &info->rom_id, &info->frame))
	{
		fclose(f);
		return false;
	}
	snprintf(info->model, sizeof(info->model), "%s", model);

	uint8_t end[12];
	char *text = NULL;
	if (seek64(f, -12, SEEK_END) == 0 && fread(end, 1, 12, f) == 12 && !memcmp(end + 4, TAIL_MAGIC, 8))
	{
		const uint32_t len = (uint32_t)end[0] | (uint32_t)end[1] << 8 | (uint32_t)end[2] << 16 | (uint32_t)end[3] << 24;
		text = len < TAIL_MAX ? (char *)malloc(len + 1) : NULL;
		if (text && (seek64(f, -12 - (int64_t)len, SEEK_END) != 0 || fread(text, 1, len, f) != len))
		{
			free(text);
			text = NULL;
		}
		if (text)
			text[len] = 0;
	}
	fclose(f);
	if (!text)
		return true;
	info->has_media = true;
	for (char *line = text, *next; line && *line; line = next)
	{
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		int id;
		if (!strncmp(line, "profile = ", 10))
			snprintf(info->profile, sizeof(info->profile), "%s", line + 10);
		else if (sscanf(line, "scsi%d = ", &id) == 1 && strstr(line, " = ") && id >= 0 && id < SCEMU_SCSI_IDS)
			read_medium(info, id, strstr(line, " = ") + 3);
		else if (sscanf(line, "floppy%d = ", &id) == 1 && strstr(line, " = ") && id >= 0 && id < SCEMU_FLOPPY_DRIVES)
			read_medium(info, SCEMU_DRIVE_FLOPPY(id), strstr(line, " = ") + 3);
	}
	free(text);
	return true;
}

static void say(char *out, size_t size, const char *format, ...)
{
	const size_t n = strlen(out);
	if (n + 2 >= size)
		return;
	if (n)
		out[n] = ' ';
	va_list ap;
	va_start(ap, format);
	vsnprintf(out + n + (n ? 1 : 0), size - n - (n ? 1 : 0), format, ap);
	va_end(ap);
}

static const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

void scstate_check(const scstate_info_t *saved, const scstate_medium_t *now, int count, bool disks,
                   char *refuse, size_t refuse_size, char *warn, size_t warn_size)
{
	refuse[0] = warn[0] = 0;
	for (int k = 0; k < saved->media_count; k++)
	{
		const scstate_medium_t *s = &saved->media[k];
		if (!s->present)
			continue;
		const scstate_medium_t *n = NULL;
		for (int j = 0; j < count; j++)
			if (now[j].drive == s->drive)
				n = &now[j];
		const bool same_kind = n && n->kind == s->kind && n->present;
		struct stat st;
		const bool still = stat(s->path, &st) == 0 && (uint64_t)st.st_size == s->size;
		char name[32];
		drive_name(s->drive, name, sizeof(name));
		const char *what = s->kind == SCEMU_MEDIUM_FLOPPY ? "disk" : "hard disk";
		if (s->kind == SCEMU_MEDIUM_CDROM)
		{
			if (same_kind && n->size == s->size && n->hash == s->hash)
				continue;
			say(refuse, refuse_size, "%s had the disc %s in its CD-ROM drive, and the machine now has %s%s.", name,
			    base_name(s->path), !n ? "no unit there" : n->kind != SCEMU_MEDIUM_CDROM ? "a hard disk there"
			    : !n->present ? "an empty drive" : "another disc",
			    still ? ": it is still where it was, so the Hardware page can put it back" : "; it is not where it was");
		}
		else if (!same_kind)
			say(warn, warn_size, "%s held the %s %s, which the machine does not have now%s.", name, what,
			    base_name(s->path), still ? " (it is still where it was)" : "");
		else if (n->size != s->size || ((disks || s->kind == SCEMU_MEDIUM_FLOPPY) && n->hash != s->hash))
			say(warn, warn_size, "The %s in %s (%s) has changed since the state was saved: the machine "
			    "remembers it as it was, and writing to it may damage its files.", what, name, base_name(n->path));
	}
}
}
