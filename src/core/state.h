#ifndef SCEMU_STATE_H
#define SCEMU_STATE_H

#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <type_traits>

/* The state stream: a header naming the model and the ROM set, then tagged chunks of numbered items,
   every field little-endian at a fixed width, so a state does not depend on the host's layout,
   endianness or build.  A board registers its chunks and every chip registers its own items into
   them, and the writer and the reader walk that registration; a chip whose state is not an array
   of cells — a ring saved from its head — registers a pair of callbacks instead.

   An item's number is its identity within its chunk and is never used again: an item whose shape
   or meaning changes takes a new number and the old one is retired, so the numbers a stream holds
   say which layout wrote it.  A load takes a stream whose items are exactly the registered ones,
   each at its registered size, in any order.  Unknown chunks are skipped, missing ones refused.

   A hint is an item the machine goes on rightly without, and the machine's registration says which
   are: its hint is loaded from a stream that has the number at the same size, as a hint or not,
   and cleared otherwise.  The stream's own mark only lets a number the machine does not know be
   skipped.  So hints never refuse a load, and an item may become a hint under its number.  A number
   registered as retired, an item removed, is skipped wherever a stream has it and never written. */

#define STATE_MAGIC "SCEMUST5"

namespace scemu::core
{

constexpr uint32_t state_hint(uint32_t id) { return id | 0x8000u; }

constexpr uint32_t state_tag(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a | b << 8 | c << 16 | d << 24; }

/* ---------------------------------------------------------------- the stream */

class StateWriter
{
public:
	uint8_t *p;
	size_t size;

	void put8(uint8_t v)
	{
		if (p)
			p[size] = v;
		size++;
	}
	void put16(uint16_t v) { put8((uint8_t)v); put8((uint8_t)(v >> 8)); }
	void put32(uint32_t v) { put16((uint16_t)v); put16((uint16_t)(v >> 16)); }
	void put64(uint64_t v) { put32((uint32_t)v); put32((uint32_t)(v >> 32)); }
	void put_bytes(const void *data, size_t n)
	{
		if (p)
			memcpy(p + size, data, n);
		size += n;
	}
};

class StateReader
{
public:
	const uint8_t *p;
	size_t size, at;
	bool ok;

	uint8_t get8()
	{
		if (at >= size)
		{
			ok = false;
			return 0;
		}
		return p[at++];
	}
	uint16_t get16() { uint16_t lo = get8(); return (uint16_t)(lo | (get8() << 8)); }
	uint32_t get32() { uint32_t lo = get16(); return lo | ((uint32_t)get16() << 16); }
	uint64_t get64() { uint64_t lo = get32(); return lo | ((uint64_t)get32() << 32); }
	void get_bytes(void *data, size_t n)
	{
		if (at + n > size)
		{
			ok = false;
			memset(data, 0, n);
			at = size;
			return;
		}
		memcpy(data, p + at, n);
		at += n;
	}
};

/* ---------------------------------------------------------------- what is registered */

enum { STATE_PLAIN, STATE_BOOL, STATE_CUSTOM, STATE_RETIRED };


constexpr int STATE_MAX_CHUNKS = 64;
constexpr int STATE_MAX_ITEMS = 1024;
constexpr int STATE_MAX_RESTORE = 24;

template <class T> struct is_std_array : std::false_type {};
template <class T, size_t N> struct is_std_array<std::array<T, N>> : std::true_type {};

class StateRegistry
{
public:
	using GetFn = void (*)(StateReader *r, void *user);
	using PutFn = void (*)(StateWriter *w, void *user);

	/* `count` cells of `elem` bytes, `stride` apart, so one field of an array of structs is one item */
	struct Item
	{
		void *p;
		uint32_t elem, count, stride;
		uint16_t id;
		uint8_t kind;
		PutFn put;
		GetFn get;
		void *user;
	};

	struct Chunk
	{
		uint32_t tag;
		uint32_t first, count;
	};

	struct Restore
	{
		bool (*fn)(void *user);
		void *user;
	};

	uint32_t model, flags;
	uint64_t rom_id, frame;
	Chunk chunks[STATE_MAX_CHUNKS];
	uint32_t chunk_count;
	Item items[STATE_MAX_ITEMS];
	uint32_t item_count;
	Restore restore[STATE_MAX_RESTORE];
	uint32_t restore_count;
	bool overflow;

	void begin(uint32_t model_id, uint64_t rom, uint64_t at_frame)
	{
		memset(this, 0, sizeof(*this));
		model = model_id;
		rom_id = rom;
		frame = at_frame;
	}

	/* a board with a part the model alone does not name sets a flag a load has to match */
	void add_flags(uint32_t f) { flags |= f; }

