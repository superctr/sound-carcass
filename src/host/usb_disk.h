/* A storage function on a machine's USB port, as the front ends use it: its blocks read and written through the
 * library's host while the front end's own function runs the machine, and the whole as a synthfs io, so that the
 * drive's file system is read and written by synthfs as any image's is.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_USB_DISK_H
#define HOST_USB_DISK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"
#include "synthfs/synthfs.h"

namespace scemu::host
{

/* `run` runs the machine on a little (a few milliseconds of its time) and returns false to give the transfer up; a
 * job may take `max_runs` of them.  `moved` counts the blocks read and written, for a long copy's progress. */
typedef struct scusb_disk
{
	scemu_t *m;
	bool (*run)(void *user);
	void *user;
	uint32_t max_runs;
	uint32_t block_size;
	uint64_t blocks;
	uint64_t moved;
	uint8_t *block;
} scusb_disk_t;

/* runs the machine until the job under way ends: true where it is done */
bool scusb_wait(scemu_t *m, bool (*run)(void *user), void *user, uint32_t max_runs);
/* runs the machine until a storage function on the port is ready, up to max_runs */
bool scusb_wait_ready(scemu_t *m, bool (*run)(void *user), void *user, uint32_t max_runs);

/* the port's storage function, ready: false where there is none */
bool scusb_disk_open(scusb_disk_t *d, scemu_t *m, bool (*run)(void *user), void *user);
void scusb_disk_close(scusb_disk_t *d);
bool scusb_disk_read(scusb_disk_t *d, uint64_t block, uint32_t count, void *data);
bool scusb_disk_write(scusb_disk_t *d, uint64_t block, uint32_t count, const void *data);
/* the drive's bytes, READ CAPACITY's blocks of them, as synthfs reads and writes an image: a write of part of a
 * block reads the block first */
syfs_io scusb_disk_io(scusb_disk_t *d);
/* an eject, as a computer's before the cable is taken out */
bool scusb_disk_eject(scusb_disk_t *d);

}

#endif
