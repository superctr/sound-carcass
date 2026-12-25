/* An S-760's samples through its Remote Mode: remote_mode.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/remote_mode.h"

namespace scemu::host
{

#define HEADER 8u
#define FACTORY_ID 7

enum { RECEIVE = 0x08, SEND = 0x0a };
enum { BLOCK = 0, RECORD = 1 };

uint32_t scremote_record_segments(const uint8_t record[SCREMOTE_RECORD])
{
	return record[SCREMOTE_LENGTH_AT] | (uint32_t)record[SCREMOTE_LENGTH_AT + 1] << 8;
}

void scremote_free(scremote_sample_t *s)
{
	free(s->wave);
	s->wave = NULL;
	s->segments = 0;
}

static int target_of(const scremote_job_t *job)
{
	return job->target >= 0 ? job->target : FACTORY_ID;
}

/* the host at an ID of its own: the highest free one but the unit's */
static bool host_placed(const scremote_job_t *job, char *err, size_t err_size)
{
	const int target = target_of(job);
	const int at = scemu_scsi_host_id(job->m);
	if (at >= 0 && at != target)
		return true;
	for (int id = SCEMU_SCSI_IDS - 1; id >= 0; id--)
		if (id != target && scemu_scsi_host_attach(job->m, id))
			return true;
	snprintf(err, err_size, "no SCSI ID free for the host");
	return false;
}

/* the most of the machine's time a command given up is run on for, to its end */
#define FINISH_SECONDS 2.0

/* one command to its end: false with why, the unit's sense key said where it refused */
static bool command(const scremote_job_t *job, const uint8_t cdb[6], const void *out, size_t out_len, void *in,
                    size_t in_len, char *err, size_t err_size)
{
	if (!scemu_scsi_host_submit(job->m, target_of(job), cdb, 6, out, out_len, in, in_len, SCEMU_SCSI_SENSE))
	{
		snprintf(err, err_size, "the SCSI host takes no command");
		return false;
	}
	scemu_scsi_result_t r;
	for (uint32_t n = 0; !scemu_scsi_host_poll(job->m, &r); n++)
		if (n >= job->max_runs || !job->run(job->user))
		{
			/* (given up, cancelled: the command run to its end first, its buffers the caller's until then, so that
			 * the next one is taken) */
			scemu_scsi_host_run(job->m, FINISH_SECONDS, &r);
			snprintf(err, err_size, "the transfer was given up");
			return false;
		}
	if (r.error == SCEMU_SCSI_NO_TARGET)
	{
		snprintf(err, err_size, "no unit answers at SCSI ID %d: is it in Remote Mode?", target_of(job));
		return false;
	}
	if (r.error != SCEMU_SCSI_OK)
	{
		snprintf(err, err_size, "%s", r.error == SCEMU_SCSI_RESET ? "the SCSI bus was reset" : r.error == SCEMU_SCSI_BUS_FREE
		         ? "the unit let the bus go before its status" : "the command was given up");
		return false;
	}
	if (r.status != 0)
	{
		snprintf(err, err_size, "the unit refused the %s (status %d, sense key %d)", cdb[0] == SEND ? "SEND" : "RECEIVE",
		         r.status, r.sense_len > 2 ? r.sense[2] & 15 : -1);
		return false;
	}
	if (in && r.in_len != in_len)
	{
		snprintf(err, err_size, "the unit gave %zu bytes of %zu", r.in_len, in_len);
		return false;
	}
	return true;
}

static void cdb_of(uint8_t cdb[6], uint8_t op, int what, unsigned number)
{
	cdb[0] = op;
	cdb[1] = (uint8_t)what;
	cdb[2] = (uint8_t)(number >> 8);
	cdb[3] = (uint8_t)number;
	cdb[4] = 1;
	cdb[5] = 0;
}

