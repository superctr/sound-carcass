/* A profile's machine as a player holds it (machine.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include "host/machine.h"
#include "host/input_knobs.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "host/files.h"
#include "host/glass.h"
#include "host/regions.h"
#include "host/combos.h"
#include "host/keys.h"
#include "host/build.h"
#include "host/states.h"
#include "host/product.h"
#include "synthfs/synthfs.h"

namespace scemu::host
{

bool scmachine_queue_put(scmachine_queue_t *q, const uint8_t *bytes, size_t n)
{
	size_t h = atomic_load(&q->head);
	const size_t t = atomic_load(&q->tail);
	if (n > SCMACHINE_QUEUE - 1 - (h - t))
		return false;
	for (size_t i = 0; i < n; i++)
		q->data[(h + i) % SCMACHINE_QUEUE] = bytes[i];
	atomic_store(&q->head, h + n);
	return true;
}

/* the next bytes, left in the queue until dropped */
static size_t queue_peek(scmachine_queue_t *q, uint8_t *out, size_t max)
{
	const size_t h = atomic_load(&q->head);
	size_t t = atomic_load(&q->tail), n = 0;
	while (t != h && n < max)
		out[n++] = q->data[t++ % SCMACHINE_QUEUE];
	return n;
}

static void queue_drop(scmachine_queue_t *q, size_t n) { atomic_store(&q->tail, atomic_load(&q->tail) + n); }
static bool queue_empty(scmachine_queue_t *q) { return atomic_load(&q->head) == atomic_load(&q->tail); }

size_t scmachine_queue_take(scmachine_queue_t *q, uint8_t *out, size_t max)
{
	const size_t n = queue_peek(q, out, max);
	queue_drop(q, n);
	return n;
}

static void queue_clear(scmachine_queue_t *q) { atomic_store(&q->tail, atomic_load(&q->head)); }

/* the machine is another one now, or in another state: a message of the editor's partly in it, with all behind it, and what
 * else waited are let go of */
static void feed_cut(scmachine_t *mc)
{
	for (int port = 0; port < SCMACHINE_PORTS; port++)
	{
		if (mc->feeding[port] == SCMACHINE_FEED_EDITOR)
			queue_clear(&mc->to_machine[port]);
		queue_clear(&mc->late[port]);
		mc->feeding[port] = SCMACHINE_FEED_NONE;
	}
}

/* ---------------------------------------------------------------- answers */

void sctext_put(sctext_t *t, const char *format, ...)
{
	va_list args;
	for (;;)
	{
		va_start(args, format);
		const int n = vsnprintf(t->s ? t->s + t->n : NULL, t->s ? t->cap - t->n : 0, format, args);
		va_end(args);
		if (n < 0)
			return;
		if (t->s && t->n + (size_t)n < t->cap)
		{
			t->n += (size_t)n;
			return;
		}
		t->cap = (t->cap + (size_t)n + 1) * 2;
		char *grown = (char *)realloc(t->s, t->cap);
		if (!grown)
			return;
		t->s = grown;
	}
}

void sctext_str(sctext_t *t, const char *s)
{
	sctext_put(t, "\"");
	for (; *s; s++)
		if (*s == '"' || *s == '\\')
			sctext_put(t, "\\%c", *s);
		else if ((unsigned char)*s < 0x20)
			sctext_put(t, "\\u%04x", *s);
		else
			sctext_put(t, "%c", *s);
	sctext_put(t, "\"");
}

char *sctext_answer(const char *ok_or_error)
{
	sctext_t t = { 0 };
	if (ok_or_error)
	{
		sctext_put(&t, "{\"error\":");
		sctext_str(&t, ok_or_error);
		sctext_put(&t, "}");
	}
	else
		sctext_put(&t, "{\"ok\":true}");
	return t.s;
}

/* ---------------------------------------------------------------- profiles and ROM sets as JSON */

/* a folder's entries by name, sorted (scandir's, which Windows lacks): malloc'd names, their count, -1 for no folder */
static int cmp_names(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static int list_dir(const char *dir, char ***out)
{
	DIR *d = dir && dir[0] ? opendir(dir) : NULL;
	if (!d)
		return -1;
	char **names = NULL;
	int n = 0, cap = 0;
	for (struct dirent *e; (e = readdir(d));)
	{
		if (n == cap)
		{
			char **grown = (char * *)(char * *)realloc(names, (size_t)(cap = cap ? cap * 2 : 32) * sizeof(*names));
			if (!grown)
				break;
			names = grown;
		}
		if ((names[n] = (char *)malloc(strlen(e->d_name) + 1)))
			strcpy(names[n++], e->d_name);
	}
	closedir(d);
	qsort(names, (size_t)n, sizeof(*names), cmp_names);
	*out = names;
	return n;
}

/* what a board image says it is: "name", and "label" and mostly "title" for one of Roland's */
static void put_board(sctext_t *t, const scemu_board_info_t *info)
{
	sctext_put(t, "\"name\":");
	sctext_str(t, info->name);
	if (info->label[0])
	{
		sctext_put(t, ",\"label\":");
		sctext_str(t, info->label);
		if (info->title[0])
		{
			sctext_put(t, ",\"title\":");
			sctext_str(t, info->title);
		}
	}
}

/* what each file looked at for a board said it was, by its path, size and time (in nanoseconds): a folder is walked
 * again each time the ROM sets are asked for, its files read again only where they have changed, or had changed so
 * shortly before they were read that a change after it could keep the time */
static int64_t time_of(const struct stat *st)
{
#if defined(_WIN32)
	return (int64_t)st->st_mtime * 1000000000;
#elif defined(__APPLE__)
	return (int64_t)st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#else
	return (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}

typedef struct board_seen
{
	int64_t mtime;
	uint64_t size;
	bool board;
	scemu_board_info_t info;
} board_seen_t;
static std::unordered_map<std::string, board_seen_t> boards_seen;
static std::mutex boards_seen_lock;

static bool board_of_file(const char *path, const struct stat *st, scemu_board_info_t *info)
{
	std::lock_guard<std::mutex> hold(boards_seen_lock);
	const auto [at, fresh] = boards_seen.try_emplace(path);
	board_seen_t *seen = &at->second;
	if (!fresh && seen->mtime == time_of(st) && seen->size == (uint64_t)st->st_size)
	{
		*info = seen->info;
		return seen->board;
	}
	const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	const bool settled = time_of(st) < now - 2000000000LL;
	seen->mtime = settled ? time_of(st) : -1;
	seen->size = (uint64_t)st->st_size;
	seen->board = scemu_board_of_candidate(path, seen->size, &seen->info);
	*info = seen->info;
	return seen->board;
}

/* the board and PCM card images under DIR, `depth` levels deep, known by their contents; the reissues left out */
static void boards_in(sctext_t *t, const char *dir, int depth, bool *first)
{
	char **names;
	const int n = list_dir(dir, &names);
	for (int i = 0; i < n; i++)
	{
		const char *name = names[i];
		char path[4096];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", dir, name);
		if (name[0] != '.' && !stat(path, &st))
		{
			scemu_board_info_t info;
			if (S_ISDIR(st.st_mode) && depth > 1)
				boards_in(t, path, depth - 1, first);
			else if (S_ISREG(st.st_mode) && scemu_board_candidate(path, (uint64_t)st.st_size) && board_of_file(path, &st, &info) && !info.reissue)
			{
				sctext_put(t, "%s{\"kind\":\"%s\",", *first ? "" : ",",
				    info.kind == SCEMU_SLOT_SRX ? "srx" : info.kind == SCEMU_SLOT_PCM ? "pcm" : "srjv80");
				put_board(t, &info);
				if (info.kind == SCEMU_SLOT_PCM)
				{
					/* the models whose slot it is for */
					size_t count = 0;
					const scemu_model_info_t *models = scemu_models(&count);
					bool one = true;
					sctext_put(t, ",\"fits\":[");
					for (size_t m = 0; m < count; m++)
						if (models[m].sockets.pcm_card && scemu_board_fits(models[m].name, info.label))
						{
							sctext_put(t, "%s\"%s\"", one ? "" : ",", models[m].name);
							one = false;
						}
					sctext_put(t, "]");
				}
				sctext_put(t, ",\"path\":");
				sctext_str(t, path);
				sctext_put(t, "}");
				*first = false;
			}
		}
		free(names[i]);
	}
	if (n >= 0)
		free(names);
}

/* a profile's keys as JSON; whole, with its name and file and its boards' files made whole and known */
void scmachine_put_profile(sctext_t *t, const scgui_profile_t *p, bool whole)
{
	sctext_put(t, "{\"model\":\"%s\",\"rom\":", p->model);
	sctext_str(t, p->rom);
	sctext_put(t, ",\"roms\":");
	sctext_str(t, p->roms);
	sctext_put(t, ",\"boards_dir\":");
	sctext_str(t, p->boards);
	sctext_put(t, ",\"boards\":[");
	for (int i = 0; i < SCGUI_BOARDS; i++)
	{
		sctext_put(t, i ? "," : "");
		sctext_str(t, p->board[i]);
	}
	sctext_put(t, "],\"pcm_card\":");
	sctext_str(t, p->pcm_card);
	sctext_put(t, ",\"data_card\":");
	sctext_str(t, p->data_card);
	sctext_put(t, ",\"data_card_protect\":%s,\"simm\":[%u,%u,%u],\"scsi\":[", p->data_card_protect ? "true" : "false", p->simm[0], p->simm[1],
	    p->simm[2]);
	for (int id = 0; id < SCGUI_SCSI_IDS; id++)
	{
		sctext_put(t, id ? "," : "");
		sctext_str(t, p->scsi[id]);
	}
	sctext_put(t, "],\"cd_speed\":%u,\"floppy\":", p->cd_speed);
	sctext_str(t, p->floppy);
	sctext_put(t, ",\"system_disk\":");
	sctext_str(t, p->system_disk);
	sctext_put(t, ",\"drive_sounds\":%s,\"option_board\":%s,\"ext_port\":", p->drive_sounds ? "true" : "false",
	           p->option_board ? "true" : "false");
	sctext_str(t, p->ext_port);
	sctext_put(t, ",\"player_to\":");
	sctext_str(t, p->player_to);
	sctext_put(t, ",\"nvram\":");
	sctext_str(t, p->nvram);
	sctext_put(t, ",\"nvram_format\":\"%s\",\"fix_timer_relink\":%s,\"fix_xfer_masked\":%s,\"fix_dt1_dp\":%s,\"reset\":",
	    p->nvram_mame ? "mame" : "native", p->fix_timer_relink ? "true" : "false", p->fix_xfer_masked ? "true" : "false",
	    p->fix_dt1_dp ? "true" : "false");
	sctext_str(t, p->reset);
	sctext_put(t, ",\"map\":");
	sctext_str(t, p->map);
	sctext_put(t, ",\"program_version\":");
	sctext_str(t, p->program_version);
	sctext_put(t, ",\"files\":{");
	for (int f = 0; f < p->file_count; f++)
	{
		sctext_put(t, "%s\"%s\":", f ? "," : "", p->file[f].role);
		sctext_str(t, p->file[f].path);
	}
	sctext_put(t, "}");
	if (whole)
	{
		sctext_put(t, ",\"name\":");
		sctext_str(t, p->name);
		sctext_put(t, ",\"path\":");
		sctext_str(t, p->path);
		sctext_put(t, ",\"board_paths\":[");
		for (int i = 0; i < SCGUI_BOARDS; i++)
		{
			char path[1024];
			scgui_profile_place(p, p->board[i], path, sizeof(path));
			sctext_put(t, i ? "," : "");
			sctext_str(t, path);
		}
		sctext_put(t, "],\"board_info\":[");
		for (int i = 0; i < SCGUI_BOARDS; i++)
		{
			char path[1024];
			scemu_board_info_t info;
			scgui_profile_place(p, p->board[i], path, sizeof(path));
			sctext_put(t, i ? "," : "");
			if (path[0] && scemu_board_identify_file(path, &info))
			{
				sctext_put(t, "{");
				put_board(t, &info);
				sctext_put(t, "}");
			}
			else
				sctext_put(t, "null");
		}
		char path[1024];
		scemu_board_info_t info;
		scgui_profile_place(p, p->pcm_card, path, sizeof(path));
		sctext_put(t, "],\"pcm_card_path\":");
		sctext_str(t, path);
		sctext_put(t, ",\"pcm_card_info\":");
		if (path[0] && scemu_board_identify_file(path, &info))
		{
			sctext_put(t, "{");
			put_board(t, &info);
			sctext_put(t, "}");
		}
		else
			sctext_put(t, "null");
	}
	sctext_put(t, "}");
}

bool scmachine_profile_changed(const scgui_profile_t *running, const scgui_profile_t *now)
{
	scgui_profile_t *p = (scgui_profile_t *)malloc(sizeof(*p));
	if (!p)
		return false;
	*p = *now;
	memcpy(p->reset, running->reset, sizeof(p->reset));
	memcpy(p->map, running->map, sizeof(p->map));
	memcpy(p->ext_port, running->ext_port, sizeof(p->ext_port));
	memcpy(p->player_to, running->player_to, sizeof(p->player_to));
	sctext_t a = { 0 }, b = { 0 };
	scmachine_put_profile(&a, running, false);
	scmachine_put_profile(&b, p, false);
	const bool changed = !a.s || !b.s || strcmp(a.s, b.s);
	free(a.s);
	free(b.s);
	free(p);
	return changed;
}

/* the emulated models with the ROM sets the settings s name: each one's directory, and with `look` whether the set is
 * there and what is wrong with it (found null without) */
static void put_sets(sctext_t *t, const scgui_settings_t *s, bool look)
{
	sctext_put(t, "[");
	bool first = true;
	size_t count;
	const scemu_model_info_t *models = scemu_models(&count);
	for (size_t m = 0; m < count && m < SCGUI_MODELS; m++)
	{
		const scemu_model_info_t *info = &models[m];
		if (!product_offers(info))
			continue;
		char dir[1024], status[1024];
		scgui_settings_romdir(s, info->name, dir, sizeof(dir));
		scgui_rom_file_t files[SCGUI_ROLES];
		scemu_rom_path_t paths[SCGUI_ROLES];
		const int count = scgui_rom_paths(s, NULL, info->name, paths, files, SCGUI_ROLES);
		status[0] = 0;
		const bool found = look && scemu_files_status(info->name, dir, paths, count, status, sizeof(status));
		sctext_put(t, "%s{\"name\":\"%s\",\"title\":\"%s\",\"series\":\"%s\",\"category\":", first ? "" : ",", info->name,
		    info->title, info->series);
		if (info->category)
			sctext_str(t, info->category);
		else
			sctext_put(t, "null");
		sctext_put(t, ",\"dir\":");
		sctext_str(t, dir);
		sctext_put(t, ",\"own\":");
		sctext_str(t, s->rom[m]);
		sctext_put(t, ",\"found\":%s,\"status\":", !look ? "null" : found ? "true" : "false");
		sctext_str(t, status);
		/* its files by role, each with its name in the set and the settings' path of its own, as written */
		scemu_rom_role_t roles[SCGUI_ROLES];
		const int n_roles = scemu_rom_roles(info->name, roles, SCGUI_ROLES);
		sctext_put(t, ",\"files\":[");
		for (int f = 0; f < n_roles; f++)
		{
			const char *own = "";
			for (int i = 0; i < s->file_count; i++)
				if (!strcmp(s->file[i].model, info->name) && !strcmp(s->file[i].role, roles[f].role))
					own = s->file[i].path;
			sctext_put(t, "%s{\"role\":\"%s\",\"name\":", f ? "," : "", roles[f].role);
			sctext_str(t, roles[f].name);
			sctext_put(t, ",\"size\":%zu,\"own\":", roles[f].size);
			sctext_str(t, own);
			sctext_put(t, "}");
		}
		sctext_put(t, "]");
		/* what the model takes: its sockets by the settings' letter, the panel's letter (the unit's, in order) and
		 * kind, and its cards */
		const scemu_model_sockets_t k = info->sockets;
		sctext_put(t, ",\"sockets\":[");
		for (int n = 0; n < k.srjv80 + k.srx; n++)
			sctext_put(t, "%s{\"socket\":\"%c\",\"label\":\"%c\",\"kind\":\"%s\"}", n ? "," : "",
			    n < k.srjv80 ? 'A' + n : 'E' + n - k.srjv80, 'A' + n, n < k.srjv80 ? "srjv80" : "srx");
		sctext_put(t, "],\"pcm_card\":%s,\"data_card\":", k.pcm_card ? "true" : "false");
		sctext_str(t, k.data_card ? k.data_card_kind : "");
		sctext_put(t, ",\"simm_slots\":%d,\"scsi_ids\":%d,\"cd_speed\":%d,\"floppy_drives\":%d,\"option_board\":", k.simm_slots, k.scsi_ids,
		    k.cd_speed, k.floppy_drives);
		sctext_str(t, k.option_board ? k.option_board : "");
		sctext_put(t, ",\"option_board_out\":%s", k.option_board_out ? "true" : "false");
		sctext_put(t, ",\"ext_port\":");
		sctext_str(t, k.ext_port ? k.ext_port : "");
		sctext_put(t, "}");
		first = false;
	}
	sctext_put(t, "]");
}

/* the settings' ROM sets: as written, made whole, and the sets they name */
void scmachine_put_romsets(sctext_t *t, const scgui_settings_t *s, bool look)
{
	char roms[1024], boards[1024];
	scgui_settings_roms(s, roms, sizeof(roms));
	scgui_settings_board_dir(s, boards, sizeof(boards));
	sctext_put(t, "{\"roms\":");
	sctext_str(t, s->roms);
	sctext_put(t, ",\"boards\":");
	sctext_str(t, s->boards);
	sctext_put(t, ",\"roms_dir\":");
	sctext_str(t, roms);
	sctext_put(t, ",\"board_dir\":");
	sctext_str(t, boards);
	sctext_put(t, ",\"looked\":%s,\"sets\":", look ? "true" : "false");
	put_sets(t, s, look);
	sctext_put(t, "}");
}

static bool board_in(const char *dir, int depth, const scemu_board_info_t *want, char *out, size_t size)
{
	char **names;
	const int n = list_dir(dir, &names);
	bool found = false;
	for (int i = 0; i < n; i++)
	{
		const char *name = names[i];
		char path[4096];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", dir, name);
		if (!found && name[0] != '.' && !stat(path, &st))
		{
			scemu_board_info_t info;
			if (S_ISDIR(st.st_mode) && depth > 1)
				found = board_in(path, depth - 1, want, out, size);
			else if (S_ISREG(st.st_mode) && scemu_board_identify_file(path, &info) && info.kind == want->kind
			         && info.number == want->number && !strcmp(info.name, want->name))
			{
				snprintf(out, size, "%s", path);
				found = true;
			}
		}
		free(names[i]);
	}
	if (n >= 0)
		free(names);
	return found;
}

/* ~/.mame/roms, where it is not `dir` itself: looked in after the folder given, as the ROM finder does */
static bool mame_roms_beside(const char *dir, char *out, size_t size)
{
	scgui_settings_place("~/.mame/roms", out, size);
	return out[0] && strcmp(out, dir);
}

void scmachine_find_boards(sctext_t *t, const char *dir, int depth, bool *first)
{
	char mame[1024];
	boards_in(t, dir, depth, first);
	if (mame_roms_beside(dir, mame, sizeof(mame)))
		boards_in(t, mame, depth, first);
}

bool scmachine_find_board(const char *dir, int depth, const scemu_board_info_t *want, char *out, size_t size)
{
	char mame[1024];
	return board_in(dir, depth, want, out, size) || (mame_roms_beside(dir, mame, sizeof(mame)) && board_in(mame, depth, want, out, size));
}

/* ---------------------------------------------------------------- the models */

int scmachine_groups(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && info->midi_input_count > 2 ? info->midi_input_count : 2;
}

bool scmachine_studio_canvas(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && !strcmp(info->series, "SD");
}

bool scmachine_sound_canvas(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && !strncmp(info->series, "SC", 2);
}

bool scmachine_analog(const char *model, const scgui_profile_t *p, bool forced_off, int *variant)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	*variant = 0;
	for (int k = 0; info && k < info->analog_variant_count; k++)
		if (!strcmp(p->analog_variant, info->analog_variants[k]))
			*variant = k;
	return info && info->analog_variant_count && !p->no_analog && !forced_off;
}

void scmachine_take_analog(scmachine_t *mc)
{
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!info || !info->analog_variant_count)
		return;
	int variant;
	const bool on = scmachine_analog(mc->profile.model, &mc->profile, mc->no_analog, &variant);
	scemu_set_analog(mc->m, on, variant);
}

