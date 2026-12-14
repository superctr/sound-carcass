#include <algorithm>
#include <type_traits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include "dsp/meq.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Meq> && std::is_trivially_copyable_v<Meq>, "the chip is plain data");
using namespace scemu::core;


enum
{
	LO_SERIAL_LATCH = 0x0600, LO_RAMP = 0x0800, LO_R2 = 0x0100, LO_SATURATE = 0x0080,
	LO_STROBE = 0x0002, LO_READ_Q = 0x0001
};

enum { ADD_Q = 0, ADD_R2 = 1, ADD_RESULT = 2, ADD_NONE = 3 };
enum { SRC_VOICE = 0, SRC_READ = 1, SRC_R2 = 2, SRC_RESULT = 3, SRC_HALF = 4, SRC_SERIAL = 5 };
enum { MODE_DYNAMIC = 1, MODE_SIGN = 2 };

static int source_of(uint16_t lo) { return (lo >> 2) & 7; }
static int mode_of(uint16_t lo) { return (lo >> 12) & 3; }

static const int SHIFTS[4] = { 0, 1, 2, 4 };

static int32_t sext(uint32_t value, int bits)
{
	const uint32_t sign = 1u << (bits - 1);
	return (int32_t)((value & ((sign << 1) - 1)) ^ sign) - (int32_t)sign;
}

static int32_t clamp24(int32_t v)
{
	return v < -0x800000 ? -0x800000 : v > 0x7fffff ? 0x7fffff : v;
}

static int length_of(const Meq *meq)
{
	const int length = (meq->config[0] & 0x1ff) + 3;
	return length < MEQ_STEPS ? length : MEQ_STEPS;
}

static int shift_of(uint16_t coef)
{
	return SHIFTS[(coef >> 12) & 3];
}

static void set_multiplier(Meq *meq, int step)
{
	meq->multiplier[step] = (int64_t)sext(meq->coef[step], 12) * ((int64_t)1 << shift_of(meq->coef[step]));
}

static uint16_t lo_of(const Meq *meq, int step)
{
	const int length = length_of(meq);
	return (uint16_t)meq->program[step ? step - 1 : length - 1];
}

static bool shift_compiled(const Meq *meq, int step)
{
	return mode_of(lo_of(meq, step)) != 0;
}

bool Meq::init(JitAlloc *alloc)
{
	*this = Meq{};
	jit = alloc;
	first_voice = 20;
	reset();
	return true;
}

void Meq::reset()
{
	for (int m = 0; m < MEQ_STEPS; m++)
	{
		program[m] = 0x80800000;
		coef[m] = 0;
		multiplier[m] = 0;
	}
	data = {};
	latch = 0;
	config[0] = config[1] = 0;
	std::ranges::fill(byte_hi, 0);
	result = 0;
	read_l = read_q = voice_latch = voice_word = 0;
	stored = r2 = r2_before = 0;
	memset(port, 0, sizeof(port));
	dirty = true;
}

void Meq::set_first_voice(int first)
{
	first_voice = first;
	dirty = true;
}

void Meq::set_latch_steps(int which, const uint16_t steps[MEQ_LATCHES])
{
	latch_steps_set[which] = steps != nullptr;
	if (steps)
		memcpy(latch_steps[which], steps, sizeof(latch_steps[which]));
	dirty = true;
}

void Meq::set_serial_right_first(int which, bool right_first)
{
	serial_right_first[which] = right_first;
}

void Meq::set_port3_callback(Port3Fn fn, void *user)
{
	port3 = fn;
	port3_user = user;
}

/* ---------------------------------------------------------------- the host */

uint16_t Meq::read(uint32_t offset)
{
	return (offset & 1) ? (uint16_t)(latch >> 16) : (uint16_t)latch;
}

