/* The media library's index; library.h says what it does.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <algorithm>
#include <string>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif
#include "host/library.h"
#include "core/replace_file.h"
#include "host/files.h"
#include "host/roms.h"
#include "host/product.h"
#include "scemu/scemu.h"
#include "synthfs/synthfs.h"

#define DEPTH 6
#define CACHE_VERSION 25
#define PASS_SHARE 4             /* the thread busy one part in this many */

namespace scemu::host
{

/* what the second pass counts, in the order the contents are told; then a board's patches and rhythm sets in the
 * JV-880's record shape, where it carries that one beside the later one (C_PATCHES and C_RHYTHM_SETS), and its patches
 * in the JD-990's */
enum { C_PARTITIONS, C_VOLUMES, C_AREAS, C_PERFORMANCES, C_PATCHES, C_RHYTHM_SETS, C_PROGRAMS, C_COMBINATIONS, C_DRUM_KITS, C_SONGS,
       C_MULTISOUNDS, C_DRUM_SOUNDS, C_TONES, C_SAMPLES, C_WAVES, C_FILES, C_FOLDERS, C_TRACKS, C_TOLD, C_PATCHES_JV880 = C_TOLD, C_RHYTHM_SETS_JV880, C_PATCHES_JD990, COUNTS };
static const char *const COUNT_WORDS[C_TOLD][2] = {
	{ "partition", "partitions" }, { "volume", "volumes" }, { "area", "areas" }, { "performance", "performances" },
	{ "patch", "patches" }, { "rhythm set", "rhythm sets" }, { "program", "programs" },
	{ "combination", "combinations" }, { "drum kit", "drum kits" }, { "song", "songs" }, { "multisound", "multisounds" },
	{ "drum sound", "drum sounds" }, { "tone", "tones" },
	{ "sample", "samples" }, { "wave", "waves" }, { "file", "files" }, { "folder", "folders" }, { "audio track", "audio tracks" } };

/* a format not probed yet, beside synthfs's keys */
enum { FORMAT_UNPROBED = -1 };

typedef struct entry
{
	char *path;
	uint64_t size;
	int64_t mtime;
	uint8_t kind;                /* sclib_kind_t; NONE a file opened and found to be no medium */
	int8_t board;                /* a board's scemu_slot_kind_t, -1 none */
	int32_t format;              /* synthfs's key, or FORMAT_UNPROBED */
	uint64_t holds;              /* the medium's bytes, whatever its file's: a card's megabytes, a disk's sectors in a VHD */
	char system;                 /* an S-700 series system disk's type byte (sclib_system_disk), else 0 */
	bool blank, read, seen, named;
	char label[64], title[64], card[48];
	uint32_t counts[COUNTS];
	char *profiles;              /* the profiles naming it, a line each */
} entry_t;

struct sclib
{
	pthread_mutex_t lock;
	pthread_cond_t wake;
	pthread_t thread;
	bool started, stop, wanted, running;
	char cache[1024];
	char roots[SCLIB_ROOTS][1024];
	int root_count;
	char sets[1024];
	entry_t *entries;
	size_t count, cap;
	size_t *slots;               /* the entries by path: an index each, SIZE_MAX empty */
	size_t slot_count;
	uint32_t generation;
	bool changed;
	struct timespec bumped;
	int64_t read_at;
	uint32_t opened;
	/* a copy of an image, or a new image made, under way on a thread of its own */
	pthread_t copier;
	bool copier_started, copying, making;
	char copy_from[1024], copy_to[1024], copy_error[1100];
	uint64_t copy_done, copy_total;
	char job_as[8];              /* an export's conversion: synthfs's name */
	long job_index;              /* an export's entry */
	char make_format[16], make_model[16], make_label[16], made[1024];
};

/* ---------------------------------------------------------------- small things */

static double seconds(const struct timespec *a, const struct timespec *b)
{
	return (double)(b->tv_sec - a->tv_sec) + (double)(b->tv_nsec - a->tv_nsec) / 1e9;
}

static const char *ext_of(const char *path)
{
	const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
	return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static bool ext_in(const char *path, const char *const *list)
{
	const char *e = ext_of(path);
	for (; *list; list++)
		if (!strcasecmp(e, *list))
			return true;
	return false;
}

static const char *const DISK_EXTS[] = { "img", "ima", "hda", "hdd", "hds", "hdf", "hdv", "dsk", "raw", "iso", "cdr", "mo", "out", "vhd", NULL };
static const char *const CD_EXTS[] = { "iso", "cdr", NULL };
/* a compact disc as a cue sheet, its tracks in the files it names */
static const char *const CUE_EXTS[] = { "cue", NULL };
static const char *const CARD_EXTS[] = { "bin", "card", NULL };
static const char *const NEW_EXTS[] = { "img", "vhd", NULL };
/* a SmartMedia card kept thin, in a VHD of its own kind, and a hard disk in a VHD: files far smaller than what they hold */
static const char *const THIN_EXTS[] = { "card", NULL };
static const char *const VHD_EXTS[] = { "vhd", NULL };
/* a floppy as its tracks' flux: listed where synthfs reads what is on it */
static const char *const HFE_EXTS[] = { "hfe", NULL };
/* files of sounds as a machine sends or saves them: exclusive messages, an XV-5080's user memory */
static const char *const SYSEX_EXTS[] = { "syx", "svd", "mid", NULL };
/* a Standard MIDI File's exclusive events, read as a file of messages is */
static const char *const SMF_EXTS[] = { "mid", NULL };
static const char *const SVD_EXTS[] = { "svd", NULL };
#define SYSEX_MAX (16u << 20)

static bool floppy_size(uint64_t n)
{
	return n == 737280 || n == 1474560;
}

/* a SmartMedia card's image: MAME's header with a device code, then every page with its spare area */
static bool smartmedia_size(uint64_t n)
{
	for (unsigned mb = 2; mb <= 128; mb *= 2)
		if (n == 1024 + (uint64_t)mb * 1048576 / 32 * 33)
			return true;
	return false;
}

static bool smartmedia_head(const uint8_t *h)
{
	static const uint8_t CODES[] = { 0xea, 0xe3, 0xe5, 0xe6, 0x73, 0x75, 0x76, 0x79 };
	for (size_t i = 0; i < sizeof(CODES); i++)
		if (h[1] == CODES[i])
			return h[0] != 0 && h[0] != 0xff;
	return false;
}

/* ---------------------------------------------------------------- the entries by path */

static uint64_t hash_of(const char *s)
{
	uint64_t h = 1469598103934665603ull;
	for (; *s; s++)
		h = (h ^ (uint8_t)*s) * 1099511628211ull;
	return h;
}

static void rehash(sclib_t *lib)
{
	free(lib->slots);
	lib->slot_count = 64;
	while (lib->slot_count < lib->count * 2 + 16)
		lib->slot_count *= 2;
	lib->slots = (size_t *)malloc(lib->slot_count * sizeof(*lib->slots));
	if (!lib->slots)
	{
		lib->slot_count = 0;
		return;
	}
	memset(lib->slots, 0xff, lib->slot_count * sizeof(*lib->slots));
	for (size_t i = 0; i < lib->count; i++)
	{
		size_t s = hash_of(lib->entries[i].path) & (lib->slot_count - 1);
		while (lib->slots[s] != SIZE_MAX)
			s = (s + 1) & (lib->slot_count - 1);
		lib->slots[s] = i;
	}
}

static entry_t *find(sclib_t *lib, const char *path)
{
	if (!lib->slot_count)
		return NULL;
	for (size_t s = hash_of(path) & (lib->slot_count - 1); lib->slots[s] != SIZE_MAX; s = (s + 1) & (lib->slot_count - 1))
		if (!strcmp(lib->entries[lib->slots[s]].path, path))
			return &lib->entries[lib->slots[s]];
	return NULL;
}

/* a new entry for a path, the lock held */
static entry_t *add(sclib_t *lib, const char *path)
{
	if (lib->count == lib->cap)
	{
		const size_t cap = lib->cap ? lib->cap * 2 : 256;
		entry_t *grown = (entry_t *)realloc(lib->entries, cap * sizeof(*grown));
		if (!grown)
			return NULL;
		lib->entries = grown;
		lib->cap = cap;
	}
	entry_t *e = &lib->entries[lib->count];
	memset(e, 0, sizeof(*e));
	if (!(e->path = strdup(path)))
		return NULL;
	e->board = -1;
	e->format = FORMAT_UNPROBED;
	lib->count++;
	if (lib->count * 2 + 16 > lib->slot_count)
		rehash(lib);
	else
	{
		size_t s = hash_of(path) & (lib->slot_count - 1);
		while (lib->slots[s] != SIZE_MAX)
			s = (s + 1) & (lib->slot_count - 1);
		lib->slots[s] = lib->count - 1;
	}
	return e;
}

/* the entries the pass did not see dropped, the lock held */
static bool drop_unseen(sclib_t *lib)
{
	size_t kept = 0;
	for (size_t i = 0; i < lib->count; i++)
		if (lib->entries[i].seen)
			lib->entries[kept++] = lib->entries[i];
		else
		{
			free(lib->entries[i].path);
			free(lib->entries[i].profiles);
		}
	const bool dropped = kept != lib->count;
	lib->count = kept;
	if (dropped)
		rehash(lib);
	return dropped;
}

/* entries changed: the generation moved on now or, while a pass runs, a second after it last did */
static void touched(sclib_t *lib, bool now)
{
	lib->changed = true;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	if (now || seconds(&lib->bumped, &t) >= 1.0)
	{
		lib->generation++;
		lib->changed = false;
		lib->bumped = t;
	}
}

/* ---------------------------------------------------------------- what a file is */

/* what a probe learns of a file, outside the lock */
typedef struct probe
{
	sclib_kind_t kind;
	int board, format;
	uint64_t holds;
	char system;
	bool blank, read;
	char label[64], title[64], card[48];
	uint32_t counts[COUNTS];
} probe_t;

static size_t file_read(void *user, uint64_t offset, void *buf, size_t n)
{
	FILE *f = (FILE *)user;
	if (fseeko(f, (off_t)offset, SEEK_SET))
		return 0;
	return fread(buf, 1, n, f);
}

/* whether a list of IDs, a space between, holds one */
static bool has_id(const char *ids, const char *id)
{
	const size_t n = strlen(id);
	for (const char *p = ids; (p = strstr(p, id)); p++)
		if ((p == ids || p[-1] == ' ') && (p[n] == ' ' || !p[n]))
			return true;
	return false;
}

/* The model IDs of a file's Roland Data Sets in its first 64 KB ("6A", "0010"), in the order first met, GS's ("42")
 * last, a space between, as many as `size` holds.  In a Standard MIDI File an exclusive event's length comes between
 * its F0 and the message.  False where there are none */
static bool syx_model_ids(FILE *f, bool smf, char *ids, size_t size)
{
	static uint8_t b[65536];
	ids[0] = 0;
	if (fseeko(f, 0, SEEK_SET))
		return false;
	const size_t n = fread(b, 1, sizeof(b), f);
	size_t at = 0;
	bool gs = false;
	for (size_t i = 0; i + 8 < n; i++)
	{
		if (b[i] != 0xf0)
			continue;
		size_t j = i + 1;
		if (smf)
		{
			while (j < n && (b[j] & 0x80))
				j++;
			j++;
		}
		if (j + 6 >= n || b[j] != 0x41)
			continue;
		const size_t len = b[j + 2] == 0x00 ? 2 : 1;
		if (b[j + 2 + len] != 0x12)
			continue;
		char id[8];
		if (len == 2)
			snprintf(id, sizeof(id), "%02X%02X", b[j + 2], b[j + 3]);
		else
			snprintf(id, sizeof(id), "%02X", b[j + 2]);
		if (!strcmp(id, "42"))
		{
			gs = true;
			continue;
		}
		if (has_id(ids, id) || at + strlen(id) + 2 + 3 > size)
			continue;
		at += (size_t)snprintf(ids + at, size - at, "%s%s", at ? " " : "", id);
	}
	if (gs)
		at += (size_t)snprintf(ids + at, size - at, "%s42", at ? " " : "");
	return at > 0;
}

/* the first pass's look at a file, as cheap as it can be: its kind, a board's name, a disk's format; a file of
 * none comes back NONE, and one whose kind the path's use gives (`as`) takes it whatever it holds */
static void probe_file(sclib_t *lib, const char *path, uint64_t size, sclib_kind_t as, probe_t *pr)
{
	memset(pr, 0, sizeof(*pr));
	pr->board = -1;
	pr->format = FORMAT_UNPROBED;
	pr->read = true;
	/* what it holds is its file's bytes, unless it is found below to hold more */
	pr->holds = size;
	/* a file of exclusive messages a model's map reads: the format its entries' records are of */
	if (as == SCLIB_NONE && ext_in(path, SYSEX_EXTS))
	{
		FILE *f = size <= SYSEX_MAX ? fopen(path, "rb") : NULL;
		if (!f)
			return;
		lib->opened++;
		const syfs_io io = { f, file_read, NULL, size, NULL, NULL };
		syfs_image *im = syfs_open(&io, NULL, 0);
		int64_t format = SYFS_NONE;
		syfs_node first;
		if (im && syfs_get_int(im, SYFS_ROOT, SYFS_PROP_FORMAT, &format) && format == SYFS_FORMAT_SYX)
		{
			pr->kind = SCLIB_SYSEX;
			pr->format = SYFS_NONE;
			if (syfs_list(im, SYFS_ROOT, SYFS_REL_CHILDREN, &first, 1) && syfs_get_int(im, first, SYFS_PROP_FORMAT, &format))
				pr->format = (int)format;
			pr->read = false;
		}
		else if (im && (format == SYFS_FORMAT_XV5080 || format == SYFS_FORMAT_XV3080 || format == SYFS_FORMAT_FANTOM) && ext_in(path, SVD_EXTS))
		{
			pr->kind = SCLIB_SYSEX;
			pr->format = (int)format;
			pr->read = false;
		}
		/* a .syx or .mid file of a model synthfs has no map of, or whose places it does not fill: its models' IDs, for a
		 * host that knows the models' own maps */
		if (!ext_in(path, SVD_EXTS) && syx_model_ids(f, ext_in(path, SMF_EXTS), pr->card, sizeof(pr->card)) && pr->kind != SCLIB_SYSEX)
		{
			pr->kind = SCLIB_SYSEX;
			pr->format = SYFS_NONE;
		}
		/* an empty one, made to be exported into: any model's ("-") */
		else if (!size && !ext_in(path, SVD_EXTS) && !ext_in(path, SMF_EXTS))
		{
			pr->kind = SCLIB_SYSEX;
			pr->format = SYFS_NONE;
			snprintf(pr->card, sizeof(pr->card), "-");
		}
		if (im)
			syfs_close(im);
		fclose(f);
		return;
	}
	if ((as == SCLIB_NONE || as == SCLIB_BOARD) && scemu_board_candidate(path, size))
	{
		scemu_board_info_t info;
		lib->opened++;
		if ((as == SCLIB_BOARD ? scemu_board_identify_file(path, &info) : scemu_board_of_candidate(path, size, &info)) && !info.reissue)
		{
			pr->kind = SCLIB_BOARD;
			pr->board = info.kind;
			snprintf(pr->label, sizeof(pr->label), "%s", info.label);
			snprintf(pr->title, sizeof(pr->title), "%s", info.title[0] ? info.title : strcmp(info.name, info.label) ? info.name : "");
			/* a Korg PCM card's file named after it where its name is not in the file's: cards made with one tool carry
			 * its name alike, and only their files tell them apart */
			const char *stem = path;
			for (const char *c = path; *c; c++)
				if (*c == '/'
#ifdef _WIN32
				    || *c == '\\' || *c == ':'
#endif
				)
					stem = c + 1;
			const char *dot = strrchr(stem, '.');
			const int stem_len = dot && dot != stem ? (int)(dot - stem) : (int)strlen(stem);
			if (info.kind == SCEMU_SLOT_PCM && (!strcmp(info.label, "M1") || !strcmp(info.label, "01/W")) && pr->title[0]
			    && std::string(stem, (size_t)stem_len).find(pr->title) == std::string::npos)
			{
				std::string own = std::string(pr->title) + " (" + std::string(stem, (size_t)stem_len) + ")";
				size_t keep = std::min(own.size(), sizeof(pr->title) - 1);
				while (keep < own.size() && keep > 0 && ((unsigned char)own[keep] & 0xc0) == 0x80)
					keep--;
				own.resize(keep);
				memcpy(pr->title, own.c_str(), own.size() + 1);
			}
			snprintf(pr->card, sizeof(pr->card), "%s", info.card);
			pr->read = false;
			return;
		}
	}
	if (as == SCLIB_BOARD)
	{
		pr->kind = SCLIB_BOARD;
		return;
	}
	const size_t sets = strlen(lib->sets);
	const bool in_sets = sets && !strncmp(path, lib->sets, sets) && path[sets] == '/';
	if (as == SCLIB_RAM_CARD || (as == SCLIB_NONE && !in_sets && ext_in(path, CARD_EXTS) && (size == 32768 || size == 65536)))
	{
		/* what it holds is counted, and its name taken, when it is opened */
		pr->kind = SCLIB_RAM_CARD;
		pr->read = false;
		return;
	}
	if ((as == SCLIB_NONE || as == SCLIB_CD) && ext_in(path, CUE_EXTS))
	{
		/* a cue sheet's disc: the data track's volume where it has one that is read, else an audio disc */
		lib->opened++;
		syfs_image *im = syfs_open_path(path, NULL, 0);
		int64_t container = SYFS_NONE, format = SYFS_NONE, sectors = 0;
		if (im)
		{
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_CONTAINER, &container);
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_FORMAT, &format);
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_SECTORS, &sectors);
			syfs_close(im);
		}
		if (container != SYFS_CONTAINER_CUE || format == SYFS_NONE)
			return;
		pr->kind = SCLIB_CD;
		pr->format = (int)format;
		pr->holds = (uint64_t)sectors * 2352;
		pr->read = false;
		return;
	}
	/* an HFE file: a Korg's alone is listed, whose sounds are sent; a drive here takes sectors */
	if (as == SCLIB_NONE && ext_in(path, HFE_EXTS))
	{
		lib->opened++;
		syfs_image *im = syfs_open_path(path, NULL, 0);
		int64_t format = SYFS_NONE, medium = SYFS_NONE;
		if (im)
		{
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_FORMAT, &format);
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_MEDIUM, &medium);
			syfs_close(im);
		}
		if (medium == SYFS_MEDIUM_FLOPPY && format == SYFS_FORMAT_KORG_01W)
		{
			pr->kind = SCLIB_FLOPPY;
			pr->format = (int)format;
			pr->holds = 737280;
			pr->read = false;
		}
		return;
	}
	const bool floppy = floppy_size(size) || as == SCLIB_FLOPPY;
	const bool disk = ext_in(path, DISK_EXTS) && (size >= 1048576 || ext_in(path, VHD_EXTS));
	const bool card = smartmedia_size(size) || as == SCLIB_SMARTMEDIA;
	const bool thin = ext_in(path, THIN_EXTS) && size >= 1024;
	if (as == SCLIB_NONE && !floppy && !disk && !card && !thin)
		return;
	FILE *f = fopen(path, "rb");
	if (!f)
		return;
	lib->opened++;
	uint8_t head[4096];
	size_t got = fread(head, 1, sizeof(head), f);
	/* a card's raw image; one kept in a VHD is told below, by what it holds */
	const bool in_vhd = got >= 8 && !memcmp(head, "conectix", 8);
	if (card && got >= 2 && !in_vhd && (as == SCLIB_SMARTMEDIA || smartmedia_head(head)))
	{
		pr->kind = SCLIB_SMARTMEDIA;
		pr->holds = (size - 1024) / 33 * 32;
		pr->read = false;
		fclose(f);
		return;
	}
	if ((thin || as == SCLIB_SMARTMEDIA) && in_vhd)
	{
		/* a card kept in a VHD: synthfs tells it, and its logical sectors are 1000 in every 1024 of the card's */
		const syfs_io io = { f, file_read, NULL, size, NULL, NULL };
		syfs_image *im = syfs_open(&io, NULL, 0);
		int64_t medium = SYFS_NONE;
		syfs_info info = { 0 };
		if (im)
		{
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_MEDIUM, &medium);
			syfs_node_info(im, SYFS_ROOT, &info);
			syfs_close(im);
		}
		if (medium == SYFS_MEDIUM_SMARTMEDIA)
		{
			pr->kind = SCLIB_SMARTMEDIA;
			pr->holds = (info.size / 1000 * 1024 + 524288) / 1048576 * 1048576;
			pr->read = false;
			fclose(f);
			return;
		}
	}
	if (as == SCLIB_NONE && !floppy && !disk)
	{
		fclose(f);
		return;
	}
	pr->kind = as != SCLIB_NONE ? as : floppy ? SCLIB_FLOPPY : ext_in(path, CD_EXTS) ? SCLIB_CD : disk ? SCLIB_DISK : SCLIB_NONE;
	if (pr->kind == SCLIB_NONE)
	{
		fclose(f);
		return;
	}
	/* a disk in a VHD is the sectors it holds: their count, and the first of them for whether it is blank */
	const syfs_io io = { f, file_read, NULL, size, NULL, NULL };
	syfs_image *im = NULL;
	if (pr->kind == SCLIB_DISK && got >= 8 && !memcmp(head, "conectix", 8) && (im = syfs_open(&io, NULL, 0)))
	{
		syfs_io inside;
		int64_t container = SYFS_NONE;
		syfs_get_int(im, SYFS_ROOT, SYFS_PROP_CONTAINER, &container);
		if (container == SYFS_CONTAINER_VHD && syfs_image_io(im, &inside))
		{
			pr->holds = inside.size;
			got = inside.read(inside.user, 0, head, sizeof(head));
		}
	}
	pr->blank = true;
	for (size_t i = 0; i < got; i++)
		pr->blank = pr->blank && !head[i];
	/* a disc's first sectors may be empty with a volume after them: its sixteenth sector too, as 2048 bytes a sector
	   and as 2352 */
	if (pr->blank && pr->kind == SCLIB_CD && !im)
		for (const uint64_t at : (const uint64_t[]){ 16 * 2048, 16 * 2352 })
		{
			uint8_t sector[2352];
			const size_t n = file_read(f, at, sector, sizeof(sector));
			for (size_t i = 0; i < n; i++)
				pr->blank = pr->blank && !sector[i];
		}
	/* a system disk: its type, and its name and version as the title the Software page reads */
	sclib_system_t sys;
	if (pr->kind == SCLIB_FLOPPY && sclib_system_disk(head, got, &sys))
	{
		pr->system = sys.type;
		snprintf(pr->title, sizeof(pr->title), "%s\n%s", sys.name, sys.version);
	}
	if (!pr->blank)
	{
		/* opened, an image tells its format and medium alone */
		if (!im)
			im = syfs_open(&io, NULL, 0);
		int64_t format = SYFS_NONE, medium = SYFS_NONE;
		if (im)
		{
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_FORMAT, &format);
			syfs_get_int(im, SYFS_ROOT, SYFS_PROP_MEDIUM, &medium);
		}
		pr->format = (int)format;
		if (as == SCLIB_NONE && medium == SYFS_MEDIUM_FLOPPY)
			pr->kind = SCLIB_FLOPPY;
		pr->read = pr->format == SYFS_NONE;
	}
	else
		pr->format = SYFS_NONE;
	if (im)
		syfs_close(im);
	fclose(f);
}

