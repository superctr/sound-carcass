#include <new>
#include <memory>
#include <cstring>
#include "core/state.h"

namespace scemu::core
{

/* ---------------------------------------------------------------- one item */

static void put_item(StateWriter *w, const StateRegistry::Item *it)
{
	if (it->kind == STATE_CUSTOM)
	{
		it->put(w, it->user);
		return;
	}
	const uint8_t *p = static_cast<const uint8_t *>(it->p);
	if (it->elem == 1 && it->stride == 1)
	{
		if (it->kind == STATE_BOOL)
			for (uint32_t n = 0; n < it->count; n++)
				w->put8(p[n] ? 1 : 0);
		else
			w->put_bytes(p, it->count);
		return;
	}
	for (uint32_t n = 0; n < it->count; n++, p += it->stride)
	{
		uint64_t v = 0;
		memcpy(&v, p, it->elem);
		switch (it->elem)
		{
		case 1: w->put8(it->kind == STATE_BOOL ? (v ? 1 : 0) : (uint8_t)v); break;
		case 2: w->put16(v); break;
		case 4: w->put32(v); break;
		default: w->put64(v); break;
		}
	}
}

static void get_item(StateReader *r, const StateRegistry::Item *it)
{
	if (it->kind == STATE_CUSTOM)
	{
		it->get(r, it->user);
		return;
	}
	uint8_t *p = static_cast<uint8_t *>(it->p);
	if (it->kind != STATE_BOOL && it->elem == 1 && it->stride == 1)
	{
		r->get_bytes(p, it->count);
		return;
	}
	for (uint32_t n = 0; n < it->count; n++, p += it->stride)
	{
		if (it->kind == STATE_BOOL)
		{
			*(bool *)p = r->get8() != 0;
			continue;
		}
		uint64_t v;
		switch (it->elem)
		{
		case 1: v = r->get8(); break;
		case 2: v = r->get16(); break;
		case 4: v = r->get32(); break;
		default: v = r->get64(); break;
		}
		memcpy(p, &v, it->elem);
	}
}

/* ---------------------------------------------------------------- the whole */

static void patch32(uint8_t *out, size_t at, uint32_t v)
{
	if (!out)
		return;
	out[at] = v;
	out[at + 1] = v >> 8;
	out[at + 2] = v >> 16;
	out[at + 3] = v >> 24;
}

static size_t write_state(const StateRegistry *reg, uint8_t *out)
{
	StateWriter w = { out, 0 };
	w.put_bytes(STATE_MAGIC, 8);
	w.put32(reg->model);
	w.put32(reg->flags);
	w.put64(reg->rom_id);
	w.put64(reg->frame);
	w.put32(reg->chunk_count);

	for (uint32_t n = 0; n < reg->chunk_count; n++)
	{
		const StateRegistry::Chunk *c = &reg->chunks[n];
		w.put32(c->tag);
		const size_t size_at = w.size;
		w.put32(0);
		const size_t start = w.size;
		for (uint32_t k = 0; k < c->count; k++)
		{
			const StateRegistry::Item *it = &reg->items[c->first + k];
			if (it->kind == STATE_RETIRED)
				continue;
			w.put16(it->id);
			const size_t item_at = w.size;
			w.put32(0);
			put_item(&w, it);
			patch32(out, item_at, w.size - item_at - 4);
		}
		patch32(out, size_at, w.size - start);
	}
	return w.size;
}

size_t StateRegistry::size() const
{
	if (overflow)
		return 0;
	return write_state(this, nullptr);
}

size_t StateRegistry::save(void *buffer, size_t space) const
{
	const size_t need = size();
	if (!need || space < need)
		return 0;
	return write_state(this, static_cast<uint8_t *>(buffer));
}

static bool get_header(StateReader *r, uint32_t *model, uint32_t *flags, uint64_t *rom_id, uint64_t *frame,
                       uint32_t *chunk_count)
{
	char magic[8];
	r->get_bytes(magic, 8);
	*model = r->get32();
	*flags = r->get32();
	*rom_id = r->get64();
	*frame = r->get64();
	*chunk_count = r->get32();
	return r->ok && memcmp(magic, STATE_MAGIC, 8) == 0;
}

static void clear_item(const StateRegistry::Item *it)
{
	uint8_t *p = static_cast<uint8_t *>(it->p);
	for (uint32_t n = 0; n < it->count; n++, p += it->stride)
		memset(p, 0, it->elem);
}

/* a chunk's items, each found by its number: all of the registered ones, once each, at their sizes.  What the
   machine registers as a hint is one whatever the stream wrote it as: taken at its size, skipped at another,
   cleared where the stream has not got it.  A number the machine does not know is skipped where the stream
   wrote it as a hint */
static bool read_items(const StateRegistry *reg, const StateRegistry::Chunk *c, StateReader *body)
{
	uint8_t seen[STATE_MAX_ITEMS / 8] = { 0 };
	uint32_t next = 0;
	while (body->at < body->size)
	{
		const uint16_t id = body->get16();
		const uint32_t len = body->get32();
		if (!body->ok || len > body->size - body->at)
			return false;
		uint32_t k = next;
		for (uint32_t n = 0; n < c->count && ((reg->items[c->first + k].id ^ id) & 0x7fff); n++)
			k = k + 1 < c->count ? k + 1 : 0;
		const StateRegistry::Item *it = &reg->items[c->first + (c->count ? k : 0)];
		const bool known = c->count && !((it->id ^ id) & 0x7fff);
		if (known ? it->kind == STATE_RETIRED || ((it->id & 0x8000) && len != (size_t)it->elem * it->count) : (id & 0x8000) != 0)
		{
			body->at += len;
			continue;
		}
		if (!known)
			return false;
		if (seen[k >> 3] & (1u << (k & 7)))
			return false;
		seen[k >> 3] |= 1u << (k & 7);
		if (it->kind != STATE_CUSTOM && len != (size_t)it->elem * it->count)
			return false;
		StateReader item = { body->p + body->at, len, 0, true };
		get_item(&item, it);
		if (!item.ok || item.at != item.size)
			return false;
		body->at += len;
		next = k + 1 < c->count ? k + 1 : 0;
	}
	for (uint32_t k = 0; k < c->count; k++)
	{
		if ((seen[k >> 3] & (1u << (k & 7))) || reg->items[c->first + k].kind == STATE_RETIRED)
			continue;
		if (!(reg->items[c->first + k].id & 0x8000))
			return false;
		clear_item(&reg->items[c->first + k]);
	}
	return true;
}

/* the chunks the registry knows, read into the machine; a chunk it does not know is skipped */
static bool read_chunks(StateRegistry *reg, const void *buffer, size_t size)
{
	StateReader r = { static_cast<const uint8_t *>(buffer), size, 0, true };
	uint32_t model, flags, chunk_count;
	uint64_t rom_id, frame;
	if (!get_header(&r, &model, &flags, &rom_id, &frame, &chunk_count))
		return false;

	uint64_t seen = 0;
	for (uint32_t n = 0; n < chunk_count; n++)
	{
		const uint32_t tag = r.get32();
		const uint32_t len = r.get32();
		if (!r.ok || len > r.size - r.at)
			return false;
		for (uint32_t k = 0; k < reg->chunk_count; k++)
		{
			if (reg->chunks[k].tag != tag)
				continue;
			if (seen & (1ull << k))
				return false;
			StateReader body = { r.p + r.at, len, 0, true };
			if (!read_items(reg, &reg->chunks[k], &body))
				return false;
			seen |= 1ull << k;
			break;
		}
		r.at += len;
	}
	const uint64_t need = reg->chunk_count == 64 ? ~0ull : (1ull << reg->chunk_count) - 1;
	if ((seen & need) != need)
		return false;

	for (uint32_t n = 0; n < reg->restore_count; n++)
		if (!reg->restore[n].fn(reg->restore[n].user))
			return false;
	return true;
}

bool StateRegistry::load(const void *buffer, size_t length)
{
	StateReader r = { static_cast<const uint8_t *>(buffer), length, 0, true };
	uint32_t m, f, chunk_total;
	uint64_t id, at;
	if (overflow || !get_header(&r, &m, &f, &id, &at, &chunk_total) || m != model || f != flags || id != rom_id)
		return false;

	/* the machine's own state first, so a stream that turns out to be bad leaves it as it was */
	const size_t need = size();
	std::unique_ptr<uint8_t[]> snapshot(new (std::nothrow) uint8_t[need]);
	if (!snapshot || save(snapshot.get(), need) != need)
		return false;

	const bool ok = read_chunks(this, buffer, length);
	if (!ok)
		read_chunks(this, snapshot.get(), need);
	return ok;
}

bool StateRegistry::peek(const void *buffer, size_t length, uint32_t *model, uint64_t *rom_id, uint64_t *frame)
{
	StateReader r = { static_cast<const uint8_t *>(buffer), length, 0, true };
	uint32_t m, flags, chunk_count;
	uint64_t id, at;
	if (!get_header(&r, &m, &flags, &id, &at, &chunk_count))
		return false;
	if (model)
		*model = m;
	if (rom_id)
		*rom_id = id;
	if (frame)
		*frame = at;
	return true;
}

}
