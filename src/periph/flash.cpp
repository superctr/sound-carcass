#include <type_traits>
#include <cstring>
#include "periph/flash.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int STATUS_READY = 0x80;
constexpr int STATUS_PROGRAM_ERROR = 0x10;

static_assert(std::is_standard_layout_v<Flash> && std::is_trivially_copyable_v<Flash>, "the chip is plain data");
using namespace scemu::core;


void Flash::init(uint8_t *array, uint32_t bytes, uint16_t id)
{
	*this = Flash{};
	data = array;
	size = bytes;
	device = id;
	status = STATUS_READY;
	family = FLASH_SHARP;
	manufacturer = FLASH_MANUFACTURER;
}

void Flash::init_amd(uint8_t *array, uint32_t bytes, uint16_t maker, uint16_t id)
{
	init(array, bytes, id);
	family = FLASH_AMD;
	manufacturer = maker;
}

void Flash::init_28f010(uint8_t *array, uint32_t bytes)
{
	init(array, bytes, FLASH_28F010);
	family = FLASH_I28F010;
	manufacturer = FLASH_INTEL;
	status = 0;
}

void Flash::set_parameter_blocks(uint32_t end)
{
	parameter_end = end;
}

void Flash::reset()
{
	if (family == FLASH_I28F010)
		return;
	mode = FLASH_READ_ARRAY;
	pending = 0;
	status = family == FLASH_I28F010 ? 0 : STATUS_READY;
	erased = false;
	bypass = false;
	busy_ns = 0;
	vid = false;
	protecting = false;
}

static uint16_t array_word(const Flash *f, uint32_t offset)
{
	return (f->data[offset] << 8) | f->data[offset + 1];
}

static uint16_t amd_read(Flash *f, uint32_t offset);
static void amd_write(Flash *f, uint32_t offset, uint16_t data);

uint16_t Flash::read(uint32_t offset)
{
	offset &= size - 1;
	offset &= ~1u;
	if (family == FLASH_AMD)
		return amd_read(this, offset);
	switch (mode)
	{
	case FLASH_READ_ID:
		if (offset == 0)
			return FLASH_MANUFACTURER;
		if (offset == 2)
			return device;
		return 0;
	case FLASH_READ_STATUS:
		return status;
	default:
		return array_word(this, offset);
	}
}

