#include <algorithm>
#include <cstdlib>
#include <memory>
#include <new>
#include <cstring>
#include <cstddef>
#include "cpu/sh2_jit.h"
#include "core/jit.h"

namespace scemu::cpu
{
using namespace scemu::core;


#if SLJIT_64BIT_ARCHITECTURE

constexpr uint32_t SR_T = 0x00000001u;
constexpr uint32_t SR_S = 0x00000002u;
constexpr uint32_t SR_Q = 0x00000100u;
constexpr uint32_t SR_M = 0x00000200u;
constexpr uint32_t SR_MASK = 0x000003f3u;

constexpr int BLOCK_MAX_INSNS = 64;
constexpr int SLOT_CHUNK = 1024;
/* what the cache holds before it is thrown away and built again: the firmware
   settles well inside this, a run that has left the firmware does not */
constexpr uint32_t CACHE_CODE_MAX = 128u << 20;
constexpr uint32_t CACHE_BLOCK_MAX = 262144u;
constexpr int PAGE_SHIFT = 16;
constexpr uint32_t PAGE_SIZE = 1u << PAGE_SHIFT;
constexpr uint32_t PAGE_COUNT = 1u << (32 - PAGE_SHIFT);

typedef sljit_sw (SLJIT_FUNC *block_fn)(Sh2 *cpu, sljit_sw pending, sljit_sw limit);

namespace
{
typedef struct slot
{
	void *target;
	slot *next;
	uint32_t key;
} slot_t;
}

constexpr uint32_t SLOT_HEADS = 65536u;

namespace
{
typedef struct slot_chunk
{
	slot_t slots[SLOT_CHUNK];
	std::unique_ptr<slot_chunk> next;
	uint32_t used;
} slot_chunk_t;
}

/* the bodies indirect branches go to, by target address */
constexpr uint32_t IND_SIZE = 4096u;

namespace
{
typedef struct ind
{
	uint32_t key;
	void *body;
} ind_t;
}

namespace
{
typedef struct block
{
	uint32_t key;
	bool ram;
	block_fn fn;
	void *body;
	/* where the slots of the watched key lead: to the dispatcher when an idle turn could be skipped */
	void *watch_entry;
	void *code;
	size_t size;
} block_t;
}

struct ZeroedFree
{
	void operator()(uint8_t *p) const { free(p); }
};

struct sh2_jit
{
	JitAlloc *alloc;
	std::unique_ptr<block_t[]> table;
	uint32_t table_size;
	uint32_t count;
	size_t code_size;
	std::unique_ptr<slot_chunk_t> chunks;
	std::unique_ptr<slot_t *[]> heads;
	void *exit_code;
	void *exit_body;
	std::unique_ptr<ind_t[]> ind;
	std::unique_ptr<uint8_t *[]> rd;
	std::unique_ptr<uint8_t *[]> wr;
	std::unique_ptr<uint8_t[], ZeroedFree> map;
	std::unique_ptr<uint8_t[]> map_page;
	std::unique_ptr<uint32_t[]> map_list;
	uint32_t map_pages;
	bool ram_code;
	bool translating_ram;
	uint32_t limit_base;
	/* the idle probe's watched turn: its pc, whose block every slot reaches through a check of the time left
	 * against the turn's length, leaving for the dispatcher where a turn could be skipped; KEY_NONE when none */
	uint32_t watch;
	uint32_t watch_len;
	uint64_t stat_blocks_run;
	uint64_t stat_fallbacks;
	uint64_t stat_interrupts;
	uint64_t stat_flushes;
	uint64_t stat_drops;
	uint64_t stat_dropped;
};

constexpr uint32_t KEY_NONE = 0xffffffffu;
/* events the watched turn may go without coming round before it is given up */
constexpr uint32_t IDLE_QUIET = 256;

/* ------------------------------------------------------------------ */
/* the dispatcher                                                     */
/* ------------------------------------------------------------------ */

static bool irq_waiting(const Sh2 *cpu)
{
	return cpu->nmi_pending
		|| (cpu->pending[0] | cpu->pending[1] | cpu->pending[2] | cpu->pending[3] | cpu->pending[4]) != 0
		|| (cpu->isr & (cpu->model ? 0xffu : 0xf3u)) != 0;
}

static void recompute(Sh2 *cpu)
{
	int level;
	uint32_t h = cpu->tick_horizon();
	uint64_t left = cpu->jit_deadline > cpu->cycles ? cpu->jit_deadline - cpu->cycles : 0;
	cpu->jit_resync = false;
	cpu->irq_ready = irq_waiting(cpu) && cpu->irq_select(&level) >= 0;
	if (left < h)
		h = left;
	cpu->jit->limit_base = h;
	cpu->jit_limit = cpu->irq_ready ? 0 : h;
}

static void tick_now(Sh2 *cpu)
{
	uint32_t p = cpu->jit_pending;
	if (p)
	{
		cpu->jit_pending = 0;
		cpu->cycles += p;
		cpu->peripherals_tick(p);
	}
}

static void flush(Sh2 *cpu)
{
	tick_now(cpu);
	recompute(cpu);
}

static void quick_irq(Sh2 *cpu)
{
	int level;
	cpu->irq_ready = irq_waiting(cpu) && cpu->irq_select(&level) >= 0;
	cpu->jit_limit = cpu->irq_ready ? 0 : cpu->jit->limit_base;
}

/* one interpreted instruction, a delayed branch together with its slot */
static void interpret(Sh2 *cpu)
{
	int cyc;
	flush(cpu);
	const int states = cpu->fetch_states[(cpu->pc >> 24) & 7];
	cpu->bus_extra = 0;
	cyc = cpu->exec_one();
	if (cpu->delay)
		cyc += cpu->exec_one();
	if (cyc < 1)
		cyc = 1;
	if (states)
		cyc *= states;
	cyc += cpu->bus_extra;
	cpu->jit_pending = cyc;
	recompute(cpu);
}

static void fallback(Sh2 *cpu)
{
	interpret(cpu);
	cpu->jit->stat_fallbacks++;
}

static block_t *lookup(sh2_jit *j, uint32_t key)
{
	uint32_t i = (key * 2654435761u) >> 8;
	for (;;)
	{
		block_t *b = &j->table[i & (j->table_size - 1)];
		if (b->key == key || b->key == KEY_NONE)
			return b;
		i++;
	}
}

static bool grow(sh2_jit *j)
{
	uint32_t n = j->table_size * 2, i;
	std::unique_ptr<block_t[]> t(new (std::nothrow) block_t[n]);
	uint32_t old_size = j->table_size;
	if (!t)
		return false;
	for (i = 0; i < n; i++)
		t[i].key = KEY_NONE;
	std::unique_ptr<block_t[]> old = std::move(j->table);
	j->table = std::move(t);
	j->table_size = n;
	for (i = 0; i < old_size; i++)
		if (old[i].key != KEY_NONE)
			*lookup(j, old[i].key) = old[i];
	return true;
}

static block_t *translate(Sh2 *cpu, uint32_t key);
static void drop_ram(Sh2 *cpu);
static bool ram_key(const Sh2 *cpu, uint32_t key);

/* the watched turn's pc reaches the dispatcher wherever the code comes to it */
static block_t *translate_block(Sh2 *cpu, uint32_t key);
static bool untranslated(const Sh2 *cpu, uint16_t op);

static void watch(Sh2 *cpu, uint32_t pc)
{
	sh2_jit *j = cpu->jit.get();
	ind_t *in = &j->ind[(pc >> 1) & (IND_SIZE - 1)];
	j->watch = pc;
	j->watch_len = (uint32_t)cpu->idle.watch_len();
	for (slot_t *s = j->heads[(pc * 2654435761u) >> 16]; s; s = s->next)
		if (s->key == pc)
			s->target = j->exit_body;
	if (in->key == pc)
	{
		in->key = KEY_NONE;
		in->body = j->exit_body;
	}
	block_t *b = lookup(j, pc);
	if (b->key == pc && b->fn)
	{
		j->alloc->free_code(b->code);
		j->code_size -= b->size;
		j->count--;
		translate_block(cpu, pc);
	}
}

static void unwatch_slots(sh2_jit *j)
{
	const uint32_t pc = j->watch;
	if (pc == KEY_NONE)
		return;
	j->watch = KEY_NONE;
	const block_t *b = lookup(j, pc);
	if (b->key == pc && b->body)
		for (slot_t *s = j->heads[(pc * 2654435761u) >> 16]; s; s = s->next)
			if (s->key == pc)
				s->target = b->body;
}

static void unwatch(Sh2 *cpu)
{
	cpu->idle.unwatch();
	unwatch_slots(cpu->jit.get());
}

static void idle_arm(Sh2 *cpu)
{
	if (cpu->idle.on() || cpu->idle.watching())
		return;
	cpu->idle.arm();
	cpu->idle_last = cpu->pc;
}

/* the probe and the watch where the dispatcher is about to run the instruction at pc: true when the probe ran it */
static bool jit_idle_point(Sh2 *cpu)
{
	core::IdleProbe::Turn turn;
	bool skip = false;
	if (cpu->irq_hold)
	{
		cpu->idle.stop();
		return false;
	}
	if (cpu->pc == cpu->idle_resume)
	{
		cpu->idle_resume = 1;
		idle_arm(cpu);
	}
	if (cpu->idle.on())
	{
		if (cpu->pc - cpu->idle_last > 4 && cpu->idle_visit(cpu->cycles + cpu->jit_pending, &turn))
		{
			unwatch_slots(cpu->jit.get());
			watch(cpu, cpu->idle.watch_pc());
			skip = true;
		}
	}
	else if (cpu->idle.watching() && cpu->pc == cpu->idle.watch_pc()
		 && cpu->jit_limit > cpu->jit_pending + cpu->idle.watch_len())
	{
		const core::IdleProbe::Check c = cpu->idle_check(&turn);
		skip = c == core::IdleProbe::Check::match;
		if (c == core::IdleProbe::Check::changed)
		{
			unwatch(cpu);
			cpu->idle.arm(true);
			cpu->idle_last = cpu->pc;
		}
	}
	if (skip)
	{
		const uint32_t room = cpu->jit_limit > cpu->jit_pending ? cpu->jit_limit - cpu->jit_pending : 0;
		const uint64_t n = core::IdleProbe::turns(room, turn.cycles);
		cpu->idle_quiet = 0;
		cpu->jit_pending += (uint32_t)(n * turn.cycles);
		if (!cpu->idle.worth(n))
		{
			unwatch(cpu);
			cpu->idle.fail();
		}
		return false;
	}
	if (!cpu->idle.on())
		return false;
	cpu->idle_last = cpu->pc;
	cpu->idle.step();
	uint16_t op;
	if (!cpu->idle_peek16(cpu->pc, &op) || untranslated(cpu, op))
		fallback(cpu);
	else
		interpret(cpu);
	return true;
}

int Sh2::jit_run(int budget)
{
	sh2_jit *j = jit.get();
	uint64_t start = cycles;

	jit_pending = 0;
	jit_deadline = start + (uint64_t)budget;
	recompute(this);
	if (j->watch != KEY_NONE && !idle.watching())
		unwatch(this);
	idle_arm(this);

	for (;;)
	{
		if (cycles + jit_pending >= jit_deadline)
			break;
		if (jit_pending >= j->limit_base)
		{
			flush(this);
			j->stat_flushes++;
			idle.sync();
			if (idle.watching() && ++idle_quiet > IDLE_QUIET)
				unwatch(this);
			idle_arm(this);
		}
		else
			quick_irq(this);

		if (delay)
		{
			fallback(this);
			continue;
		}

		if (irq_ready && !irq_hold)
		{
			int level;
			int vector = irq_select(&level);
			flush(this);
			take_interrupt(vector, level);
			jit_pending = int_cycles;
			recompute(this);
			j->stat_interrupts++;
			continue;
		}

		if (sleeping)
		{
			uint32_t n = jit_limit > jit_pending ? jit_limit - jit_pending : 1;
			jit_pending += n;
			continue;
		}

		if ((idle.on() || pc == idle_resume || (idle.watching() && pc == idle.watch_pc())) && jit_idle_point(this))
			continue;

		{
			block_t *b;
			if (j->count >= CACHE_BLOCK_MAX || j->code_size >= CACHE_CODE_MAX)
				jit_flush();
			if (code_dirty)
			{
				drop_ram(this);
				quick_irq(this);
			}
			b = lookup(j, pc);
			if (b->key == KEY_NONE)
			{
				if (!j->ram_code && ram_key(this, pc))
				{
					jit_flush();
					j->ram_code = true;
				}
				b = translate(this, pc);
			}
			if (irq_hold)
			{
				if (b && b->fn)
				{
					irq_hold = false;
					jit_pending = (uint32_t)b->fn(this, jit_pending, jit_limit);
					j->stat_blocks_run++;
				}
				else
					fallback(this);
			}
			else if (b && b->fn)
			{
				if (pc != j->watch)
				{
					ind_t *in = &j->ind[(pc >> 1) & (IND_SIZE - 1)];
					in->key = pc;
					in->body = b->body;
				}
				jit_pending = (uint32_t)b->fn(this, jit_pending, jit_limit);
				j->stat_blocks_run++;
			}
			else
				fallback(this);
		}
	}

	tick_now(this);
	return cycles - start;
}

/* ------------------------------------------------------------------ */
/* helpers the translated code calls                                  */
/* ------------------------------------------------------------------ */

/* a write the core made to memory that holds translated code ends the block at the next boundary */
static void settle(Sh2 *cpu)
{
	recompute(cpu);
	if (cpu->code_dirty)
		cpu->jit_limit = 0;
}

/* the on-chip registers see the peripherals brought up to date; memory and the
 * board's devices are reached with the cycles still held, since nothing the
 * peripherals do before the next event can be seen there, and a pin the board
 * changes during the access brings them up to date first */
static bool io_addr(const Sh2 *cpu, uint32_t addr)
{
	if (cpu->model == SH2_MODEL_SH7709)
		return addr >= 0xe0000000u || (addr & 0x1c000000u) == 0x04000000u;
	addr &= cpu->amask;
	if (cpu->model == SH2_MODEL_SH7034 && addr - SH7034_IO_BASE < SH7034_IO_SIZE)
		return true;
	return addr >= SH2_IO_BASE;
}

static uint32_t before_access(Sh2 *cpu)
{
	const uint32_t p = cpu->jit_pending;
	cpu->cycles += p;
	cpu->jit_ahead = true;
	return p;
}

static void after_access(Sh2 *cpu, uint32_t p)
{
	cpu->jit_ahead = false;
	if (cpu->jit_pending)
		cpu->cycles -= p;
	if (cpu->jit_resync)
		recompute(cpu);
}

static sljit_sw SLJIT_FUNC hread8(Sh2 *cpu, sljit_sw addr)
{
	uint8_t v;
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		v = cpu->mem_read8(addr);
		after_access(cpu, p);
		return v;
	}
	tick_now(cpu);
	v = cpu->mem_read8(addr);
	recompute(cpu);
	return v;
}

