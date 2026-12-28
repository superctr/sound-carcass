#ifndef SCEMU_BOARD_S7_SHARED_H
#define SCEMU_BOARD_S7_SHARED_H

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "scemu/scemu.h"
#include "core/media.h"
#include "core/state.h"
#include "periph/ee93c46.h"
#include "periph/scsi_disks.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"

namespace scemu::board
{

/* What the S-7xx samplers' boards share: the ROM they start from, the SCSI units on their MB89352, their panels' key
 * matrix and dial, the 93C46 as battery memory, and their wave memory in the state stream. */

#define S7_SCSI_UNITS 7
#define S7_WAVE_PAGE_WORDS 2048u
#define S7_DIAL_IDLE_READS 4
#define S7_SWAP_SECONDS 1u
/* the wave space from here on: the voice chip's own word addresses, as its voices fetch them */
#define S7_WAVE_AS_CHIP 0x80000000u

//! The ROM the CPU starts from: the program ROM where one is given, else the boot ROM.
inline const void *s7_boot_rom(const scemu_roms_t *roms, size_t *size)
{
	*size = roms->program_rom ? roms->program_rom_size : roms->boot_rom_size;
	return roms->program_rom ? roms->program_rom : roms->boot_rom;
}

//! A register's word with the bytes under `mask` written.
inline uint16_t s7_merge(uint16_t old, uint16_t data, uint16_t mask)
{
	return (uint16_t)((old & ~mask) | (data & mask));
}

//! A display's dots as one hash, to tell when it has settled.
inline uint32_t s7_dots_hash(const uint8_t *dots, size_t count)
{
	uint32_t h = 0x811c9dc5u;
	for (size_t n = 0; n < count; n++)
		h = (h ^ dots[n]) * 0x01000193u;
	return h;
}

//! A key of the panel's matrix: its row (or column) and bit.
struct S7Key
{
	scemu_button_t button;
	uint8_t row;
	uint8_t bit;
};

//! A key pressed or released in the matrix's rows.
template <size_t N>
inline void s7_press(const S7Key (&keys)[N], uint8_t *rows, scemu_button_t button, bool down)
{
	for (size_t n = 0; n < N; n++)
		if (keys[n].button == button)
		{
			const uint8_t m = (uint8_t)(1u << keys[n].bit);
			rows[keys[n].row] = down ? (uint8_t)(rows[keys[n].row] | m) : (uint8_t)(rows[keys[n].row] & ~m);
		}
}

//! The panel's dial as its gate array is read: a detent's code, then idle reads before the next.
struct S7Dial
{
	int32_t pending;
	uint8_t idle;

	uint8_t read(uint8_t up, uint8_t down)
	{
		if (idle)
		{
			idle--;
			return 0;
		}
		if (!pending)
			return 0;
		const bool turned_up = pending > 0;
		pending += turned_up ? -1 : 1;
		idle = S7_DIAL_IDLE_READS;
		return turned_up ? up : down;
	}
};

//! The boot ROM asking for a system disk, told by what it does there: it reads the drive's lines over and over, up to
//! 1.7 s apart, and nothing from a disk, neither the drive's motor started nor a SCSI unit spoken to.
struct S7DiskWait
{
	static constexpr unsigned GAP_SECONDS = 2;

	uint64_t since;
	uint64_t last;

	//! Power-on, or a disk read.
	void reset() { since = last = 0; }
	//! The drive's lines read at `frame`.
	void sensed(uint64_t frame, uint32_t rate)
	{
		if (!last || frame - last >= (uint64_t)rate * GAP_SECONDS)
			since = frame;
		last = frame;
	}
	//! Whether it has waited a second, and still does.
	bool holds(uint64_t frame, uint32_t rate) const
	{
		return last && last - since >= rate && frame - last < (uint64_t)rate * GAP_SECONDS;
	}
};

//! The 93C46 as the API's battery memory: its words, low byte first.
inline size_t s7_eeprom_get(const periph::Ee93c46 &eeprom, void *buffer, size_t size)
{
	if (size < 2 * periph::EE93C46_WORDS)
		return 0;
	uint8_t *p = static_cast<uint8_t *>(buffer);
	for (unsigned n = 0; n < periph::EE93C46_WORDS; n++)
	{
		p[2 * n] = (uint8_t)eeprom.data[n];
		p[2 * n + 1] = (uint8_t)(eeprom.data[n] >> 8);
	}
	return 2 * periph::EE93C46_WORDS;
}

inline bool s7_eeprom_set(periph::Ee93c46 &eeprom, const void *buffer, size_t size)
{
	if (size != 2 * periph::EE93C46_WORDS)
		return false;
	const uint8_t *p = static_cast<const uint8_t *>(buffer);
	for (unsigned n = 0; n < periph::EE93C46_WORDS; n++)
		eeprom.data[n] = (uint16_t)(p[2 * n] | (p[2 * n + 1] << 8));
	return true;
}

inline bool s7_wave_page_clear(const uint16_t *page)
{
	for (uint32_t n = 0; n < S7_WAVE_PAGE_WORDS; n++)
		if (page[n])
			return false;
	return true;
}

//! Wave memory into the state stream: the count of pages holding anything, then each with its number.
inline void s7_put_wave(core::StateWriter *w, const uint16_t *words, uint32_t count)
{
	const uint32_t pages = count / S7_WAVE_PAGE_WORDS;
	uint32_t used = 0;
	for (uint32_t p = 0; p < pages; p++)
		used += !s7_wave_page_clear(words + (size_t)p * S7_WAVE_PAGE_WORDS);
	w->put32(used);
	for (uint32_t p = 0; p < pages; p++)
	{
		const uint16_t *page = words + (size_t)p * S7_WAVE_PAGE_WORDS;
		if (s7_wave_page_clear(page))
			continue;
		w->put32(p);
		for (uint32_t n = 0; n < S7_WAVE_PAGE_WORDS; n++)
			w->put16(page[n]);
	}
}

//! Wave memory from the state stream, the pages not in it cleared.
inline void s7_get_wave(core::StateReader *r, uint16_t *words, uint32_t count)
{
	const uint32_t pages = count / S7_WAVE_PAGE_WORDS;
	if (count)
		memset(words, 0, (size_t)count * sizeof(uint16_t));
	const uint32_t used = r->get32();
	for (uint32_t n = 0; n < used && r->ok; n++)
	{
		const uint32_t p = r->get32();
		if (p >= pages)
		{
			r->ok = false;
			return;
		}
		uint16_t *page = words + (size_t)p * S7_WAVE_PAGE_WORDS;
		for (uint32_t c = 0; c < S7_WAVE_PAGE_WORDS; c++)
			page[c] = r->get16();
	}
}

//! The SCSI units on the MB89352's bus: a target for each ID, and which of them are there.
class S7Scsi
{
public:
	void init()
	{
		for (int id = 0; id < S7_SCSI_UNITS; id++)
			unit[id].init(periph::ScsiTarget::Kind::DISK);
	}

