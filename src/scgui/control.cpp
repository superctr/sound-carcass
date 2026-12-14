/* scgui: --control DIR, the windows driven from outside for tests (control.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "scgui/control.h"

namespace scemu::scgui
{
using namespace scemu::editor;

enum { WAIT_NONE, WAIT_IDLE, WAIT_TEXT, WAIT_BOOT, WAIT_EVAL };
/* ms of the editor's time with no MIDI to or from the machine before it counts as idle */
#define QUIET_MS 500
/* s the editor stays idle before a wait for it ends */
#define HOLD_S 0.3

struct control
{
	char dir[1024];
	control_ops_t ops;
	char *text;                  /* the commands taken, not yet run */
	size_t at;
	int count;                   /* the commands numbered so far */
	/* the answer to the command just run, written once the window has been drawn after it */
	bool answering;
	char answer[8192];
	/* a wait under way: until when, and for what */
	int wait;
	double until;
	char wait_text[500];
	bool idle_seen;
	double idle_since;
	unsigned long long idle_frames;
	int eval_id;                 /* a line of JavaScript's, its answer awaited */
};

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void put(control_t *c, const char *line)
{
	/* without a directory (--eval alone), the answers on standard output */
	if (!c->dir[0])
	{
		printf("%s\n", line);
		fflush(stdout);
		return;
	}
	char path[1100];
	snprintf(path, sizeof(path), "%s/out", c->dir);
	FILE *f = fopen(path, "ab");
	if (!f)
		return;
	fprintf(f, "%s\n", line);
	fclose(f);
}

