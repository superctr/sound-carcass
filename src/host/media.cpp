/* LIBRARY's requests: media.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "host/media.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "scemu/scemu.h"
#include "host/files.h"

namespace scemu::host
{

struct scmedia
{
	scmachine_t *mc;
	const scgui_settings_t *settings;
	scmedia_ops_t ops;
	sclib_t *lib;
	sccont_t *contents;
	scsamples_t *samples;
};

scmedia_t *scmedia_create(scmachine_t *mc, const scgui_settings_t *settings, const scmedia_ops_t *ops)
{
	scmedia_t *m = (scmedia_t *)calloc(1, sizeof(*m));
	if (!m)
		return NULL;
	m->mc = mc;
	m->settings = settings;
	m->ops = *ops;
	m->contents = sccont_create();
	m->samples = scsamples_create(mc, m->contents);
	return m;
}

void scmedia_destroy(scmedia_t *m)
{
	if (!m)
		return;
	scsamples_destroy(m->samples);
	sccont_destroy(m->contents);
	free(m);
}

void scmedia_set_library(scmedia_t *m, sclib_t *lib)
{
	m->lib = lib;
}

sclib_t *scmedia_library(scmedia_t *m)
{
	return m ? m->lib : NULL;
}

sccont_t *scmedia_contents(scmedia_t *m)
{
	return m ? m->contents : NULL;
}

scsamples_t *scmedia_samples(scmedia_t *m)
{
	return m ? m->samples : NULL;
}

static const scgui_profile_t *playing(const scmedia_t *m)
{
	return m->ops.profile ? m->ops.profile(m->ops.user) : NULL;
}

void scmedia_roots(scmedia_t *m)
{
	if (!m || !m->lib)
		return;
	const scgui_settings_t *s = m->settings;
	static char roots[SCLIB_ROOTS][1024];
	const char *list[SCLIB_ROOTS];
	const int n = sclib_roots_of(s, playing(m), roots, SCLIB_ROOTS);
	for (int i = 0; i < n; i++)
		list[i] = roots[i];
	char sets[1024];
	scgui_settings_roms(s, sets, sizeof(sets));
	sclib_set_sets(m->lib, sets);
	sclib_set_roots(m->lib, list, n);
}

void scmedia_put_folders(sctext_t *t, const scgui_settings_t *s)
{
	sctext_put(t, ",\"samples\":[");
	for (int n = 0; n < s->sample_count; n++)
	{
		if (n)
			sctext_put(t, ",");
		sctext_str(t, s->samples[n]);
	}
	sctext_put(t, "]");
	/* the sound library's folders of system exclusive files, as they are walked (the settings' own, else the default) */
	static char sysex[SCGUI_SYSEX_DIRS][1024];
	const int n_sysex = scgui_sysex_dirs(s, sysex, SCGUI_SYSEX_DIRS);
	sctext_put(t, ",\"sysex\":[");
	for (int n = 0; n < n_sysex; n++)
	{
		if (n)
			sctext_put(t, ",");
		sctext_str(t, sysex[n]);
	}
	sctext_put(t, "],\"sysex_own\":%s", s->sysex_count ? "true" : "false");
	/* where NEW… starts: the player's folders for the cards and the disks it makes */
	char dir[1024];
	sctext_put(t, ",\"cards\":");
	sctext_str(t, scgui_cards_dir(dir, sizeof(dir)) ? dir : "");
	sctext_put(t, ",\"disks\":");
	sctext_str(t, scgui_disks_dir(dir, sizeof(dir)) ? dir : "");
}

bool scmedia_busy(scmedia_t *m, char *why, size_t why_size)
{
	if (!m)
		return false;
	if (m->lib)
	{
		sclib_state_t st;
		sclib_state(m->lib, &st);
		if (st.scanning)
		{
			snprintf(why, why_size, "the library is being walked");
			return true;
		}
	}
	if (scsamples_busy(m->samples))
	{
		snprintf(why, why_size, "a transfer of samples is under way");
		return true;
	}
	sctext_t t = { 0 };
	sccont_put_state(m->contents, &t);
	const bool reading = t.s && strstr(t.s, "\"state\":\"reading\"");
	free(t.s);
	if (reading)
		snprintf(why, why_size, "an image's contents are being read");
	return reading;
}

static bool exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f)
		fclose(f);
	return f != NULL;
}

/* ---------------------------------------------------------------- the media library */

/* the playing profile's battery memory handed to the library as it is now, in the CPU's order */
static void live_memory(scmedia_t *m)
{
	size_t size = 0;
	uint8_t *bytes = playing(m) && m->mc->nvram[0] ? scmachine_nvram(m->mc, &size) : NULL;
	sclib_live_memory(bytes ? m->mc->nvram : NULL, bytes, size);
}

