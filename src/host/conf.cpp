/* scgui's settings and profiles; the format is in conf.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif
#include "host/conf.h"
#include "core/replace_file.h"
#include "host/product.h"
#include "host/keys.h"
#include "host/files.h"

namespace scemu::host
{

/* ---------------------------------------------------------------- paths */

/* the home directory: HOME, else on Windows the user's profile */
static const char *home_dir(void)
{
	const char *home = getenv("HOME");
#ifdef _WIN32
	if (!home || !*home)
		home = getenv("USERPROFILE");
#endif
	return home;
}

/* a path that names its own place: from the root, or on Windows from a drive */
static bool absolute(const char *v)
{
	return v[0] == '/' || v[0] == '\\' || (((v[0] | 0x20) >= 'a' && (v[0] | 0x20) <= 'z') && v[1] == ':');
}

static bool config_dir(char *out, size_t size)
{
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = home_dir();
	int n;
#ifdef _WIN32
	const char *appdata = getenv("APPDATA");
	if (!(xdg && *xdg) && appdata && *appdata)
		xdg = appdata;
#endif
	if (xdg && *xdg)
		n = snprintf(out, size, "%s/scemu", xdg);
	else if (home && *home)
		n = snprintf(out, size, "%s/.config/scemu", home);
	else
		return false;
	return n > 0 && (size_t)n < size;
}

bool scgui_settings_path(char *out, size_t size)
{
	char dir[900];
	return config_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/settings.conf", dir) < size;
}

/* the settings as the player kept them while it was called xvgui, moved where they are kept now */
static void take_old_settings(const char *path)
{
	char dir[900], old[1024];
	struct stat st;
	if (stat(path, &st) == 0 || !config_dir(dir, sizeof(dir)) || (size_t)snprintf(old, sizeof(old), "%s/xvgui.conf", dir) >= sizeof(old)
	    || stat(old, &st) != 0)
		return;
	rename(old, path);
}

bool scgui_keys_path(char *out, size_t size)
{
	char dir[900];
	return config_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/keys.conf", dir) < size;
}

bool scgui_keys_save(const char *text)
{
	char path[1024];
	return scgui_keys_path(path, sizeof(path)) && scgui_write_file(path, text, strlen(text));
}

bool scgui_profiles_dir(char *out, size_t size)
{
	char dir[900];
	return config_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/profiles", dir) < size;
}

static bool make_dirs(const char *path);

static bool media_dir(const char *name, char *out, size_t size)
{
	char dir[900];
	return config_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/%s", dir, name) < size && make_dirs(out);
}

bool scgui_roms_dir(char *out, size_t size, bool make)
{
	char dir[900];
	return config_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/roms", dir) < size && (!make || make_dirs(out));
}

bool scgui_cards_dir(char *out, size_t size)
{
	return media_dir("cards", out, size);
}

bool scgui_disks_dir(char *out, size_t size)
{
	return media_dir("disks", out, size);
}

int scgui_sysex_dirs(const scgui_settings_t *s, char out[][1024], int max)
{
	int n = 0;
	for (int i = 0; i < s->sysex_count && n < max; i++)
		scgui_settings_place(s->sysex[i], out[n++], 1024);
	if (!n && max > 0 && media_dir("sysex", out[0], 1024))
		n++;
	return n;
}

bool scgui_profile_file(const char *profile, char *out, size_t size)
{
	const size_t n = strlen(profile);
	if (!n)
		return false;
	if (strchr(profile, '/') || (n > 5 && !strcmp(profile + n - 5, ".conf")))
		return (size_t)snprintf(out, size, "%s", profile) < size;
	char dir[900];
	return scgui_profiles_dir(dir, sizeof(dir)) && (size_t)snprintf(out, size, "%s/%s.conf", dir, profile) < size;
}

