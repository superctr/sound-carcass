#include <string.h>
#include "periph/fdc37c78.h"
#include "core/state.h"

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

#define TRACKS 84
#define RECALIBRATE_STEPS 80
#define MSR_RQM 0x80
#define MSR_DIO 0x40
#define MSR_NON_DMA 0x20
#define MSR_BUSY 0x10
#define DOR_RESET 0x04
#define DOR_DMA 0x08
#define SECTOR_SIZE_CODE 2

static const uint32_t RATES[4] = { 500000, 300000, 250000, 1000000 };

static uint64_t poll_first(const fdc37c78_t *f) { return f->clock / 10000u; }
static uint64_t poll_period(const fdc37c78_t *f) { return (uint64_t)(f->clock / 1000000u) * 1024u; }
static uint64_t step_pulse(const fdc37c78_t *f) { return f->clock / 400000u; }
static uint64_t recalibrate_end(const fdc37c78_t *f) { return f->clock / 50000u; }
static uint64_t seek_end(const fdc37c78_t *f) { return f->clock / 100000u; }
static uint64_t data_delay(const fdc37c78_t *f) { return f->clock / 10000u; }

static uint64_t step_time(const fdc37c78_t *f)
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

static void lines(fdc37c78_t *f)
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

static void end_reset(fdc37c78_t *f, uint64_t now)
{
	f->phase = PHASE_COMMAND;
	f->poll_at = now + poll_first(f);
}

static void soft_reset(fdc37c78_t *f, uint64_t now)
{
	f->phase = PHASE_IDLE;
	for (int n = 0; n < 4; n++)
	{
		fdc37c78_drive_t *d = &f->drive[n];
		d->busy = STILL;
		d->ready = false;
		d->st0 = (uint8_t)n;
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

void fdc37c78_init(fdc37c78_t *f, uint32_t clock, const fdc37c78_link_t *link)
{
	memset(f, 0, sizeof(*f));
	f->clock = clock;
	if (link)
		f->link = *link;
	f->changed = true;
}

void fdc37c78_reset(fdc37c78_t *f, uint64_t now)
{
	const uint32_t clock = f->clock;
	const fdc37c78_link_t link = f->link;
	const media_t media = f->media;
	const bool present = f->present;
	const uint8_t cylinders = f->cylinders, sectors = f->sectors;
	memset(f, 0, sizeof(*f));
	f->clock = clock;
	f->link = link;
	f->media = media;
	f->present = present;
	f->cylinders = cylinders;
	f->sectors = sectors;
	f->changed = true;
	f->rate = 250000;
	f->configure[1] = 0x20;
	soft_reset(f, now);
}

/* ---------------------------------------------------------------- recalibrate and seek */

static void command_end(fdc37c78_t *f, int n)
{
	fdc37c78_drive_t *d = &f->drive[n];
	d->busy = STILL;
	d->filled = true;
	d->seek = true;
	f->irq = true;
	f->drive_busy |= (uint8_t)(1u << n);
}

/* each step checked at `at`, then the pulse and the step time; the end a while after the last */
static void drive_advance(fdc37c78_t *f, int n, uint64_t now)
{
	fdc37c78_drive_t *d = &f->drive[n];
	while (d->busy != STILL && d->at <= now)
	{
		if (d->done_wait)
		{
			d->st0 |= (uint8_t)(ST0_SEEK_END | n);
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
				d->st0 |= (uint8_t)(0x70 | n);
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
			d->pcn = (uint8_t)(out ? d->pcn - 1 : d->pcn + 1);
		d->at += step_time(f);
	}
}

static void move(fdc37c78_t *f, int busy, uint64_t now)
{
	const int n = f->command[1] & 3;
	fdc37c78_drive_t *d = &f->drive[n];
	d->busy = (uint8_t)busy;
	d->done_wait = false;
	d->ready = true;
	d->st0 = (uint8_t)n;
	d->counter = RECALIBRATE_STEPS;
	d->target = f->command[2];
	d->at = now;
	if (n == FDC37C78_DRIVE && f->present)
		f->changed = false;
	drive_advance(f, n, now);
}

/* ---------------------------------------------------------------- results */

static void result(fdc37c78_t *f, const uint8_t *bytes, unsigned count)
{
	memcpy(f->result, bytes, count);
	f->result_count = (uint8_t)count;
	f->result_pos = 0;
	f->phase = PHASE_RESULT;
	f->drq = false;
	f->xfer_at = UINT64_MAX;
}

static uint8_t head_unit(const fdc37c78_t *f)
{
	return (uint8_t)(f->command[1] & 7);
}

/* the end of a transfer: ST0-ST2 and the ID the transfer reached; INTRQ */
static void transfer_end(fdc37c78_t *f, uint8_t st0, uint8_t st1, uint8_t st2, uint8_t c, uint8_t h, uint8_t r)
{
	const uint8_t n = (f->command[0] & 0x1f) == CMD_FORMAT ? f->command[2] : f->command[5];
	const uint8_t bytes[7] = { (uint8_t)(st0 | head_unit(f)), st1, st2, c, h, r, n };
	result(f, bytes, 7);
	f->irq = true;
}

static void invalid(fdc37c78_t *f)
{
	const uint8_t bytes[1] = { ST0_INVALID };
	result(f, bytes, 1);
}

/* ---------------------------------------------------------------- the medium */

static uint32_t disk_rate(const fdc37c78_t *f)
{
	return f->sectors == 18 ? 500000u : 250000u;
}

/* the drive on the unit has a disk whose address marks the controller can read at this rate */
static bool readable(const fdc37c78_t *f)
{
	return (f->command[1] & 3) == FDC37C78_DRIVE && f->present && f->rate == disk_rate(f) && (f->command[0] & 0x40);
}

static uint8_t physical_head(const fdc37c78_t *f)
{
	return (uint8_t)((f->command[1] >> 2) & 1);
}

static uint64_t block_of(const fdc37c78_t *f, uint8_t r)
{
	return ((uint64_t)f->cyl * 2 + physical_head(f)) * f->sectors + r - 1u;
}

/* the sector the transfer asks for is under the head: the track exists, the ID's cylinder, head, record and size match */
static uint8_t find_sector(const fdc37c78_t *f, uint8_t c, uint8_t h, uint8_t r, uint8_t *st2)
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

static uint8_t op(const fdc37c78_t *f)
{
	return f->command[0] & 0x1f;
}

/* the sector at xfer_c/h/r begins: read into the buffer, or its bytes asked for; a verify runs through to the end */
static void begin_sector(fdc37c78_t *f)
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
			if (!f->media.read || !f->media.read(f->media.user, block_of(f, f->xfer_r), 1, f->buffer))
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
			transfer_end(f, 0, 0, 0, (uint8_t)(f->xfer_c + 1), f->xfer_h, 1);
			return;
		}
		f->xfer_r++;
	}
}

