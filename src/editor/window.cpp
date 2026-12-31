#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickdom/quickdom_pugl.h"
#include "editor/window.h"
#ifdef EDITOR_BROWSE
#include <pthread.h>
#include "host/atomic.h"
#include <sys/stat.h>
#include <nfd.h>
#endif

namespace scemu::editor
{
using namespace scemu::host;


/* the window's entry: the platform over the host, the DOM renderer on quickdom's document, the editor */
static const char ENTRY[] =
	"import './native.js';\n"
	"import './dom.js';\n"
	"import './app.js';\n";
/* the same run from the editor's sources: its modules imported by js/reload.js, which takes Ctrl+R */
static const char SOURCE_ENTRY[] =
	"import { start } from './reload.js';\n"
	"await start(['./native.js', './dom.js', './app.js']);\n";

#ifdef EDITOR_BROWSE
/* a file dialog open on a thread of its own, as the desktop's block until they are answered: the window takes the
 * answer when it is there, or leaves the job to free itself if the window goes first */
enum { JOB_OPEN, JOB_ANSWERED, JOB_LEFT };
typedef struct browse_job
{
	SCEMU_ATOMIC(int) state;
	int id, kind;
	char *title, *start, *name, *filters[EDITOR_BROWSE_FILTERS][2];
	int filter_count;
	uintptr_t parent;
	char *path, *error;
} browse_job_t;
#endif

/* quickdom_pugl's window (its PUGL view, the pointer and the keys, the drawing) with the editor's host in it */
struct editor_window
{
	qdom_window_t *win;
	editor_host_t *host;
	double now;                   /* the time the caller last advanced the editor to */
	editor_host_ops_t outer;      /* the caller's */
	editor_host_ops_t mine;       /* the host's: the caller's and the window's own */
	const char *entry;
#ifdef EDITOR_BROWSE
	browse_job_t *job;
#endif
	char *canned;                 /* the next file dialog's answer, for tests: no dialog opened */
	/* a script's pictures of the window, the next drawn as the window is next pumped: where, and how many asked and
	 * written; and whether it asked the window to close */
	char shot_path[1024];
	int shots_asked, shots_done;
	bool quit;
};

/* ---------------------------------------------------------------- the host's operations */

static bool op_midi_send(void *user, int port, const uint8_t *bytes, size_t count)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.midi_send && w->outer.midi_send(w->outer.user, port, bytes, count);
}

static size_t op_region(void *user, const char *name, uint32_t offset, uint8_t *buffer, size_t count, editor_region_t *held)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.region ? w->outer.region(w->outer.user, name, offset, buffer, count, held) : 0;
}

static bool op_number(void *user, const char *name, int *value)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.number && w->outer.number(w->outer.user, name, value);
}

static char *op_board(void *user, int socket)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.board ? w->outer.board(w->outer.user, socket) : NULL;
}

static void op_log(void *user, const char *text)
{
	editor_window_t *w = (editor_window_t *)user;
	if (w->outer.log)
		w->outer.log(w->outer.user, text);
	else
		fprintf(stderr, "[editor] %s\n", text);
}

static bool op_glass(void *user, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.glass && w->outer.glass(w->outer.user, pitch, clear, version, rgba, width, height);
}

static bool op_video(void *user, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.video && w->outer.video(w->outer.user, output, generation, rgba, size, width, height);
}

static char *op_machine(void *user, const char *request)
{
	editor_window_t *w = (editor_window_t *)user;
	return w->outer.machine ? w->outer.machine(w->outer.user, request) : NULL;
}

static void op_resize(void *user, int width, int height)
{
	editor_window_t *w = (editor_window_t *)user;
	if (w->outer.resize)
		w->outer.resize(w->outer.user, width, height);
	else
		qdom_window_set_size(w->win, width, height);
}

static char *answer_text(const char *text)
{
	char *out = (char *)malloc(strlen(text) + 1);
	if (out)
		strcpy(out, text);
	return out;
}