bool scgui_profile_name_ok(const char *name)
{
	if (!*name || *name == '.' || strlen(name) >= 100)
		return false;
	for (const char *s = name; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' || *s == '.'))
			return false;
	return true;
}

#ifdef _WIN32
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

/* every directory down to path made */
static bool make_dirs(const char *path)
{
	char p[1024];
	if ((size_t)snprintf(p, sizeof(p), "%s", path) >= sizeof(p))
		return false;
	for (char *s = p + 1; *s; s++)
		if (*s == '/')
		{
			*s = 0;
			if (make_dir(p) && errno != EEXIST)
				return false;
			*s = '/';
		}
	return !make_dir(p) || errno == EEXIST;
}

static void dir_of(const char *path, char *out, size_t size)
{
	snprintf(out, size, "%s", path);
	char *slash = strrchr(out, '/');
	if (slash && slash != out)
		*slash = 0;
	else if (slash)
		out[1] = 0;
	else
		snprintf(out, size, ".");
}

bool scgui_write_file(const char *path, const void *data, size_t size)
{
	char tmp[1100], dir[1024];
	dir_of(path, dir, sizeof(dir));
	make_dirs(dir);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return false;
	const bool ok = fwrite(data, 1, size, f) == size;
	if (fclose(f) || !ok || !core::replace_file(tmp, path))
	{
		remove(tmp);
		return false;
	}
	return true;
}

void scgui_path_tidy(char *path)
{
#ifdef _WIN32
	for (char *s = path; *s; s++)
		if (*s == '\\')
			*s = '/';
	char *const keep = path + 1;  /* a network share's leading pair */
#else
	char *const keep = path;
#endif
	char *to = path;
	for (const char *from = path; *from; from++)
		if (!(*from == '/' && to > keep && to[-1] == '/'))
			*to++ = *from;
	while (to > path + 1 && to[-1] == '/' && to[-2] != ':')
		to--;
	*to = 0;
}

/* a path: "~/" in the home directory, a relative one in dir */
static bool place(const char *dir, const char *value, char *out, size_t size)
{
	const char *home = home_dir();
	int n;
	if (!*value)
		n = snprintf(out, size, "%s", "");
	else if (value[0] == '~' && (value[1] == '/' || value[1] == '\\' || !value[1]) && home && *home)
		n = snprintf(out, size, "%s%s", home, value + 1);
	else if (absolute(value))
		n = snprintf(out, size, "%s", value);
	else
		n = snprintf(out, size, "%s/%s", dir, value);
	if (n >= 0 && (size_t)n < size)
		scgui_path_tidy(out);
	return n >= 0 && (size_t)n < size;
}

void scgui_profile_place(const scgui_profile_t *p, const char *value, char *out, size_t size)
{
	char dir[1024];
	dir_of(p->path, dir, sizeof(dir));
	if (!place(dir, value, out, size) && size)
		*out = 0;
}

int scgui_profile_media(const scgui_profile_t *p, scemu_medium_file_t *out)
{
	int count = 0;
	for (int id = 0; id < SCGUI_SCSI_IDS; id++)
	{
		char spec[1100];
		snprintf(spec, sizeof(spec), "%d=%s", id, p->scsi[id]);
		if (!p->scsi[id][0] || !scemu_medium_parse(spec, &out[count]))
			continue;
		if (out[count].path)
			out[count].path = p->scsi[id] + (out[count].path - (spec + 2));
		count++;
	}
	if (p->floppy[0])
	{
		scemu_medium_file_t lit = { SCEMU_DRIVE_FLOPPY(0), SCEMU_MEDIUM_FLOPPY, p->floppy };
		out[count++] = lit;
	}
	return count;
}

void scgui_settings_place(const char *value, char *out, size_t size)
{
	char path[1024];
	if (!scgui_settings_path(path, sizeof(path)))
		path[0] = 0;
	char dir[1024];
	dir_of(path, dir, sizeof(dir));
	if (!place(dir, value, out, size) && size)
		*out = 0;
}

void scgui_settings_roms(const scgui_settings_t *s, char *out, size_t size)
{
	if (s->roms[0])
		scgui_settings_place(s->roms, out, size);
	else if (!scgui_roms_dir(out, size, true))
		scgui_settings_place("~/.mame/roms", out, size);
}

/* a model's place in scemu_models' list, -1 for a name the library does not know */
/* a role of a model's set */
static bool role_known(const char *model, const char *role)
{
	scemu_rom_role_t roles[SCGUI_ROLES];
	const int n = scemu_rom_roles(model, roles, SCGUI_ROLES);
	for (int i = 0; i < n; i++)
		if (!strcmp(roles[i].role, role))
			return true;
	return false;
}

/* a file of a set put in a list: the one for the same model and role replaced, an empty path taking it out */
static bool put_file(scgui_rom_file_t *list, int *count, int max, const char *model, const char *role, const char *path)
{
	int at = 0;
	while (at < *count && (strcmp(list[at].model, model) || strcmp(list[at].role, role)))
		at++;
	if (!path[0])
	{
		if (at < *count)
			memmove(list + at, list + at + 1, (size_t)(--*count - at) * sizeof(*list));
		return true;
	}
	if (at == *count)
	{
		if (*count == max)
			return false;
		(*count)++;
	}
	snprintf(list[at].model, sizeof(list[at].model), "%s", model);
	snprintf(list[at].role, sizeof(list[at].role), "%s", role);
	snprintf(list[at].path, sizeof(list[at].path), "%s", path);
	return true;
}

static int model_place(const char *model)
{
	size_t count;
	const scemu_model_info_t *models = scemu_models(&count);
	const scemu_model_info_t *info = scemu_model_info(model);
	const int n = info ? (int)(info - models) : -1;
	return n < SCGUI_MODELS ? n : -1;
}

void scgui_settings_romdir(const scgui_settings_t *s, const char *model, char *out, size_t size)
{
	char roms[1024];
	const int place = model_place(model);
	if (place >= 0 && s->rom[place][0])
		scgui_settings_place(s->rom[place], out, size);
	else
	{
		scgui_settings_roms(s, roms, sizeof(roms));
		snprintf(out, size, "%.1000s/%s", roms, model);
	}
}

void scgui_settings_board_dir(const scgui_settings_t *s, char *out, size_t size)
{
	if (s->boards[0])
		scgui_settings_place(s->boards, out, size);
	else
		scgui_settings_roms(s, out, size);
}

int scgui_rom_paths(const scgui_settings_t *s, const scgui_profile_t *p, const char *model, scemu_rom_path_t *paths,
                    scgui_rom_file_t *out, int max)
{
	int n = 0;
	for (int f = 0; f < s->file_count && n < max; f++)
		if (!strcmp(s->file[f].model, model))
		{
			out[n] = s->file[f];
			scgui_settings_place(s->file[f].path, out[n].path, sizeof(out[n].path));
			n++;
		}
	for (int f = 0; p && f < p->file_count; f++)
	{
		int at = 0;
		while (at < n && strcmp(out[at].role, p->file[f].role))
			at++;
		if (at == n && n == max)
			continue;
		out[at] = p->file[f];
		scgui_profile_place(p, p->file[f].path, out[at].path, sizeof(out[at].path));
		n += at == n;
	}
	for (int f = 0; f < n; f++)
	{
		scemu_rom_path_t lit = { out[f].role, out[f].path };
		paths[f] = lit;
	}
	return n;
}

void scgui_profile_romdir(const scgui_profile_t *p, const scgui_settings_t *s, char *out, size_t size)
{
	char roms[1024];
	if (p->rom[0])
		scgui_profile_place(p, p->rom, out, size);
	else if (p->roms[0])
	{
		scgui_profile_place(p, p->roms, roms, sizeof(roms));
		snprintf(out, size, "%.1000s/%s", roms, p->model);
	}
	else if (s)
		scgui_settings_romdir(s, p->model, out, size);
	else if (size)
		*out = 0;
}

void scgui_profile_nvram(const scgui_profile_t *p, char *out, size_t size)
{
	char own[200];
	snprintf(own, sizeof(own), "%s.nvram", p->name);
	scgui_profile_place(p, p->nvram[0] ? p->nvram : own, out, size);
}

void scgui_profile_board_dir(const scgui_profile_t *p, const scgui_settings_t *s, char *out, size_t size)
{
	if (p->boards[0])
		scgui_profile_place(p, p->boards, out, size);
	else if (p->roms[0])
		scgui_profile_place(p, p->roms, out, size);
	else if (s)
		scgui_settings_board_dir(s, out, size);
	else
	{
		char rom[1024];
		scgui_profile_romdir(p, s, rom, sizeof(rom));
		dir_of(rom, out, size);
	}
}

/* ---------------------------------------------------------------- the text */

static void complain(char *err, size_t size, const char *format, ...)
{
	const size_t used = strlen(err);
	if (used + 1 >= size)
		return;
	va_list args;
	va_start(args, format);
	vsnprintf(err + used, size - used, format, args);
	va_end(args);
}

/* one line's value: quoted with escapes, or a bare word; false when it is neither */
static bool value_of(const char *p, char *out, size_t size)
{
	size_t n = 0;
	if (*p == '"')
	{
		for (p++; *p && *p != '"'; p++)
		{
			char ch = *p;
			if (ch == '\\' && p[1])
			{
				ch = *++p;
				ch = ch == 'n' ? '\n' : ch == 't' ? '\t' : ch == 'r' ? '\r' : ch;
			}
			if (n + 1 < size)
				out[n++] = ch;
		}
		if (*p != '"')
			return false;
		p++;
	}
	else
		for (; *p && *p != ' ' && *p != '\t' && *p != '#' && *p != '"' && *p != '='; p++)
			if (n + 1 < size)
				out[n++] = *p;
	out[n] = 0;
	while (*p == ' ' || *p == '\t')
		p++;
	return n + 1 < size && (!*p || *p == '#');
}

static bool boolean(const char *value, bool *out)
{
	static const char *const yes[] = { "yes", "true", "on" }, *const no[] = { "no", "false", "off" };
	char lower[8];
	size_t i = 0;
	for (; value[i] && i + 1 < sizeof(lower); i++)
		lower[i] = (char)(value[i] >= 'A' && value[i] <= 'Z' ? value[i] + 32 : value[i]);
	lower[i] = 0;
	for (int n = 0; n < 3; n++)
		if (!strcmp(lower, yes[n]) || !strcmp(lower, no[n]))
		{
			*out = !strcmp(lower, yes[n]);
			return true;
		}
	return false;
}

static bool fits(char *field, size_t size, const char *value, char *why, size_t why_size)
{
	if ((size_t)snprintf(field, size, "%s", value) < size)
		return true;
	snprintf(why, why_size, "too long");
	return false;
}

/* a folder's path, kept with no doubled or trailing slash */
static bool folder(char *field, size_t size, const char *value, char *why, size_t why_size)
{
	if (!fits(field, size, value, why, why_size))
		return false;
	scgui_path_tidy(field);
	return true;
}

typedef bool (*take_t)(void *target, const char *key, const char *value, char *why, size_t why_size);

/* every `key = value` of a text to take() */
static void read_text(const char *name, const char *text, take_t take, void *target, char *err, size_t err_size)
{
	int number = 0;
	for (const char *at = text; *at;)
	{
		const char *end = strchr(at, '\n');
		const size_t len = end ? (size_t)(end - at) : strlen(at);
		char line[4096];
		snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) ? len : sizeof(line) - 1), at);
		at += len + (end ? 1 : 0);
		number++;
		line[strcspn(line, "\r")] = 0;
		char *p = line;
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p || *p == '#')
			continue;
		char key[64];
		size_t n = 0;
		while ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')
			if (n + 1 < sizeof(key))
				key[n++] = *p++;
			else
				p++;
		key[n] = 0;
		while (*p == ' ' || *p == '\t')
			p++;
		char value[2048], why[160];
		if (!n || *p != '=')
		{
			complain(err, err_size, "%s:%d: not key = value\n", name, number);
			continue;
		}
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		if (!value_of(p, value, sizeof(value)))
			complain(err, err_size, "%s:%d: %s: not one value\n", name, number, key);
		else if (!take(target, key, value, why, sizeof(why)))
			complain(err, err_size, "%s:%d: %s: %s\n", name, number, key, why);
	}
}