void Meq::write(uint32_t offset, uint16_t value)
{
	switch (offset & 7)
	{
	case 0:
		latch = (latch & 0xffff0000) | value;
		break;
	case 1:
		latch = (latch & 0x0000ffff) | ((uint32_t)value << 16);
		break;
	case 2:
		value &= 0x7ff;
		if (value < 0x200)
			latch = value < MEQ_STEPS ? program[value] : 0xffffffff;
		else if (value < 0x400)
			latch = value - 0x200 < MEQ_STEPS ? coef[value - 0x200] : 0xffffffff;
		else if (value < 0x600)
			latch = (uint32_t)data[value & (MEQ_DATA_WORDS - 1)] & 0xffffff;
		else
			latch = ((uint32_t)value << 16) | value;
		break;
	case 3:
		if (value < 0x200)
		{
			if (value < MEQ_STEPS && program[value] != latch)
			{
				program[value] = latch;
				dirty = true;
			}
		}
		else if (value < 0x400)
		{
			const int step = value - 0x200;
			if (step < MEQ_STEPS)
			{
				const uint16_t k = latch;
				const uint16_t changed = k ^ coef[step];
				if ((changed & 0xc000) || ((changed & 0x3000) && shift_compiled(this, step)))
					dirty = true;
				coef[step] = k;
				set_multiplier(this, step);
			}
		}
		else if (value < 0x600)
			data[value & (MEQ_DATA_WORDS - 1)] = sext(latch, 24);
		break;
	case 4:
	case 5:
		if (config[offset & 1] != value)
		{
			const int length = length_of(this);
			config[offset & 1] = value;
			if (length_of(this) != length)
				dirty = true;
		}
		break;
	default:
		break;
	}
}

static uint32_t byte_register(uint32_t offset)
{
	const uint32_t word = (offset >> 1) & 7;
	return (word & 2) ? word : word ^ 1;
}

uint8_t Meq::read8(uint32_t offset)
{
	const uint16_t word = read(byte_register(offset));
	return (offset & 1) ? (uint8_t)word : (uint8_t)(word >> 8);
}

void Meq::write8(uint32_t offset, uint8_t value)
{
	if (!(offset & 1))
		byte_hi[(offset >> 1) & 7] = value;
	else
		write(byte_register(offset), (byte_hi[(offset >> 1) & 7] << 8) | value);
}

void Meq::set_voice(int index, int32_t word)
{
	voice[index] = clamp24(word) & ~0x1f;
}

void Meq::set_serial(int which, int32_t left, int32_t right)
{
	const bool swap = serial_right_first[which];
	serial[which][0] = clamp24(swap ? right : left);
	serial[which][1] = clamp24(swap ? left : right);
}

/* ------------------------------------------------------------------ the translator */

#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

#define DEV SLJIT_S0
#define AT(field) SLJIT_MEM1(DEV), (sljit_sw)offsetof(Meq, field)
#define AT_INDEX(field, n) SLJIT_MEM1(DEV), (sljit_sw)(offsetof(Meq, field) + (size_t)(n) * sizeof(((Meq *)0)->field[0]))
#define AT_PORT(p, n) SLJIT_MEM1(DEV), (sljit_sw)(offsetof(Meq, port) + ((size_t)(p) * MEQ_LATCHES + (size_t)(n)) * sizeof(int32_t))
#define AT_SERIAL(p, n) SLJIT_MEM1(DEV), (sljit_sw)(offsetof(Meq, serial) + ((size_t)(p) * 2 + (size_t)(n)) * sizeof(int32_t))

/* the state the program carries from step to step, each in a register of its own */
#define RESULT SLJIT_S1
#define READ_L SLJIT_S2
#define READ_Q SLJIT_S3
#define VOICE SLJIT_S4
#define BUS SLJIT_S5
#define STORED SLJIT_R4
#define R2 SLJIT_R5
#define R2_BEFORE SLJIT_R6
/* the formatted result of the step before, and three temporaries */
#define F SLJIT_R3
#define T0 SLJIT_R0
#define T1 SLJIT_R1
#define T2 SLJIT_R2

