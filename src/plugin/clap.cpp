/* scemu as a CLAP plugin: one instrument per model.
 *
 * An instance is a profile's machine (host/machine.h) whose profile, battery memory, card and whole state are the
 * plugin's state rather than files, loaded on a thread of its own while the window stands, and rendered from the
 * host's audio thread through the pulled resampler (host/resample.c): host events carry sample offsets, which scale
 * by the machine's rate over the host's onto scemu_midi_write; the machine's MIDI OUT comes back as note events.  An
 * output port per output pair, a note port per MIDI input and output, the volume (and a Sound Canvas's instrument map)
 * as parameters.  The window is scgui's editor (editor/window.h), its MACHINE page in the plugin's terms: no profiles
 * but by import and export, no sound card or MIDI devices of its own; the host's timer pumps it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include "host/atomic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <zlib.h>
#include <clap/clap.h>
#include "scemu/scemu.h"
#include "host/files.h"
#include "host/volume.h"
#include "host/conf.h"
#include "host/machine.h"
#include "host/media.h"
#include "host/roms.h"
#include "editor/window.h"
#include "host/resample.h"
#include "host/product.h"
#include "core/midi.h"

#define VENDOR "SoundCarcass"
#define URL "https://github.com/superctr/sound-carcass"
#define PLUGIN_VERSION "0.1.0"
#define ID_PREFIX PRODUCT_PLUGIN_ID

#define SOURCE_BLOCK 64            /* machine frames rendered per pull */
#define MIDI_OUT_ARENA 8192        /* sysex the machine sends within one process call */
#define STATE_MAGIC "SCARCAS1"
#define TIMER_MS 16
#define PROFILE_TEXT 65536
#define WIDTH 1280                 /* the window as it opens, in the page's pixels */
#define HEIGHT 800

#ifdef _WIN32
#include <windows.h>
#define WINDOW_API CLAP_WINDOW_API_WIN32
#else
#define WINDOW_API CLAP_WINDOW_API_X11
#endif

namespace scemu::plugin
{
using namespace scemu::core;
using namespace scemu::editor;
using namespace scemu::host;


static_assert(SCMACHINE_PORTS == EDITOR_PORTS, "the machine's MIDI ports are the editor's");

/* ---------------------------------------------------------------- the models */

typedef struct model_entry
{
	const scemu_model_info_t *info;
	char id[96];
	char description[128];
} model_entry_t;

static const char *const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                        CLAP_PLUGIN_FEATURE_STEREO, NULL };
static const char *const sampler_features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SAMPLER,
                                                CLAP_PLUGIN_FEATURE_STEREO, NULL };
static model_entry_t *models;
static clap_plugin_descriptor_t *descriptors;
static uint32_t model_count;

/* ---------------------------------------------------------------- parameters */

/* the volume, and the profile's settings the machine takes at once: a Sound Canvas's instrument map, the active
 * sensing, the computer on an SD's USB, the DATA card's write protect, and the analog simulation: off or on (as a
 * new instance has it), and on a model whose stage has several variants off and then each of them.  Last, on a model
 * of more than one MIDI IN, whether the host's MIDI reaches every one of them or the first alone (a host that plays
 * one keyboard into every note port): its id for the host PORTS_ID, where later parameters leave it room */
enum { PARAM_VOLUME, PARAM_MAP, PARAM_SENSING, PARAM_USB, PARAM_PROTECT, PARAM_ANALOG, PARAM_PORTS, PARAM_COUNT };
#define PORTS_ID 17

static const char *const map_words[] = { "native", "sc55", "sc88", "sc88pro", "sc8850" };
static const char *const map_names[] = { "the song's own", "SC-55", "SC-88", "SC-88Pro", "SC-8850" };
#define MAP_COUNT 5
static const char *const sensing_names[] = { "not sent", "sent" };
static const char *const usb_names[] = { "not connected", "connected" };
static const char *const protect_names[] = { "off", "on" };
static const char *const analog_names[] = { "off", "on" };

static const struct
{
	const char *name;
	double min, max, def;
	uint32_t flags;
} param_infos[PARAM_COUNT] = {
	{ "Volume", 0, 1, (double)SCEMU_VOLUME_UNITY / SCEMU_VOLUME_TOP, CLAP_PARAM_IS_AUTOMATABLE },
	{ "Instrument map", 0, MAP_COUNT - 1, 0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE },
	{ "Active sensing", 0, 1, 1, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM },
	{ "Computer on USB", 0, 1, 1, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM },
	{ "Card write protect", 0, 1, 0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM },
	{ "Analog simulation", 0, 1, 1, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM },
	{ "Host MIDI", 0, 1, 0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM },
};

static const char *const *const param_names[PARAM_COUNT] = {
	NULL, map_names, sensing_names, usb_names, protect_names, analog_names, NULL,
};

/* a parameter by the host's id, and the host's id of one */
static int param_of(clap_id id)
{
	return id == PORTS_ID ? PARAM_PORTS : id < PARAM_PORTS ? (int)id : -1;
}

static clap_id id_of(int param)
{
	return param == PARAM_PORTS ? PORTS_ID : (clap_id)param;
}

/* ---------------------------------------------------------------- the instance */

typedef struct instance
{
	clap_plugin_t plugin;
	const clap_host_t *host;
	const clap_host_log_t *log;
	const clap_host_params_t *host_params;
	const clap_host_gui_t *host_gui;
	const clap_host_timer_support_t *host_timer;
	const clap_host_state_t *host_state;
	const scemu_model_info_t *info;
	bool canvas;                   /* a Sound Canvas: the instrument map is a parameter */
	char first_only[48];           /* Host MIDI's step for the first MIDI IN alone */
	scgui_settings_t settings;     /* scgui's: where the ROM sets are */
	scmachine_t *mc;
	scgui_profile_t kept;          /* the profile as the MACHINE page last kept it, taken at the next start */
	bool started;
	bool loading;                  /* a load's thread started, not yet joined */
	SCEMU_ATOMIC(bool) finished;         /* the load's thread has ended, not yet joined */
	/* what the machine is made of in place of files, owned until the load has taken it */
	uint8_t *given_state, *given_nvram, *given_card;
	size_t given_state_size, given_nvram_size, given_card_size;
	bool card_wanted;
	/* the floppy drive's disk as a project saved it, put there for the load of its state alone (the profile's startup
	 * disk given back once the load is done) */
	bool drive_given;
	char drive_disk[1024], startup_disk[1024];
	/* the view and what the editor keeps between sessions, the project's */
	char panel[8];
	bool editor_shown;
	char *kept_text;
	char pending[16];              /* what the MACHINE page asked for that waits for its call to end: restart, reset, or power
	                                * (a restart the power switch asked for) */
	char power_boot[4200];         /* switched on with the settings changed: "power 1"'s body, for the machine made again */
	/* a start with another medium, for that start alone (LIBRARY's Software): asked for (next_run "card" or "floppy",
	 * the editor then on next_tab), and the one the machine runs with (run_key, "" none) */
	char next_run[8], next_run_path[1024], next_tab[16];
	char run_key[8];
	/* LIBRARY's requests, made with the first window; the contents' player heard from the audio thread */
	scmedia_t *media;
	SCEMU_ATOMIC(sccont_t *) contents;
	int32_t *heard;
	/* the sound: the resampler, made and freed against the process under the lock */
	pthread_mutex_t lock;
	SCEMU_ATOMIC(bool) live;
	double host_rate;
	uint32_t max_frames;
	bool active;
	SCEMU_ATOMIC(bool) offline;          /* the host renders offline: a process call may wait for the load */
	resample_t *rs;
	float *out;
	int pairs, channels;
	uint32_t rate;
	SCEMU_ATOMIC(uint64_t) mframes;      /* machine frames rendered since the resampler was made */
	uint64_t hframes;              /* host frames delivered */
	double block_start;            /* the machine frame the current host block starts at */
	int32_t raw[SCEMU_MAX_OUTPUTS][SOURCE_BLOCK * 2];
	float staged[SOURCE_BLOCK * 2 * SCEMU_MAX_OUTPUTS];
	/* the input pairs (the SD-90's): the host's frames into a queue, converted to the machine's rate as it renders, the
	 * queue started with a block of silence where the rates differ so that it never runs dry */
	int in_pairs, in_channels;
	resample_t *in_rs;
	float *fifo;
	size_t fifo_cap, fifo_r, fifo_w;
	float in_staged[SOURCE_BLOCK * 2 * SCEMU_MAX_INPUTS];
	float in_conv[SOURCE_BLOCK * 2 * SCEMU_MAX_INPUTS];
	int32_t raw_in[SCEMU_MAX_INPUTS][SOURCE_BLOCK * 2];
	double params[PARAM_COUNT];
	SCEMU_ATOMIC(float) gain;
	SCEMU_ATOMIC(int) taken[PARAM_COUNT];  /* the settings the machine has (-1 not yet set), as the parameters last set them */
	/* what the machine sends during a process call: it comes a byte at a time and leaves as messages */
	const clap_process_t *proc;
	uint8_t arena[MIDI_OUT_ARENA];
	size_t arena_used;
	uint8_t msg[MIDI_OUT_ARENA];
	size_t msg_len, msg_want;
	uint8_t running;
	/* the volume turned in the window: the host hears at the next process or flush */
	SCEMU_ATOMIC(bool) knob_moved;
	/* the window, pumped by the host's timer, or on Windows by one of the plugin's own where the host has none */
	editor_window_t *window;
	bool gui, floating;
	uintptr_t parent;
	double scale;
	double host_scale;             /* the host's (set_scale), zero where it gave none */
	uint32_t width, height;        /* device pixels */
	clap_id timer;
	bool timer_on;
#ifdef _WIN32
	UINT_PTR windows_timer;
	instance *next_windows_timer;
#endif
	struct timespec t0;
	double ready_at, now;
	bool was_live;
	char run[1024];
	const char *files[4];
} instance_t;