static char *op_window(void *user, const char *request)
{
	editor_window_t *w = (editor_window_t *)user;
	char text[64];
	if (!strcmp(request, "size"))
	{
		int width, height;
		editor_window_size(w, &width, &height);
		snprintf(text, sizeof(text), "%dx%d", width, height);
		return answer_text(text);
	}
	if (!strncmp(request, "shot ", 5) && request[5])
	{
		snprintf(w->shot_path, sizeof(w->shot_path), "%s", request + 5);
		snprintf(text, sizeof(text), "%d", ++w->shots_asked);
		return answer_text(text);
	}
	if (!strcmp(request, "shots"))
	{
		snprintf(text, sizeof(text), "%d", w->shots_done);
		return answer_text(text);
	}
	if (!strcmp(request, "quit"))
	{
		w->quit = true;
		return answer_text("");
	}
	return NULL;
}

#ifdef EDITOR_BROWSE
static char *copy(const char *s)
{
	char *out = s ? (char *)malloc(strlen(s) + 1) : NULL;
	if (out)
		strcpy(out, s);
	return out;
}

static void job_free(browse_job_t *j)
{
	free(j->title);
	free(j->start);
	free(j->name);
	for (int i = 0; i < EDITOR_BROWSE_FILTERS; i++)
	{
		free(j->filters[i][0]);
		free(j->filters[i][1]);
	}
	free(j->path);
	free(j->error);
	free(j);
}

/* the folder a dialog starts in: the path's own, or the nearest above it that is there, "~" the home's */
static char *start_folder(const char *path)
{
	if (!path || !*path)
		return NULL;
#ifdef _WIN32
	const char *home = getenv("USERPROFILE");
#else
	const char *home = getenv("HOME");
#endif
	char *out = (char *)malloc(strlen(path) + (home ? strlen(home) : 0) + 1);
	if (!out)
		return NULL;
	if (path[0] == '~' && (path[1] == '/' || path[1] == '\\' || !path[1]) && home)
		sprintf(out, "%s%s", home, path + 1);
	else
		strcpy(out, path);
	for (;;)
	{
		struct stat st;
		if (!stat(out, &st) && S_ISDIR(st.st_mode))
			return out;
		char *slash = strrchr(out, '/');
#ifdef _WIN32
		char *back = strrchr(out, '\\');
		if (back > slash)
			slash = back;
#endif
		if (!slash || slash == out)
			break;
		*slash = 0;
	}
	free(out);
	return NULL;
}

