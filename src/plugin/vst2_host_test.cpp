/* A VST2 host and a CLAP host in one process, checking the VST2 plugin against the CLAP plugin it carries: for each
 * model whose ROM set is there, a song rendered by both comes out word for word the same; the state chunk is the CLAP
 * state byte for byte, goes both ways between them and carries the machine; two instances at once do not disturb each
 * other; a machine chosen while the plugin runs takes over at a block's start.  Skipped without a ROM set.
 * Usage: scemu_vst2_test [vst2.so [plugin.clap]]; the build names both. */
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#define VST_FORCE_DEPRECATED 0
#include "aeffectx.h"
#include <clap/clap.h>
extern "C" {
#include "roms.h"
}

#define RATE 44100.0
#define BLOCK 512
#define PAIRS 2
#define MACHINE 3

struct model_t
{
	const char *id, *label;
	scemu_model_t model;
};

static const model_t all_models[] = {
	{ "net.superctr.scemu.sc88pro", "SC-88Pro", SCEMU_MODEL_SC88PRO },
	{ "net.superctr.scemu.sc88", "SC-88", SCEMU_MODEL_SC88 },
	{ "net.superctr.scemu.sc88vl", "SC-88VL", SCEMU_MODEL_SC88VL },
	{ "net.superctr.scemu.sc8850", "SC-8850", SCEMU_MODEL_SC8850 },
	{ "net.superctr.scemu.sc8820", "SC-8820", SCEMU_MODEL_SC8820 },
	{ "net.superctr.scemu.sc55mk2", "SC-55mkII", SCEMU_MODEL_SC55MK2 },
	{ "net.superctr.scemu.sc55", "SC-55", SCEMU_MODEL_SC55 },
};

static int failures;
#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			failures++; \
			fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__); \
			fprintf(stderr, "\n"); \
		} \
	} while (0)

/* ---------------------------------------------------------------- the song */

struct ev
{
	uint64_t frame;
	std::vector<uint8_t> bytes;
};

static void put(std::vector<ev> &s, uint64_t frame, std::initializer_list<uint8_t> b) { s.push_back({ frame, std::vector<uint8_t>(b) }); }

static std::vector<ev> song(uint64_t from)
{
	std::vector<ev> s;
	const uint64_t second = (uint64_t)RATE;

	put(s, 0, { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 });
	put(s, 1000, { 0xC0, 0x30 });
	put(s, 1001, { 0xC1, 0x21 });
	put(s, 1002, { 0xC9, 0x00 });
	for (int bar = 0; bar < 8; bar++)
	{
		const uint64_t at = 6000 + (uint64_t)bar * second / 3 + (uint64_t)bar * 7;

		put(s, at, { 0x90, (uint8_t)(48 + bar * 2), 100 });
		put(s, at + 11, { 0x91, (uint8_t)(60 + bar), 90 });
		put(s, at + 300, { 0x99, 36, 110 });
		put(s, at + 4000, { 0x99, 38, 90 });
		put(s, at + 7000, { 0x80, (uint8_t)(48 + bar * 2), 0 });
		put(s, at + 9000, { 0x81, (uint8_t)(60 + bar), 0 });
	}
	put(s, 4 * second, { 0x92, 62, 100 });
	put(s, 4 * second + 500, { 0x92, 66, 100 });
	put(s, 5 * second + 5000, { 0x99, 40, 100 });
	put(s, 5 * second + 9000, { 0x93, 55, 100 });
	put(s, 6 * second, { 0x82, 62, 0 });
	std::vector<ev> out;
	for (const ev &e : s)
		if (e.frame >= from)
			out.push_back(e);
	return out;
}

/* ---------------------------------------------------------------- the CLAP side */

struct cevents
{
	std::vector<std::vector<uint8_t>> store;
	std::vector<clap_event_param_value_t> params;
	std::vector<clap_event_midi_t> midi;
	std::vector<clap_event_midi_sysex_t> sysex;
	std::vector<const clap_event_header_t *> list;
};

