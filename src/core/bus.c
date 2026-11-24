/* A bus, as a device sees it and as a board builds it (bus.h). */
#include <string.h>
#include "core/bus.h"

#define PAGE (1u << BUS_PAGE_BITS)

uint32_t space_pulled_up(void *user, uint32_t address)
{
	return 0xffffffffu;
}

uint32_t space_open(const space_t *space, uint32_t address)
{
	return space->open(space->user, address) & (space->width == 16 ? 0xffffu : 0xffu);
}

static const space_region_t *region_at(const space_t *space, uint32_t address)
{
	const space_region_t *r = space->at[address >> BUS_PAGE_BITS];
	return r && address - r->first < r->size ? r : NULL;
}

static uint32_t offset_in(const space_region_t *r, uint32_t address)
{
	const uint32_t offset = address - r->first;
	return offset < r->backing ? offset : offset % r->backing;
}

uint32_t space_read(const space_t *space, uint32_t address)
{
	const space_region_t *r = region_at(space, address);
	if (!r || (!r->data && !r->read))
		return space_open(space, address);
	if (!r->data)
		return r->read(r->user, address);
	const uint32_t offset = offset_in(r, address);
	if (r->width == 16)
		return ((const uint16_t *)r->data)[offset];
	return (space_open(space, address) & ~0xffu) | ((const uint8_t *)r->data)[offset];
}

void space_write(space_t *space, uint32_t address, uint32_t data)
{
	const space_region_t *r = region_at(space, address);
	if (!r)
		return;
	if (!r->data)
	{
		if (r->write)
			r->write(r->user, address, data);
	}
	else if (r->writable)
	{
		const uint32_t offset = offset_in(r, address);
		if (r->width == 16)
			((uint16_t *)r->data)[offset] = (uint16_t)data;
		else
			((uint8_t *)r->data)[offset] = (uint8_t)data;
	}
}

void space_peek(const space_t *space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	const int step = width == 16 ? 2 : 1;
	for (size_t n = 0; n < count; n++)
		if (space->width == 16)
		{
			const uint32_t cell = space_read(space, address + (uint32_t)n);
			for (int k = 0; k < step; k++)
				buffer[step * n + k] = (uint8_t)(cell >> (8 * k));
		}
		else
			for (int k = 0; k < step; k++)
				buffer[step * n + k] = (uint8_t)space_read(space, address + (uint32_t)(n + (size_t)k));
}

/* a page given to the device directly, in the table of its part's width: wholly inside a memory region, and wholly
 * inside one run of its backing */
static void set_page(space_t *space, const space_region_t *r, uint32_t page)
{
	space->bus.page8[page] = NULL;
	space->bus.page16[page] = NULL;
	const uint32_t address = page << BUS_PAGE_BITS;
	if (!r || !r->data || address - r->first + (uint64_t)PAGE > r->size)
		return;
	const uint32_t offset = offset_in(r, address);
	if (offset + (uint64_t)PAGE > r->backing)
		return;
	if (r->width == 16)
		space->bus.page16[page] = (const uint16_t *)r->data + offset;
	else
		space->bus.page8[page] = (const uint8_t *)r->data + offset;
}

static uint32_t space_bus_read(void *user, uint32_t address) { return space_read(user, address); }
static void space_bus_write(void *user, uint32_t address, uint32_t data) { space_write(user, address, data); }

void space_init(space_t *space, int width, uint32_t (*open)(void *user, uint32_t address), void *user)
{
	memset(space, 0, sizeof(*space));
	space->width = width;
	space->open = open;
	space->user = user;
	space->bus.read = space_bus_read;
	space->bus.write = space_bus_write;
	space->bus.user = space;
}

static uint32_t pages_of(const space_region_t *r)
{
	return (uint32_t)(((uint64_t)r->size + PAGE - 1) >> BUS_PAGE_BITS);
}

bool space_map(space_t *space, const space_region_t *region)
{
	if ((region->first & (PAGE - 1)) || !region->size)
		return false;
	const uint32_t first = region->first >> BUS_PAGE_BITS;
	const uint32_t count = pages_of(region);
	if (first + (uint64_t)count > BUS_PAGES)
		return false;
	for (uint32_t p = 0; p < count; p++)
		if (space->at[first + p])
			return false;
	space_region_t *r = space->region;
	while (r < space->region + SPACE_REGIONS && r->size)
		r++;
	if (r == space->region + SPACE_REGIONS)
		return false;
	*r = *region;
	if (!r->backing)
		r->backing = r->size;
	if (!r->width)
		r->width = space->width;
	for (uint32_t p = 0; p < count; p++)
	{
		space->at[first + p] = r;
		set_page(space, r, first + p);
	}
	return true;
}

bool space_map_memory(space_t *space, uint32_t first, uint32_t size, void *data, uint32_t backing, bool writable)
{
	const space_region_t r = { first, size, data, backing, 0, writable, NULL, NULL, NULL };
	return space_map(space, &r);
}

void space_unmap(space_t *space, uint32_t first)
{
	for (space_region_t *r = space->region; r < space->region + SPACE_REGIONS; r++)
		if (r->size && r->first == first)
		{
			const uint32_t page = first >> BUS_PAGE_BITS;
			for (uint32_t p = 0; p < pages_of(r); p++)
			{
				space->at[page + p] = NULL;
				set_page(space, NULL, page + p);
			}
			memset(r, 0, sizeof(*r));
			return;
		}
}
