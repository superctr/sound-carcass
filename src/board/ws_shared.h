#ifndef SCEMU_BOARD_WS_SHARED_H
#define SCEMU_BOARD_WS_SHARED_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <utility>
#include "scemu/scemu.h"
#include "board/board_shared.h"
#include "core/bus.h"
#include "core/state.h"
#include "cpu/h16.h"
#include "dsp/korg_df88.h"
#include "dsp/korg_mde.h"
#include "dsp/korg_tg88.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

/* What the Wavestation racks' boards share: the H16 at 10 MHz against the 31250 Hz frame, the battery memory, the
 * program ROM at 0 until the CPU first reaches its own place, the TG88's banks 8 to 11 as the wave ROMs fill them, the
 * PROG card on the high byte lane and the PCM card in the wave space, MIDI on ASCI0 a bit a frame, the four outputs. */

constexpr uint32_t WS_SAMPLE_RATE = 31250u;
constexpr uint32_t WS_CPU_CLOCK = 10000000u;
constexpr uint32_t WS_FRAME_CLOCKS = WS_CPU_CLOCK / WS_SAMPLE_RATE;
constexpr uint32_t WS_RAM_SIZE = 0x20000u;
constexpr uint32_t WS_BANK_WORDS = 0x100000u;
constexpr uint32_t WS_BOOT_FIRST = 0xc00000u;
constexpr uint32_t WS_BOOT_END = 0xc80000u;
constexpr uint32_t WS_ROM_BASE = 0xc00000u;
constexpr uint32_t WS_PROG_CARD_SIZE = 0x8000u;
constexpr uint32_t WS_PROG_CARD_WINDOW = 0x10000u;
constexpr uint32_t WS_SETTLE_SECONDS = 1u;
constexpr int32_t WS_WORD_SCALE = 16;            /* the converter's 20 bits in a word of 24 */

inline const uint32_t WS_PROG_CARD_SIZES[] = { WS_PROG_CARD_SIZE };
using WsProgCard = MemoryCard<WS_PROG_CARD_SIZE>;

/* the PROG card: its byte i at the window's base + 2i, on the high byte lane; the low lane reads 0 */
inline bool ws_prog_card_at(uint32_t address, uint32_t base)
{
	return address >= base && address < base + WS_PROG_CARD_WINDOW;
}

inline uint8_t ws_prog_card_read8(const WsProgCard &card, uint32_t address, uint32_t base)
{
	return address & 1 ? 0 : card.read((address - base) >> 1);
}

inline void ws_prog_card_write8(WsProgCard &card, uint32_t address, uint32_t base, uint8_t data)
{
	if (!(address & 1))
		card.write((address - base) >> 1, data);
}

inline void ws_prog_card_state(core::StateRegistry *reg, WsProgCard &card)
{
	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);
}

/* The TG88's wave space (the chip's bank number with bit 3 turned): banks 8 to 11 as the wave ROMs' sockets fill them,
 * a word an address, from two 8-bit chips' worth on the high lane in bank 8, a 16-bit pair in the first half of bank
 * 9, the EX's 8-bit half banks from the middle of bank 10 and its pair from the middle of bank 11; the PCM card's
 * words, low byte first, in a power of two of at least 256K repeated over its window (in those banks or banks of its
 * own); the rest reads 0. */
class WsWaves
{
public:
	static constexpr uint32_t FIRST = 8 * WS_BANK_WORDS;
	static constexpr uint32_t BANKS = 4;
	static constexpr uint32_t NARROW_WORDS = 0x100000u;
	static constexpr uint32_t WIDE_WORDS = 0x80000u;
	/* in the array, from bank 8 */
	static constexpr uint32_t BASE_NARROW = 0;
	static constexpr uint32_t BASE_WIDE = WS_BANK_WORDS;
	static constexpr uint32_t EX_NARROW = 2 * WS_BANK_WORDS + 0x80000u;
	static constexpr uint32_t EX_WIDE = 3 * WS_BANK_WORDS + 0x80000u;
	static constexpr uint32_t CARD_LEAST_WORDS = 0x40000u;

	/* the card's window: its first word (a bank's first), its size in words, and the largest card in bytes; `too_large`
	 * what a larger one is answered */
	bool init(uint32_t card_first, uint32_t card_window, size_t card_most, const char *too_large)
	{
		card_first_ = card_first;
		card_window_ = card_window;
		card_most_ = card_most;
		too_large_ = too_large;
		words.reset(new (std::nothrow) uint16_t[BANKS * WS_BANK_WORDS]());
		if (!words)
			return false;
		space.init(16, silent, this);
		space.map_memory(FIRST, BANKS * WS_BANK_WORDS, static_cast<const void *>(words.get()), 0);
		return true;
	}