static uint32_t in_size(const clap_input_events_t *l) { return (uint32_t)((cevents *)l->ctx)->list.size(); }
static const clap_event_header_t *in_get(const clap_input_events_t *l, uint32_t i) { return ((cevents *)l->ctx)->list[i]; }
static bool out_push(const clap_output_events_t *, const clap_event_header_t *) { return true; }

static void h_log(const clap_host_t *, clap_log_severity, const char *) {}
static const clap_host_log_t host_log_ext = { h_log };
static void h_rescan(const clap_host_t *, clap_param_rescan_flags) {}
static void h_clear(const clap_host_t *, clap_id, clap_param_clear_flags) {}
static void h_flush(const clap_host_t *) {}
static const clap_host_params_t host_params_ext = { h_rescan, h_clear, h_flush };
static bool h_timer_register(const clap_host_t *, uint32_t, clap_id *id) { *id = 1; return true; }
static bool h_timer_unregister(const clap_host_t *, clap_id) { return true; }
static const clap_host_timer_support_t host_timer_ext = { h_timer_register, h_timer_unregister };

static const void *h_ext(const clap_host_t *, const char *id)
{
	if (!strcmp(id, CLAP_EXT_LOG))
		return &host_log_ext;
	if (!strcmp(id, CLAP_EXT_PARAMS))
		return &host_params_ext;
	if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT))
		return &host_timer_ext;
	return NULL;
}

static void h_nothing(const clap_host_t *) {}

struct cplug
{
	const clap_plugin_t *plugin;
	clap_host_t host;
	const clap_plugin_state_t *state;
	std::vector<float> out[PAIRS * 2];
};

static const clap_plugin_entry_t *clap_entry_of;
static const clap_plugin_factory_t *clap_factory;

static bool clap_load(const char *path)
{
	void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);

	if (!lib)
	{
		fprintf(stderr, "%s: %s\n", path, dlerror());
		return false;
	}
	clap_entry_of = (const clap_plugin_entry_t *)dlsym(lib, "clap_entry");
	if (!clap_entry_of || !clap_entry_of->init(path))
		return false;
	clap_factory = (const clap_plugin_factory_t *)clap_entry_of->get_factory(CLAP_PLUGIN_FACTORY_ID);
	return clap_factory != NULL;
}

static cplug *cp_open(const model_t &m)
{
	cplug *c = new cplug();

	c->host.clap_version = (clap_version_t)CLAP_VERSION_INIT;
	c->host.host_data = c;
	c->host.name = "vst2 test";
	c->host.vendor = "test";
	c->host.url = "";
	c->host.version = "1";
	c->host.get_extension = h_ext;
	c->host.request_restart = h_nothing;
	c->host.request_process = h_nothing;
	c->host.request_callback = h_nothing;
	c->plugin = clap_factory->create_plugin(clap_factory, &c->host, m.id);
	if (!c->plugin || !c->plugin->init(c->plugin))
		return NULL;
	c->state = (const clap_plugin_state_t *)c->plugin->get_extension(c->plugin, CLAP_EXT_STATE);
	if (!c->plugin->activate(c->plugin, RATE, 1, BLOCK))
		return NULL;
	c->plugin->start_processing(c->plugin);
	return c;
}

static void cp_close(cplug *c)
{
	c->plugin->stop_processing(c->plugin);
	c->plugin->deactivate(c->plugin);
	c->plugin->destroy(c->plugin);
	delete c;
}