/* the media library's requests: "library-state", "library PAGE", "library-scan", "library-show PATH", "library-view"; NULL for
 * another */
static char *library_request(scmedia_t *m, const char *request, const char *word, const char *arg)
{
	if (strcmp(word, "library") && strncmp(word, "library-", 8))
		return NULL;
	scmachine_t *mc = m->mc;
	const scgui_profile_t *p = playing(m);
	if (!m->lib)
		return sctext_answer("no library");
	sctext_t t = { 0 };
	if (!strcmp(word, "library-state"))
		sclib_put_state(m->lib, &t);
	else if (!strcmp(word, "library"))
	{
		/* the Profiles page lists the playing profile's memory as it is now */
		if (!strcmp(arg, "profiles"))
			live_memory(m);
		sclib_put_items(m->lib, &t, mc->profile.model, arg, p ? p->name : NULL);
	}
	else if (!strcmp(word, "library-memory"))
	{
		/* "library-memory": the running machine's battery memory taken as it is now, for its profile's contents;
		 * "library-memory save": written to its file at once, as it is when the machine stops */
		if (!strcmp(arg, "save"))
		{
			size_t size = 0;
			uint8_t *bytes = p && mc->nvram[0] ? scmachine_nvram(mc, &size) : NULL;
			if (bytes && mc->profile.nvram_mame)
				scemu_nvram_mame_order(mc->m, bytes, size);
			const bool ok = bytes && scgui_write_file(mc->nvram, bytes, size);
			free(bytes);
			if (!ok)
				return sctext_answer(p && mc->nvram[0] ? "the memory's file cannot be written" : "no machine with a memory is running");
		}
		live_memory(m);
		return sctext_answer(NULL);
	}
	else if (!strcmp(word, "library-scan"))
	{
		scmedia_roots(m);
		sclib_scan(m->lib);
		return sctext_answer(NULL);
	}
	else if (!strcmp(word, "library-copy"))
	{
		/* "library-copy PATH\nTO" */
		const char *from = request + strlen("library-copy"), *nl = strchr(request, '\n');
		while (*from == ' ')
			from++;
		if (!nl || nl < from)
			return sctext_answer("library-copy PATH, and on the next line where to");
		char src[1024], err[1100];
		snprintf(src, sizeof(src), "%.*s", (int)(nl - from), from);
		return sctext_answer(sclib_copy(m->lib, src, nl + 1, err, sizeof(err)) ? NULL : err);
	}
	else if (!strcmp(word, "library-new"))
	{
		/* "library-new FORMAT BYTES\nPATH", and on a third line the volume's name where it is given one */
		char format[16] = "", path[1024];
		unsigned long long bytes = 0;
		const char *nl = strchr(request, '\n'), *nl2 = nl ? strchr(nl + 1, '\n') : NULL;
		const size_t n = nl ? (nl2 ? (size_t)(nl2 - nl - 1) : strlen(nl + 1)) : 0;
		if (!nl || n >= sizeof(path) || sscanf(request, "%*s %15s %llu", format, &bytes) < 1)
			return sctext_answer("library-new FORMAT BYTES, and on the next line where");
		memcpy(path, nl + 1, n);
		path[n] = 0;
		char err[1100];
		return sctext_answer(sclib_make(m->lib, path, format, bytes, mc->profile.model, nl2 ? nl2 + 1 : NULL, err, sizeof(err)) ? NULL : err);
	}
	else if (!strcmp(word, "library-export"))
	{
		/* "library-export wav|raw INDEX\nIMAGE\nTO" */
		char as[8] = "", from[1024], err[1100];
		long index = -1;
		const char *nl = strchr(request, '\n'), *nl2 = nl ? strchr(nl + 1, '\n') : NULL;
		if (!nl2 || sscanf(request, "%*s %7s %ld", as, &index) < 1 || (size_t)(nl2 - nl - 1) >= sizeof(from))
			return sctext_answer("a conversion and an entry, then on two lines the image and where");
		memcpy(from, nl + 1, (size_t)(nl2 - nl - 1));
		from[nl2 - nl - 1] = 0;
		const bool ok = sclib_export(m->lib, from, index, as, nl2 + 1, err, sizeof(err));
		return sctext_answer(ok ? NULL : err);
	}
	else if (!strcmp(word, "library-syx"))
	{
		/* "library-syx INDEX\nIMAGE": the entry's system exclusive messages, in hex */
		char err[300] = "";
		const char *nl = strchr(request, '\n');
		if (!nl || !nl[1])
			return sctext_answer("an entry, then on the next line the image");
		if (!sclib_put_syx(nl + 1, atol(arg), &t, err, sizeof(err)))
			return sctext_answer(err);
	}
	else if (!strcmp(word, "library-view") || !strcmp(word, "library-reread") || !strcmp(word, "library-tree")
	         || !strcmp(word, "library-play") || !strcmp(word, "library-stop"))
	{
		/* "library-view PATH" the image whose contents are listed (no path: none), "library-reread" read anew,
		 * "library-tree" its entries, "library-play INDEX" one of them heard until "library-stop" */
		if (!m->contents)
			return sctext_answer("no contents");
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		if (!strcmp(word, "library-tree"))
		{
			sccont_put_entries(m->contents, &t);
			return t.s;
		}
		if (!strcmp(word, "library-play") || !strcmp(word, "library-stop"))
		{
			sccont_play(m->contents, word[8] == 'p' && *path ? atol(path) : -1);
			return sctext_answer(NULL);
		}
		if (!strcmp(word, "library-view"))
			sccont_view(m->contents, path, false);
		else
			sccont_view(m->contents, NULL, true);
		sccont_put_state(m->contents, &t);
	}
	else if (!strcmp(word, "library-show"))
	{
		const char *path = request + strlen("library-show");
		while (*path == ' ')
			path++;
		if (!*path)
			return sctext_answer("no path");
		scemu_show_folder(path);
		return sctext_answer(NULL);
	}
	else
		return sctext_answer("no such request");
	return t.s;
}

