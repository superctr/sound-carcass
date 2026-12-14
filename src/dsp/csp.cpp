#include <memory>
#include <algorithm>
#include <type_traits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include "dsp/csp.h"
#include "core/state.h"

namespace scemu::dsp
{

constexpr int KEY_WORDS = CSP_PROGRAM_SIZE + 1;
constexpr uint32_t NIBBLE = 0xf00000u;
constexpr uint32_t START = 0x80000u;
constexpr uint32_t HOLD = 0x100u;
constexpr uint32_t MUTE = 0x80u;
constexpr uint32_t DRAM_12BIT = 0x400000u;
constexpr int NO_GATE = 0xff;

using namespace scemu::core;

static_assert(std::is_standard_layout_v<Csp>, "the JIT and the state address the fields in one class");
static_assert(sizeof(std::unique_ptr<int32_t[]>) == sizeof(int32_t *) && std::is_standard_layout_v<std::unique_ptr<int32_t[]>>,
              "the compiled code loads eram as a plain pointer");


static inline int32_t narrow(int32_t v) { return (int32_t)((uint32_t)v << 8) >> 8; }

/* ------------------------------------------------------------------ host */

bool Csp::init(JitAlloc *alloc, uint32_t words)
{
	*this = Csp{};
	jit = alloc;
	if (!words)
		words = CSP_ERAM_DEFAULT;
	eram_mask = (words - 1) & (CSP_ERAM_MAX - 1);
	eram_words = eram_mask + 1;
	eram.reset(new (std::nothrow) int32_t[eram_words]());
	keys.reset(new (std::nothrow) uint64_t[(CSP_PROGRAMS + 1) * KEY_WORDS]());
	key = keys.get() + CSP_PROGRAMS * KEY_WORDS;
	live = -1;
	set = -1;
	eram_word_mask = -1;
	return eram != nullptr && keys != nullptr;
}

void Csp::set_little_endian_host(bool little)
{
	little_endian_host = little;
}

void Csp::set_readback_window(unsigned slots)
{
	readback_window = slots;
	dirty = true;
}

void Csp::set_eram_bits(unsigned bits)
{
	bits = bits < 1 ? 1 : bits > 24 ? 24 : bits;
	eram_word_mask = ~0u << (24 - bits);
	dirty = true;
}

static void drop_variants(Csp *csp)
{
	if (csp->jit)
		for (int n = 0; n < CSP_PROGRAMS * CSP_VARIANTS; n++)
			csp->jit->free(&csp->variant[n].code);
	std::ranges::fill(csp->key_age, 0);
	csp->live = -1;
	csp->set = -1;
}

void Csp::reset()
{
	memset(hist, 0, sizeof(hist));
	multiplier[0] = multiplier[1] = 0;
	tap = tap_latch = eram_read = eram_write = eram_data = 0;
	gate_open = gate_negative = 0;
	parallel_pos = 0;
	iram_pos = 0;
	eram_pos = 0;
	slot = 0;
	serial_in = {};
	serial_out = {};
	std::ranges::fill(parallel_in, -0x800000);
	configuration = configuration_staged = 0;
	enable = 0;
	fader = CSP_FADER_FULL;
	fader_factor = CSP_FADER_FULL << 4;
	load_written = false;
	host_read = readback = readback_visible = 0;
	readback_pending = 0;
	patched = {};
	nibble_patched = {};
	dirty = true;
}

static bool loading(const Csp *csp)
{
	return csp->configuration & 1;
}

static bool held(const Csp *csp)
{
	return csp->configuration & HOLD;
}

static void program_write(Csp *csp, unsigned n, uint32_t value, uint32_t mask)
{
	const uint32_t word = ((csp->program[n] & ~mask) | (value & mask)) & 0xffffff;
	const uint32_t changed = word ^ csp->program[n];
	if (!changed)
		return;
	csp->program[n] = word;
	if (loading(csp) || (changed & ~NIBBLE) || (word & START))
	{
		if (loading(csp))
		{
			csp->nibble_patched[n] = 0;
			csp->load_written = true;
		}
		csp->dirty = true;
	}
	else if (!csp->nibble_patched[n] || !csp->nibble_cell[n])
	{
		csp->nibble_patched[n] = 1;
		csp->dirty = true;
	}
}

static void coefficient_write(Csp *csp, unsigned n, uint16_t value, uint16_t mask)
{
	const uint16_t word = (csp->coefficient[n] & ~mask) | (value & mask);
	const bool changed = word != csp->coefficient[n];
	csp->coefficient[n] = word;
	if (loading(csp))
	{
		if (changed || csp->patched[n])
			csp->dirty = csp->load_written = true;
		csp->patched[n] = 0;
	}
	else if (changed)
	{
		csp->patched[n] = 1;
		if (!csp->cell[n])
			csp->dirty = true;
	}
}

uint8_t Csp::window_read(uint32_t offset)
{
	offset &= 0x3fff;
	if (offset == 0)
		return (enable & MUTE) && !fader;
	if (offset >= 1 && offset <= 3)
		return host_read >> ((3 - offset) * 8);
	return 0;
}

void Csp::window_write(uint32_t offset, uint8_t data)
{
	offset &= 0x3fff;
	if (offset < 0x800)
	{
		const unsigned shift = (offset & 1) ? 0 : 8;
		coefficient_write(this, offset >> 1, data << shift, 0xff << shift);
	}
	else if (offset >= 0x805 && offset <= 0x807)
	{
		const unsigned shift = (offset - 0x805) * 8;
		configuration_staged = (configuration_staged & ~(0xffu << shift)) | ((uint32_t)data << shift);
		if (offset == (little_endian_host ? 0x805u : 0x807u))
		{
			dirty |= ((configuration ^ configuration_staged) & DRAM_12BIT) != 0;
			configuration = configuration_staged;
		}
	}
	else if (offset == 0x80b)
		enable = data;
	else if (offset >= 0x1000 && offset < 0x2000 && (offset & 3))
	{
		const unsigned shift = (3 - (offset & 3)) * 8;
		program_write(this, (offset - 0x1000) >> 2, (uint32_t)data << shift, 0xffu << shift);
	}
	else if (offset >= 0x2000 && offset < 0x2800)
		host_read = coefficient[(offset - 0x2000) >> 1];
	else if (offset >= 0x2800 && offset < 0x3000)
		host_read = readback_visible;
	else if (offset >= 0x3000)
		host_read = program[(offset - 0x3000) >> 2];
}

void Csp::sc_write(unsigned channel, int32_t sample)
{
	parallel_in[channel & (CSP_SC - 1)] = narrow(sample);
}

void Csp::serial_write(unsigned channel, int32_t sample)
{
	serial_in[channel & (CSP_SERIAL - 1)] = narrow(sample);
}

int32_t Csp::serial_read(unsigned channel) const
{
	return serial_out[channel & (CSP_SERIAL - 1)];
}

int32_t Csp::iram_read(unsigned index) const
{
	index &= CSP_IRAM_SIZE - 1;
	return iram[index >= iram_pos ? index : index + CSP_IRAM_SIZE];
}

int32_t Csp::acc(unsigned n) const
{
	return hist[n & 1][0];
}

/* ------------------------------------------------------------------ the sample */

static void start_sample(Csp *csp)
{
	if (csp->readback_pending)
	{
		csp->host_read = csp->readback_visible = csp->readback;
		csp->readback_pending = 0;
	}
	int rate = (csp->enable & 0x7f) - ((csp->enable & MUTE) ? 0x80 : 0);
	int fader = csp->fader + rate;
	csp->fader = fader < 0 ? 0 : fader > CSP_FADER_FULL ? CSP_FADER_FULL : fader;
	csp->fader_factor = csp->fader << 4;
}

static void finish_sample(Csp *csp)
{
	const unsigned pos = csp->iram_pos;
	if (loading(csp))
		csp->serial_out = {};
	if (pos)
		csp->iram[pos - 1] = csp->iram[pos - 1 + CSP_IRAM_SIZE];
	else
		memcpy(&csp->iram[CSP_IRAM_SIZE], &csp->iram[0], (CSP_IRAM_SIZE - 1) * sizeof(int32_t));
	csp->iram_pos = (pos - 1) & (CSP_IRAM_SIZE - 1);
	csp->eram_pos = (csp->eram_pos - 1) & (CSP_ERAM_MAX - 1);
	csp->slot = 0;
	csp->parallel_pos = 0;
}

/* ------------------------------------------------------------------ the compiler */

#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

enum { JUMP_NONE, JUMP_ALWAYS, JUMP_IF };
enum { IF_POSITIVE = 1, IF_OVERFLOW, IF_NEGATIVE, IF_ZERO, IF_NOT_NEGATIVE };
enum { EDGE_NONE, EDGE_NODE, EDGE_EXIT };
enum { FACTOR_IMM, FACTOR_CELL, FACTOR_FADER, FACTOR_INTERP, FACTOR_NOT, FACTOR_SHR };
enum { TIER_UNROLLED, TIER_COUNTED, TIER_GENERIC };

constexpr int MAX_NODES = 4096;
constexpr int MAX_GENERIC = 8 * CSP_PROGRAM_SIZE;
constexpr int NODE_CAPACITY = MAX_NODES + MAX_GENERIC;
constexpr int GENERIC_HASH = 2 * MAX_GENERIC;
constexpr int HASH_SIZE = 16384;
constexpr int MAX_RESTARTS = 24;
#define MAX_TRACE CSP_PROGRAM_SIZE
constexpr int VREGS = 6;
#define NO_USE INT32_MIN
#define LIVE_OUT INT32_MAX
constexpr int SLOT_COUNTED = 0xffff;
constexpr int SLOT_FREE = 0xfffe;
constexpr int MAX_STATES = 4 * CSP_PROGRAM_SIZE;
constexpr int STATE_HASH = 2 * MAX_STATES;
constexpr int UNBOUNDED = 0xffff;

typedef struct insn
{
	uint16_t offset;
	uint16_t coefficient;
	uint8_t store;
	uint8_t opcode;
	uint8_t shift;
	uint8_t nibble;
	uint8_t jump;
	uint8_t tested;
	uint8_t condition;
	bool start;
} insn_t;

static insn_t decode(uint32_t word, uint16_t coefficient)
{
	static const uint8_t SHIFT[4] = { 15, 14, 13, 11 };
	insn_t s;
	s.offset = word & 0x1ff;
	s.store = (word >> 9) & 7;
	s.opcode = (word >> 12) & 15;
	s.shift = SHIFT[(word >> 16) & 3];
	s.start = (word >> 19) & 1;
	s.nibble = (word >> 20) & 15;
	s.coefficient = coefficient;
	s.jump = JUMP_NONE;
	s.tested = s.condition = 0;
	if ((s.store == 2 || s.store == 3)
		&& ((s.offset >= CSP_JUMP_A && s.offset < CSP_JUMP_A + 6) || (s.offset >= CSP_JUMP_B && s.offset < CSP_JUMP_B + 6)))
	{
		s.tested = s.offset >= CSP_JUMP_B;
		s.condition = s.offset - (s.tested ? CSP_JUMP_B : CSP_JUMP_A);
		s.jump = s.condition ? JUMP_IF : JUMP_ALWAYS;
	}
	return s;
}

static bool is_special(const insn_t *s) { return s->store == 2 || s->store == 3; }
static bool saturates(const insn_t *s) { return s->store == 3 || s->store >= 6; }
static int destination(int opcode) { return opcode == 1 || opcode == 3 || opcode == 11 || opcode == 13 || opcode == 15; }
static bool replaces(int opcode)
{
	return opcode == 2 || opcode == 3 || opcode == 4 || opcode == 6 || opcode == 8 || opcode == 12 || opcode == 13;
}
static bool is_abs(int opcode) { return opcode == 4 || opcode == 5 || opcode == 8 || opcode == 9; }
static bool is_neg(int opcode) { return opcode == 6 || opcode == 7; }
static bool register_form(const insn_t *s) { return s->opcode >= 12 && (s->coefficient & 7); }
static bool opens_gate(int opcode) { return opcode == 4 || opcode == 5; }
static bool coefficient_free(const insn_t *s) { return s->opcode < 12 && s->jump == JUMP_NONE; }
static int special_source(unsigned offset)
{
	return (offset >= 0x178 && offset <= 0x17f) || (offset >= 0x188 && offset <= 0x18f) || (offset >= 0x1d0 && offset <= 0x1ef);
}

static bool special_writes(unsigned offset)
{
	if (offset >= 0x180 && offset <= 0x18f)
	{
		const unsigned k = offset & 7;
		return k == 2 || k == 3 || k >= 5;
	}
	return offset >= 0x1b0 && offset <= 0x1ef;
}

/* a special store whose operand is its own register's value: not the data memory, a serial input or the read latch */
static bool operand_is_value(unsigned offset)
{
	return offset >= 0x170 && (offset < 0x190 || offset > 0x1af) && offset < 0x1f0;
}

static bool readback_store(const insn_t *s)
{
	return is_special(s) && (s->offset == 0x182 || s->offset == 0x18a);
}

static int64_t product_of(const insn_t *s, int64_t operand, int64_t factor)
{
	int64_t product = operand * factor;
	const bool sign = (operand < 0) != (factor < 0);
	if (is_abs(s->opcode))
		product = sign ? ~product : product;
	else if (is_neg(s->opcode))
	{
		if (!product)
			product = sign ? -(int64_t)0x4000000000 : (int64_t)0x3fffffffff;
		else
			product = (product < 0 ? product : ~product) & 0x3fffffffff;
	}
	product >>= s->shift;
	if (s->opcode == 10 || s->opcode == 11)
		product >>= 15;
	return product;
}

/* ---- the schedule */

/* the gates a node starts with: gate[n] is the byte of gate_sign holding the sign of the gate opened n + 1 slots
 * before it, or NO_GATE */
namespace
{
typedef struct sigma
{
	uint8_t gate[8];
	uint8_t ppos;
	uint8_t pad[3];
} sigma_t;
}

/* the word a node executes, and the next ones already fetched: a taken jump replaces only what is fetched after them */
typedef struct node_key
{
	sigma_t s;
	uint16_t pc;
	uint16_t slot;
	uint16_t fetch[2];
} node_key_t;

typedef struct target
{
	uint16_t pc;
	uint16_t fetch[2];
} target_t;

/* a place in the program with what is already fetched, and the fewest and most words a sample can have run before it */
typedef struct state
{
	target_t at;
	int16_t next[2];
	uint16_t least;
	uint16_t most;
	uint16_t preds;
} state_t;

typedef struct plan
{
	uint8_t blank[6];
	uint8_t blanks;
	uint8_t blank_negative;
	uint8_t reload;
	uint8_t open;
	uint8_t ppos;
} plan_t;

namespace
{
typedef struct edge
{
	uint8_t kind;
	int16_t node;
	target_t to;
} edge_t;
}

typedef struct opinfo
{
	int8_t def;
	int8_t value_src;
	uint8_t factor;
	bool cur;
	bool cond;
	bool constant;
	int64_t product;
	int32_t factor_imm;
} opinfo_t;

typedef struct node
{
	node_key_t key;
	sigma_t after;
	plan_t plan;
	opinfo_t op;
	edge_t next[2];
	int16_t preds;
	int16_t trace;
	bool counted;
	bool generic;
	bool keep_tap;
	bool keep_data;
	sljit_label *label;
} node_t;

typedef struct version
{
	int32_t last;
	int8_t acc;
	int8_t entry;
	int8_t reg;
	bool wide;
} version_t;

typedef struct pending_jump
{
	sljit_jump *jump;
	int node;
} pending_jump_t;

namespace
{
typedef struct stub
{
	sljit_jump *enter;
	sljit_label *back;
	sljit_s32 reg;
} stub_t;
}

namespace
{
typedef struct compile
{
	Csp *csp;
	int budget;
	int delay;
	bool split;
	uint32_t window;
	sigma_t entry;
	uint16_t entry_mask;
	bool entry_generic;
	insn_t insn[CSP_PROGRAM_SIZE];
	uint8_t cell[CSP_PROGRAM_SIZE];
	uint8_t live[CSP_PROGRAM_SIZE];
	uint16_t role[CSP_PROGRAM_SIZE];
	uint8_t tier[CSP_PROGRAM_SIZE];
	int16_t generic_hash[GENERIC_HASH];
	uint16_t per_pc[CSP_PROGRAM_SIZE];
	int16_t hash[HASH_SIZE];
	state_t states[MAX_STATES];
	int16_t state_hash[STATE_HASH];
	int16_t state_at[CSP_PROGRAM_SIZE];
	int16_t queue[MAX_STATES];
	int state_count;
	bool bounded;
	bool track;
	int16_t stack[NODE_CAPACITY];
	node_t nodes[NODE_CAPACITY];
	uint8_t chained[NODE_CAPACITY];
	int count;
	int total;
	int entry_node;

	/* the trace being emitted */
	int16_t trace[MAX_TRACE];
	int trace_length;
	version_t v[6 + MAX_TRACE];
	int versions;
	int16_t def_of[MAX_TRACE];
	int16_t win[2][3];
	int16_t owner[VREGS];

	JitBuilder b;
	pending_jump_t jumps[4 * NODE_CAPACITY];
	int jump_count;
	sljit_jump *returns[4 * NODE_CAPACITY];
	int return_count;
	stub_t stubs[4 * NODE_CAPACITY];
	int stub_count;
} compile_t;
}

static uint16_t gate_mask(const sigma_t *s)
{
	uint16_t mask = 0;
	for (int n = 0; n < 8; n++)
		if (s->gate[n] != NO_GATE)
			mask |= 1 << n;
	return mask;
}

static void advance(const insn_t *s, const sigma_t *in, sigma_t *out, plan_t *p)
{
	*out = *in;
	memset(p, 0, sizeof(*p));
	p->reload = p->open = NO_GATE;
	for (int n = 2; n < 8; n++)
		if (in->gate[n] != NO_GATE)
		{
			if (n >= 4)
				p->blank_negative |= 1 << p->blanks;
			p->blank[p->blanks++] = in->gate[n];
		}
	if (s->store >= 2 && in->gate[2] != NO_GATE)
		p->reload = in->gate[2];
	for (int n = 7; n > 0; n--)
		out->gate[n] = in->gate[n - 1];
	out->gate[0] = NO_GATE;
	if (opens_gate(s->opcode))
	{
		uint8_t used = 0;
		for (int n = 0; n < 7; n++)
			if (in->gate[n] != NO_GATE)
				used |= 1 << in->gate[n];
		uint8_t cell = 0;
		while (used & (1 << cell))
			cell++;
		p->open = out->gate[0] = cell;
	}
	if (s->store == 1)
	{
		p->ppos = out->ppos;
		out->ppos = (out->ppos + 1) % CSP_SC;
	}
}

/* where execution goes after the node's word: the fall-through first, then a jump's target */
static int successors(const compile_t *c, const insn_t *s, const node_key_t *k, target_t next[2])
{
	int n = 0;
	for (int taken = 0; taken < 2; taken++)
	{
		if (taken ? s->jump == JUMP_NONE : s->jump == JUMP_ALWAYS)
			continue;
		const unsigned last = c->delay ? k->fetch[c->delay - 1] : k->pc;
		unsigned fetch = taken ? s->coefficient & 0x3ff : last + 1;
		if (fetch > CSP_PROGRAM_SIZE)
			fetch = CSP_PROGRAM_SIZE;
		target_t *t = &next[n++];
		memset(t, 0, sizeof(*t));
		if (c->delay)
		{
			t->pc = k->fetch[0];
			t->fetch[0] = c->delay == 2 ? k->fetch[1] : (uint16_t)fetch;
			if (c->delay == 2)
				t->fetch[1] = fetch;
		}
		else
			t->pc = fetch;
	}
	return n;
}

static void entry_fetch(const compile_t *c, uint16_t fetch[2])
{
	fetch[0] = c->delay >= 1 ? 1 : 0;
	fetch[1] = c->delay == 2 ? 2 : 0;
}

static uint32_t key_hash(const node_key_t *k)
{
	const uint8_t *p = reinterpret_cast<const uint8_t *>(k);
	uint32_t h = 2166136261u;
	for (size_t n = 0; n < sizeof(*k); n++)
		h = (h ^ p[n]) * 16777619u;
	return h;
}

static int find_node(compile_t *c, const node_key_t *k, bool *added)
{
	uint32_t h = key_hash(k);
	for (;; h++)
	{
		h &= HASH_SIZE - 1;
		const int n = c->hash[h];
		if (n < 0)
			break;
		if (!memcmp(&c->nodes[n].key, k, sizeof(*k)))
		{
			*added = false;
			return n;
		}
	}
	if (c->count >= MAX_NODES)
		return -1;
	node_t *b = &c->nodes[c->count];
	memset(b, 0, sizeof(*b));
	b->key = *k;
	c->hash[h] = c->count;
	*added = true;
	return c->count++;
}

static uint32_t target_hash(const target_t *to)
{
	return ((uint32_t)to->pc * 2654435761u) ^ ((uint32_t)to->fetch[0] * 40503u) ^ ((uint32_t)to->fetch[1] * 97u);
}

static bool same_target(const target_t *a, const target_t *b)
{
	return a->pc == b->pc && a->fetch[0] == b->fetch[0] && a->fetch[1] == b->fetch[1];
}

static bool in_order(const compile_t *c, const target_t *to)
{
	return to->fetch[0] == (c->delay >= 1 ? to->pc + 1 : 0) && to->fetch[1] == (c->delay == 2 ? to->pc + 2 : 0);
}

static int find_state(compile_t *c, const target_t *to, bool add)
{
	const bool plain = in_order(c, to);
	uint32_t h = 0;
	if (plain)
	{
		if (c->state_at[to->pc] >= 0 || !add)
			return c->state_at[to->pc];
	}
	else
		for (h = target_hash(to);; h++)
		{
			h &= STATE_HASH - 1;
			const int n = c->state_hash[h];
			if (n < 0)
				break;
			if (same_target(&c->states[n].at, to))
				return n;
		}
	if (!add || c->state_count >= MAX_STATES)
		return -1;
	state_t *st = &c->states[c->state_count];
	memset(st, 0, sizeof(*st));
	st->at = *to;
	st->next[0] = st->next[1] = -1;
	st->least = UNBOUNDED;
	if (plain)
		c->state_at[to->pc] = c->state_count;
	else
		c->state_hash[h] = c->state_count;
	return c->state_count++;
}

/* every place a sample can reach, ignoring the slot budget, and how many words can have run before it: the most is
 * unbounded behind a loop */
static void bound_slots(compile_t *c)
{
	target_t entry = { 0, { 0, 0 } };
	int head = 0, tail = 0;

	c->bounded = false;
	c->state_count = 0;
	memset(c->state_hash, 0xff, sizeof(c->state_hash));
	memset(c->state_at, 0xff, sizeof(c->state_at));
	entry_fetch(c, entry.fetch);
	c->queue[tail++] = find_state(c, &entry, true);
	c->states[0].least = 0;
	while (head < tail)
	{
		const int index = c->queue[head++];
		node_key_t k;
		target_t next[2];
		memset(&k, 0, sizeof(k));
		k.pc = c->states[index].at.pc;
		k.fetch[0] = c->states[index].at.fetch[0];
		k.fetch[1] = c->states[index].at.fetch[1];
		const int n = successors(c, &c->insn[k.pc], &k, next);
		for (int e = 0; e < n; e++)
		{
			if (next[e].pc >= CSP_PROGRAM_SIZE)
				continue;
			const int to = find_state(c, &next[e], true);
			if (to < 0)
				return;
			if (c->states[to].least == UNBOUNDED)
			{
				c->states[to].least = c->states[index].least + 1;
				c->queue[tail++] = to;
			}
			if (c->states[index].next[0] != to)
			{
				c->states[index].next[e] = to;
				c->states[to].preds++;
			}
		}
	}

	head = tail = 0;
	for (int n = 0; n < c->state_count; n++)
	{
		c->states[n].most = UNBOUNDED;
		if (!c->states[n].preds)
			c->queue[tail++] = n;
	}
	if (tail)
		c->states[c->queue[0]].most = 0;
	while (head < tail)
	{
		state_t *st = &c->states[c->queue[head++]];
		for (int e = 0; e < 2; e++)
		{
			if (st->next[e] < 0)
				continue;
			state_t *to = &c->states[st->next[e]];
			if (to->most == UNBOUNDED || to->most < st->most + 1)
				to->most = st->most + 1;
			if (!--to->preds)
				c->queue[tail++] = st->next[e];
		}
	}
	for (int n = 0; n < c->state_count; n++)
		if (c->states[n].preds)
			c->states[n].most = UNBOUNDED;
	c->bounded = true;
}

/* the slot a node is keyed on: where every way in has run the same number of words, or where the budget cannot end the
 * sample, none */
static uint16_t slot_of(compile_t *c, const node_t *from, int pc, const target_t *to)
{
	if (from->counted || c->tier[pc] == TIER_COUNTED)
		return SLOT_COUNTED;
	if (c->window && readback_store(&c->insn[pc]))
		return from->key.slot == SLOT_FREE ? SLOT_COUNTED : (uint16_t)(from->key.slot + 1);
	const int st = c->bounded ? find_state(c, to, false) : -1;
	const bool safe = st >= 0 && c->states[st].most != UNBOUNDED && c->states[st].most + 1 < c->budget;
	if (from->key.slot == SLOT_FREE)
		return safe ? SLOT_FREE : SLOT_COUNTED;
	if (safe && c->states[st].least != c->states[st].most)
		return SLOT_FREE;
	return from->key.slot + 1;
}

static bool explore(compile_t *c)
{
	node_key_t k;
	bool added;
	int depth = 0;

	memset(c->hash, 0xff, sizeof(c->hash));
	memset(c->per_pc, 0, sizeof(c->per_pc));
	c->count = 0;
	c->entry_generic = c->tier[0] == TIER_GENERIC;
	if (c->entry_generic)
		return true;

	memset(&k, 0, sizeof(k));
	k.s = c->entry;
	entry_fetch(c, k.fetch);
	k.slot = c->tier[0] == TIER_COUNTED ? SLOT_COUNTED : 0;
	c->stack[depth++] = find_node(c, &k, &added);
	c->nodes[0].counted = k.slot == SLOT_COUNTED;
	c->per_pc[0]++;
	while (depth)
	{
		const int index = c->stack[--depth];
		node_t *b = &c->nodes[index];
		const insn_t *s = &c->insn[b->key.pc];
		target_t next[2];
		const int n = successors(c, s, &b->key, next);
		advance(s, &b->key.s, &b->after, &b->plan);
		if (b->counted)
			b->after.ppos = 0;
		for (int e = 0; e < 2; e++)
			b->next[e].kind = EDGE_NONE;
		for (int e = 0; e < n; e++)
		{
			edge_t *edge = &b->next[e];
			const int npc = next[e].pc;
			edge->to = next[e];
			if ((!b->counted && b->key.slot != SLOT_FREE && b->key.slot + 1 >= c->budget) || npc >= CSP_PROGRAM_SIZE)
			{
				edge->kind = EDGE_EXIT;
				continue;
			}
			edge->kind = EDGE_NODE;
			if (c->tier[npc] == TIER_GENERIC)
			{
				edge->node = -1;
				continue;
			}
			k = {};
			k.s = b->after;
			k.pc = npc;
			k.fetch[0] = next[e].fetch[0];
			k.fetch[1] = next[e].fetch[1];
			k.slot = slot_of(c, b, npc, &next[e]);
			if (k.slot == SLOT_COUNTED)
				k.s.ppos = 0;
			const int next = find_node(c, &k, &added);
			if (next < 0)
				return false;
			b = &c->nodes[index];
			edge = &b->next[e];
			edge->node = next;
			if (added)
			{
				c->nodes[next].counted = k.slot == SLOT_COUNTED;
				c->stack[depth++] = next;
				c->per_pc[npc]++;
			}
		}
	}
	return true;
}

/* the node that runs `to` with the sequencer, the gate and the slot counter at run time; -1 when there are too many */
static int generic_node(compile_t *c, const target_t *to, int *depth)
{
	uint32_t h = target_hash(to);
	for (;; h++)
	{
		h &= GENERIC_HASH - 1;
		const int n = c->generic_hash[h];
		if (n < 0)
			break;
		const node_key_t *k = &c->nodes[n].key;
		if (k->pc == to->pc && k->fetch[0] == to->fetch[0] && k->fetch[1] == to->fetch[1])
			return n;
	}
	if (c->total >= NODE_CAPACITY)
		return -1;
	node_t *b = &c->nodes[c->total];
	memset(b, 0, sizeof(*b));
	b->key.pc = to->pc;
	b->key.fetch[0] = to->fetch[0];
	b->key.fetch[1] = to->fetch[1];
	b->counted = true;
	b->generic = true;
	c->generic_hash[h] = c->total;
	c->stack[(*depth)++] = c->total;
	return c->total++;
}

static bool plan_nodes(compile_t *c)
{
	int depth = 0;

	memset(c->tier, TIER_UNROLLED, sizeof(c->tier));
	c->bounded = false;
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
		if (c->insn[pc].jump == JUMP_IF)
		{
			bound_slots(c);
			break;
		}
	for (int restarts = 0; !explore(c); restarts++)
	{
		int worst = -1;
		for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
			if (c->tier[pc] != TIER_GENERIC && (worst < 0 || c->per_pc[pc] > c->per_pc[worst]))
				worst = pc;
		if (restarts >= MAX_RESTARTS || worst < 0)
			memset(c->tier, TIER_GENERIC, sizeof(c->tier));
		else
			c->tier[worst]++;
	}

	memset(c->generic_hash, 0xff, sizeof(c->generic_hash));
	c->total = c->count;
	if (c->entry_generic)
	{
		target_t entry = { 0, { 0, 0 } };
		entry_fetch(c, entry.fetch);
		c->entry_node = generic_node(c, &entry, &depth);
	}
	else
		c->entry_node = 0;
	for (int n = 0; n < c->count; n++)
		for (int e = 0; e < 2; e++)
		{
			edge_t *edge = &c->nodes[n].next[e];
			if (edge->kind == EDGE_NODE && edge->node < 0 && (edge->node = generic_node(c, &edge->to, &depth)) < 0)
				return false;
		}
	while (depth)
	{
		const int index = c->stack[--depth];
		const int pc = c->nodes[index].key.pc;
		target_t next[2];
		const int n = successors(c, &c->insn[pc], &c->nodes[index].key, next);
		for (int e = 0; e < 2; e++)
			c->nodes[index].next[e].kind = EDGE_NONE;
		for (int e = 0; e < n; e++)
		{
			edge_t *edge = &c->nodes[index].next[e];
			edge->to = next[e];
			if (next[e].pc >= CSP_PROGRAM_SIZE)
				edge->kind = EDGE_EXIT;
			else
			{
				edge->kind = EDGE_NODE;
				const int node = generic_node(c, &next[e], &depth);
				if (node < 0)
					return false;
				edge = &c->nodes[index].next[e];
				edge->node = node;
			}
		}
	}

	for (int n = 0; n < c->total; n++)
	{
		node_t *b = &c->nodes[n];
		if (b->next[1].kind != EDGE_NONE && b->next[1].kind == b->next[0].kind
			&& (b->next[1].kind == EDGE_EXIT || b->next[1].node == b->next[0].node))
			b->next[1].kind = EDGE_NONE;
		b->trace = -1;
	}
	for (int n = 0; n < c->total; n++)
		for (int e = 0; e < 2; e++)
			if (c->nodes[n].next[e].kind == EDGE_NODE)
				c->nodes[c->nodes[n].next[e].node].preds++;
	c->nodes[c->entry_node].preds++;
	return true;
}

/* ---- what each instruction does to the accumulators */

static void classify(compile_t *c, node_t *b)
{
	const insn_t *s = &c->insn[b->key.pc];
	opinfo_t *o = &b->op;
	const bool replace = replaces(s->opcode);
	const bool plain = !is_abs(s->opcode) && !is_neg(s->opcode);
	const bool bitset = s->offset == 1 || s->offset == 2;
	const bool gated = b->generic || b->plan.blanks;

	memset(o, 0, sizeof(*o));
	o->value_src = -1;
	if (s->store >= 4)
		o->value_src = s->store & 1;
	else if (is_special(s))
	{
		if (special_writes(s->offset) || operand_is_value(s->offset) || b->generic || b->plan.reload != NO_GATE)
			o->value_src = special_source(s->offset);
		o->cond = s->jump == JUMP_IF;
	}

	o->factor = FACTOR_IMM;
	if (register_form(s))
	{
		switch (s->coefficient & 7)
		{
		case 1: o->factor = FACTOR_FADER; break;
		case 2: case 3: o->factor = FACTOR_INTERP; break;
		case 4: case 5: o->factor = FACTOR_NOT; break;
		default: o->factor = FACTOR_SHR; break;
		}
	}
	else if (coefficient_free(s) && c->cell[b->key.pc])
		o->factor = FACTOR_CELL;
	else
		o->factor_imm = (int16_t)s->coefficient;

	if (o->factor == FACTOR_IMM && plain && o->factor_imm == 0)
	{
		o->constant = true;
		o->product = 0;
	}
	else if (o->factor == FACTOR_IMM && bitset && !gated)
	{
		o->constant = true;
		o->product = product_of(s, s->offset == 1 ? 0x8000 : 0x400000, o->factor_imm);
	}

	o->def = destination(s->opcode);
	o->cur = !replace;
	if (o->constant && o->product == 0 && !replace && !opens_gate(s->opcode))
	{
		o->def = -1;
		o->cur = false;
	}
}

/* ---- the accumulator versions of a trace */

static void use(compile_t *c, int v, int32_t at)
{
	if (c->v[v].last < at)
		c->v[v].last = at;
}

static void window_step(compile_t *c, int i, int def)
{
	for (int n = 0; n < 2; n++)
	{
		c->win[n][2] = c->win[n][1];
		c->win[n][1] = c->win[n][0];
		if (n == def)
			c->win[n][0] = c->def_of[i];
	}
}

static void window_begin(compile_t *c)
{
	for (int n = 0; n < 2; n++)
		for (int k = 0; k < 3; k++)
			c->win[n][k] = n * 3 + k;
}

static void liveness(compile_t *c)
{
	c->versions = 6;
	for (int n = 0; n < 2; n++)
		for (int k = 0; k < 3; k++)
		{
			version_t *v = &c->v[n * 3 + k];
			v->acc = n;
			v->entry = k;
			v->reg = -1;
			v->wide = false;
			v->last = NO_USE;
		}
	window_begin(c);
	for (int i = 0; i < c->trace_length; i++)
	{
		const node_t *b = &c->nodes[c->trace[i]];
		const opinfo_t *o = &b->op;
		if (o->value_src >= 0)
			use(c, c->win[o->value_src][2], 2 * i);
		if (o->cond)
			use(c, c->win[c->insn[b->key.pc].tested][2], 2 * i);
		if (o->def >= 0 && o->cur)
			use(c, c->win[o->def][0], 2 * i);
		c->def_of[i] = -1;
		if (o->def >= 0)
		{
			version_t *v = &c->v[c->versions];
			v->acc = o->def;
			v->entry = -1;
			v->reg = -1;
			v->wide = false;
			v->last = NO_USE;
			c->def_of[i] = (int16_t)c->versions++;
		}
		window_step(c, i, o->def);
		if (b->counted)
			for (int n = 0; n < 2; n++)
				for (int k = 0; k < 3; k++)
					use(c, c->win[n][k], 2 * i + 1);
	}
	for (int n = 0; n < 2; n++)
		for (int k = 0; k < 3; k++)
			use(c, c->win[n][k], LIVE_OUT);
}

/* ---- emitting */

#define CELLW(field) (offsetof(Csp, field))
#define CELL(field) SLJIT_MEM1(SLJIT_S0), CELLW(field)
#define CELL_AT(field, i) SLJIT_MEM1(SLJIT_S0), (OFFSET_AT(Csp, field, i))
#define CELL_AT2(field, i, j) SLJIT_MEM1(SLJIT_S0), (OFFSET_AT2(Csp, field, i, j))
#define R_IRAM SLJIT_S1
#define R_ERAM SLJIT_S2

static const sljit_s32 VREG[VREGS] = { SLJIT_R4, SLJIT_R5, SLJIT_R6, SLJIT_S3, SLJIT_S4, SLJIT_S5 };

static sljit_compiler *cc(compile_t *c) { return c->b.c; }

static void e_mov(compile_t *c, sljit_s32 dst, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(cc(c), SLJIT_MOV, dst, 0, src, srcw);
}

static void e_op2(compile_t *c, sljit_s32 op, sljit_s32 dst, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op2(cc(c), op, dst, 0, a, 0, src, srcw);
}

static void e_load(compile_t *c, sljit_s32 op, sljit_s32 dst, sljit_s32 mem, sljit_sw memw)
{
	sljit_emit_op1(cc(c), op, dst, 0, mem, memw);
}

static void e_store(compile_t *c, sljit_s32 op, sljit_s32 mem, sljit_sw memw, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(cc(c), op, mem, memw, src, srcw);
}

static sljit_jump *e_cmp(compile_t *c, sljit_s32 type, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
{
	return sljit_emit_cmp(cc(c), type, a, 0, src, srcw);
}

static void e_here(compile_t *c, sljit_jump *jump)
{
	if (jump)
		sljit_set_label(jump, sljit_emit_label(cc(c)));
}

static void e_narrow(compile_t *c, sljit_s32 reg)
{
	e_op2(c, SLJIT_SHL, reg, reg, SLJIT_IMM, 40);
	e_op2(c, SLJIT_ASHR, reg, reg, SLJIT_IMM, 40);
}

static void e_wrap(compile_t *c, sljit_s32 reg)
{
	e_op2(c, SLJIT_SHL, reg, reg, SLJIT_IMM, 34);
	e_op2(c, SLJIT_ASHR, reg, reg, SLJIT_IMM, 34);
}

static void e_saturate(compile_t *c, sljit_s32 reg, sljit_s32 tmp)
{
	stub_t *stub = &c->stubs[c->stub_count++];
	e_op2(c, SLJIT_ADD, tmp, reg, SLJIT_IMM, 0x800000);
	sljit_emit_op2(cc(c), SLJIT_LSHR | SLJIT_SET_Z, tmp, 0, tmp, 0, SLJIT_IMM, 24);
	stub->enter = sljit_emit_jump(cc(c), SLJIT_NOT_ZERO);
	stub->back = sljit_emit_label(cc(c));
	stub->reg = reg;
}

static void e_stubs(compile_t *c)
{
	for (int n = 0; n < c->stub_count; n++)
	{
		const stub_t *stub = &c->stubs[n];
		e_here(c, stub->enter);
		e_op2(c, SLJIT_ASHR, stub->reg, stub->reg, SLJIT_IMM, 63);
		e_op2(c, SLJIT_XOR, stub->reg, stub->reg, SLJIT_IMM, 0x7fffff);
		sljit_set_label(sljit_emit_jump(cc(c), SLJIT_JUMP), stub->back);
	}
}


static void e_return(compile_t *c, uint32_t reselect)
{
	e_store(c, SLJIT_MOV32, CELL(reselect), SLJIT_IMM, reselect);
	c->returns[c->return_count++] = sljit_emit_jump(cc(c), SLJIT_JUMP);
}

static void e_goto(compile_t *c, int node)
{
	c->jumps[c->jump_count].jump = sljit_emit_jump(cc(c), SLJIT_JUMP);
	c->jumps[c->jump_count++].node = node;
}

/* ---- the registers holding accumulator versions */

static int ra_alloc(compile_t *c, int v)
{
	for (int r = 0; r < VREGS; r++)
		if (c->owner[r] < 0)
		{
			c->owner[r] = v;
			c->v[v].reg = r;
			return r;
		}
	c->b.failed = true;
	c->v[v].reg = 0;
	return 0;
}

static sljit_s32 ra_get(compile_t *c, int v)
{
	version_t *ver = &c->v[v];
	if (ver->reg < 0)
	{
		const int r = ra_alloc(c, v);
		e_load(c, SLJIT_MOV_S32, VREG[r], CELL_AT2(hist, ver->acc, ver->entry));
	}
	return VREG[ver->reg];
}

/* the version's register, wrapped to the accumulators' 30 bits in place where an add left it wider */
static sljit_s32 ra_get_wrapped(compile_t *c, int v)
{
	const sljit_s32 reg = ra_get(c, v);
	if (c->v[v].wide)
	{
		e_wrap(c, reg);
		c->v[v].wide = false;
	}
	return reg;
}

static void e_value(compile_t *c, sljit_s32 dst, int v, bool saturate)
{
	if (saturate)
	{
		e_mov(c, dst, ra_get_wrapped(c, v), 0);
		e_saturate(c, dst, SLJIT_R3);
	}
	else
	{
		e_mov(c, dst, ra_get(c, v), 0);
		e_narrow(c, dst);
	}
}

static void ra_free_until(compile_t *c, int32_t at, int keep)
{
	for (int r = 0; r < VREGS; r++)
	{
		const int v = c->owner[r];
		if (v >= 0 && v != keep && c->v[v].last <= at)
		{
			c->owner[r] = -1;
			c->v[v].reg = -1;
		}
	}
}

/* the window as it stands into the history cells, without disturbing the registers */
static void e_window_store(compile_t *c)
{
	for (int n = 0; n < 2; n++)
		for (int k = 2; k >= 0; k--)
		{
			const version_t *v = &c->v[c->win[n][k]];
			if (v->entry == k)
				continue;
			if (v->reg >= 0 && v->wide)
			{
				e_mov(c, SLJIT_R2, VREG[v->reg], 0);
				e_wrap(c, SLJIT_R2);
				e_store(c, SLJIT_MOV32, CELL_AT2(hist, n, k), SLJIT_R2, 0);
			}
			else if (v->reg >= 0)
				e_store(c, SLJIT_MOV32, CELL_AT2(hist, n, k), VREG[v->reg], 0);
			else if (v->entry < 0)
				c->b.failed = true;
			else
			{
				e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL_AT2(hist, n, v->entry));
				e_store(c, SLJIT_MOV32, CELL_AT2(hist, n, k), SLJIT_R2, 0);
			}
		}
}

/* ---- the external RAM: each word's part in a transaction is fixed by its distance from the start word */

/* R2 = the word the transaction started at `start` reaches; its address nibbles are read from the program where the host
 * patches them while it runs */
static void e_eram_address(compile_t *c, int start)
{
	const unsigned command = c->insn[start].nibble >> 2;
	uint32_t immediate = 0;
	unsigned live = 0;
	for (int k = 1; k <= 5; k++)
	{
		if (c->live[start + k])
			live |= 1u << (k - 1);
		else
			immediate |= (uint32_t)c->insn[start + k].nibble << ((k - 1) * 4);
	}
	if (command >= 2)
	{
		e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL(tap_latch));
		e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 0xffffc00);
		e_op2(c, SLJIT_LSHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 10);
		if (live & 1)
		{
			e_load(c, SLJIT_MOV_U32, SLJIT_R3, CELL_AT(program, start + 1));
			e_op2(c, SLJIT_LSHR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 20);
			e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 1);
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		}
		else if (immediate & 1)
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 1);
		if (command == 3)
		{
			e_load(c, SLJIT_MOV_U32, SLJIT_R3, CELL(eram_pos));
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		}
	}
	else
	{
		e_load(c, SLJIT_MOV_U32, SLJIT_R2, CELL(eram_pos));
		if (live)
		{
			e_mov(c, SLJIT_R1, SLJIT_IMM, immediate);
			for (int k = 1; k <= 5; k++)
				if (live & (1u << (k - 1)))
				{
					e_load(c, SLJIT_MOV_U32, SLJIT_R3, CELL_AT(program, start + k));
					e_op2(c, SLJIT_LSHR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 20);
					if (k > 1)
						e_op2(c, SLJIT_SHL, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 4 * (k - 1));
					e_op2(c, SLJIT_ADD, SLJIT_R1, SLJIT_R1, SLJIT_R3, 0);
				}
			e_op2(c, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 0x3ffff);
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_R1, 0);
		}
		else
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, immediate & 0x3ffff);
	}
	e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, c->csp->eram_mask);
}