static void logf_(instance_t *in, clap_log_severity severity, const char *fmt, ...)
{
	char msg[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	if (in->log)
		in->log->log(in->host, severity, msg);
	else
		fprintf(stderr, "scemu: %s\n", msg);
}

static void dirty(instance_t *in)
{
	if (in->host_state && in->host_state->mark_dirty)
		in->host_state->mark_dirty(in->host);
}

static char *copy_text(const char *s)
{
	if (!s)
		return NULL;
	char *out = (char *)malloc(strlen(s) + 1);
	if (out)
		strcpy(out, s);
	return out;
}

/* the parameters the model has, and the one at an index of theirs */
static bool param_has(const instance_t *in, int id)
{
	switch (id)
	{
	case PARAM_VOLUME: case PARAM_SENSING: return true;
	case PARAM_MAP: return in->canvas;
	case PARAM_USB: return scmachine_studio_canvas(in->info->name);
	case PARAM_PROTECT: return in->card_wanted;
	case PARAM_ANALOG: return in->info->analog_variant_count > 0;
	case PARAM_PORTS: return in->info->midi_input_count > 1;
	default: return false;
	}
}

/* a stepped parameter's top and a step's name: the table's, but the analog simulation's on a model whose stage has
 * several variants, where the steps are off and then each variant by the model's name for it */
static int param_top(const instance_t *in, int id)
{
	return id == PARAM_ANALOG && in->info->analog_variant_count > 1 ? in->info->analog_variant_count : (int)param_infos[id].max;
}

static const char *param_text(const instance_t *in, int id, int v)
{
	if (id == PARAM_PORTS)
		return v ? in->first_only : "Every port";
	return id == PARAM_ANALOG && v > 0 && in->info->analog_variant_count > 1 ? in->info->analog_variants[v - 1] : param_names[id][v];
}

/* the analog simulation's step: 0 off, n the stage on at its variant n - 1 */
static int analog_step(const instance_t *in)
{
	const int v = (int)(in->params[PARAM_ANALOG] + 0.5), top = in->info->analog_variant_count;
	return v < 0 || top < 1 ? 0 : v > top ? top : v;
}

static int param_at(const instance_t *in, uint32_t index)
{
	for (int id = 0; id < PARAM_COUNT; id++)
		if (param_has(in, id) && index-- == 0)
			return id;
	return -1;
}

/* ---------------------------------------------------------------- the profile */

/* a new instrument's: the defaults a new profile of scgui's has */
static void profile_defaults(instance_t *in, scgui_profile_t *p)
{
	memset(p, 0, sizeof(*p));
	p->cd_gain = -1;
	for (int k = 0; k < SCGUI_LEVELS; k++)
		p->levels[k] = -1;
	snprintf(p->model, sizeof(p->model), "%s", in->info->name);
	snprintf(p->name, sizeof(p->name), "%s", in->info->title);
	p->has_model = true;
	p->fix_timer_relink = (scemu_model_info(p->model)->fixes & SCEMU_FIX_TIMER_RELINK) != 0;
	p->fix_xfer_masked = (scemu_model_info(p->model)->fixes & SCEMU_FIX_XFER_MASKED) != 0;
	p->fix_dt1_dp = (scemu_model_info(p->model)->fixes & SCEMU_FIX_DT1_DP) != 0;
	p->volume = -1;
	p->usb = scemu_model_info(p->model)->usb;
	if (scmachine_sound_canvas(p->model))
		snprintf(p->reset, sizeof(p->reset), "gs");
}

/* the settings the parameters hold, written into a profile */
static void profile_from_params(const instance_t *in, scgui_profile_t *p)
{
	if (in->canvas)
		snprintf(p->map, sizeof(p->map), "%s", in->params[PARAM_MAP] > 0 ? map_words[(int)in->params[PARAM_MAP]] : "");
	p->no_sensing = in->params[PARAM_SENSING] < 0.5;
	if (param_has(in, PARAM_USB))
		p->usb = in->params[PARAM_USB] > 0.5;
	if (in->card_wanted)
		p->data_card_protect = in->params[PARAM_PROTECT] > 0.5;
	if (param_has(in, PARAM_ANALOG))
	{
		const int step = analog_step(in);
		p->no_analog = step == 0;
		if (step)
			snprintf(p->analog_variant, sizeof(p->analog_variant), "%s", step > 1 ? in->info->analog_variants[step - 1] : "");
	}
}

/* and the parameters set from a profile's */
static void params_from_profile(instance_t *in, const scgui_profile_t *p)
{
	in->params[PARAM_MAP] = 0;
	for (int n = 0; n < MAP_COUNT; n++)
		if (!strcmp(p->map, map_words[n]))
			in->params[PARAM_MAP] = n;
	in->params[PARAM_SENSING] = p->no_sensing ? 0 : 1;
	in->params[PARAM_USB] = p->usb ? 1 : 0;
	in->params[PARAM_PROTECT] = p->data_card_protect ? 1 : 0;
	int variant;
	scmachine_analog(p->model, p, false, &variant);
	in->params[PARAM_ANALOG] = p->no_analog ? 0 : variant + 1;
}

/* a path of the profile's made whole where it is a file's; "" stays "" */
static void whole_path(const scgui_profile_t *p, char *value, size_t size)
{
	char out[1024];
	scgui_profile_place(p, value, out, sizeof(out));
	snprintf(value, size, "%s", out);
}

/* a profile of scgui's taken into the plugin: its paths made whole, its memory and card files left to the caller */
static void profile_taken(scgui_profile_t *p)
{
	for (int n = 0; n < SCGUI_BOARDS; n++)
		whole_path(p, p->board[n], sizeof(p->board[n]));
	whole_path(p, p->pcm_card, sizeof(p->pcm_card));
	whole_path(p, p->rom, sizeof(p->rom));
	whole_path(p, p->roms, sizeof(p->roms));
	whole_path(p, p->boards, sizeof(p->boards));
	for (int f = 0; f < p->file_count; f++)
		whole_path(p, p->file[f].path, sizeof(p->file[f].path));
	for (int id = 0; id < SCGUI_SCSI_IDS; id++)
	{
		const char *colon = strchr(p->scsi[id], ':');
		if (!colon)
			continue;
		char kind[8], path[1024];
		snprintf(kind, sizeof(kind), "%.*s", (int)(colon - p->scsi[id]), p->scsi[id]);
		snprintf(path, sizeof(path), "%s", colon + 1);
		whole_path(p, path, sizeof(path));
		snprintf(p->scsi[id], sizeof(p->scsi[id]), "%s:%s", kind, path);
	}
	whole_path(p, p->floppy, sizeof(p->floppy));
	whole_path(p, p->system_disk, sizeof(p->system_disk));
	p->data_card[0] = 0;
	p->nvram[0] = 0;
	p->nvram_mame = false;
	p->path[0] = 0;
}

/* What a profile's boards are, by slot (the SR-JV80 and SRX sockets, then the PCM card), as a state keeps them: its
 * kind, number and header name, which find the image again where its file has moved. */
#define BOARD_SLOTS (SCGUI_BOARDS + 1)
typedef struct board_ids
{
	bool known[BOARD_SLOTS];
	scemu_board_info_t info[BOARD_SLOTS];
} board_ids_t;

static void board_path(const scgui_profile_t *p, int slot, char *out, size_t size)
{
	scgui_profile_place(p, slot < SCGUI_BOARDS ? p->board[slot] : p->pcm_card, out, size);
}

static bool is_file(const char *path)
{
	struct stat st;
	return path[0] && !stat(path, &st) && S_ISREG(st.st_mode);
}

static bool is_dir(const char *path)
{
	struct stat st;
	return path[0] && !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* the profile's paths on this computer: its own ROM and board folders where they are gone left to the settings', its
 * own ROM files where they are gone dropped, and each board whose file has moved found by its contents */
static void profile_found(instance_t *in, scgui_profile_t *p, const board_ids_t *ids)
{
	char path[1024];
	char *dirs[] = { p->rom, p->roms, p->boards };
	for (int n = 0; n < 3; n++)
	{
		scgui_profile_place(p, dirs[n], path, sizeof(path));
		if (dirs[n][0] && !is_dir(path))
			dirs[n][0] = 0;
	}
	for (int f = 0; f < p->file_count;)
	{
		scgui_profile_place(p, p->file[f].path, path, sizeof(path));
		if (is_file(path))
			f++;
		else
			p->file[f] = p->file[--p->file_count];
	}
	/* a floppy, a CD or a card the slot reads as a drive that is gone leaves its drive empty, and a system disk that is
	 * gone the drive to boot from */
	char *disks[] = { p->floppy, p->system_disk, p->data_card };
	for (int n = 0; n < (scemu_card_drive_kind(p->model) != SCEMU_MEDIUM_NONE ? 3 : 2); n++)
	{
		scgui_profile_place(p, disks[n], path, sizeof(path));
		if (disks[n][0] && !is_file(path))
		{
			logf_(in, CLAP_LOG_WARNING, "%s: %s is gone: left out", in->info->title, path);
			disks[n][0] = 0;
		}
	}
	for (int id = 0; id < SCGUI_SCSI_IDS; id++)
		if (!strncmp(p->scsi[id], "cd:", 3))
		{
			scgui_profile_place(p, p->scsi[id] + 3, path, sizeof(path));
			if (!is_file(path))
			{
				logf_(in, CLAP_LOG_WARNING, "%s: %s is gone: the CD-ROM drive left empty", in->info->title, path);
				snprintf(p->scsi[id], sizeof(p->scsi[id]), "cd");
			}
		}
	char own[1024], settings[1024];
	scgui_profile_board_dir(p, &in->settings, own, sizeof(own));
	scgui_settings_board_dir(&in->settings, settings, sizeof(settings));
	for (int slot = 0; slot < BOARD_SLOTS; slot++)
	{
		board_path(p, slot, path, sizeof(path));
		if (!path[0] || is_file(path) || !ids || !ids->known[slot])
			continue;
		char found[1024];
		if (scmachine_find_board(own, 3, &ids->info[slot], found, sizeof(found))
		    || scmachine_find_board(settings, 3, &ids->info[slot], found, sizeof(found)))
		{
			logf_(in, CLAP_LOG_INFO, "%s: %s found again at %s", in->info->title, path, found);
			if (slot < SCGUI_BOARDS)
				snprintf(p->board[slot], sizeof(p->board[slot]), "%s", found);
			else
				snprintf(p->pcm_card, sizeof(p->pcm_card), "%s", found);
		}
	}
}

/* ---------------------------------------------------------------- the machine */

/* the load joined: the profile's startup disk in place of the disk the project's drive held */
static void drive_taken(instance_t *in)
{
	if (!in->drive_given)
		return;
	snprintf(in->mc->profile.floppy, sizeof(in->mc->profile.floppy), "%s", in->startup_disk);
	in->drive_given = false;
}

/* the profile the machine is, its startup disk the profile's while a load holds the project's drive's */
static scgui_profile_t running_profile(const instance_t *in)
{
	scgui_profile_t p = in->mc->profile;
	if (in->drive_given)
		snprintf(p.floppy, sizeof(p.floppy), "%s", in->startup_disk);
	return p;
}

static void given_free(instance_t *in)
{
	free(in->given_state);
	free(in->given_nvram);
	free(in->given_card);
	in->given_state = in->given_nvram = in->given_card = NULL;
	in->given_state_size = in->given_nvram_size = in->given_card_size = 0;
}

/* on the loading thread: the main thread is asked to take the machine over */
static void machine_finished(void *user)
{
	instance_t *in = (instance_t *)user;
	atomic_store(&in->finished, true);
	in->host->request_callback(in->host);
}

/* a sample played from LIBRARY's contents, where the player goes into one of the machine's inputs: into it, as it
 * renders */
static bool machine_audition(void *user, int32_t *pair, size_t frames, uint32_t rate)
{
	sccont_t *c = atomic_load(&((instance_t *)user)->contents);
	if (!sccont_sounding(c))
		return false;
	memset(pair, 0, frames * 2 * sizeof(*pair));
	sccont_mix(c, pair, frames, rate);
	return true;
}

/* ---------------------------------------------------------------- LIBRARY */

/* The media library's index, one for every instance in the process as scgui has one, made with the first window open
 * and gone with the last: an instance without a window walks no folder.  On the hosts' main thread */
static pthread_mutex_t index_lock = PTHREAD_MUTEX_INITIALIZER;
static sclib_t *index_shared;
static int index_users;

static sclib_t *index_take(void)
{
	pthread_mutex_lock(&index_lock);
	if (!index_shared)
		index_shared = sclib_create(NULL);
	if (index_shared)
		index_users++;
	sclib_t *lib = index_shared;
	pthread_mutex_unlock(&index_lock);
	return lib;
}

static void index_give(void)
{
	pthread_mutex_lock(&index_lock);
	sclib_t *gone = --index_users == 0 ? index_shared : NULL;
	if (gone)
		index_shared = NULL;
	pthread_mutex_unlock(&index_lock);
	sclib_destroy(gone);
}

static const scgui_profile_t *media_profile(void *user)
{
	return &((instance_t *)user)->mc->profile;
}

/* A medium the running machine took from LIBRARY, kept in the project as its settings are: a disc and a PCM card by
 * their paths, a card the slot reads as a drive (SmartMedia) by its path, written in place; a DATA card's
 * contents are the project's own, its file only read */
static void media_kept(void *user, const char *slot, int id, const char *value)
{
	instance_t *in = (instance_t *)user;
	if (!strcmp(slot, "cd"))
		snprintf(in->kept.scsi[id], sizeof(in->kept.scsi[id]), "%s", value);
	else if (!strcmp(slot, "pcm"))
		snprintf(in->kept.pcm_card, sizeof(in->kept.pcm_card), "%s", value);
	else if (scemu_card_drive_kind(in->info->name) != SCEMU_MEDIUM_NONE)
		snprintf(in->kept.data_card, sizeof(in->kept.data_card), "%s", value);
	else
		/* (the running profile without the file too, as the settings are: no change waits for APPLY) */
		in->mc->profile.data_card[0] = 0;
	dirty(in);
}

/* "run card|floppy": the machine started again with that card in the slot or that disk in the floppy drive (and so
 * no instant boot), for that start alone; the project's settings unchanged */
static const char *media_run(void *user, const char *slot, const char *path, const char *tab)
{
	instance_t *in = (instance_t *)user;
	snprintf(in->next_run, sizeof(in->next_run), "%s", slot);
	snprintf(in->next_run_path, sizeof(in->next_run_path), "%s", path);
	snprintf(in->next_tab, sizeof(in->next_tab), "%s", tab);
	snprintf(in->pending, sizeof(in->pending), "run");
	return NULL;
}

/* LIBRARY's state made for the window: the requests' threads (once), the shared index and its folders */
static void media_open(instance_t *in)
{
	if (!in->media)
	{
		const scmedia_ops_t ops = { in, media_profile, media_kept, media_run };
		in->media = scmedia_create(in->mc, &in->settings, &ops);
		if (!in->media)
			return;
		atomic_store(&in->contents, scmedia_contents(in->media));
	}
	if (!scmedia_library(in->media))
	{
		scmedia_set_library(in->media, index_take());
		scmedia_roots(in->media);
	}
}

/* the window gone: the index given back, the contents' image closed and its sample let go */
static void media_close(instance_t *in)
{
	if (!in->media || !scmedia_library(in->media))
		return;
	sccont_play(scmedia_contents(in->media), -1);
	sccont_view(scmedia_contents(in->media), NULL, false);
	scmedia_set_library(in->media, NULL);
	index_give();
}

/* the first pair's share of a sample played from LIBRARY's contents, at the host's rate: while the machine is off or
 * booting, and while it runs where the player goes to the sound card (else the machine took it into an input) */
static void audition(instance_t *in, const clap_process_t *p, bool on)
{
	sccont_t *c = atomic_load(&in->contents);
	if (!in->heard || !sccont_sounding(c) || (on && in->mc->player.to >= 0) || !p->audio_outputs_count)
		return;
	clap_audio_buffer_t *b = &p->audio_outputs[0];
	if (!b->data32 || b->channel_count < 2 || !b->data32[0] || !b->data32[1])
		return;
	const uint32_t frames = p->frames_count < in->max_frames ? p->frames_count : in->max_frames;
	memset(in->heard, 0, (size_t)frames * 2 * sizeof(*in->heard));
	sccont_mix(c, in->heard, frames, (uint32_t)(in->host_rate + 0.5));
	const float scale = atomic_load(&in->gain) * (1.0f / 8388608);
	for (uint32_t k = 0; k < frames; k++)
	{
		b->data32[0][k] += (float)in->heard[2 * k] * scale;
		b->data32[1][k] += (float)in->heard[2 * k + 1] * scale;
	}
}

static void midi_out(void *user, int port, const uint8_t *bytes, size_t count);
static size_t source(void *user, const float **frames, size_t want);
static size_t in_source(void *user, const float **frames, size_t want);

/* a setting the parameters hold given to the machine, where it has not got it; the machine's lock held */
static void machine_param(instance_t *in, int id)
{
	if (!param_has(in, id) || id == PARAM_VOLUME || id == PARAM_PORTS || !scmachine_ready(in->mc))
		return;
	const int v = (int)in->params[id];
	if (atomic_load(&in->taken[id]) == v)
		return;
	scemu_t *m = in->mc->m;
	switch (id)
	{
	case PARAM_MAP: scemu_set_map(m, (scemu_map_t)v); break;
	case PARAM_SENSING: scemu_set_active_sensing(m, v != 0); break;
	case PARAM_USB: scemu_set_computer_switch(m, v ? SCEMU_COMPUTER_MAC : SCEMU_COMPUTER_MIDI); break;
	case PARAM_PROTECT:
		if (scemu_has_data_card(m))
			scemu_set_data_card_protect(m, v != 0);
		break;
	case PARAM_ANALOG:
		scemu_set_analog(m, analog_step(in) > 0, analog_step(in) ? analog_step(in) - 1 : 0);
		break;
	}
	atomic_store(&in->taken[id], v);
}

/* An instrument's input lead, in host frames, where its input converts: a host block's, and never less than what both
 * converters pull ahead of what they make, by a block of the source's and the filter's half length each, the output's
 * counted at the machine's lowest rate (32 kHz), which a short block does not cover */
static size_t input_lead(const instance_t *in)
{
	const size_t block = (size_t)in->max_frames + 128, pull = 128 + (size_t)(160.0 * in->host_rate / 32000 + 0.999);
	return block > pull ? block : pull;
}

/* the resampler for the machine's rate and the host's, once both are known; the machine then sounds */
static void sound_start(instance_t *in)
{
	if (!in->active || !scmachine_ready(in->mc))
		return;
	pthread_mutex_lock(&in->lock);
	if (atomic_load(&in->live))
	{
		pthread_mutex_unlock(&in->lock);
		return;
	}
	in->rate = in->mc->rate;
	resample_close(in->rs);
	free(in->out);
	in->rs = resample_open(in->rate, (uint32_t)(in->host_rate + 0.5), in->channels, source, in);
	in->out = (float *)malloc((size_t)in->max_frames * in->channels * sizeof(float));
	atomic_store(&in->mframes, 0);
	in->hframes = 0;
	bool inputs = true;
	if (in->in_pairs)
	{
		resample_close(in->in_rs);
		free(in->fifo);
		in->in_rs = resample_open((uint32_t)(in->host_rate + 0.5), in->rate, in->in_channels, in_source, in);
		in->fifo_cap = (size_t)in->max_frames * 8 + 4096;
		in->fifo = (float *)calloc(in->fifo_cap * in->in_channels, sizeof(float));
		in->fifo_r = 0;
		in->fifo_w = (uint32_t)(in->host_rate + 0.5) == in->rate ? 0 : input_lead(in);
		inputs = in->in_rs && in->fifo;
	}
	if (in->rs && in->out && inputs)
		atomic_store(&in->live, true);
	else
		logf_(in, CLAP_LOG_ERROR, "%s: cannot convert %u Hz to %.0f Hz", in->info->title, in->rate, in->host_rate);
	pthread_mutex_unlock(&in->lock);
}

static void sound_stop(instance_t *in)
{
	pthread_mutex_lock(&in->lock);
	atomic_store(&in->live, false);
	resample_close(in->rs);
	in->rs = NULL;
	free(in->out);
	in->out = NULL;
	resample_close(in->in_rs);
	in->in_rs = NULL;
	free(in->fifo);
	in->fifo = NULL;
	pthread_mutex_unlock(&in->lock);
}

/* the load joined, once ended: the given images freed, the machine set to the parameters and sounding */
static void machine_take(instance_t *in)
{
	if (!atomic_exchange(&in->finished, false))
		return;
	scmachine_join(in->mc);
	in->loading = false;
	drive_taken(in);
	given_free(in);
	if (!scmachine_ready(in->mc))
	{
		logf_(in, CLAP_LOG_WARNING, "%s: %s", in->info->title, in->mc->progress);
		return;
	}
	pthread_mutex_lock(&in->mc->lock);
	for (int id = 0; id < PARAM_COUNT; id++)
		machine_param(in, id);
	pthread_mutex_unlock(&in->mc->lock);
	sound_start(in);
	if (in->power_boot[0])
	{
		char on[sizeof(in->power_boot) + 16];
		snprintf(on, sizeof(on), "power 1\n%s", in->power_boot);
		in->power_boot[0] = 0;
		free(scmachine_request(in->mc, "power 0"));
		free(scmachine_request(in->mc, on));
	}
}

/* the machine of mc->profile loaded on its own thread, of the given images where there are any */
static void machine_start(instance_t *in, bool reset)
{
	scmachine_t *mc = in->mc;
	char err[2048];
	in->started = true;
	for (int id = 0; id < PARAM_COUNT; id++)
		atomic_store(&in->taken[id], -1);
	profile_from_params(in, &mc->profile);
	if (!scmachine_plan(mc, err, sizeof(err)))
	{
		logf_(in, CLAP_LOG_WARNING, "%s: %s", in->info->title, err);
		scmachine_progress(mc, "%s", err);
		atomic_store(&mc->phase, SCMACHINE_FAILED);
		scemu_editor_config(mc->profile.model, NULL, 0, mc->run, sizeof(mc->run));
		return;
	}
	mc->given = (scmachine_given_t){ in->given_state, in->given_nvram, in->given_card, in->given_state_size,
	                                 in->given_nvram_size, in->given_card_size, in->card_wanted };
	in->loading = true;
	scmachine_start(mc, reset);
}

/* the machine stopped and closed, its load waited for */
static void machine_stop(instance_t *in)
{
	sound_stop(in);
	if (in->loading)
	{
		scmachine_join(in->mc);
		atomic_store(&in->finished, false);
		in->loading = false;
	}
	drive_taken(in);
	scmachine_close(in->mc);
	in->started = false;
}

/* started again with the kept profile, its memory (the settings wanted written into it) and card carried over (none
 * of them with `reset`) */
static void machine_restart(instance_t *in, bool reset)
{
	given_free(in);
	if (!reset && scmachine_ready(in->mc))
	{
		scmachine_apply_wanted(in->mc);
		in->given_nvram = scmachine_nvram(in->mc, &in->given_nvram_size);
		in->given_card = scmachine_card(in->mc, &in->given_card_size);
	}
	machine_stop(in);
	in->mc->profile = in->kept;
	/* a start with another medium, for this start alone */
	in->run_key[0] = 0;
	if (in->next_run[0])
	{
		if (!strcmp(in->next_run, "card"))
			snprintf(in->mc->profile.data_card, sizeof(in->mc->profile.data_card), "%s", in->next_run_path);
		else
		{
			snprintf(in->mc->profile.floppy, sizeof(in->mc->profile.floppy), "%s", in->next_run_path);
			in->mc->profile.system_disk[0] = 0;
		}
		snprintf(in->run_key, sizeof(in->run_key), "%s", in->next_run);
		in->next_run[0] = 0;
	}
	machine_start(in, reset);
	dirty(in);
}

/* ---------------------------------------------------------------- MIDI out */

static int midi_outs(const instance_t *in)
{
	return in->info->midi_output_count;
}

static void push_message(instance_t *in, int port, const uint8_t *bytes, size_t count)
{
	const clap_process_t *p = in->proc;
	if (!p || !p->out_events || !count)
		return;
	if (port < 0 || port >= midi_outs(in))
		port = 0;
	double t = ((double)atomic_load(&in->mframes) - in->block_start) * in->host_rate / in->rate;
	uint32_t time = t <= 0 ? 0 : (uint32_t)t;
	if (p->frames_count && time >= p->frames_count)
		time = p->frames_count - 1;
	if (bytes[0] == 0xf0)
	{
		if (in->arena_used + count > sizeof in->arena)
			return;
		clap_event_midi_sysex_t e;
		memset(&e, 0, sizeof e);
		e.header.size = sizeof e;
		e.header.time = time;
		e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
		e.header.type = CLAP_EVENT_MIDI_SYSEX;
		e.port_index = (uint16_t)port;
		memcpy(in->arena + in->arena_used, bytes, count);
		e.buffer = in->arena + in->arena_used;
		e.size = (uint32_t)count;
		in->arena_used += count;
		p->out_events->try_push(p->out_events, &e.header);
		return;
	}
	clap_event_midi_t e;
	memset(&e, 0, sizeof e);
	e.header.size = sizeof e;
	e.header.time = time;
	e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	e.header.type = CLAP_EVENT_MIDI;
	e.port_index = (uint16_t)port;
	memcpy(e.data, bytes, count > 3 ? 3 : count);
	p->out_events->try_push(p->out_events, &e.header);
}

/* the machine's MIDI OUT, a byte at a time: running status resolved, a sysex collected up to its F7, real-time bytes
 * passed in between; the active sensing left out, as a host has no use for it */
static void midi_out(void *user, int port, const uint8_t *bytes, size_t count)
{
	instance_t *in = (instance_t *)user;
	for (size_t k = 0; k < count; k++)
	{
		uint8_t b = bytes[k];
		if (b >= 0xf8)
		{
			if (b != 0xfe)
				push_message(in, port, &b, 1);
			continue;
		}
		if (b == 0xf7)
		{
			if (in->msg_len && in->msg[0] == 0xf0 && in->msg_len < sizeof in->msg)
			{
				in->msg[in->msg_len++] = b;
				push_message(in, port, in->msg, in->msg_len);
			}
			in->msg_len = in->msg_want = 0;
			continue;
		}
		if (b & 0x80)
		{
			in->msg_len = 0;
			in->msg[in->msg_len++] = b;
			in->msg_want = b == 0xf0 ? 0 : (size_t)midi_message_length(b);
			in->running = b < 0xf0 ? b : 0;
		}
		else if (!in->msg_len)
		{
			if (!in->running)
				continue;
			in->msg[in->msg_len++] = in->running;
			in->msg_want = (size_t)midi_message_length(in->running);
			if (in->msg_len < sizeof in->msg)
				in->msg[in->msg_len++] = b;
		}
		else if (in->msg_len < sizeof in->msg)
			in->msg[in->msg_len++] = b;
		if (in->msg_want && in->msg_len >= in->msg_want)
		{
			push_message(in, port, in->msg, in->msg_len);
			in->msg_len = 0;
		}
	}
}

/* ---------------------------------------------------------------- parameters */

static double clamp_param(int id, double value)
{
	if (value < param_infos[id].min)
		value = param_infos[id].min;
	if (value > param_infos[id].max)
		value = param_infos[id].max;
	if (param_infos[id].flags & CLAP_PARAM_IS_STEPPED)
		value = (double)(long)(value + 0.5);
	return value;
}

/* the volume's gain: the knob's place (host/volume.h) at value * 127, continuous */
static float volume_gain(const instance_t *in, double value)
{
	return (float)scemu_volume_gain(in->info->name, value * SCEMU_VOLUME_TOP);
}

/* a parameter's value taken; the machine's map follows where the machine's lock is held (`machine`) */
static void apply_param(instance_t *in, int id, double value, bool machine)
{
	if (id < 0 || id >= PARAM_COUNT || !param_has(in, id))
		return;
	value = clamp_param(id, value);
	in->params[id] = value;
	if (id == PARAM_VOLUME)
		atomic_store(&in->gain, volume_gain(in, value));
	else if (machine)
		machine_param(in, id);
}

static void report_knob(instance_t *in, const clap_output_events_t *out)
{
	if (!out || !atomic_load(&in->knob_moved))
		return;
	atomic_store(&in->knob_moved, false);
	clap_event_param_gesture_t g;
	memset(&g, 0, sizeof g);
	g.header.size = sizeof g;
	g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	g.header.type = CLAP_EVENT_PARAM_GESTURE_BEGIN;
	g.param_id = PARAM_VOLUME;
	out->try_push(out, &g.header);
	clap_event_param_value_t e;
	memset(&e, 0, sizeof e);
	e.header.size = sizeof e;
	e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	e.header.type = CLAP_EVENT_PARAM_VALUE;
	e.param_id = PARAM_VOLUME;
	e.note_id = -1;
	e.port_index = -1;
	e.channel = -1;
	e.key = -1;
	e.value = in->params[PARAM_VOLUME];
	out->try_push(out, &e.header);
	g.header.type = CLAP_EVENT_PARAM_GESTURE_END;
	out->try_push(out, &g.header);
}

/* ---------------------------------------------------------------- rendering */

/* the resampler's source: a pull of machine frames, every pair interleaved, scaled to float by the 24-bit full scale
 * and the volume; the machine's lock held by the process call */
static size_t source(void *user, const float **frames, size_t want)
{
	instance_t *in = (instance_t *)user;
	size_t n = SOURCE_BLOCK;
	if (want && want < n)
		n = want;
	int32_t *out[SCEMU_MAX_OUTPUTS] = { NULL };
	for (int p = 0; p < in->pairs; p++)
		out[p] = in->raw[p];
	const int32_t *ins[SCEMU_MAX_INPUTS] = { NULL };
	if (in->in_rs)
	{
		const size_t got = resample_read(in->in_rs, in->in_conv, n);
		for (int p = 0; p < in->in_pairs; p++)
		{
			for (size_t k = 0; k < 2 * n; k++)
			{
				const float f = k / 2 < got ? in->in_conv[(k / 2) * in->in_channels + 2 * p + (k & 1)] : 0;
				const float c = f > 1 ? 1 : f < -1 ? -1 : f;
				in->raw_in[p][k] = (int32_t)(c * 8388607);
			}
			ins[p] = in->raw_in[p];
		}
	}
	scmachine_render(in->mc, out, ins, n);
	const float scale = atomic_load(&in->gain) * (1.0f / 8388608);
	for (size_t k = 0; k < n; k++)
		for (int p = 0; p < in->pairs; p++)
		{
			in->staged[k * in->channels + 2 * p] = (float)in->raw[p][2 * k] * scale;
			in->staged[k * in->channels + 2 * p + 1] = (float)in->raw[p][2 * k + 1] * scale;
		}
	atomic_fetch_add(&in->mframes, n);
	*frames = in->staged;
	return n;
}

/* the input converter's source: the host's frames as they were queued, silence where the queue is dry */
static size_t in_source(void *user, const float **frames, size_t want)
{
	instance_t *in = (instance_t *)user;
	size_t n = SOURCE_BLOCK;
	if (want && want < n)
		n = want;
	const size_t have = in->fifo_w - in->fifo_r;
	for (size_t k = 0; k < n; k++)
		for (int c = 0; c < in->in_channels; c++)
			in->in_staged[k * in->in_channels + c] = k < have ? in->fifo[((in->fifo_r + k) % in->fifo_cap) * in->in_channels + c] : 0;
	in->fifo_r += n < have ? n : have;
	*frames = in->in_staged;
	return n;
}

/* the host's input buffers of a block onto the queue */
static void queue_inputs(instance_t *in, const clap_process_t *p, uint32_t frames)
{
	if (!in->fifo)
		return;
	for (uint32_t k = 0; k < frames && in->fifo_w - in->fifo_r < in->fifo_cap; k++)
	{
		float *at = in->fifo + (in->fifo_w % in->fifo_cap) * in->in_channels;
		for (int pair = 0; pair < in->in_pairs; pair++)
		{
			const clap_audio_buffer_t *b = (uint32_t)pair < p->audio_inputs_count ? &p->audio_inputs[pair] : NULL;
			for (int c = 0; c < 2; c++)
				at[2 * pair + c] = b && b->data32 && (uint32_t)c < b->channel_count && b->data32[c] ? b->data32[c][k] : 0;
		}
		in->fifo_w++;
	}
}

/* a host offset onto the machine's clock, relative to its next render */
static uint32_t machine_offset(const instance_t *in, uint32_t time)
{
	double at = in->block_start + (double)time * in->rate / in->host_rate - (double)atomic_load(&in->mframes);
	return at <= 0 ? 0 : (uint32_t)(at + 0.5);
}

/* a message from the host to the machine, and to the editor, which follows what the machine hears; with PARAM_PORTS
 * set, the first MIDI IN's alone */
static void to_machine(instance_t *in, int port, const uint8_t *bytes, size_t count, uint32_t time)
{
	if (port < 0 || port >= in->info->midi_input_count || !count || (port > 0 && in->params[PARAM_PORTS] > 0.5))
		return;
	scmachine_midi_hold(in->mc, port, bytes, count, machine_offset(in, time));
	if (port < SCMACHINE_PORTS)
		scmachine_queue_put(&in->mc->heard[port], bytes, count);
}

/* an event of the host's; the machine's lock held where `machine` */
static void take_event(instance_t *in, const clap_event_header_t *h, bool machine)
{
	if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
		return;
	switch (h->type)
	{
	case CLAP_EVENT_PARAM_VALUE:
	{
		const clap_event_param_value_t *e = (const clap_event_param_value_t *)h;
		apply_param(in, param_of(e->param_id), e->value, machine);
		break;
	}
	case CLAP_EVENT_MIDI:
	{
		const clap_event_midi_t *e = (const clap_event_midi_t *)h;
		if (machine)
			to_machine(in, e->port_index, e->data, (size_t)midi_message_length(e->data[0]), h->time);
		break;
	}
	case CLAP_EVENT_MIDI_SYSEX:
	{
		const clap_event_midi_sysex_t *e = (const clap_event_midi_sysex_t *)h;
		if (machine && e->buffer)
			to_machine(in, e->port_index, e->buffer, e->size, h->time);
		break;
	}
	case CLAP_EVENT_NOTE_ON:
	case CLAP_EVENT_NOTE_OFF:
	case CLAP_EVENT_NOTE_CHOKE:
	{
		/* the MIDI dialect is what the ports ask for; a host that sends note events anyway gets them as channel
		 * messages */
		const clap_event_note_t *e = (const clap_event_note_t *)h;
		if (!machine || e->channel < 0 || e->key < 0)
			break;
		const int v = (int)(e->velocity * 127 + 0.5);
		const uint8_t msg[3] = { (uint8_t)((h->type == CLAP_EVENT_NOTE_ON ? 0x90 : 0x80) | (e->channel & 15)),
		                         (uint8_t)(e->key & 127), (uint8_t)(h->type == CLAP_EVENT_NOTE_ON ? (v ? v : 1) : 64) };
		to_machine(in, e->port_index < 0 ? 0 : e->port_index, msg, 3, h->time);
		break;
	}
	default:
		break;
	}
}

static void silence(const clap_process_t *p)
{
	for (uint32_t port = 0; port < p->audio_outputs_count; port++)
	{
		clap_audio_buffer_t *b = &p->audio_outputs[port];
		for (uint32_t ch = 0; ch < b->channel_count; ch++)
		{
			if (b->data32 && b->data32[ch])
				memset(b->data32[ch], 0, p->frames_count * sizeof(float));
			if (b->data64 && b->data64[ch])
				memset(b->data64[ch], 0, p->frames_count * sizeof(double));
		}
		b->constant_mask = 0;
	}
}

static void params_only(instance_t *in, const clap_process_t *p)
{
	const uint32_t n = p->in_events ? p->in_events->size(p->in_events) : 0;
	for (uint32_t k = 0; k < n; k++)
	{
		const clap_event_header_t *h = p->in_events->get(p->in_events, k);
		if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
			take_event(in, h, false);
	}
}

/* rendering offline: the load waited for and taken over here, as no time is lost waiting */
static void offline_wait(instance_t *in)
{
	while (in->loading && !atomic_load(&in->finished))
	{
		struct timespec ms = { 0, 1000000 };
		nanosleep(&ms, NULL);
	}
	machine_take(in);
}

/* the machine's rate changed as it rendered (the XV-5080's master frequency): both
 * converters from here at the new one (a pass-through's taken up, or given back where the rates meet again), and the
 * machine's lead over the host's frames, by which MIDI is placed, kept in time; an input that starts converting
 * queued as far ahead as one converting from the start.  Nothing is allocated: the converters were made with the
 * sound. */
static void rate_follow(instance_t *in)
{
	const uint32_t rate = in->mc->rate;
	if (!rate || rate == in->rate)
		return;
	const double lead = (double)atomic_load(&in->mframes) - (double)in->hframes * in->rate / in->host_rate;
	const uint32_t host = (uint32_t)(in->host_rate + 0.5);
	if (!resample_set_rates(in->rs, rate, host))
		logf_(in, CLAP_LOG_ERROR, "%s: no converter for %u Hz to %u Hz: the machine plays at the wrong pitch", in->info->title,
		      rate, host);
	const bool passed = in->in_rs && !resample_converts(in->in_rs);
	if (!resample_set_rates(in->in_rs, host, rate))
		logf_(in, CLAP_LOG_ERROR, "%s: no converter for its input at %u Hz", in->info->title, rate);
	const size_t mark = input_lead(in);
	if (passed && resample_converts(in->in_rs) && in->fifo)
		for (; in->fifo_w - in->fifo_r < mark && in->fifo_w - in->fifo_r < in->fifo_cap; in->fifo_w++)
			memset(in->fifo + (in->fifo_w % in->fifo_cap) * in->in_channels, 0, in->in_channels * sizeof(float));
	atomic_store(&in->mframes, lead > 0 ? (uint64_t)(lead * rate / in->rate + 0.5) : 0);
	in->hframes = 0;
	in->rate = rate;
}

static clap_process_status plugin_process(const clap_plugin_t *plugin, const clap_process_t *p)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	silence(p);
	if (atomic_load(&in->offline) && !atomic_load(&in->live) && in->loading)
		offline_wait(in);
	report_knob(in, p->out_events);
	/* switched off or booting from the panel, or the load not done: silence, and what comes on MIDI is lost */
	if (!atomic_load(&in->live) || atomic_load(&in->mc->power) != SCMACHINE_ON || pthread_mutex_trylock(&in->lock) != 0)
	{
		audition(in, p, false);
		params_only(in, p);
		return CLAP_PROCESS_CONTINUE;
	}
	if (!in->rs || !in->out)
	{
		pthread_mutex_unlock(&in->lock);
		audition(in, p, false);
		params_only(in, p);
		return CLAP_PROCESS_CONTINUE;
	}
	scmachine_t *mc = in->mc;
	pthread_mutex_lock(&mc->lock);
	in->block_start = (double)in->hframes * in->rate / in->host_rate;
	in->proc = p;
	in->arena_used = 0;
	scmachine_take_editor(mc);
	const uint32_t n = p->in_events ? p->in_events->size(p->in_events) : 0;
	for (uint32_t k = 0; k < n; k++)
		take_event(in, p->in_events->get(p->in_events, k), true);
	uint32_t frames = p->frames_count;
	if (frames > in->max_frames)
		frames = in->max_frames;
	queue_inputs(in, p, frames);
	const size_t made = resample_read(in->rs, in->out, frames);
	in->proc = NULL;
	pthread_mutex_unlock(&mc->lock);
	for (uint32_t port = 0; port < p->audio_outputs_count && (int)port < in->pairs; port++)
	{
		clap_audio_buffer_t *b = &p->audio_outputs[port];
		if (!b->data32 || b->channel_count < 2)
			continue;
		for (size_t k = 0; k < made; k++)
		{
			b->data32[0][k] = in->out[k * in->channels + 2 * port];
			b->data32[1][k] = in->out[k * in->channels + 2 * port + 1];
		}
	}
	in->hframes += frames;
	rate_follow(in);
	pthread_mutex_unlock(&in->lock);
	audition(in, p, true);
	return CLAP_PROCESS_CONTINUE;
}

/* ---------------------------------------------------------------- lifetime */

static bool plugin_init(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	in->log = (const clap_host_log_t *)in->host->get_extension(in->host, CLAP_EXT_LOG);
	in->host_params = (const clap_host_params_t *)in->host->get_extension(in->host, CLAP_EXT_PARAMS);
	in->host_gui = (const clap_host_gui_t *)in->host->get_extension(in->host, CLAP_EXT_GUI);
	in->host_timer = (const clap_host_timer_support_t *)in->host->get_extension(in->host, CLAP_EXT_TIMER_SUPPORT);
	in->host_state = (const clap_host_state_t *)in->host->get_extension(in->host, CLAP_EXT_STATE);
	char err[1024] = "";
	scgui_settings_load(&in->settings, err, sizeof(err));
	roms_found_take(in->settings.rom_found);
	snprintf(in->panel, sizeof(in->panel), "%s", in->settings.panel[0] ? in->settings.panel : "full");
	in->editor_shown = true;
	in->mc = (scmachine_t *)calloc(1, sizeof(*in->mc));
	if (!in->mc)
		return false;
	const scmachine_hooks_t hooks = { .user = in, .midi_out = midi_out, .finished = machine_finished, .audition = machine_audition };
	scmachine_init(in->mc, &in->settings, &hooks);
	in->mc->keeps_memory = true;
	profile_defaults(in, &in->kept);
	in->mc->profile = in->kept;
	in->card_wanted = in->info->sockets.data_card && strcmp(in->info->sockets.data_card_kind, "SmartMedia");
	return true;
}

static void gui_destroy(const clap_plugin_t *plugin);

static void plugin_destroy(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (in->gui)
		gui_destroy(plugin);
	media_close(in);
	if (in->mc)
	{
		machine_stop(in);
		atomic_store(&in->contents, (sccont_t *)NULL);
		scmedia_destroy(in->media);
		scmachine_free(in->mc);
		free(in->mc);
	}
	free(in->heard);
	given_free(in);
	free(in->kept_text);
	pthread_mutex_destroy(&in->lock);
	free(in);
}

static bool plugin_activate(const clap_plugin_t *plugin, double sample_rate, uint32_t min_frames, uint32_t max_frames)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	(void)min_frames;
	if (in->active && (in->host_rate != sample_rate || in->max_frames < max_frames))
		sound_stop(in);
	in->host_rate = sample_rate;
	in->max_frames = max_frames;
	in->active = true;
	int32_t *heard = (int32_t *)realloc(in->heard, (size_t)max_frames * 2 * sizeof(*heard));
	if (!heard)
		free(in->heard);
	in->heard = heard;
	if (!in->started)
		machine_start(in, false);
	machine_take(in);
	sound_start(in);
	return true;
}

