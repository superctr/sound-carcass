#ifndef _WIN32
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <process.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/file.h>
extern char **environ;
#endif
#include "host/files.h"
#include "core/media.h"
#include "host/roms.h"
#include "host/conf.h"
#include "host/resample.h"
#include "synthfs/synthfs.h"

namespace scemu::host
{
using namespace scemu::core;



void *scemu_file_load(const char *path, size_t *size_out)
{
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return NULL;
	fseek(fp, 0, SEEK_END);
	long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size < 0)
	{
		fclose(fp);
		return NULL;
	}
	char *data = (char *)malloc((size_t)size + 1);
	if (!data)
	{
		fclose(fp);
		return NULL;
	}
	size_t got = fread(data, 1, (size_t)size, fp);
	fclose(fp);
	if (got != (size_t)size)
	{
		free(data);
		return NULL;
	}
	data[size] = 0;
	*size_out = (size_t)size;
	return data;
}

const char *scemu_model_title(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info ? info->title : model ? model : "";
}

int scemu_rom_roles(const char *model, scemu_rom_role_t *out, int max)
{
	return roms_roles(model, out, max);
}

int scemu_rom_paths_in(const char *model, const char *dir, scemu_rom_path_t *out, char (*store)[SCEMU_ROM_PATH_LEN],
                       int max)
{
	return roms_in_dir(model, dir, out, store, max);
}

int scemu_program_versions(const char *model, const char *dir, char (*out)[16], int max)
{
	return roms_versions(model, dir, out, max);
}

bool scemu_files_status(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, char *text,
                        size_t size)
{
	return roms_status(model, dir, paths, count, text, size);
}

uint32_t scemu_files_fixes_known(const char *model, const char *dir, const scemu_rom_path_t *paths, int count)
{
	size_t size;
	void *rom = roms_program(model, dir, paths, count, &size);
	const uint32_t known = rom ? scemu_fixes_known(model, rom, size) : 0;
	free(rom);
	return known;
}

scemu_t *scemu_open_files(const char *model, const char *dir, const scemu_rom_path_t *paths, int count,
                          const scemu_config_t *config, char *err, size_t err_size)
{
	if (!scemu_model_info(model) || !scemu_model_info(model)->emulated)
	{
		snprintf(err, err_size, "the %s is not emulated", scemu_model_title(model));
		return NULL;
	}
	roms_found_t found;
	if (!roms_load(&found, model, dir, paths, count, err, err_size))
		return NULL;
	scemu_t *m = scemu_create(model, &found.roms, config);
	if (!m)
		snprintf(err, err_size, "%s", scemu_error(NULL));
	roms_free(&found);
	return m;
}

scemu_t *scemu_open_dir(const char *model, const char *dir, const scemu_config_t *config, char *err, size_t err_size)
{
	return scemu_open_files(model, dir, NULL, 0, config, err, err_size);
}

bool scemu_board_parse(const char *spec, scemu_board_file_t *board)
{
	const char *colon = strchr(spec, ':'), *eq = strchr(spec, '=');
	if (!colon || !eq || eq != colon + 2)
		return false;
	const char letter = colon[1];
	if (!strncmp(spec, "srjv80", (size_t)(colon - spec)) && colon - spec == 6 && letter >= 'A' && letter < 'A' + SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS)
	{
		board->kind = SCEMU_SLOT_SRJV80;
		board->slot = letter - 'A';
	}
	else if (!strncmp(spec, "srx", (size_t)(colon - spec)) && colon - spec == 3 && letter >= 'E' && letter < 'E' + SCEMU_SRX_SLOTS)
	{
		board->kind = SCEMU_SLOT_SRX;
		board->slot = letter - 'E';
	}
	else
		return false;
	board->path = eq + 1;
	return true;
}

/* Roland's plugin sets of the boards (PG-SRX among them) number themselves from here up and carry no patches */
#define SRX_REISSUE_FIRST 0x1f