struct sclib_image
{
	syfs_image *fs;
	uint8_t *bytes;              /* a memory's, read whole */
	size_t size;
};

/* the running machine's memory, and the file it is saved in */
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;
static char live_file[1024];
static uint8_t *live_bytes;
static size_t live_size;

void sclib_live_memory(const char *file, uint8_t *bytes, size_t size)
{
	pthread_mutex_lock(&live_lock);
	free(live_bytes);
	live_bytes = bytes;
	live_size = bytes ? size : 0;
	snprintf(live_file, sizeof(live_file), "%s", bytes && file ? file : "");
	pthread_mutex_unlock(&live_lock);
}

static size_t memory_read(void *user, uint64_t offset, void *buf, size_t n)
{
	const sclib_image_t *im = (const sclib_image_t *)user;
	if (offset >= im->size)
		return 0;
	if (n > im->size - offset)
		n = (size_t)(im->size - offset);
	memcpy(buf, im->bytes + offset, n);
	return n;
}

#define MEMORY_PREFIX "memory:"
#define MEMORY_MAX (4u << 20)

/* "memory:MODEL:FILE": a machine's battery memory, the running one's as it is now, else its file's */
static bool memory_open(sclib_image_t *im, const char *path, char *err, size_t err_size)
{
	const char *model = path + strlen(MEMORY_PREFIX), *colon = strchr(model, ':');
	char name[32];
	if (!colon || (size_t)(colon - model) >= sizeof(name))
		return false;
	snprintf(name, sizeof(name), "%.*s", (int)(colon - model), model);
	const char *file = colon + 1;
	pthread_mutex_lock(&live_lock);
	if (live_bytes && !strcmp(live_file, file) && (im->bytes = (uint8_t *)malloc(live_size)))
		memcpy(im->bytes, live_bytes, im->size = live_size);
	pthread_mutex_unlock(&live_lock);
	if (!im->bytes)
	{
		FILE *f = fopen(file, "rb");
		if (f && (im->bytes = (uint8_t *)malloc(MEMORY_MAX)))
			im->size = fread(im->bytes, 1, MEMORY_MAX, f);
		if (f)
			fclose(f);
	}
	if (!im->bytes || !im->size)
	{
		snprintf(err, err_size, "The memory is not saved yet.");
		return false;
	}
	/* a JD-990 keeps a patch as what it differs by from a factory patch: its program ROM after its memory, where
	 * the library finds those */
	if (!strcmp(name, "jd990") && im->size == 0x10000)
	{
		size_t rom_size = 0;
		void *rom = roms_program(name, NULL, NULL, 0, &rom_size);
		uint8_t *both = rom && rom_size ? (uint8_t *)realloc(im->bytes, im->size + rom_size) : NULL;
		if (both)
		{
			memcpy(both + im->size, rom, rom_size);
			im->bytes = both;
			im->size += rom_size;
		}
		free(rom);
	}
	const syfs_io io = { im, memory_read, NULL, im->size, NULL, NULL };
	/* a JV-880's records are the JV-80's */
	im->fs = syfs_open_as(&io, syfs_key_of(!strcmp(name, "jv880") ? "jv80" : name), SYFS_MEDIUM_MEMORY, err, err_size);
	return im->fs != NULL;
}