void scmachine_put_analog(sctext_t *t, const char *model, const scgui_profile_t *p, bool forced_off)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	if (!info || !info->analog_variant_count)
	{
		sctext_put(t, "{\"analog\":null}");
		return;
	}
	int variant;
	scmachine_analog(model, p, forced_off, &variant);
	sctext_put(t, "{\"analog\":{\"on\":%s,\"variant\":\"%s\",\"variants\":[", p->no_analog ? "false" : "true", info->analog_variants[variant]);
	for (int k = 0; k < info->analog_variant_count; k++)
		sctext_put(t, "%s\"%s\"", k ? "," : "", info->analog_variants[k]);
	sctext_put(t, "],\"forced_off\":%s}}", forced_off ? "true" : "false");
}

static const char *const MAP_WORDS[] = { "native", "sc55", "sc88", "sc88pro", "sc8850" };

scemu_map_t scmachine_map_named(const char *word)
{
	for (int n = 0; n < (int)(sizeof(MAP_WORDS) / sizeof(MAP_WORDS[0])); n++)
		if (!strcmp(word, MAP_WORDS[n]))
			return (scemu_map_t)n;
	return SCEMU_MAP_NATIVE;
}

/* ---------------------------------------------------------------- the machine */

static void *card_keeper(void *user);

void scmachine_init(scmachine_t *mc, const scgui_settings_t *settings, const scmachine_hooks_t *hooks)
{
	mc->settings = settings;
	if (hooks)
		mc->hooks = *hooks;
	memset(&mc->drive_sound, 0, sizeof(mc->drive_sound));
	pthread_mutex_init(&mc->lock, NULL);
	pthread_mutex_init(&mc->progress_lock, NULL);
	pthread_mutex_init(&mc->card_lock, NULL);
	pthread_cond_init(&mc->card_wake, NULL);
	for (int c = 0; c < 2; c++)
	{
		atomic_store(&mc->in_gain[c], 1 << 16);
		atomic_store(&mc->in_post[c], 1 << 16);
		atomic_store(&mc->in_clip[c], (int64_t)0);
		atomic_store(&mc->in_hold[c], (int64_t)0x7fffff);
	}
	for (int k = 0; k < SCEMU_MAX_OUTPUTS; k++)
		atomic_store(&mc->out_gain[k], 1 << 16);
	for (int k = 0; k < SCEMU_MAX_INPUTS; k++)
		atomic_store(&mc->pair_gain[k], 1 << 16);
	atomic_store(&mc->cd_gain, 1 << 16);
	mc->digital_pair = -1;
	atomic_store(&mc->card_stop, false);
	mc->card_keeper_on = pthread_create(&mc->card_keeper, NULL, card_keeper, mc) == 0;
}

void scmachine_free(scmachine_t *mc)
{
	pthread_mutex_lock(&mc->card_lock);
	atomic_store(&mc->card_stop, true);
	pthread_cond_signal(&mc->card_wake);
	pthread_mutex_unlock(&mc->card_lock);
	if (mc->card_keeper_on)
		pthread_join(mc->card_keeper, NULL);
	mc->card_keeper_on = false;
	pthread_cond_destroy(&mc->card_wake);
	pthread_mutex_destroy(&mc->card_lock);
	pthread_mutex_destroy(&mc->lock);
	pthread_mutex_destroy(&mc->progress_lock);
	free(mc->listen_buf);
	mc->listen_buf = NULL;
	free(mc->display_frame);
	mc->display_frame = NULL;
}

void scmachine_progress(scmachine_t *mc, const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	pthread_mutex_lock(&mc->progress_lock);
	vsnprintf(mc->progress, sizeof(mc->progress), format, ap);
	pthread_mutex_unlock(&mc->progress_lock);
	va_end(ap);
}

bool scmachine_ready(scmachine_t *mc)
{
	return atomic_load(&mc->phase) == SCMACHINE_READY;
}

/* the boot's hook, every tenth of a second of the machine's: a look waiting for the lock gets it, the boot standing still
 * meanwhile */
static void boot_look(void *user)
{
	scmachine_t *mc = (scmachine_t *)user;
	pthread_mutex_unlock(&mc->lock);
	/* the lookers in turn; and a moment for any other thread waiting on the lock (a request of the window's while the
	 * machine boots again after its power switch), which the lock taken straight back would keep out until the end */
	const struct timespec pause = { 0, 200000 }, moment = { 0, 50000 };
	while (atomic_load(&mc->lookers))
		nanosleep(&pause, NULL);
	nanosleep(&moment, NULL);
	pthread_mutex_lock(&mc->lock);
}

/* the machine's lock taken to look at it: running, or in a fast boot; false, and no lock, for neither */
static bool look_begin(scmachine_t *mc, bool running)
{
	if (running)
	{
		pthread_mutex_lock(&mc->lock);
		return true;
	}
	if (!atomic_load(&mc->booting))
		return false;
	atomic_fetch_add(&mc->lookers, 1);
	pthread_mutex_lock(&mc->lock);
	atomic_fetch_sub(&mc->lookers, 1);
	return true;
}

/* the firmware boots as it plays: asked so, or a sampler whose boot waits for the user, a system disk put in the
 * drive, having neither a system disk for the instant boot nor a hard disk on SCSI to boot from; so that it is
 * neither run ahead nor taken from a state */
static bool boots_live(const scmachine_t *mc)
{
	if (mc->slow_boot)
		return true;
	static const char *const SAMPLERS[] = { "s760", "s770", "s750" };
	bool sampler = false;
	for (const char *model : SAMPLERS)
		sampler = sampler || !strcmp(mc->profile.model, model);
	if (!sampler || mc->profile.system_disk[0])
		return false;
	for (int id = 0; id < SCGUI_SCSI_IDS; id++)
		if (!strncmp(mc->profile.scsi[id], "hd:", 3))
			return false;
	return true;
}

bool scmachine_plan(scmachine_t *mc, char *err, size_t err_size)
{
	const scgui_profile_t *p = &mc->profile;
	scgui_profile_romdir(p, mc->settings, mc->romdir, sizeof(mc->romdir));
	mc->rom_path_count = scgui_rom_paths(mc->settings, p, p->model, mc->rom_paths, mc->rom_files, SCGUI_ROLES - 1);
	if (p->program_version[0])
	{
		scemu_rom_path_t lit = { "version", p->program_version };
		mc->rom_paths[mc->rom_path_count++] = lit;
	}
	char status[1024];
	if (!scemu_files_status(p->model, mc->romdir, mc->rom_paths, mc->rom_path_count, status, sizeof(status)))
	{
		snprintf(err, err_size, "No %s ROM set in %s: %s", scemu_model_title(p->model), mc->romdir, status);
		return false;
	}
	mc->board_count = 0;
	for (int n = 0; n < SCGUI_BOARDS; n++)
	{
		if (!p->board[n][0])
			continue;
		scemu_board_file_t *b = &mc->boards[mc->board_count++];
		scgui_profile_place(p, p->board[n], mc->board_paths[n], sizeof(mc->board_paths[n]));
		const int srjv80 = scemu_model_info(p->model)->sockets.srjv80;
		b->kind = n < srjv80 ? SCEMU_SLOT_SRJV80 : SCEMU_SLOT_SRX;
		b->slot = n < srjv80 ? n : n - SCEMU_SRJV80_SLOTS;
		b->path = mc->board_paths[n];
	}
	if (mc->keeps_memory)
	{
		/* (a card the slot reads as a drive is a file still, written in place as a disk is) */
		mc->nvram[0] = 0;
		if (scemu_card_drive_kind(p->model) != SCEMU_MEDIUM_NONE)
			scgui_profile_place(p, p->data_card, mc->card, sizeof(mc->card));
		else
			mc->card[0] = 0;
	}
	else
	{
		scgui_profile_place(p, p->data_card, mc->card, sizeof(mc->card));
		scgui_profile_nvram(p, mc->nvram, sizeof(mc->nvram));
	}
	scemu_editor_config(p->model, mc->boards, mc->board_count, mc->run, sizeof(mc->run));
	return true;
}

static void machine_out(int port, const uint8_t *bytes, size_t count, void *user)
{
	scmachine_t *mc = (scmachine_t *)user;
	/* the editor without the active sensing, which says nothing to it */
	uint8_t kept[512];
	size_t n = 0;
	for (size_t i = 0; i < count; i++)
	{
		if (bytes[i] != 0xfe)
			kept[n++] = bytes[i];
		if (n == sizeof(kept) || (i + 1 == count && n))
		{
			scmachine_queue_put(&mc->from_machine[port >= 0 && port < SCMACHINE_PORTS ? port : 0], kept, n);
			n = 0;
		}
	}
	if (mc->hooks.midi_out)
		mc->hooks.midi_out(mc->hooks.user, port, bytes, count);
}

/* the longest a slow boot is waited on to settle, as scemu_boot's */
#define SETTLE_SECONDS 120

/* the notes a state held let go: on every MIDI input's channels the hold pedal up, all notes off and all sound off */
static void let_go(scemu_t *m)
{
	int ports = 0;
	scemu_midi_inputs(m, &ports);
	for (int port = 0; port < ports; port++)
		for (int ch = 0; ch < 16; ch++)
		{
			const uint8_t off[] = { (uint8_t)(0xb0 | ch), 0x40, 0, 0x7b, 0, 0x78, 0 };
			scemu_midi_write(m, port, off, sizeof(off), 0);
		}
}

static void build_progress(void *user, const char *text)
{
	scmachine_progress((scmachine_t *)user, "%s", text);
}

/* ---------------------------------------------------------------- the input's knobs */

/* the input's knobs by the panel's names, in the profile's order */
static const char *const LEVEL_NAMES[SCGUI_LEVELS] = { "rec-level", "rec-level-l", "rec-level-r", "sens" };
#define LEVEL_AS_IT_COMES 100

/* a knob's gain: silent at 0, 0.4 dB a step up to the place where the input is taken as it comes, 12 dB more over
 * the rest of its travel */
static double level_gain(int v)
{
	if (v < 0)
		v = LEVEL_AS_IT_COMES;
	if (v == 0)
		return 0;
	const double db = v <= LEVEL_AS_IT_COMES ? (v - LEVEL_AS_IT_COMES) * 0.4 : (v - LEVEL_AS_IT_COMES) * 12.0 / (127 - LEVEL_AS_IT_COMES);
	return pow(10, db / 20);
}

/* the knobs a model has, as bits of SCGUI_LEVEL_KEYS: the S-760's REC LEVEL on both channels, the S-770's and S-750's
 * L and R after SENS */
static const struct { const char *model; uint32_t levels; } LEVELS_OF[] =
{
	{ "s760", 1u << 0 }, { "s770", 0xeu }, { "s750", 0xeu },
};

static bool level_known(const char *model, int k)
{
	for (size_t n = 0; n < sizeof(LEVELS_OF) / sizeof(LEVELS_OF[0]); n++)
		if (!strcmp(model, LEVELS_OF[n].model))
			return (LEVELS_OF[n].levels >> k) & 1;
	return false;
}

static const char *player_insert(scmachine_t *mc, const char *path);

#define CD_HELD 4                    /* the frames of a drive kept back, against its giving one less */

/* the pairs' gains and the CD's from the profile */
/* a model's digital input pairs, a bit each */
static uint32_t digital_pairs_of(const scemu_model_info_t *info)
{
	uint32_t pairs = 0;
	for (int k = 0; k < info->input_count && k < SCEMU_MAX_INPUTS; k++)
		if (info->inputs[k].digital)
			pairs |= 1u << k;
	return pairs;
}

/* the DIGITAL IN pair a disc in the host's player feeds, or -1 */
static int digital_pair_of(const scemu_model_info_t *info)
{
	for (int k = 0; k < info->input_count; k++)
		if (!strcmp(info->inputs[k].key, "digital"))
			return k;
	return -1;
}

/* the pair the host's player and its auditions go to unless the profile says (player_to), -1 the sound card: a
 * sampler's the sound card, its input heard only on a sampling page or the like; another machine's DIGITAL IN, else
 * its first analog input */
static int player_to_default(const scemu_model_info_t *info)
{
	int analog = -1;
	for (int k = 0; k < info->input_count && analog < 0; k++)
		if (!info->inputs[k].digital)
			analog = k;
	if (info->category && !strcmp(info->category, "Samplers"))
		return -1;
	const int digital = digital_pair_of(info);
	return digital >= 0 ? digital : analog;
}

/* the pair a player_to names, -1 the sound card, -2 none of the model's */
static int player_pair_named(const scemu_model_info_t *info, const char *key)
{
	if (!strcmp(key, "card"))
		return -1;
	for (int k = 0; key[0] && k < info->input_count && k < SCEMU_MAX_INPUTS; k++)
		if (!strcmp(info->inputs[k].key, key))
			return k;
	return -2;
}

/* the pair a profile's player_to names, -1 the sound card; the model's own where it names none of its pairs */
static int player_to_of(const scemu_model_info_t *info, const char *key)
{
	const int k = player_pair_named(info, key);
	return k == -2 ? player_to_default(info) : k;
}

const char *scmachine_player_to_default(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	const int k = info ? player_to_default(info) : -1;
	return k < 0 ? "card" : info->inputs[k].key;
}

static void gains_apply(scmachine_t *mc)
{
	const scgui_profile_t *p = &mc->profile;
	for (int way = 0; way < 2; way++)
	{
		scgui_route_t routes[SCEMU_MAX_OUTPUTS];
		const int n = scgui_profile_routes(p, way == 1, routes, way ? SCEMU_MAX_INPUTS : SCEMU_MAX_OUTPUTS);
		for (int k = 0; k < (way ? SCEMU_MAX_INPUTS : SCEMU_MAX_OUTPUTS); k++)
			atomic_store(way ? &mc->pair_gain[k] : &mc->out_gain[k], k < n ? (int)(level_gain(routes[k].gain) * 65536 + 0.5) : 1 << 16);
	}
	atomic_store(&mc->cd_gain, (int)(level_gain(p->cd_gain) * 65536 + 0.5));
	const scemu_model_info_t *info = scemu_model_info(p->model);
	mc->digital_pairs = info ? digital_pairs_of(info) : 0;
	/* the host's player stands in for a drive on a machine with inputs and no SCSI bus; it and the auditions go to one
	 * place, an input pair or the sound card, and so does a SCSI sampler's drive's disc, which is heard on the main
	 * output besides; with the sound card chosen there, a sampler's disc feeds DIGITAL IN as well */
	const int to = info ? player_to_of(info, p->player_to) : -1;
	const bool digital = to >= 0 && info->inputs[to].digital;
	mc->player.to = to;
	mc->digital_pair = digital ? to : info && to < 0 && info->sockets.scsi_ids ? digital_pair_of(info) : -1;
	mc->player.into_input = to >= 0 && !digital;
	mc->player.external = info && info->input_count && !info->sockets.scsi_ids;
}

void scmachine_gains(scmachine_t *mc) { gains_apply(mc); }

/* a word of the analog input through its gain, the input stage's clip and the last knob, held to hold (the A/D's 24
 * bits) */
static int32_t knob_word(int64_t word, int64_t gain, int64_t clip, int64_t post, int64_t hold)
{
	int64_t v = (word * gain) >> 16;
	if (clip || post != 1 << 16)
	{
		v = clip && v > clip ? clip : clip && v < -clip ? -clip : v;
		v = (v * post) >> 16;
	}
	return (int32_t)(v > hold ? hold : v < -hold - 1 ? -hold - 1 : v);
}

int32_t scmachine_input_word(scmachine_t *mc, int channel, int32_t word)
{
	const int c = channel & 1;
	return knob_word(word, ((int64_t)atomic_load(&mc->pair_gain[0]) * atomic_load(&mc->in_gain[c])) >> 16, atomic_load(&mc->in_clip[c]),
	                 atomic_load(&mc->in_post[c]), atomic_load(&mc->in_hold[c]));
}

/* a knob whose law is its circuit's (host/input_knobs.h) */
static bool knob_by_law(const char *model, int k)
{
	return scemu_input_knob(model, SCGUI_LEVEL_KEYS[k]);
}

