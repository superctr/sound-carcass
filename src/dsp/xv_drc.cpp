#include <cstdlib>
#include <cstring>
#include <cstddef>
#include "dsp/xv.h"

constexpr auto bit(auto x, int n) { return (x >> n) & 1; }

namespace scemu::dsp
{
using namespace scemu::core;


#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

enum
{
	PAGE = 64,
	ROWS = XV_DSP_ROWS,
	PAGES = ROWS / PAGE,
	LAST_ROW = XV_DSP_ROWS_MAPPED - 1,
	MODE_HANDBACK = 2,
	MODES = 4,
	SEGMENTS = 4 * PAGE + 4
};

enum { EXECUTE_DONE = 0, EXECUTE_MISSING_CODE = 1 };

enum { SIZE_BYTE, SIZE_WORD, SIZE_DWORD };
enum { SCALE_x1 = 0, SCALE_x2 = 1, SCALE_x4 = 2, SCALE_x8 = 3 };

#define COND_E SLJIT_EQUAL
#define COND_NE SLJIT_NOT_EQUAL
#define COND_Z SLJIT_ZERO
#define COND_NZ SLJIT_NOT_ZERO
#define COND_A SLJIT_GREATER
#define COND_AE SLJIT_GREATER_EQUAL
#define COND_B SLJIT_LESS
#define COND_BE SLJIT_LESS_EQUAL
#define COND_G SLJIT_SIG_GREATER
#define COND_GE SLJIT_SIG_GREATER_EQUAL
#define COND_L SLJIT_SIG_LESS
#define COND_LE SLJIT_SIG_LESS_EQUAL

#define DEVICE SLJIT_S0
#define NEAR SLJIT_S3
#define RING SLJIT_S4

static const uint32_t LABEL_ROW = 1;
static const uint32_t LABEL_LOCAL = 0x1000;

static const int64_t MASK29 = 0x1fffffff;

typedef struct parameter
{
	sljit_s32 p;
	sljit_sw w;
} parameter_t;

static parameter_t reg(sljit_s32 r) { parameter_t v = { r, 0 }; return v; }
static parameter_t imm(sljit_sw value) { parameter_t v = { SLJIT_IMM, value }; return v; }
static parameter_t dev_mem(size_t offset) { parameter_t v = { SLJIT_MEM1(DEVICE), (sljit_sw)offset }; return v; }
static parameter_t ring_mem(size_t offset) { parameter_t v = { SLJIT_MEM1(RING), (sljit_sw)offset }; return v; }
static parameter_t near_mem(size_t offset) { parameter_t v = { SLJIT_MEM1(NEAR), (sljit_sw)offset }; return v; }

#define REG_T reg(SLJIT_R0)
#define REG_X reg(SLJIT_R1)
#define REG_Y reg(SLJIT_R2)
#define REG_Z reg(SLJIT_R3)
#define REG_W reg(SLJIT_R4)
#define REG_A reg(SLJIT_S1)
#define REG_B reg(SLJIT_S2)

#define DEV(field) dev_mem(offsetof(Xv, field))
#define DEV_AT(field, i) dev_mem(offsetof(Xv, field) + (size_t)(i) * sizeof(((Xv *)0)->field[0]))
#define RING_AT(i) ring_mem((size_t)(i) * sizeof(uint32_t))
#define STATE(field) DEV(dsp.field)
#define STATE_AT(field, i) DEV_AT(dsp.field, i)
#define NEAR_OF(field) near_mem(offsetof(near_state_t, field))
#define NEAR_AT(field, i) near_mem(offsetof(near_state_t, field) + (size_t)(i) * sizeof(((near_state_t *)0)->field[0]))
#define NEAR_IMMEDIATE(n, f) near_mem(offsetof(near_state_t, immediate) + (size_t)(2 * (n) + (f)) * sizeof(int32_t))
#define NEAR_HASH(mode, n) near_mem(offsetof(near_state_t, hash) + ((size_t)(mode) * ROWS + (size_t)(n)) * sizeof(void *))

typedef struct near_state
{
	uint32_t pc;
	uint32_t mode;
	uint32_t commit;
	uint32_t taken;
	int32_t pending;
	uint32_t overflow;
	uint32_t result;
	int32_t scratch[4];
	int32_t immediate[ROWS][2];
	int32_t coefficient[ROWS];
	int32_t raw[ROWS];
	uint32_t carry[ROWS];
	void *hash[MODES][ROWS];
} near_state_t;

enum { CHAIN_ROW, CHAIN_IN_FLAG, CHAIN_IN_LAST };

typedef struct chain_value
{
	uint8_t kind;
	uint16_t row;
} chain_value_t;

static bool chain_same(chain_value_t a, chain_value_t b) { return a.kind == b.kind && (a.kind != CHAIN_ROW || a.row == b.row); }
static chain_value_t chain_row(int n) { chain_value_t v = { CHAIN_ROW, (uint16_t)n }; return v; }
static chain_value_t chain_in(uint8_t kind) { chain_value_t v = { kind, 0 }; return v; }

enum { HOLD_CLEAR = 0, HOLD_SET = 1, HOLD_DYNAMIC = 2 };
enum { DYNAMIC = -1 };

enum { HELD_PRODUCT, HELD_R, HELD_C, HELD_S, HELD_M, HELD_VALUES };
enum { HELD_REGISTERS = SLJIT_NUMBER_OF_REGISTERS - 10 < HELD_VALUES ? SLJIT_NUMBER_OF_REGISTERS - 10 : HELD_VALUES };

static const uint8_t held_latch[4] = { HELD_R, HELD_S, HELD_M, HELD_C };

typedef struct context
{
	chain_value_t flag;
	chain_value_t last;
	int last_hold;
	int product_shift;
	bool narrow[2];
	bool cell_wide[4];
	bool scratch_wide[4];
	int waiting;
	parameter_t waits[4];
	JitHeld held[HELD_VALUES];
} context_t;

static context_t context_fresh(void)
{
	context_t c = { { CHAIN_IN_FLAG, 0 }, { CHAIN_IN_LAST, 0 }, HOLD_DYNAMIC, DYNAMIC, { false, false }, { true, true, true, true }, { true, true, true, true }, 0, {}, {} };
	for (int v = 0; v < HELD_VALUES; v++)
		c.held[v].reg = v < HELD_REGISTERS ? SLJIT_S(5 + v) : 0;
	c.held[HELD_PRODUCT].base = SLJIT_MEM1(DEVICE);
	c.held[HELD_PRODUCT].offset = offsetof(Xv, dsp.product);
	c.held[HELD_PRODUCT].load = c.held[HELD_PRODUCT].store = SLJIT_MOV;
	for (int latch = 0; latch < 4; latch++)
	{
		JitHeld *h = &c.held[held_latch[latch]];
		h->base = SLJIT_MEM1(DEVICE);
		h->offset = offsetof(Xv, dsp.latch) + (size_t)latch * sizeof(int32_t);
		h->load = SLJIT_MOV_S32;
		h->store = SLJIT_MOV32;
	}
	return c;
}

typedef struct clamp_stub
{
	uint32_t high_label;
	uint32_t low_label;
	uint32_t back;
	parameter_t reg;
	int64_t low;
	int64_t high;
} clamp_stub_t;

typedef struct label_jump
{
	sljit_jump *jump;
	uint32_t label;
} label_jump_t;

typedef struct hash_entry
{
	int mode;
	int row;
	sljit_label *label;
} hash_entry_t;

struct xv_recompiler
{
	near_state_t near;
	Xv *device;
	JitAlloc *jit;
	JitCode static_code;
	void (*entry)(Xv *);
	void *nocode;
	void *exit;
	void *finish;
	JitCode code[MODES][PAGES];
	bool dirty;
	bool dry;
	bool handback;
	bool failed;
	uint32_t label;
	int steps_pending;
	uint32_t counted;
	int segment;
	int segment_count;
	uint32_t segment_start[SEGMENTS];
	uint32_t segment_length[SEGMENTS];
	clamp_stub_t *stubs;
	int stub_count, stub_capacity;
	sljit_label **labels;
	uint32_t label_capacity;
	label_jump_t *jumps;
	int jump_count, jump_capacity;
	hash_entry_t entries[PAGE];
	int entry_count;
	bool entry_row[ROWS];
	uint64_t code_keys[ROWS];
	int rows_end;
	bool demand_raw[ROWS];
	bool demand_carry[ROWS];
	uint64_t signatures[MODES][PAGES];
	bool compiled[MODES][PAGES];
};


/* the emitter; without a compiler the walk only looks */
typedef struct sink
{
	sljit_compiler *c;
	xv_recompiler_t *rc;
	sljit_s32 compare_op;
	parameter_t compare_a;
	parameter_t compare_b;
} sink_t;

/* ---------------------------------------------------------------- the UML operations as sljit emits */

static void op1(sink_t *b, sljit_s32 op, parameter_t d, parameter_t s)
{
	if (b->c)
		sljit_emit_op1(b->c, op, d.p, d.w, s.p, s.w);
}

static void op2(sink_t *b, sljit_s32 op, parameter_t d, parameter_t x, parameter_t y)
{
	if (b->c)
		sljit_emit_op2(b->c, op, d.p, d.w, x.p, x.w, y.p, y.w);
}

static parameter_t latch_in(sink_t *b, context_t *c, int latch, parameter_t temp) { return reg(c->held[held_latch[latch]].read(b->c, temp.p)); }
static void latch_set(sink_t *b, context_t *c, int latch, parameter_t s) { c->held[held_latch[latch]].write(b->c, s.p, s.w); }
static parameter_t product_in(sink_t *b, context_t *c, parameter_t temp) { return reg(c->held[HELD_PRODUCT].read(b->c, temp.p)); }
static void product_set(sink_t *b, context_t *c, parameter_t s) { c->held[HELD_PRODUCT].write(b->c, s.p, s.w); }

static void emit_flush(sink_t *b, const context_t *c)
{
	for (const JitHeld &h : c->held)
		h.flush(b->c);
}

static void forget(context_t *c)
{
	for (JitHeld &h : c->held)
		h.forget();
}

#define UML_MOV(b, d, s) op1(b, SLJIT_MOV32, d, s)
#define UML_DMOV(b, d, s) op1(b, SLJIT_MOV, d, s)
#define UML_DSEXT(b, d, s, size) op1(b, (size) == SIZE_WORD ? SLJIT_MOV_S16 : SLJIT_MOV_S32, d, s)
#define UML_ADD(b, d, x, y) op2(b, SLJIT_ADD32, d, x, y)
#define UML_AND(b, d, x, y) op2(b, SLJIT_AND32, d, x, y)
#define UML_OR(b, d, x, y) op2(b, SLJIT_OR32, d, x, y)
#define UML_XOR(b, d, x, y) op2(b, SLJIT_XOR32, d, x, y)
#define UML_SHL(b, d, x, y) op2(b, SLJIT_SHL32, d, x, y)
#define UML_SAR(b, d, x, y) op2(b, SLJIT_ASHR32, d, x, y)
#define UML_DADD(b, d, x, y) op2(b, SLJIT_ADD, d, x, y)
#define UML_DSUB(b, d, x, y) op2(b, SLJIT_SUB, d, x, y)
#define UML_DAND(b, d, x, y) op2(b, SLJIT_AND, d, x, y)
#define UML_DOR(b, d, x, y) op2(b, SLJIT_OR, d, x, y)
#define UML_DXOR(b, d, x, y) op2(b, SLJIT_XOR, d, x, y)
#define UML_DSHL(b, d, x, y) op2(b, SLJIT_SHL, d, x, y)
#define UML_DSHR(b, d, x, y) op2(b, SLJIT_LSHR, d, x, y)
#define UML_DSAR(b, d, x, y) op2(b, SLJIT_ASHR, d, x, y)
#define UML_DMULSLW(b, d, x, y) op2(b, SLJIT_MUL, d, x, y)
#define UML_DCLZ(b, d, s) op1(b, SLJIT_CLZ32, d, s)

/* a compare is held until the condition that reads it is known, as sljit sets only the flags asked for */
static void compare(sink_t *b, sljit_s32 op, parameter_t x, parameter_t y)
{
	b->compare_op = op;
	b->compare_a = x;
	b->compare_b = y;
}

#define UML_CMP(b, x, y) compare(b, SLJIT_SUB32, x, y)
#define UML_DCMP(b, x, y) compare(b, SLJIT_SUB, x, y)
#define UML_TEST(b, x, y) compare(b, SLJIT_AND32, x, y)

static void flags_for(sink_t *b, sljit_s32 cond)
{
	const sljit_s32 set = cond <= SLJIT_NOT_EQUAL ? SLJIT_SET_Z : SLJIT_SET(cond & ~1);
	sljit_emit_op2u(b->c, b->compare_op | set, b->compare_a.p, b->compare_a.w, b->compare_b.p, b->compare_b.w);
}

static void UML_SETc(sink_t *b, sljit_s32 cond, parameter_t d)
{
	if (!b->c)
		return;
	flags_for(b, cond);
	sljit_emit_op_flags(b->c, SLJIT_MOV32, d.p, d.w, cond);
}

static void movc(sink_t *b, sljit_s32 cond, parameter_t d, parameter_t s, sljit_s32 width)
{
	if (!b->c)
		return;
	flags_for(b, cond);
	sljit_emit_select(b->c, cond | width, d.p, s.p, s.w, d.p);
}

#define UML_MOVc(b, cond, d, s) movc(b, cond, d, s, SLJIT_32)
#define UML_DMOVc(b, cond, d, s) movc(b, cond, d, s, 0)

static sljit_label **label_slot(xv_recompiler_t *rc, uint32_t label)
{
	if (label >= rc->label_capacity)
	{
		uint32_t capacity = rc->label_capacity ? rc->label_capacity : 0x2000;
		while (capacity <= label)
			capacity *= 2;
		sljit_label **grown = static_cast<sljit_label **>(realloc(rc->labels, capacity * sizeof(*grown)));
		if (!grown)
			return nullptr;
		memset(grown + rc->label_capacity, 0, (capacity - rc->label_capacity) * sizeof(*grown));
		rc->labels = grown;
		rc->label_capacity = capacity;
	}
	return &rc->labels[label];
}

static void UML_LABEL(sink_t *b, uint32_t label)
{
	if (!b->c)
		return;
	sljit_label **slot = label_slot(b->rc, label);
	if (slot)
		*slot = sljit_emit_label(b->c);
	else
		b->rc->failed = true;
}

static void jump_to(sink_t *b, sljit_jump *jump, uint32_t label)
{
	xv_recompiler_t *rc = b->rc;
	if (rc->jump_count == rc->jump_capacity)
	{
		const int capacity = rc->jump_capacity ? 2 * rc->jump_capacity : 1024;
		label_jump_t *grown = static_cast<label_jump_t *>(realloc(rc->jumps, (size_t)capacity * sizeof(*grown)));
		if (!grown)
		{
			rc->failed = true;
			return;
		}
		rc->jumps = grown;
		rc->jump_capacity = capacity;
	}
	rc->jumps[rc->jump_count].jump = jump;
	rc->jumps[rc->jump_count].label = label;
	rc->jump_count++;
}

static void UML_JMP(sink_t *b, uint32_t label)
{
	if (b->c)
		jump_to(b, sljit_emit_jump(b->c, SLJIT_JUMP), label);
}

static void UML_JMPc(sink_t *b, sljit_s32 cond, uint32_t label)
{
	if (!b->c)
		return;
	flags_for(b, cond);
	jump_to(b, sljit_emit_jump(b->c, cond), label);
}

static void access_op(sink_t *b, bool store, parameter_t value, parameter_t base, parameter_t index, int size, int scale)
{
	if (!b->c)
		return;
	static const sljit_s32 loads[3] = { SLJIT_MOV_U8, SLJIT_MOV_U16, SLJIT_MOV32 };
	const sljit_s32 op = loads[size];
	parameter_t at;
	if (index.p == SLJIT_IMM)
		at = (parameter_t){ base.p, base.w + (index.w << scale) };
	else
	{
		sljit_emit_op1(b->c, SLJIT_MOV_U32, SLJIT_R4, 0, index.p, index.w);
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, base.w >> scale);
		at = (parameter_t){ SLJIT_MEM2(base.p & 0x7f, SLJIT_R4), scale };
	}
	if (store)
		sljit_emit_op1(b->c, op, at.p, at.w, value.p, value.w);
	else
		sljit_emit_op1(b->c, op, value.p, value.w, at.p, at.w);
}