sclib_image_t *sclib_image_open(const char *path, char *err, size_t err_size)
{
	sclib_image_t *im = (sclib_image_t *)calloc(1, sizeof(*im));
	if (!im)
		return NULL;
	if (!strncmp(path, MEMORY_PREFIX, strlen(MEMORY_PREFIX)))
		memory_open(im, path, err, err_size);
	else
		im->fs = syfs_open_path(path, err, err_size);
	if (im->fs)
		return im;
	sclib_image_close(im);
	return NULL;
}

struct syfs_image *sclib_image_fs(sclib_image_t *im)
{
	return im->fs;
}

void sclib_image_close(sclib_image_t *im)
{
	if (!im)
		return;
	if (im->fs)
		syfs_close(im->fs);
	free(im->bytes);
	free(im);
}

bool sclib_put_syx(const char *image, long index, sctext_t *t, char *err, size_t err_size)
{
	char why[256] = "";
	if (index < 0 && !ext_in(image, SVD_EXTS) && strncmp(image, MEMORY_PREFIX, strlen(MEMORY_PREFIX)))
	{
		/* the file as it is */
		FILE *f = ext_in(image, SYSEX_EXTS) ? fopen(image, "rb") : NULL;
		uint8_t *bytes = f ? (uint8_t *)malloc((1u << 20) + 1) : NULL;
		const size_t n = bytes ? fread(bytes, 1, (1u << 20) + 1, f) : 0;
		if (f)
			fclose(f);
		const bool ok = n && n <= (1u << 20);
		if (ok)
		{
			sctext_put(t, "{\"hex\":\"");
			for (size_t i = 0; i < n; i++)
				sctext_put(t, "%02X", bytes[i]);
			sctext_put(t, "\"}");
		}
		else
			snprintf(err, err_size, "%s", n ? "too many messages to send at once" : "the file cannot be read");
		free(bytes);
		return ok;
	}
	sclib_image_t *im = sclib_image_open(image, why, sizeof(why));
	if (!im)
	{
		snprintf(err, err_size, "%s", why[0] ? why : "the image cannot be read");
		return false;
	}
	syfs_image *fs = im->fs;
	const size_t count = syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, NULL, 0);
	syfs_node *nodes = (syfs_node *)malloc((count ? count : 1) * sizeof(*nodes));
	const size_t listed = nodes ? syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, nodes, count) : 0;
	/* an entry's messages, or every entry's one after another (a file that is no messages itself, whole) */
	const size_t from = index < 0 ? 0 : (size_t)index, to = index < 0 ? listed : (size_t)index + 1;
	size_t total = 0;
	for (size_t i = from; i < to && i < listed; i++)
		total += syfs_read(fs, nodes[i], SYFS_AS_SYX, 0, NULL, 0);
	uint8_t *bytes = total && total <= (1u << 20) ? (uint8_t *)malloc(total) : NULL;
	size_t have = 0;
	for (size_t i = from; bytes && i < to && i < listed; i++)
	{
		const size_t n = syfs_read(fs, nodes[i], SYFS_AS_SYX, 0, NULL, 0);
		if (n && have + n <= total && syfs_read(fs, nodes[i], SYFS_AS_SYX, 0, bytes + have, n) == n)
			have += n;
	}
	free(nodes);
	const bool ok = bytes && have == total;
	if (ok)
	{
		sctext_put(t, "{\"hex\":\"");
		for (size_t i = 0; i < total; i++)
			sctext_put(t, "%02X", bytes[i]);
		sctext_put(t, "\"}");
	}
	else
		snprintf(err, err_size, "%s", total > (1u << 20) ? "too many messages to send at once" : "nothing there as system exclusive");
	free(bytes);
	sclib_image_close(im);
	return ok;
}

/* the count a node of a type adds to, -1 none */
static int count_of(syfs_key type)
{
	switch (type)
	{
	case SYFS_TYPE_PARTITION: return C_PARTITIONS;
	case SYFS_TYPE_VOLUME: return C_VOLUMES;
	case SYFS_TYPE_PERFORMANCE: return C_PERFORMANCES;
	case SYFS_TYPE_PATCH: return C_PATCHES;
	case SYFS_TYPE_SAMPLE: return C_SAMPLES;
	case SYFS_TYPE_PROGRAM: return C_PROGRAMS;
	case SYFS_TYPE_COMBINATION: return C_COMBINATIONS;
	case SYFS_TYPE_DRUM_KIT: return C_DRUM_KITS;
	case SYFS_TYPE_SONG: return C_SONGS;
	case SYFS_TYPE_MULTISOUND: return C_MULTISOUNDS;
	case SYFS_TYPE_DRUM_SOUND: return C_DRUM_SOUNDS;
	case SYFS_TYPE_DIRECTORY: return C_FOLDERS;
	case SYFS_TYPE_FILE: return C_FILES;
	case SYFS_TYPE_AREA: return C_AREAS;
	case SYFS_TYPE_TONE: return C_TONES;
	case SYFS_TYPE_RHYTHM_SET: return C_RHYTHM_SETS;
	case SYFS_TYPE_WAVE: return C_WAVES;
	case SYFS_TYPE_TRACK: return C_TRACKS;
	default: return -1;
	}
}

/* the second pass's: the image opened and what it holds counted, its own label taken */
static void count_file(sclib_t *lib, const char *path, probe_t *pr)
{
	pr->read = true;
	char err[256];
	lib->opened++;
	sclib_image_t *im = sclib_image_open(path, err, sizeof(err));
	if (!im)
		return;
	syfs_image *fs = im->fs;
	/* a RAM card's format is whose card it is; a battery memory of a card's size is none */
	int64_t whose = SYFS_NONE, medium = SYFS_NONE;
	if (pr->kind == SCLIB_RAM_CARD && syfs_get_int(fs, SYFS_ROOT, SYFS_PROP_FORMAT, &whose))
		pr->format = (int)whose;
	if (pr->kind == SCLIB_RAM_CARD && syfs_get_int(fs, SYFS_ROOT, SYFS_PROP_MEDIUM, &medium) && medium == SYFS_MEDIUM_MEMORY)
		pr->kind = SCLIB_NONE;
	char label[sizeof(pr->label)] = "";
	if (pr->kind != SCLIB_BOARD && syfs_get_str(fs, SYFS_ROOT, SYFS_PROP_LABEL, label, sizeof(label)))
	{
		int n = snprintf(pr->label, sizeof(pr->label), "%s", label);
		while (n > 0 && pr->label[n - 1] == ' ')
			pr->label[--n] = 0;
	}
	/* a board's banks: the first of each shape and kind counted, the JV-880's shape (tag 2) and the JD-990's (tag 3)
	 * apart from the rest */
	syfs_node first[2][2] = { { SYFS_NO_NODE, SYFS_NO_NODE }, { SYFS_NO_NODE, SYFS_NO_NODE } }, first_jd = SYFS_NO_NODE;
	uint32_t in_bank[2][2] = { { 0 } };
	const size_t count = syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, NULL, 0);
	syfs_node *nodes = (syfs_node *)malloc((count ? count : 1) * sizeof(*nodes));
	const size_t listed = nodes ? syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, nodes, count) : 0;
	for (size_t i = 0; i < listed && i < count; i++)
	{
		syfs_info e, up;
		if (!syfs_node_info(fs, nodes[i], &e))
			continue;
		const bool held = e.parent != SYFS_ROOT && syfs_node_info(fs, e.parent, &up);
		if (pr->kind != SCLIB_SYSEX && (e.type == SYFS_TYPE_PATCH || e.type == SYFS_TYPE_RHYTHM_SET) && held && up.type == SYFS_TYPE_BANK)
		{
			char tag[16] = "";
			syfs_get_str(fs, e.parent, SYFS_PROP_TAG, tag, sizeof(tag));
			/* the JD-990's bank is that machine's alone: its patches are not the board's count */
			if (!strcmp(tag, "3"))
			{
				if (first_jd == SYFS_NO_NODE)
					first_jd = e.parent;
				pr->counts[C_PATCHES_JD990] += e.type == SYFS_TYPE_PATCH && first_jd == e.parent;
				continue;
			}
			const int later = strcmp(tag, "2") != 0, rhythm = e.type == SYFS_TYPE_RHYTHM_SET;
			if (first[later][rhythm] == SYFS_NO_NODE)
				first[later][rhythm] = e.parent;
			in_bank[later][rhythm] += first[later][rhythm] == e.parent;
			continue;
		}
		/* a board's wave's samples are the wave's own, not counted beside it */
		if (e.type == SYFS_TYPE_SAMPLE && held && up.type == SYFS_TYPE_WAVE)
			continue;
		/* a disc's tracks that are audio; its data track is what else is counted */
		int64_t rate = 0;
		if (e.type == SYFS_TYPE_TRACK && !syfs_get_int(fs, nodes[i], SYFS_PROP_RATE, &rate))
			continue;
		const int c = count_of(e.type);
		if (c >= 0)
			pr->counts[c]++;
	}
	free(nodes);
	for (int rhythm = 0; rhythm < 2; rhythm++)
	{
		const bool later = first[1][rhythm] != SYFS_NO_NODE, older = first[0][rhythm] != SYFS_NO_NODE;
		pr->counts[rhythm ? C_RHYTHM_SETS : C_PATCHES] += in_bank[later ? 1 : 0][rhythm];
		pr->counts[rhythm ? C_RHYTHM_SETS_JV880 : C_PATCHES_JV880] = in_bank[older ? 0 : 1][rhythm];
	}
	sclib_image_close(im);
}

static void take(entry_t *e, const probe_t *pr)
{
	e->kind = (uint8_t)pr->kind;
	e->board = (int8_t)pr->board;
	e->format = (int32_t)pr->format;
	e->holds = pr->holds;
	e->system = pr->system;
	e->blank = pr->blank;
	e->read = pr->read;
	memcpy(e->label, pr->label, sizeof(e->label));
	memcpy(e->title, pr->title, sizeof(e->title));
	memcpy(e->card, pr->card, sizeof(e->card));
	memcpy(e->counts, pr->counts, sizeof(e->counts));
}

/* ---------------------------------------------------------------- the cache */

static bool default_cache(char *out, size_t size)
{
	const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
#ifdef _WIN32
	const char *local = getenv("LOCALAPPDATA");
	if (!(xdg && *xdg) && local && *local)
		xdg = local;
#endif
	int n;
	if (xdg && *xdg)
		n = snprintf(out, size, "%s/scemu/library.json", xdg);
	else if (home && *home)
		n = snprintf(out, size, "%s/.cache/scemu/library.json", home);
	else
		return false;
	return n > 0 && (size_t)n < size;
}

static void skip_space(const char **p)
{
	while (**p == ' ' || **p == '\n' || **p == '\r' || **p == '\t' || **p == ',' || **p == ':')
		(*p)++;
}