/* the host's gains on the analog input pair: the samplers' knobs by their circuits' laws (the S-760's REC LEVEL, the
 * S-770's and S-750's L and R after SENS with the input stage's clip between) */
static void levels_apply(scmachine_t *mc)
{
	const scgui_profile_t *p = &mc->profile;
	scemu_input_path_t path[2] = { { 1, 0, 1, 1 }, { 1, 0, 1, 1 } };
	if (knob_by_law(p->model, 0))
		path[0] = path[1] = scemu_input_path(p->model, p->levels[0], -1);
	else if (knob_by_law(p->model, 1))
		for (int c = 0; c < 2; c++)
			path[c] = scemu_input_path(p->model, p->levels[1 + c], p->levels[3]);
	for (int c = 0; c < 2; c++)
	{
		atomic_store(&mc->in_gain[c], (int)(path[c].pre * 65536 + 0.5));
		atomic_store(&mc->in_post[c], (int)(path[c].post * 65536 + 0.5));
		atomic_store(&mc->in_clip[c], (int64_t)(path[c].clip * 0x7fffff + 0.5));
		atomic_store(&mc->in_hold[c], (int64_t)(path[c].hold * 0x7fffff + 0.5));
	}
}

/* where a knob stands without the profile's key: where a full-scale host sine fills the A/D */
static int level_default(const char *model, int k)
{
	if (knob_by_law(model, k))
		return scemu_input_knob_rest(model, SCGUI_LEVEL_KEYS[k]);
	return LEVEL_AS_IT_COMES;
}

/* a knob's place, its default where the profile has none */
static int level_place(const scgui_profile_t *p, int k)
{
	return p->levels[k] >= 0 ? p->levels[k] : level_default(p->model, k);
}

/* "level NAME": a knob of the input's ({ level }, its place 0-127); "level NAME V" turns it, "level NAME default" takes
 * the profile's key away (its default: "levels") */
static char *level_request(scmachine_t *mc, const char *name, const char *value)
{
	int k = 0;
	while (k < SCGUI_LEVELS && strcmp(name, LEVEL_NAMES[k]))
		k++;
	if (k == SCGUI_LEVELS || !level_known(mc->profile.model, k))
		return sctext_answer("the machine has no such knob");
	if (value[0])
	{
		const int v = atoi(value);
		mc->profile.levels[k] = !strcmp(value, "default") ? -1 : v < 0 ? 0 : v > 127 ? 127 : v;
		levels_apply(mc);
	}
	sctext_t t = { 0 };
	sctext_put(&t, "{\"level\":%d}", level_place(&mc->profile, k));
	return t.s;
}

/* "levels": the input's knobs the model has, each { name, level, default }: its place, and where it stands without the
 * profile's key */
static char *levels_request(scmachine_t *mc)
{
	sctext_t t = { 0 };
	sctext_put(&t, "{\"knobs\":[");
	for (int k = 0, n = 0; k < SCGUI_LEVELS; k++)
		if (level_known(mc->profile.model, k))
		{
			sctext_put(&t, "%s{\"name\":", n++ ? "," : "");
			sctext_str(&t, LEVEL_NAMES[k]);
			sctext_put(&t, ",\"level\":%d,\"default\":%d}", level_place(&mc->profile, k), level_default(mc->profile.model, k));
		}
	sctext_put(&t, "]}");
	return t.s;
}

static void drive_heard(void *user, int drive, scemu_drive_event_t event, bool disk, uint32_t frame)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		drive_sound_event(&((scmachine_t *)user)->drive_sound, event, disk, frame);
}

/* the drive's sounds as the profile and the settings have them: MAME's samples folder's floppy/35_*.wav */
static void drive_sound_apply(scmachine_t *mc)
{
	drive_sound_free(&mc->drive_sound);
	scemu_set_drive_events(mc->m, NULL, NULL);
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!mc->profile.drive_sounds || !info || !info->sockets.floppy_drives || !mc->settings || !mc->settings->mame_samples[0])
		return;
	char dir[1024], why[1200];
	scgui_settings_place(mc->settings->mame_samples, dir, sizeof(dir));
	if (drive_sound_load(&mc->drive_sound, dir, why, sizeof(why)))
		scemu_set_drive_events(mc->m, drive_heard, mc);
	else
		fprintf(stderr, "no drive sounds: %s\n", why);
}

bool scmachine_load(scmachine_t *mc, bool reset, char *err, size_t err_size)
{
	const scgui_profile_t *p = &mc->profile;
	const scmachine_given_t *g = &mc->given;
	char pcm[1024] = "", system_disk[1024] = "", media_paths[SCGUI_MEDIA][1024];
	scemu_medium_file_t media[SCGUI_MEDIA];
	if (p->pcm_card[0])
		scgui_profile_place(p, p->pcm_card, pcm, sizeof(pcm));
	if (p->system_disk[0])
		scgui_profile_place(p, p->system_disk, system_disk, sizeof(system_disk));
	const int media_count = scgui_profile_media(p, media);
	for (int n = 0; n < media_count; n++)
		if (media[n].path)
		{
			scgui_profile_place(p, media[n].path, media_paths[n], sizeof(media_paths[n]));
			media[n].path = media_paths[n];
		}
	const scemu_build_t b = {
		.model = p->model, .romdir = mc->romdir, .rom_paths = mc->rom_paths, .rom_path_count = mc->rom_path_count,
		.config = { .fixes = (p->fix_timer_relink ? SCEMU_FIX_TIMER_RELINK : 0) | (p->fix_xfer_masked ? SCEMU_FIX_XFER_MASKED : 0) |
		            (p->fix_dt1_dp ? SCEMU_FIX_DT1_DP : 0) },
		.boards = mc->boards, .board_count = mc->board_count, .pcm_card = pcm,
		.card = g->card, .card_size = g->card_size, .card_file = mc->card, .card_wanted = g->card_wanted,
		.card_protect = p->data_card_protect, .simm = { p->simm[0], p->simm[1], p->simm[2] },
		.media = media, .media_count = media_count, .cd_speed = p->cd_speed, .disks_writable = true, .system_disk = system_disk,
		.option_board = p->option_board, .ext_port = p->ext_port,
		.nvram = g->nvram, .nvram_size = g->nvram_size, .nvram_file = mc->nvram, .nvram_mame = p->nvram_mame,
		.computer = -1, .usb = p->usb, .reset = reset, .factory = SCEMU_FACTORY_BLANK,
		.state = g->state, .state_size = g->state_size, .progress = build_progress, .user = mc,
	};
	scemu_built_t built;
	mc->m = scemu_build_open(&b, &built, err, err_size);
	if (!mc->m)
		return false;
	feed_cut(mc);
	memcpy(mc->disks, built.disks, sizeof(mc->disks));
	mc->option_without = built.option_without;
	if (mc->option_without)
		fprintf(stderr, "started without the %s: %s\n", scemu_model_info(p->model)->sockets.option_board, mc->option_without);
	memset(mc->media_in, 0, sizeof(mc->media_in));
	if (mc->disks[SCEMU_DRIVE_CARD])
		snprintf(mc->media_in[SCEMU_DRIVE_CARD], sizeof(mc->media_in[0]), "%s", mc->card);
	for (int n = 0; n < media_count; n++)
		if (media[n].path && mc->disks[media[n].drive])
			snprintf(mc->media_in[media[n].drive], sizeof(mc->media_in[0]), "%s", media[n].path);
	levels_apply(mc);
	gains_apply(mc);
	memset(&mc->cd, 0, sizeof(mc->cd));
	memset(mc->digital_declared, 0, sizeof(mc->digital_declared));
	if (mc->player.external && mc->profile.cd_player[0])
	{
		const char *why = player_insert(mc, mc->profile.cd_player);
		if (why)
			fprintf(stderr, "no disc in the CD player: %s\n", why);
	}
	drive_sound_apply(mc);
	if (!g->state || reset || boots_live(mc))
		fprintf(stderr, "booting the %s (%s)...\n", p->model, p->name);
	if (boots_live(mc))
	{
		built.from_state = false;
		atomic_store(&mc->settling, true);
	}
	else
	{
		scemu_set_boot_hook(mc->m, boot_look, mc);
		pthread_mutex_lock(&mc->lock);
		atomic_store(&mc->booting, true);
		scemu_build_start(mc->m, &b, &built);
		atomic_store(&mc->booting, false);
		pthread_mutex_unlock(&mc->lock);
	}
	mc->from_state = built.from_state;
	if (g->state && !reset && !boots_live(mc) && !built.from_state)
		fprintf(stderr, "the %s's state is another machine's or another version's: booted instead\n", p->model);
	if (mc->from_state)
		let_go(mc->m);
	mc->rate = scemu_sample_rate(mc->m);
	scemu_set_midi_out(mc->m, machine_out, mc);
	scemu_set_map(mc->m, scmachine_map_named(p->map));
	scemu_set_active_sensing(mc->m, !p->no_sensing);
	scmachine_take_analog(mc);
	/* (an analog stage at two samples a word gives the machine twice the rate: the streams are opened at that) */
	mc->rate = scemu_sample_rate(mc->m);
	if (mc->hooks.loaded)
		mc->hooks.loaded(mc->hooks.user);
	atomic_store(&mc->power, SCMACHINE_ON);
	mc->timed_count = 0;
	mc->pos = 0;
	return true;
}

bool scmachine_open(scmachine_t *mc, bool reset, char *err, size_t err_size)
{
	if (!scmachine_plan(mc, err, err_size) || !scmachine_load(mc, reset, err, err_size))
		return false;
	scmachine_card_kept(mc);
	atomic_store(&mc->phase, SCMACHINE_READY);
	return true;
}

static void card_back_drop(scmachine_t *mc);
static void card_back_now(scmachine_t *mc);

static void disks_close(scmachine_t *mc)
{
	card_back_drop(mc);
	scemu_disk_close(mc->player.disc);
	mc->player.disc = NULL;
	mc->player.path[0] = 0;
	mc->player.state = SCEMU_CD_STOPPED;
	for (int id = 0; id < SCEMU_DRIVES; id++)
	{
		scemu_disk_close(mc->disks[id]);
		mc->disks[id] = NULL;
		mc->media_in[id][0] = 0;
	}
}

static void *loader_thread(void *user)
{
	scmachine_t *mc = (scmachine_t *)user;
	char err[2048] = "";
	if (scmachine_load(mc, mc->reset, err, sizeof(err)))
	{
		scmachine_progress(mc, "The %s is running.", scemu_model_title(mc->profile.model));
		scmachine_card_kept(mc);
		atomic_store(&mc->phase, SCMACHINE_READY);
	}
	else
	{
		fprintf(stderr, "%s\n", err);
		if (mc->m)
			scemu_destroy(mc->m);
		mc->m = NULL;
		disks_close(mc);
		drive_sound_free(&mc->drive_sound);
		scmachine_progress(mc, "%s", err);
		atomic_store(&mc->phase, SCMACHINE_FAILED);
	}
	if (mc->hooks.finished)
		mc->hooks.finished(mc->hooks.user);
	return NULL;
}

void scmachine_start(scmachine_t *mc, bool reset)
{
	mc->reset = reset;
	atomic_store(&mc->phase, SCMACHINE_LOADING);
	scmachine_progress(mc, "Loading…");
	pthread_create(&mc->loader, NULL, loader_thread, mc);
}

void scmachine_join(scmachine_t *mc)
{
	pthread_join(mc->loader, NULL);
}

void scmachine_save(scmachine_t *mc)
{
	card_back_now(mc);
	if (mc->nvram[0] && scemu_nvram_size(mc->m))
	{
		const size_t size = scemu_nvram_size(mc->m);
		uint8_t *nvram = (uint8_t *)malloc(size);
		if (nvram && scemu_nvram_get(mc->m, nvram, size) == size)
		{
			if (mc->profile.nvram_mame)
				scemu_nvram_mame_order(mc->m, nvram, size);
			if (!scgui_write_file(mc->nvram, nvram, size))
				fprintf(stderr, "cannot save %s\n", mc->nvram);
		}
		free(nvram);
	}
	scmachine_save_card(mc);
}

/* a card's file as it is now, to tell when another machine has written it */
static void card_file_of(const char *path, struct scmachine_card_file *out)
{
	struct stat st;
	memset(out, 0, sizeof(*out));
	if (!path[0] || stat(path, &st))
		return;
	out->there = true;
	out->size = (uint64_t)st.st_size;
	out->ino = (uint64_t)st.st_ino;
	out->mtime = (int64_t)st.st_mtime;
#if defined(__APPLE__)
	out->nsec = st.st_mtimespec.tv_nsec;
#elif !defined(_WIN32)
	out->nsec = st.st_mtim.tv_nsec;
#endif
}

void scmachine_card_kept(scmachine_t *mc)
{
	mc->card_saved = mc->card_seen = mc->m ? scemu_data_card_writes(mc->m) : 0;
	card_file_of(mc->card, &mc->card_file);
}

void scmachine_save_card(scmachine_t *mc)
{
	if (mc->card[0] && !mc->keeps_memory && !mc->disks[SCEMU_DRIVE_CARD] && scemu_has_data_card(mc->m) && !scemu_data_card_protected(mc->m))
	{
		const size_t want = scemu_data_card_size(mc->m);
		uint8_t *card = (uint8_t *)malloc(want);
		const size_t size = card ? scemu_data_card_get(mc->m, card, want) : 0;
		if (!size || !scemu_card_save(mc->card, card, size))
			fprintf(stderr, "cannot save %s\n", mc->card);
		free(card);
		scmachine_card_kept(mc);
	}
}

static bool card_there(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f)
		fclose(f);
	return f != NULL;
}

/* the card waiting to go back into the slot let go */
static void card_back_drop(scmachine_t *mc)
{
	free(mc->card_back_image);
	scemu_disk_close(mc->card_back_disk);
	mc->card_back_image = NULL;
	mc->card_back_disk = NULL;
	mc->card_back_size = 0;
	mc->card_back = false;
}

/* a card into the slot: a drive's disk, or a copy's image; NULL, or why not */
static const char *card_put(scmachine_t *mc, const char *path, scemu_disk_t *disk, const void *image, size_t size, bool write_protected)
{
	static char err[1200];
	const scemu_medium_kind_t kind = scemu_card_drive_kind(mc->profile.model);
	if (kind != SCEMU_MEDIUM_NONE)
	{
		if (!scemu_set_medium(mc->m, SCEMU_DRIVE_CARD, disk ? kind : SCEMU_MEDIUM_NONE, disk))
		{
			snprintf(err, sizeof(err), "%s", scemu_error(mc->m));
			return err;
		}
		scemu_disk_close(mc->disks[SCEMU_DRIVE_CARD]);
		mc->disks[SCEMU_DRIVE_CARD] = disk;
		snprintf(mc->media_in[SCEMU_DRIVE_CARD], sizeof(mc->media_in[0]), "%s", disk ? path : "");
		if (disk)
			scemu_set_data_card_protect(mc->m, write_protected);
	}
	else if (!scemu_set_data_card(mc->m, image, size, write_protected))
	{
		snprintf(err, sizeof(err), "%s", scemu_error(mc->m));
		return err;
	}
	return NULL;
}

/* the card waiting out of the slot put in now; the lock held */
static void card_back_now(scmachine_t *mc)
{
	if (!mc->card_back)
		return;
	scemu_disk_t *disk = mc->card_back_disk;
	mc->card_back_disk = NULL;
	const char *why = card_put(mc, mc->card, disk, mc->card_back_image, mc->card_back_size, mc->card_back_protect);
	if (why)
	{
		scemu_disk_close(disk);
		fprintf(stderr, "%s: %s\n", mc->card, why);
	}
	card_back_drop(mc);
	scmachine_card_kept(mc);
}

const char *scmachine_card_insert(scmachine_t *mc, const char *path, bool write_protected)
{
	static char err[1200];
	const scemu_medium_kind_t kind = scemu_card_drive_kind(mc->profile.model);
	scemu_disk_t *disk = NULL;
	void *image = NULL;
	size_t size = 0;
	if (kind != SCEMU_MEDIUM_NONE)
	{
		if (path[0] && !(disk = scemu_card_open(mc->profile.model, path, true, err, sizeof(err))))
			return err;
	}
	else
	{
		image = !path[0] ? NULL : card_there(path) ? scemu_card_load(path, &size) : scemu_data_card_blank(mc->profile.model, &size);
		if (path[0] && !image)
			return "the card's image cannot be read";
		scmachine_save_card(mc);
	}
	/* one card for another while the machine plays: the slot is seen empty first, which the firmware's card detect
	 * needs to take the second as a card put in (a SmartMedia's board keeps its slot empty a while itself) */
	const bool swap = path[0] && kind != SCEMU_MEDIUM_SMARTMEDIA && scemu_has_data_card(mc->m) && atomic_load(&mc->power) == SCMACHINE_ON
	                  && !atomic_load(&mc->booting);
	card_back_drop(mc);
	const char *why = card_put(mc, path, swap ? NULL : disk, swap ? NULL : image, swap ? 0 : size, write_protected);
	if (why)
	{
		scemu_disk_close(disk);
		free(image);
		return why;
	}
	snprintf(mc->card, sizeof(mc->card), "%s", path);
	if (swap)
	{
		mc->card_back = true;
		mc->card_back_at = mc->pos + (uint64_t)SCMACHINE_CARD_OUT_MS * mc->rate / 1000;
		mc->card_back_image = image;
		mc->card_back_size = size;
		mc->card_back_disk = disk;
		mc->card_back_protect = write_protected;
	}
	else
		free(image);
	scmachine_card_kept(mc);
	return NULL;
}

/* One look at the card and its file.  The machine wrote to the card and has since let it be: the file is written.
 * The file is another's writing and the machine has not written since: the card is read from it, as if taken out and
 * put back.  Both: the machine's card is the later, and is written. */