static sljit_sw SLJIT_FUNC hread16(Sh2 *cpu, sljit_sw addr)
{
	uint16_t v;
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		v = cpu->mem_read16(addr);
		after_access(cpu, p);
		return v;
	}
	tick_now(cpu);
	v = cpu->mem_read16(addr);
	recompute(cpu);
	return v;
}

static sljit_sw SLJIT_FUNC hread32(Sh2 *cpu, sljit_sw addr)
{
	uint32_t v;
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		v = cpu->mem_read32(addr);
		after_access(cpu, p);
		return v;
	}
	tick_now(cpu);
	v = cpu->mem_read32(addr);
	recompute(cpu);
	return v;
}

static void SLJIT_FUNC hwrite8(Sh2 *cpu, sljit_sw addr, sljit_sw data)
{
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		cpu->mem_write8(addr, data);
		after_access(cpu, p);
		if (cpu->code_dirty)
			cpu->jit_limit = 0;
		return;
	}
	tick_now(cpu);
	cpu->mem_write8(addr, data);
	settle(cpu);
}

static void SLJIT_FUNC hwrite16(Sh2 *cpu, sljit_sw addr, sljit_sw data)
{
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		cpu->mem_write16(addr, data);
		after_access(cpu, p);
		if (cpu->code_dirty)
			cpu->jit_limit = 0;
		return;
	}
	tick_now(cpu);
	cpu->mem_write16(addr, data);
	settle(cpu);
}

static void SLJIT_FUNC hwrite32(Sh2 *cpu, sljit_sw addr, sljit_sw data)
{
	if (!io_addr(cpu, addr))
	{
		const uint32_t p = before_access(cpu);
		cpu->mem_write32(addr, data);
		after_access(cpu, p);
		if (cpu->code_dirty)
			cpu->jit_limit = 0;
		return;
	}
	tick_now(cpu);
	cpu->mem_write32(addr, data);
	settle(cpu);
}

static void SLJIT_FUNC hfallback(Sh2 *cpu)
{
	fallback(cpu);
}

static void SLJIT_FUNC hmacl(Sh2 *cpu, sljit_sw a, sljit_sw b)
{
	cpu->mac_l(a, b);
}

static void SLJIT_FUNC hmacw(Sh2 *cpu, sljit_sw a, sljit_sw b)
{
	cpu->mac_w(a, b);
}

static void SLJIT_FUNC hdiv1(Sh2 *cpu, sljit_sw m, sljit_sw n)
{
	cpu->div1(m, n);
}

/* ------------------------------------------------------------------ */
/* the regions the translator reads directly                          */
/* ------------------------------------------------------------------ */

static const Sh2::Region *region_of(const Sh2 *cpu, uint32_t addr, uint32_t len)
{
	int i;
	addr &= cpu->amask;
	if (addr >= SH2_IO_BASE)
		return nullptr;
	for (i = 0; i < cpu->region_count; i++)
	{
		const Sh2::Region *r = &cpu->regions[i];
		uint32_t off = addr - r->base;
		if (off < r->size && (uint64_t)off + len <= r->size)
			return r;
	}
	return nullptr;
}

static bool ram_key(const Sh2 *cpu, uint32_t key)
{
	const Sh2::Region *r = region_of(cpu, key & ~1u & cpu->amask, 2);
	return r && r->writable;
}

static void mark_code(const Sh2 *cpu, uint32_t addr)
{
	sh2_jit *j = cpu->jit.get();
	uint32_t page = addr >> PAGE_SHIFT;
	j->map[addr >> SH2_CODE_SHIFT] = 1;
	if (!j->map_page[page])
	{
		j->map_page[page] = 1;
		j->map_list[j->map_pages++] = page;
	}
}

static void clear_marks(sh2_jit *j)
{
	uint32_t n;
	for (n = 0; n < j->map_pages; n++)
	{
		uint32_t page = j->map_list[n];
		memset(j->map.get() + ((size_t)page << (PAGE_SHIFT - SH2_CODE_SHIFT)), 0, (size_t)1 << (PAGE_SHIFT - SH2_CODE_SHIFT));
		j->map_page[page] = 0;
	}
	j->map_pages = 0;
}

static bool fetch_code(const Sh2 *cpu, uint32_t addr, uint16_t *out)
{
	const Sh2::Region *r;
	const uint8_t *p;
	addr &= ~1u & cpu->amask;
	r = region_of(cpu, addr, 2);
	if (!r)
		return false;
	if (r->writable)
	{
		if (!cpu->jit->ram_code)
			return false;
		mark_code(cpu, addr);
		cpu->jit->translating_ram = true;
	}
	p = r->data + (addr - r->base);
	*out = (p[0] << 8) | p[1];
	return true;
}

static bool fetch_const(const Sh2 *cpu, uint32_t addr, int width, uint32_t *out)
{
	const Sh2::Region *r;
	const uint8_t *p;
	addr &= ~(uint32_t)(width - 1) & cpu->amask;
	r = region_of(cpu, addr, width);
	if (!r)
		return false;
	if (r->writable)
	{
		if (!cpu->jit->translating_ram)
			return false;
		mark_code(cpu, addr);
	}
	p = r->data + (addr - r->base);
	if (width == 2)
		*out = (p[0] << 8) | p[1];
	else
		*out = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
	return true;
}

/* ------------------------------------------------------------------ */
/* decoding                                                           */
/* ------------------------------------------------------------------ */

enum
{
	CLS_NORMAL = 0,
	CLS_BRANCH,
	CLS_COND,
	CLS_SR,
	CLS_NONE
};

static bool op_valid(uint16_t op)
{
	int low = op & 15, hi = (op >> 4) & 3;
	switch (op >> 12)
	{
	case 0x0:
		if (low < 2)
			return false;
		if (low == 2)
			return hi < 3;
		if (low == 3)
			return hi == 0 || hi == 2;
		if (low >= 8 && low <= 11)
			return hi < 3;
		return true;
	case 0x2:
		return low != 3;
	case 0x3:
		return low != 1 && low != 9;
	case 0x4:
		if (hi == 3)
			return low == 15;
		if (low == 12 || low == 13)
			return false;
		return !(hi == 1 && low == 4);
	case 0x8:
		switch ((op >> 8) & 15)
		{
		case 2: case 3: case 6: case 7: case 10: case 12: case 14: return false;
		default: return true;
		}
	default:
		return true;
	}
}

static int op_class(uint16_t op)
{
	if (!op_valid(op))
		return CLS_NONE;
	switch (op >> 12)
	{
	case 0x0:
		switch (op & 0x3f)
		{
		case 0x03: case 0x23: case 0x0b: case 0x2b: return CLS_BRANCH;
		case 0x1b: return CLS_NONE;
		default: return CLS_NORMAL;
		}
	case 0x4:
		switch (op & 0x3f)
		{
		case 0x0b: case 0x2b: return CLS_BRANCH;
		case 0x07: case 0x0e: return CLS_SR;
		default: return CLS_NORMAL;
		}
	case 0x8:
		switch ((op >> 8) & 15)
		{
		case 9: case 11: case 13: case 15: return CLS_COND;
		default: return CLS_NORMAL;
		}
	case 0xa: case 0xb:
		return CLS_BRANCH;
	case 0xc:
		return ((op >> 8) & 15) == 3 ? CLS_NONE : CLS_NORMAL;
	default:
		return CLS_NORMAL;
	}
}

/* the SH-3's own encodings in the 0000, 0100 and 1100 groups, which the SH-2's
 * decoding reads otherwise */
static bool sh3_own(uint16_t op)
{
	const int m = (op >> 4) & 15;
	switch (op >> 12)
	{
	case 0x0:
		switch (op & 15)
		{
		case 2: case 8: case 9: case 10: return m >= 3;
		case 3: return m != 0 && m != 2;
		case 11: return m >= 2;
		default: return false;
		}
	case 0x4:
		switch (op & 15)
		{
		case 12: case 13: return true;
		case 15: return false;
		case 7: case 14: return m == 0 || m >= 3;
		default: return m >= 3;
		}
	case 0xc:
		return ((op >> 8) & 15) == 3;
	default:
		return false;
	}
}

/* of those, what is translated: the rest (RTE, the SR loads, TRAPA and the
 * illegal ones) goes to the interpreter */
static bool sh3_translated(uint16_t op)
{
	const int m = (op >> 4) & 15;
	switch (op >> 12)
	{
	case 0x0:
		switch (op & 15)
		{
		case 2: return m == 3 || m == 4 || m >= 8;
		case 3: return m == 8;
		case 8: return m >= 3 && m <= 5;
		default: return false;
		}
	case 0x4:
		switch (op & 15)
		{
		case 12: case 13: return true;
		case 3: case 7: case 14: return m == 3 || m == 4 || m >= 8;
		default: return false;
		}
	default:
		return false;
	}
}

static int cls_of(const Sh2 *cpu, uint16_t op)
{
	if (cpu->model == SH2_MODEL_SH7709 && sh3_own(op))
		return sh3_translated(op) ? CLS_NORMAL : CLS_NONE;
	return op_class(op);
}

/* an instruction the translator hands to the interpreter */
static bool untranslated(const Sh2 *cpu, uint16_t op)
{
	return cls_of(cpu, op) == CLS_NONE;
}

/* the value cpu->pc carries while the instruction runs */
static bool op_uses_pc(uint16_t op)
{
	switch (op >> 12)
	{
	case 0x0:
		return (op & 0x3f) == 0x03 || (op & 0x3f) == 0x23;
	case 0x4:
		return (op & 0x3f) == 0x0b;
	case 0x8:
		switch ((op >> 8) & 15)
		{
		case 9: case 11: case 13: case 15: return true;
		default: return false;
		}
	case 0x9: case 0xa: case 0xb: case 0xd:
		return true;
	case 0xc:
		return ((op >> 8) & 15) == 3 || ((op >> 8) & 15) == 7;
	default:
		return false;
	}
}

