#ifndef SCEMU_STATE_H
#define SCEMU_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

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
   skipped.  So hints never refuse a load, and an item may become a hint under its number. */

#define STATE_MAGIC "SCEMUST5"

#define STATE_HINT(id) ((id) | 0x8000u)

#define STATE_TAG(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* ---------------------------------------------------------------- the stream */

typedef struct state_writer
{
	uint8_t *p;
	size_t size;
} state_writer_t;

static inline void put8(state_writer_t *w, uint8_t v)
{
	if (w->p)
		w->p[w->size] = v;
	w->size++;
}

static inline void put16(state_writer_t *w, uint16_t v) { put8(w, (uint8_t)v); put8(w, (uint8_t)(v >> 8)); }
static inline void put32(state_writer_t *w, uint32_t v) { put16(w, (uint16_t)v); put16(w, (uint16_t)(v >> 16)); }
static inline void put64(state_writer_t *w, uint64_t v) { put32(w, (uint32_t)v); put32(w, (uint32_t)(v >> 32)); }

static inline void put_bytes(state_writer_t *w, const void *data, size_t n)
{
	if (w->p)
		memcpy(w->p + w->size, data, n);
	w->size += n;
}

typedef struct state_reader
{
	const uint8_t *p;
	size_t size, at;
	bool ok;
} state_reader_t;

static inline uint8_t get8(state_reader_t *r)
{
	if (r->at >= r->size)
	{
		r->ok = false;
		return 0;
	}
	return r->p[r->at++];
}

static inline uint16_t get16(state_reader_t *r) { uint16_t lo = get8(r); return (uint16_t)(lo | (get8(r) << 8)); }
static inline uint32_t get32(state_reader_t *r) { uint32_t lo = get16(r); return lo | ((uint32_t)get16(r) << 16); }
static inline uint64_t get64(state_reader_t *r) { uint64_t lo = get32(r); return lo | ((uint64_t)get32(r) << 32); }

static inline void get_bytes(state_reader_t *r, void *data, size_t n)
{
	if (r->at + n > r->size)
	{
		r->ok = false;
		memset(data, 0, n);
		r->at = r->size;
		return;
	}
	memcpy(data, r->p + r->at, n);
	r->at += n;
}

/* ---------------------------------------------------------------- what is registered */

enum { STATE_PLAIN, STATE_BOOL, STATE_CUSTOM };

typedef void (*state_put_fn)(state_writer_t *w, void *user);
typedef void (*state_get_fn)(state_reader_t *r, void *user);

/* `count` cells of `elem` bytes, `stride` apart, so one field of an array of structs is one item */
typedef struct state_item
{
	void *p;
	uint32_t elem, count, stride;
	uint16_t id;
	uint8_t kind;
	state_put_fn put;
	state_get_fn get;
	void *user;
} state_item_t;

typedef struct state_chunk
{
	uint32_t tag;
	uint32_t first, count;
} state_chunk_t;

#define STATE_MAX_CHUNKS 64
#define STATE_MAX_ITEMS 1024
#define STATE_MAX_RESTORE 24

typedef struct state_restore
{
	bool (*fn)(void *user);
	void *user;
} state_restore_t;

typedef struct state_registry
{
	uint32_t model, flags;
	uint64_t rom_id, frame;
	state_chunk_t chunks[STATE_MAX_CHUNKS];
	uint32_t chunk_count;
	state_item_t items[STATE_MAX_ITEMS];
	uint32_t item_count;
	state_restore_t restore[STATE_MAX_RESTORE];
	uint32_t restore_count;
	bool overflow;
} state_registry_t;

static inline void state_begin(state_registry_t *reg, uint32_t model, uint64_t rom_id, uint64_t frame)
{
	memset(reg, 0, sizeof(*reg));
	reg->model = model;
	reg->rom_id = rom_id;
	reg->frame = frame;
}

/* a board with a part the model alone does not name sets a flag a load has to match */
static inline void state_flags(state_registry_t *reg, uint32_t flags)
{
	reg->flags |= flags;
}

/* the chunk the items that follow belong to */
static inline void state_chunk(state_registry_t *reg, const char *tag)
{
	if (reg->chunk_count >= STATE_MAX_CHUNKS)
	{
		reg->overflow = true;
		return;
	}
	const uint32_t t = STATE_TAG(tag[0], tag[1], tag[2], tag[3]);
	for (uint32_t n = 0; n < reg->chunk_count; n++)
		if (reg->chunks[n].tag == t)
			reg->overflow = true;
	state_chunk_t *c = &reg->chunks[reg->chunk_count++];
	c->tag = t;
	c->first = reg->item_count;
	c->count = 0;
}

