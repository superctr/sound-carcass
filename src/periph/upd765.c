#include <string.h>
#include "periph/upd765.h"
#include "core/state.h"

enum { PHASE_COMMAND, PHASE_EXECUTION, PHASE_RESULT };
enum { STILL, RECALIBRATE, SEEK };

#define RECALIBRATE_SETTLE_US 20u
#define SEEK_SETTLE_US 10u

enum
{
	CMD_READ_TRACK = 0x02, CMD_SPECIFY = 0x03, CMD_SENSE_DRIVE = 0x04, CMD_WRITE = 0x05, CMD_READ = 0x06,
	CMD_RECALIBRATE = 0x07, CMD_SENSE_INT = 0x08, CMD_WRITE_DELETED = 0x09, CMD_READ_ID = 0x0a, CMD_READ_DELETED = 0x0c,
	CMD_FORMAT = 0x0d, CMD_SEEK = 0x0f, CMD_SCAN_EQUAL = 0x11, CMD_SCAN_LOW = 0x19, CMD_SCAN_HIGH = 0x1d
};

/* the execution phase: waiting for a sector's data, its bytes, its CRC after the last byte, a result held until a
 * time, a FORMAT's index and its IDs */
enum { X_SECTOR, X_BYTES, X_TAIL, X_END, X_INDEX, X_IDS };

enum { ST0_ABNORMAL = 0x40, ST0_INVALID = 0x80, ST0_READY_CHANGE = 0xc0, ST0_SEEK_END = 0x20, ST0_EQUIPMENT = 0x10, ST0_NOT_READY = 0x08 };
enum { ST1_END = 0x80, ST1_DATA = 0x20, ST1_NO_DATA = 0x04, ST1_NOT_WRITABLE = 0x02, ST1_MISSING = 0x01 };
enum { ST2_CONTROL_MARK = 0x40, ST2_WRONG_CYLINDER = 0x10, ST2_SCAN_HIT = 0x08, ST2_SCAN_MISS = 0x04, ST2_BAD_CYLINDER = 0x02 };
enum { ST3_WRITE_PROTECT = 0x40, ST3_READY = 0x20, ST3_TRACK0 = 0x10, ST3_TWO_SIDE = 0x08 };

#define MSR_RQM 0x80
#define MSR_DIO 0x40
#define MSR_EXM 0x20
#define MSR_CB 0x10
#define SIZE_CODE 2
#define TRACKS 84
#define SCAN_MISS 1
#define SCAN_UNEQUAL 2
#define ID_TO_DATA 48u
#define FIRST_ID 146u

static const uint32_t RATES[4] = { 250000, 500000, 300000, 600000 };

static uint64_t revolution(const upd765_t *f) { return f->clock / 5u; }
static uint64_t poll_first(const upd765_t *f) { return f->clock / 10000u; }
static uint64_t poll_period(const upd765_t *f) { return f->clock / 1000u; }
static uint64_t byte_time(const upd765_t *f, const upd765_drive_t *d) { return (uint64_t)f->clock * 8u / (d->sectors == 18 ? 500000u : 250000u); }

static uint64_t sector_period(const upd765_t *f, const upd765_drive_t *d)
{
	return (revolution(f) - FIRST_ID * byte_time(f, d)) / d->sectors;
}

static uint64_t step_time(const upd765_t *f)
{
	const unsigned srt = 16u - (f->specify[0] >> 4);
	return (uint64_t)f->clock * srt * (500000u / (f->rate ? f->rate : 500000u)) / 1000u;
}

static unsigned command_length(uint8_t command)
{
	switch (command & 0x1f)
	{
	case CMD_SENSE_INT: return 1;
	case CMD_RECALIBRATE:
	case CMD_SENSE_DRIVE:
	case CMD_READ_ID: return 2;
	case CMD_SPECIFY:
	case CMD_SEEK: return 3;
	case CMD_FORMAT: return 6;
	case CMD_READ_TRACK:
	case CMD_WRITE:
	case CMD_READ:
	case CMD_WRITE_DELETED:
	case CMD_READ_DELETED:
	case CMD_SCAN_EQUAL:
	case CMD_SCAN_LOW:
	case CMD_SCAN_HIGH: return 9;
	default: return 0;
	}
}

static uint8_t op(const upd765_t *f) { return f->command[0] & 0x1f; }
static unsigned unit(const upd765_t *f) { return f->command[1] & 3; }
static uint8_t head_unit(const upd765_t *f) { return f->command[1] & 7; }
static upd765_drive_t *selected(upd765_t *f) { return &f->drive[unit(f)]; }
static bool connected(const upd765_t *f, unsigned n) { return n < f->config.drives; }
static bool non_dma(const upd765_t *f) { return f->specify[1] & 1; }

static bool reads_data(uint8_t o)
{
	return o == CMD_READ || o == CMD_READ_DELETED || o == CMD_READ_TRACK;
}

