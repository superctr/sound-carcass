#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "dsp/lsp.h"
#include "core/state.h"

static const int32_t IMMEDIATE[5] = { 0, 1 << 7, 1 << 12, 1 << 17, 1 << 22 };

static inline int32_t narrow(int32_t v) { return (int32_t)((uint32_t)v << 8) >> 8; }

/* ------------------------------------------------------------------ decode */

typedef struct lsp_insn
{
	uint8_t opcode;
	uint8_t store;
	uint8_t command;
	uint8_t offset;
	uint8_t coefficient;
	uint8_t shift;
	bool present;
} lsp_insn_t;

static lsp_insn_t decode(uint32_t word)
{
	lsp_insn_t s;
	s.opcode = (word >> 21) & 7;
	s.store = (word >> 19) & 3;
	s.command = (word >> 16) & 7;
	s.offset = (word >> 8) & 0x7f;
	s.coefficient = word & 0xff;
	s.shift = ((word >> 15) & 1) ? 5 : 7;
	s.present = word != 0;
	return s;
}

static bool is_special(const lsp_insn_t *s) { return s->present && s->opcode >= LSP_OP_SPECIAL_A && (s->offset & 0x40); }
static int insn_slot(const lsp_insn_t *s) { return s->offset & 0x1f; }
static bool insn_replace(const lsp_insn_t *s) { return (s->offset >> 5) & 1; }
static bool is_immediate(int offset) { return offset >= 1 && offset <= 4; }
static bool is_mul(const lsp_insn_t *s) { return s->present && s->opcode == LSP_OP_MUL; }
static bool is_low_half(const lsp_insn_t *s) { return is_mul(s) && (s->coefficient & 0x40); }

static bool is_jump(const lsp_insn_t *s)
{
	return is_special(s) && insn_slot(s) >= LSP_SLOT_JUMP_NEGATIVE && insn_slot(s) <= LSP_SLOT_JUMP;
}

static bool is_second_operand(const lsp_insn_t *s)
{
	return is_special(s) && insn_slot(s) == LSP_SLOT_ERAM_WRITE && !s->store;
}

static bool is_write_latch(const lsp_insn_t *s)
{
	return is_special(s) && insn_slot(s) == LSP_SLOT_ERAM_WRITE && s->store;
}

static bool coefficient_is_free(const lsp_insn_t *s)
{
	return s->present && s->opcode != LSP_OP_MUL && !is_jump(s);
}

/* ------------------------------------------------------------------ host */

bool lsp_init(lsp_t *lsp, jit_alloc_t *jit)
{
	memset(lsp, 0, sizeof(*lsp));
	lsp->jit = jit;
	lsp->eram_block_float = true;
	lsp->eram = calloc(LSP_ERAM_SIZE, sizeof(int32_t));
	return lsp->eram != NULL;
}

void lsp_set_eram_block_float(lsp_t *lsp, bool on)
{
	lsp->eram_block_float = on;
	lsp->dirty = true;
}

void lsp_release(lsp_t *lsp)
{
	jit_code_free(lsp->jit, &lsp->code[0]);
	jit_code_free(lsp->jit, &lsp->code[1]);
	lsp->sample = NULL;
	free(lsp->eram);
	lsp->eram = NULL;
}

void lsp_reset(lsp_t *lsp)
{
	memset(lsp->program, 0, sizeof(lsp->program));
	memset(lsp->iram_window, 0, sizeof(lsp->iram_window));
	memset(lsp->eram, 0, LSP_ERAM_SIZE * sizeof(int32_t));
	memset(lsp->eram_cmd, 0, sizeof(lsp->eram_cmd));
	memset(&lsp->state, 0, sizeof(lsp->state));
	memset(lsp->patched, 0, sizeof(lsp->patched));
	lsp->configuration = 0;
	lsp->running = false;
	lsp->dirty = true;
	lsp->serial_in[0] = lsp->serial_in[1] = 0;
	lsp->serial_out[0] = lsp->serial_out[1] = 0;
	lsp->audio_out = 0;
	lsp->host_data = 0;
	lsp->host_read = 0;
	lsp->host_address = 0;
}

static uint32_t internal_read(const lsp_t *lsp, uint32_t address)
{
	return (address < LSP_PROGRAM_BASE) ? (uint32_t)(lsp->iram[address] & 0xffffff) : lsp->program[address - LSP_PROGRAM_BASE];
}

static void internal_write(lsp_t *lsp, uint32_t address, uint32_t data)
{
	if (address < LSP_PROGRAM_BASE)
	{
		lsp->iram[address] = lsp->iram_mirror[address] = narrow((int32_t)data);
		return;
	}

	const int n = address - LSP_PROGRAM_BASE;
	const uint32_t old = lsp->program[n];
	const uint32_t word = data & 0xffffff;
	if (old == word)
		return;
	lsp->program[n] = word;

	const lsp_insn_t s = decode(old);
	if (lsp->running && ((old ^ word) & 0xffff00) == 0 && coefficient_is_free(&s))
	{
		lsp->patched[n] = 1;
		if (!lsp->cell[n])
			lsp->dirty = true;
	}
	else
	{
		lsp->patched[n] = 0;
		lsp->dirty = true;
	}
}

static void configure(lsp_t *lsp, uint16_t word)
{
	lsp->configuration = word;
	lsp->running = !((word >> 12) & 1);
}

uint8_t lsp_host_read(lsp_t *lsp, uint32_t offset)
{
	switch (offset & 0xf)
	{
	case LSP_HOST_ADDRESS_LOW:  return lsp->host_read & 0xff;
	case LSP_HOST_ADDRESS_HIGH: return (lsp->host_read >> 8) & 0xff;
	case LSP_HOST_DATA_LOW:     return (lsp->host_read >> 16) & 0xff;
	default:                    return 0;
	}
}

void lsp_host_write(lsp_t *lsp, uint32_t offset, uint8_t data)
{
	switch (offset & 0xf)
	{
	case LSP_HOST_ADDRESS_LOW:
		lsp->host_address = (uint16_t)((lsp->host_address & 0xff00) | data);
		internal_write(lsp, lsp->host_address & LSP_ADDRESS_MASK, lsp->host_data);
		break;
	case LSP_HOST_ADDRESS_HIGH:
		lsp->host_address = (uint16_t)((lsp->host_address & 0x00ff) | (data << 8));
		break;
	case LSP_HOST_DATA_LOW:
		lsp->host_data = (lsp->host_data & 0xffff00) | data;
		break;
	case LSP_HOST_DATA_MID:
		lsp->host_data = (lsp->host_data & 0xff00ff) | ((uint32_t)data << 8);
		break;
	case LSP_HOST_DATA_HIGH:
		lsp->host_data = (lsp->host_data & 0x00ffff) | ((uint32_t)data << 16);
		break;
	case LSP_HOST_CONFIGURE:
		configure(lsp, lsp->host_data & 0xffff);
		break;
	case LSP_HOST_READ_LOW:
		lsp->host_address = (uint16_t)((lsp->host_address & 0xff00) | data);
		lsp->host_read = internal_read(lsp, lsp->host_address & LSP_ADDRESS_MASK);
		break;
	case LSP_HOST_READ_HIGH:
		lsp->host_address = (uint16_t)((lsp->host_address & 0x00ff) | (data << 8));
		break;
	}
}

void lsp_serial_write(lsp_t *lsp, int channel, int32_t sample)
{
	lsp->serial_in[channel & 1] = sample;
}

int32_t lsp_serial_read(const lsp_t *lsp, int channel)
{
	return lsp->serial_out[channel & 1];
}

#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

/* ------------------------------------------------------------------ plan */

#define LSP_ADDRESSES (LSP_ADDRESS_MASK + 1)
#define RING 16
#define UNKNOWN (-1)
#define NONE (-1)
#define FOLLOWER (-2)
#define RUNTIME 2
#define BLOCK_BUDGET 2048
#define HASH_SIZE 8192
#define MAX_RESTARTS 32

enum { LATCH_FALSE = 0, LATCH_TRUE = 1 };
enum { TEST_NONE, TEST_JUMP };
enum { KEEP_LATCH, CLEAR_LATCH, SET_LATCH, LATCH_CONDITION };
enum { HAND_MEMORY = 0x000, HAND_CONSTANT = 0x100, HAND_SPECIAL = 0x200 };

/* what is known about the machine on entry to a block, merged over its predecessors: the command
 * history (ring[k] the slot k + 1 back, its command with what it opened in bits 4:3), what the slot
 * that ran last handed the multiplier, whether it was a low half, the current run's first offset
 * field and the write address latch */
typedef struct lsp_ctx
{
	int8_t ring[RING];
	int16_t hand;
	int8_t low;
	int8_t field;
	int32_t write_base;
	int8_t age[2];
	bool valid;
} lsp_ctx_t;

/* one block per (pc, slot, follow) the program can reach: follow is the target of the jump special
 * that ran just before, when this slot is its follower and the jump can be taken; FOLLOWER when it is
 * a follower that cannot jump but whose being one matters, NONE otherwise.  Slot UNKNOWN once a pc is
 * reachable at too many slots to unroll. */
