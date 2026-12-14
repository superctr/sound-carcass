#ifndef SCEMU_IDLE_H
#define SCEMU_IDLE_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace scemu::core
{

/* A loop that only an event can end, found while it runs and skipped in whole turns.
 *
 * The probe: a core arms it where a wait may begin and then runs one instruction at a time through its
 * interpreter, telling the probe of every access to memory before it is made (access: the host bytes where
 * it is plain memory, nullptr where it is not), of every event that may change what the CPU sees (sync),
 * and, at each instruction a transfer of control lands on, of its pc and registers (visit).  A pc that comes
 * round again with the same registers, every byte the turn between wrote back as it was, nothing but plain
 * memory reached and no event, closes a turn that is a fixed point: every turn after it is the same until
 * the next event.
 *
 * The watch: the turn found is kept, its pc, its registers, its length and the bytes of writable memory it
 * reached, as they were when it began.  Whenever the CPU is at that pc again with those registers and those
 * bytes (check), it is in the same fixed point.  Either way the core adds the whole turns that end before
 * its next event to its time (turns). */
class IdleProbe
{
public:
	static constexpr int RECORDS = 64;
	static constexpr size_t REGS = 320;
	/* instructions and accesses to writable memory a probe allows before it gives up */
	static constexpr int STEPS = 256;
	static constexpr int ACCESSES = 512;
	/* the times a pc may come round with other registers, a loop that counts, before the probe gives up */
	static constexpr int AGAIN = 16;
	/* the bytes a watched turn may reach */
	static constexpr int BYTES = 1024;
	/* checks with other registers, running, that end a watch */
	static constexpr int OTHERS = 2;
	/* checks a watch is judged over */
	static constexpr int VERDICT = 64;
	/* arms passed over after failed probes, at most */
	static constexpr unsigned BACKOFF = 1023;

	struct Turn
	{
		uint64_t cycles;
		uint64_t count;
	};

	IdleProbe()
		: regs_(new uint8_t[RECORDS * REGS]), log_(new Access[ACCESSES]), seen_(new Byte[SEEN]),
		  watch_(new Byte[BYTES]), watch_regs_(new uint8_t[REGS])
	{
	}

	/* a probe never begins until the board asks for it */
	void enable() { enabled_ = true; }

	bool on() const { return active_; }
	bool watching() const { return watching_; }
	uint32_t watch_pc() const { return watch_pc_; }
	/* the watched turn's length: a check is worth making only with more than that to the next event */
	uint64_t watch_len() const { return watch_turn_.cycles; }

	/* a probe begins, unless failures have it pass this one over; force begins one regardless */
	void arm(bool force = false)
	{
		if (active_ || !enabled_)
			return;
		if (pass_ && !force)
		{
			pass_--;
			return;
		}
		active_ = true;
		used_ = 0;
		logged_ = 0;
		steps_ = 0;
	}

	/* the probe ends without a turn: given up, which backs off, or cut short */
	void fail()
	{
		active_ = false;
		backoff_ = backoff_ * 2 + 1 > BACKOFF ? BACKOFF : backoff_ * 2 + 1;
		pass_ = backoff_;
	}
	void stop() { active_ = false; }
	/* the probe met what it cannot follow */
	void opaque() { fail(); }
	void unwatch() { watching_ = false; }

	/* an access while probing, before it is made: p the bytes in plain memory, nullptr where it reaches
	 * anything else; writable whether memory there can change */
	void access(const uint8_t *p, int width, bool writable)
	{
		if (!p)
		{
			fail();
			return;
		}
		if (!writable)
			return;
		if (logged_ == ACCESSES)
		{
			fail();
			return;
		}
		Access &a = log_[logged_++];
		a.p = p;
		a.width = (uint8_t)width;
		std::memcpy(a.bytes, p, width);
	}

	void sync()
	{
		used_ = 0;
		logged_ = 0;
	}

	/* one instruction run; false when the probe has run out */
	bool step()
	{
		if (++steps_ <= STEPS)
			return true;
		fail();
		return false;
	}

	/* true, the turn found and watched, when pc and regs close one; from the pc of the transfer that reached it */
	bool visit(uint32_t pc, uint32_t from, const void *regs, size_t size, uint64_t now, uint64_t count, Turn *turn)
	{
		for (int i = 0; i < used_; i++)
		{
			const Record &r = rec_[i];
			if (r.pc != pc || std::memcmp(regs_.get() + (size_t)i * REGS, regs, size))
				continue;
			if (now <= r.time)
				return false;
			if (!closes(r.logged))
			{
				rec_[i] = { pc, from - pc, logged_, now, count };
				return false;
			}
			turn->cycles = now - r.time;
			turn->count = count - r.count;
			const int w = once(i);
			at(rec_[w].logged);
			watch_pc_ = rec_[w].pc;
			watch_size_ = size;
			watch_turn_ = *turn;
			std::memcpy(watch_regs_.get(), regs_.get() + (size_t)w * REGS, size);
			watching_ = true;
			hits_ = misses_ = others_ = 0;
			active_ = false;
			return true;
		}
		int seen = 0;
		for (int i = 0; i < used_; i++)
			seen += rec_[i].pc == pc;
		if (seen >= AGAIN)
		{
			fail();
			return false;
		}
		if (used_ < RECORDS && size <= REGS)
		{
			rec_[used_] = { pc, from - pc, logged_, now, count };
			std::memcpy(regs_.get() + (size_t)used_ * REGS, regs, size);
			used_++;
		}
		return false;
	}

	/* the CPU at the watched pc: in the watched turn (match, the turn given), there from elsewhere with other
	 * registers (other), or with memory changed or other registers OTHERS times running (changed: the turn is
	 * to be found again) */
	enum class Check { match, other, changed };
	Check check(const void *regs, size_t size, Turn *turn)
	{
		if (size != watch_size_ || std::memcmp(watch_regs_.get(), regs, size))
		{
			return ++others_ >= OTHERS ? Check::changed : Check::other;
		}
		for (int i = 0; i < watch_bytes_; i++)
			if (*watch_[i].p != watch_[i].v)
				return Check::changed;
		others_ = 0;
		*turn = watch_turn_;
		return Check::match;
	}

	/* a check's turns skipped: false when the watch skips too seldom to pay for its checks */
	bool worth(uint64_t turns)
	{
		if (turns)
			hits_++;
		else
			misses_++;
		if (hits_ + misses_ < VERDICT)
			return true;
		const bool ok = misses_ <= 2 * hits_;
		hits_ = misses_ = 0;
		return ok;
	}

	/* the whole turns of len that end before an event room ahead */
	static uint64_t turns(uint64_t room, uint64_t len)
	{
		return room && len ? (room - 1) / len : 0;
	}

private:
	static constexpr int SEEN = 4096;

	struct Record
	{
		uint32_t pc;
		/* how far back the transfer that reached pc came from: small for a loop's own branch */
		uint32_t back;
		int logged;
		uint64_t time;
		uint64_t count;
	};

	struct Access
	{
		const uint8_t *p;
		uint8_t width;
		uint8_t bytes[8];
	};

	struct Byte
	{
		const uint8_t *p;
		uint8_t v;
	};

	/* of the records in the turn that record first begins, one whose pc the turn comes to once, reached by
	 * the shortest branch backwards: a loop's own */
	int once(int first) const
	{
		const uint64_t from = rec_[first].time;
		int found = first;
		uint32_t best = UINT32_MAX;
		for (int i = 0; i < used_; i++)
		{
			if (rec_[i].time < from || rec_[i].back >= best)
				continue;
			int n = 0;
			for (int k = 0; k < used_; k++)
				n += rec_[k].time >= from && rec_[k].pc == rec_[i].pc;
			if (n != 1)
				continue;
			found = i;
			best = rec_[i].back;
		}
		return found;
	}

	/* the accesses from from on are a turn that leaves memory as it found it: each byte's first value in the
	 * turn is its value now; kept as the watch's bytes */
	bool closes(int from)
	{
		int n = 0;
		std::fill_n(seen_.get(), SEEN, Byte{ nullptr, 0 });
		for (int i = from; i < logged_; i++)
		{
			const Access &a = log_[i];
			for (int k = 0; k < a.width; k++)
			{
				const uint8_t *p = a.p + k;
				uint32_t h = (uint32_t)(((uintptr_t)p * 0x9e3779b97f4a7c15ull) >> 52) & (SEEN - 1);
				while (seen_[h].p && seen_[h].p != p)
					h = (h + 1) & (SEEN - 1);
				if (seen_[h].p)
					continue;
				if (n == BYTES || *p != a.bytes[k])
					return false;
				seen_[h] = { p, a.bytes[k] };
				watch_[n++] = seen_[h];
			}
		}
		watch_bytes_ = n;
		return true;
	}

	/* the watch's bytes as they are where the turn reaches the log's entry from: each one's value before
	 * its first access from there on, or as the turn found it where it has none */
	void at(int from)
	{
		for (int n = 0; n < watch_bytes_; n++)
		{
			Byte &b = watch_[n];
			for (int i = from; i < logged_; i++)
			{
				const Access &a = log_[i];
				if (b.p >= a.p && b.p < a.p + a.width)
				{
					b.v = a.bytes[b.p - a.p];
					break;
				}
			}
		}
	}

	bool enabled_ = false;
	bool active_ = false;
	bool watching_ = false;
	Record rec_[RECORDS] = {};
	std::unique_ptr<uint8_t[]> regs_;
	std::unique_ptr<Access[]> log_;
	std::unique_ptr<Byte[]> seen_;
	std::unique_ptr<Byte[]> watch_;
	std::unique_ptr<uint8_t[]> watch_regs_;
	int used_ = 0;
	int logged_ = 0;
	int steps_ = 0;
	unsigned backoff_ = 0;
	unsigned pass_ = 0;
	int hits_ = 0;
	int misses_ = 0;
	int others_ = 0;
	uint32_t watch_pc_ = 0;
	size_t watch_size_ = 0;
	int watch_bytes_ = 0;
	Turn watch_turn_ = {};
};

}

#endif
