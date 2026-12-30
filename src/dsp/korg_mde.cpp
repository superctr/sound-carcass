#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>
#include "dsp/korg_mde.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgMde>, "the JIT and the state address the fields in one class");
static_assert(sizeof(core::Owned<int32_t[]>) == sizeof(int32_t *) && std::is_standard_layout_v<core::Owned<int32_t[]>>,
              "the compiled code loads ram as a plain pointer");
using namespace scemu::core;

/* the word a frame starts at */
constexpr int FRAME_START = 126;
constexpr int QUARTER = KORG_MDE_WORDS / KORG_BUSES;
/* the frames a program stands unchanged before it is compiled in one piece */
constexpr uint32_t SETTLED = 1024;
constexpr int LFO_STEP_BITS = 13;

enum { LIVE_ZERO = 1, LIVE_SIGN = 2 };

static constexpr uint64_t FIELD_ADDRESS = 0xffff;
static constexpr uint64_t FIELD_COEFFICIENT = 0x1ffull << 16;
static constexpr uint64_t FIELD_NEGATIVE = 1ull << 25;
static constexpr uint64_t FIELD_REGISTER = 1ull << 26;
static constexpr uint64_t FIELD_DATA = FIELD_ADDRESS | FIELD_COEFFICIENT | FIELD_NEGATIVE;
/* in a shape, where the address field was */
static constexpr uint64_t SHAPE_NONZERO = 1;
static constexpr uint64_t SHAPE_ANY_SIGN = 2;

static constexpr unsigned bits(uint64_t word, int low, int count) { return (unsigned)(word >> low) & ((1u << count) - 1); }

/* a word's place in the frame */
static constexpr int place_of(int number) { return (number - FRAME_START) & (KORG_MDE_WORDS - 1); }
static constexpr int word_at(int place) { return (FRAME_START + place) & (KORG_MDE_WORDS - 1); }

/* ---------------------------------------------------------------- the registers */

static uint64_t shape_of(uint64_t word, uint8_t live)
{
	uint64_t shape = word & ~FIELD_DATA;
	if (word & FIELD_REGISTER)
		return shape | (word & FIELD_NEGATIVE);
	if (!(word & FIELD_COEFFICIENT) && !(live & LIVE_ZERO))
		return shape;
	shape |= SHAPE_NONZERO;
	return shape | (live & LIVE_SIGN ? SHAPE_ANY_SIGN : word & FIELD_NEGATIVE);
}

static void touch(KorgMde *mde, int place)
{
	mde->stale[(place & (KORG_MDE_WORDS - 1)) / KORG_MDE_PART_WORDS] = true;
	mde->any_stale = mde->whole_stale = true;
	mde->quiet = 0;
}

static void decode(KorgMde *mde, int number)
{
	const uint64_t word = mde->program[number];
	const int32_t coefficient = bits(word, 16, 9);
	const bool negative = word & FIELD_NEGATIVE;
	mde->cell[number] = { negative ? -coefficient : coefficient, negative ? 0 : 0x1ff, (int32_t)bits(word, 0, 16) };
	const uint64_t shape = shape_of(word, mde->live[number]);
	if (shape != mde->shape[number])
	{
		mde->shape[number] = shape;
		touch(mde, place_of(number));
		touch(mde, place_of(number) - 1);
	}
}

static void everything_stale(KorgMde *mde)
{
	for (int part = 0; part < KORG_MDE_PARTS; part++)
		touch(mde, part * KORG_MDE_PART_WORDS);
}

static void store(KorgMde *mde, int number)
{
	uint64_t word = 0;
	for (int n = 0; n < 6; n++)
		word |= (uint64_t)mde->latch[n] << (8 * n);
	const uint64_t old = mde->program[number];
	uint8_t &live = mde->live[number];
	if (((word ^ old) & ~FIELD_DATA) || (mde->control & 1))
		live = 0;
	else
	{
		if (!(word & FIELD_COEFFICIENT) != !(old & FIELD_COEFFICIENT))
			live |= LIVE_ZERO;
		if ((word ^ old) & FIELD_NEGATIVE)
			live |= LIVE_SIGN;
	}
	mde->program[number] = word;
	decode(mde, number);
}

