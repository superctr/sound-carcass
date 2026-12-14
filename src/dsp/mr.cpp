#include <memory>
#include <algorithm>
#include <type_traits>
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include "dsp/mr.h"
#include "core/state.h"

constexpr auto bit(auto x, int n) { return (x >> n) & 1; }

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Mr> && std::is_trivially_copyable_v<Mr>, "the chip is plain data");
using namespace scemu::core;


enum { Q = 23 };
static const int64_t ONE = (int64_t)1 << Q;
static const int64_t WIDE_ONE = (int64_t)1 << (2 * Q);
static const int SHIFTS[4] = { 0, 1, 2, 6 };

static_assert(offsetof(Mr, ring) == 0, "the code addresses the cells from the chip's own address");

static int32_t sext(uint32_t value, int bits)
{
	return (int32_t)(value << (32 - bits)) >> (32 - bits);
}

static int32_t coefficient(uint32_t word)
{
	return (uint32_t)sext(word & 0xfff, 12) << 12 << SHIFTS[(word >> 12) & 3];
}

static int32_t special_coefficient(uint32_t word)
{
	return (uint32_t)sext((word >> 8) & 15, 4) << 20 << SHIFTS[(word >> 12) & 3];
}

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* ------------------------------------------------------------------ decoding */

/* the parts of a row its code is made from: everything but the operands the code reads from memory */
static bool same_code(const Mr::Row *a, const Mr::Row *b)
{
	return a->kind == b->kind && a->path == b->path && a->arg == b->arg && a->start == b->start
		&& a->stores == b->stores && a->gates == b->gates && a->flag == b->flag
		&& (a->cell < 5 ? a->cell : 5) == (b->cell < 5 ? b->cell : 5)
		&& (a->kind != MR_OP_JUMP || a->target == b->target);
}

static void decode(Mr *mr, int pc)
{
	const uint32_t word = mr->program[pc];
	const int ctl = (word >> 22) & 31;
	const int cell = (word >> 14) & 255;
	const uint32_t op = word & 0x3fff;
	const Mr::Row before = mr->rows[pc];
	Mr::Row r = { MR_OP_INVALID, (uint8_t)(ctl >> 4), (uint8_t)cell, 0, false, false, false, false, coefficient(word), 0 };

	if (ctl == 0x0f)
	{
		const int arg = cell & 0x7f;
		r.path = cell >> 7;
		r.arg = arg;
		if (arg == 0x40)
		{
			r.kind = MR_OP_CONTINUE;
			r.coefficient = (word & 0x7ff) << 1 << SHIFTS[(word >> 12) & 3];
		}
		else if (op && arg < 8)
		{
			r.kind = MR_OP_JUMP;
			r.target = op & (MR_ROWS - 1);
		}
		else if (arg >= 0x30 && arg <= 0x37)
		{
			r.kind = MR_OP_INPUT;
			r.arg = arg & 7;
		}
		else if (op)
			r.kind = MR_OP_INVALID;
		else if (arg == 0x10 || arg == 0x11)
		{
			r.kind = MR_OP_SEND;
			r.arg = arg & 1;
		}
		else if (arg >= 0x28 && arg <= 0x2b)
		{
			r.kind = MR_OP_K_LOAD;
			r.arg = arg - 0x28;
		}
		else if (arg == 0x0a)
			r.kind = MR_OP_ADDRESS;
		else if (arg >= 0x20 && arg <= 0x23)
		{
			r.kind = MR_OP_HOST;
			r.arg = arg - 0x20;
		}
		else
			r.kind = MR_OP_TRANSFER;
	}
	else if (ctl == 0x1f)
	{
		const int k = (op >> 4) & 3;
		const int nibble = op & 15;
		r.path = bit(op, 7);
		r.arg = k;
		if (!bit(op, 6))
		{
			if (nibble == 0xc || nibble == 0xe)
				r.kind = MR_OP_NOP;
			else if (nibble <= 0xb && !(op & 0xf00))
			{
				r.kind = MR_OP_K_FORM;
				r.start = bit(nibble, 0);
				r.stores = bit(nibble, 1);
				r.flag = bit(nibble, 3);
				r.coefficient = (bit(nibble, 2) ? -1 : 1) * (1 << SHIFTS[(op >> 12) & 3]);
			}
		}
		else
		{
			r.coefficient = special_coefficient(op);
			if (k == 3 && nibble <= 1 && !cell)
			{
				r.kind = MR_OP_INTERPOLATED;
				r.start = bit(nibble, 0);
			}
			else if (k == 0 && (nibble == 6 || nibble == 7))
			{
				r.kind = MR_OP_WRAP;
				r.start = bit(nibble, 0);
			}
			else if (k == 0 && (nibble == 8 || nibble == 9))
			{
				r.kind = MR_OP_POSITIVE;
				r.start = bit(nibble, 0);
			}
			else if (k == 0 && (nibble == 0xb || nibble == 0xd || nibble == 0xf))
			{
				r.kind = MR_OP_COMPARE;
				r.gates = nibble != 0xb;
				r.flag = nibble == 0xf;
			}
			else if (k == 0 && nibble == 1)
				r.kind = MR_OP_SIGN;
			else if (k == 0 && nibble == 3)
				r.kind = MR_OP_TRIANGLE;
			else if (k == 1 && (nibble == 1 || nibble == 3))
			{
				r.kind = MR_OP_RETURN;
				r.arg = nibble >> 1;
			}
			else if (k == 2 && (nibble == 0 || nibble == 2) && !cell)
				r.kind = MR_OP_NOP;
		}
	}
	else
	{
		const int kind = ctl & 15;
		r.start = bit(kind, 0);
		if (kind <= 3)
		{
			r.kind = MR_OP_ACC;
			r.stores = bit(kind, 1);
		}
		else if (kind <= 7)
		{
			const uint32_t previous = mr->program[(pc - 1) & (MR_ROWS - 1)];
			r.kind = MR_OP_EXT;
			r.stores = bit(kind, 1);
			r.target = ((previous >> 27) & 3) << 13 | ((word >> 27) & 31) << 8 | cell;
		}
		else if (kind <= 9)
		{
			r.kind = MR_OP_ABS;
			r.gates = kind == 8;
		}
		else if (kind <= 0xb)
		{
			r.kind = MR_OP_STORE_ABS;
			r.gates = ctl == 0x0a;
		}
		else if (kind <= 0xd)
			r.kind = MR_OP_CROSS;
	}

	mr->rows[pc] = r;
	Mr::Operand *o = &mr->operand_of[pc];
	o->coefficient = r.coefficient;
	o->cell = r.cell;
	if (r.target < MR_ERAM_WORDS)
		o->target = (int64_t)(offsetof(Mr, eram) / 4) + r.target;
	else
		o->target = (int64_t)(offsetof(Mr, eram) / 4) + r.target - MR_ERAM_WORDS;
	if (!same_code(&before, &r))
		mr->dirty = true;
}

