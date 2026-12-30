/* scemu-cli: headless renderer.  Loads a ROM directory, boots the machine, plays a
 * Standard MIDI File into it and writes the output as a WAV file. */
#include <ctype.h>
#include <stdio.h>
#include <string>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "scemu/scemu.h"
#include "host/files.h"
#include "host/keys.h"
#include "host/build.h"
#include "editor/host.h"
#include "host/glass.h"
#include "host/machine.h"
#include "host/regions.h"
#include "host/resample.h"
#include "host/usb_disk.h"
#include "host/remote_mode.h"
#include "smf/smf.h"
#include "smf/rcm.h"
#include "cli/run.h"

namespace scemu::cli
{
using namespace scemu::editor;
using namespace scemu::host;
using namespace scemu::smf;


/* ---------------------------------------------------------------- files */

/* a file copied whole, a piece at a time */
static bool copy_file(const char *from, const char *to)
{
	if (!strcmp(from, to))
		return true;
	FILE *in = fopen(from, "rb");
	FILE *out = in ? fopen(to, "wb") : NULL;
	bool ok = in && out;
	static char buf[1 << 16];
	size_t n;
	while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	ok = ok && !ferror(in);
	if (in)
		fclose(in);
	if (out && fclose(out) != 0)
		ok = false;
	return ok;
}

static bool save_file(const char *path, const void *data, size_t size)
{
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return false;
	const bool ok = fwrite(data, 1, size, fp) == size;
	fclose(fp);
	return ok;
}

static void write_u32(FILE *fp, uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; fwrite(b, 1, 4, fp); }
static void write_u16(FILE *fp, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; fwrite(b, 1, 2, fp); }

static int write_raw(const char *path, const int32_t *stereo, size_t frames)
{
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return 0;
	fwrite(stereo, sizeof(int32_t), frames * 2, fp);
	fclose(fp);
	return 1;
}

static int write_wav(const char *path, const int32_t *words, size_t frames, int channels, uint32_t rate)
{
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return 0;
	uint32_t data_size = (uint32_t)(frames * channels * 2);
	fwrite("RIFF", 1, 4, fp); write_u32(fp, 36 + data_size); fwrite("WAVE", 1, 4, fp);
	fwrite("fmt ", 1, 4, fp); write_u32(fp, 16); write_u16(fp, 1); write_u16(fp, (uint16_t)channels);
	write_u32(fp, rate); write_u32(fp, rate * channels * 2); write_u16(fp, (uint16_t)(channels * 2)); write_u16(fp, 16);
	fwrite("data", 1, 4, fp); write_u32(fp, data_size);
	for (size_t n = 0; n < frames * channels; n++)
	{
		int32_t v = words[n] >> 8;
		if (v > 32767) v = 32767;
		if (v < -32768) v = -32768;
		write_u16(fp, (uint16_t)(int16_t)v);
	}
	fclose(fp);
	return 1;
}

/* ---------------------------------------------------------------- the panel */

typedef enum press_kind
{
	PRESS_BUTTON,
	PRESS_DIAL,
	PRESS_MOVE,         /* --mouse: motion */
	PRESS_CLICK,        /* --click: a mouse button held */
	PRESS_POINTER,      /* --pointer: the firmware's pointer placed */
	PRESS_REMOTE,       /* --remote: an RC-100 key held */
	PRESS_REMOTE_DIAL,
	PRESS_USB,          /* --usb-in, --usb-out: the USB cable put in (button 1) or taken out */
} press_kind_t;

typedef struct press
{
	double at, hold;
	press_kind_t kind;
	int button;                /* the panel's button, the mouse's (SCEMU_MOUSE_*) or the remote's key */
	const char *key;           /* the panel's button's name, looked up once the model is known */
	int x, y;                  /* the dial's or the remote dial's steps (x); motion; the pointer's place */
} press_t;

#define MAX_PRESSES 256

static unsigned mouse_held;

static void press_down(scemu_t *m, const press_t *p, double now)
{
	switch (p->kind)
	{
	case PRESS_BUTTON:
		scemu_button(m, (scemu_button_t)p->button, true);
		break;
	case PRESS_DIAL:
		scemu_dial(m, p->x);
		break;
	case PRESS_MOVE:
		scemu_mouse(m, p->x, p->y, mouse_held);
		break;
	case PRESS_CLICK:
		mouse_held |= (unsigned)p->button;
		scemu_mouse(m, 0, 0, mouse_held);
		break;
	case PRESS_POINTER:
		if (!scemu_pointer(m, 0, p->x, p->y))
			fprintf(stderr, "%.2f s: the firmware's pointer is not known yet\n", now);
		break;
	case PRESS_REMOTE:
		scemu_remote_key(m, (scemu_remote_key_t)p->button, true);
		break;
	case PRESS_REMOTE_DIAL:
		scemu_remote_dial(m, p->x);
		break;
	case PRESS_USB:
		if (!scemu_usb_plug(m, p->button != 0))
			fprintf(stderr, "%.2f s: %s\n", now, scemu_error(m));
		break;
	}
}

static void press_up(scemu_t *m, const press_t *p)
{
	if (p->kind == PRESS_BUTTON)
		scemu_button(m, (scemu_button_t)p->button, false);
	else if (p->kind == PRESS_CLICK)
	{
		mouse_held &= ~(unsigned)p->button;
		scemu_mouse(m, 0, 0, mouse_held);
	}
	else if (p->kind == PRESS_REMOTE)
		scemu_remote_key(m, (scemu_remote_key_t)p->button, false);
}

static bool press_held(const press_t *p)
{
	return p->kind == PRESS_BUTTON || p->kind == PRESS_CLICK || p->kind == PRESS_REMOTE;
}

/* the presses, dial turns, mouse moves and clicks, pointer places and remote keys due by `now` (seconds), each done
 * once and let go once */
static void apply_presses(scemu_t *m, const press_t *presses, int count, bool *pressed, bool *released, double now)
{
	for (int k = 0; k < count; k++)
	{
		if (!pressed[k] && now >= presses[k].at)
		{
			pressed[k] = true;
			press_down(m, &presses[k], now);
		}
		if (pressed[k] && !released[k] && press_held(&presses[k]) && now >= presses[k].at + presses[k].hold)
		{
			released[k] = true;
			press_up(m, &presses[k]);
		}
	}
}

/* ---------------------------------------------------------------- the editor */

/* --editor FILE: the editor (src/editor) run in QuickJS on this machine, every page built once the machine has been
 * read, the pages' trees written to FILE as JSON -- the same as the browser's on MAME (js/pagetrees.js) */
typedef struct editor_run
{
	scemu_t *m;
	uint8_t midi[EDITOR_PORTS][1 << 16];
	size_t midi_len[EDITOR_PORTS];
	double now;                  /* the editor's time, the machine's */
	const char *model;
	const scemu_board_file_t *boards;
	int board_count;
	scmachine_wanted_t wanted;   /* --editor-media's settings wanted for the next start */
} editor_run_t;

static bool editor_midi_send(void *user, int port, const uint8_t *bytes, size_t count)
{
	editor_run_t *e = (editor_run_t *)user;
	return scemu_midi_write(e->m, port, bytes, count, 0);
}

static void editor_midi_out(int port, const uint8_t *bytes, size_t count, void *user)
{
	editor_run_t *e = (editor_run_t *)user;
	/* each output apart, as the editor hears them: MIDI OUT, and a USB port's */
	if (port >= 0 && port < EDITOR_PORTS && e->midi_len[port] + count <= sizeof(e->midi[port]))
	{
		memcpy(e->midi[port] + e->midi_len[port], bytes, count);
		e->midi_len[port] += count;
	}
}

static size_t editor_region(void *user, const char *name, uint32_t offset, uint8_t *buffer, size_t count, editor_region_t *held)
{
	editor_run_t *e = (editor_run_t *)user;
	scemu_region_t r;
	scemu_region_held(e->m, scemu_model(e->m), name, &r);
	*held = { r.size, r.base, r.fixed };
	return scemu_region_read(e->m, scemu_model(e->m), name, offset, buffer, count);
}

static bool editor_number(void *user, const char *name, int *value)
{
	editor_run_t *e = (editor_run_t *)user;
	return scemu_unit_number(e->m, scemu_model(e->m), name, value);
}

static char *editor_board(void *user, int socket)
{
	const editor_run_t *e = (const editor_run_t *)user;
	return scmachine_board_contents(e->boards, e->board_count, socket);
}

static void editor_log(void *user, const char *text)
{
	fprintf(stderr, "[editor] %s\n", text);
}

/* the unit's display, as scgui's glass shows it */
static bool editor_glass(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	editor_run_t *e = (editor_run_t *)user;
	*version = 0;
	return scemu_glass(e->m, scemu_model(e->m), ((long long)e->now / 409) & 1, pitch, clear, rgba, width,
	                   height);
}

/* --editor-media: the MACHINE page's requests and the media library's stood in for, a profile of the model with
 * nothing in it and a few made-up files on each MEDIA page, so that those pages are built too */
static char *editor_machine(void *user, const char *request)
{
	editor_run_t *e = (editor_run_t *)user;
	char word[32] = "", page[32] = "";
	sscanf(request, "%31s %31s", word, page);
	sctext_t t = { 0 };
	if (!strcmp(word, "get"))
	{
		static scgui_settings_t settings;
		static scgui_profile_t p;
		snprintf(p.model, sizeof(p.model), "%s", e->model);
		snprintf(p.name, sizeof(p.name), "stand-in");
		snprintf(p.path, sizeof(p.path), "/profiles/stand-in.conf");
		sctext_put(&t, "{\"machine\":true,\"running\":true,\"problem\":\"\",\"romsets\":");
		scmachine_put_romsets(&t, &settings, true);
		sctext_put(&t, ",\"samples\":[],\"mame_samples\":\"\",\"profile\":");
		scmachine_put_profile(&t, &p, true);
		sctext_put(&t, ",\"file\":");
		scmachine_put_profile(&t, &p, false);
		sctext_put(&t, ",\"romdir\":\"\",\"fixes_known\":0,\"fixes\":0,\"versions\":[],\"nvram_file\":\"\",\"nvram_kept\":false,"
		               "\"dir\":\"/profiles\",\"profiles\":[{\"name\":\"stand-in\",\"model\":\"%s\",\"current\":true,\"boards\":0,"
		               "\"memory\":false}],\"board_dir\":\"\",\"found\":[],\"audio\":{\"device\":-1,\"devices\":[]},\"rate\":%u}",
		           e->model, scemu_sample_rate(e->m));
	}
	else if (!strcmp(word, "analog") || !strcmp(word, "analog-variant"))
	{
		/* the stage as a profile with no keys has it, on, and as the page's requests then set it */
		static scgui_profile_t p;
		if (page[0] && word[6])
			snprintf(p.analog_variant, sizeof(p.analog_variant), "%s", page);
		else if (page[0])
			p.no_analog = page[0] != '1';
		int variant;
		const bool on = scmachine_analog(e->model, &p, false, &variant);
		if (scemu_model_info(e->model)->analog_variant_count)
			scemu_set_analog(e->m, on, variant);
		scmachine_put_analog(&t, e->model, &p, false);
	}
	else if (!strcmp(word, "library-state"))
		sctext_put(&t, "{\"generation\":1,\"scanning\":false,\"done\":2,\"total\":2,\"read_at\":0}");
	else if (!strcmp(word, "library") && !strcmp(page, "software"))
	{
		/* the Software page's: two system disks */
		sctext_put(&t, "{\"generation\":1,\"items\":[");
		for (int i = 0; i < 2; i++)
			sctext_put(&t, "%s{\"path\":\"/media/software/system%d.img\",\"system\":\"System Disk\",\"version\":\"2.%d\",\"for\":\"%s\",\"size\":1474560,"
			           "\"folder\":\"media/software\",\"profiles\":[]}", i ? "," : "", i, 20 + i, e->model);
		sctext_put(&t, "]}");
	}
	else if (!strcmp(word, "library"))
	{
		const bool board = !strcmp(page, "expansions");
		sctext_put(&t, "{\"generation\":1,\"items\":[");
		for (int i = 0; i < 3; i++)
			sctext_put(&t, "%s{\"path\":\"/media/%s/file%d.img\",\"name\":\"%s %d\",\"type\":\"%s\",\"contents\":\"%s\","
			           "\"label\":\"\",\"size\":%d,\"folder\":\"media/%s\",\"read\":%s,\"blank\":false,\"kind\":\"%s\",\"card\":\"\","
			           "\"profiles\":[%s]}", i ? "," : "", page, i, board ? "Board" : "Image", i, board ? "SR-JV80" : "S-7xx",
			           i == 2 ? "" : "2 volumes", board ? 8388608 : 1474560, page, i == 2 ? "false" : "true", board ? (i ? "srx" : "srjv80") : "",
			           i == 1 ? "\"another\"" : "");
		sctext_put(&t, "]}");
	}
	else if (!strcmp(word, "controller") || !strcmp(word, "unit-setting") || !strcmp(word, "wanted"))
		return scmachine_wanted_request(&e->wanted, e->m, request);
	else if (!strcmp(word, "restart") || (!strcmp(word, "power") && page[0] == '1'))
	{
		/* as the host does it: the settings wanted written into the battery memory, the system started again (in
		 * place of the machine made again, or switched off and on) */
		scmachine_wanted_write(&e->wanted, e->m);
		scemu_reset(e->m);
		if (word[0] == 'p')
			sctext_put(&t, "{\"power\":\"on\"}");
		else
			return sctext_answer(NULL);
	}
	else if (!strcmp(word, "power"))
		sctext_put(&t, "{\"power\":\"%s\"}", page[0] == '0' ? "off" : "on");
	else if (!strcmp(word, "cd-in"))
		sctext_put(&t, "{\"drives\":[]}");
	else if (!strcmp(word, "floppy-in") || !strcmp(word, "card-in"))
		sctext_put(&t, "{\"path\":\"\"}");
	return t.s;
}

static const char EDITOR_ENTRY[] =
	"import './native.js';\n"
	"import './headless.js';\n"
	"import './app.js';\n"
	"import { pageTrees } from './pagetrees.js';\n"
	"globalThis.__result = JSON.stringify(await pageTrees(globalThis.xv));\n";

/* --editor-tables: what the firmware readers given as modules (--editor-module gen/NAME.js=FILE, the generators' own
 * modules in docs/editor/web/fw) find in the machine's firmware: the wave names, the sounds' names, the effect tables,
 * the boards' (docs/editor/web/make_fx.py, make_rom_names.py) */
static const char TABLES_ENTRY[] =
	"import './native.js';\n"
	"import { platform } from './platform.js';\n"
	"import { tables } from '../gen/tables.js';\n"
	"const run = await platform.load('run/config.json');\n"
	"globalThis.__result = JSON.stringify(await tables(run.model, run.cards || {}, (t) => console.log(t)));\n";

/* --editor-module: a module of the run's beside the editor's own, by its name and its file's text */
#define MAX_EDITOR_MODULES 32
static const char *editor_modules[2 * MAX_EDITOR_MODULES + 2];
static int editor_module_count;

/* --editor-boxes: every page laid out as the window draws it (js/pageboxes.js), its elements' boxes instead */
static const char BOXES_ENTRY[] =
	"import './native.js';\n"
	"import './dom.js';\n"
	"import './app.js';\n"
	"import { pageBoxes } from './pageboxes.js';\n"
	"const only = globalThis.__host.options.only;\n"
	"globalThis.__result = JSON.stringify(await pageBoxes(globalThis.xv, only ? only.split(',') : null));\n";

/* --editor-source DIR, else SCEMU_EDITOR_SOURCE: the editor's files read from its sources before the built-in ones */
static const char *editor_source;

static int run_editor(scemu_t *m, const char *model, const char *config_json, const char *out_path, double limit,
                      bool boxes, bool tables, bool media, const char *only, const press_t *presses, int press_count,
                      const scemu_board_file_t *boards, int board_count)
{
	static editor_run_t e;
	e.m = m;
	e.boards = boards;
	e.board_count = board_count;
	e.model = model;
	scemu_set_midi_out(m, editor_midi_out, &e);
	static const char *files[2 * MAX_EDITOR_MODULES + 4];
	files[0] = "run/config.json";
	files[1] = config_json;
	for (int n = 0; n < 2 * editor_module_count; n++)
		files[2 + n] = editor_modules[n];
	files[2 + 2 * editor_module_count] = NULL;
	editor_host_ops_t ops = { editor_midi_send, editor_log, &e, editor_glass, media ? editor_machine : NULL };
	ops.board = editor_board;
	ops.region = editor_region;
	ops.number = editor_number;
	ops.source = editor_source;
	char options[4096];
	snprintf(options, sizeof(options), "{\"run\":\"1\"%s%s%s}", only ? ",\"only\":\"" : "", only ? only : "", only ? "\"" : "");
	editor_host_t *h = editor_host_create(&ops, options, files);
	if (!h || !editor_host_start(h, tables ? "js/scemu_tables.js" : boxes ? "js/scemu_boxes.js" : "js/scemu_trees.js",
	                             tables ? TABLES_ENTRY : boxes ? BOXES_ENTRY : EDITOR_ENTRY))
		return 1;
	const uint32_t rate = scemu_sample_rate(m);
	int32_t *const none[SCEMU_MAX_OUTPUTS] = { NULL };
	const size_t block = rate / 1000;
	uint64_t frames = 0;
	bool pressed[MAX_PRESSES] = { false }, released[MAX_PRESSES] = { false };
	while (!editor_host_done(h) && (double)frames / rate < limit)
	{
		apply_presses(m, presses, press_count, pressed, released, (double)frames / rate);
		scemu_render(m, none, block);
		frames += block;
		for (int port = 0; port < EDITOR_PORTS; port++)
			if (e.midi_len[port])
			{
				const size_t n = e.midi_len[port];
				e.midi_len[port] = 0;
				editor_host_receive(h, port, e.midi[port], n);
			}
		e.now = 1000.0 * (double)frames / rate;
		editor_host_advance(h, e.now);
	}
	const char *result = editor_host_done(h) ? editor_host_result(h) : NULL;
	fprintf(stderr, "editor: %s after %.1f s of the machine's time\n", result ? "done" : "not done", (double)frames / rate);
	int rc = 1;
	if (result && strncmp(result, "error: ", 7))
		rc = save_file(out_path, result, strlen(result)) ? 0 : 1;
	else if (result)
		fprintf(stderr, "%s\n", result);
	editor_host_destroy(h);
	return rc;
}

/* ---------------------------------------------------------------- the floppy disk */

/* --save-floppy: the disk held in memory, written to the file at the end */
typedef struct ram_floppy
{
	scemu_disk_t disk;
	uint8_t *data;
	size_t size;
} ram_floppy_t;

static bool ram_floppy_read(void *user, uint64_t block, uint32_t count, void *data)
{
	const ram_floppy_t *r = (const ram_floppy_t *)user;
	if ((block + count) * 512u > r->size)
		return false;
	memcpy(data, r->data + block * 512u, (size_t)count * 512u);
	return true;
}

static bool ram_floppy_write(void *user, uint64_t block, uint32_t count, const void *data)
{
	ram_floppy_t *r = (ram_floppy_t *)user;
	if ((block + count) * 512u > r->size)
		return false;
	memcpy(r->data + block * 512u, data, (size_t)count * 512u);
	return true;
}

/* ---------------------------------------------------------------- main */

/* ---------------------------------------------------------------- USB storage */

/* --usb-ls, --usb-put, --usb-get, --usb-mkdir, --usb-rm, --usb-eject, --usb-sysex, --usb-wait: done in order once the drive the
 * machine lends is ready, the machine run meanwhile and not heard (its time is not in the WAV) */
typedef enum usb_op_kind
{
	USB_LS,
	USB_PUT,
	USB_GET,
	USB_MKDIR,
	USB_RM,
	USB_EJECT,
	USB_SYSEX,
	USB_WAIT
} usb_op_kind_t;

typedef struct usb_op
{
	usb_op_kind_t kind;
	const char *a, *b;
	double wait;
} usb_op_t;

#define MAX_USB_OPS 512
#define USB_RUN_FRAMES 44u
#define USB_LIST_MAX 4096u
#define USB_SYSEX_MAX 4096u

/* what the machine sends while the steps run: kept from the USB MIDI port, and passed on to --midi-out's log */
typedef struct usb_heard
{
	int port;
	uint8_t bytes[USB_SYSEX_MAX];
	size_t count;
	scemu_midi_out_fn chain;
	void *chain_user;
} usb_heard_t;

typedef struct usb_run
{
	scemu_t *m;
	uint64_t frames;
} usb_run_t;

static void usb_heard_out(int port, const uint8_t *bytes, size_t count, void *user)
{
	usb_heard_t *h = (usb_heard_t *)user;
	if (port == h->port)
		for (size_t n = 0; n < count && h->count < USB_SYSEX_MAX; n++)
			h->bytes[h->count++] = bytes[n];
	if (h->chain)
		h->chain(port, bytes, count, h->chain_user);
}

static bool usb_run(void *user)
{
	usb_run_t *r = (usb_run_t *)user;
	static int32_t buf[2 * USB_RUN_FRAMES];
	int32_t *out[SCEMU_MAX_OUTPUTS] = { buf };
	scemu_render(r->m, out, USB_RUN_FRAMES);
	r->frames += USB_RUN_FRAMES;
	return true;
}

/* hex bytes, spaces allowed; "xx" is the Roland checksum of the bytes after the command (11 or 12) up to it */
static size_t usb_parse_sysex(const char *text, uint8_t *out, size_t size)
{
	size_t n = 0, sum_from = 0;
	for (const char *p = text; *p && n < size;)
	{
		if (isspace((unsigned char)*p))
		{
			p++;
			continue;
		}
		if ((p[0] == 'x' || p[0] == 'X') && (p[1] == 'x' || p[1] == 'X'))
		{
			unsigned sum = 0;
			for (size_t k = sum_from; k < n; k++)
				sum += out[k];
			out[n++] = (uint8_t)(-(int)sum & 0x7f);
			p += 2;
			continue;
		}
		if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1]))
			return 0;
		const char pair[3] = { p[0], p[1], 0 };
		out[n] = (uint8_t)strtoul(pair, NULL, 16);
		if (n >= 5 && n <= 6 && (out[n] == 0x11 || out[n] == 0x12) && !sum_from)
			sum_from = n + 1;
		n++;
		p += 2;
	}
	return n;
}