static bool scans(uint8_t o)
{
	return o == CMD_SCAN_EQUAL || o == CMD_SCAN_LOW || o == CMD_SCAN_HIGH;
}

static bool writes(uint8_t o)
{
	return o == CMD_WRITE || o == CMD_WRITE_DELETED || o == CMD_FORMAT;
}

static bool drive_ready(const upd765_t *f, unsigned n)
{
	if (f->config.ready_tied)
		return true;
	const upd765_drive_t *d = &f->drive[n];
	return connected(f, n) && d->present && d->motor;
}

/* ---------------------------------------------------------------- the lines */

static void lines(upd765_t *f)
{
	const bool request = f->drq && f->phase == PHASE_EXECUTION;
	const bool line = f->irq || (request && non_dma(f));
	if (line != f->line)
	{
		f->line = line;
		if (f->link.intrq)
			f->link.intrq(f->link.user, line);
	}
	const bool drq = request && !non_dma(f);
	if (drq != f->drq_line)
	{
		f->drq_line = drq;
		if (f->link.drq)
			f->link.drq(f->link.user, drq);
	}
}

static void set_motor(upd765_t *f, unsigned n, bool on)
{
	upd765_drive_t *d = &f->drive[n];
	if (d->motor == on)
		return;
	d->motor = on;
	if (f->link.motor)
		f->link.motor(f->link.user, n, on);
}

/* ---------------------------------------------------------------- reset and the ready poll */

static void soft_reset(upd765_t *f, uint64_t now)
{
	f->phase = PHASE_COMMAND;
	f->command_pos = 0;
	f->result_pos = f->result_count = 0;
	f->busy = 0;
	f->irq = false;
	f->drq = false;
	f->tc = false;
	f->xfer_at = UINT64_MAX;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
	{
		upd765_drive_t *d = &f->drive[n];
		d->move = STILL;
		d->pending = false;
		d->ready_change = false;
		d->ready = false;
	}
	f->poll_at = now + poll_first(f);
}

void upd765_init(upd765_t *f, uint32_t clock, const upd765_config_t *config, const upd765_link_t *link)
{
	memset(f, 0, sizeof(*f));
	f->clock = clock;
	f->config = config ? *config : (upd765_config_t){ 1, false, false, 77 };
	if (f->config.drives < 1 || f->config.drives > UPD765_DRIVES)
		f->config.drives = 1;
	if (!f->config.recalibrate_steps)
		f->config.recalibrate_steps = 77;
	if (link)
		f->link = *link;
	f->rate = 500000;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		f->drive[n].changed = true;
	soft_reset(f, 0);
}

void upd765_reset(upd765_t *f, uint64_t now)
{
	memset(f->specify, 0, sizeof(f->specify));
	f->format = 0;
	f->rate = 500000;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		set_motor(f, n, false);
	soft_reset(f, now);
	lines(f);
}

void upd765_set_rate(upd765_t *f, uint32_t rate)
{
	f->rate = rate;
}

/* each drive's READY, polled while the controller waits for a command: a change is a status of its own; the first
 * after a reset raises INT, the rest wait for SENSE INTERRUPT STATUS without it */
static void poll(upd765_t *f)
{
	bool raise = false;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
	{
		upd765_drive_t *d = &f->drive[n];
		const bool ready = drive_ready(f, n);
		if (ready == d->ready)
			continue;
		d->ready = ready;
		if (d->move != STILL || d->pending)
			continue;
		d->st0 = (uint8_t)(ST0_READY_CHANGE | (ready ? 0 : ST0_NOT_READY) | n);
		d->pending = true;
		d->ready_change = true;
		raise = true;
	}
	if (raise)
		f->irq = true;
}

/* ---------------------------------------------------------------- recalibrate and seek */

static void step(upd765_t *f, unsigned n, bool out)
{
	upd765_drive_t *d = &f->drive[n];
	if (!connected(f, n))
		return;
	if (f->link.step)
		f->link.step(f->link.user, n);
	if (out && d->cylinder > 0)
		d->cylinder--;
	else if (!out && d->cylinder < TRACKS - 1)
		d->cylinder++;
	if (d->present)
		d->changed = false;
}

static void move_end(upd765_t *f, unsigned n, uint8_t st0)
{
	upd765_drive_t *d = &f->drive[n];
	d->move = STILL;
	d->settling = false;
	d->st0 = st0;
	d->pending = true;
	d->ready_change = false;
	f->irq = true;
}

/* a seek's end takes a while after the head is in place, even with no step: true while it waits */
static bool settle(const upd765_t *f, upd765_drive_t *d, unsigned us)
{
	if (d->settling)
		return false;
	d->settling = true;
	d->at += ((uint64_t)us * f->clock + 999999u) / 1000000u;
	return true;
}

