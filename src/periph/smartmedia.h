#ifndef SCEMU_SMARTMEDIA_H
#define SCEMU_SMARTMEDIA_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/media.h"

/* A SmartMedia card, 2 to 128 MB, on its eight I/O pins.  Its image is MAME's second card format: a
 * 1024-byte header with the maker and device codes, then every page followed by its spare area.  The card is a
 * medium of that image a byte a block, the host's or a copy the card keeps itself; a state holds the chip, never the
 * card. */

#define SMARTMEDIA_HEADER 1024u
#define SMARTMEDIA_PAGE_MAX 528u

typedef struct smartmedia
{
	media_t media;
	bool present;
	uint8_t *copy;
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
	uint8_t buffer[SMARTMEDIA_PAGE_MAX];
	uint8_t page[SMARTMEDIA_PAGE_MAX];
	uint32_t page_row;
} smartmedia_t;

/* the card, a medium of 1-byte blocks, or none with NULL; an error where it is not a card's image.  A medium that is
 * read-only is a card with its sticker on. */
const char *smartmedia_insert(smartmedia_t *sm, const media_t *media, bool write_protected);
/* a card the chip keeps a copy of, or none with a NULL image */
const char *smartmedia_insert_copy(smartmedia_t *sm, const void *image, size_t size, bool write_protected);
void smartmedia_release(smartmedia_t *sm);
void smartmedia_reset(smartmedia_t *sm);
static inline bool smartmedia_present(const smartmedia_t *sm) { return sm->present; }
/* the whole image as the card holds it now, its size; 0 without a card, a buffer too small or a read that failed */
size_t smartmedia_get(const smartmedia_t *sm, void *buffer, size_t size);

void smartmedia_command(smartmedia_t *sm, uint8_t data, bool write_enable);
void smartmedia_address(smartmedia_t *sm, uint8_t data);
void smartmedia_write(smartmedia_t *sm, uint8_t data);
uint8_t smartmedia_read(smartmedia_t *sm, bool write_enable);

/* a card image's pages from its header: the data bytes a page, the pages a block; false where the device code is no
 * card's */
bool smartmedia_geometry(const uint8_t *header, unsigned *page, unsigned *pages_per_block);
/* a blank card of mb megabytes (2 to 128), every page erased, made with malloc; NULL for another size */
uint8_t *smartmedia_blank(unsigned mb, size_t *size);

struct state_registry;
void smartmedia_state(smartmedia_t *sm, struct state_registry *reg);

#endif