/* a sector's bytes all moved: the next, or the end of the cylinder at EOT, where TC never comes */
static void sector_done(fdc37c78_t *f)
{
	f->drq = false;
	if (f->xfer_r == f->command[6])
	{
		transfer_end(f, ST0_ABNORMAL, ST1_END_OF_CYLINDER, 0, (uint8_t)(f->xfer_c + 1), f->xfer_h, 1);
		return;
	}
	f->xfer_r++;
	begin_sector(f);
}

/* FORMAT TRACK: an ID of four bytes a sector, each sector filled */
static void format_id(fdc37c78_t *f)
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

static void start_execution(fdc37c78_t *f, uint64_t now)
{
	f->phase = PHASE_EXECUTION;
	f->xfer_pos = 0;
	f->xfer_at = now + data_delay(f);
}

/* the execution phase's first data: the address marks found, or not */
static void execution_due(fdc37c78_t *f)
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
			f->next_id = (uint8_t)((f->next_id + 1) % f->sectors);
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
static void next_request(fdc37c78_t *f)
{
	if (f->drq && f->drq_line && f->link.drq)
	{
		f->link.drq(f->link.user, false);
		f->link.drq(f->link.user, true);
	}
}

static uint8_t data_read(fdc37c78_t *f)
{
	if (f->phase != PHASE_EXECUTION || !f->drq || op(f) != CMD_READ)
		return 0xff;
	const uint8_t data = f->buffer[f->xfer_pos++];
	if (f->xfer_pos == FDC37C78_SECTOR)
		sector_done(f);
	next_request(f);
	return data;
}

