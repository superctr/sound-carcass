#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include "quickjs.h"
#include <initializer_list>
#include "editor/host.h"
#include "core/replace_file.h"

namespace scemu::editor
{

/* the editor's files, built in by bundle.cmake as files.cmake lists them: its modules, maps, the panels' artwork and
 * editor.css by their path under src/editor, and synthfs's address maps (thirdparty/synthfs/maps) as maps/ too */
typedef struct editor_file
{
	const char *name;
	const unsigned char *data;
	size_t size;
} editor_file_t;
extern const editor_file_t editor_bundle[];
extern const size_t editor_bundle_count;
extern const editor_file_t about_bundle[];
extern const size_t about_bundle_count;

/* a stream of MIDI cut into whole messages, each handed to a global of the editor's */
typedef struct parser
{
	const char *global;
	int port;                    /* handed on beside each message, or -1 for none */
	uint8_t msg[65536];
	size_t msg_len;
	size_t msg_want;
	uint8_t running_status;
} parser_t;

struct editor_host
{
	JSRuntime *rt;
	JSContext *ctx;
	editor_host_ops_t ops;
	const char *const *files;
	unsigned char *disk;         /* the file last read from ops.source, until the next */
	double now;
	JSValue started;
	qdom_t *dom;
	bool windowed;               /* the frames the window's */
	double frame_at;             /* the host's last frame, without a window */
	bool running;
	char *result;
	/* a message being put together: from the machine, and from what each of the machine's inputs heard */
	parser_t from_machine[EDITOR_PORTS], heard[EDITOR_PORTS];
	int browses;                 /* the file dialogs asked for, each one's id */
	char *keep_path;             /* the file of what the editor keeps between sessions, or NULL */
	bool keep_in_memory;         /* or the text itself, keep_text */
	char *keep_text;
	bool keep_read_only;         /* the file read, never written (a test's page shots) */
	uint64_t glass_version;      /* the glass's picture last handed over, as the host's ops number it */
	double midi_at;              /* the editor's time a message last went to the machine or came from it */
	/* the script's errors not yet taken (editor_host_take_errors), and the rejected promises not yet handled as the
	 * jobs run */
	char *errors;
	size_t errors_len;
	/* the first of them since a script last asked (errors()), and how many */
	char *script_error;
	int script_errors;
	JSValue rejected[16], reasons[16];
	int rejected_count;
	/* the pointer and keys a script handed over (input), given to the document as the time next moves on */
	struct queued_input
	{
		char kind[8];
		double x, y, a, b;
		int mods;
		char text[256];
	} inputs[64];
	int input_count;
};

/* a file of the editor's sources read whole into h->disk: `name` under the source folder, a map that is not there from
 * synthfs's maps beside it, as files.cmake lists them */
static const unsigned char *find_on_disk(editor_host_t *h, const char *name, size_t *size)
{
	if (!h->ops.source || !*h->ops.source || name[0] == '/' || strstr(name, ".."))
		return NULL;
	char path[2048];
	FILE *f = NULL;
	if (snprintf(path, sizeof(path), "%s/%s", h->ops.source, name) < (int)sizeof(path))
		f = fopen(path, "rb");
	if (!f && !strncmp(name, "maps/", 5) && snprintf(path, sizeof(path), "%s/../../thirdparty/synthfs/maps/%s", h->ops.source, name + 5) < (int)sizeof(path))
		f = fopen(path, "rb");
	if (!f)
		return NULL;
	long n = -1;
	unsigned char *data = NULL;
	if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) && (data = (unsigned char *)malloc((size_t)n + 1))
	    && fread(data, 1, (size_t)n, f) != (size_t)n)
	{
		free(data);
		data = NULL;
	}
	fclose(f);
	if (!data)
		return NULL;
	free(h->disk);
	h->disk = data;
	*size = (size_t)n;
	return data;
}

static const unsigned char *find(editor_host_t *h, const char *name, size_t *size)
{
	for (const char *const *f = h->files; f && f[0]; f += 2)
		if (!strcmp(f[0], name))
		{
			*size = strlen(f[1]);
			return (const unsigned char *)f[1];
		}
	if (const unsigned char *data = find_on_disk(h, name, size))
		return data;
	for (size_t n = 0; n < editor_bundle_count; n++)
		if (!strcmp(editor_bundle[n].name, name))
		{
			*size = editor_bundle[n].size;
			return editor_bundle[n].data;
		}
	for (size_t n = 0; n < about_bundle_count; n++)
		if (!strcmp(about_bundle[n].name, name))
		{
			*size = about_bundle[n].size;
			return about_bundle[n].data;
		}
	return NULL;
}

static editor_host_t *host_of(JSContext *ctx)
{
	return (editor_host_t *)JS_GetContextOpaque(ctx);
}

/* an error of the script's kept for editor_host_take_errors (the last 64 KiB of them) */
static void note_error(editor_host_t *h, const char *text)
{
	if (!h->script_errors++)
		h->script_error = strdup(text);
	const size_t n = strlen(text), cap = 65536;
	if (h->errors_len + n + 1 > cap)
	{
		free(h->errors);
		h->errors = NULL;
		h->errors_len = 0;
	}
	char *grown = (char *)realloc(h->errors, h->errors_len + n + 2);
	if (!grown || n + 1 > cap)
		return;
	h->errors = grown;
	memcpy(h->errors + h->errors_len, text, n);
	h->errors_len += n;
	h->errors[h->errors_len++] = 0x1e;
	h->errors[h->errors_len] = 0;
}

/* a value thrown, its message and stack, logged and kept as an error; `how` leads it ("" or "unhandled rejection: ") */
static void log_thrown(editor_host_t *h, JSValueConst e, const char *how)
{
	const char *text = JS_ToCString(h->ctx, e);
	JSValue stack = JS_IsError(e) ? JS_GetPropertyStr(h->ctx, e, "stack") : JS_UNDEFINED;
	const char *where = JS_IsUndefined(stack) ? NULL : JS_ToCString(h->ctx, stack);
	char line[4096];
	snprintf(line, sizeof(line), "%s%s\n%s", how, text ? text : "(exception)", where ? where : "");
	note_error(h, line);
	if (h->ops.log)
		h->ops.log(h->ops.user, line);
	JS_FreeCString(h->ctx, where);
	JS_FreeCString(h->ctx, text);
	JS_FreeValue(h->ctx, stack);
}