#define UML_LOAD(b, d, base, index, size, scale) access_op(b, false, d, base, index, size, scale)
#define UML_STORE(b, base, index, s, size, scale) access_op(b, true, s, base, index, size, scale)

/* an exit to one of the static handles */
static void UML_EXH(sink_t *b, void *handle)
{
	if (b->c)
		sljit_emit_ijump(b->c, SLJIT_JUMP, SLJIT_IMM, (sljit_sw)handle);
}

static void UML_HASH(sink_t *b, int mode, int n)
{
	if (!b->c)
		return;
	xv_recompiler_t *rc = b->rc;
	hash_entry_t *e = &rc->entries[rc->entry_count++];
	e->mode = mode;
	e->row = n;
	e->label = sljit_emit_label(b->c);
}

/* to an entry through the table; a row with no code there reaches nocode, which leaves the row and its mode for compile() */
static void UML_HASHJMP(sink_t *b, int mode, int n)
{
	if (!b->c)
		return;
	UML_MOV(b, NEAR_OF(pc), imm(n));
	UML_MOV(b, NEAR_OF(mode), imm(mode));
	parameter_t target = NEAR_HASH(mode, n);
	sljit_emit_ijump(b->c, SLJIT_JUMP, target.p, target.w);
}

/* the same with the row in a register */
static void hashjmp_dynamic(sink_t *b, int mode, parameter_t n)
{
	if (!b->c)
		return;
	UML_MOV(b, NEAR_OF(pc), n);
	UML_MOV(b, NEAR_OF(mode), imm(mode));
	sljit_emit_op1(b->c, SLJIT_MOV_U32, SLJIT_R4, 0, n.p, n.w);
	sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, offsetof(near_state_t, hash) / sizeof(void *) + (size_t)mode * ROWS);
	sljit_emit_ijump(b->c, SLJIT_JUMP, SLJIT_MEM2(NEAR, SLJIT_R4), SCALE_x8);
}

/* ---------------------------------------------------------------- the recompiler */

static void flush(xv_recompiler_t *rc);
static void refresh(xv_recompiler_t *rc);
static bool compile(xv_recompiler_t *rc, int page, int mode);
static void walk(xv_recompiler_t *rc, int page, int mode, sljit_compiler *block);
static void walk_handback(xv_recompiler_t *rc, int page, int mode, sljit_compiler *block);
static int emit_branch(sink_t *b, context_t *c, int n, int mode, int start, int end, bool *reachable);
static void emit_any_row(sink_t *b, context_t *c, int n, int mode);
static void emit_host_event(sink_t *b, context_t *c, const Xv::Row *r, int n);
static void emit_row(sink_t *b, context_t *c, int n, int mode, int commit, int predicate);
static void emit_special(sink_t *b, context_t *c, const Xv::Row *r, const Xv::Fields *f, int n);
static void emit_access(sink_t *b, context_t *c, int mode, uint16_t address, int bus_mode, uint8_t consumed, uint8_t *deferred);
static void emit_alternative(sink_t *b, context_t *c, const Xv::Row *r, int bus_mode, uint8_t consumed, uint8_t *deferred);
static bool emit_cell_read(sink_t *b, uint16_t address, int bus_mode);
static void emit_cell_write(sink_t *b, uint16_t address, int bus_mode);
static void emit_clamp(sink_t *b, parameter_t reg, int64_t low, int64_t high);
static void emit_stubs(sink_t *b);
static sljit_s32 emit_condition(sink_t *b, const context_t *c, int code);
static void emit_merge(sink_t *b, context_t *c);
static void emit_materialize(sink_t *b, const context_t *c);
static void emit_store_flag(sink_t *b, const context_t *c);
static void emit_charge(sink_t *b);
static void emit_goto(sink_t *b, int target, int mode, int start, int end);
static void emit_handback(sink_t *b, const context_t *c, int n, int mode);
static void open_segment(sink_t *b, const context_t *c, int n, int mode);
static void close_segment(xv_recompiler_t *rc);
static void save_registers(sink_t *b);
static void load_registers(sink_t *b);
static uint8_t consumed_latches(const Xv::Row *r, const Xv::Fields *f);
static bool same_fields(const Xv::Fields *a, const Xv::Fields *b);
static uint64_t code_key(const xv_recompiler_t *rc, int n);
static uint64_t signature(const xv_recompiler_t *rc, int page);
static void execute(xv_recompiler_t *rc);

static void demand_raw(xv_recompiler_t *rc, chain_value_t v) { if (v.kind == CHAIN_ROW) rc->demand_raw[v.row] = true; }
static void demand_carry(xv_recompiler_t *rc, chain_value_t v) { if (v.kind == CHAIN_ROW) rc->demand_carry[v.row] = true; }

static bool build_static(xv_recompiler_t *rc);

xv_recompiler_t *xv_recompiler_create(Xv *device, JitAlloc *jit)
{
	if (!jit)
		return nullptr;
	xv_recompiler_t *rc = static_cast<xv_recompiler_t *>(calloc(1, sizeof(*rc)));
	if (!rc)
		return nullptr;
	rc->device = device;
	rc->jit = jit;
	rc->dirty = true;
	rc->label = LABEL_LOCAL;
	rc->segment = -1;
	rc->rows_end = -1;
	if (!build_static(rc))
	{
		xv_recompiler_release(rc);
		return nullptr;
	}
	flush(rc);
	return rc;
}

void xv_recompiler_release(xv_recompiler_t *rc)
{
	if (!rc)
		return;
	for (int mode = 0; mode < MODES; mode++)
		for (int page = 0; page < PAGES; page++)
			rc->jit->free(&rc->code[mode][page]);
	rc->jit->free(&rc->static_code);
	XvRecompilerFree()(rc);
}

void XvRecompilerFree::operator()(xv_recompiler_t *rc) const
{
	free(rc->stubs);
	free(rc->labels);
	free(rc->jumps);
	free(rc);
}

void xv_recompiler_reset(xv_recompiler_t *rc)
{
	rc->dirty = true;
	flush(rc);
}

bool xv_recompiler_failed(const xv_recompiler_t *rc)
{
	return rc->failed;
}

/* ---------------------------------------------------------------- the static code */