static void card_keep(scmachine_t *mc)
{
	char path[sizeof(mc->card)];
	uint8_t *image = NULL;
	size_t size = 0;
	bool save = false, load = false;
	uint32_t writes = 0;
	pthread_mutex_lock(&mc->lock);
	if (scmachine_ready(mc) && mc->m && mc->card[0] && !mc->keeps_memory && !mc->disks[SCEMU_DRIVE_CARD] && scemu_has_data_card(mc->m))
	{
		struct scmachine_card_file now;
		writes = scemu_data_card_writes(mc->m);
		const bool settled = writes == mc->card_seen, dirty = writes != mc->card_saved;
		mc->card_seen = writes;
		snprintf(path, sizeof(path), "%s", mc->card);
		card_file_of(path, &now);
		const bool other = now.there && memcmp(&now, &mc->card_file, sizeof(now));
		if (dirty && settled && !scemu_data_card_protected(mc->m))
		{
			size = scemu_data_card_size(mc->m);
			image = (uint8_t *)malloc(size);
			save = image && scemu_data_card_get(mc->m, image, size) == size;
		}
		else if (!dirty && other)
			load = true;
	}
	pthread_mutex_unlock(&mc->lock);
	/* the file read or written with the machine left to run */
	if (save && !scemu_card_save(path, image, size))
		fprintf(stderr, "cannot save %s\n", path);
	if (load)
		image = (uint8_t *)scemu_card_load(path, &size);
	if ((save || (load && image)))
	{
		pthread_mutex_lock(&mc->lock);
		if (scmachine_ready(mc) && mc->m && !strcmp(mc->card, path))
		{
			if (save)
			{
				mc->card_saved = writes;
				card_file_of(path, &mc->card_file);
			}
			else if (scemu_data_card_writes(mc->m) == writes
			         && scemu_set_data_card(mc->m, image, size, scemu_data_card_protected(mc->m)))
				scmachine_card_kept(mc);
		}
		pthread_mutex_unlock(&mc->lock);
	}
	free(image);
}

static void *card_keeper(void *user)
{
	scmachine_t *mc = (scmachine_t *)user;
	pthread_mutex_lock(&mc->card_lock);
	while (!atomic_load(&mc->card_stop))
	{
		/* half a second between looks, cut short by the stop */
		struct timespec until;
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_nsec += 500000000;
		until.tv_sec += until.tv_nsec / 1000000000;
		until.tv_nsec %= 1000000000;
		if (pthread_cond_timedwait(&mc->card_wake, &mc->card_lock, &until) == ETIMEDOUT && !atomic_load(&mc->card_stop))
			card_keep(mc);
	}
	pthread_mutex_unlock(&mc->card_lock);
	return NULL;
}

void scmachine_close(scmachine_t *mc)
{
	if (mc->booter_started)
		pthread_join(mc->booter, NULL);
	mc->booter_started = false;
	/* the card's keeper is kept out while the machine goes */
	pthread_mutex_lock(&mc->card_lock);
	atomic_store(&mc->phase, SCMACHINE_NONE);
	if (mc->m)
	{
		scmachine_save(mc);
		scemu_destroy(mc->m);
	}
	mc->m = NULL;
	memset(&mc->wanted, 0, sizeof(mc->wanted));
	disks_close(mc);
	drive_sound_free(&mc->drive_sound);
	pthread_mutex_unlock(&mc->card_lock);
}

uint8_t *scmachine_state(scmachine_t *mc, size_t *size)
{
	*size = 0;
	if (!scmachine_ready(mc))
		return NULL;
	pthread_mutex_lock(&mc->lock);
	const size_t want = scemu_state_size(mc->m);
	uint8_t *data = (uint8_t *)malloc(want);
	*size = data ? scemu_state_save(mc->m, data, want) : 0;
	pthread_mutex_unlock(&mc->lock);
	if (!*size)
	{
		free(data);
		return NULL;
	}
	return data;
}

uint8_t *scmachine_nvram(scmachine_t *mc, size_t *size)
{
	*size = 0;
	if (!scmachine_ready(mc))
		return NULL;
	pthread_mutex_lock(&mc->lock);
	const size_t want = scemu_nvram_size(mc->m);
	uint8_t *data = want ? (uint8_t *)malloc(want) : NULL;
	*size = data ? scemu_nvram_get(mc->m, data, want) : 0;
	pthread_mutex_unlock(&mc->lock);
	if (!*size)
	{
		free(data);
		return NULL;
	}
	return data;
}

uint8_t *scmachine_card(scmachine_t *mc, size_t *size)
{
	*size = 0;
	if (!scmachine_ready(mc))
		return NULL;
	pthread_mutex_lock(&mc->lock);
	/* (a card on its way into the slot, the one taken) */
	const size_t want = mc->card_back_image ? mc->card_back_size
	                  : scemu_has_data_card(mc->m) && !mc->disks[SCEMU_DRIVE_CARD] ? scemu_data_card_size(mc->m) : 0;
	uint8_t *data = want ? (uint8_t *)malloc(want) : NULL;
	if (data && mc->card_back_image)
		memcpy(data, mc->card_back_image, *size = want);
	else
		*size = data ? scemu_data_card_get(mc->m, data, want) : 0;
	pthread_mutex_unlock(&mc->lock);
	if (!*size)
	{
		free(data);
		return NULL;
	}
	return data;
}

/* ---------------------------------------------------------------- its clock */

/* a key `ms` milliseconds on the machine's clock from now, after the others at the same time; the lock held */
static void timed_key(scmachine_t *mc, unsigned ms, scemu_button_t button, bool down)
{
	if (mc->timed_count == SCMACHINE_TIMED)
		return;
	const uint64_t at = mc->pos + (uint64_t)ms * mc->rate / 1000;
	int n = mc->timed_count++;
	for (; n > 0 && mc->timed[n - 1].at > at; n--)
		mc->timed[n] = mc->timed[n - 1];
	struct scmachine_timed lit = { at, button, down };
	mc->timed[n] = lit;
}