/* one block: the events whose frame lies in [base, base + BLOCK), and the volume when it is given */
static void cp_block(cplug *c, uint64_t base, const std::vector<ev> &s, double volume)
{
	cevents ce;
	float *ports[PAIRS][2];
	clap_audio_buffer_t bufs[PAIRS];
	std::vector<float> mem(PAIRS * 2 * BLOCK);
	clap_process_t p;

	ce.params.reserve(1);
	ce.midi.reserve(s.size());
	ce.sysex.reserve(s.size());
	if (volume >= 0)
	{
		clap_event_param_value_t v;

		memset(&v, 0, sizeof v);
		v.header.size = sizeof v;
		v.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
		v.header.type = CLAP_EVENT_PARAM_VALUE;
		v.param_id = 0;
		v.note_id = -1;
		v.port_index = v.channel = v.key = -1;
		v.value = volume;
		ce.params.push_back(v);
		ce.list.push_back(&ce.params.back().header);
	}
	for (const ev &e : s)
	{
		if (e.frame < base || e.frame >= base + BLOCK)
			continue;
		if (e.bytes[0] == 0xF0)
		{
			clap_event_midi_sysex_t m;

			memset(&m, 0, sizeof m);
			m.header.size = sizeof m;
			m.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			m.header.type = CLAP_EVENT_MIDI_SYSEX;
			m.header.time = (uint32_t)(e.frame - base);
			m.buffer = e.bytes.data();
			m.size = (uint32_t)e.bytes.size();
			ce.sysex.push_back(m);
			ce.list.push_back(&ce.sysex.back().header);
		}
		else
		{
			clap_event_midi_t m;

			memset(&m, 0, sizeof m);
			m.header.size = sizeof m;
			m.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			m.header.type = CLAP_EVENT_MIDI;
			m.header.time = (uint32_t)(e.frame - base);
			memcpy(m.data, e.bytes.data(), e.bytes.size());
			ce.midi.push_back(m);
			ce.list.push_back(&ce.midi.back().header);
		}
	}
	for (int pair = 0; pair < PAIRS; pair++)
	{
		ports[pair][0] = mem.data() + (size_t)(pair * 2) * BLOCK;
		ports[pair][1] = mem.data() + (size_t)(pair * 2 + 1) * BLOCK;
		memset(&bufs[pair], 0, sizeof bufs[pair]);
		bufs[pair].data32 = ports[pair];
		bufs[pair].channel_count = 2;
	}
	clap_input_events_t in = { &ce, in_size, in_get };
	clap_output_events_t out = { &ce, out_push };

	memset(&p, 0, sizeof p);
	p.steady_time = (int64_t)base;
	p.frames_count = BLOCK;
	p.audio_outputs = bufs;
	p.audio_outputs_count = PAIRS;
	p.in_events = &in;
	p.out_events = &out;
	c->plugin->process(c->plugin, &p);
	for (int ch = 0; ch < PAIRS * 2; ch++)
		c->out[ch].insert(c->out[ch].end(), mem.begin() + (size_t)ch * BLOCK, mem.begin() + (size_t)(ch + 1) * BLOCK);
}

struct blob
{
	std::vector<uint8_t> bytes;
	size_t at = 0;
};

static int64_t stream_write(const clap_ostream_t *s, const void *buf, uint64_t size)
{
	blob *b = (blob *)s->ctx;

	b->bytes.insert(b->bytes.end(), (const uint8_t *)buf, (const uint8_t *)buf + size);
	return (int64_t)size;
}

static int64_t stream_read(const clap_istream_t *s, void *buf, uint64_t size)
{
	blob *b = (blob *)s->ctx;
	size_t n = b->bytes.size() - b->at;

	if (n > size)
		n = (size_t)size;
	memcpy(buf, b->bytes.data() + b->at, n);
	b->at += n;
	return (int64_t)n;
}

static bool cp_save(cplug *c, std::vector<uint8_t> &out)
{
	blob b;
	clap_ostream_t os = { &b, stream_write };

	if (!c->state->save(c->plugin, &os))
		return false;
	out = b.bytes;
	return true;
}

static bool cp_load(cplug *c, const std::vector<uint8_t> &in)
{
	blob b;
	clap_istream_t is = { &b, stream_read };

	b.bytes = in;
	return c->state->load(c->plugin, &is);
}

/* ---------------------------------------------------------------- the VST2 side */

static VstIntPtr VSTCALLBACK master_cb(AEffect *, VstInt32 opcode, VstInt32, VstIntPtr, void *, float)
{
	switch (opcode)
	{
	case audioMasterVersion:
		return 2400;
	case audioMasterGetCurrentProcessLevel:
		return kVstProcessLevelRealtime;
	default:
		return 0;
	}
}

