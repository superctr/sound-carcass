/* A bus, as a device sees it and as a board builds it (bus.h). */
#include <cstring>
#include "core/bus.h"

namespace scemu::core
{

constexpr uint32_t PAGE = 1u << BUS_PAGE_BITS;

uint32_t space_pulled_up(void *user, uint32_t address)
{
	return 0xffffffffu;
}

uint32_t Space::floating(uint32_t address) const
{
	return open(user, address) & (width == 16 ? 0xffffu : 0xffu);
}

static const Space::Region *region_at(const Space *space, uint32_t address)
{
	const Space::Region *r = space->at[address >> BUS_PAGE_BITS];
	return r && address - r->first < r->size ? r : nullptr;
}

static uint32_t offset_in(const Space::Region *r, uint32_t address)
{
	const uint32_t offset = address - r->first;
	return offset < r->backing ? offset : offset % r->backing;
}

uint32_t Space::read(uint32_t address) const
{
	const Space::Region *r = region_at(this, address);
	if (!r || (!r->data && !r->read))
		return floating(address);
	if (!r->data)
		return r->read(r->user, address);
	const uint32_t offset = offset_in(r, address);
	if (r->width == 16)
		return (static_cast<const uint16_t *>(r->data))[offset];
	return (floating(address) & ~0xffu) | (static_cast<const uint8_t *>(r->data))[offset];
}

void Space::write(uint32_t address, uint32_t data)
{
	const Space::Region *r = region_at(this, address);
	if (!r)
		return;
	if (!r->data)
	{
		if (r->write)
			r->write(r->user, address, data);
	}
	else if (r->writes)
	{
		const uint32_t offset = offset_in(r, address);
		if (r->width == 16)
			(static_cast<uint16_t *>(r->writes))[offset] = data;
		else
			(static_cast<uint8_t *>(r->writes))[offset] = data;
	}
}

void Space::peek(uint32_t address, uint8_t *buffer, size_t count, int cell_width) const
{
	const int step = cell_width == 16 ? 2 : 1;
	for (size_t n = 0; n < count; n++)
		if (width == 16)
		{
			const uint32_t cell = read(address + (uint32_t)n);
			for (int k = 0; k < step; k++)
				buffer[step * n + k] = cell >> (8 * k);
		}
		else
			for (int k = 0; k < step; k++)
				buffer[step * n + k] = (uint8_t)read(address + (uint32_t)(n + (size_t)k));
}

/* a page given to the device directly, in the table of its part's width: wholly inside a memory region, and wholly
 * inside one run of its backing */
static void set_page(Space *space, const Space::Region *r, uint32_t page)
{
	space->bus.page8[page] = nullptr;
	space->bus.page16[page] = nullptr;
	const uint32_t address = page << BUS_PAGE_BITS;
	if (!r || !r->data || address - r->first + (uint64_t)PAGE > r->size)
		return;
	const uint32_t offset = offset_in(r, address);
	if (offset + (uint64_t)PAGE > r->backing)
		return;
	if (r->width == 16)
		space->bus.page16[page] = static_cast<const uint16_t *>(r->data) + offset;
	else
		space->bus.page8[page] = static_cast<const uint8_t *>(r->data) + offset;
}

static uint32_t space_bus_read(void *user, uint32_t address) { return static_cast<const Space *>(user)->read(address); }
static void space_bus_write(void *user, uint32_t address, uint32_t data) { static_cast<Space *>(user)->write(address, data); }

void Space::init(int bits, uint32_t (*floats)(void *user, uint32_t address), void *floats_user)
{
	memset(static_cast<void *>(this), 0, sizeof(*this));
	width = bits;
	open = floats;
	user = floats_user;
	bus.read = space_bus_read;
	bus.write = space_bus_write;
	bus.user = this;
}

static uint32_t pages_of(const Space::Region *r)
{
	return ((uint64_t)r->size + PAGE - 1) >> BUS_PAGE_BITS;
}

bool Space::map(const Space::Region *mapping)
{
	if ((mapping->first & (PAGE - 1)) || !mapping->size)
		return false;
	const uint32_t first = mapping->first >> BUS_PAGE_BITS;
	const uint32_t count = pages_of(mapping);
	if (first + (uint64_t)count > BUS_PAGES)
		return false;
	for (uint32_t p = 0; p < count; p++)
		if (at[first + p])
			return false;
	Space::Region *r = region;
	while (r < region + SPACE_REGIONS && r->size)
		r++;
	if (r == region + SPACE_REGIONS)
		return false;
	*r = *mapping;
	if (!r->backing)
		r->backing = r->size;
	if (!r->width)
		r->width = width;
	for (uint32_t p = 0; p < count; p++)
	{
		at[first + p] = r;
		set_page(this, r, first + p);
	}
	return true;
}

bool Space::map_memory(uint32_t first, uint32_t size, void *data, uint32_t backing, bool writable)
{
	Region r = { first, size, data, backing, 0, writable ? data : nullptr, nullptr, nullptr, nullptr };
	return map(&r);
}

bool Space::map_memory(uint32_t first, uint32_t size, const void *data, uint32_t backing)
{
	Region r = { first, size, data, backing, 0, nullptr, nullptr, nullptr, nullptr };
	return map(&r);
}

void Space::unmap(uint32_t first)
{
	for (Space::Region *r = region; r < region + SPACE_REGIONS; r++)
		if (r->size && r->first == first)
		{
			const uint32_t page = first >> BUS_PAGE_BITS;
			for (uint32_t p = 0; p < pages_of(r); p++)
			{
				at[page + p] = nullptr;
				set_page(this, nullptr, page + p);
			}
			memset(r, 0, sizeof(*r));
			return;
		}
}
}