typedef struct lsp_block
{
	uint16_t pc;
	int16_t slot;
	int16_t follow;
	int16_t next[2];
	lsp_ctx_t in;
	struct sljit_label *label;
} lsp_block_t;

/* where a slot sends execution: target[0], or target[1] when the jump condition in R0 holds; the follow
 * each successor enters with, the skip target it carries, and what it leaves in the condition latch */
typedef struct lsp_route
{
	int16_t target[2];
	int16_t follow[2];
	int16_t skip;
	uint8_t test;
	uint8_t store;
} lsp_route_t;

typedef struct lsp_patch
{
	struct sljit_jump *jump;
	int target;
} lsp_patch_t;

typedef struct lsp_stub
{
	struct sljit_jump *enter;
	struct sljit_label *back;
	sljit_s32 reg;
	sljit_s32 tmp;
} lsp_stub_t;

typedef struct lsp_compile
{
	lsp_insn_t insn[LSP_ADDRESSES];
	uint8_t mods[LSP_ADDRESSES];
	lsp_block_t blocks[BLOCK_BUDGET + 2];
	int16_t order[BLOCK_BUDGET + 2];
	int16_t stack[BLOCK_BUDGET + 2];
	uint32_t hash_key[HASH_SIZE];
	int16_t hash_value[HASH_SIZE];
	uint8_t unknown[LSP_ADDRESSES];
	uint8_t slots_seen[LSP_ADDRESSES][LSP_PROGRAM_SIZE / 8];
	lsp_patch_t patches[4 * (BLOCK_BUDGET + 2)];
	lsp_stub_t stubs[3 * (BLOCK_BUDGET + 2)];
	int count;
	int patch_count;
	int stub_count;
} lsp_compile_t;

/* the accumulators a word writes itself, as a mask; the others the pipeline carries on */
static uint8_t modifies(const lsp_insn_t *s, bool patched)
{
	if (!s->present)
		return 0;
	if (is_special(s))
		return (is_second_operand(s) || insn_replace(s) || s->coefficient || patched) ? 1 << (s->opcode & 1) : 0;
	if (s->opcode == LSP_OP_MUL)
		return 1 << ((s->coefficient >> 4) & 1);
	if (s->opcode >= LSP_OP_SPECIAL_A)
		return 1 << (s->opcode & 1);
	return 1 << (s->opcode == LSP_OP_MAC_B || s->opcode == LSP_OP_SET_B);
}

static bool is_skip(const lsp_insn_t *s) { return is_special(s) && insn_slot(s) == LSP_SLOT_SKIP; }

static int jump_condition(const lsp_insn_t *s)
{
	switch (insn_slot(s))
	{
	case LSP_SLOT_JUMP:          return LATCH_TRUE;
	case LSP_SLOT_JUMP_POSITIVE: return s->store ? RUNTIME : LATCH_TRUE;
	default:                     return s->store ? RUNTIME : LATCH_FALSE;
	}
}

static sljit_s32 jump_test(const lsp_insn_t *s)
{
	return insn_slot(s) == LSP_SLOT_JUMP_NEGATIVE ? SLJIT_SIG_LESS : SLJIT_SIG_GREATER_EQUAL;
}

/* where execution goes on after the word at pc when it runs as no one's follower and carries slot
 * 0x12's skip, or NONE */
static int skip_target(const lsp_compile_t *c, int pc)
{
	const int n = pc - LSP_PROGRAM_BASE, half = LSP_PROGRAM_SIZE / 2;
	int at;
	if (n < 0)
		return NONE;
	if (n + 3 < LSP_PROGRAM_SIZE && is_skip(&c->insn[pc + 3]))
		at = n + 3;
	else if (n < 3 && is_skip(&c->insn[pc]))
		at = n;
	else
		return NONE;
	return at + 3 <= half ? LSP_PROGRAM_BASE + half : 0;
}

/* the follow a slot at pc enters with after a jump special with this target left the latch so */
static int follow_code(const lsp_compile_t *c, int pc, int target, int latch)
{
	if (is_jump(&c->insn[pc]) || latch == LATCH_TRUE)
		return target;
	return skip_target(c, pc) != NONE ? FOLLOWER : NONE;
}

static void route(const lsp_compile_t *c, int pc, int follow, lsp_route_t *rt)
{
	const lsp_insn_t *s = &c->insn[pc];
	const bool jump = is_jump(s);
	const int target = s->coefficient << 1;
	const int condition = jump ? jump_condition(s) : follow >= 0 ? LATCH_TRUE : LATCH_FALSE;

	rt->target[0] = (int16_t)((pc + 1) & LSP_ADDRESS_MASK);
	rt->target[1] = NONE;
	rt->follow[0] = rt->follow[1] = NONE;
	rt->skip = (int16_t)(follow == NONE ? skip_target(c, pc) : NONE);
	rt->test = TEST_NONE;

	if (follow != NONE)
	{
		rt->store = (!jump && condition == LATCH_FALSE) ? KEEP_LATCH : CLEAR_LATCH;
		if (condition == LATCH_TRUE)
			rt->target[0] = (int16_t)follow;
		else if (condition == RUNTIME)
		{
			rt->target[1] = (int16_t)follow;
			rt->test = TEST_JUMP;
		}
		if (jump)
			for (int k = 0; k < 2; k++)
				if (rt->target[k] != NONE)
					rt->follow[k] = (int16_t)follow_code(c, rt->target[k], target, LATCH_FALSE);
		return;
	}

	if (rt->skip != NONE)
		rt->target[0] = rt->skip;
	if (!jump)
	{
		rt->store = KEEP_LATCH;
		return;
	}
	rt->store = condition == RUNTIME ? LATCH_CONDITION : condition == LATCH_TRUE ? SET_LATCH : CLEAR_LATCH;
	if (condition != RUNTIME)
		rt->follow[0] = (int16_t)follow_code(c, rt->target[0], target, condition);
	else if (is_jump(&c->insn[rt->target[0]]))
		rt->follow[0] = (int16_t)target;
	else
	{
		rt->target[1] = rt->target[0];
		rt->follow[1] = (int16_t)target;
		rt->follow[0] = (int16_t)follow_code(c, rt->target[0], target, LATCH_FALSE);
		rt->test = TEST_JUMP;
	}
}

static uint32_t block_key(int pc, int slot, int follow)
{
	return (uint32_t)(pc | ((slot + 1) << 9) | ((follow + 3) << 18)) + 1;
}

static int find_block(lsp_compile_t *c, int pc, int slot, int follow, bool *added)
{
	const uint32_t key = block_key(pc, slot, follow);
	uint32_t h = (key * 2654435761u) >> 19;
	for (;;)
	{
		h &= HASH_SIZE - 1;
		if (c->hash_key[h] == key)
		{
			*added = false;
			return c->hash_value[h];
		}
		if (!c->hash_key[h])
			break;
		h++;
	}
	if (c->count > BLOCK_BUDGET)
		return -1;
	c->hash_key[h] = key;
	c->hash_value[h] = (int16_t)c->count;
	lsp_block_t *b = &c->blocks[c->count++];
	b->pc = (uint16_t)pc;
	b->slot = (int16_t)slot;
	b->follow = (int16_t)follow;
	b->next[0] = b->next[1] = NONE;
	b->label = NULL;
	*added = true;
	return c->count - 1;
}

static bool explore(lsp_compile_t *c)
{
	int depth = 0;
	bool added;

	memset(c->hash_key, 0, sizeof(c->hash_key));
	c->count = 0;
	c->stack[depth++] = (int16_t)find_block(c, LSP_PROGRAM_BASE, 0, NONE, &added);

	while (depth)
	{
		const int index = c->stack[--depth];
		const int pc = c->blocks[index].pc, slot = c->blocks[index].slot;
		lsp_route_t rt;

		if (slot == LSP_PROGRAM_SIZE - 1)
			continue;

		route(c, pc, c->blocks[index].follow, &rt);
		for (int k = 0; k < 2; k++)
		{
			const int target = rt.target[k];
			int nslot, next;
			if (target == NONE)
				continue;
			nslot = (slot < 0 || c->unknown[target]) ? UNKNOWN : slot + 1;
			next = find_block(c, target, nslot, rt.follow[k], &added);
			if (next < 0)
				return false;
			c->blocks[index].next[k] = (int16_t)next;
			if (added)
				c->stack[depth++] = (int16_t)next;
		}
	}
	return true;
}

static void plan_blocks(lsp_compile_t *c)
{
	memset(c->unknown, 0, sizeof(c->unknown));
	for (int restarts = 0; !explore(c); restarts++)
	{
		if (restarts >= MAX_RESTARTS)
		{
			memset(c->unknown, 1, sizeof(c->unknown));
			continue;
		}
		memset(c->slots_seen, 0, sizeof(c->slots_seen));
		for (int n = 0; n < c->count; n++)
			if (c->blocks[n].slot >= 0)
				c->slots_seen[c->blocks[n].pc][c->blocks[n].slot >> 3] |= (uint8_t)(1 << (c->blocks[n].slot & 7));
		int worst = 0, worst_count = -1;
		for (int pc = 0; pc < LSP_ADDRESSES; pc++)
		{
			int count = 0;
			for (int k = 0; k < LSP_PROGRAM_SIZE / 8; k++)
				for (uint8_t bits = c->slots_seen[pc][k]; bits; bits &= bits - 1)
					count++;
			if (count > worst_count)
			{
				worst = pc;
				worst_count = count;
			}
		}
		c->unknown[worst] = 1;
	}
}

