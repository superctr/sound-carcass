/* The machine's sample transfers for the editor, on a thread of their own: an S-760's samples by its Remote Mode and
 * the requests to an XV-5080's sample memory, both over the library's SCSI host, a job each, which runs the machine
 * itself, a millisecond at a time under its lock, so that the machine runs faster than it is heard while one is under
 * way; and frames the editor holds heard on the contents' player.
 *
 * Requests (scgui's, for the editor):
 *   samples-state                   { job: { kind, state: idle|busy|done|failed, done, total, file, error }, sounding:
 *                                   whether the contents' player plays }
 *   samples-remote receive|send N [ID]  an S-760's sample N (0-511) through its Remote Mode over the library's SCSI
 *                                   host, the unit at ID (7 when none is given), whole: received and kept for
 *                                   samples-remote-data, or sent, the lines after the first the record's 48 bytes and
 *                                   then its segments, in hex; the job's done and total count segments.  The unit is
 *                                   put in Remote Mode (and out of it) by the caller's DT1
 *   samples-remote-data             { number, segments, record, wave } in hex, the sample last received, or null
 *   samples-xv OP NUMBER OFFSET COUNT [ID]  one request to an XV-5080's sample memory over the library's SCSI host,
 *                                   the machine at ID (7 when none is given), its program one that answers it
 *                                   (xv_remote.h): the operation in hex, the header's number, offset and count, the
 *                                   line after the payload in hex; the answer kept for samples-xv-data
 *   samples-xv-data                 { op, code, number, counter, payload } (the payload in hex), the last answer, or null
 *   samples-hear RATE [FROM TO [loop]]\nHEX  mono 16-bit frames the caller holds (little-endian, in hex) heard on the
 *                                   contents' player, frames FROM to TO of them, or the loop FROM-TO, heard from half a
 *                                   second before it and gone round for some seconds; samples-stop lets it go
 *   samples-cancel                  the job under way ended after the command it is in
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_STORAGE_H
#define HOST_STORAGE_H

#include "host/contents.h"
#include "host/machine.h"

namespace scemu::host
{

typedef struct scsamples scsamples_t;

scsamples_t *scsamples_create(scmachine_t *mc, sccont_t *contents);
void scsamples_destroy(scsamples_t *s);
/* the job under way given up and waited for, before the machine is closed or made again */
void scsamples_stop(scsamples_t *s);
/* whether a job is asked for or under way */
bool scsamples_busy(scsamples_t *s);
/* a request above answered (malloc'd JSON), NULL for any other */
char *scsamples_request(scsamples_t *s, const char *request);

}

#endif