void Flash::write(uint32_t offset, uint16_t value)
{
	offset &= size - 1;
	offset &= ~1u;
	if (family == FLASH_AMD)
	{
		amd_write(this, offset, value);
		return;
	}
	const uint8_t command = value;
	const uint8_t prior = pending;
	pending = 0;

	switch (prior)
	{
	case 0x40:
		data[offset] &= value >> 8;
		data[offset + 1] &= value;
		if (data[offset] != (uint8_t)(value >> 8) || data[offset + 1] != (uint8_t)value)
			status |= STATUS_PROGRAM_ERROR;
		mode = FLASH_READ_STATUS;
		return;
	case 0x20:
		if (command == 0xd0)
		{
			if (offset < parameter_end)
				memset(data + (offset & ~(FLASH_PARAMETER_BLOCK_SIZE - 1)), 0xff, FLASH_PARAMETER_BLOCK_SIZE);
			else
				memset(data + (offset & ~(FLASH_BLOCK_SIZE - 1)), 0xff, FLASH_BLOCK_SIZE);
			erased = true;
			mode = FLASH_READ_STATUS;
			return;
		}
		break;
	case 0x60:
		if (command == 0xd0 || command == 0x01)
		{
			mode = FLASH_READ_STATUS;
			return;
		}
		break;
	default:
		break;
	}

	switch (command)
	{
	case 0xff: mode = FLASH_READ_ARRAY; break;
	case 0x90: mode = FLASH_READ_ID; break;
	case 0x70: mode = FLASH_READ_STATUS; break;
	case 0x50: status = STATUS_READY; mode = FLASH_READ_STATUS; break;
	case 0x40: case 0x10: pending = 0x40; break;
	case 0x20: pending = 0x20; break;
	case 0x60: pending = 0x60; break;
	case 0xb0: case 0xd0: mode = FLASH_READ_STATUS; break;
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

constexpr int AMD_DQ7 = 0x80;
constexpr int AMD_DQ6 = 0x40;
constexpr int AMD_DQ3 = 0x08;
constexpr int AMD_DQ2 = 0x04;

/* MAME's erase times */
constexpr unsigned long long AMD_SECTOR_ERASE_NS = 1000000000ull;
constexpr unsigned long long AMD_PARAMETER_ERASE_NS = 250000000ull;
constexpr unsigned long long AMD_CHIP_ERASE_NS = 16000000000ull;

static unsigned sector_of(const Flash *f, uint32_t offset)
{
	if (offset < f->parameter_end)
		return offset / FLASH_PARAMETER_BLOCK_SIZE;
	return f->parameter_end / FLASH_PARAMETER_BLOCK_SIZE + (offset - f->parameter_end) / FLASH_BLOCK_SIZE;
}

bool Flash::sector_protected(uint32_t offset) const
{
	const unsigned sector = sector_of(this, offset & (size - 1));
	return sector < 128 && ((protect[sector >> 6] >> (sector & 63)) & 1);
}

/* a protected sector takes no program or erase but while RESET# is at the high voltage */
static bool locked(const Flash *f, uint32_t offset)
{
	return !f->vid && f->sector_protected(offset);
}

void Flash::set_vid(bool high)
{
	vid = high;
	if (!high)
		protecting = false;
}

static uint16_t amd_read(Flash *f, uint32_t offset)
{
	switch (f->mode)
	{
	case FLASH_READ_ID:
		switch ((offset >> 1) & 0xff)
		{
		case 0: return f->manufacturer;
		case 1: return f->device;
		case 2: return f->sector_protected(offset);
		default: return 0;
		}
	case FLASH_READ_PROTECT:
		return f->sector_protected(offset);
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
static void amd_erase_chip(Flash *f)
{
	for (uint32_t at = 0; at < f->size;)
	{
		const uint32_t size = at < f->parameter_end ? FLASH_PARAMETER_BLOCK_SIZE : FLASH_BLOCK_SIZE;
		if (!locked(f, at))
			memset(f->data + at, 0xff, size);
		at += size;
	}
}

static void amd_erase(Flash *f, uint32_t start, uint32_t size, uint64_t ns)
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
static bool amd_protect_cycle(Flash *f, uint32_t offset, uint8_t command)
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

static void amd_write(Flash *f, uint32_t offset, uint16_t data)
{
	if (f->busy_ns)
		return;

	const uint32_t word = (offset >> 1) & 0x7ff;
	const uint8_t command = data;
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
			f->data[offset] &= data >> 8;
			f->data[offset + 1] &= data;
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

bool Flash::advance(uint64_t ns)
{
	if (!busy_ns)
		return false;
	if (ns < busy_ns)
	{
		busy_ns -= ns;
		return false;
	}
	busy_ns = 0;
	status = STATUS_READY;
	mode = FLASH_READ_ARRAY;
	return true;
}

/* ---------------------------------------------------------------- the 28F010 */

/* `pending` holds the set-up command a data cycle completes, `status` the FF cycles counted toward a reset */
/* the 28F010's command states, in `pending` */
enum
{
	I28_READ, I28_ID, I28_ERASE_SETUP, I28_ERASE, I28_ERASE_VERIFY, I28_PROGRAM_SETUP, I28_PROGRAM, I28_PROGRAM_VERIFY
};

static void i28_enter(Flash *f, uint8_t state)
{
	f->pending = state;
	f->mode = state == I28_READ ? FLASH_READ_ARRAY : FLASH_READ_STATUS;
}

uint8_t Flash::read8(uint32_t offset) const
{
	offset &= size - 1;
	switch (pending)
	{
	case I28_READ: return data[offset];
	case I28_ID: return offset == 0 ? (uint8_t)manufacturer : offset == 1 ? (uint8_t)device : 0;
	case I28_ERASE_VERIFY:
	case I28_PROGRAM_VERIFY: return data[latch];
	default: return 0;
	}
}

void Flash::write8(uint32_t offset, uint8_t value)
{
	offset &= size - 1;
	switch (pending)
	{
	case I28_ERASE_SETUP:
		if (value == 0x20)
		{
			memset(data, 0xff, size);
			erased = true;
			i28_enter(this, I28_ERASE);
		}
		else if (value == 0xff)
			i28_enter(this, I28_READ);
		return;
	case I28_ERASE:
		if (value == 0xa0)
		{
			latch = offset;
			i28_enter(this, I28_ERASE_VERIFY);
		}
		return;
	case I28_PROGRAM_SETUP:
		latch = offset;
		data[offset] &= value;
		i28_enter(this, I28_PROGRAM);
		return;
	case I28_PROGRAM:
		if (value == 0xc0)
			i28_enter(this, I28_PROGRAM_VERIFY);
		else if (value == 0xff)
			i28_enter(this, I28_READ);
		return;
	default:
		break;
	}
	switch (value)
	{
	case 0x00: case 0xff: i28_enter(this, I28_READ); break;
	case 0x80: case 0x90: i28_enter(this, I28_ID); break;
	case 0x20: i28_enter(this, I28_ERASE_SETUP); break;
	case 0xa0: latch = offset; i28_enter(this, I28_ERASE_VERIFY); break;
	case 0x40: i28_enter(this, I28_PROGRAM_SETUP); break;
	default: break;
	}
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	Flash *f = static_cast<Flash *>(user);
	f->erased = false;
	return true;
}

void Flash::state(StateRegistry *reg)
{
	reg->var(1, mode);
	reg->var(2, pending);
	reg->var(3, status);
	if (family == FLASH_AMD)
	{
		reg->flag(4, bypass);
		reg->var(5, busy_start);
		reg->var(6, busy_end);
		reg->var(7, busy_ns);
		reg->flag(state_hint(8), vid);
		reg->flag(state_hint(9), protecting);
		reg->block(state_hint(10), protect, 2);
	}
	if (family == FLASH_I28F010)
		reg->var(state_hint(11), latch);
	reg->after_load(state_restored, this);
}
}