static bool begin_function(sljit_compiler **c)
{
	*c = sljit_create_compiler(nullptr);
	if (!*c)
		return false;
	sljit_emit_enter(*c, 0, SLJIT_ARGS1V(P), 5, 5 + HELD_REGISTERS, 0);
	return true;
}

static void *end_function(xv_recompiler_t *rc, sljit_compiler *c, JitCode *code)
{
	void *entry = rc->jit->generate(c);
	code->entry = entry;
	code->size = entry ? sljit_get_generated_code_size(c) : 0;
	return entry;
}

/* the entry loads the accumulators and jumps to the row the sample is at in the mode it is in; a miss stores them and
   asks for the page; the exit stores them and ends the sample; the finish ends a sample whose fetch left the mapped rows */
static bool build_static(xv_recompiler_t *rc)
{
	sljit_compiler *c;
	if (!begin_function(&c))
		return false;
	sink_t s = { c, rc, 0, { 0, 0 }, { 0, 0 } };
	sink_t *b = &s;

	sljit_emit_op1(c, SLJIT_MOV, NEAR, 0, SLJIT_MEM1(DEVICE), offsetof(Xv, recompiler));
	sljit_emit_op1(c, SLJIT_MOV_U32, RING, 0, SLJIT_MEM1(DEVICE), offsetof(Xv, ring.pos));
	sljit_emit_op2(c, SLJIT_SHL, RING, 0, RING, 0, SLJIT_IMM, 2);
	sljit_emit_op2(c, SLJIT_ADD, RING, 0, RING, 0, DEVICE, 0);
	sljit_emit_op2(c, SLJIT_ADD, RING, 0, RING, 0, SLJIT_IMM, offsetof(Xv, ring.cells));
	load_registers(b);
	sljit_emit_op1(c, SLJIT_MOV_U32, SLJIT_R4, 0, SLJIT_MEM1(NEAR), offsetof(near_state_t, mode));
	sljit_emit_op2(c, SLJIT_SHL, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 10);
	sljit_emit_op1(c, SLJIT_MOV_U32, SLJIT_R3, 0, SLJIT_MEM1(NEAR), offsetof(near_state_t, pc));
	sljit_emit_op2(c, SLJIT_ADD, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R3, 0);
	sljit_emit_op2(c, SLJIT_ADD, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, offsetof(near_state_t, hash) / sizeof(void *));
	sljit_emit_ijump(c, SLJIT_JUMP, SLJIT_MEM2(NEAR, SLJIT_R4), SCALE_x8);

	sljit_label *nocode = sljit_emit_label(c);
	save_registers(b);
	UML_MOV(b, NEAR_OF(result), imm(EXECUTE_MISSING_CODE));
	sljit_emit_return_void(c);

	sljit_label *exit = sljit_emit_label(c);
	save_registers(b);
	UML_MOV(b, NEAR_OF(result), imm(EXECUTE_DONE));
	sljit_emit_return_void(c);

	sljit_label *finish = sljit_emit_label(c);
	sljit_jump *spent = sljit_emit_cmp(c, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_MEM1(DEVICE), offsetof(Xv, dsp.steps), SLJIT_IMM, XV_DSP_ROW_BUDGET);
	sljit_emit_op1(c, SLJIT_MOV_U8, SLJIT_R1, 0, SLJIT_MEM1(DEVICE), offsetof(Xv, dsp.last_hold));
	sljit_jump *held = sljit_emit_cmp(c, SLJIT_NOT_EQUAL, SLJIT_R1, 0, SLJIT_IMM, 0);
	UML_MOV(b, STATE(flag), STATE(last));
	op1(b, SLJIT_MOV_U8, STATE(flag_carry), STATE(last_carry));
	op1(b, SLJIT_MOV_U8, STATE(last_hold), imm(1));
	sljit_set_label(sljit_emit_jump(c, SLJIT_JUMP), exit);
	sljit_set_label(spent, exit);
	sljit_set_label(held, exit);

	const bool ok = end_function(rc, c, &rc->static_code) != nullptr;
	if (ok)
	{
		rc->entry = (void (*)(Xv *))rc->static_code.entry;
		rc->nocode = reinterpret_cast<void *>(sljit_get_label_addr(nocode));
		rc->exit = reinterpret_cast<void *>(sljit_get_label_addr(exit));
		rc->finish = reinterpret_cast<void *>(sljit_get_label_addr(finish));
	}
	sljit_free_compiler(c);
	return ok;
}

static void unhash_page(xv_recompiler_t *rc, int page)
{
	for (int mode = 0; mode < MODES; mode++)
		for (int n = page * PAGE; n < page * PAGE + PAGE; n++)
			rc->near.hash[mode][n] = n > LAST_ROW ? rc->finish : rc->nocode;
}

/* every page's code goes; the static code stays */
static void flush(xv_recompiler_t *rc)
{
	for (int page = 0; page < PAGES; page++)
	{
		for (int mode = 0; mode < MODES; mode++)
		{
			rc->jit->free(&rc->code[mode][page]);
			rc->compiled[mode][page] = false;
		}
		unhash_page(rc, page);
	}
}

static void load_registers(sink_t *b)
{
	UML_DSEXT(b, REG_A, STATE_AT(acc, 0), SIZE_DWORD);
	UML_DSEXT(b, REG_B, STATE_AT(acc, 1), SIZE_DWORD);
}

static void save_registers(sink_t *b)
{
	UML_MOV(b, STATE_AT(acc, 0), REG_A);
	UML_MOV(b, STATE_AT(acc, 1), REG_B);
}

/* ---------------------------------------------------------------- the sample */

bool xv_recompiler_run(xv_recompiler_t *rc)
{
	if (rc->failed)
		return false;
	if (rc->dirty)
		refresh(rc);
	execute(rc);
	return !rc->failed;
}

static void execute(xv_recompiler_t *rc)
{
	Xv::DspState *s = &rc->device->dsp;
	s->steps = 0;
	rc->near.pc = 0;
	rc->near.mode = s->work_phase & 1;
	rc->near.pending = -1;
	for (;;)
	{
		rc->entry(rc->device);
		if (rc->near.result != EXECUTE_MISSING_CODE || !compile(rc, (int)rc->near.pc / PAGE, rc->near.mode))
			break;
	}
}

/* ---------------------------------------------------------------- what a page is compiled from */

static uint64_t code_key(const xv_recompiler_t *rc, int n)
{
	const Xv::Row *r = &rc->device->rows[n];
	return (uint64_t)r->w0 | ((uint64_t)r->w1 << 16) | ((uint64_t)r->mode2 << 32) | ((uint64_t)r->address2 << 35) | ((uint64_t)r->second << 45);
}

void xv_recompiler_touched(xv_recompiler_t *rc, int n)
{
	const Xv::Row *r = &rc->device->rows[n];
	rc->near.immediate[n][0] = r->fields[0].immediate;
	rc->near.immediate[n][1] = r->fields[1].immediate;
	rc->near.coefficient[n] = r->coefficient;
	if (code_key(rc, n) != rc->code_keys[n] || rc->device->rows_end != rc->rows_end)
		rc->dirty = true;
}

static uint64_t signature(const xv_recompiler_t *rc, int page)
{
	uint64_t hash = 0xcbf29ce484222325ull;
	for (int n = page ? page * PAGE - 1 : 0; n <= page * PAGE + PAGE && n < ROWS; n++)
	{
		const uint64_t key = rc->code_keys[n] | ((uint64_t)(n <= rc->rows_end) << 46) | ((uint64_t)rc->entry_row[n] << 47);
		for (int byte = 0; byte < 8; byte++)
			hash = (hash ^ ((key >> (8 * byte)) & 0xff)) * 0x100000001b3ull;
	}
	return hash;
}

static void refresh(xv_recompiler_t *rc)
{
	const Xv *d = rc->device;
	rc->dirty = false;
	rc->rows_end = d->rows_end;
	for (int n = 0; n < ROWS; n++)
	{
		const Xv::Row *r = &d->rows[n];
		rc->near.immediate[n][0] = r->fields[0].immediate;
		rc->near.immediate[n][1] = r->fields[1].immediate;
		rc->near.coefficient[n] = r->coefficient;
		rc->code_keys[n] = code_key(rc, n);
	}

	memset(rc->entry_row, 0, sizeof(rc->entry_row));
	for (int n = 0; n < ROWS; n += PAGE)
		rc->entry_row[n] = true;
	for (int n = 0; n <= d->rows_end && n < ROWS; n++)
	{
		const Xv::Row *r = &d->rows[n];
		if (r->kind == XV_ROW_BRANCH)
			rc->entry_row[(n + 1 + r->displacement) & (ROWS - 1)] = true;
		else if (r->kind == XV_ROW_JUMP)
			rc->entry_row[r->target] = true;
	}
	for (int n = 0; n + 2 < ROWS; n++)
	{
		const Xv::Row *r = &d->rows[n];
		if ((r->kind == XV_ROW_BRANCH || r->kind == XV_ROW_JUMP) && n <= d->rows_end && rc->entry_row[n + 1])
			rc->entry_row[n + 2] = true;
	}

	for (int page = 0; page < PAGES; page++)
	{
		const uint64_t sig = signature(rc, page);
		for (int mode = 0; mode < MODES; mode++)
		{
			if (rc->compiled[mode][page] && sig != rc->signatures[mode][page])
			{
				for (int m = 0; m < MODES; m++)
				{
					rc->jit->free(&rc->code[m][page]);
					rc->compiled[m][page] = false;
				}
				unhash_page(rc, page);
			}
		}
	}
}

static bool compile(xv_recompiler_t *rc, int page, int mode)
{
	if (rc->compiled[mode][page] || page * PAGE > LAST_ROW)
	{
		rc->failed = true;
		return false;
	}
	void (*walker)(xv_recompiler_t *, int, int, sljit_compiler *) = (mode & MODE_HANDBACK) ? walk_handback : walk;
	memset(rc->demand_raw, 0, sizeof(rc->demand_raw));
	memset(rc->demand_carry, 0, sizeof(rc->demand_carry));
	rc->segment_count = 0;
	rc->dry = true;
	walker(rc, page, mode, nullptr);
	rc->dry = false;

	sljit_compiler *c;
	if (!begin_function(&c))
	{
		rc->failed = true;
		return false;
	}
	rc->jump_count = 0;
	rc->entry_count = 0;
	if (rc->labels)
		memset(rc->labels, 0, rc->label_capacity * sizeof(*rc->labels));
	walker(rc, page, mode, c);
	for (int i = 0; i < rc->jump_count && !rc->failed; i++)
	{
		sljit_label *target = rc->jumps[i].label < rc->label_capacity ? rc->labels[rc->jumps[i].label] : nullptr;
		if (!target)
			rc->failed = true;
		else
			sljit_set_label(rc->jumps[i].jump, target);
	}
	JitCode *code = &rc->code[mode][page];
	if (!rc->failed && !end_function(rc, c, code))
		rc->failed = true;
	if (!rc->failed)
		for (int i = 0; i < rc->entry_count; i++)
			rc->near.hash[rc->entries[i].mode][rc->entries[i].row] = reinterpret_cast<void *>(sljit_get_label_addr(rc->entries[i].label));
	sljit_free_compiler(c);
	if (rc->failed)
		return false;
	rc->signatures[mode][page] = signature(rc, page);
	rc->compiled[mode][page] = true;
	return true;
}