	/* Sources on the wave bus over the second half of bank 9, where nothing else drives it: from its middle each
	 * quarter of the bank answers every word with one of `latches`, the first quarter the first.  While every latch is
	 * 0 the bank is read as memory, whose second half is 0; `inputs_heard` says which, when a latch has changed. */
	bool bus_inputs(const uint16_t *latches)
	{
		latches_ = latches;
		heard_ = false;
		space.unmap(FIRST);
		return space.map_memory(FIRST, WS_BANK_WORDS, static_cast<const void *>(words.get()), 0)
			&& space.map_memory(FIRST + WS_BANK_WORDS, WS_BANK_WORDS, static_cast<const void *>(words.get() + WS_BANK_WORDS), 0)
			&& space.map_memory(FIRST + 2 * WS_BANK_WORDS, (BANKS - 2) * WS_BANK_WORDS,
			                    static_cast<const void *>(words.get() + 2 * WS_BANK_WORDS), 0);
	}

	void inputs_heard(bool heard)
	{
		if (heard == heard_)
			return;
		heard_ = heard;
		space.unmap(FIRST + WS_BANK_WORDS);
		if (heard)
		{
			const core::Space::Region inputs = { FIRST + WS_BANK_WORDS, WS_BANK_WORDS, nullptr, 0, 16, nullptr, read_inputs, nullptr, this };
			space.map(&inputs);
		}
		else
			space.map_memory(FIRST + WS_BANK_WORDS, WS_BANK_WORDS, static_cast<const void *>(words.get() + WS_BANK_WORDS), 0);
	}

	/* 8-bit chips' bytes on the high lane, a word each */
	void narrow(uint32_t at, const uint8_t *bytes, uint32_t count)
	{
		for (uint32_t n = 0; n < count; n++)
			words[at + n] = (uint16_t)(bytes[n] << 8);
	}

	/* a 16-bit pair */
	void wide(uint32_t at, const uint8_t *low, const uint8_t *high, uint32_t count)
	{
		for (uint32_t n = 0; n < count; n++)
			words[at + n] = (uint16_t)(high[n] << 8 | low[n]);
	}

	/* a 16-bit chip whose image has its words low byte first */
	void wide(uint32_t at, const uint8_t *bytes, uint32_t count)
	{
		for (uint32_t n = 0; n < count; n++)
			words[at + n] = (uint16_t)(bytes[2 * n + 1] << 8 | bytes[2 * n]);
	}

	/* a PCM card's image, its 16-bit words low byte first, or none */
	const char *set_card(const void *image, size_t size)
	{
		if (image && (size < 0x40 || size > card_most_ || (size & 1)))
			return too_large_;
		uint32_t room = CARD_LEAST_WORDS;
		while (image && room < size / 2)
			room *= 2;
		/* the card's words repeated to fill a page of the space at least, so that the voices read them directly */
		const uint32_t held = inside() ? card_window_ : std::max(room, std::min(card_window_, WS_BANK_WORDS));
		uint16_t *window = words.get() + (card_first_ - FIRST);
		if (!inside())
		{
			space.unmap(card_first_);
			card_.reset();
			if (image)
			{
				card_.reset(new (std::nothrow) uint16_t[held]);
				if (!card_)
					return "out of memory";
			}
			window = card_.get();
		}
		else
			std::fill_n(window, card_window_, 0);
		card_in_ = image != nullptr;
		card_id_ = 0;
		if (!image)
			return nullptr;
		const uint8_t *bytes = static_cast<const uint8_t *>(image);
		for (uint32_t n = 0; n < held; n++)
		{
			const size_t at = 2 * (size_t)(n & (room - 1));
			window[n] = at < size ? (uint16_t)(bytes[at] | bytes[at + 1] << 8) : 0;
		}
		card_id_ = periph::wave_hash_add(periph::WAVE_ID_SEED, image, size);
		if (!inside())
			space.map_memory(card_first_, card_window_, static_cast<const void *>(card_.get()), held);
		return nullptr;
	}

	bool card() const { return card_in_; }
	/* the ROMs' id, with the card's where one is in */
	uint64_t id(uint64_t roms) const { return card_in_ ? periph::wave_hash_add(roms, &card_id_, sizeof(card_id_)) : roms; }