static void e_eram_write(compile_t *c)
{
	e_load(c, SLJIT_MOV_S32, SLJIT_R3, CELL(eram_data));
	if (c->csp->eram_word_mask != -1)
		e_op2(c, SLJIT_AND32, SLJIT_R3, SLJIT_R3, SLJIT_IMM, c->csp->eram_word_mask);
	e_store(c, SLJIT_MOV32, SLJIT_MEM2(R_ERAM, SLJIT_R2), 2, SLJIT_R3, 0);
}

/* whether the word at pc commits a transaction that reads the tap latch (what = 5) or writes the write data (what = 8) */
static bool eram_consumes(const compile_t *c, int pc, int what)
{
	const unsigned role = c->role[pc];
	if (what == 5)
	{
		if (c->split)
			return ((role & (1u << 8)) && (c->insn[pc - 8].nibble >> 2) >= 2) || ((role & (1u << 10)) && (c->insn[pc - 10].nibble >> 2) >= 2);
		return (role & (1u << 9)) && (c->insn[pc - 9].nibble >> 2) >= 2;
	}
	return !c->split && (role & (1u << 10)) && (c->insn[pc - 10].nibble >> 2) == 1;
}

/* a latch the node captures (at +5 or +8 of a transaction) is dead when, on the one way on, another capture replaces it
 * before any commit reads it; a fork, a sample's end or a counted node keep it */