static void usb_print_bytes(const char *what, const uint8_t *bytes, size_t count)
{
	printf("usb: %s", what);
	for (size_t n = 0; n < count; n++)
		printf(" %02X", bytes[n]);
	printf("\n");
}

/* one exclusive message to the machine's USB MIDI port, and its replies until the first whole one or the wait */
static bool usb_sysex(scemu_t *m, usb_run_t *run, usb_heard_t *heard, int port, const char *text, double wait)
{
	uint8_t msg[USB_SYSEX_MAX];
	const size_t n = usb_parse_sysex(text, msg, sizeof(msg));
	if (!n || msg[0] != 0xf0 || msg[n - 1] != 0xf7)
	{
		fprintf(stderr, "usb: sysex %s: not an exclusive message in hex\n", text);
		return false;
	}
	usb_print_bytes("sysex ->", msg, n);
	heard->count = 0;
	while (!scemu_midi_write(m, port, msg, n, 0))
		usb_run(run);
	const uint32_t rate = scemu_sample_rate(m);
	const uint64_t from = run->frames, until = from + (uint64_t)(wait * rate);
	size_t start = 0;
	bool whole = false;
	while (run->frames < until && !whole)
	{
		usb_run(run);
		for (size_t k = start; k < heard->count; k++)
			if (heard->bytes[k] == 0xf7)
			{
				whole = true;
				break;
			}
	}
	for (size_t k = 0; k < heard->count; k++)
	{
		if (heard->bytes[k] != 0xf0)
			continue;
		size_t e = k;
		while (e < heard->count && heard->bytes[e] != 0xf7)
			e++;
		char what[64];
		snprintf(what, sizeof(what), "reply after %.3f s <-", (double)(run->frames - from) / rate);
		usb_print_bytes(what, heard->bytes + k, e < heard->count ? e - k + 1 : e - k);
		k = e;
	}
	if (!whole)
		printf("usb: no reply in %.1f s\n", wait);
	heard->count = 0;
	return true;
}