static void decode_all(Mr *mr)
{
	for (int pc = 0; pc < MR_ROWS; pc++)
		decode(mr, pc);
	mr->dirty = true;
}

/* ------------------------------------------------------------------ host */

bool Mr::init(JitAlloc *alloc)
{
	memset(this, 0, sizeof(*this));
	jit = alloc;
	blank_row = MR_BLANK_NONE;
	decode_all(this);
	reset();
	return true;
}

void Mr::drop_code()
{
	if (jit)
		jit->free(&code);
	sample = nullptr;
}

void Mr::reset()
{
	data = 0;
	last_command = 0;
	control = {};
	ring = {};
	eram = {};
	k = {};
	address = 0;
	acc[0] = acc[1] = 0;
	memset(history, 0, sizeof(history));
	history_pos = 0;
	operand = 0;
	ring_pos = 0;
	eram_pos = 0;
	second_pos = 0;
	memset(second, 0, sizeof(second));
	result = {};
	input = {};
	output = {};
	blank_row = MR_BLANK_NONE;
	blank_path = 0;
	blank_negative = 0;
	memset(blank, 0, sizeof(blank));
}

uint32_t Mr::data_read() const
{
	return data;
}

void Mr::data_write(uint32_t value, uint32_t mask)
{
	data = (data & ~mask) | (value & mask);
}

void Mr::command_write(uint16_t value)
{
	const uint16_t cmd = value & 0xfe00;
	const int addr = value & (MR_ROWS - 1);
	const int next = (addr + 1) & (MR_ROWS - 1);
	last_command = value;

	switch (cmd)
	{
	case MR_CMD_WRITE:
		program[addr] = data;
		break;

	case MR_CMD_READ:
		data = program[addr];
		return;

	case MR_CMD_COEFFICIENT:
		program[addr] = (program[addr] & ~0x3fffu) | (data & 0x3fff);
		break;

	case MR_CMD_EXTENDED:
		program[addr] = (program[addr] & ~0x3fffu) | ((data >> 11) & 0x3fff);
		program[next] = (program[next] & ~0x7ffu) | (data & 0x7ff);
		decode(this, (addr + 2) & (MR_ROWS - 1));
		break;

	default:
		return;
	}

	decode(this, addr);
	decode(this, next);
}

uint16_t Mr::result_read(int offset) const
{
	return clamp64(result[offset & (MR_RESULTS - 1)], -WIDE_ONE, WIDE_ONE - ONE) >> Q >> 8;
}

uint8_t Mr::status_read() const
{
	return 0;
}

void Mr::control_write(int offset, uint8_t value)
{
	control[offset & (MR_CONTROLS - 1)] = value;
}

/* one byte lane of the window */
static uint8_t read_byte(Mr *mr, uint32_t offset)
{
	if (offset < 4)
		return mr->data >> (24 - 8 * offset);
	if (offset >= 8 && offset < 0x10)
		return mr->result_read((int)(offset - 8) >> 1) >> ((offset & 1) ? 0 : 8);
	if (offset == 0x1e)
		return mr->status_read();
	return 0;
}

uint32_t Mr::read(uint32_t offset, int size)
{
	uint32_t v = 0;
	offset &= 0x3f;
	for (int i = 0; i < size; i++)
		v = (v << 8) | read_byte(this, (offset + (uint32_t)i) & 0x3f);
	return v;
}

/* A write reaches each handler it covers once, with the lanes it covers, as the map's 32-bit data handler
 * (+0-3), 16-bit command handler (+4-5) and byte handlers (+6, +7, +1a) take it. */
void Mr::write(uint32_t offset, uint32_t value, int size)
{
	offset &= 0x3f;
	uint32_t data_lanes = 0, data_value = 0;
	uint16_t command = 0;
	bool commands = false;
	for (int i = 0; i < size; i++)
	{
		const uint32_t at = (offset + (uint32_t)i) & 0x3f;
		const uint8_t byte = value >> (8 * (size - 1 - i));
		if (at < 4)
		{
			data_lanes |= 0xffu << (24 - 8 * at);
			data_value |= (uint32_t)byte << (24 - 8 * at);
		}
		else if (at < 6)
		{
			command |= byte << (at == 4 ? 8 : 0);
			commands = true;
		}
	}
	if (data_lanes)
		data_write(data_value, data_lanes);
	if (commands)
		command_write(command);
	for (int i = 0; i < size; i++)
	{
		const uint32_t at = (offset + (uint32_t)i) & 0x3f;
		if (at == 6 || at == 7 || at == 0x1a)
			control_write(at, value >> (8 * (size - 1 - i)));
	}
}

