/* scemu-cli --editor --run FILE.js: a scenario (js/scripting.js's app.run) run in the editor against a profile's
 * machine, with no window and on the machine's time (run.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <sched.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#ifdef _WIN32
#include <direct.h>
#endif
#include "cli/run.h"
#include "editor/host.h"
#include "host/build.h"
#include "host/conf.h"
#include "host/contents.h"
#include "host/machine.h"
#include "host/storage.h"

namespace scemu::cli
{
using namespace scemu::editor;
using namespace scemu::host;

#ifdef _WIN32
#define make_dir(p) _mkdir(p)
#define set_env(name, value) _putenv_s(name, value)
#else
#define make_dir(p) mkdir(p, 0755)
#define set_env(name, value) setenv(name, value, 1)
#endif

/* the exit status of a scenario skipped: its machine cannot be made here */
#define SKIPPED 77

typedef struct run
{
	scgui_settings_t settings;
	scmachine_t mc;
	sccont_t *contents;
	scsamples_t *samples;
	double now;                  /* the editor's time, the machine's */
} run_t;

static bool op_midi_send(void *user, int port, const uint8_t *bytes, size_t count)
{
	return scmachine_midi_send(&((run_t *)user)->mc, port, bytes, count);
}

static size_t op_region(void *user, const char *name, uint32_t offset, uint8_t *buffer, size_t count, editor_region_t *held)
{
	scemu::host::scemu_region_t r;
	const size_t n = scmachine_region(&((run_t *)user)->mc, name, offset, buffer, count, &r);
	*held = { r.size, r.base, r.fixed };
	return n;
}

static bool op_number(void *user, const char *name, int *value)
{
	return scmachine_number(&((run_t *)user)->mc, name, value);
}

/* the editor's lines: the scenario's steps and answers among them, on standard output */
static void op_log(void *user, const char *text)
{
	printf("%s\n", text);
	fflush(stdout);
}

static bool op_glass(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	return scmachine_glass(&((run_t *)user)->mc, pitch, clear, version, rgba, width, height);
}

static bool op_video(void *user, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height)
{
	return scmachine_video(&((run_t *)user)->mc, output, generation, rgba, size, width, height);
}

static char *op_board(void *user, int socket)
{
	run_t *r = (run_t *)user;
	return scmachine_board_contents(r->mc.boards, r->mc.board_count, socket);
}

/* a file dialog: none opens (a scenario answers them itself, app.browse) */
static bool op_browse(void *user, int id, const editor_browse_t *b)
{
	return false;
}

/* the editor's requests: the sample transfers as scgui answers them, the machine's own, and the few of scgui's own a
 * scenario's pages ask (the volume, which gives the editor its panel; whether the host is busy; a card put in) */
static char *op_machine(void *user, const char *request)
{
	run_t *r = (run_t *)user;
	char *got = scmachine_folder_request(request);
	if (got)
		return got;
	got = scsamples_request(r->samples, request);
	if (got)
		return got;
	got = scmachine_request(&r->mc, request);
	if (got)
		return got;
	char word[32] = "";
	sscanf(request, "%31s", word);
	sctext_t t = { 0 };
	if (!strcmp(word, "volume"))
		sctext_put(&t, "{\"volume\":127}");
	else if (!strcmp(word, "card") || !strcmp(word, "card-new"))
	{
		/* a card image put in the slot (as scgui's "card PATH" does, the profile left as it is, its write protect taken),
		 * or the card taken out; "card-new PATH" a blank card of the model's where there is no file yet, which "card"
		 * refuses */
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		FILE *f = path[0] && strcmp(word, "card-new") ? fopen(path, "rb") : NULL;
		if (path[0] && strcmp(word, "card-new") && !f)
			return sctext_answer("the card's image cannot be read");
		if (f)
			fclose(f);
		pthread_mutex_lock(&r->mc.lock);
		const char *why = scmachine_card_insert(&r->mc, path, r->mc.profile.data_card_protect);
		char err[1200] = "";
		if (why)
			snprintf(err, sizeof(err), "%s", why);
		pthread_mutex_unlock(&r->mc.lock);
		return sctext_answer(err[0] ? err : NULL);
	}
	else if (!strcmp(word, "protect"))
	{
		/* the card's write protect switch, as scgui's "protect 0|1" sets it (the profile's too, for a card put in
		 * after) */
		pthread_mutex_lock(&r->mc.lock);
		const bool card = scmachine_ready(&r->mc) && scemu_has_data_card(r->mc.m);
		if (card)
		{
			r->mc.profile.data_card_protect = atoi(request + strlen(word)) != 0;
			scemu_set_data_card_protect(r->mc.m, r->mc.profile.data_card_protect);
		}
		pthread_mutex_unlock(&r->mc.lock);
		return sctext_answer(card ? NULL : "no DATA card");
	}
	else if (!strcmp(word, "busy"))
	{
		sctext_put(&t, "{\"busy\":");
		sctext_str(&t, scsamples_busy(r->samples) ? "the drive's job is under way" : "");
		sctext_put(&t, "}");
	}
	return t.s;
}

