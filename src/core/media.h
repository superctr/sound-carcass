/* A medium in a drive: a store of whole blocks, read and written a number of blocks at a time, as a SCSI target or a
 * floppy controller sees it.  The chips read through it as they read through a bus; who keeps the blocks is the
 * host's business.  A floppy's geometry follows from its size.
 */
#ifndef CORE_MEDIA_H
#define CORE_MEDIA_H

#include <optional>
#include <cstdint>

namespace scemu::core
{

constexpr int MEDIA_TRACK_DATA = 0x04;
constexpr int MEDIA_TRACK_EMPHASIS = 0x01;
constexpr uint32_t MEDIA_SECTOR_BYTES = 2352u;
constexpr uint32_t MEDIA_SECTOR_FRAMES = 588u;

/* a 3.5" disk's layout: blocks in order cylinder, head, sector */
struct FloppyGeometry
{
	uint8_t cylinders;
	uint8_t heads;
	uint8_t sectors;
	uint16_t sector_size;
	bool high_density;
};

class Media
{
public:
	struct Track
	{
		uint8_t number;
		uint8_t control;
		uint32_t start;
	};

	uint32_t block_size;
	uint64_t blocks;
	bool read_only;
	bool (*read)(void *user, uint64_t block, uint32_t count, void *data);
	bool (*write)(void *user, uint64_t block, uint32_t count, const void *data);   /* nullptr on a medium never written */
	void *user;
	/* a compact disc's tracks in order, its lead-out and its audio sectors; none on any other medium */
	const Track *tracks;
	unsigned track_count;
	uint32_t lead_out;
	bool (*read_audio)(void *user, uint32_t sector, uint32_t count, void *data);

	bool writable() const { return !read_only && write; }

	/* 720 KB (2DD) and 1.44 MB (2HD) disks of 512-byte sectors, 80 cylinders or 81; none for another size */
	std::optional<FloppyGeometry> geometry() const
	{
		if (block_size != 512)
			return std::nullopt;
		for (uint8_t sectors = 9; sectors <= 18; sectors += 9)
			for (uint8_t cylinders = 80; cylinders <= 81; cylinders++)
				if (blocks == (uint64_t)cylinders * 2 * sectors)
					return FloppyGeometry{ cylinders, 2, sectors, 512, sectors == 18 };
		return std::nullopt;
	}
};

}

#endif