/* a file's text, malloc'd; NULL with *missing when there is none */
static char *read_file(const char *path, bool *missing, char *err, size_t err_size)
{
	size_t size;
	char *text = (char *)scemu_file_load(path, &size);
	*missing = !text && errno == ENOENT;
	if (!text && !*missing)
		complain(err, err_size, "%s: %s\n", path, strerror(errno));
	return text;
}

/* a value quoted as the reader takes it */
static size_t quoted(char *out, size_t size, const char *key, const char *value)
{
	size_t n = (size_t)snprintf(out, size, "%s = \"", key);
	for (const char *s = value; *s && n + 3 < size; s++)
	{
		if (*s == '"' || *s == '\\')
			out[n++] = '\\';
		out[n++] = *s == '\n' ? 'n' : *s;
	}
	n += (size_t)snprintf(out + (n < size ? n : size), n < size ? size - n : 0, "\"\n");
	return n;
}

/* ---------------------------------------------------------------- the settings */

static bool take_settings(void *target, const char *key, const char *value, char *why, size_t why_size)
{
	scgui_settings_t *s = (scgui_settings_t *)target;
	if (!strcmp(key, PRODUCT_PROFILE_KEY))
		return fits(s->profile, sizeof(s->profile), value, why, why_size);
	if (!strcmp(key, "midi_in_a"))
		return fits(s->midi_in_a, sizeof(s->midi_in_a), value, why, why_size);
	if (!strcmp(key, "midi_in_b"))
		return fits(s->midi_in_b, sizeof(s->midi_in_b), value, why, why_size);
	if (!strcmp(key, "midi_in_c"))
		return fits(s->midi_in_c, sizeof(s->midi_in_c), value, why, why_size);
	if (!strcmp(key, "midi_in_d"))
		return fits(s->midi_in_d, sizeof(s->midi_in_d), value, why, why_size);
	if (!strcmp(key, "song_out_c"))
		return fits(s->song_out_c, sizeof(s->song_out_c), value, why, why_size);
	if (!strcmp(key, "song_out_d"))
		return fits(s->song_out_d, sizeof(s->song_out_d), value, why, why_size);
	if (!strcmp(key, "midi_out"))
		return fits(s->midi_out, sizeof(s->midi_out), value, why, why_size);
	if (!strcmp(key, "song_out_a"))
		return fits(s->song_out_a, sizeof(s->song_out_a), value, why, why_size);
	if (!strcmp(key, "song_out_b"))
		return fits(s->song_out_b, sizeof(s->song_out_b), value, why, why_size);
	if (!strcmp(key, "sb55_interval"))
	{
		char *end;
		const long n = strtol(value, &end, 10);
		if (!*value || *end || n < 0 || n > 99)
			return snprintf(why, why_size, "the interval is 0 to 99 seconds"), false;
		s->sb55_interval = (int)n;
		return true;
	}
	if (!strcmp(key, "song_loops"))
	{
		char *end;
		const long n = strtol(value, &end, 10);
		if (!*value || *end || n < 1 || n > SCGUI_SONG_LOOPS_MAX)
			return snprintf(why, why_size, "a loop is played 1 to %d times", SCGUI_SONG_LOOPS_MAX), false;
		s->song_loops = (int)n;
		return true;
	}
	if (!strcmp(key, "sb55_auto_play") || !strcmp(key, "sb55_auto_rewind"))
	{
		if (strcmp(value, "yes") && strcmp(value, "no"))
			return snprintf(why, why_size, "yes or no"), false;
		*(!strcmp(key, "sb55_auto_play") ? &s->sb55_auto_play : &s->sb55_auto_rewind) = !strcmp(value, "yes");
		return true;
	}
	if (!strcmp(key, "audio_device"))
	{
		char *end;
		const long n = strtol(value, &end, 10);
		if (!*value || *end || n < -1 || n > 9999)
			return snprintf(why, why_size, "not a device number"), false;
		s->audio_device = (int)n;
		return true;
	}
	if (!strcmp(key, "audio_buffer"))
	{
		char *end;
		const long n = strtol(value, &end, 10);
		if (!*value || *end || n < SCGUI_BUFFER_MIN || n > SCGUI_BUFFER_MAX)
			return snprintf(why, why_size, "milliseconds, %d to %d", SCGUI_BUFFER_MIN, SCGUI_BUFFER_MAX), false;
		s->audio_buffer = (int)n;
		return true;
	}
	if (!strcmp(key, "volume"))
		return true;                  /* the knob the settings held before each profile had its own */
	if (!strcmp(key, "panel"))
	{
		if (strcmp(value, "full") && strcmp(value, "sb55") && strcmp(value, "compact") && strcmp(value, "crt") && strcmp(value, "none"))
			return snprintf(why, why_size, "a panel is full, sb55, compact, crt or none"), false;
		snprintf(s->panel, sizeof(s->panel), "%s", value);
		return true;
	}
	if (!strcmp(key, "editor"))
	{
		if (strcmp(value, "yes") && strcmp(value, "no"))
			return snprintf(why, why_size, "the editor is shown (yes) or not (no)"), false;
		s->editor = !strcmp(value, "yes");
		return true;
	}
	if (!strcmp(key, "size"))
	{
		int w, h;
		char tail;
		if (sscanf(value, "%dx%d%c", &w, &h, &tail) != 2 || w < 320 || h < 200 || w > 16384 || h > 16384)
			return snprintf(why, why_size, "a size is WIDTHxHEIGHT"), false;
		s->width = w;
		s->height = h;
		return true;
	}
	if (!strcmp(key, "roms"))
		return folder(s->roms, sizeof(s->roms), value, why, why_size);
	if (!strcmp(key, "boards"))
		return folder(s->boards, sizeof(s->boards), value, why, why_size);
	if (!strcmp(key, "mame_samples"))
		return folder(s->mame_samples, sizeof(s->mame_samples), value, why, why_size);
	if (!strcmp(key, "rom_found"))
	{
		/* a line of it each; one too long leaves the set unremembered */
		const size_t at = strlen(s->rom_found);
		if (at + strlen(value) + 2 <= sizeof(s->rom_found) && !strchr(value, '\n'))
			snprintf(s->rom_found + at, sizeof(s->rom_found) - at, "%s\n", value);
		return true;
	}
	if (!strcmp(key, "samples"))
	{
		if (s->sample_count >= SCGUI_SAMPLE_DIRS)
			return snprintf(why, why_size, "no room for more than %d", SCGUI_SAMPLE_DIRS), false;
		if (!*value || !folder(s->samples[s->sample_count], sizeof(s->samples[0]), value, why, why_size))
			return *value ? false : (snprintf(why, why_size, "a folder"), false);
		for (int n = 0; n < s->sample_count; n++)
			if (!strcmp(s->samples[n], s->samples[s->sample_count]))
				return true;
		s->sample_count++;
		return true;
	}
	if (!strcmp(key, "sysex"))
	{
		if (s->sysex_count >= SCGUI_SYSEX_DIRS)
			return snprintf(why, why_size, "no room for more than %d", SCGUI_SYSEX_DIRS), false;
		if (!*value || !folder(s->sysex[s->sysex_count], sizeof(s->sysex[0]), value, why, why_size))
			return *value ? false : (snprintf(why, why_size, "a folder"), false);
		for (int n = 0; n < s->sysex_count; n++)
			if (!strcmp(s->sysex[n], s->sysex[s->sysex_count]))
				return true;
		s->sysex_count++;
		return true;
	}
	if (!strncmp(key, "file_", 5))
	{
		char model[16] = "";
		const char *role = strchr(key + 5, '_');
		if (role)
			snprintf(model, sizeof(model), "%.*s", (int)(role - (key + 5)), key + 5);
		if (!role || model_place(model) < 0)
			return snprintf(why, why_size, "file_MODEL_ROLE, a model's file (file_sc88_program)"), false;
		if (!role_known(model, role + 1))
			return snprintf(why, why_size, "the %s's set has no file %s", model, role + 1), false;
		if (strlen(value) >= sizeof(s->file[0].path))
			return snprintf(why, why_size, "too long"), false;
		if (!put_file(s->file, &s->file_count, SCGUI_FILES, model, role + 1, value))
			return snprintf(why, why_size, "no room for more files"), false;
		return true;
	}
	if (!strncmp(key, "rom_", 4))
	{
		const int place = model_place(key + 4);
		if (place < 0)
			return snprintf(why, why_size, "no model %s", key + 4), false;
		return fits(s->rom[place], sizeof(s->rom[place]), value, why, why_size);
	}
	if (!strcmp(key, "model") || !strcmp(key, "rom") || !strcmp(key, "board") || !strcmp(key, "nvram")
	    || !strcmp(key, "reset") || !strcmp(key, "map") || !strcmp(key, "active_sensing") || !strcmp(key, "usb")
	    || !strcmp(key, "analog") || !strcmp(key, "analog_variant"))
		return snprintf(why, why_size, "a profile's key: the machine is in a profile (scemu/profiles/NAME.conf)"), false;
	return snprintf(why, why_size, "no such key"), false;
}