bool KorgMde::init(JitAlloc *alloc)
{
	static constexpr double SKEW = 0.245;
	static constexpr double PI = 3.14159265358979323846;

	*this = KorgMde{};
	jit = alloc;
	for (int n = 0; n < (int)std::size(wave[0]); n++)
	{
		const int step = n & 0x7f;
		const int m = std::min(step, 127 - step);
		const double angle = PI * (m + 0.5) / 64.0;
		const double shape = std::sin(angle) * std::sin(angle) / (1.0 + SKEW * std::cos(angle));
		wave[0][n] = (int32_t)std::lround(4096.0 * (1.0 - std::cos(angle)));
		wave[1][n] = std::max((int32_t)std::lround(8066.0 * shape) - 3, 0);
		wave[2][n] = m * 128;
		wave[3][n] = step * 64;
	}
	ram.reset(new (std::nothrow) int32_t[KORG_MDE_RAM]);
	if (!ram)
		return false;
	power_on();
	return true;
}

void KorgMde::power_on()
{
	KorgMde old = std::move(*this);
	*this = KorgMde{};
	jit = old.jit;
	ram = std::move(old.ram);
	memcpy(wave, old.wave, sizeof(wave));
	std::copy(std::begin(old.part), std::end(old.part), part);
	whole = old.whole;
	std::fill_n(ram.get(), KORG_MDE_RAM, 0);
	for (int number = 0; number < KORG_MDE_WORDS; number++)
		decode(this, number);
	everything_stale(this);
}

void KorgMde::write(unsigned offset, uint8_t data)
{
	offset &= 7;
	if (offset < 6)
		latch[offset] = data;
	else if (offset == 6)
		store(this, data & (KORG_MDE_WORDS - 1));
	else
	{
		if ((data ^ control) & 1)
			everything_stale(this);
		control = data;
	}
}

/* ---------------------------------------------------------------- the compiler */

#if !(defined(SLJIT_CONFIG_UNSUPPORTED) && SLJIT_CONFIG_UNSUPPORTED)

static constexpr sljit_s32 R_PRODUCT = SLJIT_R0;
static constexpr sljit_s32 R_INDEX = SLJIT_R1;
static constexpr sljit_s32 R_TEMP = SLJIT_R2;
static constexpr sljit_s32 R_RAM = SLJIT_S1;
static constexpr sljit_s32 R_POINTER = SLJIT_S2;

#define CELLW(f) ((sljit_sw)offsetof(KorgMde, f))
#define CELLW_AT(f, i) ((sljit_sw)OFFSET_AT(KorgMde, f, i))

namespace
{

/* a register of the chip held in one of the host's while a piece runs, loaded at its first use and stored at the end */
struct Held
{
	sljit_s32 reg;
	sljit_sw home;
	bool loaded;
	bool dirty;
};

struct Insn
{
	int number;
	uint64_t shape;
	uint64_t next;
	unsigned operand;
	unsigned mode;
	unsigned op;
	unsigned latches;
	bool product;                        /* not known to be zero */
	bool takes_t;                        /* the word's result goes to T */
	bool writes;                         /* its access is a write; otherwise, with no phase, a read */
	bool reads_needed;
	bool previous_needed;
	bool phases() const { return mode & 2; }
	bool reads_operand() const;
	bool latches_sign() const { return operand != 3 && bits(shape, 42, 1); }
	bool applies_sign() const { return operand != 3 && bits(shape, 43, 1); }
};

bool Insn::reads_operand() const { return product || op == 1 || latches_sign(); }

class Emitter
{
public:
	Emitter(KorgMde *chip) : mde(chip) { }
	bool compile(int first, int count, JitCode *code);

private:
	struct Stub
	{
		sljit_jump *enter;
		sljit_label *back;
	};