/* ---------------------------------------------------------------- a page

   Without a compiler this only finds which rows' results are wanted and how long each straight run is; with one it
   emits the code.  Rows run in order to a branch, whose delay slot runs before the jump.  A straight run starts by
   checking that it ends short of the budget's last slot, and hands the sample to the hand-back code otherwise. */

static void walk(xv_recompiler_t *rc, int page, int mode, sljit_compiler *block)
{
	sink_t sb = { block, rc, 0, { 0, 0 }, { 0, 0 } };
	sink_t *b = &sb;
	const int start = page * PAGE;
	const int end = start + PAGE;
	const int rows_end = rc->device->rows_end;
	context_t c = context_fresh();
	bool reachable = false;
	rc->handback = false;
	rc->label = LABEL_LOCAL;
	rc->steps_pending = 0;
	rc->counted = 0;
	rc->segment = -1;
	rc->stub_count = 0;

	int n = start;
	while (n < end)
	{
		if (rc->entry_row[n])
		{
			if (reachable)
			{
				emit_charge(b);
				emit_materialize(b, &c);
			}
			UML_HASH(b, mode, n);
			UML_LABEL(b, LABEL_ROW + n);
			c = context_fresh();
			reachable = true;
			open_segment(b, &c, n, mode);
		}
		if (!reachable)
		{
			n++;
			continue;
		}

		if (n > rows_end)
		{
			emit_merge(b, &c);
			c.last_hold = HOLD_SET;
			emit_materialize(b, &c);
			UML_ADD(b, REG_X, STATE(steps), imm(rc->steps_pending + XV_DSP_ROWS_MAPPED - n));
			UML_CMP(b, REG_X, imm(XV_DSP_ROW_BUDGET));
			UML_MOVc(b, COND_A, REG_X, imm(XV_DSP_ROW_BUDGET));
			UML_MOV(b, STATE(steps), REG_X);
			rc->steps_pending = 0;
			UML_EXH(b, rc->exit);
			reachable = false;
			n++;
			continue;
		}

		const Xv::Row *r = &rc->device->rows[n];
		if (r->kind == XV_ROW_BRANCH || r->kind == XV_ROW_JUMP)
		{
			const int next = emit_branch(b, &c, n, mode, start, end, &reachable);
			if (reachable && next < end && !rc->entry_row[next])
				open_segment(b, &c, next, mode);
			n = next;
			continue;
		}

		emit_any_row(b, &c, n, mode);
		if (n == LAST_ROW)
		{
			emit_merge(b, &c);
			c.last_hold = HOLD_SET;
			emit_charge(b);
			emit_materialize(b, &c);
			UML_EXH(b, rc->exit);
			reachable = false;
		}
		n++;
	}
	if (reachable)
	{
		emit_charge(b);
		emit_materialize(b, &c);
		emit_goto(b, n, mode, start, end);
	}
	close_segment(rc);
	emit_stubs(b);
}

static void open_segment(sink_t *b, const context_t *c, int n, int mode)
{
	xv_recompiler_t *rc = b->rc;
	close_segment(rc);
	if (rc->dry)
	{
		if (rc->segment_count == SEGMENTS)
		{
			rc->failed = true;
			return;
		}
		rc->segment = rc->segment_count++;
		rc->segment_start[rc->segment] = rc->counted;
		rc->segment_length[rc->segment] = 0;
	}
	else
		rc->segment++;
	const uint32_t length = rc->dry ? 0 : rc->segment_length[rc->segment];
	if (rc->dry || length)
	{
		const uint32_t ok = rc->label++;
		UML_CMP(b, STATE(steps), imm(XV_DSP_ROW_BUDGET - 1 - (int)length));
		UML_JMPc(b, COND_BE, ok);
		emit_materialize(b, c);
		UML_HASHJMP(b, mode | MODE_HANDBACK, n);
		UML_LABEL(b, ok);
	}
}

static void close_segment(xv_recompiler_t *rc)
{
	if (rc->dry && rc->segment >= 0)
		rc->segment_length[rc->segment] = rc->counted - rc->segment_start[rc->segment];
	if (rc->dry)
		rc->segment = -1;
}

/* a branch and its delay slot; returns the row the walk goes on from */
static int emit_branch(sink_t *b, context_t *c, int n, int mode, int start, int end, bool *reachable)
{
	xv_recompiler_t *rc = b->rc;
	const Xv *d = rc->device;
	const Xv::Row *r = &d->rows[n];
	const int slot = n + 1;

	if (slot >= LAST_ROW || d->rows[slot].kind == XV_ROW_BRANCH || d->rows[slot].kind == XV_ROW_JUMP)
	{
		emit_handback(b, c, n, mode);
		*reachable = false;
		return slot;
	}

	const int target = r->kind == XV_ROW_JUMP ? r->target : (n + 1 + r->displacement) & (ROWS - 1);
	const bool dynamic = r->kind == XV_ROW_BRANCH && r->condition > 1;
	if (dynamic)
	{
		const sljit_s32 cond = emit_condition(b, c, r->condition);
		UML_SETc(b, cond, NEAR_OF(taken));
	}

	const Xv::Row *slot_row = &d->rows[slot];
	if (r->inert && target == n && slot_row->inert && slot_row->kind == XV_ROW_PLAIN && c->last_hold != HOLD_CLEAR)
	{
		const uint32_t go = rc->label++;
		if (dynamic)
		{
			UML_TEST(b, NEAR_OF(taken), imm(1));
			UML_JMPc(b, COND_Z, go);
		}
		if (c->last_hold == HOLD_DYNAMIC)
		{
			UML_LOAD(b, REG_X, STATE(last_hold), imm(0), SIZE_BYTE, SCALE_x1);
			UML_TEST(b, REG_X, imm(1));
			UML_JMPc(b, COND_Z, go);
		}
		emit_materialize(b, c);
		UML_MOV(b, STATE(steps), imm(XV_DSP_ROW_BUDGET));
		rc->steps_pending = 0;
		UML_EXH(b, rc->exit);
		UML_LABEL(b, go);
		if (!dynamic && c->last_hold == HOLD_SET)
		{
			*reachable = false;
			return slot;
		}
	}

	emit_row(b, c, n, mode, 1, 1);
	rc->steps_pending++;
	rc->counted++;
	emit_any_row(b, c, slot, mode);
	emit_charge(b);

	const uint32_t fall = rc->label++;
	if (dynamic)
	{
		UML_TEST(b, NEAR_OF(taken), imm(1));
		UML_JMPc(b, COND_Z, fall);
	}
	emit_materialize(b, c);
	emit_goto(b, target, mode, start, end);
	if (!dynamic)
	{
		*reachable = false;
		return (slot < end && rc->entry_row[slot]) ? slot : slot + 1;
	}
	UML_LABEL(b, fall);

	if (slot >= end || rc->entry_row[slot])
	{
		emit_materialize(b, c);
		emit_goto(b, slot + 1, mode, start, end);
		*reachable = false;
		return slot < end ? slot : slot + 1;
	}
	return slot + 1;
}

/* a row that is no branch: compiled in one body, or in two when the predicate picks its fields */
static void emit_any_row(sink_t *b, context_t *c, int n, int mode)
{
	xv_recompiler_t *rc = b->rc;
	const Xv::Row *r = &rc->device->rows[n];
	if (r->kind == XV_ROW_PREDICATED && r->predicate == XV_PREDICATE_HOST && xv_host_argument(r->w1))
		emit_host_event(b, c, r, n);
	if (r->kind != XV_ROW_PREDICATED || r->condition <= 1)
		emit_row(b, c, n, mode, r->kind != XV_ROW_PREDICATED || r->condition == 1, 1);
	else if (!same_fields(&r->fields[0], &r->fields[1]))
	{
		const uint32_t other = rc->label++;
		const uint32_t join = rc->label++;
		emit_flush(b, c);
		forget(c);
		const sljit_s32 cond = emit_condition(b, c, r->condition ^ 1);
		UML_JMPc(b, cond, other);
		context_t taken = *c;
		emit_row(b, &taken, n, mode, 1, 1);
		emit_flush(b, &taken);
		UML_JMP(b, join);
		UML_LABEL(b, other);
		emit_row(b, c, n, mode, 0, 0);
		emit_flush(b, c);
		forget(c);
		UML_LABEL(b, join);
		if (!chain_same(taken.flag, c->flag) || !chain_same(taken.last, c->last) || taken.last_hold != c->last_hold)
			rc->failed = true;
		if (taken.product_shift != c->product_shift)
			c->product_shift = DYNAMIC;
		c->narrow[0] = c->narrow[0] && taken.narrow[0];
		c->narrow[1] = c->narrow[1] && taken.narrow[1];
		for (int latch = 0; latch < 4; latch++)
			c->cell_wide[latch] = c->cell_wide[latch] || taken.cell_wide[latch];
	}
	else if (r->gated || (r->second && r->predicate >= XV_PREDICATE_PARAMETER))
		emit_row(b, c, n, mode, DYNAMIC, DYNAMIC);
	else
		emit_row(b, c, n, mode, 1, 1);
	rc->steps_pending++;
	rc->counted++;
}

/* a mode-5 row of argument 2 or 6 whose condition holds, or is 0, marks itself for interrupt reason 10, raised when the
   sample ends */
static void emit_host_event(sink_t *b, context_t *c, const Xv::Row *r, int n)
{
	xv_recompiler_t *rc = b->rc;
	const uint32_t skip = rc->label++;
	if (r->condition > 1)
	{
		emit_flush(b, c);
		forget(c);
		UML_JMPc(b, emit_condition(b, c, r->condition ^ 1), skip);
	}
	UML_OR(b, DEV_AT(host_fired, n >> 5), DEV_AT(host_fired, n >> 5), imm(1u << (n & 31)));
	UML_MOV(b, DEV(host_any), imm(1));
	UML_LABEL(b, skip);
}

static bool same_fields(const Xv::Fields *a, const Xv::Fields *b)
{
	return a->left == b->left && a->right == b->right && a->source == b->source && a->shift == b->shift
			&& a->negate_left == b->negate_left && a->negate_right == b->negate_right && a->clamp == b->clamp
			&& a->multiply == b->multiply && a->cell_coefficient == b->cell_coefficient;
}

/* the latches a row's ALU and multiplier read as it was entered, so a read into one of them lands after */
static uint8_t consumed_latches(const Xv::Row *r, const Xv::Fields *f)
{
	uint8_t consumed = 0;
	if (!r->hold)
	{
		if (f->left >= XV_LEFT_R && f->left <= XV_LEFT_M)
			consumed |= 1 << (f->left - XV_LEFT_R);
		if (f->right == XV_RIGHT_R)
			consumed |= 1 << 0;
	}
	const bool product = f->multiply || f->cell_coefficient || f->source >= XV_SOURCE_S;
	if (product && f->source <= XV_SOURCE_C)
		consumed |= 1 << f->source;
	if (f->cell_coefficient || f->source == XV_SOURCE_S)
		consumed |= 1 << 3;
	return consumed;
}

/* ---------------------------------------------------------------- a row

   In the order the rows take it: the memory operations, then the ALU from the operands the row was entered with, the
   multiplier, the accumulator, the reads that wait for the row's end, and the flag chain.  commit and predicate are 0
   or 1, or DYNAMIC for a predicate that is tested here and picks the commit and the parameter-bank alternative. */

