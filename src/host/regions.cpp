/* What a machine holds, by name (regions.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "host/regions.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace scemu::host
{

namespace
{

enum
{
	RAW = 0,            /* a region of raw memory, read a stretch at a time */
	FIXED = 1,          /* a region whose size is a layout's */
	NUMBER = 2,         /* a number: one byte, or four, the low one first */
	WORDS = 4,          /* a region of 16-bit words, given as bytes, the high one first; its address in words */
	EVEN = 8,           /* a region whose mark is in its even bytes, every other byte from mark_at */
};

struct entry_t
{
	const char *model, *name;
	unsigned kind;
	/* the program ROM's hash the entry is for (scemu_program_id), 0 for any */
	uint64_t program;
	scemu_space_t space;
	uint32_t address, size;
	/* a raw region's base: what the unit's own pointers call its first byte */
	uint32_t base;
	/* what the memory holds where the entry is to be believed: a text and its zero at an address, or none */
	uint32_t mark_at;
	const char *mark;
};

#define CPU SCEMU_SPACE_PROGRAM
/* not a space of the machine's: the image of the card in its slot, as long as the card is */
#define CARD scemu_space_t(-1)
#define WAVE SCEMU_SPACE_WAVE

/* an S-7xx system, known by its title at a place in it: from `records` on its 64 performances and 128 patches of 256
 * bytes, 256 places of 128 bytes for the partials, of which it keeps `partials`, and 512 samples of 48 */
#define S7_SYSTEM(model, title, at, records, partials) \
	{ model, "system-title", RAW, 0, CPU, at, sizeof(title) - 1, 0, at, title }, \
	{ model, "memory-performances", FIXED, 0, CPU, records, 64 * 256, 0, at, title }, \
	{ model, "memory-patches", FIXED, 0, CPU, records + 0x4000, 128 * 256, 0, at, title }, \
	{ model, "memory-partials", FIXED, 0, CPU, records + 0xc000, partials * 128, 0, at, title }, \
	{ model, "memory-samples", FIXED, 0, CPU, records + 0x14000, 512 * 48, 0, at, title }
#define S772_SYSTEMS(model) \
	S7_SYSTEM(model, "S-772 System Disk  Ver. 2.21", 0x5708b, 0x65c00, 255), S7_SYSTEM(model, "S-772 System Disk  Ver. 2.23", 0x5708b, 0x65c00, 255), \
	S7_SYSTEM(model, "S-772 System Disk  Ver. 2.24", 0x5708b, 0x65c00, 255), S7_SYSTEM(model, "S-772 System Disk  Ver. 2.25", 0x5708b, 0x65c00, 255), \
	S7_SYSTEM(model, "S-772 System Disk  Ver. 1.12", 0x47c03, 0x57c00, 256)