static int cycles_0000(uint16_t op)
{
	switch (op & 0x3f)
	{
	case 0x07: case 0x17: case 0x27: case 0x37: return 2;
	case 0x0f: case 0x1f: case 0x2f: case 0x3f: return 3;
	default: return 1;
	}
}

static int cycles_0100(uint16_t op)
{
	switch (op & 0x3f)
	{
	case 0x03: case 0x13: case 0x23: return 2;
	case 0x07: case 0x17: case 0x27: return 3;
	case 0x1b: return 4;
	case 0x0f: case 0x1f: case 0x2f: case 0x3f: return 3;
	default: return 1;
	}
}

static int op_cycles(uint16_t op);

static int cyc_of(const Sh2 *cpu, uint16_t op)
{
	if (cpu->model == SH2_MODEL_SH7709 && sh3_own(op))
		return (op & 0xf08f) == 0x4083 ? 2 : 1;
	return op_cycles(op);
}

static int op_cycles(uint16_t op)
{
	switch (op >> 12)
	{
	case 0x0: return cycles_0000(op);
	case 0x3: return (op & 15) == 5 || (op & 15) == 13 ? 2 : 1;
	case 0x4: return cycles_0100(op);
	case 0xc:
		switch ((op >> 8) & 15)
		{
		case 12: case 13: case 14: case 15: return 3;
		default: return 1;
		}
	default: return 1;
	}
}

/* ------------------------------------------------------------------ */
/* emission                                                           */
/* ------------------------------------------------------------------ */

#define CPU SLJIT_S0
#define PENDING SLJIT_S1
#define LIMIT SLJIT_S2
#define ADDR SLJIT_S3
#define VAL SLJIT_S4
#define VAL2 SLJIT_S5

#define CELL(field) SLJIT_MEM1(CPU), (sljit_sw)offsetof(Sh2, field)
#define RN(n) SLJIT_MEM1(CPU), (sljit_sw)(offsetof(Sh2, r) + 4 * (n))

namespace
{
typedef struct exit_site
{
	sljit_jump *jump;
	uint32_t pc;
	bool hold;
} exit_site_t;
}

namespace
{
typedef struct emitter
{
	sljit_compiler *c;
	sh2_jit *j;
	Sh2 *cpu;
	exit_site_t exits[BLOCK_MAX_INSNS * 4 + 8];
	int exit_count;
	sljit_jump *rets[BLOCK_MAX_INSNS * 4 + 8];
	int ret_count;
	bool failed;
	bool hold;
	int states;
} emitter_t;
}

static void op1(emitter_t *e, sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 s, sljit_sw sw)
{
	sljit_emit_op1(e->c, op, d, dw, s, sw);
}

static void op2(emitter_t *e, sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 a, sljit_sw aw, sljit_s32 b, sljit_sw bw)
{
	sljit_emit_op2(e->c, op, d, dw, a, aw, b, bw);
}

static void movi(emitter_t *e, sljit_s32 r, sljit_sw v)
{
	sljit_emit_op1(e->c, SLJIT_MOV, r, 0, SLJIT_IMM, v);
}

static void movr(emitter_t *e, sljit_s32 d, sljit_s32 s)
{
	sljit_emit_op1(e->c, SLJIT_MOV, d, 0, s, 0);
}

static void bind(emitter_t *e, sljit_jump *j)
{
	sljit_set_label(j, sljit_emit_label(e->c));
}

static void exit_to(emitter_t *e, sljit_jump *j, uint32_t pc)
{
	if (e->exit_count >= (int)(sizeof(e->exits) / sizeof(e->exits[0])))
	{
		e->failed = true;
		return;
	}
	e->exits[e->exit_count].jump = j;
	e->exits[e->exit_count].pc = pc;
	e->exits[e->exit_count].hold = false;
	e->exit_count++;
}

/* every way out of a block meets at one epilogue */
static void emit_return(emitter_t *e)
{
	if (e->ret_count >= (int)(sizeof(e->rets) / sizeof(e->rets[0])))
	{
		e->failed = true;
		return;
	}
	e->rets[e->ret_count++] = sljit_emit_jump(e->c, SLJIT_JUMP);
}

static void emit_epilogue(emitter_t *e)
{
	sljit_label *l = sljit_emit_label(e->c);
	int n;
	for (n = 0; n < e->ret_count; n++)
		sljit_set_label(e->rets[n], l);
	sljit_emit_return(e->c, SLJIT_MOV, PENDING, 0);
}

static void emit_exit_now(emitter_t *e, uint32_t pc)
{
	op1(e, SLJIT_MOV_U32, CELL(pc), SLJIT_IMM, pc);
	emit_return(e);
}

/* the boundary between two instructions */
static void boundary(emitter_t *e, int cyc, uint32_t next)
{
	op2(e, SLJIT_ADD, PENDING, 0, PENDING, 0, SLJIT_IMM, cyc * e->states);
	exit_to(e, sljit_emit_cmp(e->c, SLJIT_SIG_GREATER_EQUAL, PENDING, 0, LIMIT, 0), next);
}

/* after an instruction that holds off interrupts for one more: a block that
 * leaves here leaves the hold to the dispatcher */
static void hold_boundary(emitter_t *e, int cyc, uint32_t next)
{
	boundary(e, cyc, next);
	if (!e->failed)
		e->exits[e->exit_count - 1].hold = true;
}

static slot_t *new_slot(sh2_jit *j, uint32_t key)
{
	slot_chunk_t *ch = j->chunks.get();
	slot_t *s;
	if (!ch || ch->used == SLOT_CHUNK)
	{
		std::unique_ptr<slot_chunk_t> fresh(new (std::nothrow) slot_chunk_t{});
		if (!fresh)
			return nullptr;
		ch = fresh.get();
		fresh->next = std::move(j->chunks);
		j->chunks = std::move(fresh);
	}
	s = &ch->slots[ch->used++];
	s->key = key;
	s->next = j->heads[(key * 2654435761u) >> 16];
	j->heads[(key * 2654435761u) >> 16] = s;
	s->target = j->exit_body;
	{
		block_t *b = lookup(j, key);
		if (b->key == key && b->body)
			s->target = key == j->watch ? (b->watch_entry ? b->watch_entry : j->exit_body) : b->body;
	}
	return s;
}

/* control passes to another block: through its slot if it is translated,
 * to the dispatcher otherwise */
static void chain(emitter_t *e, uint32_t pc)
{
	slot_t *s = new_slot(e->j, pc);
	if (!s)
	{
		e->failed = true;
		return;
	}
	op1(e, SLJIT_MOV_U32, CELL(pc), SLJIT_IMM, pc);
	movi(e, SLJIT_R0, (sljit_sw)&s->target);
	sljit_emit_ijump(e->c, SLJIT_JUMP, SLJIT_MEM1(SLJIT_R0), 0);
}

static void direct_exit(emitter_t *e, uint32_t pc, int cyc)
{
	op2(e, SLJIT_ADD, PENDING, 0, PENDING, 0, SLJIT_IMM, cyc * e->states);
	if (e->hold)
	{
		op1(e, SLJIT_MOV_U8, CELL(irq_hold), SLJIT_IMM, 1);
		emit_exit_now(e, pc);
		return;
	}
	exit_to(e, sljit_emit_cmp(e->c, SLJIT_SIG_GREATER_EQUAL, PENDING, 0, LIMIT, 0), pc);
	chain(e, pc);
}

/* a branch whose target is only known while the block runs, and the
 * instructions that change the interrupt mask, leave through the dispatcher */
static void hard_exit(emitter_t *e, uint32_t pc, int cyc)
{
	op2(e, SLJIT_ADD, PENDING, 0, PENDING, 0, SLJIT_IMM, cyc * e->states);
	if (e->hold)
		op1(e, SLJIT_MOV_U8, CELL(irq_hold), SLJIT_IMM, 1);
	emit_exit_now(e, pc);
}

static void dyn_exit(emitter_t *e, int cyc, bool plain)
{
	op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(delay_target));
	op1(e, SLJIT_MOV_U32, CELL(pc), SLJIT_R0, 0);
	op2(e, SLJIT_ADD, PENDING, 0, PENDING, 0, SLJIT_IMM, cyc * e->states);
	if (e->hold || plain)
	{
		if (e->hold)
			op1(e, SLJIT_MOV_U8, CELL(irq_hold), SLJIT_IMM, 1);
		emit_return(e);
		return;
	}
	if (e->ret_count + 2 > (int)(sizeof(e->rets) / sizeof(e->rets[0])))
	{
		e->failed = true;
		return;
	}
	e->rets[e->ret_count++] = sljit_emit_cmp(e->c, SLJIT_SIG_GREATER_EQUAL, PENDING, 0, LIMIT, 0);
	op2(e, SLJIT_LSHR, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
	op2(e, SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, IND_SIZE - 1);
	op2(e, SLJIT_SHL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 4);
	movi(e, SLJIT_R2, (sljit_sw)(uintptr_t)e->j->ind.get());
	op2(e, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R2, 0);
	op1(e, SLJIT_MOV_U32, SLJIT_R2, 0, SLJIT_MEM1(SLJIT_R1), offsetof(ind_t, key));
	e->rets[e->ret_count++] = sljit_emit_cmp(e->c, SLJIT_NOT_EQUAL, SLJIT_R2, 0, SLJIT_R0, 0);
	sljit_emit_ijump(e->c, SLJIT_JUMP, SLJIT_MEM1(SLJIT_R1), offsetof(ind_t, body));
}

static void ind_clear(sh2_jit *j)
{
	uint32_t i;
	for (i = 0; i < IND_SIZE; i++)
	{
		j->ind[i].key = KEY_NONE;
		j->ind[i].body = j->exit_body;
	}
}

static void call_pre(emitter_t *e)
{
	op1(e, SLJIT_MOV_U32, CELL(jit_pending), PENDING, 0);
	movr(e, SLJIT_R0, CPU);
}

static void call_post(emitter_t *e)
{
	op1(e, SLJIT_MOV_U32, PENDING, 0, CELL(jit_pending));
	op1(e, SLJIT_MOV_U32, LIMIT, 0, CELL(jit_limit));
}

static void call1(emitter_t *e, void *fn)
{
	call_pre(e);
	sljit_emit_icall(e->c, SLJIT_CALL, SLJIT_ARGS1V(P), SLJIT_IMM, (sljit_sw)(uintptr_t)fn);
	call_post(e);
}

static void emit_fallback(emitter_t *e, uint32_t addr)
{
	op1(e, SLJIT_MOV_U32, CELL(pc), SLJIT_IMM, addr);
	call1(e, reinterpret_cast<void *>(hfallback));
	emit_return(e);
}

/* ---- registers and the T bit ---- */

static void ld_u(emitter_t *e, sljit_s32 d, int n)
{
	op1(e, SLJIT_MOV_U32, d, 0, RN(n));
}

static void ld_s(emitter_t *e, sljit_s32 d, int n)
{
	op1(e, SLJIT_MOV_S32, d, 0, RN(n));
}

static void st_r(emitter_t *e, int n, sljit_s32 s)
{
	op1(e, SLJIT_MOV_U32, RN(n), s, 0);
}

/* sr = (sr & ~T) | (src & T); clobbers R1 and R2 */
static void set_t(emitter_t *e, sljit_s32 src)
{
	op1(e, SLJIT_MOV_U32, SLJIT_R1, 0, CELL(sr));
	op2(e, SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, ~(sljit_sw)1);
	op2(e, SLJIT_AND, SLJIT_R2, 0, src, 0, SLJIT_IMM, 1);
	op2(e, SLJIT_OR, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R2, 0);
	op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R1, 0);
}

static void set_t_flag(emitter_t *e, sljit_s32 type)
{
	sljit_emit_op_flags(e->c, SLJIT_MOV, SLJIT_R0, 0, type);
	set_t(e, SLJIT_R0);
}

static void get_t(emitter_t *e, sljit_s32 d)
{
	op1(e, SLJIT_MOV_U32, d, 0, CELL(sr));
	op2(e, SLJIT_AND, d, 0, d, 0, SLJIT_IMM, 1);
}