static bool ready(const scremote_job_t *job, unsigned number, char *err, size_t err_size)
{
	if (number >= SCREMOTE_SAMPLES)
	{
		snprintf(err, err_size, "a sample is 0 to %u", SCREMOTE_SAMPLES - 1);
		return false;
	}
	if (!scemu_scsi_host(job->m))
	{
		snprintf(err, err_size, "the machine has no SCSI bus the host reaches");
		return false;
	}
	return host_placed(job, err, err_size);
}

bool scremote_receive(const scremote_job_t *job, unsigned number, scremote_sample_t *out, char *err, size_t err_size)
{
	memset(out, 0, sizeof(*out));
	if (!ready(job, number, err, err_size))
		return false;
	uint8_t cdb[6], head[HEADER + SCREMOTE_RECORD];
	cdb_of(cdb, RECEIVE, RECORD, number);
	if (!command(job, cdb, NULL, 0, head, sizeof(head), err, err_size))
		return false;
	memcpy(out->record, head + HEADER, SCREMOTE_RECORD);
	const uint32_t segments = scremote_record_segments(out->record);
	uint8_t *block = (uint8_t *)malloc(HEADER + SCREMOTE_SEGMENT);
	out->wave = (uint8_t *)malloc(segments ? (size_t)segments * SCREMOTE_SEGMENT : 1);
	if (!block || !out->wave)
	{
		free(block);
		scremote_free(out);
		snprintf(err, err_size, "out of memory");
		return false;
	}
	cdb_of(cdb, RECEIVE, BLOCK, number);
	for (uint32_t k = 0; k < segments; k++)
	{
		if (!command(job, cdb, NULL, 0, block, HEADER + SCREMOTE_SEGMENT, err, err_size))
		{
			free(block);
			scremote_free(out);
			return false;
		}
		memcpy(out->wave + (size_t)k * SCREMOTE_SEGMENT, block + HEADER, SCREMOTE_SEGMENT);
		out->segments = k + 1;
		if (job->progress)
			job->progress(job->user, k + 1, segments);
	}
	free(block);
	return true;
}

bool scremote_send(const scremote_job_t *job, unsigned number, const scremote_sample_t *in, char *err, size_t err_size)
{
	if (!ready(job, number, err, err_size))
		return false;
	const uint32_t segments = scremote_record_segments(in->record);
	if (in->segments != segments)
	{
		snprintf(err, err_size, "the record's length is %u segments, the wave %u", segments, in->segments);
		return false;
	}
	uint8_t cdb[6], head[HEADER + SCREMOTE_RECORD] = { 0 };
	head[0] = (uint8_t)(number >> 8);
	head[1] = (uint8_t)number;
	head[7] = SCREMOTE_RECORD;
	memcpy(head + HEADER, in->record, SCREMOTE_RECORD);
	cdb_of(cdb, SEND, RECORD, number);
	if (!command(job, cdb, head, sizeof(head), NULL, 0, err, err_size))
		return false;
	uint8_t *block = (uint8_t *)malloc(HEADER + SCREMOTE_SEGMENT);
	if (!block)
	{
		snprintf(err, err_size, "out of memory");
		return false;
	}
	cdb_of(cdb, SEND, BLOCK, number);
	bool ok = true;
	for (uint32_t k = 0; ok && k < segments; k++)
	{
		memset(block, 0, HEADER);
		block[0] = (uint8_t)(k >> 8);
		block[1] = (uint8_t)k;
		block[2] = (uint8_t)(segments >> 8);
		block[3] = (uint8_t)segments;
		block[6] = (uint8_t)(SCREMOTE_SEGMENT >> 8);
		block[7] = (uint8_t)SCREMOTE_SEGMENT;
		memcpy(block + HEADER, in->wave + (size_t)k * SCREMOTE_SEGMENT, SCREMOTE_SEGMENT);
		ok = command(job, cdb, block, HEADER + SCREMOTE_SEGMENT, NULL, 0, err, err_size);
		if (ok && job->progress)
			job->progress(job->user, k + 1, segments);
	}
	free(block);
	return ok;
}

}