/* a board's set as MAME names it, from the model it was sold as: "SR-JV80-08" srjv8008, "SRX-07" srx07 */
static void set_of(const char *label, char *out, size_t size)
{
	size_t n = 0;
	for (const char *c = label; *c && n + 1 < size; c++)
		if ((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z'))
			out[n++] = *c;
		else if (*c >= 'A' && *c <= 'Z')
			out[n++] = (char)(*c - 'A' + 'a');
	out[n] = 0;
}

/* an SO-JD80 card, the JD-800's wave card the JD-990 takes too: 1 or 2 MB under the JD-800's header, the card's name
 * after it.  Its label is the name where that is the card's number ("SO-JD80-04"), else the series' */
static bool identify_sojd80(const char *path, scemu_board_info_t *info)
{
	static const uint8_t HEAD[16] = { 'R', 'o', 'l', 'a', 'n', 'd', 'J', 'D', '-', '8', '0', '0', 0x4f, 0xb0, 0x53, 0xac };
	uint8_t head[32];
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	const bool read = fread(head, 1, sizeof(head), f) == sizeof(head);
	const bool sized = read && !fseek(f, 0, SEEK_END) && (ftell(f) == 0x100000 || ftell(f) == 0x200000);
	fclose(f);
	if (!sized || memcmp(head, HEAD, sizeof(HEAD)))
		return false;
	memset(info, 0, sizeof(*info));
	info->kind = SCEMU_SLOT_PCM;
	size_t n = 0;
	for (int i = 16; i < 32; i++)
		info->name[n++] = head[i] >= 0x20 && head[i] < 0x7f ? (char)head[i] : ' ';
	while (n && info->name[n - 1] == ' ')
		n--;
	info->name[n] = 0;
	unsigned named;
	char rest;
	if (sscanf(info->name, "SO-JD80-%2u%c", &named, &rest) == 1)
	{
		snprintf(info->label, sizeof(info->label), "SO-JD80-%02u", named);
		snprintf(info->card, sizeof(info->card), "sojd80%02u", named);
	}
	else
		snprintf(info->label, sizeof(info->label), "SO-JD80");
	return true;
}

/* a Korg PCM card: KORG, 0F (the M1's, and the Wavestation's, of the same form) or 1F (the 01/W's) and 0, then the
 * name.  An M1's file may have a one-byte mask over it; a 01/W's has its header in the words' upper halves.  The label
 * is the series' */
static bool identify_korg(const char *path, scemu_board_info_t *info)
{
	constexpr size_t HEAD = 16, KEY = 6;
	constexpr long M1_MAX = 0x100000, W01_MAX = 0x1000000;
	static const uint8_t M1[KEY] = { 'K', 'O', 'R', 'G', 0x0f, 0 }, W01[KEY] = { 'K', 'O', 'R', 'G', 0x1f, 0 };
	uint8_t file[2 * HEAD], m1[HEAD], w01[HEAD];
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	const bool read = fread(file, 1, sizeof(file), f) == sizeof(file) && !fseek(f, 0, SEEK_END);
	const long size = read ? ftell(f) : -1;
	fclose(f);
	if (size < 0)
		return false;
	for (size_t i = 0; i < HEAD; i++)
	{
		m1[i] = file[i] ^ file[0] ^ 'K';
		w01[i] = file[2 * i + 1];
	}
	/* an M1 card's first table (its multisounds) lies in it: a wave ROM led by such a header for its machine's own use
	 * (the Wavestation SR's 814) addresses one beyond itself */
	uint32_t table = 0;
	for (size_t i = 0; i < 4; i++)
		table |= (uint32_t)(uint8_t)(file[HEAD + i] ^ file[0] ^ 'K') << (8 * i);
	const bool is_m1 = size <= M1_MAX && !memcmp(m1, M1, KEY) && 2 * (uint64_t)table < (uint64_t)size;
	const bool is_w01 = !is_m1 && size <= W01_MAX && !memcmp(w01, W01, KEY);
	if (!is_m1 && !is_w01)
		return false;
	memset(info, 0, sizeof(*info));
	info->kind = SCEMU_SLOT_PCM;
	snprintf(info->label, sizeof(info->label), "%s", is_m1 ? "M1" : "01/W");
	size_t n = 0;
	for (size_t i = KEY; i < HEAD; i++)
	{
		const uint8_t c = (is_m1 ? m1 : w01)[i];
		info->name[n++] = c >= 0x20 && c < 0x7f ? (char)c : ' ';
	}
	while (n && info->name[n - 1] == ' ')
		n--;
	info->name[n] = 0;
	snprintf(info->title, sizeof(info->title), "%s", info->name);
	return true;
}

static bool roland_size(uint64_t size)
{
	return size == 0x100000 || size == 0x200000 || size == 0x400000 || size == 0x800000 || size == 0x2000000;
}

bool scemu_board_candidate(const char *path, uint64_t size)
{
	const char *ext = strrchr(path, '.');
	return roland_size(size)
		|| (size <= 0x1000000 && ext && (!strcasecmp(ext, ".bin") || !strcasecmp(ext, ".rom") || !strcasecmp(ext, ".m1")));
}

bool scemu_board_of_candidate(const char *path, uint64_t size, scemu_board_info_t *info)
{
	return roland_size(size) ? scemu_board_identify_file(path, info) : identify_korg(path, info);
}

/* the Korg cards' other homes: the Wavestation A/D reads the M1's from its own slot, the SR the 01/W's */
static const struct { const char *model, *label; } KORG_GUESTS[] = { { "wsad", "M1" }, { "wssr", "01/W" } };

bool scemu_board_fits(const char *model, const char *label)
{
	const scemu_model_info_t *m = scemu_model_info(model);
	const bool korg_card = !strcmp(label, "M1") || !strcmp(label, "01/W");
	if (korg_card || (m && m->maker && !strcmp(m->maker, "Korg")))
	{
		for (const auto &g : KORG_GUESTS)
			if (!strcmp(model, g.model) && !strcmp(label, g.label))
				return true;
		return m && !strcmp(m->series, label);
	}
	return strncmp(label, "SO-JD80", 7) || !strcmp(model, "jd990");
}

bool scemu_board_identify_file(const char *path, scemu_board_info_t *info)
{
	if (identify_korg(path, info))
		return true;
	memset(info, 0, sizeof(*info));
	syfs_image *im = syfs_open_path(path, NULL, 0);
	if (!im)
		return identify_sojd80(path, info);
	int64_t format = SYFS_NONE, medium = SYFS_NONE, number = 0;
	syfs_get_int(im, SYFS_ROOT, SYFS_PROP_FORMAT, &format);
	syfs_get_int(im, SYFS_ROOT, SYFS_PROP_MEDIUM, &medium);
	if (format != SYFS_FORMAT_SRJV80 && format != SYFS_FORMAT_SRX)
	{
		syfs_close(im);
		return identify_sojd80(path, info);
	}
	info->kind = format == SYFS_FORMAT_SRX ? SCEMU_SLOT_SRX : medium == SYFS_MEDIUM_CARD ? SCEMU_SLOT_PCM : SCEMU_SLOT_SRJV80;
	syfs_get_str(im, SYFS_ROOT, SYFS_PROP_LABEL, info->name, sizeof(info->name));
	syfs_get_int(im, SYFS_ROOT, SYFS_PROP_NUMBER, &number);
	info->number = (unsigned)number;
	info->reissue = info->kind == SCEMU_SLOT_SRX && info->number >= SRX_REISSUE_FIRST;
	syfs_get_str(im, SYFS_ROOT, SYFS_PROP_MODEL, info->label, sizeof(info->label));
	syfs_get_str(im, SYFS_ROOT, SYFS_PROP_TITLE, info->title, sizeof(info->title));
	syfs_close(im);
	/* another board's number, when its name starts with one as Roland's do */
	unsigned named;
	char rest;
	if (info->label[0])
		set_of(info->label, info->card, sizeof(info->card));
	else if (info->kind == SCEMU_SLOT_SRJV80 && sscanf(info->name, "SR-JV80-%2u%c", &named, &rest) >= 1)
		snprintf(info->card, sizeof(info->card), "srjv80%02u", named);
	else if (info->kind == SCEMU_SLOT_PCM && sscanf(info->name, "SO-PCM1-%2u%c", &named, &rest) >= 1)
		snprintf(info->card, sizeof(info->card), "sopcm1%02u", named);
	else if (info->kind == SCEMU_SLOT_SRX && info->number && info->number < 100)
		snprintf(info->card, sizeof(info->card), "srx%02u", info->number);
	return true;
}

/* a buffer the size it is asked for as synthfs's io, written anywhere: it grows */
typedef struct grown
{
	uint8_t *data;
	size_t size, cap;
	bool failed;
} grown_t;

static size_t grown_write(void *user, uint64_t offset, const void *buf, size_t n)
{
	grown_t *g = (grown_t *)user;
	const uint64_t end = offset + n;
	if (end > g->cap)
	{
		size_t cap = g->cap ? g->cap : 65536;
		while (cap < end)
			cap *= 2;
		uint8_t *data = (uint8_t *)realloc(g->data, cap);
		if (!data)
			return g->failed = true, 0;
		memset(data + g->cap, 0, cap - g->cap);
		g->data = data;
		g->cap = cap;
	}
	memcpy(g->data + offset, buf, n);
	if (end > g->size)
		g->size = (size_t)end;
	return n;
}

static size_t held_read(void *user, uint64_t offset, void *buf, size_t n)
{
	const grown_t *g = (const grown_t *)user;
	if (offset >= g->size)
		return 0;
	if (n > g->size - offset)
		n = (size_t)(g->size - offset);
	memcpy(buf, g->data + offset, n);
	return n;
}

void *scemu_card_load(const char *path, size_t *size)
{
	grown_t file = { 0 }, card = { 0 };
	file.data = (uint8_t *)scemu_file_load(path, &file.size);
	if (!file.data)
		return NULL;
	/* a raw image is the card already */
	if (file.size < 512 || memcmp(file.data + file.size - 512, "conectix", 8))
		return *size = file.size, file.data;
	const syfs_io from = { &file, held_read, NULL, file.size, NULL, NULL }, to = { &card, NULL, grown_write, 0, NULL, NULL };
	const uint64_t n = syfs_convert(&from, &to, SYFS_CONTAINER_RAW, NULL, 0);
	free(file.data);
	if (!n || card.failed)
	{
		free(card.data);
		return NULL;
	}
	*size = (size_t)n;
	return card.data;
}

void *scemu_smartmedia_make(unsigned mb, bool formatted, const char *label, size_t *size, char *err, size_t err_size)
{
	grown_t card = { 0 };
	const syfs_io to = { &card, NULL, grown_write, 1024 + (uint64_t)mb * 1048576 / 32 * 33, NULL, NULL };
	if (!syfs_create(&to, formatted ? SYFS_FORMAT_FAT : SYFS_NONE, SYFS_MEDIUM_SMARTMEDIA, NULL, label && label[0] ? label : NULL, err, err_size)
	    || card.failed)
	{
		if (card.failed)
			snprintf(err, err_size, "out of memory");
		free(card.data);
		return NULL;
	}
	*size = card.size;
	return card.data;
}

bool scemu_card_save(const char *path, const void *image, size_t size)
{
	grown_t card = { (uint8_t *)image, size, size, false }, file = { 0 };
	const syfs_io from = { &card, held_read, NULL, size, NULL, NULL }, to = { &file, NULL, grown_write, 0, NULL, NULL };
	/* a SmartMedia card's image is megabytes of erased pages: a VHD of it holds what was written */
	if (size < 1048576)
		return scgui_write_file(path, image, size);
	const uint64_t n = syfs_convert(&from, &to, SYFS_CONTAINER_VHD, NULL, 0);
	const bool ok = n && !file.failed && scgui_write_file(path, file.data, (size_t)n);
	free(file.data);
	return ok;
}

scemu_medium_kind_t scemu_card_drive_kind(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	const char *kind = info && info->sockets.data_card ? info->sockets.data_card_kind : NULL;
	return kind && !strcmp(kind, "SmartMedia") ? SCEMU_MEDIUM_SMARTMEDIA : SCEMU_MEDIUM_NONE;
}

scemu_disk_t *scemu_card_open(const char *model, const char *path, bool writable, char *err, size_t err_size)
{
	const scemu_medium_kind_t kind = scemu_card_drive_kind(model);
	if (kind == SCEMU_MEDIUM_NONE)
	{
		snprintf(err, err_size, "the %s's card is kept in memory", model);
		return NULL;
	}
	FILE *f = fopen(path, "rb");
	if (f)
		fclose(f);
	else
	{
		size_t size = 0;
		void *blank = scemu_data_card_blank(model, &size);
		const bool ok = blank && scemu_card_save(path, blank, size);
		free(blank);
		if (!ok)
		{
			snprintf(err, err_size, "%s: cannot write a blank card", path);
			return NULL;
		}
	}
	return scemu_disk_open(path, kind, writable, err, err_size);
}

void scemu_editor_config(const char *model, const scemu_board_file_t *boards, int count, char *config, size_t size)
{
	int o = snprintf(config, size, "{\"model\":\"%s\",\"in\":\"scemu\",\"out\":\"scemu\",\"cards\":{", model);
	for (int n = 0; n < count && o > 0 && (size_t)o < size; n++)
	{
		/* a board by its set's name, else by the directory it is in */
		char dir[1024];
		scemu_board_info_t info;
		const char *name;
		if (scemu_board_identify_file(boards[n].path, &info) && info.card[0])
			name = info.card;
		else
		{
			snprintf(dir, sizeof(dir), "%s", boards[n].path);
			char *slash = strrchr(dir, '/');
			if (slash)
				*slash = 0;
			slash = strrchr(dir, '/');
			name = slash ? slash + 1 : dir;
		}
		const char socket = (char)((boards[n].kind == SCEMU_SLOT_SRX ? 'e' : 'a') + boards[n].slot);
		o += snprintf(config + o, size - (size_t)o, "%s\"%c\":\"%s\"", n ? "," : "", socket, name);
	}
	/* each board's own name, for the editor's labels */
	if (o > 0 && (size_t)o < size)
		o += snprintf(config + o, size - (size_t)o, "},\"board_names\":{");
	for (int n = 0, first = 1; n < count && o > 0 && (size_t)o < size; n++)
	{
		scemu_board_info_t info;
		if (!scemu_board_identify_file(boards[n].path, &info) || !info.name[0])
			continue;
		char name[40];
		size_t k = 0;
		for (const char *c = info.name; *c && k + 2 < sizeof(name); c++)
		{
			if (*c == '"' || *c == '\\')
				name[k++] = '\\';
			name[k++] = *c;
		}
		name[k] = 0;
		const char socket = (char)((boards[n].kind == SCEMU_SLOT_SRX ? 'e' : 'a') + boards[n].slot);
		o += snprintf(config + o, size - (size_t)o, "%s\"%c\":\"%s\"", first ? "" : ",", socket, name);
		first = 0;
	}
	if (o > 0 && (size_t)o < size)
		snprintf(config + o, size - (size_t)o, "}}");
}

/* ---------------------------------------------------------------- SCSI media */

#ifdef _WIN32
#define seek64 _fseeki64
#define tell64 _ftelli64
#else
#define seek64 fseeko
#define tell64 ftello
#endif

/* a drive's medium and the file that keeps it: read where it lies, or, a hard disk in a VHD, through synthfs */
typedef struct disk_file
{
	scemu_disk_t disk;
	FILE *f;
	syfs_image *image;
	syfs_io io;
	/* a compact disc from a cue sheet: its tracks as the drive is told them, each one's node and length, and the
	 * data track read as the disc's blocks */
	scemu_track_t tracks[99];
	syfs_node nodes[99];
	uint32_t sectors[99];
	syfs_node data;
	/* a WAV file's disc: its sectors' frames, 16-bit stereo at 44.1 kHz */
	int16_t *pcm;
} disk_file_t;

static size_t disk_file_read(void *user, uint64_t offset, void *buf, size_t n)
{
	FILE *f = (FILE *)user;
	return seek64(f, (int64_t)offset, SEEK_SET) == 0 ? fread(buf, 1, n, f) : 0;
}

static size_t disk_file_write(void *user, uint64_t offset, const void *buf, size_t n)
{
	FILE *f = (FILE *)user;
	return seek64(f, (int64_t)offset, SEEK_SET) == 0 ? fwrite(buf, 1, n, f) : 0;
}

/* the file's bytes now: another machine with the disk on its chain may have made it longer */
static uint64_t disk_file_length(void *user)
{
	FILE *f = (FILE *)user;
	return seek64(f, 0, SEEK_END) == 0 ? (uint64_t)tell64(f) : 0;
}

/* the file taken for this machine alone, or let go: a lock every machine with the image open honours */
static int disk_file_hold(void *user, int on)
{
	FILE *f = (FILE *)user;
#ifdef _WIN32
	OVERLAPPED at = { 0 };
	const HANDLE h = (HANDLE)_get_osfhandle(_fileno(f));
	return on ? LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &at) != 0 : UnlockFileEx(h, 0, 1, 0, &at) != 0;
#else
	return flock(fileno(f), on ? LOCK_EX : LOCK_UN) == 0;
#endif
}

static bool disk_read(void *user, uint64_t block, uint32_t count, void *data)
{
	disk_file_t *d = (disk_file_t *)user;
	const size_t bytes = (size_t)count * d->disk.block_size;
	return d->io.read(d->io.user, block * d->disk.block_size, data, bytes) == bytes;
}

static bool disk_write(void *user, uint64_t block, uint32_t count, const void *data)
{
	disk_file_t *d = (disk_file_t *)user;
	const size_t bytes = (size_t)count * d->disk.block_size;
	return d->io.write(d->io.user, block * d->disk.block_size, data, bytes) == bytes && fflush(d->f) == 0;
}

static bool cue_read(void *user, uint64_t block, uint32_t count, void *data)
{
	disk_file_t *d = (disk_file_t *)user;
	const size_t bytes = (size_t)count * 2048;
	return d->data != SYFS_NO_NODE && syfs_read(d->image, d->data, SYFS_AS_RAW, block * 2048, data, bytes) == bytes;
}

/* whole sectors of audio: a track's own, and silence where no audio track has the sector */
static bool cue_read_audio(void *user, uint32_t sector, uint32_t count, void *data)
{
	disk_file_t *d = (disk_file_t *)user;
	uint8_t *out = (uint8_t *)data;
	for (; count; count--, sector++, out += 2352)
	{
		unsigned k = 0;
		while (k < d->disk.track_count && !(sector >= d->tracks[k].start && sector - d->tracks[k].start < d->sectors[k]))
			k++;
		if (k == d->disk.track_count || (d->tracks[k].control & SCEMU_TRACK_DATA)
		    || syfs_read(d->image, d->nodes[k], SYFS_AS_RAW, (uint64_t)(sector - d->tracks[k].start) * 2352, out, 2352) != 2352)
			memset(out, 0, 2352);
	}
	return true;
}

static int64_t node_int(syfs_image *im, syfs_node n, syfs_key key, int64_t none)
{
	int64_t v = none;
	syfs_get_int(im, n, key, &v);
	return v;
}

/* a compact disc of a cue sheet and the files it names, through synthfs */
static scemu_disk_t *cue_open(const char *path, char *err, size_t err_size)
{
	char why[300] = "";
	disk_file_t *d = (disk_file_t *)calloc(1, sizeof(*d));
	if (d)
		d->image = syfs_open_path(path, why, sizeof(why));
	if (!d || !d->image || node_int(d->image, SYFS_ROOT, SYFS_PROP_CONTAINER, SYFS_NONE) != SYFS_CONTAINER_CUE)
	{
		snprintf(err, err_size, "%s: %s", path, !d ? "out of memory" : why[0] ? why : "not a cue sheet");
		scemu_disk_close(d ? &d->disk : NULL);
		return NULL;
	}
	const size_t all = syfs_list(d->image, SYFS_ROOT, SYFS_REL_CHILDREN, NULL, 0);
	syfs_node *kids = (syfs_node *)malloc((all ? all : 1) * sizeof(*kids));
	const size_t count = kids ? syfs_list(d->image, SYFS_ROOT, SYFS_REL_CHILDREN, kids, all) : 0;
	d->data = SYFS_NO_NODE;
	for (size_t k = 0; k < count && k < all && d->disk.track_count < 99; k++)
	{
		syfs_info info;
		if (!syfs_node_info(d->image, kids[k], &info) || info.type != SYFS_TYPE_TRACK)
			continue;
		const unsigned t = d->disk.track_count++;
		const bool audio = node_int(d->image, kids[k], SYFS_PROP_RATE, 0) != 0;
		d->nodes[t] = kids[k];
		d->sectors[t] = (uint32_t)node_int(d->image, kids[k], SYFS_PROP_SECTORS, 0);
		scemu_track_t lit = { (uint8_t)(info.number + 1),
			(uint8_t)(!audio ? SCEMU_TRACK_DATA : node_int(d->image, kids[k], SYFS_PROP_EMPHASIS, 0) ? SCEMU_TRACK_EMPHASIS : 0),
			(uint32_t)node_int(d->image, kids[k], SYFS_PROP_SECTOR, 0) };
		d->tracks[t] = lit;
		if (!audio && d->data == SYFS_NO_NODE && info.size)
		{
			d->data = kids[k];
			d->disk.blocks = info.size / 2048;
		}
	}
	free(kids);
	d->disk.lead_out = (uint32_t)node_int(d->image, SYFS_ROOT, SYFS_PROP_SECTORS, 0);
	if (!d->disk.track_count || !d->disk.lead_out)
	{
		snprintf(err, err_size, "%s: the sheet's disc has no tracks", path);
		scemu_disk_close(&d->disk);
		return NULL;
	}
	if (d->data == SYFS_NO_NODE)
		d->disk.blocks = d->disk.lead_out;
	d->disk.block_size = 2048;
	d->disk.read_only = true;
	d->disk.read = cue_read;
	d->disk.user = d;
	d->disk.tracks = d->tracks;
	d->disk.read_audio = cue_read_audio;
	return &d->disk;
}

int32_t *scemu_wav_load(const char *path, uint32_t *rate, size_t *frames, char *why, size_t why_size)
{
	size_t size;
	uint8_t *f = (uint8_t *)scemu_file_load(path, &size);
	if (!f)
	{
		snprintf(why, why_size, "%s: cannot read", path);
		return NULL;
	}
	int32_t *out = NULL;
	unsigned channels = 0, bits = 0, file_rate = 0, format = 0;
	const uint8_t *data = NULL;
	size_t data_size = 0;
	if (size < 12 || memcmp(f, "RIFF", 4) || memcmp(f + 8, "WAVE", 4))
	{
		snprintf(why, why_size, "%s: not a WAV file", path);
		goto done;
	}
	for (size_t at = 12; at + 8 <= size;)
	{
		const uint32_t len = f[at + 4] | f[at + 5] << 8 | f[at + 6] << 16 | (uint32_t)f[at + 7] << 24;
		const uint8_t *c = f + at + 8;
		const size_t have = size - at - 8 < len ? size - at - 8 : len;
		if (!memcmp(f + at, "fmt ", 4) && have >= 16)
		{
			format = c[0] | c[1] << 8;
			channels = c[2] | c[3] << 8;
			file_rate = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
			bits = c[14] | c[15] << 8;
			if (format == 0xfffe && have >= 26)
				format = c[24] | c[25] << 8;
		}
		else if (!memcmp(f + at, "data", 4))
		{
			data = c;
			data_size = have;
		}
		at += 8 + (size_t)len + (len & 1);
	}
	{
		const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32), real = format == 3 && bits == 32;
		if ((!pcm && !real) || !channels || !data)
		{
			snprintf(why, why_size, "%s: not 8-, 16-, 24- or 32-bit PCM or 32-bit float", path);
			goto done;
		}
		if (!file_rate)
		{
			snprintf(why, why_size, "%s: no sample rate", path);
			goto done;
		}
		*rate = file_rate;
		const unsigned step = bits / 8;
		*frames = data_size / (step * channels);
		out = (int32_t *)malloc((*frames ? *frames : 1) * 2 * sizeof(int32_t));
		if (!out)
		{
			snprintf(why, why_size, "out of memory");
			goto done;
		}
		for (size_t n = 0; n < *frames; n++)
			for (unsigned ch = 0; ch < 2; ch++)
			{
				const uint8_t *b = data + (n * channels + (ch < channels ? ch : 0)) * step;
				const uint32_t u = (uint32_t)b[0] | (step > 1 ? (uint32_t)b[1] << 8 : 0) | (step > 2 ? (uint32_t)b[2] << 16 : 0)
				                 | (step > 3 ? (uint32_t)b[3] << 24 : 0);
				int32_t v;
				if (real)
				{
					float x;
					memcpy(&x, &u, 4);
					const double s = (double)x * 8388608.0;
					v = s >= 8388607.0 ? 0x7fffff : s <= -8388608.0 ? -0x800000 : (int32_t)lrint(s);
				}
				else
					v = step == 1 ? ((int32_t)u - 128) << 16 : step == 2 ? (int16_t)u * 256 : step == 3 ? (int32_t)(u << 8) >> 8 : (int32_t)u >> 8;
				out[2 * n + ch] = v;
			}
	}
done:
	free(f);
	return out;
}