void Mr::set_input(int lane, int32_t word)
{
	input[lane & (MR_LANES - 1)] = clamp64(word, -ONE, ONE - 1);
}

int32_t Mr::output_word(int lane) const
{
	return clamp64(output[lane & (MR_LANES - 1)], -WIDE_ONE, WIDE_ONE - ONE) >> Q;
}

/* ------------------------------------------------------------------ the translator */

#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

#define T0 SLJIT_R0
#define T1 SLJIT_R1
#define T2 SLJIT_R2
#define T3 SLJIT_R6
#define RP SLJIT_R4
#define EP SLJIT_R5
#define DEV SLJIT_S0

static const sljit_s32 HREG[2][3] = { { SLJIT_S1, SLJIT_S2, SLJIT_S3 }, { SLJIT_S4, SLJIT_S5, SLJIT_R3 } };

#define AT(field) SLJIT_MEM1(DEV), (sljit_sw)offsetof(Mr, field)
#define AT_OFFSET(field, bytes) SLJIT_MEM1(DEV), (sljit_sw)(offsetof(Mr, field) + (size_t)(bytes))
#define OPERAND(t, field) AT_OFFSET(operand_of, (size_t)(t) * sizeof(Mr::Operand) + offsetof(Mr::Operand, field))

enum { P_ZERO, P_ONE, P_DYN };

namespace
{
typedef struct edge
{
	sljit_jump *jump;
	int row;
} edge_t;
}

namespace
{
typedef struct compile
{
	sljit_compiler *c;
	Mr *mr;
	bool arming[MR_ROWS];
	bool holds[MR_ROWS];
	bool blankable[MR_ROWS];
	bool join[MR_ROWS];
	bool dyn_join[MR_ROWS];
	sljit_label *label[MR_ROWS];
	edge_t edges[2 * MR_ROWS];
	int edge_count;
	sljit_jump *exits[3][2 * MR_ROWS];
	int exit_count[3];
	sljit_jump *slots[MR_ROWS];
	int slot_row[MR_ROWS];
	int slot_count;
} compile_t;
}

static bool sets_operand(int kind)
{
	switch (kind)
	{
	case MR_OP_ACC: case MR_OP_EXT: case MR_OP_ABS: case MR_OP_STORE_ABS: case MR_OP_CROSS: case MR_OP_INPUT:
	case MR_OP_RETURN: case MR_OP_TRIANGLE: case MR_OP_K_FORM: case MR_OP_WRAP: case MR_OP_POSITIVE:
	case MR_OP_COMPARE: case MR_OP_SIGN:
		return true;
	default:
		return false;
	}
}

static bool blank_matters(int kind)
{
	return sets_operand(kind) || kind == MR_OP_CONTINUE || kind == MR_OP_INTERPOLATED;
}

static void op1(compile_t *x, sljit_s32 op, sljit_s32 dst, sljit_sw dstw, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(x->c, op, dst, dstw, src, srcw);
}

static void op2(compile_t *x, sljit_s32 op, sljit_s32 dst, sljit_sw dstw, sljit_s32 a, sljit_sw aw, sljit_s32 b, sljit_sw bw)
{
	sljit_emit_op2(x->c, op, dst, dstw, a, aw, b, bw);
}

static void mov(compile_t *x, sljit_s32 dst, sljit_s32 src)
{
	if (dst != src)
		op1(x, SLJIT_MOV, dst, 0, src, 0);
}

/* reg = clamp(reg, lo, hi) */
static void clamp(compile_t *x, sljit_s32 reg, sljit_sw lo, sljit_sw hi)
{
	sljit_emit_select(x->c, SLJIT_COMPARE_SELECT | SLJIT_SIG_GREATER, reg, SLJIT_IMM, lo, reg);
	sljit_emit_select(x->c, SLJIT_COMPARE_SELECT | SLJIT_SIG_LESS, reg, SLJIT_IMM, hi, reg);
}

/* dst = the saturated value in Q23 */
static void narrow(compile_t *x, sljit_s32 dst, sljit_s32 src)
{
	op2(x, SLJIT_ASHR, dst, 0, src, 0, SLJIT_IMM, Q);
	clamp(x, dst, -ONE, ONE - 1);
}

static void absolute(compile_t *x, sljit_s32 reg, sljit_s32 tmp)
{
	op2(x, SLJIT_ASHR, tmp, 0, reg, 0, SLJIT_IMM, 63);
	op2(x, SLJIT_XOR, reg, 0, reg, 0, tmp, 0);
	op2(x, SLJIT_SUB, reg, 0, reg, 0, tmp, 0);
}

static void read_cell(compile_t *x, int t, sljit_s32 dst)
{
	const int cell = x->mr->rows[t].cell;
	static const sljit_sw constants[5] = { 0, 1 << 4, 1 << 10, 1 << 16, 1 << 22 };
	if (cell <= 4)
	{
		op1(x, SLJIT_MOV, dst, 0, SLJIT_IMM, constants[cell]);
		return;
	}
	op2(x, SLJIT_ADD, dst, 0, RP, 0, OPERAND(t, cell));
	op1(x, SLJIT_MOV, dst, 0, SLJIT_MEM2(DEV, dst), 3);
}

static void write_cell(compile_t *x, int t, sljit_s32 src)
{
	if (x->mr->rows[t].cell <= 4)
		return;
	op2(x, SLJIT_ADD, T2, 0, RP, 0, OPERAND(t, cell));
	op1(x, SLJIT_MOV, SLJIT_MEM2(DEV, T2), 3, src, 0);
	op2(x, SLJIT_XOR, T2, 0, T2, 0, SLJIT_IMM, MR_CELLS);
	op1(x, SLJIT_MOV, SLJIT_MEM2(DEV, T2), 3, src, 0);
}

