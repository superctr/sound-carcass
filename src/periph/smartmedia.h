#ifndef SCEMU_SMARTMEDIA_H
#define SCEMU_SMARTMEDIA_H

#include <memory>
#include <array>
#include <cstdint>
#include <cstddef>
#include "core/owned.h"
#include "core/media.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A SmartMedia card, 2 to 128 MB, on its eight I/O pins.  Its image is MAME's second card format: a
 * 1024-byte header with the maker and device codes, then every page followed by its spare area.  The card is a
 * medium of that image a byte a block, the host's or a copy the card keeps itself; a state holds the chip, never the
 * card. */

constexpr uint32_t SMARTMEDIA_HEADER = 1024u;
constexpr uint32_t SMARTMEDIA_PAGE_MAX = 528u;
constexpr uint32_t SMARTMEDIA_PROGRAM_US = 200u;
constexpr uint32_t SMARTMEDIA_ERASE_US = 2000u;

class Smartmedia
{
public:
	/* the card, a medium of 1-byte blocks, or none with nullptr; an error where it is not a card's image.  A medium that is
	 * read-only is a card with its sticker on. */
	const char *insert(const core::Media *medium, bool write_protected);
	/* a card the chip keeps a copy of, or none with a nullptr image */
	const char *insert_copy(const void *image, size_t bytes, bool write_protected);
	void release();
	void reset();
	/* the whole image as the card holds it now, its size; 0 without a card, a buffer too small or a read that failed */
	size_t get(void *out, size_t space) const;
	/* the microseconds the card holds its R/B line low after the command: a page program, a block erase */
	uint32_t command(uint8_t data, bool write_enable);
	void address(uint8_t data);
	void write(uint8_t data);
	uint8_t read(bool write_enable);
	void state(core::StateRegistry *reg);

	core::Media media;
	bool present;
	core::Owned<uint8_t[]> copy;
	uint8_t id[3];
	size_t size;
	uint32_t page_data;
	uint32_t page_total;
	uint32_t pages;
	uint32_t pages_per_block;
	uint8_t row_bytes;
	bool protected_;
	uint32_t writes;      /* moved on with every page written or block erased */

	uint8_t mode;
	uint8_t pointer;
	uint8_t address_count;
	uint32_t column;
	uint32_t row;
	uint32_t offset;
	uint8_t id_index;
	bool fail;
	std::array<uint8_t, SMARTMEDIA_PAGE_MAX> buffer;
	std::array<uint8_t, SMARTMEDIA_PAGE_MAX> page;
	uint32_t page_row;
};

/* a card image's pages from its header: the data bytes a page, the pages a block; false where the device code is no
 * card's */
/* a blank card of mb megabytes (2 to 128), every page erased, made with malloc; nullptr for another size */
uint8_t *smartmedia_blank(unsigned mb, size_t *size);
}

#endif