	core::Space space{};
	std::unique_ptr<uint16_t[]> words;

private:
	static uint32_t silent(void *user, uint32_t address)
	{
		(void)user, (void)address;
		return 0;
	}

	static uint32_t read_inputs(void *user, uint32_t address)
	{
		const WsWaves *w = static_cast<const WsWaves *>(user);
		const uint32_t offset = address - FIRST;
		return offset & WIDE_WORDS ? w->latches_[(offset >> 18) & 1] : w->words[offset];
	}

	bool inside() const { return card_first_ >= FIRST && card_first_ < FIRST + BANKS * WS_BANK_WORDS; }

	std::unique_ptr<uint16_t[]> card_;
	const uint16_t *latches_{};
	bool heard_{};
	uint32_t card_first_{}, card_window_{};
	size_t card_most_{};
	const char *too_large_{};
	bool card_in_{};
	uint64_t card_id_{};
};

/* MIDI on ASCI0: IN shifted onto RXD a bit a frame (a frame is a bit time at 31250 baud), the start bit first; OUT's
 * bits from TXD as they come, a start bit, eight data bits, the stop bit left with the line at rest */
struct WsMidi
{
	bool take(uint8_t byte)
	{
		if (in_bits)
			return false;
		in_shift = (uint16_t)(byte << 1 | 0x200);
		in_bits = 10;
		return true;
	}

	void frame(cpu::H16 &cpu)
	{
		if (!in_bits)
			return;
		cpu.set_rxd(0, in_shift & 1);
		in_shift >>= 1;
		in_bits--;
	}

	/* true with a byte whole in out_byte */
	bool out(bool level)
	{
		if (out_bits == 0)
		{
			if (!level)
			{
				out_bits = 1;
				out_byte = 0;
			}
			return false;
		}
		out_byte = (uint8_t)(out_byte | (level ? 1 : 0) << (out_bits - 1));
		if (++out_bits <= 8)
			return false;
		out_bits = 0;
		return true;
	}

	void reset() { *this = WsMidi{}; }
	bool whole() const { return in_bits <= 10 && out_bits <= 8; }

	uint16_t in_shift{};
	uint8_t in_bits{};
	uint8_t out_bits{};
	uint8_t out_byte{};
};

/* GLOBAL's settings an editor needs, over a memory the OS has filled: memory protect off, MIDI parameter changes taken
   (a blank SR's OS has them the other way); where they lie in RAM, for the OS whose program ROM has this hash */
struct WsMidiDefaults
{
	uint64_t os;
	uint32_t protect;
	uint32_t parameters;
};

/* the known OS's places, or none for a program ROM not among them */
inline const WsMidiDefaults *ws_midi_defaults_for(std::span<const WsMidiDefaults> known, const void *rom, size_t size)
{
	const uint64_t os = periph::wave_hash_add(periph::WAVE_ID_SEED, rom, size);
	for (const WsMidiDefaults &d : known)
		if (d.os == os)
			return &d;
	return nullptr;
}

inline void ws_midi_defaults(uint8_t *ram, const WsMidiDefaults *at)
{
	if (!at)
		return;
	ram[at->protect] = 0;
	ram[at->parameters] = 1;
}

/* the chips one frame, the DF88's buses B and C into the MDE's third and second inputs, and the MDE's four words
   through the mute to the jacks */
inline void ws_chips_frame(dsp::KorgTg88 &tg, dsp::KorgDf88 &df, dsp::KorgMde &mde, std::array<int32_t, 4> &out, bool muted)
{
	tg.run(1);
	df.run(tg.out, 1);
	std::swap(df.buses.word[1][0], df.buses.word[2][0]);
	mde.run(df.buses, 1);
	for (int n = 0; n < 4; n++)
		out[n] = muted ? 0 : mde.out.word[n][0] * WS_WORD_SCALE;
}

/* the debugger's view of the CPU's space: the RAM (the program ROM before the boot leaves it), the program ROM */
inline uint8_t ws_peek(const uint8_t *ram, const uint8_t *rom, uint32_t rom_size, bool booted, uint32_t address)
{
	if (address < WS_RAM_SIZE)
		return booted ? ram[address] : rom[address];
	if (address >= WS_ROM_BASE && address < WS_ROM_BASE + rom_size)
		return rom[address - WS_ROM_BASE];
	return 0;
}

}

#endif
