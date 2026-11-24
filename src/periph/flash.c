#include <string.h>
#include "periph/flash.h"
#include "core/state.h"

#define STATUS_READY 0x80
#define STATUS_PROGRAM_ERROR 0x10

void flash_init(flash_t *f, uint8_t *data, uint32_t size, uint16_t device)
{
	memset(f, 0, sizeof(*f));
	f->data = data;
	f->size = size;
	f->device = device;
	f->status = STATUS_READY;
	f->family = FLASH_SHARP;
	f->manufacturer = FLASH_MANUFACTURER;
}

void flash_init_amd(flash_t *f, uint8_t *data, uint32_t size, uint16_t manufacturer, uint16_t device)
{
	flash_init(f, data, size, device);
	f->family = FLASH_AMD;
	f->manufacturer = manufacturer;
}

void flash_init_28f010(flash_t *f, uint8_t *data, uint32_t size)
{
	flash_init(f, data, size, FLASH_28F010);
	f->family = FLASH_I28F010;
	f->manufacturer = FLASH_INTEL;
	f->status = 0;
}

void flash_set_parameter_blocks(flash_t *f, uint32_t end)
{
	f->parameter_end = end;
}

void flash_reset(flash_t *f)
{
	f->mode = FLASH_READ_ARRAY;
	f->pending = 0;
	f->status = f->family == FLASH_I28F010 ? 0 : STATUS_READY;
	f->erased = false;
	f->bypass = false;
	f->busy_ns = 0;
	f->vid = false;
	f->protecting = false;
}

static uint16_t array_word(const flash_t *f, uint32_t offset)
{
	return (uint16_t)((f->data[offset] << 8) | f->data[offset + 1]);
}

static uint16_t amd_read(flash_t *f, uint32_t offset);
static void amd_write(flash_t *f, uint32_t offset, uint16_t data);

uint16_t flash_read(flash_t *f, uint32_t offset)
{
	offset &= f->size - 1;
	offset &= ~1u;
	if (f->family == FLASH_AMD)
		return amd_read(f, offset);
	switch (f->mode)
	{
	case FLASH_READ_ID:
		if (offset == 0)
			return FLASH_MANUFACTURER;
		if (offset == 2)
			return f->device;
		return 0;
	case FLASH_READ_STATUS:
		return f->status;
	default:
		return array_word(f, offset);
	}
}