bool scgui_settings_load(scgui_settings_t *s, char *err, size_t err_size)
{
	memset(s, 0, sizeof(*s));
	s->audio_device = -1;
	s->audio_buffer = SCGUI_BUFFER_DEFAULT;
	s->width = 1600;
	s->height = 1000;
	snprintf(s->panel, sizeof(s->panel), "full");
	s->editor = true;
	s->song_loops = SCGUI_SONG_LOOPS_DEFAULT;
	if (err_size)
		*err = 0;
	char path[1024];
	if (!scgui_settings_path(path, sizeof(path)))
		return true;
	take_old_settings(path);
	bool missing;
	char *text = read_file(path, &missing, err, err_size);
	if (!text)
		return missing;
	read_text(path, text, take_settings, s, err, err_size);
	free(text);
	return true;
}

void scgui_settings_take(scgui_settings_t *s, const char *text, char *err, size_t err_size)
{
	if (err_size)
		*err = 0;
	read_text("settings", text, take_settings, s, err, err_size);
}

void scgui_settings_text(const scgui_settings_t *s, char *text, size_t size)
{
	size_t n = (size_t)snprintf(text, size, "# scgui's settings, written by scgui; the machines are in profiles/\n");
	if (s->profile[0])
		n += quoted(text + n, size - n, PRODUCT_PROFILE_KEY, s->profile);
	n += (size_t)snprintf(text + n, size - n, "audio_device = %d\naudio_buffer = %d\nsize = %dx%d\npanel = %s\neditor = %s\n",
	                        s->audio_device, s->audio_buffer, s->width, s->height, s->panel, s->editor ? "yes" : "no");
	if (s->midi_in_a[0])
		n += quoted(text + n, size - n, "midi_in_a", s->midi_in_a);
	if (s->midi_in_b[0])
		n += quoted(text + n, size - n, "midi_in_b", s->midi_in_b);
	if (s->midi_in_c[0])
		n += quoted(text + n, size - n, "midi_in_c", s->midi_in_c);
	if (s->midi_in_d[0])
		n += quoted(text + n, size - n, "midi_in_d", s->midi_in_d);
	if (s->midi_out[0])
		n += quoted(text + n, size - n, "midi_out", s->midi_out);
	if (s->song_out_a[0] && n < size)
		n += quoted(text + n, size - n, "song_out_a", s->song_out_a);
	if (s->song_out_b[0] && n < size)
		n += quoted(text + n, size - n, "song_out_b", s->song_out_b);
	if (s->song_out_c[0] && n < size)
		n += quoted(text + n, size - n, "song_out_c", s->song_out_c);
	if (s->song_out_d[0] && n < size)
		n += quoted(text + n, size - n, "song_out_d", s->song_out_d);
	if (n < size)
		n += (size_t)snprintf(text + n, size - n, "sb55_interval = %d\nsb55_auto_play = %s\nsb55_auto_rewind = %s\n",
		                      s->sb55_interval, s->sb55_auto_play ? "yes" : "no", s->sb55_auto_rewind ? "yes" : "no");
	if (s->song_loops != SCGUI_SONG_LOOPS_DEFAULT && n < size)
		n += (size_t)snprintf(text + n, size - n, "song_loops = %d\n", s->song_loops);
	if (s->roms[0] && n < size)
		n += quoted(text + n, size - n, "roms", s->roms);
	size_t count;
	const scemu_model_info_t *models = scemu_models(&count);
	for (size_t m = 0; m < count && m < SCGUI_MODELS && n < size; m++)
		if (s->rom[m][0])
		{
			char key[40];
			snprintf(key, sizeof(key), "rom_%s", models[m].name);
			n += quoted(text + n, size - n, key, s->rom[m]);
		}
	if (s->boards[0] && n < size)
		n += quoted(text + n, size - n, "boards", s->boards);
	for (int f = 0; f < s->file_count && n < size; f++)
	{
		char key[48];
		snprintf(key, sizeof(key), "file_%s_%s", s->file[f].model, s->file[f].role);
		n += quoted(text + n, size - n, key, s->file[f].path);
	}
	for (int f = 0; f < s->sample_count && n < size; f++)
		n += quoted(text + n, size - n, "samples", s->samples[f]);
	for (int f = 0; f < s->sysex_count && n < size; f++)
		n += quoted(text + n, size - n, "sysex", s->sysex[f]);
	if (s->mame_samples[0] && n < size)
		n += quoted(text + n, size - n, "mame_samples", s->mame_samples);
	for (const char *at = s->rom_found; *at && n < size;)
	{
		char line[2048];
		const size_t len = strcspn(at, "\n");
		snprintf(line, sizeof(line), "%.*s", (int)len, at);
		n += quoted(text + n, size - n, "rom_found", line);
		at += len + (at[len] == '\n');
	}
}

