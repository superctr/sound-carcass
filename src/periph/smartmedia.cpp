#include <memory>
#include <algorithm>
#include <type_traits>
#include <cstdlib>
#include <cstring>
#include "periph/smartmedia.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Smartmedia>, "the state addresses the fields in one class");
using namespace scemu::core;


enum { MODE_IDLE, MODE_READ, MODE_STATUS, MODE_ID, MODE_PROGRAM, MODE_ERASE };
enum { AREA_A, AREA_B, AREA_C };

typedef struct device
{
	uint8_t code;
	uint8_t mb;
	uint16_t page;
	uint8_t pages_per_block;
} device_t;

static const device_t DEVICES[] = {
	{ 0xea, 2, 256, 16 }, { 0x64, 2, 256, 16 },
	{ 0xe3, 4, 512, 16 }, { 0xe5, 4, 512, 16 }, { 0x6b, 4, 512, 16 },
	{ 0xe6, 8, 512, 16 },
	{ 0x73, 16, 512, 32 },
	{ 0x75, 32, 512, 32 },
	{ 0x76, 64, 512, 32 },
	{ 0x79, 128, 512, 32 },
};

static const device_t *device_of(uint8_t code)
{
	const device_t *d = std::ranges::find(DEVICES, code, &device_t::code);
	return d != std::end(DEVICES) ? d : nullptr;
}

#define NO_PAGE UINT32_MAX

static uint64_t page_offset(const Smartmedia *sm, uint32_t row)
{
	return SMARTMEDIA_HEADER + (uint64_t)row * sm->page_total;
}

/* the page under the read, from the card; erased where the card cannot be read */
static const uint8_t *page_at(Smartmedia *sm, uint32_t row)
{
	if (sm->page_row != row)
	{
		if (!sm->media.read(sm->media.user, page_offset(sm, row), sm->page_total, sm->page.data()))
			memset(sm->page.data(), 0xff, sm->page_total);
		sm->page_row = row;
	}
	return sm->page.data();
}

static bool put_pages(Smartmedia *sm, uint32_t row, uint32_t count, const uint8_t *data)
{
	sm->page_row = NO_PAGE;
	sm->writes++;
	return sm->media.write && sm->media.write(sm->media.user, page_offset(sm, row), count * sm->page_total, data);
}

static uint32_t area_start(const Smartmedia *sm, uint8_t area, uint32_t column)
{
	const uint32_t spare = sm->page_total - sm->page_data;
	switch (area)
	{
	case AREA_B: return sm->page_data > 256 ? 256 + column : column;
	case AREA_C: return sm->page_data + column % spare;
	default:     return column;
	}
}

static uint8_t take_area(Smartmedia *sm)
{
	const uint8_t area = sm->pointer;
	if (sm->pointer == AREA_B)
		sm->pointer = AREA_A;
	return area;
}

static const char *check(const uint8_t *header, uint64_t size, const device_t **out)
{
	if (size < SMARTMEDIA_HEADER || (header[0] != 0x98 && header[0] != 0xec))
		return "not a SmartMedia image (a 1024-byte header with a Toshiba or Samsung maker code)";
	const device_t *d = device_of(header[1]);
	if (!d)
		return "a SmartMedia of a kind the machine does not take";
	const uint64_t pages = (uint64_t)d->mb * 1024u * 1024u / d->page;
	if (size != SMARTMEDIA_HEADER + pages * (d->page + d->page / 32u))
		return "the SmartMedia image's size does not match its device code";
	*out = d;
	return nullptr;
}

