/* scemu as a VST2 instrument: a CLAP host in the plugin's own file.
 *
 * The CLAP plugin (scemu_clap.c) is linked into the same binary unchanged, and this file calls its clap_entry the way
 * a host does: it opens the entry with its own path, takes the factory, makes the one model's plugin with a clap_host_t
 * of its own and drives that plugin from the VST2 dispatcher.  Everything an instance is -- the unit, the boot cache,
 * the state, the window -- is the CLAP plugin's; this file maps VST2's calls and events onto CLAP's and keeps a little
 * of its own state (the event list, the parameter cache, the chunk).  One binary is every model: the machine is a
 * parameter, and a change builds the new machine's CLAP plugin on the side and swaps it in at the start of a block, so
 * the host's events are not lost.  MIDI IN A is the only input port.  It is C++ only because the SDK's headers are; it is written
 * as C: no classes, no new, no exceptions.
 *
 * Threads: every call of the CLAP plugin that belongs to the main thread is made with the instance's mutex held,
 * because a VST2 host may call effGetChunk from a thread other than the editor's.  The audio thread
 * (processReplacing, effProcessEvents, setParameter) never takes it; the idle calls try it and skip when it is busy.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#define VST_FORCE_DEPRECATED 0
#include "aeffectx.h"
#include <clap/clap.h>
#include "scemu.h"

extern "C" void window_default_size(scemu_model_t model, double scale, uint32_t *width, uint32_t *height);

#define UNIQUE_ID CCONST('S', 'c', 'e', 'm')
#define OUTPUT_PAIRS 2
#define MACHINE_ID 0x7fff0001u     /* the machine parameter's id: this file's, not the CLAP plugin's */
#define MODEL_MAX 8

static const struct
{
	const char *id;
	scemu_model_t model;
} models[] = {
	{ "net.superctr.scemu.sc88pro", SCEMU_MODEL_SC88PRO },
	{ "net.superctr.scemu.sc88", SCEMU_MODEL_SC88 },
	{ "net.superctr.scemu.sc88vl", SCEMU_MODEL_SC88VL },
	{ "net.superctr.scemu.sc8850", SCEMU_MODEL_SC8850 },
	{ "net.superctr.scemu.sc8820", SCEMU_MODEL_SC8820 },
	{ "net.superctr.scemu.sc55mk2", SCEMU_MODEL_SC55MK2 },
	{ "net.superctr.scemu.sc55", SCEMU_MODEL_SC55 },
};
#define MODEL_COUNT ((int)(sizeof models / sizeof models[0]))

extern "C" unsigned scemu_clap_models_available(void);

#define NUM_OUTPUTS (OUTPUT_PAIRS * 2)
#define MAX_PARAMS 16
#define MAX_TIMERS 8
#define MAX_EVENTS 8192            /* host events held for the next process call */
#define EVENT_ARENA (1u << 20)     /* and the bytes of their sysex */
#define OUT_EVENTS 2048            /* what the machine sends within one process call */
#define OUT_ARENA (1u << 18)
#define OUT_PARAMS 64
#define CLAP_EVENTS (MAX_EVENTS + MAX_PARAMS)
#define STR_MAX 31                 /* the longest string handed out, the terminator beside it */

typedef struct in_event
{
	int32_t time;
	uint8_t sysex;
	uint8_t data[3];
	uint32_t offset, length;
} in_event_t;

typedef struct out_event
{
	uint32_t time;
	uint8_t sysex;
	uint8_t data[3];
	uint32_t offset, length;
} out_event_t;

typedef struct out_param
{
	uint8_t kind;                  /* 0 value, 1 gesture begin, 2 gesture end */
	uint32_t id;
	double value;
} out_param_t;

typedef union clap_ev
{
	clap_event_header_t header;
	clap_event_midi_t midi;
	clap_event_midi_sysex_t sysex;
	clap_event_param_value_t param;
} clap_ev_t;

typedef union vst_out_ev
{
	VstMidiEvent midi;
	VstMidiSysexEvent sysex;
} vst_out_ev_t;

typedef struct param_slot
{
	clap_param_info_t info;
	double plain;                  /* the value last set or read, atomically */
	int pending;                   /* set by setParameter, taken by the next process or flush */
} param_slot_t;

typedef struct timer_slot
{
	bool used;
	clap_id id;
	uint32_t period_ms;
	int64_t last_ns;
} timer_slot_t;

typedef struct chunk_buffer
{
	uint8_t *bytes;
	size_t size, capacity;
	bool failed;
} chunk_buffer_t;

typedef struct chunk_source
{
	const uint8_t *bytes;
	size_t size, at;
} chunk_source_t;

typedef struct fx
{
	AEffect eff;                   /* first: a pointer to the AEffect is a pointer to the instance */
	audioMasterCallback master;
	const clap_plugin_t *plugin;   /* the machine now playing: swapped by the audio thread, read through cur() */
	const clap_plugin_t *pending;  /* a machine ready, for the audio thread to swap in (atomic) */
	const clap_plugin_t *retired;  /* the one it swapped out, for the main thread to close (atomic) */
	const clap_plugin_factory_t *factory;
	const clap_plugin_descriptor_t *desc;
	const clap_plugin_descriptor_t *descs[MODEL_COUNT];
	int choices[MODEL_MAX];        /* the machines the parameter lists: indexes into models */
	int choice_count;
	int choice;                    /* the one playing or being built */
	int machine_req;               /* the machine parameter was set (atomic) */
	int clap_params;               /* the parameters that are the CLAP plugin's; the machine's is the one after */
	bool reopen_editor;
	void *editor_parent;
	clap_host_t host;
	pthread_mutex_t lock;

	const clap_plugin_params_t *params_ext;
	const clap_plugin_state_t *state_ext;
	const clap_plugin_render_t *render_ext;
	const clap_plugin_gui_t *gui_ext;
	const clap_plugin_timer_support_t *timer_ext;

	double rate;
	int block;
	double act_rate;
	int act_block;
	bool activated;
	int run;                       /* activated and started, for the audio thread (atomic) */
	bool editor;
	bool bypass;
	bool offline;
	int precision;
	int callback_flag;             /* request_callback, atomic */
	int flush_flag;                /* request_flush, atomic */
	int64_t steady;

	int param_count;
	param_slot_t params[MAX_PARAMS];
	timer_slot_t timers[MAX_TIMERS];
	clap_id timer_next;

	in_event_t *events;
	int event_count;
	uint8_t *event_arena;
	uint32_t event_arena_used;
	uint32_t *order;
	uint64_t dropped, dropped_told;

	clap_ev_t *clap_events;
	uint32_t clap_event_count;
	clap_input_events_t in_list;
	clap_output_events_t out_list;
	uint32_t chunk_base;

	out_event_t *out_events;
	uint32_t out_count;
	uint8_t *out_arena;
	uint32_t out_arena_used;
	out_param_t out_params[OUT_PARAMS];
	uint32_t out_param_count;
	uint64_t out_dropped;
	vst_out_ev_t *vst_out;
	VstEvents *vst_events;

	float *scratch;                /* 6 channels of one block: the double path, the SC-8820's silent pair */
	int scratch_block;

	chunk_buffer_t chunk;
	ERect rect;
} fx_t;

