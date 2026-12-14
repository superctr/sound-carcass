#include <type_traits>
#include <cstring>
#include "periph/fdc37c78.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Fdc37c78> && std::is_trivially_copyable_v<Fdc37c78>, "the chip is plain data");
using namespace scemu::core;


enum { PHASE_IDLE, PHASE_COMMAND, PHASE_EXECUTION, PHASE_RESULT };
enum { STILL, RECALIBRATE, SEEK };

enum
{
	CMD_READ_TRACK = 0x02, CMD_SPECIFY = 0x03, CMD_SENSE_DRIVE = 0x04, CMD_WRITE = 0x05, CMD_READ = 0x06,
	CMD_RECALIBRATE = 0x07, CMD_SENSE_INT = 0x08, CMD_WRITE_DELETED = 0x09, CMD_READ_ID = 0x0a, CMD_READ_DELETED = 0x0c,
	CMD_FORMAT = 0x0d, CMD_DUMPREG = 0x0e, CMD_SEEK = 0x0f, CMD_CONFIGURE = 0x13, CMD_VERIFY = 0x16
};

enum { ST0_ABNORMAL = 0x40, ST0_INVALID = 0x80, ST0_SEEK_END = 0x20 };
enum { ST1_MISSING_AM = 0x01, ST1_NOT_WRITABLE = 0x02, ST1_NO_DATA = 0x04, ST1_DATA_ERROR = 0x20, ST1_END_OF_CYLINDER = 0x80 };
enum { ST2_DATA_ERROR = 0x20, ST2_WRONG_CYLINDER = 0x10 };

constexpr int TRACKS = 84;
constexpr int RECALIBRATE_STEPS = 80;
constexpr int MSR_RQM = 0x80;
constexpr int MSR_DIO = 0x40;
constexpr int MSR_NON_DMA = 0x20;
constexpr int MSR_BUSY = 0x10;
constexpr int DOR_RESET = 0x04;
constexpr int DOR_DMA = 0x08;
constexpr int SECTOR_SIZE_CODE = 2;

static const uint32_t RATES[4] = { 500000, 300000, 250000, 1000000 };

static uint64_t poll_first(const Fdc37c78 *f) { return f->clock / 10000u; }
static uint64_t poll_period(const Fdc37c78 *f) { return (uint64_t)(f->clock / 1000000u) * 1024u; }
static uint64_t step_pulse(const Fdc37c78 *f) { return f->clock / 400000u; }
static uint64_t recalibrate_end(const Fdc37c78 *f) { return f->clock / 50000u; }
static uint64_t seek_end(const Fdc37c78 *f) { return f->clock / 100000u; }
static uint64_t data_delay(const Fdc37c78 *f) { return f->clock / 10000u; }

static uint64_t step_time(const Fdc37c78 *f)
{
	return step_pulse(f) + (uint64_t)f->clock * 500u * (16u - (f->spec >> 12)) / f->rate;
}

static unsigned command_length(uint8_t command)
{
	switch (command & 0x1f)
	{
	case CMD_SENSE_INT:
	case CMD_DUMPREG:
		return 1;
	case CMD_RECALIBRATE:
	case CMD_SENSE_DRIVE:
	case CMD_READ_ID:
		return 2;
	case CMD_SPECIFY:
	case CMD_SEEK:
		return 3;
	case CMD_CONFIGURE:
		return 4;
	case CMD_FORMAT:
		return 6;
	case CMD_READ:
	case CMD_WRITE:
	case CMD_VERIFY:
		return 9;
	default:
		return 0;
	}
}

/* ---------------------------------------------------------------- the lines */

static void lines(Fdc37c78 *f)
{
	const bool line = f->irq && (f->dor & (DOR_RESET | DOR_DMA)) == (DOR_RESET | DOR_DMA);
	if (line != f->line)
	{
		f->line = line;
		if (f->link.intrq)
			f->link.intrq(f->link.user, line);
	}
	const bool drq = f->drq && (f->dor & DOR_DMA);
	if (drq != f->drq_line)
	{
		f->drq_line = drq;
		if (f->link.drq)
			f->link.drq(f->link.user, drq);
	}
}