static bool capture_live(const compile_t *c, const node_t *b, int what)
{
	if (eram_consumes(c, b->key.pc, what))
		return true;
	for (int steps = 0; steps < 32; steps++)
	{
		if (b->generic || b->counted || b->next[1].kind != EDGE_NONE || b->next[0].kind != EDGE_NODE)
			return true;
		b = &c->nodes[b->next[0].node];
		if (b->generic || b->counted || eram_consumes(c, b->key.pc, what))
			return true;
		if (c->role[b->key.pc] & (1u << what))
			return false;
	}
	return true;
}

static void e_eram(compile_t *c, const node_t *b)
{
	const int pc = b->key.pc;
	const unsigned role = c->role[pc];
	if (!role)
		return;
	if ((role & (1u << 5)) && b->keep_tap)
	{
		e_load(c, SLJIT_MOV_S32, SLJIT_R3, CELL(tap));
		e_store(c, SLJIT_MOV32, CELL(tap_latch), SLJIT_R3, 0);
	}
	if (c->split)
	{
		for (int k = 8; k <= 10; k += 2)
		{
			if (!(role & (1u << k)))
				continue;
			const sljit_sw half = k == 8 ? 0xfff : 0xfff000;
			e_eram_address(c, pc - k);
			if ((c->insn[pc - k].nibble >> 2) == 1)
			{
				e_load(c, SLJIT_MOV_S32, SLJIT_R3, SLJIT_MEM2(R_ERAM, SLJIT_R2), 2);
				e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, ~half);
				e_load(c, SLJIT_MOV_S32, SLJIT_R1, CELL(eram_write));
				e_op2(c, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, c->csp->eram_word_mask & half);
				e_op2(c, SLJIT_OR, SLJIT_R3, SLJIT_R3, SLJIT_R1, 0);
				e_narrow(c, SLJIT_R3);
				e_store(c, SLJIT_MOV32, SLJIT_MEM2(R_ERAM, SLJIT_R2), 2, SLJIT_R3, 0);
			}
			e_load(c, SLJIT_MOV_S32, SLJIT_R3, SLJIT_MEM2(R_ERAM, SLJIT_R2), 2);
			e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, half);
			e_load(c, SLJIT_MOV_S32, SLJIT_R1, CELL(eram_read));
			e_op2(c, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, ~half);
			e_op2(c, SLJIT_OR, SLJIT_R1, SLJIT_R1, SLJIT_R3, 0);
			e_narrow(c, SLJIT_R1);
			e_store(c, SLJIT_MOV32, CELL(eram_read), SLJIT_R1, 0);
		}
		return;
	}
	if ((role & (1u << 8)) && b->keep_data)
	{
		e_load(c, SLJIT_MOV_S32, SLJIT_R3, CELL(eram_write));
		e_store(c, SLJIT_MOV32, CELL(eram_data), SLJIT_R3, 0);
	}
	const bool read = (role & (1u << 9)) && (c->insn[pc - 9].nibble >> 2) != 1;
	const bool write = (role & (1u << 10)) && (c->insn[pc - 10].nibble >> 2) == 1;
	if (read)
	{
		e_eram_address(c, pc - 9);
		if (write)
			e_eram_write(c);
		e_load(c, SLJIT_MOV_S32, SLJIT_R3, SLJIT_MEM2(R_ERAM, SLJIT_R2), 2);
		e_store(c, SLJIT_MOV32, CELL(eram_read), SLJIT_R3, 0);
	}
	else if (write)
	{
		e_eram_address(c, pc - 10);
		e_eram_write(c);
	}
}