static void emit_row(sink_t *b, context_t *c, int n, int mode, int commit, int predicate)
{
	xv_recompiler_t *rc = b->rc;
	const Xv *d = rc->device;
	const Xv::Row *r = &d->rows[n];
	const int field = predicate == 0 ? 1 : 0;
	const Xv::Fields *f = &r->fields[field];
	const int bus_mode = mode & 1;
	if (r->inert)
	{
		emit_merge(b, c);
		c->last_hold = HOLD_SET;
		return;
	}

	if (commit == DYNAMIC)
	{
		const sljit_s32 cond = emit_condition(b, c, r->condition);
		UML_SETc(b, cond, NEAR_OF(commit));
	}

	const uint8_t consumed = consumed_latches(r, f);
	uint8_t deferred = 0;
	c->waiting = !r->hold && r->special ? 2 : 0;
	if (r->mode != XV_MEM_NONE || r->address)
		emit_access(b, c, r->mode, r->address, bus_mode, consumed, &deferred);
	if (r->second)
	{
		if (predicate == 1 || r->predicate < XV_PREDICATE_PARAMETER)
			emit_access(b, c, r->mode2, r->address2, bus_mode, consumed, &deferred);
		else if (predicate == 0)
			emit_alternative(b, c, r, bus_mode, consumed, &deferred);
		else if (r->mode2 < XV_MEM_READ_R && r->predicate == XV_PREDICATE_PARAMETER_STORE)
			emit_access(b, c, r->mode2, r->address2, bus_mode, consumed, &deferred);
		else
		{
			const uint8_t maybe = consumed & ((r->mode2 >= XV_MEM_READ_R) ? (1 << (r->mode2 - XV_MEM_READ_R)) : 0);
			c->waiting = 2;
			for (int latch = 0; latch < 4; latch++)
				if (bit(maybe, latch) && !bit(deferred, latch))
				{
					c->waits[latch] = NEAR_AT(scratch, latch);
					UML_MOV(b, NEAR_AT(scratch, latch), latch_in(b, c, latch, REG_X));
				}
			if (r->mode2 == XV_MEM_STORE_P)
				product_in(b, c, REG_X);
			const uint32_t other = rc->label++;
			const uint32_t join = rc->label++;
			UML_TEST(b, NEAR_OF(commit), imm(1));
			UML_JMPc(b, COND_Z, other);
			emit_access(b, c, r->mode2, r->address2, bus_mode, consumed, &deferred);
			UML_JMP(b, join);
			UML_LABEL(b, other);
			emit_alternative(b, c, r, bus_mode, consumed, &deferred);
			UML_LABEL(b, join);
			for (int latch = 0; latch < 4; latch++)
				c->cell_wide[latch] = c->scratch_wide[latch] = true;
		}
	}

	if (!r->hold && r->special)
		emit_special(b, c, r, f, n);
	else if (!r->hold)
	{
		bool have_left = true, have_right = true;
		const int64_t wide = (int64_t)1 << 40;
		int64_t low = 0, high = 0;
		const auto bound = [&](bool negate, int64_t from, int64_t to) {
			low += negate ? -to : from;
			high += negate ? -from : to;
		};
		switch (f->left)
		{
		case XV_LEFT_ZERO:
			have_left = false;
			break;
		case XV_LEFT_R:
		case XV_LEFT_S:
		case XV_LEFT_M:
			UML_DSHL(b, REG_X, latch_in(b, c, f->left - XV_LEFT_R, REG_X), imm(4));
			if (c->cell_wide[f->left - XV_LEFT_R])
				bound(false, -wide, wide);
			else
				bound(f->negate_left, -0x8000000, 0x7fffff0);
			break;
		case XV_LEFT_A:
		case XV_LEFT_B:
			UML_DMOV(b, REG_X, f->left == XV_LEFT_A ? REG_A : REG_B);
			if (!c->narrow[f->left - XV_LEFT_A])
				emit_clamp(b, REG_X, -0x8000000, 0x7ffffff);
			bound(f->negate_left, -0x8000000, 0x7ffffff);
			break;
		default:
			UML_DMOV(b, REG_X, f->left == XV_LEFT_MAG_A ? REG_A : REG_B);
			if (!c->narrow[f->left - XV_LEFT_MAG_A])
				emit_clamp(b, REG_X, -0x8000000, 0x7ffffff);
			UML_DSAR(b, REG_T, REG_X, imm(63));
			UML_DXOR(b, REG_X, REG_X, REG_T);
			UML_DSUB(b, REG_X, REG_X, REG_T);
			bound(f->negate_left, 0, 0x8000000);
			break;
		}
		switch (f->right)
		{
		case XV_RIGHT_ZERO:
			have_right = false;
			break;
		case XV_RIGHT_A:
		case XV_RIGHT_B:
			UML_DMOV(b, REG_Y, f->right == XV_RIGHT_A ? REG_A : REG_B);
			if (!c->narrow[f->right - XV_RIGHT_A])
				emit_clamp(b, REG_Y, -0x8000000, 0x7ffffff);
			bound(f->negate_right, -0x8000000, 0x7ffffff);
			break;
		case XV_RIGHT_R:
			UML_DSHL(b, REG_Y, latch_in(b, c, 0, REG_Y), imm(4));
			if (c->cell_wide[0])
				bound(false, -wide, wide);
			else
				bound(f->negate_right, -0x8000000, 0x7fffff0);
			break;
		case XV_RIGHT_P:
			UML_DMOV(b, REG_Y, product_in(b, c, REG_Y));
			emit_clamp(b, REG_Y, -0x8000000, 0x7ffffff);
			if (c->product_shift == DYNAMIC)
			{
				UML_LOAD(b, REG_T, STATE(product_shift), imm(0), SIZE_BYTE, SCALE_x1);
				UML_DSAR(b, REG_Y, REG_Y, REG_T);
			}
			else if (c->product_shift)
				UML_DSAR(b, REG_Y, REG_Y, imm(c->product_shift));
			bound(f->negate_right, -0x8000000, 0x7ffffff);
			break;
		default:
			UML_DSEXT(b, REG_Y, NEAR_IMMEDIATE(n, field), SIZE_DWORD);
			bound(false, -wide, wide);
			break;
		}

		if (have_left && have_right)
		{
			if (f->negate_left && f->negate_right)
			{
				UML_DADD(b, REG_T, REG_X, REG_Y);
				UML_DSUB(b, REG_T, imm(0), REG_T);
			}
			else if (f->negate_left)
				UML_DSUB(b, REG_T, REG_Y, REG_X);
			else if (f->negate_right)
				UML_DSUB(b, REG_T, REG_X, REG_Y);
			else
				UML_DADD(b, REG_T, REG_X, REG_Y);
		}
		else if (have_left)
		{
			if (f->negate_left)
				UML_DSUB(b, REG_T, imm(0), REG_X);
			else
				UML_DMOV(b, REG_T, REG_X);
		}
		else if (have_right)
		{
			if (f->negate_right)
				UML_DSUB(b, REG_T, imm(0), REG_Y);
			else
				UML_DMOV(b, REG_T, REG_Y);
		}
		else
			UML_DMOV(b, REG_T, imm(0));
		if (low < -0x10000000 || high > 0xfffffff)
		{
			UML_DSHL(b, REG_T, REG_T, imm(35));
			UML_DSAR(b, REG_T, REG_T, imm(35));
		}
		if (rc->demand_raw[n])
			UML_MOV(b, NEAR_AT(raw, n), REG_T);

		if (rc->demand_carry[n])
		{
			int64_t constant = (int)f->negate_left + (int)f->negate_right;
			if (have_left)
			{
				if (f->negate_left)
					UML_DXOR(b, REG_X, REG_X, imm(MASK29));
				UML_DAND(b, REG_X, REG_X, imm(MASK29));
			}
			else if (f->negate_left)
				constant += MASK29;
			if (have_right)
			{
				if (f->negate_right)
					UML_DXOR(b, REG_Y, REG_Y, imm(MASK29));
				UML_DAND(b, REG_Y, REG_Y, imm(MASK29));
			}
			else if (f->negate_right)
				constant += MASK29;
			if (!have_left && !have_right)
				UML_MOV(b, NEAR_AT(carry, n), imm(constant > MASK29 ? 1 : 0));
			else
			{
				const parameter_t sum = have_left ? REG_X : REG_Y;
				if (have_left && have_right)
					UML_DADD(b, REG_X, REG_X, REG_Y);
				if (constant)
					UML_DADD(b, sum, sum, imm(constant));
				UML_DCMP(b, sum, imm(MASK29));
				UML_SETc(b, COND_A, NEAR_AT(carry, n));
			}
		}

		if (r->wrap)
		{
			UML_DSHL(b, REG_T, REG_T, imm(36));
			UML_DSAR(b, REG_T, REG_T, imm(36));
		}
		else if (f->clamp)
			emit_clamp(b, REG_T, -0x8000000, 0x7ffffff);
	}

	enum { COEFFICIENT_NONE, COEFFICIENT_LOW, COEFFICIENT_OPERAND, COEFFICIENT_CELL, COEFFICIENT_A, COEFFICIENT_S } coefficient;
	if (f->multiply)
		coefficient = f->cell_coefficient ? COEFFICIENT_LOW : COEFFICIENT_OPERAND;
	else if (f->cell_coefficient)
		coefficient = COEFFICIENT_CELL;
	else if (f->source >= XV_SOURCE_M)
		coefficient = COEFFICIENT_A;
	else if (f->source == XV_SOURCE_S)
		coefficient = COEFFICIENT_S;
	else
		coefficient = COEFFICIENT_NONE;
	if (coefficient != COEFFICIENT_NONE)
	{
		if (f->source == XV_SOURCE_ZERO)
			product_set(b, c, imm(0));
		else
		{
			parameter_t source = REG_X;
			switch (f->source)
			{
			case XV_SOURCE_R:
			case XV_SOURCE_S:
			case XV_SOURCE_M:
			case XV_SOURCE_C:
				source = latch_in(b, c, f->source, REG_X);
				break;
			case XV_SOURCE_A:
			case XV_SOURCE_B:
				UML_DSAR(b, REG_X, f->source == XV_SOURCE_A ? REG_A : REG_B, imm(4));
				if (!c->narrow[f->source - XV_SOURCE_A])
					emit_clamp(b, REG_X, -0x800000, 0x7fffff);
				break;
			default:
				UML_DSAR(b, REG_X, product_in(b, c, REG_X), imm(4));
				UML_DSEXT(b, REG_X, REG_X, SIZE_DWORD);
				emit_clamp(b, REG_X, -0x800000, 0x7fffff);
				break;
			}
			switch (coefficient)
			{
			case COEFFICIENT_LOW:
				UML_DAND(b, REG_Y, latch_in(b, c, 3, REG_Y), imm(0xff));
				UML_DSHL(b, REG_Y, REG_Y, imm(15));
				break;
			case COEFFICIENT_OPERAND:
				UML_DSEXT(b, REG_Y, NEAR_AT(coefficient, n), SIZE_DWORD);
				break;
			case COEFFICIENT_CELL:
				UML_DSAR(b, REG_Y, latch_in(b, c, 3, REG_Y), imm(8));
				UML_DSHL(b, REG_Y, REG_Y, imm(8));
				break;
			case COEFFICIENT_A:
				UML_DSAR(b, REG_Y, REG_A, imm(4));
				if (!c->narrow[0])
					emit_clamp(b, REG_Y, -0x800000, 0x7fffff);
				UML_DSAR(b, REG_Y, REG_Y, imm(8));
				UML_DSHL(b, REG_Y, REG_Y, imm(8));
				break;
			default:
				UML_DSAR(b, REG_Y, latch_in(b, c, 3, REG_Y), imm(8));
				UML_DOR(b, REG_Y, REG_Y, imm(0x8000));
				UML_DSEXT(b, REG_Y, REG_Y, SIZE_WORD);
				UML_DSHL(b, REG_Y, REG_Y, imm(8));
				break;
			}
			UML_DMULSLW(b, REG_X, source, REG_Y);
			UML_DSAR(b, REG_X, REG_X, imm(19 - f->shift));
			product_set(b, c, REG_X);
		}
		const int shift = f->multiply && f->cell_coefficient ? 15 : 0;
		if (c->product_shift != shift)
		{
			UML_STORE(b, STATE(product_shift), imm(0), imm(shift), SIZE_BYTE, SCALE_x1);
			c->product_shift = shift;
		}
	}

	if (!r->hold)
	{
		const parameter_t acc = r->to_b ? REG_B : REG_A;
		const bool narrow = r->wrap || f->clamp;
		if (!r->gated || commit == 1)
		{
			UML_DMOV(b, acc, REG_T);
			c->narrow[r->to_b] = narrow;
		}
		else if (commit == DYNAMIC)
		{
			UML_TEST(b, NEAR_OF(commit), imm(1));
			UML_DMOVc(b, COND_NZ, acc, REG_T);
			c->narrow[r->to_b] = c->narrow[r->to_b] && narrow;
		}
	}

	for (int latch = 0; latch < 4; latch++)
		if (bit(deferred, latch))
		{
			latch_set(b, c, latch, c->waits[latch]);
			c->cell_wide[latch] = c->scratch_wide[latch];
		}
	emit_merge(b, c);
	if (r->hold)
		c->last_hold = HOLD_SET;
	else
	{
		c->last = chain_row(n);
		if (!r->gated || !r->condition || commit == 1)
			c->last_hold = HOLD_CLEAR;
		else if (commit == 0)
			c->last_hold = HOLD_SET;
		else
		{
			UML_MOV(b, REG_X, NEAR_OF(commit));
			UML_XOR(b, REG_X, REG_X, imm(1));
			UML_STORE(b, STATE(last_hold), imm(0), REG_X, SIZE_BYTE, SCALE_x1);
			c->last_hold = HOLD_DYNAMIC;
		}
	}
}

