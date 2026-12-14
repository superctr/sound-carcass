/* A bus, as a device sees it and as a board builds it.
 *
 * A device knows nothing of the addresses it puts out: it reads and writes through a Bus, which the board answers.
 * Each 1 MiB page of addresses the board backs plainly with memory is given to the device as a pointer, in the table
 * of the width of the part answering it: page8 for a byte-wide part, page16 for a 16-bit one.  A device reads the
 * width it means from the table of that width, a page not in it, and every write, going to the callbacks.  So a
 * 16-bit device that reads a byte-wide bank a byte at a time reads a byte-wide part directly, and a byte-wide part
 * costs no more memory than its image.
 *
 * The board builds the bus as a Space, an address space of 8- or 16-bit units: regions, the chip selects, each a
 * window answered by memory (a part `width` bits wide, repeating through the window every `backing` units, as a part
 * without its upper address lines does; writable or not) or by callbacks, and `open`, what the bus floats to where
 * nothing drives it: an address nothing answers, and the high eight data lines over a byte-wide part.
 */
#ifndef CORE_BUS_H
#define CORE_BUS_H

#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace scemu::core
{

constexpr int BUS_PAGE_BITS = 20;
constexpr int BUS_PAGES = 4096;
constexpr uint32_t BUS_PAGE_MASK = (1u << BUS_PAGE_BITS) - 1;

class Bus
{
public:
	const uint8_t *page8[BUS_PAGES];
	const uint16_t *page16[BUS_PAGES];
	uint32_t (*read)(void *user, uint32_t address);
	void (*write)(void *user, uint32_t address, uint32_t data);
	void *user;

	uint8_t load8(uint32_t address) const
	{
		const uint8_t *page = page8[address >> BUS_PAGE_BITS];
		return page ? page[address & BUS_PAGE_MASK] : (uint8_t)read(user, address);
	}

	uint16_t load16(uint32_t address) const
	{
		const uint16_t *page = page16[address >> BUS_PAGE_BITS];
		return page ? page[address & BUS_PAGE_MASK] : (uint16_t)read(user, address);
	}

	void store(uint32_t address, uint32_t data) const { write(user, address, data); }
};

static_assert(std::is_standard_layout_v<Bus> && std::is_trivially_copyable_v<Bus>);

/* ---------------------------------------------------------------- the board's side */

constexpr int SPACE_REGIONS = 32;

class Space
{
public:
	struct Region
	{
		uint32_t first;                  /* page-aligned */
		uint32_t size;                   /* the window, in units */
		const void *data;                /* the part answering it, `backing` units repeated, or nullptr for the callbacks */
		uint32_t backing;                /* 0 for the whole window */
		int width;                       /* the part's, 8 or 16; 0 for the space's */
		void *writes;                    /* data again where the part takes writes, else nullptr */
		uint32_t (*read)(void *user, uint32_t address);
		void (*write)(void *user, uint32_t address, uint32_t data);
		void *user;
	};

	void init(int bits, uint32_t (*floats)(void *user, uint32_t address), void *floats_user);
	/* false when `first` is not page-aligned, a page it needs is taken or the table is full */
	bool map(const Region *mapping);
	/* a region over a part of the space's width: `size` units from `first`, `data` holding `backing` of them (0 for all) */
	bool map_memory(uint32_t first, uint32_t size, void *data, uint32_t backing, bool writable);
	/* the same, read only */
	bool map_memory(uint32_t first, uint32_t size, const void *data, uint32_t backing);
	/* drops the region that starts at `first` */
	void unmap(uint32_t first);
	uint32_t read(uint32_t address) const;
	void write(uint32_t address, uint32_t data);
	/* what the bus floats to at an address */
	uint32_t floating(uint32_t address) const;
	/* For the debugger: from `address`, `count` units as bytes, or with `cell_width` 16 `count` byte pairs; a 16-bit space's
	 * cell is one unit, low byte first, or its low byte alone. */
	void peek(uint32_t address, uint8_t *buffer, size_t count, int cell_width) const;

	int width;                       /* 8 or 16 */
	Region region[SPACE_REGIONS];
	const Region *at[BUS_PAGES];
	uint32_t (*open)(void *user, uint32_t address);
	void *user;
	Bus bus;
};

static_assert(std::is_standard_layout_v<Space> && std::is_trivially_copyable_v<Space>);


/* the bus left to its pull-ups: every line high */
uint32_t space_pulled_up(void *user, uint32_t address);

}

#endif