/* dst = the external memory word's index from the chip's address, in 32-bit words: the operand holds the
 * address less the memory's size when it lies past the memory, so one correction serves both */
static void eram_index(compile_t *x, int t, sljit_s32 dst, sljit_s32 tmp)
{
	const sljit_sw base = offsetof(Mr, eram) / 4;
	op2(x, SLJIT_SUB, dst, 0, OPERAND(t, target), EP, 0);
	op2(x, SLJIT_ADD, tmp, 0, dst, 0, SLJIT_IMM, MR_ERAM_WORDS);
	sljit_emit_op2u(x->c, SLJIT_SUB | SLJIT_SET_SIG_LESS, dst, 0, SLJIT_IMM, base);
	sljit_emit_select(x->c, SLJIT_SIG_LESS, dst, tmp, 0, dst);
}

/* dst = the block-float word the external memory keeps of a Q23 value in src: the finest of four grids, two
 * bits apart, on which the value's mantissa fits fourteen bits */
static void eram_word(compile_t *x, sljit_s32 dst, sljit_s32 src, sljit_s32 tmp)
{
	static const int bounds[3] = { 21, 19, 17 };
	static const int grids[3] = { 8, 6, 4 };
	op2(x, SLJIT_ASHR, tmp, 0, src, 0, SLJIT_IMM, 63);
	op2(x, SLJIT_XOR, tmp, 0, tmp, 0, src, 0);
	op1(x, SLJIT_MOV, dst, 0, SLJIT_IMM, -((sljit_sw)1 << 10));
	for (int i = 0; i < 3; i++)
	{
		sljit_emit_op2u(x->c, SLJIT_SUB | SLJIT_SET_SIG_LESS, tmp, 0, SLJIT_IMM, (sljit_sw)1 << bounds[i]);
		sljit_emit_select(x->c, SLJIT_SIG_LESS, dst, SLJIT_IMM, -((sljit_sw)1 << grids[i]), dst);
	}
	op2(x, SLJIT_AND, dst, 0, dst, 0, src, 0);
}

/* the row's result into the history: dst the new value of its path's accumulator, or -1 where it is unchanged */
static void finish(compile_t *x, int path, int rot, sljit_s32 dst)
{
	const int newest = (rot + 2) % 3;
	mov(x, HREG[path ^ 1][rot], HREG[path ^ 1][newest]);
	mov(x, HREG[path][rot], dst < 0 ? HREG[path][newest] : dst);
}

static void store_operand(compile_t *x, bool keep, sljit_s32 src, sljit_sw srcw)
{
	if (keep)
		op1(x, SLJIT_MOV, AT(operand), src, srcw);
}

/* new = (start ? 0 : acc) + value, value in reg */
static void accumulate(compile_t *x, bool start, int path, int rot, sljit_s32 reg)
{
	if (!start)
		op2(x, SLJIT_ADD, reg, 0, reg, 0, HREG[path][(rot + 2) % 3], 0);
}