/* a timeline's lines into the queue: "MS NAME 0|1", the key pressed or let go MS on from now; the lock held */
static void timed_lines(scmachine_t *mc, const char *body)
{
	for (const char *line = body; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
	{
		unsigned ms;
		char name[64];
		int down;
		if (sscanf(line, "%u %63s %d", &ms, name, &down) == 3 && scemu_key_named(mc->profile.model, name) >= 0)
			timed_key(mc, ms, (scemu_button_t)scemu_key_named(mc->profile.model, name), down != 0);
	}
}

/* whether the bytes leave an exclusive message unended */
static bool left_open(bool open, const uint8_t *bytes, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (bytes[i] == 0xf0)
			open = true;
		else if (bytes[i] >= 0x80 && bytes[i] < 0xf8)
			open = false;
	return open;
}

/* what waits for a MIDI IN into it, as far as it has room; a message begun is finished before another sender's */
static void feed_port(scmachine_t *mc, int port)
{
	uint8_t buf[4096];
	for (;;)
	{
		const bool late = mc->feeding[port] ? mc->feeding[port] == SCMACHINE_FEED_LATE : !queue_empty(&mc->late[port]);
		scmachine_queue_t *q = late ? &mc->late[port] : &mc->to_machine[port];
		const size_t n = queue_peek(q, buf, sizeof(buf));
		if (!n)
		{
			mc->feeding[port] = SCMACHINE_FEED_NONE;
			return;
		}
		if (!scemu_midi_write(mc->m, port, buf, n, 0))
			return;
		queue_drop(q, n);
		mc->feeding[port] = !left_open(mc->feeding[port] != SCMACHINE_FEED_NONE, buf, n) ? SCMACHINE_FEED_NONE
			: late ? SCMACHINE_FEED_LATE : SCMACHINE_FEED_EDITOR;
	}
}

void scmachine_take_editor(scmachine_t *mc)
{
	for (int port = 0; port < SCMACHINE_PORTS; port++)
		feed_port(mc, port);
}

bool scmachine_midi_write(scmachine_t *mc, int port, const uint8_t *bytes, size_t count, uint32_t offset)
{
	if (port < SCMACHINE_PORTS && mc->feeding[port])
		return false;
	return scemu_midi_write(mc->m, port, bytes, count, offset);
}

bool scmachine_midi_hold(scmachine_t *mc, int port, const uint8_t *bytes, size_t count, uint32_t offset)
{
	if (port >= SCMACHINE_PORTS)
		return scemu_midi_write(mc->m, port, bytes, count, offset);
	return (queue_empty(&mc->late[port]) && scmachine_midi_write(mc, port, bytes, count, offset))
		|| scmachine_queue_put(&mc->late[port], bytes, count);
}

void scmachine_drop_editor(scmachine_t *mc)
{
	uint8_t buf[4096];
	for (int port = 0; port < SCMACHINE_PORTS; port++)
	{
		while (scmachine_queue_take(&mc->to_machine[port], buf, sizeof(buf)) || scmachine_queue_take(&mc->late[port], buf, sizeof(buf)))
			;
		mc->feeding[port] = SCMACHINE_FEED_NONE;
	}
}

static bool cd_active(scmachine_t *mc);

/* the drive's frames for a part of the machine's, from what it has played: false while there are none.  A few are
 * held back before the first part is given, and what is left when the drive stops ends in silence. */
static bool cd_part(scmachine_t *mc, size_t part)
{
	struct scmachine_cd *cd = &mc->cd;
	/* the disc's frames to a frame of the machine's, 32.32: the place among them kept from part to part */
	const uint64_t step = mc->rate ? ((uint64_t)44100 << 32) / mc->rate : (uint64_t)1 << 32;
	const size_t need = (size_t)((cd->rest + step * part) >> 32);
	if (!cd->count || (!cd->primed && cd->count < need + CD_HELD && cd_active(mc)))
		return false;
	cd->primed = cd->count > need;
	uint64_t at = cd->rest;
	for (size_t n = 0; n < part; n++, at += step)
	{
		const size_t k = (size_t)(at >> 32), next = k + 1 < cd->count ? k + 1 : k;
		const int64_t t = (int64_t)((at & 0xffffffffu) >> 17);
		for (int c = 0; c < 2; c++)
		{
			const int64_t a = k < cd->count ? cd->fifo[2 * k + c] : 0, b = k < cd->count ? cd->fifo[2 * next + c] : 0;
			cd->part[2 * n + c] = (int16_t)(a + (((b - a) * t) >> 15));
		}
	}
	cd->rest = at & 0xffffffffu;
	const size_t have = cd->count < need ? cd->count : need;
	cd->count -= have;
	memmove(cd->fifo, cd->fifo + 2 * have, cd->count * 2 * sizeof(int16_t));
	return true;
}

/* The host's own CD player, wired to the digital input of a machine with no drive: the disc's tracks and what it
 * does, as a drive tells them. */
static bool player_status(scmachine_t *mc, scemu_cd_status_t *st)
{
	struct scmachine_player *pl = &mc->player;
	if (!pl->disc || !pl->disc->track_count || !pl->disc->read_audio)
		return false;
	st->state = (scemu_cd_state_t)pl->state;
	st->sector = (uint32_t)(pl->frame / 588);
	st->tracks = pl->disc->tracks;
	st->track_count = pl->disc->track_count;
	st->lead_out = pl->disc->lead_out;
	return true;
}

static bool player_play(scmachine_t *mc, uint32_t sector)
{
	struct scmachine_player *pl = &mc->player;
	scemu_cd_status_t st;
	if (!player_status(mc, &st) || sector >= st.lead_out)
		return false;
	unsigned at = 0;
	for (unsigned k = 0; k < st.track_count && st.tracks[k].start <= sector; k++)
		at = k;
	if (st.tracks[at].control & SCEMU_TRACK_DATA)
		return false;
	pl->frame = (uint64_t)sector * 588;
	pl->state = SCEMU_CD_PLAYING;
	return true;
}

/* the player's next frames for a part of the machine's, at the disc's rate */
static void player_pull(scmachine_t *mc, size_t part)
{
	struct scmachine_player *pl = &mc->player;
	struct scmachine_cd *cd = &mc->cd;
	scemu_cd_status_t st;
	if (pl->state != SCEMU_CD_PLAYING || !player_status(mc, &st))
		return;
	const uint64_t due = (uint64_t)part * 44100 + pl->rest;
	/* going round: the track it is in, from its start to the next one's */
	uint64_t from = 0, end = (uint64_t)st.lead_out * 588;
	for (unsigned k = 0; pl->loop && k < st.track_count; k++)
		if ((uint64_t)st.tracks[k].start * 588 <= pl->frame)
		{
			from = (uint64_t)st.tracks[k].start * 588;
			end = (uint64_t)(k + 1 < st.track_count ? st.tracks[k + 1].start : st.lead_out) * 588;
		}
	size_t frames = (size_t)(due / (mc->rate ? mc->rate : 44100));
	pl->rest = due % (mc->rate ? mc->rate : 44100);
	const size_t room = sizeof(cd->fifo) / sizeof(cd->fifo[0]) / 2 - cd->count;
	if (frames > room)
		frames = room;
	uint8_t sector[2352];
	while (frames && pl->frame < end)
	{
		const uint32_t in = (uint32_t)(pl->frame % 588);
		size_t run = frames < 588 - in ? frames : 588 - in;
		if (pl->frame + run > end)
			run = (size_t)(end - pl->frame);
		if (!pl->disc->read_audio(pl->disc->user, (uint32_t)(pl->frame / 588), 1, sector))
			memset(sector, 0, sizeof(sector));
		for (size_t k = 0; k < 2 * run; k++)
			cd->fifo[2 * cd->count + k] = (int16_t)(sector[4 * in + 2 * k] | sector[4 * in + 2 * k + 1] << 8);
		cd->count += run;
		pl->frame += run;
		frames -= run;
		if (pl->loop && pl->frame >= end && end > from)
			pl->frame = from;
	}
	if (pl->frame >= end)
		pl->state = SCEMU_CD_STOPPED;
}

/* the player's disc, or none with a NULL path; why not, else NULL.  With the machine's lock held. */
static const char *player_insert(scmachine_t *mc, const char *path)
{
	struct scmachine_player *pl = &mc->player;
	scemu_disk_t *disc = NULL;
	static char err[1100];
	if (path && path[0])
	{
		if (!(disc = scemu_disk_open(path, SCEMU_MEDIUM_CDROM, false, err, sizeof(err))))
			return err;
		bool audio = false;
		for (unsigned k = 0; k < disc->track_count; k++)
			audio = audio || !(disc->tracks[k].control & SCEMU_TRACK_DATA);
		if (!audio || !disc->read_audio)
		{
			scemu_disk_close(disc);
			return "the disc has no audio tracks";
		}
	}
	scemu_disk_close(pl->disc);
	pl->disc = disc;
	pl->state = SCEMU_CD_STOPPED;
	pl->frame = 0;
	snprintf(pl->path, sizeof(pl->path), "%s", disc ? path : "");
	mc->cd.count = 0;
	mc->cd.primed = false;
	return NULL;
}

static bool cd_active(scmachine_t *mc)
{
	return mc->player.external ? mc->player.state != SCEMU_CD_STOPPED : scmachine_cd_drive(mc) >= 0;
}

int scmachine_cd_drive(scmachine_t *mc)
{
	scemu_cd_status_t st;
	int first = -1;
	for (int id = 0; mc->m && id < SCEMU_SCSI_IDS; id++)
		if (scemu_cd_status(mc->m, id, &st))
		{
			if (st.state != SCEMU_CD_STOPPED)
				return id;
			if (first < 0)
				first = id;
		}
	return -1 - (first + 1);
}

/* what a playing drive played since the last part, kept for the next */
static void cd_pull(scmachine_t *mc, size_t part)
{
	struct scmachine_cd *cd = &mc->cd;
	if (mc->player.external)
	{
		player_pull(mc, part);
		return;
	}
	const int drive = scmachine_cd_drive(mc);
	if (drive < 0)
		return;
	scemu_cd_status_t st;
	if (scemu_cd_status(mc->m, drive, &st))
		for (unsigned k = 0; k < st.track_count && st.tracks[k].start <= st.sector; k++)
			mc->digital_emphasis = (st.tracks[k].control & SCEMU_TRACK_EMPHASIS) != 0;
	const size_t room = sizeof(cd->fifo) / sizeof(cd->fifo[0]) / 2 - cd->count;
	cd->count += scemu_cd_audio(mc->m, drive, cd->fifo + 2 * cd->count, room < SCMACHINE_PART ? room : SCMACHINE_PART);
}

void scmachine_render(scmachine_t *mc, int32_t *const outs_at[SCEMU_MAX_OUTPUTS],
                      const int32_t *const ins_at[SCEMU_MAX_INPUTS], size_t frames)
{
	for (size_t done = 0; done < frames;)
	{
		while (mc->timed_count && mc->timed[0].at <= mc->pos)
		{
			scemu_button(mc->m, mc->timed[0].button, mc->timed[0].down);
			memmove(mc->timed, mc->timed + 1, (size_t)--mc->timed_count * sizeof(mc->timed[0]));
		}
		if (mc->card_back && mc->card_back_at <= mc->pos)
			card_back_now(mc);
		size_t part = frames - done;
		if (part > SCMACHINE_PART)
			part = SCMACHINE_PART;
		if (mc->timed_count && mc->timed[0].at - mc->pos < part)
			part = (size_t)(mc->timed[0].at - mc->pos);
		if (mc->card_back && mc->card_back_at - mc->pos < part)
			part = (size_t)(mc->card_back_at - mc->pos);
		const size_t lamp_step = mc->rate / 200 ? mc->rate / 200 : 1;
		if (part > lamp_step)
			part = lamp_step;
		int32_t *outs[SCEMU_MAX_OUTPUTS] = { NULL };
		const int32_t *ins[SCEMU_MAX_INPUTS] = { NULL };
		for (int p = 0; p < SCEMU_MAX_OUTPUTS; p++)
			outs[p] = outs_at[p] ? outs_at[p] + done * 2 : NULL;
		for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
			ins[p] = ins_at && ins_at[p] ? ins_at[p] + done * 2 : NULL;
		/* a disc playing takes the digital input, which is a signal at its rate; else the host's, at the machine's */
		const bool disc = cd_part(mc, part);
		/* the host's audition, where the player goes into the machine */
		const int to = mc->player.to;
		const bool heard = to >= 0 && mc->hooks.audition && mc->hooks.audition(mc->hooks.user, mc->audition_part, part, mc->rate);
		/* each digital input a signal at the machine's rate while the host feeds it, the player's pair at the disc's */
		const uint32_t own = mc->rate == 44100 || mc->rate == 48000 || mc->rate == 32000 ? mc->rate : 0;
		const bool drive = mc->digital_pair >= 0 && (disc || mc->cd.count || cd_active(mc));
		const bool fed = to >= 0 && to == mc->digital_pair && heard;
		for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
			if (mc->digital_pairs >> p & 1)
			{
				const bool player = p == mc->digital_pair;
				const uint32_t signal = player && drive ? 44100 : (ins[p] || (player && fed)) ? own : 0;
				if (signal != mc->digital_declared[p])
				{
					/* a machine whose digital input tells the firmware nothing of its signal takes none */
					scemu_set_digital_input(mc->m, p, signal, player && signal == 44100 && mc->digital_emphasis);
					mc->digital_declared[p] = signal;
				}
			}
		if (mc->digital_pair >= 0 && (drive || fed))
		{
			const int dp = mc->digital_pair;
			for (size_t n = 0; n < 2 * part; n++)
			{
				const int64_t v = (drive ? (disc ? mc->cd.part[n] * 256 : 0) : ins[dp] ? ins[dp][n] : 0) + (fed && heard ? mc->audition_part[n] : 0);
				mc->in_feed[dp][n] = (int32_t)(v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v);
			}
			ins[dp] = mc->in_feed[dp];
		}
		/* into an analog pair: the player's sound at the CD player's gain and the audition, summed with what the host's
		 * input gives it, ahead of its gains */
		if (mc->player.into_input && (disc || heard))
		{
			const int64_t cg = disc ? atomic_load(&mc->cd_gain) : 0;
			for (size_t n = 0; n < 2 * part; n++)
			{
				const int64_t v = (ins[to] ? ins[to][n] : 0) + (disc ? (mc->cd.part[n] * cg) >> 8 : 0) + (heard ? mc->audition_part[n] : 0);
				mc->in_feed[to][n] = (int32_t)(v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v);
			}
			ins[to] = mc->in_feed[to];
		}
		for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
		{
			const int64_t g = atomic_load(&mc->pair_gain[p]);
			const int64_t gc[2] = { p ? g : (g * atomic_load(&mc->in_gain[0])) >> 16, p ? g : (g * atomic_load(&mc->in_gain[1])) >> 16 };
			const int64_t post[2] = { p ? 1 << 16 : atomic_load(&mc->in_post[0]), p ? 1 << 16 : atomic_load(&mc->in_post[1]) };
			const int64_t clip[2] = { p ? 0 : atomic_load(&mc->in_clip[0]), p ? 0 : atomic_load(&mc->in_clip[1]) };
			if (!ins[p] || (gc[0] == 1 << 16 && gc[1] == 1 << 16 && post[0] == 1 << 16 && post[1] == 1 << 16))
				continue;
			const int64_t hold[2] = { p ? 0x7fffff : atomic_load(&mc->in_hold[0]), p ? 0x7fffff : atomic_load(&mc->in_hold[1]) };
			for (size_t n = 0; n < 2 * part; n++)
				mc->in_feed[p][n] = knob_word(ins[p][n], gc[n & 1], clip[n & 1], post[n & 1], hold[n & 1]);
			ins[p] = mc->in_feed[p];
		}
		if (mc->listen_buf && mc->listen_pair >= 0 && mc->listen_have < mc->listen_want)
		{
			const int32_t *in = ins[mc->listen_pair];
			for (size_t n = 0; n < part && mc->listen_have < mc->listen_want; n++)
				mc->listen_buf[mc->listen_have++] = in ? (float)((double)in[2 * n] + in[2 * n + 1]) / (2.0 * 8388608.0) : 0.0f;
		}
		if (mc->hooks.feed)
			mc->hooks.feed(mc->hooks.user, part);
		scemu_process(mc->m, ins, outs, part);
		/* the rate follows the firmware's clock */
		mc->rate = scemu_sample_rate(mc->m);
		for (int p = 0; p < SCEMU_MAX_OUTPUTS; p++)
		{
			const int64_t g = atomic_load(&mc->out_gain[p]);
			if (!outs[p] || g == 1 << 16)
				continue;
			for (size_t n = 0; n < 2 * part; n++)
			{
				const int64_t v = (outs[p][n] * g) >> 16;
				outs[p][n] = (int32_t)(v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v);
			}
		}
		/* a drive's disc on the main output, and the host's player where it goes to the sound card */
		const int64_t cg = atomic_load(&mc->cd_gain);
		const bool disc_out = disc && cg && (!mc->player.external || to < 0);
		if (outs[0] && disc_out)
			for (size_t n = 0; n < 2 * part; n++)
			{
				const int64_t v = outs[0][n] + ((mc->cd.part[n] * cg) >> 8);
				outs[0][n] = (int32_t)(v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v);
			}
		cd_pull(mc, part);
		if (mc->drive_sound.pcm[0] && outs[0])
			drive_sound_mix(&mc->drive_sound, outs[0], part, mc->rate);
		mc->drive_sound.event_count = 0;
		mc->lamps_seen |= scemu_leds(mc->m);
		if (mc->listen_buf && mc->listen_pair < 0 && mc->listen_have < mc->listen_want)
		{
			if (!outs[0])
				mc->listen_unheard = true;
			else
				for (size_t n = 0; n < part && mc->listen_have < mc->listen_want; n++)
					mc->listen_buf[mc->listen_have++] = (float)((double)outs[0][2 * n] + outs[0][2 * n + 1]) / (2.0 * 8388608.0);
		}
		mc->pos += part;
		done += part;
	}
}

/* ---------------------------------------------------------------- the editor's operations */

bool scmachine_midi_send(scmachine_t *mc, int port, const uint8_t *bytes, size_t count)
{
	return scmachine_queue_put(&mc->to_machine[port], bytes, count);
}

void scmachine_read(scmachine_t *mc, int space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (!scmachine_ready(mc))
	{
		memset(buffer, 0, count * (size_t)(width / 8));
		return;
	}
	pthread_mutex_lock(&mc->lock);
	if (space == SCMACHINE_SPACE_CARD)
	{
		const size_t bytes = count * (size_t)(width / 8), size = scemu_data_card_size(mc->m);
		std::vector<uint8_t> card(size);
		memset(buffer, 0, bytes);
		if (size && scemu_data_card_get(mc->m, card.data(), size) == size && address < size)
			memcpy(buffer, card.data() + address, std::min(bytes, size - address));
	}
	else
		scemu_read(mc->m, space ? SCEMU_SPACE_WAVE : SCEMU_SPACE_PROGRAM, address, buffer, count, width);
	pthread_mutex_unlock(&mc->lock);
}


size_t scmachine_region(scmachine_t *mc, const char *name, uint32_t offset, uint8_t *buffer, size_t count,
                        scemu_region_t *held)
{
	*held = scemu_region_t{};
	if (!scmachine_ready(mc))
		return 0;
	pthread_mutex_lock(&mc->lock);
	const bool has = mc->m && scemu_region_held(mc->m, scemu_model(mc->m), name, held);
	const size_t n = has ? scemu_region_read(mc->m, scemu_model(mc->m), name, offset, buffer, count) : 0;
	pthread_mutex_unlock(&mc->lock);
	return n;
}

bool scmachine_number(scmachine_t *mc, const char *name, int *value)
{
	if (!scmachine_ready(mc))
		return false;
	pthread_mutex_lock(&mc->lock);
	const bool has = mc->m && scemu_unit_number(mc->m, scemu_model(mc->m), name, value);
	pthread_mutex_unlock(&mc->lock);
	return has;
}

/* the unit's display for the editor's glass (host/glass.h), its cursor blinking every other 409 ms; drawn again only
 * where the display, the blink or the drawing asked for has changed since the picture the caller has */
bool scmachine_glass(scmachine_t *mc, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	struct scmachine_glass_seen seen;
	memset(&seen, 0, sizeof(seen));
	seen.ready = look_begin(mc, scmachine_ready(mc) && atomic_load(&mc->power) != SCMACHINE_BOOTING);
	seen.blink = ((now.tv_sec * 1000 + now.tv_nsec / 1000000) / 409) & 1;
	seen.clear = clear;
	seen.pitch = pitch;
	if (seen.ready)
	{
		seen.m = mc->m;
		seen.generation = scemu_bitmap_generation(mc->m) + (scemu_video_count(mc->m) ? scemu_video_generation(mc->m, 0) : 0);
		memcpy(&seen.lcd, scemu_lcd(mc->m), sizeof(seen.lcd));
	}
	seen.width = mc->glass_seen.width;
	seen.height = mc->glass_seen.height;
	if (memcmp(&seen, &mc->glass_seen, sizeof(seen)))
	{
		memcpy(&mc->glass_seen, &seen, sizeof(seen));
		mc->glass_version++;
	}
	else if (*version && *version == mc->glass_version)
	{
		if (seen.ready)
			pthread_mutex_unlock(&mc->lock);
		*width = seen.width;
		*height = seen.height;
		return seen.width > 0;
	}
	bool ok;
	if (seen.ready)
	{
		ok = scemu_glass(mc->m, mc->profile.model, seen.blink, pitch, clear, rgba, width, height);
		pthread_mutex_unlock(&mc->lock);
	}
	else
	{
		scemu_glass_blank(mc->profile.model, pitch, clear, rgba, width, height);
		ok = *width > 0;
	}
	mc->glass_seen.width = ok ? *width : 0;
	mc->glass_seen.height = ok ? *height : 0;
	*version = mc->glass_version;
	return ok;
}

bool scmachine_video(scmachine_t *mc, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height)
{
	if (!look_begin(mc, scmachine_ready(mc) && atomic_load(&mc->power) == SCMACHINE_ON))
		return false;
	bool ok = output >= 0 && output < scemu_video_count(mc->m);
	if (ok)
	{
		scemu_video_size(mc->m, output, width, height);
		const uint32_t now = scemu_video_generation(mc->m, output);
		if (!*generation || now != *generation)
			ok = scemu_video(mc->m, output, rgba, size);
		*generation = now;
	}
	pthread_mutex_unlock(&mc->lock);
	return ok;
}

/* ---------------------------------------------------------------- the requests */

/* the combinations of the model's panel (host/combos.h), its keys by the panel's names: { combos: [{ name, effect,
 * mode, page, text, hold, press, power_on, timing }] }, none for a model without a panel */
static char *answer_combos(scmachine_t *mc)
{
	static const char *const TIMING[] = { "together", "hold", "pair", "twice" };
	int panel = -1;
	for (int n = 0; n < PANEL_MODEL_COUNT; n++)
		if (!strcmp(panel_model_name[n], mc->profile.model))
			panel = n;
	sctext_t t = { 0 };
	sctext_put(&t, "{\"combos\":[");
	bool first = true;
	for (int i = 0; panel >= 0 && i < combo_count; i++)
	{
		const combo_t *c = &combos[i];
		if ((int)c->panel != panel)
			continue;
		char text[300];
		combo_text(c, text, sizeof(text));
		sctext_put(&t, "%s{\"name\":", first ? "" : ",");
		sctext_str(&t, c->name);
		sctext_put(&t, ",\"effect\":");
		sctext_str(&t, c->effect);
		sctext_put(&t, ",\"mode\":");
		sctext_str(&t, c->mode ? c->mode : "");
		sctext_put(&t, ",\"page\":");
		sctext_str(&t, c->page);
		sctext_put(&t, ",\"text\":");
		sctext_str(&t, text);
		sctext_put(&t, ",\"hold\":[");
		for (int k = 0; k < c->hold_count; k++)
			sctext_put(&t, "%s\"%s\"", k ? "," : "", scemu_key_name(mc->profile.model, c->hold[k]));
		sctext_put(&t, "],\"press\":\"%s\",\"power_on\":%s,\"timing\":\"%s\"}",
		           c->press == SCEMU_BUTTON_COUNT ? "" : scemu_key_name(mc->profile.model, c->press), c->power_on ? "true" : "false", TIMING[c->timing]);
		first = false;
	}
	sctext_put(&t, "]}");
	return t.s;
}

/* switched on: the settings wanted written into the battery memory, the machine reset and booted with the keys asked for
 * held, the timeline after it from the boot's end */
static void *booter_thread(void *user)
{
	scmachine_t *mc = (scmachine_t *)user;
	pthread_mutex_lock(&mc->lock);
	card_back_now(mc);
	scmachine_wanted_write(&mc->wanted, mc->m);
	feed_cut(mc);
	scemu_reset(mc->m);
	for (int n = 0; n < mc->boot_hold_count; n++)
		scemu_button(mc->m, mc->boot_hold[n], true);
	if (!boots_live(mc))
	{
		atomic_store(&mc->booting, true);
		scemu_boot(mc->m);
		atomic_store(&mc->booting, false);
	}
	mc->timed_count = 0;
	timed_lines(mc, mc->boot_timeline);
	pthread_mutex_unlock(&mc->lock);
	atomic_store(&mc->power, SCMACHINE_ON);
	return NULL;
}

static char *power_request(scmachine_t *mc, const char *request, const char *arg)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	static const char *const STATES[] = { "on", "off", "booting" };
	if (arg[0] == '0' && atomic_load(&mc->power) == SCMACHINE_ON)
	{
		pthread_mutex_lock(&mc->lock);
		mc->timed_count = 0;
		card_back_now(mc);
		pthread_mutex_unlock(&mc->lock);
		atomic_store(&mc->power, SCMACHINE_OFF);
		if (mc->hooks.power_off)
			mc->hooks.power_off(mc->hooks.user);
	}
	else if (arg[0] == '1' && atomic_load(&mc->power) == SCMACHINE_OFF)
	{
		/* the body: a line "hold NAME ...", the keys held through the boot, then the timeline after it */
		const char *body = strchr(request, '\n');
		mc->boot_hold_count = 0;
		mc->boot_timeline[0] = 0;
		if (body && !strncmp(body + 1, "hold", 4))
		{
			char names[512];
			const char *end = strchr(body + 1, '\n');
			snprintf(names, sizeof(names), "%.*s", (int)(end ? end - (body + 5) : (long)strlen(body + 5)), body + 5);
			for (char *save = NULL, *name = strtok_r(names, " ", &save); name && mc->boot_hold_count < 16;
			     name = strtok_r(NULL, " ", &save))
				if (scemu_key_named(mc->profile.model, name) >= 0)
					mc->boot_hold[mc->boot_hold_count++] = (scemu_button_t)scemu_key_named(mc->profile.model, name);
			body = end;
		}
		snprintf(mc->boot_timeline, sizeof(mc->boot_timeline), "%s", body ? body + 1 : "");
		if (mc->booter_started)
			pthread_join(mc->booter, NULL);
		atomic_store(&mc->power, SCMACHINE_BOOTING);
		mc->booter_started = pthread_create(&mc->booter, NULL, booter_thread, mc) == 0;
		if (!mc->booter_started)
			atomic_store(&mc->power, SCMACHINE_OFF);
	}
	sctext_t t = { 0 };
	sctext_put(&t, "{\"power\":\"%s\"}", STATES[atomic_load(&mc->power)]);
	return t.s;
}

/* the panel's lamps, glass and slots as the machine shows them, `power` as said; the machine's lock held, and let go */
static char *lamps_answer(scmachine_t *mc, const char *power)
{
	bool display_on, marks;
	uint8_t digits[32];
	const uint32_t lamps = scemu_leds(mc->m) | mc->lamps_seen;
	mc->lamps_seen = 0;
	uint8_t levels[32] = {};
	scemu_led_levels(mc->m, levels, 32);
	uint32_t dim = 0;
	for (int n = 0; n < 32; n++)
		if (levels[n] && levels[n] < 15)
			dim |= 1u << n;
	scemu_glass_state(mc->m, mc->profile.model, &display_on, &marks);
	const int n = scemu_segments(mc->m, digits, (int)sizeof(digits));
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	const bool port = info && info->sockets.ext_port;
	const uint32_t remote = port ? scemu_remote_leds(mc->m) : 0;
	const bool floppy = info && info->sockets.floppy_drives && scemu_medium(mc->m, SCEMU_DRIVE_FLOPPY(0)) == SCEMU_MEDIUM_FLOPPY;
	const bool pcm = info && info->sockets.pcm_card && scemu_has_board(mc->m, SCEMU_SLOT_PCM, 0);
	const bool slot = info && info->sockets.data_card_kind;
	const bool card = slot && scemu_has_data_card(mc->m), protect = card && scemu_data_card_protected(mc->m);
	pthread_mutex_unlock(&mc->lock);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"lamps\":%u,\"display\":%s,\"marks\":%s,\"power\":\"%s\"", (unsigned)lamps,
	           display_on ? "true" : "false", marks ? "true" : "false", power);
	if (dim)
		sctext_put(&t, ",\"dim\":%u", (unsigned)dim);
	if (port)
		sctext_put(&t, ",\"remote\":%u", (unsigned)remote);
	if (info && info->sockets.floppy_drives)
		sctext_put(&t, ",\"floppy\":%s", floppy ? "true" : "false");
	if (slot)
		sctext_put(&t, ",\"card\":%s,\"protect\":%s", card ? "true" : "false", protect ? "true" : "false");
	if (info && info->sockets.pcm_card)
		sctext_put(&t, ",\"pcm\":%s", pcm ? "true" : "false");
	if (n > 0)
	{
		sctext_put(&t, ",\"segments\":[");
		for (int i = 0; i < n && i < (int)sizeof(digits); i++)
			sctext_put(&t, "%s%u", i ? "," : "", digits[i]);
		sctext_put(&t, "]");
	}
	sctext_put(&t, "}");
	return t.s;
}

/* "key", "timeline", "dial", "knob", "lamps"; "control N" where a panel control stands ({ value }, scemu_panel_control_value) and
 * "control N V" puts it there */