enum { MODE_REPLACE, MODE_ACCUMULATE, MODE_DOUBLE };

/* ---------------------------------------------------------------- small things */

static int load_int(const int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void store_int(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static int take_int(int *p) { return __atomic_exchange_n(p, 0, __ATOMIC_ACQ_REL); }

static double load_double(const double *p)
{
	double v;

	__atomic_load(p, &v, __ATOMIC_RELAXED);
	return v;
}

static void store_double(double *p, double v) { __atomic_store(p, &v, __ATOMIC_RELAXED); }

static int64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void copy_string(void *to, const char *from, size_t limit)
{
	char *d = (char *)to;
	size_t n = strlen(from);

	if (n > limit)
		n = limit;
	memcpy(d, from, n);
	d[n] = 0;
}

static const clap_plugin_t *cur(const fx_t *fx) { return (const clap_plugin_t *)__atomic_load_n(&fx->plugin, __ATOMIC_ACQUIRE); }

static fx_t *fx_of(AEffect *e) { return (fx_t *)e; }
static fx_t *fx_of_host(const clap_host_t *h) { return (fx_t *)h->host_data; }

static void log_line(fx_t *fx, const char *msg)
{
	const char *name = fx->desc ? fx->desc->name : "VST2";
	const size_t n = strlen(name);

	if (!strncmp(msg, name, n) && msg[n] == ':')
		fprintf(stderr, "%s\n", msg);
	else
		fprintf(stderr, "%s: %s\n", name, msg);
}

/* ---------------------------------------------------------------- the CLAP host this file gives the plugin */

static void host_log(const clap_host_t *h, clap_log_severity severity, const char *msg)
{
	(void)severity;
	log_line(fx_of_host(h), msg);
}

static const clap_host_log_t host_log_ext = { host_log };

static void sync_params_from_plugin(fx_t *fx)
{
	for (int n = 0; n < fx->clap_params; n++)
	{
		double v;

		if (fx->params_ext->get_value(cur(fx), fx->params[n].info.id, &v))
			store_double(&fx->params[n].plain, v);
		store_int(&fx->params[n].pending, 0);
	}
}

static void host_params_rescan(const clap_host_t *h, clap_param_rescan_flags flags)
{
	fx_t *fx = fx_of_host(h);

	(void)flags;
	if (!fx->params_ext)
		return;
	sync_params_from_plugin(fx);
	fx->master(&fx->eff, audioMasterUpdateDisplay, 0, 0, NULL, 0);
}

static void host_params_clear(const clap_host_t *h, clap_id id, clap_param_clear_flags flags)
{
	(void)h; (void)id; (void)flags;
}

static void host_params_request_flush(const clap_host_t *h) { store_int(&fx_of_host(h)->flush_flag, 1); }

static const clap_host_params_t host_params_ext = { host_params_rescan, host_params_clear, host_params_request_flush };

static void host_gui_resize_hints_changed(const clap_host_t *h) { (void)h; }
static bool host_gui_request_resize(const clap_host_t *h, uint32_t w, uint32_t hh) { (void)h; (void)w; (void)hh; return false; }
static bool host_gui_request_show(const clap_host_t *h) { (void)h; return false; }
static bool host_gui_request_hide(const clap_host_t *h) { (void)h; return false; }
static void host_gui_closed(const clap_host_t *h, bool was_destroyed) { (void)h; (void)was_destroyed; }

static const clap_host_gui_t host_gui_ext = { host_gui_resize_hints_changed, host_gui_request_resize,
                                              host_gui_request_show, host_gui_request_hide, host_gui_closed };

static bool host_timer_register(const clap_host_t *h, uint32_t period_ms, clap_id *id)
{
	fx_t *fx = fx_of_host(h);

	for (int n = 0; n < MAX_TIMERS; n++)
		if (!fx->timers[n].used)
		{
			fx->timers[n].used = true;
			fx->timers[n].id = ++fx->timer_next;
			fx->timers[n].period_ms = period_ms;
			fx->timers[n].last_ns = now_ns();
			*id = fx->timers[n].id;
			return true;
		}
	return false;
}

static bool host_timer_unregister(const clap_host_t *h, clap_id id)
{
	fx_t *fx = fx_of_host(h);

	for (int n = 0; n < MAX_TIMERS; n++)
		if (fx->timers[n].used && fx->timers[n].id == id)
		{
			fx->timers[n].used = false;
			return true;
		}
	return false;
}

static const clap_host_timer_support_t host_timer_ext = { host_timer_register, host_timer_unregister };

static const void *host_get_extension(const clap_host_t *h, const char *id)
{
	(void)h;
	if (!strcmp(id, CLAP_EXT_LOG))
		return &host_log_ext;
	if (!strcmp(id, CLAP_EXT_PARAMS))
		return &host_params_ext;
	if (!strcmp(id, CLAP_EXT_GUI))
		return &host_gui_ext;
	if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT))
		return &host_timer_ext;
	return NULL;
}

static void host_request_restart(const clap_host_t *h) { log_line(fx_of_host(h), "the plugin asked for a restart; none is made"); }
static void host_request_process(const clap_host_t *h) { (void)h; }
static void host_request_callback(const clap_host_t *h) { store_int(&fx_of_host(h)->callback_flag, 1); }

/* ---------------------------------------------------------------- the entry, once per process */

static pthread_mutex_t entry_lock = PTHREAD_MUTEX_INITIALIZER;
static int entry_users;

static void own_path(char *out, size_t size);

static const clap_plugin_factory_t *entry_open(void)
{
	const clap_plugin_factory_t *f = NULL;

	pthread_mutex_lock(&entry_lock);
	if (entry_users == 0)
	{
		char path[1024];

		own_path(path, sizeof path);
		if (!clap_entry.init(path))
		{
			pthread_mutex_unlock(&entry_lock);
			return NULL;
		}
	}
	entry_users++;
	f = (const clap_plugin_factory_t *)clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID);
	if (!f)
	{
		if (--entry_users == 0)
			clap_entry.deinit();
	}
	pthread_mutex_unlock(&entry_lock);
	return f;
}

static void entry_close(void)
{
	pthread_mutex_lock(&entry_lock);
	if (--entry_users == 0)
		clap_entry.deinit();
	pthread_mutex_unlock(&entry_lock);
}

static void own_path(char *out, size_t size)
{
	out[0] = 0;
#ifdef _WIN32
	HMODULE module = NULL;
	wchar_t wide[1024];

	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                       (LPCWSTR)&own_path, &module) &&
	    GetModuleFileNameW(module, wide, 1024))
		WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)size, NULL, NULL);
#else
	Dl_info info;

	if (dladdr((void *)&own_path, &info) && info.dli_fname)
		snprintf(out, size, "%s", info.dli_fname);
#endif
}

/* ---------------------------------------------------------------- parameters */

static double plain_of(const fx_t *fx, int index, float v)
{
	const clap_param_info_t *i = &fx->params[index].info;
	double plain = i->min_value + (double)v * (i->max_value - i->min_value);

	if (i->flags & CLAP_PARAM_IS_STEPPED)
		plain = (double)(long)(plain + (plain < 0 ? -0.5 : 0.5));
	if (plain < i->min_value)
		plain = i->min_value;
	if (plain > i->max_value)
		plain = i->max_value;
	return plain;
}