static void log_exception(editor_host_t *h)
{
	JSValue e = JS_GetException(h->ctx);
	log_thrown(h, e, "");
	JS_FreeValue(h->ctx, e);
}

/* a promise rejected with no handler, reported once the jobs have run where none has been given it by then */
static void rejection(JSContext *ctx, JSValueConst promise, JSValueConst reason, bool handled, void *opaque)
{
	editor_host_t *h = (editor_host_t *)opaque;
	if (handled)
	{
		for (int i = 0; i < h->rejected_count; i++)
			if (JS_VALUE_GET_PTR(h->rejected[i]) == JS_VALUE_GET_PTR(promise))
			{
				JS_FreeValue(ctx, h->rejected[i]);
				JS_FreeValue(ctx, h->reasons[i]);
				h->rejected_count--;
				h->rejected[i] = h->rejected[h->rejected_count];
				h->reasons[i] = h->reasons[h->rejected_count];
				return;
			}
		return;
	}
	if (h->rejected_count == (int)(sizeof(h->rejected) / sizeof(h->rejected[0])))
	{
		log_thrown(h, reason, "unhandled rejection: ");
		return;
	}
	h->rejected[h->rejected_count] = JS_DupValue(ctx, promise);
	h->reasons[h->rejected_count++] = JS_DupValue(ctx, reason);
}

static void report_rejections(editor_host_t *h)
{
	JSValue promises[16], reasons[16];
	const int count = h->rejected_count;
	memcpy(promises, h->rejected, sizeof(JSValue) * (size_t)count);
	memcpy(reasons, h->reasons, sizeof(JSValue) * (size_t)count);
	h->rejected_count = 0;
	for (int i = 0; i < count; i++)
	{
		log_thrown(h, reasons[i], "unhandled rejection: ");
		JS_FreeValue(h->ctx, promises[i]);
		JS_FreeValue(h->ctx, reasons[i]);
	}
}

static JSModuleDef *load_module(JSContext *ctx, const char *name, void *opaque)
{
	editor_host_t *h = (editor_host_t *)opaque;
	size_t size;
	const unsigned char *src = find(h, name, &size);
	if (!src)
	{
		JS_ThrowReferenceError(ctx, "no module %s", name);
		return NULL;
	}
	char *text = (char *)malloc(size + 1);
	memcpy(text, src, size);
	text[size] = 0;
	JSValue fn = JS_Eval(ctx, text, size, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	free(text);
	if (JS_IsException(fn))
		return NULL;
	JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(fn);
	JS_FreeValue(ctx, fn);
	return m;
}

/* ---------------------------------------------------------------- what the modules call */

/* load(path, binary): a file's text, or its bytes as an ArrayBuffer, or null */
static JSValue js_load(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	const char *path = JS_ToCString(ctx, argv[0]);
	if (!path)
		return JS_EXCEPTION;
	size_t size;
	const unsigned char *data = find(h, path, &size);
	JS_FreeCString(ctx, path);
	if (!data)
		return JS_NULL;
	if (argc > 1 && JS_ToBool(ctx, argv[1]))
		return JS_NewArrayBufferCopy(ctx, data, size);
	return JS_NewStringLen(ctx, (const char *)data, size);
}

/* region(name, offset, count): the machine's region of that name, { size, base, fixed, bytes }: the whole region's
 * size, what the unit's pointers call its first byte, whether its size is a layout's, and an ArrayBuffer of as many of
 * the bytes asked for as it has there; null where it has no such region */
static JSValue js_region(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	uint32_t offset, count;
	if (JS_ToUint32(ctx, &offset, argv[1]) || JS_ToUint32(ctx, &count, argv[2]))
		return JS_EXCEPTION;
	const char *name = JS_ToCString(ctx, argv[0]);
	if (!name)
		return JS_EXCEPTION;
	uint8_t *buffer = (uint8_t *)calloc(count ? count : 1, 1);
	if (!buffer)
	{
		JS_FreeCString(ctx, name);
		return JS_ThrowOutOfMemory(ctx);
	}
	editor_region_t held = { 0, 0, false };
	const size_t got = h->ops.region ? h->ops.region(h->ops.user, name, offset, buffer, count, &held) : 0;
	JS_FreeCString(ctx, name);
	JSValue out = JS_NULL;
	if (held.size)
	{
		out = JS_NewObject(ctx);
		JS_SetPropertyStr(ctx, out, "size", JS_NewInt64(ctx, (int64_t)held.size));
		JS_SetPropertyStr(ctx, out, "base", JS_NewInt64(ctx, (int64_t)held.base));
		JS_SetPropertyStr(ctx, out, "fixed", JS_NewBool(ctx, held.fixed));
		JS_SetPropertyStr(ctx, out, "bytes", JS_NewArrayBufferCopy(ctx, buffer, got));
	}
	free(buffer);
	return out;
}

/* number(name): a number the machine holds by that name, or null */
static JSValue js_number(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	const char *name = JS_ToCString(ctx, argv[0]);
	if (!name)
		return JS_EXCEPTION;
	int value = 0;
	const bool has = h->ops.number && h->ops.number(h->ops.user, name, &value);
	JS_FreeCString(ctx, name);
	return has ? JS_NewInt32(ctx, value) : JS_NULL;
}

/* midiSend(bytes, port): a message to the machine's MIDI IN A (0, without one) to D; whether it was taken */
static JSValue js_midi_send(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	size_t size;
	uint8_t *bytes = JS_GetUint8Array(ctx, &size, argv[0]);
	if (!bytes)
		return JS_EXCEPTION;
	if (h->ops.midi_send)
	{
		int32_t port = 0;
		if (argc > 1)
			JS_ToInt32(ctx, &port, argv[1]);
		const bool taken = h->ops.midi_send(h->ops.user, port >= 0 && port < EDITOR_PORTS ? port : 0, bytes, size);
		if (size && bytes[0] < 0xf8)
			h->midi_at = h->now;
		return JS_NewBool(ctx, taken);
	}
	return JS_FALSE;
}

static JSValue js_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	return JS_NewFloat64(ctx, host_of(ctx)->now);
}