/* a JSON string into out (cut to its size), the escapes taken */
static bool read_string(const char **p, char *out, size_t size)
{
	skip_space(p);
	if (**p != '"')
		return false;
	size_t n = 0;
	for ((*p)++; **p && **p != '"'; (*p)++)
	{
		char c = **p;
		if (c == '\\')
		{
			c = *++*p;
			if (c == 'n')
				c = '\n';
			else if (c == 't')
				c = '\t';
			else if (c == 'r')
				c = '\r';
			else if (c == 'u')
			{
				unsigned v = 0;
				for (int i = 0; i < 4 && (*p)[1]; i++)
				{
					const char h = *++*p;
					v = v * 16 + (unsigned)(h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
				}
				c = v < 0x80 ? (char)v : '?';
			}
			else if (!c)
				return false;
		}
		if (n + 1 < size)
			out[n++] = c;
	}
	if (size)
		out[n] = 0;
	if (**p != '"')
		return false;
	(*p)++;
	return true;
}

static bool read_number(const char **p, int64_t *v)
{
	skip_space(p);
	char *end;
	*v = strtoll(*p, &end, 10);
	if (end == *p)
		return false;
	*p = end;
	return true;
}

/* the cache's entries, the lock held: { "version", "entries": [[path, size, mtime, kind, board, format, blank, read,
 * holds, system, label, title, card, [counts]], ...] } */
static void cache_read(sclib_t *lib)
{
	size_t size;
	char *text = lib->cache[0] ? (char *)scemu_file_load(lib->cache, &size) : NULL;
	if (!text)
		return;
	const char *p = strstr(text, "\"version\"");
	int64_t v = 0;
	if (!p || (p += 9, !read_number(&p, &v)) || v != CACHE_VERSION || !(p = strstr(p, "\"entries\"")) || !(p = strchr(p, '[')))
	{
		free(text);
		return;
	}
	p++;
	static char path[4096];
	for (;;)
	{
		skip_space(&p);
		if (*p != '[')
			break;
		p++;
		int64_t n[9];
		entry_t e = { 0 };
		bool ok = read_string(&p, path, sizeof(path));
		scgui_path_tidy(path);
		for (int i = 0; ok && i < 9; i++)
			ok = read_number(&p, &n[i]);
		ok = ok && read_string(&p, e.label, sizeof(e.label)) && read_string(&p, e.title, sizeof(e.title))
		     && read_string(&p, e.card, sizeof(e.card));
		skip_space(&p);
		ok = ok && *p == '[';
		if (ok)
			p++;
		for (int i = 0; ok && i < COUNTS; i++)
		{
			int64_t c;
			ok = read_number(&p, &c);
			e.counts[i] = (uint32_t)c;
		}
		skip_space(&p);
		if (!ok || *p != ']')
			break;
		p++;
		skip_space(&p);
		if (*p != ']')
			break;
		p++;
		entry_t *got = find(lib, path) ? NULL : add(lib, path);
		if (got)
		{
			char *kept = got->path;
			*got = e;
			got->path = kept;
			got->size = (uint64_t)n[0];
			got->mtime = n[1];
			got->kind = (uint8_t)n[2];
			got->board = (int8_t)n[3];
			got->format = (int32_t)n[4];
			got->blank = n[5] != 0;
			got->read = n[6] != 0;
			got->holds = (uint64_t)n[7];
			got->system = (char)n[8];
			got->seen = true;
			/* (a Korg's of 64 KB looked at again: an older cache has battery memories among the cards) */
			if (got->kind == SCLIB_RAM_CARD && got->size == 65536 && (got->format == SYFS_FORMAT_KORG_M1 || got->format == SYFS_FORMAT_KORG_01W))
				got->read = false;
		}
	}
	free(text);
	touched(lib, true);
}

static void put_str(FILE *f, const char *s)
{
	fputc('"', f);
	for (; *s; s++)
	{
		const unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

static void make_dirs(const char *path)
{
	char dir[1024];
	snprintf(dir, sizeof(dir), "%s", path);
	for (char *s = dir + 1; *s; s++)
		if (*s == '/')
		{
			*s = 0;
#ifdef _WIN32
			_mkdir(dir);
#else
			mkdir(dir, 0755);
#endif
			*s = '/';
		}
}

/* the entries into the cache through a temp file beside it, the lock held */
static void cache_write(sclib_t *lib)
{
	if (!lib->cache[0])
		return;
	char tmp[1100];
	snprintf(tmp, sizeof(tmp), "%s.tmp", lib->cache);
	make_dirs(lib->cache);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return;
	fprintf(f, "{\"version\":%d,\"entries\":[\n", CACHE_VERSION);
	for (size_t i = 0; i < lib->count; i++)
	{
		const entry_t *e = &lib->entries[i];
		fputc('[', f);
		put_str(f, e->path);
		fprintf(f, ",%llu,%lld,%d,%d,%d,%d,%d,%llu,%d,", (unsigned long long)e->size, (long long)e->mtime, e->kind, e->board, e->format,
		        e->blank, e->read, (unsigned long long)e->holds, e->system);
		put_str(f, e->label);
		fputc(',', f);
		put_str(f, e->title);
		fputc(',', f);
		put_str(f, e->card);
		fputs(",[", f);
		for (int c = 0; c < COUNTS; c++)
			fprintf(f, "%s%u", c ? "," : "", e->counts[c]);
		fprintf(f, "]]%s\n", i + 1 < lib->count ? "," : "");
	}
	fputs("]}\n", f);
	if (fclose(f) || !core::replace_file(tmp, lib->cache))
		remove(tmp);
}

/* ---------------------------------------------------------------- the pass */

/* a file a profile names, and how it uses it */
typedef struct named
{
	char path[1024];
	sclib_kind_t as;
	char profile[128];
} named_t;

static void name_one(named_t **list, size_t *n, size_t *cap, const scgui_profile_t *p, const char *value, sclib_kind_t as)
{
	if (!value[0])
		return;
	if (*n == *cap)
	{
		const size_t grown_cap = *cap ? *cap * 2 : 64;
		named_t *grown = (named_t *)realloc(*list, grown_cap * sizeof(*grown));
		if (!grown)
			return;
		*list = grown;
		*cap = grown_cap;
	}
	named_t *x = &(*list)[(*n)++];
	scgui_profile_place(p, value, x->path, sizeof(x->path));
	x->as = as;
	snprintf(x->profile, sizeof(x->profile), "%s", p->name);
}

/* every profile's media: its boards and PCM card, its card, its SCSI units, its floppy and system disk */
static size_t profiles_named(named_t **out)
{
	static char names[16384];
	named_t *list = NULL;
	size_t n = 0, cap = 0;
	scgui_profile_list(names, sizeof(names));
	scgui_profile_t *p = (scgui_profile_t *)malloc(sizeof(*p));
	for (char *save = NULL, *name = strtok_r(names, "\n", &save); p && name; name = strtok_r(NULL, "\n", &save))
	{
		char path[1024], err[512];
		if (!scgui_profile_file(name, path, sizeof(path)) || !scgui_profile_load_any(p, path, err, sizeof(err)))
			continue;
		for (int i = 0; i < SCGUI_BOARDS; i++)
			name_one(&list, &n, &cap, p, p->board[i], SCLIB_BOARD);
		name_one(&list, &n, &cap, p, p->pcm_card, SCLIB_BOARD);
		const scemu_model_info_t *info = scemu_model_info(p->model);
		const char *card = info && info->sockets.data_card_kind ? info->sockets.data_card_kind : "";
		name_one(&list, &n, &cap, p, p->data_card, !strcmp(card, "SmartMedia") ? SCLIB_SMARTMEDIA : SCLIB_RAM_CARD);
		for (int id = 0; id < SCGUI_SCSI_IDS; id++)
		{
			const char *u = p->scsi[id];
			if (!strncasecmp(u, "cd:", 3))
				name_one(&list, &n, &cap, p, u + 3, SCLIB_CD);
			else if (!strncasecmp(u, "hd:", 3) || !strncasecmp(u, "mo:", 3))
				name_one(&list, &n, &cap, p, u + 3, SCLIB_DISK);
			else if (!strncasecmp(u, "syquest:", 8))
				name_one(&list, &n, &cap, p, u + 8, SCLIB_DISK);
			else if (strcasecmp(u, "cd") && strcasecmp(u, "hd") && strcasecmp(u, "mo") && strcasecmp(u, "syquest"))
				name_one(&list, &n, &cap, p, u, ext_in(u, CD_EXTS) || ext_in(u, CUE_EXTS) ? SCLIB_CD : SCLIB_DISK);
		}
		name_one(&list, &n, &cap, p, p->floppy, SCLIB_FLOPPY);
		name_one(&list, &n, &cap, p, p->system_disk, SCLIB_FLOPPY);
	}
	free(p);
	*out = list;
	return n;
}

/* the files seen in this pass by device and inode, each once */
typedef struct seen_set
{
	uint64_t *keys;
	size_t cap, n;
} seen_set_t;

static bool seen_add(seen_set_t *s, scemu_file_id_t id)
{
	if (s->n * 2 + 2 > s->cap)
	{
		const size_t cap = s->cap ? s->cap * 2 : 1024;
		uint64_t *keys = (uint64_t *)calloc(cap * 2, sizeof(*keys));
		if (!keys)
			return true;
		for (size_t i = 0; i < s->cap; i++)
			if (s->keys[2 * i] | s->keys[2 * i + 1])
			{
				size_t j = (s->keys[2 * i] * 31 + s->keys[2 * i + 1]) & (cap - 1);
				while (keys[2 * j] | keys[2 * j + 1])
					j = (j + 1) & (cap - 1);
				keys[2 * j] = s->keys[2 * i];
				keys[2 * j + 1] = s->keys[2 * i + 1];
			}
		free(s->keys);
		s->keys = keys;
		s->cap = cap;
	}
	const uint64_t a = id.dev + 1, b = id.ino;
	size_t j = (a * 31 + b) & (s->cap - 1);
	for (; s->keys[2 * j] | s->keys[2 * j + 1]; j = (j + 1) & (s->cap - 1))
		if (s->keys[2 * j] == a && s->keys[2 * j + 1] == b)
			return false;
	s->keys[2 * j] = a;
	s->keys[2 * j + 1] = b;
	s->n++;
	return true;
}

typedef struct pass
{
	sclib_t *lib;
	seen_set_t files, dirs;
	named_t *named;
	size_t named_count;
} pass_t;

/* a pause in proportion to the work since `from`, cut short by a stop; false once stopping */
static bool rest(sclib_t *lib, const struct timespec *from)
{
	struct timespec now, until;
	clock_gettime(CLOCK_MONOTONIC, &now);
	const double busy = seconds(from, &now), pause = busy * (PASS_SHARE - 1);
	clock_gettime(CLOCK_REALTIME, &until);
	const long long ns = (long long)until.tv_nsec + (long long)(pause * 1e9);
	until.tv_sec += (time_t)(ns / 1000000000);
	until.tv_nsec = (long)(ns % 1000000000);
	pthread_mutex_lock(&lib->lock);
	if (pause > 0.0001)
		while (!lib->stop && pthread_cond_timedwait(&lib->wake, &lib->lock, &until) != ETIMEDOUT)
			;
	const bool go = !lib->stop;
	pthread_mutex_unlock(&lib->lock);
	return go;
}

/* how a profile uses a path, NONE where none names it */
static sclib_kind_t use_of(const pass_t *ps, const char *path)
{
	for (size_t i = 0; i < ps->named_count; i++)
		if (!strcmp(ps->named[i].path, path))
			return ps->named[i].as;
	return SCLIB_NONE;
}

/* one file met: kept as it was where unchanged, else looked at again */
static void meet(pass_t *ps, const char *path, const struct stat *st)
{
	sclib_t *lib = ps->lib;
	if (!seen_add(&ps->files, scemu_file_id(path, st)))
		return;
	pthread_mutex_lock(&lib->lock);
	entry_t *e = find(lib, path);
	const bool same = e && e->size == (uint64_t)st->st_size && e->mtime == (int64_t)st->st_mtime;
	if (e)
		e->seen = true;
	pthread_mutex_unlock(&lib->lock);
	if (same)
		return;
	const sclib_kind_t as = use_of(ps, path);
	/* (a file that may be a board and is none is kept as that, for the next look) */
	if (!e && as == SCLIB_NONE && !floppy_size((uint64_t)st->st_size)
	    && !smartmedia_size((uint64_t)st->st_size) && !(ext_in(path, DISK_EXTS) && st->st_size >= 1048576)
	    && !ext_in(path, CUE_EXTS) && !ext_in(path, HFE_EXTS) && !(ext_in(path, SYSEX_EXTS) && (st->st_size >= 12 || !st->st_size) && st->st_size <= SYSEX_MAX)
	    && !(ext_in(path, CARD_EXTS) && (st->st_size == 32768 || st->st_size == 65536))
	    && !((ext_in(path, THIN_EXTS) || ext_in(path, VHD_EXTS)) && st->st_size >= 1024)
	    && !scemu_board_candidate(path, (uint64_t)st->st_size))
		return;
	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	probe_t pr;
	probe_file(lib, path, (uint64_t)st->st_size, as, &pr);
	pthread_mutex_lock(&lib->lock);
	const bool fresh = !(e = find(lib, path));
	if (fresh)
		e = add(lib, path);
	if (e)
	{
		take(e, &pr);
		e->size = (uint64_t)st->st_size;
		e->mtime = (int64_t)st->st_mtime;
		e->seen = true;
		/* (one that is no medium changes nothing listed, and its header took no time to rest from) */
		if (fresh && pr.kind == SCLIB_NONE)
			lib->changed = true;
		else
			touched(lib, false);
	}
	pthread_mutex_unlock(&lib->lock);
	if (!fresh || pr.kind != SCLIB_NONE)
		rest(lib, &t0);
}

static void walk(pass_t *ps, const char *dir, int depth)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct stat st;
	if (stat(dir, &st) || !seen_add(&ps->dirs, scemu_file_id(dir, &st)))
	{
		closedir(d);
		return;
	}
	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	char **subdirs = NULL;
	size_t n_sub = 0, cap_sub = 0;
	for (struct dirent *de; (de = readdir(d)) && !ps->lib->stop;)
	{
		if (de->d_name[0] == '.')
			continue;
		char path[4096];
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= sizeof(path) || stat(path, &st))
			continue;
		if (S_ISDIR(st.st_mode))
		{
			if (depth > 1)
			{
				if (n_sub == cap_sub)
				{
					cap_sub = cap_sub ? cap_sub * 2 : 16;
					char **grown = (char * *)(char * *)realloc(subdirs, cap_sub * sizeof(*grown));
					if (!grown)
						break;
					subdirs = grown;
				}
				subdirs[n_sub++] = strdup(path);
			}
		}
		else if (S_ISREG(st.st_mode))
			meet(ps, path, &st);
	}
	closedir(d);
	rest(ps->lib, &t0);
	for (size_t i = 0; i < n_sub; i++)
	{
		if (subdirs[i] && !ps->lib->stop)
			walk(ps, subdirs[i], depth - 1);
		free(subdirs[i]);
	}
	free(subdirs);
}

/* each entry's profiles, the lock held */
static void mark_named(pass_t *ps)
{
	sclib_t *lib = ps->lib;
	for (size_t i = 0; i < lib->count; i++)
	{
		free(lib->entries[i].profiles);
		lib->entries[i].profiles = NULL;
		lib->entries[i].named = false;
	}
	for (size_t i = 0; i < ps->named_count; i++)
	{
		entry_t *e = find(lib, ps->named[i].path);
		if (!e)
			continue;
		e->named = true;
		const size_t had = e->profiles ? strlen(e->profiles) : 0;
		bool dup = false;
		for (const char *s = e->profiles; s && *s && !dup;)
		{
			const size_t len = strcspn(s, "\n");
			dup = len == strlen(ps->named[i].profile) && !strncmp(s, ps->named[i].profile, len);
			s += len + (s[len] ? 1 : 0);
		}
		if (dup)
			continue;
		char *grown = (char *)realloc(e->profiles, had + strlen(ps->named[i].profile) + 2);
		if (!grown)
			continue;
		e->profiles = grown;
		sprintf(e->profiles + had, "%s%s", had ? "\n" : "", ps->named[i].profile);
	}
}

static void pass_run(sclib_t *lib)
{
	pass_t ps = { .lib = lib };
	ps.named_count = profiles_named(&ps.named);
	pthread_mutex_lock(&lib->lock);
	for (size_t i = 0; i < lib->count; i++)
		lib->entries[i].seen = false;
	char roots[SCLIB_ROOTS][1024];
	const int root_count = lib->root_count;
	memcpy(roots, lib->roots, sizeof(roots));
	pthread_mutex_unlock(&lib->lock);
	for (int r = 0; r < root_count && !lib->stop; r++)
		walk(&ps, roots[r], DEPTH);
	/* the files the profiles name, wherever they are */
	for (size_t i = 0; i < ps.named_count && !lib->stop; i++)
	{
		struct stat st;
		if (!stat(ps.named[i].path, &st) && S_ISREG(st.st_mode))
		{
			const scemu_file_id_t id = scemu_file_id(ps.named[i].path, &st);
			if (seen_add(&ps.files, id))
			{
				ps.files.n--;
				for (size_t j = 0; j < ps.files.cap; j++)
					if (ps.files.keys[2 * j] == id.dev + 1 && ps.files.keys[2 * j + 1] == id.ino)
						ps.files.keys[2 * j] = ps.files.keys[2 * j + 1] = 0;
				meet(&ps, ps.named[i].path, &st);
			}
			else
			{
				/* found by the walk under another spelling: the profile's is the one the pages compare */
				pthread_mutex_lock(&lib->lock);
				if (!find(lib, ps.named[i].path))
					for (size_t j = 0; j < lib->count; j++)
					{
						entry_t *e = &lib->entries[j];
						if (e->seen && scemu_same_file(e->path, ps.named[i].path))
						{
							char *path = strdup(ps.named[i].path);
							if (path)
							{
								free(e->path);
								e->path = path;
								rehash(lib);
							}
							break;
						}
					}
				pthread_mutex_unlock(&lib->lock);
			}
		}
	}
	pthread_mutex_lock(&lib->lock);
	if (!lib->stop)
	{
		if (drop_unseen(lib))
			touched(lib, false);
		mark_named(&ps);
		touched(lib, false);
	}
	pthread_mutex_unlock(&lib->lock);
	free(ps.named);
	free(ps.files.keys);
	free(ps.dirs.keys);
	/* the second pass: what each entry the first could not count holds */
	for (size_t i = 0; !lib->stop; i++)
	{
		char path[4096];
		probe_t pr;
		pthread_mutex_lock(&lib->lock);
		while (i < lib->count && lib->entries[i].read)
			i++;
		const bool more = i < lib->count;
		if (more)
		{
			const entry_t *e = &lib->entries[i];
			snprintf(path, sizeof(path), "%s", e->path);
			memset(&pr, 0, sizeof(pr));
			pr.kind = (sclib_kind_t)e->kind;
			memcpy(pr.label, e->label, sizeof(pr.label));
		}
		pthread_mutex_unlock(&lib->lock);
		if (!more)
			break;
		struct timespec t0;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		count_file(lib, path, &pr);
		pthread_mutex_lock(&lib->lock);
		entry_t *e = find(lib, path);
		if (e)
		{
			e->read = true;
			memcpy(e->counts, pr.counts, sizeof(e->counts));
			if (e->kind != SCLIB_BOARD)
				memcpy(e->label, pr.label, sizeof(e->label));
			if (e->kind == SCLIB_RAM_CARD && pr.format > 0)
				e->format = (int32_t)pr.format;
			if (pr.kind == SCLIB_NONE && !e->named)
				e->kind = SCLIB_NONE;
			touched(lib, false);
		}
		pthread_mutex_unlock(&lib->lock);
		rest(lib, &t0);
	}
	pthread_mutex_lock(&lib->lock);
	if (!lib->stop)
	{
		lib->read_at = (int64_t)time(NULL);
		cache_write(lib);
		touched(lib, true);
	}
	pthread_mutex_unlock(&lib->lock);
}

static void lowest_priority(void)
{
#if defined(__linux__) && defined(SCHED_IDLE)
	struct sched_param sp = { 0 };
	pthread_setschedparam(pthread_self(), SCHED_IDLE, &sp);
#elif defined(_WIN32)
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
#endif
}

static void *pass_thread(void *user)
{
	sclib_t *lib = (sclib_t *)user;
	lowest_priority();
	pthread_mutex_lock(&lib->lock);
	for (;;)
	{
		while (!lib->wanted && !lib->stop)
			pthread_cond_wait(&lib->wake, &lib->lock);
		if (lib->stop)
			break;
		lib->wanted = false;
		lib->running = true;
		pthread_mutex_unlock(&lib->lock);
		pass_run(lib);
		pthread_mutex_lock(&lib->lock);
		lib->running = false;
		pthread_cond_broadcast(&lib->wake);
	}
	lib->running = false;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
	return NULL;
}

/* ---------------------------------------------------------------- copies and new images */

/* one file taken into the index at once, without a pass: probed, counted, and its generation told */
static void index_now(sclib_t *lib, const char *path)
{
	struct stat st;
	char tidy[1024];
	snprintf(tidy, sizeof(tidy), "%s", path);
	scgui_path_tidy(tidy);
	if (stat(tidy, &st) || !S_ISREG(st.st_mode))
		return;
	probe_t pr;
	probe_file(lib, tidy, (uint64_t)st.st_size, SCLIB_NONE, &pr);
	if (!pr.read)
		count_file(lib, tidy, &pr);
	pthread_mutex_lock(&lib->lock);
	entry_t *e = find(lib, tidy);
	if (!e)
		e = add(lib, tidy);
	if (e)
	{
		char *profiles = e->profiles;
		const bool named = e->named;
		take(e, &pr);
		e->size = (uint64_t)st.st_size;
		e->mtime = (int64_t)st.st_mtime;
		e->seen = true;
		e->profiles = profiles;
		e->named = named;
		touched(lib, true);
	}
	pthread_mutex_unlock(&lib->lock);
}

static void *copy_thread(void *user)
{
	sclib_t *lib = (sclib_t *)user;
	char err[1100] = "";
	FILE *in = fopen(lib->copy_from, "rb"), *out = NULL;
	if (!in)
		snprintf(err, sizeof(err), "%s cannot be read", lib->copy_from);
	else if (!(out = fopen(lib->copy_to, "wb")))
		snprintf(err, sizeof(err), "%s cannot be written", lib->copy_to);
	static char buf[1 << 20];
	for (size_t n; !err[0] && !lib->stop && (n = fread(buf, 1, sizeof(buf), in));)
	{
		if (fwrite(buf, 1, n, out) != n)
			snprintf(err, sizeof(err), "%s: the disk is full, or would not take it", lib->copy_to);
		pthread_mutex_lock(&lib->lock);
		lib->copy_done += n;
		pthread_mutex_unlock(&lib->lock);
	}
	if (in && ferror(in) && !err[0])
		snprintf(err, sizeof(err), "%s could not be read whole", lib->copy_from);
	if (in)
		fclose(in);
	if (out && fclose(out) && !err[0])
		snprintf(err, sizeof(err), "%s cannot be written", lib->copy_to);
	if ((err[0] || lib->stop) && out)
		remove(lib->copy_to);
	if (!err[0])
		index_now(lib, lib->copy_to);
	pthread_mutex_lock(&lib->lock);
	snprintf(lib->copy_error, sizeof(lib->copy_error), "%s", err);
	lib->copying = false;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
	return NULL;
}

static size_t file_write(void *user, uint64_t offset, const void *buf, size_t n)
{
	FILE *f = (FILE *)user;
	if (fseeko(f, (off_t)offset, SEEK_SET))
		return 0;
	return fwrite(buf, 1, n, f);
}

/* a job done: its error told, or the file it made taken into the index */
static void job_end(sclib_t *lib, const char *err, bool index)
{
	if ((err[0] || lib->stop))
		remove(lib->copy_to);
	else if (index)
		index_now(lib, lib->copy_to);
	pthread_mutex_lock(&lib->lock);
	snprintf(lib->copy_error, sizeof(lib->copy_error), "%s", err);
	lib->copying = false;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
}

/* one entry of an image written out as a file: its own bytes, or its wave as a WAV file */
static void *export_thread(void *user)
{
	sclib_t *lib = (sclib_t *)user;
	char err[1100] = "", why[256] = "";
	sclib_image_t *im = sclib_image_open(lib->copy_from, why, sizeof(why));
	FILE *out = NULL;
	if (!im)
		snprintf(err, sizeof(err), "%s: %s", lib->copy_from, why[0] ? why : "cannot be read");
	else
	{
		/* the entry by its place among the image's nodes, as the contents pane counts them */
		syfs_image *fs = im->fs;
		const syfs_key as = syfs_key_of(lib->job_as);
		const size_t count = syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, NULL, 0);
		syfs_node *nodes = (syfs_node *)malloc((count ? count : 1) * sizeof(*nodes));
		const size_t listed = nodes ? syfs_list(fs, SYFS_ROOT, SYFS_REL_ALL, nodes, count) : 0;
		const syfs_node n = lib->job_index >= 0 && (size_t)lib->job_index < listed && (size_t)lib->job_index < count ? nodes[lib->job_index] : SYFS_NO_NODE;
		free(nodes);
		const size_t total = n == SYFS_NO_NODE ? 0 : syfs_read(fs, n, as, 0, NULL, 0);
		pthread_mutex_lock(&lib->lock);
		lib->copy_total = total;
		pthread_mutex_unlock(&lib->lock);
		static uint8_t buf[1 << 18];
		if (!total)
			snprintf(err, sizeof(err), "nothing there to write as %s", lib->job_as);
		else if (!(out = fopen(lib->copy_to, "wb")))
			snprintf(err, sizeof(err), "%s cannot be written", lib->copy_to);
		for (size_t at = 0, got; !err[0] && !lib->stop && at < total; at += got)
		{
			/* a file whose chain breaks is written as far as it reads */
			if (!(got = syfs_read(fs, n, as, at, buf, sizeof(buf))))
				break;
			if (fwrite(buf, 1, got, out) != got)
				snprintf(err, sizeof(err), "%s: the disk is full, or would not take it", lib->copy_to);
			pthread_mutex_lock(&lib->lock);
			lib->copy_done = at + got;
			pthread_mutex_unlock(&lib->lock);
		}
		sclib_image_close(im);
	}
	if (out && fclose(out) && !err[0])
		snprintf(err, sizeof(err), "%s cannot be written", lib->copy_to);
	job_end(lib, err, false);
	return NULL;
}

