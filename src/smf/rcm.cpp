/* Recomposer songs made Standard MIDI Files by rcm2smf in QuickJS-ng.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"
#include "smf/rcm.h"
#include "smf/sjis.h"
#include "smf/smf.h"

namespace scemu::smf
{

typedef struct { const char *name; const unsigned char *data; size_t size; } editor_file_t;
extern const editor_file_t rcm_bundle[];
extern const size_t rcm_bundle_count;

#define MEMORY (256u << 20)

static const char GLUE[] =
	"import { rcm2smf } from 'rcm_converter.js';\n"
	"const reader = async (name, raw) => {\n"
	"\tconst got = __control(name, raw);\n"
	"\tif (!got) throw new Error('not found');\n"
	"\treturn new Uint8Array(got);\n"
	"};\n"
	"rcm2smf(new Uint8Array(__song), reader, { infinityLoopCount: __loops })\n"
	"\t.then((smf) => { globalThis.__smf = smf; }, (e) => { globalThis.__why = String(e && e.message || e); });\n";

typedef struct job
{
	const char *dir;
} job_t;

bool rcm_is_song(const char *path)
{
	const char *slash = strrchr(path, '/');
	const char *dot = strrchr(slash ? slash : path, '.');
	if (!dot)
		return false;
	static const char *const EXTS[] = { ".rcp", ".r36", ".g36", ".mcp" };
	for (size_t n = 0; n < sizeof(EXTS) / sizeof(EXTS[0]); n++)
	{
		size_t i = 0;
		while (dot[i] && tolower((unsigned char)dot[i]) == EXTS[n][i])
			i++;
		if (!dot[i] && !EXTS[n][i])
			return true;
	}
	return false;
}

static const editor_file_t *bundled(const char *name)
{
	for (size_t n = 0; n < rcm_bundle_count; n++)
		if (!strcmp(rcm_bundle[n].name, name))
			return &rcm_bundle[n];
	return NULL;
}

static JSModuleDef *load_module(JSContext *ctx, const char *name, void *opaque)
{
	const editor_file_t *f = bundled(name);
	if (!f)
	{
		JS_ThrowReferenceError(ctx, "no module %s", name);
		return NULL;
	}
	JSValue fn = JS_Eval(ctx, (const char *)f->data, f->size, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	if (JS_IsException(fn))
		return NULL;
	JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(fn);
	JS_FreeValue(ctx, fn);
	return m;
}

static bool same_name(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return false;
	return !*a && !*b;
}

/* a control file the song names, found in its folder by name in any case: its bytes, or NULL */
static uint8_t *find_control(const char *dir, const char *name, size_t *size)
{
	DIR *d = opendir(dir[0] ? dir : ".");
	if (!d)
		return NULL;
	char path[2048] = "";
	for (struct dirent *e; (e = readdir(d));)
		if (same_name(e->d_name, name))
		{
			snprintf(path, sizeof(path), "%s%s", dir, e->d_name);
			break;
		}
	closedir(d);
	return path[0] ? smf_read_file(path, size) : NULL;
}

/* __control(name, raw): the control file's bytes as an ArrayBuffer, or null; `raw` the name's own bytes where they
 * are not all ASCII */
static JSValue js_control(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	const job_t *job = (const job_t *)JS_GetContextOpaque(ctx);
	char name[512] = "";
	size_t raw_size = 0;
	const uint8_t *raw = argc > 1 && !JS_IsUndefined(argv[1]) ? JS_GetUint8Array(ctx, &raw_size, argv[1]) : NULL;
	if (raw)
		sjis_decode(raw, raw_size, name, sizeof(name));
	else
	{
		JS_FreeValue(ctx, JS_GetException(ctx));
		const char *s = JS_ToCString(ctx, argv[0]);
		if (!s)
			return JS_EXCEPTION;
		snprintf(name, sizeof(name), "%s", s);
		JS_FreeCString(ctx, s);
	}
	size_t length = strlen(name);
	while (length && name[length - 1] == ' ')
		name[--length] = 0;
	/* a DOS path's drive and folders are the song's machine's; only the name is looked for */
	const char *base = name;
	for (const char *p = name; *p; p++)
		if (*p == '\\' || *p == '/' || *p == ':')
			base = p + 1;
	size_t size;
	uint8_t *data = base[0] ? find_control(job->dir, base, &size) : NULL;
	if (!data)
		return JS_NULL;
	JSValue v = JS_NewArrayBufferCopy(ctx, data, size);
	free(data);
	return v;
}