/* the left shift and the special ALU (predicate modes 3 and 4) into REG_T, its result as the flag chain sees it into
   the row's buffer and its carry beside it; the left operand in REG_X, the right in REG_Y, the shifted left in REG_Z */
static void emit_special(sink_t *b, context_t *c, const Xv::Row *r, const Xv::Fields *f, int n)
{
	xv_recompiler_t *rc = b->rc;
	bool overflows = false;

	switch (f->left)
	{
	case XV_LEFT_ZERO:
		UML_DMOV(b, REG_X, imm(0));
		UML_DMOV(b, REG_Z, imm(0));
		break;
	case XV_LEFT_R:
	case XV_LEFT_S:
	case XV_LEFT_M:
		UML_DSHL(b, REG_X, latch_in(b, c, f->left - XV_LEFT_R, REG_X), imm(4));
		UML_DMOV(b, REG_Z, REG_X);
		break;
	case XV_LEFT_A:
	case XV_LEFT_B:
		UML_DMOV(b, REG_X, f->left == XV_LEFT_A ? REG_A : REG_B);
		if (!c->narrow[f->left - XV_LEFT_A])
			emit_clamp(b, REG_X, -0x8000000, 0x7ffffff);
		UML_DMOV(b, REG_Z, REG_X);
		break;
	default:
		UML_DMOV(b, REG_X, f->left == XV_LEFT_MAG_A ? REG_A : REG_B);
		if (!c->narrow[f->left - XV_LEFT_MAG_A])
			emit_clamp(b, REG_X, -0x8000000, 0x7ffffff);
		UML_DSAR(b, REG_W, REG_X, imm(63));
		UML_DXOR(b, REG_X, REG_X, REG_W);
		UML_DMOV(b, REG_Z, REG_X);
		UML_DSUB(b, REG_X, REG_X, REG_W);
		break;
	}
	if (f->negate_left)
		UML_DXOR(b, REG_Z, REG_Z, imm(-1));
	switch (f->right)
	{
	case XV_RIGHT_ZERO:
		UML_DMOV(b, REG_Y, imm(0));
		break;
	case XV_RIGHT_A:
	case XV_RIGHT_B:
		UML_DMOV(b, REG_Y, f->right == XV_RIGHT_A ? REG_A : REG_B);
		if (!c->narrow[f->right - XV_RIGHT_A])
			emit_clamp(b, REG_Y, -0x8000000, 0x7ffffff);
		break;
	case XV_RIGHT_R:
		UML_DSHL(b, REG_Y, latch_in(b, c, 0, REG_Y), imm(4));
		break;
	case XV_RIGHT_P:
		UML_DMOV(b, REG_Y, product_in(b, c, REG_Y));
		emit_clamp(b, REG_Y, -0x8000000, 0x7ffffff);
		if (c->product_shift == DYNAMIC)
		{
			UML_LOAD(b, REG_T, STATE(product_shift), imm(0), SIZE_BYTE, SCALE_x1);
			UML_DSAR(b, REG_Y, REG_Y, REG_T);
		}
		else if (c->product_shift)
			UML_DSAR(b, REG_Y, REG_Y, imm(c->product_shift));
		break;
	default:
		UML_DSEXT(b, REG_Y, NEAR_IMMEDIATE(n, f == &r->fields[1]), SIZE_DWORD);
		break;
	}

	if (r->predicate == XV_PREDICATE_SHIFT)
	{
		overflows = true;
		const unsigned fixed = r->argument & 0xf;
		parameter_t count = imm(fixed);
		if (!fixed)
		{
			UML_DMOV(b, REG_W, REG_Y);
			if (f->negate_right)
				UML_DXOR(b, REG_W, REG_W, imm(-1));
			UML_DSAR(b, REG_W, REG_W, imm(4));
			UML_DAND(b, REG_W, REG_W, imm(0xf));
			count = REG_W;
		}
		UML_DSHL(b, REG_T, REG_Z, count);
		if (rc->demand_carry[n])
		{
			UML_DAND(b, REG_X, REG_Z, imm(0xfffffff));
			UML_DSHL(b, REG_X, REG_X, count);
			UML_DCMP(b, REG_X, imm(0xfffffff));
			UML_SETc(b, COND_A, NEAR_AT(carry, n));
		}
		if (rc->demand_raw[n])
		{
			UML_DADD(b, REG_X, REG_T, imm(0x8000000));
			UML_DCMP(b, REG_X, imm(0xfffffff));
			UML_SETc(b, COND_A, NEAR_OF(overflow));
		}
		if (r->wrap)
		{
			UML_DSHL(b, REG_T, REG_T, imm(36));
			UML_DSAR(b, REG_T, REG_T, imm(36));
		}
		else
			emit_clamp(b, REG_T, -0x8000000, 0x7ffffff);
	}
	else
	{
		const int op = r->argument & 7;
		if (op == XV_SPECIAL_MAX || op == XV_SPECIAL_MIN)
		{
			if (f->negate_left)
				UML_DSUB(b, REG_W, imm(0), REG_X);
			else
				UML_DMOV(b, REG_W, REG_X);
			UML_DSUB(b, REG_W, REG_W, REG_Y);
			if (!r->wrap)
			{
				UML_DSHL(b, REG_W, REG_W, imm(36));
				UML_DSAR(b, REG_W, REG_W, imm(36));
			}
			UML_DSAR(b, REG_T, REG_Z, imm(4));
			UML_DSEXT(b, REG_T, REG_T, SIZE_DWORD);
			UML_DSHL(b, REG_T, REG_T, imm(4));
			UML_DCMP(b, REG_W, imm(0));
			UML_DMOVc(b, op == XV_SPECIAL_MAX ? COND_L : COND_GE, REG_T, REG_Y);
		}
		else if (op == XV_SPECIAL_FEEDBACK)
		{
			overflows = !r->wrap;
			UML_DSHL(b, REG_W, REG_Z, imm(1));
			if (rc->demand_carry[n])
			{
				UML_DSHR(b, REG_T, REG_W, imm(28));
				UML_DAND(b, REG_T, REG_T, imm(1));
				UML_MOV(b, NEAR_AT(carry, n), REG_T);
			}
			if (overflows && rc->demand_raw[n])
			{
				UML_DADD(b, REG_T, REG_W, imm(0x8000000));
				UML_DCMP(b, REG_T, imm(0xfffffff));
				UML_SETc(b, COND_A, NEAR_OF(overflow));
			}
			UML_DSAR(b, REG_X, REG_W, imm(4));
			if (r->wrap)
				UML_DSEXT(b, REG_X, REG_X, SIZE_DWORD);
			else
				emit_clamp(b, REG_X, -0x800000, 0x7fffff);
			UML_DSAR(b, REG_Y, REG_X, imm(1));
			UML_DSAR(b, REG_T, REG_Y, imm(1));
			UML_DXOR(b, REG_T, REG_T, REG_Y);
			UML_DSAR(b, REG_W, REG_Y, imm(6));
			UML_DXOR(b, REG_T, REG_T, REG_W);
			UML_DSAR(b, REG_W, REG_Y, imm(23));
			UML_DXOR(b, REG_T, REG_T, REG_W);
			UML_DAND(b, REG_T, REG_T, imm(1));
			UML_DAND(b, REG_X, REG_X, imm(~(sljit_sw)1));
			UML_DOR(b, REG_X, REG_X, REG_T);
			UML_DCMP(b, REG_Z, imm(0));
			UML_SETc(b, COND_E, REG_W);
			UML_DOR(b, REG_X, REG_X, REG_W);
			UML_DSHL(b, REG_T, REG_X, imm(4));
		}
		else if (op == XV_SPECIAL_NORMALIZE)
		{
			UML_DSAR(b, REG_X, REG_Z, imm(4));
			UML_DSEXT(b, REG_X, REG_X, SIZE_DWORD);
			UML_DSAR(b, REG_W, REG_X, imm(63));
			UML_DXOR(b, REG_X, REG_X, REG_W);
			UML_DAND(b, REG_X, REG_X, imm(0x7fffff));
			UML_DOR(b, REG_X, REG_X, imm(0x80));
			UML_DCLZ(b, REG_T, REG_X);
			UML_DSUB(b, REG_T, REG_T, imm(9));
			UML_DAND(b, REG_T, REG_T, imm(0xff));
			UML_DSHL(b, REG_T, REG_T, imm(4));
		}
		else
		{
			UML_DSAR(b, REG_T, REG_Z, imm(4));
			UML_DSEXT(b, REG_T, REG_T, SIZE_DWORD);
			if (op != XV_SPECIAL_COPY)
			{
				UML_DSAR(b, REG_W, REG_Y, imm(4));
				UML_DSEXT(b, REG_W, REG_W, SIZE_DWORD);
				if (f->negate_right)
					UML_DXOR(b, REG_W, REG_W, imm(-1));
				if (op == XV_SPECIAL_AND)
					UML_DAND(b, REG_T, REG_T, REG_W);
				else if (op == XV_SPECIAL_OR)
					UML_DOR(b, REG_T, REG_T, REG_W);
				else
					UML_DXOR(b, REG_T, REG_T, REG_W);
			}
			UML_DSHL(b, REG_T, REG_T, imm(4));
		}
		if (rc->demand_carry[n] && op != XV_SPECIAL_FEEDBACK)
			UML_MOV(b, NEAR_AT(carry, n), imm(0));
	}

	UML_DSHL(b, REG_T, REG_T, imm(35));
	UML_DSAR(b, REG_T, REG_T, imm(35));
	if (rc->demand_raw[n])
	{
		if (overflows)
		{
			UML_MOV(b, REG_X, NEAR_OF(overflow));
			UML_DSHL(b, REG_X, REG_X, imm(28));
			UML_DXOR(b, REG_X, REG_X, REG_T);
			UML_DSHL(b, REG_X, REG_X, imm(35));
			UML_DSAR(b, REG_X, REG_X, imm(35));
			UML_MOV(b, NEAR_AT(raw, n), REG_X);
		}
		else
			UML_MOV(b, NEAR_AT(raw, n), REG_T);
	}
	if (r->wrap)
	{
		UML_DSHL(b, REG_T, REG_T, imm(36));
		UML_DSAR(b, REG_T, REG_T, imm(36));
	}
	else if (f->clamp)
		emit_clamp(b, REG_T, -0x8000000, 0x7ffffff);
}