bool scgui_settings_save(const scgui_settings_t *s)
{
	enum { SIZE = 65536 };
	char path[1024];
	if (!scgui_settings_path(path, sizeof(path)))
		return false;
	char *text = (char *)malloc(SIZE);
	if (!text)
		return false;
	scgui_settings_text(s, text, SIZE);
	const size_t n = strlen(text);
	const bool ok = n + 1 < SIZE && scgui_write_file(path, text, n);
	free(text);
	return ok;
}

/* ---------------------------------------------------------------- the profiles */

/* a route's key in a profile, output_KEY or input_KEY with _device after it for the device's: its entry, made */
static scgui_route_t *route_entry(scgui_profile_t *p, bool input, const char *key, size_t len)
{
	if (!len || len >= sizeof(p->route[0].key))
		return NULL;
	for (int r = 0; r < p->route_count; r++)
		if (p->route[r].input == input && strlen(p->route[r].key) == len && !strncmp(p->route[r].key, key, len))
			return &p->route[r];
	if (p->route_count == SCGUI_ROUTES)
		return NULL;
	scgui_route_t *r = &p->route[p->route_count++];
	memset(r, 0, sizeof(*r));
	r->input = input;
	memcpy(r->key, key, len);
	return r;
}

/* channels as the file has them: "3-4" (or "3", an input's one channel), first from 1; the first from 0, or -1 */
static int channel_named(const char *value)
{
	char *end;
	const long first = strtol(value, &end, 10);
	if (end == value || first < 1 || first > 64)
		return -1;
	if (*end == '-')
	{
		const char *second = end + 1;
		if (strtol(second, &end, 10) != first + 1)
			return -1;
	}
	return *end ? -1 : (int)first - 1;
}

static bool take_route(scgui_profile_t *p, const char *key, const char *value, char *why, size_t why_size)
{
	const bool input = !strncmp(key, "input_", 6);
	const char *name = key + (input ? 6 : 7);
	size_t len = strlen(name);
	const bool device = len > 7 && !strcmp(name + len - 7, "_device");
	const bool gain = len > 5 && !strcmp(name + len - 5, "_gain");
	if (device)
		len -= 7;
	if (gain)
		len -= 5;
	scgui_route_t *r = route_entry(p, input, name, len);
	if (!r)
		return snprintf(why, why_size, "no room for more audio pairs"), false;
	if (gain)
	{
		char *end;
		const long v = strtol(value, &end, 10);
		if (!value[0] || *end || v < 0 || v > 127)
			return snprintf(why, why_size, "0 to 127"), false;
		r->has_gain = true;
		r->gain = (int)v;
		return true;
	}
	if (device)
	{
		r->has_device = true;
		return fits(r->device, sizeof(r->device), value, why, why_size);
	}
	if (!strcmp(value, "off"))
	{
		r->has_channel = r->off = true;
		return true;
	}
	const int ch = channel_named(value);
	if (ch < 0)
		return snprintf(why, why_size, "off, or the pair's channels (1-2, 3-4 ...)"), false;
	r->has_channel = true;
	r->off = false;
	r->channel = ch;
	return true;
}

/* whether the model has a pair by that key, which way */
static const scemu_pair_t *pair_of(const char *model, bool input, const char *key, int *index)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	const int count = !info ? 0 : input ? info->input_count : info->output_count;
	for (int n = 0; n < count; n++)
	{
		const scemu_pair_t *pair = input ? &info->inputs[n] : &info->outputs[n];
		if (!strcmp(pair->key, key))
		{
			if (index)
				*index = n;
			return pair;
		}
	}
	return NULL;
}

int scgui_profile_routes(const scgui_profile_t *p, bool input, scgui_route_t *out, int max)
{
	const scemu_model_info_t *info = scemu_model_info(p->model);
	int count = !info ? 0 : input ? info->input_count : info->output_count;
	if (count > max)
		count = max;
	for (int n = 0; n < count; n++)
	{
		const scemu_pair_t *pair = input ? &info->inputs[n] : &info->outputs[n];
		scgui_route_t *r = &out[n];
		memset(r, 0, sizeof(*r));
		r->input = input;
		snprintf(r->key, sizeof(r->key), "%s", pair->key);
		r->off = input || !pair->mixed;
		r->gain = SCGUI_GAIN_UNITY;
		for (int e = 0; e < p->route_count; e++)
		{
			const scgui_route_t *k = &p->route[e];
			if (k->input != input || strcmp(k->key, pair->key))
				continue;
			if (k->has_channel)
			{
				r->off = k->off;
				r->channel = k->channel;
			}
			else if (k->has_device)
				r->off = false;
			if (k->has_device)
				snprintf(r->device, sizeof(r->device), "%s", k->device);
			if (k->has_gain)
				r->gain = k->gain;
		}
		r->has_channel = r->has_device = r->has_gain = true;
	}
	return count;
}

bool scgui_profile_set_route(scgui_profile_t *p, const scgui_route_t *route)
{
	if (!pair_of(p->model, route->input, route->key, NULL))
		return false;
	scgui_route_t *r = route_entry(p, route->input, route->key, strlen(route->key));
	if (!r)
		return false;
	const bool had = r->has_gain;
	const int gain = r->gain;
	*r = *route;
	r->has_channel = r->has_device = true;
	if (!route->has_gain)
	{
		r->has_gain = had;
		r->gain = gain;
	}
	if (r->off)
		r->channel = 0;
	return true;
}

bool scgui_profile_set_gain(scgui_profile_t *p, bool input, const char *key, int gain)
{
	if (!pair_of(p->model, input, key, NULL))
		return false;
	scgui_route_t *r = route_entry(p, input, key, strlen(key));
	if (!r)
		return false;
	r->has_gain = true;
	r->gain = gain < 0 ? 0 : gain > 127 ? 127 : gain;
	return true;
}