/* ---------------------------------------------------------------- reset */

static void end_reset(Fdc37c78 *f, uint64_t now)
{
	f->phase = PHASE_COMMAND;
	f->poll_at = now + poll_first(f);
}

static void soft_reset(Fdc37c78 *f, uint64_t now)
{
	f->phase = PHASE_IDLE;
	for (int n = 0; n < 4; n++)
	{
		Fdc37c78::Drive *d = &f->drive[n];
		d->busy = STILL;
		d->ready = false;
		d->st0 = n;
		d->filled = false;
		d->seek = false;
	}
	f->irq = false;
	f->drq = false;
	f->drive_busy = 0;
	f->command_pos = 0;
	f->result_pos = 0;
	f->result_count = 0;
	f->xfer_at = UINT64_MAX;
	f->poll_at = UINT64_MAX;
	if (f->dor & DOR_RESET)
		end_reset(f, now);
}

void Fdc37c78::init(uint32_t clock_hz, const Fdc37c78::Link *wiring)
{
	*this = Fdc37c78{};
	clock = clock_hz;
	if (wiring)
		link = *wiring;
	changed = true;
}

void Fdc37c78::reset(uint64_t now)
{
	const uint32_t hz = clock;
	const Link wiring = link;
	const Media medium = media;
	const bool loaded = present;
	const uint8_t tracks = cylinders, per_track = sectors;
	*this = Fdc37c78{};
	clock = hz;
	link = wiring;
	media = medium;
	present = loaded;
	cylinders = tracks;
	sectors = per_track;
	changed = true;
	rate = 250000;
	configure[1] = 0x20;
	soft_reset(this, now);
}

/* ---------------------------------------------------------------- recalibrate and seek */

static void command_end(Fdc37c78 *f, int n)
{
	Fdc37c78::Drive *d = &f->drive[n];
	d->busy = STILL;
	d->filled = true;
	d->seek = true;
	f->irq = true;
	f->drive_busy |= 1u << n;
}

/* each step checked at `at`, then the pulse and the step time; the end a while after the last */
static void drive_advance(Fdc37c78 *f, int n, uint64_t now)
{
	Fdc37c78::Drive *d = &f->drive[n];
	while (d->busy != STILL && d->at <= now)
	{
		if (d->done_wait)
		{
			d->st0 |= ST0_SEEK_END | n;
			command_end(f, n);
			break;
		}
		bool done;
		if (d->busy == RECALIBRATE)
		{
			d->counter--;
			done = n == FDC37C78_DRIVE && f->cyl == 0;
			if (done)
				d->pcn = 0;
			else if (!d->counter)
			{
				d->st0 |= 0x70 | n;
				command_end(f, n);
				break;
			}
		}
		else
			done = d->pcn == d->target;
		if (done)
		{
			d->done_wait = true;
			d->at += d->busy == RECALIBRATE ? recalibrate_end(f) : seek_end(f);
			continue;
		}
		const bool out = d->busy == RECALIBRATE || d->pcn > d->target;
		if (n == FDC37C78_DRIVE)
		{
			if (out && f->cyl > 0)
				f->cyl--;
			else if (!out && f->cyl < TRACKS - 1)
				f->cyl++;
		}
		if (d->busy == SEEK)
			d->pcn = out ? d->pcn - 1 : d->pcn + 1;
		d->at += step_time(f);
	}
}

static void move(Fdc37c78 *f, int busy, uint64_t now)
{
	const int n = f->command[1] & 3;
	Fdc37c78::Drive *d = &f->drive[n];
	d->busy = busy;
	d->done_wait = false;
	d->ready = true;
	d->st0 = n;
	d->counter = RECALIBRATE_STEPS;
	d->target = f->command[2];
	d->at = now;
	if (n == FDC37C78_DRIVE && f->present)
		f->changed = false;
	drive_advance(f, n, now);
}

/* ---------------------------------------------------------------- results */