static JSValue js_quiet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
	return JS_UNDEFINED;
}

static void set_why(JSContext *ctx, JSValue e, char *why, size_t why_size)
{
	const char *text = JS_ToCString(ctx, e);
	snprintf(why, why_size, "%s", text ? text : "the converter failed");
	JS_FreeCString(ctx, text);
}

uint8_t *rcm_convert(const char *path, int loops, size_t *size, char *why, size_t why_size)
{
	*size = 0;
	why[0] = 0;
	size_t song_size;
	uint8_t *song = smf_read_file(path, &song_size);
	if (!song)
	{
		snprintf(why, why_size, "cannot be read");
		return NULL;
	}
	char dir[1024] = "";
	const char *slash = strrchr(path, '/');
	if (slash)
		snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path + 1), path);
	job_t job = { dir };

	uint8_t *out = NULL;
	JSRuntime *rt = JS_NewRuntime();
	JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
	if (!ctx)
	{
		snprintf(why, why_size, "no memory for the converter");
		goto done;
	}
	JS_SetMemoryLimit(rt, MEMORY);
	JS_SetContextOpaque(ctx, &job);
	JS_SetModuleLoaderFunc(rt, NULL, load_module, NULL);

	{
	JSValue global = JS_GetGlobalObject(ctx);
	JSValue console = JS_GetPropertyStr(ctx, global, "console");
	if (!JS_IsObject(console))
	{
		JS_FreeValue(ctx, console);
		console = JS_NewObject(ctx);
		JS_SetPropertyStr(ctx, global, "console", JS_DupValue(ctx, console));
	}
	JS_SetPropertyStr(ctx, console, "assert", JS_NewCFunction(ctx, js_quiet, "assert", 0));
	JS_SetPropertyStr(ctx, console, "warn", JS_NewCFunction(ctx, js_quiet, "warn", 0));
	JS_FreeValue(ctx, console);
	JS_SetPropertyStr(ctx, global, "__control", JS_NewCFunction(ctx, js_control, "__control", 2));
	JS_SetPropertyStr(ctx, global, "__song", JS_NewArrayBufferCopy(ctx, song, song_size));
	JS_SetPropertyStr(ctx, global, "__loops", JS_NewInt32(ctx, loops < 1 ? 1 : loops > 255 ? 255 : loops));

	JSValue v = JS_Eval(ctx, GLUE, sizeof(GLUE) - 1, "rcm.js", JS_EVAL_TYPE_MODULE);
	if (JS_IsException(v))
	{
		JSValue e = JS_GetException(ctx);
		set_why(ctx, e, why, why_size);
		JS_FreeValue(ctx, e);
	}
	JSContext *c;
	while (JS_ExecutePendingJob(rt, &c) > 0)
		;
	if (!why[0] && JS_PromiseState(ctx, v) == JS_PROMISE_REJECTED)
	{
		JSValue e = JS_PromiseResult(ctx, v);
		set_why(ctx, e, why, why_size);
		JS_FreeValue(ctx, e);
	}
	JS_FreeValue(ctx, v);
	JSValue smf = JS_GetPropertyStr(ctx, global, "__smf");
	size_t length;
	const uint8_t *bytes = JS_IsUndefined(smf) ? NULL : JS_GetUint8Array(ctx, &length, smf);
	if (bytes && length && (out = (uint8_t *)malloc(length)))
	{
		memcpy(out, bytes, length);
		*size = length;
	}
	else if (!why[0])
	{
		JS_FreeValue(ctx, JS_GetException(ctx));
		JSValue reason = JS_GetPropertyStr(ctx, global, "__why");
		if (JS_IsUndefined(reason))
			snprintf(why, why_size, "the converter gave no song");
		else
			set_why(ctx, reason, why, why_size);
		JS_FreeValue(ctx, reason);
	}
	JS_FreeValue(ctx, smf);
	JS_FreeValue(ctx, global);
	}
done:
	if (ctx)
		JS_FreeContext(ctx);
	if (rt)
		JS_FreeRuntime(rt);
	free(song);
	return out;
}
}