static void plugin_deactivate(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	in->active = false;
	sound_stop(in);
	/* the machine stays: it keeps its state and the next activation is instant */
}

static bool plugin_start_processing(const clap_plugin_t *plugin) { (void)plugin; return true; }
static void plugin_stop_processing(const clap_plugin_t *plugin) { (void)plugin; }

static void plugin_reset(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (!atomic_load(&in->live))
		return;
	pthread_mutex_lock(&in->mc->lock);
	for (int port = 0; port < in->info->midi_input_count; port++)
		for (int ch = 0; ch < 16; ch++)
		{
			const uint8_t off[] = { (uint8_t)(0xb0 | ch), 0x40, 0, 0x7b, 0, 0x78, 0 };
			scmachine_midi_hold(in->mc, port, off, sizeof off, 0);
		}
	pthread_mutex_unlock(&in->mc->lock);
	pthread_mutex_lock(&in->lock);
	if (in->rs)
		resample_reset(in->rs);
	pthread_mutex_unlock(&in->lock);
}

static void plugin_on_main_thread(const clap_plugin_t *plugin)
{
	machine_take((instance_t *)plugin->plugin_data);
}

/* ---------------------------------------------------------------- audio and note ports */

static uint32_t audio_ports_count(const clap_plugin_t *plugin, bool is_input)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	return (uint32_t)(is_input ? in->info->input_count : in->info->output_count);
}