typedef AEffect *(*main_fn)(audioMasterCallback);
static main_fn vst_main;

struct vplug
{
	AEffect *e;
	std::vector<float> out[PAIRS * 2];
};

static std::string machine_name(vplug *v)
{
	char text[64] = "";

	v->e->dispatcher(v->e, effGetParamDisplay, MACHINE, 0, text, 0);
	return text;
}

/* the machine parameter set to the model's label, among the ones it lists; the plugin's idle call applies it */
static bool vp_choose(vplug *v, const char *label)
{
	VstParameterProperties props;

	memset(&props, 0, sizeof props);
	if (!v->e->dispatcher(v->e, effGetParameterProperties, MACHINE, 0, &props, 0))
		return false;
	for (int k = props.minInteger; k <= props.maxInteger; k++)
	{
		const float norm = props.maxInteger > props.minInteger ? (float)(k - props.minInteger) / (float)(props.maxInteger - props.minInteger) : 0.0f;

		v->e->setParameter(v->e, MACHINE, norm);
		if (machine_name(v) == label)
		{
			v->e->dispatcher(v->e, effEditIdle, 0, 0, NULL, 0);
			return true;
		}
	}
	return false;
}

static vplug *vp_open(const char *label)
{
	vplug *v = new vplug();

	v->e = vst_main(master_cb);
	if (!v->e)
		return NULL;
	v->e->dispatcher(v->e, effOpen, 0, 0, NULL, 0);
	v->e->dispatcher(v->e, effSetSampleRate, 0, 0, NULL, (float)RATE);
	v->e->dispatcher(v->e, effSetBlockSize, 0, BLOCK, NULL, 0);
	if (label && !vp_choose(v, label))
		return NULL;
	v->e->dispatcher(v->e, effMainsChanged, 0, 1, NULL, 0);
	return v;
}

static void vp_close(vplug *v)
{
	v->e->dispatcher(v->e, effMainsChanged, 0, 0, NULL, 0);
	v->e->dispatcher(v->e, effClose, 0, 0, NULL, 0);
	delete v;
}

static void vp_block(vplug *v, uint64_t base, const std::vector<ev> &s, double volume)
{
	std::vector<VstMidiEvent> midi;
	std::vector<VstMidiSysexEvent> sysex;
	std::vector<char> raw;
	std::vector<VstEvent *> list;
	std::vector<float> mem(PAIRS * 2 * BLOCK);
	float *outs[PAIRS * 2];

	midi.reserve(s.size());
	sysex.reserve(s.size());
	for (const ev &e : s)
	{
		if (e.frame < base || e.frame >= base + BLOCK)
			continue;
		if (e.bytes[0] == 0xF0)
		{
			VstMidiSysexEvent m;

			memset(&m, 0, sizeof m);
			m.type = kVstSysExType;
			m.byteSize = sizeof m;
			m.deltaFrames = (VstInt32)(e.frame - base);
			m.dumpBytes = (VstInt32)e.bytes.size();
			m.sysexDump = (char *)e.bytes.data();
			sysex.push_back(m);
			list.push_back((VstEvent *)&sysex.back());
		}
		else
		{
			VstMidiEvent m;

			memset(&m, 0, sizeof m);
			m.type = kVstMidiType;
			m.byteSize = sizeof m;
			m.deltaFrames = (VstInt32)(e.frame - base);
			for (size_t k = 0; k < e.bytes.size(); k++)
				m.midiData[k] = (char)e.bytes[k];
			midi.push_back(m);
			list.push_back((VstEvent *)&midi.back());
		}
	}
	if (volume >= 0)
		v->e->setParameter(v->e, 0, (float)volume);
	if (!list.empty())
	{
		std::vector<char> hold(sizeof(VstEvents) + list.size() * sizeof(VstEvent *));
		VstEvents *evs = (VstEvents *)hold.data();

		evs->numEvents = (VstInt32)list.size();
		for (size_t k = 0; k < list.size(); k++)
			evs->events[k] = list[k];
		v->e->dispatcher(v->e, effProcessEvents, 0, 0, evs, 0);
		for (int ch = 0; ch < PAIRS * 2; ch++)
			outs[ch] = mem.data() + (size_t)ch * BLOCK;
		v->e->processReplacing(v->e, NULL, outs, BLOCK);
	}
	else
	{
		for (int ch = 0; ch < PAIRS * 2; ch++)
			outs[ch] = mem.data() + (size_t)ch * BLOCK;
		v->e->processReplacing(v->e, NULL, outs, BLOCK);
	}
	for (int ch = 0; ch < PAIRS * 2; ch++)
		v->out[ch].insert(v->out[ch].end(), mem.begin() + (size_t)ch * BLOCK, mem.begin() + (size_t)(ch + 1) * BLOCK);
}