/* ---------------------------------------------------------------- the Software page */

/* The Software page's requests: "software-file\nPATH" (a file from elsewhere as the page lists it: a system disk the
 * model boots); "run card|floppy [TAB]\nPATH"
 * (the machine started again with that card in the slot, an empty line none, or that disk in the floppy drive and no
 * instant boot, for that start alone: the front end's run).  NULL for another */
static char *software_request(scmedia_t *m, const char *request, const char *word, const char *arg)
{
	scmachine_t *mc = m->mc;
	const scgui_profile_t *p = playing(m);
	const char *nl = strchr(request, '\n');
	if (!strcmp(word, "software-file"))
	{
		/* "software-file\nPATH": a file from elsewhere as the Software page lists it, for the model playing */
		const char *path = nl ? nl + 1 : "";
		const char *model = p ? mc->profile.model : "";
		sctext_t t = { 0 };
		struct stat st;
		if (!path[0] || stat(path, &st))
			return sctext_answer("no such file");
		const char *slash = strrchr(path, '/');
		uint8_t s0[512] = { 0 };
		FILE *f = fopen(path, "rb");
		const size_t n = f ? fread(s0, 1, sizeof(s0), f) : 0;
		if (f)
			fclose(f);
		sclib_system_t sys;
		if (!sclib_system_disk(s0, n, &sys) || !sclib_system_takes(model, sys.type))
			return sctext_answer("not a system disk this machine boots");
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, path);
		sctext_put(&t, ",\"system\":");
		sctext_str(&t, sys.name);
		sctext_put(&t, ",\"version\":");
		sctext_str(&t, sys.version);
		sctext_put(&t, ",\"for\":\"%s\",\"size\":%llu,\"folder\":", sys.type == 'P' ? "S-760" : "S-770, S-750", (unsigned long long)st.st_size);
		char folder[1024];
		snprintf(folder, sizeof(folder), "%.*s", slash ? (int)(slash - path) : 0, path);
		sctext_str(&t, folder);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "run"))
	{
		char first[64] = "", tab[16] = "";
		snprintf(first, sizeof(first), "%.*s", (int)strcspn(request, "\n"), request);
		sscanf(first, "%*s %*s %15s", tab);
		if (!p)
			return sctext_answer("no profile is playing");
		if (strcmp(arg, "card") && strcmp(arg, "floppy"))
			return sctext_answer("run card|floppy [TAB], and on the next line the image");
		const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
		if (!info || (!strcmp(arg, "card") ? !info->sockets.data_card_kind : !info->sockets.floppy_drives))
			return sctext_answer(!strcmp(arg, "card") ? "the machine has no card slot" : "the machine has no floppy drive");
		const char *path = nl ? nl + 1 : "";
		if (strlen(path) >= sizeof(mc->profile.floppy) || (path[0] && !exists(path)))
			return sctext_answer("no such image");
		if (!m->ops.run)
			return sctext_answer("the machine starts only with its own media here");
		return sctext_answer(m->ops.run(m->ops.user, arg, path, tab));
	}
	return NULL;
}

/* ---------------------------------------------------------------- the slots and drives */

/* "card PATH": the card in the slot of the running machine changed (an XV's SmartMedia card, a JV's DATA card), the one there written back first
 * (unless protected), PATH's put in (a blank card where there is no such file yet) and kept; "card" alone takes it
 * out; "card-new PATH" the same.  "card-in": { path }, "" an empty slot */