	void reset()
	{
		for (int id = 0; id < S7_SCSI_UNITS; id++)
		{
			unit[id].reset();
			unit[id].stopped = false;
		}
	}

	//! A unit taken off the bus (SCEMU_MEDIUM_NONE), or put on it with its medium, a CD-ROM drive at `speed` answering
	//! to `identity` where one is given, a removable disk drive as the drive of its kind.
	const char *set(periph::Mb89352 &spc, int id, scemu_medium_kind_t medium, const core::Media *media, unsigned speed,
	                const char *identity)
	{
		if (id < 0 || id >= S7_SCSI_UNITS)
			return "a SCSI unit's ID is 0 to 6";
		periph::ScsiTarget *t = &unit[id];
		const periph::ScsiTarget::Kind kind = medium == SCEMU_MEDIUM_CDROM ? periph::ScsiTarget::Kind::CDROM : periph::ScsiTarget::Kind::DISK;
		const periph::ScsiDrive *drive = medium == SCEMU_MEDIUM_MO ? &periph::SONY_SMO_C501 : medium == SCEMU_MEDIUM_SYQUEST ? &periph::SYQUEST : nullptr;
		if (medium == SCEMU_MEDIUM_NONE)
		{
			spc.attach((unsigned)id, nullptr);
			present[id] = false;
			t->init(kind);
			return nullptr;
		}
		const bool fresh = !present[id] || t->kind != kind || (kind == periph::ScsiTarget::Kind::DISK && t->drive != drive);
		if (fresh)
		{
			spc.attach((unsigned)id, nullptr);
			t->init(kind);
			t->set_speed(speed);
			if (drive)
				t->set_drive(drive);
		}
		const char *why = t->insert(media, !fresh);
		if (why)
			return why;
		present[id] = true;
		if (identity && kind == periph::ScsiTarget::Kind::CDROM)
			t->set_identity(identity);
		spc.attach((unsigned)id, t);
		return nullptr;
	}

	periph::ScsiTarget *cd_drive(int drive)
	{
		return drive < S7_SCSI_UNITS && present[drive] && unit[drive].kind == periph::ScsiTarget::Kind::CDROM ? &unit[drive] : nullptr;
	}

	scemu_medium_kind_t medium(int drive) const
	{
		if (drive < 0 || drive >= S7_SCSI_UNITS || !present[drive])
			return SCEMU_MEDIUM_NONE;
		const periph::ScsiTarget &t = unit[drive];
		return t.kind == periph::ScsiTarget::Kind::CDROM ? SCEMU_MEDIUM_CDROM
		       : t.drive == &periph::SONY_SMO_C501        ? SCEMU_MEDIUM_MO
		       : t.drive == &periph::SYQUEST              ? SCEMU_MEDIUM_SYQUEST
		                                                  : SCEMU_MEDIUM_DISK;
	}

	void set_cd_speed(int drive, unsigned speed)
	{
		if (drive >= 0 && drive < S7_SCSI_UNITS)
			unit[drive].set_speed(speed);
	}

	void state(core::StateRegistry *reg)
	{
		for (int id = 0; id < S7_SCSI_UNITS; id++)
		{
			reg->chunk("SCS", id);
			unit[id].state(reg);
		}
		reg->after_load(restored, this);
	}

	static bool restored(void *user)
	{
		for (periph::ScsiTarget &t : static_cast<S7Scsi *>(user)->unit)
			t.restored();
		return true;
	}

	periph::ScsiTarget unit[S7_SCSI_UNITS]{};
	bool present[S7_SCSI_UNITS] = {};
};

}

#endif
