#ifndef SCEMU_FDC37C78_H
#define SCEMU_FDC37C78_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/media.h"

/* SMSC FDC37C78 floppy disk controller (82077-compatible, PC-AT mode) with one 3.5" drive on DS1: the configuration
 * port, DOR, MSR and DSR, the FIFO, DIR and CCR at offsets 0-7; SPECIFY, CONFIGURE, DUMPREG, SENSE DRIVE STATUS,
 * RECALIBRATE, SEEK, SENSE INTERRUPT STATUS, READ DATA, WRITE DATA, VERIFY, READ ID and FORMAT TRACK; INTRQ, and DRQ a
 * byte a request.  Time is the board's clock, given at init, as `now` on every call.  The medium is a disk of 512-byte
 * sectors and two heads, 80 cylinders or 81: 1.44 MB (18 sectors a track, read at 500 kbit/s) or 720 KB (9, at 250). */

#define FDC37C78_DRIVE 1
#define FDC37C78_SECTOR 512u
#define FDC37C78_SIZE_2HD 1474560u
#define FDC37C78_SIZE_2DD 737280u

/* INTRQ and DRQ as their pins change, true asserted, both gated by DOR's DMA bit as in PC-AT mode (INTRQ by its reset
 * bit too).  DRQ asks for one byte: DACK's byte ends the request, and the next byte's is a new one (the line drops and
 * rises again within the access, an edge for a DMA that senses edges). */
typedef struct fdc37c78_link
{
	void (*intrq)(void *user, bool state);
	void (*drq)(void *user, bool state);
	void *user;
} fdc37c78_link_t;

/* a drive's sense interrupt status, and a recalibrate or seek under way */
typedef struct fdc37c78_drive
{
	uint8_t st0;
	uint8_t pcn;
	bool filled;
	bool seek;
	bool ready;
	uint8_t busy;
	bool done_wait;
	uint8_t counter;
	uint8_t target;
	uint64_t at;
} fdc37c78_drive_t;

typedef struct fdc37c78
{
	uint8_t dor;
	uint8_t config_key;
	bool config_mode;
	uint8_t config_index;
	uint8_t config_regs[16];
	uint8_t phase;
	uint8_t command[16];
	uint8_t command_pos;
	uint8_t result[10];
	uint8_t result_pos;
	uint8_t result_count;
	uint16_t spec;
	uint8_t configure[3];
	uint32_t rate;
	uint8_t drive_busy;
	uint8_t cyl;
	uint64_t poll_at;
	bool irq;
	bool line;
	fdc37c78_drive_t drive[4];

	/* the medium on DS1: the change line, the ID READ ID gives next */
	bool changed;
	uint8_t next_id;

	/* the execution phase: the transfer's next sector (cylinder, head, record), the bytes of the sector buffer moved,
	 * and when the next sector's data is ready (UINT64_MAX while a byte is requested) */
	uint8_t xfer_c, xfer_h, xfer_r;
	uint16_t xfer_pos;
	uint64_t xfer_at;
	bool drq;
	bool drq_line;
	uint8_t buffer[FDC37C78_SECTOR];

	uint32_t clock;
	fdc37c78_link_t link;
	media_t media;
	bool present;
	uint8_t cylinders;
	uint8_t sectors;
} fdc37c78_t;

/* `clock` is the board's time unit in Hz */
void fdc37c78_init(fdc37c78_t *f, uint32_t clock, const fdc37c78_link_t *link);
/* power-on: DOR zero (the controller held in reset), the medium kept */
void fdc37c78_reset(fdc37c78_t *f, uint64_t now);

uint8_t fdc37c78_read(fdc37c78_t *f, unsigned offset, uint64_t now);
void fdc37c78_write(fdc37c78_t *f, unsigned offset, uint8_t data, uint64_t now);
/* DACK: a byte of the execution phase, the FIFO's as the DMA reaches it */
uint8_t fdc37c78_dma_read(fdc37c78_t *f, uint64_t now);
void fdc37c78_dma_write(fdc37c78_t *f, uint8_t data, uint64_t now);

/* the controller's own events up to now, and when the next falls due (UINT64_MAX for none) */
void fdc37c78_advance(fdc37c78_t *f, uint64_t now);
uint64_t fdc37c78_next_event(const fdc37c78_t *f);

/* a disk put in the drive (core/media.h's floppy geometry), or taken out with NULL; the change line goes to 1 either way.  An
 * error where the medium is not a floppy's size. */
const char *fdc37c78_insert(fdc37c78_t *f, const media_t *media, uint64_t now);
static inline bool fdc37c78_has_disk(const fdc37c78_t *f) { return f->present; }

struct state_registry;
/* the controller, never the medium: loaded, the change line is up, as if the disk had been taken out and put back */
void fdc37c78_state(fdc37c78_t *f, struct state_registry *reg);

#endif