static JSValue js_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	const char *text = JS_ToCString(ctx, argv[0]);
	if (text && h->ops.log)
		h->ops.log(h->ops.user, text);
	JS_FreeCString(ctx, text);
	return JS_UNDEFINED;
}

/* glass(pitch, clear): the unit's display at `pitch` pixels a dot pitch (1 when none is given), its dots alone over
 * a clear glass where `clear`, { width, height, pixels
 * (RGBA) }, or null; { width, height, same: true } without the pixels when they are the ones the last call handed
 * over */
static JSValue js_glass(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	static uint8_t rgba[EDITOR_GLASS_MAX * 4], last[EDITOR_GLASS_MAX * 4];
	static int last_w, last_h;
	int w = 0, hh = 0, pitch = 1;
	if (argc > 0 && JS_ToInt32(ctx, &pitch, argv[0]))
		return JS_EXCEPTION;
	const bool clear = argc > 1 && JS_ToBool(ctx, argv[1]) > 0;
	const uint64_t had = h->glass_version;
	uint64_t version = had;
	if (!h->ops.glass || !h->ops.glass(h->ops.user, pitch, clear, &version, rgba, &w, &hh) || w <= 0 || hh <= 0 || w * hh > EDITOR_GLASS_MAX)
	{
		h->glass_version = 0;
		return JS_NULL;
	}
	h->glass_version = version;
	const size_t n = (size_t)w * hh * 4;
	const bool same = version ? version == had : w == last_w && hh == last_h && !memcmp(rgba, last, n);
	JSValue out = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, out, "width", JS_NewInt32(ctx, w));
	JS_SetPropertyStr(ctx, out, "height", JS_NewInt32(ctx, hh));
	if (same)
		JS_SetPropertyStr(ctx, out, "same", JS_TRUE);
	else
	{
		if (!version)
		{
			memcpy(last, rgba, n);
			last_w = w;
			last_h = hh;
		}
		JS_SetPropertyStr(ctx, out, "pixels", JS_NewArrayBufferCopy(ctx, rgba, n));
	}
	return out;
}

/* video(output, generation): the machine's video output as { width, height, generation, pixels (RGBA) }, without the
 * pixels where the frame is still the one of that generation, or null where it has none */
static JSValue js_video(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	static uint8_t rgba[EDITOR_VIDEO_MAX * 4];
	int32_t output = 0;
	uint32_t had = 0;
	if (argc > 0 && JS_ToInt32(ctx, &output, argv[0]))
		return JS_EXCEPTION;
	if (argc > 1 && JS_ToUint32(ctx, &had, argv[1]))
		return JS_EXCEPTION;
	uint32_t generation = had;
	int w = 0, hh = 0;
	if (!h->ops.video || !h->ops.video(h->ops.user, output, &generation, rgba, sizeof(rgba), &w, &hh) || w <= 0 || hh <= 0)
		return JS_NULL;
	JSValue out = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, out, "width", JS_NewInt32(ctx, w));
	JS_SetPropertyStr(ctx, out, "height", JS_NewInt32(ctx, hh));
	JS_SetPropertyStr(ctx, out, "generation", JS_NewUint32(ctx, generation));
	if (!had || generation != had)
		JS_SetPropertyStr(ctx, out, "pixels", JS_NewArrayBufferCopy(ctx, rgba, (size_t)w * hh * 4));
	return out;
}

/* machine(request): the emulator's answer, a string, or null where it has none */
static JSValue js_machine(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (!h->ops.machine || argc < 1)
		return JS_NULL;
	const char *request = JS_ToCString(ctx, argv[0]);
	if (!request)
		return JS_EXCEPTION;
	char *answer = h->ops.machine(h->ops.user, request);
	JS_FreeCString(ctx, request);
	if (!answer)
		return JS_NULL;
	JSValue out = JS_NewString(ctx, answer);
	free(answer);
	return out;
}

/* board(socket): what the board in a socket lists (0-3 SR-JV80 A-D, 4-7 SRX E-H), its JSON text, or null */
static JSValue js_board(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	int32_t socket;
	if (!h->ops.board || argc < 1 || JS_ToInt32(ctx, &socket, argv[0]))
		return JS_NULL;
	char *answer = h->ops.board(h->ops.user, socket);
	if (!answer)
		return JS_NULL;
	JSValue out = JS_NewString(ctx, answer);
	free(answer);
	return out;
}

/* resizeWindow(width, height): the window asked to take that size, in the page's pixels */
static JSValue js_resize_window(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	int32_t w, hh;
	if (JS_ToInt32(ctx, &w, argv[0]) || JS_ToInt32(ctx, &hh, argv[1]))
		return JS_EXCEPTION;
	if (h->ops.resize && w > 0 && hh > 0)
		h->ops.resize(h->ops.user, w, hh);
	return JS_UNDEFINED;
}

/* a string property of an object, malloc'd, or NULL where it has none */
static char *string_of(JSContext *ctx, JSValueConst obj, const char *name)
{
	JSValue v = JS_GetPropertyStr(ctx, obj, name);
	char *out = NULL;
	if (JS_IsString(v))
	{
		const char *s = JS_ToCString(ctx, v);
		if (s)
		{
			out = (char *)malloc(strlen(s) + 1);
			if (out)
				strcpy(out, s);
			JS_FreeCString(ctx, s);
		}
	}
	JS_FreeValue(ctx, v);
	return out;
}

/* browse({ kind: 'open' | 'open-many' | 'save' | 'folder', title, start, name, filters: [[name, 'ext,ext'], ...] }): a file
 * dialog opened, its id (its answer comes to __browsed as { id, path }), or null where none can open */