/* this slot's entry in the command history: its command, and what it opens unless one of the five
 * slots before it opened something */
static int new_entry(const lsp_ctx_t *in, int command)
{
	const int kind = (command >> 1) & 3;
	bool unknown = false;
	if (!kind)
		return command;
	for (int k = 0; k < 5; k++)
	{
		if (in->ring[k] == UNKNOWN)
			unknown = true;
		else if (in->ring[k] >> 3)
			return command;
	}
	return unknown ? UNKNOWN : command | kind << 3;
}

/* the base the six slots after an opener `back` slots ago spelled, or UNKNOWN */
static int base_value(const lsp_ctx_t *in, int kind, int back)
{
	int base = 0;
	if (kind == 2)
		return in->ring[back - 2] == UNKNOWN ? UNKNOWN : (in->ring[back - 2] & 7) == 2;
	for (int n = 0; n < 6; n++)
		if (in->ring[back - 2 - n] == UNKNOWN)
			return UNKNOWN;
	for (int n = 0; n < 5; n++)
		base += (in->ring[back - 2 - n] & 7) << (3 * n);
	if (in->ring[back - 7] & 1)
		base += 0x8000;
	return base;
}

/* what a MAC or a high half multiplies, as a hand-on code, or UNKNOWN */
static int mac_operand(const lsp_ctx_t *in, const lsp_insn_t *s)
{
	const int own = is_immediate(s->offset) ? HAND_CONSTANT | s->offset : s->offset;
	int run;
	if (in->low == 0)
		return own;
	if (in->field == UNKNOWN)
		return UNKNOWN;
	run = is_immediate(in->field) ? HAND_CONSTANT | in->field : s->offset;
	if (in->low == 1)
		return run;
	return run == own ? own : UNKNOWN;
}

static void ctx_after(const lsp_compile_t *c, const lsp_block_t *blk, bool skip, lsp_ctx_t *out)
{
	const lsp_ctx_t *in = &blk->in;
	const lsp_insn_t *s = &c->insn[blk->pc];
	const int writing = in->ring[7];

	out->ring[0] = (int8_t)new_entry(in, s->command);
	for (int k = 1; k < RING; k++)
		out->ring[k] = in->ring[k - 1];

	for (int n = 0; n < 2; n++)
		out->age[n] = ((c->mods[blk->pc] >> n) & 1) ? 0 : (int8_t)(in->age[n] < 2 ? in->age[n] + 1 : 2);
	if (skip)
		out->age[0] = out->age[1] = 2;

	if (writing == UNKNOWN)
		out->write_base = UNKNOWN;
	else if ((writing >> 3) == 3)
		out->write_base = base_value(in, 3, 8);
	else
		out->write_base = in->write_base;

	out->hand = in->hand;
	out->low = 0;
	out->field = in->field;
	if (!s->present)
		out->hand = HAND_MEMORY;
	else if (is_low_half(s))
	{
		out->low = 1;
		if (in->low == 0)
			out->field = (int8_t)s->offset;
		else if (in->low == UNKNOWN && in->field != s->offset)
			out->field = UNKNOWN;
	}
	else if (is_special(s))
	{
		if (!is_second_operand(s))
			out->hand = HAND_SPECIAL;
	}
	else
		out->hand = (int16_t)mac_operand(in, s);
	out->valid = true;
}

static bool merge_cell(int8_t *dst, int8_t src)
{
	if (*dst == src || *dst == UNKNOWN)
		return false;
	*dst = UNKNOWN;
	return true;
}

static bool ctx_merge(lsp_ctx_t *dst, const lsp_ctx_t *src)
{
	bool changed = false;
	if (!dst->valid)
	{
		*dst = *src;
		return true;
	}
	for (int k = 0; k < RING; k++)
		changed |= merge_cell(&dst->ring[k], src->ring[k]);
	changed |= merge_cell(&dst->low, src->low);
	changed |= merge_cell(&dst->field, src->field);
	if (dst->hand != src->hand && dst->hand != UNKNOWN)
	{
		dst->hand = UNKNOWN;
		changed = true;
	}
	if (dst->write_base != src->write_base && dst->write_base != UNKNOWN)
	{
		dst->write_base = UNKNOWN;
		changed = true;
	}
	for (int n = 0; n < 2; n++)
		if (src->age[n] < dst->age[n])
		{
			dst->age[n] = src->age[n];
			changed = true;
		}
	return changed;
}

static void plan_contexts(lsp_compile_t *c)
{
	lsp_ctx_t entry;
	bool changed;

	memset(&entry, UNKNOWN, sizeof(entry));
	entry.hand = UNKNOWN;
	entry.write_base = UNKNOWN;
	entry.age[0] = entry.age[1] = 0;
	entry.valid = true;
	for (int n = 0; n < c->count; n++)
		c->blocks[n].in.valid = false;
	c->blocks[0].in = entry;

	do
	{
		changed = false;
		for (int n = 0; n < c->count; n++)
		{
			lsp_block_t *b = &c->blocks[n];
			lsp_route_t rt;
			lsp_ctx_t out;
			if (!b->in.valid)
				continue;
			route(c, b->pc, b->follow, &rt);
			ctx_after(c, b, rt.skip != NONE, &out);
			for (int k = 0; k < 2; k++)
				if (b->next[k] >= 0 && ctx_merge(&c->blocks[b->next[k]].in, &out))
					changed = true;
		}
	} while (changed);
}

static void plan_order(lsp_compile_t *c)
{
	int placed = 0;
	for (int n = 0; n < c->count; n++)
		c->blocks[n].label = NULL;
	for (int n = 0; n < c->count; n++)
	{
		int b = n;
		while (b >= 0 && !c->blocks[b].label)
		{
			c->blocks[b].label = (struct sljit_label *)1;
			c->order[placed++] = (int16_t)b;
			b = c->blocks[b].next[0] >= 0 ? c->blocks[b].next[0] : c->blocks[b].next[1];
		}
	}
}

/* ------------------------------------------------------------------ emit */

#define CELLW(field) ((sljit_sw)offsetof(lsp_t, field))
#define CELL(field) SLJIT_MEM1(SLJIT_S0), CELLW(field)

#define R_ERAM SLJIT_S1
#define R_IRAM SLJIT_S2

static const sljit_s32 ACC[2][3] = { { SLJIT_S3, SLJIT_S4, SLJIT_S5 }, { SLJIT_R4, SLJIT_R5, SLJIT_R6 } };

#define IRAM_STRIDE ((sljit_sw)(LSP_IRAM_SIZE * sizeof(int32_t)))
#define CMD_BASE ((sljit_sw)offsetof(lsp_t, eram_cmd))
#if (defined SLJIT_BIG_ENDIAN && SLJIT_BIG_ENDIAN)
#define COEFFICIENT_BYTE 3
#else
#define COEFFICIENT_BYTE 0
#endif

typedef struct lsp_regs
{
	sljit_s32 old[2];
	sljit_s32 new[2];
	sljit_s32 stored[2];
} lsp_regs_t;

typedef struct lsp_operand
{
	sljit_s32 r;
	sljit_sw w;
} lsp_operand_t;

typedef struct lsp_emitter
{
	jit_builder_t b;
	lsp_t *lsp;
	lsp_compile_t *c;
} lsp_emitter_t;

static lsp_regs_t block_regs(const lsp_block_t *blk)
{
	lsp_regs_t r;
	for (int n = 0; n < 2; n++)
	{
		if (blk->slot >= 0)
		{
			r.new[n] = r.stored[n] = ACC[n][blk->slot % 3];
			r.old[n] = ACC[n][(blk->slot + 2) % 3];
		}
		else
		{
			r.old[n] = r.new[n] = ACC[n][2];
			r.stored[n] = ACC[n][0];
		}
	}
	return r;
}

static void e_sext(lsp_emitter_t *e, sljit_s32 reg)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_S32, reg, 0, reg, 0);
}

static void e_mov(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV, dst, 0, src, srcw);
}

static void e_load(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 mem, sljit_sw memw)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_S32, dst, 0, mem, memw);
}

static void e_store(lsp_emitter_t *e, sljit_s32 mem, sljit_sw memw, sljit_s32 src)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV32, mem, memw, src, 0);
}

static void e_store_u8(lsp_emitter_t *e, sljit_sw cell, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_U8, SLJIT_MEM1(SLJIT_S0), cell, src, srcw);
}

static void e_store_u16(lsp_emitter_t *e, sljit_sw cell, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_U16, SLJIT_MEM1(SLJIT_S0), cell, src, srcw);
}

static void e_load_u8(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 mem, sljit_sw memw)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_U8, dst, 0, mem, memw);
}

static void e_load_u16(lsp_emitter_t *e, sljit_s32 dst, sljit_sw cell)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_U16, dst, 0, SLJIT_MEM1(SLJIT_S0), cell);
}

static void e_op2(lsp_emitter_t *e, sljit_s32 op, sljit_s32 dst, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op2(e->b.c, op, dst, 0, a, 0, src, srcw);
}