static void *browse_thread(void *arg)
{
	browse_job_t *j = (browse_job_t *)arg;
	nfdu8char_t *path = NULL;
	nfdresult_t r = NFD_Init();
	const bool init = r == NFD_OKAY;
	if (init)
	{
		char *folder = start_folder(j->start);
#ifdef _WIN32
		const nfdwindowhandle_t parent = { NFD_WINDOW_HANDLE_TYPE_WINDOWS, (void *)j->parent };
#else
		const nfdwindowhandle_t parent = { NFD_WINDOW_HANDLE_TYPE_X11, (void *)j->parent };
#endif
		nfdu8filteritem_t filters[EDITOR_BROWSE_FILTERS];
		for (int i = 0; i < j->filter_count; i++)
		{
			filters[i].name = j->filters[i][0];
			filters[i].spec = j->filters[i][1];
		}
		if (j->kind == EDITOR_BROWSE_FOLDER)
		{
			nfdpickfolderu8args_t a = { 0 };
			a.defaultPath = folder;
			a.parentWindow = parent;
			a.title = j->title;
			r = NFD_PickFolderU8_With(&path, &a);
		}
		else if (j->kind == EDITOR_BROWSE_SAVE)
		{
			nfdsavedialogu8args_t a = { 0 };
			a.filterList = filters;
			a.filterCount = (nfdfiltersize_t)j->filter_count;
			a.defaultPath = folder;
			a.defaultName = j->name;
			a.parentWindow = parent;
			a.title = j->title;
			r = NFD_SaveDialogU8_With(&path, &a);
		}
		else if (j->kind == EDITOR_BROWSE_OPEN_MANY)
		{
			nfdopendialogu8args_t a = { 0 };
			a.filterList = filters;
			a.filterCount = (nfdfiltersize_t)j->filter_count;
			a.defaultPath = folder;
			a.parentWindow = parent;
			a.title = j->title;
			const nfdpathset_t *set = NULL;
			r = NFD_OpenDialogMultipleU8_With(&set, &a);
			if (r == NFD_OKAY)
			{
				/* the paths a line each */
				nfdpathsetsize_t count = 0;
				NFD_PathSet_GetCount(set, &count);
				size_t size = 1, used = 0;
				char *all = (char *)malloc(size);
				for (nfdpathsetsize_t i = 0; all && i < count; i++)
				{
					nfdu8char_t *one = NULL;
					if (NFD_PathSet_GetPathU8(set, i, &one) != NFD_OKAY)
						continue;
					const size_t n = strlen(one);
					char *grown = (char *)realloc(all, size + n + 1);
					if (grown)
					{
						all = grown;
						size += n + 1;
						memcpy(all + used, one, n);
						used += n;
						all[used++] = '\n';
					}
					NFD_PathSet_FreePathU8(one);
				}
				if (all)
					all[used ? used - 1 : 0] = 0;
				NFD_PathSet_Free(set);
				j->path = all;
				r = all ? NFD_OKAY : NFD_ERROR;
			}
		}
		else
		{
			nfdopendialogu8args_t a = { 0 };
			a.filterList = filters;
			a.filterCount = (nfdfiltersize_t)j->filter_count;
			a.defaultPath = folder;
			a.parentWindow = parent;
			a.title = j->title;
			r = NFD_OpenDialogU8_With(&path, &a);
		}
		free(folder);
	}
	if (r == NFD_OKAY && path)
	{
		j->path = copy(path);
		NFD_FreePathU8(path);
	}
	else if (r == NFD_ERROR)
		j->error = copy(NFD_GetError());
#ifdef _WIN32
	/* the editor and the settings part a path at its slashes */
	for (char *s = j->path; s && *s; s++)
		if (*s == '\\')
			*s = '/';
#endif
	if (init)
		NFD_Quit();
	if (atomic_exchange(&j->state, JOB_ANSWERED) == JOB_LEFT)
		job_free(j);
	return NULL;
}

static bool op_browse(void *user, int id, const editor_browse_t *b)
{
	editor_window_t *w = (editor_window_t *)user;
	if (w->job || (!qdom_window_native(w->win) && !w->canned))
		return false;
	browse_job_t *j = (browse_job_t *)calloc(1, sizeof(*j));
	if (!j)
		return false;
	if (w->canned)
	{
		j->id = id;
		j->path = w->canned[0] ? w->canned : NULL;
		if (!j->path)
			free(w->canned);
		w->canned = NULL;
		atomic_store_explicit(&j->state, JOB_ANSWERED, memory_order_relaxed);
		w->job = j;
		return true;
	}
	atomic_store_explicit(&j->state, JOB_OPEN, memory_order_relaxed);
	j->id = id;
	j->kind = b->kind;
	j->title = copy(b->title);
	j->start = copy(b->start);
	j->name = copy(b->name);
	for (int i = 0; i < b->filter_count && i < EDITOR_BROWSE_FILTERS; i++)
		if (b->filters[i][0] && b->filters[i][1])
		{
			j->filters[j->filter_count][0] = copy(b->filters[i][0]);
			j->filters[j->filter_count][1] = copy(b->filters[i][1]);
			j->filter_count++;
		}
	j->parent = qdom_window_native(w->win);
	pthread_t t;
	if (pthread_create(&t, NULL, browse_thread, j))
	{
		job_free(j);
		return false;
	}
	pthread_detach(t);
	w->job = j;
	return true;
}