typedef struct { sljit_s32 reg; size_t field; bool wide; } var_t;

static const var_t VARS[] = {
	{ RESULT, offsetof(Meq, result), true },
	{ READ_L, offsetof(Meq, read_l), false },
	{ READ_Q, offsetof(Meq, read_q), false },
	{ VOICE, offsetof(Meq, voice_latch), false },
	{ BUS, offsetof(Meq, voice_word), false },
	{ STORED, offsetof(Meq, stored), false },
	{ R2, offsetof(Meq, r2), false },
	{ R2_BEFORE, offsetof(Meq, r2_before), false },
};

static void op1(sljit_compiler *c, sljit_s32 op, sljit_s32 dst, sljit_sw dstw, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(c, op, dst, dstw, src, srcw);
}

static void op2(sljit_compiler *c, sljit_s32 op, sljit_s32 dst, sljit_sw dstw, sljit_s32 a, sljit_sw aw, sljit_s32 b, sljit_sw bw)
{
	sljit_emit_op2(c, op, dst, dstw, a, aw, b, bw);
}

static void wrap24(sljit_compiler *c, sljit_s32 r)
{
	op2(c, SLJIT_SHL, r, 0, r, 0, SLJIT_IMM, 40);
	op2(c, SLJIT_ASHR, r, 0, r, 0, SLJIT_IMM, 40);
}

static void clamp24_reg(sljit_compiler *c, sljit_s32 r)
{
	sljit_emit_select(c, SLJIT_COMPARE_SELECT | SLJIT_SIG_GREATER, r, SLJIT_IMM, -0x800000, r);
	sljit_emit_select(c, SLJIT_COMPARE_SELECT | SLJIT_SIG_LESS, r, SLJIT_IMM, 0x7fffff, r);
}

/* F = the ramp's next value from F and its target, the Q register (T0-T2 free) */
static void emit_ramp(sljit_compiler *c, bool coarse)
{
	op2(c, SLJIT_SHL, T0, 0, F, 0, SLJIT_IMM, 4);
	op2(c, SLJIT_AND, T0, 0, T0, 0, SLJIT_IMM, 0xffffff);
	op2(c, SLJIT_AND, T1, 0, READ_Q, 0, SLJIT_IMM, 0x7ff000);
	sljit_jump *past_full = sljit_emit_cmp(c, SLJIT_GREATER_EQUAL, T0, 0, SLJIT_IMM, 0x800000);
	sljit_jump *passed, *rising = nullptr;
	if (!coarse)
	{
		op2(c, SLJIT_AND | SLJIT_SET_Z, T2, 0, READ_Q, 0, SLJIT_IMM, 0x800);
		rising = sljit_emit_jump(c, SLJIT_ZERO);
	}
	passed = sljit_emit_cmp(c, SLJIT_LESS_EQUAL, T0, 0, T1, 0);
	sljit_jump *take_falling = sljit_emit_jump(c, SLJIT_JUMP);
	sljit_jump *passed_rising = nullptr, *take_rising = nullptr;
	if (!coarse)
	{
		sljit_set_label(rising, sljit_emit_label(c));
		passed_rising = sljit_emit_cmp(c, SLJIT_GREATER_EQUAL, T0, 0, T1, 0);
		take_rising = sljit_emit_jump(c, SLJIT_JUMP);
	}
	sljit_label *limit = sljit_emit_label(c);
	sljit_set_label(past_full, limit);
	sljit_set_label(passed, limit);
	if (passed_rising)
		sljit_set_label(passed_rising, limit);
	op2(c, SLJIT_AND, F, 0, READ_Q, 0, SLJIT_IMM, 0xfff000);
	sljit_jump *done = sljit_emit_jump(c, SLJIT_JUMP);
	sljit_label *take = sljit_emit_label(c);
	sljit_set_label(take_falling, take);
	if (take_rising)
		sljit_set_label(take_rising, take);
	if (coarse)
		op2(c, SLJIT_AND, F, 0, T0, 0, SLJIT_IMM, 0xfff000);
	else
		op1(c, SLJIT_MOV, F, 0, T0, 0);
	sljit_set_label(done, sljit_emit_label(c));
}