/* the row's operation; `keep` whether the operand register must be written for a later row */
static void emit_op(compile_t *x, int t, int rot, bool blank, bool keep)
{
	const Mr::Row *r = &x->mr->rows[t];
	const int p = r->path;
	const sljit_s32 aged = HREG[p][rot];
	const sljit_s32 acc = HREG[p][(rot + 2) % 3];

	switch (r->kind)
	{
	case MR_OP_ACC:
	case MR_OP_EXT:
		if (r->stores)
		{
			narrow(x, T0, aged);
			if (r->kind == MR_OP_ACC)
				write_cell(x, t, T0);
			else
			{
				eram_index(x, t, T2, T1);
				eram_word(x, T3, T0, T1);
				op1(x, SLJIT_MOV32, SLJIT_MEM2(DEV, T2), 2, T3, 0);
			}
		}
		else if (!blank)
		{
			if (r->kind == MR_OP_ACC)
				read_cell(x, t, T0);
			else
			{
				eram_index(x, t, T2, T1);
				op1(x, SLJIT_MOV_S32, T0, 0, SLJIT_MEM2(DEV, T2), 2);
			}
		}
		if (blank)
		{
			store_operand(x, keep, SLJIT_IMM, 0);
			if (r->start)
				op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, r->start ? T0 : -1);
			return;
		}
		store_operand(x, keep, T0, 0);
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_ABS:
		if (blank)
		{
			store_operand(x, keep, SLJIT_IMM, 0);
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, r->start ? T0 : -1);
			return;
		}
		read_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		absolute(x, T0, T1);
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_STORE_ABS:
	case MR_OP_CROSS:
		narrow(x, T0, r->kind == MR_OP_CROSS ? HREG[p ^ 1][rot] : aged);
		write_cell(x, t, T0);
		if (blank)
		{
			store_operand(x, keep, SLJIT_IMM, 0);
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, r->start ? T0 : -1);
			return;
		}
		if (r->kind == MR_OP_STORE_ABS)
			absolute(x, T0, T1);
		store_operand(x, keep, T0, 0);
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_CONTINUE:
		if (blank)
		{
			finish(x, p, rot, -1);
			return;
		}
		op1(x, SLJIT_MOV, T0, 0, AT(operand));
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		op2(x, SLJIT_ADD, T0, 0, T0, 0, acc, 0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_K_LOAD:
		narrow(x, T0, aged);
		op1(x, SLJIT_MOV, AT_OFFSET(k, (size_t)r->arg * 8), T0, 0);
		finish(x, p, rot, -1);
		return;

	case MR_OP_ADDRESS:
		op1(x, SLJIT_MOV, AT(address), aged, 0);
		finish(x, p, rot, -1);
		return;

	case MR_OP_HOST:
		op1(x, SLJIT_MOV, AT_OFFSET(result, (size_t)r->arg * 8), aged, 0);
		finish(x, p, rot, -1);
		return;

	case MR_OP_TRANSFER:
		if (r->arg >= 0x18 && r->arg <= 0x1f)
			op1(x, SLJIT_MOV, AT_OFFSET(output, (size_t)(r->arg - 0x18) * 8), aged, 0);
		finish(x, p, rot, -1);
		return;

	case MR_OP_INPUT:
		if (blank)
		{
			store_operand(x, keep, SLJIT_IMM, 0);
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, T0);
			return;
		}
		op1(x, SLJIT_MOV, T0, 0, AT_OFFSET(input, (size_t)r->arg * 8));
		store_operand(x, keep, T0, 0);
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		finish(x, p, rot, T0);
		return;

	case MR_OP_SEND:
		narrow(x, T0, aged);
		op1(x, SLJIT_MOV_U8, T1, 0, AT(second_pos));
		op2(x, SLJIT_ADD, T1, 0, T1, 0, SLJIT_IMM, (sljit_sw)(offsetof(Mr, second) / 8) + 2 * r->arg);
		op1(x, SLJIT_MOV, SLJIT_MEM2(DEV, T1), 3, T0, 0);
		finish(x, p, rot, -1);
		return;

	case MR_OP_RETURN:
		op1(x, SLJIT_MOV_U8, T1, 0, AT(second_pos));
		op2(x, SLJIT_XOR, T1, 0, T1, 0, SLJIT_IMM, 1);
		op2(x, SLJIT_ADD, T1, 0, T1, 0, SLJIT_IMM, (sljit_sw)(offsetof(Mr, second) / 8) + 2 * r->arg);
		op1(x, SLJIT_MOV, T0, 0, SLJIT_MEM2(DEV, T1), 3);
		store_operand(x, keep, T0, 0);
		if (blank)
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
		else
			op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		finish(x, p, rot, T0);
		return;

	case MR_OP_TRIANGLE:
		read_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		if (blank)
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
		else
		{
			absolute(x, T0, T1);
			op2(x, SLJIT_SUB, T0, 0, SLJIT_IMM, ONE, T0, 0);
			op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		}
		finish(x, p, rot, T0);
		return;

	case MR_OP_K_FORM:
		if (r->stores)
		{
			narrow(x, T0, aged);
			write_cell(x, t, T0);
		}
		else
			read_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		if (blank)
			op1(x, SLJIT_MOV, T1, 0, SLJIT_IMM, r->flag ? ONE : 0);
		else
		{
			op1(x, SLJIT_MOV, T1, 0, AT_OFFSET(k, (size_t)r->arg * 8));
			if (r->flag)
				op2(x, SLJIT_SUB, T1, 0, SLJIT_IMM, ONE, T1, 0);
		}
		op2(x, SLJIT_MUL, T1, 0, T1, 0, OPERAND(t, coefficient));
		op2(x, SLJIT_MUL, T0, 0, T0, 0, T1, 0);
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_INTERPOLATED:
	{
		if (blank)
		{
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, r->start ? T0 : -1);
			return;
		}
		const sljit_sw base = offsetof(Mr, eram) / 4;
		const int fraction_bits = 2 * Q - 11;
		op1(x, SLJIT_MOV, T0, 0, AT(address));
		op2(x, SLJIT_ASHR, T0, 0, T0, 0, SLJIT_IMM, fraction_bits);
		if (!r->start)
			op2(x, SLJIT_ADD, T0, 0, T0, 0, SLJIT_IMM, 1);
		op2(x, SLJIT_SUB, T0, 0, T0, 0, EP, 0);
		op1(x, SLJIT_MOV, T1, 0, SLJIT_IMM, MR_ERAM_WORDS);
		sljit_emit_op0(x->c, SLJIT_DIVMOD_SW);
		op2(x, SLJIT_ADD, T2, 0, T1, 0, SLJIT_IMM, base + MR_ERAM_WORDS);
		op2(x, SLJIT_ADD, T0, 0, T1, 0, SLJIT_IMM, base);
		sljit_emit_op2u(x->c, SLJIT_SUB | SLJIT_SET_SIG_LESS, T1, 0, SLJIT_IMM, 0);
		sljit_emit_select(x->c, SLJIT_SIG_LESS, T0, T2, 0, T0);
		op1(x, SLJIT_MOV_S32, T0, 0, SLJIT_MEM2(DEV, T0), 2);
		op1(x, SLJIT_MOV, T1, 0, AT(address));
		op2(x, SLJIT_AND, T1, 0, T1, 0, SLJIT_IMM, ((sljit_sw)1 << fraction_bits) - 1);
		if (r->start)
			op2(x, SLJIT_SUB, T1, 0, SLJIT_IMM, (sljit_sw)1 << fraction_bits, T1, 0);
		op2(x, SLJIT_MUL, T0, 0, T0, 0, T1, 0);
		op2(x, SLJIT_ASHR, T0, 0, T0, 0, SLJIT_IMM, Q - 11);
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;
	}

	case MR_OP_WRAP:
	case MR_OP_POSITIVE:
		if (r->kind == MR_OP_WRAP)
		{
			op2(x, SLJIT_SHL, T0, 0, aged, 0, SLJIT_IMM, 64 - (2 * Q + 1));
			op2(x, SLJIT_ASHR, T0, 0, T0, 0, SLJIT_IMM, 64 - (2 * Q + 1) + Q);
		}
		else
		{
			op2(x, SLJIT_ASHR, T0, 0, aged, 0, SLJIT_IMM, Q);
			clamp(x, T0, 0, ONE - 1);
		}
		write_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		if (blank)
		{
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
			finish(x, p, rot, r->start ? T0 : -1);
			return;
		}
		op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		accumulate(x, r->start, p, rot, T0);
		finish(x, p, rot, T0);
		return;

	case MR_OP_COMPARE:
		read_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		if (blank)
			op1(x, SLJIT_MOV, T0, 0, SLJIT_IMM, 0);
		else
			op2(x, SLJIT_MUL, T0, 0, T0, 0, OPERAND(t, coefficient));
		finish(x, p, rot, T0);
		return;

	case MR_OP_SIGN:
		read_cell(x, t, T0);
		store_operand(x, keep, T0, 0);
		if (blank)
			op1(x, SLJIT_MOV, T1, 0, SLJIT_IMM, 0);
		else
		{
			op1(x, SLJIT_MOV, T1, 0, OPERAND(t, coefficient));
			op2(x, SLJIT_SUB, T2, 0, SLJIT_IMM, 0, T1, 0);
			sljit_emit_op2u(x->c, SLJIT_SUB | SLJIT_SET_SIG_LESS, T0, 0, SLJIT_IMM, 0);
			sljit_emit_select(x->c, SLJIT_SIG_LESS, T1, T2, 0, T1);
			op2(x, SLJIT_SHL, T1, 0, T1, 0, SLJIT_IMM, Q);
		}
		finish(x, p, rot, T1);
		return;

	case MR_OP_JUMP:
		mov(x, T3, aged);
		finish(x, p, rot, -1);
		return;

	default:
		finish(x, p, rot, -1);
		return;
	}
}