	sljit_s32 use(Held &h)
	{
		if (!h.loaded)
			op1(SLJIT_MOV32, h.reg, 0, SLJIT_MEM1(SLJIT_S0), h.home);
		h.loaded = true;
		return h.reg;
	}
	sljit_s32 set(Held &h)
	{
		h.loaded = h.dirty = true;
		return h.reg;
	}
	void op1(sljit_s32 op, sljit_s32 dst, sljit_sw dstw, sljit_s32 src, sljit_sw srcw) { sljit_emit_op1(b.c, op, dst, dstw, src, srcw); }
	void op2(sljit_s32 op, sljit_s32 dst, sljit_s32 a, sljit_s32 src, sljit_sw srcw)
	{
		sljit_emit_op2(b.c, op, dst, 0, a, 0, src, srcw);
	}
	void load(sljit_s32 reg, sljit_sw home) { op1(SLJIT_MOV32, reg, 0, SLJIT_MEM1(SLJIT_S0), home); }
	void store(sljit_sw home, sljit_s32 reg) { op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), home, reg, 0); }

	void plan(int first, int count);
	void word(const Insn &insn, int place);
	sljit_s32 operand(const Insn &insn);
	void product(const Insn &insn, sljit_s32 from);
	void lfo(const Insn &insn);
	void address(const Insn &insn);
	void accumulate(const Insn &insn, sljit_s32 from);
	void latch_phase(const Insn &insn);
	void latch_result(const Insn &insn);
	void saturate(sljit_s32 reg);
	void stubs_out();

	KorgMde *mde;
	JitBuilder b;
	Insn insns[KORG_MDE_WORDS];
	Stub stubs[2 * KORG_MDE_WORDS];
	int stub_count = 0;
	bool muted = false;
	bool acc_zero = false;
	Held acc{ SLJIT_S3, CELLW(acc), false, false };
	Held t{ SLJIT_S4, CELLW(t), false, false };
	Held memory{ SLJIT_S5, CELLW(memory), false, false };
	Held cr{ SLJIT_R3, CELLW(cr), false, false };
	Held sum{ SLJIT_R4, CELLW(sum), false, false };
	Held mod{ SLJIT_R5, CELLW(mod), false, false };
};

}

/* what of each word the piece needs, the registers all live at its end */
void Emitter::plan(int first, int count)
{
	for (int n = 0; n < count; n++)
	{
		Insn &i = insns[n];
		const int number = word_at(first + n);
		i.number = number;
		i.shape = mde->shape[number];
		i.next = mde->shape[(number + 1) & (KORG_MDE_WORDS - 1)];
		i.operand = bits(i.shape, 27, 3);
		i.mode = bits(i.shape, 40, 2);
		i.op = bits(i.next, 30, 2);
		i.latches = bits(i.next, 36, 4);
		i.product = i.shape & (FIELD_REGISTER | SHAPE_NONZERO);
		i.takes_t = bits(i.next, 35, 1);
		i.writes = !i.phases() && bits(i.next, 46, 1);
	}
	bool memory_live = true, previous_live = true;
	for (int n = count - 1; n >= 0; n--)
	{
		Insn &i = insns[n];
		const bool last = previous_live;
		i.reads_needed = !i.phases() && !i.writes && memory_live;
		i.previous_needed = i.takes_t && (last || (n + 1 < count && insns[n + 1].operand == 2));
		if (i.takes_t)
			previous_live = false;
		if (!i.phases() && !i.writes)
			memory_live = false;
		if (i.operand == 0 && i.reads_operand())
			memory_live = true;
	}
}

/* reg = clamp(reg, -2^19, 2^19 - 1), the out-of-range case out of line */
void Emitter::saturate(sljit_s32 reg)
{
	Stub &s = stubs[stub_count++];
	op2(SLJIT_ADD32, R_TEMP, reg, SLJIT_IMM, 0x80000);
	s.enter = sljit_emit_cmp(b.c, SLJIT_GREATER | SLJIT_32, R_TEMP, 0, SLJIT_IMM, 0xfffff);
	s.back = sljit_emit_label(b.c);
}

void Emitter::stubs_out()
{
	for (int n = 0; n < stub_count; n++)
	{
		sljit_set_label(stubs[n].enter, sljit_emit_label(b.c));
		op2(SLJIT_ASHR32, R_TEMP, acc.reg, SLJIT_IMM, 31);
		op2(SLJIT_XOR32, acc.reg, R_TEMP, SLJIT_IMM, 0x7ffff);
		sljit_set_label(sljit_emit_jump(b.c, SLJIT_JUMP), stubs[n].back);
	}
}

void Emitter::lfo(const Insn &insn)
{
	static constexpr int QUADRANT[4] = { 32, 64, 96, 0 };
	const int wave = bits(insn.shape, 45, 1) << 1 | bits(insn.shape, 44, 1);
	const int from = wave * (int)std::size(mde->wave[0]) + QUADRANT[bits(insn.shape, 42, 2)];
	op2(SLJIT_LSHR32, R_INDEX, use(sum), SLJIT_IMM, LFO_STEP_BITS);
	op1(SLJIT_MOV_U8, R_INDEX, 0, R_INDEX, 0);
	op2(SLJIT_SHL, R_INDEX, R_INDEX, SLJIT_IMM, 2);
	op2(SLJIT_ADD, R_INDEX, R_INDEX, SLJIT_S0, 0);
	op1(SLJIT_MOV32, R_INDEX, 0, SLJIT_MEM1(R_INDEX), CELLW(wave) + from * (sljit_sw)sizeof(int32_t));
}