static char *panel_request(scmachine_t *mc, const char *request, const char *word, const char *arg, const char *arg2)
{
	if (word[0] == 'l' && (!scmachine_ready(mc) || atomic_load(&mc->power) != SCMACHINE_ON) && look_begin(mc, false))
		return lamps_answer(mc, "booting");
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	if (atomic_load(&mc->power) != SCMACHINE_ON)
	{
		if (word[0] != 'l')
			return sctext_answer("the machine is switched off");
		sctext_t t = { 0 };
		sctext_put(&t, "{\"lamps\":0,\"display\":false,\"marks\":false,\"power\":\"%s\"}",
		           atomic_load(&mc->power) == SCMACHINE_OFF ? "off" : "booting");
		return t.s;
	}
	if (!strcmp(word, "timeline"))
	{
		const char *body = strchr(request, '\n');
		pthread_mutex_lock(&mc->lock);
		timed_lines(mc, body ? body + 1 : NULL);
		pthread_mutex_unlock(&mc->lock);
		return sctext_answer(NULL);
	}
	if (word[0] == 'l')
	{
		pthread_mutex_lock(&mc->lock);
		return lamps_answer(mc, "on");
	}
	if (word[0] == 'd')
	{
		pthread_mutex_lock(&mc->lock);
		scemu_dial(mc->m, atoi(arg));
		pthread_mutex_unlock(&mc->lock);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "knob"))
	{
		if (!arg2[0])
			return sctext_answer("knob takes a knob and its steps");
		pthread_mutex_lock(&mc->lock);
		scemu_knob(mc->m, atoi(arg), atoi(arg2));
		pthread_mutex_unlock(&mc->lock);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "control"))
	{
		pthread_mutex_lock(&mc->lock);
		if (arg2[0])
			scemu_panel_control(mc->m, atoi(arg), atoi(arg2));
		const int v = scemu_panel_control_value(mc->m, atoi(arg));
		pthread_mutex_unlock(&mc->lock);
		if (v < 0)
			return sctext_answer("the machine has no such control");
		sctext_t t = { 0 };
		sctext_put(&t, "{\"value\":%d}", v);
		return t.s;
	}
	const int button = scemu_key_named(mc->profile.model, arg);
	if (button < 0)
		return sctext_answer("no such key");
	pthread_mutex_lock(&mc->lock);
	scemu_button(mc->m, (scemu_button_t)button, atoi(arg2) != 0);
	pthread_mutex_unlock(&mc->lock);
	return sctext_answer(NULL);
}

/* "video": the machine's video outputs ({ name, key, aspect }), the port's device and whether the firmware's pointer
 * can be placed; "pointer OUTPUT X Y" (scemu_pointer: { placed }); "mouse DX DY BUTTONS" (scemu_mouse); "remote NAME
 * 1|0" (a key of the RC-100's, host/keys.c's names); "remote-dial N"; "video-hash OUTPUT [PATH]" (its frame's size and
 * FNV-1a hash, { size, hash }, the frame written at PATH as a PPM where given) */
static char *ext_request(scmachine_t *mc, const char *request, const char *word)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	if (atomic_load(&mc->power) != SCMACHINE_ON)
		return sctext_answer("the machine is switched off");
	sctext_t t = { 0 };
	pthread_mutex_lock(&mc->lock);
	if (!strcmp(word, "video"))
	{
		int count = 0, o = 0, x = 0, y = 0;
		const scemu_video_output_t *list = scemu_video_outputs(mc->m, &count);
		const bool placed = scemu_pointer_position(mc->m, &o, &x, &y);
		const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
		sctext_put(&t, "{\"outputs\":[");
		for (int n = 0; n < count; n++)
		{
			int w = 0, h = 0;
			scemu_video_size(mc->m, n, &w, &h);
			sctext_put(&t, "%s{\"name\":", n ? "," : "");
			sctext_str(&t, list[n].name);
			sctext_put(&t, ",\"key\":");
			sctext_str(&t, list[n].key);
			sctext_put(&t, ",\"aspect\":[%d,%d],\"size\":[%d,%d]}", list[n].aspect_x, list[n].aspect_y, w, h);
		}
		sctext_put(&t, "],\"port\":");
		sctext_str(&t, info && info->sockets.ext_port ? scemu_ext_port_name(scemu_ext_port(mc->m)) : "");
		sctext_put(&t, ",\"pointer\":%s", placed ? "true" : "false");
		if (placed)
			sctext_put(&t, ",\"at\":[%d,%d,%d]", o, x, y);
		sctext_put(&t, "}");
	}
	else if (!strcmp(word, "video-hash"))
	{
		int o = 0, w = 0, h = 0;
		char path[256] = "";
		sscanf(request, "%*s %d %255s", &o, path);
		scemu_video_size(mc->m, o, &w, &h);
		const size_t size = (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0) * 4;
		uint8_t *rgba = size ? (uint8_t *)malloc(size) : NULL;
		if (!rgba || !scemu_video(mc->m, o, rgba, size))
		{
			free(rgba);
			pthread_mutex_unlock(&mc->lock);
			return sctext_answer("no such video output");
		}
		uint32_t hash = 2166136261u;
		for (size_t i = 0; i < size; i++)
			hash = (hash ^ rgba[i]) * 16777619u;
		FILE *f = path[0] ? fopen(path, "wb") : NULL;
		if (f)
		{
			fprintf(f, "P6\n%d %d\n255\n", w, h);
			for (size_t i = 0; i < size; i += 4)
				fwrite(rgba + i, 1, 3, f);
			fclose(f);
		}
		free(rgba);
		sctext_put(&t, "{\"size\":[%d,%d],\"hash\":\"%08x\"}", w, h, (unsigned)hash);
	}
	else if (!strcmp(word, "pointer"))
	{
		int o = 0, x = 0, y = 0;
		sscanf(request, "%*s %d %d %d", &o, &x, &y);
		sctext_put(&t, "{\"placed\":%s}", scemu_pointer(mc->m, o, x, y) ? "true" : "false");
	}
	else if (!strcmp(word, "mouse"))
	{
		int dx = 0, dy = 0;
		unsigned buttons = 0;
		sscanf(request, "%*s %d %d %u", &dx, &dy, &buttons);
		scemu_mouse(mc->m, dx, dy, buttons & (SCEMU_MOUSE_LEFT | SCEMU_MOUSE_RIGHT));
	}
	else if (!strcmp(word, "remote"))
	{
		char name[32] = "";
		int down = 0;
		sscanf(request, "%*s %31s %d", name, &down);
		const int key = scemu_remote_key_named(name);
		if (key < 0)
		{
			pthread_mutex_unlock(&mc->lock);
			return sctext_answer("no such key of the remote's");
		}
		scemu_remote_key(mc->m, (scemu_remote_key_t)key, down != 0);
	}
	else
	{
		int steps = 0;
		sscanf(request, "%*s %d", &steps);
		scemu_remote_dial(mc->m, steps);
	}
	pthread_mutex_unlock(&mc->lock);
	return t.s ? t.s : sctext_answer(NULL);
}

/* "floppy-in": the image in the first floppy drive ({ path }, "" none).  "floppy PATH": that image put in the first floppy drive, written in place (a .out read only), the disk there before taken out;
 * "floppy" alone takes it out.  The profile's floppy stays the disk the machine starts with */
static char *floppy_request(scmachine_t *mc, const char *path)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!info || !info->sockets.floppy_drives)
		return sctext_answer("the machine has no floppy drive");
	const int drive = SCEMU_DRIVE_FLOPPY(0);
	char err[1100] = "";
	scemu_disk_t *disk = NULL;
	if (*path && !(disk = scemu_disk_open(path, SCEMU_MEDIUM_FLOPPY, true, err, sizeof(err))))
		return sctext_answer(err);
	pthread_mutex_lock(&mc->lock);
	const bool ok = scemu_set_medium(mc->m, drive, disk ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE, disk);
	if (ok)
	{
		scemu_disk_close(mc->disks[drive]);
		mc->disks[drive] = disk;
		snprintf(mc->media_in[drive], sizeof(mc->media_in[0]), "%s", disk ? path : "");
	}
	else
		snprintf(err, sizeof(err), "%s", scemu_error(mc->m));
	pthread_mutex_unlock(&mc->lock);
	if (!ok)
		scemu_disk_close(disk);
	return sctext_answer(ok ? NULL : err);
}

/* "cd-in": the discs in the CD-ROM drives ({ drives: [{ id, path }] }, path "" an empty drive).  "cd ID PATH": that
 * image put in the CD-ROM drive at SCSI ID, the disc there before taken out, and the firmware told the disc has changed;
 * "cd ID" alone takes it out.  The profile's discs stay the ones the machine starts with */
static char *cd_request(scmachine_t *mc, const char *request)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	char word[16] = "";
	int id = -1, at = 0;
	if (sscanf(request, "%15s %d %n", word, &id, &at) < 2 || id < 0 || id >= SCEMU_SCSI_IDS)
		return sctext_answer("no SCSI ID");
	const char *path = request + at;
	pthread_mutex_lock(&mc->lock);
	const bool drive = scemu_medium(mc->m, id) == SCEMU_MEDIUM_CDROM;
	pthread_mutex_unlock(&mc->lock);
	if (!drive)
		return sctext_answer("no CD-ROM drive at that SCSI ID");
	char err[1100] = "";
	scemu_disk_t *disk = NULL;
	if (*path && !(disk = scemu_disk_open(path, SCEMU_MEDIUM_CDROM, false, err, sizeof(err))))
		return sctext_answer(err);
	pthread_mutex_lock(&mc->lock);
	const bool ok = scemu_set_medium(mc->m, id, SCEMU_MEDIUM_CDROM, disk);
	if (ok)
	{
		scemu_disk_close(mc->disks[id]);
		mc->disks[id] = disk;
		snprintf(mc->media_in[id], sizeof(mc->media_in[0]), "%s", disk ? path : "");
	}
	else
		snprintf(err, sizeof(err), "%s", scemu_error(mc->m));
	pthread_mutex_unlock(&mc->lock);
	if (!ok)
		scemu_disk_close(disk);
	return sctext_answer(ok ? NULL : err);
}

/* a transport's keys on a drive of the machine's or on the host's own player */
static void cdp_pause(scmachine_t *mc, int drive, bool paused)
{
	struct scmachine_player *pl = &mc->player;
	if (!pl->external)
		scemu_cd_pause(mc->m, drive, paused);
	else if (paused && pl->state == SCEMU_CD_PLAYING)
		pl->state = SCEMU_CD_PAUSED;
	else if (!paused && pl->state == SCEMU_CD_PAUSED)
		pl->state = SCEMU_CD_PLAYING;
}

static void cdp_stop(scmachine_t *mc, int drive)
{
	if (mc->player.external)
		mc->player.state = SCEMU_CD_STOPPED;
	else
		scemu_cd_stop(mc->m, drive);
}

/* "cd-player": the drive a disc plays in, or the first with an audio disc ({ drive (-1 none), path, state: "stopped" |
 * "playing" | "paused", track (the one it is at, its number), sector, lead_out, gain (its level in the main output, as
 * "gain cd" sets it, the host's player's where it goes), player, input (the player goes into an analog input pair,
 * "player-to"), loop, tracks: [{ n, start, sectors, audio }]
 * }).  "cd-player play [N]" plays from track N (the track it is at without one, the first audio track at the disc's
 * end), "pause" (again to go on), "stop", "next", "prev" (the track's start, or the one before within its first two
 * seconds), "skip SECONDS" (back with a minus), "seek SECTOR".  A disc plays to its end.  On a machine with inputs
 * and no SCSI bus the player is the host's own (player true, drive -1), its disc (a cue
 * sheet, or a WAV file as a disc of one track) put in by "cd-player insert PATH" and taken out by "eject", kept in the
 * profile (cd_player); "cd-player loop 1" has it go round the track it plays, "loop 0" not. */
static char *cd_player_request(scmachine_t *mc, const char *request)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	char word[16] = "", verb[16] = "", arg[32] = "";
	int rest = 0;
	sscanf(request, "%15s %15s %n%31s", word, verb, &rest, arg);
	const bool ext = mc->player.external;
	/* the host's player goes round its track or not, with or without a disc */
	if (!strcmp(verb, "loop"))
	{
		if (!ext)
			return sctext_answer("the machine's own drives play their discs");
		mc->player.loop = atoi(arg) != 0;
		verb[0] = 0;
	}
	/* the host's player takes its disc here; a drive's goes in by "cd ID PATH" */
	if (!strcmp(verb, "insert") || !strcmp(verb, "eject"))
	{
		if (!ext)
			return sctext_answer("the machine's own drives take its discs");
		const char *path = !strcmp(verb, "insert") && rest ? request + rest : "";
		pthread_mutex_lock(&mc->lock);
		const char *why = player_insert(mc, path);
		char said[1100] = "";
		if (why)
			snprintf(said, sizeof(said), "%s", why);
		pthread_mutex_unlock(&mc->lock);
		if (why)
			return sctext_answer(said);
		char err[256];
		scgui_profile_t file = mc->profile;
		const bool filed = mc->profile.path[0] && scgui_profile_load(&file, mc->profile.path, err, sizeof(err));
		snprintf(mc->profile.cd_player, sizeof(mc->profile.cd_player), "%s", path);
		snprintf(file.cd_player, sizeof(file.cd_player), "%s", path);
		return sctext_answer(filed && !scgui_profile_save(&file) ? "the profile could not be written" : NULL);
	}
	pthread_mutex_lock(&mc->lock);
	const int found = ext ? -1 : scmachine_cd_drive(mc);
	const int drive = found >= 0 ? found : found < -1 ? -2 - found : -1;
	scemu_cd_status_t st = { SCEMU_CD_STOPPED };
	const bool disc = ext ? player_status(mc, &st) : drive >= 0 && scemu_cd_status(mc->m, drive, &st);
	/* the track the drive is at, and the first and last that are audio */
	int at = -1, first = -1, last = -1;
	for (unsigned k = 0; disc && k < st.track_count; k++)
	{
		if (st.tracks[k].start <= st.sector)
			at = (int)k;
		if (!(st.tracks[k].control & SCEMU_TRACK_DATA))
		{
			if (first < 0)
				first = (int)k;
			last = (int)k;
		}
	}
	const char *why = NULL;
	if (verb[0] && (!disc || first < 0))
		why = "no audio disc is in a drive";
	else if (verb[0])
	{
		const bool audio = at >= 0 && !(st.tracks[at].control & SCEMU_TRACK_DATA);
		const bool ended = st.state == SCEMU_CD_STOPPED && st.sector >= st.lead_out;
		const bool was_paused = st.state == SCEMU_CD_PAUSED;
		int track = audio && !ended ? at : first;
		uint32_t from = st.tracks[track].start;
		bool play = false;
		if (!strcmp(verb, "play"))
		{
			if (arg[0])
			{
				track = -1;
				for (unsigned k = 0; k < st.track_count; k++)
					if (st.tracks[k].number == atoi(arg))
						track = (int)k;
				if (track < 0 || (st.tracks[track].control & SCEMU_TRACK_DATA))
					why = "the disc has no such audio track";
				else
					from = st.tracks[track].start;
				play = !why;
			}
			else if (was_paused)
				cdp_pause(mc, drive, false);
			else if (st.state == SCEMU_CD_STOPPED)
			{
				from = audio && !ended && st.sector > st.tracks[at].start ? st.sector : from;
				play = true;
			}
		}
		else if (!strcmp(verb, "pause"))
			cdp_pause(mc, drive, st.state == SCEMU_CD_PLAYING);
		else if (!strcmp(verb, "stop"))
			cdp_stop(mc, drive);
		else if (!strcmp(verb, "next") || !strcmp(verb, "prev"))
		{
			if (!strcmp(verb, "next"))
				track = track < last ? track + 1 : first;
			else if (st.sector < st.tracks[track].start + 150 && track > first)
				track--;
			while (track > first && track < last && (st.tracks[track].control & SCEMU_TRACK_DATA))
				track += !strcmp(verb, "next") ? 1 : -1;
			from = st.tracks[track].start;
			play = true;
		}
		else if (!strcmp(verb, "skip") || !strcmp(verb, "seek"))
		{
			const long to = !strcmp(verb, "seek") ? atol(arg) : (long)st.sector + (long)(atof(arg) * 75);
			const long low = st.tracks[first].start;
			from = (uint32_t)(to < low ? low : to >= (long)st.lead_out ? (long)st.lead_out - 1 : to);
			play = true;
		}
		else
			why = "play, pause, stop, next, prev, skip or seek";
		if (play)
		{
			/* a drive that was not playing takes the place and holds it */
			if (!(ext ? player_play(mc, from) : scemu_cd_play(mc->m, drive, from)))
				why = "that is not audio";
			else if (st.state != SCEMU_CD_PLAYING && strcmp(verb, "play"))
				cdp_pause(mc, drive, true);
			mc->cd.count = 0;
			mc->cd.primed = false;
		}
		if (ext)
			player_status(mc, &st);
		else
			scemu_cd_status(mc->m, drive, &st);
		at = -1;
		for (unsigned k = 0; k < st.track_count; k++)
			if (st.tracks[k].start <= st.sector)
				at = (int)k;
	}
	sctext_t t = { 0 };
	if (!why)
	{
		static const char *const STATES[] = { "stopped", "playing", "paused" };
		sctext_put(&t, "{\"drive\":%d,\"player\":%s,\"input\":%s,\"loop\":%s,\"path\":", disc ? drive : -1, ext ? "true" : "false",
		    mc->player.into_input ? "true" : "false", mc->player.loop ? "true" : "false");
		sctext_str(&t, !disc ? "" : ext ? mc->player.path : mc->media_in[drive]);
		sctext_put(&t, ",\"state\":\"%s\",\"track\":%d,\"sector\":%u,\"lead_out\":%u,\"gain\":%d,\"tracks\":[", STATES[disc ? st.state : 0],
		    disc && at >= 0 ? st.tracks[at].number : 0, disc ? st.sector : 0, disc ? st.lead_out : 0,
		    mc->profile.cd_gain < 0 ? SCGUI_GAIN_UNITY : mc->profile.cd_gain);
		for (unsigned k = 0; disc && k < st.track_count; k++)
			sctext_put(&t, "%s{\"n\":%d,\"start\":%u,\"sectors\":%u,\"audio\":%s}", k ? "," : "", st.tracks[k].number, st.tracks[k].start,
			    (k + 1 < st.track_count ? st.tracks[k + 1].start : st.lead_out) - st.tracks[k].start,
			    st.tracks[k].control & SCEMU_TRACK_DATA ? "false" : "true");
		sctext_put(&t, "]}");
	}
	pthread_mutex_unlock(&mc->lock);
	return why ? sctext_answer(why) : t.s;
}

/* "ext-port [NAME]": the device plugged into the running machine's port for a mouse or a remote at once (none, mouse,
 * rc100, rc100+mouse; none named the model's own, the mouse), as a hand plugs it in while the unit is on.
 * Kept in the profile played and in its file. */