static JSValue js_browse(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (!h->ops.browse || argc < 1 || !JS_IsObject(argv[0]))
		return JS_NULL;
	char *kind = string_of(ctx, argv[0], "kind");
	char *title = string_of(ctx, argv[0], "title"), *start = string_of(ctx, argv[0], "start"), *name = string_of(ctx, argv[0], "name");
	char *filters[EDITOR_BROWSE_FILTERS][2] = { { NULL } };
	editor_browse_t b = { kind && !strcmp(kind, "save") ? EDITOR_BROWSE_SAVE : kind && !strcmp(kind, "folder") ? EDITOR_BROWSE_FOLDER
	                      : kind && !strcmp(kind, "open-many") ? EDITOR_BROWSE_OPEN_MANY
	                      : EDITOR_BROWSE_OPEN, title, start, name, 0, { { NULL } } };
	JSValue list = JS_GetPropertyStr(ctx, argv[0], "filters");
	for (int i = 0; JS_IsArray(list) && b.filter_count < EDITOR_BROWSE_FILTERS; i++)
	{
		JSValue f = JS_GetPropertyUint32(ctx, list, (uint32_t)i);
		if (!JS_IsArray(f))
		{
			JS_FreeValue(ctx, f);
			break;
		}
		filters[b.filter_count][0] = string_of(ctx, f, "0");
		filters[b.filter_count][1] = string_of(ctx, f, "1");
		JS_FreeValue(ctx, f);
		if (filters[b.filter_count][0] && filters[b.filter_count][1])
		{
			b.filters[b.filter_count][0] = filters[b.filter_count][0];
			b.filters[b.filter_count][1] = filters[b.filter_count][1];
			b.filter_count++;
		}
	}
	JS_FreeValue(ctx, list);
	const int id = ++h->browses;
	const bool open = h->ops.browse(h->ops.user, id, &b);
	free(kind);
	free(title);
	free(start);
	free(name);
	for (int i = 0; i < EDITOR_BROWSE_FILTERS; i++)
	{
		free(filters[i][0]);
		free(filters[i][1]);
	}
	return open ? JS_NewInt32(ctx, id) : JS_NULL;
}

/* input(kind, x, y, a, b, mods, text): the pointer or a key as editor_host_input takes them, from a script: given to
 * the document before the timers next run */
static JSValue js_input(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (argc < 1 || h->input_count == (int)(sizeof(h->inputs) / sizeof(h->inputs[0])))
		return JS_FALSE;
	struct editor_host::queued_input *q = &h->inputs[h->input_count];
	memset(q, 0, sizeof(*q));
	const char *kind = JS_ToCString(ctx, argv[0]);
	if (!kind)
		return JS_EXCEPTION;
	snprintf(q->kind, sizeof(q->kind), "%s", kind);
	JS_FreeCString(ctx, kind);
	double *const nums[4] = { &q->x, &q->y, &q->a, &q->b };
	for (int i = 0; i < 4; i++)
		if (argc > i + 1 && JS_ToFloat64(ctx, nums[i], argv[i + 1]))
			return JS_EXCEPTION;
	if (argc > 5 && JS_ToInt32(ctx, &q->mods, argv[5]))
		return JS_EXCEPTION;
	if (argc > 6 && JS_IsString(argv[6]))
	{
		const char *text = JS_ToCString(ctx, argv[6]);
		snprintf(q->text, sizeof(q->text), "%s", text ? text : "");
		JS_FreeCString(ctx, text);
	}
	h->input_count++;
	return JS_TRUE;
}

/* window(request): the window's answer to a script's request of it (editor_host_ops_t's window), or null */
static JSValue js_window(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (!h->ops.window || argc < 1)
		return JS_NULL;
	const char *request = JS_ToCString(ctx, argv[0]);
	if (!request)
		return JS_EXCEPTION;
	char *answer = h->ops.window(h->ops.user, request);
	JS_FreeCString(ctx, request);
	if (!answer)
		return JS_NULL;
	JSValue out = JS_NewString(ctx, answer);
	free(answer);
	return out;
}

/* midiAt(): the editor's time a message last went to the machine or came from it */
static JSValue js_midi_at(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	return JS_NewFloat64(ctx, host_of(ctx)->midi_at);
}

/* errors(): the script's errors since this was last asked, { first, count }, or null where none */
static JSValue js_errors(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (!h->script_errors)
		return JS_NULL;
	JSValue out = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, out, "first", JS_NewString(ctx, h->script_error ? h->script_error : "?"));
	JS_SetPropertyStr(ctx, out, "count", JS_NewInt32(ctx, h->script_errors));
	free(h->script_error);
	h->script_error = NULL;
	h->script_errors = 0;
	return out;
}

/* readFile(path): a file's bytes as an ArrayBuffer, or null */
static JSValue js_read_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	const char *path = JS_ToCString(ctx, argv[0]);
	if (!path)
		return JS_EXCEPTION;
	FILE *f = fopen(path, "rb");
	JS_FreeCString(ctx, path);
	if (!f)
		return JS_NULL;
	JSValue out = JS_NULL;
	long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
	uint8_t *data = n >= 0 && !fseek(f, 0, SEEK_SET) ? (uint8_t *)malloc(n ? (size_t)n : 1) : NULL;
	if (data && fread(data, 1, (size_t)n, f) == (size_t)n)
		out = JS_NewArrayBufferCopy(ctx, data, (size_t)n);
	free(data);
	fclose(f);
	return out;
}

/* writeFile(path, bytes): the bytes (a Uint8Array) written to a file, whether they were: into PATH.tmp beside it, then
 * renamed over it, so that a write that fails leaves the file as it was */
static JSValue js_write_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	size_t size;
	const uint8_t *data = JS_GetUint8Array(ctx, &size, argv[1]);
	if (!data)
		return JS_EXCEPTION;
	const char *path = JS_ToCString(ctx, argv[0]);
	if (!path)
		return JS_EXCEPTION;
	bool ok = false;
	const size_t n = strlen(path) + 5;
	char *tmp = (char *)malloc(n);
	if (tmp)
	{
		snprintf(tmp, n, "%s.tmp", path);
		FILE *f = fopen(tmp, "wb");
		if (f)
		{
			ok = fwrite(data, 1, size, f) == size;
			ok = !fflush(f) && ok;
			ok = !fclose(f) && ok;
			ok = ok && core::replace_file(tmp, path);
			if (!ok)
				remove(tmp);
		}
		free(tmp);
	}
	JS_FreeCString(ctx, path);
	return JS_NewBool(ctx, ok);
}