const entry_t ENTRIES[] =
{
	/* the S-760, S-770, S-750 and SP-700 (the last three run the same system disks): the system that runs, told by its own title at a place in it; what it holds of the
	 * loaded volume; the S-760's 2.24 also whether it takes MIDI and where its wave memory begins as its voices
	 * address it.  The wave memory itself whatever runs, from the voices' 0x80000000 */
	S7_SYSTEM("s760", "S-760 System  Ver. 2.24", 0x92e65, 0xbe800, 255),
	{ "s760", "midi-listening", NUMBER, 0, CPU, 0x82ba5, 1, 0, 0x92e65, "S-760 System  Ver. 2.24" },
	{ "s760", "sample-base", NUMBER, 0, CPU, 0x8461a, 4, 0, 0x92e65, "S-760 System  Ver. 2.24" },
	S772_SYSTEMS("s770"), S772_SYSTEMS("s750"), S772_SYSTEMS("sp700"),
	{ "s760", "sample-memory", RAW | WORDS, 0, WAVE, 0x80000000, 0x40000000 },
	{ "s770", "sample-memory", RAW | WORDS, 0, WAVE, 0x80000000, 0x40000000 },
	{ "s750", "sample-memory", RAW | WORDS, 0, WAVE, 0x80000000, 0x40000000 },
	{ "sp700", "sample-memory", RAW | WORDS, 0, WAVE, 0x80000000, 0x40000000 },
	/* the XV-5080, 1.30 and 1.28: the heads of the sample memory's 1024 chains of blocks, a cell address each, and
	 * the sample memory itself, the SIMMs' cells as those addresses count them */
	{ "xv5080", "sample-index", FIXED, 0x356d75dd1e4e9822ull, CPU, 0x01045d30, 1024 * 4 },
	{ "xv5080", "sample-index", FIXED, 0xe0ac5fe3a497579bull, CPU, 0x01045d30, 1024 * 4 },
	{ "xv5080", "sample-memory", RAW | WORDS, 0, WAVE, 0x0c000000, 2 * 0x04000000, 0x0c000000 },
	/* the JV-1080: its system in the work RAM, the performance mode's number, and the patch mode's group, the group's
	 * ID and the number in it */
	{ "jv1080", "performance-number", NUMBER, 0x64d05f27c18ee14full, CPU, 0x010138e7, 1 },
	{ "jv1080", "patch-group", NUMBER, 0x64d05f27c18ee14full, CPU, 0x010138e8, 1 },
	{ "jv1080", "patch-group-id", NUMBER, 0x64d05f27c18ee14full, CPU, 0x010138e9, 1 },
	{ "jv1080", "patch-in-group", NUMBER, 0x64d05f27c18ee14full, CPU, 0x010138eb, 1 },
	/* the Korgs (either OS of each): the M1R's 100 combinations of 124 bytes and 100 programs of 143 at their places
	 * under its usual memory allocation; the 01R/W's battery memory, its banks A and B in its even and its odd bytes,
	 * each led by "KORG"; the 03R/W's bank A, its second SRAM, led by "KORG", and MULTI mode's sixteen tracks (eleven bytes
	 * each, then their bend ranges and levels) in the first, the same in 17 and 13; the card in the slot; the PCM card's
	 * window in the wave space, as the voices read it */
	{ "m1r", "user-combinations", FIXED, 0, CPU, 0x97b0, 100 * 124 },
	{ "m1r", "user-programs", FIXED, 0, CPU, 0xc820, 100 * 143 },
	{ "m1r", "card", RAW, 0, CARD },
	{ "m1r", "pcm-card", RAW | WORDS, 0, WAVE, 0x380000, 2 * 0x80000 },
	{ "01rw", "user-memory", RAW | EVEN, 0, CPU, 0x50000, 0x10000, 0, 0x50000, "KORG" },
	{ "01rw", "card", RAW, 0, CARD },
	{ "01rw", "pcm-card", RAW | WORDS, 0, WAVE, 0x800000, 2 * 0x800000 },
	{ "03rw", "user-memory", RAW, 0, CPU, 0x10000, 0x8000, 0, 0x10000, "KORG" },
	{ "03rw", "multi-tracks", FIXED, 0, CPU, 0x3419, 16 * 11 + 2 * 16, 0, 0x10000, "KORG" },
	{ "03rw", "card", RAW, 0, CARD },
	{ "03rw", "pcm-card", RAW | WORDS, 0, WAVE, 0x800000, 2 * 0x800000 },
	/* the Wavestations' PROG card, and the PCM card's window in the wave space */
	{ "wsad", "card", RAW, 0, CARD },
	{ "wsad", "pcm-card", RAW | WORDS, 0, WAVE, 0xa00000, 2 * 0x40000 },
	{ "wssr", "card", RAW, 0, CARD },
	{ "wssr", "pcm-card", RAW | WORDS, 0, WAVE, 0, 2 * 0x800000 },
};