static void result(Fdc37c78 *f, const uint8_t *bytes, unsigned count)
{
	memcpy(f->result, bytes, count);
	f->result_count = count;
	f->result_pos = 0;
	f->phase = PHASE_RESULT;
	f->drq = false;
	f->xfer_at = UINT64_MAX;
}

static uint8_t head_unit(const Fdc37c78 *f)
{
	return f->command[1] & 7;
}

/* the end of a transfer: ST0-ST2 and the ID the transfer reached; INTRQ */
static void transfer_end(Fdc37c78 *f, uint8_t st0, uint8_t st1, uint8_t st2, uint8_t c, uint8_t h, uint8_t r)
{
	const uint8_t n = (f->command[0] & 0x1f) == CMD_FORMAT ? f->command[2] : f->command[5];
	const uint8_t bytes[7] = { (uint8_t)(st0 | head_unit(f)), st1, st2, c, h, r, n };
	result(f, bytes, 7);
	f->irq = true;
}

static void invalid(Fdc37c78 *f)
{
	const uint8_t bytes[1] = { ST0_INVALID };
	result(f, bytes, 1);
}

/* ---------------------------------------------------------------- the medium */

static uint32_t disk_rate(const Fdc37c78 *f)
{
	return f->sectors == 18 ? 500000u : 250000u;
}

/* the drive on the unit has a disk whose address marks the controller can read at this rate */
static bool readable(const Fdc37c78 *f)
{
	return (f->command[1] & 3) == FDC37C78_DRIVE && f->present && f->rate == disk_rate(f) && (f->command[0] & 0x40);
}

static uint8_t physical_head(const Fdc37c78 *f)
{
	return (f->command[1] >> 2) & 1;
}

static uint64_t block_of(const Fdc37c78 *f, uint8_t r)
{
	return ((uint64_t)f->cyl * 2 + physical_head(f)) * f->sectors + r - 1u;
}

/* the sector the transfer asks for is under the head: the track exists, the ID's cylinder, head, record and size match */
static uint8_t find_sector(const Fdc37c78 *f, uint8_t c, uint8_t h, uint8_t r, uint8_t *st2)
{
	*st2 = 0;
	if (f->cyl >= f->cylinders)
		return ST1_NO_DATA;
	if (c != f->cyl)
	{
		*st2 = ST2_WRONG_CYLINDER;
		return ST1_NO_DATA;
	}
	if (h != physical_head(f) || r < 1 || r > f->sectors || f->command[5] != SECTOR_SIZE_CODE)
		return ST1_NO_DATA;
	return 0;
}

/* ---------------------------------------------------------------- the execution phase */

static uint8_t op(const Fdc37c78 *f)
{
	return f->command[0] & 0x1f;
}

/* the sector at xfer_c/h/r begins: read into the buffer, or its bytes asked for; a verify runs through to the end */
static void begin_sector(Fdc37c78 *f)
{
	for (;;)
	{
		if (!f->present)
		{
			transfer_end(f, ST0_ABNORMAL, ST1_MISSING_AM, 0, f->xfer_c, f->xfer_h, f->xfer_r);
			return;
		}
		uint8_t st2;
		const uint8_t st1 = find_sector(f, f->xfer_c, f->xfer_h, f->xfer_r, &st2);
		if (st1)
		{
			transfer_end(f, ST0_ABNORMAL, st1, st2, f->xfer_c, f->xfer_h, f->xfer_r);
			return;
		}
		f->xfer_pos = 0;
		f->xfer_at = UINT64_MAX;
		if (op(f) == CMD_READ)
		{
			if (!f->media.read || !f->media.read(f->media.user, block_of(f, f->xfer_r), 1, f->buffer.data()))
			{
				transfer_end(f, ST0_ABNORMAL, ST1_DATA_ERROR, ST2_DATA_ERROR, f->xfer_c, f->xfer_h, f->xfer_r);
				return;
			}
		}
		if (op(f) != CMD_VERIFY)
		{
			f->drq = true;
			return;
		}
		if (f->xfer_r == f->command[6])
		{
			transfer_end(f, 0, 0, 0, f->xfer_c + 1, f->xfer_h, 1);
			return;
		}
		f->xfer_r++;
	}
}