void flash_write(flash_t *f, uint32_t offset, uint16_t data)
{
	offset &= f->size - 1;
	offset &= ~1u;
	if (f->family == FLASH_AMD)
	{
		amd_write(f, offset, data);
		return;
	}
	const uint8_t command = (uint8_t)data;
	const uint8_t pending = f->pending;
	f->pending = 0;

	switch (pending)
	{
	case 0x40:
		f->data[offset] &= (uint8_t)(data >> 8);
		f->data[offset + 1] &= (uint8_t)data;
		if (f->data[offset] != (uint8_t)(data >> 8) || f->data[offset + 1] != (uint8_t)data)
			f->status |= STATUS_PROGRAM_ERROR;
		f->mode = FLASH_READ_STATUS;
		return;
	case 0x20:
		if (command == 0xd0)
		{
			if (offset < f->parameter_end)
				memset(f->data + (offset & ~(FLASH_PARAMETER_BLOCK_SIZE - 1)), 0xff, FLASH_PARAMETER_BLOCK_SIZE);
			else
				memset(f->data + (offset & ~(FLASH_BLOCK_SIZE - 1)), 0xff, FLASH_BLOCK_SIZE);
			f->erased = true;
			f->mode = FLASH_READ_STATUS;
			return;
		}
		break;
	case 0x60:
		if (command == 0xd0 || command == 0x01)
		{
			f->mode = FLASH_READ_STATUS;
			return;
		}
		break;
	default:
		break;
	}

	switch (command)
	{
	case 0xff: f->mode = FLASH_READ_ARRAY; break;
	case 0x90: f->mode = FLASH_READ_ID; break;
	case 0x70: f->mode = FLASH_READ_STATUS; break;
	case 0x50: f->status = STATUS_READY; f->mode = FLASH_READ_STATUS; break;
	case 0x40: case 0x10: f->pending = 0x40; break;
	case 0x20: f->pending = 0x20; break;
	case 0x60: f->pending = 0x60; break;
	case 0xb0: case 0xd0: f->mode = FLASH_READ_STATUS; break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the AMD family */

/* the cycles after the first unlock, in `pending` */
enum
{
	AMD_IDLE,
	AMD_UNLOCK1,
	AMD_UNLOCK2,
	AMD_ERASE1,
	AMD_ERASE2,
	AMD_ERASE3,
	AMD_PROGRAM,
	AMD_BYPASS_RESET
};

#define AMD_DQ7 0x80
#define AMD_DQ6 0x40
#define AMD_DQ3 0x08
#define AMD_DQ2 0x04

/* MAME's erase times */
#define AMD_SECTOR_ERASE_NS 1000000000ull
#define AMD_PARAMETER_ERASE_NS 250000000ull
#define AMD_CHIP_ERASE_NS 16000000000ull

static unsigned sector_of(const flash_t *f, uint32_t offset)
{
	if (offset < f->parameter_end)
		return offset / FLASH_PARAMETER_BLOCK_SIZE;
	return f->parameter_end / FLASH_PARAMETER_BLOCK_SIZE + (offset - f->parameter_end) / FLASH_BLOCK_SIZE;
}

bool flash_protected(const flash_t *f, uint32_t offset)
{
	const unsigned sector = sector_of(f, offset & (f->size - 1));
	return sector < 128 && ((f->protect[sector >> 6] >> (sector & 63)) & 1);
}

/* a protected sector takes no program or erase but while RESET# is at the high voltage */
static bool locked(const flash_t *f, uint32_t offset)
{
	return !f->vid && flash_protected(f, offset);
}

void flash_set_vid(flash_t *f, bool vid)
{
	f->vid = vid;
	if (!vid)
		f->protecting = false;
}

static uint16_t amd_read(flash_t *f, uint32_t offset)
{
	switch (f->mode)
	{
	case FLASH_READ_ID:
		switch ((offset >> 1) & 0xff)
		{
		case 0: return f->manufacturer;
		case 1: return f->device;
		case 2: return flash_protected(f, offset);
		default: return 0;
		}
	case FLASH_READ_PROTECT:
		return flash_protected(f, offset);
	case FLASH_READ_STATUS:
		/* while an erase runs: DQ7 low, DQ6 and DQ2 toggling at every read inside what it erases */
		if (offset >= f->busy_start && offset < f->busy_end)
		{
			f->status ^= AMD_DQ6 | AMD_DQ2;
			return f->status;
		}
		return array_word(f, offset);
	default:
		return array_word(f, offset);
	}
}

/* a chip erase leaves the protected sectors as they were */
static void amd_erase_chip(flash_t *f)
{
	for (uint32_t at = 0; at < f->size;)
	{
		const uint32_t size = at < f->parameter_end ? FLASH_PARAMETER_BLOCK_SIZE : FLASH_BLOCK_SIZE;
		if (!locked(f, at))
			memset(f->data + at, 0xff, size);
		at += size;
	}
}

static void amd_erase(flash_t *f, uint32_t start, uint32_t size, uint64_t ns)
{
	if (size == f->size)
		amd_erase_chip(f);
	else
		memset(f->data + start, 0xff, size);
	f->erased = true;
	f->busy_start = start;
	f->busy_end = start + size;
	f->busy_ns = ns;
	f->status = AMD_DQ3;
	f->mode = FLASH_READ_STATUS;
}

/* the protect cycle under the high voltage: a first 60, then 60 at the sector's word 2 (A6 low) marks the sector and
 * 40 there reads its mark back */
static bool amd_protect_cycle(flash_t *f, uint32_t offset, uint8_t command)
{
	const uint32_t word = offset >> 1;
	if (!f->protecting)
	{
		if (command != 0x60)
			return false;
		f->protecting = true;
		return true;
	}
	switch (command)
	{
	case 0x60:
		if ((word & 0x43) == 0x02)
		{
			const unsigned sector = sector_of(f, offset);
			if (sector < 128)
				f->protect[sector >> 6] |= (uint64_t)1 << (sector & 63);
		}
		f->mode = FLASH_READ_ARRAY;
		return true;
	case 0x40:
		if ((word & 0x03) == 0x02)
			f->mode = FLASH_READ_PROTECT;
		return true;
	default:
		f->protecting = false;
		return false;
	}
}

static void amd_write(flash_t *f, uint32_t offset, uint16_t data)
{
	if (f->busy_ns)
		return;

	const uint32_t word = (offset >> 1) & 0x7ff;
	const uint8_t command = (uint8_t)data;
	const uint8_t pending = f->pending;
	f->pending = AMD_IDLE;

	switch (pending)
	{
	case AMD_UNLOCK1:
		if (word == 0x2aa && command == 0x55)
			f->pending = AMD_UNLOCK2;
		else
			f->mode = FLASH_READ_ARRAY;
		return;

	case AMD_UNLOCK2:
		f->mode = FLASH_READ_ARRAY;
		if (word != 0x555)
			return;
		switch (command)
		{
		case 0x90: f->mode = FLASH_READ_ID; break;
		case 0x80: f->pending = AMD_ERASE1; break;
		case 0xa0: f->pending = AMD_PROGRAM; break;
		case 0x20: f->bypass = true; break;
		default: break;
		}
		return;

	case AMD_ERASE1:
		if (word == 0x555 && command == 0xaa)
			f->pending = AMD_ERASE2;
		return;

	case AMD_ERASE2:
		if (word == 0x2aa && command == 0x55)
			f->pending = AMD_ERASE3;
		return;

	case AMD_ERASE3:
		if (word == 0x555 && command == 0x10)
			amd_erase(f, 0, f->size, AMD_CHIP_ERASE_NS);
		else if (command == 0x30)
		{
			if (locked(f, offset))
				f->mode = FLASH_READ_ARRAY;
			else if (offset < f->parameter_end)
				amd_erase(f, offset & ~(FLASH_PARAMETER_BLOCK_SIZE - 1), FLASH_PARAMETER_BLOCK_SIZE, AMD_PARAMETER_ERASE_NS);
			else
				amd_erase(f, offset & ~(FLASH_BLOCK_SIZE - 1), FLASH_BLOCK_SIZE, AMD_SECTOR_ERASE_NS);
		}
		return;

	case AMD_PROGRAM:
		if (!locked(f, offset))
		{
			f->data[offset] &= (uint8_t)(data >> 8);
			f->data[offset + 1] &= (uint8_t)data;
		}
		f->mode = FLASH_READ_ARRAY;
		return;

	case AMD_BYPASS_RESET:
		if (command == 0xf0 || command == 0x00)
		{
			f->bypass = false;
			f->mode = FLASH_READ_ARRAY;
		}
		else
			f->pending = AMD_BYPASS_RESET;
		return;

	default:
		break;
	}

	if (f->vid && !f->bypass && amd_protect_cycle(f, offset, command))
		return;

	switch (command)
	{
	case 0xf0: case 0xff: f->mode = FLASH_READ_ARRAY; break;
	case 0xaa:
		if (word == 0x555)
			f->pending = AMD_UNLOCK1;
		break;
	/* a bare 90 reads the identifier, as MAME's flash has it; in the bypass it starts the exit */
	case 0x90:
		if (f->bypass)
			f->pending = AMD_BYPASS_RESET;
		else
			f->mode = FLASH_READ_ID;
		break;
	case 0xa0:
		if (f->bypass)
			f->pending = AMD_PROGRAM;
		break;
	default: break;
	}
}

bool flash_advance(flash_t *f, uint64_t ns)
{
	if (!f->busy_ns)
		return false;
	if (ns < f->busy_ns)
	{
		f->busy_ns -= ns;
		return false;
	}
	f->busy_ns = 0;
	f->status = STATUS_READY;
	f->mode = FLASH_READ_ARRAY;
	return true;
}

/* ---------------------------------------------------------------- the 28F010 */

/* `pending` holds the set-up command a data cycle completes, `status` the FF cycles counted toward a reset */
uint8_t flash_read8(const flash_t *f, uint32_t offset)
{
	offset &= f->size - 1;
	if (f->mode == FLASH_READ_ID)
		return (uint8_t)((offset & 1) ? f->device : f->manufacturer);
	return f->data[offset];
}

void flash_write8(flash_t *f, uint32_t offset, uint8_t data)
{
	offset &= f->size - 1;
	const uint8_t pending = f->pending;
	f->pending = 0;
	if (pending == 0x40)
	{
		f->data[offset] &= data;
		f->mode = FLASH_READ_ARRAY;
		return;
	}
	if (pending == 0x20)
	{
		f->mode = FLASH_READ_ARRAY;
		if (data == 0x20)
		{
			memset(f->data, 0xff, f->size);
			f->erased = true;
			return;
		}
	}
	if (data != 0xff)
		f->status = 0;
	switch (data)
	{
	case 0x00: case 0xa0: case 0xc0: f->mode = FLASH_READ_ARRAY; break;
	case 0x90: f->mode = FLASH_READ_ID; break;
	case 0x20: case 0x40: f->pending = data; break;
	case 0xff:
		if (++f->status == 2)
		{
			f->mode = FLASH_READ_ARRAY;
			f->status = 0;
		}
		break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	flash_t *f = user;
	f->erased = false;
	return true;
}

void flash_state(flash_t *f, state_registry_t *reg)
{
	state_var(reg, 1, f->mode);
	state_var(reg, 2, f->pending);
	state_var(reg, 3, f->status);
	if (f->family == FLASH_AMD)
	{
		state_bool(reg, 4, f->bypass);
		state_var(reg, 5, f->busy_start);
		state_var(reg, 6, f->busy_end);
		state_var(reg, 7, f->busy_ns);
		state_bool(reg, STATE_HINT(8), f->vid);
		state_bool(reg, STATE_HINT(9), f->protecting);
		state_block(reg, STATE_HINT(10), f->protect, 2);
	}
	state_after_load(reg, state_restored, f);
}
