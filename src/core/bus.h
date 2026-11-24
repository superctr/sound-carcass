/* A bus, as a device sees it and as a board builds it.
 *
 * A device knows nothing of the addresses it puts out: it reads and writes through a bus_t, which the board answers.
 * Each 1 MiB page of addresses the board backs plainly with memory is given to the device as a pointer, in the table
 * of the width of the part answering it: page8 for a byte-wide part, page16 for a 16-bit one.  A device reads the
 * width it means from the table of that width, a page not in it, and every write, going to the callbacks.  So a
 * 16-bit device that reads a byte-wide bank a byte at a time reads a byte-wide part directly, and a byte-wide part
 * costs no more memory than its image.
 *
 * The board builds the bus as a space_t, an address space of 8- or 16-bit units: regions, the chip selects, each a
 * window answered by memory (a part `width` bits wide, repeating through the window every `backing` units, as a part
 * without its upper address lines does; writable or not) or by callbacks, and `open`, what the bus floats to where
 * nothing drives it: an address nothing answers, and the high eight data lines over a byte-wide part.
 */
#ifndef CORE_BUS_H
#define CORE_BUS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define BUS_PAGE_BITS 20
#define BUS_PAGES 4096
#define BUS_PAGE_MASK ((1u << BUS_PAGE_BITS) - 1)

typedef struct bus
{
	const uint8_t *page8[BUS_PAGES];
	const uint16_t *page16[BUS_PAGES];
	uint32_t (*read)(void *user, uint32_t address);
	void (*write)(void *user, uint32_t address, uint32_t data);
	void *user;
} bus_t;

static inline uint8_t bus_load8(const bus_t *bus, uint32_t address)
{
	const uint8_t *page = bus->page8[address >> BUS_PAGE_BITS];
	return page ? page[address & BUS_PAGE_MASK] : (uint8_t)bus->read(bus->user, address);
}

static inline uint16_t bus_load16(const bus_t *bus, uint32_t address)
{
	const uint16_t *page = bus->page16[address >> BUS_PAGE_BITS];
	return page ? page[address & BUS_PAGE_MASK] : (uint16_t)bus->read(bus->user, address);
}

static inline void bus_store(const bus_t *bus, uint32_t address, uint32_t data)
{
	bus->write(bus->user, address, data);
}

/* ---------------------------------------------------------------- the board's side */

#define SPACE_REGIONS 32

typedef struct space_region
{
	uint32_t first;                  /* page-aligned */
	uint32_t size;                   /* the window, in units */
	void *data;                      /* the part answering it, `backing` units repeated, or NULL for the callbacks */
	uint32_t backing;                /* 0 for the whole window */
	int width;                       /* the part's, 8 or 16; 0 for the space's */
	bool writable;
	uint32_t (*read)(void *user, uint32_t address);
	void (*write)(void *user, uint32_t address, uint32_t data);
	void *user;
} space_region_t;

typedef struct space
{
	int width;                       /* 8 or 16 */
	space_region_t region[SPACE_REGIONS];
	const space_region_t *at[BUS_PAGES];
	uint32_t (*open)(void *user, uint32_t address);
	void *user;
	bus_t bus;
} space_t;

void space_init(space_t *space, int width, uint32_t (*open)(void *user, uint32_t address), void *user);
/* false when `first` is not page-aligned, a page it needs is taken or the table is full */
bool space_map(space_t *space, const space_region_t *region);
/* a region over a part of the space's width: `size` units from `first`, `data` holding `backing` of them (0 for all) */
bool space_map_memory(space_t *space, uint32_t first, uint32_t size, void *data, uint32_t backing, bool writable);
/* drops the region that starts at `first` */
void space_unmap(space_t *space, uint32_t first);
uint32_t space_read(const space_t *space, uint32_t address);
void space_write(space_t *space, uint32_t address, uint32_t data);
/* what the bus floats to at an address */
uint32_t space_open(const space_t *space, uint32_t address);
/* For the debugger: from `address`, `count` units as bytes, or with `width` 16 `count` byte pairs; a 16-bit space's
 * cell is one unit, low byte first, or its low byte alone. */
void space_peek(const space_t *space, uint32_t address, uint8_t *buffer, size_t count, int width);

/* the bus left to its pull-ups: every line high */
uint32_t space_pulled_up(void *user, uint32_t address);

#endif