static float norm_of(const fx_t *fx, int index, double plain)
{
	const clap_param_info_t *i = &fx->params[index].info;
	const double span = i->max_value - i->min_value;

	return span > 0 ? (float)((plain - i->min_value) / span) : 0.0f;
}

static int param_index(const fx_t *fx, clap_id id)
{
	for (int n = 0; n < fx->param_count; n++)
		if (fx->params[n].info.id == id)
			return n;
	return -1;
}

static void vst_set_parameter(AEffect *e, VstInt32 index, float v)
{
	fx_t *fx = fx_of(e);

	if (index < 0 || index >= fx->param_count)
		return;
	if (v < 0)
		v = 0;
	if (v > 1)
		v = 1;
	store_double(&fx->params[index].plain, plain_of(fx, index, v));
	if (index == fx->clap_params)
		store_int(&fx->machine_req, 1);
	else
		store_int(&fx->params[index].pending, 1);
}

static float vst_get_parameter(AEffect *e, VstInt32 index)
{
	fx_t *fx = fx_of(e);

	if (index < 0 || index >= fx->param_count)
		return 0;
	return norm_of(fx, index, load_double(&fx->params[index].plain));
}

static bool any_pending(const fx_t *fx)
{
	for (int n = 0; n < fx->param_count; n++)
		if (load_int(&fx->params[n].pending))
			return true;
	return false;
}

/* the parameter values waiting for the plugin, as events at time zero ahead of the others */
static void add_pending_params(fx_t *fx)
{
	for (int n = 0; n < fx->param_count; n++)
		if (take_int(&fx->params[n].pending) && fx->clap_event_count < CLAP_EVENTS)
		{
			clap_event_param_value_t *p = &fx->clap_events[fx->clap_event_count++].param;

			memset(p, 0, sizeof *p);
			p->header.size = sizeof *p;
			p->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			p->header.type = CLAP_EVENT_PARAM_VALUE;
			p->param_id = fx->params[n].info.id;
			p->note_id = -1;
			p->port_index = -1;
			p->channel = -1;
			p->key = -1;
			p->value = load_double(&fx->params[n].plain);
		}
}

/* what the plugin sent out as parameter events: the window's knob, to the host */
static void send_out_params(fx_t *fx)
{
	for (uint32_t k = 0; k < fx->out_param_count; k++)
	{
		const out_param_t *o = &fx->out_params[k];
		const int index = param_index(fx, o->id);

		if (index < 0)
			continue;
		if (o->kind == 1)
			fx->master(&fx->eff, audioMasterBeginEdit, index, 0, NULL, 0);
		else if (o->kind == 2)
			fx->master(&fx->eff, audioMasterEndEdit, index, 0, NULL, 0);
		else
		{
			store_double(&fx->params[index].plain, o->value);
			fx->master(&fx->eff, audioMasterAutomate, index, 0, NULL, norm_of(fx, index, o->value));
		}
	}
	fx->out_param_count = 0;
}

/* ---------------------------------------------------------------- the lists given to the plugin */

static uint32_t in_list_size(const clap_input_events_t *l)
{
	return ((fx_t *)l->ctx)->clap_event_count;
}

static const clap_event_header_t *in_list_get(const clap_input_events_t *l, uint32_t index)
{
	fx_t *fx = (fx_t *)l->ctx;

	return index < fx->clap_event_count ? &fx->clap_events[index].header : NULL;
}

static bool out_list_push(const clap_output_events_t *l, const clap_event_header_t *h)
{
	fx_t *fx = (fx_t *)l->ctx;

	if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
		return true;
	switch (h->type)
	{
	case CLAP_EVENT_MIDI:
	case CLAP_EVENT_MIDI_SYSEX:
	{
		const bool sysex = h->type == CLAP_EVENT_MIDI_SYSEX;
		const uint16_t port = sysex ? ((const clap_event_midi_sysex_t *)h)->port_index : ((const clap_event_midi_t *)h)->port_index;
		out_event_t *o;

		if (port != 0)
			return true;
		if (fx->out_count >= OUT_EVENTS)
		{
			fx->out_dropped++;
			return true;
		}
		o = &fx->out_events[fx->out_count];
		memset(o, 0, sizeof *o);
		o->time = h->time + fx->chunk_base;
		o->sysex = sysex;
		if (sysex)
		{
			const clap_event_midi_sysex_t *s = (const clap_event_midi_sysex_t *)h;

			if (!s->buffer || !s->size || fx->out_arena_used + s->size > OUT_ARENA)
			{
				fx->out_dropped++;
				return true;
			}
			memcpy(fx->out_arena + fx->out_arena_used, s->buffer, s->size);
			o->offset = fx->out_arena_used;
			o->length = s->size;
			fx->out_arena_used += s->size;
		}
		else
			memcpy(o->data, ((const clap_event_midi_t *)h)->data, 3);
		fx->out_count++;
		return true;
	}
	case CLAP_EVENT_PARAM_VALUE:
	case CLAP_EVENT_PARAM_GESTURE_BEGIN:
	case CLAP_EVENT_PARAM_GESTURE_END:
		if (fx->out_param_count < OUT_PARAMS)
		{
			out_param_t *o = &fx->out_params[fx->out_param_count++];

			if (h->type == CLAP_EVENT_PARAM_VALUE)
			{
				o->kind = 0;
				o->id = ((const clap_event_param_value_t *)h)->param_id;
				o->value = ((const clap_event_param_value_t *)h)->value;
			}
			else
			{
				o->kind = h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN ? 1 : 2;
				o->id = ((const clap_event_param_gesture_t *)h)->param_id;
				o->value = 0;
			}
		}
		return true;
	default:
		return true;
	}
}

/* ---------------------------------------------------------------- events in */

static void take_events(fx_t *fx, const VstEvents *list)
{
	VstEvent *const *items = list->events;

	for (VstInt32 n = 0; n < list->numEvents; n++)
	{
		const VstEvent *e = items[n];
		in_event_t *o;

		if (!e)
			continue;
		if (e->type != kVstMidiType && e->type != kVstSysExType)
			continue;
		if (fx->event_count >= MAX_EVENTS)
		{
			fx->dropped++;
			continue;
		}
		o = &fx->events[fx->event_count];
		memset(o, 0, sizeof *o);
		o->time = e->deltaFrames;
		if (e->type == kVstMidiType)
		{
			const VstMidiEvent *m = (const VstMidiEvent *)e;

			o->data[0] = (uint8_t)m->midiData[0];
			o->data[1] = (uint8_t)m->midiData[1];
			o->data[2] = (uint8_t)m->midiData[2];
		}
		else
		{
			const VstMidiSysexEvent *s = (const VstMidiSysexEvent *)e;

			if (!s->sysexDump || s->dumpBytes <= 0 || fx->event_arena_used + (uint32_t)s->dumpBytes > EVENT_ARENA)
			{
				fx->dropped++;
				continue;
			}
			memcpy(fx->event_arena + fx->event_arena_used, s->sysexDump, (size_t)s->dumpBytes);
			o->sysex = 1;
			o->offset = fx->event_arena_used;
			o->length = (uint32_t)s->dumpBytes;
			fx->event_arena_used += (uint32_t)s->dumpBytes;
		}
		fx->event_count++;
	}
}