/* whether the running machine is what the entry is for: its firmware, and the mark in its memory */
bool holds(scemu_t *m, const entry_t &e)
{
	if (e.program && e.program != scemu_program_id(m))
		return false;
	if (e.space == CARD)
		return scemu_data_card_size(m) != 0;
	if (!e.mark)
		return true;
	char held[48] = { 0 };
	const size_t length = std::min(strlen(e.mark), sizeof(held));
	if (e.kind & EVEN)
	{
		char both[2 * sizeof(held)];
		scemu_read(m, e.space, e.mark_at, both, 2 * length, 8);
		for (size_t i = 0; i < length; i++)
			held[i] = both[2 * i];
	}
	else
		scemu_read(m, e.space, e.mark_at, held, length, 8);
	return !memcmp(held, e.mark, length);
}

const entry_t *find(scemu_t *m, const char *model, const char *name, bool number)
{
	for (const entry_t &e : ENTRIES)
		if (m && model && name && !(e.kind & NUMBER) == !number && !strcmp(e.model, model) && !strcmp(e.name, name) && holds(m, e))
			return &e;
	return nullptr;
}

}

const char *scemu_region_name(const char *model, int n)
{
	for (const entry_t &e : ENTRIES)
	{
		if (!model || strcmp(e.model, model))
			continue;
		bool before = false;
		for (const entry_t *p = ENTRIES; p < &e; p++)
			before = before || (!strcmp(p->model, model) && !strcmp(p->name, e.name));
		if (!before && !n--)
			return e.name;
	}
	return nullptr;
}

size_t scemu_region_size(const char *model, const char *name)
{
	for (const entry_t &e : ENTRIES)
		if (model && name && !(e.kind & NUMBER) && !strcmp(e.model, model) && !strcmp(e.name, name))
			return e.size;
	return 0;
}

bool scemu_region_held(scemu_t *m, const char *model, const char *name, scemu_region_t *out)
{
	const entry_t *e = find(m, model, name, false);
	*out = scemu_region_t{};
	if (!e)
		return false;
	out->size = e->space == CARD ? scemu_data_card_size(m) : e->size;
	out->base = e->base;
	out->fixed = (e->kind & FIXED) != 0;
	out->words = (e->kind & WORDS) != 0;
	return true;
}

size_t scemu_region_read(scemu_t *m, const char *model, const char *name, size_t offset, void *buffer, size_t count)
{
	const entry_t *e = find(m, model, name, false);
	if (!e)
		return 0;
	if (e->space == CARD)
	{
		const size_t size = scemu_data_card_size(m);
		std::vector<uint8_t> card(size);
		if (offset >= size || scemu_data_card_get(m, card.data(), size) != size)
			return 0;
		const size_t n = std::min(count, size - offset);
		memcpy(buffer, card.data() + offset, n);
		return n;
	}
	if (offset >= e->size)
		return 0;
	const size_t n = std::min(count, size_t(e->size) - offset);
	if (e->kind & WORDS)
	{
		/* whole words, from an even offset */
		if ((offset | n) & 1)
			return 0;
		/* (a 16-bit read gives each word's low byte first) */
		uint8_t *out = static_cast<uint8_t *>(buffer);
		scemu_read(m, e->space, e->address + uint32_t(offset / 2), out, n / 2, 16);
		for (size_t k = 0; k + 1 < n; k += 2)
			std::swap(out[k], out[k + 1]);
		return n;
	}
	scemu_read(m, e->space, e->address + uint32_t(offset), buffer, n, 8);
	return n;
}

bool scemu_unit_number(scemu_t *m, const char *model, const char *name, int *value)
{
	const entry_t *e = find(m, model, name, true);
	if (!e)
		return false;
	uint8_t v[4] = { 0, 0, 0, 0 };
	scemu_read(m, e->space, e->address, v, e->size == 4 ? 4 : 1, 8);
	*value = int(uint32_t(v[0]) | uint32_t(v[1]) << 8 | uint32_t(v[2]) << 16 | uint32_t(v[3]) << 24);
	return true;
}

}