/* one memory operation; a read into a latch this row reads lands in its scratch until the row's end.  In the hand-back
   code a store into the work cells in the budget's last slot is the late cells' */
static void emit_access(sink_t *b, context_t *c, int mode, uint16_t address, int bus_mode, uint8_t consumed, uint8_t *deferred)
{
	xv_recompiler_t *rc = b->rc;
	switch (mode)
	{
	case XV_MEM_NONE:
		if (bit(address, 9))
		{
			const uint32_t skip = rc->label++;
			UML_MOV(b, REG_X, STATE(tap_count));
			UML_CMP(b, REG_X, imm(XV_TAPS));
			UML_JMPc(b, COND_AE, skip);
			UML_DSAR(b, REG_Y, bit(address, 8) ? REG_B : REG_A, imm(4));
			UML_STORE(b, DEV(tap_delay), REG_X, REG_Y, SIZE_DWORD, SCALE_x4);
			UML_STORE(b, DEV(tap_cell), REG_X, imm(address | 0x100), SIZE_WORD, SCALE_x2);
			UML_ADD(b, REG_Y, STATE(steps), imm(rc->steps_pending));
			UML_STORE(b, DEV(tap_slot), REG_X, REG_Y, SIZE_WORD, SCALE_x2);
			UML_ADD(b, STATE(tap_count), REG_X, imm(1));
			UML_LABEL(b, skip);
		}
		break;
	case XV_MEM_STORE_P:
		if (address < XV_IBUS_BANK)
		{
			UML_DSAR(b, REG_X, product_in(b, c, REG_X), imm(4));
			UML_DSEXT(b, REG_X, REG_X, SIZE_DWORD);
			emit_clamp(b, REG_X, -0x800000, 0x7fffff);
			emit_cell_write(b, address, bus_mode);
		}
		break;
	case XV_MEM_STORE_A:
	case XV_MEM_STORE_B:
		if (address < XV_IBUS_BANK)
		{
			const bool late = rc->handback && address >= XV_IBUS_MIX;
			const uint32_t store = rc->label++;
			const uint32_t done = rc->label++;
			if (late)
			{
				UML_ADD(b, REG_Y, STATE(steps), imm(rc->steps_pending));
				UML_CMP(b, REG_Y, imm(XV_DSP_ROW_BUDGET - 1));
				UML_JMPc(b, COND_NE, store);
				UML_MOV(b, REG_X, STATE(late_count));
				UML_CMP(b, REG_X, imm(2));
				UML_JMPc(b, COND_AE, done);
				UML_STORE(b, DEV(late_cell), REG_X, imm(address), SIZE_WORD, SCALE_x2);
				UML_ADD(b, STATE(late_count), REG_X, imm(1));
				UML_JMP(b, done);
				UML_LABEL(b, store);
			}
			UML_DSAR(b, REG_X, mode == XV_MEM_STORE_A ? REG_A : REG_B, imm(4));
			if (!c->narrow[mode - XV_MEM_STORE_A])
				emit_clamp(b, REG_X, -0x800000, 0x7fffff);
			emit_cell_write(b, address, bus_mode);
			if (late)
				UML_LABEL(b, done);
		}
		break;
	default:
	{
		const int latch = mode - XV_MEM_READ_R;
		const bool wide = emit_cell_read(b, address, bus_mode);
		if (bit(consumed, latch))
		{
			if (!bit(*deferred, latch))
			{
				c->waits[latch] = c->waiting == 0 ? REG_Z : c->waiting == 1 ? REG_W : NEAR_AT(scratch, latch);
				c->waiting++;
			}
			UML_MOV(b, c->waits[latch], REG_X);
			*deferred |= 1 << latch;
			c->scratch_wide[latch] = wide;
		}
		else
		{
			latch_set(b, c, latch, REG_X);
			c->cell_wide[latch] = wide;
		}
		break;
	}
	}
}

/* a parameter-bank row's second operation when its predicate fails */
static void emit_alternative(sink_t *b, context_t *c, const Xv::Row *r, int bus_mode, uint8_t consumed, uint8_t *deferred)
{
	if (r->mode2 >= XV_MEM_READ_R)
		emit_access(b, c, r->mode2, XV_IBUS_BANK + r->argument, bus_mode, consumed, deferred);
	else if (r->predicate == XV_PREDICATE_PARAMETER_STORE)
		emit_access(b, c, r->mode2, r->address2, bus_mode, consumed, deferred);
}

/* a cell into REG_X as a 32-bit value; the ring's index and the row count go through REG_Y */
static bool emit_cell_read(sink_t *b, uint16_t address, int bus_mode)
{
	xv_recompiler_t *rc = b->rc;
	if (address < XV_IBUS_STATIC)
	{
		UML_MOV(b, REG_X, RING_AT(address));
		UML_SHL(b, REG_X, REG_X, imm(8));
		UML_SAR(b, REG_X, REG_X, imm(8));
	}
	else if (address < XV_IBUS_MIX)
	{
		UML_MOV(b, REG_X, DEV_AT(iram_static, address - XV_IBUS_STATIC));
		UML_SHL(b, REG_X, REG_X, imm(8));
		UML_SAR(b, REG_X, REG_X, imm(8));
	}
	else if (address < XV_IBUS_BANK)
		UML_MOV(b, REG_X, DEV_AT(work, bus_mode * XV_WORK_CELLS + address - XV_IBUS_MIX));
	else if (address < XV_IBUS_BANK_END)
	{
		const int index = address - XV_IBUS_BANK;
		UML_ADD(b, REG_Y, STATE(steps), imm(rc->steps_pending));
		UML_MOV(b, REG_X, DEV_AT(bank, index));
		UML_CMP(b, REG_Y, imm(xv_bank_slot(index)));
		UML_MOVc(b, COND_AE, REG_X, DEV_AT(bank_next, index));
	}
	else
		UML_MOV(b, REG_X, imm(xv_high_cell(address)));
	return address >= XV_IBUS_MIX && address < XV_IBUS_BANK_END;
}

/* REG_X into a cell; the ring's index goes through REG_Y */
static void emit_cell_write(sink_t *b, uint16_t address, int bus_mode)
{
	if (address < XV_IBUS_STATIC)
	{
		UML_MOV(b, RING_AT(address), REG_X);
	}
	else if (address < XV_IBUS_MIX)
		UML_MOV(b, DEV_AT(iram_static, address - XV_IBUS_STATIC), REG_X);
	else if (address < XV_IBUS_BANK)
		UML_MOV(b, DEV_AT(work, bus_mode * XV_WORK_CELLS + address - XV_IBUS_MIX), REG_X);
}

/* a register clamped: two compares that seldom branch, to ends emitted after the page */
static void emit_clamp(sink_t *b, parameter_t reg, int64_t low, int64_t high)
{
	xv_recompiler_t *rc = b->rc;
	clamp_stub_t stub;
	stub.high_label = rc->label++;
	stub.low_label = rc->label++;
	stub.back = rc->label++;
	stub.reg = reg;
	stub.low = low;
	stub.high = high;
	UML_DCMP(b, reg, imm(high));
	UML_JMPc(b, COND_G, stub.high_label);
	UML_DCMP(b, reg, imm(low));
	UML_JMPc(b, COND_L, stub.low_label);
	UML_LABEL(b, stub.back);
	if (!b->c)
		return;
	if (rc->stub_count == rc->stub_capacity)
	{
		const int capacity = rc->stub_capacity ? 2 * rc->stub_capacity : 256;
		clamp_stub_t *grown = static_cast<clamp_stub_t *>(realloc(rc->stubs, (size_t)capacity * sizeof(*grown)));
		if (!grown)
		{
			rc->failed = true;
			return;
		}
		rc->stubs = grown;
		rc->stub_capacity = capacity;
	}
	rc->stubs[rc->stub_count++] = stub;
}

static void emit_stubs(sink_t *b)
{
	xv_recompiler_t *rc = b->rc;
	for (int i = 0; i < rc->stub_count; i++)
	{
		const clamp_stub_t *stub = &rc->stubs[i];
		UML_LABEL(b, stub->high_label);
		UML_DMOV(b, stub->reg, imm(stub->high));
		UML_JMP(b, stub->back);
		UML_LABEL(b, stub->low_label);
		UML_DMOV(b, stub->reg, imm(stub->low));
		UML_JMP(b, stub->back);
	}
	rc->stub_count = 0;
}

/* ---------------------------------------------------------------- the flag chain

   A condition reads the flag; at a row's end the last result becomes the flag unless it was held.  Along straight
   code the compiler knows which row's result each is, and that row stores it where it is wanted; at a hash entry they
   are whatever memory holds, and code that leaves for another entry writes memory first. */

/* a condition code of two or more against the flag, as the host condition that holds when it does; uses REG_X and REG_Y */
static sljit_s32 emit_condition(sink_t *b, const context_t *c, int code)
{
	xv_recompiler_t *rc = b->rc;
	chain_value_t v = c->flag;
	const parameter_t value = v.kind == CHAIN_ROW ? NEAR_AT(raw, v.row) : v.kind == CHAIN_IN_LAST ? STATE(last) : STATE(flag);
	const bool wants_value = code != 4 && code != 5;
	const bool wants_carry = code == 4 || code == 5 || code >= 0xc;
	if (wants_value)
		demand_raw(rc, v);
	if (wants_carry)
	{
		demand_carry(rc, v);
		if (v.kind == CHAIN_ROW)
			UML_MOV(b, REG_X, NEAR_AT(carry, v.row));
		else
			UML_LOAD(b, REG_X, v.kind == CHAIN_IN_LAST ? STATE(last_carry) : STATE(flag_carry), imm(0), SIZE_BYTE, SCALE_x1);
	}
	switch (code)
	{
	case 0x2: UML_CMP(b, value, imm(0)); return COND_E;
	case 0x3: UML_CMP(b, value, imm(0)); return COND_NE;
	case 0x4: UML_TEST(b, REG_X, imm(1)); return COND_NZ;
	case 0x5: UML_TEST(b, REG_X, imm(1)); return COND_Z;
	case 0x6:
	case 0x7:
		UML_ADD(b, REG_Y, value, imm(0x8000000));
		UML_CMP(b, REG_Y, imm(0x10000000));
		return code == 0x6 ? COND_AE : COND_B;
	case 0x8: UML_CMP(b, value, imm(0)); return COND_GE;
	case 0x9: UML_CMP(b, value, imm(0)); return COND_L;
	case 0xa: UML_CMP(b, value, imm(0)); return COND_G;
	case 0xb: UML_CMP(b, value, imm(0)); return COND_LE;
	case 0xc:
	case 0xd:
		UML_CMP(b, value, imm(0));
		UML_SETc(b, COND_E, REG_Y);
		UML_OR(b, REG_X, REG_X, REG_Y);
		UML_TEST(b, REG_X, imm(1));
		return code == 0xc ? COND_NZ : COND_Z;
	default:
		UML_CMP(b, value, imm(0));
		UML_SETc(b, COND_NE, REG_Y);
		UML_AND(b, REG_X, REG_X, REG_Y);
		UML_TEST(b, REG_X, imm(1));
		return code == 0xe ? COND_NZ : COND_Z;
	}
}

