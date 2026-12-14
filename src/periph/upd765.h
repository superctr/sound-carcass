#ifndef SCEMU_UPD765_H
#define SCEMU_UPD765_H

#include <array>
#include <cstdint>
#include "core/media.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* NEC µPD765 floppy disk controller, with the µPD72065/72068 family's auxiliary commands as an option: the status
 * register (A0 = 0, where the family also takes its auxiliary commands) and the data register (A0 = 1); READ DATA, READ
 * DELETED DATA, READ TRACK, READ ID, WRITE DATA, WRITE DELETED DATA, FORMAT TRACK, the three SCANs, RECALIBRATE, SEEK,
 * SENSE INTERRUPT STATUS, SENSE DRIVE STATUS and SPECIFY; INT, DRQ with DACK, and TC.  Up to four 3.5" drives on its
 * interface, each with its motor, its change line and its density sense.  Time is the board's clock, given at init, as
 * `now` on every call.  A medium is a disk of 512-byte sectors and two heads, 80 cylinders or 81: 1.44 MB (18 sectors a
 * track, read at 500 kbit/s) or 720 KB (9, at 250), turning at 300 rpm. */

constexpr int UPD765_DRIVES = 4;
constexpr uint32_t UPD765_SECTOR = 512u;

class Upd765
{
public:
	struct Link
	{
		void (*intrq)(void *user, bool state);
		/* DRQ asks for one byte; DACK's byte ends the request, and the next byte's is a new one */
		void (*drq)(void *user, bool state);
		/* the EM pins (ENABLE MOTORS), each drive's motor */
		void (*motor)(void *user, unsigned drive, bool on);
		/* a step pulse to a drive's head */
		void (*step)(void *user, unsigned drive);
		void *user;
	};

	struct Config
	{
		uint8_t drives;            /* drives connected, from DS0 on (1-4) */
		bool ready_tied;           /* READY held true by the board, not the drives' */
		bool auxiliary;            /* the µPD72065B/72067/72068/72069's auxiliary commands at A0 = 0 */
		uint8_t recalibrate_steps; /* 77 on the µPD765A, 255 on the µPD72065 family */
	};

	/* a drive on the interface and the controller's own record of it */
	struct Drive
	{
		core::Media media;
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
	};

	/* `clock` is the board's time unit in Hz; `config` nullptr for one drive, READY from the drive, no auxiliary commands */
	void init(uint32_t clock_hz, const Config *settings, const Link *wiring);
	/* the RESET pin: the controller idle, the motors off, the media kept */
	void reset(uint64_t now);
	uint8_t read(unsigned offset, uint64_t now);
	void write(unsigned offset, uint8_t data, uint64_t now);
	/* DACK: a byte of the execution phase */
	uint8_t dma_read(uint64_t now);
	void dma_write(uint8_t data, uint64_t now);
	/* TC, a pulse: the transfer ends with the sector under way */
	void terminal_count(uint64_t now);
	/* the data rate in bit/s, as the board's pins set it (the auxiliary commands set it too) */
	void set_rate(uint32_t hz);
	/* the controller's own events up to now, and when the next falls due (UINT64_MAX for none) */
	void advance(uint64_t now);
	uint64_t next_event() const;
	/* a disk put in a drive (core/media.h's floppy geometry), or taken out with nullptr; the drive's change line goes up
	 * either way.  An error where the medium is not a floppy's size. */
	const char *insert(unsigned unit, const core::Media *media, uint64_t now);
	/* the controller and the drives' heads, never the media: loaded, every drive's change line is up, as if its disk had
	 * been taken out and put back */
	void state(core::StateRegistry *reg);
	bool motor_on(unsigned unit) const { return drive[unit & 3].motor; }
	bool disk_hd(unsigned unit) const { return drive[unit & 3].present && drive[unit & 3].sectors == 18; }
	bool disk_changed(unsigned unit) const { return drive[unit & 3].changed; }
	bool has_disk(unsigned unit) const { return drive[unit & 3].present; }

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
	std::array<uint8_t, UPD765_SECTOR> buffer;

	uint32_t clock;
	Config config;
	Link link;
	Drive drive[UPD765_DRIVES];
};

/* the drive's lines: its disk change (true from an insertion or a removal until the head steps with a disk in), its
 * density sense (true for a 2HD disk), its motor */
}

#endif