static void drive_advance(upd765_t *f, unsigned n, uint64_t now)
{
	upd765_drive_t *d = &f->drive[n];
	while (d->move != STILL && d->at <= now)
	{
		const uint8_t hu = (uint8_t)(d->st0 & 7);
		if (d->move == RECALIBRATE)
		{
			if (connected(f, n) && d->cylinder == 0)
			{
				if (settle(f, d, RECALIBRATE_SETTLE_US))
					continue;
				d->pcn = 0;
				move_end(f, n, (uint8_t)(ST0_SEEK_END | hu));
				break;
			}
			if (!d->steps)
			{
				d->pcn = 0;
				move_end(f, n, (uint8_t)(ST0_ABNORMAL | ST0_SEEK_END | ST0_EQUIPMENT | hu));
				break;
			}
			d->steps--;
			step(f, n, true);
		}
		else
		{
			if (d->pcn == d->target)
			{
				if (settle(f, d, SEEK_SETTLE_US))
					continue;
				move_end(f, n, (uint8_t)(ST0_SEEK_END | hu));
				break;
			}
			const bool out = d->pcn > d->target;
			d->pcn = (uint8_t)(out ? d->pcn - 1 : d->pcn + 1);
			step(f, n, out);
		}
		d->at += step_time(f);
	}
}

static void move(upd765_t *f, int kind, uint64_t now)
{
	const unsigned n = unit(f);
	upd765_drive_t *d = &f->drive[n];
	d->move = (uint8_t)kind;
	d->st0 = head_unit(f) & 3;
	d->target = f->command[2];
	d->steps = f->config.recalibrate_steps;
	d->settling = false;
	d->pending = false;
	d->at = now;
	f->busy |= (uint8_t)(1u << n);
	drive_advance(f, n, now);
}

/* ---------------------------------------------------------------- results */

static void result(upd765_t *f, const uint8_t *bytes, unsigned count, bool interrupt)
{
	memcpy(f->result, bytes, count);
	f->result_count = (uint8_t)count;
	f->result_pos = 0;
	f->phase = PHASE_RESULT;
	f->drq = false;
	f->xfer_at = UINT64_MAX;
	if (interrupt)
		f->irq = true;
}

static void transfer_result(upd765_t *f, uint8_t st0, uint8_t c, uint8_t h, uint8_t r, uint8_t n)
{
	const uint8_t bytes[7] = { (uint8_t)(st0 | head_unit(f)), f->st1, f->st2, c, h, r, n };
	result(f, bytes, 7, true);
}

/* an error found at `at`: its result then */
static void fail_at(upd765_t *f, uint64_t at, uint8_t st1, uint8_t st2)
{
	f->st1 |= st1;
	f->st2 |= st2;
	f->xstate = X_END;
	f->xfer_at = at;
	f->drq = false;
}

/* the second index hole after now, by which a search gives up */
static uint64_t two_revolutions(const upd765_t *f, uint64_t now)
{
	const uint64_t rev = revolution(f);
	return (now / rev + 2) * rev;
}

/* the end of a transfer, after TC or at EOT: the ID of the sector after the last one done, as the data sheet's table
 * has it */
static void transfer_done(upd765_t *f, bool by_tc)
{
	const uint8_t eot = f->command[6];
	const bool mt = f->command[0] & 0x80;
	if (!f->done)
	{
		transfer_result(f, 0, f->xc, f->xh, f->xr, f->command[5]);
		return;
	}
	const uint8_t last = f->lr;
	uint8_t c = f->xc, h = f->lh, r;
	if (last != eot)
		r = (uint8_t)(last + 1);
	else
	{
		r = 1;
		if (mt && !(f->lhead & 1))
			h ^= 1;
		else
		{
			c++;
			if (mt)
				h ^= 1;
		}
	}
	if (!by_tc)
		f->st1 |= ST1_END;
	transfer_result(f, f->st1 || (f->st2 & ~(ST2_CONTROL_MARK | ST2_SCAN_HIT)) ? ST0_ABNORMAL : 0, c, h, r, f->command[5]);
}

/* ---------------------------------------------------------------- the medium */

static bool rate_fits(const upd765_t *f, const upd765_drive_t *d)
{
	return f->rate == (d->sectors == 18 ? 500000u : 250000u);
}

/* the drive turns a disk whose address marks the controller can read on this track */
static bool readable(const upd765_t *f)
{
	const upd765_drive_t *d = &f->drive[unit(f)];
	return connected(f, unit(f)) && d->present && rate_fits(f, d) && (f->command[0] & 0x40) && d->cylinder < d->cylinders;
}

static uint64_t block_of(const upd765_t *f, uint8_t r)
{
	const upd765_drive_t *d = &f->drive[unit(f)];
	return ((uint64_t)d->cylinder * 2 + f->head) * d->sectors + r - 1u;
}

