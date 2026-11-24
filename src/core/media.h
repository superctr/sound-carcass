/* A medium in a drive: a store of whole blocks, read and written a number of blocks at a time, as a SCSI target or a
 * floppy controller sees it.  The chips read through it as they read through a bus; who keeps the blocks is the
 * host's business.  A floppy's geometry follows from its size.
 */
#ifndef CORE_MEDIA_H
#define CORE_MEDIA_H

#include <stdint.h>
#include <stdbool.h>

#define MEDIA_TRACK_DATA 0x04
#define MEDIA_TRACK_EMPHASIS 0x01
#define MEDIA_SECTOR_BYTES 2352u
#define MEDIA_SECTOR_FRAMES 588u

typedef struct media_track
{
	uint8_t number;
	uint8_t control;
	uint32_t start;
} media_track_t;

typedef struct media
{
	uint32_t block_size;
	uint64_t blocks;
	bool read_only;
	bool (*read)(void *user, uint64_t block, uint32_t count, void *data);
	bool (*write)(void *user, uint64_t block, uint32_t count, const void *data);   /* NULL on a medium never written */
	void *user;
	/* a compact disc's tracks in order, its lead-out and its audio sectors; none on any other medium */
	const media_track_t *tracks;
	unsigned track_count;
	uint32_t lead_out;
	bool (*read_audio)(void *user, uint32_t sector, uint32_t count, void *data);
} media_t;

static inline bool media_writable(const media_t *m)
{
	return !m->read_only && m->write;
}

/* a 3.5" disk's layout: blocks in order cylinder, head, sector */
typedef struct floppy_geometry
{
	uint8_t cylinders;
	uint8_t heads;
	uint8_t sectors;
	uint16_t sector_size;
	bool high_density;
} floppy_geometry_t;

/* 720 KB (2DD) and 1.44 MB (2HD) disks of 512-byte sectors, 80 cylinders or 81; false for another size */
static inline bool floppy_geometry(const media_t *m, floppy_geometry_t *g)
{
	if (m->block_size != 512)
		return false;
	for (uint8_t sectors = 9; sectors <= 18; sectors += 9)
		for (uint8_t cylinders = 80; cylinders <= 81; cylinders++)
			if (m->blocks == (uint64_t)cylinders * 2 * sectors)
			{
				*g = (floppy_geometry_t){ cylinders, 2, sectors, 512, sectors == 18 };
				return true;
			}
	return false;
}

#endif