static void data_write(fdc37c78_t *f, uint8_t data)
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
			if (!f->present || !f->media.write || !f->media.write(f->media.user, block_of(f, f->xfer_r), 1, f->buffer))
				transfer_end(f, ST0_ABNORMAL, ST1_DATA_ERROR, 0, f->xfer_c, f->xfer_h, f->xfer_r);
			else
				sector_done(f);
		}
	}
	next_request(f);
}

/* ---------------------------------------------------------------- the ready poll */

/* the drives' ready lines, polled while the controller waits for a command: each found ready says so once */
void fdc37c78_advance(fdc37c78_t *f, uint64_t now)
{
	for (int n = 0; n < 4; n++)
		drive_advance(f, n, now);
	if (f->phase == PHASE_EXECUTION && f->xfer_at <= now)
		execution_due(f);
	if (f->poll_at <= now)
	{
		if (f->phase == PHASE_COMMAND && !f->command_pos)
			for (int n = 0; n < 4; n++)
			{
				fdc37c78_drive_t *d = &f->drive[n];
				if (!d->ready)
				{
					d->ready = true;
					if (!d->filled)
					{
						d->st0 = (uint8_t)(0xc0 | n);
						d->filled = true;
						d->seek = false;
						f->irq = true;
					}
				}
			}
		f->poll_at += (now - f->poll_at) / poll_period(f) * poll_period(f) + poll_period(f);
	}
	lines(f);
}

/* when the controller next does something of its own: a step, a seek's end, a transfer's data, or a poll that finds a
 * drive */
uint64_t fdc37c78_next_event(const fdc37c78_t *f)
{
	uint64_t next = f->phase == PHASE_EXECUTION ? f->xfer_at : UINT64_MAX;
	for (int n = 0; n < 4; n++)
	{
		const fdc37c78_drive_t *d = &f->drive[n];
		if (d->busy != STILL && d->at < next)
			next = d->at;
		if (!d->ready && f->poll_at < next)
			next = f->poll_at;
	}
	return next;
}

/* ---------------------------------------------------------------- commands */