static char *ext_port_request(scmachine_t *mc, const char *request)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	char word[16] = "", name[16] = "";
	sscanf(request, "%15s %15s", word, name);
	const int device = name[0] ? scemu_ext_port_named(name) : SCEMU_EXT_PORT_MOUSE;
	if (device < 0)
		return sctext_answer("ext-port takes none, mouse, rc100 or rc100+mouse");
	pthread_mutex_lock(&mc->lock);
	const bool plugged = scemu_set_ext_port(mc->m, (scemu_ext_port_t)device);
	char said[256] = "";
	if (!plugged)
		snprintf(said, sizeof(said), "%s", scemu_error(mc->m));
	else
		snprintf(mc->profile.ext_port, sizeof(mc->profile.ext_port), "%s", name);
	pthread_mutex_unlock(&mc->lock);
	if (!plugged)
		return sctext_answer(said);
	char why[256];
	scgui_profile_t file = mc->profile;
	const bool filed = mc->profile.path[0] && scgui_profile_load(&file, mc->profile.path, why, sizeof(why));
	snprintf(file.ext_port, sizeof(file.ext_port), "%s", name);
	return sctext_answer(filed && !scgui_profile_save(&file) ? "the profile could not be written" : NULL);
}

/* "gain output|input KEY N": a pair's gain (0 silent, 100 as it comes, to 127); "gain cd N": a CD-ROM drive's sound in
 * the main output.  Kept in the profile played and in its file. */
static char *gain_request(scmachine_t *mc, const char *request)
{
	char word[16] = "", way[16] = "", key[16] = "", value[16] = "";
	const int got = sscanf(request, "%15s %15s %15s %15s", word, way, key, value);
	const bool cd = !strcmp(way, "cd");
	const int v = atoi(cd ? key : value);
	if (got < (cd ? 3 : 4) || v < 0 || v > 127 || (!cd && strcmp(way, "output") && strcmp(way, "input")))
		return sctext_answer("gain output|input KEY N, or gain cd N, N 0 to 127");
	char why[256];
	scgui_profile_t file = mc->profile;
	const bool filed = mc->profile.path[0] && scgui_profile_load(&file, mc->profile.path, why, sizeof(why));
	if (cd)
		mc->profile.cd_gain = file.cd_gain = v;
	else if (!scgui_profile_set_gain(&mc->profile, !strcmp(way, "input"), key, v))
		return sctext_answer("the machine has no such pair");
	else if (filed)
		scgui_profile_set_gain(&file, !strcmp(way, "input"), key, v);
	gains_apply(mc);
	return sctext_answer(filed && !scgui_profile_save(&file) ? "the profile could not be written" : NULL);
}

/* "player-to": where the host's CD player and LIBRARY's previews go ({ to, default, drive: whether a SCSI sampler's
 * drive's disc goes there too, choices: [{ key, name }] }, "card" the sound card, the others the model's input
 * pairs); "player-to KEY" chooses, kept in the profile played and in its file (none kept where it is the model's
 * own) */
static char *player_to_request(scmachine_t *mc, const char *request)
{
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!info)
		return sctext_answer("no machine");
	char word[16] = "", key[16] = "";
	sscanf(request, "%15s %15s", word, key);
	if (key[0])
	{
		if (player_pair_named(info, key) == -2)
			return sctext_answer("player-to takes card or one of the machine's input pairs");
		const char *keep = !strcmp(key, scmachine_player_to_default(mc->profile.model)) ? "" : key;
		char why[256];
		scgui_profile_t file = mc->profile;
		const bool filed = mc->profile.path[0] && scgui_profile_load(&file, mc->profile.path, why, sizeof(why));
		snprintf(mc->profile.player_to, sizeof(mc->profile.player_to), "%s", keep);
		snprintf(file.player_to, sizeof(file.player_to), "%s", keep);
		gains_apply(mc);
		if (filed && !scgui_profile_save(&file))
			return sctext_answer("the profile could not be written");
	}
	const int to = mc->player.to;
	sctext_t t = { 0 };
	sctext_put(&t, "{\"to\":");
	sctext_str(&t, to < 0 ? "card" : info->inputs[to].key);
	sctext_put(&t, ",\"default\":");
	sctext_str(&t, scmachine_player_to_default(mc->profile.model));
	sctext_put(&t, ",\"drive\":%s,\"choices\":[{\"key\":\"card\",\"name\":\"The sound card\"}",
	           info->sockets.scsi_ids ? "true" : "false");
	for (int k = 0; k < info->input_count && k < SCEMU_MAX_INPUTS; k++)
	{
		sctext_put(&t, ",{\"key\":");
		sctext_str(&t, info->inputs[k].key);
		sctext_put(&t, ",\"name\":");
		sctext_str(&t, info->inputs[k].name);
		sctext_put(&t, "}");
	}
	sctext_put(&t, "]}");
	return t.s;
}

static char *cd_in_answer(scmachine_t *mc)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	sctext_t t = { 0 };
	sctext_put(&t, "{\"drives\":[");
	int n = 0;
	pthread_mutex_lock(&mc->lock);
	for (int id = 0; id < SCEMU_SCSI_IDS; id++)
		if (scemu_medium(mc->m, id) == SCEMU_MEDIUM_CDROM)
		{
			sctext_put(&t, "%s{\"id\":%d,\"path\":", n++ ? "," : "", id);
			sctext_str(&t, mc->media_in[id]);
			sctext_put(&t, "}");
		}
	pthread_mutex_unlock(&mc->lock);
	sctext_put(&t, "]}");
	return t.s;
}

/* the settings wanted for the next start by key, the Controller's first, and the highest value each takes */
static const struct { const char *key; int max; } WANTED[SCMACHINE_WANTED] = {
	{ "controller", 2 }, { "tx_edit", 1 }, { "inst_startup", 2 }, { "sample_rate", 1 },
};

static int wanted_index(const char *key)
{
	for (int k = 0; k < SCMACHINE_WANTED; k++)
		if (!strcmp(WANTED[k].key, key))
			return k;
	return -1;
}

/* the unit's own value of setting k, -1 where it keeps none */
static int wanted_now(scemu_t *m, int k)
{
	return k ? scemu_unit_setting(m, WANTED[k].key) : scemu_controller(m);
}

char *scmachine_wanted_request(scmachine_wanted_t *w, scemu_t *m, const char *request)
{
	char word[16] = "", key[32] = "", value[16] = "";
	sscanf(request, "%15s %31s %15s", word, key, value);
	sctext_t t = { 0 };
	if (!strcmp(word, "wanted"))
	{
		if (!strcmp(key, "drop"))
			memset(w, 0, sizeof(*w));
		sctext_put(&t, "{\"wanted\":{");
		for (int k = 0, n = 0; k < SCMACHINE_WANTED; k++)
			if (w->value[k])
				sctext_put(&t, "%s\"%s\":%d", n++ ? "," : "", WANTED[k].key, w->value[k] - 1);
		sctext_put(&t, "}}");
		return t.s;
	}
	const bool controller = !strcmp(word, "controller");
	if (!controller && strcmp(word, "unit-setting"))
		return NULL;
	if (controller)
	{
		snprintf(value, sizeof(value), "%s", key);
		snprintf(key, sizeof(key), "controller");
	}
	const int k = wanted_index(key), now = k < 0 ? -1 : wanted_now(m, k);
	if (value[0])
	{
		const int v = atoi(value);
		if (now < 0)
			return sctext_answer(controller ? "the machine keeps no controller setting" : "the machine keeps no such setting");
		if (v < 0 || v > WANTED[k].max)
			return sctext_answer(controller ? "a controller is 0, 1 or 2" : "the value is out of the setting's range");
		w->value[k] = v == now ? 0 : v + 1;
	}
	if (now < 0)
		sctext_put(&t, "{\"%s\":null,\"wanted\":null}", controller ? "controller" : "value");
	else if (w->value[k])
		sctext_put(&t, "{\"%s\":%d,\"wanted\":%d}", controller ? "controller" : "value", now, w->value[k] - 1);
	else
		sctext_put(&t, "{\"%s\":%d,\"wanted\":null}", controller ? "controller" : "value", now);
	return t.s;
}

bool scmachine_wanted_write(scmachine_wanted_t *w, scemu_t *m)
{
	bool any = false;
	for (int k = 0; k < SCMACHINE_WANTED; k++)
		if (w->value[k])
		{
			any = true;
			if (k ? !scemu_set_unit_setting(m, WANTED[k].key, w->value[k] - 1) : !scemu_set_controller(m, w->value[k] - 1))
				fprintf(stderr, "%s not written: %s\n", WANTED[k].key, scemu_error(m));
		}
	memset(w, 0, sizeof(*w));
	return any;
}

void scmachine_apply_wanted(scmachine_t *mc)
{
	if (!scmachine_ready(mc))
		return;
	pthread_mutex_lock(&mc->lock);
	scmachine_wanted_write(&mc->wanted, mc->m);
	pthread_mutex_unlock(&mc->lock);
}

/* "controller", "unit-setting" and "wanted" (scmachine_wanted_request) on the running machine */
static char *wanted_request(scmachine_t *mc, const char *request)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	pthread_mutex_lock(&mc->lock);
	char *a = scmachine_wanted_request(&mc->wanted, mc->m, request);
	pthread_mutex_unlock(&mc->lock);
	return a;
}

/* the words of a request after its first n, a path that may hold spaces */
static const char *request_rest(const char *request, int n)
{
	const char *at = request;
	for (int w = 0; w < n; w++)
	{
		at += strspn(at, " ");
		at += strcspn(at, " ");
	}
	return at + strspn(at, " ");
}

/* the states of the machine's model in the states' folder, newest first: each one's file, its size and time, the
 * profile it was saved from, how far the machine had run, whether this ROM set takes it, and its media, each with
 * whether its file is still where it was */
typedef struct state_entry
{
	char path[1100];
	int64_t time;
	uint64_t size;
	scstate_info_t info;
} state_entry_t;

static int newest_first(const void *a, const void *b)
{
	const state_entry_t *x = (const state_entry_t *)a, *y = (const state_entry_t *)b;
	return x->time < y->time ? 1 : x->time > y->time ? -1 : strcmp(x->path, y->path);
}

static char *states_list(scmachine_t *mc)
{
	char dir[1024];
	if (!scstate_dir(dir, sizeof(dir)))
		return sctext_answer("no home folder");
	uint64_t rom_id = 0;
	if (scmachine_ready(mc))
	{
		pthread_mutex_lock(&mc->lock);
		rom_id = scemu_rom_id(mc->m);
		pthread_mutex_unlock(&mc->lock);
	}
	state_entry_t *list = NULL;
	int count = 0, cap = 0;
	DIR *d = opendir(dir);
	for (struct dirent *e; d && (e = readdir(d));)
	{
		const size_t n = strlen(e->d_name);
		if (n < 7 || strcmp(e->d_name + n - 6, ".state") || e->d_name[0] == '.')
			continue;
		if (count == cap)
		{
			state_entry_t *more = (state_entry_t *)realloc(list, sizeof(*list) * (size_t)(cap = cap ? 2 * cap : 16));
			if (!more)
				break;
			list = more;
		}
		state_entry_t *s = &list[count];
		struct stat st;
		snprintf(s->path, sizeof(s->path), "%s/%s", dir, e->d_name);
		if (stat(s->path, &st) != 0 || !scstate_read_info(s->path, &s->info) || strcmp(s->info.model, mc->profile.model))
			continue;
		s->time = (int64_t)st.st_mtime;
		s->size = (uint64_t)st.st_size;
		count++;
	}
	if (d)
		closedir(d);
	qsort(list, (size_t)count, sizeof(*list), newest_first);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"dir\":");
	sctext_str(&t, dir);
	sctext_put(&t, ",\"states\":[");
	for (int k = 0; k < count; k++)
	{
		const state_entry_t *s = &list[k];
		sctext_put(&t, "%s{\"path\":", k ? "," : "");
		sctext_str(&t, s->path);
		sctext_put(&t, ",\"time\":%lld,\"size\":%llu,\"seconds\":%.1f,\"fits\":%s,\"profile\":", (long long)s->time,
		           (unsigned long long)s->size, mc->rate ? (double)s->info.frame / mc->rate : 0.0,
		           rom_id && s->info.rom_id == rom_id ? "true" : "false");
		sctext_str(&t, s->info.profile);
		sctext_put(&t, ",\"media\":[");
		for (int j = 0; j < s->info.media_count; j++)
		{
			const scstate_medium_t *m = &s->info.media[j];
			struct stat st;
			const bool fd = m->kind == SCEMU_MEDIUM_FLOPPY;
			sctext_put(&t, "%s{\"id\":%d,\"kind\":\"%s\",\"path\":", j ? "," : "",
			           fd ? m->drive - SCEMU_DRIVE_FLOPPY(0) : m->drive, fd ? "fd" : m->kind == SCEMU_MEDIUM_CDROM ? "cd" : m->kind == SCEMU_MEDIUM_MO ? "mo" : m->kind == SCEMU_MEDIUM_SYQUEST ? "sq" : "hd");
			sctext_str(&t, m->path);
			sctext_put(&t, ",\"there\":%s}", m->present && stat(m->path, &st) == 0 && (uint64_t)st.st_size == m->size ? "true" : "false");
		}
		sctext_put(&t, "]}");
	}
	sctext_put(&t, "]}");
	free(list);
	return t.s;
}

/* a state file's media against the machine's: { refuse, warn } (`disks`: the machine's disks hashed too) */
static bool state_media_check(scmachine_t *mc, const char *path, bool disks, char *refuse, size_t refuse_size,
                              char *warn, size_t warn_size)
{
	scstate_info_t info;
	refuse[0] = warn[0] = 0;
	if (!scstate_read_info(path, &info))
		return false;
	scstate_medium_t now[SCGUI_MEDIA];
	const int count = scstate_media(&mc->profile, scmachine_ready(mc) ? mc->media_in : NULL, disks, now);
	scstate_check(&info, now, count, disks, refuse, refuse_size, warn, warn_size);
	return true;
}

/* "state-save PATH": the whole machine as it stands, written to a file with the profile and its media after it;
 * "state-load PATH": a state of this model read and the machine put in it, the state it was in kept and put back
 * where the file's will not load, and refused where a disc it was saved with is not in its drive */
static char *state_request(scmachine_t *mc, const char *path, bool save)
{
	if (!*path)
		return sctext_answer("no path");
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	size_t size = 0;
	if (save)
	{
		uint8_t *data = scmachine_state(mc, &size);
		scstate_medium_t media[SCGUI_MEDIA];
		const int count = data ? scstate_media(&mc->profile, mc->media_in, true, media) : 0;
		const bool ok = data && scstate_write(path, data, size, mc->profile.name, media, count);
		free(data);
		return sctext_answer(ok ? NULL : "the state could not be written");
	}
	char refuse[2048], warn[2048];
	if (state_media_check(mc, path, false, refuse, sizeof(refuse), warn, sizeof(warn)) && refuse[0])
		return sctext_answer(refuse);
	uint8_t *data = (uint8_t *)scemu_file_load(path, &size);
	const char *model = NULL;
	if (!data || !scemu_state_info(data, size, &model, NULL, NULL))
	{
		free(data);
		return sctext_answer(data ? "not a state scemu knows" : "the file could not be read");
	}
	if (strcmp(model, mc->profile.model))
	{
		char why[200];
		snprintf(why, sizeof(why), "a state of the %s, not of this machine", scemu_model_title(model));
		free(data);
		return sctext_answer(why);
	}
	pthread_mutex_lock(&mc->lock);
	const size_t was_size = scemu_state_size(mc->m);
	uint8_t *was = (uint8_t *)malloc(was_size);
	const size_t kept = was ? scemu_state_save(mc->m, was, was_size) : 0;
	const bool ok = scemu_state_load(mc->m, data, size);
	if (ok)
	{
		feed_cut(mc);
		let_go(mc->m);
	}
	else if (kept)
		scemu_state_load(mc->m, was, kept);
	pthread_mutex_unlock(&mc->lock);
	free(was);
	free(data);
	return sctext_answer(ok ? NULL : "the state is another version's or another firmware's: the machine is as it was");
}

/* "state-check PATH": what loading it would refuse or warn of; "state-delete PATH"; "state-rename PATH\nNAME", a
 * new name in the same folder, never over another file */
static char *state_file_request(scmachine_t *mc, const char *word, const char *rest)
{
	char path[1100];
	const char *nl = strchr(rest, '\n');
	snprintf(path, sizeof(path), "%.*s", (int)(nl ? (size_t)(nl - rest) : strlen(rest)), rest);
	const size_t n = strlen(path);
	if (n < 7 || strcmp(path + n - 6, ".state"))
		return sctext_answer("not a .state file");
	if (!strcmp(word, "state-check"))
	{
		char refuse[2048], warn[2048];
		if (!state_media_check(mc, path, true, refuse, sizeof(refuse), warn, sizeof(warn)))
			return sctext_answer("not a state scemu knows");
		sctext_t t = { 0 };
		sctext_put(&t, "{\"ok\":true,\"refuse\":");
		sctext_str(&t, refuse);
		sctext_put(&t, ",\"warn\":");
		sctext_str(&t, warn);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "state-delete"))
		return sctext_answer(remove(path) == 0 ? NULL : "the state could not be deleted");
	const char *name = nl ? nl + 1 : "";
	if (!*name || strchr(name, '/') || strchr(name, '\\') || name[0] == '.')
		return sctext_answer("a name is letters, digits and the like, without a slash");
	char to[1200], dir[1100];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash)
		*slash = 0;
	const size_t nn = strlen(name);
	snprintf(to, sizeof(to), "%s/%s%s", slash ? dir : ".", name, nn > 6 && !strcmp(name + nn - 6, ".state") ? "" : ".state");
	struct stat st;
	if (stat(to, &st) == 0)
		return sctext_answer("a state of that name is there already");
	return sctext_answer(rename(path, to) == 0 ? NULL : "the state could not be renamed");
}

/* The fundamental of the loudest stretch of what was heard (YIN's cumulative mean normalized difference over a window
 * of 2048 frames, the first dip under 0.15, between 30 Hz and 4 kHz, placed between frames by a parabola), 0 where none
 * is found */