/* one of several alike: three characters and the instance's digit */
static inline void state_chunk_n(state_registry_t *reg, const char *tag, unsigned n)
{
	const char full[4] = { tag[0], tag[1], tag[2], (char)(n < 10 ? '0' + n : 'A' + n - 10) };
	state_chunk(reg, full);
}

static inline state_item_t *state_add(state_registry_t *reg, unsigned id)
{
	if (reg->item_count >= STATE_MAX_ITEMS || reg->chunk_count == 0 || (id & 0x7fff) == 0 || id > 0xffff)
	{
		reg->overflow = true;
		return NULL;
	}
	state_chunk_t *c = &reg->chunks[reg->chunk_count - 1];
	for (uint32_t n = 0; n < c->count; n++)
		if (((reg->items[c->first + n].id ^ id) & 0x7fff) == 0)
		{
			reg->overflow = true;
			return NULL;
		}
	c->count++;
	state_item_t *it = &reg->items[reg->item_count++];
	memset(it, 0, sizeof(*it));
	it->id = (uint16_t)id;
	return it;
}

static inline void state_cells(state_registry_t *reg, unsigned id, void *p, size_t elem, size_t count, size_t stride, int kind)
{
	state_item_t *it = state_add(reg, id);
	if (!it)
		return;
	if (elem != 1 && elem != 2 && elem != 4 && elem != 8)
	{
		reg->overflow = true;
		return;
	}
	it->p = p;
	it->elem = (uint32_t)elem;
	it->count = (uint32_t)count;
	it->stride = (uint32_t)stride;
	it->kind = (uint8_t)kind;
}

static inline void state_custom(state_registry_t *reg, unsigned id, state_put_fn put, state_get_fn get, void *user)
{
	state_item_t *it = state_add(reg, id);
	if (!it)
		return;
	if (id & 0x8000)
	{
		reg->overflow = true;
		return;
	}
	it->kind = STATE_CUSTOM;
	it->put = put;
	it->get = get;
	it->user = user;
}

/* run once every chunk is read, in registration order; false refuses the stream */
static inline void state_after_load(state_registry_t *reg, bool (*fn)(void *user), void *user)
{
	if (reg->restore_count >= STATE_MAX_RESTORE)
	{
		reg->overflow = true;
		return;
	}
	reg->restore[reg->restore_count].fn = fn;
	reg->restore[reg->restore_count].user = user;
	reg->restore_count++;
}

/* one cell, a whole array, `n` cells behind a pointer, one field of `n` structs, one bool; `id` is the
   item's number, from 1 to 0x7fff, its own within the chunk, or STATE_HINT of it for a hint */
#define state_var(reg, id, x)            state_cells((reg), (id), &(x), sizeof(x), 1, sizeof(x), STATE_PLAIN)
#define state_array(reg, id, a)          state_cells((reg), (id), (a), sizeof((a)[0]), sizeof(a) / sizeof((a)[0]), sizeof((a)[0]), STATE_PLAIN)
#define state_block(reg, id, p, n)       state_cells((reg), (id), (p), sizeof((p)[0]), (n), sizeof((p)[0]), STATE_PLAIN)
#define state_field(reg, id, a, n, f)    state_cells((reg), (id), &(a)[0].f, sizeof((a)[0].f), (n), sizeof((a)[0]), STATE_PLAIN)
#define state_bool(reg, id, x)           state_cells((reg), (id), &(x), 1, 1, 1, STATE_BOOL)
#define state_bool_field(reg, id, a, n, f) state_cells((reg), (id), &(a)[0].f, 1, (n), sizeof((a)[0]), STATE_BOOL)

/* ---------------------------------------------------------------- the whole stream */

size_t state_size(const state_registry_t *reg);
size_t state_save(const state_registry_t *reg, void *buffer, size_t size);
bool state_load(state_registry_t *reg, const void *buffer, size_t size);
/* what a stream is for, from its header alone */
bool state_peek(const void *buffer, size_t size, uint32_t *model, uint64_t *rom_id, uint64_t *frame);

#endif