static void execute(fdc37c78_t *f, uint64_t now)
{
	f->command_pos = 0;
	f->result_pos = 0;
	f->result_count = 0;
	f->phase = PHASE_COMMAND;
	switch (op(f))
	{
	case CMD_SPECIFY:
		f->spec = (uint16_t)(f->command[1] << 8 | f->command[2]);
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
			st3 |= (uint8_t)(0x28 | (f->cyl == 0 ? 0x10 : 0) | (!f->present || f->media.read_only || !f->media.write ? 0x40 : 0));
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

static void fifo_write(fdc37c78_t *f, uint8_t data, uint64_t now)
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

static uint8_t msr(const fdc37c78_t *f)
{
	uint8_t msr = f->drive_busy;
	if (f->phase == PHASE_COMMAND)
		msr |= (uint8_t)(MSR_RQM | (f->command_pos ? MSR_BUSY : 0));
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
			msr |= (uint8_t)(1u << n);
	return msr;
}

static uint8_t fifo_read(fdc37c78_t *f, uint64_t now)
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

uint8_t fdc37c78_read(fdc37c78_t *f, unsigned offset, uint64_t now)
{
	fdc37c78_advance(f, now);
	uint8_t data;
	switch (offset)
	{
	case 0:
		data = f->config_mode ? f->config_index : 0xff;
		break;
	case 1:
		data = f->config_mode && f->config_index < sizeof(f->config_regs) ? f->config_regs[f->config_index] : 0xff;
		break;
	case 2:
		data = f->dor;
		break;
	case 4:
		data = msr(f);
		break;
	case 5:
		data = fifo_read(f, now);
		break;
	case 7:
		/* the change line of the drive selected, while its motor runs: set with no disk, and from a disk's insertion
		 * to the next seek or recalibrate */
		data = (f->dor & 3) == FDC37C78_DRIVE && (f->dor >> (4 + FDC37C78_DRIVE)) & 1 && (f->changed || !f->present) ? 0x80 : 0x00;
		break;
	default:
		data = 0;
		break;
	}
	lines(f);
	return data;
}

void fdc37c78_write(fdc37c78_t *f, unsigned offset, uint8_t data, uint64_t now)
{
	fdc37c78_advance(f, now);
	switch (offset)
	{
	case 0:
		/* the configuration port: 55 twice enters, AA leaves, and in it this is the index */
		if (!f->config_mode)
		{
			f->config_mode = f->config_key == 0x55 && data == 0x55;
			f->config_key = f->config_mode ? 0 : data;
		}
		else if (data == 0xaa)
			f->config_mode = false;
		else
			f->config_index = data;
		break;
	case 1:
		if (f->config_mode && f->config_index < sizeof(f->config_regs))
			f->config_regs[f->config_index] = data;
		break;
	case 2:
	{
		const uint8_t diff = f->dor ^ data;
		f->dor = data;
		if (diff & DOR_RESET)
		{
			if (data & DOR_RESET)
				end_reset(f, now);
			else
				soft_reset(f, now);
		}
		break;
	}
	case 4:
		if (data & 0x80)
			soft_reset(f, now);
		f->rate = RATES[data & 3];
		break;
	case 5:
		fifo_write(f, data, now);
		break;
	case 7:
		f->rate = RATES[data & 3];
		break;
	default:
		break;
	}
	lines(f);
}

uint8_t fdc37c78_dma_read(fdc37c78_t *f, uint64_t now)
{
	(void)now;
	const uint8_t data = data_read(f);
	lines(f);
	return data;
}

void fdc37c78_dma_write(fdc37c78_t *f, uint8_t data, uint64_t now)
{
	(void)now;
	data_write(f, data);
	lines(f);
}

const char *fdc37c78_insert(fdc37c78_t *f, const media_t *media, uint64_t now)
{
	floppy_geometry_t g;
	if (media && !floppy_geometry(media, &g))
		return "a floppy image is 1.44 MB or 720 KB of 512-byte sectors, 80 cylinders (1 474 560 or 737 280 bytes) or 81";
	fdc37c78_advance(f, now);
	if (media)
	{
		f->media = *media;
		if (!media_writable(&f->media))
		{
			f->media.read_only = true;
			f->media.write = NULL;
		}
		f->present = true;
		f->cylinders = g.cylinders;
		f->sectors = g.sectors;
	}
	else
	{
		memset(&f->media, 0, sizeof(f->media));
		f->present = false;
		f->cylinders = 0;
		f->sectors = 0;
	}
	f->next_id = 0;
	f->changed = true;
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
	((fdc37c78_t *)user)->changed = true;
}

void fdc37c78_state(fdc37c78_t *f, state_registry_t *reg)
{
	state_var(reg, 1, f->dor);
	state_var(reg, 2, f->config_key);
	state_bool(reg, 3, f->config_mode);
	state_var(reg, 4, f->config_index);
	state_array(reg, 5, f->config_regs);
	state_var(reg, 6, f->phase);
	state_array(reg, 7, f->command);
	state_var(reg, 8, f->command_pos);
	state_array(reg, 9, f->result);
	state_var(reg, 10, f->result_pos);
	state_var(reg, 11, f->result_count);
	state_var(reg, 12, f->spec);
	state_array(reg, 13, f->configure);
	state_var(reg, 14, f->rate);
	state_var(reg, 15, f->drive_busy);
	state_var(reg, 16, f->cyl);
	state_var(reg, 17, f->poll_at);
	state_bool(reg, 18, f->irq);
	state_bool(reg, 19, f->line);
	state_field(reg, 20, f->drive, 4, st0);
	state_field(reg, 21, f->drive, 4, pcn);
	state_bool_field(reg, 22, f->drive, 4, filled);
	state_bool_field(reg, 23, f->drive, 4, seek);
	state_bool_field(reg, 24, f->drive, 4, ready);
	state_field(reg, 25, f->drive, 4, busy);
	state_bool_field(reg, 26, f->drive, 4, done_wait);
	state_field(reg, 27, f->drive, 4, counter);
	state_field(reg, 28, f->drive, 4, target);
	state_field(reg, 29, f->drive, 4, at);
	state_bool(reg, 30, f->changed);
	state_var(reg, 31, f->next_id);
	state_var(reg, 32, f->xfer_c);
	state_var(reg, 33, f->xfer_h);
	state_var(reg, 34, f->xfer_r);
	state_var(reg, 35, f->xfer_pos);
	state_var(reg, 36, f->xfer_at);
	state_bool(reg, 37, f->drq);
	state_bool(reg, 38, f->drq_line);
	state_array(reg, 39, f->buffer);
	state_custom(reg, 40, change_put, change_get, f);
}