/* when the data of sector r next passes under the head, from now */
static uint64_t sector_data(const upd765_t *f, uint8_t r, uint64_t now)
{
	const upd765_drive_t *d = &f->drive[unit(f)];
	const uint64_t rev = revolution(f), bt = byte_time(f, d);
	const uint64_t per = sector_period(f, d);
	const uint64_t offset = FIRST_ID * bt + (uint64_t)(r - 1) * per + ID_TO_DATA * bt;
	const uint64_t base = now / rev * rev;
	return base + offset >= now ? base + offset : base + rev + offset;
}

/* the ID of sector r: the track holds it, and the command's cylinder, head, record and size match it */
static bool find(upd765_t *f, uint8_t c, uint8_t h, uint8_t r, uint64_t now)
{
	const upd765_drive_t *d = selected(f);
	if (c != d->cylinder)
	{
		fail_at(f, two_revolutions(f, now), ST1_NO_DATA, c == 0xff ? ST2_BAD_CYLINDER : ST2_WRONG_CYLINDER);
		return false;
	}
	if (h != f->head || r < 1 || r > d->sectors || f->command[5] != SIZE_CODE)
	{
		fail_at(f, two_revolutions(f, now), ST1_NO_DATA, 0);
		return false;
	}
	return true;
}

/* ---------------------------------------------------------------- the execution phase */

static void seek_sector(upd765_t *f, uint64_t now)
{
	if (op(f) == CMD_READ_TRACK)
	{
		if (f->xr > selected(f)->sectors)
		{
			fail_at(f, two_revolutions(f, now), ST1_NO_DATA, 0);
			return;
		}
	}
	else if (!find(f, f->xc, f->xh, f->xr, now))
		return;
	f->xstate = X_SECTOR;
	f->pos = 0;
	f->xfer_at = sector_data(f, f->xr, now);
}

/* the data of the sector under the head begins */
static void sector_begins(upd765_t *f, uint64_t now)
{
	const uint8_t o = op(f);
	f->scan = 0;
	if (o == CMD_READ_DELETED)
		f->st2 |= ST2_CONTROL_MARK;
	if (o == CMD_READ_DELETED && (f->command[0] & 0x20))
	{
		f->data_at = f->xfer_at;
		f->xstate = X_TAIL;
		f->xfer_at = f->data_at + (UPD765_SECTOR + 2) * byte_time(f, selected(f));
		f->pos = UPD765_SECTOR;
		return;
	}
	if (reads_data(o) || scans(o))
	{
		const upd765_drive_t *d = selected(f);
		if (!d->media.read || !d->media.read(d->media.user, block_of(f, f->xr), 1, f->buffer))
		{
			fail_at(f, now, ST1_DATA, 0x20);
			return;
		}
	}
	f->data_at = f->xfer_at;
	f->xstate = X_BYTES;
	f->pos = 0;
	f->drq = true;
}

static void sector_written(upd765_t *f)
{
	const upd765_drive_t *d = selected(f);
	if (!d->present || !d->media.write || !d->media.write(d->media.user, block_of(f, f->xr), 1, f->buffer))
		f->st1 |= ST1_DATA;
}

/* a sector's last byte gone by: the next, the end at EOT, or the end TC asked for */
static void sector_ends(upd765_t *f, uint64_t now)
{
	const uint8_t o = op(f);
	if (o == CMD_WRITE || o == CMD_WRITE_DELETED)
		sector_written(f);
	f->done++;
	f->lr = f->xr;
	f->lh = f->xh;
	f->lhead = f->head;
	if (scans(o))
	{
		const uint8_t stp = f->command[8] ? f->command[8] : 1;
		if (!(f->scan & SCAN_MISS))
		{
			if (!(f->scan & SCAN_UNEQUAL))
				f->st2 |= ST2_SCAN_HIT;
			transfer_result(f, 0, f->xc, f->xh, f->xr, f->command[5]);
			return;
		}
		if (f->tc || f->xr + stp > f->command[6])
		{
			f->st2 |= ST2_SCAN_MISS;
			transfer_result(f, 0, f->xc, f->xh, f->xr, f->command[5]);
			return;
		}
		f->xr = (uint8_t)(f->xr + stp);
		seek_sector(f, now);
		return;
	}
	if (f->st1 & ST1_DATA)
	{
		transfer_result(f, ST0_ABNORMAL, f->xc, f->xh, f->xr, f->command[5]);
		return;
	}
	if (f->tc || (f->st2 & ST2_CONTROL_MARK))
	{
		f->pos = UPD765_SECTOR;
		f->xstate = X_TAIL;
		transfer_done(f, true);
		return;
	}
	if (f->xr == f->command[6])
	{
		if ((f->command[0] & 0x80) && !(f->head & 1) && o != CMD_READ_TRACK)
		{
			f->head = 1;
			f->xh ^= 1;
			f->xr = 1;
			seek_sector(f, now);
			return;
		}
		transfer_done(f, false);
		return;
	}
	f->xr++;
	seek_sector(f, now);
}

