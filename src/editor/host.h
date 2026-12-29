#ifndef EDITOR_HOST_H
#define EDITOR_HOST_H

/* The editor's JavaScript (src/editor/js) run in QuickJS-ng, its files built into the binary, on quickdom's document
 * and window (the browser's, laid out as Firefox lays them out: editor.css, the fonts, <img>'s pictures from the
 * bundle).  The host gives the modules what the browser gives them (js/native.js installs the platform over it): its
 * files, the machine's memory and MIDI, the time.  It owns no clock and no thread: the caller runs the machine, hands
 * over the MIDI the machine sends and moves the editor's time on, and the editor's timers, promises and (without a
 * window) frames run in editor_host_advance. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "quickdom/quickdom.h"

namespace scemu::editor
{

typedef struct editor_host editor_host_t;

/* a file dialog the editor asks for: a file to open, files to open (their paths answered a line each), a file to save
 * (`name` the name offered) or a folder; `start` a
 * path to start from (a file's folder, else the nearest that is there; "~" the home's), or NULL; `filters` count
 * pairs of a filter's name and its extensions ("ISO images", "iso,cdr") */
enum { EDITOR_BROWSE_OPEN, EDITOR_BROWSE_SAVE, EDITOR_BROWSE_FOLDER, EDITOR_BROWSE_OPEN_MANY };
#define EDITOR_BROWSE_FILTERS 4
typedef struct editor_browse
{
	int kind;
	const char *title, *start, *name;
	int filter_count;
	const char *filters[EDITOR_BROWSE_FILTERS][2];
} editor_browse_t;

/* a region as the machine holds it (host/regions.h's scemu_region_t) */
typedef struct editor_region
{
	size_t size;
	uint32_t base;
	bool fixed;
} editor_region_t;

typedef struct editor_host_ops
{
	/* bytes to the machine's MIDI IN A (port 0) to D (3), a whole message at a time; false where it was not taken */
	bool (*midi_send)(void *user, int port, const uint8_t *bytes, size_t count);
	/* a line the editor logs */
	void (*log)(void *user, const char *text);
	void *user;
	/* the emulated unit's display as the glass shows it, drawn at `pitch` whole pixels a dot pitch (1 a pixel a dot,
	 * a larger one with the gaps between the dots), `clear` its dots alone for the panel drawing's glass beneath,
	 * RGBA into `rgba` (room for EDITOR_GLASS_MAX pixels), its size in *width and *height; false without one.
	 * *version holds the picture the caller has (0 none) and is given the one drawn: where it is still the caller's,
	 * nothing is drawn and `rgba` is left as it was; one that keeps no versions leaves it 0 */
	bool (*glass)(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height);
	/* the emulator's own answer to a request of the editor's (its MACHINE page), text both ways, malloc'd; NULL
	 * without one */
	char *(*machine)(void *user, const char *request);
	/* a window's: its size asked for, in the page's pixels */
	void (*resize)(void *user, int width, int height);
	/* a window's: a file dialog opened, its answer handed back later through editor_host_browsed with the same id;
	 * false where none can open (one open already) */
	bool (*browse)(void *user, int id, const editor_browse_t *browse);
	/* a window's caller: what the editor keeps between sessions held by the caller (a plugin's state) rather than in
	 * the file beside scgui's settings, its text as the editor starts (NULL none); editor_window_kept gives it back */
	const char *(*kept)(void *user);
	/* the machine's video output `output` (scemu_video's) as RGBA into `rgba` (room for `size` bytes), its size in
	 * *width and *height; false where it has none.  *generation holds the frame the caller has (0 none) and is given
	 * the one drawn: where it is still the caller's, nothing is drawn */
	bool (*video)(void *user, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height);
	/* what the board in socket `socket` (0-3 SR-JV80 A-D, 4-7 SRX E-H) lists, JSON (scmachine_board_contents),
	 * malloc'd; NULL without one */
	char *(*board)(void *user, int socket);
	/* the machine's memory by name (host/regions.h): `count` bytes of its region `name` from `offset` on into `buffer`;
	 * how many were read, and in *held the region as the machine holds it, its size 0 where it has no such region */
	size_t (*region)(void *user, const char *name, uint32_t offset, uint8_t *buffer, size_t count, editor_region_t *held);
	/* a number the machine holds, by name (host/regions.h); false where it holds none */
	bool (*number)(void *user, const char *name, int *value);
	/* a window's: a script's request of the window itself (js/scripting.js's): "size" its size in the page's pixels
	 * (WxH), "shot PATH" a picture of it as it is next drawn, written as a PPM (its number answered), "shots" the count
	 * of those written, "quit" the window closed; malloc'd, NULL for another */
	char *(*window)(void *user, const char *request);
	/* whether scripting was asked for (scgui's --control and --eval, scemu-cli --editor --run): only then does the page
	 * get __host.input (the pointer and keys put into the document), __host.midiAt and __host.window */
	bool scripting;
	/* the editor's source folder (src/editor), its files read from there before the built-in ones, or NULL for those
	 * alone; the caller's, for as long as the host */
	const char *source;
} editor_host_ops_t;