/* a dialog's answer to the editor, once it is there */
static void browse_answer(editor_window_t *w)
{
	browse_job_t *j = w->job;
	if (!j || atomic_load(&j->state) != JOB_ANSWERED)
		return;
	w->job = NULL;
	if (j->error && w->outer.log)
	{
		char line[600];
		snprintf(line, sizeof(line), "the file dialog did not open: %.500s", j->error);
		w->outer.log(w->outer.user, line);
	}
	if (w->host)
		editor_host_browsed(w->host, j->id, j->path);
	job_free(j);
}
#endif

/* ---------------------------------------------------------------- the window */

/* the file of what the editor keeps between sessions: beside scgui's settings and profiles */
static bool keep_path(char *out, size_t size)
{
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	int n;
	if (xdg && *xdg)
		n = snprintf(out, size, "%s/scemu/editor.json", xdg);
	else if (home && *home)
		n = snprintf(out, size, "%s/.config/scemu/editor.json", home);
	else
		return false;
	return n > 0 && (size_t)n < size;
}

/* a new host in the window, its document shown there, the editor started; the editor's own keeps its storage, and
 * another entry (a test's page shots, the playlist's window) reads it without writing it */
static bool start(editor_window_t *w, const char *options, const char *const *files)
{
	w->host = editor_host_create(&w->mine, options, files);
	if (!w->host)
		return false;
	char path[1024];
	if (w->outer.kept)
		editor_host_keep_text(w->host, w->outer.kept(w->outer.user));
	else if (keep_path(path, sizeof(path)))
		editor_host_keep(w->host, path, !w->entry);
	editor_host_windowed(w->host);
	editor_host_starts_at(w->host, w->now);
	qdom_window_attach(w->win, editor_host_dom(w->host));
	return editor_host_start(w->host, "js/scemu_window.js", w->entry ? w->entry : w->mine.source ? SOURCE_ENTRY : ENTRY);
}

editor_window_t *editor_window_create(const editor_host_ops_t *ops, const char *options, const char *const *files,
                                      const char *title, int width, int height, uintptr_t parent, const char *entry,
                                      char *err, size_t err_size)
{
	editor_window_t *w = (editor_window_t *)calloc(1, sizeof(*w));
	if (!w)
		return NULL;
	w->outer = *ops;
	const editor_host_ops_t mine = { op_midi_send, op_log, w, op_glass, op_machine, op_resize,
#ifdef EDITOR_BROWSE
	                                 op_browse,
#else
	                                 NULL,
#endif
	                                 NULL };
	w->mine = mine;
	w->mine.video = op_video;
	w->mine.board = op_board;
	w->mine.region = op_region;
	w->mine.number = op_number;
	w->mine.window = op_window;
	w->mine.scripting = ops->scripting;
	w->mine.source = ops->source;
	w->entry = entry;
	const qdom_window_options_t o = { .title = title ? title : "scemu", .class_name = "scemu", .width = width, .height = height,
	                                  .min_width = 640, .min_height = 120, .parent = parent };
	w->win = qdom_window_create(&o, err, err_size);
	if (!w->win)
	{
		editor_window_destroy(w);
		return NULL;
	}
	if (!start(w, options, files))
	{
		snprintf(err, err_size, "the editor did not start");
		editor_window_destroy(w);
		return NULL;
	}
	return w;
}

bool editor_window_restart(editor_window_t *w, const char *options, const char *const *files, const char *title, char *err,
                           size_t err_size)
{
	qdom_window_attach(w->win, NULL);
	editor_host_destroy(w->host);
	w->host = NULL;
	if (title)
		qdom_window_set_title(w->win, title);
	if (!start(w, options, files))
	{
		snprintf(err, err_size, "the editor did not start");
		return false;
	}
	return true;
}