/* ---- the gates */

/* dst nonzero when a gate blanks the node's slot; tmp is clobbered */
static void e_blank_flag(compile_t *c, const node_t *b, sljit_s32 dst, sljit_s32 tmp)
{
	if (b->generic)
	{
		e_load(c, SLJIT_MOV_U16, dst, CELL(gate_negative));
		e_load(c, SLJIT_MOV_U16, tmp, CELL(gate_open));
		e_op2(c, SLJIT_XOR, dst, dst, SLJIT_IMM, 0x0c);
		e_op2(c, SLJIT_AND, dst, dst, tmp, 0);
		e_op2(c, SLJIT_AND, dst, dst, SLJIT_IMM, 0xfc);
		return;
	}
	for (int n = 0; n < b->plan.blanks; n++)
	{
		const sljit_s32 r = n ? tmp : dst;
		e_load(c, SLJIT_MOV_U8, r, CELL_AT(gate_sign, b->plan.blank[n]));
		if (!(b->plan.blank_negative & (1 << n)))
			e_op2(c, SLJIT_XOR, r, r, SLJIT_IMM, 1);
		if (n)
			e_op2(c, SLJIT_OR, dst, dst, tmp, 0);
	}
}

/* the compiled gates of `s` into the masks the generic nodes and the next pass take */
static void e_gates_to_masks(compile_t *c, const sigma_t *s)
{
	e_store(c, SLJIT_MOV_U16, CELL(gate_open), SLJIT_IMM, gate_mask(s));
	e_mov(c, SLJIT_R2, SLJIT_IMM, 0);
	for (int n = 0; n < 8; n++)
		if (s->gate[n] != NO_GATE)
		{
			e_load(c, SLJIT_MOV_U8, SLJIT_R3, CELL_AT(gate_sign, s->gate[n]));
			if (n)
				e_op2(c, SLJIT_SHL, SLJIT_R3, SLJIT_R3, SLJIT_IMM, n);
			e_op2(c, SLJIT_OR, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		}
	e_store(c, SLJIT_MOV_U16, CELL(gate_negative), SLJIT_R2, 0);
}

/* ---- the multiplier */

/* p = the product after the scaler, from the operand in R0 */
static void e_product(compile_t *c, sljit_s32 p, const insn_t *s, int pc, const opinfo_t *o)
{
	const int n = s->coefficient & 1;
	sljit_s32 factor = SLJIT_IMM;
	sljit_sw factorw = o->factor_imm;

	switch (o->factor)
	{
	case FACTOR_CELL:
		e_load(c, SLJIT_MOV_S16, SLJIT_R2, CELL_AT(coefficient, pc));
		factor = SLJIT_R2;
		factorw = 0;
		break;
	case FACTOR_FADER:
		e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL(fader_factor));
		factor = SLJIT_R2;
		factorw = 0;
		break;
	case FACTOR_INTERP:
		e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL_AT(multiplier, n));
		e_op2(c, SLJIT_ASHR, SLJIT_R3, SLJIT_R2, SLJIT_IMM, 63);
		e_op2(c, SLJIT_XOR, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		e_op2(c, SLJIT_XOR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, -1);
		e_op2(c, SLJIT_ASHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 8);
		e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 0x8000);
		e_op2(c, SLJIT_SUB, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		e_op2(c, SLJIT_MUL, p, SLJIT_R0, SLJIT_R2, 0);
		e_op2(c, SLJIT_XOR, p, p, SLJIT_R3, 0);
		e_op2(c, SLJIT_SUB, p, p, SLJIT_R3, 0);
		break;
	case FACTOR_NOT:
	case FACTOR_SHR:
		e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL_AT(multiplier, n));
		e_op2(c, SLJIT_ASHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 8);
		if (o->factor == FACTOR_NOT)
			e_op2(c, SLJIT_XOR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, -1);
		factor = SLJIT_R2;
		factorw = 0;
		break;
	}

	if (is_neg(s->opcode))
	{
		sljit_jump *zero, *done;
		if (factor == SLJIT_IMM)
			e_mov(c, SLJIT_R2, SLJIT_IMM, factorw);
		e_op2(c, SLJIT_MUL, p, SLJIT_R0, SLJIT_R2, 0);
		zero = e_cmp(c, SLJIT_EQUAL, p, SLJIT_IMM, 0);
		e_op2(c, SLJIT_ASHR, SLJIT_R3, p, SLJIT_IMM, 63);
		e_op2(c, SLJIT_XOR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, -1);
		e_op2(c, SLJIT_XOR, p, p, SLJIT_R3, 0);
		e_op2(c, SLJIT_AND, p, p, SLJIT_IMM, 0x3fffffffff);
		done = sljit_emit_jump(cc(c), SLJIT_JUMP);
		e_here(c, zero);
		e_op2(c, SLJIT_XOR, p, SLJIT_R0, SLJIT_R2, 0);
		e_op2(c, SLJIT_ASHR, p, p, SLJIT_IMM, 63);
		e_op2(c, SLJIT_XOR, p, p, SLJIT_IMM, 0x3fffffffff);
		e_here(c, done);
	}
	else if (o->factor != FACTOR_INTERP)
	{
		e_op2(c, SLJIT_MUL, p, SLJIT_R0, factor, factorw);
		if (is_abs(s->opcode))
		{
			if (factor == SLJIT_IMM)
			{
				e_op2(c, SLJIT_ASHR, SLJIT_R3, SLJIT_R0, SLJIT_IMM, 63);
				if (factorw < 0)
					e_op2(c, SLJIT_XOR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, -1);
			}
			else
			{
				e_op2(c, SLJIT_XOR, SLJIT_R3, SLJIT_R0, factor, 0);
				e_op2(c, SLJIT_ASHR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 63);
			}
			e_op2(c, SLJIT_XOR, p, p, SLJIT_R3, 0);
		}
	}

	e_op2(c, SLJIT_ASHR, p, p, SLJIT_IMM, s->shift + ((s->opcode == 10 || s->opcode == 11) ? 15 : 0));
}

