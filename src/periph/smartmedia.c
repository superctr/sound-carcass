#include <stdlib.h>
#include <string.h>
#include "periph/smartmedia.h"
#include "core/state.h"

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
	for (size_t n = 0; n < sizeof(DEVICES) / sizeof(DEVICES[0]); n++)
		if (DEVICES[n].code == code)
			return &DEVICES[n];
	return NULL;
}

bool smartmedia_geometry(const uint8_t *header, unsigned *page, unsigned *pages_per_block)
{
	const device_t *d = device_of(header[1]);
	if (!d)
		return false;
	*page = d->page;
	*pages_per_block = d->pages_per_block;
	return true;
}

#define NO_PAGE UINT32_MAX

static uint64_t page_offset(const smartmedia_t *sm, uint32_t row)
{
	return SMARTMEDIA_HEADER + (uint64_t)row * sm->page_total;
}

/* the page under the read, from the card; erased where the card cannot be read */
static const uint8_t *page(smartmedia_t *sm, uint32_t row)
{
	if (sm->page_row != row)
	{
		if (!sm->media.read(sm->media.user, page_offset(sm, row), sm->page_total, sm->page))
			memset(sm->page, 0xff, sm->page_total);
		sm->page_row = row;
	}
	return sm->page;
}

static bool put_pages(smartmedia_t *sm, uint32_t row, uint32_t count, const uint8_t *data)
{
	sm->page_row = NO_PAGE;
	sm->writes++;
	return sm->media.write && sm->media.write(sm->media.user, page_offset(sm, row), count * sm->page_total, data);
}

static uint32_t area_start(const smartmedia_t *sm, uint8_t area, uint32_t column)
{
	const uint32_t spare = sm->page_total - sm->page_data;
	switch (area)
	{
	case AREA_B: return sm->page_data > 256 ? 256 + column : column;
	case AREA_C: return sm->page_data + column % spare;
	default:     return column;
	}
}

static uint8_t take_area(smartmedia_t *sm)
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
	return NULL;
}

/* the card in, its copy the chip's to free where it keeps one */
static const char *insert(smartmedia_t *sm, const media_t *media, bool write_protected, uint8_t *copy)
{
	uint8_t id[3];
	if (media->block_size != 1 || !media->read || media->blocks < sizeof(id) || !media->read(media->user, 0, sizeof(id), id))
		return "not a SmartMedia image (a 1024-byte header with a Toshiba or Samsung maker code)";
	const device_t *d;
	const char *why = check(id, media->blocks, &d);
	if (why)
		return why;
	smartmedia_release(sm);
	sm->media = *media;
	if (copy)
	{
		sm->copy = copy;
		sm->media.user = sm;
	}
	sm->present = true;
	memcpy(sm->id, id, sizeof(id));
	sm->size = (size_t)media->blocks;
	sm->page_data = d->page;
	sm->page_total = d->page + d->page / 32u;
	sm->pages = (uint32_t)((size_t)d->mb * 1024u * 1024u / d->page);
	sm->pages_per_block = d->pages_per_block;
	sm->row_bytes = d->mb >= 64 ? 3 : 2;
	sm->protected_ = write_protected || !media_writable(media);
	smartmedia_reset(sm);
	return NULL;
}

const char *smartmedia_insert(smartmedia_t *sm, const media_t *media, bool write_protected)
{
	if (media)
		return insert(sm, media, write_protected, NULL);
	smartmedia_release(sm);
	smartmedia_reset(sm);
	return NULL;
}

static bool copy_read(void *user, uint64_t block, uint32_t count, void *data)
{
	const smartmedia_t *sm = user;
	if (block > sm->size || count > sm->size - block)
		return false;
	memcpy(data, sm->copy + block, count);
	return true;
}

static bool copy_write(void *user, uint64_t block, uint32_t count, const void *data)
{
	smartmedia_t *sm = user;
	if (block > sm->size || count > sm->size - block)
		return false;
	memcpy(sm->copy + block, data, count);
	return true;
}

const char *smartmedia_insert_copy(smartmedia_t *sm, const void *image, size_t size, bool write_protected)
{
	if (!image)
		return smartmedia_insert(sm, NULL, false);
	const device_t *d;
	const char *why = check(image, size, &d);
	if (why)
		return why;
	uint8_t *copy = malloc(size);
	if (!copy)
		return "out of memory for the SmartMedia image";
	memcpy(copy, image, size);
	smartmedia_t probe = { .copy = copy, .size = size };
	const media_t media = { 1, size, false, copy_read, copy_write, &probe };
	why = insert(sm, &media, write_protected, copy);
	if (why)
		free(copy);
	return why;
}

void smartmedia_release(smartmedia_t *sm)
{
	free(sm->copy);
	sm->copy = NULL;
	memset(&sm->media, 0, sizeof(sm->media));
	sm->present = false;
	sm->size = 0;
	sm->protected_ = false;
	sm->page_row = NO_PAGE;
}

size_t smartmedia_get(const smartmedia_t *sm, void *buffer, size_t size)
{
	if (!sm->present)
		return 0;
	if (!buffer)
		return sm->size;
	if (size < sm->size || !sm->media.read(sm->media.user, 0, (uint32_t)sm->size, buffer))
		return 0;
	return sm->size;
}

void smartmedia_reset(smartmedia_t *sm)
{
	sm->mode = MODE_IDLE;
	sm->pointer = AREA_A;
	sm->address_count = 0;
	sm->column = sm->row = sm->offset = 0;
	sm->id_index = 0;
	sm->fail = false;
	sm->page_row = NO_PAGE;
}