/* the register the operand is in; R_INDEX where it has none of its own */
sljit_s32 Emitter::operand(const Insn &insn)
{
	switch (insn.operand)
	{
	case 0:
		return use(memory);
	case 1:
		return use(acc);
	case 2:
		if (!bits(insn.shape, 35, 1))
			return use(t);
		load(R_INDEX, CELLW(t_previous));
		return R_INDEX;
	case 3:
		lfo(insn);
		return R_INDEX;
	default:
		load(R_INDEX, CELLW_AT(bus, insn.operand & 3));
		return R_INDEX;
	}
}

void Emitter::product(const Insn &insn, sljit_s32 from)
{
	if (insn.shape & FIELD_REGISTER)
	{
		op2(SLJIT_MUL32, R_PRODUCT, from, use(cr), 0);
		if (insn.shape & FIELD_NEGATIVE)
			sljit_emit_op2(b.c, SLJIT_SUB32, R_PRODUCT, 0, SLJIT_IMM, 0, R_PRODUCT, 0);
		else
			op2(SLJIT_ADD32, R_PRODUCT, R_PRODUCT, SLJIT_IMM, 0x1ff);
	}
	else
	{
		op2(SLJIT_MUL32, R_PRODUCT, from, SLJIT_MEM1(SLJIT_S0), CELLW_AT(cell, insn.number) + (sljit_sw)offsetof(KorgMde::Cell, coefficient));
		if (insn.shape & SHAPE_ANY_SIGN)
			op2(SLJIT_ADD32, R_PRODUCT, R_PRODUCT, SLJIT_MEM1(SLJIT_S0), CELLW_AT(cell, insn.number) + (sljit_sw)offsetof(KorgMde::Cell, bias));
		else if (!(insn.shape & FIELD_NEGATIVE))
			op2(SLJIT_ADD32, R_PRODUCT, R_PRODUCT, SLJIT_IMM, 0x1ff);
	}
	op2(SLJIT_ASHR32, R_PRODUCT, R_PRODUCT, SLJIT_IMM, 9);
}

/* R_INDEX = the word's cell of the delay memory */
void Emitter::address(const Insn &insn)
{
	op2(SLJIT_ADD32, R_INDEX, R_POINTER, SLJIT_MEM1(SLJIT_S0), CELLW_AT(cell, insn.number) + (sljit_sw)offsetof(KorgMde::Cell, address));
	if (insn.mode & 1)
	{
		op2(SLJIT_ADD32, R_INDEX, R_INDEX, SLJIT_MEM1(SLJIT_S0), CELLW(base));
		op2(SLJIT_ASHR32, R_TEMP, use(mod), SLJIT_IMM, 5);
		op2(SLJIT_ADD32, R_INDEX, R_INDEX, R_TEMP, 0);
	}
	op1(SLJIT_MOV_U16, R_INDEX, 0, R_INDEX, 0);
}

/* the adder, the operand in `from` and the product in R_PRODUCT where the word has them */
void Emitter::accumulate(const Insn &insn, sljit_s32 from)
{
	if (muted)
	{
		if (!acc_zero)
			op1(SLJIT_MOV32, set(acc), 0, SLJIT_IMM, 0);
		acc_zero = true;
		return;
	}
	const bool multiplied = insn.product && from;
	sljit_s32 addend;
	switch (insn.op)
	{
	case 0:
		if (multiplied)
			op1(SLJIT_MOV32, set(acc), 0, R_PRODUCT, 0);
		else
			op1(SLJIT_MOV32, set(acc), 0, SLJIT_IMM, 0);
		return;
	case 1: addend = from; break;
	case 2: addend = use(acc); break;
	default: addend = use(t); break;
	}
	if (multiplied)
	{
		const sljit_s32 to = set(acc);
		op2(SLJIT_ADD32, to, addend, R_PRODUCT, 0);
		saturate(to);
	}
	else if (addend != acc.reg)
		op1(SLJIT_MOV32, set(acc), 0, addend, 0);
}

