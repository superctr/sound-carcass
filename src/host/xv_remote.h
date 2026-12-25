/* The XV-5080's sample memory over SCSI, the library's SCSI host the initiator, for a program that answers it as a
 * target: one request a SEND (`0A 00 LL LL LL 00`, a 16-byte header and its payload), its answer the next RECEIVE
 * (`08 00 LL LL LL 00`, a 16-byte header and the answer's payload).  The header is `XVRM`, the operation, a byte
 * (zero in a request, the answer's code), the number (big-endian 16 bits), the offset (32 bits: cells or entries; the
 * answer's change counter) and the count (32 bits; the answer's payload bytes).  The machine runs through `run`
 * meanwhile, as remote_mode.h's jobs run it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_XV_REMOTE_H
#define HOST_XV_REMOTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "host/remote_mode.h"

namespace scemu::host
{

#define SCXVREMOTE_HEADER 16u
/* a request's payload, and an answer's, at most */
#define SCXVREMOTE_PAYLOAD 65536u

/* the operations */
enum
{
	SCXVREMOTE_HELLO = 0x01,
	SCXVREMOTE_BEGIN = 0x02,
	SCXVREMOTE_END = 0x03,
	SCXVREMOTE_LIST = 0x10,
	SCXVREMOTE_READ_SAMPLE = 0x20,
	SCXVREMOTE_WRITE_SAMPLE = 0x21,
	SCXVREMOTE_READ_PARTIAL = 0x22,
	SCXVREMOTE_WRITE_PARTIAL = 0x23,
	SCXVREMOTE_MAKE_SAMPLE = 0x30,
	SCXVREMOTE_READ_WAVE = 0x31,
	SCXVREMOTE_WRITE_WAVE = 0x32,
	SCXVREMOTE_DROP_SAMPLE = 0x40,
	SCXVREMOTE_DROP_PARTIAL = 0x41,
	SCXVREMOTE_PURGE = 0x42
};

/* an answer: its header's fields and its payload (malloc'd, scxvremote_free's) */
typedef struct scxvremote_answer
{
	uint8_t op;
	uint8_t code;
	uint16_t number;
	uint32_t counter;
	uint32_t size;
	uint8_t *payload;
} scxvremote_answer_t;

/* one request and its answer, the machine at job->target (-1 for its factory 7); the host is put at the highest free
 * ID where it has none.  False with why where the bus or the target refused; a refusal of the machine's own is a code
 * in the answer */
bool scxvremote_request(const scremote_job_t *job, uint8_t op, unsigned number, uint32_t offset, uint32_t count,
                        const void *payload, size_t payload_len, scxvremote_answer_t *out, char *err, size_t err_size);
void scxvremote_free(scxvremote_answer_t *a);

}

#endif