static bool vp_save(vplug *v, std::vector<uint8_t> &out)
{
	void *p = NULL;
	VstIntPtr n = v->e->dispatcher(v->e, effGetChunk, 0, 0, &p, 0);

	if (n <= 0 || !p)
		return false;
	out.assign((uint8_t *)p, (uint8_t *)p + n);
	return true;
}

static bool vp_load(vplug *v, const std::vector<uint8_t> &in)
{
	return v->e->dispatcher(v->e, effSetChunk, 0, (VstIntPtr)in.size(), (void *)in.data(), 0) != 0;
}

/* ---------------------------------------------------------------- the checks */

static bool same(const std::vector<float> *a, const std::vector<float> *b, const char *what)
{
	for (int ch = 0; ch < PAIRS * 2; ch++)
	{
		if (a[ch].size() != b[ch].size())
		{
			CHECK(false, "%s: channel %d has %zu frames against %zu", what, ch, a[ch].size(), b[ch].size());
			return false;
		}
		if (memcmp(a[ch].data(), b[ch].data(), a[ch].size() * sizeof(float)))
		{
			size_t k = 0;

			while (!memcmp(&a[ch][k], &b[ch][k], sizeof(float)))
				k++;
			CHECK(false, "%s: channel %d differs from frame %zu", what, ch, k);
			return false;
		}
	}
	return true;
}

static double peak(const std::vector<float> *a)
{
	double m = 0;

	for (int ch = 0; ch < PAIRS * 2; ch++)
		for (float f : a[ch])
			if (fabs(f) > m)
				m = fabs(f);
	return m;
}

static std::vector<const model_t *> present;

static int check_model(const model_t &m, uint64_t blocks)
{
	const std::vector<ev> s = song(0);

	cp_close(cp_open(m));   /* a boot that is cached for the others to start from: the first is not the same machine */
	cplug *c = cp_open(m);
	vplug *v = vp_open(m.label);

	cplug *c2 = cp_open(m);

	CHECK(c && v && c2, "%s: the plugins do not open", m.label);
	if (!c || !v || !c2)
		return 1;
	CHECK(machine_name(v) == m.label, "%s: the machine parameter reads %s", m.label, machine_name(v).c_str());
	for (uint64_t b = 0; b < blocks; b++)
	{
		cp_block(c, b * BLOCK, s, b == 0 ? 0.5 : -1);
		cp_block(c2, b * BLOCK, s, b == 0 ? 0.5 : -1);
		vp_block(v, b * BLOCK, s, b == 0 ? 0.5 : -1);
	}
	CHECK(same(c2->out, c->out, "two CLAP instances"), "%s: the CLAP plugin is not deterministic", m.label);
	const bool equal = same(v->out, c->out, m.label);
	CHECK(peak(c->out) > 0.001, "%s: silent (peak %g)", m.label, peak(c->out));
	printf("%-10s song %s, peak %.3f\n", m.label, equal ? "identical" : "DIFFERENT", peak(c->out));
	vp_close(v);
	cp_close(c);
	return 0;
}