/* the held events by time, stably, with their times clamped into the block */
static void order_events(fx_t *fx, int frames)
{
	for (int n = 0; n < fx->event_count; n++)
	{
		int32_t t = fx->events[n].time;

		if (frames > 0 && t >= frames)
			t = frames - 1;
		if (t < 0 || frames <= 0)
			t = 0;
		fx->events[n].time = t;
	}
	for (int n = 0; n < fx->event_count; n++)
	{
		int k = n;

		while (k > 0 && fx->events[fx->order[k - 1]].time > fx->events[n].time)
		{
			fx->order[k] = fx->order[k - 1];
			k--;
		}
		fx->order[k] = (uint32_t)n;
	}
}

static void add_midi_event(fx_t *fx, const in_event_t *e, uint32_t time)
{
	clap_ev_t *c = &fx->clap_events[fx->clap_event_count++];

	memset(c, 0, sizeof *c);
	c->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	c->header.time = time;
	if (e->sysex)
	{
		c->sysex.header.size = sizeof c->sysex;
		c->sysex.header.type = CLAP_EVENT_MIDI_SYSEX;
		c->sysex.port_index = 0;
		c->sysex.buffer = fx->event_arena + e->offset;
		c->sysex.size = e->length;
	}
	else
	{
		c->midi.header.size = sizeof c->midi;
		c->midi.header.type = CLAP_EVENT_MIDI;
		c->midi.port_index = 0;
		memcpy(c->midi.data, e->data, 3);
	}
}

/* ---------------------------------------------------------------- audio */

static void clear_outputs(fx_t *fx, float **fouts, double **douts, int mode, int frames)
{
	if (mode == MODE_ACCUMULATE)
		return;
	for (int ch = 0; ch < NUM_OUTPUTS; ch++)
	{
		if (mode == MODE_DOUBLE)
			memset(douts[ch], 0, (size_t)frames * sizeof(double));
		else
			memset(fouts[ch], 0, (size_t)frames * sizeof(float));
	}
	(void)fx;
}

static void deliver_out_events(fx_t *fx)
{
	uint32_t n = 0;

	if (fx->out_dropped)
	{
		char msg[96];

		snprintf(msg, sizeof msg, "%llu MIDI out events were dropped", (unsigned long long)fx->out_dropped);
		log_line(fx, msg);
		fx->out_dropped = 0;
	}
	if (fx->out_count)
	{
		VstEvent **items = fx->vst_events->events;

		for (uint32_t k = 0; k < fx->out_count; k++)
		{
			const out_event_t *o = &fx->out_events[k];
			vst_out_ev_t *v = &fx->vst_out[k];

			memset(v, 0, sizeof *v);
			if (o->sysex)
			{
				v->sysex.type = kVstSysExType;
				v->sysex.byteSize = sizeof v->sysex;
				v->sysex.deltaFrames = (VstInt32)o->time;
				v->sysex.dumpBytes = (VstInt32)o->length;
				v->sysex.sysexDump = (char *)(fx->out_arena + o->offset);
			}
			else
			{
				v->midi.type = kVstMidiType;
				v->midi.byteSize = sizeof v->midi;
				v->midi.deltaFrames = (VstInt32)o->time;
				v->midi.midiData[0] = (char)o->data[0];
				v->midi.midiData[1] = (char)o->data[1];
				v->midi.midiData[2] = (char)o->data[2];
			}
			items[n++] = (VstEvent *)v;
		}
		fx->vst_events->numEvents = (VstInt32)n;
		fx->vst_events->reserved = 0;
		fx->master(&fx->eff, audioMasterProcessEvents, 0, 0, fx->vst_events, 0);
	}
	fx->out_count = 0;
	fx->out_arena_used = 0;
	send_out_params(fx);
}

/* one process call of the host: its events cut into blocks of the plugin's size, each block run through the plugin */
static void render(fx_t *fx, float **fouts, double **douts, int mode, int frames)
{
	int done = 0, cursor = 0;
	bool first = true;

	if (!load_int(&fx->run))
	{
		clear_outputs(fx, fouts, douts, mode, frames);
		fx->event_count = 0;
		fx->event_arena_used = 0;
		return;
	}
	if (fx->render_ext)
	{
		const bool off = fx->master(&fx->eff, audioMasterGetCurrentProcessLevel, 0, 0, NULL, 0) == kVstProcessLevelOffline;

		if (off != fx->offline)
		{
			fx->offline = off;
			fx->render_ext->set(cur(fx), off ? CLAP_RENDER_OFFLINE : CLAP_RENDER_REALTIME);
		}
	}
	{
		const clap_plugin_t *next = (const clap_plugin_t *)__atomic_exchange_n(&fx->pending, (const clap_plugin_t *)NULL, __ATOMIC_ACQ_REL);

		if (next)
		{
			__atomic_store_n(&fx->retired, cur(fx), __ATOMIC_RELEASE);
			__atomic_store_n(&fx->plugin, next, __ATOMIC_RELEASE);
		}
	}
	order_events(fx, frames);
	fx->out_count = 0;
	fx->out_arena_used = 0;
	do
	{
		const int n = frames - done < fx->act_block ? frames - done : fx->act_block;
		const int end = done + n;
		float *ports[2][2];
		clap_audio_buffer_t buffers[2];
		clap_process_t p;

		fx->clap_event_count = 0;
		if (first)
			add_pending_params(fx);
		first = false;
		while (cursor < fx->event_count && fx->clap_event_count < CLAP_EVENTS &&
		       (fx->events[fx->order[cursor]].time < end || end == frames))
		{
			const in_event_t *e = &fx->events[fx->order[cursor]];

			add_midi_event(fx, e, (uint32_t)(e->time - done));
			cursor++;
		}
		for (int pair = 0; pair < 2; pair++)
		{
			for (int side = 0; side < 2; side++)
			{
				const int ch = pair * 2 + side;

				if (pair < OUTPUT_PAIRS && mode == MODE_REPLACE)
					ports[pair][side] = fouts[ch] + done;
				else if (pair < OUTPUT_PAIRS)
					ports[pair][side] = fx->scratch + (size_t)ch * fx->scratch_block;
				else
					ports[pair][side] = fx->scratch + (size_t)(4 + side) * fx->scratch_block;
			}
			memset(&buffers[pair], 0, sizeof buffers[pair]);
			buffers[pair].data32 = ports[pair];
			buffers[pair].channel_count = 2;
		}
		memset(&p, 0, sizeof p);
		p.steady_time = fx->steady;
		p.frames_count = (uint32_t)n;
		p.audio_outputs = buffers;
		p.audio_outputs_count = 2;
		p.in_events = &fx->in_list;
		p.out_events = &fx->out_list;
		fx->chunk_base = (uint32_t)done;
		cur(fx)->process(cur(fx), &p);
		fx->steady += n;
		if (mode == MODE_ACCUMULATE)
		{
			if (!fx->bypass)
			{
				for (int ch = 0; ch < NUM_OUTPUTS; ch++)
					for (int k = 0; k < n; k++)
						fouts[ch][done + k] += fx->scratch[(size_t)ch * fx->scratch_block + k];
			}
		}
		else if (mode == MODE_DOUBLE)
		{
			for (int ch = 0; ch < NUM_OUTPUTS; ch++)
				for (int k = 0; k < n; k++)
					douts[ch][done + k] = (double)fx->scratch[(size_t)ch * fx->scratch_block + k];
		}
		done = end;
	} while (done < frames);

	fx->event_count = 0;
	fx->event_arena_used = 0;
	if (fx->bypass)
		clear_outputs(fx, fouts, douts, mode, frames);
	deliver_out_events(fx);
}

