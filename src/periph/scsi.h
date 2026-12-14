#ifndef SCEMU_SCSI_H
#define SCEMU_SCSI_H

#include <array>
#include <cstdint>
#include <cstddef>
#include "core/media.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A SCSI-2 target, a fixed disk or a CD-ROM drive, over a store of whole blocks, as the controller sees it: it is
 * selected, takes its command bytes, then asks for data in or out, gives its status and its message and lets the bus
 * go.  Its pace is its own: a delay before a command's data and a time for each data byte. */

constexpr uint32_t SCSI_BLOCK_MAX = 2048u;
constexpr uint32_t SCSI_REPLY_MAX = 256u;

class ScsiTarget
{
public:
	enum Phase
	{
		DATA_OUT = 0,
		DATA_IN = 1,
		COMMAND = 2,
		STATUS = 3,
		MESSAGE_OUT = 6,
		MESSAGE_IN = 7,
		BUS_FREE = 8
	};

	enum class Kind
	{
		DISK,
		CDROM
	};

	void init(Kind unit_kind);
	/* the medium, or none with a nullptr media; an error where the target cannot take it.  A disc put into a CD-ROM drive
	 * that was there before (`changed`) is reported as a real drive reports a disc changed by hand: the next command finds
	 * the drive open (not ready, no medium), the one after it a unit attention.  A state's load reports one the same way */
	const char *insert(const core::Media *medium, bool changed);
	void reset();
	/* a CD-ROM drive's speed as a multiple of 150 kB/s (2 when attached); a disk's data comes as fast as it is taken */
	void set_speed(unsigned speed);
	/* the controller's side: selection, then bytes in the phase the target asks for */
	void select();
	void put(uint8_t data);
	uint8_t get();
	/* the time that has passed on the bus */
	void advance(uint64_t ns);
	/* nanoseconds before the target asks for its next byte */
	uint32_t wait_ns() const;
	/* a CD-ROM drive's transport as a hand on its keys has it: play from a sector to the disc's end (false on a data
	 * track or with no disc), pause and go on, stop; and what it does, 0 stopped, 1 playing, 2 paused, with the sector
	 * it is at */
	bool cd_play(uint32_t sector);
	void cd_pause(bool paused);
	void cd_stop();
	int cd_state(uint32_t *sector);
	/* a CD-ROM drive's Inquiry vendor and product, 24 characters; nullptr the target's own */
	void set_identity(const char *text);
	/* the frames of 16-bit stereo at 44.1 kHz a CD-ROM drive has played since the last call, the latest `max` of them */
	size_t audio_frames(int16_t *out, size_t max);
	/* the target, never its medium */
	void state(core::StateRegistry *reg);
	Phase bus_phase() const { return static_cast<Phase>(phase); }

	Kind kind;
	core::Media media;
	bool present;
	uint8_t opened;

	uint32_t byte_ns;
	uint32_t read_delay_ns;
	uint32_t bus_ns;
	uint32_t seek_ns;
	uint32_t buffer_bytes;

	uint64_t now_ns;
	uint64_t head;
	uint64_t head_ns;
	uint64_t next;
	uint64_t kept;

	uint8_t phase;
	uint8_t cdb[12];
	uint8_t cdb_count;
	uint8_t status;
	uint8_t sense_key, asc, ascq;
	bool first_byte;

	std::array<uint8_t, (SCSI_BLOCK_MAX > SCSI_REPLY_MAX ? SCSI_BLOCK_MAX : SCSI_REPLY_MAX)> buffer;
	uint32_t length;
	uint32_t position;
	uint64_t block;
	uint32_t blocks_left;
	bool writing;
	char identity[24];
	uint8_t audio;
	uint64_t play_frame;
	uint64_t play_end;
	uint64_t play_ns;
	uint64_t heard;
	uint64_t format_start_ns;
	uint64_t format_end_ns;
	bool format_immediate;
};
}

#endif