/* kept(): the text of what the editor keeps between sessions, or null */
static JSValue js_kept(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (h->keep_in_memory)
		return h->keep_text ? JS_NewString(ctx, h->keep_text) : JS_NULL;
	FILE *f = h->keep_path ? fopen(h->keep_path, "rb") : NULL;
	if (!f)
		return JS_NULL;
	JSValue out = JS_NULL;
	long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
	char *text = n >= 0 && !fseek(f, 0, SEEK_SET) ? (char *)malloc((size_t)n + 1) : NULL;
	if (text && fread(text, 1, (size_t)n, f) == (size_t)n)
		out = JS_NewStringLen(ctx, text, (size_t)n);
	free(text);
	fclose(f);
	return out;
}

/* keep(text): what the editor keeps between sessions written whole, its folder made where it is missing, over the
 * file only once all of it is written; whether it was */
static JSValue js_keep(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	editor_host_t *h = host_of(ctx);
	if (!h->keep_path && !h->keep_in_memory)
		return JS_FALSE;
	if (h->keep_read_only)
		return JS_TRUE;
	size_t size;
	const char *text = JS_ToCStringLen(ctx, &size, argv[0]);
	if (!text)
		return JS_EXCEPTION;
	if (h->keep_in_memory)
	{
		char *copy = (char *)malloc(size + 1);
		if (copy)
		{
			memcpy(copy, text, size + 1);
			free(h->keep_text);
			h->keep_text = copy;
		}
		JS_FreeCString(ctx, text);
		return JS_NewBool(ctx, copy != NULL);
	}
	const size_t n = strlen(h->keep_path);
	char *temp = (char *)malloc(n + 5);
	bool ok = false;
	if (temp)
	{
		memcpy(temp, h->keep_path, n + 1);
		char *slash = strrchr(temp, '/');
		if (slash && slash != temp)
		{
			*slash = 0;
#ifdef _WIN32
			_mkdir(temp);
#else
			mkdir(temp, 0755);
#endif
		}
		memcpy(temp + n, ".new", 5);
		memcpy(temp, h->keep_path, n);
		FILE *f = fopen(temp, "wb");
		if (f)
		{
			ok = fwrite(text, 1, size, f) == size;
			ok = !fclose(f) && ok;
			ok = ok && core::replace_file(temp, h->keep_path);
			if (!ok)
				remove(temp);
		}
		free(temp);
	}
	JS_FreeCString(ctx, text);
	return JS_NewBool(ctx, ok);
}

static const JSCFunctionListEntry KEEP_FUNCS[] = {
	JS_CFUNC_DEF("kept", 0, js_kept),
	JS_CFUNC_DEF("keep", 1, js_keep),
};

static const JSCFunctionListEntry HOST_FUNCS[] = {
	JS_CFUNC_DEF("load", 2, js_load),
	JS_CFUNC_DEF("midiSend", 1, js_midi_send),
	JS_CFUNC_DEF("now", 0, js_now),
	JS_CFUNC_DEF("log", 1, js_log),
	JS_CFUNC_DEF("glass", 2, js_glass),
	JS_CFUNC_DEF("video", 2, js_video),
	JS_CFUNC_DEF("machine", 1, js_machine),
	JS_CFUNC_DEF("board", 1, js_board),
	JS_CFUNC_DEF("region", 3, js_region),
	JS_CFUNC_DEF("number", 1, js_number),
	JS_CFUNC_DEF("resizeWindow", 2, js_resize_window),
	JS_CFUNC_DEF("browse", 1, js_browse),
	JS_CFUNC_DEF("readFile", 1, js_read_file),
	JS_CFUNC_DEF("writeFile", 2, js_write_file),
	JS_CFUNC_DEF("input", 7, js_input),
	JS_CFUNC_DEF("window", 1, js_window),
	JS_CFUNC_DEF("midiAt", 0, js_midi_at),
	JS_CFUNC_DEF("errors", 0, js_errors),
};

/* ---------------------------------------------------------------- the document */

static void dom_log(void *user, const char *text)
{
	editor_host_t *h = (editor_host_t *)user;
	/* an exception a handler of the document's threw (quickdom's report: its message, then its stack), or quickdom's
	 * own error */
	size_t word = 0;
	while (text[word] && (isalnum((unsigned char)text[word]) || text[word] == '_'))
		word++;
	if (strstr(text, "\n    at ") || (word >= 5 && !strncmp(text + word - 5, "Error", 5)))
		note_error(h, text);
	if (h->ops.log)
		h->ops.log(h->ops.user, text);
}

/* an <img>'s src: the bundle's file (the panels' artwork) */
static void dom_resource(void *user, const char *src)
{
	editor_host_t *h = (editor_host_t *)user;
	size_t size = 0;
	const unsigned char *data = find(h, src, &size);
	qdom_resource(h->dom, src, data, data ? size : 0);
}

/* ---------------------------------------------------------------- the host */

