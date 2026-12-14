#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/upd765.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Upd765> && std::is_trivially_copyable_v<Upd765>, "the chip is plain data");
using namespace scemu::core;


enum { PHASE_COMMAND, PHASE_EXECUTION, PHASE_RESULT };
enum { STILL, RECALIBRATE, SEEK };

constexpr uint32_t RECALIBRATE_SETTLE_US = 20u;
constexpr uint32_t SEEK_SETTLE_US = 10u;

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

constexpr int MSR_RQM = 0x80;
constexpr int MSR_DIO = 0x40;
constexpr int MSR_EXM = 0x20;
constexpr int MSR_CB = 0x10;
constexpr int SIZE_CODE = 2;
constexpr int TRACKS = 84;
constexpr int SCAN_MISS = 1;
constexpr int SCAN_UNEQUAL = 2;
constexpr uint32_t ID_TO_DATA = 48u;
constexpr uint32_t FIRST_ID = 146u;

static const uint32_t RATES[4] = { 250000, 500000, 300000, 600000 };

static uint64_t revolution(const Upd765 *f) { return f->clock / 5u; }
static uint64_t poll_first(const Upd765 *f) { return f->clock / 10000u; }
static uint64_t poll_period(const Upd765 *f) { return f->clock / 1000u; }
static uint64_t byte_time(const Upd765 *f, const Upd765::Drive *d) { return (uint64_t)f->clock * 8u / (d->sectors == 18 ? 500000u : 250000u); }

static uint64_t sector_period(const Upd765 *f, const Upd765::Drive *d)
{
	return (revolution(f) - FIRST_ID * byte_time(f, d)) / d->sectors;
}

static uint64_t step_time(const Upd765 *f)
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

static uint8_t op(const Upd765 *f) { return f->command[0] & 0x1f; }
static unsigned unit(const Upd765 *f) { return f->command[1] & 3; }
static uint8_t head_unit(const Upd765 *f) { return f->command[1] & 7; }
static Upd765::Drive *selected(Upd765 *f) { return &f->drive[unit(f)]; }
static bool connected(const Upd765 *f, unsigned n) { return n < f->config.drives; }
static bool non_dma(const Upd765 *f) { return f->specify[1] & 1; }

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

static bool drive_ready(const Upd765 *f, unsigned n)
{
	if (f->config.ready_tied)
		return true;
	const Upd765::Drive *d = &f->drive[n];
	return connected(f, n) && d->present && d->motor;
}

/* ---------------------------------------------------------------- the lines */

static void lines(Upd765 *f)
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

static void set_motor(Upd765 *f, unsigned n, bool on)
{
	Upd765::Drive *d = &f->drive[n];
	if (d->motor == on)
		return;
	d->motor = on;
	if (f->link.motor)
		f->link.motor(f->link.user, n, on);
}

/* ---------------------------------------------------------------- reset and the ready poll */

static void soft_reset(Upd765 *f, uint64_t now)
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
		Upd765::Drive *d = &f->drive[n];
		d->move = STILL;
		d->pending = false;
		d->ready_change = false;
		d->ready = false;
	}
	f->poll_at = now + poll_first(f);
}

void Upd765::init(uint32_t clock_hz, const Upd765::Config *settings, const Upd765::Link *wiring)
{
	*this = Upd765{};
	clock = clock_hz;
	config = settings ? *settings : (Config){ 1, false, false, 77 };
	if (config.drives < 1 || config.drives > UPD765_DRIVES)
		config.drives = 1;
	if (!config.recalibrate_steps)
		config.recalibrate_steps = 77;
	if (wiring)
		link = *wiring;
	rate = 500000;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		drive[n].changed = true;
	soft_reset(this, 0);
}

void Upd765::reset(uint64_t now)
{
	std::ranges::fill(specify, 0);
	format = 0;
	rate = 500000;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		set_motor(this, n, false);
	soft_reset(this, now);
	lines(this);
}

void Upd765::set_rate(uint32_t hz)
{
	rate = hz;
}

/* each drive's READY, polled while the controller waits for a command: a change is a status of its own; the first
 * after a reset raises INT, the rest wait for SENSE INTERRUPT STATUS without it */