int main(int argc, char **argv)
{
	const char *so = argc > 1 ? argv[1] : SCEMU_TEST_VST2;
	const char *clap = argc > 2 ? argv[2] : SCEMU_TEST_CLAP;
	scplay_rom_source_t source;

	scplay_rom_source_init(&source, getenv("SCEMU_ROMS"), NULL);
	const unsigned have = scplay_roms_available(&source);

	for (const model_t &m : all_models)
		if ((have >> m.model) & 1)
			present.push_back(&m);
	if (present.empty())
	{
		printf("skipped: no ROM set\n");
		return 0;
	}
	void *lib = dlopen(so, RTLD_NOW | RTLD_LOCAL);

	if (!lib)
	{
		fprintf(stderr, "%s: %s\n", so, dlerror());
		return 1;
	}
	vst_main = (main_fn)dlsym(lib, "VSTPluginMain");
	if (!vst_main || !clap_load(clap))
	{
		fprintf(stderr, "no VSTPluginMain or no clap_entry\n");
		return 1;
	}
	CHECK(!dlsym(lib, "clap_entry"), "clap_entry leaves the VST2 file");
	CHECK(!dlsym(lib, "scemu_create"), "the library's symbols leave the VST2 file");

	const model_t &first = *present[0];
	const uint64_t blocks = 5 * 44100 / BLOCK;

	/* what the plugin says it is */
	{
		vplug *v = vp_open(NULL);
		char name[64] = "", vendor[64] = "";

		CHECK(v, "the VST2 does not open");
		if (!v)
			return 1;
		v->e->dispatcher(v->e, effGetEffectName, 0, 0, name, 0);
		v->e->dispatcher(v->e, effGetVendorString, 0, 0, vendor, 0);
		CHECK(!strcmp(name, "scemu"), "name %s", name);
		CHECK(!strcmp(vendor, "SoundCarcass"), "vendor %s", vendor);
		CHECK(v->e->dispatcher(v->e, effGetPlugCategory, 0, 0, NULL, 0) == kPlugCategSynth, "category");
		CHECK(v->e->flags & effFlagsIsSynth, "not a synth");
		CHECK(v->e->numInputs == 0 && v->e->numOutputs == PAIRS * 2, "%d outputs", v->e->numOutputs);
		CHECK(v->e->uniqueID == CCONST('S', 'c', 'e', 'm'), "unique id");
		CHECK(v->e->numParams == MACHINE + 1, "%d parameters", v->e->numParams);
		CHECK(machine_name(v) == first.label, "the default machine is %s", machine_name(v).c_str());
		vp_close(v);
	}

	/* every machine: one short song, both plugins, the same blocks */
	for (const model_t *m : present)
		check_model(*m, m == &first ? blocks : 2 * 44100 / BLOCK);

	/* the first machine's long song, then its state: the same bytes, a round trip, and into the other kind */
	const std::vector<ev> s = song(0);
	std::vector<uint8_t> vst_state, clap_state;
	cplug *cref = cp_open(first);
	vplug *vref = vp_open(first.label);

	CHECK(cref && vref, "the plugins do not open");
	if (!cref || !vref)
		return 1;
	for (uint64_t b = 0; b < blocks; b++)
	{
		cp_block(cref, b * BLOCK, s, b == 0 ? 0.5 : -1);
		vp_block(vref, b * BLOCK, s, b == 0 ? 0.5 : -1);
	}
	CHECK(vp_save(vref, vst_state) && cp_save(cref, clap_state), "state save");
	CHECK(vst_state == clap_state, "the chunk is not the CLAP state (%zu against %zu bytes)", vst_state.size(), clap_state.size());
	printf("state: %zu bytes, chunk %s the CLAP state\n", vst_state.size(), vst_state == clap_state ? "is" : "IS NOT");

	/* the rest of the song from four instances: both kinds continued, both kinds loaded from the other's state; the
	 * VST2 that loads it starts on another machine when there is one, and the chunk brings it back */
	const uint64_t more = 2 * 44100 / BLOCK;
	const model_t *other = present.size() > 1 ? present[1] : &first;
	vplug *vload = vp_open(other->label);
	cplug *cload = cp_open(first);

	CHECK(vload && cload, "second pair does not open");
	if (vload && cload)
	{
		CHECK(vp_load(vload, clap_state), "VST2 refuses the CLAP state");
		CHECK(cp_load(cload, vst_state), "CLAP refuses the VST2 chunk");
		CHECK(machine_name(vload) == first.label, "the chunk left the machine at %s", machine_name(vload).c_str());
		std::vector<uint8_t> again;
		CHECK(vp_save(vload, again) && again == clap_state, "the chunk does not round trip (%zu bytes)", again.size());
		CHECK(cp_save(cload, again) && again == vst_state, "the CLAP state does not round trip");

		const std::vector<ev> tail = song(blocks * BLOCK);

		for (int ch = 0; ch < PAIRS * 2; ch++)
		{
			vref->out[ch].clear();
			cref->out[ch].clear();
		}
		for (uint64_t b = blocks; b < blocks + more; b++)
		{
			vp_block(vref, b * BLOCK, tail, -1);
			cp_block(cref, b * BLOCK, tail, -1);
			vp_block(vload, b * BLOCK, tail, -1);
			cp_block(cload, b * BLOCK, tail, -1);
		}
		same(vref->out, cref->out, "the continuation");
		same(vload->out, cload->out, "the VST2 loaded from the CLAP state against the CLAP loaded from the VST2 chunk");
		CHECK(peak(cload->out) > 0.001 && peak(cref->out) > 0.001, "the continuation is silent");
		printf("state: loaded instances continue alike (peak %.3f), the chunk brings back %s\n", peak(cload->out), first.label);
		vp_close(vload);
		cp_close(cload);
	}
	vp_close(vref);
	cp_close(cref);

	/* a machine chosen while running: the new one takes over at the next block, from its own start */
	if (present.size() > 1)
	{
		vplug *v = vp_open(first.label);
		cplug *ref = cp_open(*other);
		const uint64_t half = 20;

		CHECK(v && ref, "the switch pair does not open");
		if (v && ref)
		{
			for (uint64_t b = 0; b < half; b++)
				vp_block(v, b * BLOCK, s, -1);
			CHECK(vp_choose(v, other->label), "no choice of %s", other->label);
			const std::vector<ev> tail = song(half * BLOCK);

			for (int ch = 0; ch < PAIRS * 2; ch++)
				v->out[ch].clear();
			for (uint64_t b = half; b < half + 120; b++)
			{
				vp_block(v, b * BLOCK, tail, -1);
				cp_block(ref, b * BLOCK, tail, -1);
			}
			CHECK(machine_name(v) == other->label, "the machine reads %s", machine_name(v).c_str());
			same(v->out, ref->out, "the machine chosen while running");
			printf("switch: %s to %s while running, then identical to a fresh %s (peak %.3f)\n", first.label, other->label,
			       other->label, peak(v->out));
		}
		if (v)
			vp_close(v);
		if (ref)
			cp_close(ref);
	}

	/* two instances at once, block by block, one with the volume down */
	{
		vplug *a = vp_open(first.label);
		vplug *b = vp_open(first.label);
		cplug *ref = cp_open(first);

		CHECK(a && b && ref, "instances do not open");
		if (a && b && ref)
		{
			for (uint64_t k = 0; k < blocks; k++)
			{
				vp_block(a, k * BLOCK, s, k == 0 ? 0.5 : -1);
				vp_block(b, k * BLOCK, s, k == 0 ? 0.25 : -1);
				cp_block(ref, k * BLOCK, s, k == 0 ? 0.5 : -1);
			}
			same(a->out, ref->out, "the first of two instances");
			CHECK(memcmp(a->out[0].data(), b->out[0].data(), a->out[0].size() * sizeof(float)) != 0, "the instances are one");
			CHECK(fabs(peak(b->out) * 4 - peak(a->out)) < 0.01 * peak(a->out) + 1e-6, "the second instance's volume: %g against %g", peak(b->out), peak(a->out));
			printf("two instances: independent (peaks %.3f and %.3f)\n", peak(a->out), peak(b->out));
		}
		if (a)
			vp_close(a);
		if (b)
			vp_close(b);
		if (ref)
			cp_close(ref);
	}
	printf(failures ? "%d failures\n" : "all good\n", failures);
	return failures ? 1 : 0;
}
