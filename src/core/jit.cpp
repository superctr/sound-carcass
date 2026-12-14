#include <cstdlib>
#include "core/jit.h"

namespace scemu::core
{

/* ---------------------------------------------------------------- the code a board keeps */

/* an open-addressed set of code pointers: empty slots are null, freed ones the tombstone */
static void *const TOMBSTONE = (void *)1;

static uint32_t slot_of(const void *code, uint32_t size)
{
	uint64_t h = (uint64_t)(uintptr_t)code * 0x9e3779b97f4a7c15ull;
	return (uint32_t)(h >> 32) & (size - 1);
}

bool JitAlloc::keep(void *code)
{
	if ((live_used_ + 1) * 4 > live_size_ * 3)
	{
		const uint32_t size = live_size_ ? (live_count_ * 4 > live_size_ ? live_size_ * 2 : live_size_) : 256;
		void **table = static_cast<void **>(calloc(size, sizeof(void *)));
		if (!table)
			return false;
		for (uint32_t n = 0; n < live_size_; n++)
			if (live_[n] && live_[n] != TOMBSTONE)
			{
				uint32_t k = slot_of(live_[n], size);
				while (table[k])
					k = (k + 1) & (size - 1);
				table[k] = live_[n];
			}
		::free(live_);
		live_ = table;
		live_size_ = size;
		live_used_ = live_count_;
	}
	uint32_t k = slot_of(code, live_size_);
	while (live_[k] && live_[k] != TOMBSTONE)
		k = (k + 1) & (live_size_ - 1);
	if (!live_[k])
		live_used_++;
	live_[k] = code;
	live_count_++;
	return true;
}

void JitAlloc::drop(void *code)
{
	if (!live_size_)
		return;
	uint32_t k = slot_of(code, live_size_);
	while (live_[k])
	{
		if (live_[k] == code)
		{
			live_[k] = TOMBSTONE;
			live_count_--;
			return;
		}
		k = (k + 1) & (live_size_ - 1);
	}
}

void *JitAlloc::generate(sljit_compiler *c)
{
	void *code = sljit_generate_code(c, 0, allocator_data());
	if (code && !keep(code))
	{
		sljit_free_code(code, allocator_data());
		return nullptr;
	}
	return code;
}

void JitAlloc::free_code(void *code)
{
	if (!code)
		return;
	drop(code);
	sljit_free_code(code, allocator_data());
}

void JitAlloc::free(JitCode *code)
{
	free_code(code->entry);
	code->entry = nullptr;
	code->size = 0;
}

void JitAlloc::free_all()
{
	for (uint32_t n = 0; n < live_size_; n++)
		if (live_[n] && live_[n] != TOMBSTONE)
			sljit_free_code(live_[n], allocator_data());
	::free(live_);
	live_ = nullptr;
	live_size_ = live_count_ = live_used_ = 0;
}

void *scemu_exec_alloc(size_t size, void *allocator_data)
{
	const scemu_config_t *config = static_cast<const scemu_config_t *>(allocator_data);
	if (!config || !config->exec_alloc)
		return nullptr;
	return config->exec_alloc(size, config->user);
}

void scemu_exec_free(void *block, void *allocator_data)
{
	const scemu_config_t *config = static_cast<const scemu_config_t *>(allocator_data);
	if (config && config->exec_free)
		config->exec_free(block, config->user);
}

/* ---------------------------------------------------------------- the emitters' builder */

bool JitBuilder::begin(int scratches, int saveds)
{
	failed = false;
	c = sljit_create_compiler(nullptr);
	if (!c)
	{
		failed = true;
		return false;
	}
	sljit_emit_enter(c, 0, SLJIT_ARGS1V(P), scratches, saveds, 0);
	return true;
}

void *JitBuilder::end(JitAlloc *a, JitCode *code)
{
	void *entry = nullptr;
	if (!failed)
	{
		sljit_emit_return_void(c);
		entry = a->generate(c);
	}
	if (c)
	{
		if (entry)
			code->size = sljit_get_generated_code_size(c);
		sljit_free_compiler(c);
	}
	c = nullptr;
	code->entry = entry;
	if (!entry)
		code->size = 0;
	return entry;
}

void JitBuilder::load_s32(sljit_s32 reg, size_t offset)
{
	sljit_emit_op1(c, SLJIT_MOV_S32, reg, 0, JIT_WORD(offset));
}

void JitBuilder::store_s32(sljit_s32 reg, size_t offset)
{
	sljit_emit_op1(c, SLJIT_MOV32, JIT_WORD(offset), reg, 0);
}

void JitBuilder::load_imm(sljit_s32 reg, sljit_sw value)
{
	sljit_emit_op1(c, SLJIT_MOV, reg, 0, SLJIT_IMM, value);
}

void JitBuilder::clamp24(sljit_s32 reg, sljit_s32 tmp)
{
	sljit_jump *below, *above, *done;
	sljit_label *saturate;
	sljit_emit_op1(c, SLJIT_MOV, tmp, 0, SLJIT_IMM, -0x800000);
	below = sljit_emit_cmp(c, SLJIT_SIG_LESS, reg, 0, tmp, 0);
	sljit_emit_op1(c, SLJIT_MOV, tmp, 0, SLJIT_IMM, 0x7fffff);
	above = sljit_emit_cmp(c, SLJIT_SIG_GREATER, reg, 0, tmp, 0);
	done = sljit_emit_jump(c, SLJIT_JUMP);
	saturate = sljit_emit_label(c);
	sljit_set_label(below, saturate);
	sljit_set_label(above, saturate);
	sljit_emit_op1(c, SLJIT_MOV, reg, 0, tmp, 0);
	sljit_set_label(done, sljit_emit_label(c));
}

void JitBuilder::product(sljit_s32 reg, sljit_s32 coefficient)
{
	sljit_emit_op2(c, SLJIT_MUL, reg, 0, reg, 0, coefficient, 0);
	sljit_emit_op2(c, SLJIT_ADD, reg, 0, reg, 0, SLJIT_IMM, 0x1000);
	sljit_emit_op2(c, SLJIT_ASHR, reg, 0, reg, 0, SLJIT_IMM, 13);
}

sljit_s32 JitHeld::read(sljit_compiler *c, sljit_s32 temp)
{
	if (!reg)
	{
		if (c)
			sljit_emit_op1(c, load, temp, 0, base, offset);
		return temp;
	}
	if (!held && c)
		sljit_emit_op1(c, load, reg, 0, base, offset);
	held = true;
	return reg;
}

void JitHeld::write(sljit_compiler *c, sljit_s32 src, sljit_sw srcw)
{
	if (!reg)
	{
		if (c)
			sljit_emit_op1(c, store, base, offset, src, srcw);
		return;
	}
	if (c)
		sljit_emit_op1(c, load, reg, 0, src, srcw);
	held = dirty = true;
}

void JitHeld::flush(sljit_compiler *c) const
{
	if (c && reg && held && dirty)
		sljit_emit_op1(c, store, base, offset, reg, 0);
}

void JitBuilder::call1(void (*fn)(void *), sljit_s32 arg)
{
	if (arg != SLJIT_R0)
		sljit_emit_op1(c, SLJIT_MOV, SLJIT_R0, 0, arg, 0);
	sljit_emit_icall(c, SLJIT_CALL, SLJIT_ARGS1V(P), SLJIT_IMM, SLJIT_FUNC_ADDR(fn));
}

}
