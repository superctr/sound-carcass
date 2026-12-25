/* The XV-5080's sample memory over SCSI: xv_remote.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/xv_remote.h"

namespace scemu::host
{

#define FACTORY_ID 7

enum { RECEIVE = 0x08, SEND = 0x0a };

void scxvremote_free(scxvremote_answer_t *a)
{
	free(a->payload);
	a->payload = NULL;
	a->size = 0;
}

static int target_of(const scremote_job_t *job)
{
	return job->target >= 0 ? job->target : FACTORY_ID;
}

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

static void cdb_of(uint8_t cdb[6], uint8_t op, size_t length)
{
	cdb[0] = op;
	cdb[1] = 0;
	cdb[2] = (uint8_t)(length >> 16);
	cdb[3] = (uint8_t)(length >> 8);
	cdb[4] = (uint8_t)length;
	cdb[5] = 0;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* the most of the machine's time a command given up is run on for, to its end */
#define FINISH_SECONDS 2.0

/* one command to its end: the data in's length kept, false with why */
static bool command(const scremote_job_t *job, uint8_t op, const void *out, size_t out_len, void *in, size_t in_cap,
                    size_t *in_len, char *err, size_t err_size)
{
	uint8_t cdb[6];
	cdb_of(cdb, op, op == SEND ? out_len : in_cap);
	if (!scemu_scsi_host_submit(job->m, target_of(job), cdb, 6, out, out_len, in, in_cap, SCEMU_SCSI_SENSE))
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
		snprintf(err, err_size, "no unit answers at SCSI ID %d", target_of(job));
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
		snprintf(err, err_size, "the unit refused the %s (status %d, sense key %d)", op == SEND ? "SEND" : "RECEIVE", r.status,
		         r.sense_len > 2 ? r.sense[2] & 15 : -1);
		return false;
	}
	if (in_len)
		*in_len = r.in_len;
	return true;
}

bool scxvremote_request(const scremote_job_t *job, uint8_t op, unsigned number, uint32_t offset, uint32_t count,
                        const void *payload, size_t payload_len, scxvremote_answer_t *out, char *err, size_t err_size)
{
	memset(out, 0, sizeof(*out));
	if (payload_len > SCXVREMOTE_PAYLOAD || number > 0xffff)
	{
		snprintf(err, err_size, payload_len > SCXVREMOTE_PAYLOAD ? "a payload is %u bytes at most" : "a number is 16 bits",
		         SCXVREMOTE_PAYLOAD);
		return false;
	}
	if (!scemu_scsi_host(job->m))
	{
		snprintf(err, err_size, "the machine has no SCSI bus the host reaches");
		return false;
	}
	if (!host_placed(job, err, err_size))
		return false;
	uint8_t *buffer = (uint8_t *)malloc(SCXVREMOTE_HEADER + SCXVREMOTE_PAYLOAD);
	if (!buffer)
	{
		snprintf(err, err_size, "out of memory");
		return false;
	}
	memcpy(buffer, "XVRM", 4);
	buffer[4] = op;
	buffer[5] = 0;
	buffer[6] = (uint8_t)(number >> 8);
	buffer[7] = (uint8_t)number;
	put32(buffer + 8, offset);
	put32(buffer + 12, count);
	if (payload_len)
		memcpy(buffer + SCXVREMOTE_HEADER, payload, payload_len);
	size_t got = 0;
	bool ok = command(job, SEND, buffer, SCXVREMOTE_HEADER + payload_len, NULL, 0, NULL, err, err_size)
	          && command(job, RECEIVE, NULL, 0, buffer, SCXVREMOTE_HEADER + SCXVREMOTE_PAYLOAD, &got, err, err_size);
	if (ok && (got < SCXVREMOTE_HEADER || memcmp(buffer, "XVRM", 4)))
	{
		snprintf(err, err_size, "the answer is not a header (%zu bytes)", got);
		ok = false;
	}
	if (ok)
	{
		out->op = buffer[4];
		out->code = buffer[5];
		out->number = (uint16_t)(buffer[6] << 8 | buffer[7]);
		out->counter = get32(buffer + 8);
		out->size = (uint32_t)(got - SCXVREMOTE_HEADER);
		out->payload = (uint8_t *)malloc(out->size ? out->size : 1);
		if (!out->payload)
		{
			snprintf(err, err_size, "out of memory");
			ok = false;
		}
		else
			memcpy(out->payload, buffer + SCXVREMOTE_HEADER, out->size);
	}
	free(buffer);
	return ok;
}

}