static void start_transfer(upd765_t *f, uint64_t now)
{
	const uint8_t o = op(f);
	upd765_drive_t *d = selected(f);
	f->phase = PHASE_EXECUTION;
	f->st1 = f->st2 = 0;
	f->tc = false;
	f->done = 0;
	f->scan = 0;
	f->pos = 0;
	f->head = (uint8_t)((f->command[1] >> 2) & 1);
	f->xc = f->command[2];
	f->xh = f->command[3];
	f->xr = f->command[4];
	f->drq = false;
	if (!drive_ready(f, unit(f)))
	{
		const uint8_t bytes[7] = { (uint8_t)(ST0_ABNORMAL | ST0_NOT_READY | head_unit(f)), 0, 0, f->xc, f->xh, f->xr, f->command[5] };
		result(f, bytes, 7, true);
		return;
	}
	if (writes(o) && connected(f, unit(f)) && d->present && !media_writable(&d->media))
	{
		f->st1 = ST1_NOT_WRITABLE;
		transfer_result(f, ST0_ABNORMAL, f->xc, f->xh, f->xr, f->command[5]);
		return;
	}
	if (!readable(f))
	{
		fail_at(f, two_revolutions(f, now), ST1_MISSING, 0);
		return;
	}
	switch (o)
	{
	case CMD_READ_ID:
	{
		const uint64_t rev = revolution(f), bt = byte_time(f, d);
		const uint64_t per = sector_period(f, d);
		const uint64_t into = now % rev;
		uint64_t k = into <= FIRST_ID * bt ? 0 : (into - FIRST_ID * bt + per - 1) / per;
		uint64_t at = now - into + FIRST_ID * bt + k * per;
		if (k >= d->sectors)
		{
			k = 0;
			at = now - into + rev + FIRST_ID * bt;
		}
		f->result[0] = head_unit(f);
		f->result[1] = f->result[2] = 0;
		f->result[3] = d->cylinder;
		f->result[4] = f->head;
		f->result[5] = (uint8_t)(k + 1);
		f->result[6] = SIZE_CODE;
		f->xstate = X_END;
		f->xfer_at = at + 10 * bt;
		f->held = true;
		break;
	}
	case CMD_FORMAT:
		if (f->command[2] != SIZE_CODE || f->command[3] != d->sectors)
		{
			fail_at(f, two_revolutions(f, now), ST1_NO_DATA, 0);
			break;
		}
		f->xstate = X_INDEX;
		f->xfer_at = (now / revolution(f) + 1) * revolution(f);
		f->xr = 0;
		break;
	case CMD_READ_TRACK:
		f->xr = 1;
		f->xstate = X_SECTOR;
		f->xfer_at = sector_data(f, 1, (now / revolution(f) + 1) * revolution(f));
		if (f->command[4] != 1 || f->command[2] != d->cylinder || f->command[3] != f->head)
			f->st1 |= ST1_NO_DATA;
		break;
	default:
		seek_sector(f, now);
		break;
	}
}

/* the execution phase's own events up to now */
static void execution_advance(upd765_t *f, uint64_t now)
{
	while (f->phase == PHASE_EXECUTION && f->xfer_at <= now)
	{
		const uint64_t at = f->xfer_at;
		switch (f->xstate)
		{
		case X_SECTOR:
			if (f->tc)
			{
				transfer_done(f, true);
				break;
			}
			sector_begins(f, at);
			break;
		case X_BYTES:
			return;
		case X_TAIL:
			sector_ends(f, at);
			break;
		case X_END:
			if (f->held)
			{
				f->held = false;
				result(f, f->result, 7, true);
			}
			else
				transfer_result(f, ST0_ABNORMAL, f->xc, f->xh, f->xr, f->command[5]);
			break;
		case X_INDEX:
			f->xstate = X_IDS;
			f->pos = 0;
			f->drq = true;
			f->xfer_at = UINT64_MAX;
			break;
		case X_IDS:
		{
			const uint8_t bytes[7] = { head_unit(f), 0, 0, f->buffer[0], f->buffer[1], f->buffer[2], f->buffer[3] };
			result(f, bytes, 7, true);
			break;
		}
		default:
			f->xfer_at = UINT64_MAX;
			break;
		}
	}
}

/* the transfer's byte at pos moved; the next is asked for when it reaches the head */
static void byte_moved(upd765_t *f, uint64_t now)
{
	const upd765_drive_t *d = selected(f);
	const uint64_t bt = byte_time(f, d);
	f->pos++;
	if (f->pos >= UPD765_SECTOR)
	{
		f->drq = false;
		f->xstate = X_TAIL;
		f->xfer_at = f->data_at + (UPD765_SECTOR + 2) * bt;
		if (f->xfer_at < now)
			f->xfer_at = now;
		return;
	}
	const uint64_t next = f->data_at + f->pos * bt;
	f->drq = next <= now;
	f->xfer_at = next <= now ? UINT64_MAX : next;
}