/* ---- memory ---- */

static void mem_slow(emitter_t *e, void *fn, sljit_s32 dst, sljit_s32 src, bool store)
{
	if (store && src != SLJIT_R2)
		movr(e, SLJIT_R2, src);
	call_pre(e);
	movr(e, SLJIT_R1, ADDR);
	if (store)
		sljit_emit_icall(e->c, SLJIT_CALL, SLJIT_ARGS3V(P, W, W), SLJIT_IMM, (sljit_sw)(uintptr_t)fn);
	else
		sljit_emit_icall(e->c, SLJIT_CALL, SLJIT_ARGS2(W, P, W), SLJIT_IMM, (sljit_sw)(uintptr_t)fn);
	call_post(e);
	if (!store && dst != SLJIT_R0)
		movr(e, dst, SLJIT_R0);
}

static bool folds(const emitter_t *e)
{
	return e->cpu->amask != 0xffffffffu && e->cpu->model != SH2_MODEL_SH7709;
}

static bool sh3(const emitter_t *e)
{
	return e->cpu->model == SH2_MODEL_SH7709;
}

static sljit_sw onchip_base(const emitter_t *e)
{
	return folds(e) ? (sljit_sw)SH7034_RAM_BASE : (sljit_sw)SH2_IO_BASE;
}

/* the SH7709: P4 to the slow path as it is, the rest folded to 29 bits, where
 * area 1's registers have no page and take the slow path too */
static void mem_read_sh3(emitter_t *e, int width, sljit_s32 dst)
{
	sljit_jump *p4, *slow, *done;
	void *fn = width == 1 ? reinterpret_cast<void *>(hread8) : width == 2 ? reinterpret_cast<void *>(hread16) : reinterpret_cast<void *>(hread32);
	sljit_s32 load = width == 1 ? SLJIT_MOV_U8 : width == 2 ? SLJIT_MOV_U16 : SLJIT_MOV_U32;
	sljit_s32 rev = width == 2 ? SLJIT_REV_U16 : SLJIT_REV_U32;

	p4 = sljit_emit_cmp(e->c, SLJIT_GREATER_EQUAL, ADDR, 0, SLJIT_IMM, 0xe0000000u);
	op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, 0x1fffffffu);
	op2(e, SLJIT_LSHR, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, PAGE_SHIFT);
	movi(e, SLJIT_R2, (sljit_sw)(uintptr_t)e->j->rd.get());
	op1(e, SLJIT_MOV_P, SLJIT_R1, 0, SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 3);
	slow = sljit_emit_cmp(e->c, SLJIT_EQUAL, SLJIT_R1, 0, SLJIT_IMM, 0);
	op1(e, load, dst, 0, SLJIT_MEM2(SLJIT_R1, ADDR), 0);
	if (width > 1)
		op1(e, rev, dst, 0, dst, 0);
	done = sljit_emit_jump(e->c, SLJIT_JUMP);
	bind(e, p4);
	bind(e, slow);
	mem_slow(e, fn, dst, 0, false);
	bind(e, done);
}

static void mem_write_sh3(emitter_t *e, int width, sljit_s32 src)
{
	sljit_jump *p4, *slow1, *slow3 = nullptr, *done;
	void *fn = width == 1 ? reinterpret_cast<void *>(hwrite8) : width == 2 ? reinterpret_cast<void *>(hwrite16) : reinterpret_cast<void *>(hwrite32);
	sljit_s32 store = width == 1 ? SLJIT_MOV_U8 : width == 2 ? SLJIT_MOV_U16 : SLJIT_MOV_U32;
	sljit_s32 rev = width == 2 ? SLJIT_REV_U16 : SLJIT_REV_U32;

	p4 = sljit_emit_cmp(e->c, SLJIT_GREATER_EQUAL, ADDR, 0, SLJIT_IMM, 0xe0000000u);
	op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, 0x1fffffffu);
	op2(e, SLJIT_LSHR, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, PAGE_SHIFT);
	movi(e, SLJIT_R2, (sljit_sw)(uintptr_t)e->j->wr.get());
	op1(e, SLJIT_MOV_P, SLJIT_R1, 0, SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 3);
	slow1 = sljit_emit_cmp(e->c, SLJIT_EQUAL, SLJIT_R1, 0, SLJIT_IMM, 0);
	if (e->j->ram_code)
	{
		op2(e, SLJIT_LSHR, SLJIT_R2, 0, ADDR, 0, SLJIT_IMM, SH2_CODE_SHIFT);
		movi(e, SLJIT_R0, (sljit_sw)(uintptr_t)e->j->map.get());
		op1(e, SLJIT_MOV_U8, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R0, SLJIT_R2), 0);
		slow3 = sljit_emit_cmp(e->c, SLJIT_NOT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
	}
	if (width > 1)
	{
		op1(e, rev, SLJIT_R3, 0, src, 0);
		op1(e, store, SLJIT_MEM2(SLJIT_R1, ADDR), 0, SLJIT_R3, 0);
	}
	else
		op1(e, store, SLJIT_MEM2(SLJIT_R1, ADDR), 0, src, 0);
	done = sljit_emit_jump(e->c, SLJIT_JUMP);
	bind(e, p4);
	bind(e, slow1);
	if (slow3)
		bind(e, slow3);
	mem_slow(e, fn, 0, src, true);
	bind(e, done);
}

/* the cycles an access of width at ADDR adds, where the board times data; clobbers R1 */
static void data_charge(emitter_t *e, int width)
{
	if (!e->cpu->data_timed)
		return;
	op2(e, SLJIT_LSHR, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, 24);
	op2(e, SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 7);
	op2(e, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM,
		(sljit_sw)(offsetof(Sh2, data_states) + 8 * (width == 1 ? 0 : width == 2 ? 1 : 2)));
	op1(e, SLJIT_MOV_U8, SLJIT_R1, 0, SLJIT_MEM2(CPU, SLJIT_R1), 0);
	op2(e, SLJIT_ADD, PENDING, 0, PENDING, 0, SLJIT_R1, 0);
}

/* the value at ADDR into dst, zero extended; clobbers R0-R2 */
static void mem_read(emitter_t *e, int width, sljit_s32 dst)
{
	sljit_jump *onchip, *slow1, *slow2, *done1, *done2;
	void *fn = width == 1 ? reinterpret_cast<void *>(hread8) : width == 2 ? reinterpret_cast<void *>(hread16) : reinterpret_cast<void *>(hread32);
	sljit_s32 load = width == 1 ? SLJIT_MOV_U8 : width == 2 ? SLJIT_MOV_U16 : SLJIT_MOV_U32;
	sljit_s32 rev = width == 2 ? SLJIT_REV_U16 : SLJIT_REV_U32;

	if (width > 1)
		op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, ~(sljit_sw)(width - 1));
	if (sh3(e))
	{
		mem_read_sh3(e, width, dst);
		return;
	}
	if (folds(e))
		op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, SH7034_ADDRESS_MASK);
	data_charge(e, width);
	onchip = sljit_emit_cmp(e->c, SLJIT_GREATER_EQUAL, ADDR, 0, SLJIT_IMM, onchip_base(e));

	op2(e, SLJIT_LSHR, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, PAGE_SHIFT);
	movi(e, SLJIT_R2, (sljit_sw)(uintptr_t)e->j->rd.get());
	op1(e, SLJIT_MOV_P, SLJIT_R1, 0, SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 3);
	slow1 = sljit_emit_cmp(e->c, SLJIT_EQUAL, SLJIT_R1, 0, SLJIT_IMM, 0);
	op1(e, load, dst, 0, SLJIT_MEM2(SLJIT_R1, ADDR), 0);
	if (width > 1)
		op1(e, rev, dst, 0, dst, 0);
	done1 = sljit_emit_jump(e->c, SLJIT_JUMP);

	bind(e, onchip);
	slow2 = folds(e) ? nullptr : sljit_emit_cmp(e->c, SLJIT_LESS, ADDR, 0, SLJIT_IMM, SH2_RAM_BASE);
	op2(e, SLJIT_AND, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, SH2_RAM_SIZE - 1);
	op2(e, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, offsetof(Sh2, ram));
	op1(e, load, dst, 0, SLJIT_MEM2(CPU, SLJIT_R1), 0);
	if (width > 1)
		op1(e, rev, dst, 0, dst, 0);
	done2 = sljit_emit_jump(e->c, SLJIT_JUMP);

	bind(e, slow1);
	if (slow2)
		bind(e, slow2);
	mem_slow(e, fn, dst, 0, false);
	bind(e, done1);
	bind(e, done2);
}

/* src to ADDR; src must not be R1, R2 or R3 */
static void mem_write(emitter_t *e, int width, sljit_s32 src)
{
	sljit_jump *onchip, *slow1, *slow2, *slow3 = nullptr, *done1, *done2;
	void *fn = width == 1 ? reinterpret_cast<void *>(hwrite8) : width == 2 ? reinterpret_cast<void *>(hwrite16) : reinterpret_cast<void *>(hwrite32);
	sljit_s32 store = width == 1 ? SLJIT_MOV_U8 : width == 2 ? SLJIT_MOV_U16 : SLJIT_MOV_U32;
	sljit_s32 rev = width == 2 ? SLJIT_REV_U16 : SLJIT_REV_U32;

	if (width > 1)
		op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, ~(sljit_sw)(width - 1));
	if (sh3(e))
	{
		mem_write_sh3(e, width, src);
		return;
	}
	if (folds(e))
		op2(e, SLJIT_AND, ADDR, 0, ADDR, 0, SLJIT_IMM, SH7034_ADDRESS_MASK);
	data_charge(e, width);
	onchip = sljit_emit_cmp(e->c, SLJIT_GREATER_EQUAL, ADDR, 0, SLJIT_IMM, onchip_base(e));

	op2(e, SLJIT_LSHR, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, PAGE_SHIFT);
	movi(e, SLJIT_R2, (sljit_sw)(uintptr_t)e->j->wr.get());
	op1(e, SLJIT_MOV_P, SLJIT_R1, 0, SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 3);
	slow1 = sljit_emit_cmp(e->c, SLJIT_EQUAL, SLJIT_R1, 0, SLJIT_IMM, 0);
	if (e->j->ram_code)
	{
		op2(e, SLJIT_LSHR, SLJIT_R2, 0, ADDR, 0, SLJIT_IMM, SH2_CODE_SHIFT);
		movi(e, SLJIT_R0, (sljit_sw)(uintptr_t)e->j->map.get());
		op1(e, SLJIT_MOV_U8, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R0, SLJIT_R2), 0);
		slow3 = sljit_emit_cmp(e->c, SLJIT_NOT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
	}
	if (width > 1)
	{
		op1(e, rev, SLJIT_R3, 0, src, 0);
		op1(e, store, SLJIT_MEM2(SLJIT_R1, ADDR), 0, SLJIT_R3, 0);
	}
	else
		op1(e, store, SLJIT_MEM2(SLJIT_R1, ADDR), 0, src, 0);
	done1 = sljit_emit_jump(e->c, SLJIT_JUMP);

	bind(e, onchip);
	slow2 = folds(e) ? nullptr : sljit_emit_cmp(e->c, SLJIT_LESS, ADDR, 0, SLJIT_IMM, SH2_RAM_BASE);
	op2(e, SLJIT_AND, SLJIT_R1, 0, ADDR, 0, SLJIT_IMM, SH2_RAM_SIZE - 1);
	op2(e, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, offsetof(Sh2, ram));
	if (width > 1)
	{
		op1(e, rev, SLJIT_R3, 0, src, 0);
		op1(e, store, SLJIT_MEM2(CPU, SLJIT_R1), 0, SLJIT_R3, 0);
	}
	else
		op1(e, store, SLJIT_MEM2(CPU, SLJIT_R1), 0, src, 0);
	done2 = sljit_emit_jump(e->c, SLJIT_JUMP);

	bind(e, slow1);
	if (slow2)
		bind(e, slow2);
	if (slow3)
		bind(e, slow3);
	mem_slow(e, fn, 0, src, true);
	bind(e, done1);
	bind(e, done2);
}

static void ea_reg(emitter_t *e, int n)
{
	op1(e, SLJIT_MOV_U32, ADDR, 0, RN(n));
}