/* a format's empty volume written over the blank image at path */
static bool format_image(const char *path, const char *format, const char *label, char *err, size_t err_size)
{
	FILE *f = fopen(path, "r+b");
	if (!f)
		return snprintf(err, err_size, "%s cannot be written", path), false;
	/* the volume goes where the image's sectors are: in the file as it lies, or inside its VHD */
	fseeko(f, 0, SEEK_END);
	const syfs_io file = { f, file_read, file_write, (uint64_t)ftello(f), NULL, NULL };
	syfs_image *im = syfs_open(&file, NULL, 0);
	syfs_io io = file;
	if (im)
		syfs_image_io(im, &io);
	char why[256] = "";
	const bool floppy = !strcmp(format, "dos") || !strcmp(format, "s760fd") || !strcmp(format, "s770fd");
	const syfs_key made = !strcmp(format, "s760") || !strcmp(format, "s760fd") ? SYFS_FORMAT_S760
	                    : !strcmp(format, "s770") || !strcmp(format, "s770fd") ? SYFS_FORMAT_S770
	                    : !strcmp(format, "fat") || !strcmp(format, "dos") ? SYFS_FORMAT_FAT : SYFS_NONE;
	const int ok = made ? syfs_create(&io, made, floppy ? SYFS_MEDIUM_FLOPPY : SYFS_MEDIUM_DISK, NULL, label && label[0] ? label : NULL, why, sizeof(why))
	                    : (snprintf(why, sizeof(why), "no format %s", format), 0);
	if (im)
		syfs_close(im);
	if (fclose(f) && ok)
		return snprintf(err, err_size, "%s cannot be written", path), false;
	if (!ok)
		snprintf(err, err_size, "%s", why);
	return ok != 0;
}