static bool audio_ports_get(const clap_plugin_t *plugin, uint32_t index, bool is_input, clap_audio_port_info_t *info)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (index >= audio_ports_count(plugin, is_input))
		return false;
	info->id = index;
	snprintf(info->name, sizeof info->name, "%s", is_input ? in->info->inputs[index].name : in->info->outputs[index].name);
	info->flags = index == 0 ? CLAP_AUDIO_PORT_IS_MAIN : 0;
	info->channel_count = 2;
	info->port_type = CLAP_PORT_STEREO;
	info->in_place_pair = CLAP_INVALID_ID;
	return true;
}

static const clap_plugin_audio_ports_t audio_ports_ext = { audio_ports_count, audio_ports_get };

static uint32_t note_ports_count(const clap_plugin_t *plugin, bool is_input)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	return (uint32_t)(is_input ? in->info->midi_input_count : in->info->midi_output_count);
}

static bool note_ports_get(const clap_plugin_t *plugin, uint32_t index, bool is_input, clap_note_port_info_t *info)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (index >= note_ports_count(plugin, is_input))
		return false;
	info->id = index;
	info->supported_dialects = CLAP_NOTE_DIALECT_MIDI;
	info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
	snprintf(info->name, sizeof info->name, "%s", is_input ? in->info->midi_inputs[index].name : in->info->midi_outputs[index].name);
	return true;
}