/* T0 = the product of `x` (a register or an immediate) and step m's mantissa, rounded as its coefficient says */
static void emit_product(sljit_compiler *c, const Meq *meq, int m, int mode, sljit_s32 x, sljit_sw xw)
{
	const uint16_t coef = meq->coef[m];
	const int shift = shift_of(coef);
	if (mode & MODE_DYNAMIC)
	{
		op2(c, SLJIT_SHL, T1, 0, STORED, 0, SLJIT_IMM, 40);
		op2(c, SLJIT_ASHR, T1, 0, T1, 0, SLJIT_IMM, 52);
	}
	else if (mode == MODE_SIGN)
	{
		op1(c, SLJIT_MOV_U16, T1, 0, AT_INDEX(coef, m));
		op2(c, SLJIT_AND, T1, 0, T1, 0, SLJIT_IMM, 0x7ff);
		if (x != SLJIT_IMM)
		{
			op2(c, SLJIT_ASHR, T0, 0, x, xw, SLJIT_IMM, 63);
			op2(c, SLJIT_AND, T0, 0, T0, 0, SLJIT_IMM, 0x800);
			op2(c, SLJIT_SUB, T1, 0, T1, 0, T0, 0);
		}
		else if (xw < 0)
			op2(c, SLJIT_SUB, T1, 0, T1, 0, SLJIT_IMM, 0x800);
	}
	if (mode & (MODE_DYNAMIC | MODE_SIGN))
	{
		if (shift)
			op2(c, SLJIT_SHL, T1, 0, T1, 0, SLJIT_IMM, shift);
		op2(c, SLJIT_MUL, T0, 0, T1, 0, x, xw);
	}
	else if (x == SLJIT_IMM)
	{
		op1(c, SLJIT_MOV, T0, 0, AT_INDEX(multiplier, m));
		op2(c, SLJIT_MUL, T0, 0, T0, 0, SLJIT_IMM, xw);
	}
	else
		op2(c, SLJIT_MUL, T0, 0, x, xw, AT_INDEX(multiplier, m));

	const int s = (coef & 0x4000) ? 22 : 11;
	op2(c, SLJIT_ASHR, T1, 0, T0, 0, SLJIT_IMM, 63);
	if (coef & 0x8000)
	{
		op2(c, SLJIT_ASHR, T0, 0, T0, 0, SLJIT_IMM, s);
		op2(c, SLJIT_SUB, T0, 0, T0, 0, T1, 0);
	}
	else
	{
		op2(c, SLJIT_AND, T1, 0, T1, 0, SLJIT_IMM, (sljit_sw)1 << (s - 3));
		op2(c, SLJIT_ADD, T0, 0, T0, 0, SLJIT_IMM, (sljit_sw)1 << (s - 1));
		op2(c, SLJIT_SUB, T0, 0, T0, 0, T1, 0);
		op2(c, SLJIT_ASHR, T0, 0, T0, 0, SLJIT_IMM, s);
	}
}