static void *make_thread(void *user)
{
	sclib_t *lib = (sclib_t *)user;
	char err[1100] = "";
	const char *path = lib->copy_to, *format = lib->make_format;
	bool made = false;
	if (!strcmp(format, "card") || !strcmp(format, "cardfat"))
	{
		/* the model's own blank card, or a SmartMedia card of the megabytes asked for, blank or formatted */
		size_t size = 0;
		char why[256] = "the model has no card slot";
		void *image = lib->copy_total ? scemu_smartmedia_make((unsigned)(lib->copy_total / 1048576), format[4] != 0, lib->make_label, &size,
		                                                      why, sizeof(why))
		                              : format[4] ? NULL : scemu_data_card_blank(lib->make_model, &size);
		made = image && scemu_card_save(path, image, size);
		if (!image)
			snprintf(err, sizeof(err), "%s", why);
		else if (!made)
			snprintf(err, sizeof(err), "%s cannot be written", path);
		free(image);
	}
	else
	{
		const bool floppy = !strcmp(format, "floppy") || !strcmp(format, "dos") || !strcmp(format, "s760fd") || !strcmp(format, "s770fd");
		made = floppy ? scemu_floppy_create(path, (unsigned)(lib->copy_total / 1024), err, sizeof(err))
		              : scemu_disk_create(path, (unsigned)(lib->copy_total / 1048576), err, sizeof(err));
		if (made && strcmp(format, "floppy") && strcmp(format, "disk"))
			format_image(path, format, lib->make_label, err, sizeof(err));
	}
	if (err[0] && made)
		remove(path);
	if (!err[0])
		index_now(lib, path);
	pthread_mutex_lock(&lib->lock);
	snprintf(lib->copy_error, sizeof(lib->copy_error), "%s", err);
	if (!err[0])
		snprintf(lib->made, sizeof(lib->made), "%s", path);
	lib->making = false;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
	return NULL;
}

/* the thread for a copy or a new image, once the one before has ended */
static bool start_job(sclib_t *lib, void *(*run)(void *), char *err, size_t err_size)
{
	if (lib->copier_started)
		pthread_join(lib->copier, NULL);
	lib->copier_started = pthread_create(&lib->copier, NULL, run, lib) == 0;
	return lib->copier_started || (snprintf(err, err_size, "no thread for it"), false);
}

bool sclib_make(sclib_t *lib, const char *path, const char *format, uint64_t bytes, const char *model, const char *label, char *err,
                size_t err_size)
{
	static const char *const FORMATS[] = { "disk", "floppy", "card", "cardfat", "s760", "s770", "fat", "dos", "s760fd", "s770fd", NULL };
	bool known = false;
	for (int i = 0; FORMATS[i]; i++)
		known = known || !strcmp(format, FORMATS[i]);
	if (!known)
		return snprintf(err, err_size, "no format %s here", format), false;
	struct stat st;
	if (!stat(path, &st))
		return snprintf(err, err_size, "%s: there is a file there already", path), false;
	pthread_mutex_lock(&lib->lock);
	const bool busy = lib->copying || lib->making;
	pthread_mutex_unlock(&lib->lock);
	if (busy)
		return snprintf(err, err_size, "a copy or a new image is under way"), false;
	snprintf(lib->copy_to, sizeof(lib->copy_to), "%s", path);
	snprintf(lib->make_format, sizeof(lib->make_format), "%s", format);
	snprintf(lib->make_model, sizeof(lib->make_model), "%s", model ? model : "");
	snprintf(lib->make_label, sizeof(lib->make_label), "%s", label ? label : "");
	lib->copy_error[0] = lib->made[0] = 0;
	lib->copy_done = 0;
	lib->copy_total = bytes;
	lib->making = true;
	if (!start_job(lib, make_thread, err, err_size))
	{
		lib->making = false;
		return false;
	}
	return true;
}

bool sclib_copy(sclib_t *lib, const char *from, const char *to, char *err, size_t err_size)
{
	struct stat st;
	if (stat(from, &st) || !S_ISREG(st.st_mode))
		return snprintf(err, err_size, "%s is not there", from), false;
	if (!stat(to, &st))
		return snprintf(err, err_size, "%s: there is a file there already", to), false;
	pthread_mutex_lock(&lib->lock);
	const bool busy = lib->copying || lib->making;
	pthread_mutex_unlock(&lib->lock);
	if (busy)
		return snprintf(err, err_size, "a copy or a new image is under way"), false;
	stat(from, &st);
	snprintf(lib->copy_from, sizeof(lib->copy_from), "%s", from);
	snprintf(lib->copy_to, sizeof(lib->copy_to), "%s", to);
	lib->copy_error[0] = lib->made[0] = 0;
	lib->copy_done = 0;
	lib->copy_total = (uint64_t)st.st_size;
	lib->copying = true;
	if (!start_job(lib, copy_thread, err, err_size))
	{
		lib->copying = false;
		return false;
	}
	return true;
}

/* ---------------------------------------------------------------- the interface */

/* a job from one file to a new one, begun: false with why where either file or the thread stands in the way */
static bool job_start(sclib_t *lib, void *(*run)(void *), const char *from, const char *to, const char *as, long index, char *err, size_t err_size)
{
	struct stat st;
	if (stat(from, &st) || !S_ISREG(st.st_mode))
		return snprintf(err, err_size, "%s is not there", from), false;
	const uint64_t bytes = (uint64_t)st.st_size;
	if (!stat(to, &st))
		return snprintf(err, err_size, "%s: there is a file there already", to), false;
	pthread_mutex_lock(&lib->lock);
	const bool busy = lib->copying || lib->making;
	pthread_mutex_unlock(&lib->lock);
	if (busy)
		return snprintf(err, err_size, "a copy or a new image is under way"), false;
	snprintf(lib->copy_from, sizeof(lib->copy_from), "%s", from);
	snprintf(lib->copy_to, sizeof(lib->copy_to), "%s", to);
	snprintf(lib->job_as, sizeof(lib->job_as), "%s", as);
	lib->job_index = index;
	lib->copy_error[0] = lib->made[0] = 0;
	lib->copy_done = 0;
	lib->copy_total = bytes;
	lib->copying = true;
	if (!start_job(lib, run, err, err_size))
	{
		lib->copying = false;
		return false;
	}
	return true;
}

bool sclib_export(sclib_t *lib, const char *image, long index, const char *as, const char *to, char *err, size_t err_size)
{
	if (strcmp(as, "wav") && strcmp(as, "raw"))
		return snprintf(err, err_size, "wav or raw"), false;
	return job_start(lib, export_thread, image, to, as, index, err, err_size);
}

sclib_t *sclib_create(const char *cache_path)
{
	sclib_t *lib = (sclib_t *)calloc(1, sizeof(*lib));
	if (!lib)
		return NULL;
	pthread_mutex_init(&lib->lock, NULL);
	pthread_cond_init(&lib->wake, NULL);
	if (!cache_path)
		default_cache(lib->cache, sizeof(lib->cache));
	else
		snprintf(lib->cache, sizeof(lib->cache), "%s", cache_path);
	rehash(lib);
	pthread_mutex_lock(&lib->lock);
	cache_read(lib);
	pthread_mutex_unlock(&lib->lock);
	lib->started = pthread_create(&lib->thread, NULL, pass_thread, lib) == 0;
	return lib;
}

void sclib_destroy(sclib_t *lib)
{
	if (!lib)
		return;
	pthread_mutex_lock(&lib->lock);
	lib->stop = true;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
	if (lib->started)
		pthread_join(lib->thread, NULL);
	if (lib->copier_started)
		pthread_join(lib->copier, NULL);
	for (size_t i = 0; i < lib->count; i++)
	{
		free(lib->entries[i].path);
		free(lib->entries[i].profiles);
	}
	free(lib->entries);
	free(lib->slots);
	pthread_cond_destroy(&lib->wake);
	pthread_mutex_destroy(&lib->lock);
	free(lib);
}

void sclib_scan(sclib_t *lib)
{
	pthread_mutex_lock(&lib->lock);
	lib->wanted = true;
	pthread_cond_broadcast(&lib->wake);
	pthread_mutex_unlock(&lib->lock);
}

void sclib_wait(sclib_t *lib)
{
	pthread_mutex_lock(&lib->lock);
	while ((lib->wanted || lib->running) && lib->started && !lib->stop)
		pthread_cond_wait(&lib->wake, &lib->lock);
	pthread_mutex_unlock(&lib->lock);
}

void sclib_set_roots(sclib_t *lib, const char *const *roots, int count)
{
	char now[SCLIB_ROOTS][1024];
	int n = 0;
	for (int i = 0; i < count && n < SCLIB_ROOTS; i++)
	{
		if (!roots[i] || !roots[i][0])
			continue;
		snprintf(now[n], sizeof(now[0]), "%s", roots[i]);
		scgui_path_tidy(now[n]);
		bool dup = false;
		for (int j = 0; j < n && !dup; j++)
			dup = !strcmp(now[j], now[n]);
		if (!dup)
			n++;
	}
	pthread_mutex_lock(&lib->lock);
	bool same = n == lib->root_count;
	for (int i = 0; i < n && same; i++)
		same = !strcmp(now[i], lib->roots[i]);
	if (!same)
	{
		memset(lib->roots, 0, sizeof(lib->roots));
		memcpy(lib->roots, now, (size_t)n * sizeof(now[0]));
		lib->root_count = n;
		lib->wanted = true;
		pthread_cond_broadcast(&lib->wake);
	}
	pthread_mutex_unlock(&lib->lock);
}