/* a sector's bytes all moved: the next, or the end of the cylinder at EOT, where TC never comes */
static void sector_done(Fdc37c78 *f)
{
	f->drq = false;
	if (f->xfer_r == f->command[6])
	{
		transfer_end(f, ST0_ABNORMAL, ST1_END_OF_CYLINDER, 0, f->xfer_c + 1, f->xfer_h, 1);
		return;
	}
	f->xfer_r++;
	begin_sector(f);
}

/* FORMAT TRACK: an ID of four bytes a sector, each sector filled */
static void format_id(Fdc37c78 *f)
{
	const uint8_t r = f->buffer[2];
	if (r >= 1 && r <= f->sectors && f->cyl < f->cylinders)
	{
		uint8_t data[FDC37C78_SECTOR];
		memset(data, f->command[5], sizeof(data));
		if (!f->media.write || !f->media.write(f->media.user, block_of(f, r), 1, data))
		{
			transfer_end(f, ST0_ABNORMAL, ST1_DATA_ERROR, 0, f->buffer[0], f->buffer[1], r);
			return;
		}
	}
	f->xfer_pos = 0;
	if (++f->xfer_r == f->command[3])
	{
		const uint8_t bytes[7] = { head_unit(f), 0, 0, f->buffer[0], f->buffer[1], f->buffer[2], f->buffer[3] };
		result(f, bytes, 7);
		f->irq = true;
	}
}

static void start_execution(Fdc37c78 *f, uint64_t now)
{
	f->phase = PHASE_EXECUTION;
	f->xfer_pos = 0;
	f->xfer_at = now + data_delay(f);
}

/* the execution phase's first data: the address marks found, or not */
static void execution_due(Fdc37c78 *f)
{
	f->xfer_at = UINT64_MAX;
	const uint8_t c = f->command[2], h = f->command[3], r = f->command[4];
	const bool writes = op(f) == CMD_WRITE || op(f) == CMD_FORMAT;
	if (writes && (f->command[1] & 3) == FDC37C78_DRIVE && f->present && (f->media.read_only || !f->media.write))
	{
		transfer_end(f, ST0_ABNORMAL, ST1_NOT_WRITABLE, 0, op(f) == CMD_FORMAT ? 0 : c, op(f) == CMD_FORMAT ? 0 : h,
		             op(f) == CMD_FORMAT ? 0 : r);
		return;
	}
	if (!readable(f))
	{
		if (op(f) == CMD_READ_ID)
		{
			const uint8_t bytes[7] = { (uint8_t)(ST0_ABNORMAL | head_unit(f)), ST1_MISSING_AM, 0, 0, 0, 0, 0 };
			result(f, bytes, 7);
			f->irq = true;
		}
		else
			transfer_end(f, ST0_ABNORMAL, ST1_MISSING_AM, 0, op(f) == CMD_FORMAT ? 0 : c, op(f) == CMD_FORMAT ? 0 : h,
			             op(f) == CMD_FORMAT ? 0 : r);
		return;
	}
	switch (op(f))
	{
	case CMD_READ_ID:
	{
		if (f->cyl >= f->cylinders)
		{
			const uint8_t bytes[7] = { (uint8_t)(ST0_ABNORMAL | head_unit(f)), ST1_MISSING_AM, 0, 0, 0, 0, 0 };
			result(f, bytes, 7);
		}
		else
		{
			const uint8_t bytes[7] = { head_unit(f), 0, 0, f->cyl, physical_head(f), (uint8_t)(f->next_id + 1), SECTOR_SIZE_CODE };
			result(f, bytes, 7);
			f->next_id = (f->next_id + 1) % f->sectors;
		}
		f->irq = true;
		break;
	}
	case CMD_FORMAT:
		if (f->command[2] != SECTOR_SIZE_CODE || f->command[3] != f->sectors)
		{
			transfer_end(f, ST0_ABNORMAL, ST1_NO_DATA, 0, 0, 0, 0);
			break;
		}
		f->xfer_r = 0;
		f->xfer_pos = 0;
		f->drq = true;
		break;
	default:
		f->xfer_c = c;
		f->xfer_h = h;
		f->xfer_r = r;
		begin_sector(f);
		break;
	}
}

