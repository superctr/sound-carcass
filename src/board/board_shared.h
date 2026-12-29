#ifndef SCEMU_BOARD_BOARD_SHARED_H
#define SCEMU_BOARD_BOARD_SHARED_H

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "board/board.h"
#include "periph/lcd.h"
#include "periph/wave_rom.h"
#include "core/midi_queue.h"
#include "cpu/sh2.h"

namespace scemu::board
{

//! Memory from malloc that a board holds, such as the copy WaveSet::take makes of a wave set, freed with free.
struct MallocFree
{
	void operator()(void *p) const { free(p); }
};
template <class T> using MallocPtr = std::unique_ptr<T, MallocFree>;

//! A DATA or MEMORY card of up to Max bytes, kept by the library: the card the board's bus reads and writes.
template <uint32_t Max>
class MemoryCard final : public DataCard
{
public:
	//! The sizes a card comes in, and what a set_data_card of another size answers.
	MemoryCard(const uint32_t *sizes, int count, const char *wrong_size)
		: sizes_(sizes), count_(count), wrong_size_(wrong_size)
	{
		memset(bytes, 0xff, sizeof(bytes));
	}

	const char *set_data_card(const void *image, size_t size, bool protect) override
	{
		if (image && !fits(size))
			return wrong_size_;
		memset(bytes, 0xff, sizeof(bytes));
		this->size = image ? (uint32_t)size : 0;
		write_protected = image && protect;
		if (image)
			memcpy(bytes, image, size);
		return nullptr;
	}
	void set_data_card_protect(bool protect) override { write_protected = size && protect; }
	bool has_data_card() const override { return size != 0; }
	bool data_card_protected() const override { return write_protected; }
	uint32_t data_card_writes() const override { return writes; }
	size_t data_card_get(void *buffer, size_t space) const override
	{
		if (!buffer)
			return size;
		if (!size || space < size)
			return 0;
		memcpy(buffer, bytes, size);
		return size;
	}
	size_t data_card_read(size_t offset, void *buffer, size_t count) const override
	{
		if (offset >= size)
			return 0;
		const size_t n = count < size - offset ? count : size - offset;
		memcpy(buffer, bytes + offset, n);
		return n;
	}

	//! What the card's socket reads at an offset: the card's byte, or a floating bus without one.
	uint8_t read(uint32_t offset) const { return size ? bytes[offset & (size - 1)] : 0xff; }
	//! A write through the socket, kept where a card is in and not protected.
	void write(uint32_t offset, uint8_t data)
	{
		if (!size || write_protected)
			return;
		bytes[offset & (size - 1)] = data;
		writes++;
	}

	uint8_t bytes[Max];
	uint32_t size = 0;
	uint32_t writes = 0;
	bool write_protected = false;

	//! Whether a loaded state left the socket empty or with a card of a size there is.
	bool whole() const { return !size || fits(size); }

private:
	bool fits(size_t s) const
	{
		return std::find(sizes_, sizes_ + count_, s) != sizes_ + count_;
	}

	const uint32_t *sizes_;
	int count_;
	const char *wrong_size_;
};

//! The panel worked by hand, as a factory reset or a set-up walks it: time run, keys tapped, the display read.
class PanelScript
{
public:
	explicit PanelScript(Board &board) : board_(board) {}
	//! A panel whose text is read elsewhere than a character LCD: `shows` answers for it.
	PanelScript(Board &board, bool (*shows)(void *user, const char *text), void *user)
		: board_(board), shows_(shows), shows_user_(user)
	{
	}

	void run(double seconds)
	{
		const uint64_t end = board_.frame() + (uint64_t)(seconds * board_.sample_rate());
		while (board_.frame() < end)
			board_.run_frame();
	}

	//! A key pressed for 0.2 s and released for 0.6 s.
	void tap(scemu_button_t button)
	{
		board_.button(button, true);
		run(0.2);
		board_.button(button, false);
		run(0.6);
	}

	bool shows(const char *text)
	{
		if (shows_)
			return shows_(shows_user_, text);
		const scemu_lcd_t *lcd = board_.lcd();
		return lcd && periph::lcd_shows(lcd, text);
	}

	//! Until the display shows `text`, looking every 0.1 s; false when `seconds` pass first.
	bool wait_for(const char *text, double seconds)
	{
		const uint64_t end = board_.frame() + (uint64_t)(seconds * board_.sample_rate());
		while (!shows(text))
		{
			if (board_.frame() >= end)
				return false;
			run(0.1);
		}
		return true;
	}

private:
	Board &board_;
	bool (*shows_)(void *user, const char *text) = nullptr;
	void *shows_user_ = nullptr;
};

//! MIDI over an SH-2's serial ports: the queue the API fills, taken a byte at a time by a port's receiver while it
//! has room, and what the ports send, out to the host.
class Sh2Midi
{
public:
	void init(cpu::Sh2 *sh2, int ports, uint32_t rate)
	{
		cpu_ = sh2;
		queue.init(ports, rate);
	}

	void set_out(scemu_midi_out_fn fn, void *user)
	{
		out_ = fn;
		out_user_ = user;
	}

	//! The bytes due by `frame` at `rate`, every port's into SCI 0.
	void deliver(uint64_t frame, uint32_t rate)
	{
		queue.set_rate(rate);
		queue.deliver((uint32_t)frame, take_first, this);
	}

	//! A byte into SCI `channel`'s receiver; false while it still holds the last.
	bool receive(int channel, uint8_t byte)
	{
		if (cpu_->sci[channel].rx_pending)
			return false;
		cpu_->sci_rx(channel, byte);
		taken++;
		return true;
	}

	//! What a serial port sent, out to the host as MIDI port `port`.
	void send(int port, const uint8_t *bytes, size_t count) const
	{
		if (out_)
			out_(port, bytes, count, out_user_);
	}

	core::MidiQueue queue{};
	uint32_t taken = 0;                //!< bytes handed to a receiver, for a board that watches the line

private:
	static bool take_first(void *user, int port, uint8_t byte)
	{
		(void)port;
		return static_cast<Sh2Midi *>(user)->receive(cpu::SH2_SCI0, byte);
	}

	cpu::Sh2 *cpu_{};
	scemu_midi_out_fn out_{};
	void *out_user_{};
};

//! A wave set as the board reads it: the dump itself where it needs no work, else the board's own copy made from it.
class WaveImage
{
public:
	bool take(const periph::WaveSet *set, const scemu_roms_t *roms)
	{
		uint8_t *copy;
		data = set->take(roms, &copy);
		owned_.reset(copy);
		size = set->size;
		return data != nullptr;
	}

	const uint8_t *data = nullptr;
	size_t size = 0;

private:
	MallocPtr<uint8_t> owned_;
};

}

#endif