/* The editor's entry: the platform over the host, the DOM renderer (the pages laid out, so that a control is found
 * and pressed as in the window), the editor, then the scenarios in turn, each one's last line written as it ends; the
 * result their states */
static const char ENTRY[] =
	"import './native.js';\n"
	"import './dom.js';\n"
	"import './app.js';\n"
	"import { runScenario } from './scripting.js';\n"
	"const states = [];\n"
	"for (const file of globalThis.__host.options.scenarios) {\n"
	"\tconst line = await runScenario(file);\n"
	"\tconsole.log(line);\n"
	"\tstates.push(line.split(/[ :]/)[2]);\n"
	"}\n"
	"globalThis.__result = states.join(' ');\n";

/* the machine's time on by a millisecond: the editor's messages into it, its sound rendered, what it sent to the
 * editor; switched off, the time alone; booting on the power switch's thread, waited for */
static void step(run_t *r, editor_host_t *h, int32_t *out)
{
	scmachine_t *mc = &r->mc;
	while (atomic_load(&mc->power) == SCMACHINE_BOOTING)
	{
		pthread_mutex_lock(&mc->lock);
		pthread_mutex_unlock(&mc->lock);
		sched_yield();
	}
	const uint32_t rate = mc->rate ? mc->rate : scemu_sample_rate(mc->m);
	const size_t frames = rate / 1000 ? rate / 1000 : 1;
	if (atomic_load(&mc->power) == SCMACHINE_ON)
	{
		int32_t *outs[SCEMU_MAX_OUTPUTS] = { out };
		pthread_mutex_lock(&mc->lock);
		scmachine_take_editor(mc);
		scmachine_render(mc, outs, NULL, frames);
		pthread_mutex_unlock(&mc->lock);
	}
	else
		scmachine_drop_editor(mc);
	uint8_t buf[4096];
	size_t n;
	for (int port = 0; port < EDITOR_PORTS; port++)
	{
		while ((n = scmachine_queue_take(&mc->from_machine[port], buf, sizeof(buf))))
			editor_host_receive(h, port, buf, n);
		while ((n = scmachine_queue_take(&mc->heard[port], buf, sizeof(buf))))
			editor_host_heard(h, port, buf, n);
	}
	r->now += 1000.0 * (double)frames / rate;
	editor_host_advance(h, r->now);
}

/* The run's scratch configuration in DIR, made where it is not there yet: DIR/cfg the settings (the user's ROM and
 * samples folders alone, read, never written) and a profile "run" of the model, DIR/cache, DIR/files the files a
 * scenario makes; the environment pointed at it, so that nothing of the user's (profiles, projects, battery files,
 * the editor's keeping) is read or written.  The profile to run: "run" where it was made here, else the one given.
 * 0, or the exit status. */