/* whole sectors of a WAV file's disc, silence past its end */
static bool wav_read_audio(void *user, uint32_t sector, uint32_t count, void *data)
{
	disk_file_t *d = (disk_file_t *)user;
	uint8_t *out = (uint8_t *)data;
	for (; count; count--, sector++, out += 2352)
	{
		if (sector >= d->disk.lead_out)
		{
			memset(out, 0, 2352);
			continue;
		}
		const int16_t *s = d->pcm + (size_t)sector * 588 * 2;
		for (int k = 0; k < 588 * 2; k++)
		{
			out[2 * k] = (uint8_t)s[k];
			out[2 * k + 1] = (uint8_t)((uint16_t)s[k] >> 8);
		}
	}
	return true;
}

/* a WAV file's disc has no data track */
static bool wav_read(void *user, uint64_t block, uint32_t count, void *data)
{
	(void)user;
	(void)block;
	memset(data, 0, (size_t)count * 2048);
	return false;
}

/* a WAV file as a disc of one audio track, its sound converted to 44.1 kHz (the best sinc) and 16 bits */
static scemu_disk_t *wav_open(const char *path, char *err, size_t err_size)
{
	uint32_t rate = 0;
	size_t frames = 0;
	int32_t *words = scemu_wav_load(path, &rate, &frames, err, err_size);
	if (!words)
		return NULL;
	const size_t out_frames = (size_t)(((uint64_t)frames * 44100 + rate - 1) / rate);
	int32_t *cd = rate == 44100 ? words : resample_words(words, frames, 2, rate, 44100, out_frames);
	const uint32_t sectors = (uint32_t)((out_frames + 587) / 588);
	disk_file_t *d = cd && sectors ? (disk_file_t *)calloc(1, sizeof(*d)) : NULL;
	if (d)
		d->pcm = (int16_t *)calloc((size_t)sectors * 588 * 2, sizeof(int16_t));
	if (!d || !d->pcm)
	{
		snprintf(err, err_size, "%s: %s", path, sectors ? "out of memory" : "no frames");
		if (cd != words)
			free(cd);
		free(words);
		scemu_disk_close(d ? &d->disk : NULL);
		return NULL;
	}
	for (size_t n = 0; n < 2 * out_frames; n++)
	{
		const int32_t v = (cd[n] + 128) >> 8;
		d->pcm[n] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
	if (cd != words)
		free(cd);
	free(words);
	scemu_track_t lit = { 1, 0, 0 };
	d->tracks[0] = lit;
	d->sectors[0] = sectors;
	d->disk.track_count = 1;
	d->disk.lead_out = sectors;
	d->disk.blocks = sectors;
	d->disk.block_size = 2048;
	d->disk.read_only = true;
	d->disk.read = wav_read;
	d->disk.user = d;
	d->disk.tracks = d->tracks;
	d->disk.read_audio = wav_read_audio;
	return &d->disk;
}

scemu_disk_t *scemu_disk_open(const char *path, scemu_medium_kind_t kind, bool writable, char *err, size_t err_size)
{
	const uint32_t block = kind == SCEMU_MEDIUM_CDROM ? 2048u : kind == SCEMU_MEDIUM_SMARTMEDIA ? 1u : 512u;
	const char *dot = strrchr(path, '.');
	if (kind == SCEMU_MEDIUM_CDROM && dot && !strcasecmp(dot, ".cue"))
		return cue_open(path, err, err_size);
	if (kind == SCEMU_MEDIUM_CDROM && dot && !strcasecmp(dot, ".wav"))
		return wav_open(path, err, err_size);
	if (kind == SCEMU_MEDIUM_CDROM || (kind == SCEMU_MEDIUM_FLOPPY && dot && !strcasecmp(dot, ".out")))
		writable = false;
	FILE *f = fopen(path, writable ? "r+b" : "rb");
	if (!f)
	{
		snprintf(err, err_size, "%s: cannot open", path);
		return NULL;
	}
	int64_t size = -1;
	if (seek64(f, 0, SEEK_END) == 0)
		size = tell64(f);
	/* a hard disk or a card in a VHD is its sectors, which synthfs reads and writes; any other image is its file's bytes */
	disk_file_t *d = (disk_file_t *)calloc(1, sizeof(*d));
	if (!d)
	{
		fclose(f);
		snprintf(err, err_size, "out of memory");
		return NULL;
	}
	/* several machines may have one disk on their chains: nothing of the file is kept here, so that each reads what
	 * another wrote, and a VHD's file is held while it grows */
	setvbuf(f, NULL, _IONBF, 0);
	d->f = f;
	syfs_io lit = { f, disk_file_read, writable ? disk_file_write : NULL, (uint64_t)size, disk_file_length, disk_file_hold };
	d->io = lit;
	/* a dynamic VHD by its first bytes, which stay put: its last move while another machine adds to it; a fixed one by
	 * its last */
	uint8_t first[8] = { 0 }, last[8] = { 0 };
	if ((kind == SCEMU_MEDIUM_DISK || kind == SCEMU_MEDIUM_SMARTMEDIA) && size >= 512
	    && ((disk_file_read(f, 0, first, 8) == 8 && !memcmp(first, "conectix", 8))
	        || (disk_file_read(f, (uint64_t)size - 512, last, 8) == 8 && !memcmp(last, "conectix", 8))))
	{
		const syfs_io file = d->io;
		int64_t container = SYFS_NONE;
		d->image = syfs_open(&file, NULL, 0);
		if (d->image)
			syfs_get_int(d->image, SYFS_ROOT, SYFS_PROP_CONTAINER, &container);
		if (container == SYFS_CONTAINER_VHD && syfs_image_io(d->image, &d->io))
			size = (int64_t)d->io.size;
		else if (d->image)
		{
			syfs_close(d->image);
			d->image = NULL;
		}
	}
	Media probe = { .block_size = block, .blocks = (uint64_t)size / block };
	const char *wrong = size <= 0 || size % block ? "not a whole number of blocks"
	                  : kind == SCEMU_MEDIUM_FLOPPY && !probe.geometry()
	                    ? "not a floppy's size (720 KB or 1.44 MB, 80 cylinders or 81)" : NULL;
	if (wrong)
	{
		snprintf(err, err_size, "%s: %s", path, wrong);
		scemu_disk_close(&d->disk);
		return NULL;
	}
	d->disk.block_size = block;
	d->disk.blocks = (uint64_t)size / block;
	d->disk.read_only = !writable;
	d->disk.read = disk_read;
	d->disk.write = writable ? disk_write : NULL;
	d->disk.user = d;
	return &d->disk;
}

void scemu_disk_close(scemu_disk_t *disk)
{
	if (!disk)
		return;
	disk_file_t *d = (disk_file_t *)disk;
	if (d->image)
		syfs_close(d->image);
	if (d->f)
		fclose(d->f);
	free(d->pcm);
	free(d);
}

static size_t zeros_read(void *user, uint64_t offset, void *buf, size_t n)
{
	(void)user;
	(void)offset;
	memset(buf, 0, n);
	return n;
}

static bool blank_create(const char *path, int64_t bytes, char *err, size_t err_size)
{
	FILE *f = fopen(path, "rb");
	if (f)
	{
		fclose(f);
		return snprintf(err, err_size, "%s: there is a file there already", path), false;
	}
	if (!(f = fopen(path, "wb")))
		return snprintf(err, err_size, "%s: cannot write", path), false;
	/* a .vhd is a dynamic VHD of the size, which holds nothing until it is written; any other name the zeros themselves */
	const char *dot = strrchr(path, '.');
	bool ok;
	if (dot && !strcasecmp(dot, ".vhd"))
	{
		const syfs_io zeros = { NULL, zeros_read, NULL, (uint64_t)bytes, NULL, NULL }, to = { f, NULL, disk_file_write, 0, NULL, NULL };
		ok = syfs_convert(&zeros, &to, SYFS_CONTAINER_VHD, NULL, 0) != 0;
	}
	else
		ok = seek64(f, bytes - 1, SEEK_SET) == 0 && fputc(0, f) == 0;
	if (fclose(f) != 0 || !ok)
	{
		remove(path);
		return snprintf(err, err_size, "%s: cannot write it", path), false;
	}
	return true;
}

bool scemu_disk_create(const char *path, unsigned mb, char *err, size_t err_size)
{
	if (!mb || mb > 4096)
		return snprintf(err, err_size, "1 to 4096 MB"), false;
	return blank_create(path, (int64_t)mb * 1048576, err, err_size);
}

bool scemu_floppy_create(const char *path, unsigned kb, char *err, size_t err_size)
{
	if (kb != 720 && kb != 1440)
		return snprintf(err, err_size, "720 or 1440 KB"), false;
	return blank_create(path, (int64_t)kb * 1024, err, err_size);
}

bool scemu_medium_parse(const char *spec, scemu_medium_file_t *unit)
{
	if (!strncasecmp(spec, "fd", 2))
	{
		const char *rest = spec + 2;
		int n = 0;
		if (*rest >= '0' && *rest <= '9')
			n = *rest++ - '0';
		if (*rest != '=' || n >= SCEMU_FLOPPY_DRIVES || !rest[1])
			return false;
		unit->drive = SCEMU_DRIVE_FLOPPY(n);
		unit->kind = SCEMU_MEDIUM_FLOPPY;
		unit->path = rest + 1;
		return true;
	}
	if (spec[0] < '0' || spec[0] >= '0' + SCEMU_SCSI_IDS || spec[1] != '=')
		return false;
	unit->drive = spec[0] - '0';
	const char *rest = spec + 2;
	unit->kind = SCEMU_MEDIUM_NONE;
	static const struct { const char *word; scemu_medium_kind_t kind; } WORDS[] = {
		{ "cd", SCEMU_MEDIUM_CDROM }, { "hd", SCEMU_MEDIUM_DISK }, { "mo", SCEMU_MEDIUM_MO }, { "syquest", SCEMU_MEDIUM_SYQUEST }
	};
	for (const auto &w : WORDS)
	{
		const size_t n = strlen(w.word);
		if (!strncasecmp(rest, w.word, n) && (rest[n] == ':' || (!rest[n] && w.kind != SCEMU_MEDIUM_DISK)))
		{
			unit->kind = w.kind;
			rest += rest[n] ? n + 1 : n;
			break;
		}
	}
	unit->path = *rest ? rest : NULL;
	if (unit->kind == SCEMU_MEDIUM_NONE)
	{
		if (!unit->path)
			return false;
		const char *dot = strrchr(unit->path, '.');
		unit->kind = dot && (!strcasecmp(dot, ".iso") || !strcasecmp(dot, ".cdr") || !strcasecmp(dot, ".cue")) ? SCEMU_MEDIUM_CDROM
		                                                                                                    : SCEMU_MEDIUM_DISK;
	}
	return unit->path != NULL || unit->kind == SCEMU_MEDIUM_CDROM || unit->kind == SCEMU_MEDIUM_MO || unit->kind == SCEMU_MEDIUM_SYQUEST;
}

void scemu_safe_name(const char *name, const char *none, char *out, size_t size)
{
	size_t n = 0;
	const size_t most = size - 1 < SCEMU_NAME_MAX ? size - 1 : SCEMU_NAME_MAX;
	for (const char *p = name ? name : ""; *p && n < most; p++)
	{
		const unsigned char c = (unsigned char)*p;
		out[n] = c < 32 || c == 127 || strchr("/\\:*?\"<>|", c) || (!n && c == '.') ? '_' : (char)c;
		n++;
	}
	/* (a character of several bytes not cut in two) */
	if (name && ((unsigned char)name[n] & 0xC0) == 0x80)
	{
		while (n && ((unsigned char)out[n - 1] & 0xC0) == 0x80)
			n--;
		if (n && (unsigned char)out[n - 1] >= 0xC0)
			n--;
	}
	while (n && out[n - 1] == ' ')
		n--;
	out[n] = 0;
	if (!n)
		snprintf(out, size, "%s", none);
}

scemu_file_id_t scemu_file_id(const char *path, const struct stat *st)
{
#ifdef _WIN32
	/* the C library's stat tells no inode here */
	(void)st;
	BY_HANDLE_FILE_INFORMATION info;
	const HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
	                             FILE_FLAG_BACKUP_SEMANTICS, NULL);
	const bool told = h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &info);
	if (h != INVALID_HANDLE_VALUE)
		CloseHandle(h);
	if (told && (info.nFileIndexHigh || info.nFileIndexLow))
		return { info.dwVolumeSerialNumber, (uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow };
	/* a file system without one: the full path's hash */
	char full[4096];
	const DWORD n = GetFullPathNameA(path, sizeof(full), full, NULL);
	const char *s = n && n < sizeof(full) ? full : path;
	uint64_t hash = 0xcbf29ce484222325ull;
	for (; *s; s++)
		hash = (hash ^ (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s)) * 0x100000001b3ull;
	return { 1ull << 32, hash };
#else
	(void)path;
	return { (uint64_t)st->st_dev, (uint64_t)st->st_ino };
#endif
}