static const clap_plugin_note_ports_t note_ports_ext = { note_ports_count, note_ports_get };

/* ---------------------------------------------------------------- parameters */

static uint32_t params_count(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	uint32_t n = 0;
	for (int id = 0; id < PARAM_COUNT; id++)
		n += param_has(in, id);
	return n;
}

static bool params_get_info(const clap_plugin_t *plugin, uint32_t index, clap_param_info_t *info)
{
	const int id = param_at((const instance_t *)plugin->plugin_data, index);
	if (id < 0)
		return false;
	memset(info, 0, sizeof *info);
	info->id = id_of(id);
	info->flags = param_infos[id].flags;
	snprintf(info->name, sizeof info->name, "%s", param_infos[id].name);
	info->min_value = param_infos[id].min;
	info->max_value = param_infos[id].flags & CLAP_PARAM_IS_STEPPED ? param_top((const instance_t *)plugin->plugin_data, id) : param_infos[id].max;
	info->default_value = param_infos[id].def;
	return true;
}

static bool params_get_value(const clap_plugin_t *plugin, clap_id host_id, double *value)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	const int id = param_of(host_id);
	if (id < 0 || !param_has(in, (int)id))
		return false;
	*value = in->params[id];
	return true;
}

static bool params_value_to_text(const clap_plugin_t *plugin, clap_id host_id, double value, char *out, uint32_t size)
{
	const int id = param_of(host_id);
	if (id < 0 || !param_has((const instance_t *)plugin->plugin_data, (int)id))
		return false;
	if (id == PARAM_VOLUME)
		snprintf(out, size, "%d", (int)(value * 127 + 0.5));
	else
	{
		const int top = param_top((const instance_t *)plugin->plugin_data, (int)id), v = (int)(value + 0.5);
		snprintf(out, size, "%s", param_text((const instance_t *)plugin->plugin_data, (int)id, v < 0 ? 0 : v > top ? top : v));
	}
	return true;
}

static bool params_text_to_value(const clap_plugin_t *plugin, clap_id host_id, const char *text, double *value)
{
	const int id = param_of(host_id);
	if (id < 0 || !param_has((const instance_t *)plugin->plugin_data, (int)id))
		return false;
	if (id != PARAM_VOLUME)
		for (int n = 0; n <= param_top((const instance_t *)plugin->plugin_data, (int)id); n++)
			if (!strcmp(param_text((const instance_t *)plugin->plugin_data, (int)id, n), text) || (id == PARAM_MAP && !strcmp(map_words[n], text)))
			{
				*value = n;
				return true;
			}
	char *end;
	const double v = strtod(text, &end);
	if (end == text)
		return false;
	*value = id == PARAM_VOLUME ? v / 127 : v;
	return true;
}

static void params_flush(const clap_plugin_t *plugin, const clap_input_events_t *events, const clap_output_events_t *out)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	report_knob(in, out);
	const uint32_t n = events ? events->size(events) : 0;
	if (!n)
		return;
	const bool machine = scmachine_ready(in->mc);
	if (machine)
		pthread_mutex_lock(&in->mc->lock);
	for (uint32_t k = 0; k < n; k++)
	{
		const clap_event_header_t *h = events->get(events, k);
		if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
			take_event(in, h, machine);
	}
	if (machine)
		pthread_mutex_unlock(&in->mc->lock);
}

static const clap_plugin_params_t params_ext = {
	params_count, params_get_info, params_get_value, params_value_to_text, params_text_to_value, params_flush
};

/* ---------------------------------------------------------------- state */

static bool write_all(const clap_ostream_t *s, const void *data, size_t size)
{
	const uint8_t *p = (const uint8_t *)data;
	while (size)
	{
		const int64_t n = s->write(s, p, size);
		if (n <= 0)
			return false;
		p += n;
		size -= (size_t)n;
	}
	return true;
}

static void put_u32(uint8_t *p, uint32_t v) { for (int n = 0; n < 4; n++) p[n] = (uint8_t)(v >> (8 * n)); }
static uint32_t get_u32(const uint8_t *p) { uint32_t v = 0; for (int n = 3; n >= 0; n--) v = (v << 8) | p[n]; return v; }
static void put_f64(uint8_t *p, double v) { uint64_t u; memcpy(&u, &v, 8); for (int n = 0; n < 8; n++) p[n] = (uint8_t)(u >> (8 * n)); }
static double get_f64(const uint8_t *p) { uint64_t u = 0; for (int n = 7; n >= 0; n--) u = (u << 8) | p[n]; double v; memcpy(&v, &u, 8); return v; }

/* chunks gathered in memory, to be compressed together */
typedef struct membuf
{
	uint8_t *data;
	size_t size, cap;
	bool ok;
} membuf_t;

static void mem_chunk(membuf_t *m, const char *tag, const void *data, size_t size)
{
	if (!m->ok)
		return;
	if (m->size + 8 + size > m->cap)
	{
		size_t want = m->cap ? m->cap : 1 << 20;
		while (want < m->size + 8 + size)
			want *= 2;
		uint8_t *grown = (uint8_t *)realloc(m->data, want);
		if (!grown)
		{
			m->ok = false;
			return;
		}
		m->data = grown;
		m->cap = want;
	}
	memcpy(m->data + m->size, tag, 4);
	put_u32(m->data + m->size + 4, (uint32_t)size);
	memcpy(m->data + m->size + 8, data, size);
	m->size += 8 + size;
}

/* a chunk: its tag, its size, its bytes */
static bool put_chunk(const clap_ostream_t *s, const char *tag, const void *data, size_t size)
{
	uint8_t head[8];
	memcpy(head, tag, 4);
	put_u32(head + 4, (uint32_t)size);
	return write_all(s, head, 8) && (!size || write_all(s, data, size));
}

static const char *editor_kept(instance_t *in)
{
	const char *now = in->window ? editor_window_kept(in->window) : NULL;
	return now ? now : in->kept_text;
}

/* The magic, then chunks: RUNP the profile the machine is and PROF the profile as kept (texts as a file holds them),
 * PARM the parameters, PORT the host's MIDI to the first MIDI IN alone (1) or to every one (0), VIEW the panel and the editor shown, BRDS the boards' identities, EDIT what the editor keeps,
 * ROMS where the machine's ROM set was found (host/roms.h's roms_found_text), for the project's next load, DRIV
 * the disk in the floppy drive ("" none), which the state is loaded with, and ZMEM the machine as it stands,
 * compressed (zlib; its size before, then the stream): chunks of their own, NVRM its battery SRAM, CARD its DATA card
 * and STAT its whole state, those that have not been taken by a load yet where it is still loading. */
static bool state_save(const clap_plugin_t *plugin, const clap_ostream_t *stream)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	char *text = (char *)malloc(PROFILE_TEXT);
	if (!text)
		return false;
	bool ok = write_all(stream, STATE_MAGIC, 8);
	scgui_profile_t running = running_profile(in), kept = in->kept;
	profile_from_params(in, &running);
	profile_from_params(in, &kept);
	scgui_profile_text(&running, text, PROFILE_TEXT);
	ok = ok && put_chunk(stream, "RUNP", text, strlen(text));
	scgui_profile_text(&kept, text, PROFILE_TEXT);
	ok = ok && put_chunk(stream, "PROF", text, strlen(text));
	uint8_t params[8 * PARAM_PORTS];
	for (int n = 0; n < PARAM_PORTS; n++)
		put_f64(params + 8 * n, in->params[n]);
	ok = ok && put_chunk(stream, "PARM", params, sizeof(params));
	if (param_has(in, PARAM_PORTS))
	{
		snprintf(text, PROFILE_TEXT, "%d\n", in->params[PARAM_PORTS] > 0.5 ? 1 : 0);
		ok = ok && put_chunk(stream, "PORT", text, strlen(text));
	}
	snprintf(text, PROFILE_TEXT, "%s\n%d\n", in->panel, in->editor_shown ? 1 : 0);
	ok = ok && put_chunk(stream, "VIEW", text, strlen(text));
	if (roms_found_text(running.model, in->mc->romdir, text, PROFILE_TEXT))
		ok = ok && put_chunk(stream, "ROMS", text, strlen(text));
	/* the boards: a line each, "SLOT KIND NUMBER NAME" */
	size_t used = 0;
	text[0] = 0;
	for (int slot = 0; slot < BOARD_SLOTS; slot++)
	{
		char path[1024];
		scemu_board_info_t info;
		board_path(&running, slot, path, sizeof(path));
		if (path[0] && scemu_board_identify_file(path, &info) && used < PROFILE_TEXT - 64)
			used += (size_t)snprintf(text + used, PROFILE_TEXT - used, "%d\t%d\t%u\t%s\n", slot, (int)info.kind, info.number, info.name);
	}
	if (used)
		ok = ok && put_chunk(stream, "BRDS", text, used);
	const char *edit = editor_kept(in);
	if (edit)
		ok = ok && put_chunk(stream, "EDIT", edit, strlen(edit));
	/* the floppy drive's disk, which the machine's state was taken with */
	if (in->info->sockets.floppy_drives && (scmachine_ready(in->mc) || in->drive_given))
	{
		if (in->drive_given)
			snprintf(text, PROFILE_TEXT, "%s", in->drive_disk);
		else
		{
			pthread_mutex_lock(&in->mc->lock);
			snprintf(text, PROFILE_TEXT, "%s", in->mc->media_in[SCEMU_DRIVE_FLOPPY(0)]);
			pthread_mutex_unlock(&in->mc->lock);
		}
		ok = ok && put_chunk(stream, "DRIV", text, strlen(text));
	}
	free(text);
	membuf_t mem = { NULL, 0, 0, true };
	if (scmachine_ready(in->mc))
	{
		size_t size;
		uint8_t *data = scmachine_nvram(in->mc, &size);
		if (data)
			mem_chunk(&mem, "NVRM", data, size);
		free(data);
		data = scmachine_card(in->mc, &size);
		if (data)
			mem_chunk(&mem, "CARD", data, size);
		free(data);
		data = scmachine_state(in->mc, &size);
		if (data)
			mem_chunk(&mem, "STAT", data, size);
		free(data);
	}
	else
	{
		if (in->given_nvram)
			mem_chunk(&mem, "NVRM", in->given_nvram, in->given_nvram_size);
		if (in->given_card)
			mem_chunk(&mem, "CARD", in->given_card, in->given_card_size);
		if (in->given_state)
			mem_chunk(&mem, "STAT", in->given_state, in->given_state_size);
	}
	if (mem.ok && mem.size)
	{
		uLongf packed = compressBound((uLong)mem.size);
		uint8_t *z = (uint8_t *)malloc(4 + packed);
		if (z && compress2(z + 4, &packed, mem.data, (uLong)mem.size, 1) == Z_OK)
		{
			put_u32(z, (uint32_t)mem.size);
			ok = ok && put_chunk(stream, "ZMEM", z, 4 + packed);
		}
		else
			ok = false;
		free(z);
	}
	else if (!mem.ok)
		ok = false;
	free(mem.data);
	return ok;
}

/* the whole stream read into memory */
static uint8_t *read_stream(const clap_istream_t *s, size_t *size)
{
	size_t cap = 1 << 20, n = 0;
	uint8_t *data = (uint8_t *)malloc(cap);
	while (data)
	{
		if (n == cap)
		{
			uint8_t *grown = (uint8_t *)realloc(data, cap * 2);
			if (!grown)
				break;
			data = grown;
			cap *= 2;
		}
		const int64_t got = s->read(s, data + n, cap - n);
		if (got < 0)
			break;
		if (got == 0)
		{
			*size = n;
			return data;
		}
		n += (size_t)got;
	}
	free(data);
	return NULL;
}

static uint8_t *chunk_copy(const uint8_t *data, size_t size)
{
	uint8_t *out = (uint8_t *)malloc(size ? size : 1);
	if (out)
		memcpy(out, data, size);
	return out;
}