/* the card in, its copy the chip's to free where it keeps one */
static const char *insert_medium(Smartmedia *sm, const Media *media, bool write_protected, core::Owned<uint8_t[]> *copy)
{
	uint8_t id[3];
	if (media->block_size != 1 || !media->read || media->blocks < sizeof(id) || !media->read(media->user, 0, sizeof(id), id))
		return "not a SmartMedia image (a 1024-byte header with a Toshiba or Samsung maker code)";
	const device_t *d;
	const char *why = check(id, media->blocks, &d);
	if (why)
		return why;
	sm->release();
	sm->media = *media;
	if (copy)
	{
		sm->copy = std::move(*copy);
		sm->media.user = sm;
	}
	sm->present = true;
	memcpy(sm->id, id, sizeof(id));
	sm->size = media->blocks;
	sm->page_data = d->page;
	sm->page_total = d->page + d->page / 32u;
	sm->pages = (size_t)d->mb * 1024u * 1024u / d->page;
	sm->pages_per_block = d->pages_per_block;
	sm->row_bytes = d->mb >= 64 ? 3 : 2;
	sm->protected_ = write_protected || !media->writable();
	sm->reset();
	return nullptr;
}

const char *Smartmedia::insert(const Media *medium, bool write_protected)
{
	if (medium)
		return insert_medium(this, medium, write_protected, nullptr);
	release();
	reset();
	return nullptr;
}

static bool copy_read(void *user, uint64_t block, uint32_t count, void *data)
{
	const Smartmedia *sm = static_cast<const Smartmedia *>(user);
	if (block > sm->size || count > sm->size - block)
		return false;
	memcpy(data, sm->copy.get() + block, count);
	return true;
}

static bool copy_write(void *user, uint64_t block, uint32_t count, const void *data)
{
	Smartmedia *sm = static_cast<Smartmedia *>(user);
	if (block > sm->size || count > sm->size - block)
		return false;
	memcpy(sm->copy.get() + block, data, count);
	return true;
}

const char *Smartmedia::insert_copy(const void *image, size_t bytes, bool write_protected)
{
	if (!image)
		return insert(nullptr, false);
	const device_t *d;
	const char *why = check(static_cast<const uint8_t *>(image), bytes, &d);
	if (why)
		return why;
	Smartmedia probe{};
	probe.copy.reset(new (std::nothrow) uint8_t[bytes]);
	if (!probe.copy)
		return "out of memory for the SmartMedia image";
	memcpy(probe.copy.get(), image, bytes);
	probe.size = bytes;
	const Media medium = { 1, bytes, false, copy_read, copy_write, &probe };
	return insert_medium(this, &medium, write_protected, &probe.copy);
}

void Smartmedia::release()
{
	copy.reset();
	media = {};
	present = false;
	size = 0;
	protected_ = false;
	page_row = NO_PAGE;
}

size_t Smartmedia::get(void *out, size_t space) const
{
	if (!present)
		return 0;
	if (!out)
		return size;
	if (space < size || !media.read(media.user, 0, size, out))
		return 0;
	return size;
}

void Smartmedia::reset()
{
	mode = MODE_IDLE;
	pointer = AREA_A;
	address_count = 0;
	column = row = offset = 0;
	id_index = 0;
	fail = false;
	page_row = NO_PAGE;
}

static bool may_write(const Smartmedia *sm, bool write_enable)
{
	return write_enable && !sm->protected_;
}