/* DACK ends the request for a byte; the next byte's is a new one, which an edge-sensing DMA sees as a new edge */
static void next_request(Fdc37c78 *f)
{
	if (f->drq && f->drq_line && f->link.drq)
	{
		f->link.drq(f->link.user, false);
		f->link.drq(f->link.user, true);
	}
}

static uint8_t data_read(Fdc37c78 *f)
{
	if (f->phase != PHASE_EXECUTION || !f->drq || op(f) != CMD_READ)
		return 0xff;
	const uint8_t data = f->buffer[f->xfer_pos++];
	if (f->xfer_pos == FDC37C78_SECTOR)
		sector_done(f);
	next_request(f);
	return data;
}

static void data_write(Fdc37c78 *f, uint8_t data)
{
	if (f->phase != PHASE_EXECUTION || !f->drq)
		return;
	if (op(f) == CMD_FORMAT)
	{
		f->buffer[f->xfer_pos++] = data;
		if (f->xfer_pos == 4)
			format_id(f);
	}
	else if (op(f) == CMD_WRITE)
	{
		f->buffer[f->xfer_pos++] = data;
		if (f->xfer_pos == FDC37C78_SECTOR)
		{
			if (!f->present || !f->media.write || !f->media.write(f->media.user, block_of(f, f->xfer_r), 1, f->buffer.data()))
				transfer_end(f, ST0_ABNORMAL, ST1_DATA_ERROR, 0, f->xfer_c, f->xfer_h, f->xfer_r);
			else
				sector_done(f);
		}
	}
	next_request(f);
}

/* ---------------------------------------------------------------- the ready poll */

/* the drives' ready lines, polled while the controller waits for a command: each found ready says so once */
void Fdc37c78::advance(uint64_t now)
{
	for (int n = 0; n < 4; n++)
		drive_advance(this, n, now);
	if (phase == PHASE_EXECUTION && xfer_at <= now)
		execution_due(this);
	if (poll_at <= now)
	{
		if (phase == PHASE_COMMAND && !command_pos)
			for (int n = 0; n < 4; n++)
			{
				Fdc37c78::Drive *d = &drive[n];
				if (!d->ready)
				{
					d->ready = true;
					if (!d->filled)
					{
						d->st0 = 0xc0 | n;
						d->filled = true;
						d->seek = false;
						irq = true;
					}
				}
			}
		poll_at += (now - poll_at) / poll_period(this) * poll_period(this) + poll_period(this);
	}
	lines(this);
}

/* when the controller next does something of its own: a step, a seek's end, a transfer's data, or a poll that finds a
 * drive */
uint64_t Fdc37c78::next_event() const
{
	uint64_t next = phase == PHASE_EXECUTION ? xfer_at : UINT64_MAX;
	for (int n = 0; n < 4; n++)
	{
		const Fdc37c78::Drive *d = &drive[n];
		if (d->busy != STILL && d->at < next)
			next = d->at;
		if (!d->ready && poll_at < next)
			next = poll_at;
	}
	return next;
}

/* ---------------------------------------------------------------- commands */