void editor_window_destroy(editor_window_t *w)
{
	if (!w)
		return;
	free(w->canned);
	qdom_window_destroy(w->win);
#ifdef EDITOR_BROWSE
	if (w->job && atomic_exchange(&w->job->state, JOB_LEFT) == JOB_ANSWERED)
		job_free(w->job);
#endif
	editor_host_destroy(w->host);
	free(w);
}

bool editor_window_show(editor_window_t *w)
{
	return qdom_window_show(w->win);
}

void editor_window_hide(editor_window_t *w)
{
	qdom_window_hide(w->win);
}

void editor_window_set_scale(editor_window_t *w, double scale)
{
	qdom_window_set_scale(w->win, scale);
}

const char *editor_window_kept(const editor_window_t *w)
{
	return w->host ? editor_host_kept_text(w->host) : NULL;
}

void editor_window_set_pixels(editor_window_t *w, int width, int height)
{
	qdom_window_set_pixels(w->win, width, height);
}

void editor_window_pixels(const editor_window_t *w, int *width, int *height)
{
	qdom_window_pixels(w->win, width, height);
}

void editor_window_size(const editor_window_t *w, int *width, int *height)
{
	int pw, ph;
	qdom_window_pixels(w->win, &pw, &ph);
	const double scale = qdom_window_scale(w->win) > 0 ? qdom_window_scale(w->win) : 1;
	*width = (int)(pw / scale + 0.5);
	*height = (int)(ph / scale + 0.5);
}

void editor_window_receive(editor_window_t *w, int port, const uint8_t *bytes, size_t count)
{
	if (w->host)
		editor_host_receive(w->host, port, bytes, count);
}

void editor_window_heard(editor_window_t *w, int port, const uint8_t *bytes, size_t count)
{
	if (w->host)
		editor_host_heard(w->host, port, bytes, count);
}

void editor_window_advance(editor_window_t *w, double ms)
{
#ifdef EDITOR_BROWSE
	browse_answer(w);
#endif
	w->now = ms;
	if (w->host)
		editor_host_advance(w->host, ms);
}

void editor_window_pump(editor_window_t *w, double timeout)
{
	qdom_window_update(w->win, timeout);
	/* a script's picture of the window, drawn as it is now */
	if (w->shots_done < w->shots_asked)
	{
		int width, height;
		editor_window_size(w, &width, &height);
		uint8_t *rgba = width > 0 && height > 0 ? (uint8_t *)malloc((size_t)width * height * 4) : NULL;
		FILE *f = rgba && editor_window_snapshot(w, rgba, width, height) ? fopen(w->shot_path, "wb") : NULL;
		if (f)
		{
			fprintf(f, "P6\n%d %d\n255\n", width, height);
			for (size_t i = 0; i < (size_t)width * height; i++)
				fwrite(rgba + i * 4, 1, 3, f);
			fclose(f);
		}
		free(rgba);
		w->shots_done = w->shots_asked;
	}
}

char *editor_window_take_reload(editor_window_t *w)
{
	return w->host && w->mine.source && !w->entry ? editor_host_take(w->host, "__reload") : NULL;
}

editor_host_t *editor_window_host(editor_window_t *w)
{
	return w->host;
}

bool editor_window_closed(const editor_window_t *w)
{
	return w->quit || qdom_window_closed(w->win);
}

bool editor_window_snapshot(editor_window_t *w, uint8_t *rgba, int width, int height)
{
	return w->host && qdom_window_snapshot(w->win, rgba, width, height, 1);
}

void editor_window_browse_as(editor_window_t *w, const char *path)
{
	free(w->canned);
	w->canned = NULL;
	const size_t n = strlen(path);
	if ((w->canned = (char *)malloc(n + 1)))
		memcpy(w->canned, path, n + 1);
}
}