/* the gate armed at row a closes on the value of its path's accumulator now in reg */
static void emit_gate(compile_t *x, int a, sljit_s32 reg)
{
	const int path = x->mr->rows[a].path;
	op1(x, SLJIT_MOV_S32, T0, 0, AT(blank_row));
	op2(x, SLJIT_ADD, T0, 0, T0, 0, DEV, 0);
	for (int p = 0; p < 2; p++)
		for (int k = 4; k <= 8; k++)
			op1(x, SLJIT_MOV_U8, SLJIT_MEM1(T0), offsetof(Mr, blank) + (size_t)p * MR_BLANK_SPAN + 8 + (size_t)k,
				SLJIT_IMM, 0);
	op1(x, SLJIT_MOV32, AT(blank_row), SLJIT_IMM, a);
	op1(x, SLJIT_MOV_U8, AT(blank_path), SLJIT_IMM, path);
	sljit_jump *negative = sljit_emit_cmp(x->c, SLJIT_SIG_LESS, reg, 0, SLJIT_IMM, 0);
	op1(x, SLJIT_MOV_U8, AT(blank_negative), SLJIT_IMM, 0);
	for (int k = 4; k <= 5; k++)
		op1(x, SLJIT_MOV_U8, AT_OFFSET(blank, (size_t)path * MR_BLANK_SPAN + 8 + (size_t)(a + k)), SLJIT_IMM, 1);
	sljit_jump *done = sljit_emit_jump(x->c, SLJIT_JUMP);
	sljit_set_label(negative, sljit_emit_label(x->c));
	op1(x, SLJIT_MOV_U8, AT(blank_negative), SLJIT_IMM, 1);
	for (int k = 6; k <= 8; k++)
		op1(x, SLJIT_MOV_U8, AT_OFFSET(blank, (size_t)path * MR_BLANK_SPAN + 8 + (size_t)(a + k)), SLJIT_IMM, 1);
	sljit_set_label(done, sljit_emit_label(x->c));
}

/* one step of the program; returns the arming the next row sees */
static int emit_row(compile_t *x, int t, int rot, int armed_in, bool slot)
{
	const Mr::Row *r = &x->mr->rows[t];
	const bool keep = slot || t == MR_ROWS - 1 || !sets_operand(x->mr->rows[t + 1].kind);

	if (x->blankable[t] && blank_matters(r->kind))
	{
		op1(x, SLJIT_MOV_U8, T0, 0, AT_OFFSET(blank, (size_t)r->path * MR_BLANK_SPAN + 8 + (size_t)t));
		sljit_jump *blanked = sljit_emit_cmp(x->c, SLJIT_NOT_EQUAL, T0, 0, SLJIT_IMM, 0);
		emit_op(x, t, rot, false, keep);
		sljit_jump *done = sljit_emit_jump(x->c, SLJIT_JUMP);
		sljit_set_label(blanked, sljit_emit_label(x->c));
		emit_op(x, t, rot, true, keep);
		sljit_set_label(done, sljit_emit_label(x->c));
	}
	else
		emit_op(x, t, rot, false, keep);

	if (armed_in != P_ZERO)
	{
		const int a = t - 1;
		sljit_jump *skip = nullptr;
		if (armed_in == P_DYN)
		{
			op1(x, SLJIT_MOV_U8, T0, 0, AT(armed));
			skip = sljit_emit_cmp(x->c, SLJIT_EQUAL, T0, 0, SLJIT_IMM, 0);
		}
		emit_gate(x, a, HREG[x->mr->rows[a].path][rot]);
		if (skip)
			sljit_set_label(skip, sljit_emit_label(x->c));
	}

	if (!x->arming[t])
		return P_ZERO;
	if (armed_in == P_ZERO || !x->holds[t - 1])
		return P_ONE;
	if (armed_in == P_ONE)
		return P_ZERO;
	op1(x, SLJIT_MOV_U8, T0, 0, AT(armed));
	op2(x, SLJIT_XOR, T0, 0, T0, 0, SLJIT_IMM, 1);
	op1(x, SLJIT_MOV_U8, AT(armed), T0, 0);
	return P_DYN;
}