/* what every row does at its end before its own result: the last result becomes the flag unless it was held */
static void emit_merge(sink_t *b, context_t *c)
{
	xv_recompiler_t *rc = b->rc;
	if (c->last_hold == HOLD_CLEAR)
		c->flag = c->last;
	else if (c->last_hold == HOLD_DYNAMIC)
	{
		emit_store_flag(b, c);
		demand_raw(rc, c->last);
		demand_carry(rc, c->last);
		const uint32_t skip = rc->label++;
		UML_LOAD(b, REG_X, STATE(last_hold), imm(0), SIZE_BYTE, SCALE_x1);
		UML_TEST(b, REG_X, imm(1));
		UML_JMPc(b, COND_NZ, skip);
		if (c->last.kind == CHAIN_ROW)
		{
			UML_MOV(b, STATE(flag), NEAR_AT(raw, c->last.row));
			UML_MOV(b, REG_X, NEAR_AT(carry, c->last.row));
		}
		else
		{
			UML_MOV(b, STATE(flag), STATE(last));
			UML_LOAD(b, REG_X, STATE(last_carry), imm(0), SIZE_BYTE, SCALE_x1);
		}
		UML_STORE(b, STATE(flag_carry), imm(0), REG_X, SIZE_BYTE, SCALE_x1);
		UML_LABEL(b, skip);
		c->flag = chain_in(CHAIN_IN_FLAG);
	}
}

/* the chain into memory, for code that hands over; a held last result is never read again, but it is state */
static void emit_materialize(sink_t *b, const context_t *c)
{
	xv_recompiler_t *rc = b->rc;
	emit_flush(b, c);
	emit_store_flag(b, c);
	if (c->last.kind == CHAIN_ROW)
	{
		demand_raw(rc, c->last);
		demand_carry(rc, c->last);
		UML_MOV(b, STATE(last), NEAR_AT(raw, c->last.row));
		UML_MOV(b, REG_X, NEAR_AT(carry, c->last.row));
		UML_STORE(b, STATE(last_carry), imm(0), REG_X, SIZE_BYTE, SCALE_x1);
	}
	if (c->last_hold != HOLD_DYNAMIC)
		UML_STORE(b, STATE(last_hold), imm(0), imm(c->last_hold), SIZE_BYTE, SCALE_x1);
}

static void emit_store_flag(sink_t *b, const context_t *c)
{
	xv_recompiler_t *rc = b->rc;
	if (c->flag.kind == CHAIN_ROW)
	{
		demand_raw(rc, c->flag);
		demand_carry(rc, c->flag);
		UML_MOV(b, STATE(flag), NEAR_AT(raw, c->flag.row));
		UML_MOV(b, REG_X, NEAR_AT(carry, c->flag.row));
		UML_STORE(b, STATE(flag_carry), imm(0), REG_X, SIZE_BYTE, SCALE_x1);
	}
	else if (c->flag.kind == CHAIN_IN_LAST)
	{
		UML_MOV(b, STATE(flag), STATE(last));
		UML_LOAD(b, REG_X, STATE(last_carry), imm(0), SIZE_BYTE, SCALE_x1);
		UML_STORE(b, STATE(flag_carry), imm(0), REG_X, SIZE_BYTE, SCALE_x1);
	}
}

/* the rows since the last charge onto the sample's count */
static void emit_charge(sink_t *b)
{
	xv_recompiler_t *rc = b->rc;
	if (!rc->steps_pending)
		return;
	UML_ADD(b, STATE(steps), STATE(steps), imm(rc->steps_pending));
	rc->steps_pending = 0;
}

/* to an entry: within the page directly, otherwise through the table; past the mapped rows the sample ends */
static void emit_goto(sink_t *b, int target, int mode, int start, int end)
{
	if (target > LAST_ROW)
		UML_EXH(b, b->rc->finish);
	else if (target >= start && target < end)
		UML_JMP(b, LABEL_ROW + (uint32_t)target);
	else
		UML_HASHJMP(b, mode, target);
}

static void emit_handback(sink_t *b, const context_t *c, int n, int mode)
{
	emit_charge(b);
	emit_materialize(b, c);
	UML_HASHJMP(b, mode | MODE_HANDBACK, n);
}

/* ---------------------------------------------------------------- the hand-back code

   What the compiled code leaves to it: the budget's last slots, a delay slot that redirects the fetch again or sits at
   the fetch bound, and the rows past the end those leave.  Every row is an entry; the budget is tested and charged at
   each, the chain lives in memory between them, and the redirect waiting for the row after a delay slot is the near
   block's pending row. */

static void walk_handback(xv_recompiler_t *rc, int page, int mode, sljit_compiler *block)
{
	sink_t sb = { block, rc, 0, { 0, 0 }, { 0, 0 } };
	sink_t *b = &sb;
	const Xv *d = rc->device;
	const int start = page * PAGE;
	const int end = start + PAGE;
	const int rows_end = d->rows_end;
	rc->handback = true;
	rc->label = LABEL_LOCAL;
	rc->steps_pending = 0;
	rc->counted = 0;
	rc->segment = -1;
	rc->stub_count = 0;

	for (int n = start; n < end && n <= LAST_ROW; n++)
	{
		const Xv::Row *r = &d->rows[n];
		const bool flow = r->kind == XV_ROW_BRANCH || r->kind == XV_ROW_JUMP;
		const bool dynamic = r->kind == XV_ROW_BRANCH && r->condition > 1;
		const int target = r->kind == XV_ROW_JUMP ? r->target : (n + 1 + r->displacement) & (ROWS - 1);
		context_t c = context_fresh();
		UML_HASH(b, mode, n);
		UML_LABEL(b, LABEL_ROW + (uint32_t)n);

		UML_CMP(b, STATE(steps), imm(XV_DSP_ROW_BUDGET));
		const uint32_t within = rc->label++;
		UML_JMPc(b, COND_B, within);
		UML_EXH(b, rc->exit);
		UML_LABEL(b, within);

		if (n > rows_end)
		{
			const uint32_t live = rc->label++;
			UML_CMP(b, NEAR_OF(pending), imm(0));
			UML_JMPc(b, COND_GE, live);
			emit_merge(b, &c);
			c.last_hold = HOLD_SET;
			emit_materialize(b, &c);
			UML_ADD(b, REG_X, STATE(steps), imm(XV_DSP_ROWS_MAPPED - n));
			UML_CMP(b, REG_X, imm(XV_DSP_ROW_BUDGET));
			UML_MOVc(b, COND_A, REG_X, imm(XV_DSP_ROW_BUDGET));
			UML_MOV(b, STATE(steps), REG_X);
			UML_EXH(b, rc->exit);
			UML_LABEL(b, live);
			c = context_fresh();
		}

		if (flow)
		{
			if (dynamic)
			{
				const sljit_s32 cond = emit_condition(b, &c, r->condition);
				UML_SETc(b, cond, NEAR_OF(taken));
			}
			const Xv::Row *slot_row = &d->rows[n + 1];
			if (r->inert && n + 1 < XV_DSP_ROWS_MAPPED && target == n && slot_row->inert && slot_row->kind == XV_ROW_PLAIN)
			{
				const uint32_t go = rc->label++;
				if (dynamic)
				{
					UML_TEST(b, NEAR_OF(taken), imm(1));
					UML_JMPc(b, COND_Z, go);
				}
				UML_CMP(b, NEAR_OF(pending), imm(0));
				UML_JMPc(b, COND_GE, go);
				UML_LOAD(b, REG_X, STATE(last_hold), imm(0), SIZE_BYTE, SCALE_x1);
				UML_TEST(b, REG_X, imm(1));
				UML_JMPc(b, COND_Z, go);
				UML_MOV(b, STATE(steps), imm(XV_DSP_ROW_BUDGET));
				UML_EXH(b, rc->exit);
				UML_LABEL(b, go);
			}
			emit_row(b, &c, n, mode, 1, 1);
			rc->steps_pending++;
		}
		else
			emit_any_row(b, &c, n, mode);
		emit_charge(b);
		emit_materialize(b, &c);
		if (n == LAST_ROW)
		{
			UML_EXH(b, rc->finish);
			continue;
		}

		const uint32_t redirected = rc->label++;
		UML_MOV(b, REG_X, NEAR_OF(pending));
		UML_CMP(b, REG_X, imm(0));
		UML_JMPc(b, COND_GE, redirected);
		if (flow)
		{
			const uint32_t skip = rc->label++;
			if (dynamic)
			{
				UML_TEST(b, NEAR_OF(taken), imm(1));
				UML_JMPc(b, COND_Z, skip);
			}
			UML_MOV(b, NEAR_OF(pending), imm(target));
			UML_LABEL(b, skip);
		}
		if (n + 1 < end)
			UML_JMP(b, LABEL_ROW + (uint32_t)n + 1);
		else
			UML_HASHJMP(b, mode, n + 1);

		UML_LABEL(b, redirected);
		UML_MOV(b, NEAR_OF(pending), imm(-1));
		if (flow)
		{
			const uint32_t skip = rc->label++;
			if (dynamic)
			{
				UML_TEST(b, NEAR_OF(taken), imm(1));
				UML_JMPc(b, COND_Z, skip);
			}
			if (r->kind == XV_ROW_JUMP)
				UML_MOV(b, NEAR_OF(pending), imm(r->target));
			else
			{
				UML_ADD(b, REG_Y, REG_X, imm(r->displacement));
				UML_AND(b, REG_Y, REG_Y, imm(ROWS - 1));
				UML_MOV(b, NEAR_OF(pending), REG_Y);
			}
			UML_LABEL(b, skip);
		}
		hashjmp_dynamic(b, mode, REG_X);
	}
	emit_stubs(b);
}

#else

xv_recompiler_t *xv_recompiler_create(Xv *device, JitAlloc *jit) { (void)device; (void)jit; return nullptr; }
void xv_recompiler_release(xv_recompiler_t *rc) { (void)rc; }
void XvRecompilerFree::operator()(xv_recompiler_t *rc) const { (void)rc; }
void xv_recompiler_reset(xv_recompiler_t *rc) { (void)rc; }
void xv_recompiler_touched(xv_recompiler_t *rc, int n) { (void)rc; (void)n; }
bool xv_recompiler_run(xv_recompiler_t *rc) { (void)rc; return false; }
bool xv_recompiler_failed(const xv_recompiler_t *rc) { (void)rc; return true; }

#endif
}