static void execute(Fdc37c78 *f, uint64_t now)
{
	f->command_pos = 0;
	f->result_pos = 0;
	f->result_count = 0;
	f->phase = PHASE_COMMAND;
	switch (op(f))
	{
	case CMD_SPECIFY:
		f->spec = f->command[1] << 8 | f->command[2];
		break;
	case CMD_CONFIGURE:
		memcpy(f->configure, f->command + 1, 3);
		break;
	case CMD_RECALIBRATE:
		move(f, RECALIBRATE, now);
		break;
	case CMD_SEEK:
		move(f, SEEK, now);
		break;
	case CMD_DUMPREG:
	{
		const uint8_t bytes[10] =
		{
			f->drive[0].pcn, f->drive[1].pcn, f->drive[2].pcn, f->drive[3].pcn,
			(uint8_t)(f->spec >> 8), (uint8_t)f->spec, 0, 0, f->configure[1], f->configure[2]
		};
		result(f, bytes, 10);
		break;
	}
	case CMD_SENSE_DRIVE:
	{
		uint8_t st3 = head_unit(f);
		if ((f->command[1] & 3) == FDC37C78_DRIVE)
			st3 |= 0x28 | (f->cyl == 0 ? 0x10 : 0) | (!f->present || f->media.read_only || !f->media.write ? 0x40 : 0);
		result(f, &st3, 1);
		break;
	}
	case CMD_READ:
	case CMD_WRITE:
	case CMD_VERIFY:
	case CMD_READ_ID:
	case CMD_FORMAT:
		start_execution(f, now);
		break;
	default:
	{
		int n = 0;
		while (n < 4 && !f->drive[n].filled)
			n++;
		if (n == 4)
		{
			invalid(f);
			break;
		}
		f->drive[n].filled = false;
		const uint8_t bytes[2] = { f->drive[n].st0, f->drive[n].pcn };
		result(f, bytes, 2);
		break;
	}
	}
}

static void fifo_write(Fdc37c78 *f, uint8_t data, uint64_t now)
{
	f->irq = false;
	if (f->phase == PHASE_EXECUTION)
	{
		data_write(f, data);
		return;
	}
	if (f->phase != PHASE_COMMAND)
		return;
	f->command[f->command_pos++] = data;
	const unsigned length = command_length(f->command[0]);
	if (!length)
	{
		f->command_pos = 0;
		invalid(f);
	}
	else if (f->command_pos == length)
		execute(f, now);
}

static uint8_t msr(const Fdc37c78 *f)
{
	uint8_t msr = f->drive_busy;
	if (f->phase == PHASE_COMMAND)
		msr |= MSR_RQM | (f->command_pos ? MSR_BUSY : 0);
	else if (f->phase == PHASE_RESULT)
		msr |= MSR_RQM | MSR_DIO | MSR_BUSY;
	else if (f->phase == PHASE_EXECUTION)
	{
		msr |= MSR_BUSY;
		if (f->spec & 1)
			msr |= (uint8_t)(MSR_NON_DMA | (f->drq ? MSR_RQM : 0) | (op(f) == CMD_READ ? MSR_DIO : 0));
	}
	for (int n = 0; n < 4; n++)
		if (f->drive[n].busy != STILL)
			msr |= 1u << n;
	return msr;
}

static uint8_t fifo_read(Fdc37c78 *f, uint64_t now)
{
	f->irq = false;
	if (f->phase == PHASE_EXECUTION)
		return data_read(f);
	if (f->phase == PHASE_COMMAND && f->command_pos)
		fifo_write(f, 0xff, now);
	if (f->phase != PHASE_RESULT)
		return 0xff;
	const uint8_t r = f->result[f->result_pos++];
	if (f->result_pos == f->result_count)
	{
		f->phase = PHASE_COMMAND;
		f->result_pos = f->result_count = 0;
		for (int n = 0; n < 4; n++)
			if (f->drive[n].filled && f->drive[n].seek)
				f->irq = true;
	}
	else if (f->result_pos == 1 && op(f) == CMD_SENSE_INT)
		f->drive_busy = 0;
	return r;
}

uint8_t Fdc37c78::read(unsigned offset, uint64_t now)
{
	advance(now);
	uint8_t data;
	switch (offset)
	{
	case 0:
		data = config_mode ? config_index : 0xff;
		break;
	case 1:
		data = config_mode && config_index < sizeof(config_regs) ? config_regs[config_index] : 0xff;
		break;
	case 2:
		data = dor;
		break;
	case 4:
		data = msr(this);
		break;
	case 5:
		data = fifo_read(this, now);
		break;
	case 7:
		/* the change line of the drive selected, while its motor runs: set with no disk, and from a disk's insertion
		 * to the next seek or recalibrate */
		data = (dor & 3) == FDC37C78_DRIVE && (dor >> (4 + FDC37C78_DRIVE)) & 1 && (changed || !present) ? 0x80 : 0x00;
		break;
	default:
		data = 0;
		break;
	}
	lines(this);
	return data;
}