static void vst_process_replacing(AEffect *e, float **in, float **out, VstInt32 frames)
{
	(void)in;
	render(fx_of(e), out, NULL, MODE_REPLACE, frames);
}

static void vst_process(AEffect *e, float **in, float **out, VstInt32 frames)
{
	(void)in;
	render(fx_of(e), out, NULL, MODE_ACCUMULATE, frames);
}

static void vst_process_double(AEffect *e, double **in, double **out, VstInt32 frames)
{
	(void)in;
	render(fx_of(e), NULL, out, MODE_DOUBLE, frames);
}

/* ---------------------------------------------------------------- main thread */

static void run_timers(fx_t *fx)
{
	const int64_t t = now_ns();

	if (!fx->timer_ext)
		return;
	for (int n = 0; n < MAX_TIMERS; n++)
		if (fx->timers[n].used && t - fx->timers[n].last_ns >= (int64_t)fx->timers[n].period_ms * 1000000)
		{
			fx->timers[n].last_ns = t;
			fx->timer_ext->on_timer(cur(fx), fx->timers[n].id);
		}
}

static int64_t flush_to_plugin(fx_t *fx)
{
	fx->clap_event_count = 0;
	fx->chunk_base = 0;
	add_pending_params(fx);
	fx->params_ext->flush(cur(fx), &fx->in_list, &fx->out_list);
	fx->clap_event_count = 0;
	send_out_params(fx);
	return 0;
}

static bool collect_retired(fx_t *fx);
static bool switch_model(fx_t *fx, int choice, const void *state, size_t size);

/* with the lock held: what the plugin asked of the main thread, and the parameters nobody is processing */
static void main_pre(fx_t *fx)
{
	collect_retired(fx);
	if (take_int(&fx->machine_req))
		switch_model(fx, (int)load_double(&fx->params[fx->clap_params].plain), NULL, 0);
	if (take_int(&fx->callback_flag))
		cur(fx)->on_main_thread(cur(fx));
	if (fx->dropped != fx->dropped_told)
	{
		char msg[96];

		snprintf(msg, sizeof msg, "%llu host events were dropped for want of room", (unsigned long long)(fx->dropped - fx->dropped_told));
		log_line(fx, msg);
		fx->dropped_told = fx->dropped;
	}
	if (!load_int(&fx->run) && fx->params_ext && (any_pending(fx) || take_int(&fx->flush_flag)))
		flush_to_plugin(fx);
}

static bool deactivate_plugin(fx_t *fx)
{
	if (fx->activated)
	{
		cur(fx)->deactivate(cur(fx));
		fx->activated = false;
	}
	return true;
}

static bool activate_plugin(fx_t *fx)
{
	int block = fx->block > 0 ? fx->block : 1024;
	const double rate = fx->rate > 0 ? fx->rate : 44100.0;
	float *scratch;

	deactivate_plugin(fx);
	scratch = (float *)malloc((size_t)block * 6 * sizeof(float));
	if (!scratch)
		return false;
	free(fx->scratch);
	fx->scratch = scratch;
	fx->scratch_block = block;
	fx->act_rate = rate;
	fx->act_block = block;
	if (!cur(fx)->activate(cur(fx), rate, 1, (uint32_t)block))
	{
		log_line(fx, "the plugin did not activate");
		return false;
	}
	fx->activated = true;
	return true;
}

static void resume(fx_t *fx)
{
	const double rate = fx->rate > 0 ? fx->rate : 44100.0;
	const int block = fx->block > 0 ? fx->block : 1024;

	if (load_int(&fx->run))
		return;
	if (!fx->activated || rate != fx->act_rate || block != fx->act_block)
	{
		if (!activate_plugin(fx))
			return;
	}
	else
		cur(fx)->reset(cur(fx));
	fx->event_count = 0;
	fx->event_arena_used = 0;
	cur(fx)->start_processing(cur(fx));
	store_int(&fx->run, 1);
	fx->master(&fx->eff, audioMasterWantMidi, 0, 1, NULL, 0);
}

static void suspend(fx_t *fx)
{
	if (!load_int(&fx->run))
		return;
	store_int(&fx->run, 0);
	{
		const clap_plugin_t *next = (const clap_plugin_t *)__atomic_exchange_n(&fx->pending, (const clap_plugin_t *)NULL, __ATOMIC_ACQ_REL);

		if (next)
		{
			const clap_plugin_t *old = cur(fx);

			__atomic_store_n(&fx->plugin, next, __ATOMIC_RELEASE);
			__atomic_store_n(&fx->retired, old, __ATOMIC_RELEASE);
		}
	}
	cur(fx)->stop_processing(cur(fx));
	collect_retired(fx);
}

static int64_t chunk_write(const clap_ostream_t *s, const void *data, uint64_t size)
{
	chunk_buffer_t *b = (chunk_buffer_t *)s->ctx;

	if (b->failed)
		return -1;
	if (b->size + size > b->capacity)
	{
		size_t cap = b->capacity ? b->capacity : 65536;
		uint8_t *grown;

		while (cap < b->size + size)
			cap *= 2;
		grown = (uint8_t *)realloc(b->bytes, cap);
		if (!grown)
		{
			b->failed = true;
			return -1;
		}
		b->bytes = grown;
		b->capacity = cap;
	}
	memcpy(b->bytes + b->size, data, (size_t)size);
	b->size += (size_t)size;
	return (int64_t)size;
}

static int64_t chunk_read(const clap_istream_t *s, void *data, uint64_t size)
{
	chunk_source_t *c = (chunk_source_t *)s->ctx;
	size_t n = c->size - c->at;

	if (n > size)
		n = (size_t)size;
	memcpy(data, c->bytes + c->at, n);
	c->at += n;
	return (int64_t)n;
}

static VstIntPtr get_chunk(fx_t *fx, void **out)
{
	clap_ostream_t os;

	free(fx->chunk.bytes);
	memset(&fx->chunk, 0, sizeof fx->chunk);
	if (!fx->state_ext)
		return 0;
	os.ctx = &fx->chunk;
	os.write = chunk_write;
	const clap_plugin_t *machine = (const clap_plugin_t *)__atomic_load_n(&fx->pending, __ATOMIC_ACQUIRE);

	if (!machine)
		machine = cur(fx);
	if (!fx->state_ext->save(machine, &os) || fx->chunk.failed)
	{
		free(fx->chunk.bytes);
		memset(&fx->chunk, 0, sizeof fx->chunk);
		return 0;
	}
	*out = fx->chunk.bytes;
	return (VstIntPtr)fx->chunk.size;
}