#define EDITOR_GLASS_MAX (1 << 21)
#define EDITOR_VIDEO_MAX (1 << 20)        /* a video frame's pixels at the most */
/* the machine's MIDI ports the editor reaches: IN A to D, and the outputs answering them */
#define EDITOR_PORTS 4

/* `files` an extra set of named texts the modules load beside the built-in ones (run/config.json), NULL-ended
 * pairs; `options` the start options as JSON (the page's query on the web) */
editor_host_t *editor_host_create(const editor_host_ops_t *ops, const char *options, const char *const *files);
void editor_host_destroy(editor_host_t *h);

/* what the editor keeps between sessions (storage's favorites, names read and choices; js/native.js), kept in the
 * file at `path` (JSON), read when a module asks and, where `write`, written whole when it changes; before the editor
 * starts */
void editor_host_keep(editor_host_t *h, const char *path, bool write);
/* the same kept in memory instead (a plugin's state), the editor's view (its mode, page and part) with it: `text` what
 * it starts from (or NULL), and the text it holds now, NULL where it holds none; the host's own, valid until the editor
 * next writes it */
void editor_host_keep_text(editor_host_t *h, const char *text);
const char *editor_host_kept_text(const editor_host_t *h);

/* runs a module's source (its imports resolved against js/), its promise followed until it settles */
bool editor_host_start(editor_host_t *h, const char *name, const char *source);
/* the MIDI the machine sent on its output `port` (0 its MIDI OUT, 1 to 3 a USB port group's), any amount of it:
 * whole messages go to the editor with their port */
void editor_host_receive(editor_host_t *h, int port, const uint8_t *bytes, size_t count);
/* the MIDI the machine's MIDI IN A (port 0) to D (3) heard from elsewhere (a sequencer, a player): whole messages go
 * to the editor with their port, which follows the parameters and the channels' state they set */
void editor_host_heard(editor_host_t *h, int port, const uint8_t *bytes, size_t count);
/* the editor's time on to `ms`, the timers due run and the promises they settle */
void editor_host_advance(editor_host_t *h, double ms);
/* the time a host not yet started starts at, where its caller's clock is already running: a timer set while the editor
 * starts is then due that long after the start, not at the first advance */
void editor_host_starts_at(editor_host_t *h, double ms);
/* The pointer and the keys as a window hands them over (scgui's --control): kind ("move", "down", "up", "wheel", "key",
 * "keyup", "text", "leave", "blur"), the pointer in the page's pixels, the button (0 left, 1 middle, 2 right) or the
 * wheel's notches (a, b), the keys held as 1 shift 2 control 4 alt 8 meta, a key's DOM name or typed text; a key's
 * repeat as a != 0. */
void editor_host_input(editor_host_t *h, const char *kind, double x, double y, double a, double b, int mods, const char *text);
/* the editor's document (quickdom's), for a window to show; its frames from then on the window's, not the host's
 * every 16 ms of the editor's time, and the script told it is drawn (__host.drawn), so that it makes what only a
 * picture shows (the panel's glass) */
qdom_t *editor_host_dom(editor_host_t *h);
void editor_host_windowed(editor_host_t *h);
/* a file dialog's answer: the path chosen, or NULL where none was */
void editor_host_browsed(editor_host_t *h, int id, const char *path);
/* a global's text taken (deleted after), malloc'd, or NULL; a global function called */
char *editor_host_take(editor_host_t *h, const char *name);
void editor_host_call(editor_host_t *h, const char *name);

/* A test's questions (scgui's --control), answered by js/control.js, loaded at the first: `kind` and its argument
 * (JSON) as __control takes them, the answer malloc'd, or NULL where the script failed */
char *editor_host_ask(editor_host_t *h, const char *kind, const char *arg);
/* whether the editor is idle: no request of the machine's awaiting its answer or queued, no page being read, no
 * sounds being copied, and no MIDI to or from the machine for `quiet` ms of the editor's time; why not in why */
bool editor_host_idle(editor_host_t *h, double quiet, char *why, size_t why_size);
/* the script's errors since the last call (an exception a handler, a timer or a job threw, a promise rejected with no
 * handler; each its message and stack), each ended by 0x1e, malloc'd; NULL where there were none */
char *editor_host_take_errors(editor_host_t *h);

/* A line of JavaScript a test hands over (scemu-cli --run, scgui's --eval and --control), run by js/scripting.js
 * (loaded at the first) with the page's names in reach: its number, or -1 where the script did not take it; its answer
 * once it has settled, a promise waited for: "ok VALUE" or "error WHY", malloc'd, NULL while it has not (each answer
 * given once) */
int editor_host_eval(editor_host_t *h, const char *line);
char *editor_host_answer(editor_host_t *h, int id);

/* whether the module started has settled, and its value as a string (a thrown error's message and stack), or NULL */
bool editor_host_done(const editor_host_t *h);
const char *editor_host_result(const editor_host_t *h);

}

#endif