static bool take_profile(void *target, const char *key, const char *value, char *why, size_t why_size)
{
	scgui_profile_t *p = (scgui_profile_t *)target;
	if (!strcmp(key, "model"))
	{
		const scemu_model_info_t *info = scemu_model_info(value);
		if (!info)
			return snprintf(why, why_size, "no model %s (jv880, jv1080, xv3080, xv5080 ...)", value), false;
		snprintf(p->model, sizeof(p->model), "%s", info->name);
		p->has_model = true;
		p->foreign = !product_offers(info);
		return true;
	}
	if (!strcmp(key, "rom"))
		return fits(p->rom, sizeof(p->rom), value, why, why_size);
	if (!strncmp(key, "file_", 5))
	{
		/* the model may come after the files: the role is checked once the profile is read */
		if (strlen(value) >= sizeof(p->file[0].path))
			return snprintf(why, why_size, "too long"), false;
		if (!put_file(p->file, &p->file_count, SCGUI_ROLES, "", key + 5, value))
			return snprintf(why, why_size, "no room for more files"), false;
		return true;
	}
	if (!strcmp(key, "roms"))
		return fits(p->roms, sizeof(p->roms), value, why, why_size);
	if (!strcmp(key, "boards"))
		return fits(p->boards, sizeof(p->boards), value, why, why_size);
	if (!strcmp(key, "pcm_card"))
		return fits(p->pcm_card, sizeof(p->pcm_card), value, why, why_size);
	if (!strcmp(key, "data_card"))
		return fits(p->data_card, sizeof(p->data_card), value, why, why_size);
	if (!strcmp(key, "nvram"))
		return fits(p->nvram, sizeof(p->nvram), value, why, why_size);
	if (!strcmp(key, "board"))
	{
		scemu_board_file_t board;
		if (!scemu_board_parse(value, &board))
			return snprintf(why, why_size, "a board is KIND:SLOT=FILE (srjv80:A..D, srx:E..H; the JV-2080's srjv80:A..H)"), false;
		const int index = (board.kind == SCEMU_SLOT_SRX ? SCEMU_SRJV80_SLOTS : 0) + board.slot;
		return fits(p->board[index], sizeof(p->board[index]), board.path, why, why_size);
	}
	if (!strcmp(key, "simm_a") || !strcmp(key, "simm_b") || !strcmp(key, "simm_c"))
	{
		char *end;
		const unsigned long mb = strtoul(value, &end, 10);
		if (*end || end == value || mb > 64 || (mb & 1))
			return snprintf(why, why_size, "0 to 64 MB in steps of 2, as the model's sockets take"), false;
		p->simm[key[5] - 'a'] = (unsigned)mb;
		return true;
	}
	if (!strncmp(key, "scsi", 4) && key[4] >= '0' && key[4] < '0' + SCGUI_SCSI_IDS && !key[5])
	{
		char spec[1100];
		scemu_medium_file_t unit;
		snprintf(spec, sizeof(spec), "%c=%s", key[4], value);
		if (*value && strcasecmp(value, "hd") && strcasecmp(value, "hd:") && !scemu_medium_parse(spec, &unit))
			return snprintf(why, why_size, "cd:IMAGE, hd:IMAGE, mo:IMAGE, syquest:IMAGE, an image (.iso a CD-ROM), cd, mo or syquest"), false;
		return fits(p->scsi[key[4] - '0'], sizeof(p->scsi[0]), value, why, why_size);
	}
	if (!strcmp(key, "floppy"))
		return fits(p->floppy, sizeof(p->floppy), value, why, why_size);
	if (!strcmp(key, "system_disk"))
		return fits(p->system_disk, sizeof(p->system_disk), value, why, why_size);
	if (!strcmp(key, "cd_player"))
		return fits(p->cd_player, sizeof(p->cd_player), value, why, why_size);
	if (!strcmp(key, "player_to"))
	{
		if (!value[0] || strspn(value, "abcdefghijklmnopqrstuvwxyz0123456789") != strlen(value))
			return snprintf(why, why_size, "card or an input pair's key"), false;
		return fits(p->player_to, sizeof(p->player_to), value, why, why_size);
	}
	if (!strcmp(key, "cd_gain"))
	{
		char *end;
		const long v = strtol(value, &end, 10);
		if (!value[0] || *end || v < 0 || v > 127)
			return snprintf(why, why_size, "0 to 127"), false;
		p->cd_gain = (int)v;
		return true;
	}
	if (!strcmp(key, "drive_sounds"))
		return boolean(value, &p->drive_sounds) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "option_board"))
		return (p->has_option_board = boolean(value, &p->option_board)) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "ext_port"))
	{
		if (*value && scemu_ext_port_named(value) < 0)
			return snprintf(why, why_size, "none, mouse, rc100 or rc100+mouse"), false;
		return fits(p->ext_port, sizeof(p->ext_port), value, why, why_size);
	}
	if (!strcmp(key, "cd_speed"))
	{
		char *end;
		const unsigned long speed = strtoul(value, &end, 10);
		if (*end || speed < 1 || speed > 64)
			return snprintf(why, why_size, "1 to 64"), false;
		p->cd_speed = (unsigned)speed;
		return true;
	}
	if (!strcmp(key, "reset"))
	{
		static const char *const words[] = { "none", "gm", "gs", "gm2", "xg", "sc88-single", "sc88-double", "sd-native" };
		for (size_t n = 0; n < sizeof(words) / sizeof(words[0]); n++)
			if (!strcmp(value, words[n]))
				return snprintf(p->reset, sizeof(p->reset), "%s", value), true;
		return snprintf(why, why_size, "a reset is none, gm, gs, gm2, xg, sc88-single, sc88-double or sd-native"), false;
	}
	if (!strcmp(key, "map"))
	{
		static const char *const words[] = { "native", "sc55", "sc88", "sc88pro", "sc8850", "gm" };
		for (size_t n = 0; n < sizeof(words) / sizeof(words[0]); n++)
			if (!strcmp(value, words[n]))
				return snprintf(p->map, sizeof(p->map), "%s", value), true;
		return snprintf(why, why_size, "a map is native, sc55, sc88, sc88pro, sc8850 or gm"), false;
	}
	if (!strcmp(key, "program_version"))
		return fits(p->program_version, sizeof(p->program_version), value, why, why_size);
	if (!strcmp(key, "active_sensing"))
	{
		bool on;
		if (!boolean(value, &on))
			return snprintf(why, why_size, "yes or no"), false;
		p->no_sensing = !on;
		return true;
	}
	if (!strcmp(key, "analog"))
	{
		bool on;
		if (!boolean(value, &on))
			return snprintf(why, why_size, "yes or no"), false;
		p->no_analog = !on;
		return true;
	}
	if (!strcmp(key, "analog_variant"))
		return fits(p->analog_variant, sizeof(p->analog_variant), value, why, why_size);
	for (int k = 0; k < SCGUI_LEVELS; k++)
		if (!strcmp(key, SCGUI_LEVEL_KEYS[k]))
		{
			char *end;
			const long n = strtol(value, &end, 10);
			if (!*value || *end || n < 0 || n > 127)
				return snprintf(why, why_size, "0 to 127"), false;
			p->levels[k] = (int)n;
			return true;
		}
	if (!strcmp(key, "volume"))
	{
		char *end;
		const long n = strtol(value, &end, 10);
		if (!*value || *end || n < 0 || n > SCEMU_VOLUME_TOP)
			return snprintf(why, why_size, "a volume is 0 to %d", SCEMU_VOLUME_TOP), false;
		p->volume = (int)n;
		return true;
	}
	if (!strcmp(key, "fix_timer_relink"))
		return boolean(value, &p->fix_timer_relink) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "fix_xfer_masked"))
		return boolean(value, &p->fix_xfer_masked) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "fix_dt1_dp"))
		return boolean(value, &p->fix_dt1_dp) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "usb"))
		return (p->has_usb = boolean(value, &p->usb)) || (snprintf(why, why_size, "yes or no"), false);
	if (!strcmp(key, "data_card_protect"))
		return boolean(value, &p->data_card_protect) || (snprintf(why, why_size, "yes or no"), false);
	if (!strncmp(key, "output_", 7) || !strncmp(key, "input_", 6))
		return take_route(p, key, value, why, why_size);
	if (!strcmp(key, "nvram_format"))
	{
		if (strcmp(value, "mame") && strcmp(value, "native"))
			return snprintf(why, why_size, "mame or native"), false;
		p->nvram_mame = !strcmp(value, "mame");
		return true;
	}
	return snprintf(why, why_size, "no such key"), false;
}

