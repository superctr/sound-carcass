#ifndef SCEMU_SCSI_H
#define SCEMU_SCSI_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/media.h"

/* A SCSI-2 target, a fixed disk or a CD-ROM drive, over a store of whole blocks, as the controller sees it: it is
 * selected, takes its command bytes, then asks for data in or out, gives its status and its message and lets the bus
 * go.  Its pace is its own: a delay before a command's data and a time for each data byte. */

typedef enum scsi_kind
{
	SCSI_DISK,
	SCSI_CDROM
} scsi_kind_t;

typedef enum scsi_phase
{
	SCSI_DATA_OUT = 0,
	SCSI_DATA_IN = 1,
	SCSI_COMMAND = 2,
	SCSI_STATUS = 3,
	SCSI_MESSAGE_OUT = 6,
	SCSI_MESSAGE_IN = 7,
	SCSI_BUS_FREE = 8
} scsi_phase_t;

#define SCSI_BLOCK_MAX 2048u
#define SCSI_REPLY_MAX 256u

typedef struct scsi_target
{
	scsi_kind_t kind;
	media_t media;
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

	uint8_t buffer[SCSI_BLOCK_MAX > SCSI_REPLY_MAX ? SCSI_BLOCK_MAX : SCSI_REPLY_MAX];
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
} scsi_target_t;

void scsi_target_init(scsi_target_t *t, scsi_kind_t kind);
/* the medium, or none with a NULL media; an error where the target cannot take it.  A disc put into a CD-ROM drive
 * that was there before (`changed`) is reported as a real drive reports a disc changed by hand: the next command finds
 * the drive open (not ready, no medium), the one after it a unit attention.  A state's load reports one the same way */
const char *scsi_target_insert(scsi_target_t *t, const media_t *media, bool changed);
void scsi_target_reset(scsi_target_t *t);
/* a CD-ROM drive's speed as a multiple of 150 kB/s (2 when attached); a disk's data comes as fast as it is taken */
void scsi_target_set_speed(scsi_target_t *t, unsigned speed);

/* the controller's side: selection, then bytes in the phase the target asks for */
void scsi_target_select(scsi_target_t *t);
static inline scsi_phase_t scsi_target_phase(const scsi_target_t *t) { return (scsi_phase_t)t->phase; }
void scsi_target_put(scsi_target_t *t, uint8_t data);
uint8_t scsi_target_get(scsi_target_t *t);
/* the time that has passed on the bus */
void scsi_target_advance(scsi_target_t *t, uint64_t ns);
/* nanoseconds before the target asks for its next byte */
uint32_t scsi_target_wait_ns(const scsi_target_t *t);

struct state_registry;
/* a CD-ROM drive's transport as a hand on its keys has it: play from a sector to the disc's end (false on a data
 * track or with no disc), pause and go on, stop; and what it does, 0 stopped, 1 playing, 2 paused, with the sector
 * it is at */
bool scsi_target_cd_play(scsi_target_t *t, uint32_t sector);
void scsi_target_cd_pause(scsi_target_t *t, bool paused);
void scsi_target_cd_stop(scsi_target_t *t);
int scsi_target_cd_state(scsi_target_t *t, uint32_t *sector);
/* a CD-ROM drive's Inquiry vendor and product, 24 characters; NULL the target's own */
void scsi_target_set_identity(scsi_target_t *t, const char *identity);
/* the frames of 16-bit stereo at 44.1 kHz a CD-ROM drive has played since the last call, the latest `max` of them */
size_t scsi_target_audio(scsi_target_t *t, int16_t *out, size_t max);
/* the target, never its medium */
void scsi_target_state(scsi_target_t *t, struct state_registry *reg);

#endif