editor_host_t *editor_host_create(const editor_host_ops_t *ops, const char *options, const char *const *files)
{
	editor_host_t *h = (editor_host_t *)calloc(1, sizeof(*h));
	if (!h)
		return NULL;
	h->ops = *ops;
	h->files = files;
	h->started = JS_UNDEFINED;
	for (int i = 0; i < EDITOR_PORTS; i++)
	{
		h->from_machine[i].global = "__receive";
		h->from_machine[i].port = i;
		h->heard[i].global = "__heard";
		h->heard[i].port = i;
	}
	h->rt = JS_NewRuntime();
	h->ctx = h->rt ? JS_NewContext(h->rt) : NULL;
	if (!h->ctx)
	{
		editor_host_destroy(h);
		return NULL;
	}
	JS_SetContextOpaque(h->ctx, h);
	JS_SetModuleLoaderFunc(h->rt, NULL, load_module, h);
	JS_SetHostPromiseRejectionTracker(h->rt, rejection, h);
	/* the browser's document and window, the stylesheet as index.html links it, the window's size until one is
	 * shown */
	const qdom_options_t dom_options = { .log = dom_log, .resource = dom_resource, .user = h };
	h->dom = qdom_create(h->ctx, &dom_options);
	if (!h->dom)
	{
		editor_host_destroy(h);
		return NULL;
	}
	qdom_add_default_fonts(h->dom);
	size_t css_size = 0;
	const unsigned char *css = find(h, "editor.css", &css_size);
	if (css)
		qdom_add_stylesheet(h->dom, (const char *)css, css_size);
	qdom_set_viewport(h->dom, 1600, 1000, 1);
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue host = JS_NewObject(h->ctx);
	JS_SetPropertyFunctionList(h->ctx, host, HOST_FUNCS, sizeof(HOST_FUNCS) / sizeof(HOST_FUNCS[0]));
	for (int i = 0; i < 2; i++)
		if (!(i ? (void *)h->ops.window : (void *)h->ops.browse))
		{
			JSAtom name = JS_NewAtom(h->ctx, i ? "window" : "browse");
			JS_DeleteProperty(h->ctx, host, name, 0);
			JS_FreeAtom(h->ctx, name);
		}
	/* what scripts alone use, where scripting was asked for */
	if (!h->ops.scripting)
		for (const char *only : { "input", "midiAt", "window", "errors" })
		{
			JSAtom name = JS_NewAtom(h->ctx, only);
			JS_DeleteProperty(h->ctx, host, name, 0);
			JS_FreeAtom(h->ctx, name);
		}
	JSValue opts = JS_ParseJSON(h->ctx, options ? options : "{}", strlen(options ? options : "{}"), "options");
	JS_SetPropertyStr(h->ctx, host, "options", opts);
	JS_SetPropertyStr(h->ctx, global, "__host", host);
	JS_FreeValue(h->ctx, global);
	return h;
}

void editor_host_destroy(editor_host_t *h)
{
	if (!h)
		return;
	if (h->ctx)
	{
		for (int i = 0; i < h->rejected_count; i++)
		{
			JS_FreeValue(h->ctx, h->rejected[i]);
			JS_FreeValue(h->ctx, h->reasons[i]);
		}
		JS_FreeValue(h->ctx, h->started);
		qdom_destroy(h->dom);
		JS_FreeContext(h->ctx);
	}
	if (h->rt)
		JS_FreeRuntime(h->rt);
	free(h->result);
	free(h->disk);
	free(h->keep_path);
	free(h->keep_text);
	free(h->errors);
	free(h->script_error);
	free(h);
}

static void keep_funcs(editor_host_t *h)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue host = JS_GetPropertyStr(h->ctx, global, "__host");
	if ((h->keep_path || h->keep_in_memory) && JS_IsObject(host))
	{
		JS_SetPropertyFunctionList(h->ctx, host, KEEP_FUNCS, sizeof(KEEP_FUNCS) / sizeof(KEEP_FUNCS[0]));
		JS_SetPropertyStr(h->ctx, host, "keepsView", JS_NewBool(h->ctx, h->keep_in_memory));
	}
	JS_FreeValue(h->ctx, host);
	JS_FreeValue(h->ctx, global);
}

void editor_host_keep(editor_host_t *h, const char *path, bool write)
{
	free(h->keep_path);
	h->keep_path = NULL;
	h->keep_in_memory = false;
	h->keep_read_only = !write;
	if (path && (h->keep_path = (char *)malloc(strlen(path) + 1)))
		strcpy(h->keep_path, path);
	keep_funcs(h);
}

void editor_host_keep_text(editor_host_t *h, const char *text)
{
	free(h->keep_path);
	h->keep_path = NULL;
	free(h->keep_text);
	h->keep_text = text ? (char *)malloc(strlen(text) + 1) : NULL;
	if (h->keep_text)
		strcpy(h->keep_text, text);
	h->keep_in_memory = true;
	h->keep_read_only = false;
	keep_funcs(h);
}

const char *editor_host_kept_text(const editor_host_t *h)
{
	return h->keep_in_memory ? h->keep_text : NULL;
}

static void run_jobs(editor_host_t *h)
{
	JSContext *c;
	int r;
	while ((r = JS_ExecutePendingJob(h->rt, &c)) != 0)
		if (r < 0)
			log_exception(h);
	report_rejections(h);
}

/* the module started: settled, its result kept */
static void follow(editor_host_t *h)
{
	if (!h->running)
		return;
	const JSPromiseStateEnum state = JS_PromiseState(h->ctx, h->started);
	if (state == JS_PROMISE_PENDING)
		return;
	h->running = false;
	if (state == JS_PROMISE_REJECTED)
	{
		JSValue e = JS_PromiseResult(h->ctx, h->started);
		JSValue stack = JS_IsError(e) ? JS_GetPropertyStr(h->ctx, e, "stack") : JS_UNDEFINED;
		const char *text = JS_ToCString(h->ctx, e), *where = JS_IsUndefined(stack) ? "" : JS_ToCString(h->ctx, stack);
		const size_t n = strlen(text ? text : "") + strlen(where ? where : "") + 16;
		h->result = (char *)malloc(n);
		snprintf(h->result, n, "error: %s\n%s", text ? text : "", where ? where : "");
		JS_FreeCString(h->ctx, text);
		if (!JS_IsUndefined(stack))
			JS_FreeCString(h->ctx, where);
		JS_FreeValue(h->ctx, stack);
		JS_FreeValue(h->ctx, e);
		return;
	}
	/* a module's promise holds no value: what it leaves for the host is globalThis.__result */
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue value = JS_GetPropertyStr(h->ctx, global, "__result");
	JS_FreeValue(h->ctx, global);
	const char *text = JS_IsUndefined(value) ? NULL : JS_ToCString(h->ctx, value);
	const size_t n = strlen(text ? text : "") + 1;
	h->result = (char *)malloc(n);
	memcpy(h->result, text ? text : "", n);
	JS_FreeCString(h->ctx, text);
	JS_FreeValue(h->ctx, value);
}