const char *const SCGUI_LEVEL_KEYS[SCGUI_LEVELS] = { "rec_level", "rec_level_l", "rec_level_r", "sens" };

/* a computer on the USB of a model with one unless the profile says not */
static bool usb_by_default(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && info->usb;
}

/* the model's option board fitted unless the profile says not */
static bool option_board_by_default(const char *model)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	return info && info->sockets.option_board && !info->sockets.option_board_out;
}

static bool profile_parse(scgui_profile_t *p, const char *path, const char *text, bool any, char *err, size_t err_size)
{
	memset(p, 0, sizeof(*p));
	snprintf(p->model, sizeof(p->model), "xv3080");
	p->volume = -1;
	p->cd_gain = -1;
	for (int k = 0; k < SCGUI_LEVELS; k++)
		p->levels[k] = -1;
	if (err_size)
		*err = 0;
	snprintf(p->path, sizeof(p->path), "%s", path);
	const char *base = strrchr(path, '/');
	snprintf(p->name, sizeof(p->name), "%s", base ? base + 1 : path);
	const size_t n = strlen(p->name);
	if (n > 5 && !strcmp(p->name + n - 5, ".conf"))
		p->name[n - 5] = 0;
	read_text(path, text, take_profile, p, err, err_size);
	if (!p->has_usb)
		p->usb = usb_by_default(p->model);
	if (!p->has_option_board)
		p->option_board = option_board_by_default(p->model);
	if (!p->has_model)
	{
		complain(err, err_size, "%s: no model (model = jv880, jv1080, xv3080, xv5080 ...)\n", path);
		return false;
	}
	if (p->foreign && !any)
	{
		complain(err, err_size, "%s: the %s is not one of " PRODUCT_GUI "'s machines yet\n", path, scemu_model_info(p->model)->title);
		return false;
	}
	/* the files' roles, now that the model is known */
	for (int f = 0; f < p->file_count;)
		if (role_known(p->model, p->file[f].role))
			f++;
		else
		{
			complain(err, err_size, "%s: the %s's set has no file %s\n", path, p->model, p->file[f].role);
			memmove(p->file + f, p->file + f + 1, (size_t)(--p->file_count - f) * sizeof(p->file[0]));
		}
	/* and the audio pairs' keys */
	for (int r = 0; r < p->route_count;)
		if (pair_of(p->model, p->route[r].input, p->route[r].key, NULL))
			r++;
		else
		{
			complain(err, err_size, "%s: the %s has no %s %s\n", path, p->model, p->route[r].input ? "input" : "output", p->route[r].key);
			memmove(p->route + r, p->route + r + 1, (size_t)(--p->route_count - r) * sizeof(p->route[0]));
		}
	return true;
}

bool scgui_profile_parse(scgui_profile_t *p, const char *path, const char *text, char *err, size_t err_size)
{
	return profile_parse(p, path, text, false, err, err_size);
}

static bool profile_load(scgui_profile_t *p, const char *path, bool any, char *err, size_t err_size)
{
	if (err_size)
		*err = 0;
	bool missing;
	char *text = read_file(path, &missing, err, err_size);
	if (!text)
	{
		if (missing)
			complain(err, err_size, "%s: no such profile\n", path);
		return false;
	}
	char more[2048];
	const bool ok = profile_parse(p, path, text, any, more, sizeof(more));
	complain(err, err_size, "%s", more);
	free(text);
	return ok;
}

bool scgui_profile_load(scgui_profile_t *p, const char *path, char *err, size_t err_size)
{
	return profile_load(p, path, false, err, err_size);
}

void scgui_profile_keep_played(scgui_profile_t *p, const scgui_profile_t *running)
{
	snprintf(p->reset, sizeof(p->reset), "%s", running->reset);
	snprintf(p->map, sizeof(p->map), "%s", running->map);
	p->no_sensing = running->no_sensing;
	p->usb = running->usb;
	p->no_analog = running->no_analog;
	snprintf(p->analog_variant, sizeof(p->analog_variant), "%s", running->analog_variant);
	memcpy(p->route, running->route, sizeof(p->route));
	p->route_count = running->route_count;
	snprintf(p->player_to, sizeof(p->player_to), "%s", running->player_to);
	snprintf(p->cd_player, sizeof(p->cd_player), "%s", running->cd_player);
	p->cd_gain = running->cd_gain;
	p->volume = running->volume;
	memcpy(p->levels, running->levels, sizeof(p->levels));
}

bool scgui_profile_load_any(scgui_profile_t *p, const char *path, char *err, size_t err_size)
{
	return profile_load(p, path, true, err, err_size);
}