/* a node by its path from the volume's root, each name matched without regard to case */
static syfs_node usb_find(syfs_image *im, const char *path)
{
	static syfs_node kids[USB_LIST_MAX];
	syfs_node at = SYFS_ROOT;
	char name[256];
	while (*path)
	{
		while (*path == '/')
			path++;
		if (!*path)
			break;
		const size_t len = strcspn(path, "/");
		if (len >= sizeof(name))
			return SYFS_NO_NODE;
		memcpy(name, path, len);
		name[len] = 0;
		path += len;
		const size_t count = syfs_list(im, at, SYFS_REL_CHILDREN, kids, USB_LIST_MAX);
		syfs_node found = SYFS_NO_NODE;
		for (size_t k = 0; k < count && k < USB_LIST_MAX && found == SYFS_NO_NODE; k++)
		{
			syfs_info info;
			if (syfs_node_info(im, kids[k], &info) && info.name && !strcasecmp(info.name, name))
				found = kids[k];
		}
		if (found == SYFS_NO_NODE)
			return SYFS_NO_NODE;
		at = found;
	}
	return at;
}

typedef struct usb_held
{
	const uint8_t *data;
	size_t size;
} usb_held_t;

static size_t usb_held_read(void *user, uint64_t offset, void *buf, size_t n)
{
	const usb_held_t *h = (const usb_held_t *)user;
	if (offset >= h->size)
		return 0;
	if (n > h->size - offset)
		n = (size_t)(h->size - offset);
	memcpy(buf, h->data + offset, n);
	return n;
}

static void usb_ls(syfs_image *im, const char *path)
{
	static syfs_node kids[USB_LIST_MAX];
	const syfs_node dir = usb_find(im, path);
	if (dir == SYFS_NO_NODE)
	{
		printf("usb: no %s on the drive\n", path);
		return;
	}
	const size_t n = syfs_list(im, dir, SYFS_REL_CHILDREN, kids, USB_LIST_MAX);
	printf("usb: ls %s\n", path);
	for (size_t i = 0; i < n && i < USB_LIST_MAX; i++)
	{
		syfs_info info;
		if (syfs_node_info(im, kids[i], &info))
			printf("  %c %10llu  %s\n", info.type == SYFS_TYPE_DIRECTORY ? 'd' : '-', (unsigned long long)info.size,
			       info.name ? info.name : "");
	}
}

static bool usb_put(syfs_image *im, const char *local, const char *path)
{
	size_t size = 0;
	uint8_t *data = (uint8_t *)scemu_file_load(local, &size);
	const char *slash = strrchr(path, '/');
	char dir[1024];
	snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - path) : 0, path);
	const syfs_node parent = usb_find(im, dir);
	const usb_held_t held = { data, size };
	const syfs_io from = { (void *)&held, usb_held_read, NULL, size, NULL, NULL };
	const char *why = !data ? "cannot read the file" : parent == SYFS_NO_NODE ? "no such directory" : NULL;
	if (!why && syfs_import(im, parent, SYFS_TYPE_FILE, SYFS_AS_RAW, slash ? slash + 1 : path, &from) == SYFS_NO_NODE)
		why = syfs_error(im);
	if (why)
		fprintf(stderr, "usb: put %s %s: %s\n", local, path, why);
	else
		printf("usb: put %s -> %s, %zu bytes\n", local, path, size);
	free(data);
	return !why;
}

static bool usb_mkdir(syfs_image *im, const char *path)
{
	const char *slash = strrchr(path, '/');
	char dir[1024];
	snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - path) : 0, path);
	const syfs_node parent = usb_find(im, dir);
	const char *why = parent == SYFS_NO_NODE ? "no such directory" : NULL;
	if (!why && syfs_import(im, parent, SYFS_TYPE_DIRECTORY, SYFS_AS_RAW, slash ? slash + 1 : path, NULL) == SYFS_NO_NODE)
		why = syfs_error(im);
	if (why)
		fprintf(stderr, "usb: mkdir %s: %s\n", path, why);
	else
		printf("usb: mkdir %s\n", path);
	return !why;
}

static bool usb_rm(syfs_image *im, const char *path)
{
	const syfs_node n = usb_find(im, path);
	const char *why = n == SYFS_NO_NODE ? "no such file" : !syfs_remove(im, n) ? syfs_error(im) : NULL;
	if (why)
		fprintf(stderr, "usb: rm %s: %s\n", path, why);
	else
		printf("usb: rm %s\n", path);
	return !why;
}

static bool usb_get(syfs_image *im, const char *path, const char *local)
{
	const syfs_node n = usb_find(im, path);
	const size_t size = n == SYFS_NO_NODE ? 0 : syfs_read(im, n, SYFS_AS_RAW, 0, NULL, 0);
	uint8_t *data = (uint8_t *)malloc(size ? size : 1);
	const bool ok = n != SYFS_NO_NODE && data && syfs_read(im, n, SYFS_AS_RAW, 0, data, size) == size
		&& save_file(local, data, size);
	if (ok)
		printf("usb: get %s -> %s, %zu bytes\n", path, local, size);
	else
		fprintf(stderr, "usb: get %s %s failed\n", path, local);
	free(data);
	return ok;
}

/* each step with the drive's volume opened anew, so that what it reads is the drive's as it is */
static bool usb_script(scemu_t *m, const usb_op_t *ops, int count, scemu_midi_out_fn chain, void *chain_user)
{
	usb_run_t run = { m, 0 };
	/* the exclusive messages go to and come from the port named "usb" where the machine has one */
	static usb_heard_t heard;
	int ports;
	const scemu_midi_port_t *in = scemu_midi_inputs(m, &ports);
	int sysex_port = 0;
	for (int k = 0; k < ports; k++)
		if (!strcmp(in[k].key, "usb"))
			sysex_port = k;
	const scemu_midi_port_t *out = scemu_midi_outputs(m, &ports);
	heard.port = 0;
	for (int k = 0; k < ports; k++)
		if (!strcmp(out[k].key, "usb"))
			heard.port = k;
	heard.count = 0;
	heard.chain = chain;
	heard.chain_user = chain_user;
	scemu_set_midi_out(m, usb_heard_out, &heard);
	const uint32_t rate = scemu_sample_rate(m);
	scemu_usb_function_t f;
	scemu_usb_function(m, &f);
	static const char *const KIND[] = { "none", "storage", "MIDI", "other" };
	printf("usb: %04x:%04x %s, \"%s\" \"%s\" serial \"%s\"\n", f.vendor, f.product, KIND[f.kind], f.manufacturer, f.name,
	       f.serial);
	if (f.kind != SCEMU_USB_STORAGE)
	{
		scemu_set_midi_out(m, chain, chain_user);
		return true;
	}
	printf("usb: INQUIRY \"%s\", %llu blocks of %u bytes\n", f.inquiry, (unsigned long long)f.blocks, f.block_size);
	scusb_disk_t d;
	if (!scusb_disk_open(&d, m, usb_run, &run))
	{
		fprintf(stderr, "usb: no storage ready\n");
		return false;
	}
	bool ok = true;
	for (int k = 0; k < count && ok; k++)
	{
		const usb_op_t *op = &ops[k];
		const uint64_t from = run.frames, moved = d.moved;
		if (op->kind == USB_EJECT)
		{
			ok = scusb_disk_eject(&d);
			printf("usb: eject %s\n", ok ? "done" : "refused");
			continue;
		}
		if (op->kind == USB_SYSEX)
		{
			ok = usb_sysex(m, &run, &heard, sysex_port, op->a, op->wait);
			continue;
		}
		if (op->kind == USB_WAIT)
		{
			const uint64_t until = run.frames + (uint64_t)(atof(op->a) * rate);
			while (run.frames < until)
				usb_run(&run);
			printf("usb: waited %s s\n", op->a);
			continue;
		}
		const syfs_io io = scusb_disk_io(&d);
		char why[256];
		syfs_image *im = syfs_open(&io, why, sizeof(why));
		if (!im)
		{
			fprintf(stderr, "usb: the drive does not open: %s\n", why);
			ok = false;
			break;
		}
		if (op->kind == USB_LS)
			usb_ls(im, op->a);
		else if (op->kind == USB_PUT)
			ok = usb_put(im, op->a, op->b);
		else if (op->kind == USB_MKDIR)
			ok = usb_mkdir(im, op->a);
		else if (op->kind == USB_RM)
			ok = usb_rm(im, op->a);
		else
			ok = usb_get(im, op->a, op->b);
		syfs_close(im);
		printf("usb:   %llu blocks in %.2f s of the machine's time\n", (unsigned long long)(d.moved - moved),
		       (double)(run.frames - from) / rate);
	}
	scusb_disk_close(&d);
	scemu_set_midi_out(m, chain, chain_user);
	return ok;
}

/* --sample-receive, --sample-send: an S-760's sample by its Remote Mode over SCSI at a time of the run, the file the
 * record's 48 bytes and then its segments */
#define MAX_REMOTE_OPS 16

typedef struct remote_op
{
	double at;
	bool send;
	unsigned number;
	const char *path;
} remote_op_t;

static bool remote_step(scemu_t *m, const remote_op_t *op, int target)
{
	usb_run_t run = { m, 0 };
	const scremote_job_t job = { m, target, usb_run, NULL, &run, 2000000u };
	scremote_sample_t sample = {};
	char err[300] = "";
	bool ok;
	if (!op->send)
	{
		ok = scremote_receive(&job, op->number, &sample, err, sizeof(err));
		FILE *f = ok ? fopen(op->path, "wb") : NULL;
		ok = f && fwrite(sample.record, 1, SCREMOTE_RECORD, f) == SCREMOTE_RECORD
		     && fwrite(sample.wave, SCREMOTE_SEGMENT, sample.segments, f) == sample.segments;
		if (f && fclose(f))
			ok = false;
		if (!err[0] && !ok)
			snprintf(err, sizeof(err), "%s cannot be written", op->path);
	}
	else
	{
		FILE *f = fopen(op->path, "rb");
		long size = -1;
		if (f && !fseek(f, 0, SEEK_END))
			size = ftell(f), rewind(f);
		ok = f && size >= (long)SCREMOTE_RECORD && (size - SCREMOTE_RECORD) % SCREMOTE_SEGMENT == 0;
		sample.segments = ok ? (uint32_t)((size - SCREMOTE_RECORD) / SCREMOTE_SEGMENT) : 0;
		sample.wave = ok ? (uint8_t *)malloc(sample.segments ? (size_t)sample.segments * SCREMOTE_SEGMENT : 1) : NULL;
		ok = sample.wave && fread(sample.record, 1, SCREMOTE_RECORD, f) == SCREMOTE_RECORD
		     && fread(sample.wave, SCREMOTE_SEGMENT, sample.segments, f) == sample.segments;
		if (f)
			fclose(f);
		if (!ok)
			snprintf(err, sizeof(err), "%s is not a record and whole segments", op->path);
		else
			ok = scremote_send(&job, op->number, &sample, err, sizeof(err));
	}
	if (ok)
		printf("sample: %s %u, %u segments, %.2f s of the machine's time\n", op->send ? "sent" : "received", op->number,
		       sample.segments, (double)run.frames / scemu_sample_rate(m));
	else
		fprintf(stderr, "sample: %s %u: %s\n", op->send ? "send" : "receive", op->number, err);
	scremote_free(&sample);
	return ok;
}