bool scemu_same_file(const char *a, const char *b)
{
	struct stat x, y;
	if (stat(a, &x) || stat(b, &y))
		return false;
	const scemu_file_id_t i = scemu_file_id(a, &x), j = scemu_file_id(b, &y);
	return i.dev == j.dev && i.ino == j.ino;
}

bool scemu_open_folder(const char *dir)
{
	const char *seam = getenv("SCEMU_OPEN_FOLDER");
#ifdef _WIN32
	if (seam && seam[0])
		return _spawnlp(_P_NOWAIT, seam, seam, dir, NULL) != -1;
	char shell[1024];
	snprintf(shell, sizeof(shell), "%s", dir);
	for (char *c = shell; *c; c++)
		if (*c == '/')
			*c = '\\';
	return (INT_PTR)ShellExecuteA(NULL, "open", shell, NULL, NULL, SW_SHOWNORMAL) > 32;
#else
#ifdef __APPLE__
	const char *program = seam && seam[0] ? seam : "open";
#else
	const char *program = seam && seam[0] ? seam : "xdg-open";
#endif
	const char *argv[] = { program, dir[0] ? dir : "/", NULL };
	pid_t pid;
	return !posix_spawnp(&pid, program, NULL, NULL, (char *const *)argv, ::environ);
#endif
}

void scemu_show_folder(const char *path)
{
	char dir[1024];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
#ifdef _WIN32
	char *back = strrchr(dir, '\\');
	if (!slash || (back && back > slash))
		slash = back;
	if (!slash)
		return;
	slash[slash == dir || slash[-1] == ':'] = 0;
#else
	if (!slash)
		return;
	slash[slash == dir] = 0;
#endif
	scemu_open_folder(dir);
}
}
