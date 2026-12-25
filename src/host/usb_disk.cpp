/* A storage function on a machine's USB port as the front ends use it: usb_disk.h.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdlib.h>
#include <string.h>
#include "host/usb_disk.h"

namespace scemu::host
{

/* a command of this many blocks at most, so that a long transfer's progress moves */
#define JOB_BLOCKS 1024u

bool scusb_wait(scemu_t *m, bool (*run)(void *user), void *user, uint32_t max_runs)
{
	for (uint32_t n = 0; n < max_runs && scemu_usb_job(m, NULL) == SCEMU_USB_BUSY; n++)
		if (!run(user))
		{
			scemu_usb_cancel(m);
			while (scemu_usb_job(m, NULL) == SCEMU_USB_BUSY && run(user))
				;
			break;
		}
	return scemu_usb_job(m, NULL) == SCEMU_USB_DONE;
}

bool scusb_wait_ready(scemu_t *m, bool (*run)(void *user), void *user, uint32_t max_runs)
{
	scemu_usb_function_t f;
	for (uint32_t n = 0; n < max_runs; n++)
	{
		if (scemu_usb_function(m, &f) && f.kind == SCEMU_USB_STORAGE && f.ready)
			return true;
		if (!run(user))
			return false;
	}
	return false;
}

bool scusb_disk_open(scusb_disk_t *d, scemu_t *m, bool (*run)(void *user), void *user)
{
	scemu_usb_function_t f;
	memset(d, 0, sizeof(*d));
	if (!scemu_usb_function(m, &f) || f.kind != SCEMU_USB_STORAGE || !f.ready || !f.block_size)
		return false;
	d->block = (uint8_t *)malloc(f.block_size);
	if (!d->block)
		return false;
	d->m = m;
	d->run = run;
	d->user = user;
	d->max_runs = 100000;
	d->block_size = f.block_size;
	d->blocks = f.blocks;
	return true;
}

void scusb_disk_close(scusb_disk_t *d)
{
	free(d->block);
	d->block = NULL;
}

static bool transfer(scusb_disk_t *d, uint64_t block, uint32_t count, uint8_t *in, const uint8_t *out)
{
	while (count)
	{
		const uint32_t n = count < JOB_BLOCKS ? count : JOB_BLOCKS;
		const bool started = in ? scemu_usb_storage_read(d->m, block, n, in) : scemu_usb_storage_write(d->m, block, n, out);
		if (!started || !scusb_wait(d->m, d->run, d->user, d->max_runs))
			return false;
		d->moved += n;
		block += n;
		count -= n;
		if (in)
			in += (size_t)n * d->block_size;
		else
			out += (size_t)n * d->block_size;
	}
	return true;
}

bool scusb_disk_read(scusb_disk_t *d, uint64_t block, uint32_t count, void *data)
{
	return transfer(d, block, count, (uint8_t *)data, NULL);
}

bool scusb_disk_write(scusb_disk_t *d, uint64_t block, uint32_t count, const void *data)
{
	return transfer(d, block, count, NULL, (const uint8_t *)data);
}

static size_t io_read(void *user, uint64_t offset, void *buf, size_t n)
{
	scusb_disk_t *d = (scusb_disk_t *)user;
	const uint64_t size = d->blocks * d->block_size;
	if (offset >= size)
		return 0;
	if (n > size - offset)
		n = (size_t)(size - offset);
	uint8_t *p = (uint8_t *)buf;
	size_t done = 0;
	while (done < n)
	{
		const uint64_t at = offset + done;
		const uint64_t block = at / d->block_size;
		const uint32_t within = (uint32_t)(at % d->block_size);
		if (!within && n - done >= d->block_size)
		{
			const uint32_t count = (uint32_t)((n - done) / d->block_size);
			if (!scusb_disk_read(d, block, count, p + done))
				return done;
			done += (size_t)count * d->block_size;
			continue;
		}
		if (!scusb_disk_read(d, block, 1, d->block))
			return done;
		size_t take = d->block_size - within;
		if (take > n - done)
			take = n - done;
		memcpy(p + done, d->block + within, take);
		done += take;
	}
	return done;
}

static size_t io_write(void *user, uint64_t offset, const void *buf, size_t n)
{
	scusb_disk_t *d = (scusb_disk_t *)user;
	const uint64_t size = d->blocks * d->block_size;
	if (offset >= size || n > size - offset)
		return 0;
	const uint8_t *p = (const uint8_t *)buf;
	size_t done = 0;
	while (done < n)
	{
		const uint64_t at = offset + done;
		const uint64_t block = at / d->block_size;
		const uint32_t within = (uint32_t)(at % d->block_size);
		if (!within && n - done >= d->block_size)
		{
			const uint32_t count = (uint32_t)((n - done) / d->block_size);
			if (!scusb_disk_write(d, block, count, p + done))
				return done;
			done += (size_t)count * d->block_size;
			continue;
		}
		size_t take = d->block_size - within;
		if (take > n - done)
			take = n - done;
		if (!scusb_disk_read(d, block, 1, d->block))
			return done;
		memcpy(d->block + within, p + done, take);
		if (!scusb_disk_write(d, block, 1, d->block))
			return done;
		done += take;
	}
	return done;
}

syfs_io scusb_disk_io(scusb_disk_t *d)
{
	syfs_io io = { d, io_read, io_write, d->blocks * d->block_size, NULL, NULL };
	return io;
}

bool scusb_disk_eject(scusb_disk_t *d)
{
	return scemu_usb_storage_eject(d->m) && scusb_wait(d->m, d->run, d->user, d->max_runs);
}

}
