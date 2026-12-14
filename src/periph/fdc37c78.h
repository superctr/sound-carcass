#ifndef SCEMU_FDC37C78_H
#define SCEMU_FDC37C78_H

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

/* SMSC FDC37C78 floppy disk controller (82077-compatible, PC-AT mode) with one 3.5" drive on DS1: the configuration
 * port, DOR, MSR and DSR, the FIFO, DIR and CCR at offsets 0-7; SPECIFY, CONFIGURE, DUMPREG, SENSE DRIVE STATUS,
 * RECALIBRATE, SEEK, SENSE INTERRUPT STATUS, READ DATA, WRITE DATA, VERIFY, READ ID and FORMAT TRACK; INTRQ, and DRQ a
 * byte a request.  Time is the board's clock, given at init, as `now` on every call.  The medium is a disk of 512-byte
 * sectors and two heads, 80 cylinders or 81: 1.44 MB (18 sectors a track, read at 500 kbit/s) or 720 KB (9, at 250). */

constexpr int FDC37C78_DRIVE = 1;
constexpr uint32_t FDC37C78_SECTOR = 512u;
constexpr uint32_t FDC37C78_SIZE_2HD = 1474560u;
constexpr uint32_t FDC37C78_SIZE_2DD = 737280u;

class Fdc37c78
{
public:
	/* INTRQ and DRQ as their pins change, true asserted, both gated by DOR's DMA bit as in PC-AT mode (INTRQ by its reset
	 * bit too).  DRQ asks for one byte: DACK's byte ends the request, and the next byte's is a new one (the line drops and
	 * rises again within the access, an edge for a DMA that senses edges). */
	struct Link
	{
		void (*intrq)(void *user, bool state);
		void (*drq)(void *user, bool state);
		void *user;
	};

	/* a drive's sense interrupt status, and a recalibrate or seek under way */
	struct Drive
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
	};

	/* `clock` is the board's time unit in Hz */
	void init(uint32_t clock_hz, const Link *wiring);
	/* power-on: DOR zero (the controller held in reset), the medium kept */
	void reset(uint64_t now);
	uint8_t read(unsigned offset, uint64_t now);
	void write(unsigned offset, uint8_t data, uint64_t now);
	/* DACK: a byte of the execution phase, the FIFO's as the DMA reaches it */
	uint8_t dma_read(uint64_t now);
	void dma_write(uint8_t data, uint64_t now);
	/* the controller's own events up to now, and when the next falls due (UINT64_MAX for none) */
	void advance(uint64_t now);
	uint64_t next_event() const;
	/* a disk put in the drive (core/media.h's floppy geometry), or taken out with nullptr; the change line goes to 1 either way.  An
	 * error where the medium is not a floppy's size. */
	const char *insert(const core::Media *medium, uint64_t now);
	/* the controller, never the medium: loaded, the change line is up, as if the disk had been taken out and put back */
	void state(core::StateRegistry *reg);
	bool has_disk() const { return present; }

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
	Drive drive[4];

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
	std::array<uint8_t, FDC37C78_SECTOR> buffer;

	uint32_t clock;
	Link link;
	core::Media media;
	bool present;
	uint8_t cylinders;
	uint8_t sectors;
};
}

#endif