static void format_id(upd765_t *f, uint64_t now)
{
	upd765_drive_t *d = selected(f);
	const uint8_t r = f->buffer[2];
	if (r >= 1 && r <= d->sectors && f->buffer[3] == SIZE_CODE && d->cylinder < d->cylinders)
	{
		uint8_t data[UPD765_SECTOR];
		memset(data, f->command[5], sizeof(data));
		if (!d->media.write || !d->media.write(d->media.user, block_of(f, r), 1, data))
			f->st1 |= ST1_DATA;
	}
	f->pos = 0;
	f->drq = false;
	const uint64_t per = sector_period(f, d);
	if (++f->xr >= f->command[3] || f->tc)
	{
		f->xfer_at = (now / revolution(f) + 1) * revolution(f);
		return;
	}
	f->xfer_at = now + per;
	f->xstate = X_INDEX;
}

static uint8_t data_read(upd765_t *f, uint64_t now)
{
	if (f->phase != PHASE_EXECUTION || !f->drq || f->xstate != X_BYTES || !reads_data(op(f)))
		return 0xff;
	const uint8_t data = f->buffer[f->pos];
	byte_moved(f, now);
	return data;
}

static void scan_byte(upd765_t *f, uint8_t host)
{
	const uint8_t disk = f->buffer[f->pos];
	if (host == 0xff || disk == host)
		return;
	f->scan |= SCAN_UNEQUAL;
	if (op(f) == CMD_SCAN_EQUAL || (op(f) == CMD_SCAN_LOW ? disk > host : disk < host))
		f->scan |= SCAN_MISS;
}

static void data_write(upd765_t *f, uint8_t data, uint64_t now)
{
	if (f->phase != PHASE_EXECUTION || !f->drq)
		return;
	if (f->xstate == X_IDS)
	{
		f->buffer[f->pos++] = data;
		if (f->pos == 4)
			format_id(f, now);
		return;
	}
	if (f->xstate != X_BYTES)
		return;
	if (scans(op(f)))
	{
		scan_byte(f, data);
		byte_moved(f, now);
		return;
	}
	if (op(f) != CMD_WRITE && op(f) != CMD_WRITE_DELETED)
		return;
	f->buffer[f->pos] = data;
	byte_moved(f, now);
}

/* ---------------------------------------------------------------- time */

void upd765_advance(upd765_t *f, uint64_t now)
{
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		drive_advance(f, n, now);
	if (f->phase == PHASE_EXECUTION)
	{
		if (f->xstate == X_BYTES && !f->drq && f->xfer_at <= now)
		{
			f->drq = true;
			f->xfer_at = UINT64_MAX;
		}
		execution_advance(f, now);
		if (f->phase == PHASE_EXECUTION && f->xstate == X_BYTES && !f->drq && f->xfer_at <= now)
		{
			f->drq = true;
			f->xfer_at = UINT64_MAX;
		}
	}
	if (f->poll_at <= now && f->phase == PHASE_COMMAND && !f->command_pos)
	{
		poll(f);
		const uint64_t period = poll_period(f);
		f->poll_at += (now - f->poll_at) / period * period + period;
	}
	lines(f);
}

uint64_t upd765_next_event(const upd765_t *f)
{
	uint64_t next = f->phase == PHASE_EXECUTION ? f->xfer_at : UINT64_MAX;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
	{
		const upd765_drive_t *d = &f->drive[n];
		if (d->move != STILL && d->at < next)
			next = d->at;
	}
	if (f->phase == PHASE_COMMAND && !f->command_pos && f->poll_at < next)
		for (unsigned n = 0; n < UPD765_DRIVES; n++)
			if (f->drive[n].ready != drive_ready(f, n))
				return f->poll_at;
	return next;
}

/* ---------------------------------------------------------------- commands */

static void sense_interrupt(upd765_t *f)
{
	unsigned n = UPD765_DRIVES;
	for (unsigned k = 0; k < UPD765_DRIVES && n == UPD765_DRIVES; k++)
		if (f->drive[k].pending && !f->drive[k].ready_change)
			n = k;
	for (unsigned k = 0; k < UPD765_DRIVES && n == UPD765_DRIVES; k++)
		if (f->drive[k].pending)
			n = k;
	if (n == UPD765_DRIVES)
	{
		const uint8_t invalid = ST0_INVALID;
		result(f, &invalid, 1, false);
		return;
	}
	upd765_drive_t *d = &f->drive[n];
	d->pending = false;
	d->ready_change = false;
	const uint8_t bytes[2] = { d->st0, d->pcn };
	result(f, bytes, 2, false);
}