bool editor_host_start(editor_host_t *h, const char *name, const char *source)
{
	JSValue v = JS_Eval(h->ctx, source, strlen(source), name, JS_EVAL_TYPE_MODULE);
	if (JS_IsException(v))
	{
		log_exception(h);
		return false;
	}
	h->started = v;
	h->running = true;
	run_jobs(h);
	follow(h);
	return true;
}

static void call_global(editor_host_t *h, const char *fn, JSValue arg)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, fn);
	if (JS_IsFunction(h->ctx, f))
	{
		JSValue r = JS_Call(h->ctx, f, global, 1, &arg);
		if (JS_IsException(r))
			log_exception(h);
		JS_FreeValue(h->ctx, r);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
	JS_FreeValue(h->ctx, arg);
}

static void deliver(editor_host_t *h, const parser_t *p, const uint8_t *msg, size_t n)
{
	if (!strcmp(p->global, "__receive") && msg[0] < 0xf8)
		h->midi_at = h->now;
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, p->global);
	if (JS_IsFunction(h->ctx, f))
	{
		JSValue args[2] = { JS_NewArrayBufferCopy(h->ctx, msg, n), JS_NewInt32(h->ctx, p->port) };
		JSValue r = JS_Call(h->ctx, f, global, p->port < 0 ? 1 : 2, args);
		if (JS_IsException(r))
			log_exception(h);
		JS_FreeValue(h->ctx, r);
		JS_FreeValue(h->ctx, args[0]);
		JS_FreeValue(h->ctx, args[1]);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
	run_jobs(h);
}

/* a status byte's message length, data bytes included; 0 for System Exclusive */
static size_t message_length(uint8_t status)
{
	if (status < 0xf0)
		return (status & 0xe0) == 0xc0 ? 2 : 3;
	switch (status)
	{
	case 0xf0: return 0;
	case 0xf1: case 0xf3: return 2;
	case 0xf2: return 3;
	default: return 1;
	}
}

static void parse(editor_host_t *h, parser_t *p, const uint8_t *bytes, size_t count)
{
	for (size_t i = 0; i < count; i++)
	{
		const uint8_t b = bytes[i];
		if (b >= 0xf8)
		{
			deliver(h, p, &b, 1);
			continue;
		}
		if (b & 0x80)
		{
			if (b == 0xf7 && p->msg_len && p->msg[0] == 0xf0)
			{
				if (p->msg_len < sizeof(p->msg))
					p->msg[p->msg_len++] = b;
				deliver(h, p, p->msg, p->msg_len);
				p->msg_len = 0;
				continue;
			}
			p->msg_len = 0;
			p->msg[p->msg_len++] = b;
			p->msg_want = message_length(b);
			p->running_status = b < 0xf0 ? b : 0;
		}
		else
		{
			if (!p->msg_len)
			{
				if (!p->running_status)
					continue;
				p->msg[p->msg_len++] = p->running_status;
				p->msg_want = message_length(p->running_status);
			}
			if (p->msg_len < sizeof(p->msg))
				p->msg[p->msg_len++] = b;
		}
		if (p->msg_want && p->msg_len == p->msg_want)
		{
			deliver(h, p, p->msg, p->msg_len);
			p->msg_len = 0;
		}
	}
}

void editor_host_receive(editor_host_t *h, int port, const uint8_t *bytes, size_t count)
{
	if (port >= 0 && port < EDITOR_PORTS)
		parse(h, &h->from_machine[port], bytes, count);
}

void editor_host_heard(editor_host_t *h, int port, const uint8_t *bytes, size_t count)
{
	if (port >= 0 && port < EDITOR_PORTS)
		parse(h, &h->heard[port], bytes, count);
}

static void input(editor_host_t *h, const char *kind, double x, double y, double a, double b, int mods, const char *text);

void editor_host_starts_at(editor_host_t *h, double ms)
{
	h->now = h->frame_at = h->midi_at = ms;
}

void editor_host_advance(editor_host_t *h, double ms)
{
	h->now = ms;
	const int queued = h->input_count;
	h->input_count = 0;
	for (int i = 0; i < queued; i++)
	{
		const struct editor_host::queued_input q = h->inputs[i];
		input(h, q.kind, q.x, q.y, q.a, q.b, q.mods, q.text);
	}
	call_global(h, "__tick", JS_NewFloat64(h->ctx, ms));
	qdom_advance(h->dom, ms);
	/* without a window, a frame every 16 ms of the editor's time, as a browser's */
	if (!h->windowed && ms - h->frame_at >= 16)
	{
		h->frame_at = ms;
		qdom_frame(h->dom, ms);
	}
	run_jobs(h);
	follow(h);
}

static void input(editor_host_t *h, const char *kind, double x, double y, double a, double b, int mods, const char *text)
{
	if (!strcmp(kind, "move"))
		qdom_input_pointer(h->dom, QDOM_POINTER_MOVE, x, y, 0, mods);
	else if (!strcmp(kind, "down") || !strcmp(kind, "up"))
		qdom_input_pointer(h->dom, kind[0] == 'd' ? QDOM_POINTER_DOWN : QDOM_POINTER_UP, x, y, (int)a, mods);
	else if (!strcmp(kind, "wheel"))
		qdom_input_wheel(h->dom, x, y, a, b, mods);
	else if (!strcmp(kind, "key") || !strcmp(kind, "keyup"))
		qdom_input_key(h->dom, kind[3] == 0, text ? text : "", NULL, a != 0, mods);
	else if (!strcmp(kind, "text") && text)
		qdom_input_text(h->dom, text, strlen(text));
	else if (!strcmp(kind, "leave"))
		qdom_input_leave(h->dom);
	else if (!strcmp(kind, "blur"))
		qdom_input_blur(h->dom);
}

void editor_host_input(editor_host_t *h, const char *kind, double x, double y, double a, double b, int mods, const char *text)
{
	input(h, kind, x, y, a, b, mods, text);
	run_jobs(h);
}

qdom_t *editor_host_dom(editor_host_t *h)
{
	return h->dom;
}