/* a word whose address field goes to a phase: the sum, and what the next word's latches take of it */
void Emitter::latch_phase(const Insn &insn)
{
	const sljit_sw phase = CELLW_AT(phase, insn.mode & 1);
	const sljit_s32 to = set(sum);
	load(to, phase);
	op2(SLJIT_ADD32, to, to, SLJIT_MEM1(SLJIT_S0), CELLW_AT(cell, insn.number) + (sljit_sw)offsetof(KorgMde::Cell, address));
	op2(SLJIT_AND32, to, to, SLJIT_IMM, 0xfffff);
	if ((insn.latches & 3) == 3)
	{
		const sljit_s32 c = set(cr);
		op2(SLJIT_LSHR32, c, to, SLJIT_IMM, 4);
		op2(SLJIT_AND32, c, c, SLJIT_IMM, 0x1ff);
	}
	if (insn.latches & 8)
		store(phase, to);
}

void Emitter::latch_result(const Insn &insn)
{
	if ((insn.latches & 4) && !(insn.mode & 1))
	{
		load(R_TEMP, CELLW_AT(cell, insn.number) + (sljit_sw)offsetof(KorgMde::Cell, address));
		store(CELLW(base), R_TEMP);
	}
	if (insn.latches & 2)
	{
		const sljit_s32 from = use(acc);
		op1(SLJIT_MOV32, set(mod), 0, from, 0);
		const sljit_s32 c = set(cr);
		op2(SLJIT_AND32, c, from, SLJIT_IMM, 0x1f);
		op2(SLJIT_SHL32, c, c, SLJIT_IMM, 4);
	}
	else if (insn.latches & 1)
	{
		const sljit_s32 from = use(acc);
		const sljit_s32 c = set(cr);
		op2(SLJIT_ASHR32, c, from, SLJIT_IMM, 4);
		sljit_emit_op2(b.c, SLJIT_SUB32, R_TEMP, 0, SLJIT_IMM, 0x1ff, c, 0);
		op2(SLJIT_ASHR32, R_TEMP, R_TEMP, SLJIT_IMM, 31);
		op2(SLJIT_OR32, c, c, R_TEMP, 0);
		op2(SLJIT_AND32, c, c, SLJIT_IMM, 0x1ff);
	}
	else if ((insn.latches & 4) && (insn.mode & 1))
	{
		const sljit_s32 from = use(mod);
		const sljit_s32 c = set(cr);
		op2(SLJIT_AND32, c, from, SLJIT_IMM, 0x1f);
		op2(SLJIT_SHL32, c, c, SLJIT_IMM, 4);
	}
}

void Emitter::word(const Insn &insn, int place)
{
	if (!(place % QUARTER))
	{
		load(R_TEMP, CELLW_AT(strobed, place / QUARTER));
		store(CELLW_AT(converter, place / QUARTER), R_TEMP);
	}
	const int output = bits(insn.shape, 32, 2);
	if (output != place / QUARTER)
		store(CELLW_AT(strobed, output), use(acc));
	if (insn.writes)
	{
		address(insn);
		op1(SLJIT_MOV32, SLJIT_MEM2(R_RAM, R_INDEX), 2, use(acc), 0);
	}

	if (insn.applies_sign())
		load(R_TEMP, CELLW(sign));
	sljit_s32 from = 0;
	if (insn.reads_operand())
		from = operand(insn);
	if (insn.latches_sign())
	{
		op2(SLJIT_ASHR32, R_PRODUCT, from, SLJIT_IMM, 31);
		store(CELLW(sign), R_PRODUCT);
	}
	if (insn.applies_sign() && !acc_zero)
	{
		use(acc);
		const sljit_s32 to = set(acc);
		op2(SLJIT_XOR32, to, to, R_TEMP, 0);
		op2(SLJIT_SUB32, to, to, R_TEMP, 0);
		saturate(to);
	}
	if (insn.product && !muted)
		product(insn, from);

	if (insn.phases())
		latch_phase(insn);
	else if (insn.reads_needed)
	{
		/* the operand may be in the index's register or be the word about to be replaced */
		if (!muted && insn.op == 1 && (from == R_INDEX || from == memory.reg))
		{
			accumulate(insn, from);
			address(insn);
			op1(SLJIT_MOV32, set(memory), 0, SLJIT_MEM2(R_RAM, R_INDEX), 2);
			goto accumulated;
		}
		address(insn);
		op1(SLJIT_MOV32, set(memory), 0, SLJIT_MEM2(R_RAM, R_INDEX), 2);
	}
	accumulate(insn, from);
accumulated:

	if (insn.takes_t)
	{
		const sljit_s32 result = use(acc);
		if (insn.previous_needed)
			store(CELLW(t_previous), use(t));
		op1(SLJIT_MOV32, set(t), 0, result, 0);
	}
	if (!insn.phases())
		latch_result(insn);
}