/* the answer to command c->count: "ok" and what follows, or an error */
static void answer(control_t *c, bool ok, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void answer(control_t *c, bool ok, const char *fmt, ...)
{
	char text[7000] = "";
	if (fmt)
	{
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(text, sizeof(text), fmt, ap);
		va_end(ap);
	}
	for (char *p = text; *p; p++)
		if (*p == '\n' || *p == '\r')
			*p = ' ';
	snprintf(c->answer, sizeof(c->answer), "%d %s%s%s", c->count, ok ? "ok" : "error: ", ok && text[0] ? " " : "", text);
	c->answering = true;
}

control_t *control_open(const char *dir, const control_ops_t *ops)
{
	control_t *c = (control_t *)calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	snprintf(c->dir, sizeof(c->dir), "%s", dir ? dir : "");
	c->ops = *ops;
	if (!dir)
		return c;
	/* numbered on from the answers there already */
	char path[1100], line[8192];
	snprintf(path, sizeof(path), "%s/out", dir);
	FILE *f = fopen(path, "rb");
	if (f)
	{
		while (fgets(line, sizeof(line), f))
		{
			int n;
			if (sscanf(line, "%d", &n) == 1 && n > c->count)
				c->count = n;
		}
		fclose(f);
	}
	return c;
}

void control_add(control_t *c, const char *line)
{
	const size_t had = c->text ? strlen(c->text) : 0, n = strlen(line);
	char *grown = (char *)realloc(c->text, had + n + 2);
	if (!grown)
		return;
	if (!c->text)
		c->at = 0;
	c->text = grown;
	memcpy(c->text + had, line, n);
	c->text[had + n] = '\n';
	c->text[had + n + 1] = 0;
}

void control_close(control_t *c)
{
	if (!c)
		return;
	if (c->answering)
		put(c, c->answer);
	free(c->text);
	free(c);
}

/* DIR/cmd taken whole, where it is there */
static bool take(control_t *c)
{
	if (!c->dir[0])
		return false;
	char path[1100], taken[1100];
	snprintf(path, sizeof(path), "%s/cmd", c->dir);
	snprintf(taken, sizeof(taken), "%s/cmd.taken", c->dir);
	if (rename(path, taken))
		return false;
	FILE *f = fopen(taken, "rb");
	if (!f)
		return false;
	size_t size = 0, got;
	char buf[4096];
	char *text = NULL;
	while ((got = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		char *grown = (char *)realloc(text, size + got + 1);
		if (!grown)
			break;
		text = grown;
		memcpy(text + size, buf, got);
		size += got;
	}
	fclose(f);
	remove(taken);
	if (!text)
		return false;
	text[size] = 0;
	free(c->text);
	c->text = text;
	c->at = 0;
	return true;
}

static const char *control_mods(const char *name, int *mods)
{
	static const struct { const char *prefix; int mod; } MODS[] = { { "Shift+", 1 }, { "Ctrl+", 2 }, { "Alt+", 4 } };
	*mods = 0;
	for (bool more = true; more;)
	{
		more = false;
		for (size_t i = 0; i < sizeof(MODS) / sizeof(MODS[0]); i++)
			if (!strncmp(name, MODS[i].prefix, strlen(MODS[i].prefix)) && name[strlen(MODS[i].prefix)])
			{
				*mods |= MODS[i].mod;
				name += strlen(MODS[i].prefix);
				more = true;
			}
	}
	if (!strcmp(name, "Shift"))
		*mods |= 1;
	return name;
}

/* TEXT as a command gives it: in double quotes, or the rest of the line; then "#N" (pick) or SECONDS (secs), where
 * asked for and given */
static void text_arg(const char *s, char *text, size_t size, int *pick, double *secs)
{
	while (*s == ' ')
		s++;
	char rest[1200];
	if (*s == '"' && strchr(s + 1, '"'))
	{
		const char *end = strrchr(s + 1, '"');
		snprintf(text, size, "%.*s", (int)(end - s - 1), s + 1);
		snprintf(rest, sizeof(rest), "%s", end + 1);
	}
	else
	{
		snprintf(text, size, "%s", s);
		rest[0] = 0;
		/* the last word, where it is a pick or a number of seconds */
		char *sp = strrchr(text, ' ');
		if (sp && ((pick && sp[1] == '#') || (secs && strspn(sp + 1, "0123456789.") == strlen(sp + 1) && sp[1])))
		{
			snprintf(rest, sizeof(rest), "%s", sp);
			*sp = 0;
		}
	}
	char *r = rest;
	while (*r == ' ')
		r++;
	if (pick && *r == '#')
		*pick = atoi(r + 1);
	else if (secs && *r)
		*secs = atof(r);
}

/* a string as JSON */
static void json_str(char *out, size_t size, const char *s)
{
	size_t n = 0;
	if (size < 3)
		return;
	out[n++] = '"';
	for (; *s && n + 8 < size; s++)
	{
		const unsigned char ch = (unsigned char)*s;
		if (ch == '"' || ch == '\\')
		{
			out[n++] = '\\';
			out[n++] = (char)ch;
		}
		else if (ch < 0x20)
			n += (size_t)snprintf(out + n, size - n, "\\u%04x", ch);
		else
			out[n++] = (char)ch;
	}
	out[n++] = '"';
	out[n] = 0;
}

/* a value of a JSON object's ("key":...), as a number or a string, very plainly: the editor's own answers */
static bool json_num(const char *json, const char *key, double *v)
{
	char k[64];
	snprintf(k, sizeof(k), "\"%s\":", key);
	const char *p = strstr(json, k);
	return p && sscanf(p + strlen(k), "%lf", v) == 1;
}

static bool json_error(const char *json, char *out, size_t size)
{
	const char *p = strstr(json, "\"error\":\"");
	if (!p)
		return false;
	p += 9;
	size_t n = 0;
	for (; *p && *p != '"' && n + 1 < size; p++)
		out[n++] = *p == '\\' && p[1] ? *++p : *p;
	out[n] = 0;
	return true;
}

/* find's answer, the matches a phrase each: #1 button "OK" 812,440 60x24 */
static void describe(const char *json, char *out, size_t size)
{
	size_t n = 0;
	int k = 0;
	out[0] = 0;
	for (const char *p = strstr(json, "{\"text\":"); p && n + 1 < size; p = strstr(p + 1, "{\"text\":"))
	{
		char text[200] = "", tag[32] = "", layer[16] = "";
		int x = 0, y = 0, w = 0, h = 0;
		const char *t = p + 9;
		size_t i = 0;
		for (; *t && *t != '"' && i + 1 < sizeof(text); t++)
			text[i++] = *t == '\\' && t[1] ? *++t : *t;
		text[i] = 0;
		const char *q = strstr(p, "\"tag\":\"");
		if (q)
			sscanf(q + 7, "%31[^\"]", tag);
		q = strstr(p, "\"box\":[");
		if (q)
			sscanf(q + 7, "%d,%d,%d,%d", &x, &y, &w, &h);
		q = strstr(p, "\"layer\":\"");
		if (q)
			sscanf(q + 9, "%15[^\"]", layer);
		const char *end = strchr(p, '}'), *off = strstr(p, "\"disabled\":true"), *away = strstr(p, "\"hidden\":true");
		n += (size_t)snprintf(out + n, size - n, "%s#%d %s \"%s\" %d,%d %dx%d%s%s%s%s", k ? "; " : "", k + 1, tag, text, x, y,
		                      w, h, strcmp(layer, "page") ? " in " : "", strcmp(layer, "page") ? layer : "",
		                      off && off < end ? " disabled" : "", away && away < end ? " scrolled away" : "");
		if (n >= size)
			n = size - 1;
		k++;
	}
}

static void pointer(editor_host_t *h, double x, double y, int presses)
{
	editor_host_input(h, "move", x, y, 0, 0, 0, NULL);
	for (int n = presses; n > 0; n--)
	{
		editor_host_input(h, "down", x, y, 0, 0, 0, NULL);
		editor_host_input(h, "up", x, y, 0, 0, 0, NULL);
	}
}

static bool write_ppm(const char *path, const uint8_t *rgba, int width, int height)
{
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return false;
	fprintf(fp, "P6\n%d %d\n255\n", width, height);
	for (size_t i = 0; i < (size_t)width * height; i++)
		fwrite(rgba + i * 4, 1, 3, fp);
	return fclose(fp) == 0;
}

/* one command run; an answer made, or a wait begun */
static void command(control_t *c, char *line, editor_window_t *main_window, editor_window_t *list_window)
{
	editor_window_t *w = main_window;
	if (!strncmp(line, "list ", 5))
	{
		if (!list_window)
			return answer(c, false, "the playlist's window is not open");
		memmove(line, line + 5, strlen(line + 5) + 1);
		w = list_window;
	}
	int width, height;
	editor_window_size(w, &width, &height);
	if (!strcmp(line, "browse") || !strncmp(line, "browse ", 7))
	{
		/* several paths for a dialog that takes many, "\n" between them */
		char paths[4096];
		size_t n = 0;
		for (const char *ch = line[6] ? line + 7 : ""; *ch && n + 1 < sizeof(paths); ch++)
			paths[n++] = ch[0] == '\\' && ch[1] == 'n' ? (ch++, '\n') : *ch;
		paths[n] = 0;
		editor_window_browse_as(w, paths);
		return answer(c, true, NULL);
	}
	if (!strncmp(line, "req ", 4))
	{
		char req[1200];
		size_t n = 0;
		for (const char *ch = line + 4; *ch && n + 1 < sizeof(req); ch++)
			req[n++] = ch[0] == '\\' && ch[1] == 'n' ? (ch++, '\n') : *ch;
		req[n] = 0;
		char *got = c->ops.request(c->ops.user, req);
		fprintf(stderr, "control: %s\n", got ? got : "(none)");
		answer(c, true, "%.6900s", got ? got : "");
		free(got);
		return;
	}
	if (!strcmp(line, "quit"))
	{
		answer(c, true, NULL);
		put(c, c->answer);
		c->answering = false;
		c->ops.quit(c->ops.user);
		return;
	}
	editor_host_t *h = editor_window_host(w);
	if (!h)
		return answer(c, false, "no editor in the window");
	double x, y, dy, secs = 60;
	int button, mods, pick = 0;
	char name[600], arg[1400];
	if (sscanf(line, "shot %399s", name) == 1)
	{
		uint8_t *rgba = (uint8_t *)malloc((size_t)width * height * 4);
		char out[1700];
		snprintf(out, sizeof(out), "%s/%s.ppm", c->dir, name);
		const bool ok = rgba && editor_window_snapshot(w, rgba, width, height) && write_ppm(out, rgba, width, height);
		free(rgba);
		return ok ? answer(c, true, "%dx%d", width, height) : answer(c, false, "%s not drawn", name);
	}
	if (!strcmp(line, "size"))
		return answer(c, true, "%dx%d", width, height);
	if (sscanf(line, "mdown %lf %lf %d %d", &x, &y, &button, &mods) == 4 || sscanf(line, "mup %lf %lf %d %d", &x, &y, &button, &mods) == 4)
	{
		editor_host_input(h, "move", x, y, 0, 0, mods, NULL);
		editor_host_input(h, line[1] == 'd' ? "down" : "up", x, y, button, 0, mods, NULL);
		return answer(c, true, NULL);
	}
	if (sscanf(line, "move %lf %lf", &x, &y) == 2)
	{
		editor_host_input(h, "move", x, y, 0, 0, 0, NULL);
		return answer(c, true, NULL);
	}
	if (sscanf(line, "click %lf %lf", &x, &y) == 2 || sscanf(line, "dbl %lf %lf", &x, &y) == 2)
	{
		pointer(h, x, y, line[0] == 'd' ? 2 : 1);
		return answer(c, true, NULL);
	}
	if (sscanf(line, "wheel %lf %lf %lf", &x, &y, &dy) == 3)
	{
		double dx = 0;
		sscanf(line, "wheel %*f %*f %*f %lf", &dx);
		editor_host_input(h, "move", x, y, 0, 0, 0, NULL);
		editor_host_input(h, "wheel", x, y, dx, dy, 0, NULL);
		return answer(c, true, NULL);
	}
	if (!strncmp(line, "text ", 5))
	{
		editor_host_input(h, "text", 0, 0, 0, 0, 0, line + 5);
		return answer(c, true, NULL);
	}
	if (!strncmp(line, "key ", 4) || !strncmp(line, "down ", 5) || !strncmp(line, "up ", 3))
	{
		const char *key = control_mods(strchr(line, ' ') + 1, &mods);
		if (line[0] != 'u')
			editor_host_input(h, "key", 0, 0, 0, 0, mods, key);
		if (line[0] != 'd')
			editor_host_input(h, "keyup", 0, 0, 0, 0, line[0] == 'u' && !strcmp(key, "Shift") ? 0 : mods, key);
		return answer(c, true, NULL);
	}
	if (!strncmp(line, "press ", 6) || !strncmp(line, "dblpress ", 9) || !strncmp(line, "find ", 5))
	{
		const bool find = line[0] == 'f';
		text_arg(strchr(line, ' ') + 1, name, sizeof(name), &pick, NULL);
		char quoted[1300];
		json_str(quoted, sizeof(quoted), name);
		snprintf(arg, sizeof(arg), "{\"text\":%s,\"n\":%d}", quoted, pick);
		char *got = editor_host_ask(h, find ? "find" : "press", arg);
		char why[2000], said[6000];
		if (!got)
			answer(c, false, "the editor did not answer");
		else if (json_error(got, why, sizeof(why)))
			answer(c, false, "%s", why);
		else if (find)
		{
			describe(got, said, sizeof(said));
			said[0] ? answer(c, true, "%s", said) : answer(c, false, "no \"%s\" on screen", name);
		}
		else if (json_num(got, "x", &x) && json_num(got, "y", &y))
		{
			pointer(h, x, y, line[0] == 'd' ? 2 : 1);
			answer(c, true, "at %.0f,%.0f", x, y);
		}
		else
			answer(c, false, "the editor's answer: %.200s", got);
		free(got);
		return;
	}
	if (!strncmp(line, "wait ", 5))
	{
		const char *what = line + 5;
		if (!strncmp(what, "idle", 4) && (!what[4] || what[4] == ' '))
		{
			c->wait = WAIT_IDLE;
			if (what[4])
				secs = atof(what + 5);
			c->idle_seen = false;
		}
		else if (!strncmp(what, "boot", 4) && (!what[4] || what[4] == ' '))
		{
			c->wait = WAIT_BOOT;
			if (what[4])
				secs = atof(what + 5);
		}
		else if (!strncmp(what, "text ", 5))
		{
			c->wait = WAIT_TEXT;
			text_arg(what + 5, c->wait_text, sizeof(c->wait_text), NULL, &secs);
		}
		else
			return answer(c, false, "wait for what: idle, text TEXT or boot");
		c->until = seconds() + (secs > 0 ? secs : 60);
		return;
	}
	/* any other line is JavaScript (js/scripting.js), its answer awaited */
	c->eval_id = editor_host_eval(h, line);
	if (c->eval_id < 0)
		return answer(c, false, "the editor's script did not take the line");
	c->wait = WAIT_EVAL;
	c->until = seconds() + 3600;
}

/* a wait's condition looked at: done (answered) or not */
static bool waited(control_t *c, editor_window_t *w)
{
	editor_host_t *h = editor_window_host(w);
	char why[1200] = "";
	bool done = false;
	if (c->wait == WAIT_BOOT)
	{
		const int b = c->ops.booted(c->ops.user, why, sizeof(why));
		if (b < 0)
		{
			answer(c, false, "the machine will not boot: %s", why);
			return true;
		}
		done = b > 0;
		if (!done)
			snprintf(why, sizeof(why), "not booted");
	}
	else if (!h)
		snprintf(why, sizeof(why), "no editor in the window");
	else if (c->wait == WAIT_EVAL)
	{
		char *got = editor_host_answer(h, c->eval_id);
		if (got)
		{
			if (!strncmp(got, "ok", 2))
				answer(c, true, "%.6900s", got[2] ? got + 3 : "");
			else
				answer(c, false, "%.6900s", !strncmp(got, "error ", 6) ? got + 6 : got);
			free(got);
			return true;
		}
		snprintf(why, sizeof(why), "the line's answer not given");
	}
	else if (c->wait == WAIT_TEXT)
	{
		char quoted[1300], arg[1400];
		json_str(quoted, sizeof(quoted), c->wait_text);
		snprintf(arg, sizeof(arg), "{\"text\":%s,\"contains\":true}", quoted);
		char *got = editor_host_ask(h, "find", arg);
		done = got && strstr(got, "{\"text\":");
		free(got);
		snprintf(why, sizeof(why), "no \"%s\" on screen", c->wait_text);
	}
	else
	{
		/* idle for HOLD_S on end (what the editor looks at again on a timer of its own seen again), the window drawn
		 * since */
		const unsigned long long frames = qdom_stats(editor_host_dom(h)).frames;
		if (!editor_host_idle(h, QUIET_MS, why, sizeof(why)) || (c->ops.busy && c->ops.busy(c->ops.user, why, sizeof(why))))
			c->idle_seen = false;
		else if (!c->idle_seen)
		{
			c->idle_seen = true;
			c->idle_since = seconds();
			c->idle_frames = frames;
		}
		else
			done = frames > c->idle_frames && seconds() - c->idle_since >= HOLD_S;
		if (c->idle_seen && !done)
			snprintf(why, sizeof(why), "idle, not yet for %.1f s with the window drawn", HOLD_S);
	}
	if (done)
		answer(c, true, NULL);
	else if (seconds() >= c->until)
		answer(c, false, "timeout: %s", why);
	else
		return false;
	return true;
}

void control_run(control_t *c, editor_window_t *main_window, editor_window_t *list_window)
{
	/* the script's errors, as they come */
	editor_host_t *h = editor_window_host(main_window);
	char *errors = h ? editor_host_take_errors(h) : NULL;
	for (char *e = errors; e && *e;)
	{
		char *end = strchr(e, 0x1e);
		if (end)
			*end = 0;
		char line[8192];
		size_t n = (size_t)snprintf(line, sizeof(line), "! error: ");
		for (const char *p = e; *p && n + 4 < sizeof(line); p++)
		{
			if (*p == '\n')
			{
				while (p[1] == ' ')
					p++;
				if (p[1])
				{
					line[n++] = ' ';
					line[n++] = '|';
					line[n++] = ' ';
				}
			}
			else
				line[n++] = *p;
		}
		line[n < sizeof(line) ? n : sizeof(line) - 1] = 0;
		put(c, line);
		e = end ? end + 1 : e + strlen(e);
	}
	free(errors);
	/* the last command's answer, now that the window has been drawn after it */
	if (c->answering)
	{
		put(c, c->answer);
		c->answering = false;
	}
	if (c->wait)
	{
		if (!waited(c, main_window))
			return;
		c->wait = WAIT_NONE;
		return;
	}
	/* the next command, taking the file of them where those before are done */
	for (;;)
	{
		if (!c->text || !c->text[c->at])
		{
			if (!take(c))
				return;
		}
		const char *at = c->text + c->at;
		const size_t n = strcspn(at, "\r\n");
		char line[1200];
		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) ? n : sizeof(line) - 1), at);
		c->at += n;
		c->at += strspn(c->text + c->at, "\r\n");
		if (!line[0] || line[0] == '#')
			continue;
		c->count++;
		command(c, line, main_window, list_window);
		return;
	}
}

}