static bool compile_program(Meq *meq)
{
	const int length = length_of(meq);

	int8_t latch_of_step[MEQ_PORTS][MEQ_STEPS];
	bool written[MEQ_PORTS][MEQ_LATCHES];
	memset(latch_of_step, -1, sizeof(latch_of_step));
	memset(written, 0, sizeof(written));
	for (int p = 0; p < MEQ_PORTS; p++)
		if (meq->latch_steps_set[p])
			for (int n = 0; n < MEQ_LATCHES; n++)
				if (meq->latch_steps[p][n] < MEQ_STEPS)
					latch_of_step[p][meq->latch_steps[p][n]] = n;

	sljit_compiler *c = sljit_create_compiler(nullptr);
	if (!c)
		return false;
	sljit_emit_enter(c, 0, SLJIT_ARGS1V(P), 7, 6, 0);
	for (size_t v = 0; v < sizeof(VARS) / sizeof(VARS[0]); v++)
		op1(c, VARS[v].wide ? SLJIT_MOV : SLJIT_MOV_S32, VARS[v].reg, 0, SLJIT_MEM1(DEV), VARS[v].field);

	int latched[MEQ_PORTS] = { 0, 0, 0 };
	int serial_reads[MEQ_SERIAL_INPUTS] = { 0, 0 };
	int strobes = 0;
	int port3 = 0;

	for (int m = 0; m < length; m++)
	{
		const uint16_t hi = meq->program[m] >> 16;
		const uint16_t lo = meq->program[m];
		const uint16_t prev = (uint16_t)meq->program[m ? m - 1 : length - 1];
		const uint16_t prev2 = (uint16_t)meq->program[m > 1 ? m - 2 : m + length - 2];
		const bool writes = !(hi & 0x8000);
		const bool reads = !(hi & 0x0080);
		const int addend = (lo >> 5) & 3;

		if (source_of(prev) == SRC_VOICE && (source_of(prev2) != SRC_VOICE || (prev & LO_STROBE)))
			op1(c, SLJIT_MOV, VOICE, 0, BUS, 0);
		if (lo & LO_STROBE)
			op1(c, SLJIT_MOV_S32, BUS, 0, AT_INDEX(voice, (strobes++ + meq->first_voice) % MEQ_VOICES));

		op1(c, SLJIT_MOV, F, 0, RESULT, 0);
		if (lo & LO_SATURATE)
			clamp24_reg(c, F);
		if (prev & LO_RAMP)
			emit_ramp(c, ((prev >> 5) & 3) == ADD_NONE);
		wrap24(c, F);

		sljit_s32 x = SLJIT_IMM;
		sljit_sw xw = 0;
		switch (source_of(prev))
		{
		case SRC_VOICE: x = VOICE; break;
		case SRC_READ: x = READ_L; break;
		case SRC_R2: x = R2_BEFORE; break;
		case SRC_RESULT: x = STORED; break;
		case SRC_HALF: xw = 0x400000; break;
		default:
			{
				const int port = source_of(prev) - SRC_SERIAL;
				if (port < MEQ_SERIAL_INPUTS)
				{
					op1(c, SLJIT_MOV_S32, T2, 0, AT_SERIAL(port, serial_reads[port]++ & 1));
					x = T2;
				}
			}
			break;
		}
		emit_product(c, meq, m, mode_of(prev), x, xw);

		if (reads && (lo & LO_READ_Q))
			op1(c, SLJIT_MOV_S32, READ_Q, 0, AT_INDEX(data, hi & 0x7f));

		switch (addend)
		{
		case ADD_NONE: op1(c, SLJIT_MOV, RESULT, 0, T0, 0); break;
		case ADD_RESULT: op2(c, SLJIT_ADD, RESULT, 0, T0, 0, F, 0); break;
		case ADD_R2: op2(c, SLJIT_ADD, RESULT, 0, T0, 0, R2, 0); break;
		default:
			if (lo & LO_RAMP)
			{
				op2(c, SLJIT_SHL, T1, 0, READ_Q, 0, SLJIT_IMM, 52);
				op2(c, SLJIT_ASHR, T1, 0, T1, 0, SLJIT_IMM, 52);
				op2(c, SLJIT_ADD, RESULT, 0, T0, 0, T1, 0);
			}
			else
				op2(c, SLJIT_ADD, RESULT, 0, T0, 0, READ_Q, 0);
			break;
		}

		op1(c, SLJIT_MOV, R2_BEFORE, 0, R2, 0);
		if (lo & LO_R2)
			op1(c, SLJIT_MOV, R2, 0, F, 0);

		if (writes)
			op1(c, SLJIT_MOV32, AT_INDEX(data, (hi >> 8) & 0x7f), STORED, 0);

		if (lo & LO_SERIAL_LATCH)
		{
			const int port = ((lo & LO_SERIAL_LATCH) >> 9) - 1;
			if (port == 2 && port3 < MEQ_STEPS)
			{
				meq->port3_latch[port3] = latched[port] < 255 ? latched[port] : 255;
				op1(c, SLJIT_MOV32, AT_INDEX(port3_word, port3), STORED, 0);
				port3++;
			}
			if (meq->latch_steps_set[port])
			{
				const int n = latch_of_step[port][m];
				if (n >= 0)
				{
					op1(c, SLJIT_MOV32, AT_PORT(port, n), STORED, 0);
					written[port][n] = true;
				}
				latched[port]++;
			}
			else if (latched[port] < MEQ_LATCHES)
				op1(c, SLJIT_MOV32, AT_PORT(port, latched[port]++), STORED, 0);
		}

		if (reads && !(lo & LO_READ_Q))
			op1(c, SLJIT_MOV_S32, READ_L, 0, AT_INDEX(data, hi & 0x7f));
		op1(c, SLJIT_MOV, STORED, 0, F, 0);
	}

	for (int p = 0; p < MEQ_PORTS; p++)
		if (meq->latch_steps_set[p])
			for (int n = 0; n < MEQ_LATCHES; n++)
				if (!written[p][n])
					op1(c, SLJIT_MOV32, AT_PORT(p, n), SLJIT_IMM, 0);
	for (size_t v = 0; v < sizeof(VARS) / sizeof(VARS[0]); v++)
		op1(c, VARS[v].wide ? SLJIT_MOV : SLJIT_MOV32, SLJIT_MEM1(DEV), VARS[v].field, VARS[v].reg, 0);
	sljit_emit_return_void(c);

	void *entry = meq->jit->generate(c);
	const size_t size = entry ? sljit_get_generated_code_size(c) : 0;
	sljit_free_compiler(c);

	meq->jit->free(&meq->code);
	meq->code.entry = entry;
	meq->code.size = size;
	meq->sample = (void (*)(Meq *))entry;
	meq->port3_count = entry ? port3 : 0;
	if (entry)
		meq->compiles++;
	return entry != nullptr;
}