/* the sample ends after this node: the gates it leaves open, and whether they are the ones compiled for */
static void e_exit(compile_t *c, const node_t *b)
{
	if (b->generic)
	{
		e_store(c, SLJIT_MOV_U8, CELL(gate_masks), SLJIT_IMM, 1);
		e_return(c, c->entry_generic ? 0 : 1);
		return;
	}
	uint64_t cells = 0;
	for (int n = 0; n < 8; n++)
		cells |= (uint64_t)b->after.gate[n] << (8 * n);
	e_mov(c, SLJIT_R2, SLJIT_IMM, cells);
	e_store(c, SLJIT_MOV, CELL(gate_exit), SLJIT_R2, 0);
	e_store(c, SLJIT_MOV_U8, CELL(gate_masks), SLJIT_IMM, 0);
	e_return(c, gate_mask(&b->after) == c->entry_mask ? 0 : 1);
}

/* ---- one step */

static void e_readback(compile_t *c, const node_t *b)
{
	sljit_jump *late = nullptr, *done = nullptr;
	e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R1, SLJIT_IMM, 0xffffff);
	e_store(c, SLJIT_MOV32, CELL(readback), SLJIT_R2, 0);
	if (c->window && !b->counted && b->key.slot != SLOT_FREE && b->key.slot >= c->window)
	{
		e_store(c, SLJIT_MOV_U8, CELL(readback_pending), SLJIT_IMM, 1);
		return;
	}
	if (c->window && b->counted)
	{
		e_load(c, SLJIT_MOV_U32, SLJIT_R3, CELL(slot));
		late = e_cmp(c, SLJIT_GREATER_EQUAL, SLJIT_R3, SLJIT_IMM, c->window);
	}
	e_store(c, SLJIT_MOV32, CELL(host_read), SLJIT_R2, 0);
	e_store(c, SLJIT_MOV32, CELL(readback_visible), SLJIT_R2, 0);
	if (late)
	{
		done = sljit_emit_jump(cc(c), SLJIT_JUMP);
		e_here(c, late);
		e_store(c, SLJIT_MOV_U8, CELL(readback_pending), SLJIT_IMM, 1);
		e_here(c, done);
	}
}