/* a chunk of the machine's memory taken to be loaded from */
static void memory_chunk(instance_t *in, const uint8_t *tag, const uint8_t *body, size_t n)
{
	uint8_t **to = !memcmp(tag, "NVRM", 4) ? &in->given_nvram : !memcmp(tag, "CARD", 4) ? &in->given_card
	             : !memcmp(tag, "STAT", 4) ? &in->given_state : NULL;
	size_t *size = to == &in->given_nvram ? &in->given_nvram_size : to == &in->given_card ? &in->given_card_size : &in->given_state_size;
	if (!to)
		return;
	free(*to);
	*to = chunk_copy(body, n);
	*size = n;
}

static bool state_load(const clap_plugin_t *plugin, const clap_istream_t *stream)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	size_t size = 0;
	uint8_t *data = read_stream(stream, &size);
	if (!data || size < 8 || memcmp(data, STATE_MAGIC, 8))
	{
		free(data);
		return false;
	}
	scgui_profile_t running, kept;
	bool has_running = false, has_kept = false, has_drive = false;
	char drive[1024] = "";
	board_ids_t ids = {};
	char err[2048];
	/* a state of another model's is refused, the instrument left as it is */
	for (size_t at = 8; at + 8 <= size;)
	{
		const size_t n = get_u32(data + at + 4);
		if (n > size - at - 8)
			break;
		if (!memcmp(data + at, "RUNP", 4))
		{
			char *text = (char *)chunk_copy(data + at + 8, n + 1);
			const bool ours = text && (text[n] = 0, scgui_profile_parse(&running, "", text, err, sizeof(err)))
			                  && !strcmp(running.model, in->info->name);
			free(text);
			if (!ours)
			{
				free(data);
				return false;
			}
		}
		at += 8 + n;
	}
	machine_stop(in);
	given_free(in);
	for (size_t at = 8; at + 8 <= size;)
	{
		const uint8_t *tag = data + at;
		const size_t n = get_u32(data + at + 4);
		const uint8_t *body = data + at + 8;
		if (n > size - at - 8)
			break;
		char *text = (char *)chunk_copy(body, n + 1);
		if (text)
			text[n] = 0;
		if (!memcmp(tag, "RUNP", 4) && text)
			has_running = scgui_profile_parse(&running, "", text, err, sizeof(err)) && !strcmp(running.model, in->info->name);
		else if (!memcmp(tag, "PROF", 4) && text)
			has_kept = scgui_profile_parse(&kept, "", text, err, sizeof(err)) && !strcmp(kept.model, in->info->name);
		else if (!memcmp(tag, "PARM", 4))
			for (size_t k = 0; k < PARAM_PORTS && 8 * k + 8 <= n; k++)
				apply_param(in, (int)k, get_f64(body + 8 * k), false);
		else if (!memcmp(tag, "PORT", 4) && text)
			apply_param(in, PARAM_PORTS, atoi(text), false);
		else if (!memcmp(tag, "BRDS", 4) && text)
			for (char *save = NULL, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
			{
				int slot, kind;
				unsigned number;
				char name[64];
				if (sscanf(line, "%d\t%d\t%u\t%63[^\n]", &slot, &kind, &number, name) == 4 && slot >= 0 && slot < BOARD_SLOTS)
				{
					ids.known[slot] = true;
					ids.info[slot].kind = (scemu_slot_kind_t)kind;
					ids.info[slot].number = number;
					snprintf(ids.info[slot].name, sizeof(ids.info[slot].name), "%s", name);
				}
			}
		else if (!memcmp(tag, "VIEW", 4) && text)
		{
			char panel[16] = "";
			int shown = 1;
			if (sscanf(text, "%15s %d", panel, &shown) >= 1)
				snprintf(in->panel, sizeof(in->panel), "%s", panel);
			in->editor_shown = shown != 0;
		}
		else if (!memcmp(tag, "ROMS", 4) && text)
			roms_found_take(text);
		else if (!memcmp(tag, "DRIV", 4) && text)
		{
			has_drive = true;
			snprintf(drive, sizeof(drive), "%s", text);
		}
		else if (!memcmp(tag, "EDIT", 4) && text)
		{
			free(in->kept_text);
			in->kept_text = copy_text(text);
		}
		else if (!memcmp(tag, "ZMEM", 4) && n >= 4)
		{
			uLongf raw = get_u32(body);
			uint8_t *mem = (uint8_t *)malloc(raw ? raw : 1);
			if (mem && uncompress(mem, &raw, body + 4, (uLong)(n - 4)) == Z_OK)
				for (size_t m = 0; m + 8 <= raw;)
				{
					const size_t k = get_u32(mem + m + 4);
					if (k > raw - m - 8)
						break;
					memory_chunk(in, mem + m, mem + m + 8, k);
					m += 8 + k;
				}
			else
				logf_(in, CLAP_LOG_WARNING, "%s: the project's machine could not be read: it starts afresh", in->info->title);
			free(mem);
		}
		free(text);
		at += 8 + n;
	}
	free(data);
	if (!has_running)
		profile_defaults(in, &running);
	profile_found(in, &running, &ids);
	if (has_kept)
		profile_found(in, &kept, &ids);
	in->kept = has_kept ? kept : running;
	in->mc->profile = running;
	/* the machine's state loaded with the disk its drive held, where that is still there */
	if (has_drive && in->given_state && in->info->sockets.floppy_drives)
	{
		if (drive[0] && !is_file(drive))
		{
			logf_(in, CLAP_LOG_WARNING, "%s: %s is gone: the floppy drive left empty", in->info->title, drive);
			drive[0] = 0;
		}
		in->drive_given = true;
		snprintf(in->drive_disk, sizeof(in->drive_disk), "%s", drive);
		snprintf(in->startup_disk, sizeof(in->startup_disk), "%s", running.floppy);
		snprintf(in->mc->profile.floppy, sizeof(in->mc->profile.floppy), "%s", drive);
	}
	/* loaded once the host activates the instrument or opens its window */
	if (in->active || in->gui)
		machine_start(in, false);
	if (in->window)
	{
		/* the editor started again on the new machine, with what the project keeps: the run the start planned, which
		 * names the boards fitted (the model's alone where it was not started) */
		char err2[256];
		snprintf(in->run, sizeof(in->run), "%s", in->mc->run[0] ? in->mc->run : "{}");
		if (!in->mc->run[0])
			scemu_editor_config(in->mc->profile.model, NULL, 0, in->run, sizeof(in->run));
		editor_window_restart(in->window, "{\"run\":\"1\"}", in->files, in->info->title, err2, sizeof(err2));
	}
	if (in->host_params)
		in->host_params->rescan(in->host, CLAP_PARAM_RESCAN_VALUES);
	return true;
}

static const clap_plugin_state_t state_ext = { state_save, state_load };

/* ---------------------------------------------------------------- the editor's requests */

/* a setting the MACHINE page changes, as its parameter: the machine takes it, the host hears */
static void set_param(instance_t *in, int id, double value)
{
	const bool machine = scmachine_ready(in->mc);
	if (machine)
		pthread_mutex_lock(&in->mc->lock);
	apply_param(in, id, value, machine);
	if (machine)
		pthread_mutex_unlock(&in->mc->lock);
	if (in->host_params)
		in->host_params->rescan(in->host, CLAP_PARAM_RESCAN_VALUES);
	dirty(in);
}

/* with `look` the ROM sets as found, the program ROM's versions and the board images found, which looks through the
 * ROM and board folders: left until the page asks where a machine stands */
static char *answer_get(instance_t *in, bool look)
{
	scmachine_t *mc = in->mc;
	scgui_profile_t now = running_profile(in), kept = in->kept;
	profile_from_params(in, &now);
	profile_from_params(in, &kept);
	const scgui_profile_t *p = &now;
	const bool has = atomic_load(&mc->phase) != SCMACHINE_FAILED || mc->m;
	sctext_t t = { 0 };
	sctext_put(&t, "{\"plugin\":true,\"machine\":%s,\"running\":%s,\"problem\":", has ? "true" : "false",
	           scmachine_ready(mc) ? "true" : "false");
	if (atomic_load(&mc->phase) == SCMACHINE_FAILED)
	{
		pthread_mutex_lock(&mc->progress_lock);
		sctext_str(&t, mc->progress);
		pthread_mutex_unlock(&mc->progress_lock);
	}
	else
		sctext_str(&t, "");
	sctext_put(&t, ",\"romsets\":");
	look = look || !has;
	scmachine_put_romsets(&t, &in->settings, look);
	sctext_put(&t, ",\"profile\":");
	scmachine_put_profile(&t, p, true);
	sctext_put(&t, ",\"file\":");
	scmachine_put_profile(&t, &kept, false);
	char dir[1024];
	scgui_profile_romdir(&in->kept, &in->settings, dir, sizeof(dir));
	sctext_put(&t, ",\"romdir_now\":");
	sctext_str(&t, dir);
	sctext_put(&t, ",\"romdir\":");
	sctext_str(&t, mc->romdir);
	sctext_put(&t, ",\"fixes_known\":%u,\"fixes\":%u", (unsigned)scemu_files_fixes_known(p->model, mc->romdir, mc->rom_paths, mc->rom_path_count),
	           scmachine_ready(mc) ? (unsigned)scemu_fixes(mc->m) : 0u);
	char versions[8][16];
	const int n_versions = look ? scemu_program_versions(p->model, mc->romdir, versions, 8) : 0;
	sctext_put(&t, ",\"versions\":[");
	for (int v = 0; v < n_versions; v++)
		sctext_put(&t, "%s\"%s\"", v ? "," : "", versions[v]);
	sctext_put(&t, "],\"nvram_file\":\"\",\"nvram_kept\":true,\"dir\":\"\",\"profiles\":[]");
	/* a start with another medium: the key the machine runs with in place of the project's */
	if (in->run_key[0])
	{
		sctext_put(&t, ",\"run\":{\"key\":\"%s\",\"path\":", in->run_key);
		sctext_str(&t, !strcmp(in->run_key, "card") ? mc->profile.data_card : mc->profile.floppy);
		sctext_put(&t, "}");
	}
	/* the library's folders, scgui's settings', and where NEW… starts */
	scmedia_put_folders(&t, &in->settings);
	scgui_profile_board_dir(p, &in->settings, dir, sizeof(dir));
	sctext_put(&t, ",\"board_dir\":");
	sctext_str(&t, dir);
	sctext_put(&t, ",\"found\":[");
	bool first = true;
	if (look)
		scmachine_find_boards(&t, dir, 3, &first);
	sctext_put(&t, "],\"audio\":{\"device\":-1,\"devices\":[]},\"rate\":%u}", (unsigned)mc->rate);
	return t.s;
}

static char *answer_midi(instance_t *in)
{
	scgui_profile_t now = in->mc->profile;
	profile_from_params(in, &now);
	const scgui_profile_t *p = &now;
	const int groups = scmachine_groups(p->model);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"host\":true,\"inputs\":[],\"outputs\":[],\"a\":\"\",\"b\":\"\",\"out\":\"\",\"c\":\"\",\"d\":\"\",\"ports\":[");
	for (int g = 0; g < groups; g++)
	{
		sctext_put(&t, g ? "," : "");
		sctext_str(&t, g < in->info->midi_input_count ? in->info->midi_inputs[g].name : "");
	}
	sctext_put(&t, "],\"usb\":%s,\"groups\":%d,\"sensing\":%s}", !scmachine_studio_canvas(p->model) ? "null" : p->usb ? "true" : "false",
	           groups, !p->no_sensing ? "true" : "false");
	return t.s;
}

/* "import PATH": a profile of scgui's taken in, its battery memory and card files with it, the machine started again */
static const char *import_profile(instance_t *in, const char *path)
{
	scgui_profile_t p;
	char err[2048];
	if (!scgui_profile_load(&p, path, err, sizeof(err)))
		return "that is not a profile";
	if (strcmp(p.model, in->info->name))
		return "the profile is another model's";
	char nvram_path[1024], card_path[1024];
	scgui_profile_nvram(&p, nvram_path, sizeof(nvram_path));
	scgui_profile_place(&p, p.data_card, card_path, sizeof(card_path));
	size_t nvram_size = 0, card_size = 0;
	uint8_t *nvram = nvram_path[0] ? (uint8_t *)scemu_file_load(nvram_path, &nvram_size) : NULL;
	uint8_t *card = card_path[0] ? (uint8_t *)scemu_card_load(card_path, &card_size) : NULL;
	if (nvram && p.nvram_mame)
	{
		if (!scmachine_ready(in->mc) || !scemu_nvram_fits(in->mc->m, nvram_size))
		{
			free(nvram);
			free(card);
			return "its memory is in MAME's order, which only a running machine can turn";
		}
		scemu_nvram_mame_order(in->mc->m, nvram, nvram_size);
	}
	const bool protect = p.data_card_protect;
	profile_taken(&p);
	p.data_card_protect = protect;
	snprintf(p.name, sizeof(p.name), "%s", in->info->title);
	machine_stop(in);
	given_free(in);
	in->given_nvram = nvram;
	in->given_nvram_size = nvram_size;
	in->given_card = card;
	in->given_card_size = card_size;
	in->kept = p;
	in->mc->profile = p;
	params_from_profile(in, &p);
	machine_start(in, false);
	if (in->host_params)
		in->host_params->rescan(in->host, CLAP_PARAM_RESCAN_VALUES);
	dirty(in);
	return NULL;
}