static void usage(const char *argv0)
{
	fprintf(stderr, "usage: %s --board-contents BOARD.bin\n       %s --editor --run SCENARIO.js [MODEL|PROFILE] --temp DIR [--seconds LIMIT]   (DIR a scratch configuration: never the user's)\n"
	                "       %s <romdir> <out.wav> [--model ", argv0, argv0, argv0);
	size_t count;
	const scemu_model_info_t *models = scemu_models(&count);
	for (size_t n = 0, first = 1; n < count; n++)
		if (models[n].emulated)
			fprintf(stderr, "%s%s", first ? "" : "|", models[n].name), first = 0;
	fprintf(stderr, "] [--midi file.mid|file.rcp] [--midi-at SECONDS] [--midi-port N|KEY] [--seconds N] [--tail N]\n"
		"       [--rompath DIR] [--state boot.state] [--save-state FILE] [--nvram FILE | --mame-nvram FILE] [--save-nvram FILE | --save-mame-nvram FILE]\n"
		"       [--board srjv80:A..D=FILE | srx:E..H=FILE | srjv80:A..H=FILE (jv2080)] [--pcm-card FILE] [--data-card FILE [--data-card-protect]] [--save-data-card FILE]\n"
		"       [--simm A|B|C=MB] [--scsi ID=[cd:|hd:|mo:|syquest:]IMAGE | ID=cd|mo|syquest] [--cd-speed N] [--writable-disks] [--floppy IMAGE] [--save-floppy FILE] [--system-disk IMAGE]\n"
		"       [--press SECONDS BUTTON [HOLD]] [--dial SECONDS STEPS]\n"
		"       [--editor TREES.json [--editor-boxes | --editor-tables --editor-module NAME=FILE ...] [--editor-only MODE/PAGE,...] [--editor-media] [--editor-source SRC]]\n"
		"       [--option-board] [--digital-input [KEY=]RATE[+emphasis]] [--video-every SECONDS [--video-png PREFIX]]\n"
		"       [--ext-port none|mouse|rc100|rc100+mouse] [--mouse SECONDS DX DY] [--click SECONDS left|right [HOLD]]\n"
		"       [--pointer SECONDS X Y] [--remote SECONDS KEY [HOLD]] [--remote-dial SECONDS STEPS]\n"
		"       [--lcd-every SECONDS [--lcd-pgm PREFIX]] [--no-boot] [--no-factory | --factory] [--raw words.bin] [--all-outputs] [--input PAIR=FILE.wav] [--plug [in:|out:]KEY,...|none|in:none|out:none] [--analog[=VARIANT]] [--active-sensing] [--midi-rate BAUD] [--no-jit] [--fix-timer-relink] [--fix-xfer-masked] [--fix-dt1-dp]\n"
		"       [--map sc55|sc88|sc88pro|sc8850] [--computer midi|pc1|pc2|usb] [--start-up midi|usb] [--midi-out FILE]\n"
		"       [--dump-ram DIR BASE SIZE --dump-at SECONDS ...] [--program-id]\n"
		"       [--usb-in SECONDS] [--usb-out SECONDS] (the USB cable put in or taken out then; --usb: in from power-on)\n"
		"       [--usb [--usb-at SECONDS] [--usb-ls PATH] [--usb-put FILE PATH] [--usb-get PATH FILE] [--usb-mkdir PATH] [--usb-rm PATH] [--usb-eject]\n"
		"              [--usb-sysex-wait SECONDS] [--usb-sysex HEX] [--usb-wait SECONDS] ...]\n"
		"       (--usb-sysex: to the USB MIDI port where the machine has one, xx the Roland checksum; replies printed)\n"
		"       [--scsi-host ID] [--sample-target ID] [--sample-receive SECONDS N FILE] [--sample-send SECONDS N FILE] ...\n"
		"       (an S-760's sample N, 0-511, by its Remote Mode over SCSI, the unit put in it by the run's MIDI: FILE its record and segments)\n"
		"       (--plug: the jacks with a plug in, by the panel's keys; in a direction named, every jack not named is empty, the other\n"
		"        direction stays plugged; in: or out: picks the inputs' or the outputs' key where both have it; none: no input jack)\n"
		"buttons, by the editor's panels' names (host/keys.c):");
	for (int n = 0; scemu_key_at(n); n++)
		fprintf(stderr, " %s", scemu_key_at(n));
	/* each model's own names, once for the models that share them */
	size_t model_count;
	const scemu_model_info_t *all = scemu_models(&model_count);
	std::string told;
	for (size_t m = 0; m < model_count; m++)
	{
		std::string names;
		for (int n = 0; all[m].emulated && scemu_key_of_at(all[m].name, n); n++)
			names += std::string(" ") + scemu_key_of_at(all[m].name, n);
		if (names.empty() || told.find("|" + names + "|") != std::string::npos)
			continue;
		told += "|" + names + "|";
		fprintf(stderr, "\nthe %s's keys also as:%s", all[m].title, names.c_str());
	}
	fprintf(stderr, "\nthe RC-100's keys (--remote):");
	for (int n = 0; scemu_remote_key_at(n); n++)
		fprintf(stderr, " %s", scemu_remote_key_at(n));
	fprintf(stderr, "\n");
}

static const char *lcd_pgm;
static const char *video_png;