static void rotate(compile_t *x, int from, int to)
{
	const int d = ((to - from) % 3 + 3) % 3;
	if (!d)
		return;
	for (int p = 0; p < 2; p++)
	{
		/* the value of age i, in HREG[p][(from + i) % 3], goes to HREG[p][(to + i) % 3] */
		sljit_s32 old[3];
		for (int i = 0; i < 3; i++)
			old[i] = HREG[p][(from + i) % 3];
		op1(x, SLJIT_MOV, T0, 0, old[0], 0);
		op1(x, SLJIT_MOV, T1, 0, old[1], 0);
		op1(x, SLJIT_MOV, T2, 0, old[2], 0);
		op1(x, SLJIT_MOV, HREG[p][to % 3], 0, T0, 0);
		op1(x, SLJIT_MOV, HREG[p][(to + 1) % 3], 0, T1, 0);
		op1(x, SLJIT_MOV, HREG[p][(to + 2) % 3], 0, T2, 0);
	}
}

static void store_armed(compile_t *x, int value)
{
	if (value != P_DYN)
		op1(x, SLJIT_MOV_U8, AT(armed), SLJIT_IMM, value == P_ONE);
}

static void emit_exit(compile_t *x, int rot)
{
	x->exits[rot][x->exit_count[rot]++] = sljit_emit_jump(x->c, SLJIT_JUMP);
}

/* the delayed branch taken from row j: its slot, then the target or the end of the sample */
static void emit_slot(compile_t *x, int j)
{
	const int s = j + 1;
	const int target = x->mr->rows[j].target;
	int rot = (j + 1) % 3;
	const int armed = emit_row(x, s, rot, P_ZERO, true);
	rot = (rot + 1) % 3;
	if (target <= s)
	{
		emit_exit(x, rot);
		return;
	}
	if (x->dyn_join[target])
		store_armed(x, target == s + 1 ? armed : P_ZERO);
	const int skew = ((s + 1 - target) % 3 + 3) % 3;
	if (skew)
		op2(x, SLJIT_ADD, AT(skew), AT(skew), SLJIT_IMM, skew);
	rotate(x, rot, target % 3);
	x->edges[x->edge_count].jump = sljit_emit_jump(x->c, SLJIT_JUMP);
	x->edges[x->edge_count].row = target;
	x->edge_count++;
}

static void plan(compile_t *x)
{
	const Mr::Row *rows = x->mr->rows.data();
	std::ranges::fill(x->arming, 0);
	memset(x->holds, 0, sizeof(x->holds));
	memset(x->blankable, 0, sizeof(x->blankable));
	memset(x->join, 0, sizeof(x->join));
	memset(x->dyn_join, 0, sizeof(x->dyn_join));
	for (int t = 0; t < MR_ROWS; t++)
	{
		const Mr::Row *r = &rows[t];
		x->arming[t] = r->gates && (r->kind == MR_OP_ABS || r->kind == MR_OP_STORE_ABS || r->kind == MR_OP_COMPARE);
		x->holds[t] = x->arming[t] && (r->kind != MR_OP_COMPARE || r->flag);
	}
	for (int t = 0; t < MR_ROWS; t++)
	{
		x->blankable[t] = t < 8;
		for (int a = t - 8; a <= t - 4; a++)
			if (a >= 0 && x->arming[a])
				x->blankable[t] = true;
	}
	for (int j = 0; j + 1 < MR_ROWS; j++)
		if (rows[j].kind == MR_OP_JUMP && rows[j].target > j + 1)
		{
			x->join[rows[j].target] = true;
			if (x->arming[rows[j].target - 1])
				x->dyn_join[rows[j].target] = true;
		}
}