/* "export PATH": these settings written out as a profile of scgui's, its battery memory and card beside it */
static const char *export_profile(instance_t *in, const char *path)
{
	scgui_profile_t p = in->kept;
	snprintf(p.path, sizeof(p.path), "%s", path);
	const char *slash = strrchr(path, '/');
	char name[128];
	snprintf(name, sizeof(name), "%s", slash ? slash + 1 : path);
	char *dot = strrchr(name, '.');
	if (dot && !strcmp(dot, ".conf"))
		*dot = 0;
	snprintf(p.name, sizeof(p.name), "%s", name);
	snprintf(p.nvram, sizeof(p.nvram), "%s.nvram", name);
	profile_from_params(in, &p);
	size_t size;
	uint8_t *card = scmachine_card(in->mc, &size);
	if (card)
		snprintf(p.data_card, sizeof(p.data_card), "%s.card", name);
	if (!scgui_profile_save(&p))
	{
		free(card);
		return "the profile could not be written";
	}
	char file[1024];
	bool ok = true;
	if (card)
	{
		scgui_profile_place(&p, p.data_card, file, sizeof(file));
		ok = scemu_card_save(file, card, size);
		free(card);
	}
	uint8_t *nvram = scmachine_nvram(in->mc, &size);
	if (nvram)
	{
		scgui_profile_nvram(&p, file, sizeof(file));
		ok = scgui_write_file(file, nvram, size) && ok;
		free(nvram);
	}
	return ok ? NULL : "the profile is written, but not all of its memory";
}

/* "power 1 [TAB]" with the machine off and the settings kept changed since it was made: the machine made again of
 * them, as "restart" makes it, its memory and card carried over, the editor on MACHINE again where TAB is that, else
 * on the machine's mode; the keys held through the boot follow once it stands */
static char *power_rebuild(instance_t *in, const char *request)
{
	scmachine_t *mc = in->mc;
	char first[64] = "", word[16] = "", arg[16] = "", tab[16] = "", dir[1024];
	snprintf(first, sizeof(first), "%.*s", (int)strcspn(request, "\n"), request);
	sscanf(first, "%15s %15s %15s", word, arg, tab);
	if (strcmp(word, "power") || arg[0] != '1' || !scmachine_ready(mc) || atomic_load(&mc->power) != SCMACHINE_OFF)
		return NULL;
	scgui_profile_t *next = (scgui_profile_t *)malloc(sizeof(*next));
	if (!next)
		return NULL;
	*next = in->kept;
	profile_from_params(in, next);
	scgui_profile_romdir(&in->kept, &in->settings, dir, sizeof(dir));
	const bool changed = scmachine_profile_changed(&mc->profile, next) || (dir[0] && strcmp(dir, mc->romdir));
	free(next);
	if (!changed)
		return NULL;
	const char *body = strchr(request, '\n');
	in->power_boot[0] = 0;
	if (body)
	{
		const char *keys = body + 1;
		if (!strncmp(keys, "hold", 4))
			keys += 4;
		if (keys[strspn(keys, " \r\n\t")])
			snprintf(in->power_boot, sizeof(in->power_boot), "%s", body + 1);
	}
	snprintf(in->pending, sizeof(in->pending), "%s", !strcmp(tab, "MACHINE") ? "restart" : "power");
	atomic_store(&mc->power, SCMACHINE_BOOTING);
	sctext_t t = { 0 };
	sctext_put(&t, "{\"power\":\"booting\"}");
	return t.s;
}

static char *op_machine(void *user, const char *request)
{
	instance_t *in = (instance_t *)user;
	scmachine_t *mc = in->mc;
	char word[16] = "", arg[256] = "", arg2[64] = "", err[2048];
	sscanf(request, "%15s %255s %63s", word, arg, arg2);
	char *got = power_rebuild(in, request);
	if (got)
		return got;
	/* LIBRARY's (host/media.h), the slots' and the drives' a disc is kept from among them */
	got = in->media ? scmedia_request(in->media, request) : NULL;
	if (got)
		return got;
	got = scmachine_request(mc, request);
	if (got)
		return got;
	if (!strcmp(word, "get"))
		return answer_get(in, !strncmp(request, "get sets", 8));
	if (!strcmp(word, "midi"))
		return answer_midi(in);
	if (!strcmp(word, "sensing") || !strcmp(word, "usb"))
	{
		if (!strcmp(word, "usb") && !param_has(in, PARAM_USB))
			return sctext_answer("the machine has no USB of its own to play it over");
		set_param(in, word[0] == 'u' ? PARAM_USB : PARAM_SENSING, arg[0] == '1' ? 1 : 0);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "analog") || !strcmp(word, "analog-variant"))
	{
		if (arg[0])
		{
			if (!param_has(in, PARAM_ANALOG))
				return sctext_answer("the model has no analog output stage here");
			int variant = word[6] ? -1 : 0;
			for (int k = 0; word[6] && k < in->info->analog_variant_count; k++)
				if (!strcmp(arg, in->info->analog_variants[k]))
					variant = k;
			if (variant < 0)
				return sctext_answer("no such variant");
			if (word[6])
				set_param(in, PARAM_ANALOG, variant + 1);
			else if (arg[0] != '1')
				set_param(in, PARAM_ANALOG, 0);
			else if (!analog_step(in))
			{
				scmachine_analog(in->mc->profile.model, &in->mc->profile, false, &variant);
				set_param(in, PARAM_ANALOG, variant + 1);
			}
		}
		scgui_profile_t now = in->mc->profile;
		profile_from_params(in, &now);
		sctext_t t = { 0 };
		scmachine_put_analog(&t, now.model, &now, false);
		return t.s;
	}
	if (!strcmp(word, "view"))
	{
		if (!strcmp(arg, "panel") && (!strcmp(arg2, "full") || !strcmp(arg2, "compact") || !strcmp(arg2, "crt") || !strcmp(arg2, "none")))
			snprintf(in->panel, sizeof(in->panel), "%s", arg2);
		else if (!strcmp(arg, "editor") && (!strcmp(arg2, "0") || !strcmp(arg2, "1")))
			in->editor_shown = arg2[0] == '1';
		else if (arg[0])
			return sctext_answer("no such view");
		if (arg[0])
			dirty(in);
		sctext_t t = { 0 };
		sctext_put(&t, "{\"panel\":\"%s\",\"editor\":%s}", in->panel, in->editor_shown ? "true" : "false");
		return t.s;
	}
	if (!strcmp(word, "volume"))
	{
		if (arg[0])
		{
			const int v = atoi(arg) < 0 ? 0 : atoi(arg) > 127 ? 127 : atoi(arg);
			apply_param(in, PARAM_VOLUME, v / 127.0, false);
			atomic_store(&in->knob_moved, true);
			if (in->host_params && in->host_params->request_flush)
				in->host_params->request_flush(in->host);
		}
		sctext_t t = { 0 };
		sctext_put(&t, "{\"volume\":%d}", (int)(in->params[PARAM_VOLUME] * 127 + 0.5));
		return t.s;
	}
	if (!strcmp(word, "keys-write"))
	{
		const char *text = strchr(request, '\n');
		return sctext_answer(text && scgui_keys_save(text + 1) ? NULL : "the key bindings could not be written");
	}
	if (!strcmp(word, "keys"))
	{
		char path[1024];
		if (!scgui_keys_path(path, sizeof(path)))
			return sctext_answer("no home");
		size_t size;
		char *text = (char *)scemu_file_load(path, &size);
		sctext_t t = { 0 };
		sctext_put(&t, "{\"path\":");
		sctext_str(&t, path);
		sctext_put(&t, ",\"text\":");
		char *z = text ? (char *)realloc(text, size + 1) : NULL;
		if (z)
		{
			z[size] = 0;
			sctext_str(&t, z);
		}
		else
			sctext_put(&t, "null");
		free(z ? z : text);
		sctext_put(&t, "}");
		return t.s;
	}
	if (!strcmp(word, "romsets") || !strcmp(word, "romsets-check"))
	{
		const char *body = strchr(request, '\n');
		scgui_settings_t s = in->settings;
		s.roms[0] = s.boards[0] = 0;
		for (int m = 0; m < SCGUI_MODELS; m++)
			s.rom[m][0] = 0;
		s.file_count = 0;
		scgui_settings_take(&s, body ? body + 1 : "", err, sizeof(err));
		if (err[0])
			return sctext_answer(err);
		if (word[7] == '-')
		{
			sctext_t t = { 0 };
			sctext_put(&t, "{\"romsets\":");
			scmachine_put_romsets(&t, &s, true);
			sctext_put(&t, "}");
			return t.s;
		}
		in->settings = s;
		return sctext_answer(scgui_settings_save(&in->settings) ? NULL : "the settings could not be written");
	}
	if (!strcmp(word, "save"))
	{
		const char *body = strchr(request, '\n');
		scgui_profile_t p;
		if (!body || !scgui_profile_parse(&p, "", body + 1, err, sizeof(err)))
			return sctext_answer(body ? err : "no profile");
		if (strcmp(p.model, in->info->name))
			return sctext_answer("the instrument keeps its model");
		if (err[0])
			return sctext_answer(err);
		p.no_sensing = in->kept.no_sensing;
		p.usb = in->kept.usb;
		p.no_analog = in->kept.no_analog;
		snprintf(p.analog_variant, sizeof(p.analog_variant), "%s", in->kept.analog_variant);
		snprintf(p.map, sizeof(p.map), "%s", in->kept.map);
		snprintf(p.name, sizeof(p.name), "%s", in->info->title);
		in->kept = p;
		dirty(in);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "restart") || !strcmp(word, "reset"))
	{
		snprintf(in->pending, sizeof(in->pending), "%s", word);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "protect"))
	{
		if (!scmachine_ready(mc) || !scemu_has_data_card(mc->m) || !param_has(in, PARAM_PROTECT))
			return sctext_answer("no DATA card");
		set_param(in, PARAM_PROTECT, atoi(arg) != 0 ? 1 : 0);
		return sctext_answer(NULL);
	}
	if (!strcmp(word, "import") || !strcmp(word, "export"))
	{
		const char *path = request + strlen(word);
		while (*path == ' ')
			path++;
		char file[1024];
		snprintf(file, sizeof(file), "%.*s", (int)strcspn(path, "\n"), path);
		if (!file[0])
			return sctext_answer("no file");
		return sctext_answer(word[0] == 'i' ? import_profile(in, file) : export_profile(in, file));
	}
	return NULL;
}

/* ---------------------------------------------------------------- the window */

static bool op_midi_send(void *user, int port, const uint8_t *bytes, size_t count)
{
	return scmachine_midi_send(((instance_t *)user)->mc, port, bytes, count);
}

/* what the board in a socket lists (the editor's wave, board and sound names), as the machine's run has them */
static char *op_board(void *user, int socket)
{
	const instance_t *in = (const instance_t *)user;
	return scmachine_board_contents(in->mc->boards, in->mc->board_count, socket);
}

static size_t op_region(void *user, const char *name, uint32_t offset, uint8_t *buffer, size_t count, editor_region_t *held)
{
	scemu::host::scemu_region_t r;
	const size_t n = scmachine_region(((instance_t *)user)->mc, name, offset, buffer, count, &r);
	*held = { r.size, r.base, r.fixed };
	return n;
}

static bool op_number(void *user, const char *name, int *value)
{
	return scmachine_number(((instance_t *)user)->mc, name, value);
}

static void op_log(void *user, const char *text)
{
	logf_((instance_t *)user, CLAP_LOG_INFO, "[editor] %s", text);
}

static bool op_glass(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	return scmachine_glass(((instance_t *)user)->mc, pitch, clear, version, rgba, width, height);
}

static bool op_video(void *user, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height)
{
	return scmachine_video(((instance_t *)user)->mc, output, generation, rgba, size, width, height);
}

/* the editor asks for another size: the host decides */
static void op_resize(void *user, int width, int height)
{
	instance_t *in = (instance_t *)user;
	if (in->host_gui && in->host_gui->request_resize)
		in->host_gui->request_resize(in->host, (uint32_t)(width * in->scale + 0.5), (uint32_t)(height * in->scale + 0.5));
}

static const char *op_kept(void *user)
{
	return ((instance_t *)user)->kept_text;
}

static double wall_ms(const instance_t *in)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return 1000.0 * (double)(t.tv_sec - in->t0.tv_sec) + (double)(t.tv_nsec - in->t0.tv_nsec) / 1e6;
}

static bool window_open(instance_t *in)
{
	if (in->window)
		return true;
	const editor_host_ops_t ops = { op_midi_send, op_log, in, op_glass, op_machine, op_resize, NULL, op_kept, op_video, op_board, op_region, op_number };
	char err[512];
	snprintf(in->run, sizeof(in->run), "%s", in->mc->run[0] ? in->mc->run : "{}");
	if (!in->mc->run[0])
		scemu_editor_config(in->mc->profile.model, NULL, 0, in->run, sizeof(in->run));
	media_open(in);
	in->files[0] = "run/config.json";
	in->files[1] = in->run;
	in->files[2] = in->files[3] = NULL;
	/* what the machine sent while there was no editor says nothing to it now */
	uint8_t buf[4096];
	for (int port = 0; port < SCMACHINE_PORTS; port++)
		while (scmachine_queue_take(&in->mc->from_machine[port], buf, sizeof(buf)) || scmachine_queue_take(&in->mc->heard[port], buf, sizeof(buf)))
			;
	clock_gettime(CLOCK_MONOTONIC, &in->t0);
	in->was_live = false;
	in->window = editor_window_create(&ops, "{\"run\":\"1\"}", in->files, in->info->title, (int)(in->width / in->scale + 0.5),
	                                  (int)(in->height / in->scale + 0.5), in->parent, NULL, err, sizeof(err));
	if (!in->window)
	{
		logf_(in, CLAP_LOG_WARNING, "%s: no window: %s", in->info->title, err);
		return false;
	}
	editor_window_set_scale(in->window, in->host_scale);
	editor_window_set_pixels(in->window, (int)in->width, (int)in->height);
	return true;
}