void sclib_set_sets(sclib_t *lib, const char *dir)
{
	pthread_mutex_lock(&lib->lock);
	snprintf(lib->sets, sizeof(lib->sets), "%s", dir ? dir : "");
	pthread_mutex_unlock(&lib->lock);
}

int sclib_roots_of(const scgui_settings_t *s, const scgui_profile_t *p, char roots[][1024], int max)
{
	int n = 0;
	for (int i = 0; i < s->sample_count && n < max; i++)
		scgui_settings_place(s->samples[i], roots[n++], 1024);
	if (n < max)
		n += scgui_sysex_dirs(s, roots + n, max - n);
	if (n < max)
		scgui_settings_board_dir(s, roots[n++], 1024);
	if (n < max)
		scgui_settings_roms(s, roots[n++], 1024);
	if (n < max && scgui_cards_dir(roots[n], 1024))
		n++;
	if (n < max && scgui_disks_dir(roots[n], 1024))
		n++;
	if (p && p->path[0] && n + 2 <= max)
	{
		scgui_profile_board_dir(p, s, roots[n++], 1024);
		snprintf(roots[n], 1024, "%s", p->path);
		char *slash = strrchr(roots[n], '/');
		if (slash)
		{
			*slash = 0;
			n++;
		}
	}
	return n;
}

void sclib_state(sclib_t *lib, sclib_state_t *out)
{
	memset(out, 0, sizeof(*out));
	pthread_mutex_lock(&lib->lock);
	out->generation = lib->generation;
	out->scanning = lib->running || lib->wanted;
	for (size_t i = 0; i < lib->count; i++)
		if (lib->entries[i].kind != SCLIB_NONE)
		{
			out->total++;
			out->done += lib->entries[i].read;
		}
	out->read_at = lib->read_at;
	out->opened = lib->opened;
	pthread_mutex_unlock(&lib->lock);
}

void sclib_put_state(sclib_t *lib, sctext_t *t)
{
	sclib_state_t st;
	sclib_state(lib, &st);
	sctext_put(t, "{\"generation\":%u,\"scanning\":%s,\"done\":%u,\"total\":%u,\"read_at\":%lld", st.generation,
	           st.scanning ? "true" : "false", st.done, st.total, (long long)st.read_at);
	pthread_mutex_lock(&lib->lock);
	sctext_put(t, ",\"roots\":%d", lib->root_count);
	if (lib->copying)
		sctext_put(t, ",\"copying\":{\"done\":%llu,\"total\":%llu}", (unsigned long long)lib->copy_done, (unsigned long long)lib->copy_total);
	else if (lib->making)
		sctext_put(t, ",\"making\":true");
	else if (lib->copy_error[0])
	{
		sctext_put(t, ",\"copy_error\":");
		sctext_str(t, lib->copy_error);
	}
	else if (lib->made[0])
	{
		sctext_put(t, ",\"made\":");
		sctext_str(t, lib->made);
	}
	sctext_put(t, ",\"formats\":true");
	pthread_mutex_unlock(&lib->lock);
	sctext_put(t, "}");
}

/* ---------------------------------------------------------------- the pages */

bool sclib_system_disk(const uint8_t *s0, size_t n, sclib_system_t *out)
{
	memset(out, 0, sizeof(*out));
	if (n < 0x40 || memcmp(s0, "\0\0\0\0S770 MR25A", 15) || (s0[0x0F] != 'P' && s0[0x0F] != '0' && s0[0x0F] != '1'))
		return false;
	char line[33];
	for (int i = 0; i < 32; i++)
		line[i] = s0[0x20 + i] >= 32 && s0[0x20 + i] < 127 ? (char)s0[0x20 + i] : ' ';
	line[32] = 0;
	char *ver = strstr(line, "Ver.");
	if (ver)
	{
		const char *v = ver + 4;
		while (*v == ' ')
			v++;
		int k = 0;
		while (k < 7 && v[k] && v[k] != ' ')
			out->version[k] = v[k], k++;
		*ver = 0;
	}
	const char *a = line;
	while (*a == ' ')
		a++;
	snprintf(out->name, sizeof(out->name), "%s", a);
	for (size_t k = strlen(out->name); k > 0 && out->name[k - 1] == ' ';)
		out->name[--k] = 0;
	out->type = (char)s0[0x0F];
	return true;
}

bool sclib_system_takes(const char *model, char type)
{
	return type == 'P' ? !strcmp(model, "s760") : (type == '0' || type == '1') && (!strcmp(model, "s770") || !strcmp(model, "s750"));
}

/* the families of formats the compatibility table speaks of */
static bool fmt_s700(int f)
{
	return f == SYFS_FORMAT_S760 || f == SYFS_FORMAT_S770 || f == SYFS_FORMAT_DJ70;
}

static bool fmt_s550(int f)
{
	return f == SYFS_FORMAT_S550 || f == SYFS_FORMAT_W30 || f == SYFS_FORMAT_S330;
}

/* a FAT volume the model reads on that page: the XV-5080's hard disks and discs, the Fantom's floppies */
static bool takes_fat(const char *model, sclib_kind_t kind)
{
	return (!strcmp(model, "xv5080") && (kind == SCLIB_DISK || kind == SCLIB_CD)) || (!strcmp(model, "fantom") && kind == SCLIB_FLOPPY);
}

bool sclib_takes_cdda(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	/* a model whose inputs a disc may play into (its info's cd_input) */
	return info && info->cd_input;
}

static bool is_korg(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && info->maker && !strcmp(info->maker, "Korg");
}

/* a machine whose disc plays in the host's own player (no drive of its own) */
static bool hosts_player(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && !info->sockets.scsi_ids && sclib_takes_cdda(model);
}

static const char *format_word(int f, sclib_kind_t kind);

/* the model a Korg format's sounds are for, NULL for another's */
static const char *korg_model(int format)
{
	return format == SYFS_FORMAT_KORG_M1 ? "m1r" : format == SYFS_FORMAT_KORG_01W ? "01rw" : NULL;
}

/* whether a model loads an entry from that page: the compatibility table, model against format */
static bool takes(const char *model, const entry_t *e)
{
	const sclib_kind_t kind = (sclib_kind_t)e->kind;
	if (kind == SCLIB_BOARD)
		return scemu_board_fits(model, e->label);
	const char *korg = korg_model(e->format);
	if (korg)
		return !strcmp(model, korg);
	if (kind == SCLIB_RAM_CARD && is_korg(model))
		return (e->read || e->named) && !format_word(e->format, kind);
	if (kind == SCLIB_SMARTMEDIA || kind == SCLIB_RAM_CARD)
		return true;
	/* a model's own Data Sets, and another's it takes: an XV a JV-1080's and the other XV's */
	/* a file synthfs reads no model's places of goes by its model ID, which the host's caller tells */
	if (kind == SCLIB_SYSEX && e->format == SYFS_NONE)
		return e->card[0] != 0;
	if (kind == SCLIB_SYSEX)
		return e->format == SYFS_FORMAT_JV1080 ? !strcmp(model, "jv1080") || !strcmp(model, "xv3080") || !strcmp(model, "xv5080")
		     : e->format == SYFS_FORMAT_XV5080 || e->format == SYFS_FORMAT_XV3080 ? !strcmp(model, "xv3080") || !strcmp(model, "xv5080")
		     : e->format == SYFS_FORMAT_FANTOM ? !strcmp(model, "fantom")
		     : e->format == SYFS_FORMAT_JV80 ? !strcmp(model, "jv880")
		     /* a JD-990 takes a JD-800's patches too, and converts them itself */
		     : e->format == SYFS_FORMAT_JD990 || e->format == SYFS_FORMAT_JD800 ? !strcmp(model, "jd990")
		     : e->format == SYFS_FORMAT_S760 && (!strcmp(model, "s760") || !strcmp(model, "s770") || !strcmp(model, "s750") || !strcmp(model, "sp700"));
	if (e->blank)
		return e->named || (ext_in(e->path, NEW_EXTS) && (kind != SCLIB_DISK || e->holds >= 10 * 1048576));
	if (e->format == FORMAT_UNPROBED)
		return true;
	const int f = e->format;
	/* where the host's own player feeds the machine, every disc whose samples it auditions into it */
	if (kind == SCLIB_CD && hosts_player(model))
		return f == SYFS_FORMAT_CDDA || f == SYFS_FORMAT_FAT || f == SYFS_FORMAT_ISO9660 || fmt_s700(f) || fmt_s550(f)
		       || f == SYFS_FORMAT_AKAI_S1000 || f == SYFS_FORMAT_AKAI_S3000;
	if (f == SYFS_FORMAT_FAT)
		return takes_fat(model, kind);
	/* an audio disc is for a machine that can take its sound: one with a digital input */
	if (f == SYFS_FORMAT_CDDA)
		return kind == SCLIB_CD && sclib_takes_cdda(model);
	if (!strcmp(model, "s760") || !strcmp(model, "sp700"))
		return fmt_s700(f) || ((fmt_s550(f) || f == SYFS_FORMAT_AKAI_S1000) && kind != SCLIB_FLOPPY);
	if (!strcmp(model, "s770") || !strcmp(model, "s750"))
		return fmt_s700(f) || fmt_s550(f);
	if (!strcmp(model, "xv5080"))
		return kind != SCLIB_FLOPPY && (fmt_s700(f) || f == SYFS_FORMAT_AKAI_S1000 || f == SYFS_FORMAT_AKAI_S3000
		                                || (kind == SCLIB_CD && f == SYFS_FORMAT_ISO9660));
	return false;
}

/* a format as the type column says it */
static const char *format_word(int f, sclib_kind_t kind)
{
	switch (f)
	{
	case SYFS_FORMAT_KORG_M1: return "M1";
	case SYFS_FORMAT_KORG_01W: return "01/W";
	case SYFS_FORMAT_S760:
	case SYFS_FORMAT_S770: return kind == SCLIB_CD ? "S-7xx CD-ROM" : "S-7xx";
	case SYFS_FORMAT_DJ70: return "S-7xx (DJ-70)";
	case SYFS_FORMAT_S550: return "S-550";
	case SYFS_FORMAT_W30: return "W-30";
	case SYFS_FORMAT_S330: return "S-330";
	case SYFS_FORMAT_S50: return "S-50";
	case SYFS_FORMAT_AKAI_S1000: return "AKAI S1000";
	case SYFS_FORMAT_AKAI_S3000: return "AKAI S3000";
	case SYFS_FORMAT_AKAI_S900: return "AKAI S900";
	case SYFS_FORMAT_ISO9660: return "ISO 9660";
	case SYFS_FORMAT_EMU3: return "E-mu";
	case SYFS_FORMAT_EMAX2: return "Emax II";
	case SYFS_FORMAT_FAT: return kind == SCLIB_FLOPPY ? "DOS" : "FAT";
	case SYFS_FORMAT_JV80: return "JV-80";
	case SYFS_FORMAT_JV1080: return "JV-1080";
	case SYFS_FORMAT_JD990: return "JD-990";
	case SYFS_FORMAT_CDDA: return "Audio CD";
	default: return NULL;
	}
}