static bool may_write(const smartmedia_t *sm, bool write_enable)
{
	return write_enable && !sm->protected_;
}

void smartmedia_command(smartmedia_t *sm, uint8_t data, bool write_enable)
{
	if (!sm->present)
		return;
	switch (data)
	{
	case 0x00: sm->pointer = AREA_A; sm->mode = MODE_READ; sm->address_count = 0; break;
	case 0x01: sm->pointer = AREA_B; sm->mode = MODE_READ; sm->address_count = 0; break;
	case 0x50: sm->pointer = AREA_C; sm->mode = MODE_READ; sm->address_count = 0; break;
	case 0x70: sm->mode = MODE_STATUS; break;
	case 0x90: sm->mode = MODE_ID; sm->id_index = 0; sm->address_count = 0; break;
	case 0xff: smartmedia_reset(sm); break;
	case 0x80:
		sm->mode = MODE_PROGRAM;
		sm->address_count = 0;
		memset(sm->buffer, 0xff, sizeof(sm->buffer));
		break;
	case 0x10:
		if (sm->mode == MODE_PROGRAM)
		{
			sm->fail = !may_write(sm, write_enable) || sm->row >= sm->pages;
			if (!sm->fail)
			{
				uint8_t data[SMARTMEDIA_PAGE_MAX];
				memcpy(data, page(sm, sm->row), sm->page_total);
				for (uint32_t n = 0; n < sm->page_total; n++)
					data[n] &= sm->buffer[n];
				sm->fail = !put_pages(sm, sm->row, 1, data);
			}
		}
		sm->mode = MODE_IDLE;
		break;
	case 0x60: sm->mode = MODE_ERASE; sm->address_count = 0; sm->row = 0; break;
	case 0xd0:
		if (sm->mode == MODE_ERASE)
		{
			const uint32_t first = sm->row & ~(sm->pages_per_block - 1);
			sm->fail = !may_write(sm, write_enable) || first >= sm->pages;
			if (!sm->fail)
			{
				uint8_t erased[SMARTMEDIA_PAGE_MAX];
				memset(erased, 0xff, sizeof(erased));
				for (uint32_t n = 0; n < sm->pages_per_block && !sm->fail; n++)
					sm->fail = !put_pages(sm, first + n, 1, erased);
			}
		}
		sm->mode = MODE_IDLE;
		break;
	default: break;
	}
}
void smartmedia_address(smartmedia_t *sm, uint8_t data)
{
	if (!sm->present)
		return;
	const uint8_t n = sm->address_count++;
	switch (sm->mode)
	{
	case MODE_READ:
	case MODE_PROGRAM:
		if (n == 0)
		{
			sm->column = data;
			sm->row = 0;
		}
		else if (n <= sm->row_bytes)
			sm->row |= (uint32_t)data << (8 * (n - 1));
		if (n == sm->row_bytes)
		{
			const uint8_t area = take_area(sm);
			sm->offset = area_start(sm, area, sm->column);
		}
		break;
	case MODE_ERASE:
		if (n < sm->row_bytes)
			sm->row |= (uint32_t)data << (8 * n);
		break;
	default:
		break;
	}
}

void smartmedia_write(smartmedia_t *sm, uint8_t data)
{
	if (!sm->present || sm->mode != MODE_PROGRAM)
		return;
	if (sm->offset < sm->page_total)
		sm->buffer[sm->offset++] = data;
}

uint8_t smartmedia_read(smartmedia_t *sm, bool write_enable)
{
	if (!sm->present)
		return 0x00;
	switch (sm->mode)
	{
	case MODE_STATUS:
		return (uint8_t)((may_write(sm, write_enable) ? 0x80 : 0x00) | 0x40 | (sm->fail ? 0x01 : 0x00));
	case MODE_ID:
	{
		const uint8_t i = sm->id_index < 2 ? sm->id_index++ : 2;
		return sm->id[i];
	}
	case MODE_READ:
	{
		if (sm->row >= sm->pages)
			return 0xff;
		const uint8_t data = page(sm, sm->row)[sm->offset];
		if (++sm->offset >= sm->page_total)
		{
			sm->row++;
			sm->offset = sm->pointer == AREA_C ? sm->page_data : 0;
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
		uint8_t *image = malloc(*size);
		if (!image)
			return NULL;
		memset(image, 0, SMARTMEDIA_HEADER);
		memset(image + SMARTMEDIA_HEADER, 0xff, *size - SMARTMEDIA_HEADER);
		image[0] = 0xec;
		image[1] = d->code;
		image[2] = 0xa5;
		return image;
	}
	return NULL;
}

static void cache_put(state_writer_t *w, void *user)
{
	(void)w;
	(void)user;
}

static void cache_get(state_reader_t *r, void *user)
{
	(void)r;
	((smartmedia_t *)user)->page_row = NO_PAGE;
}

void smartmedia_state(smartmedia_t *sm, struct state_registry *reg)
{
	state_custom(reg, 1, cache_put, cache_get, sm);
	state_var(reg, 2, sm->mode);
	state_var(reg, 3, sm->pointer);
	state_var(reg, 4, sm->address_count);
	state_var(reg, 5, sm->column);
	state_var(reg, 6, sm->row);
	state_var(reg, 7, sm->offset);
	state_var(reg, 8, sm->id_index);
	state_bool(reg, 9, sm->fail);
	state_array(reg, 10, sm->buffer);
}