static void ea_disp(emitter_t *e, int n, sljit_sw disp)
{
	op1(e, SLJIT_MOV_U32, ADDR, 0, RN(n));
	if (disp)
	{
		op2(e, SLJIT_ADD, ADDR, 0, ADDR, 0, SLJIT_IMM, disp);
		op1(e, SLJIT_MOV_U32, ADDR, 0, ADDR, 0);
	}
}

static void ea_index(emitter_t *e, int n)
{
	op1(e, SLJIT_MOV_U32, ADDR, 0, RN(n));
	op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(0));
	op2(e, SLJIT_ADD, ADDR, 0, ADDR, 0, SLJIT_R0, 0);
	op1(e, SLJIT_MOV_U32, ADDR, 0, ADDR, 0);
}

static void ea_gbr(emitter_t *e, sljit_sw disp)
{
	op1(e, SLJIT_MOV_U32, ADDR, 0, CELL(gbr));
	if (disp)
	{
		op2(e, SLJIT_ADD, ADDR, 0, ADDR, 0, SLJIT_IMM, disp);
		op1(e, SLJIT_MOV_U32, ADDR, 0, ADDR, 0);
	}
}

static void ea_gbr_index(emitter_t *e)
{
	op1(e, SLJIT_MOV_U32, ADDR, 0, CELL(gbr));
	op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(0));
	op2(e, SLJIT_ADD, ADDR, 0, ADDR, 0, SLJIT_R0, 0);
	op1(e, SLJIT_MOV_U32, ADDR, 0, ADDR, 0);
}

/* r[n] += delta, truncated, leaving the new value in R0 */
static void bump(emitter_t *e, int n, sljit_sw delta)
{
	op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n));
	op2(e, SLJIT_ADD, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, delta);
	op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
	st_r(e, n, SLJIT_R0);
}

static void sign_extend(emitter_t *e, sljit_s32 r, int width)
{
	op1(e, width == 1 ? SLJIT_MOV_S8 : SLJIT_MOV_S16, r, 0, r, 0);
}

/* ---- the instructions ---- */

static void emit_load(emitter_t *e, int width, int n, bool sign)
{
	mem_read(e, width, VAL);
	if (sign && width < 4)
		sign_extend(e, VAL, width);
	st_r(e, n, VAL);
}

static void emit_cmp_t(emitter_t *e, int n, int m, sljit_s32 type, sljit_s32 set, bool sign)
{
	if (sign)
	{
		ld_s(e, SLJIT_R3, n);
		ld_s(e, SLJIT_R4, m);
	}
	else
	{
		ld_u(e, SLJIT_R3, n);
		ld_u(e, SLJIT_R4, m);
	}
	sljit_emit_op2u(e->c, SLJIT_SUB | set, SLJIT_R3, 0, SLJIT_R4, 0);
	set_t_flag(e, type);
}

static void emit_shift_t(emitter_t *e, int n, bool left, bool arith)
{
	if (arith && !left)
		ld_s(e, SLJIT_R0, n);
	else
		ld_u(e, SLJIT_R0, n);
	if (left)
		op2(e, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
	else
		op2(e, SLJIT_AND, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
	op2(e, left ? SLJIT_SHL : (arith ? SLJIT_ASHR : SLJIT_LSHR), SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
	st_r(e, n, SLJIT_R0);
	set_t(e, SLJIT_R3);
}

static void emit_addc(emitter_t *e, int n, int m, bool sub)
{
	ld_u(e, SLJIT_R3, n);
	ld_u(e, SLJIT_R4, m);
	get_t(e, SLJIT_R5);
	if (sub)
	{
		op2(e, SLJIT_SUB, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
		op2(e, SLJIT_SUB, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R5, 0);
	}
	else
	{
		op2(e, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
		op2(e, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R5, 0);
	}
	st_r(e, n, SLJIT_R3);
	op2(e, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 32);
	set_t(e, SLJIT_R3);
}

static void emit_addv(emitter_t *e, int n, int m, bool sub)
{
	ld_u(e, SLJIT_R3, n);
	ld_u(e, SLJIT_R4, m);
	op2(e, sub ? SLJIT_SUB : SLJIT_ADD, SLJIT_R5, 0, SLJIT_R3, 0, SLJIT_R4, 0);
	st_r(e, n, SLJIT_R5);
	op2(e, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R3, 0, SLJIT_R4, 0);
	if (!sub)
		op2(e, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, -1);
	op2(e, SLJIT_XOR, SLJIT_R5, 0, SLJIT_R3, 0, SLJIT_R5, 0);
	op2(e, SLJIT_AND, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_R4, 0);
	op2(e, SLJIT_LSHR, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_IMM, 31);
	set_t(e, SLJIT_R5);
}

static void emit_mac(emitter_t *e, int width, int n, int m)
{
	ea_reg(e, n);
	mem_read(e, width, VAL);
	bump(e, n, width);
	ea_reg(e, m);
	mem_read(e, width, VAL2);
	bump(e, m, width);
	call_pre(e);
	movr(e, SLJIT_R1, VAL);
	movr(e, SLJIT_R2, VAL2);
	sljit_emit_icall(e->c, SLJIT_CALL, SLJIT_ARGS3V(P, W, W), SLJIT_IMM,
		(sljit_sw)(uintptr_t)(width == 4 ? reinterpret_cast<void *>(hmacl) : reinterpret_cast<void *>(hmacw)));
	call_post(e);
}

static bool emit_0000(emitter_t *e, uint16_t op)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;

	switch (op & 0x3f)
	{
	case 0x02: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(sr)); st_r(e, n, SLJIT_R0); return true;
	case 0x12: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(gbr)); st_r(e, n, SLJIT_R0); return true;
	case 0x22: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(vbr)); st_r(e, n, SLJIT_R0); return true;

	case 0x04: case 0x14: case 0x24: case 0x34:
		ld_u(e, VAL, m); ea_index(e, n); mem_write(e, 1, VAL); return true;
	case 0x05: case 0x15: case 0x25: case 0x35:
		ld_u(e, VAL, m); ea_index(e, n); mem_write(e, 2, VAL); return true;
	case 0x06: case 0x16: case 0x26: case 0x36:
		ld_u(e, VAL, m); ea_index(e, n); mem_write(e, 4, VAL); return true;

	case 0x07: case 0x17: case 0x27: case 0x37:
		ld_u(e, SLJIT_R0, n);
		ld_u(e, SLJIT_R1, m);
		op2(e, SLJIT_MUL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_R0, 0);
		return true;

	case 0x08:
		op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(sr));
		op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, ~(sljit_sw)SR_T);
		op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R0, 0);
		return true;
	case 0x18:
		op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(sr));
		op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, SR_T);
		op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R0, 0);
		return true;
	case 0x28:
		op1(e, SLJIT_MOV_U32, CELL(mach), SLJIT_IMM, 0);
		op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_IMM, 0);
		return true;

	case 0x09: return true;
	case 0x19:
		op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(sr));
		op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, ~(sljit_sw)(SR_M | SR_Q | SR_T));
		op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R0, 0);
		return true;
	case 0x29:
		get_t(e, SLJIT_R0);
		st_r(e, n, SLJIT_R0);
		return true;

	case 0x0a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(mach)); st_r(e, n, SLJIT_R0); return true;
	case 0x1a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(macl)); st_r(e, n, SLJIT_R0); return true;
	case 0x2a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(pr)); st_r(e, n, SLJIT_R0); return true;

	case 0x0c: case 0x1c: case 0x2c: case 0x3c:
		ea_index(e, m); emit_load(e, 1, n, true); return true;
	case 0x0d: case 0x1d: case 0x2d: case 0x3d:
		ea_index(e, m); emit_load(e, 2, n, true); return true;
	case 0x0e: case 0x1e: case 0x2e: case 0x3e:
		ea_index(e, m); emit_load(e, 4, n, false); return true;

	case 0x0f: case 0x1f: case 0x2f: case 0x3f:
		emit_mac(e, 4, n, m);
		return true;
	default:
		return false;
	}
}

static bool emit_0100(emitter_t *e, uint16_t op)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;

	switch (op & 0x3f)
	{
	case 0x00: case 0x20: emit_shift_t(e, n, true, false); return true;
	case 0x01: emit_shift_t(e, n, false, false); return true;
	case 0x21: emit_shift_t(e, n, false, true); return true;
	case 0x04:
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
		op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R3, 0);
		st_r(e, n, SLJIT_R0);
		set_t(e, SLJIT_R3);
		return true;
	case 0x05:
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_AND, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_LSHR, SLJIT_R4, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_SHL, SLJIT_R5, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
		op2(e, SLJIT_OR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R5, 0);
		st_r(e, n, SLJIT_R4);
		set_t(e, SLJIT_R3);
		return true;
	case 0x24:
		ld_u(e, SLJIT_R0, n);
		get_t(e, SLJIT_R4);
		op2(e, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
		op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R4, 0);
		st_r(e, n, SLJIT_R0);
		set_t(e, SLJIT_R3);
		return true;
	case 0x25:
		ld_u(e, SLJIT_R0, n);
		get_t(e, SLJIT_R4);
		op2(e, SLJIT_AND, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op2(e, SLJIT_SHL, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 31);
		op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R4, 0);
		st_r(e, n, SLJIT_R0);
		set_t(e, SLJIT_R3);
		return true;

	case 0x08: case 0x18: case 0x28:
	{
		int sh = (op & 0x3f) == 0x08 ? 2 : (op & 0x3f) == 0x18 ? 8 : 16;
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, sh);
		st_r(e, n, SLJIT_R0);
		return true;
	}
	case 0x09: case 0x19: case 0x29:
	{
		int sh = (op & 0x3f) == 0x09 ? 2 : (op & 0x3f) == 0x19 ? 8 : 16;
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, sh);
		st_r(e, n, SLJIT_R0);
		return true;
	}

	case 0x10:
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_SUB, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
		st_r(e, n, SLJIT_R0);
		sljit_emit_op2u(e->c, SLJIT_SUB | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, 0);
		set_t_flag(e, SLJIT_EQUAL);
		return true;
	case 0x11:
		ld_s(e, SLJIT_R3, n);
		sljit_emit_op2u(e->c, SLJIT_SUB | SLJIT_SET_SIG_LESS, SLJIT_R3, 0, SLJIT_IMM, 0);
		set_t_flag(e, SLJIT_SIG_GREATER_EQUAL);
		return true;
	case 0x15:
		ld_s(e, SLJIT_R3, n);
		sljit_emit_op2u(e->c, SLJIT_SUB | SLJIT_SET_SIG_GREATER, SLJIT_R3, 0, SLJIT_IMM, 0);
		set_t_flag(e, SLJIT_SIG_GREATER);
		return true;

	case 0x02: case 0x12: case 0x22: case 0x03: case 0x13: case 0x23:
	{
		size_t off = (op & 0x3f) == 0x02 ? offsetof(Sh2, mach)
			: (op & 0x3f) == 0x12 ? offsetof(Sh2, macl)
			: (op & 0x3f) == 0x22 ? offsetof(Sh2, pr)
			: (op & 0x3f) == 0x03 ? offsetof(Sh2, sr)
			: (op & 0x3f) == 0x13 ? offsetof(Sh2, gbr)
			: offsetof(Sh2, vbr);
		op1(e, SLJIT_MOV_U32, VAL, 0, SLJIT_MEM1(CPU), off);
		bump(e, n, -4);
		movr(e, ADDR, SLJIT_R0);
		mem_write(e, 4, VAL);
		return true;
	}
	case 0x06: case 0x16: case 0x26: case 0x07: case 0x17: case 0x27:
	{
		size_t off = (op & 0x3f) == 0x06 ? offsetof(Sh2, mach)
			: (op & 0x3f) == 0x16 ? offsetof(Sh2, macl)
			: (op & 0x3f) == 0x26 ? offsetof(Sh2, pr)
			: (op & 0x3f) == 0x07 ? offsetof(Sh2, sr)
			: (op & 0x3f) == 0x17 ? offsetof(Sh2, gbr)
			: offsetof(Sh2, vbr);
		ea_reg(e, n);
		mem_read(e, 4, VAL);
		if ((op & 0x3f) == 0x07)
			op2(e, SLJIT_AND, VAL, 0, VAL, 0, SLJIT_IMM, SR_MASK);
		op1(e, SLJIT_MOV_U32, SLJIT_MEM1(CPU), off, VAL, 0);
		bump(e, n, 4);
		return true;
	}

	case 0x0a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n)); op1(e, SLJIT_MOV_U32, CELL(mach), SLJIT_R0, 0); return true;
	case 0x1a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n)); op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_R0, 0); return true;
	case 0x2a: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n)); op1(e, SLJIT_MOV_U32, CELL(pr), SLJIT_R0, 0); return true;
	case 0x0e:
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, SR_MASK);
		op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R0, 0);
		return true;
	case 0x1e: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n)); op1(e, SLJIT_MOV_U32, CELL(gbr), SLJIT_R0, 0); return true;
	case 0x2e: op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, RN(n)); op1(e, SLJIT_MOV_U32, CELL(vbr), SLJIT_R0, 0); return true;

	case 0x1b:
		ea_reg(e, n);
		mem_read(e, 1, VAL);
		sljit_emit_op2u(e->c, SLJIT_SUB | SLJIT_SET_Z, VAL, 0, SLJIT_IMM, 0);
		set_t_flag(e, SLJIT_EQUAL);
		op2(e, SLJIT_OR, VAL, 0, VAL, 0, SLJIT_IMM, 0x80);
		mem_write(e, 1, VAL);
		return true;

	case 0x0f: case 0x1f: case 0x2f: case 0x3f:
		emit_mac(e, 2, n, m);
		return true;
	default:
		return false;
	}
}