static bool compile_program(Mr *mr)
{
	std::unique_ptr<compile_t> owned(new (std::nothrow) compile_t());
	compile_t *x = owned.get();
	if (!x)
		return false;
	x->mr = mr;
	plan(x);

	x->c = sljit_create_compiler(nullptr);
	if (!x->c)
		return false;
	sljit_emit_enter(x->c, 0, SLJIT_ARGS1V(P), 7, 6, 0);
	for (int p = 0; p < 2; p++)
		for (int i = 0; i < 3; i++)
			op1(x, SLJIT_MOV, HREG[p][i], 0, AT_OFFSET(history_in, (size_t)i * 16 + (size_t)p * 8));
	op1(x, SLJIT_MOV_U8, RP, 0, AT(ring_pos));
	op2(x, SLJIT_SUB, RP, 0, SLJIT_IMM, MR_CELLS, RP, 0);
	op1(x, SLJIT_MOV_U16, EP, 0, AT(eram_pos));
	op1(x, SLJIT_MOV, AT(skew), SLJIT_IMM, 0);

	int armed = P_ZERO;
	for (int t = 0; t < MR_ROWS; t++)
	{
		const int rot = t % 3;
		if (x->join[t])
		{
			if (x->dyn_join[t])
			{
				store_armed(x, armed);
				armed = P_DYN;
			}
			x->label[t] = sljit_emit_label(x->c);
		}
		armed = emit_row(x, t, rot, armed, false);
		if (mr->rows[t].kind == MR_OP_JUMP && t + 1 < MR_ROWS)
		{
			const int arg = mr->rows[t].arg;
			const bool ge = bit(arg, 0), lt = bit(arg, 1), nz = bit(arg, 2);
			sljit_jump *taken = nullptr;
			if (ge && lt)
				;
			else if (ge && nz)
				taken = sljit_emit_cmp(x->c, SLJIT_SIG_GREATER, T3, 0, SLJIT_IMM, 0);
			else if (ge)
				taken = sljit_emit_cmp(x->c, SLJIT_SIG_GREATER_EQUAL, T3, 0, SLJIT_IMM, 0);
			else if (lt)
				taken = sljit_emit_cmp(x->c, SLJIT_SIG_LESS, T3, 0, SLJIT_IMM, 0);
			else if (nz)
				taken = sljit_emit_cmp(x->c, SLJIT_NOT_EQUAL, T3, 0, SLJIT_IMM, 0);
			else
				taken = sljit_emit_jump(x->c, SLJIT_JUMP);
			if (taken)
			{
				x->slots[x->slot_count] = taken;
				x->slot_row[x->slot_count] = t;
				x->slot_count++;
			}
		}
	}
	emit_exit(x, MR_ROWS % 3);

	for (int n = 0; n < x->slot_count; n++)
	{
		sljit_set_label(x->slots[n], sljit_emit_label(x->c));
		emit_slot(x, x->slot_row[n]);
	}
	for (int n = 0; n < x->edge_count; n++)
		sljit_set_label(x->edges[n].jump, x->label[x->edges[n].row]);

	for (int rot = 0; rot < 3; rot++)
	{
		sljit_label *here = sljit_emit_label(x->c);
		for (int n = 0; n < x->exit_count[rot]; n++)
			sljit_set_label(x->exits[rot][n], here);
		for (int p = 0; p < 2; p++)
			for (int i = 0; i < 3; i++)
				op1(x, SLJIT_MOV, AT_OFFSET(history_in, (size_t)i * 16 + (size_t)p * 8), HREG[p][(rot + i) % 3], 0);
		op1(x, SLJIT_MOV, AT(steps), SLJIT_IMM, rot);
		sljit_emit_return_void(x->c);
	}

	void *entry = mr->jit->generate(x->c);
	size_t size = entry ? sljit_get_generated_code_size(x->c) : 0;
	sljit_free_compiler(x->c);

	mr->jit->free(&mr->code);
	mr->code.entry = entry;
	mr->code.size = size;
	mr->sample = (void (*)(Mr *))entry;
	if (entry)
		mr->compiles++;
	return entry != nullptr;
}

#else

static bool compile_program(Mr *mr)
{
	mr->sample = nullptr;
	return false;
}

#endif

bool Mr::translated() const
{
	return sample != nullptr;
}

/* the window of the gate carried past the program's end, its rows counted from the next sample's first */
static void carry_blank(Mr *mr)
{
	const int row = mr->blank_row;
	for (int p = 0; p < 2; p++)
		memset(&mr->blank[p][8 + row + 4], 0, 5);
	int carried = row - MR_ROWS;
	if (carried <= MR_BLANK_NONE)
	{
		mr->blank_row = MR_BLANK_NONE;
		return;
	}
	mr->blank_row = carried;
	for (int k = mr->blank_negative ? 6 : 4; k <= (mr->blank_negative ? 8 : 5); k++)
		mr->blank[mr->blank_path][8 + carried + k] = 1;
}

void Mr::run_sample()
{
	if (dirty)
	{
		dirty = false;
		compile_program(this);
	}
	if (sample)
	{
		const int pos = history_pos;
		for (int i = 0; i < 3; i++)
			for (int p = 0; p < 2; p++)
				history_in[i][p] = history[(pos + i) % 3][p];
		sample(this);
		const int end = (pos + steps + skew) % 3;
		for (int i = 0; i < 3; i++)
			for (int p = 0; p < 2; p++)
				history[(end + i) % 3][p] = history_in[i][p];
		history_pos = end;
		acc[0] = history_in[2][0];
		acc[1] = history_in[2][1];
		carry_blank(this);
	}
	ring_pos++;
	eram_pos = eram_pos == MR_ERAM_WORDS - 1 ? 0 : eram_pos + 1;
	second_pos ^= 1;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Mr *mr = static_cast<Mr *>(user);
	for (int i = 0; i < MR_CELLS; i++)
		mr->ring[i + MR_CELLS] = mr->ring[i];
	if (mr->blank_row < MR_BLANK_NONE || mr->blank_row >= MR_ROWS || mr->blank_path > 1)
		mr->blank_row = MR_BLANK_NONE;
	memset(mr->blank, 0, sizeof(mr->blank));
	if (mr->blank_row != MR_BLANK_NONE)
		for (int k = mr->blank_negative ? 6 : 4; k <= (mr->blank_negative ? 8 : 5); k++)
			mr->blank[mr->blank_path][8 + mr->blank_row + k] = 1;
	mr->history_pos %= 3;
	mr->eram_pos %= MR_ERAM_WORDS;
	decode_all(mr);
	return true;
}

void Mr::state(StateRegistry *reg)
{
	reg->array(1, program);
	reg->var(2, data);
	reg->var(3, last_command);
	reg->array(4, control);
	reg->block(5, ring.data(), MR_CELLS);
	reg->array(6, eram);
	reg->array(7, k);
	reg->var(8, address);
	reg->array(9, acc);
	reg->block(10, &history[0][0], 3 * 2);
	reg->var(11, history_pos);
	reg->var(12, operand);
	reg->var(13, ring_pos);
	reg->var(14, eram_pos);
	reg->var(15, second_pos);
	reg->block(16, &second[0][0], 2 * 2);
	reg->array(17, result);
	reg->array(18, input);
	reg->array(19, output);
	reg->var(20, blank_row);
	reg->var(21, blank_path);
	reg->var(22, blank_negative);
	reg->after_load(state_restored, this);
}
}