static VstIntPtr set_chunk(fx_t *fx, const void *data, size_t size)
{
	chunk_source_t src;
	clap_istream_t is;

	if (!fx->state_ext || !data)
		return 0;
	if (size >= 16 && !memcmp(data, "SCEMUCL1", 8))
	{
		const uint8_t *b = (const uint8_t *)data;
		const uint32_t model = (uint32_t)b[8] | (uint32_t)b[9] << 8 | (uint32_t)b[10] << 16 | (uint32_t)b[11] << 24;
		int c = -1;

		for (int n = 0; n < fx->choice_count; n++)
			if ((uint32_t)models[fx->choices[n]].model == model)
				c = n;
		for (int n = 0; c < 0 && n < MODEL_COUNT && fx->choice_count < MODEL_MAX; n++)
			if ((uint32_t)models[n].model == model)
			{
				c = fx->choice_count;
				fx->choices[fx->choice_count++] = n;
				fx->params[fx->clap_params].info.max_value = fx->choice_count - 1;
			}
		if (c >= 0 && c != fx->choice)
			return switch_model(fx, c, data, size) ? 1 : 0;
	}
	src.bytes = (const uint8_t *)data;
	src.size = size;
	src.at = 0;
	is.ctx = &src;
	is.read = chunk_read;
	return fx->state_ext->load(cur(fx), &is) ? 1 : 0;
}

static const char *window_api(void)
{
#ifdef _WIN32
	return CLAP_WINDOW_API_WIN32;
#else
	return CLAP_WINDOW_API_X11;
#endif
}

static VstIntPtr editor_open(fx_t *fx, void *parent)
{
	clap_window_t w;

	if (!fx->gui_ext || fx->editor)
		return 0;
	if (!fx->gui_ext->create(cur(fx), window_api(), false))
		return 0;
	w.api = window_api();
	w.ptr = parent;
	if (!fx->gui_ext->set_parent(cur(fx), &w) || !fx->gui_ext->show(cur(fx)))
	{
		fx->gui_ext->destroy(cur(fx));
		return 0;
	}
	fx->editor = true;
	fx->editor_parent = parent;
	return 1;
}

static void editor_close(fx_t *fx)
{
	if (!fx->editor)
		return;
	fx->gui_ext->hide(cur(fx));
	fx->gui_ext->destroy(cur(fx));
	fx->editor = false;
}

/* ---------------------------------------------------------------- the machine */

typedef struct mini_list
{
	clap_ev_t ev[MAX_PARAMS];
	uint32_t n;
} mini_list_t;

static uint32_t mini_size(const clap_input_events_t *l) { return ((mini_list_t *)l->ctx)->n; }
static const clap_event_header_t *mini_get(const clap_input_events_t *l, uint32_t i) { return &((mini_list_t *)l->ctx)->ev[i].header; }
static bool mini_push(const clap_output_events_t *, const clap_event_header_t *) { return true; }

/* the parameter values on a machine that has none of them yet */
static void give_values(fx_t *fx, const clap_plugin_t *p)
{
	mini_list_t list;
	clap_input_events_t in;
	clap_output_events_t out;

	memset(&list, 0, sizeof list);
	for (int n = 0; n < fx->clap_params; n++)
	{
		clap_event_param_value_t *e = &list.ev[list.n++].param;

		e->header.size = sizeof *e;
		e->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
		e->header.type = CLAP_EVENT_PARAM_VALUE;
		e->param_id = fx->params[n].info.id;
		e->note_id = e->port_index = e->channel = e->key = -1;
		e->value = load_double(&fx->params[n].plain);
	}
	in.ctx = &list;
	in.size = mini_size;
	in.get = mini_get;
	out.ctx = NULL;
	out.try_push = mini_push;
	fx->params_ext->flush(p, &in, &out);
}

/* a machine is over: the window comes back on the new one, and the host's view follows */
static void finish_switch(fx_t *fx)
{
	fx->desc = fx->descs[fx->choices[fx->choice]];
	sync_params_from_plugin(fx);
	store_double(&fx->params[fx->clap_params].plain, (double)fx->choice);
	if (fx->reopen_editor)
	{
		fx->reopen_editor = false;
		if (editor_open(fx, fx->editor_parent))
		{
			uint32_t w = 0, h = 0;

			if (fx->gui_ext->get_size(cur(fx), &w, &h))
				fx->master(&fx->eff, audioMasterSizeWindow, (VstInt32)w, (VstIntPtr)h, NULL, 0);
		}
	}
	fx->master(&fx->eff, audioMasterUpdateDisplay, 0, 0, NULL, 0);
}

static void close_plugin(fx_t *fx, const clap_plugin_t *p, bool started)
{
	if (started)
		p->stop_processing(p);
	if (fx->activated)
		p->deactivate(p);
	p->destroy(p);
}

/* with the lock held: the machine the audio thread has left behind is closed; true when no swap is in flight */
static bool collect_retired(fx_t *fx)
{
	const clap_plugin_t *old = (const clap_plugin_t *)__atomic_exchange_n(&fx->retired, (const clap_plugin_t *)NULL, __ATOMIC_ACQ_REL);

	if (old)
	{
		close_plugin(fx, old, true);
		finish_switch(fx);
	}
	return __atomic_load_n(&fx->pending, __ATOMIC_ACQUIRE) == NULL;
}

/* with the lock held: the machine of that choice is built beside the one playing, with the state when there is one,
 * and handed to the audio thread to take over at the start of its next block; with no audio, it takes over now */
static bool switch_model(fx_t *fx, int choice, const void *state, size_t size)
{
	const clap_plugin_t *np;
	const clap_plugin_t *old;
	const bool running = load_int(&fx->run) != 0;

	if (choice < 0 || choice >= fx->choice_count)
		return false;
	if (!collect_retired(fx))
	{
		store_int(&fx->machine_req, 1);
		return false;
	}
	if (choice == fx->choice && !state)
		return true;
	if (fx->editor)
	{
		fx->reopen_editor = true;
		editor_close(fx);
	}
	np = fx->factory->create_plugin(fx->factory, &fx->host, models[fx->choices[choice]].id);
	if (np && !np->init(np))
	{
		np->destroy(np);
		np = NULL;
	}
	if (np && state)
	{
		chunk_source_t src;
		clap_istream_t is;

		src.bytes = (const uint8_t *)state;
		src.size = size;
		src.at = 0;
		is.ctx = &src;
		is.read = chunk_read;
		if (!fx->state_ext->load(np, &is))
		{
			np->destroy(np);
			np = NULL;
		}
	}
	else if (np)
		give_values(fx, np);
	if (np && fx->activated && !np->activate(np, fx->act_rate, 1, (uint32_t)fx->act_block))
	{
		np->destroy(np);
		np = NULL;
	}
	if (!np)
	{
		log_line(fx, "the machine could not be made");
		store_double(&fx->params[fx->clap_params].plain, (double)fx->choice);
		if (fx->reopen_editor)
		{
			fx->reopen_editor = false;
			editor_open(fx, fx->editor_parent);
		}
		return false;
	}
	if (running)
		np->start_processing(np);
	fx->choice = choice;
	store_double(&fx->params[fx->clap_params].plain, (double)choice);
	if (running)
	{
		__atomic_store_n(&fx->pending, np, __ATOMIC_RELEASE);
		return true;
	}
	old = cur(fx);
	__atomic_store_n(&fx->plugin, np, __ATOMIC_RELEASE);
	close_plugin(fx, old, false);
	finish_switch(fx);
	return true;
}

