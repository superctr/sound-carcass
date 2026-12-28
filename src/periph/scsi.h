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

/* A SCSI-2 target, a fixed disk, a removable disk drive or a CD-ROM drive, over a store of whole blocks, as the
 * controller sees it: it is selected, takes its command bytes, then asks for data in or out, gives its status and its
 * message and lets the bus go.  Its pace is its own: a delay before a command's data and a time for each data byte. */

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
 * and the logical block length; the length of its commands in group 6, zero the target's; its own commands, a
 * function given the target with the command in it, true where it took the command in the target's place; and
 * whether its medium comes out (Inquiry's removable bit, and a medium put in reported as one changed by hand).  The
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
	bool removable;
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
	/* the medium, or none with a nullptr media; an error where the target cannot take it.  A disc put into a CD-ROM drive,
	 * or a cartridge into a removable disk drive, that was there before (`changed`) is reported as a real drive reports
	 * one changed by hand: the next command finds the drive open (not ready, no medium), the one after it a unit
	 * attention.  A state's load reports one the same way */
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
	/* a CD-ROM drive, or a disk drive whose medium comes out */
	bool removable() const { return kind == Kind::CDROM || (drive && drive->removable); }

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
	bool stopped;
};

/* The lines of a bus between a second initiator and a chip that answers it as a target: the initiator's (its byte
 * while it drives the data lines, SEL, ATN, ACK) and the target's (its byte, BSY, REQ, and MSG, C/D, I/O as a Phase) */
struct ScsiLines
{
	uint8_t data;
	bool sel, atn, ack;
	uint8_t target_data;
	bool bsy, req;
	uint8_t phase;
};

/* A second initiator on a machine's bus, as a computer on its cable: it waits for the bus to be free, selects a target
 * by its ID, sends the command's bytes, gives or takes the data the target asks for, keeps the status and the message,
 * and is done when the target lets the bus go.  The chip that answers keeps its target's side of the lines and tells
 * the host each change; the host answers within it.  The host asks for the bus at each of the board's slices, no
 * sooner than 100 µs after it was last let go, as a computer's next command comes, until the target answers or the
 * selection's time is out. */
class ScsiHost
{
public:
	/* the chip as the host reaches it: whether the bus is free of the chip's own work, and the selection put on the
	 * lines, which the chip answers by raising BSY where it takes it */
	struct Port
	{
		bool (*free)(void *chip);
		void (*select)(void *chip, uint64_t now);
		void *chip;
	};

	enum Flags
	{
		WITH_ATN = 1,    /* selection with ATN, IDENTIFY (LUN 0) in MESSAGE OUT */
		AUTO_SENSE = 2   /* REQUEST SENSE after a CHECK CONDITION, into the sense bytes */
	};

	enum Error
	{
		NONE,
		NO_TARGET,   /* no answer to the selection */
		RESET,       /* the bus or the chip reset under the command */
		ABORTED,     /* given up by the host: the machine reset, a state loaded */
		BUS_FREE     /* the target let the bus go before its status */
	};

	/* `clock_hz` the board's time unit */
	void init(uint32_t clock_hz, const Port *chip_port);
	/* the host's ID, or none with -1 */
	void set_id(int host_id) { id = (int8_t)host_id; }
	/* a command for the target at an ID; the buffers stay the caller's until it is done.  False where one is under way
	 * or the host has no ID */
	bool submit(int target_id, const uint8_t *cdb, size_t cdb_len, const uint8_t *out, size_t out_len, uint8_t *in,
	            size_t in_cap, unsigned flags);
	/* at a slice's edge: the selection tried */
	void service(uint64_t now);
	/* the target's lines changed */
	void target_changed(uint64_t now);
	/* the bus reset, or the chip reset while it held it */
	void bus_reset();
	/* the command given up */
	void abort();
	bool busy() const { return state != IDLE && state != DONE; }
	bool connected() const { return state == CONNECTED; }

	enum State { IDLE, WAITING, CONNECTED, DONE };

	ScsiLines lines;
	int8_t id;
	uint8_t state;
	uint8_t target;
	uint8_t flags;
	bool sensing;
	bool identified;
	uint64_t since;
	/* when the bus was last let go: the next selection waits out a bus free time after it */
	uint64_t freed;

	const uint8_t *cdb;
	uint8_t cdb_len;
	uint8_t cdb_pos;
	const uint8_t *out;
	size_t out_len, out_pos;
	uint8_t *in;
	size_t in_cap, in_len, in_dropped;
	/* the data in's length while REQUEST SENSE runs */
	size_t data_len;

	/* the result */
	int status;
	uint8_t message;
	uint8_t sense[18];
	size_t sense_len;
	uint8_t error;

	uint32_t clock;
	Port port;
	uint8_t sense_cdb[6];
};
}

#endif