static void execute(upd765_t *f, uint64_t now)
{
	f->command_pos = 0;
	switch (op(f))
	{
	case CMD_SPECIFY:
		f->specify[0] = f->command[1];
		f->specify[1] = f->command[2];
		break;
	case CMD_RECALIBRATE:
		move(f, RECALIBRATE, now);
		break;
	case CMD_SEEK:
		move(f, SEEK, now);
		break;
	case CMD_SENSE_INT:
		f->irq = false;
		sense_interrupt(f);
		break;
	case CMD_SENSE_DRIVE:
	{
		const upd765_drive_t *d = selected(f);
		uint8_t st3 = head_unit(f);
		if (drive_ready(f, unit(f)))
			st3 |= ST3_READY;
		if (connected(f, unit(f)))
		{
			st3 |= ST3_TWO_SIDE;
			if (d->cylinder == 0)
				st3 |= ST3_TRACK0;
			if (!d->present || !media_writable(&d->media))
				st3 |= ST3_WRITE_PROTECT;
		}
		result(f, &st3, 1, false);
		break;
	}
	default:
		start_transfer(f, now);
		break;
	}
}

static void invalid(upd765_t *f)
{
	const uint8_t st0 = ST0_INVALID;
	f->command_pos = 0;
	result(f, &st0, 1, false);
}

static void data_register_write(upd765_t *f, uint8_t data, uint64_t now)
{
	if (f->phase == PHASE_EXECUTION)
	{
		if (non_dma(f))
			data_write(f, data, now);
		return;
	}
	if (f->phase != PHASE_COMMAND)
		return;
	f->command[f->command_pos++] = data;
	const unsigned length = command_length(f->command[0]);
	if (!length)
		invalid(f);
	else if (f->command_pos == length)
		execute(f, now);
}

static uint8_t data_register_read(upd765_t *f, uint64_t now)
{
	if (f->phase == PHASE_EXECUTION)
		return non_dma(f) ? data_read(f, now) : 0xff;
	if (f->phase != PHASE_RESULT)
		return 0xff;
	const uint8_t r = f->result[f->result_pos++];
	if (f->result_pos == 1)
	{
		f->irq = false;
		if (op(f) == CMD_SENSE_INT)
			f->busy &= (uint8_t)~(1u << (r & 3));
	}
	if (f->result_pos == f->result_count)
	{
		f->phase = PHASE_COMMAND;
		f->result_pos = f->result_count = 0;
		if (op(f) == CMD_SENSE_INT)
			for (unsigned n = 0; n < UPD765_DRIVES; n++)
				if (f->drive[n].pending && !f->drive[n].ready_change)
					f->irq = true;
	}
	return r;
}

static uint8_t msr(const upd765_t *f)
{
	uint8_t m = f->busy;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		if (f->drive[n].move != STILL)
			m |= (uint8_t)(1u << n);
	switch (f->phase)
	{
	case PHASE_COMMAND:
		m |= (uint8_t)(MSR_RQM | (f->command_pos ? MSR_CB : 0));
		break;
	case PHASE_RESULT:
		m |= MSR_RQM | MSR_DIO | MSR_CB;
		break;
	default:
		m |= MSR_CB;
		if (non_dma(f))
		{
			m |= MSR_EXM;
			if (f->drq)
				m |= (uint8_t)(MSR_RQM | (reads_data(op(f)) ? MSR_DIO : 0));
		}
		break;
	}
	return m;
}

/* the auxiliary commands, at A0 = 0 between commands: SOFTWARE RESET without a result, the others with one byte, 80 */
static void auxiliary(upd765_t *f, uint8_t data, uint64_t now)
{
	if (data == 0x36)
	{
		soft_reset(f, now);
		return;
	}
	switch (data & 0x0f)
	{
	case 0x0b:
		f->rate = RATES[data >> 6];
		break;
	case 0x0e:
		for (unsigned n = 0; n < UPD765_DRIVES; n++)
			set_motor(f, n, (data >> (4 + n)) & 1);
		break;
	case 0x0f:
		f->format = data;
		break;
	default:
		break;
	}
	f->command[0] = data;
	invalid(f);
}

uint8_t upd765_read(upd765_t *f, unsigned offset, uint64_t now)
{
	upd765_advance(f, now);
	const uint8_t data = offset & 1 ? data_register_read(f, now) : msr(f);
	lines(f);
	return data;
}

void upd765_write(upd765_t *f, unsigned offset, uint8_t data, uint64_t now)
{
	upd765_advance(f, now);
	if (offset & 1)
		data_register_write(f, data, now);
	else if (f->config.auxiliary && f->phase == PHASE_COMMAND && !f->command_pos)
		auxiliary(f, data, now);
	lines(f);
}

uint8_t upd765_dma_read(upd765_t *f, uint64_t now)
{
	upd765_advance(f, now);
	const uint8_t data = data_read(f, now);
	lines(f);
	return data;
}