#define ZCELL(field) SLJIT_MEM1(CPU), (sljit_sw)(offsetof(Sh2, z) + offsetof(Sh7709, field))

/* the SH-3's own that sh3_translated takes */
static bool emit_sh3(emitter_t *e, uint16_t op)
{
	const int n = (op >> 8) & 15;
	const int m = (op >> 4) & 15;
	const sljit_sw bank = offsetof(Sh2, z) + offsetof(Sh7709, bank) + 4 * (m & 7);
	sljit_s32 ctl = 0;
	sljit_sw ctlw = 0;

	if ((op >> 12) == 0x4 && ((op & 15) == 12 || (op & 15) == 13))
	{
		/* SHAD and SHLD */
		const bool arith = (op & 15) == 12;
		sljit_jump *right, *zero, *done1, *done2;
		ld_s(e, SLJIT_R3, m);
		ld_u(e, SLJIT_R0, n);
		right = sljit_emit_cmp(e->c, SLJIT_SIG_LESS, SLJIT_R3, 0, SLJIT_IMM, 0);
		op2(e, SLJIT_AND, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
		op2(e, SLJIT_SHL32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R3, 0);
		done1 = sljit_emit_jump(e->c, SLJIT_JUMP);
		bind(e, right);
		op2(e, SLJIT_AND, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
		zero = sljit_emit_cmp(e->c, SLJIT_EQUAL, SLJIT_R3, 0, SLJIT_IMM, 0);
		op2(e, SLJIT_SUB, SLJIT_R3, 0, SLJIT_IMM, 32, SLJIT_R3, 0);
		op2(e, arith ? SLJIT_ASHR32 : SLJIT_LSHR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R3, 0);
		done2 = sljit_emit_jump(e->c, SLJIT_JUMP);
		bind(e, zero);
		if (arith)
			op2(e, SLJIT_ASHR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
		else
			movi(e, SLJIT_R0, 0);
		bind(e, done1);
		bind(e, done2);
		st_r(e, n, SLJIT_R0);
		return true;
	}

	if (m == 3)
		ctl = SLJIT_MEM1(CPU), ctlw = offsetof(Sh2, z) + offsetof(Sh7709, ssr);
	else if (m == 4)
		ctl = SLJIT_MEM1(CPU), ctlw = offsetof(Sh2, z) + offsetof(Sh7709, spc);
	else if (m >= 8)
		ctl = SLJIT_MEM1(CPU), ctlw = bank;

	switch (op >> 12)
	{
	case 0x0:
		switch (op & 15)
		{
		case 2:
			op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, ctl, ctlw);
			st_r(e, n, SLJIT_R0);
			return true;
		case 3:
			return true;
		case 8:
			if (m == 3)
				return true;
			op1(e, SLJIT_MOV_U32, SLJIT_R0, 0, CELL(sr));
			if (m == 4)
				op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, ~(sljit_sw)SR_S);
			else
				op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, SR_S);
			op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R0, 0);
			return true;
		default:
			return false;
		}
	case 0x4:
		switch (op & 15)
		{
		case 3:
			op1(e, SLJIT_MOV_U32, VAL, 0, ctl, ctlw);
			bump(e, n, -4);
			movr(e, ADDR, SLJIT_R0);
			mem_write(e, 4, VAL);
			return true;
		case 7:
			ea_reg(e, n);
			mem_read(e, 4, VAL);
			op1(e, SLJIT_MOV_U32, ctl, ctlw, VAL, 0);
			bump(e, n, 4);
			return true;
		case 14:
			ld_u(e, SLJIT_R0, n);
			op1(e, SLJIT_MOV_U32, ctl, ctlw, SLJIT_R0, 0);
			return true;
		default:
			return false;
		}
	default:
		return false;
	}
}

static bool emit_normal(emitter_t *e, uint16_t op, uint32_t pc, bool pc_known)
{
	int n = (op >> 8) & 15;
	int m = (op >> 4) & 15;

	if (e->cpu->model == SH2_MODEL_SH7709 && sh3_own(op))
		return sh3_translated(op) && emit_sh3(e, op);

	switch (op >> 12)
	{
	case 0x0: return emit_0000(e, op);

	case 0x1:
		ld_u(e, VAL, m);
		ea_disp(e, n, (op & 15) * 4);
		mem_write(e, 4, VAL);
		return true;

	case 0x2:
		switch (op & 15)
		{
		case 0: ld_u(e, VAL, m); ea_reg(e, n); mem_write(e, 1, VAL); return true;
		case 1: ld_u(e, VAL, m); ea_reg(e, n); mem_write(e, 2, VAL); return true;
		case 2: ld_u(e, VAL, m); ea_reg(e, n); mem_write(e, 4, VAL); return true;
		case 4: case 5: case 6:
		{
			int w = (op & 15) == 4 ? 1 : (op & 15) == 5 ? 2 : 4;
			ld_u(e, VAL, m);
			bump(e, n, -w);
			movr(e, ADDR, SLJIT_R0);
			mem_write(e, w, VAL);
			return true;
		}
		case 7:
			ld_u(e, SLJIT_R3, n);
			ld_u(e, SLJIT_R4, m);
			op1(e, SLJIT_MOV_U32, SLJIT_R5, 0, CELL(sr));
			op2(e, SLJIT_AND, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_IMM, ~(sljit_sw)(SR_Q | SR_M | SR_T));
			op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
			op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 8);
			op2(e, SLJIT_OR, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_R0, 0);
			op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R4, 0, SLJIT_IMM, 31);
			op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 9);
			op2(e, SLJIT_OR, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_R0, 0);
			op2(e, SLJIT_XOR, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_R4, 0);
			op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
			op2(e, SLJIT_OR, SLJIT_R5, 0, SLJIT_R5, 0, SLJIT_R0, 0);
			op1(e, SLJIT_MOV_U32, CELL(sr), SLJIT_R5, 0);
			return true;
		case 8:
			ld_u(e, SLJIT_R3, n);
			ld_u(e, SLJIT_R4, m);
			sljit_emit_op2u(e->c, SLJIT_AND | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_R4, 0);
			set_t_flag(e, SLJIT_EQUAL);
			return true;
		case 9: case 10: case 11:
		{
			sljit_s32 o = (op & 15) == 9 ? SLJIT_AND : (op & 15) == 10 ? SLJIT_XOR : SLJIT_OR;
			ld_u(e, SLJIT_R0, n);
			ld_u(e, SLJIT_R1, m);
			op2(e, o, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		}
		case 12:
		{
			static const sljit_sw mask[4] = { 0xff000000, 0x00ff0000, 0x0000ff00, 0x000000ff };
			int i;
			ld_u(e, SLJIT_R3, n);
			ld_u(e, SLJIT_R5, m);
			op2(e, SLJIT_XOR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R5, 0);
			movi(e, SLJIT_R4, 0);
			for (i = 0; i < 4; i++)
			{
				sljit_emit_op2u(e->c, SLJIT_AND | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, mask[i]);
				sljit_emit_op_flags(e->c, SLJIT_OR, SLJIT_R4, 0, SLJIT_EQUAL);
			}
			set_t(e, SLJIT_R4);
			return true;
		}
		case 13:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_SHL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 16);
			ld_u(e, SLJIT_R1, n);
			op2(e, SLJIT_LSHR, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 16);
			op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		case 14:
			ld_u(e, SLJIT_R0, n);
			op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0xffff);
			ld_u(e, SLJIT_R1, m);
			op2(e, SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 0xffff);
			op2(e, SLJIT_MUL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_R0, 0);
			return true;
		case 15:
			ld_u(e, SLJIT_R0, n);
			op1(e, SLJIT_MOV_S16, SLJIT_R0, 0, SLJIT_R0, 0);
			ld_u(e, SLJIT_R1, m);
			op1(e, SLJIT_MOV_S16, SLJIT_R1, 0, SLJIT_R1, 0);
			op2(e, SLJIT_MUL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_R0, 0);
			return true;
		default:
			return false;
		}

	case 0x3:
		switch (op & 15)
		{
		case 0: emit_cmp_t(e, n, m, SLJIT_EQUAL, SLJIT_SET_Z, false); return true;
		case 2: emit_cmp_t(e, n, m, SLJIT_GREATER_EQUAL, SLJIT_SET_LESS, false); return true;
		case 3: emit_cmp_t(e, n, m, SLJIT_SIG_GREATER_EQUAL, SLJIT_SET_SIG_LESS, true); return true;
		case 6: emit_cmp_t(e, n, m, SLJIT_GREATER, SLJIT_SET_GREATER, false); return true;
		case 7: emit_cmp_t(e, n, m, SLJIT_SIG_GREATER, SLJIT_SET_SIG_GREATER, true); return true;
		case 4:
			call_pre(e);
			movi(e, SLJIT_R1, m);
			movi(e, SLJIT_R2, n);
			sljit_emit_icall(e->c, SLJIT_CALL, SLJIT_ARGS3V(P, W, W), SLJIT_IMM, (sljit_sw)(uintptr_t)hdiv1);
			call_post(e);
			return true;
		case 5: case 13:
			if ((op & 15) == 5)
			{
				ld_u(e, SLJIT_R0, n);
				ld_u(e, SLJIT_R1, m);
			}
			else
			{
				ld_s(e, SLJIT_R0, n);
				ld_s(e, SLJIT_R1, m);
			}
			op2(e, SLJIT_MUL, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			op1(e, SLJIT_MOV_U32, CELL(macl), SLJIT_R0, 0);
			op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 32);
			op1(e, SLJIT_MOV_U32, CELL(mach), SLJIT_R0, 0);
			return true;
		case 8: case 12:
			ld_u(e, SLJIT_R0, n);
			ld_u(e, SLJIT_R1, m);
			op2(e, (op & 15) == 8 ? SLJIT_SUB : SLJIT_ADD, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		case 10: emit_addc(e, n, m, true); return true;
		case 14: emit_addc(e, n, m, false); return true;
		case 11: emit_addv(e, n, m, true); return true;
		case 15: emit_addv(e, n, m, false); return true;
		default:
			return false;
		}

	case 0x4: return emit_0100(e, op);

	case 0x5:
		ea_disp(e, m, (op & 15) * 4);
		emit_load(e, 4, n, false);
		return true;

	case 0x6:
		switch (op & 15)
		{
		case 0: ea_reg(e, m); emit_load(e, 1, n, true); return true;
		case 1: ea_reg(e, m); emit_load(e, 2, n, true); return true;
		case 2: ea_reg(e, m); emit_load(e, 4, n, false); return true;
		case 3: ld_u(e, SLJIT_R0, m); st_r(e, n, SLJIT_R0); return true;
		case 4: case 5: case 6:
		{
			int w = (op & 15) == 4 ? 1 : (op & 15) == 5 ? 2 : 4;
			ea_reg(e, m);
			emit_load(e, w, n, w != 4);
			if (n != m)
				bump(e, m, w);
			return true;
		}
		case 7:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_XOR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, -1);
			st_r(e, n, SLJIT_R0);
			return true;
		case 8:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 0xff);
			op2(e, SLJIT_SHL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 8);
			op2(e, SLJIT_LSHR, SLJIT_R2, 0, SLJIT_R0, 0, SLJIT_IMM, 8);
			op2(e, SLJIT_AND, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 0xff);
			op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0xffff0000);
			op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R2, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		case 9:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_SHL, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 16);
			op2(e, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 16);
			op2(e, SLJIT_OR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		case 10:
			ld_u(e, SLJIT_R4, m);
			get_t(e, SLJIT_R5);
			op2(e, SLJIT_SUB, SLJIT_R3, 0, SLJIT_IMM, 0, SLJIT_R4, 0);
			op2(e, SLJIT_SUB, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R5, 0);
			st_r(e, n, SLJIT_R3);
			op2(e, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 32);
			set_t(e, SLJIT_R3);
			return true;
		case 11:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_SUB, SLJIT_R0, 0, SLJIT_IMM, 0, SLJIT_R0, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		case 12:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0xff);
			st_r(e, n, SLJIT_R0);
			return true;
		case 13:
			ld_u(e, SLJIT_R0, m);
			op2(e, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0xffff);
			st_r(e, n, SLJIT_R0);
			return true;
		case 14:
			ld_u(e, SLJIT_R0, m);
			op1(e, SLJIT_MOV_S8, SLJIT_R0, 0, SLJIT_R0, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		default:
			ld_u(e, SLJIT_R0, m);
			op1(e, SLJIT_MOV_S16, SLJIT_R0, 0, SLJIT_R0, 0);
			st_r(e, n, SLJIT_R0);
			return true;
		}

	case 0x7:
		ld_u(e, SLJIT_R0, n);
		op2(e, SLJIT_ADD, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)(int8_t)(op & 0xff));
		st_r(e, n, SLJIT_R0);
		return true;

	case 0x8:
		switch ((op >> 8) & 15)
		{
		case 0: ld_u(e, VAL, 0); ea_disp(e, m, op & 15); mem_write(e, 1, VAL); return true;
		case 1: ld_u(e, VAL, 0); ea_disp(e, m, (op & 15) * 2); mem_write(e, 2, VAL); return true;
		case 4: ea_disp(e, m, op & 15); emit_load(e, 1, 0, true); return true;
		case 5: ea_disp(e, m, (op & 15) * 2); emit_load(e, 2, 0, true); return true;
		case 8:
			ld_s(e, SLJIT_R3, 0);
			sljit_emit_op2u(e->c, SLJIT_SUB | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, (sljit_sw)(int8_t)(op & 0xff));
			set_t_flag(e, SLJIT_EQUAL);
			return true;
		default:
			return false;
		}

	case 0x9:
	{
		uint32_t a, v;
		if (!pc_known)
			return false;
		a = pc + 2 + (uint32_t)(op & 0xff) * 2;
		if (fetch_const(e->cpu, a, 2, &v))
			op1(e, SLJIT_MOV_U32, RN(n), SLJIT_IMM, (sljit_sw)(uint32_t)(int32_t)(int16_t)v);
		else
		{
			movi(e, ADDR, a);
			emit_load(e, 2, n, true);
		}
		return true;
	}

	case 0xc:
		switch ((op >> 8) & 15)
		{
		case 0: ld_u(e, VAL, 0); ea_gbr(e, op & 0xff); mem_write(e, 1, VAL); return true;
		case 1: ld_u(e, VAL, 0); ea_gbr(e, (op & 0xff) * 2); mem_write(e, 2, VAL); return true;
		case 2: ld_u(e, VAL, 0); ea_gbr(e, (op & 0xff) * 4); mem_write(e, 4, VAL); return true;
		case 4: ea_gbr(e, op & 0xff); emit_load(e, 1, 0, true); return true;
		case 5: ea_gbr(e, (op & 0xff) * 2); emit_load(e, 2, 0, true); return true;
		case 6: ea_gbr(e, (op & 0xff) * 4); emit_load(e, 4, 0, false); return true;
		case 7:
			if (!pc_known)
				return false;
			op1(e, SLJIT_MOV_U32, RN(0), SLJIT_IMM,
				(sljit_sw)(((pc + 2) & ~3u) + (uint32_t)(op & 0xff) * 4));
			return true;
		case 8:
			ld_u(e, SLJIT_R3, 0);
			sljit_emit_op2u(e->c, SLJIT_AND | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, op & 0xff);
			set_t_flag(e, SLJIT_EQUAL);
			return true;
		case 9: case 10: case 11:
		{
			sljit_s32 o = ((op >> 8) & 15) == 9 ? SLJIT_AND : ((op >> 8) & 15) == 10 ? SLJIT_XOR : SLJIT_OR;
			ld_u(e, SLJIT_R0, 0);
			op2(e, o, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, op & 0xff);
			st_r(e, 0, SLJIT_R0);
			return true;
		}
		case 12:
			ea_gbr_index(e);
			mem_read(e, 1, VAL);
			sljit_emit_op2u(e->c, SLJIT_AND | SLJIT_SET_Z, VAL, 0, SLJIT_IMM, op & 0xff);
			set_t_flag(e, SLJIT_EQUAL);
			return true;
		default:
		{
			sljit_s32 o = ((op >> 8) & 15) == 13 ? SLJIT_AND : ((op >> 8) & 15) == 14 ? SLJIT_XOR : SLJIT_OR;
			ea_gbr_index(e);
			mem_read(e, 1, VAL);
			op2(e, o, VAL, 0, VAL, 0, SLJIT_IMM, op & 0xff);
			op2(e, SLJIT_AND, VAL, 0, VAL, 0, SLJIT_IMM, 0xff);
			mem_write(e, 1, VAL);
			return true;
		}
		}

	case 0xd:
	{
		uint32_t a, v;
		if (!pc_known)
			return false;
		a = ((pc + 2) & ~3u) + (uint32_t)(op & 0xff) * 4;
		if (fetch_const(e->cpu, a, 4, &v))
			op1(e, SLJIT_MOV_U32, RN(n), SLJIT_IMM, v);
		else
		{
			movi(e, ADDR, a);
			emit_load(e, 4, n, false);
		}
		return true;
	}

	case 0xe:
		op1(e, SLJIT_MOV_U32, RN(n), SLJIT_IMM, (sljit_sw)(uint32_t)(int32_t)(int8_t)(op & 0xff));
		return true;

	default:
		return false;
	}
}

