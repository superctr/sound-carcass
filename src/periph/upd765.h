#ifndef SCEMU_UPD765_H
#define SCEMU_UPD765_H

#include <stdint.h>
#include <stdbool.h>
#include "core/media.h"

/* NEC µPD765 floppy disk controller, with the µPD72065/72068 family's auxiliary commands as an option: the status
 * register (A0 = 0, where the family also takes its auxiliary commands) and the data register (A0 = 1); READ DATA, READ
 * DELETED DATA, READ TRACK, READ ID, WRITE DATA, WRITE DELETED DATA, FORMAT TRACK, the three SCANs, RECALIBRATE, SEEK,
 * SENSE INTERRUPT STATUS, SENSE DRIVE STATUS and SPECIFY; INT, DRQ with DACK, and TC.  Up to four 3.5" drives on its
 * interface, each with its motor, its change line and its density sense.  Time is the board's clock, given at init, as
 * `now` on every call.  A medium is a disk of 512-byte sectors and two heads, 80 cylinders or 81: 1.44 MB (18 sectors a
 * track, read at 500 kbit/s) or 720 KB (9, at 250), turning at 300 rpm. */

#define UPD765_DRIVES 4
#define UPD765_SECTOR 512u

typedef struct upd765_link
{
	void (*intrq)(void *user, bool state);
	/* DRQ asks for one byte; DACK's byte ends the request, and the next byte's is a new one */
	void (*drq)(void *user, bool state);
	/* the EM pins (ENABLE MOTORS), each drive's motor */
	void (*motor)(void *user, unsigned drive, bool on);
	/* a step pulse to a drive's head */
	void (*step)(void *user, unsigned drive);
	void *user;
} upd765_link_t;

typedef struct upd765_config
{
	uint8_t drives;            /* drives connected, from DS0 on (1-4) */
	bool ready_tied;           /* READY held true by the board, not the drives' */
	bool auxiliary;            /* the µPD72065B/72067/72068/72069's auxiliary commands at A0 = 0 */
	uint8_t recalibrate_steps; /* 77 on the µPD765A, 255 on the µPD72065 family */
} upd765_config_t;

/* a drive on the interface and the controller's own record of it */
typedef struct upd765_drive
{
	media_t media;
	bool present;
	uint8_t cylinders;
	uint8_t sectors;
	bool changed;
	bool motor;
	uint8_t cylinder;

	uint8_t pcn;
	uint8_t st0;
	bool pending;
	bool ready_change;
	bool ready;
	uint8_t move;
	uint8_t target;
	uint8_t steps;
	bool settling;
	uint64_t at;
} upd765_drive_t;

typedef struct upd765
{
	uint8_t phase;
	uint8_t command[9];
	uint8_t command_pos;
	uint8_t result[7];
	uint8_t result_pos;
	uint8_t result_count;
	uint8_t specify[2];
	uint32_t rate;
	uint8_t format;
	uint8_t busy;
	bool irq;
	bool line;
	uint64_t poll_at;

	/* the execution phase: what it waits for and when, the sector under way (cylinder, head, record), the bytes of
	 * the sector moved, the sectors finished, and a result held until its time */
	uint8_t xstate;
	uint64_t xfer_at;
	uint64_t data_at;
	uint8_t xc, xh, xr;
	uint8_t lr, lh, lhead;
	uint8_t head;
	bool held;
	uint16_t pos;
	uint16_t done;
	bool tc;
	bool drq;
	bool drq_line;
	uint8_t st1, st2;
	uint8_t scan;
	uint8_t buffer[UPD765_SECTOR];

	uint32_t clock;
	upd765_config_t config;
	upd765_link_t link;
	upd765_drive_t drive[UPD765_DRIVES];
} upd765_t;

/* `clock` is the board's time unit in Hz; `config` NULL for one drive, READY from the drive, no auxiliary commands */
void upd765_init(upd765_t *f, uint32_t clock, const upd765_config_t *config, const upd765_link_t *link);
/* the RESET pin: the controller idle, the motors off, the media kept */
void upd765_reset(upd765_t *f, uint64_t now);

uint8_t upd765_read(upd765_t *f, unsigned offset, uint64_t now);
void upd765_write(upd765_t *f, unsigned offset, uint8_t data, uint64_t now);
/* DACK: a byte of the execution phase */
uint8_t upd765_dma_read(upd765_t *f, uint64_t now);
void upd765_dma_write(upd765_t *f, uint8_t data, uint64_t now);
/* TC, a pulse: the transfer ends with the sector under way */
void upd765_tc(upd765_t *f, uint64_t now);
/* the data rate in bit/s, as the board's pins set it (the auxiliary commands set it too) */
void upd765_set_rate(upd765_t *f, uint32_t rate);

/* the controller's own events up to now, and when the next falls due (UINT64_MAX for none) */
void upd765_advance(upd765_t *f, uint64_t now);
uint64_t upd765_next_event(const upd765_t *f);

/* a disk put in a drive (core/media.h's floppy geometry), or taken out with NULL; the drive's change line goes up
 * either way.  An error where the medium is not a floppy's size. */
const char *upd765_insert(upd765_t *f, unsigned drive, const media_t *media, uint64_t now);
static inline bool upd765_has_disk(const upd765_t *f, unsigned drive) { return f->drive[drive & 3].present; }
/* the drive's lines: its disk change (true from an insertion or a removal until the head steps with a disk in), its
 * density sense (true for a 2HD disk), its motor */
static inline bool upd765_disk_changed(const upd765_t *f, unsigned drive) { return f->drive[drive & 3].changed; }
static inline bool upd765_disk_hd(const upd765_t *f, unsigned drive) { return f->drive[drive & 3].present && f->drive[drive & 3].sectors == 18; }
static inline bool upd765_motor(const upd765_t *f, unsigned drive) { return f->drive[drive & 3].motor; }

struct state_registry;
/* the controller and the drives' heads, never the media: loaded, every drive's change line is up, as if its disk had
 * been taken out and put back */
void upd765_state(upd765_t *f, struct state_registry *reg);

#endif