static double fundamental(const float *x, size_t n, uint32_t rate)
{
	const size_t W = 2048, lo = rate / 4000, hi = rate / 30;
	if (!rate || n < W + hi + 1)
		return 0;
	size_t best = 0;
	double loudest = -1;
	for (size_t at = 0; at + W + hi < n; at += W / 2)
	{
		double e = 0;
		for (size_t i = 0; i < W; i++)
			e += (double)x[at + i] * x[at + i];
		if (e > loudest)
		{
			loudest = e;
			best = at;
		}
	}
	if (loudest <= 0)
		return 0;
	const float *s = x + best;
	double *d = (double *)calloc(hi + 2, sizeof(double));
	if (!d)
		return 0;
	double sum = 0;
	size_t found = 0;
	d[0] = 1;
	for (size_t tau = 1; tau <= hi + 1; tau++)
	{
		double v = 0;
		for (size_t i = 0; i < W; i++)
		{
			const double e = (double)s[i] - s[i + tau];
			v += e * e;
		}
		sum += v;
		d[tau] = sum > 0 ? v * (double)tau / sum : 1;
	}
	for (size_t tau = lo > 2 ? lo : 2; tau <= hi; tau++)
		if (d[tau] < 0.15)
		{
			while (tau + 1 <= hi && d[tau + 1] < d[tau])
				tau++;
			found = tau;
			break;
		}
	double f0 = 0;
	if (found)
	{
		const double a = d[found - 1], b = d[found], c = d[found + 1], den = a - 2 * b + c;
		const double shift = den != 0 ? 0.5 * (a - c) / den : 0;
		f0 = (double)rate / ((double)found + (shift > -1 && shift < 1 ? shift : 0));
	}
	free(d);
	return f0;
}

static char *listen_request(scmachine_t *mc, const char *arg)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	sctext_t t = { 0 };
	pthread_mutex_lock(&mc->lock);
	if (arg[0])
	{
		const double seconds = atof(arg);
		/* "listen SECONDS input KEY": what an input pair is given, as its gains leave it */
		char way[16] = "", key[16] = "";
		sscanf(arg, "%*s %15s %15s", way, key);
		const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
		int pair = -1;
		if (way[0])
		{
			pair = info && !strcmp(way, "input") ? player_pair_named(info, key) : -2;
			if (pair < 0)
			{
				pthread_mutex_unlock(&mc->lock);
				return sctext_answer("listen SECONDS [input KEY]: the machine has no such input");
			}
		}
		mc->listen_pair = pair;
		const uint32_t rate = mc->rate ? mc->rate : scemu_sample_rate(mc->m);
		free(mc->listen_buf);
		mc->listen_have = 0;
		mc->listen_rate = rate;
		mc->listen_unheard = mc->listen_done = false;
		mc->listen_want = (size_t)((seconds > 20 ? 20 : seconds > 0 ? seconds : 0) * rate);
		mc->listen_buf = mc->listen_want ? (float *)malloc(mc->listen_want * sizeof(float)) : NULL;
		if (!mc->listen_buf)
			mc->listen_want = 0;
	}
	/* a whole one taken out from under the lock and looked at outside it, once: what it found kept */
	float *heard = NULL;
	const size_t have = mc->listen_have;
	const uint32_t rate = mc->listen_rate;
	if (mc->listen_unheard)
	{
		free(mc->listen_buf);
		mc->listen_buf = NULL;
		mc->listen_want = 0;
		sctext_put(&t, "{\"error\":\"the main pair is not rendered here: nothing is heard\"}");
	}
	else if (mc->listen_done)
		sctext_put(&t, "{\"state\":\"done\",\"seconds\":%.3f,\"peak\":%.2f,\"f0\":%.2f,\"rate\":%u}", (double)have / rate,
		           mc->listen_peak > 0 ? 20 * log10(mc->listen_peak) : -200.0, mc->listen_f0, rate);
	else if (!mc->listen_buf)
		sctext_put(&t, "{\"state\":\"none\"}");
	else if (mc->listen_have < mc->listen_want)
		sctext_put(&t, "{\"state\":\"listening\",\"seconds\":%.3f}", (double)mc->listen_have / mc->listen_rate);
	else
	{
		heard = mc->listen_buf;
		mc->listen_buf = NULL;
	}
	pthread_mutex_unlock(&mc->lock);
	if (!heard)
		return t.s;
	float peak = 0;
	for (size_t i = 0; i < have; i++)
		peak = fabsf(heard[i]) > peak ? fabsf(heard[i]) : peak;
	const double f0 = fundamental(heard, have, rate);
	free(heard);
	pthread_mutex_lock(&mc->lock);
	/* (unless another listen began meanwhile) */
	if (!mc->listen_buf)
	{
		mc->listen_done = true;
		mc->listen_peak = peak;
		mc->listen_f0 = f0;
	}
	pthread_mutex_unlock(&mc->lock);
	sctext_put(&t, "{\"state\":\"done\",\"seconds\":%.3f,\"peak\":%.2f,\"f0\":%.2f,\"rate\":%u}", (double)have / rate,
	           peak > 0 ? 20 * log10(peak) : -200.0, f0, rate);
	return t.s;
}

/* the display as text, or a graphic one's size and a hash of its dots */
/* a graphic display's frame as a picture to look at: a grey image (PGM) of its dots, four pixels a dot, dark where
 * driven; false where it cannot be written */
static bool display_picture(const char *path, const uint8_t *frame, int width, int height)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	const int scale = 4;
	fprintf(f, "P5\n%d %d\n255\n", width * scale, height * scale);
	std::vector<uint8_t> row((size_t)width * scale);
	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width * scale; x++)
			row[x] = (uint8_t)(255 - frame[y * width + x / scale] * 3 / 4);
		for (int k = 0; k < scale; k++)
			fwrite(row.data(), 1, row.size(), f);
	}
	return !fclose(f);
}

/* "display [PATH]": the display as text, or a graphic one's size and hash (its picture written at PATH where given) */
static char *display_request(scmachine_t *mc, const char *path)
{
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	sctext_t t = { 0 };
	pthread_mutex_lock(&mc->lock);
	const scemu_display_kind_t kind = scemu_display_kind(mc->m);
	if (kind == SCEMU_DISPLAY_GRAPHIC)
	{
		if (!mc->display_frame)
			mc->display_frame = (uint8_t *)malloc(SCEMU_BITMAP_PIXELS);
		uint8_t *frame = mc->display_frame;
		if (!frame)
		{
			pthread_mutex_unlock(&mc->lock);
			return sctext_answer("out of memory");
		}
		int width = 0, height = 0;
		scemu_bitmap(mc->m, frame);
		scemu_bitmap_size(mc->m, &width, &height);
		uint32_t hash = 2166136261u;
		for (int i = 0; i < width * height; i++)
			hash = (hash ^ frame[i]) * 16777619u;
		sctext_put(&t, "{\"kind\":\"graphic\",\"width\":%d,\"height\":%d,\"generation\":%u,\"hash\":\"%08x\"", width, height,
		           (unsigned)scemu_bitmap_generation(mc->m), (unsigned)hash);
		if (path && path[0])
		{
			sctext_put(&t, ",\"picture\":");
			sctext_str(&t, display_picture(path, frame, width, height) ? path : "");
		}
		sctext_put(&t, "}");
	}
	else if (kind == SCEMU_DISPLAY_NONE)
		sctext_put(&t, "{\"kind\":\"none\"}");
	else
	{
		char l1[41], l2[41];
		scemu_lcd_text(mc->m, l1, l2);
		sctext_put(&t, "{\"kind\":\"%s\",\"lines\":[", kind == SCEMU_DISPLAY_CANVAS ? "canvas" : "character");
		sctext_str(&t, l1);
		sctext_put(&t, ",");
		sctext_str(&t, l2);
		sctext_put(&t, "]}");
	}
	pthread_mutex_unlock(&mc->lock);
	return t.s;
}

char *scmachine_folder_request(const char *request)
{
	char word[24] = "";
	sscanf(request, "%23s", word);
	if (strcmp(word, "folder-show"))
		return NULL;
	const char *path = request + strlen(word);
	path += strspn(path, " ");
	if (!*path)
	{
		sctext_t t = { 0 };
		sctext_put(&t, "{\"can\":true}");
		return t.s;
	}
	char dir[1024];
	const size_t n = strcspn(path, "\n");
	snprintf(dir, sizeof(dir), "%.*s", (int)(n < sizeof(dir) ? n : sizeof(dir) - 1), path);
	struct stat st;
	if (stat(dir, &st) || !S_ISDIR(st.st_mode))
		return sctext_answer("the folder is not there");
	return sctext_answer(scemu_open_folder(dir) ? NULL : "the file browser cannot be started");
}

char *scmachine_request(scmachine_t *mc, const char *request)
{
	char word[16] = "", arg[256] = "", arg2[64] = "";
	sscanf(request, "%15s %255s %63s", word, arg, arg2);
	if (!strcmp(word, "combos"))
		return answer_combos(mc);
	if (!strcmp(word, "listen"))
		return listen_request(mc, request + strspn(request + 6, " ") + 6);
	if (!strcmp(word, "display"))
		return display_request(mc, request_rest(request, 1));
	if (!strcmp(word, "power"))
		return power_request(mc, request, arg);
	if (!strcmp(word, "key") || !strcmp(word, "timeline") || !strcmp(word, "dial") || !strcmp(word, "knob") || !strcmp(word, "lamps")
	    || !strcmp(word, "control"))
		return panel_request(mc, request, word, arg, arg2);
	if (!strcmp(word, "video") || !strcmp(word, "video-hash") || !strcmp(word, "pointer") || !strcmp(word, "mouse") || !strcmp(word, "remote") || !strcmp(word, "remote-dial"))
		return ext_request(mc, request, word);
	if (!strcmp(word, "controller") || !strcmp(word, "unit-setting") || !strcmp(word, "wanted"))
		return wanted_request(mc, request);
	if (!strcmp(word, "floppy"))
		return floppy_request(mc, request_rest(request, 1));
	if (!strcmp(word, "cd"))
		return cd_request(mc, request);
	if (!strcmp(word, "cd-in"))
		return cd_in_answer(mc);
	if (!strcmp(word, "cd-player"))
		return cd_player_request(mc, request);
	if (!strcmp(word, "player-to"))
		return player_to_request(mc, request);
	if (!strcmp(word, "player-to-of"))
	{
		/* "player-to-of MODEL": where a model's player goes unless its profile says ({ to }) */
		if (!scemu_model_info(arg))
			return sctext_answer("no such model");
		sctext_t t = { 0 };
		sctext_put(&t, "{\"to\":");
		sctext_str(&t, scmachine_player_to_default(arg));
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "gain"))
		return gain_request(mc, request);
	if (!strcmp(word, "ext-port"))
		return ext_port_request(mc, request);
	if (!strcmp(word, "option-board"))
	{
		/* why the running machine is without the option its profile asks for, null where it is not */
		sctext_t t = { 0 };
		sctext_put(&t, "{\"without\":");
		if (scmachine_ready(mc) && mc->option_without)
			sctext_str(&t, mc->option_without);
		else
			sctext_put(&t, "null");
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "floppy-in"))
	{
		if (!scmachine_ready(mc))
			return sctext_answer("the machine is not running");
		sctext_t t = { 0 };
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, mc->media_in[SCEMU_DRIVE_FLOPPY(0)]);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "level"))
		return level_request(mc, arg, arg2);
	if (!strcmp(word, "levels"))
		return levels_request(mc);
	if (!strcmp(word, "mode"))
	{
		static const char *const MODES[] = { "null", "\"patch\"", "\"performance\"", "\"rhythm\"", "\"gm\"", "\"multitimbre\"" };
		scemu_mode_t mode = SCEMU_MODE_UNKNOWN;
		int patch = -1, performance = -1, rhythm = -1;
		if (scmachine_ready(mc) && atomic_load(&mc->power) == SCMACHINE_ON)
		{
			pthread_mutex_lock(&mc->lock);
			mode = scemu_mode(mc->m);
			patch = scemu_slot(mc->m, SCEMU_MODE_PATCH);
			performance = scemu_slot(mc->m, SCEMU_MODE_PERFORMANCE);
			rhythm = scemu_slot(mc->m, SCEMU_MODE_RHYTHM);
			pthread_mutex_unlock(&mc->lock);
		}
		sctext_t t = { 0 };
		sctext_put(&t, "{\"mode\":%s", MODES[mode]);
		static const char *const SLOTS[] = { "patch", "performance", "rhythm" };
		const int slots[] = { patch, performance, rhythm };
		for (int k = 0; k < 3; k++)
			if (slots[k] < 0)
				sctext_put(&t, ",\"%s\":null", SLOTS[k]);
			else
				sctext_put(&t, ",\"%s\":%d", SLOTS[k], slots[k]);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "state-save") || !strcmp(word, "state-load"))
		return state_request(mc, request_rest(request, 1), !strcmp(word, "state-save"));
	if (!strcmp(word, "states"))
		return states_list(mc);
	if (!strcmp(word, "state-check") || !strcmp(word, "state-delete") || !strcmp(word, "state-rename"))
		return state_file_request(mc, word, request_rest(request, 1));
	if (!strcmp(word, "floppy-new"))
	{
		char err[1100] = "";
		const char *path = request_rest(request, 2);
		if (!*path)
			return sctext_answer("no path");
		return sctext_answer(scemu_floppy_create(path, (unsigned)strtoul(arg, NULL, 10), err, sizeof(err)) ? NULL : err);
	}
	if (!strcmp(word, "disk-new"))
	{
		char err[1100] = "";
		const char *path = request_rest(request, 2);
		const unsigned long mb = strtoul(arg, NULL, 10);
		if (!*path)
			return sctext_answer("no path");
		return sctext_answer(scemu_disk_create(path, mb > 4096 ? 0 : (unsigned)mb, err, sizeof(err)) ? NULL : err);
	}
	if (!strcmp(word, "progress"))
	{
		static const char *const PHASES[] = { "none", "loading", "ready", "failed" };
		sctext_t t = { 0 };
		if (atomic_load(&mc->phase) == SCMACHINE_READY && atomic_load(&mc->settling))
		{
			pthread_mutex_lock(&mc->lock);
			if (scemu_idle(mc->m) || mc->pos >= SETTLE_SECONDS * (uint64_t)mc->rate)
				atomic_store(&mc->settling, false);
			pthread_mutex_unlock(&mc->lock);
		}
		if (atomic_load(&mc->phase) == SCMACHINE_READY && atomic_load(&mc->settling))
		{
			sctext_put(&t, "{\"state\":\"loading\",\"text\":\"Booting the %s…\"}", scemu_model_title(mc->profile.model));
			return t.s;
		}
		pthread_mutex_lock(&mc->progress_lock);
		sctext_put(&t, "{\"state\":\"%s\",\"text\":", PHASES[atomic_load(&mc->phase)]);
		sctext_str(&t, mc->progress);
		pthread_mutex_unlock(&mc->progress_lock);
		sctext_put(&t, "}");
		return t.s;
	}
	return NULL;
}

char *scmachine_board_contents(const scemu_board_file_t *boards, int count, int socket)
{
	const scemu_board_file_t *b = NULL;
	for (int n = 0; n < count; n++)
		if ((boards[n].kind == SCEMU_SLOT_SRX ? 4 : 0) + boards[n].slot == socket && boards[n].kind != SCEMU_SLOT_PCM)
			b = &boards[n];
	syfs_image *im = b ? syfs_open_path(b->path, NULL, 0) : NULL;
	if (!im)
		return NULL;
	const size_t n = syfs_list(im, SYFS_ROOT, SYFS_REL_ALL, NULL, 0);
	syfs_node *nodes = (syfs_node *)malloc((n ? n : 1) * sizeof(*nodes));
	const size_t got = nodes ? syfs_list(im, SYFS_ROOT, SYFS_REL_ALL, nodes, n) : 0;
	sctext_t t = { 0 };
	int64_t v;
	char text[64];
	sctext_put(&t, "{");
	if (syfs_get_int(im, SYFS_ROOT, SYFS_PROP_NUMBER, &v))
		sctext_put(&t, "\"number\":%lld,", (long long)v);
	if (syfs_get_str(im, SYFS_ROOT, SYFS_PROP_SHORT_NAME, text, sizeof(text)))
	{
		sctext_put(&t, "\"short\":");
		sctext_str(&t, text);
		sctext_put(&t, ",");
	}
	sctext_put(&t, "\"waves\":[");
	bool first = true;
	for (size_t i = 0; i < got && i < n; i++)
	{
		syfs_info e;
		if (syfs_node_info(im, nodes[i], &e) && e.type == SYFS_TYPE_WAVE)
		{
			sctext_put(&t, first ? "" : ",");
			sctext_str(&t, e.name);
			first = false;
		}
	}
	sctext_put(&t, "],\"banks\":[");
	first = true;
	for (size_t i = 0; i < got && i < n; i++)
	{
		syfs_info e;
		if (!syfs_node_info(im, nodes[i], &e) || e.type != SYFS_TYPE_BANK)
			continue;
		syfs_node few[1];
		const size_t k = syfs_list(im, nodes[i], SYFS_REL_CHILDREN, few, 0);
		syfs_node *sounds = (syfs_node *)malloc((k ? k : 1) * sizeof(*sounds));
		const size_t ks = sounds ? syfs_list(im, nodes[i], SYFS_REL_CHILDREN, sounds, k) : 0;
		syfs_info s0 = { 0 };
		if (ks)
			syfs_node_info(im, sounds[0], &s0);
		sctext_put(&t, "%s{\"tag\":", first ? "" : ",");
		first = false;
		sctext_str(&t, syfs_get_str(im, nodes[i], SYFS_PROP_TAG, text, sizeof(text)) ? text : "");
		sctext_put(&t, ",\"name\":");
		sctext_str(&t, e.name);
		sctext_put(&t, ",\"kind\":\"%s\"", s0.type == SYFS_TYPE_RHYTHM_SET ? "rhythm" : "patch");
		if (syfs_get_int(im, nodes[i], SYFS_PROP_BANK_SELECT, &v))
			sctext_put(&t, ",\"select\":%lld", (long long)v);
		sctext_put(&t, ",\"names\":[");
		bool categories = false;
		for (size_t j = 0; j < ks && j < k; j++)
		{
			syfs_info c;
			sctext_put(&t, j ? "," : "");
			sctext_str(&t, syfs_node_info(im, sounds[j], &c) ? c.name : "");
			categories = categories || syfs_get_int(im, sounds[j], SYFS_PROP_CATEGORY, &v);
		}
		sctext_put(&t, "]");
		if (categories)
		{
			sctext_put(&t, ",\"categories\":[");
			for (size_t j = 0; j < ks && j < k; j++)
				sctext_put(&t, "%s%lld", j ? "," : "", syfs_get_int(im, sounds[j], SYFS_PROP_CATEGORY, &v) ? (long long)v : 0LL);
			sctext_put(&t, "]");
		}
		sctext_put(&t, "}");
		free(sounds);
	}
	sctext_put(&t, "]}");
	free(nodes);
	syfs_close(im);
	return t.s;
}
}