static void e_step(compile_t *c, int i)
{
	node_t *b = &c->nodes[c->trace[i]];
	const int pc = b->key.pc;
	const insn_t *s = &c->insn[pc];
	const opinfo_t *o = &b->op;
	const unsigned offset = s->offset;
	const sljit_sw at = (sljit_sw)offset * 4;
	const bool saturate = saturates(s);
	const bool blanks = b->generic || b->plan.blanks;
	const bool special_product = is_abs(s->opcode) || is_neg(s->opcode);
	bool operand_known = false;
	sljit_sw operand_imm = 0;
	sljit_s32 operand = SLJIT_R0;
	sljit_s32 stored = 0;

	e_eram(c, b);

	switch (s->store)
	{
	case 0:
		if (offset != 1 && offset != 2)
			e_load(c, SLJIT_MOV_S32, SLJIT_R0, SLJIT_MEM1(R_IRAM), at);
		break;
	case 1:
		if (b->counted)
		{
			e_load(c, SLJIT_MOV_U8, SLJIT_R2, CELL(parallel_pos));
			e_op2(c, SLJIT_ADD, SLJIT_R3, SLJIT_S0, SLJIT_IMM, CELLW(parallel_in));
			e_load(c, SLJIT_MOV_S32, SLJIT_R0, SLJIT_MEM2(SLJIT_R3, SLJIT_R2), 2);
			e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 1);
			e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, CSP_SC - 1);
			e_store(c, SLJIT_MOV_U8, CELL(parallel_pos), SLJIT_R2, 0);
		}
		else
			e_load(c, SLJIT_MOV_S32, SLJIT_R0, CELL_AT(parallel_in, b->plan.ppos));
		e_store(c, SLJIT_MOV32, SLJIT_MEM1(R_IRAM), at, SLJIT_R0, 0);
		break;
	case 2:
	case 3:
	{
		const int src = o->value_src;
		if (src >= 0)
		{
			e_value(c, SLJIT_R1, c->win[src][2], saturate);
			stored = SLJIT_R1;
		}
		if (offset >= 0x180 && offset <= 0x18f)
			switch (offset & 7)
			{
			case 2:
				e_readback(c, b);
				break;
			case 3:
				e_store(c, SLJIT_MOV32, CELL(eram_write), SLJIT_R1, 0);
				break;
			case 5:
				e_op2(c, SLJIT_AND, SLJIT_R2, ra_get_wrapped(c, c->win[src][2]), SLJIT_IMM, ~(sljit_sw)0xffffff);
				e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R1, SLJIT_IMM, 0xffffff);
				e_op2(c, SLJIT_OR, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
				e_store(c, SLJIT_MOV32, CELL(tap), SLJIT_R2, 0);
				e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R1, SLJIT_IMM, 0x3ff);
				e_op2(c, SLJIT_SHL, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 13);
				e_store(c, SLJIT_MOV32, CELL(multiplier[0]), SLJIT_R2, 0);
				e_store(c, SLJIT_MOV32, CELL(multiplier[1]), SLJIT_R1, 0);
				break;
			case 6:
				e_store(c, SLJIT_MOV32, CELL(multiplier[0]), SLJIT_R1, 0);
				break;
			case 7:
				e_store(c, SLJIT_MOV32, CELL(multiplier[1]), SLJIT_R1, 0);
				break;
			}
		else if (offset >= 0x1b0 && offset <= 0x1ef)
			e_store(c, SLJIT_MOV32, CELL_AT(serial_out, (offset - 0x1b0) & 31), SLJIT_R1, 0);

		if (offset < 0x170)
		{
			if (offset != 1 && offset != 2)
				e_load(c, SLJIT_MOV_S32, SLJIT_R0, SLJIT_MEM1(R_IRAM), at);
		}
		else if (offset >= 0x190 && offset <= 0x1af)
			e_load(c, SLJIT_MOV_S32, SLJIT_R0, CELL_AT(serial_in, offset - 0x190));
		else if (offset >= 0x1f0)
		{
			e_load(c, SLJIT_MOV_S32, SLJIT_R0, CELL(eram_read));
			e_store(c, SLJIT_MOV32, SLJIT_MEM1(R_IRAM), at, SLJIT_R0, 0);
		}
		else if (s->jump == JUMP_IF && s->condition == IF_OVERFLOW && saturate)
			e_value(c, SLJIT_R0, c->win[src][2], false);
		else
			operand = SLJIT_R1;

		if (o->cond)
		{
			const int tested = c->win[s->tested][2];
			sljit_s32 v = (s->condition == IF_OVERFLOW || s->store == 3) ? ra_get_wrapped(c, tested) : ra_get(c, tested);
			sljit_s32 type, set;
			if (s->condition == IF_OVERFLOW)
			{
				e_op2(c, SLJIT_ADD, SLJIT_R2, v, SLJIT_IMM, 0x800000);
				sljit_emit_op2(cc(c), SLJIT_LSHR | SLJIT_SET_Z, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 24);
				type = SLJIT_NOT_ZERO;
			}
			else
			{
				if (s->store == 2)
				{
					e_mov(c, SLJIT_R2, v, 0);
					e_narrow(c, SLJIT_R2);
					v = SLJIT_R2;
				}
				switch (s->condition)
				{
				case IF_POSITIVE: type = SLJIT_SIG_GREATER; set = SLJIT_SET_SIG_GREATER; break;
				case IF_NEGATIVE: type = SLJIT_SIG_LESS; set = SLJIT_SET_SIG_LESS; break;
				case IF_ZERO: type = SLJIT_EQUAL; set = SLJIT_SET_Z; break;
				default: type = SLJIT_SIG_GREATER_EQUAL; set = SLJIT_SET_SIG_GREATER_EQUAL; break;
				}
				sljit_emit_op2u(cc(c), SLJIT_SUB | set, v, 0, SLJIT_IMM, 0);
			}
			sljit_emit_op_flags(cc(c), SLJIT_MOV32, CELL(condition), type);
		}
		break;
	}
	default:
		e_value(c, SLJIT_R0, c->win[s->store & 1][2], saturate);
		e_store(c, SLJIT_MOV32, SLJIT_MEM1(R_IRAM), at, SLJIT_R0, 0);
		stored = SLJIT_R0;
		break;
	}

	if (offset == 1 || offset == 2)
	{
		operand_known = true;
		operand_imm = offset == 1 ? 0x8000 : 0x400000;
	}

	/* a store three slots after a gate gives the gate its own value's sign */
	if (b->generic && stored)
	{
		sljit_jump *none;
		e_load(c, SLJIT_MOV_U16, SLJIT_R2, CELL(gate_open));
		sljit_emit_op2u(cc(c), SLJIT_AND | SLJIT_SET_Z, SLJIT_R2, 0, SLJIT_IMM, 4);
		none = sljit_emit_jump(cc(c), SLJIT_ZERO);
		e_op2(c, SLJIT_LSHR, SLJIT_R3, stored, SLJIT_IMM, 63);
		e_op2(c, SLJIT_SHL, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 2);
		e_load(c, SLJIT_MOV_U16, SLJIT_R2, CELL(gate_negative));
		e_op2(c, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, ~(sljit_sw)4);
		e_op2(c, SLJIT_OR, SLJIT_R2, SLJIT_R2, SLJIT_R3, 0);
		e_store(c, SLJIT_MOV_U16, CELL(gate_negative), SLJIT_R2, 0);
		e_here(c, none);
	}
	else if (b->plan.reload != NO_GATE)
	{
		e_op2(c, SLJIT_LSHR, SLJIT_R2, stored, SLJIT_IMM, 63);
		e_store(c, SLJIT_MOV_U8, CELL_AT(gate_sign, b->plan.reload), SLJIT_R2, 0);
	}

	if (blanks)
	{
		if (operand_known)
			e_mov(c, SLJIT_R0, SLJIT_IMM, operand_imm);
		else if (operand != SLJIT_R0)
			e_mov(c, SLJIT_R0, operand, 0);
		operand = SLJIT_R0;
		operand_known = false;
		if (!special_product)
		{
			e_blank_flag(c, b, SLJIT_R2, SLJIT_R3);
			sljit_emit_op2u(cc(c), SLJIT_SUB | SLJIT_SET_Z, SLJIT_R2, 0, SLJIT_IMM, 0);
			sljit_emit_select(cc(c), SLJIT_NOT_ZERO, SLJIT_R0, SLJIT_IMM, 0, SLJIT_R0);
		}
	}

	/* the product, and the accumulator it lands in */
	const bool opens = opens_gate(s->opcode);
	const int nv = c->def_of[i];
	const bool keep = nv >= 0 && c->v[nv].last != NO_USE;
	int cur = -1;
	sljit_s32 cur_reg = 0;
	if (o->def >= 0 && o->cur && (keep || opens))
	{
		cur = c->win[o->def][0];
		cur_reg = ra_get(c, cur);
	}
	ra_free_until(c, 2 * i, cur);

	if (o->def >= 0 && (keep || opens))
	{
		sljit_s32 dst, p;
		bool reuse = false;
		if (!keep)
			dst = SLJIT_R1;
		else if (cur >= 0 && c->v[cur].last <= 2 * i)
		{
			reuse = true;
			dst = cur_reg;
			c->owner[c->v[cur].reg] = nv;
			c->v[nv].reg = c->v[cur].reg;
			c->v[cur].reg = -1;
		}
		else
			dst = VREG[ra_alloc(c, nv)];

		if (o->constant)
		{
			if (cur < 0)
				e_mov(c, dst, SLJIT_IMM, o->product);
			else
				e_op2(c, SLJIT_ADD, dst, cur_reg, SLJIT_IMM, o->product);
		}
		else
		{
			if (operand_known)
				e_mov(c, SLJIT_R0, SLJIT_IMM, operand_imm);
			else if (operand != SLJIT_R0)
				e_mov(c, SLJIT_R0, operand, 0);
			p = reuse ? SLJIT_R1 : dst;
			e_product(c, p, s, pc, o);
			if (blanks && special_product)
			{
				/* blanked, the operand's magnitude and the coefficient are zero and its sign stays */
				e_op2(c, SLJIT_ASHR, SLJIT_R2, SLJIT_R0, SLJIT_IMM, 63);
				if (is_neg(s->opcode))
				{
					e_op2(c, SLJIT_XOR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 0x3fffffffff);
					e_op2(c, SLJIT_ASHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, s->shift);
				}
				e_blank_flag(c, b, SLJIT_R3, SLJIT_R0);
				sljit_emit_op2u(cc(c), SLJIT_SUB | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, 0);
				sljit_emit_select(cc(c), SLJIT_NOT_ZERO, p, SLJIT_R2, 0, p);
			}
			if (cur >= 0)
				e_op2(c, SLJIT_ADD, dst, cur_reg, p, 0);
		}
		if (cur >= 0 && keep)
			c->v[nv].wide = true;
		if (opens)
		{
			e_op2(c, SLJIT_SHL, SLJIT_R2, dst, SLJIT_IMM, 34);
			e_op2(c, SLJIT_LSHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 63);
			if (!b->generic)
				e_store(c, SLJIT_MOV_U8, CELL_AT(gate_sign, b->plan.open), SLJIT_R2, 0);
		}
	}
	if (cur >= 0 && c->v[cur].reg >= 0 && c->v[cur].last <= 2 * i)
	{
		c->owner[c->v[cur].reg] = -1;
		c->v[cur].reg = -1;
	}

	if (b->generic)
	{
		e_load(c, SLJIT_MOV_U16, SLJIT_R3, CELL(gate_open));
		e_op2(c, SLJIT_SHL, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 1);
		if (opens)
			e_op2(c, SLJIT_OR, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 1);
		e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 0xff);
		e_store(c, SLJIT_MOV_U16, CELL(gate_open), SLJIT_R3, 0);
		e_load(c, SLJIT_MOV_U16, SLJIT_R3, CELL(gate_negative));
		e_op2(c, SLJIT_SHL, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 1);
		if (opens)
			e_op2(c, SLJIT_OR, SLJIT_R3, SLJIT_R3, SLJIT_R2, 0);
		e_op2(c, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 0xff);
		e_store(c, SLJIT_MOV_U16, CELL(gate_negative), SLJIT_R3, 0);
	}

	window_step(c, i, o->def);

	if (b->counted)
	{
		sljit_jump *more;
		e_load(c, SLJIT_MOV_U32, SLJIT_R2, CELL(slot));
		e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 1);
		e_store(c, SLJIT_MOV32, CELL(slot), SLJIT_R2, 0);
		more = e_cmp(c, SLJIT_NOT_EQUAL, SLJIT_R2, SLJIT_IMM, c->budget);
		e_window_store(c);
		e_exit(c, b);
		e_here(c, more);
	}
}