/* ---- control flow ---- */

static bool slot_ok(emitter_t *e, uint16_t slot, bool have_slot, bool pc_known)
{
	if (!have_slot)
		return false;
	if (cls_of(e->cpu, slot) != CLS_NORMAL && cls_of(e->cpu, slot) != CLS_SR)
		return false;
	if (!pc_known && op_uses_pc(slot))
		return false;
	return true;
}

static bool emit_branch(emitter_t *e, uint16_t op, uint32_t addr, uint16_t slot, bool have_slot)
{
	uint32_t pc = addr + 2;
	int n = (op >> 8) & 15;
	uint32_t target = 0;
	bool stat = false;
	const bool rte = (op >> 12) == 0x0 && (op & 0x3f) == 0x2b;
	bool plain;
	int cyc;

	switch (op >> 12)
	{
	case 0xa: case 0xb:
		target = pc + 2 + (uint32_t)(((op << 20) >> 20) * 2);
		stat = true;
		break;
	default:
		break;
	}

	if (!slot_ok(e, slot, have_slot, stat))
		return false;
	plain = rte || cls_of(e->cpu, slot) == CLS_SR;

	if (stat)
		op1(e, SLJIT_MOV_U32, CELL(delay_target), SLJIT_IMM, target);
	else
	{
		switch (op >> 12)
		{
		case 0x0:
			if ((op & 0x3f) == 0x0b)
				op1(e, SLJIT_MOV_U32, VAL2, 0, CELL(pr));
			else if (rte)
			{
				ea_reg(e, 15);
				mem_read(e, 4, VAL2);
				bump(e, 15, 4);
				ea_reg(e, 15);
				mem_read(e, 4, VAL);
				op2(e, SLJIT_AND, VAL, 0, VAL, 0, SLJIT_IMM, SR_MASK);
				op1(e, SLJIT_MOV_U32, CELL(sr), VAL, 0);
				bump(e, 15, 4);
			}
			else
			{
				ld_u(e, VAL2, n);
				op2(e, SLJIT_ADD, VAL2, 0, VAL2, 0, SLJIT_IMM, pc + 2);
				op1(e, SLJIT_MOV_U32, VAL2, 0, VAL2, 0);
			}
			break;
		default:
			ld_u(e, VAL2, n);
			break;
		}
		op1(e, SLJIT_MOV_U32, CELL(delay_target), VAL2, 0);
	}

	if ((op >> 12) == 0xb || ((op >> 12) == 0x0 && (op & 0x3f) == 0x03)
	    || ((op >> 12) == 0x4 && (op & 0x3f) == 0x0b))
		op1(e, SLJIT_MOV_U32, CELL(pr), SLJIT_IMM, pc + 2);

	if (!emit_normal(e, slot, target, stat))
	{
		e->failed = true;
		return false;
	}

	cyc = (rte ? 4 : 2) + cyc_of(e->cpu, slot);
	if (stat && plain)
		hard_exit(e, target, cyc);
	else if (stat)
		direct_exit(e, target, cyc);
	else
		dyn_exit(e, cyc, plain);
	return true;
}