static void editor_rect(fx_t *fx)
{
	uint32_t w = 0, h = 0;

	if (!(fx->editor && fx->gui_ext->get_size(cur(fx), &w, &h)))
		window_default_size(models[fx->choices[fx->choice]].model, 1.0, &w, &h);
	fx->rect.top = 0;
	fx->rect.left = 0;
	fx->rect.bottom = (VstInt16)h;
	fx->rect.right = (VstInt16)w;
}

static void free_instance(fx_t *fx)
{
	free(fx->chunk.bytes);
	free(fx->scratch);
	free(fx->events);
	free(fx->order);
	free(fx->event_arena);
	free(fx->clap_events);
	free(fx->out_events);
	free(fx->out_arena);
	free(fx->vst_out);
	free(fx->vst_events);
	pthread_mutex_destroy(&fx->lock);
	free(fx);
}

static void close_instance(fx_t *fx)
{
	pthread_mutex_lock(&fx->lock);
	main_pre(fx);
	suspend(fx);
	editor_close(fx);
	deactivate_plugin(fx);
	cur(fx)->destroy(cur(fx));
	pthread_mutex_unlock(&fx->lock);
	free_instance(fx);
	entry_close();
}

/* ---------------------------------------------------------------- the dispatcher */

static void fill_param_properties(const fx_t *fx, int index, VstParameterProperties *p)
{
	const clap_param_info_t *i = &fx->params[index].info;

	memset(p, 0, sizeof *p);
	copy_string(p->label, i->name, kVstMaxLabelLen - 1);
	copy_string(p->shortLabel, i->name, kVstMaxShortLabelLen - 1);
	if (i->flags & CLAP_PARAM_IS_STEPPED)
	{
		p->flags = kVstParameterUsesIntegerMinMax | kVstParameterUsesIntStep;
		p->minInteger = (VstInt32)i->min_value;
		p->maxInteger = (VstInt32)i->max_value;
		p->stepInteger = 1;
		p->largeStepInteger = 1;
		if (i->max_value - i->min_value == 1)
			p->flags |= kVstParameterIsSwitch;
	}
}

static VstIntPtr VSTCALLBACK dispatch(AEffect *e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void *ptr, float opt)
{
	fx_t *fx = fx_of(e);
	VstIntPtr answer = 0;

	switch (opcode)
	{
	case effOpen:
		return 0;
	case effClose:
		close_instance(fx);
		return 0;
	case effSetProgram:
	case effSetProgramName:
	case effGetProgram:
		return 0;
	case effGetProgramName:
		copy_string(ptr, fx->desc->name, 23);
		return 0;
	case effGetProgramNameIndexed:
		if (index != 0)
			return 0;
		copy_string(ptr, fx->desc->name, 23);
		return 1;
	case effGetParamLabel:
		copy_string(ptr, "", 0);
		return 0;
	case effGetParamDisplay:
		if (index < 0 || index >= fx->param_count)
			return 0;
		{
			char text[64];

			text[0] = 0;
			if (index == fx->clap_params)
			{
				const int c = (int)load_double(&fx->params[index].plain);

				if (c >= 0 && c < fx->choice_count)
					copy_string(text, fx->descs[fx->choices[c]]->name, sizeof text - 1);
			}
			else
				fx->params_ext->value_to_text(cur(fx), fx->params[index].info.id, load_double(&fx->params[index].plain), text,
			                              sizeof text);
			copy_string(ptr, text, STR_MAX);
		}
		return 0;
	case effGetParamName:
		if (index < 0 || index >= fx->param_count)
			return 0;
		copy_string(ptr, fx->params[index].info.name, STR_MAX);
		return 0;
	case effSetSampleRate:
		fx->rate = (double)opt;
		return 0;
	case effSetBlockSize:
		fx->block = (int)value;
		return 0;
	case effMainsChanged:
		pthread_mutex_lock(&fx->lock);
		main_pre(fx);
		if (value)
			resume(fx);
		else
			suspend(fx);
		pthread_mutex_unlock(&fx->lock);
		return 0;
	case effEditGetRect:
		pthread_mutex_lock(&fx->lock);
		editor_rect(fx);
		pthread_mutex_unlock(&fx->lock);
		*(ERect **)ptr = &fx->rect;
		return 1;
	case effEditOpen:
		pthread_mutex_lock(&fx->lock);
		main_pre(fx);
		answer = editor_open(fx, ptr);
		pthread_mutex_unlock(&fx->lock);
		return answer;
	case effEditClose:
		pthread_mutex_lock(&fx->lock);
		main_pre(fx);
		editor_close(fx);
		pthread_mutex_unlock(&fx->lock);
		return 0;
	case effEditIdle:
	case effIdle:
		if (pthread_mutex_trylock(&fx->lock) == 0)
		{
			main_pre(fx);
			run_timers(fx);
			pthread_mutex_unlock(&fx->lock);
		}
		return 0;
	case effGetChunk:
		pthread_mutex_lock(&fx->lock);
		main_pre(fx);
		answer = get_chunk(fx, (void **)ptr);
		pthread_mutex_unlock(&fx->lock);
		return answer;
	case effSetChunk:
		pthread_mutex_lock(&fx->lock);
		main_pre(fx);
		answer = set_chunk(fx, ptr, (size_t)value);
		pthread_mutex_unlock(&fx->lock);
		return answer;
	case effProcessEvents:
		if (ptr)
			take_events(fx, (const VstEvents *)ptr);
		return 1;
	case effCanBeAutomated:
		return index >= 0 && index < fx->param_count && (fx->params[index].info.flags & CLAP_PARAM_IS_AUTOMATABLE) ? 1 : 0;
	case effGetOutputProperties:
		if (index < 0 || index >= NUM_OUTPUTS)
			return 0;
		{
			VstPinProperties *p = (VstPinProperties *)ptr;

			memset(p, 0, sizeof *p);
			snprintf(p->label, kVstMaxLabelLen, "OUTPUT %d", index / 2 + 1);
			snprintf(p->shortLabel, kVstMaxShortLabelLen, "OUT%d", index / 2 + 1);
			p->flags = kVstPinIsActive | (index % 2 == 0 ? kVstPinIsStereo : 0);
		}
		return 1;
	case effGetPlugCategory:
		return kPlugCategSynth;
	case effSetBypass:
		fx->bypass = value != 0;
		return 1;
	case effGetEffectName:
	case effGetProductString:
		copy_string(ptr, "scemu", STR_MAX);
		return 1;
	case effGetVendorString:
		copy_string(ptr, fx->desc->vendor, STR_MAX);
		return 1;
	case effGetVendorVersion:
		return 100;
	case effCanDo:
	{
		static const char *const yes[] = { "receiveVstEvents", "receiveVstMidiEvent", "sendVstEvents", "sendVstMidiEvent", "bypass" };

		for (size_t n = 0; n < sizeof yes / sizeof yes[0]; n++)
			if (!strcmp((const char *)ptr, yes[n]))
				return 1;
		return 0;
	}
	case effGetTailSize:
		return 1;
	case effGetParameterProperties:
		if (index < 0 || index >= fx->param_count)
			return 0;
		fill_param_properties(fx, index, (VstParameterProperties *)ptr);
		return 1;
	case effGetVstVersion:
		return 2400;
	case effStartProcess:
	case effStopProcess:
		return 0;
	case effSetProcessPrecision:
		fx->precision = (int)value;
		return 1;
	case effGetNumMidiInputChannels:
	case effGetNumMidiOutputChannels:
		return 16;
	default:
		return 0;
	}
}