void editor_host_windowed(editor_host_t *h)
{
	h->windowed = true;
	/* (the script told that its document is drawn: what only a picture shows is made for it) */
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue host = JS_GetPropertyStr(h->ctx, global, "__host");
	if (JS_IsObject(host))
		JS_SetPropertyStr(h->ctx, host, "drawn", JS_TRUE);
	JS_FreeValue(h->ctx, host);
	JS_FreeValue(h->ctx, global);
}

char *editor_host_take(editor_host_t *h, const char *name)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue v = JS_GetPropertyStr(h->ctx, global, name);
	char *out = NULL;
	if (!JS_IsUndefined(v) && !JS_IsNull(v))
	{
		const char *s = JS_ToCString(h->ctx, v);
		if (s)
		{
			out = (char *)malloc(strlen(s) + 1);
			if (out)
				strcpy(out, s);
			JS_FreeCString(h->ctx, s);
		}
		JS_SetPropertyStr(h->ctx, global, name, JS_UNDEFINED);
	}
	JS_FreeValue(h->ctx, v);
	JS_FreeValue(h->ctx, global);
	return out;
}

void editor_host_browsed(editor_host_t *h, int id, const char *path)
{
	JSValue answer = JS_NewObject(h->ctx);
	JS_SetPropertyStr(h->ctx, answer, "id", JS_NewInt32(h->ctx, id));
	JS_SetPropertyStr(h->ctx, answer, "path", path ? JS_NewString(h->ctx, path) : JS_NULL);
	call_global(h, "__browsed", answer);
	run_jobs(h);
}

void editor_host_call(editor_host_t *h, const char *name)
{
	call_global(h, name, JS_UNDEFINED);
	run_jobs(h);
}

bool editor_host_done(const editor_host_t *h)
{
	return !h->running && h->result;
}

const char *editor_host_result(const editor_host_t *h)
{
	return h->result;
}

/* ---------------------------------------------------------------- a test's questions */

char *editor_host_ask(editor_host_t *h, const char *kind, const char *arg)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, "__control");
	if (!JS_IsFunction(h->ctx, f))
	{
		JS_FreeValue(h->ctx, f);
		static const char LOAD[] = "import './control.js';\n";
		JSValue v = JS_Eval(h->ctx, LOAD, strlen(LOAD), "js/control_load.js", JS_EVAL_TYPE_MODULE);
		if (JS_IsException(v))
			log_exception(h);
		JS_FreeValue(h->ctx, v);
		run_jobs(h);
		f = JS_GetPropertyStr(h->ctx, global, "__control");
	}
	char *out = NULL;
	if (JS_IsFunction(h->ctx, f))
	{
		JSValue args[2] = { JS_NewString(h->ctx, kind), arg ? JS_NewString(h->ctx, arg) : JS_UNDEFINED };
		JSValue r = JS_Call(h->ctx, f, global, 2, args);
		if (JS_IsException(r))
			log_exception(h);
		else
		{
			const char *s = JS_ToCString(h->ctx, r);
			if (s && (out = (char *)malloc(strlen(s) + 1)))
				strcpy(out, s);
			JS_FreeCString(h->ctx, s);
		}
		JS_FreeValue(h->ctx, r);
		JS_FreeValue(h->ctx, args[0]);
		JS_FreeValue(h->ctx, args[1]);
		run_jobs(h);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
	return out;
}

/* js/scripting.js, which answers a script's lines, loaded where it is not yet */
static void scripting(editor_host_t *h)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, "__eval");
	if (!JS_IsFunction(h->ctx, f))
	{
		static const char LOAD[] = "import './scripting.js';\n";
		JSValue v = JS_Eval(h->ctx, LOAD, strlen(LOAD), "js/scripting_load.js", JS_EVAL_TYPE_MODULE);
		if (JS_IsException(v))
			log_exception(h);
		JS_FreeValue(h->ctx, v);
		run_jobs(h);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
}

int editor_host_eval(editor_host_t *h, const char *line)
{
	scripting(h);
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, "__eval");
	int id = -1;
	if (JS_IsFunction(h->ctx, f))
	{
		JSValue args[1] = { JS_NewString(h->ctx, line) };
		JSValue r = JS_Call(h->ctx, f, global, 1, args);
		if (JS_IsException(r))
			log_exception(h);
		else
			JS_ToInt32(h->ctx, &id, r);
		JS_FreeValue(h->ctx, r);
		JS_FreeValue(h->ctx, args[0]);
		run_jobs(h);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
	return id;
}

char *editor_host_answer(editor_host_t *h, int id)
{
	JSValue global = JS_GetGlobalObject(h->ctx);
	JSValue f = JS_GetPropertyStr(h->ctx, global, "__answer");
	char *out = NULL;
	if (JS_IsFunction(h->ctx, f))
	{
		JSValue args[1] = { JS_NewInt32(h->ctx, id) };
		JSValue r = JS_Call(h->ctx, f, global, 1, args);
		if (JS_IsException(r))
			log_exception(h);
		else if (JS_IsString(r))
		{
			const char *s = JS_ToCString(h->ctx, r);
			if (s && (out = (char *)malloc(strlen(s) + 1)))
				strcpy(out, s);
			JS_FreeCString(h->ctx, s);
		}
		JS_FreeValue(h->ctx, r);
	}
	JS_FreeValue(h->ctx, f);
	JS_FreeValue(h->ctx, global);
	return out;
}

bool editor_host_idle(editor_host_t *h, double quiet, char *why, size_t why_size)
{
	char *busy = editor_host_ask(h, "busy", NULL);
	bool idle = false;
	if (!busy)
		snprintf(why, why_size, "the editor does not answer");
	else if (busy[0])
		snprintf(why, why_size, "%s", busy);
	else if (h->now - h->midi_at < quiet)
		snprintf(why, why_size, "MIDI went to or came from the machine within %.0f ms", quiet);
	else
		idle = true;
	free(busy);
	return idle;
}

char *editor_host_take_errors(editor_host_t *h)
{
	char *out = h->errors;
	h->errors = NULL;
	h->errors_len = 0;
	return out;
}
}