static bool emit_cond(emitter_t *e, uint16_t op, uint32_t addr, uint16_t slot, bool have_slot)
{
	uint32_t pc = addr + 2;
	uint32_t target = pc + 2 + (uint32_t)((int32_t)(int8_t)(op & 0xff) * 2);
	int sel = (op >> 8) & 15;
	bool delayed = sel == 13 || sel == 15;
	bool on_set = sel == 9 || sel == 13;
	sljit_jump *not_taken;

	if (delayed && !slot_ok(e, slot, have_slot, true))
		return false;

	get_t(e, SLJIT_R0);
	not_taken = sljit_emit_cmp(e->c, on_set ? SLJIT_EQUAL : SLJIT_NOT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
	if (delayed)
	{
		op1(e, SLJIT_MOV_U32, CELL(delay_target), SLJIT_IMM, target);
		if (!emit_normal(e, slot, target, true))
		{
			e->failed = true;
			return false;
		}
		if (cls_of(e->cpu, slot) == CLS_SR)
			hard_exit(e, target, 2 + cyc_of(e->cpu, slot));
		else
			direct_exit(e, target, 2 + cyc_of(e->cpu, slot));
	}
	else
		direct_exit(e, target, 3);
	bind(e, not_taken);
	boundary(e, 1, addr + 2);
	return true;
}

/* ------------------------------------------------------------------ */
/* blocks                                                             */
/* ------------------------------------------------------------------ */

static void patch_slots(sh2_jit *j, uint32_t key, void *body)
{
	slot_t *s;
	for (s = j->heads[(key * 2654435761u) >> 16]; s; s = s->next)
		if (s->key == key)
			s->target = body;
}

static block_t *translate_block(Sh2 *cpu, uint32_t key)
{
	sh2_jit *j = cpu->jit.get();
	block_t *b;
	emitter_t e;
	sljit_label *body, *watch_label = nullptr;
	uint32_t pc = key;
	int count = 0, n;
	bool open = true, hold = false;
	void *code;
	uint16_t op;

	if (j->count * 2 >= j->table_size && !grow(j))
		return nullptr;
	b = lookup(j, key);
	b->key = key;
	b->fn = nullptr;
	b->body = nullptr;
	b->watch_entry = nullptr;
	b->code = nullptr;
	b->size = 0;
	b->ram = false;
	j->count++;
	j->translating_ram = false;

	if (!fetch_code(cpu, key, &op))
		return b;

	e.exit_count = 0;
	e.ret_count = 0;
	e.failed = false;
	e.hold = false;
	e.j = j;
	e.cpu = cpu;
	e.states = cpu->fetch_states[(key >> 24) & 7] ? cpu->fetch_states[(key >> 24) & 7] : 1;
	e.c = sljit_create_compiler(nullptr);
	if (!e.c)
		return b;
	sljit_emit_enter(e.c, 0, SLJIT_ARGS3(W, P, W, W), 6, 6, 0);
	if (key == j->watch)
	{
		sljit_jump *to_body = sljit_emit_jump(e.c, SLJIT_JUMP);
		watch_label = sljit_emit_label(e.c);
		op2(&e, SLJIT_SUB, SLJIT_R0, 0, LIMIT, 0, PENDING, 0);
		sljit_jump *no = sljit_emit_cmp(e.c, SLJIT_SIG_LESS_EQUAL, SLJIT_R0, 0, SLJIT_IMM, j->watch_len);
		emit_exit_now(&e, key);
		body = sljit_emit_label(e.c);
		sljit_set_label(to_body, body);
		sljit_set_label(no, body);
	}
	else
		body = sljit_emit_label(e.c);

	while (count < BLOCK_MAX_INSNS && !e.failed)
	{
		uint16_t slot = 0;
		bool have_slot;
		int cls;

		if (!fetch_code(cpu, pc, &op))
			break;
		cls = cls_of(cpu, op);
		have_slot = fetch_code(cpu, pc + 2, &slot);
		hold = false;
		e.hold = false;
		if (cpu->hold_enable)
		{
			const bool delayed = cls == CLS_BRANCH || (cls == CLS_COND && (op & 0x0400));
			e.hold = delayed && have_slot && sh2_irq_disabling(slot);
			hold = (cls == CLS_NORMAL || cls == CLS_SR) && sh2_irq_disabling(op);
		}

		if (cls == CLS_NONE)
		{
			if (count == 0)
				break;
			emit_fallback(&e, pc);
			open = false;
			break;
		}
		if (cls == CLS_BRANCH)
		{
			if (!emit_branch(&e, op, pc, slot, have_slot))
			{
				if (count == 0)
					break;
				emit_fallback(&e, pc);
			}
			else
				count++;
			open = false;
			break;
		}
		if (cls == CLS_COND)
		{
			if (!emit_cond(&e, op, pc, slot, have_slot))
			{
				if (count == 0)
					break;
				emit_fallback(&e, pc);
				open = false;
				break;
			}
			count++;
			pc += 2;
			continue;
		}
		if (!emit_normal(&e, op, pc + 2, true))
		{
			if (count == 0)
				break;
			emit_fallback(&e, pc);
			open = false;
			break;
		}
		count++;
		pc += 2;
		if (cls == CLS_SR)
		{
			e.hold = hold;
			hard_exit(&e, pc, cyc_of(cpu, op));
			open = false;
			break;
		}
		if (hold)
			hold_boundary(&e, cyc_of(cpu, op), pc);
		else
			boundary(&e, cyc_of(cpu, op), pc);
	}
	if (open && hold && !e.failed)
	{
		op1(&e, SLJIT_MOV_U8, CELL(irq_hold), SLJIT_IMM, 1);
		emit_exit_now(&e, pc);
		open = false;
	}

	if (count == 0 || e.failed)
	{
		sljit_free_compiler(e.c);
		return b;
	}
	if (open)
		chain(&e, pc);
	for (n = 0; n < e.exit_count; n++)
	{
		bind(&e, e.exits[n].jump);
		if (e.exits[n].hold)
			op1(&e, SLJIT_MOV_U8, CELL(irq_hold), SLJIT_IMM, 1);
		emit_exit_now(&e, e.exits[n].pc);
	}
	emit_epilogue(&e);
	if (e.failed)
	{
		sljit_free_compiler(e.c);
		return b;
	}

	code = j->alloc->generate(e.c);
	if (code)
	{
		b->code = code;
		b->fn = (block_fn)code;
		b->body = reinterpret_cast<void *>(sljit_get_label_addr(body));
		b->size = sljit_get_generated_code_size(e.c);
		j->code_size += b->size;
		b->watch_entry = watch_label ? reinterpret_cast<void *>(sljit_get_label_addr(watch_label)) : nullptr;
		patch_slots(j, key, key == j->watch && b->watch_entry ? b->watch_entry : b->body);
	}
	sljit_free_compiler(e.c);
	return b;
}

static block_t *translate(Sh2 *cpu, uint32_t key)
{
	sh2_jit *j = cpu->jit.get();
	block_t *b = translate_block(cpu, key);
	if (b)
		b->ram = j->translating_ram;
	return b;
}

static void drop_ram(Sh2 *cpu)
{
	sh2_jit *j = cpu->jit.get();
	uint32_t n, i;

	cpu->code_dirty = false;
	j->stat_drops++;
	for (slot_chunk_t *ch = j->chunks.get(); ch; ch = ch->next.get())
		for (n = 0; n < ch->used; n++)
		{
			const block_t *b = lookup(j, ch->slots[n].key);
			if (b->key == ch->slots[n].key && b->ram)
				ch->slots[n].target = j->exit_body;
		}
	std::unique_ptr<block_t[]> t(new (std::nothrow) block_t[j->table_size]);
	if (!t)
	{
		cpu->jit_flush();
		return;
	}
	for (i = 0; i < j->table_size; i++)
		t[i].key = KEY_NONE;
	std::unique_ptr<block_t[]> old = std::move(j->table);
	j->table = std::move(t);
	for (i = 0; i < j->table_size; i++)
	{
		if (old[i].key == KEY_NONE)
			continue;
		if (!old[i].ram)
		{
			*lookup(j, old[i].key) = old[i];
			continue;
		}
		if (old[i].code)
			j->alloc->free_code(old[i].code);
		j->code_size -= old[i].size;
		j->count--;
		j->stat_dropped++;
	}
	clear_marks(j);
	ind_clear(j);
}

void Sh2::jit_written(uint32_t address, uint32_t size)
{
	uint32_t a, end;
	if (!jit || !size)
		return;
	a = address & amask;
	end = (address + size - 1) & amask;
	for (a >>= SH2_CODE_SHIFT; a <= end >> SH2_CODE_SHIFT; a++)
		if (jit->map[a])
		{
			code_dirty = true;
			return;
		}
}

static bool make_exit_stub(sh2_jit *j)
{
	sljit_compiler *c = sljit_create_compiler(nullptr);
	sljit_label *body;
	if (!c)
		return false;
	sljit_emit_enter(c, 0, SLJIT_ARGS3(W, P, W, W), 6, 6, 0);
	body = sljit_emit_label(c);
	sljit_emit_return(c, SLJIT_MOV, PENDING, 0);
	j->exit_code = j->alloc->generate(c);
	if (j->exit_code)
		j->exit_body = reinterpret_cast<void *>(sljit_get_label_addr(body));
	sljit_free_compiler(c);
	return j->exit_code != nullptr;
}

static void build_pages(Sh2 *cpu)
{
	sh2_jit *j = cpu->jit.get();
	uint32_t p;
	for (p = 0; p < PAGE_COUNT; p++)
	{
		uint32_t base = p << PAGE_SHIFT;
		const Sh2::Region *r = nullptr;
		int i;
		j->rd[p] = j->wr[p] = nullptr;
		if ((uint64_t)base + PAGE_SIZE > SH2_IO_BASE)
			continue;
		for (i = 0; i < cpu->region_count; i++)
		{
			const Sh2::Region *c = &cpu->regions[i];
			uint32_t off = base - c->base;
			if (c->bypass)
				continue;
			if (off < c->size && (uint64_t)off + PAGE_SIZE <= c->size)
			{
				r = c;
				break;
			}
			if ((uint64_t)c->base < (uint64_t)base + PAGE_SIZE && (uint64_t)c->base + c->size > base)
				break;
		}
		if (!r)
			continue;
		j->rd[p] = reinterpret_cast<uint8_t *>((uintptr_t)r->data - r->base);
		if (r->writable)
			j->wr[p] = j->rd[p];
	}
}

void Sh2JitFree::operator()(sh2_jit *j) const
{
	delete j;
}

bool Sh2::jit_attach(JitAlloc *alloc)
{
	uint32_t i;
	const char *env;
	jit_detach();
	core::Owned<sh2_jit, Sh2JitFree> owned(new (std::nothrow) sh2_jit{});
	sh2_jit *j = owned.get();
	if (!j)
		return false;
	j->alloc = alloc;
	j->table_size = 4096;
	j->watch = KEY_NONE;
	j->table.reset(new (std::nothrow) block_t[j->table_size]);
	j->rd.reset(new (std::nothrow) uint8_t *[PAGE_COUNT]());
	j->wr.reset(new (std::nothrow) uint8_t *[PAGE_COUNT]());
	j->map.reset(static_cast<uint8_t *>(calloc((size_t)1 << (32 - SH2_CODE_SHIFT), 1)));
	j->map_page.reset(new (std::nothrow) uint8_t[PAGE_COUNT]());
	j->map_list.reset(new (std::nothrow) uint32_t[PAGE_COUNT]());
	j->ind.reset(new (std::nothrow) ind_t[IND_SIZE]);
	j->heads.reset(new (std::nothrow) slot_t *[SLOT_HEADS]());
	if (!j->table || !j->rd || !j->wr || !j->map || !j->map_page || !j->map_list || !j->ind || !j->heads)
		return false;
	for (i = 0; i < j->table_size; i++)
		j->table[i].key = KEY_NONE;
	if (!make_exit_stub(j))
		return false;
	ind_clear(j);
	jit = std::move(owned);
	code_map = j->map.get();
	code_dirty = false;
	build_pages(this);
	env = getenv("SCEMU_SH2_JIT");
	jit_enabled = !(env && atoi(env) == 0);
	return true;
}

void Sh2::jit_remap()
{
	sh2_jit *j = jit.get();
	int i;
	if (!j)
		return;
	for (i = 0; i < region_count; i++)
	{
		const Sh2::Region *c = &regions[i];
		uint32_t p;
		if ((c->base & (PAGE_SIZE - 1)) || (c->size & (PAGE_SIZE - 1)))
		{
			build_pages(this);
			return;
		}
		for (p = c->base >> PAGE_SHIFT; p < (c->base + c->size) >> PAGE_SHIFT; p++)
		{
			j->rd[p] = c->bypass ? nullptr : reinterpret_cast<uint8_t *>((uintptr_t)c->data - c->base);
			j->wr[p] = c->writable ? j->rd[p] : nullptr;
		}
	}
}

void Sh2::jit_flush()
{
	sh2_jit *j = jit.get();
	uint32_t i;
	if (!j)
		return;
	for (i = 0; i < j->table_size; i++)
	{
		if (j->table[i].key != KEY_NONE && j->table[i].code)
			j->alloc->free_code(j->table[i].code);
		j->table[i].key = KEY_NONE;
	}
	std::fill_n(j->heads.get(), SLOT_HEADS, nullptr);
	j->chunks.reset();
	j->count = 0;
	j->code_size = 0;
	clear_marks(j);
	ind_clear(j);
	code_dirty = false;
	j->watch = KEY_NONE;
	idle.unwatch();
	build_pages(this);
}

void Sh2::jit_detach()
{
	sh2_jit *j = jit.get();
	if (!j)
		return;
	jit_flush();
	if (j->exit_code)
		j->alloc->free_code(j->exit_code);
	jit.reset();
	code_map = nullptr;
	code_dirty = false;
	jit_enabled = false;
}

size_t Sh2::jit_code_size() const
{
	return jit ? jit->code_size : 0;
}

size_t Sh2::jit_block_count() const
{
	return jit ? jit->count : 0;
}

void Sh2::jit_stats(uint64_t out[4]) const
{
	out[0] = jit ? jit->stat_blocks_run : 0;
	out[1] = jit ? jit->stat_fallbacks : 0;
	out[2] = jit ? jit->stat_interrupts : 0;
	out[3] = jit ? jit->stat_flushes : 0;
}

#else

void Sh2JitFree::operator()(sh2_jit *) const {}

int Sh2::jit_run(int budget)
{
	int ran = 0;
	while (ran < budget)
		ran += step();
	return ran;
}

bool Sh2::jit_attach(JitAlloc *alloc) { (void)alloc; return false; }
void Sh2::jit_detach() {}
void Sh2::jit_flush() {}
void Sh2::jit_written(uint32_t address, uint32_t size) { (void)address; (void)size; }
void Sh2::jit_remap() {}
size_t Sh2::jit_code_size() const { return 0; }
size_t Sh2::jit_block_count() const { return 0; }
void Sh2::jit_stats(uint64_t out[4]) const { out[0] = out[1] = out[2] = out[3] = 0; }

#endif
}