static struct sljit_jump *e_cmp(lsp_emitter_t *e, sljit_s32 type, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
{
	return sljit_emit_cmp(e->b.c, type, a, 0, src, srcw);
}

static struct sljit_jump *e_jump(lsp_emitter_t *e)
{
	return sljit_emit_jump(e->b.c, SLJIT_JUMP);
}

static void e_label(lsp_emitter_t *e, struct sljit_jump *jump)
{
	sljit_set_label(jump, sljit_emit_label(e->b.c));
}

/* dst = s32(a + b) */
static void e_add(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
{
	e_op2(e, SLJIT_ADD, dst, a, src, srcw);
	e_sext(e, dst);
}

/* reg = s32(reg << 8) >> 8 */
static void e_narrow(lsp_emitter_t *e, sljit_s32 reg)
{
	e_op2(e, SLJIT_SHL, reg, reg, SLJIT_IMM, 8);
	e_sext(e, reg);
	e_op2(e, SLJIT_ASHR, reg, reg, SLJIT_IMM, 8);
}

/* reg = clamp(reg, -2^23, 2^23 - 1), the out-of-range case out of line */
static void e_saturate(lsp_emitter_t *e, sljit_s32 reg, sljit_s32 tmp)
{
	lsp_stub_t *stub = &e->c->stubs[e->c->stub_count++];
	e_op2(e, SLJIT_ADD, tmp, reg, SLJIT_IMM, 0x800000);
	sljit_emit_op2(e->b.c, SLJIT_LSHR | SLJIT_SET_Z, tmp, 0, tmp, 0, SLJIT_IMM, 24);
	stub->enter = sljit_emit_jump(e->b.c, SLJIT_NOT_ZERO);
	stub->back = sljit_emit_label(e->b.c);
	stub->reg = reg;
	stub->tmp = tmp;
}

static void e_stubs(lsp_emitter_t *e)
{
	for (int n = 0; n < e->c->stub_count; n++)
	{
		const lsp_stub_t *stub = &e->c->stubs[n];
		e_label(e, stub->enter);
		e_op2(e, SLJIT_ASHR, stub->tmp, stub->reg, SLJIT_IMM, 31);
		e_op2(e, SLJIT_XOR, stub->reg, stub->tmp, SLJIT_IMM, 0x7fffff);
		sljit_set_label(e_jump(e), stub->back);
	}
}

/* dst = the value a store of the given kind writes, read from the register holding it */
static void e_source(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 tmp, sljit_s32 reg, int store)
{
	e_mov(e, dst, reg, 0);
	if (store == 3)
		e_narrow(e, dst);
	else
		e_saturate(e, dst, tmp);
}

static void e_value(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 tmp, const lsp_regs_t *r, int store)
{
	if (store)
		e_source(e, dst, tmp, r->stored[store == 2], store);
	else
		e_mov(e, dst, SLJIT_IMM, 0);
}

/* dst = s32((s64)src * coefficient >> shift) */
static void e_product(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 src, lsp_operand_t coefficient, int shift)
{
	e_op2(e, SLJIT_MUL, dst, src, coefficient.r, coefficient.w);
	e_op2(e, SLJIT_ASHR, dst, dst, SLJIT_IMM, shift);
	e_sext(e, dst);
}

static lsp_operand_t e_coefficient(lsp_emitter_t *e, int pc, sljit_s32 reg, bool as_unsigned)
{
	const lsp_insn_t *s = &e->c->insn[pc];
	lsp_operand_t operand;
	if (e->lsp->patched[pc - LSP_PROGRAM_BASE])
	{
		sljit_emit_op1(e->b.c, as_unsigned ? SLJIT_MOV_U8 : SLJIT_MOV_S8, reg, 0, SLJIT_MEM1(SLJIT_S0),
			CELLW(program) + (sljit_sw)(pc - LSP_PROGRAM_BASE) * 4 + COEFFICIENT_BYTE);
		operand.r = reg;
		operand.w = 0;
	}
	else
	{
		operand.r = SLJIT_IMM;
		operand.w = as_unsigned ? s->coefficient : (int8_t)s->coefficient;
	}
	return operand;
}

static void e_iram_store(lsp_emitter_t *e, int offset, sljit_s32 reg)
{
	const sljit_sw at = (sljit_sw)offset * 4;
	e_store(e, SLJIT_MEM1(R_IRAM), at - IRAM_STRIDE, reg);
	e_store(e, SLJIT_MEM1(R_IRAM), at, reg);
	e_store(e, SLJIT_MEM1(R_IRAM), at + IRAM_STRIDE, reg);
}

/* the accumulator pipeline advances one slot: in an unrolled block the registers rotate by
 * naming, elsewhere the values shift */
static void e_commit(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_regs_t *r, const bool m[2])
{
	for (int n = 0; n < 2; n++)
	{
		if (blk->in.age[n] >= 2)
			continue;
		if (blk->slot >= 0)
		{
			if (!m[n])
				e_mov(e, r->new[n], r->old[n], 0);
		}
		else
		{
			e_mov(e, ACC[n][0], ACC[n][1], 0);
			e_mov(e, ACC[n][1], ACC[n][2], 0);
		}
	}
}

/* slot 0x12's skip: the pipeline holds the value the carrier left in all three stages */
static void e_fill(lsp_emitter_t *e, const lsp_regs_t *r)
{
	for (int n = 0; n < 2; n++)
		for (int k = 0; k < 3; k++)
			if (ACC[n][k] != r->new[n])
				e_mov(e, ACC[n][k], r->new[n], 0);
}

/* ---- the operand handed on */

/* dst = the operand a hand-on code names */
static void e_operand_code(lsp_emitter_t *e, int code, sljit_s32 dst)
{
	switch (code & 0xf00)
	{
	case HAND_CONSTANT: e_mov(e, dst, SLJIT_IMM, IMMEDIATE[code & 0xff]); break;
	case HAND_SPECIAL:  e_load(e, dst, CELL(state.handed)); break;
	default:            e_load(e, dst, SLJIT_MEM1(R_IRAM), (sljit_sw)(code & 0xff) * 4); break;
	}
}

/* dst = 1 << {7, 12, 17, 22} for the offset field in idx, 1 to 4 */
static void e_bit_set(lsp_emitter_t *e, sljit_s32 dst, sljit_s32 idx, sljit_s32 tmp)
{
	e_op2(e, SLJIT_MUL, tmp, idx, SLJIT_IMM, 5);
	e_op2(e, SLJIT_ADD, tmp, tmp, SLJIT_IMM, 2);
	e_mov(e, dst, SLJIT_IMM, 1);
	e_op2(e, SLJIT_SHL, dst, dst, tmp, 0);
}

/* dst = what the slot that ran last handed a low half or the second-operand form */
static void e_handed(lsp_emitter_t *e, int hand, sljit_s32 dst)
{
	struct sljit_jump *special, *constant, *done[2];
	if (hand != UNKNOWN)
	{
		e_operand_code(e, hand, dst);
		return;
	}
	e_load_u16(e, SLJIT_R1, CELLW(state.hand));
	e_op2(e, SLJIT_LSHR, SLJIT_R3, SLJIT_R1, SLJIT_IMM, 8);
	e_op2(e, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 0xff);
	special = e_cmp(e, SLJIT_EQUAL, SLJIT_R3, SLJIT_IMM, HAND_SPECIAL >> 8);
	constant = e_cmp(e, SLJIT_EQUAL, SLJIT_R3, SLJIT_IMM, HAND_CONSTANT >> 8);
	e_load(e, dst, SLJIT_MEM2(R_IRAM, SLJIT_R1), 2);
	done[0] = e_jump(e);
	e_label(e, constant);
	e_bit_set(e, dst, SLJIT_R1, SLJIT_R3);
	done[1] = e_jump(e);
	e_label(e, special);
	e_load(e, dst, CELL(state.handed));
	e_label(e, done[0]);
	e_label(e, done[1]);
}

/* a MAC or high half whose bit-set control the block does not know: dst takes its operand, and the
 * hand-on cell what it took */
static void e_mac_operand(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_insn_t *s, sljit_s32 dst)
{
	const lsp_ctx_t *in = &blk->in;
	const int own = is_immediate(s->offset) ? HAND_CONSTANT | s->offset : s->offset;
	struct sljit_jump *plain = NULL, *done[2] = { NULL, NULL };

	if (in->low != 1)
	{
		e_load_u8(e, SLJIT_R1, CELL(state.after_low));
		plain = e_cmp(e, SLJIT_EQUAL, SLJIT_R1, SLJIT_IMM, 0);
	}
	if (in->field != UNKNOWN)
	{
		const int run = is_immediate(in->field) ? HAND_CONSTANT | in->field : s->offset;
		e_operand_code(e, run, dst);
		e_store_u16(e, CELLW(state.hand), SLJIT_IMM, run);
	}
	else
	{
		struct sljit_jump *memory;
		e_load_u8(e, SLJIT_R1, CELL(state.run));
		e_op2(e, SLJIT_SUB, SLJIT_R3, SLJIT_R1, SLJIT_IMM, 1);
		memory = e_cmp(e, SLJIT_GREATER_EQUAL, SLJIT_R3, SLJIT_IMM, 4);
		e_bit_set(e, dst, SLJIT_R1, SLJIT_R3);
		e_op2(e, SLJIT_OR, SLJIT_R1, SLJIT_R1, SLJIT_IMM, HAND_CONSTANT);
		e_store_u16(e, CELLW(state.hand), SLJIT_R1, 0);
		done[0] = e_jump(e);
		e_label(e, memory);
		e_operand_code(e, s->offset, dst);
		e_store_u16(e, CELLW(state.hand), SLJIT_IMM, s->offset);
	}
	if (plain)
	{
		done[1] = e_jump(e);
		e_label(e, plain);
		e_operand_code(e, own, dst);
		e_store_u16(e, CELLW(state.hand), SLJIT_IMM, own);
	}
	for (int k = 0; k < 2; k++)
		if (done[k])
			e_label(e, done[k]);
}

/* the hand-on cells the block knows on its way out, stored where the next block may not know them */
static void e_hand_cells(lsp_emitter_t *e, const lsp_ctx_t *in, const lsp_ctx_t *out)
{
	if (out->hand != UNKNOWN && (!in || in->hand != out->hand))
		e_store_u16(e, CELLW(state.hand), SLJIT_IMM, out->hand);
	if (out->low != UNKNOWN && (!in || in->low != out->low))
		e_store_u8(e, CELLW(state.after_low), SLJIT_IMM, out->low);
	if (out->field != UNKNOWN && (!in || in->field != out->field))
		e_store_u8(e, CELLW(state.run), SLJIT_IMM, out->field);
}

/* ---- the external RAM command history */

static bool ring_known(const lsp_ctx_t *ctx)
{
	for (int k = 0; k < RING; k++)
		if (ctx->ring[k] == UNKNOWN)
			return false;
	return true;
}

/* dst = the history entry of the slot `back` slots before this one (back >= 1); R0 is clobbered when
 * neither the entry nor the slot is known */
static void e_ring_entry(lsp_emitter_t *e, const lsp_block_t *blk, sljit_s32 dst, int back)
{
	const int value = blk->in.ring[back - 1];
	if (value != UNKNOWN)
	{
		e_mov(e, dst, SLJIT_IMM, value);
		return;
	}
	if (blk->slot >= 0)
	{
		e_load_u8(e, dst, SLJIT_MEM1(SLJIT_S0), CMD_BASE + ((blk->slot - back) & 15));
		return;
	}
	e_load_u16(e, SLJIT_R0, CELLW(state.slot));
	e_op2(e, SLJIT_SUB, SLJIT_R0, SLJIT_R0, SLJIT_IMM, back);
	e_op2(e, SLJIT_AND, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 15);
	e_op2(e, SLJIT_ADD, SLJIT_R0, SLJIT_R0, SLJIT_IMM, CMD_BASE);
	e_load_u8(e, dst, SLJIT_MEM2(SLJIT_S0, SLJIT_R0), 0);
}

/* the base the six slots after an opener `back` slots ago spelled: returns true with it in *base, or
 * false with it in R2 */
static bool e_base(lsp_emitter_t *e, const lsp_block_t *blk, int kind, int back, sljit_sw *base)
{
	const int value = base_value(&blk->in, kind, back);
	if (value != UNKNOWN)
	{
		*base = value;
		return true;
	}
	if (kind == 2)
	{
		e_ring_entry(e, blk, SLJIT_R2, back - 1);
		e_op2(e, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 7);
		sljit_emit_op2u(e->b.c, SLJIT_SUB | SLJIT_SET_Z, SLJIT_R2, 0, SLJIT_IMM, 2);
		sljit_emit_op_flags(e->b.c, SLJIT_MOV, SLJIT_R2, 0, SLJIT_EQUAL);
		return false;
	}
	e_mov(e, SLJIT_R2, SLJIT_IMM, 0);
	for (int n = 0; n < 5; n++)
	{
		e_ring_entry(e, blk, SLJIT_R1, back - 1 - n);
		e_op2(e, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 7);
		if (n)
			e_op2(e, SLJIT_SHL, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 3 * n);
		e_op2(e, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_R1, 0);
	}
	e_ring_entry(e, blk, SLJIT_R1, back - 6);
	e_op2(e, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 1);
	e_op2(e, SLJIT_SHL, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 15);
	e_op2(e, SLJIT_ADD, SLJIT_R2, SLJIT_R2, SLJIT_R1, 0);
	return false;
}

/* a read window: the read register takes the word at eram_pos + base [+ tap], and R0 holds it */
static void e_eram_read(lsp_emitter_t *e, const lsp_block_t *blk, int kind)
{
	sljit_sw base;
	const bool known = e_base(e, blk, kind, 12, &base);
	e_load_u16(e, SLJIT_R3, CELLW(state.eram_pos));
	if (!known)
		e_op2(e, SLJIT_ADD, SLJIT_R3, SLJIT_R3, SLJIT_R2, 0);
	else if (base)
		e_op2(e, SLJIT_ADD, SLJIT_R3, SLJIT_R3, SLJIT_IMM, base);
	if (kind == 2)
	{
		e_load_u16(e, SLJIT_R2, CELLW(state.tap));
		e_op2(e, SLJIT_ADD, SLJIT_R3, SLJIT_R3, SLJIT_R2, 0);
	}
	e_op2(e, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 0xffff);
	e_load(e, SLJIT_R0, SLJIT_MEM2(R_ERAM, SLJIT_R3), 2);
	e_op2(e, SLJIT_SHL, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 4);
	e_sext(e, SLJIT_R0);
	e_store(e, CELL(state.eram_read), SLJIT_R0);
}

static void e_write_window(lsp_emitter_t *e, const lsp_block_t *blk)
{
	sljit_sw base;
	if (e_base(e, blk, 3, 8, &base))
		e_store_u16(e, CELLW(state.eram_address), SLJIT_IMM, base);
	else
		e_store_u16(e, CELLW(state.eram_address), SLJIT_R2, 0);
}

/* the slot is clocked into the command history, and its transaction windows act; returns whether a
 * read was performed here for certain, leaving the word in R0 */
static bool e_clock(lsp_emitter_t *e, const lsp_block_t *blk, int command)
{
	const lsp_ctx_t *in = &blk->in;
	const int entry = new_entry(in, command);
	const int reading = in->ring[11], writing = in->ring[7];
	bool read = false;

	if (entry == UNKNOWN)
	{
		struct sljit_jump *locked;
		e_mov(e, SLJIT_R2, SLJIT_IMM, 0);
		for (int k = 0; k < 5; k++)
			if (in->ring[k] == UNKNOWN)
			{
				e_ring_entry(e, blk, SLJIT_R1, k + 1);
				e_op2(e, SLJIT_OR, SLJIT_R2, SLJIT_R2, SLJIT_R1, 0);
			}
		e_op2(e, SLJIT_AND, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 0x18);
		e_mov(e, SLJIT_R1, SLJIT_IMM, command);
		locked = e_cmp(e, SLJIT_NOT_EQUAL, SLJIT_R2, SLJIT_IMM, 0);
		e_mov(e, SLJIT_R1, SLJIT_IMM, command | ((command >> 1) & 3) << 3);
		e_label(e, locked);
	}
	if (blk->slot < 0 || !ring_known(in))
	{
		const sljit_s32 src = entry == UNKNOWN ? SLJIT_R1 : SLJIT_IMM;
		const sljit_sw srcw = entry == UNKNOWN ? 0 : entry;
		if (blk->slot >= 0)
			e_store_u8(e, CMD_BASE + (blk->slot & 15), src, srcw);
		else
		{
			e_load_u16(e, SLJIT_R0, CELLW(state.slot));
			e_op2(e, SLJIT_AND, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 15);
			e_op2(e, SLJIT_ADD, SLJIT_R0, SLJIT_R0, SLJIT_IMM, CMD_BASE);
			sljit_emit_op1(e->b.c, SLJIT_MOV_U8, SLJIT_MEM2(SLJIT_S0, SLJIT_R0), 0, src, srcw);
		}
	}

	if (writing != UNKNOWN)
	{
		if ((writing >> 3) == 3)
			e_write_window(e, blk);
	}
	else
	{
		struct sljit_jump *none;
		e_ring_entry(e, blk, SLJIT_R1, 8);
		e_op2(e, SLJIT_LSHR, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 3);
		none = e_cmp(e, SLJIT_NOT_EQUAL, SLJIT_R1, SLJIT_IMM, 3);
		e_write_window(e, blk);
		e_label(e, none);
	}
	if (reading != UNKNOWN)
	{
		if ((reading >> 3) == 1 || (reading >> 3) == 2)
		{
			e_eram_read(e, blk, reading >> 3);
			read = true;
		}
	}
	else
	{
		struct sljit_jump *tap, *none, *done;
		e_ring_entry(e, blk, SLJIT_R1, 12);
		e_op2(e, SLJIT_LSHR, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 3);
		tap = e_cmp(e, SLJIT_EQUAL, SLJIT_R1, SLJIT_IMM, 2);
		none = e_cmp(e, SLJIT_NOT_EQUAL, SLJIT_R1, SLJIT_IMM, 1);
		e_eram_read(e, blk, 1);
		done = e_jump(e);
		e_label(e, tap);
		e_eram_read(e, blk, 2);
		e_label(e, none);
		e_label(e, done);
	}

	return read;
}

/* the whole history as it stands after this block, written where the slot counter indexes it */
static void e_materialize_ring(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_ctx_t *out)
{
	uint8_t mem[RING];
	sljit_sw words[2] = { 0, 0 };
	for (int i = 0; i < RING; i++)
		mem[i] = (uint8_t)out->ring[(blk->slot - i) & 15];
	for (int i = 0; i < RING; i++)
	{
#if (defined SLJIT_BIG_ENDIAN && SLJIT_BIG_ENDIAN)
		words[i / 8] |= (sljit_sw)mem[i] << (8 * (7 - (i & 7)));
#else
		words[i / 8] |= (sljit_sw)mem[i] << (8 * (i & 7));
#endif
	}
	sljit_emit_op1(e->b.c, SLJIT_MOV, SLJIT_MEM1(SLJIT_S0), CMD_BASE, SLJIT_IMM, words[0]);
	sljit_emit_op1(e->b.c, SLJIT_MOV, SLJIT_MEM1(SLJIT_S0), CMD_BASE + 8, SLJIT_IMM, words[1]);
}

/* reg keeps the bits its block-float word holds: the smallest exponent whose 14-bit mantissa takes it */
static void e_block_float(lsp_emitter_t *e, sljit_s32 reg, sljit_s32 t, sljit_s32 mask)
{
	e_op2(e, SLJIT_ASHR, t, reg, SLJIT_IMM, 63);
	e_op2(e, SLJIT_XOR, t, t, reg, 0);
	struct sljit_jump *exact = e_cmp(e, SLJIT_LESS, t, SLJIT_IMM, 0x2000);
	e_mov(e, mask, SLJIT_IMM, -4);
	struct sljit_jump *first = e_cmp(e, SLJIT_LESS, t, SLJIT_IMM, 0x8000);
	e_mov(e, mask, SLJIT_IMM, -16);
	struct sljit_jump *second = e_cmp(e, SLJIT_LESS, t, SLJIT_IMM, 0x20000);
	e_mov(e, mask, SLJIT_IMM, -64);
	e_label(e, first);
	e_label(e, second);
	e_op2(e, SLJIT_AND, reg, reg, mask, 0);
	e_label(e, exact);
}

/* a stored slot 0x10 writes the latch it has just loaded, R0, through the write address latch, and
 * leaves the word in the read register */
static void e_eram_write(lsp_emitter_t *e, int32_t write_base)
{
	e_load_u16(e, SLJIT_R3, CELLW(state.eram_pos));
	if (write_base >= 0)
	{
		if (write_base)
			e_op2(e, SLJIT_ADD, SLJIT_R3, SLJIT_R3, SLJIT_IMM, write_base);
	}
	else
	{
		e_load_u16(e, SLJIT_R2, CELLW(state.eram_address));
		e_op2(e, SLJIT_ADD, SLJIT_R3, SLJIT_R3, SLJIT_R2, 0);
	}
	e_op2(e, SLJIT_AND, SLJIT_R3, SLJIT_R3, SLJIT_IMM, 0xffff);
	e_op2(e, SLJIT_ASHR, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 4);
	if (e->lsp->eram_block_float)
		e_block_float(e, SLJIT_R0, SLJIT_R1, SLJIT_R2);
	e_store(e, SLJIT_MEM2(R_ERAM, SLJIT_R3), 2, SLJIT_R0);
	e_op2(e, SLJIT_SHL, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 4);
	e_sext(e, SLJIT_R0);
	e_store(e, CELL(state.eram_read), SLJIT_R0);
}

/* ---- the instructions */

/* the MAC families, ABS, and a special opcode whose offset leaves the slot file */
static void e_mac(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_insn_t *s, const lsp_regs_t *r, const bool m[2])
{
	const bool special = s->opcode >= LSP_OP_SPECIAL_A;
	const bool abs = s->opcode == LSP_OP_ABS;
	const int n = special ? (s->opcode & 1) : (s->opcode == LSP_OP_MAC_B || s->opcode == LSP_OP_SET_B);
	const bool set = special ? insn_replace(s) : (s->opcode & 1) != 0;
	const int code = mac_operand(&blk->in, s);
	const bool constant = code != UNKNOWN && (code & HAND_CONSTANT);
	lsp_operand_t coefficient;

	if (s->store)
	{
		e_source(e, SLJIT_R0, SLJIT_R1, r->stored[s->store == 2], s->store);
		e_iram_store(e, s->offset, SLJIT_R0);
	}
	if (code == UNKNOWN)
		e_mac_operand(e, blk, s, SLJIT_R0);
	else if (!constant && !(s->store && code == s->offset))
		e_operand_code(e, code, SLJIT_R0);

	e_commit(e, blk, r, m);

	coefficient = e_coefficient(e, blk->pc, SLJIT_R1, false);
	if (coefficient.r == SLJIT_IMM && coefficient.w == 0)
	{
		if (!set)
		{
			if (r->new[n] != r->old[n])
				e_mov(e, r->new[n], r->old[n], 0);
		}
		else
			e_mov(e, r->new[n], SLJIT_IMM, 0);
		return;
	}
	if (constant && coefficient.r == SLJIT_IMM)
	{
		int32_t w = (int32_t)(((int64_t)IMMEDIATE[code & 0xff] * coefficient.w) >> s->shift);
		if (abs && (w & (1 << 24)))
			w = (int32_t)(0u - (uint32_t)w);
		if (set)
			e_mov(e, r->new[n], SLJIT_IMM, w);
		else
			e_add(e, r->new[n], r->old[n], SLJIT_IMM, w);
		return;
	}
	if (constant)
		e_operand_code(e, code, SLJIT_R0);

	e_product(e, SLJIT_R1, SLJIT_R0, coefficient, s->shift);
	if (abs)
	{
		struct sljit_jump *positive;
		e_op2(e, SLJIT_AND, SLJIT_R2, SLJIT_R1, SLJIT_IMM, 1 << 24);
		positive = e_cmp(e, SLJIT_EQUAL, SLJIT_R2, SLJIT_IMM, 0);
		e_op2(e, SLJIT_SUB, SLJIT_R1, SLJIT_IMM, SLJIT_R1, 0);
		e_sext(e, SLJIT_R1);
		e_label(e, positive);
	}
	if (set)
		e_mov(e, r->new[n], SLJIT_R1, 0);
	else
		e_add(e, r->new[n], r->old[n], SLJIT_R1, 0);
}

static void e_mul(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_insn_t *s, const lsp_regs_t *r, const bool m[2])
{
	const lsp_ctx_t *in = &blk->in;
	const int code = s->coefficient;
	const int n = (code >> 4) & 1;
	const bool low = code & 0x40;
	const int operand = low ? in->hand : mac_operand(in, s);
	const bool forwarded = !low && s->store && operand == s->offset;

	if (low)
	{
		e_handed(e, operand, SLJIT_R0);
		if (in->low == UNKNOWN)
		{
			struct sljit_jump *running, *done;
			e_load_u8(e, SLJIT_R1, CELL(state.after_low));
			running = e_cmp(e, SLJIT_NOT_EQUAL, SLJIT_R1, SLJIT_IMM, 0);
			e_store_u8(e, CELLW(state.run), SLJIT_IMM, s->offset);
			if (in->field != UNKNOWN)
			{
				done = e_jump(e);
				e_label(e, running);
				e_store_u8(e, CELLW(state.run), SLJIT_IMM, in->field);
				e_label(e, done);
			}
			else
				e_label(e, running);
		}
	}
	if (s->store)
	{
		e_source(e, SLJIT_R2, SLJIT_R3, r->stored[s->store == 2], s->store);
		e_iram_store(e, s->offset, SLJIT_R2);
		if (forwarded)
			e_mov(e, SLJIT_R0, SLJIT_R2, 0);
	}
	if (!low && operand == UNKNOWN)
		e_mac_operand(e, blk, s, SLJIT_R0);
	else if (!low && !forwarded)
		e_operand_code(e, operand, SLJIT_R0);

	e_commit(e, blk, r, m);

	if (!(code & 3))
		e_op2(e, SLJIT_MUL, SLJIT_R2, SLJIT_R0, SLJIT_IMM, low ? code : (int8_t)code);
	else
	{
		e_load(e, SLJIT_R1, SLJIT_MEM1(SLJIT_S0), (code & 2) ? CELLW(state.multiplier[1]) : CELLW(state.multiplier[0]));
		if (low)
		{
			e_op2(e, SLJIT_LSHR, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 8);
			e_op2(e, SLJIT_AND, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 0xff);
		}
		else
			e_op2(e, SLJIT_ASHR, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 16);
		e_op2(e, SLJIT_MUL, SLJIT_R2, SLJIT_R0, SLJIT_R1, 0);
	}
	e_op2(e, SLJIT_ASHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, s->shift + (low ? 8 : 0));
	e_sext(e, SLJIT_R2);

	if (code & 4)
	{
		e_op2(e, SLJIT_SUB, SLJIT_R2, SLJIT_IMM, SLJIT_R2, 0);
		e_sext(e, SLJIT_R2);
	}

	if (code & 8)
		e_mov(e, r->new[n], SLJIT_R2, 0);
	else
		e_add(e, r->new[n], r->old[n], SLJIT_R2, 0);
}

/* R2 = the second-operand form's product: the operand handed on times the unsigned coefficient */
static void e_second_operand(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_insn_t *s)
{
	const int hand = blk->in.hand;
	lsp_operand_t coefficient;

	if (hand != UNKNOWN && (hand & HAND_CONSTANT) && !e->lsp->patched[blk->pc - LSP_PROGRAM_BASE])
	{
		e_mov(e, SLJIT_R2, SLJIT_IMM, (int32_t)(((int64_t)IMMEDIATE[hand & 0xff] * s->coefficient) >> (8 + s->shift)));
		return;
	}
	e_handed(e, hand, SLJIT_R2);
	coefficient = e_coefficient(e, blk->pc, SLJIT_R1, true);
	e_op2(e, SLJIT_MUL, SLJIT_R2, SLJIT_R2, coefficient.r, coefficient.w);
	e_op2(e, SLJIT_ASHR, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 8 + s->shift);
	e_sext(e, SLJIT_R2);
}

static void e_tap_slot(lsp_emitter_t *e, const lsp_regs_t *r)
{
	e_op2(e, SLJIT_ASHR, SLJIT_R2, r->stored[0], SLJIT_IMM, 10);
	e_store_u16(e, CELLW(state.tap), SLJIT_R2, 0);
	e_op2(e, SLJIT_AND, SLJIT_R2, r->stored[0], SLJIT_IMM, 0x3ff);
	e_op2(e, SLJIT_SHL, SLJIT_R2, SLJIT_R2, SLJIT_IMM, 13);
	e_store(e, CELL(state.multiplier[0]), SLJIT_R2);
}

/* the audio slots' half of the sample, by the slot counter: true when the block knows the slot */
static void e_audio_in(lsp_emitter_t *e, const lsp_block_t *blk)
{
	struct sljit_jump *first, *done;
	if (blk->slot >= LSP_PROGRAM_SIZE / 2)
	{
		e_load(e, SLJIT_R0, CELL(serial_in[0]));
		e_store(e, CELL(state.audio_in), SLJIT_R0);
		return;
	}
	if (blk->slot >= 0)
	{
		e_load(e, SLJIT_R0, CELL(state.audio_in));
		return;
	}
	e_load_u16(e, SLJIT_R1, CELLW(state.slot));
	first = e_cmp(e, SLJIT_LESS, SLJIT_R1, SLJIT_IMM, LSP_PROGRAM_SIZE / 2);
	e_load(e, SLJIT_R0, CELL(serial_in[0]));
	e_store(e, CELL(state.audio_in), SLJIT_R0);
	done = e_jump(e);
	e_label(e, first);
	e_load(e, SLJIT_R0, CELL(state.audio_in));
	e_label(e, done);
}

/* a slot-file special; R0 is left holding the value it handled, which a jump's condition reads */
static void e_special(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_insn_t *s, const lsp_regs_t *r,
	const bool m[2], int32_t write_base, bool read)
{
	const int slot = insn_slot(s);
	const int n = s->opcode & 1;
	struct sljit_jump *skip;

	if (is_second_operand(s))
	{
		e_second_operand(e, blk, s);
		e_commit(e, blk, r, m);
		if (insn_replace(s))
			e_mov(e, r->new[n], SLJIT_R2, 0);
		else
			e_add(e, r->new[n], r->old[n], SLJIT_R2, 0);
		return;
	}

	switch (slot)
	{
	case LSP_SLOT_ERAM_READ:
	case LSP_SLOT_ERAM_READ + 1:
	case LSP_SLOT_ERAM_READ + 2:
	case LSP_SLOT_ERAM_READ + 3:
		if (!read)
			e_load(e, SLJIT_R0, CELL(state.eram_read));
		e_iram_store(e, 0x60 + slot, SLJIT_R0);
		break;

	case LSP_SLOT_AUDIO_IN:
	case LSP_SLOT_AUDIO_IN + 1:
		e_audio_in(e, blk);
		e_iram_store(e, 0x60 + slot, SLJIT_R0);
		break;

	default:
		e_value(e, SLJIT_R0, SLJIT_R1, r, s->store);
		switch (slot)
		{
		case LSP_SLOT_ERAM_WRITE:
			e_store(e, CELL(state.eram_latch), SLJIT_R0);
			break;
		case LSP_SLOT_TAP:
			if (s->store == 3)
				e_tap_slot(e, r);
			break;
		case LSP_SLOT_MULTIPLIER:
		case LSP_SLOT_MULTIPLIER + 1:
			e_store(e, SLJIT_MEM1(SLJIT_S0),
				(slot == LSP_SLOT_MULTIPLIER) ? CELLW(state.multiplier[0]) : CELLW(state.multiplier[1]), SLJIT_R0);
			break;
		case LSP_SLOT_STORE_76:
			e_iram_store(e, 0x76, SLJIT_R0);
			break;
		case LSP_SLOT_AUDIO_OUT:
			e_store(e, CELL(audio_out), SLJIT_R0);
			e_iram_store(e, 0x78, SLJIT_R0);
			if (blk->slot >= 0)
			{
				if (blk->slot < LSP_PROGRAM_SIZE / 2)
					e_store(e, CELL(serial_out[1]), SLJIT_R0);
			}
			else
			{
				e_load_u16(e, SLJIT_R1, CELLW(state.slot));
				skip = e_cmp(e, SLJIT_GREATER_EQUAL, SLJIT_R1, SLJIT_IMM, LSP_PROGRAM_SIZE / 2);
				e_store(e, CELL(serial_out[1]), SLJIT_R0);
				e_label(e, skip);
			}
			break;
		}
		break;
	}

	e_store(e, CELL(state.handed), SLJIT_R0);

	if (m[n])
	{
		lsp_operand_t coefficient = e_coefficient(e, blk->pc, SLJIT_R1, false);
		if (coefficient.r == SLJIT_IMM && coefficient.w == 0)
		{
			e_commit(e, blk, r, m);
			e_mov(e, r->new[n], SLJIT_IMM, 0);
		}
		else
		{
			e_product(e, SLJIT_R1, SLJIT_R0, coefficient, s->shift);
			e_commit(e, blk, r, m);
			if (insn_replace(s))
				e_mov(e, r->new[n], SLJIT_R1, 0);
			else
				e_add(e, r->new[n], r->old[n], SLJIT_R1, 0);
		}
	}
	else
		e_commit(e, blk, r, m);

	if (is_write_latch(s))
		e_eram_write(e, write_base);
}

/* ---- blocks */

/* the accumulator registers of an unrolled block at slot n, put into the order the shifting
 * form and the epilogue expect */
static void e_canonical(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_ctx_t *out)
{
	for (int n = 0; n < 2; n++)
	{
		const sljit_s32 *a = ACC[n];
		if (out->age[n] >= 2)
			continue;
		switch (blk->slot % 3)
		{
		case 0:
			e_mov(e, SLJIT_R1, a[1], 0);
			e_mov(e, a[1], a[2], 0);
			e_mov(e, a[2], a[0], 0);
			e_mov(e, a[0], SLJIT_R1, 0);
			break;
		case 1:
			e_mov(e, SLJIT_R1, a[2], 0);
			e_mov(e, a[2], a[1], 0);
			e_mov(e, a[1], a[0], 0);
			e_mov(e, a[0], SLJIT_R1, 0);
			break;
		}
	}
}

static void add_patch(lsp_compile_t *c, struct sljit_jump *jump, int target)
{
	c->patches[c->patch_count].jump = jump;
	c->patches[c->patch_count++].target = target;
}

/* whether the next block reads from memory a cell this block knows and has not written there */
static bool needs_cells(const lsp_ctx_t *out, const lsp_block_t *next)
{
	const lsp_ctx_t *in = &next->in;
	if (next->slot < 0)
		return true;
	if ((in->hand == UNKNOWN && out->hand != UNKNOWN) || (in->low == UNKNOWN && out->low != UNKNOWN)
		|| (in->field == UNKNOWN && out->field != UNKNOWN))
		return true;
	for (int k = 0; k < RING; k++)
		if (in->ring[k] == UNKNOWN && out->ring[k] != UNKNOWN)
			return true;
	return false;
}

/* one way out of a block, with what the next block expects of the registers and the slot counter */
static void e_edge(lsp_emitter_t *e, const lsp_block_t *blk, const lsp_ctx_t *out, int target, int following)
{
	lsp_compile_t *c = e->c;
	if (blk->slot >= 0 && c->blocks[target].slot < 0)
	{
		e_store_u16(e, CELLW(state.slot), SLJIT_IMM, blk->slot + 1);
		e_canonical(e, blk, out);
	}
	if (target != following)
		add_patch(c, e_jump(e), target);
}

static void e_block(lsp_emitter_t *e, int index, int following)
{
	lsp_compile_t *c = e->c;
	lsp_block_t *blk = &c->blocks[index];
	const lsp_insn_t *s = &c->insn[blk->pc];
	const lsp_regs_t r = block_regs(blk);
	const bool known = blk->slot >= 0;
	const bool m[2] = { c->mods[blk->pc] & 1, (c->mods[blk->pc] >> 1) & 1 };
	sljit_s32 condition = 0;
	lsp_route_t rt;
	lsp_ctx_t out;
	bool read, cells = false;

	blk->label = sljit_emit_label(e->b.c);
	route(c, blk->pc, blk->follow, &rt);
	ctx_after(c, blk, rt.skip != NONE, &out);

	read = e_clock(e, blk, s->command);
	if (is_special(s))
		e_special(e, blk, s, &r, m, out.write_base, read);
	else if (is_mul(s))
		e_mul(e, blk, s, &r, m);
	else if (s->present)
		e_mac(e, blk, s, &r, m);
	else
		e_commit(e, blk, &r, m);

	if (rt.skip != NONE)
		e_fill(e, &r);

	if (rt.test == TEST_JUMP)
		condition = jump_test(s);

	switch (rt.store)
	{
	case SET_LATCH:
	case CLEAR_LATCH:
		e_store_u8(e, CELLW(state.jump), SLJIT_IMM, rt.store == SET_LATCH);
		break;
	case LATCH_CONDITION:
		sljit_emit_op2u(e->b.c, SLJIT_SUB | SLJIT_SET_SIG_LESS, SLJIT_R0, 0, SLJIT_IMM, 0);
		sljit_emit_op_flags(e->b.c, SLJIT_MOV, SLJIT_R1, 0, jump_test(s));
		e_store_u8(e, CELLW(state.jump), SLJIT_R1, 0);
		break;
	}

	if (!known)
		e_hand_cells(e, &blk->in, &out);
	else
	{
		for (int k = 0; k < 2; k++)
			if (blk->next[k] >= 0)
				cells |= needs_cells(&out, &c->blocks[blk->next[k]]);
		if (cells || blk->slot == LSP_PROGRAM_SIZE - 1)
		{
			if (ring_known(&out))
				e_materialize_ring(e, blk, &out);
			e_hand_cells(e, NULL, &out);
		}
	}

	if (known && blk->slot == LSP_PROGRAM_SIZE - 1)
	{
		add_patch(c, e_jump(e), -1);
		return;
	}

	if (!known)
	{
		e_load_u16(e, SLJIT_R1, CELLW(state.slot));
		e_op2(e, SLJIT_ADD, SLJIT_R1, SLJIT_R1, SLJIT_IMM, 1);
		e_store_u16(e, CELLW(state.slot), SLJIT_R1, 0);
		add_patch(c, e_cmp(e, SLJIT_EQUAL, SLJIT_R1, SLJIT_IMM, LSP_PROGRAM_SIZE), -1);
	}

	if (blk->next[1] >= 0)
	{
		if (!known || c->blocks[blk->next[1]].slot >= 0)
			add_patch(c, e_cmp(e, condition, SLJIT_R0, SLJIT_IMM, 0), blk->next[1]);
		else
		{
			struct sljit_jump *taken = e_cmp(e, condition, SLJIT_R0, SLJIT_IMM, 0);
			e_edge(e, blk, &out, blk->next[0], -1);
			e_label(e, taken);
			e_edge(e, blk, &out, blk->next[1], following);
			return;
		}
	}
	e_edge(e, blk, &out, blk->next[0], following);
}

static void e_prologue(lsp_emitter_t *e)
{
	sljit_emit_op1(e->b.c, SLJIT_MOV_P, R_ERAM, 0, CELL(eram));
	e_load_u8(e, SLJIT_R0, CELL(state.buffer_pos));
	e_op2(e, SLJIT_SHL, SLJIT_R0, SLJIT_R0, SLJIT_IMM, 2);
	e_op2(e, SLJIT_ADD, R_IRAM, SLJIT_S0, SLJIT_R0, 0);
	e_op2(e, SLJIT_ADD, R_IRAM, R_IRAM, SLJIT_IMM, CELLW(iram));
	for (int n = 0; n < 2; n++)
		for (int k = 0; k < 3; k++)
			e_load(e, ACC[n][2 - k], SLJIT_MEM1(SLJIT_S0), CELLW(state.hist[n][k]));
}

static void e_epilogue(lsp_emitter_t *e)
{
	struct sljit_label *done = sljit_emit_label(e->b.c);
	for (int n = 0; n < e->c->patch_count; n++)
		if (e->c->patches[n].target < 0)
			sljit_set_label(e->c->patches[n].jump, done);
	for (int n = 0; n < 2; n++)
	{
		e_store(e, CELL(state.acc[n]), ACC[n][2]);
		for (int k = 0; k < 3; k++)
			e_store(e, SLJIT_MEM1(SLJIT_S0), CELLW(state.hist[n][k]), ACC[n][2 - k]);
	}
}

static bool compile_program(lsp_t *lsp)
{
	lsp_emitter_t e;
	jit_code_t *code = &lsp->code[lsp->live ^ 1];
	lsp_compile_t *c = malloc(sizeof(*c));

	if (!c)
		return false;
	e.lsp = lsp;
	e.c = c;
	c->patch_count = c->stub_count = 0;

	for (int pc = 0; pc < LSP_ADDRESSES; pc++)
	{
		const bool program = pc >= LSP_PROGRAM_BASE;
		c->insn[pc] = decode(program ? lsp->program[pc - LSP_PROGRAM_BASE] : 0);
		c->mods[pc] = modifies(&c->insn[pc], program && lsp->patched[pc - LSP_PROGRAM_BASE]);
	}
	plan_blocks(c);
	plan_contexts(c);
	plan_order(c);

	jit_code_free(lsp->jit, code);
	if (!jit_begin(&e.b, lsp->jit, 7, 6))
	{
		free(c);
		return false;
	}

	e_prologue(&e);
	for (int n = 0; n < c->count; n++)
		e_block(&e, c->order[n], n + 1 < c->count ? c->order[n + 1] : -1);
	e_stubs(&e);
	e_epilogue(&e);
	for (int n = 0; n < c->patch_count; n++)
		if (c->patches[n].target >= 0)
			sljit_set_label(c->patches[n].jump, c->blocks[c->patches[n].target].label);

	lsp->blocks = (uint32_t)c->count;
	lsp->dynamic_blocks = 0;
	for (int n = 0; n < c->count; n++)
		lsp->dynamic_blocks += c->blocks[n].slot < 0;
	free(c);

	if (!jit_end(&e.b, lsp->jit, code))
		return false;
	memcpy(lsp->cell, lsp->patched, sizeof(lsp->cell));
	lsp->compiles++;
	lsp->live ^= 1;
	lsp->sample = (lsp_sample_fn)code->entry;
	return true;
}

#else

static bool compile_program(lsp_t *lsp)
{
	lsp->sample = NULL;
	return false;
}

#endif

void lsp_run_sample(lsp_t *lsp)
{
	if (!lsp->running)
		return;
	if (lsp->dirty)
	{
		lsp->dirty = false;
		compile_program(lsp);
	}
	lsp->state.audio_in = lsp->serial_in[1];
	if (lsp->sample)
		lsp->sample(lsp);
	lsp->serial_out[0] = lsp->audio_out;
	lsp->state.buffer_pos = (lsp->state.buffer_pos - 1) & 0x7f;
	lsp->state.eram_pos--;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	lsp_t *lsp = user;
	memset(lsp->iram_below, 0, sizeof(lsp->iram_below));
	memset(lsp->iram_above, 0, sizeof(lsp->iram_above));
	memcpy(lsp->iram_mirror, lsp->iram, sizeof(lsp->iram_mirror));
	lsp->dirty = true;
	return true;
}

void lsp_state(lsp_t *lsp, state_registry_t *reg)
{
	state_array(reg, 1, lsp->program);
	state_array(reg, 2, lsp->iram);

	lsp_state_t *s = &lsp->state;
	state_array(reg, 4, s->acc);
	state_block(reg, 5, &s->hist[0][0], 2 * 3);
	state_var(reg, 6, s->eram_read);
	state_array(reg, 7, s->multiplier);
	state_var(reg, 8, s->eram_latch);
	state_var(reg, 10, s->tap);
	state_var(reg, 11, s->eram_pos);
	state_var(reg, 12, s->slot);
	state_var(reg, 15, s->buffer_pos);

	state_var(reg, 16, lsp->configuration);
	state_bool(reg, 17, lsp->running);
	state_array(reg, 18, lsp->patched);
	state_array(reg, 19, lsp->serial_in);
	state_array(reg, 20, lsp->serial_out);
	state_var(reg, 21, lsp->audio_out);
	state_var(reg, 22, lsp->host_data);
	state_var(reg, 23, lsp->host_read);
	state_var(reg, 24, lsp->host_address);
	state_block(reg, 25, lsp->eram, LSP_ERAM_SIZE);
	state_var(reg, 26, s->handed);
	state_var(reg, 27, s->audio_in);
	state_var(reg, 28, s->eram_address);
	state_var(reg, 29, s->jump);
	state_array(reg, 30, lsp->eram_cmd);
	state_var(reg, 31, s->hand);
	state_var(reg, 32, s->after_low);
	state_var(reg, 33, s->run);
	state_after_load(reg, state_restored, lsp);
}