static void png_chunk(FILE *f, const char *type, const uint8_t *data, uint32_t size)
{
	const uint8_t head[8] = { (uint8_t)(size >> 24), (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size,
	                          (uint8_t)type[0], (uint8_t)type[1], (uint8_t)type[2], (uint8_t)type[3] };
	uLong crc = crc32(0, head + 4, 4);
	if (size)
		crc = crc32(crc, data, size);
	const uint8_t tail[4] = { (uint8_t)(crc >> 24), (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)crc };
	fwrite(head, 1, 8, f);
	fwrite(data, 1, size, f);
	fwrite(tail, 1, 4, f);
}

/* an RGBA frame as an RGB PNG, its rows unfiltered */
static bool write_png(const char *path, const uint8_t *rgba, int width, int height)
{
	const size_t row = (size_t)width * 3 + 1, raw_size = row * (size_t)height;
	uint8_t *raw = (uint8_t *)malloc(raw_size);
	uLongf packed_size = compressBound((uLong)raw_size);
	uint8_t *packed = (uint8_t *)malloc(packed_size);
	FILE *f = raw && packed ? fopen(path, "wb") : NULL;
	bool ok = f != NULL;
	if (ok)
	{
		for (int y = 0; y < height; y++)
		{
			uint8_t *r = raw + row * (size_t)y;
			r[0] = 0;
			for (int x = 0; x < width; x++)
				memcpy(r + 1 + 3 * x, rgba + 4 * ((size_t)y * width + x), 3);
		}
		ok = compress2(packed, &packed_size, raw, (uLong)raw_size, 9) == Z_OK;
	}
	if (ok)
	{
		static const uint8_t SIGNATURE[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
		const uint8_t ihdr[13] = { (uint8_t)(width >> 24), (uint8_t)(width >> 16), (uint8_t)(width >> 8), (uint8_t)width,
		                           (uint8_t)(height >> 24), (uint8_t)(height >> 16), (uint8_t)(height >> 8), (uint8_t)height,
		                           8, 2, 0, 0, 0 };
		fwrite(SIGNATURE, 1, 8, f);
		png_chunk(f, "IHDR", ihdr, 13);
		png_chunk(f, "IDAT", packed, (uint32_t)packed_size);
		png_chunk(f, "IEND", NULL, 0);
	}
	if (f)
		ok = fclose(f) == 0 && ok;
	free(packed);
	free(raw);
	return ok;
}

/* --video-every: each video output's frame, as a PNG with --video-png, else a line with its generation and the
 * FNV-1a hash of its R, G and B bytes */
static void print_video(scemu_t *m, double at)
{
	int count;
	const scemu_video_output_t *outputs = scemu_video_outputs(m, &count);
	for (int n = 0; n < count; n++)
	{
		int width, height;
		scemu_video_size(m, n, &width, &height);
		const size_t size = (size_t)width * height * 4;
		uint8_t *rgba = (uint8_t *)malloc(size);
		if (!rgba || !scemu_video(m, n, rgba, size))
		{
			free(rgba);
			continue;
		}
		if (video_png)
		{
			char path[1024];
			snprintf(path, sizeof(path), "%s%s_%07.2f.png", video_png, outputs[n].key, at);
			if (!write_png(path, rgba, width, height))
				fprintf(stderr, "cannot write %s\n", path);
		}
		else
		{
			uint32_t h = 0x811c9dc5u;
			for (size_t i = 0; i < size; i++)
				if ((i & 3) != 3)
					h = (h ^ rgba[i]) * 0x01000193u;
			printf("%7.2f s |%s %d x %d, generation %u, rgb %08x", at, outputs[n].name, width, height,
			       scemu_video_generation(m, n), h);
			int out, x, y;
			if (scemu_pointer_position(m, &out, &x, &y) && out == n)
				printf(", pointer %d,%d", x, y);
			printf("|\n");
		}
		free(rgba);
	}
}

/* --midi-out FILE: what the machine sends, a line a message as it comes: the time of the block it came in, the
 * port's key and the bytes */
typedef struct midi_log
{
	FILE *f;
	const scemu_midi_port_t *ports;
	int count;
	double at;
} midi_log_t;

static void midi_log_out(int port, const uint8_t *bytes, size_t count, void *user)
{
	midi_log_t *log = (midi_log_t *)user;
	fprintf(log->f, "%9.4f %s", log->at, port >= 0 && port < log->count ? log->ports[port].key : "?");
	for (size_t n = 0; n < count; n++)
		fprintf(log->f, " %02x", bytes[n]);
	fputc('\n', log->f);
}

/* a MIDI input by its number or its key in the model's list; -1 if it has none such */
static int midi_input_named(const char *model, const char *name)
{
	const scemu_model_info_t *info = scemu_model_info(model);
	char *end;
	const long n = strtol(name, &end, 10);
	if (!*end && end != name)
		return n >= 0 && (!info->midi_input_count || n < info->midi_input_count) ? (int)n : -1;
	for (int i = 0; i < info->midi_input_count; i++)
		if (!strcmp(info->midi_inputs[i].key, name))
			return i;
	return -1;
}

static void write_pgm(const uint8_t *frame, int width, int height, double at)
{
	char path[1024];
	snprintf(path, sizeof(path), "%s%07.2f.pgm", lcd_pgm, at);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P5 %d %d 255\n", width, height);
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++)
			fputc(255 - frame[y * width + x], f);
	fclose(f);
}

static void print_lcd(scemu_t *m, double at)
{
	if (scemu_display_kind(m) == SCEMU_DISPLAY_GRAPHIC)
	{
		static uint8_t frame[SCEMU_BITMAP_PIXELS];
		int width, height;
		scemu_bitmap(m, frame);
		scemu_bitmap_size(m, &width, &height);
		if (lcd_pgm)
		{
			write_pgm(frame, width, height, at);
			return;
		}
		printf("%7.2f s |bitmap, generation %u|\n", at, scemu_bitmap_generation(m));
		for (int y = 0; y < height; y += 2)
		{
			char line[SCEMU_BITMAP_MAX_WIDTH / 2 + 1];
			for (int x = 0; x < width; x += 2)
			{
				int dots = 0;
				for (int dy = 0; dy < 2; dy++)
					for (int dx = 0; dx < 2; dx++)
						dots += frame[(y + dy) * width + x + dx] >= 128;
				line[x / 2] = " .:+#"[dots];
			}
			line[width / 2] = '\0';
			printf("          |%s|\n", line);
		}
		return;
	}
	char l1[41], l2[41];
	scemu_lcd_text(m, l1, l2);
	printf("%7.2f s |%s|\n          |%s|\n", at, l1, l2);
}

int main(int argc, char **argv)
{
	/* --editor --run FILE.js: a scenario of the end-to-end tests (run.h) */
	if (argc >= 3 && !strcmp(argv[1], "--editor") && !strcmp(argv[2], "--run"))
		return run_scenario(argc - 3, argv + 3);
	/* --board-contents FILE: what a board's image lists, as the editor asks its host (run.py's /run/board/) */
	if (argc == 3 && !strcmp(argv[1], "--board-contents"))
	{
		scemu_board_info_t info;
		const scemu_board_file_t board = { scemu_board_identify_file(argv[2], &info) ? info.kind : SCEMU_SLOT_SRJV80, 0, argv[2] };
		char *json = scmachine_board_contents(&board, 1, board.kind == SCEMU_SLOT_SRX ? 4 : 0);
		if (!json)
		{
			fprintf(stderr, "%s: not a board's image\n", argv[2]);
			return 1;
		}
		puts(json);
		free(json);
		return 0;
	}
	if (argc < 3)
	{
		usage(argv[0]);
		return 2;
	}
	if (!editor_source)
		editor_source = getenv("SCEMU_EDITOR_SOURCE");
	const char *midi_path = NULL, *state_path = NULL, *save_state_path = NULL, *raw_path = NULL;
	const char *nvram_path = NULL, *save_nvram_path = NULL, *rompath = NULL;
	const char *pcm_card_path = NULL, *data_card_path = NULL, *save_data_card_path = NULL, *editor_path = NULL, *editor_only = NULL;
	bool editor_boxes = false, editor_tables = false, editor_media = false;
	const char *model = "xv3080";
	bool data_card_protect = false;
	bool nvram_mame = false, save_nvram_mame = false, all_outputs = false, active_sensing = false, no_boot = false, no_factory = false, force_factory = false;
	double seconds = 0, tail = 2.0, midi_at = 0, lcd_every = 0, video_every = 0;
	bool option_board = false;
	/* --analog[=VARIANT]: the analog output stage on, at a variant the model names */
	const char *analog = NULL;
	const char *digital_spec[SCEMU_MAX_INPUTS];
	const char *plug_spec = NULL;
	int digital_spec_count = 0;
	const char *ext_port = NULL;
	/* --dump-ram: the CPU's space from BASE, SIZE bytes, into DIR/ram_NN.bin at each --dump-at, the lamps (scemu_leds)
	 * into DIR/leds_NN.txt (tools/find_mode_byte.py) */
	const char *dump_dir = NULL;
	uint32_t dump_base = 0, dump_size = 0;
	double dump_at[64];
	int dump_count = 0;
	bool program_id = false;
	uint32_t midi_rate = 31250;
	int midi_port = 0;
	bool midi_port_given = false;
	const char *midi_port_name = NULL, *midi_out_path = NULL;
	scemu_map_t map = SCEMU_MAP_NATIVE;
	int computer = -1, start_up = -1;
	scemu_config_t config = { 0 };
	scemu_board_file_t boards[SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS];
	int board_count = 0;
	static press_t presses[MAX_PRESSES];
	int press_count = 0;
	unsigned simm_mb[SCEMU_BUILD_SIMM_SLOTS] = { 0 };
	scemu_medium_file_t units[SCEMU_DRIVES];
	int unit_count = 0;
	unsigned cd_speed = 0;
	bool writable_disks = false;
	const char *floppy_path = NULL, *save_floppy_path = NULL, *system_disk_path = NULL;
	const char *input_spec[SCEMU_MAX_INPUTS];
	int input_spec_count = 0;
	static usb_op_t usb_ops[MAX_USB_OPS];
	int usb_op_count = 0;
	bool usb_plug = false;
	double usb_at = 0, usb_sysex_wait = 1.0;
	static remote_op_t remote_ops[MAX_REMOTE_OPS];
	int remote_op_count = 0, remote_next = 0, scsi_host_id = -1, sample_target = -1;

	for (int n = 3; n < argc; n++)
	{
		if (!strcmp(argv[n], "--editor") && n + 1 < argc)
			editor_path = argv[++n];
		else if (!strcmp(argv[n], "--editor-boxes"))
			editor_boxes = true;
		else if (!strcmp(argv[n], "--editor-tables"))
			editor_tables = true;
		else if (!strcmp(argv[n], "--editor-module") && n + 1 < argc && editor_module_count < MAX_EDITOR_MODULES)
		{
			const char *spec = argv[++n], *eq = strchr(spec, '=');
			size_t size;
			char *text = eq ? (char *)scemu_file_load(eq + 1, &size) : NULL;
			if (!text)
			{
				fprintf(stderr, "--editor-module %s: no NAME=FILE, or the file cannot be read\n", spec);
				return 2;
			}
			char *name = (char *)malloc((size_t)(eq - spec) + 1), *whole = (char *)malloc(size + 1);
			if (!name || !whole)
				return 1;
			memcpy(name, spec, (size_t)(eq - spec));
			name[eq - spec] = 0;
			memcpy(whole, text, size);
			whole[size] = 0;
			free(text);
			editor_modules[2 * editor_module_count] = name;
			editor_modules[2 * editor_module_count + 1] = whole;
			editor_module_count++;
		}
		else if (!strcmp(argv[n], "--editor-source") && n + 1 < argc)
			editor_source = argv[++n];
		else if (!strcmp(argv[n], "--editor-media"))
			editor_media = true;
		else if (!strcmp(argv[n], "--editor-only") && n + 1 < argc)
			editor_only = argv[++n];
		else if (!strcmp(argv[n], "--midi") && n + 1 < argc)
			midi_path = argv[++n];
		else if (!strcmp(argv[n], "--model") && n + 1 < argc)
		{
			model = argv[++n];
			const scemu_model_info_t *info = scemu_model_info(model);
			if (!info || !info->emulated)
			{
				usage(argv[0]);
				return 2;
			}
		}
		else if (!strcmp(argv[n], "--pcm-card") && n + 1 < argc)
			pcm_card_path = argv[++n];
		else if (!strcmp(argv[n], "--data-card") && n + 1 < argc)
			data_card_path = argv[++n];
		else if (!strcmp(argv[n], "--data-card-protect"))
			data_card_protect = true;
		else if (!strcmp(argv[n], "--save-data-card") && n + 1 < argc)
			save_data_card_path = argv[++n];
		else if (!strcmp(argv[n], "--midi-port") && n + 1 < argc)
		{
			midi_port_name = argv[++n];
			midi_port_given = true;
		}
		else if (!strcmp(argv[n], "--map") && n + 1 < argc)
		{
			const char *name = argv[++n];
			map = !strcmp(name, "sc55") ? SCEMU_MAP_SC55 : !strcmp(name, "sc88") ? SCEMU_MAP_SC88
			    : !strcmp(name, "sc88pro") ? SCEMU_MAP_SC88PRO : !strcmp(name, "sc8850") ? SCEMU_MAP_SC8850 : SCEMU_MAP_NATIVE;
			if (map == SCEMU_MAP_NATIVE)
			{
				usage(argv[0]);
				return 2;
			}
		}
		else if (!strcmp(argv[n], "--start-up") && n + 1 < argc)
		{
			const char *name = argv[++n];
			start_up = !strcmp(name, "usb") ? 1 : !strcmp(name, "midi") ? 0 : -1;
			if (start_up < 0)
			{
				fprintf(stderr, "--start-up takes midi or usb\n");
				return 1;
			}
		}
		else if (!strcmp(argv[n], "--computer") && n + 1 < argc)
		{
			const char *name = argv[++n];
			computer = !strcmp(name, "midi") ? SCEMU_COMPUTER_MIDI : !strcmp(name, "pc1") ? SCEMU_COMPUTER_PC1
			         : !strcmp(name, "pc2") ? SCEMU_COMPUTER_PC2 : !strcmp(name, "usb") || !strcmp(name, "mac") ? SCEMU_COMPUTER_MAC : -1;
			if (computer < 0)
			{
				usage(argv[0]);
				return 2;
			}
		}
		else if (!strcmp(argv[n], "--midi-out") && n + 1 < argc)
			midi_out_path = argv[++n];
		else if (!strcmp(argv[n], "--midi-at") && n + 1 < argc)
			midi_at = atof(argv[++n]);
		else if (!strcmp(argv[n], "--seconds") && n + 1 < argc)
			seconds = atof(argv[++n]);
		else if (!strcmp(argv[n], "--tail") && n + 1 < argc)
			tail = atof(argv[++n]);
		else if (!strcmp(argv[n], "--state") && n + 1 < argc)
			state_path = argv[++n];
		else if (!strcmp(argv[n], "--save-state") && n + 1 < argc)
			save_state_path = argv[++n];
		else if (!strcmp(argv[n], "--rompath") && n + 1 < argc)
			rompath = argv[++n];
		else if (!strcmp(argv[n], "--nvram") && n + 1 < argc)
			nvram_path = argv[++n], nvram_mame = false;
		else if (!strcmp(argv[n], "--mame-nvram") && n + 1 < argc)
			nvram_path = argv[++n], nvram_mame = true;
		else if (!strcmp(argv[n], "--save-nvram") && n + 1 < argc)
			save_nvram_path = argv[++n], save_nvram_mame = false;
		else if (!strcmp(argv[n], "--save-mame-nvram") && n + 1 < argc)
			save_nvram_path = argv[++n], save_nvram_mame = true;
		else if (!strcmp(argv[n], "--fix-timer-relink"))
			config.fixes |= SCEMU_FIX_TIMER_RELINK;
		else if (!strcmp(argv[n], "--fix-xfer-masked"))
			config.fixes |= SCEMU_FIX_XFER_MASKED;
		else if (!strcmp(argv[n], "--fix-dt1-dp"))
			config.fixes |= SCEMU_FIX_DT1_DP;
		else if (!strcmp(argv[n], "--no-jit"))
			config.sh2_interpreter = true;
		else if (!strcmp(argv[n], "--no-factory"))
			no_factory = true;
		else if (!strcmp(argv[n], "--factory"))
			force_factory = true;
		else if (!strcmp(argv[n], "--no-boot"))
			no_boot = true;
		else if (!strcmp(argv[n], "--raw") && n + 1 < argc)
			raw_path = argv[++n];
		else if (!strcmp(argv[n], "--all-outputs"))
			all_outputs = true;
		else if (!strcmp(argv[n], "--input") && n + 1 < argc && input_spec_count < SCEMU_MAX_INPUTS)
			input_spec[input_spec_count++] = argv[++n];
		else if (!strcmp(argv[n], "--plug") && n + 1 < argc)
			plug_spec = argv[++n];
		else if (!strcmp(argv[n], "--active-sensing"))
			active_sensing = true;
		else if (!strcmp(argv[n], "--analog"))
			analog = "";
		else if (!strncmp(argv[n], "--analog=", 9))
			analog = argv[n] + 9;
		else if (!strcmp(argv[n], "--midi-rate") && n + 1 < argc)
			midi_rate = (uint32_t)atoi(argv[++n]);
		else if (!strcmp(argv[n], "--lcd-every") && n + 1 < argc)
			lcd_every = atof(argv[++n]);
		else if (!strcmp(argv[n], "--video-every") && n + 1 < argc)
			video_every = atof(argv[++n]);
		else if (!strcmp(argv[n], "--video-png") && n + 1 < argc)
			video_png = argv[++n];
		else if (!strcmp(argv[n], "--option-board"))
			option_board = true;
		else if (!strcmp(argv[n], "--digital-input") && n + 1 < argc)
		{
			/* the signal at a digital input, [KEY=]RATE[+emphasis]: the pair by its key, the first digital one without */
			if (digital_spec_count < SCEMU_MAX_INPUTS)
				digital_spec[digital_spec_count++] = argv[n + 1];
			n++;
		}
		else if (!strcmp(argv[n], "--dump-ram") && n + 3 < argc)
		{
			dump_dir = argv[++n];
			dump_base = (uint32_t)strtoul(argv[++n], NULL, 0);
			dump_size = (uint32_t)strtoul(argv[++n], NULL, 0);
		}
		else if (!strcmp(argv[n], "--dump-at") && n + 1 < argc && dump_count < 64)
			dump_at[dump_count++] = atof(argv[++n]);
		else if (!strcmp(argv[n], "--program-id"))
			program_id = true;
		else if (!strcmp(argv[n], "--simm") && n + 1 < argc)
		{
			const char *spec = argv[++n];
			const int slot = (spec[0] | 0x20) - 'a';
			if (slot < 0 || slot >= SCEMU_BUILD_SIMM_SLOTS || spec[1] != '=')
			{
				usage(argv[0]);
				return 2;
			}
			simm_mb[slot] = (unsigned)atoi(spec + 2);
		}
		else if (!strcmp(argv[n], "--scsi") && n + 1 < argc && unit_count < SCEMU_DRIVES)
		{
			if (!scemu_medium_parse(argv[++n], &units[unit_count]) || units[unit_count].kind == SCEMU_MEDIUM_FLOPPY)
			{
				usage(argv[0]);
				return 2;
			}
			unit_count++;
		}
		else if (!strcmp(argv[n], "--cd-speed") && n + 1 < argc)
			cd_speed = (unsigned)atoi(argv[++n]);
		else if (!strcmp(argv[n], "--lcd-pgm") && n + 1 < argc)
			lcd_pgm = argv[++n];
		else if (!strcmp(argv[n], "--writable-disks"))
			writable_disks = true;
		else if (!strcmp(argv[n], "--floppy") && n + 1 < argc)
			floppy_path = argv[++n];
		else if (!strcmp(argv[n], "--system-disk") && n + 1 < argc)
			system_disk_path = argv[++n];
		else if (!strcmp(argv[n], "--save-floppy") && n + 1 < argc)
			save_floppy_path = argv[++n];
		else if (!strcmp(argv[n], "--board") && n + 1 < argc && board_count < SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS)
		{
			if (!scemu_board_parse(argv[++n], &boards[board_count]))
			{
				usage(argv[0]);
				return 2;
			}
			board_count++;
		}
		else if ((!strcmp(argv[n], "--dial") || !strcmp(argv[n], "--remote-dial")) && n + 2 < argc && press_count < MAX_PRESSES)
		{
			press_t *p = &presses[press_count++];
			memset(p, 0, sizeof(*p));
			p->kind = argv[n][2] == 'd' ? PRESS_DIAL : PRESS_REMOTE_DIAL;
			p->at = atof(argv[n + 1]);
			p->x = atoi(argv[n + 2]);
			n += 2;
		}
		else if ((!strcmp(argv[n], "--usb-in") || !strcmp(argv[n], "--usb-out")) && n + 1 < argc && press_count < MAX_PRESSES)
		{
			press_t *p = &presses[press_count++];
			memset(p, 0, sizeof(*p));
			p->kind = PRESS_USB;
			p->button = argv[n][6] == 'i';
			p->at = atof(argv[++n]);
		}
		else if ((!strcmp(argv[n], "--mouse") || !strcmp(argv[n], "--pointer")) && n + 3 < argc && press_count < MAX_PRESSES)
		{
			press_t *p = &presses[press_count++];
			memset(p, 0, sizeof(*p));
			p->kind = argv[n][2] == 'm' ? PRESS_MOVE : PRESS_POINTER;
			p->at = atof(argv[n + 1]);
			p->x = atoi(argv[n + 2]);
			p->y = atoi(argv[n + 3]);
			n += 3;
		}
		else if ((!strcmp(argv[n], "--press") || !strcmp(argv[n], "--click") || !strcmp(argv[n], "--remote")) && n + 2 < argc &&
		         press_count < MAX_PRESSES)
		{
			press_t *p = &presses[press_count];
			memset(p, 0, sizeof(*p));
			p->kind = argv[n][2] == 'p' ? PRESS_BUTTON : argv[n][2] == 'c' ? PRESS_CLICK : PRESS_REMOTE;
			p->at = atof(argv[n + 1]);
			p->hold = p->kind == PRESS_BUTTON ? 0.25 : 0.12;
			p->key = argv[n + 2];
			n += 2;
			if (n + 1 < argc && argv[n + 1][0] != '-')
				p->hold = atof(argv[++n]);
			if (p->kind == PRESS_CLICK)
			{
				p->button = !strcmp(p->key, "left") ? (int)SCEMU_MOUSE_LEFT : !strcmp(p->key, "right") ? (int)SCEMU_MOUSE_RIGHT : 0;
				if (!p->button)
				{
					fprintf(stderr, "--click takes left or right\n");
					return 2;
				}
			}
			else if (p->kind == PRESS_REMOTE && (p->button = scemu_remote_key_named(p->key)) < 0)
			{
				fprintf(stderr, "unknown RC-100 key %s\n", p->key);
				usage(argv[0]);
				return 2;
			}
			press_count++;
		}
		else if (!strcmp(argv[n], "--usb"))
			usb_plug = true;
		else if (!strcmp(argv[n], "--usb-at") && n + 1 < argc)
			usb_at = atof(argv[++n]);
		else if (!strcmp(argv[n], "--scsi-host") && n + 1 < argc)
			scsi_host_id = atoi(argv[++n]);
		else if (!strcmp(argv[n], "--sample-target") && n + 1 < argc)
			sample_target = atoi(argv[++n]);
		else if ((!strcmp(argv[n], "--sample-receive") || !strcmp(argv[n], "--sample-send")) && n + 3 < argc
		         && remote_op_count < MAX_REMOTE_OPS)
		{
			remote_ops[remote_op_count++] = (remote_op_t){ atof(argv[n + 1]), argv[n][9] == 's', (unsigned)strtoul(argv[n + 2], NULL, 10),
			                                               argv[n + 3] };
			n += 3;
		}
		else if (!strcmp(argv[n], "--usb-eject") && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_EJECT, NULL, NULL, 0 };
		else if (!strcmp(argv[n], "--usb-ls") && n + 1 < argc && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_LS, argv[n + 1], NULL, 0 }, n++;
		else if (!strcmp(argv[n], "--usb-mkdir") && n + 1 < argc && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_MKDIR, argv[n + 1], NULL, 0 }, n++;
		else if (!strcmp(argv[n], "--usb-rm") && n + 1 < argc && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_RM, argv[n + 1], NULL, 0 }, n++;
		else if (!strcmp(argv[n], "--usb-sysex") && n + 1 < argc && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_SYSEX, argv[n + 1], NULL, usb_sysex_wait }, n++;
		else if (!strcmp(argv[n], "--usb-sysex-wait") && n + 1 < argc)
			usb_sysex_wait = atof(argv[++n]);
		else if (!strcmp(argv[n], "--usb-wait") && n + 1 < argc && usb_op_count < MAX_USB_OPS)
			usb_ops[usb_op_count++] = (usb_op_t){ USB_WAIT, argv[n + 1], NULL, 0 }, n++;
		else if ((!strcmp(argv[n], "--usb-put") || !strcmp(argv[n], "--usb-get")) && n + 2 < argc && usb_op_count < MAX_USB_OPS)
		{
			usb_ops[usb_op_count++] = (usb_op_t){ argv[n][6] == 'p' ? USB_PUT : USB_GET, argv[n + 1], argv[n + 2], 0 };
			n += 2;
		}
		else if (!strcmp(argv[n], "--ext-port") && n + 1 < argc)
		{
			ext_port = argv[++n];
			if (scemu_ext_port_named(ext_port) < 0)
			{
				usage(argv[0]);
				return 2;
			}
		}
		else
		{
			usage(argv[0]);
			return 2;
		}
	}

	for (int k = 0; k < press_count; k++)
		if (presses[k].kind == PRESS_BUTTON && (presses[k].button = scemu_key_named(model, presses[k].key)) < 0)
		{
			fprintf(stderr, "unknown button %s\n", presses[k].key);
			usage(argv[0]);
			return 2;
		}
	if (midi_port_name && (midi_port = midi_input_named(model, midi_port_name)) < 0)
	{
		fprintf(stderr, "--midi-port: the %s has no MIDI input %s\n", model, midi_port_name);
		return 2;
	}

	char err[1024];
	/* the parts, as a front end gives them (host/build.h): the card, the memory and the state read here, so that
	 * one not there is an error rather than a blank */
	size_t card_size = 0, state_size = 0;
	void *card = NULL, *state = NULL;
	/* a SmartMedia is a drive, read in its file; with --save-data-card the file is copied there first
	 * and the machine writes the copy */
	const bool card_drive = data_card_path && scemu_card_drive_kind(model) != SCEMU_MEDIUM_NONE;
	const char *card_file = NULL;
	if (card_drive)
	{
		card_file = data_card_path;
		if (save_data_card_path)
		{
			if (!copy_file(data_card_path, save_data_card_path))
			{
				fprintf(stderr, "cannot copy %s to %s\n", data_card_path, save_data_card_path);
				return 1;
			}
			card_file = save_data_card_path;
		}
		FILE *f = fopen(card_file, "rb");
		if (!f)
		{
			fprintf(stderr, "%s: cannot read\n", card_file);
			return 1;
		}
		fclose(f);
	}
	else if (data_card_path && !(card = scemu_card_load(data_card_path, &card_size)))
	{
		fprintf(stderr, "%s: cannot read\n", data_card_path);
		return 1;
	}
	size_t nvram_size = 0;
	void *nvram_check = nvram_path ? scemu_file_load(nvram_path, &nvram_size) : NULL;
	if (nvram_path && !nvram_check)
	{
		fprintf(stderr, "cannot read %s\n", nvram_path);
		return 1;
	}
	free(nvram_check);
	if (state_path && !nvram_path && !no_boot)
		state = scemu_file_load(state_path, &state_size);
	/* a Sound Canvas's computer switch, read as it comes up: USB on the SC-8850 and the SC-8820 unless asked; a
	 * computer on the SD-80's and SD-90's USB unless asked */
	if (computer < 0)
		computer = scemu_model_info(model)->usb ? SCEMU_COMPUTER_MAC : SCEMU_COMPUTER_MIDI;
	if (floppy_path && !save_floppy_path && unit_count < SCEMU_DRIVES)
	{
		scemu_medium_file_t lit = { SCEMU_DRIVE_FLOPPY(0), SCEMU_MEDIUM_FLOPPY, floppy_path };
		units[unit_count++] = lit;
	}
	scemu_rom_path_t rom_paths[8 + SCEMU_WAVE_CHIPS];
	static char rom_path_store[8 + SCEMU_WAVE_CHIPS][SCEMU_ROM_PATH_LEN];
	const int rom_path_count = rompath ? scemu_rom_paths_in(model, rompath, rom_paths, rom_path_store, 8 + SCEMU_WAVE_CHIPS) : 0;
	for (int n = 0; n < rom_path_count; n++)
		fprintf(stderr, "%s: %s\n", rom_paths[n].role, rom_paths[n].path);
	const scemu_build_t build = {
		.model = model, .romdir = argv[1], .rom_paths = rom_paths, .rom_path_count = rom_path_count, .config = config, .boards = boards, .board_count = board_count,
		.pcm_card = pcm_card_path, .card = card, .card_size = card_size, .card_file = card_file,
		.card_protect = data_card_protect, .card_writable = card_file && save_data_card_path,
		.simm = { simm_mb[0], simm_mb[1], simm_mb[2] }, .media = units, .media_count = unit_count, .cd_speed = cd_speed, .disks_writable = writable_disks,
		.system_disk = system_disk_path, .option_board = option_board, .ext_port = ext_port,
		.nvram_file = nvram_path, .nvram_mame = nvram_mame, .computer = computer,
		.factory = no_factory ? SCEMU_FACTORY_NEVER : force_factory && !nvram_path ? SCEMU_FACTORY_ALWAYS : SCEMU_FACTORY_BLANK,
		.state = state, .state_size = state_size,
	};
	scemu_built_t built;
	scemu_t *m = scemu_build_open(&build, &built, err, sizeof(err));
	if (!m)
	{
		fprintf(stderr, "%s\n", err);
		return 1;
	}
	if (built.option_without)
		fprintf(stderr, "started without the %s: %s\n", scemu_model_info(model)->sockets.option_board, built.option_without);
	/* the floppy with --save-floppy: a copy in memory (a blank 1.44 MB disk without --floppy), written to that file at
	 * the end; without it --floppy is one of the builder's media, written back with --writable-disks */
	static ram_floppy_t ram_floppy;
	if (save_floppy_path)
	{
		ram_floppy.data = floppy_path ? (uint8_t *)scemu_file_load(floppy_path, &ram_floppy.size) : (uint8_t *)calloc(1, ram_floppy.size = 1474560);
		if (!ram_floppy.data || ram_floppy.size % 512)
		{
			fprintf(stderr, "%s: cannot read a floppy image\n", floppy_path ? floppy_path : save_floppy_path);
			return 1;
		}
		scemu_disk_t lit = { 512, ram_floppy.size / 512, false, ram_floppy_read, ram_floppy_write, &ram_floppy };
		ram_floppy.disk = lit;
		if (!scemu_set_medium(m, SCEMU_DRIVE_FLOPPY(0), SCEMU_MEDIUM_FLOPPY, &ram_floppy.disk))
		{
			fprintf(stderr, "--save-floppy: %s\n", scemu_error(m));
			return 1;
		}
	}
	if (program_id)
	{
		printf("%016llx\n", (unsigned long long)scemu_program_id(m));
		return 0;
	}
	scemu_set_active_sensing(m, active_sensing);
	if (analog)
	{
		const scemu_model_info_t *info = scemu_model_info(model);
		int variant = *analog ? -1 : 0;
		for (int k = 0; k < info->analog_variant_count; k++)
			if (!strcmp(analog, info->analog_variants[k]))
				variant = k;
		if (variant < 0 || !scemu_set_analog(m, true, variant))
		{
			fprintf(stderr, "--analog: the %s has %s", info->title, info->analog_variant_count ? "the variants" : "no analog output stage here");
			for (int k = 0; k < info->analog_variant_count; k++)
				fprintf(stderr, " %s", info->analog_variants[k]);
			fprintf(stderr, "\n");
			return 2;
		}
	}
	static midi_log_t midi_log;
	if (midi_out_path)
	{
		midi_log.f = fopen(midi_out_path, "w");
		if (!midi_log.f)
		{
			fprintf(stderr, "cannot write %s\n", midi_out_path);
			return 1;
		}
		midi_log.ports = scemu_midi_outputs(m, &midi_log.count);
		scemu_set_midi_out(m, midi_log_out, &midi_log);
	}
	/* a Sound Canvas takes a song's ports as its tracks name them, unless --midi-port puts it all on one */
	const bool follow_ports = !midi_port_given && scemu_model_info(model)->series[0] == 'S';
	const bool usb = computer == SCEMU_COMPUTER_MAC;
	const scemu_model_info_t *model_info = scemu_model_info(model);
	const int midi_ports = (model_info->midi_input_count > 2 ? model_info->midi_input_count : 2) - (usb ? 0 : model_info->usb_midi_inputs);
	uint32_t rate = scemu_sample_rate(m);
	/* the SD-90's MIDI Start Up saved into its memory before it starts */
	if (start_up >= 0 && !scemu_save_start_up(m, start_up == 1))
	{
		fprintf(stderr, "--start-up: the %s has no MIDI Start Up to save\n", model);
		return 1;
	}

	/* the cable in from power-on, before the boot */
	if (usb_plug && !scemu_usb_plug(m, true))
	{
		fprintf(stderr, "--usb: %s\n", scemu_error(m));
		return 1;
	}
	if (!no_boot)
	{
		if (!scemu_build_start(m, &build, &built))
		{
			fprintf(stderr, "the factory reset did not complete\n");
			return 1;
		}
		if (state && !built.from_state)
			fprintf(stderr, "%s: not a state for this machine, booting instead (the file is left as it is)\n", state_path);
		if (!built.from_state)
		{
			fprintf(stderr, "booted in %llu frames (%.2f s)\n", (unsigned long long)built.boot_frames, (double)built.boot_frames / rate);
			if (built.factory)
				fprintf(stderr, "blank battery SRAM: factory reset from the panel\n");
			/* the boot kept as the state where there was none; a state refused (another machine's, an older
			 * build's) is left as it was */
			if (state_path && !nvram_path && !state)
			{
				const size_t size = scemu_state_size(m);
				void *saved = malloc(size);
				if (saved && scemu_state_save(m, saved, size) == size)
					save_file(state_path, saved, size);
				free(saved);
			}
		}
		print_lcd(m, 0);
	}
	/* the rate the firmware has chosen as it came up */
	rate = scemu_sample_rate(m);
	/* the card again: a state saved from a boot without one holds none */
	if (card && !scemu_set_data_card(m, card, card_size, data_card_protect))
	{
		fprintf(stderr, "%s: %s\n", data_card_path, scemu_error(m));
		return 1;
	}
	free(card);
	free(state);
	scemu_set_map(m, map);
	scemu_set_midi_rate(m, midi_rate);
	bool usb_done = !usb_op_count;
	if (scsi_host_id >= 0 && !scemu_scsi_host_attach(m, scsi_host_id))
	{
		fprintf(stderr, "--scsi-host %d: %s\n", scsi_host_id, scemu_error(m));
		return 1;
	}
	if (editor_path)
	{
		/* the run's configuration as run.py writes it */
		char config[1024];
		scemu_editor_config(model, boards, board_count, config, sizeof(config));
		return run_editor(m, model, config, editor_path, seconds > 0 ? seconds : 1800, editor_boxes, editor_tables, editor_media, editor_only,
		                  presses, press_count, boards, board_count);
	}

	smf_t smf = { 0 };
	if (midi_path)
	{
		if (rcm_is_song(midi_path))
		{
			char why[256];
			size_t size;
			uint8_t *bytes = rcm_convert(midi_path, 1, &size, why, sizeof(why));
			if (!bytes)
			{
				fprintf(stderr, "%s: %s\n", midi_path, why);
				return 1;
			}
			if (!smf_parse(&smf, bytes, size, rate, 1))
			{
				fprintf(stderr, "%s: the converter made no Standard MIDI File\n", midi_path);
				return 1;
			}
		}
		else if (!smf_load(&smf, midi_path, rate))
		{
			fprintf(stderr, "%s: cannot read as a Standard MIDI File\n", midi_path);
			return 1;
		}
		if (seconds <= 0 && smf.count)
			seconds = midi_at + (double)smf.events[smf.count - 1].frame / rate + tail;
	}
	const int pairs = scemu_output_count(m);
	for (int k = 0; k < digital_spec_count; k++)
	{
		int count;
		const scemu_pair_t *in = scemu_inputs(m, &count);
		const char *eq = strchr(digital_spec[k], '=');
		const char *rate_text = eq ? eq + 1 : digital_spec[k];
		int pair = -1;
		for (int p = 0; p < count && pair < 0; p++)
			if (in[p].digital && (!eq || ((size_t)(eq - digital_spec[k]) == strlen(in[p].key)
			                              && !strncmp(digital_spec[k], in[p].key, (size_t)(eq - digital_spec[k])))))
				pair = p;
		if (pair < 0 || !scemu_set_digital_input(m, pair, (uint32_t)strtoul(rate_text, NULL, 10), strstr(rate_text, "+emphasis") != NULL))
		{
			fprintf(stderr, "--digital-input %s: %s\n", digital_spec[k], pair < 0 ? "no such digital input" : scemu_error(m));
			return 1;
		}
	}
	/* --plug: the jacks with a plug in, by their keys; a direction named has only those, the other is left plugged */
	if (plug_spec)
	{
		int counts[2];
		const scemu_jack_t *jacks[2] = { scemu_input_jacks(m, &counts[0]), scemu_output_jacks(m, &counts[1]) };
		const char *const way[2] = { "input", "output" };
		uint32_t plugged[2] = { 0, 0 };
		bool named[2] = { false, false };
		for (const char *p = plug_spec; *p;)
		{
			const char *end = strchr(p, ',');
			size_t len = end ? (size_t)(end - p) : strlen(p);
			const char *word = p;
			p += len + (end ? 1 : 0);
			int only = -1;
			if (len > 3 && !strncmp(word, "in:", 3))
				only = 0, word += 3, len -= 3;
			else if (len > 4 && !strncmp(word, "out:", 4))
				only = 1, word += 4, len -= 4;
			if (len == 4 && !strncmp(word, "none", 4))
			{
				named[only < 0 ? 0 : only] = true;
				continue;
			}
			int found[2] = { -1, -1 };
			for (int d = 0; d < 2; d++)
				for (int j = 0; (only < 0 || only == d) && j < counts[d] && found[d] < 0; j++)
					if (strlen(jacks[d][j].key) == len && !strncmp(jacks[d][j].key, word, len))
						found[d] = j;
			if (found[0] >= 0 && found[1] >= 0)
			{
				fprintf(stderr, "--plug %s: %.*s is an input's key and an output's: give in: or out:\n", plug_spec, (int)len, word);
				return 2;
			}
			const int d = found[0] >= 0 ? 0 : 1;
			if (found[d] < 0)
			{
				fprintf(stderr, "--plug %s: no jack %.*s; the %s's", plug_spec, (int)len, word, scemu_model_info(model)->title);
				for (int e = 0; e < 2; e++)
				{
					fprintf(stderr, "%s %s jacks are", e ? ";" : "", way[e]);
					for (int j = 0; j < counts[e]; j++)
						fprintf(stderr, "%s %s (%s)", j ? "," : "", jacks[e][j].key, jacks[e][j].name);
					fprintf(stderr, "%s", counts[e] ? "" : " none");
				}
				fprintf(stderr, "\n");
				return 2;
			}
			plugged[d] |= 1u << found[d];
			named[d] = true;
		}
		for (int d = 0; d < 2; d++)
			if (named[d] && !(d ? scemu_set_output_plugs(m, plugged[d]) : scemu_set_input_plugs(m, plugged[d])))
			{
				fprintf(stderr, "--plug %s: %s\n", plug_spec, scemu_error(m));
				return 1;
			}
	}
	/* --input PAIR=FILE: the pair by its key or its number from 1, the file's words from the first frame, silence after.
	 * A file at another rate than the machine's is converted to the machine's, the whole file once for each rate the
	 * machine takes, and read from the time the render has reached */
	int input_count;
	const scemu_pair_t *input_pairs = scemu_inputs(m, &input_count);
	int32_t *input_buf[SCEMU_MAX_INPUTS] = { NULL };
	size_t input_frames[SCEMU_MAX_INPUTS] = { 0 };
	uint32_t input_rate[SCEMU_MAX_INPUTS] = { 0 };
	struct converted_input { uint32_t rate; int32_t *words; size_t frames; } converted[SCEMU_MAX_INPUTS][4];
	memset(converted, 0, sizeof(converted));
	for (int k = 0; k < input_spec_count; k++)
	{
		const char *eq = strchr(input_spec[k], '=');
		int pair = -1;
		for (int p = 0; eq && p < input_count; p++)
			if ((size_t)(eq - input_spec[k]) == strlen(input_pairs[p].key) && !strncmp(input_spec[k], input_pairs[p].key, (size_t)(eq - input_spec[k])))
				pair = p;
		if (eq && pair < 0 && eq - input_spec[k] == 1 && input_spec[k][0] >= '1' && input_spec[k][0] < '1' + input_count)
			pair = input_spec[k][0] - '1';
		if (pair < 0)
		{
			fprintf(stderr, "--input %s: the %s %s", input_spec[k], scemu_model_info(model)->title, input_count ? "takes" : "has no inputs");
			for (int p = 0; p < input_count; p++)
				fprintf(stderr, "%s %s (%s)", p ? "," : "", input_pairs[p].key, input_pairs[p].name);
			fprintf(stderr, "\n");
			return 2;
		}
		free(input_buf[pair]);
		input_buf[pair] = scemu_wav_load(eq + 1, &input_rate[pair], &input_frames[pair], err, sizeof(err));
		if (!input_buf[pair])
		{
			fprintf(stderr, "%s\n", err);
			return 1;
		}
		if (input_rate[pair] != rate)
			fprintf(stderr, "--input %s: %u Hz, converted to the machine's %u\n", input_spec[k], input_rate[pair], rate);
	}
	/* without a MIDI file, an input's length and the tail after it */
	if (!midi_path && seconds <= 0)
		for (int p = 0; p < input_count; p++)
			if (input_frames[p] && (double)input_frames[p] / input_rate[p] + tail > seconds)
				seconds = (double)input_frames[p] / input_rate[p] + tail;
	if (seconds <= 0)
		seconds = 5.0;
	/* The WAV is at the rate the machine has as the render starts, word for word while it keeps it; a machine
	 * whose firmware moves it to another has those stretches converted back to it, so the file keeps one rate and its
	 * time.  `frames` and every place on the render's time count in that rate. */
	const size_t frames = (size_t)(seconds * rate);
	if (all_outputs)
	{
		int count;
		const scemu_pair_t *names = scemu_outputs(m, &count);
		fprintf(stderr, "outputs:");
		for (int p = 0; p < count; p++)
			fprintf(stderr, "%s channels %d-%d %s", p ? "," : "", 2 * p + 1, 2 * p + 2, names[p].name);
		fprintf(stderr, "\n");
	}
	const int channels = all_outputs ? 2 * pairs : 2;
	int32_t *buf = (int32_t *)calloc(frames * channels, sizeof(int32_t));
	/* the stretch the machine has run at one rate since its rate last changed: the pairs written, interleaved */
	size_t stretch_cap = 1 << 16, stretch_frames = 0;
	int32_t *stretch = (int32_t *)malloc(stretch_cap * (size_t)channels * sizeof(int32_t));
	if (!buf || !stretch)
	{
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	const size_t block = 256;
	size_t next_event = 0;
	const uint32_t midi_offset = (uint32_t)(midi_at * rate);
	/* the song stands at an event the machine cannot hold yet, and all after it goes that much later */
	uint64_t late = 0;
	size_t longest = 1;
	for (size_t i = 0; i < smf.count; i++)
		if (smf.events[i].status[0] == 0xf0 && smf.events[i].bytes && smf.events[i].length > longest)
			longest = smf.events[i].length;
	uint8_t *sysex = (uint8_t *)malloc(longest);
	size_t sysex_sent = 0;
	if (!sysex)
	{
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	bool pressed[MAX_PRESSES] = { false }, released[MAX_PRESSES] = { false };
	double next_lcd = lcd_every, next_video = video_every;
	int dumped = 0;
	uint32_t now_rate = rate;           /* the machine's */
	double pos = 0, stretch_from = 0;   /* the render's time, and where the stretch began, in frames of `rate` */
	bool converting = false;
	while (pos < (double)frames)
	{
		size_t n = (size_t)(((double)frames - pos) * now_rate / rate + 0.999999);
		if (n > block)
			n = block;
		if (!n)
			break;
		const double now = pos / rate, end = pos + (double)n * rate / now_rate;
		midi_log.at = now;
		apply_presses(m, presses, press_count, pressed, released, now);
		while (remote_next < remote_op_count && now >= remote_ops[remote_next].at)
			if (!remote_step(m, &remote_ops[remote_next++], sample_target))
				return 1;
		if (!usb_done && now >= usb_at)
		{
			scemu_usb_function_t usb_function;
			if (scemu_usb_function(m, &usb_function) && (usb_function.ready || usb_function.kind != SCEMU_USB_STORAGE))
			{
				usb_done = true;
				if (!usb_script(m, usb_ops, usb_op_count, midi_log.f ? midi_log_out : NULL, &midi_log))
					return 1;
			}
		}
		while (next_event < smf.count && (double)(smf.events[next_event].frame + (uint64_t)midi_offset + late) < end)
		{
			const smf_event_t *e = &smf.events[next_event];
			const uint64_t frame = e->frame + (uint64_t)midi_offset + late;
			uint32_t offset = (double)frame > pos ? (uint32_t)(((double)frame - pos) * now_rate / rate) : 0;
			int port = midi_port;
			if (follow_ports)
				port = e->port == SMF_PORT_UNSET ? 0 : e->port;
			if (e->tempo_change || (follow_ports && port >= midi_ports))
			{
				next_event++;
				continue;
			}
			bool taken;
			if (!scemu_midi_due(m, port, offset))
				taken = false;
			else if (e->status[0] == 0xf0 && e->bytes)
			{
				sysex[0] = 0xf0;
				memcpy(sysex + 1, e->bytes, e->length - 1u);
				/* one the queue could never hold in pieces */
				do
				{
					const size_t rest = e->length - sysex_sent, part = rest < SCEMU_MIDI_WRITE_MAX ? rest : SCEMU_MIDI_WRITE_MAX;
					taken = scemu_midi_write(m, port, sysex + sysex_sent, part, offset);
					if (taken)
						sysex_sent += part;
				} while (taken && sysex_sent < e->length);
				if (taken)
					sysex_sent = 0;
			}
			else if (e->bytes)
				taken = scemu_midi_write(m, port, e->bytes, e->length, offset);
			else
				taken = scemu_midi_write(m, port, e->status, e->length, offset);
			if (!taken)
			{
				late += (uint64_t)(end - (double)frame + 0.999999);
				break;
			}
			next_event++;
		}
		static int32_t out_block[SCEMU_MAX_OUTPUTS][256 * 2];
		int32_t *out[SCEMU_MAX_OUTPUTS] = { NULL };
		for (int p = 0; p < (all_outputs ? pairs : 1); p++)
			out[p] = out_block[p];
		const int32_t *in[SCEMU_MAX_INPUTS] = { NULL };
		static int32_t in_block[SCEMU_MAX_INPUTS][256 * 2];
		for (int p = 0; p < input_count; p++)
			if (input_buf[p])
			{
				/* the file at the machine's rate now: its own, or converted once for that rate */
				const int32_t *words = input_buf[p];
				size_t have = input_frames[p];
				if (input_rate[p] != now_rate)
				{
					int c = 0;
					while (c < 4 && converted[p][c].words && converted[p][c].rate != now_rate)
						c++;
					if (c < 4 && !converted[p][c].words)
					{
						converted[p][c].frames = (size_t)((double)input_frames[p] * now_rate / input_rate[p]);
						converted[p][c].words = resample_words(input_buf[p], input_frames[p], 2, input_rate[p], now_rate, converted[p][c].frames);
						converted[p][c].rate = now_rate;
					}
					words = c < 4 ? converted[p][c].words : NULL;
					have = words ? converted[p][c].frames : 0;
				}
				const size_t from = (size_t)(pos * now_rate / rate + 0.5);
				for (size_t i = 0; i < n; i++)
				{
					const bool here = words && from + i < have;
					in_block[p][2 * i] = here ? words[2 * (from + i)] : 0;
					in_block[p][2 * i + 1] = here ? words[2 * (from + i) + 1] : 0;
				}
				in[p] = in_block[p];
			}
		scemu_process(m, in, out, n);
		if (stretch_frames + n > stretch_cap)
		{
			int32_t *more = (int32_t *)realloc(stretch, 2 * stretch_cap * (size_t)channels * sizeof(int32_t));
			if (!more)
			{
				fprintf(stderr, "out of memory\n");
				return 1;
			}
			stretch = more;
			stretch_cap *= 2;
		}
		for (size_t i = 0; i < n; i++)
			for (int c = 0; c < channels; c++)
				stretch[(stretch_frames + i) * (size_t)channels + (size_t)c] = out_block[c / 2][2 * i + (size_t)(c & 1)];
		stretch_frames += n;
		pos = end;
		/* the machine's rate moved by its program: the stretch before it placed, at the WAV's rate */
		const uint32_t next_rate = scemu_sample_rate(m);
		if (next_rate != now_rate || pos >= (double)frames)
		{
			const size_t a = (size_t)(stretch_from + 0.5), b = pos >= (double)frames ? frames : (size_t)(pos + 0.5);
			int32_t *words = b > a ? resample_words(stretch, stretch_frames, channels, now_rate, rate, b - a) : NULL;
			if (words)
				memcpy(buf + a * (size_t)channels, words, (b - a) * (size_t)channels * sizeof(int32_t));
			free(words);
			if (next_rate != now_rate && !converting && next_rate != rate)
				fprintf(stderr, "the machine runs at %u Hz from %.3f s: written at %u\n", next_rate, pos / rate, rate);
			converting = converting || next_rate != rate;
			stretch_frames = 0;
			stretch_from = pos;
			now_rate = next_rate;
		}
		if (lcd_every > 0 && pos / rate >= next_lcd)
		{
			print_lcd(m, pos / rate);
			next_lcd += lcd_every;
		}
		if (video_every > 0 && pos / rate >= next_video)
		{
			print_video(m, pos / rate);
			next_video += video_every;
		}
		if (dump_dir && dumped < dump_count && pos / rate >= dump_at[dumped])
		{
			uint8_t *ram = (uint8_t *)malloc(dump_size);
			char path[1024];
			snprintf(path, sizeof(path), "%s/ram_%02d.bin", dump_dir, dumped);
			if (ram)
			{
				scemu_read(m, SCEMU_SPACE_PROGRAM, dump_base, ram, dump_size, 8);
				if (!save_file(path, ram, dump_size))
					fprintf(stderr, "cannot write %s\n", path);
			}
			free(ram);
			/* and the lamps then, as scemu_leds has them */
			char lamps[32];
			snprintf(path, sizeof(path), "%s/leds_%02d.txt", dump_dir, dumped++);
			snprintf(lamps, sizeof(lamps), "%u\n", (unsigned)scemu_leds(m));
			save_file(path, lamps, strlen(lamps));
		}
	}
	free(stretch);
	/* --save-state: the whole machine as the render leaves it */
	if (save_state_path)
	{
		const size_t size = scemu_state_size(m);
		void *saved = malloc(size);
		const bool ok = saved && scemu_state_save(m, saved, size) == size && save_file(save_state_path, saved, size);
		free(saved);
		if (!ok)
		{
			fprintf(stderr, "cannot write %s\n", save_state_path);
			return 1;
		}
	}

	/* the raw words: the main pair's */
	int32_t *mix_out = buf;
	if (channels > 2 && (mix_out = (int32_t *)malloc(frames * 2 * sizeof(int32_t))))
		for (size_t n = 0; n < frames; n++)
			for (int c = 0; c < 2; c++)
				mix_out[2 * n + c] = buf[n * (size_t)channels + (size_t)c];
	if (raw_path && (!mix_out || !write_raw(raw_path, mix_out, frames)))
	{
		fprintf(stderr, "cannot write %s\n", raw_path);
		return 1;
	}
	if (mix_out != buf)
		free(mix_out);
	if (!write_wav(argv[2], buf, frames, channels, rate))
	{
		fprintf(stderr, "cannot write %s\n", argv[2]);
		return 1;
	}
	fprintf(stderr, "wrote %zu frames to %s\n", frames, argv[2]);
	print_lcd(m, seconds);

	if (save_data_card_path && !card_drive && scemu_has_data_card(m))
	{
		const size_t want = scemu_data_card_size(m);
		uint8_t *card = (uint8_t *)malloc(want);
		const size_t size = card ? scemu_data_card_get(m, card, want) : 0;
		if (!size || !save_file(save_data_card_path, card, size))
			fprintf(stderr, "cannot write %s\n", save_data_card_path);
		free(card);
	}
	if (save_floppy_path && !save_file(save_floppy_path, ram_floppy.data, ram_floppy.size))
		fprintf(stderr, "cannot write %s\n", save_floppy_path);
	if (save_nvram_path)
	{
		const size_t size = scemu_nvram_size(m);
		uint8_t *nvram = (uint8_t *)malloc(size);
		if (nvram && scemu_nvram_get(m, nvram, size) == size)
		{
			if (save_nvram_mame)
				scemu_nvram_mame_order(m, nvram, size);
			if (!save_file(save_nvram_path, nvram, size))
				fprintf(stderr, "cannot write %s\n", save_nvram_path);
		}
		free(nvram);
	}

	free(buf);
	free(sysex);
	for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
	{
		free(input_buf[p]);
		for (int c = 0; c < 4; c++)
			free(converted[p][c].words);
	}
	smf_free(&smf);
	scemu_destroy(m);
	scemu_build_close_disks(&built);
	free(ram_floppy.data);
	if (midi_log.f)
		fclose(midi_log.f);
	return 0;
}
}

int main(int argc, char **argv)
{
	return scemu::cli::main(argc, argv);
}