static void put_type(sctext_t *t, const entry_t *e)
{
	char type[64] = "";
	if (e->kind == SCLIB_BOARD)
		snprintf(type, sizeof(type), "%s%s", e->board == SCEMU_SLOT_SRX ? "SRX" : e->board == SCEMU_SLOT_PCM ? "PCM card" : "SR-JV80",
		         e->label[0] || e->board < 0 ? "" : ", home-built");
	else if (e->kind == SCLIB_SMARTMEDIA)
		snprintf(type, sizeof(type), "SmartMedia");
	else if (e->kind == SCLIB_SYSEX)
		snprintf(type, sizeof(type), "%s%s", e->format == SYFS_FORMAT_S760 ? "S-700 series" : e->format == SYFS_FORMAT_JV1080 ? "JV-1080"
		         : e->format == SYFS_FORMAT_XV5080 ? "XV-5080" : e->format == SYFS_FORMAT_XV3080 ? "XV-3080" : e->format == SYFS_FORMAT_FANTOM ? "Fantom" : e->format == SYFS_FORMAT_JV80 ? "JV-880"
		         : e->format == SYFS_FORMAT_JD990 ? "JD-990" : e->format == SYFS_FORMAT_JD800 ? "JD-800" : e->format == SYFS_FORMAT_KORG_M1 ? "M1"
		         : e->format == SYFS_FORMAT_KORG_01W ? "01/W" : "",
		         ext_in(e->path, SVD_EXTS) ? " user memory" : "");
	else if (e->blank)
		snprintf(type, sizeof(type), "Unformatted");
	else if (format_word(e->format, (sclib_kind_t)e->kind))
		snprintf(type, sizeof(type), "%s", format_word(e->format, (sclib_kind_t)e->kind));
	else if (e->kind != SCLIB_RAM_CARD)
	{
		const char *x = ext_of(e->path);
		for (int i = 0; x[i] && i < 15; i++)
			type[i] = (char)(x[i] >= 'a' && x[i] <= 'z' ? x[i] - 32 : x[i]);
	}
	sctext_str(t, type);
}

/* what an image holds, as the contents column says it: a board's sounds in the record shape the model reads */
static void put_contents(sctext_t *t, const entry_t *e, const char *model)
{
	char text[200] = "";
	size_t n = 0;
	uint32_t counts[COUNTS];
	memcpy(counts, e->counts, sizeof(counts));
	if (e->kind == SCLIB_BOARD && !strcmp(model, "jv880"))
	{
		counts[C_PATCHES] = counts[C_PATCHES_JV880];
		counts[C_RHYTHM_SETS] = counts[C_RHYTHM_SETS_JV880];
	}
	/* the JD-990 loads a board's or a card's patches alone: those in its own shape and the JV-880's, which it converts */
	if (e->kind == SCLIB_BOARD && !strcmp(model, "jd990"))
	{
		counts[C_PATCHES] = counts[C_PATCHES_JD990] + counts[C_PATCHES_JV880];
		counts[C_RHYTHM_SETS] = 0;
	}
	if (e->blank)
		snprintf(text, sizeof(text), "—");
	else
		for (int c = 0, told = 0; c < C_TOLD && told < (counts[C_PARTITIONS] ? 2 : korg_model(e->format) ? 4 : 3); c++)
			if (counts[c] && (c != C_PERFORMANCES || e->kind == SCLIB_SYSEX) && n < sizeof(text) && ++told)
				n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%u %s", n ? " · " : "", counts[c], COUNT_WORDS[c][counts[c] != 1]);
	sctext_str(t, text);
}

/* the name a row shows: a board's label and title, else the file's name */
static void put_name(sctext_t *t, const entry_t *e)
{
	char name[200];
	if (e->kind == SCLIB_BOARD && e->label[0])
		snprintf(name, sizeof(name), "%s%s%s", e->label, e->title[0] ? " " : "", e->title);
	else if (e->kind == SCLIB_BOARD && e->title[0])
		snprintf(name, sizeof(name), "%s", e->title);
	else
	{
		const char *slash = strrchr(e->path, '/');
		snprintf(name, sizeof(name), "%s", slash ? slash + 1 : e->path);
		char *dot = strrchr(name, '.');
		if (dot && dot != name)
			*dot = 0;
	}
	sctext_str(t, name);
}

/* the last two folders of a path */
static void put_folder(sctext_t *t, const char *path)
{
	const char *end = strrchr(path, '/'), *start = path;
	if (!end)
	{
		sctext_str(t, "");
		return;
	}
	int slashes = 0;
	for (const char *s = end - 1; s >= path; s--)
		if (*s == '/' && ++slashes == 2)
		{
			start = s + 1;
			break;
		}
	char folder[1024];
	snprintf(folder, sizeof(folder), "%.*s", (int)(end - start), start);
	sctext_str(t, folder);
}

/* the models whose battery memories are read, and a machine that takes their sounds */
static bool memory_read_of(const char *model)
{
	return !strcmp(model, "jv1080") || !strcmp(model, "xv5080") || !strcmp(model, "xv3080") || !strcmp(model, "fantom") || !strcmp(model, "jv880")
	    || !strcmp(model, "jd990");
}

static bool takes_memory(const char *model, const char *of)
{
	const bool xv = !strcmp(model, "xv3080") || !strcmp(model, "xv5080");
	if (!strcmp(of, "fantom") || !strcmp(of, "jv880") || !strcmp(of, "jd990") || !strcmp(model, "jd990"))
		return !strcmp(model, of);
	return !strcmp(of, "jv1080") ? xv || !strcmp(model, "jv1080") : xv && (!strcmp(of, "xv3080") || !strcmp(of, "xv5080"));
}

/* the Profiles page: every profile whose machine's memory is read and whose sounds the model takes, the image of each
 * its memory ("memory:MODEL:FILE"), counted as it is listed */
static void put_profiles(sclib_t *lib, sctext_t *t, const char *model, const char *playing)
{
	static char names[16384];
	pthread_mutex_lock(&lib->lock);
	sctext_put(t, "{\"generation\":%u,\"items\":[", lib->generation);
	pthread_mutex_unlock(&lib->lock);
	scgui_profile_list(names, sizeof(names));
	scgui_profile_t *p = (scgui_profile_t *)malloc(sizeof(*p));
	bool first = true;
	for (char *save = NULL, *name = strtok_r(names, "\n", &save); p && name; name = strtok_r(NULL, "\n", &save))
	{
		char path[1024], err[512], file[1024], image[1100], text[200] = "";
		if (!scgui_profile_file(name, path, sizeof(path)) || !scgui_profile_load(p, path, err, sizeof(err)))
			continue;
		if (!memory_read_of(p->model) || !takes_memory(model, p->model) || p->nvram_mame)
			continue;
		scgui_profile_nvram(p, file, sizeof(file));
		snprintf(image, sizeof(image), MEMORY_PREFIX "%s:%s", p->model, file);
		uint32_t counts[COUNTS] = { 0 };
		uint64_t size = 0;
		sclib_image_t *im = sclib_image_open(image, err, sizeof(err));
		if (im)
		{
			syfs_node nodes[512];
			size_t n = syfs_list(im->fs, SYFS_ROOT, SYFS_REL_ALL, nodes, 512);
			for (size_t i = 0; i < n && i < 512; i++)
			{
				syfs_info e;
				const int c = syfs_node_info(im->fs, nodes[i], &e) ? count_of(e.type) : -1;
				if (c >= 0)
					counts[c]++;
			}
			size = im->size;
			sclib_image_close(im);
		}
		size_t at = 0;
		for (int c = 0; c < C_TOLD; c++)
			if (counts[c] && at < sizeof(text))
				at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%u %s", at ? " · " : "", counts[c], COUNT_WORDS[c][counts[c] != 1]);
		const scemu_model_info_t *info = scemu_model_info(p->model);
		sctext_put(t, "%s{\"path\":", first ? "" : ",");
		first = false;
		sctext_str(t, image);
		sctext_put(t, ",\"name\":");
		sctext_str(t, name);
		sctext_put(t, ",\"type\":");
		sctext_str(t, info && info->title ? info->title : p->model);
		sctext_put(t, ",\"contents\":");
		sctext_str(t, im ? (text[0] ? text : "nothing stored") : "not saved yet");
		struct stat st;
		const long long mtime = stat(file, &st) ? 0 : (long long)st.st_mtime;
		sctext_put(t, ",\"label\":\"\",\"size\":%llu,\"mtime\":%lld,\"folder\":", (unsigned long long)size, mtime);
		put_folder(t, file);
		sctext_put(t, ",\"read\":true,\"blank\":false,\"kind\":\"\",\"card\":\"\",\"running\":%s,\"profiles\":[]}",
		           playing && !strcmp(playing, name) ? "true" : "false");
	}
	free(p);
	sctext_put(t, "]}");
}

void sclib_put_items(sclib_t *lib, sctext_t *t, const char *model, const char *page, const char *playing)
{
	if (!strcmp(page, "profiles"))
	{
		put_profiles(lib, t, model, playing);
		return;
	}
	const scemu_model_info_t *info = scemu_model_info(model);
	const scemu_model_sockets_t none = { 0 };
	const scemu_model_sockets_t k = info ? info->sockets : none;
	sclib_kind_t kind = !strcmp(page, "expansions") ? SCLIB_BOARD : !strcmp(page, "disks") ? SCLIB_DISK : !strcmp(page, "cds") ? SCLIB_CD
	                  : !strcmp(page, "floppies") ? SCLIB_FLOPPY : !strcmp(page, "cards") ? SCLIB_RAM_CARD
	                  : !strcmp(page, "sysex") ? SCLIB_SYSEX : SCLIB_NONE;
	/* the software a model runs: an S-700 series sampler's system disks */
	const bool software = !strcmp(page, "software");
	if (software)
		kind = SCLIB_FLOPPY;
	const bool smartmedia = k.data_card_kind && !strcmp(k.data_card_kind, "SmartMedia");
	if (kind == SCLIB_RAM_CARD && smartmedia)
		kind = SCLIB_SMARTMEDIA;
	pthread_mutex_lock(&lib->lock);
	sctext_put(t, "{\"generation\":%u,\"items\":[", lib->generation);
	bool first = true;
	for (size_t i = 0; i < lib->count; i++)
	{
		const entry_t *e = &lib->entries[i];
		if (e->kind != kind || kind == SCLIB_NONE || (software ? kind == SCLIB_FLOPPY && !sclib_system_takes(model, e->system) : !takes(model, e)))
			continue;
		if (kind == SCLIB_BOARD && !((e->board == SCEMU_SLOT_SRJV80 && k.srjv80) || (e->board == SCEMU_SLOT_SRX && k.srx)
		                             || (e->board == SCEMU_SLOT_PCM && k.pcm_card) || (e->board < 0 && e->named)))
			continue;
		if (kind == SCLIB_RAM_CARD && e->size == 65536 && k.data_card_kind && (!strcmp(k.data_card_kind, "M-256E") || !strcmp(k.data_card_kind, "MCR-03")))
			continue;
		sctext_put(t, "%s{\"path\":", first ? "" : ",");
		first = false;
		sctext_str(t, e->path);
		sctext_put(t, ",\"name\":");
		put_name(t, e);
		sctext_put(t, ",\"type\":");
		put_type(t, e);
		sctext_put(t, ",\"contents\":");
		put_contents(t, e, model);
		/* the audio tracks a disc has, where the model can take their sound */
		if (e->kind == SCLIB_CD && e->counts[C_TRACKS] && sclib_takes_cdda(model))
			sctext_put(t, ",\"cdda\":%u", (unsigned)e->counts[C_TRACKS]);
		sctext_put(t, ",\"label\":");
		sctext_str(t, e->kind == SCLIB_BOARD ? "" : e->label);
		sctext_put(t, ",\"size\":%llu,\"mtime\":%lld,\"folder\":", (unsigned long long)e->holds, (long long)e->mtime);
		put_folder(t, e->path);
		sctext_put(t, ",\"read\":%s,\"blank\":%s,\"kind\":\"%s\",\"card\":", e->read ? "true" : "false", e->blank ? "true" : "false",
		           e->board == SCEMU_SLOT_SRX ? "srx" : e->board == SCEMU_SLOT_PCM ? "pcm" : e->board == SCEMU_SLOT_SRJV80 ? "srjv80" : "");
		sctext_str(t, e->card);
		if (software)
		{
			const char *nl = strchr(e->title, '\n');
			char name[64];
			snprintf(name, sizeof(name), "%.*s", nl ? (int)(nl - e->title) : (int)strlen(e->title), e->title);
			sctext_put(t, ",\"system\":");
			sctext_str(t, name);
			sctext_put(t, ",\"version\":");
			sctext_str(t, nl ? nl + 1 : "");
			sctext_put(t, ",\"for\":\"%s\"", e->system == 'P' ? "S-760" : "S-770, S-750");
		}
		sctext_put(t, ",\"profiles\":[");
		bool first_p = true;
		for (const char *s = e->profiles; s && *s;)
		{
			const size_t len = strcspn(s, "\n");
			if (!playing || strlen(playing) != len || strncmp(s, playing, len))
			{
				char name[200];
				snprintf(name, sizeof(name), "%.*s", (int)len, s);
				sctext_put(t, first_p ? "" : ",");
				sctext_str(t, name);
				first_p = false;
			}
			s += len + (s[len] ? 1 : 0);
		}
		sctext_put(t, "]}");
	}
	sctext_put(t, "]}");
	pthread_mutex_unlock(&lib->lock);
}
}