bool Emitter::compile(int first, int count, JitCode *code)
{
	muted = mde->control & 1;
	plan(first, count);
	if (!b.begin(6, 6))
		return false;
	op1(SLJIT_MOV_P, R_RAM, 0, SLJIT_MEM1(SLJIT_S0), CELLW(ram));
	load(R_POINTER, CELLW(pointer));
	for (int n = 0; n < count; n++)
		word(insns[n], first + n);
	for (Held *h : { &acc, &t, &memory, &cr, &sum, &mod })
		if (h->dirty)
			store(h->home, h->reg);
	sljit_jump *const done = stub_count ? sljit_emit_jump(b.c, SLJIT_JUMP) : nullptr;
	stubs_out();
	if (done)
		sljit_set_label(done, sljit_emit_label(b.c));
	return b.end(mde->jit, code) != nullptr;
}

static bool compile(KorgMde *mde, int first, int count, JitCode *code)
{
	mde->jit->free(code);
	mde->compiles++;
	Emitter e(mde);
	return e.compile(first, count, code);
}

#else

static bool compile(KorgMde *mde, int first, int count, JitCode *code)
{
	return false;
}

#endif

/* ---------------------------------------------------------------- the frames */

static void refresh(KorgMde *mde, int frames)
{
	if (mde->any_stale)
	{
		for (int n = 0; n < KORG_MDE_PARTS; n++)
			if (mde->stale[n])
				compile(mde, n * KORG_MDE_PART_WORDS, KORG_MDE_PART_WORDS, &mde->part[n]);
		mde->stale = {};
		mde->any_stale = false;
	}
	if (mde->whole_stale && mde->quiet >= SETTLED && compile(mde, 0, KORG_MDE_WORDS, &mde->whole))
		mde->whole_stale = false;
	if (mde->quiet < SETTLED)
		mde->quiet += frames;
}

/* the converter's three ranges of sixteen bits */
static int32_t converted(int32_t word)
{
	const int32_t magnitude = word < 0 ? ~word : word;
	const int shift = magnitude < 0x20000 ? 2 : magnitude < 0x40000 ? 3 : 4;
	return word & ~((1 << shift) - 1);
}

void KorgMde::run(const KorgBuses &in, int frames)
{
	refresh(this, frames);
	PartFn code[KORG_MDE_PARTS];
	int count = 0;
	if (!whole_stale)
		code[count++] = (PartFn)whole.entry;
	else
		for (const JitCode &p : part)
			if (p.entry)
				code[count++] = (PartFn)p.entry;

	for (int f = 0; f < frames; f++)
	{
		for (int b = 0; b < KORG_BUSES; b++)
			bus[b] = in.word[b][f];
		pointer = (pointer - 1) & 0xffff;
		for (int n = 0; n < count; n++)
			code[n](this);
		for (int b = 0; b < KORG_BUSES; b++)
			out.word[b][f] = converted(converter[KORG_BUSES - 1 - b]);
	}
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	KorgMde *mde = static_cast<KorgMde *>(user);
	/* the waves are read at it */
	if (mde->sum < 0 || mde->sum > 0xfffff)
		return false;
	mde->live = {};
	for (int number = 0; number < KORG_MDE_WORDS; number++)
		decode(mde, number);
	everything_stale(mde);
	return true;
}

void KorgMde::state(StateRegistry *reg)
{
	reg->array(1, program);
	reg->array(2, latch);
	reg->var(3, control);
	reg->block(4, ram.get(), KORG_MDE_RAM);
	reg->var(5, acc);
	reg->var(6, t);
	reg->var(7, t_previous);
	reg->var(8, memory);
	reg->var(9, cr);
	reg->var(10, mod);
	reg->var(11, base);
	reg->var(12, pointer);
	reg->array(13, phase);
	reg->var(14, sum);
	reg->var(15, sign);
	reg->array(16, strobed);
	reg->array(17, converter);
	reg->after_load(state_restored, this);
}

}