void upd765_dma_write(upd765_t *f, uint8_t data, uint64_t now)
{
	upd765_advance(f, now);
	data_write(f, data, now);
	lines(f);
}

void upd765_tc(upd765_t *f, uint64_t now)
{
	upd765_advance(f, now);
	if (f->phase == PHASE_EXECUTION)
	{
		f->tc = true;
		if (f->xstate == X_BYTES)
		{
			const upd765_drive_t *d = selected(f);
			if (op(f) == CMD_WRITE || op(f) == CMD_WRITE_DELETED)
				memset(f->buffer + f->pos, 0, UPD765_SECTOR - f->pos);
			f->drq = false;
			f->xstate = X_TAIL;
			f->xfer_at = f->data_at + (UPD765_SECTOR + 2) * byte_time(f, d);
			if (f->xfer_at < now)
				f->xfer_at = now;
		}
		else if (f->xstate == X_SECTOR && f->done)
			transfer_done(f, true);
		else if (f->xstate == X_IDS || f->xstate == X_INDEX)
		{
			f->drq = false;
			f->xstate = X_IDS;
			f->xfer_at = (now / revolution(f) + 1) * revolution(f);
		}
		execution_advance(f, now);
	}
	lines(f);
}

const char *upd765_insert(upd765_t *f, unsigned drive, const media_t *media, uint64_t now)
{
	floppy_geometry_t g;
	if (media && !floppy_geometry(media, &g))
		return "a floppy image is 1.44 MB or 720 KB of 512-byte sectors, 80 cylinders (1 474 560 or 737 280 bytes) or 81";
	upd765_advance(f, now);
	upd765_drive_t *d = &f->drive[drive & 3];
	if (media)
	{
		d->media = *media;
		if (!media_writable(&d->media))
		{
			d->media.read_only = true;
			d->media.write = NULL;
		}
		d->present = true;
		d->cylinders = g.cylinders;
		d->sectors = g.sectors;
	}
	else
	{
		memset(&d->media, 0, sizeof(d->media));
		d->present = false;
		d->cylinders = d->sectors = 0;
	}
	d->changed = true;
	lines(f);
	return NULL;
}

static void change_put(state_writer_t *w, void *user)
{
	(void)w;
	(void)user;
}

static void change_get(state_reader_t *r, void *user)
{
	(void)r;
	upd765_t *f = user;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		f->drive[n].changed = true;
}

void upd765_state(upd765_t *f, state_registry_t *reg)
{
	state_var(reg, 1, f->phase);
	state_array(reg, 2, f->command);
	state_var(reg, 3, f->command_pos);
	state_array(reg, 4, f->result);
	state_var(reg, 5, f->result_pos);
	state_var(reg, 6, f->result_count);
	state_array(reg, 7, f->specify);
	state_var(reg, 8, f->rate);
	state_var(reg, 9, f->format);
	state_var(reg, 10, f->busy);
	state_bool(reg, 11, f->irq);
	state_bool(reg, 12, f->line);
	state_var(reg, 13, f->poll_at);
	state_var(reg, 14, f->xstate);
	state_var(reg, 15, f->xfer_at);
	state_var(reg, 16, f->data_at);
	state_var(reg, 17, f->xc);
	state_var(reg, 18, f->xh);
	state_var(reg, 19, f->xr);
	state_var(reg, 20, f->head);
	state_var(reg, 21, f->lr);
	state_var(reg, 22, f->lh);
	state_var(reg, 23, f->lhead);
	state_bool(reg, 24, f->held);
	state_var(reg, 25, f->pos);
	state_var(reg, 26, f->done);
	state_bool(reg, 27, f->tc);
	state_bool(reg, 28, f->drq);
	state_bool(reg, 29, f->drq_line);
	state_var(reg, 30, f->st1);
	state_var(reg, 31, f->st2);
	state_var(reg, 32, f->scan);
	state_array(reg, 33, f->buffer);
	state_bool_field(reg, 34, f->drive, UPD765_DRIVES, motor);
	state_field(reg, 35, f->drive, UPD765_DRIVES, cylinder);
	state_field(reg, 36, f->drive, UPD765_DRIVES, pcn);
	state_field(reg, 37, f->drive, UPD765_DRIVES, st0);
	state_bool_field(reg, 38, f->drive, UPD765_DRIVES, pending);
	state_bool_field(reg, 39, f->drive, UPD765_DRIVES, ready_change);
	state_bool_field(reg, 40, f->drive, UPD765_DRIVES, ready);
	state_field(reg, 41, f->drive, UPD765_DRIVES, move);
	state_field(reg, 42, f->drive, UPD765_DRIVES, target);
	state_field(reg, 43, f->drive, UPD765_DRIVES, steps);
	state_field(reg, 44, f->drive, UPD765_DRIVES, at);
	state_field(reg, 45, f->drive, UPD765_DRIVES, settling);
	state_custom(reg, 46, change_put, change_get, f);
}
