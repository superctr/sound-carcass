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
constexpr size_t SCSI_MODE_MAX = 64u;
/* a CD-ROM drive's audio, as its `audio` and the audio status READ SUB-CHANNEL gives */
constexpr uint8_t SCSI_AUDIO_PLAYING = 0x11;
constexpr uint8_t SCSI_AUDIO_PAUSED = 0x12;
constexpr uint8_t SCSI_AUDIO_DONE = 0x13;
constexpr uint8_t SCSI_AUDIO_NONE = 0x15;

class ScsiTarget;

/* A drive's own answers: its Inquiry's version, vendor, product and revision, its mode pages, each a code, a length
 * and that many bytes, with a mask of the same shape for the changeable values, MODE SELECT then setting those values
 * and the logical block length; the length of its commands in group 6, zero the target's; and its own commands, a
 * function given the target with the command in it, true where it took the command in the target's place.  The
 * target's own answers where there is none */
struct ScsiDrive
{
	uint8_t version;
	char identity[24];
	char revision[4];
	const uint8_t *pages;
	const uint8_t *changeable;
	size_t pages_size;
	uint8_t group6_length;
	bool (*command)(ScsiTarget *t);
};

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
	/* a drive's own answers, or nullptr for the target's; its mode pages' values from their defaults where it changes */
	void set_drive(const ScsiDrive *answers);
	/* for a drive's own commands: data in, the buffer's first `length` bytes but no more than `allocation`; good status;
	 * a check condition with its sense key and code; audio played from one sector to another, zero or the code of the
	 * sense where it cannot be */
	void reply_data(uint32_t length, uint32_t allocation);
	void reply_good();
	void reply_check(uint8_t key, uint8_t code, uint8_t qualifier);
	uint8_t play_sectors(uint32_t from, uint32_t to);
	/* the frames of 16-bit stereo at 44.1 kHz a CD-ROM drive has played since the last call, the latest `max` of them */
	size_t audio_frames(int16_t *out, size_t max);
	/* the target, never its medium */
	void state(core::StateRegistry *reg);
	/* after a state's load, the medium in: a block length the medium cannot take, and mode values a stream left
	 * without the drive's fixed bytes, back to the drive's defaults */
	void restored();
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
	const ScsiDrive *drive;
	uint32_t logical;
	std::array<uint8_t, SCSI_MODE_MAX> mode;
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