/* ---- traces: chains of nodes with one way in and one way out, one register allocation each */

static void e_edge(compile_t *c, const node_t *from, const edge_t *edge)
{
	if (edge->kind == EDGE_EXIT)
	{
		e_exit(c, from);
		return;
	}
	const node_t *to = &c->nodes[edge->node];
	if (!from->generic && to->generic)
		e_gates_to_masks(c, &from->after);
	if (!from->counted && to->counted)
		e_store(c, SLJIT_MOV_U8, CELL(parallel_pos), SLJIT_IMM, from->after.ppos);
	if (!from->counted && from->key.slot != SLOT_FREE && (to->counted || (c->track && to->key.slot == SLOT_FREE)))
		e_store(c, SLJIT_MOV32, CELL(slot), SLJIT_IMM, from->key.slot + 1);
	e_goto(c, edge->node);
}

static bool continues(const compile_t *c, const node_t *b)
{
	return b->next[1].kind == EDGE_NONE && b->next[0].kind == EDGE_NODE && c->chained[b->next[0].node];
}

static void e_trace(compile_t *c, int head, int id)
{
	c->trace_length = 0;
	for (int n = head;; n = c->nodes[n].next[0].node)
	{
		c->nodes[n].trace = id;
		c->trace[c->trace_length++] = n;
		if (!continues(c, &c->nodes[n]) || c->trace_length >= MAX_TRACE)
			break;
	}

	liveness(c);
	window_begin(c);
	std::ranges::fill(c->owner, -1);

	c->nodes[head].label = sljit_emit_label(cc(c));
	for (int i = 0; i < c->trace_length; i++)
		e_step(c, i);

	const node_t *last = &c->nodes[c->trace[c->trace_length - 1]];
	if (c->track && last->key.slot == SLOT_FREE)
	{
		e_load(c, SLJIT_MOV_U32, SLJIT_R2, CELL(slot));
		e_op2(c, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_IMM, c->trace_length);
		e_store(c, SLJIT_MOV32, CELL(slot), SLJIT_R2, 0);
	}
	e_window_store(c);
	if (last->next[1].kind != EDGE_NONE)
	{
		sljit_jump *taken;
		e_load(c, SLJIT_MOV_S32, SLJIT_R2, CELL(condition));
		taken = e_cmp(c, SLJIT_NOT_EQUAL, SLJIT_R2, SLJIT_IMM, 0);
		e_edge(c, last, &last->next[0]);
		e_here(c, taken);
		e_edge(c, last, &last->next[1]);
	}
	else
		e_edge(c, last, &last->next[0]);
}

static void e_prologue(compile_t *c)
{
	e_load(c, SLJIT_MOV_U16, SLJIT_R0, CELL(iram_pos));
	e_op2(c, SLJIT_SHL, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 2);
	e_op2(c, SLJIT_ADD, R_IRAM, SLJIT_S0, SLJIT_R0, 0);
	e_op2(c, SLJIT_ADD, R_IRAM, R_IRAM, SLJIT_IMM, CELLW(iram));
	sljit_emit_op1(cc(c), SLJIT_MOV_P, R_ERAM, 0, CELL(eram));
}