static void window_close(instance_t *in)
{
	if (!in->window)
		return;
	const char *kept = editor_window_kept(in->window);
	if (kept)
	{
		free(in->kept_text);
		in->kept_text = copy_text(kept);
	}
	editor_window_destroy(in->window);
	in->window = NULL;
	media_close(in);
}

static void on_timer(const clap_plugin_t *plugin, clap_id timer_id)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (timer_id != in->timer)
		return;
	machine_take(in);
	if (in->pending[0])
	{
		const bool reset = !strcmp(in->pending, "reset"), power = !strcmp(in->pending, "power"), run = !strcmp(in->pending, "run");
		in->pending[0] = 0;
		machine_restart(in, reset);
		if (in->window)
		{
			char err[256];
			snprintf(in->run, sizeof(in->run), "%s", in->mc->run);
			const char *options = power || (run && strcmp(in->next_tab, "LIBRARY") && strcmp(in->next_tab, "MACHINE")) ? "{\"run\":\"1\"}"
			                      : run && !strcmp(in->next_tab, "LIBRARY") ? "{\"run\":\"1\",\"mode\":\"LIBRARY\"}"
			                      : "{\"run\":\"1\",\"mode\":\"MACHINE\",\"sub\":\"Hardware\"}";
			editor_window_restart(in->window, options, in->files, in->info->title, err, sizeof(err));
		}
	}
	if (!in->window)
		return;
	uint8_t buf[4096];
	size_t n;
	for (int port = 0; port < SCMACHINE_PORTS; port++)
	{
		while ((n = scmachine_queue_take(&in->mc->from_machine[port], buf, sizeof(buf))))
			editor_window_receive(in->window, port, buf, n);
		while ((n = scmachine_queue_take(&in->mc->heard[port], buf, sizeof(buf))))
			editor_window_heard(in->window, port, buf, n);
	}
	/* the editor's time: the clock's until the machine sounds, then the machine's on from there */
	const bool live = atomic_load(&in->live);
	const double wall = wall_ms(in);
	if (live && !in->was_live)
		in->ready_at = in->now > wall ? in->now : wall;
	in->was_live = live;
	in->now = live ? in->ready_at + 1000.0 * (double)atomic_load(&in->mframes) / in->rate : wall;
	editor_window_advance(in->window, in->now);
	editor_window_pump(in->window, 0);
	if (editor_window_closed(in->window) && in->host_gui && in->host_gui->closed)
		in->host_gui->closed(in->host, false);
}

static const clap_plugin_timer_support_t timer_ext = { on_timer };

#ifdef _WIN32
static thread_local instance_t *windows_timers;

static void CALLBACK windows_timer_tick(HWND, UINT, UINT_PTR id, DWORD)
{
	/* Pumping the editor can dispatch another timer message on this thread. */
	static thread_local bool pumping;
	if (pumping)
		return;
	for (instance_t *in = windows_timers; in; in = in->next_windows_timer)
		if (in->windows_timer == id)
		{
			pumping = true;
			on_timer(&in->plugin, in->timer);
			pumping = false;
			return;
		}
}
#endif

static bool gui_is_api_supported(const clap_plugin_t *plugin, const char *api, bool is_floating)
{
	return !strcmp(api, WINDOW_API);
}

static bool gui_get_preferred_api(const clap_plugin_t *plugin, const char **api, bool *is_floating)
{
	*api = WINDOW_API;
	*is_floating = false;
	return true;
}

static bool gui_create(const clap_plugin_t *plugin, const char *api, bool is_floating)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (strcmp(api, WINDOW_API) || in->gui)
		return false;
	in->timer_on = in->host_timer && in->host_timer->register_timer && in->host_timer->unregister_timer
	               && in->host_timer->register_timer(in->host, TIMER_MS, &in->timer);
#ifdef _WIN32
	if (!in->timer_on)
	{
		in->windows_timer = SetTimer(NULL, 0, TIMER_MS, windows_timer_tick);
		if (in->windows_timer)
		{
			in->next_windows_timer = windows_timers;
			windows_timers = in;
		}
	}
	if (!in->timer_on && !in->windows_timer)
#else
	if (!in->timer_on)
#endif
	{
		logf_(in, CLAP_LOG_WARNING, "%s: could not start a timer for the editor", in->info->title);
		return false;
	}
	in->gui = true;
	in->floating = is_floating;
	in->parent = 0;
	if (in->scale <= 0)
		in->scale = 1;
	if (!in->width)
	{
		in->width = (uint32_t)(WIDTH * in->scale + 0.5);
		in->height = (uint32_t)(HEIGHT * in->scale + 0.5);
	}
	if (!in->started)
		machine_start(in, false);
	return true;
}

static void gui_destroy(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (in->timer_on)
		in->host_timer->unregister_timer(in->host, in->timer);
	in->timer_on = false;
#ifdef _WIN32
	if (in->windows_timer)
	{
		KillTimer(NULL, in->windows_timer);
		instance_t **link = &windows_timers;
		while (*link != in)
			link = &(*link)->next_windows_timer;
		*link = in->next_windows_timer;
		in->next_windows_timer = NULL;
		in->windows_timer = 0;
	}
#endif
	window_close(in);
	in->gui = false;
}

static bool gui_set_scale(const clap_plugin_t *plugin, double scale)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (scale <= 0)
		return false;
	in->scale = in->host_scale = scale;
	if (in->window)
		editor_window_set_scale(in->window, scale);
	return true;
}

static bool gui_get_size(const clap_plugin_t *plugin, uint32_t *width, uint32_t *height)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (!in->gui)
		return false;
	if (in->window)
	{
		int w, h;
		editor_window_pixels(in->window, &w, &h);
		in->width = (uint32_t)w;
		in->height = (uint32_t)h;
	}
	*width = in->width;
	*height = in->height;
	return true;
}

static bool gui_can_resize(const clap_plugin_t *plugin) { return true; }

static bool gui_get_resize_hints(const clap_plugin_t *plugin, clap_gui_resize_hints_t *hints)
{
	hints->can_resize_horizontally = true;
	hints->can_resize_vertically = true;
	hints->preserve_aspect_ratio = false;
	hints->aspect_ratio_width = 0;
	hints->aspect_ratio_height = 0;
	return true;
}

static bool gui_adjust_size(const clap_plugin_t *plugin, uint32_t *width, uint32_t *height)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	const uint32_t min_w = (uint32_t)(640 * in->scale), min_h = (uint32_t)(240 * in->scale);
	if (*width < min_w)
		*width = min_w;
	if (*height < min_h)
		*height = min_h;
	return true;
}

static bool gui_set_size(const clap_plugin_t *plugin, uint32_t width, uint32_t height)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (!in->gui)
		return false;
	in->width = width;
	in->height = height;
	if (in->window)
		editor_window_set_pixels(in->window, (int)width, (int)height);
	return true;
}

static bool gui_set_parent(const clap_plugin_t *plugin, const clap_window_t *window)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (!in->gui || strcmp(window->api, WINDOW_API) || in->window)
		return false;
#ifdef _WIN32
	in->parent = (uintptr_t)window->win32;
#else
	in->parent = (uintptr_t)window->x11;
#endif
	return window_open(in);
}

static bool gui_set_transient(const clap_plugin_t *plugin, const clap_window_t *window) { return false; }

static void gui_suggest_title(const clap_plugin_t *plugin, const char *title) {}

static bool gui_show(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (!in->gui || !window_open(in))
		return false;
	return editor_window_show(in->window);
}

static bool gui_hide(const clap_plugin_t *plugin)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	if (in->gui && in->window)
		editor_window_hide(in->window);
	return in->gui;
}

static const clap_plugin_gui_t gui_ext = {
	gui_is_api_supported, gui_get_preferred_api, gui_create, gui_destroy, gui_set_scale, gui_get_size,
	gui_can_resize, gui_get_resize_hints, gui_adjust_size, gui_set_size, gui_set_parent, gui_set_transient,
	gui_suggest_title, gui_show, gui_hide
};

/* ---------------------------------------------------------------- render */

static bool render_hard_realtime(const clap_plugin_t *plugin) { return false; }

static bool render_set(const clap_plugin_t *plugin, clap_plugin_render_mode mode)
{
	instance_t *in = (instance_t *)plugin->plugin_data;
	atomic_store(&in->offline, mode == CLAP_RENDER_OFFLINE);
	return true;
}

static const clap_plugin_render_t render_ext = { render_hard_realtime, render_set };

/* ---------------------------------------------------------------- extensions */

static const void *plugin_get_extension(const clap_plugin_t *plugin, const char *id)
{
	(void)plugin;
	if (!strcmp(id, CLAP_EXT_AUDIO_PORTS))
		return &audio_ports_ext;
	if (!strcmp(id, CLAP_EXT_NOTE_PORTS))
		return &note_ports_ext;
	if (!strcmp(id, CLAP_EXT_PARAMS))
		return &params_ext;
	if (!strcmp(id, CLAP_EXT_STATE))
		return &state_ext;
	if (!strcmp(id, CLAP_EXT_GUI))
		return &gui_ext;
	if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT))
		return &timer_ext;
	if (!strcmp(id, CLAP_EXT_RENDER))
		return &render_ext;
	return NULL;
}

/* ---------------------------------------------------------------- the factory */

static uint32_t factory_count(const clap_plugin_factory_t *f) { (void)f; return model_count; }

static const clap_plugin_descriptor_t *factory_descriptor(const clap_plugin_factory_t *f, uint32_t index)
{
	(void)f;
	return index < model_count ? &descriptors[index] : NULL;
}

static const clap_plugin_t *factory_create(const clap_plugin_factory_t *f, const clap_host_t *host, const char *id)
{
	(void)f;
	if (!clap_version_is_compatible(host->clap_version))
		return NULL;
	uint32_t n = 0;
	while (n < model_count && strcmp(models[n].id, id))
		n++;
	if (n == model_count)
		return NULL;
	instance_t *in = (instance_t *)calloc(1, sizeof *in);
	if (!in)
		return NULL;
	in->host = host;
	in->info = models[n].info;
	in->canvas = scmachine_sound_canvas(in->info->name);
	if (in->info->midi_input_count > 0)
		snprintf(in->first_only, sizeof(in->first_only), "%s only", in->info->midi_inputs[0].name);
	in->pairs = in->info->output_count;
	in->channels = 2 * in->pairs;
	in->in_pairs = in->info->input_count;
	in->in_channels = 2 * in->in_pairs;
	pthread_mutex_init(&in->lock, NULL);
	for (int k = 0; k < PARAM_COUNT; k++)
		in->params[k] = param_infos[k].def;
	atomic_store(&in->gain, volume_gain(in, in->params[PARAM_VOLUME]));
	for (int id = 0; id < PARAM_COUNT; id++)
		atomic_store(&in->taken[id], -1);
	in->plugin.desc = &descriptors[n];
	in->plugin.plugin_data = in;
	in->plugin.init = plugin_init;
	in->plugin.destroy = plugin_destroy;
	in->plugin.activate = plugin_activate;
	in->plugin.deactivate = plugin_deactivate;
	in->plugin.start_processing = plugin_start_processing;
	in->plugin.stop_processing = plugin_stop_processing;
	in->plugin.reset = plugin_reset;
	in->plugin.process = plugin_process;
	in->plugin.get_extension = plugin_get_extension;
	in->plugin.on_main_thread = plugin_on_main_thread;
	return &in->plugin;
}

static const clap_plugin_factory_t factory = { factory_count, factory_descriptor, factory_create };

/* ---------------------------------------------------------------- the entry */

static bool entry_init(const char *plugin_path)
{
	(void)plugin_path;
	size_t count;
	const scemu_model_info_t *list = scemu_models(&count);
	models = (model_entry_t *)calloc(count ? count : 1, sizeof(*models));
	descriptors = (clap_plugin_descriptor_t *)calloc(count ? count : 1, sizeof(*descriptors));
	if (!models || !descriptors)
		return false;
	model_count = 0;
	for (size_t n = 0; n < count; n++)
	{
		if (!product_offers(&list[n]))
			continue;
		model_entry_t *m = &models[model_count];
		m->info = &list[n];
		snprintf(m->id, sizeof(m->id), ID_PREFIX "%s", list[n].name);
		snprintf(m->description, sizeof(m->description), "%s %s, its firmware and sound chips emulated",
		         list[n].maker ? list[n].maker : "Roland", list[n].title);
		clap_plugin_descriptor_t *d = &descriptors[model_count];
		d->clap_version = (clap_version_t)CLAP_VERSION_INIT;
		d->id = m->id;
		d->name = list[n].title;
		d->vendor = VENDOR;
		d->url = URL;
		d->manual_url = URL;
		d->support_url = URL;
		d->version = PLUGIN_VERSION;
		d->description = m->description;
		d->features = list[n].category && !strcmp(list[n].category, "Samplers") ? sampler_features : features;
		model_count++;
	}
	return true;
}

static void entry_deinit(void)
{
	free(models);
	free(descriptors);
	models = NULL;
	descriptors = NULL;
	model_count = 0;
}

static const void *entry_get_factory(const char *id)
{
	return strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &factory : NULL;
}

}

const clap_plugin_entry_t clap_entry = { CLAP_VERSION_INIT, scemu::plugin::entry_init, scemu::plugin::entry_deinit,
                                            scemu::plugin::entry_get_factory };