static int scratch(const char *dir, const char **profile)
{
	const std::string d = dir, cfg = d + "/cfg/scemu";
	for (const std::string &p : { d, d + "/cfg", cfg, cfg + "/profiles", d + "/cache", d + "/files" })
		make_dir(p.c_str());
	const std::string settings = cfg + "/settings.conf";
	struct stat st;
	if (stat(settings.c_str(), &st))
	{
		/* the model: the one named, else the user's profile's of that name */
		const char *model = *profile && scemu_model_info(*profile) ? *profile : NULL;
		char path[1100], line[2048];
		std::string kept, from_profile;
		if (scgui_settings_path(path, sizeof(path)))
			if (FILE *f = fopen(path, "r"))
			{
				while (fgets(line, sizeof(line), f))
				{
					char key[32] = "";
					if (sscanf(line, " %31[a-z_] =", key) == 1
					    && (!strcmp(key, "roms") || !strcmp(key, "rom") || !strcmp(key, "samples") || !strcmp(key, "mame_samples")))
						kept += line;
				}
				fclose(f);
			}
		if (!model && *profile && scgui_profile_file(*profile, path, sizeof(path)))
			if (FILE *f = fopen(path, "r"))
			{
				while (fgets(line, sizeof(line), f))
				{
					char key[32] = "", value[64] = "";
					if (sscanf(line, " %31[a-z_] = %63s", key, value) == 2 && !strcmp(key, "model"))
						from_profile = value;
				}
				fclose(f);
			}
		if (!model && from_profile.empty())
		{
			printf("e2e: skip: %s is neither a model nor a profile of one\n", *profile ? *profile : "no machine");
			return SKIPPED;
		}
		const std::string text = kept + "editor = yes\nprofile = \"run\"\n", prof = "model = " + (model ? std::string(model) : from_profile) + "\n";
		if (!scgui_write_file(settings.c_str(), text.data(), text.size())
		    || !scgui_write_file((cfg + "/profiles/run.conf").c_str(), prof.data(), prof.size()))
		{
			printf("e2e: fail: the scratch configuration cannot be written in %s\n", dir);
			return 1;
		}
		*profile = "run";
	}
	set_env("XDG_CONFIG_HOME", (d + "/cfg").c_str());
	set_env("XDG_CACHE_HOME", (d + "/cache").c_str());
	/* a folder opened in the file browser goes to a program the run names, else to none: never the desktop's */
	if (!getenv("SCEMU_OPEN_FOLDER"))
		set_env("SCEMU_OPEN_FOLDER", "true");
	return 0;
}

