#ifndef SCEMU_JIT_H
#define SCEMU_JIT_H

#include <cstddef>
#include <cstdint>
#include "scemu/scemu.h"
#include "sljitLir.h"

#define OFFSET_AT(T, f, i) (offsetof(T, f) + (size_t)(i) * sizeof(((T *)0)->f[0]))
#define OFFSET_AT2(T, f, i, j) (OFFSET_AT(T, f, i) + (size_t)(j) * sizeof(((T *)0)->f[0][0]))

namespace scemu::core
{

/* A compiled program: plain, so a part holding one stays plain data.  The JitAlloc that made it owns its memory. */
struct JitCode
{
	void *entry;
	size_t size;
};

/* The executable memory a board's compilers share.  Every block it generates it keeps until freed, and frees what
 * is left when it goes; a zeroed one is valid, empty and without a config. */
class JitAlloc
{
public:
	const scemu_config_t *config = nullptr;

	JitAlloc() = default;
	~JitAlloc() { free_all(); }
	JitAlloc(const JitAlloc &) = delete;
	JitAlloc &operator=(const JitAlloc &) = delete;

	void init(const scemu_config_t *cfg) { config = cfg; }
	/* the compiler's code, kept; nullptr when it could not be generated */
	void *generate(sljit_compiler *c);
	/* code from generate, freed */
	void free_code(void *code);
	/* a program's code freed and the handle emptied */
	void free(JitCode *code);
	/* every block still kept, freed */
	void free_all();

private:
	bool keep(void *code);
	void drop(void *code);
	/* sljit carries the allocator's data as void *; scemu_exec_alloc and scemu_exec_free only read it */
	void *allocator_data() const { return const_cast<scemu_config_t *>(config); }

	void **live_ = nullptr;
	uint32_t live_size_ = 0, live_count_ = 0, live_used_ = 0;
};

/* The allocator hooks sljit calls when the integrator supplies executable memory. */
void *scemu_exec_alloc(size_t size, void *allocator_data);
void scemu_exec_free(void *block, void *allocator_data);

/* The emitters' shared shape: a function of one pointer argument, the
 * device struct in S0, with 32-bit words addressed off it. */
class JitBuilder
{
public:
	sljit_compiler *c;
	bool failed;

	bool begin(int scratches, int saveds);
	void *end(JitAlloc *a, JitCode *code);

	void load_s32(sljit_s32 reg, size_t offset);
	void store_s32(sljit_s32 reg, size_t offset);
	void load_imm(sljit_s32 reg, sljit_sw value);
	/* reg = clamp(reg, -2^23, 2^23 - 1) */
	void clamp24(sljit_s32 reg, sljit_s32 tmp);
	/* reg = (reg * coefficient + 4096) >> 13, the XP's multiply */
	void product(sljit_s32 reg, sljit_s32 coefficient);
	void call1(void (*fn)(void *), sljit_s32 arg);
};

/* A value that compiled code keeps in a register along a straight run, and its home in memory.  The compiler tracks,
 * as it emits, whether the register holds the value and whether the home is behind it: a read loads once, a write
 * only marks, and the code that leaves the run stores what is behind.  Where the target has no register to spare
 * (`reg` zero) the value stays in its home.  With no compiler the functions only track. */
struct JitHeld
{
	sljit_s32 reg;
	sljit_s32 base;
	sljit_sw offset;
	sljit_s32 load, store;
	bool held, dirty;

	/* the register to read the value from: its own, loaded if it was not, or `temp` loaded from the home */
	sljit_s32 read(sljit_compiler *c, sljit_s32 temp);
	/* the value becomes the operand's, which `load` moves as it moves the home */
	void write(sljit_compiler *c, sljit_s32 src, sljit_sw srcw);
	/* the home brought up to date; the tracking is left as it was, for a path that leaves while another goes on */
	void flush(sljit_compiler *c) const;
	void forget() { held = dirty = false; }
};

#define JIT_DEVICE SLJIT_S0
#define JIT_WORD(offset) SLJIT_MEM1(JIT_DEVICE), (sljit_sw)(offset)

}

#endif