static char *card_request(scmedia_t *m, const char *word, const char *path)
{
	scmachine_t *mc = m->mc;
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!info || !info->sockets.data_card_kind)
		return sctext_answer("the machine has no card slot");
	if (!strcmp(word, "card-in"))
	{
		sctext_t t = { 0 };
		pthread_mutex_lock(&mc->lock);
		const bool in = scemu_has_data_card(mc->m) || mc->card_back;
		pthread_mutex_unlock(&mc->lock);
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, in ? mc->card : "");
		sctext_put(&t, "}");
		return t.s;
	}
	pthread_mutex_lock(&mc->lock);
	const char *why_not = scmachine_card_insert(mc, path, mc->profile.data_card_protect);
	char err[1200] = "";
	if (why_not)
		snprintf(err, sizeof(err), "%s", why_not);
	pthread_mutex_unlock(&mc->lock);
	if (err[0])
		return sctext_answer(err);
	snprintf(mc->profile.data_card, sizeof(mc->profile.data_card), "%s", path);
	if (m->ops.kept)
		m->ops.kept(m->ops.user, "card", 0, path);
	return sctext_answer(NULL);
}

/* "pcm PATH": the PCM card in the slot of the running machine changed (the JVs' SO-PCM1 cards, whose sense line the firmware watches), PATH's
 * put in and kept; "pcm" alone takes it out.  "pcm-in": { path }, "" an empty slot */
static char *pcm_request(scmedia_t *m, const char *word, const char *path)
{
	scmachine_t *mc = m->mc;
	if (!scmachine_ready(mc))
		return sctext_answer("the machine is not running");
	const scemu_model_info_t *info = scemu_model_info(mc->profile.model);
	if (!info || !info->sockets.pcm_card)
		return sctext_answer("the machine has no PCM card slot");
	if (!strcmp(word, "pcm-in"))
	{
		char now[1100] = "";
		pthread_mutex_lock(&mc->lock);
		const bool in = scemu_has_board(mc->m, SCEMU_SLOT_PCM, 0);
		pthread_mutex_unlock(&mc->lock);
		if (in && mc->profile.pcm_card[0])
			scgui_profile_place(&mc->profile, mc->profile.pcm_card, now, sizeof(now));
		sctext_t t = { 0 };
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, now);
		sctext_put(&t, "}");
		return t.s;
	}
	if (strlen(path) >= sizeof(mc->profile.pcm_card))
		return sctext_answer("the path is too long");
	size_t size = 0;
	void *image = path[0] ? scemu_file_load(path, &size) : NULL;
	if (path[0] && !image)
		return sctext_answer("the card's image cannot be read");
	pthread_mutex_lock(&mc->lock);
	const bool ok = scemu_set_board(mc->m, SCEMU_SLOT_PCM, 0, image, size);
	char err[300] = "";
	if (!ok)
		snprintf(err, sizeof(err), "%s", scemu_error(mc->m));
	pthread_mutex_unlock(&mc->lock);
	free(image);
	if (!ok)
		return sctext_answer(err);
	snprintf(mc->profile.pcm_card, sizeof(mc->profile.pcm_card), "%s", path);
	if (m->ops.kept)
		m->ops.kept(m->ops.user, "pcm", 0, path);
	return sctext_answer(NULL);
}

char *scmedia_request(scmedia_t *m, const char *request)
{
	char word[24] = "", arg[256] = "";
	sscanf(request, "%23s %255s", word, arg);
	char *got = library_request(m, request, word, arg);
	if (got)
		return got;
	got = scmachine_folder_request(request);
	if (got)
		return got;
	got = scsamples_request(m->samples, request);
	if (got)
		return got;
	got = software_request(m, request, word, arg);
	if (got)
		return got;
	if (!strcmp(word, "card") || !strcmp(word, "card-new") || !strcmp(word, "card-in") || !strcmp(word, "pcm") || !strcmp(word, "pcm-in"))
	{
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		return word[0] == 'c' ? card_request(m, word, path) : pcm_request(m, word, path);
	}
	if (!strcmp(word, "cd"))
	{
		/* a disc the drive took is kept: "cd:PATH", or "cd" for the drive empty */
		got = scmachine_request(m->mc, request);
		int id = -1, at = 0;
		char spec[sizeof(m->mc->profile.scsi[0])];
		if (got && playing(m) && !strstr(got, "\"error\"") && sscanf(request, "%*s %d %n", &id, &at) >= 1 && id >= 0 && id < SCGUI_SCSI_IDS
		    && (size_t)snprintf(spec, sizeof(spec), "%s%.1018s", at && request[at] ? "cd:" : "cd", at ? request + at : "") < sizeof(spec))
		{
			memcpy(m->mc->profile.scsi[id], spec, sizeof(spec));
			if (m->ops.kept)
				m->ops.kept(m->ops.user, "cd", id, spec);
		}
		return got;
	}
	return NULL;
}

}