static void poll(Upd765 *f)
{
	bool raise = false;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
	{
		Upd765::Drive *d = &f->drive[n];
		const bool ready = drive_ready(f, n);
		if (ready == d->ready)
			continue;
		d->ready = ready;
		if (d->move != STILL || d->pending)
			continue;
		d->st0 = ST0_READY_CHANGE | (ready ? 0 : ST0_NOT_READY) | n;
		d->pending = true;
		d->ready_change = true;
		raise = true;
	}
	if (raise)
		f->irq = true;
}

/* ---------------------------------------------------------------- recalibrate and seek */

static void step(Upd765 *f, unsigned n, bool out)
{
	Upd765::Drive *d = &f->drive[n];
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

static void move_end(Upd765 *f, unsigned n, uint8_t st0)
{
	Upd765::Drive *d = &f->drive[n];
	d->move = STILL;
	d->settling = false;
	d->st0 = st0;
	d->pending = true;
	d->ready_change = false;
	f->irq = true;
}

/* a seek's end takes a while after the head is in place, even with no step: true while it waits */
static bool settle(const Upd765 *f, Upd765::Drive *d, unsigned us)
{
	if (d->settling)
		return false;
	d->settling = true;
	d->at += ((uint64_t)us * f->clock + 999999u) / 1000000u;
	return true;
}

static void drive_advance(Upd765 *f, unsigned n, uint64_t now)
{
	Upd765::Drive *d = &f->drive[n];
	while (d->move != STILL && d->at <= now)
	{
		const uint8_t hu = d->st0 & 7;
		if (d->move == RECALIBRATE)
		{
			if (connected(f, n) && d->cylinder == 0)
			{
				if (settle(f, d, RECALIBRATE_SETTLE_US))
					continue;
				d->pcn = 0;
				move_end(f, n, ST0_SEEK_END | hu);
				break;
			}
			if (!d->steps)
			{
				d->pcn = 0;
				move_end(f, n, ST0_ABNORMAL | ST0_SEEK_END | ST0_EQUIPMENT | hu);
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
				move_end(f, n, ST0_SEEK_END | hu);
				break;
			}
			const bool out = d->pcn > d->target;
			d->pcn = out ? d->pcn - 1 : d->pcn + 1;
			step(f, n, out);
		}
		d->at += step_time(f);
	}
}

static void move(Upd765 *f, int kind, uint64_t now)
{
	const unsigned n = unit(f);
	Upd765::Drive *d = &f->drive[n];
	d->move = kind;
	d->st0 = head_unit(f) & 3;
	d->target = f->command[2];
	d->steps = f->config.recalibrate_steps;
	d->settling = false;
	d->pending = false;
	d->at = now;
	f->busy |= 1u << n;
	drive_advance(f, n, now);
}

/* ---------------------------------------------------------------- results */

static void result(Upd765 *f, const uint8_t *bytes, unsigned count, bool interrupt)
{
	memcpy(f->result, bytes, count);
	f->result_count = count;
	f->result_pos = 0;
	f->phase = PHASE_RESULT;
	f->drq = false;
	f->xfer_at = UINT64_MAX;
	if (interrupt)
		f->irq = true;
}

static void transfer_result(Upd765 *f, uint8_t st0, uint8_t c, uint8_t h, uint8_t r, uint8_t n)
{
	const uint8_t bytes[7] = { (uint8_t)(st0 | head_unit(f)), f->st1, f->st2, c, h, r, n };
	result(f, bytes, 7, true);
}

/* an error found at `at`: its result then */
static void fail_at(Upd765 *f, uint64_t at, uint8_t st1, uint8_t st2)
{
	f->st1 |= st1;
	f->st2 |= st2;
	f->xstate = X_END;
	f->xfer_at = at;
	f->drq = false;
}

/* the second index hole after now, by which a search gives up */
static uint64_t two_revolutions(const Upd765 *f, uint64_t now)
{
	const uint64_t rev = revolution(f);
	return (now / rev + 2) * rev;
}

/* the end of a transfer, after TC or at EOT: the ID of the sector after the last one done, as the data sheet's table
 * has it */
static void transfer_done(Upd765 *f, bool by_tc)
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
		r = last + 1;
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

static bool rate_fits(const Upd765 *f, const Upd765::Drive *d)
{
	return f->rate == (d->sectors == 18 ? 500000u : 250000u);
}

/* the drive turns a disk whose address marks the controller can read on this track */
static bool readable(const Upd765 *f)
{
	const Upd765::Drive *d = &f->drive[unit(f)];
	return connected(f, unit(f)) && d->present && rate_fits(f, d) && (f->command[0] & 0x40) && d->cylinder < d->cylinders;
}

static uint64_t block_of(const Upd765 *f, uint8_t r)
{
	const Upd765::Drive *d = &f->drive[unit(f)];
	return ((uint64_t)d->cylinder * 2 + f->head) * d->sectors + r - 1u;
}

/* when the data of sector r next passes under the head, from now */
static uint64_t sector_data(const Upd765 *f, uint8_t r, uint64_t now)
{
	const Upd765::Drive *d = &f->drive[unit(f)];
	const uint64_t rev = revolution(f), bt = byte_time(f, d);
	const uint64_t per = sector_period(f, d);
	const uint64_t offset = FIRST_ID * bt + (uint64_t)(r - 1) * per + ID_TO_DATA * bt;
	const uint64_t base = now / rev * rev;
	return base + offset >= now ? base + offset : base + rev + offset;
}

/* the ID of sector r: the track holds it, and the command's cylinder, head, record and size match it */
static bool find(Upd765 *f, uint8_t c, uint8_t h, uint8_t r, uint64_t now)
{
	const Upd765::Drive *d = selected(f);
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

static void seek_sector(Upd765 *f, uint64_t now)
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
static void sector_begins(Upd765 *f, uint64_t now)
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
		const Upd765::Drive *d = selected(f);
		if (!d->media.read || !d->media.read(d->media.user, block_of(f, f->xr), 1, f->buffer.data()))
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

static void sector_written(Upd765 *f)
{
	const Upd765::Drive *d = selected(f);
	if (!d->present || !d->media.write || !d->media.write(d->media.user, block_of(f, f->xr), 1, f->buffer.data()))
		f->st1 |= ST1_DATA;
}

/* a sector's last byte gone by: the next, the end at EOT, or the end TC asked for */
static void sector_ends(Upd765 *f, uint64_t now)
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
		f->xr = f->xr + stp;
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

static void start_transfer(Upd765 *f, uint64_t now)
{
	const uint8_t o = op(f);
	Upd765::Drive *d = selected(f);
	f->phase = PHASE_EXECUTION;
	f->st1 = f->st2 = 0;
	f->tc = false;
	f->done = 0;
	f->scan = 0;
	f->pos = 0;
	f->head = (f->command[1] >> 2) & 1;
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
	if (writes(o) && connected(f, unit(f)) && d->present && !d->media.writable())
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
		f->result[5] = k + 1;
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
static void execution_advance(Upd765 *f, uint64_t now)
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
static void byte_moved(Upd765 *f, uint64_t now)
{
	const Upd765::Drive *d = selected(f);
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

static void format_id(Upd765 *f, uint64_t now)
{
	Upd765::Drive *d = selected(f);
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

static uint8_t data_read(Upd765 *f, uint64_t now)
{
	if (f->phase != PHASE_EXECUTION || !f->drq || f->xstate != X_BYTES || !reads_data(op(f)))
		return 0xff;
	const uint8_t data = f->buffer[f->pos];
	byte_moved(f, now);
	return data;
}

static void scan_byte(Upd765 *f, uint8_t host)
{
	const uint8_t disk = f->buffer[f->pos];
	if (host == 0xff || disk == host)
		return;
	f->scan |= SCAN_UNEQUAL;
	if (op(f) == CMD_SCAN_EQUAL || (op(f) == CMD_SCAN_LOW ? disk > host : disk < host))
		f->scan |= SCAN_MISS;
}

static void data_write(Upd765 *f, uint8_t data, uint64_t now)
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

void Upd765::advance(uint64_t now)
{
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		drive_advance(this, n, now);
	if (phase == PHASE_EXECUTION)
	{
		if (xstate == X_BYTES && !drq && xfer_at <= now)
		{
			drq = true;
			xfer_at = UINT64_MAX;
		}
		execution_advance(this, now);
		if (phase == PHASE_EXECUTION && xstate == X_BYTES && !drq && xfer_at <= now)
		{
			drq = true;
			xfer_at = UINT64_MAX;
		}
	}
	if (poll_at <= now && phase == PHASE_COMMAND && !command_pos)
	{
		poll(this);
		const uint64_t period = poll_period(this);
		poll_at += (now - poll_at) / period * period + period;
	}
	lines(this);
}

uint64_t Upd765::next_event() const
{
	uint64_t next = phase == PHASE_EXECUTION ? xfer_at : UINT64_MAX;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
	{
		const Upd765::Drive *d = &drive[n];
		if (d->move != STILL && d->at < next)
			next = d->at;
	}
	if (phase == PHASE_COMMAND && !command_pos && poll_at < next)
		for (unsigned n = 0; n < UPD765_DRIVES; n++)
			if (drive[n].ready != drive_ready(this, n))
				return poll_at;
	return next;
}

/* ---------------------------------------------------------------- commands */

static void sense_interrupt(Upd765 *f)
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
	Upd765::Drive *d = &f->drive[n];
	d->pending = false;
	d->ready_change = false;
	const uint8_t bytes[2] = { d->st0, d->pcn };
	result(f, bytes, 2, false);
}

static void execute(Upd765 *f, uint64_t now)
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
		const Upd765::Drive *d = selected(f);
		uint8_t st3 = head_unit(f);
		if (drive_ready(f, unit(f)))
			st3 |= ST3_READY;
		if (connected(f, unit(f)))
		{
			st3 |= ST3_TWO_SIDE;
			if (d->cylinder == 0)
				st3 |= ST3_TRACK0;
			if (!d->present || !d->media.writable())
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

static void invalid(Upd765 *f)
{
	const uint8_t st0 = ST0_INVALID;
	f->command_pos = 0;
	result(f, &st0, 1, false);
}

static void data_register_write(Upd765 *f, uint8_t data, uint64_t now)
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

static uint8_t data_register_read(Upd765 *f, uint64_t now)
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

static uint8_t msr(const Upd765 *f)
{
	uint8_t m = f->busy;
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		if (f->drive[n].move != STILL)
			m |= 1u << n;
	switch (f->phase)
	{
	case PHASE_COMMAND:
		m |= MSR_RQM | (f->command_pos ? MSR_CB : 0);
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
				m |= MSR_RQM | (reads_data(op(f)) ? MSR_DIO : 0);
		}
		break;
	}
	return m;
}

/* the auxiliary commands, at A0 = 0 between commands: SOFTWARE RESET without a result, the others with one byte, 80 */
static void auxiliary(Upd765 *f, uint8_t data, uint64_t now)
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

uint8_t Upd765::read(unsigned offset, uint64_t now)
{
	advance(now);
	const uint8_t data = offset & 1 ? data_register_read(this, now) : msr(this);
	lines(this);
	return data;
}

void Upd765::write(unsigned offset, uint8_t data, uint64_t now)
{
	advance(now);
	if (offset & 1)
		data_register_write(this, data, now);
	else if (config.auxiliary && phase == PHASE_COMMAND && !command_pos)
		auxiliary(this, data, now);
	lines(this);
}

uint8_t Upd765::dma_read(uint64_t now)
{
	advance(now);
	const uint8_t data = data_read(this, now);
	lines(this);
	return data;
}

void Upd765::dma_write(uint8_t data, uint64_t now)
{
	advance(now);
	data_write(this, data, now);
	lines(this);
}

void Upd765::terminal_count(uint64_t now)
{
	advance(now);
	if (phase == PHASE_EXECUTION)
	{
		tc = true;
		if (xstate == X_BYTES)
		{
			const Upd765::Drive *d = selected(this);
			if (op(this) == CMD_WRITE || op(this) == CMD_WRITE_DELETED)
				memset(buffer.data() + pos, 0, UPD765_SECTOR - pos);
			drq = false;
			xstate = X_TAIL;
			xfer_at = data_at + (UPD765_SECTOR + 2) * byte_time(this, d);
			if (xfer_at < now)
				xfer_at = now;
		}
		else if (xstate == X_SECTOR && done)
			transfer_done(this, true);
		else if (xstate == X_IDS || xstate == X_INDEX)
		{
			drq = false;
			xstate = X_IDS;
			xfer_at = (now / revolution(this) + 1) * revolution(this);
		}
		execution_advance(this, now);
	}
	lines(this);
}

const char *Upd765::insert(unsigned unit, const Media *media, uint64_t now)
{
	const std::optional<FloppyGeometry> g = media ? media->geometry() : std::nullopt;
	if (media && !g)
		return "a floppy image is 1.44 MB or 720 KB of 512-byte sectors, 80 cylinders (1 474 560 or 737 280 bytes) or 81";
	advance(now);
	Drive *d = &drive[unit & 3];
	if (media)
	{
		d->media = *media;
		if (!d->media.writable())
		{
			d->media.read_only = true;
			d->media.write = nullptr;
		}
		d->present = true;
		d->cylinders = g->cylinders;
		d->sectors = g->sectors;
	}
	else
	{
		memset(&d->media, 0, sizeof(d->media));
		d->present = false;
		d->cylinders = d->sectors = 0;
	}
	d->changed = true;
	lines(this);
	return nullptr;
}

static void change_put(StateWriter *w, void *user)
{
	(void)w;
	(void)user;
}

static void change_get(StateReader *r, void *user)
{
	(void)r;
	Upd765 *f = static_cast<Upd765 *>(user);
	for (unsigned n = 0; n < UPD765_DRIVES; n++)
		f->drive[n].changed = true;
}

void Upd765::state(StateRegistry *reg)
{
	reg->var(1, phase);
	reg->array(2, command);
	reg->var(3, command_pos);
	reg->array(4, result);
	reg->var(5, result_pos);
	reg->var(6, result_count);
	reg->array(7, specify);
	reg->var(8, rate);
	reg->var(9, format);
	reg->var(10, busy);
	reg->flag(11, irq);
	reg->flag(12, line);
	reg->var(13, poll_at);
	reg->var(14, xstate);
	reg->var(15, xfer_at);
	reg->var(16, data_at);
	reg->var(17, xc);
	reg->var(18, xh);
	reg->var(19, xr);
	reg->var(20, head);
	reg->var(21, lr);
	reg->var(22, lh);
	reg->var(23, lhead);
	reg->flag(24, held);
	reg->var(25, pos);
	reg->var(26, done);
	reg->flag(27, tc);
	reg->flag(28, drq);
	reg->flag(29, drq_line);
	reg->var(30, st1);
	reg->var(31, st2);
	reg->var(32, scan);
	reg->array(33, buffer);
	reg->flag_field(34, drive, UPD765_DRIVES, &drive[0].motor);
	reg->field(35, drive, UPD765_DRIVES, &drive[0].cylinder);
	reg->field(36, drive, UPD765_DRIVES, &drive[0].pcn);
	reg->field(37, drive, UPD765_DRIVES, &drive[0].st0);
	reg->flag_field(38, drive, UPD765_DRIVES, &drive[0].pending);
	reg->flag_field(39, drive, UPD765_DRIVES, &drive[0].ready_change);
	reg->flag_field(40, drive, UPD765_DRIVES, &drive[0].ready);
	reg->field(41, drive, UPD765_DRIVES, &drive[0].move);
	reg->field(42, drive, UPD765_DRIVES, &drive[0].target);
	reg->field(43, drive, UPD765_DRIVES, &drive[0].steps);
	reg->field(44, drive, UPD765_DRIVES, &drive[0].at);
	reg->field(45, drive, UPD765_DRIVES, &drive[0].settling);
	reg->custom(46, change_put, change_get, this);
}
}