int run_scenario(int argc, char **argv)
{
	const char *files[64], *profile = NULL, *temp = NULL, *source = getenv("SCEMU_EDITOR_SOURCE");
	int file_count = 0;
	bool bad = false;
	double limit = 600;
	for (int n = 0; n < argc; n++)
	{
		const size_t len = strlen(argv[n]);
		if (!strcmp(argv[n], "--seconds") && n + 1 < argc)
			limit = atof(argv[++n]);
		else if (!strcmp(argv[n], "--temp") && n + 1 < argc)
			temp = argv[++n];
		else if (!strcmp(argv[n], "--editor-source") && n + 1 < argc)
			source = argv[++n];
		else if (len > 3 && !strcmp(argv[n] + len - 3, ".js") && file_count < 64)
			files[file_count++] = argv[n];
		else if (!profile && argv[n][0] != '-')
			profile = argv[n];
		else
			bad = true;
	}
	if (!file_count || bad || !temp)
	{
		fprintf(stderr, "usage: scemu-cli --editor --run FILE.js... [MODEL|PROFILE] --temp DIR [--seconds LIMIT] [--editor-source SRC]\n"
		                "Each FILE.js a scenario (js/scripting.js: app.help() lists what it can do), run in turn in one boot of the machine\n"
		                "MODEL (or the user's PROFILE's model) makes, on the machine's time, at most LIMIT seconds of it (600) in all.\n"
		                "DIR is the run's scratch configuration, and --temp is not optional: its settings (DIR/cfg, made there from the\n"
		                "user's ROM and samples folders alone where it is not there yet, a profile \"run\" of the model), DIR/cache and\n"
		                "DIR/files, the files the scenarios make (app.file.temp).  Nothing of the user's configuration is used or written:\n"
		                "no profile, project, battery file or editor's keeping; no file browser is opened (SCEMU_OPEN_FOLDER, else\n"
		                "true, stands in for it).  Each step and its answer are written as they come, and\n"
		                "each scenario's last line \"e2e: pass|fail|skip ...\".  The exit status: 0 none failed, 1 one did, %d every one\n"
		                "skipped (or the machine cannot be made here).  SRC (else SCEMU_EDITOR_SOURCE) is the editor's sources\n"
		                "(src/editor), read before the built-in copy.\n", SKIPPED);
		return 2;
	}
	if (const int rc = scratch(temp, &profile))
		return rc;
	const std::string files_dir = std::string(temp) + "/files";
	static run_t r;
	char err[4096];
	scgui_settings_load(&r.settings, err, sizeof(err));
	if (!profile)
		profile = r.settings.profile[0] ? r.settings.profile : NULL;
	char path[1024];
	if (!profile || !scgui_profile_file(profile, path, sizeof(path)))
	{
		printf("e2e: skip: no profile %s\n", profile ? profile : "named");
		return SKIPPED;
	}
	const scmachine_hooks_t hooks = { 0 };
	scmachine_init(&r.mc, &r.settings, &hooks);
	r.contents = sccont_create();
	r.samples = scsamples_create(&r.mc, r.contents);
	err[0] = 0;
	if (!scgui_profile_load(&r.mc.profile, path, err, sizeof(err)) || !scmachine_plan(&r.mc, err, sizeof(err)))
	{
		printf("e2e: skip: %s\n", err);
		return SKIPPED;
	}
	if (!scmachine_open(&r.mc, false, err, sizeof(err)))
	{
		printf("e2e: skip: %s\n", err);
		return SKIPPED;
	}
	const editor_host_ops_t ops = { .midi_send = op_midi_send, .log = op_log, .user = &r, .glass = op_glass,
	                                .machine = op_machine, .browse = op_browse, .video = op_video, .board = op_board, .region = op_region, .number = op_number,
		                            .scripting = true, .source = source && *source ? source : NULL };
	static const char *texts[] = { "run/config.json", NULL, NULL };
	texts[1] = r.mc.run;
	sctext_t options = { 0 };
	sctext_put(&options, "{\"run\":\"1\",\"scenarios\":[");
	for (int n = 0; n < file_count; n++)
	{
		sctext_put(&options, n ? "," : "");
		sctext_str(&options, files[n]);
	}
	sctext_put(&options, "]");
	if (temp)
	{
		sctext_put(&options, ",\"temp\":");
		sctext_str(&options, files_dir.c_str());
	}
	sctext_put(&options, "}");
	editor_host_t *h = editor_host_create(&ops, options.s, texts);
	free(options.s);
	char keep[1100];
	if (h && scgui_settings_path(keep, sizeof(keep)))
	{
		char *slash = strrchr(keep, '/');
		if (slash)
			snprintf(slash + 1, sizeof(keep) - (size_t)(slash + 1 - keep), "editor.json");
		editor_host_keep(h, keep, true);
	}
	if (!h || !editor_host_start(h, "js/scemu_run.js", ENTRY))
	{
		printf("e2e: fail: the editor did not start\n");
		return 1;
	}
	static int32_t out[2 * 1024];
	while (!editor_host_done(h) && r.now < 1000 * limit)
		step(&r, h, out);
	const char *result = editor_host_done(h) ? editor_host_result(h) : NULL;
	int rc;
	if (!result)
	{
		printf("e2e: fail: not done in %.0f s of the machine's time\n", limit);
		rc = 1;
	}
	else if (!strncmp(result, "error: ", 7))
	{
		printf("e2e: fail: %s\n", result + 7);
		rc = 1;
	}
	else
		rc = strstr(result, "fail") ? 1 : !strstr(result, "pass") ? SKIPPED : 0;
	fflush(stdout);
	scsamples_stop(r.samples);
	editor_host_destroy(h);
	scmachine_close(&r.mc);
	scsamples_destroy(r.samples);
	sccont_destroy(r.contents);
	scmachine_free(&r.mc);
	return rc;
}

}