/* ---------------------------------------------------------------- the entry point */

static bool make_buffers(fx_t *fx)
{
	fx->events = (in_event_t *)calloc(MAX_EVENTS, sizeof(in_event_t));
	fx->order = (uint32_t *)calloc(MAX_EVENTS, sizeof(uint32_t));
	fx->event_arena = (uint8_t *)malloc(EVENT_ARENA);
	fx->clap_events = (clap_ev_t *)calloc(CLAP_EVENTS, sizeof(clap_ev_t));
	fx->out_events = (out_event_t *)calloc(OUT_EVENTS, sizeof(out_event_t));
	fx->out_arena = (uint8_t *)malloc(OUT_ARENA);
	fx->vst_out = (vst_out_ev_t *)calloc(OUT_EVENTS, sizeof(vst_out_ev_t));
	fx->vst_events = (VstEvents *)calloc(1, sizeof(VstEvents) + OUT_EVENTS * sizeof(VstEvent *));
	return fx->events && fx->order && fx->event_arena && fx->clap_events && fx->out_events && fx->out_arena && fx->vst_out &&
	       fx->vst_events;
}

extern "C" AEffect *VSTPluginMain(audioMasterCallback master)
{
	const clap_plugin_factory_t *factory;
	const clap_plugin_descriptor_t *desc;
	fx_t *fx;

	if (!master || !master(NULL, audioMasterVersion, 0, 0, NULL, 0))
		return NULL;
	factory = entry_open();
	if (!factory)
		return NULL;
	fx = (fx_t *)calloc(1, sizeof *fx);
	if (!fx || !make_buffers(fx))
	{
		if (fx)
			free_instance(fx);
		entry_close();
		return NULL;
	}
	for (int m = 0; m < MODEL_COUNT; m++)
		for (uint32_t n = 0, count = factory->get_plugin_count(factory); n < count; n++)
		{
			const clap_plugin_descriptor_t *d = factory->get_plugin_descriptor(factory, n);

			if (d && !strcmp(d->id, models[m].id))
				fx->descs[m] = d;
		}
	{
		const unsigned have = scemu_clap_models_available();

		for (int m = 0; m < MODEL_COUNT; m++)
			if (fx->descs[m] && (have >> models[m].model & 1) && fx->choice_count < MODEL_MAX)
				fx->choices[fx->choice_count++] = m;
		for (int m = 0; m < MODEL_COUNT && !fx->choice_count; m++)
			if (fx->descs[m])
				fx->choices[fx->choice_count++] = m;
	}
	if (!fx->choice_count)
	{
		free_instance(fx);
		entry_close();
		return NULL;
	}
	desc = fx->descs[fx->choices[0]];
	pthread_mutex_init(&fx->lock, NULL);
	fx->master = master;
	fx->factory = factory;
	fx->desc = desc;
	fx->host.clap_version = (clap_version_t)CLAP_VERSION_INIT;
	fx->host.host_data = fx;
	fx->host.name = "scemu";
	fx->host.vendor = desc->vendor;
	fx->host.url = desc->url;
	fx->host.version = desc->version;
	fx->host.get_extension = host_get_extension;
	fx->host.request_restart = host_request_restart;
	fx->host.request_process = host_request_process;
	fx->host.request_callback = host_request_callback;
	fx->in_list.ctx = fx;
	fx->in_list.size = in_list_size;
	fx->in_list.get = in_list_get;
	fx->out_list.ctx = fx;
	fx->out_list.try_push = out_list_push;
	fx->rate = 44100.0;
	fx->block = 1024;

	fx->plugin = factory->create_plugin(factory, &fx->host, desc->id);
	if (!fx->plugin || !fx->plugin->init(fx->plugin))
	{
		if (fx->plugin)
			fx->plugin->destroy(fx->plugin);
		free_instance(fx);
		entry_close();
		return NULL;
	}
	fx->params_ext = (const clap_plugin_params_t *)fx->plugin->get_extension(fx->plugin, CLAP_EXT_PARAMS);
	fx->state_ext = (const clap_plugin_state_t *)fx->plugin->get_extension(fx->plugin, CLAP_EXT_STATE);
	fx->render_ext = (const clap_plugin_render_t *)fx->plugin->get_extension(fx->plugin, CLAP_EXT_RENDER);
	fx->gui_ext = (const clap_plugin_gui_t *)fx->plugin->get_extension(fx->plugin, CLAP_EXT_GUI);
	fx->timer_ext = (const clap_plugin_timer_support_t *)fx->plugin->get_extension(fx->plugin, CLAP_EXT_TIMER_SUPPORT);
	if (fx->params_ext)
	{
		uint32_t count = fx->params_ext->count(fx->plugin);

		for (uint32_t n = 0; n < count && fx->param_count < MAX_PARAMS - 1; n++)
			if (fx->params_ext->get_info(fx->plugin, n, &fx->params[fx->param_count].info))
				fx->param_count++;
		fx->clap_params = fx->param_count;
		sync_params_from_plugin(fx);
	}
	{
		clap_param_info_t *i = &fx->params[fx->param_count].info;

		memset(i, 0, sizeof *i);
		i->id = MACHINE_ID;
		i->flags = CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
		copy_string(i->name, "Machine", CLAP_NAME_SIZE - 1);
		i->min_value = 0;
		i->max_value = fx->choice_count - 1;
		i->default_value = 0;
		fx->params[fx->param_count].plain = 0;
		fx->param_count++;
	}

	fx->eff.magic = kEffectMagic;
	fx->eff.dispatcher = dispatch;
	fx->eff.process = vst_process;
	fx->eff.setParameter = vst_set_parameter;
	fx->eff.getParameter = vst_get_parameter;
	fx->eff.numPrograms = 1;
	fx->eff.numParams = fx->param_count;
	fx->eff.numInputs = 0;
	fx->eff.numOutputs = NUM_OUTPUTS;
	fx->eff.flags = effFlagsIsSynth | effFlagsCanReplacing | effFlagsCanDoubleReplacing | effFlagsProgramChunks;
#if defined(_WIN32) || (!defined(__APPLE__))
	fx->eff.flags |= effFlagsHasEditor;
#endif
	fx->eff.initialDelay = 0;
	fx->eff.object = fx;
	fx->eff.uniqueID = UNIQUE_ID;
	fx->eff.version = 100;
	fx->eff.processReplacing = vst_process_replacing;
	fx->eff.processDoubleReplacing = vst_process_double;
	return &fx->eff;
}