#else

static bool compile_program(Meq *meq)
{
	meq->sample = nullptr;
	meq->port3_count = 0;
	return false;
}

#endif

bool Meq::translated() const
{
	return sample != nullptr;
}

void Meq::run_sample()
{
	if (dirty)
	{
		dirty = false;
		compile_program(this);
	}
	if (!sample)
		return;
	sample(this);
	if (port3)
		for (int k = 0; k < port3_count; k++)
			port3(port3_user, port3_latch[k], port3_word[k] & 0xffffff);
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Meq *meq = static_cast<Meq *>(user);
	for (int m = 0; m < MEQ_STEPS; m++)
		set_multiplier(meq, m);
	for (int n = 0; n < MEQ_DATA_WORDS; n++)
		meq->data[n] = sext(meq->data[n], 24);
	meq->dirty = true;
	return true;
}

void Meq::state(StateRegistry *reg)
{
	reg->array(1, program);
	reg->array(2, coef);
	reg->array(3, data);
	reg->var(4, latch);
	reg->array(5, config);
	reg->array(6, byte_hi);
	reg->var(7, result);
	reg->var(8, read_l);
	reg->var(9, read_q);
	reg->var(10, voice_latch);
	reg->var(11, voice_word);
	reg->var(12, stored);
	reg->var(13, r2);
	reg->var(14, r2_before);
	reg->block(15, &port[0][0], MEQ_PORTS * MEQ_LATCHES);
	reg->after_load(state_restored, this);
}
}