uint32_t Smartmedia::command(uint8_t data, bool write_enable)
{
	uint32_t busy = 0;
	if (!present)
		return 0;
	switch (data)
	{
	case 0x00: pointer = AREA_A; mode = MODE_READ; address_count = 0; break;
	case 0x01: pointer = AREA_B; mode = MODE_READ; address_count = 0; break;
	case 0x50: pointer = AREA_C; mode = MODE_READ; address_count = 0; break;
	case 0x70: mode = MODE_STATUS; break;
	case 0x90: mode = MODE_ID; id_index = 0; address_count = 0; break;
	case 0xff: reset(); break;
	case 0x80:
		mode = MODE_PROGRAM;
		address_count = 0;
		buffer.fill(0xff);
		break;
	case 0x10:
		if (mode == MODE_PROGRAM)
		{
			fail = !may_write(this, write_enable) || row >= pages;
			if (!fail)
			{
				uint8_t data[SMARTMEDIA_PAGE_MAX];
				memcpy(data, page_at(this, row), page_total);
				for (uint32_t n = 0; n < page_total; n++)
					data[n] &= buffer[n];
				fail = !put_pages(this, row, 1, data);
			}
			busy = SMARTMEDIA_PROGRAM_US;
		}
		mode = MODE_IDLE;
		break;
	case 0x60: mode = MODE_ERASE; address_count = 0; row = 0; break;
	case 0xd0:
		if (mode == MODE_ERASE)
		{
			const uint32_t first = row & ~(pages_per_block - 1);
			fail = !may_write(this, write_enable) || first >= pages;
			if (!fail)
			{
				uint8_t erased[SMARTMEDIA_PAGE_MAX];
				memset(erased, 0xff, sizeof(erased));
				for (uint32_t n = 0; n < pages_per_block && !fail; n++)
					fail = !put_pages(this, first + n, 1, erased);
			}
			busy = SMARTMEDIA_ERASE_US;
		}
		mode = MODE_IDLE;
		break;
	default: break;
	}
	return busy;
}
void Smartmedia::address(uint8_t data)
{
	if (!present)
		return;
	const uint8_t n = address_count++;
	switch (mode)
	{
	case MODE_READ:
	case MODE_PROGRAM:
		if (n == 0)
		{
			column = data;
			row = 0;
		}
		else if (n <= row_bytes)
			row |= (uint32_t)data << (8 * (n - 1));
		if (n == row_bytes)
		{
			const uint8_t area = take_area(this);
			offset = area_start(this, area, column);
		}
		break;
	case MODE_ERASE:
		if (n < row_bytes)
			row |= (uint32_t)data << (8 * n);
		break;
	default:
		break;
	}
}

void Smartmedia::write(uint8_t data)
{
	if (!present || mode != MODE_PROGRAM)
		return;
	if (offset < page_total)
		buffer[offset++] = data;
}

uint8_t Smartmedia::read(bool write_enable)
{
	if (!present)
		return 0x00;
	switch (mode)
	{
	case MODE_STATUS:
		return (may_write(this, write_enable) ? 0x80 : 0x00) | 0x40 | (fail ? 0x01 : 0x00);
	case MODE_ID:
	{
		const uint8_t i = id_index < 2 ? id_index++ : 2;
		return id[i];
	}
	case MODE_READ:
	{
		if (row >= pages)
			return 0xff;
		const uint8_t data = page_at(this, row)[offset];
		if (++offset >= page_total)
		{
			row++;
			offset = pointer == AREA_C ? page_data : 0;
		}
		return data;
	}
	default:
		return 0xff;
	}
}

uint8_t *smartmedia_blank(unsigned mb, size_t *size)
{
	static const uint8_t CODES[][2] = { { 2, 0xea }, { 4, 0xe3 }, { 8, 0xe6 }, { 16, 0x73 }, { 32, 0x75 }, { 64, 0x76 }, { 128, 0x79 } };
	for (size_t n = 0; n < sizeof(CODES) / sizeof(CODES[0]); n++)
	{
		if (CODES[n][0] != mb)
			continue;
		const device_t *d = device_of(CODES[n][1]);
		const size_t pages = (size_t)mb * 1024u * 1024u / d->page;
		*size = SMARTMEDIA_HEADER + pages * (d->page + d->page / 32u);
		uint8_t *image = static_cast<uint8_t *>(malloc(*size));
		if (!image)
			return nullptr;
		memset(image, 0, SMARTMEDIA_HEADER);
		memset(image + SMARTMEDIA_HEADER, 0xff, *size - SMARTMEDIA_HEADER);
		image[0] = 0xec;
		image[1] = d->code;
		image[2] = 0xa5;
		return image;
	}
	return nullptr;
}

static void cache_put(StateWriter *w, void *user)
{
	(void)w;
	(void)user;
}

static void cache_get(StateReader *r, void *user)
{
	(void)r;
	(static_cast<Smartmedia *>(user))->page_row = NO_PAGE;
}

void Smartmedia::state(StateRegistry *reg)
{
	reg->custom(1, cache_put, cache_get, this);
	reg->var(2, mode);
	reg->var(3, pointer);
	reg->var(4, address_count);
	reg->var(5, column);
	reg->var(6, row);
	reg->var(7, offset);
	reg->var(8, id_index);
	reg->flag(9, fail);
	reg->array(10, buffer);
}
}