static uint32_t program_key(const Csp *csp, uint64_t *key)
{
	uint32_t hash = 2166136261u;
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
	{
		insn_t s = decode(csp->program[pc], csp->coefficient[pc]);
		const bool cell = csp->patched[pc] && coefficient_free(&s);
		const bool live = csp->nibble_patched[pc] && !(csp->program[pc] & START);
		key[pc] = (live ? (csp->program[pc] & ~NIBBLE) | (uint64_t)1 << 25 : csp->program[pc])
			| (cell ? (uint64_t)1 << 24 : (uint64_t)csp->coefficient[pc] << 32);
		hash = (hash ^ (uint32_t)key[pc] ^ (uint32_t)(key[pc] >> 29)) * 16777619u;
	}
	key[CSP_PROGRAM_SIZE] = csp->budget | (uint64_t)(csp->readback_window & 0x7ff) << 11 | (uint64_t)((csp->configuration & DRAM_12BIT) != 0) << 22
		| (uint64_t)(uint32_t)csp->eram_word_mask << 32;
	return (hash ^ (uint32_t)key[CSP_PROGRAM_SIZE]) * 16777619u;
}

static bool compile_variant(Csp *csp, const Csp::Entry *entry, int into)
{
	Csp::Variant *variant = &csp->variant[into];
	std::unique_ptr<compile_t> owned(new (std::nothrow) compile_t);
	compile_t *c = owned.get();
	int traces = 0;

	if (!c)
		return false;
	c->csp = csp;
	c->budget = csp->budget;
	c->delay = CSP_DELAY_SLOTS;
	c->split = (csp->configuration & DRAM_12BIT) != 0;
	c->window = csp->readback_window;
	c->jump_count = c->return_count = c->stub_count = 0;
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
	{
		c->insn[pc] = decode(csp->program[pc], csp->coefficient[pc]);
		c->cell[pc] = csp->patched[pc] && coefficient_free(&c->insn[pc]);
		c->live[pc] = csp->nibble_patched[pc] && !c->insn[pc].start;
		c->role[pc] = 0;
	}
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
		if (c->insn[pc].start)
			for (int k = 1; k <= 10 && pc + k < CSP_PROGRAM_SIZE; k++)
				c->role[pc + k] |= 1 << k;
	c->entry = {};
	memset(c->entry.gate, NO_GATE, sizeof(c->entry.gate));
	for (int n = 0; n < 8; n++)
		if (entry->gate_open & (1 << n))
			c->entry.gate[n] = n;
	c->entry_mask = entry->gate_open;

	if (!plan_nodes(c))
		return false;
	c->track = false;
	for (int n = 0; n < c->total; n++)
	{
		node_t *b = &c->nodes[n];
		classify(c, b);
		c->track |= b->counted;
		b->keep_tap = (c->role[b->key.pc] & (1u << 5)) && capture_live(c, b, 5);
		b->keep_data = (c->role[b->key.pc] & (1u << 8)) && capture_live(c, b, 8);
	}

	csp->jit->free(&variant->code);
	if (!c->b.begin(7, 6))
		return false;
	std::ranges::fill(c->chained, 0);
	for (int n = 0; n < c->total; n++)
	{
		const node_t *b = &c->nodes[n];
		if (b->next[1].kind == EDGE_NONE && b->next[0].kind == EDGE_NODE)
		{
			const node_t *to = &c->nodes[b->next[0].node];
			if (to->preds == 1 && to->generic == b->generic && to->counted == b->counted
				&& (to->key.slot == SLOT_FREE) == (b->key.slot == SLOT_FREE) && b->next[0].node != c->entry_node)
				c->chained[b->next[0].node] = 1;
		}
	}

	e_prologue(c);
	e_trace(c, c->entry_node, traces++);
	for (int n = 0; n < c->total; n++)
		if (!c->chained[n] && c->nodes[n].trace < 0)
			e_trace(c, n, traces++);
	for (int n = 0; n < c->total; n++)
		if (c->nodes[n].trace < 0)
			e_trace(c, n, traces++);
	e_stubs(c);
	sljit_label *done = sljit_emit_label(cc(c));
	for (int n = 0; n < c->return_count; n++)
		sljit_set_label(c->returns[n], done);
	for (int n = 0; n < c->jump_count; n++)
		sljit_set_label(c->jumps[n].jump, c->nodes[c->jumps[n].node].label);

	variant->blocks = csp->blocks = c->count;
	variant->generic_blocks = csp->generic_blocks = c->total - c->count;
	csp->counted_blocks = 0;
	for (int n = 0; n < c->count; n++)
		csp->counted_blocks += c->nodes[n].counted;
	variant->entry = *entry;
	variant->any = c->entry_generic;
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
	{
		csp->cell[pc] = c->cell[pc];
		csp->nibble_cell[pc] = c->live[pc];
	}
	const bool ok = c->b.end(csp->jit, &variant->code) != nullptr;
	if (ok)
		csp->compiles++;
	return ok;
}

#else

static uint32_t program_key(const Csp *csp, uint64_t *key)
{
	memset(key, 0, KEY_WORDS * sizeof(uint64_t));
	return 0;
}

static bool compile_variant(Csp *csp, const Csp::Entry *entry, int into)
{
	return false;
}

#endif

static Csp::Entry current_entry(const Csp *csp)
{
	Csp::Entry k;
	k = {};
	k.gate_open = csp->gate_open;
	return k;
}

static int pick_variant(Csp *csp)
{
	Csp::Entry entry = current_entry(csp);
	const int base = csp->set * CSP_VARIANTS;
	int free_slot = -1, oldest = -1;
	for (int n = base; n < base + CSP_VARIANTS; n++)
	{
		Csp::Variant *v = &csp->variant[n];
		if (!v->code.entry)
		{
			if (free_slot < 0)
				free_slot = n;
			continue;
		}
		if (v->any || !memcmp(&v->entry, &entry, sizeof(entry)))
			return n;
		if (oldest < 0 || v->age < csp->variant[oldest].age)
			oldest = n;
	}
	const int into = free_slot >= 0 ? free_slot : oldest;
	csp->jit->free(&csp->variant[into].code);
	if (!compile_variant(csp, &entry, into))
		return -1;
	return into;
}

static void select_program(Csp *csp)
{
	const uint32_t hash = program_key(csp, csp->key);
	int set = -1, oldest = 0;
	for (int n = 0; n < CSP_PROGRAMS; n++)
	{
		if (csp->key_age[n] && csp->key_hash[n] == hash
			&& !memcmp(&csp->keys[n * KEY_WORDS], csp->key, KEY_WORDS * sizeof(uint64_t)))
		{
			set = n;
			break;
		}
		if (csp->key_age[n] < csp->key_age[oldest])
			oldest = n;
	}
	if (set < 0)
	{
		set = oldest;
		for (int n = set * CSP_VARIANTS; n < (set + 1) * CSP_VARIANTS; n++)
			csp->jit->free(&csp->variant[n].code);
		memcpy(&csp->keys[set * KEY_WORDS], csp->key, KEY_WORDS * sizeof(uint64_t));
		csp->key_hash[set] = hash;
	}
	csp->key_age[set] = ++csp->clock;
	for (int pc = 0; pc < CSP_PROGRAM_SIZE; pc++)
	{
		csp->cell[pc] = (csp->key[pc] >> 24) & 1;
		csp->nibble_cell[pc] = (csp->key[pc] >> 25) & 1;
	}
	if (set != csp->set)
	{
		csp->set = set;
		csp->live = -1;
	}
}

void Csp::run_sample(unsigned slots)
{
	const bool written = load_written;
	load_written = false;
	if (held(this) || !slots)
		return;
	start_sample(this);
	if (loading(this) && written)
	{
		serial_out = {};
		return;
	}
	if (slots > CSP_PROGRAM_SIZE)
		slots = CSP_PROGRAM_SIZE;
	if (dirty || slots != budget)
	{
		dirty = false;
		budget = slots;
		select_program(this);
	}
	if (live < 0)
		live = pick_variant(this);
	if (live >= 0)
	{
		Variant *v = &variant[live];
		v->age = ++clock;
		if (gate_open)
			for (int n = 0; n < 8; n++)
				gate_sign[n] = (gate_negative >> n) & 1;
		((SampleFn)v->code.entry)(this);
		if (!gate_masks && gate_exit == ~(uint64_t)0)
			gate_open = gate_negative = 0;
		else if (!gate_masks)
		{
			uint16_t open = 0, negative = 0;
			for (int n = 0; n < 8; n++)
			{
				const uint8_t at = gate_exit >> (8 * n);
				if (at != NO_GATE)
				{
					open |= 1 << n;
					negative |= (gate_sign[at] & 1) << n;
				}
			}
			gate_open = open;
			gate_negative = negative;
		}
		if (reselect)
			live = -1;
	}
	finish_sample(this);
}

/* ---------------------------------------------------------------- the state */

static void put_iram(StateWriter *w, void *user)
{
	const Csp *csp = static_cast<const Csp *>(user);
	for (unsigned n = 0; n < CSP_IRAM_SIZE; n++)
		w->put32(csp->iram_read(n));
}

static void get_iram(StateReader *r, void *user)
{
	Csp *csp = static_cast<Csp *>(user);
	for (unsigned n = 0; n < CSP_IRAM_SIZE; n++)
		csp->iram[n] = r->get32();
}

static bool state_restored(void *user)
{
	Csp *csp = static_cast<Csp *>(user);
	csp->iram_pos &= CSP_IRAM_SIZE - 1;
	for (unsigned n = 0; n < csp->iram_pos; n++)
		csp->iram[n + CSP_IRAM_SIZE] = csp->iram[n];
	csp->eram_pos &= CSP_ERAM_MAX - 1;
	csp->gate_open &= 0xff;
	csp->gate_negative &= 0xff;
	if (csp->fader > CSP_FADER_FULL)
		csp->fader = CSP_FADER_FULL;
	csp->fader_factor = csp->fader << 4;
	csp->parallel_pos = 0;
	csp->slot = 0;
	drop_variants(csp);
	csp->dirty = true;
	return true;
}

void Csp::state(StateRegistry *reg)
{
	reg->array(1, program);
	reg->array(2, coefficient);
	reg->custom(3, put_iram, get_iram, this);
	reg->block(4, eram.get(), eram_words);
	reg->block(5, &hist[0][0], 2 * 3);
	reg->array(6, multiplier);
	reg->var(7, tap);
	reg->var(8, eram_read);
	reg->var(9, eram_write);
	reg->var(10, eram_data);
	reg->var(11, tap_latch);
	reg->var(12, gate_open);
	reg->var(13, gate_negative);
	reg->var(14, fader);
	reg->var(15, configuration_staged);
	reg->var(16, readback);
	reg->var(17, iram_pos);
	reg->var(18, eram_pos);
	reg->array(19, serial_in);
	reg->array(20, serial_out);
	reg->array(21, parallel_in);
	reg->var(22, configuration);
	reg->var(23, enable);
	reg->var(24, host_read);
	reg->var(26, readback_visible);
	reg->var(27, readback_pending);
	reg->array(state_hint(25), patched);
	reg->after_load(state_restored, this);
}
}