void scgui_profile_text(const scgui_profile_t *p, char *out, size_t size)
{
	size_t n = (size_t)snprintf(out, size, "# scgui's profile %s: a relative path is in this file's directory\n", p->name);
	n += (size_t)snprintf(out + n, n < size ? size - n : 0, "model = %s\n", p->model);
	if (p->roms[0] && n < size)
		n += quoted(out + n, size - n, "roms", p->roms);
	if (p->rom[0] && n < size)
		n += quoted(out + n, size - n, "rom", p->rom);
	if (p->boards[0] && n < size)
		n += quoted(out + n, size - n, "boards", p->boards);
	for (int i = 0; i < SCGUI_BOARDS && n < size; i++)
		if (p->board[i][0])
		{
			char spec[1100];
			const scemu_model_info_t *info = scemu_model_info(p->model);
			snprintf(spec, sizeof(spec), "%s:%c=%s", i < (info ? info->sockets.srjv80 : SCEMU_SRJV80_SLOTS) ? "srjv80" : "srx", 'A' + i,
			         p->board[i]);
			n += quoted(out + n, size - n, "board", spec);
		}
	if (p->pcm_card[0] && n < size)
		n += quoted(out + n, size - n, "pcm_card", p->pcm_card);
	if (p->data_card[0] && n < size)
		n += quoted(out + n, size - n, "data_card", p->data_card);
	if ((p->data_card[0] || p->data_card_protect) && n < size)
		n += (size_t)snprintf(out + n, size - n, "data_card_protect = %s\n", p->data_card_protect ? "yes" : "no");
	for (int slot = 0; slot < 3 && n < size; slot++)
		if (p->simm[slot])
			n += (size_t)snprintf(out + n, size - n, "simm_%c = %u\n", 'a' + slot, p->simm[slot]);
	for (int id = 0; id < SCGUI_SCSI_IDS && n < size; id++)
		if (p->scsi[id][0])
		{
			char key[8];
			snprintf(key, sizeof(key), "scsi%d", id);
			n += quoted(out + n, size - n, key, p->scsi[id]);
		}
	if (p->cd_speed && n < size)
		n += (size_t)snprintf(out + n, size - n, "cd_speed = %u\n", p->cd_speed);
	if (p->floppy[0] && n < size)
		n += quoted(out + n, size - n, "floppy", p->floppy);
	if (p->system_disk[0] && n < size)
		n += quoted(out + n, size - n, "system_disk", p->system_disk);
	if (p->option_board != option_board_by_default(p->model) && n < size)
		n += (size_t)snprintf(out + n, size - n, "option_board = %s\n", p->option_board ? "yes" : "no");
	if (p->drive_sounds && n < size)
		n += (size_t)snprintf(out + n, size - n, "drive_sounds = yes\n");
	if (p->cd_player[0] && n < size)
		n += quoted(out + n, size - n, "cd_player", p->cd_player);
	if (p->cd_gain >= 0 && p->cd_gain != SCGUI_GAIN_UNITY && n < size)
		n += (size_t)snprintf(out + n, size - n, "cd_gain = %d\n", p->cd_gain);
	if (p->player_to[0] && n < size)
		n += (size_t)snprintf(out + n, size - n, "player_to = %s\n", p->player_to);
	if (p->ext_port[0] && n < size)
		n += quoted(out + n, size - n, "ext_port", p->ext_port);
	char own[200];
	snprintf(own, sizeof(own), "%s.nvram", p->name);
	if (p->nvram[0] && strcmp(p->nvram, own) && n < size)
		n += quoted(out + n, size - n, "nvram", p->nvram);
	if (p->nvram_mame && n < size)
		n += (size_t)snprintf(out + n, size - n, "nvram_format = mame\n");
	if (p->volume >= 0 && n < size)
		n += (size_t)snprintf(out + n, size - n, "volume = %d\n", p->volume);
	for (int k = 0; k < SCGUI_LEVELS && n < size; k++)
		if (p->levels[k] >= 0)
			n += (size_t)snprintf(out + n, size - n, "%s = %d\n", SCGUI_LEVEL_KEYS[k], p->levels[k]);
	if (p->fix_timer_relink && n < size)
		n += (size_t)snprintf(out + n, size - n, "fix_timer_relink = yes\n");
	if (p->fix_xfer_masked && n < size)
		n += (size_t)snprintf(out + n, size - n, "fix_xfer_masked = yes\n");
	if (p->fix_dt1_dp && n < size)
		n += (size_t)snprintf(out + n, size - n, "fix_dt1_dp = yes\n");
	if (p->reset[0] && n < size)
		n += (size_t)snprintf(out + n, size - n, "reset = %s\n", p->reset);
	if (p->map[0] && n < size)
		n += (size_t)snprintf(out + n, size - n, "map = %s\n", p->map);
	if (p->no_sensing && n < size)
		n += (size_t)snprintf(out + n, size - n, "active_sensing = no\n");
	if (p->no_analog && n < size)
		n += (size_t)snprintf(out + n, size - n, "analog = no\n");
	if (p->analog_variant[0] && n < size)
		n += (size_t)snprintf(out + n, size - n, "analog_variant = %s\n", p->analog_variant);
	if (p->usb != usb_by_default(p->model) && n < size)
		n += (size_t)snprintf(out + n, size - n, "usb = %s\n", p->usb ? "yes" : "no");
	if (p->program_version[0] && n < size)
		n += (size_t)snprintf(out + n, size - n, "program_version = %s\n", p->program_version);
	for (int f = 0; f < p->file_count && n < size; f++)
	{
		char key[32];
		snprintf(key, sizeof(key), "file_%s", p->file[f].role);
		n += quoted(out + n, size - n, key, p->file[f].path);
	}
	/* the audio pairs in the model's order, outputs first */
	for (int way = 0; way < 2; way++)
	{
		const scemu_model_info_t *info = scemu_model_info(p->model);
		const int count = !info ? 0 : way ? info->input_count : info->output_count;
		for (int k = 0; k < count && n < size; k++)
			for (int e = 0; e < p->route_count && n < size; e++)
			{
				const scgui_route_t *r = &p->route[e];
				if (r->input != (way == 1) || strcmp(r->key, way ? info->inputs[k].key : info->outputs[k].key))
					continue;
				const char *side = r->input ? "input" : "output";
				if (r->has_channel && r->off)
					n += (size_t)snprintf(out + n, size - n, "%s_%s = off\n", side, r->key);
				else if (r->has_channel)
					n += (size_t)snprintf(out + n, size - n, "%s_%s = %d-%d\n", side, r->key, r->channel + 1, r->channel + 2);
				if (r->has_device && r->device[0] && n < size)
				{
					char key[40];
					snprintf(key, sizeof(key), "%s_%s_device", side, r->key);
					n += quoted(out + n, size - n, key, r->device);
				}
				if (r->has_gain && r->gain != SCGUI_GAIN_UNITY && n < size)
					n += (size_t)snprintf(out + n, size - n, "%s_%s_gain = %d\n", side, r->key, r->gain);
			}
	}
}

bool scgui_profile_save(const scgui_profile_t *p)
{
	char text[16384];
	scgui_profile_text(p, text, sizeof(text));
	return scgui_write_file(p->path, text, strlen(text));
}

static int compare(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int scgui_profile_list(char *out, size_t size)
{
	char dir[1024];
	if (size)
		*out = 0;
	DIR *d = scgui_profiles_dir(dir, sizeof(dir)) ? opendir(dir) : NULL;
	if (!d)
		return 0;
	char *names[256];
	int count = 0;
	for (struct dirent *e; (e = readdir(d)) && count < 256;)
	{
		const size_t n = strlen(e->d_name);
		if (n > 5 && !strcmp(e->d_name + n - 5, ".conf"))
		{
			char name[128];
			snprintf(name, sizeof(name), "%.*s", (int)(n - 5), e->d_name);
			if (scgui_profile_name_ok(name))
				names[count++] = strdup(name);
		}
	}
	closedir(d);
	qsort(names, (size_t)count, sizeof(names[0]), compare);
	for (int i = 0; i < count; i++)
	{
		const size_t used = strlen(out);
		snprintf(out + used, size - used, "%s\n", names[i]);
		free(names[i]);
	}
	return count;
}
}