	/* the chunk the items that follow belong to */
	void chunk(const char *tag)
	{
		if (chunk_count >= STATE_MAX_CHUNKS)
		{
			overflow = true;
			return;
		}
		const uint32_t t = state_tag(tag[0], tag[1], tag[2], tag[3]);
		for (uint32_t n = 0; n < chunk_count; n++)
			if (chunks[n].tag == t)
				overflow = true;
		Chunk *c = &chunks[chunk_count++];
		c->tag = t;
		c->first = item_count;
		c->count = 0;
	}

	/* one of several alike: three characters and the instance's digit */
	void chunk(const char *tag, unsigned n)
	{
		const char full[4] = { tag[0], tag[1], tag[2], (char)(n < 10 ? '0' + n : 'A' + n - 10) };
		chunk(full);
	}

	/* one cell, a whole array, `n` cells behind a pointer, one cell of each of `n` structs (`first` the cell of
	   the first), and the same for bools; `id` is the item's number, from 1 to 0x7fff, its own within the chunk,
	   or STATE_HINT of it for a hint */
	template <class T> void var(unsigned id, T &x)
	{
		static_assert(!std::is_array_v<T> && !is_std_array<T>::value, "an array is registered with array()");
		cells<T>(id, &x, 1, sizeof(T), STATE_PLAIN);
	}
	template <class T, size_t N> void array(unsigned id, T (&a)[N]) { cells<T>(id, a, N, sizeof(T), STATE_PLAIN); }
	template <class T, size_t N> void array(unsigned id, std::array<T, N> &a) { cells<T>(id, a.data(), N, sizeof(T), STATE_PLAIN); }
	template <class T> void block(unsigned id, T *p, size_t n) { cells<T>(id, p, n, sizeof(T), STATE_PLAIN); }
	template <class S, class T> void field(unsigned id, S *a, size_t n, T *first)
	{
		cells<T>(id, first, n, sizeof(S), STATE_PLAIN);
	}
	template <class T> void flag(unsigned id, T &x)
	{
		static_assert(sizeof(T) == 1);
		cells<T>(id, &x, 1, 1, STATE_BOOL);
	}
	template <class T, size_t N> void flag_array(unsigned id, T (&a)[N])
	{
		static_assert(sizeof(T) == 1);
		cells<T>(id, a, N, 1, STATE_BOOL);
	}
	template <class T, size_t N> void flag_array(unsigned id, std::array<T, N> &a)
	{
		static_assert(sizeof(T) == 1);
		cells<T>(id, a.data(), N, 1, STATE_BOOL);
	}
	template <class S, class T> void flag_field(unsigned id, S *a, size_t n, T *first)
	{
		static_assert(sizeof(T) == 1);
		cells<T>(id, first, n, sizeof(S), STATE_BOOL);
	}

	void custom(unsigned id, PutFn put, GetFn get, void *user)
	{
		Item *it = add(id);
		if (!it)
			return;
		if (id & 0x8000)
		{
			overflow = true;
			return;
		}
		it->kind = STATE_CUSTOM;
		it->put = put;
		it->get = get;
		it->user = user;
	}

	/* the number of an item removed from the chunk, which older streams still hold: skipped on a load, never written */
	void retired(unsigned id)
	{
		Item *it = add(id);
		if (!it)
			return;
		if (id & 0x8000)
		{
			overflow = true;
			return;
		}
		it->kind = STATE_RETIRED;
	}

	/* run once every chunk is read, in registration order; false refuses the stream */
	void after_load(bool (*fn)(void *user), void *user)
	{
		if (restore_count >= STATE_MAX_RESTORE)
		{
			overflow = true;
			return;
		}
		restore[restore_count].fn = fn;
		restore[restore_count].user = user;
		restore_count++;
	}

	/* the whole stream */
	size_t size() const;
	size_t save(void *buffer, size_t space) const;
	bool load(const void *buffer, size_t length);
	/* what a stream is for, from its header alone */
	static bool peek(const void *buffer, size_t length, uint32_t *model, uint64_t *rom_id, uint64_t *frame);

private:
	Item *add(unsigned id)
	{
		if (item_count >= STATE_MAX_ITEMS || chunk_count == 0 || (id & 0x7fff) == 0 || id > 0xffff)
		{
			overflow = true;
			return nullptr;
		}
		Chunk *c = &chunks[chunk_count - 1];
		for (uint32_t n = 0; n < c->count; n++)
			if (((items[c->first + n].id ^ id) & 0x7fff) == 0)
			{
				overflow = true;
				return nullptr;
			}
		c->count++;
		Item *it = &items[item_count++];
		memset(it, 0, sizeof(*it));
		it->id = (uint16_t)id;
		return it;
	}

	template <class T> void cells(unsigned id, T *p, size_t count, size_t stride, int kind)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8, "a cell is 1, 2, 4 or 8 bytes");
		Item *it = add(id);
		if (!it)
			return;
		it->p = p;
		it->elem = (uint32_t)sizeof(T);
		it->count = (uint32_t)count;
		it->stride = (uint32_t)stride;
		it->kind = (uint8_t)kind;
	}
};

static_assert(std::is_standard_layout_v<StateRegistry>);

}

#endif