void Fdc37c78::write(unsigned offset, uint8_t data, uint64_t now)
{
	advance(now);
	switch (offset)
	{
	case 0:
		/* the configuration port: 55 twice enters, AA leaves, and in it this is the index */
		if (!config_mode)
		{
			config_mode = config_key == 0x55 && data == 0x55;
			config_key = config_mode ? 0 : data;
		}
		else if (data == 0xaa)
			config_mode = false;
		else
			config_index = data;
		break;
	case 1:
		if (config_mode && config_index < sizeof(config_regs))
			config_regs[config_index] = data;
		break;
	case 2:
	{
		const uint8_t diff = dor ^ data;
		dor = data;
		if (diff & DOR_RESET)
		{
			if (data & DOR_RESET)
				end_reset(this, now);
			else
				soft_reset(this, now);
		}
		break;
	}
	case 4:
		if (data & 0x80)
			soft_reset(this, now);
		rate = RATES[data & 3];
		break;
	case 5:
		fifo_write(this, data, now);
		break;
	case 7:
		rate = RATES[data & 3];
		break;
	default:
		break;
	}
	lines(this);
}

uint8_t Fdc37c78::dma_read(uint64_t now)
{
	(void)now;
	const uint8_t data = data_read(this);
	lines(this);
	return data;
}

void Fdc37c78::dma_write(uint8_t data, uint64_t now)
{
	(void)now;
	data_write(this, data);
	lines(this);
}

const char *Fdc37c78::insert(const Media *medium, uint64_t now)
{
	const std::optional<FloppyGeometry> g = medium ? medium->geometry() : std::nullopt;
	if (medium && !g)
		return "a floppy image is 1.44 MB or 720 KB of 512-byte sectors, 80 cylinders (1 474 560 or 737 280 bytes) or 81";
	advance(now);
	if (medium)
	{
		media = *medium;
		if (!media.writable())
		{
			media.read_only = true;
			media.write = nullptr;
		}
		present = true;
		cylinders = g->cylinders;
		sectors = g->sectors;
	}
	else
	{
		memset(&media, 0, sizeof(media));
		present = false;
		cylinders = 0;
		sectors = 0;
	}
	next_id = 0;
	changed = true;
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
	(static_cast<Fdc37c78 *>(user))->changed = true;
}

void Fdc37c78::state(StateRegistry *reg)
{
	reg->var(1, dor);
	reg->var(2, config_key);
	reg->flag(3, config_mode);
	reg->var(4, config_index);
	reg->array(5, config_regs);
	reg->var(6, phase);
	reg->array(7, command);
	reg->var(8, command_pos);
	reg->array(9, result);
	reg->var(10, result_pos);
	reg->var(11, result_count);
	reg->var(12, spec);
	reg->array(13, configure);
	reg->var(14, rate);
	reg->var(15, drive_busy);
	reg->var(16, cyl);
	reg->var(17, poll_at);
	reg->flag(18, irq);
	reg->flag(19, line);
	reg->field(20, drive, 4, &drive[0].st0);
	reg->field(21, drive, 4, &drive[0].pcn);
	reg->flag_field(22, drive, 4, &drive[0].filled);
	reg->flag_field(23, drive, 4, &drive[0].seek);
	reg->flag_field(24, drive, 4, &drive[0].ready);
	reg->field(25, drive, 4, &drive[0].busy);
	reg->flag_field(26, drive, 4, &drive[0].done_wait);
	reg->field(27, drive, 4, &drive[0].counter);
	reg->field(28, drive, 4, &drive[0].target);
	reg->field(29, drive, 4, &drive[0].at);
	reg->flag(30, changed);
	reg->var(31, next_id);
	reg->var(32, xfer_c);
	reg->var(33, xfer_h);
	reg->var(34, xfer_r);
	reg->var(35, xfer_pos);
	reg->var(36, xfer_at);
	reg->flag(37, drq);
	reg->flag(38, drq_line);
	reg->array(39, buffer);
	reg->custom(40, change_put, change_get, this);
}
}
