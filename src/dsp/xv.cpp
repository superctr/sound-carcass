#include "core/renew.h"
#include <algorithm>
#include <bit>
#include <type_traits>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include "dsp/xv.h"
#include "dsp/pcm_interp.h"
#include "core/state.h"

constexpr auto bit(auto x, int n) { return (x >> n) & 1; }

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Xv>, "the JIT and the state address the fields in one class");
static_assert(sizeof(core::Owned<xv_recompiler_t, XvRecompilerFree>) == sizeof(xv_recompiler_t *),
              "the compiled code loads the recompiler as a plain pointer");
using namespace scemu::core;


static const int32_t ramp_rate[XV_RATE_CODES] = {
	368, 184, 124, 92, 74, 62, 54, 46, 41, 37, 31, 27, 23, 21, 19, 15 };

static const int32_t ramp_acceleration[XV_RATE_CODES] = {
	896, 768, 640, 512, 448, 384, 320, 256, 224, 192, 160, 128, 112, 96, 80, 64 };

static const int32_t odd_gain[8] = { 0x5a40, 0x5a60, 0x5a60, 0x5a60, 0x5a64, 0x5a66, 0x5a67, 0x5a67 };

namespace
{
typedef struct address_step
{
	uint32_t address;
	bool backward;
	bool wrapped;
	bool ended;
} address_step_t;
}

static inline __attribute__((always_inline)) int32_t sext(uint32_t value, int bits) { return (int32_t)(value << (32 - bits)) >> (32 - bits); }
static inline __attribute__((always_inline)) int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline __attribute__((always_inline)) int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }
static inline __attribute__((always_inline)) int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
static uint32_t maxu32(uint32_t a, uint32_t b) { return a > b ? a : b; }
static inline __attribute__((always_inline)) int32_t clamp24(int64_t value) { return (int32_t)clamp64(value, -0x800000, 0x7fffff); }
static inline __attribute__((always_inline)) int32_t wrap24(int32_t value) { return (int32_t)((uint32_t)value << 8) >> 8; }

static inline __attribute__((always_inline)) uint16_t object_word(const Xv *xv, int voice, int word) { return xv->object_regs[voice][word - XV_OBJECT_BASE]; }
static inline __attribute__((always_inline)) uint16_t *object_ref(Xv *xv, int voice, int word) { return &xv->object_regs[voice][word - XV_OBJECT_BASE]; }
static inline __attribute__((always_inline)) uint32_t object_long(const Xv *xv, int voice, int word) { return ((uint32_t)object_word(xv, voice, word) << 16) | object_word(xv, voice, word + 1); }
static inline __attribute__((always_inline)) void set_long(Xv *xv, int n, int word, uint32_t value)
{
	*object_ref(xv, n, word) = value >> 16;
	*object_ref(xv, n, word + 1) = value & 0xffff;
}
static int object(const Xv *xv) { return xv->regs[XV_MODE] & (XV_OBJECTS - 1); }

static uint32_t ring_index(const Xv *xv, uint16_t address) { return (xv->dsp.cursor + address) & (XV_RING_CELLS - 1); }
static uint32_t eram_index(const Xv *xv, int32_t offset) { return (xv->dsp.cursor + offset) & xv->eram_mask; }
uint32_t xv_bank_slot(int index) { return (12 * index + XV_DSP_ROW_BUDGET - 42) % XV_DSP_ROW_BUDGET; }
static int32_t bank_r(const Xv *xv, int index) { return xv->dsp.steps >= xv_bank_slot(index) ? xv->bank_next[index] : xv->bank[index]; }
static inline __attribute__((always_inline)) uint32_t in_page(uint32_t address, uint32_t index) { return (address & ~XV_PAGE_MASK) | (index & XV_PAGE_MASK); }
static inline __attribute__((always_inline)) uint32_t in_bank(uint32_t address, uint32_t index) { return (address & ~XV_INDEX_MASK) | (index & XV_INDEX_MASK); }

static constexpr std::array<uint8_t, 256> byte_reversed = [] {
	std::array<uint8_t, 256> t{};
	for (int phase = 0; phase < 256; phase++)
		for (int i = 0; i < 8; i++)
			t[phase] = (uint8_t)((t[phase] << 1) | bit(phase, i));
	return t;
}();

uint8_t xv_ramp_threshold(uint8_t phase) { return byte_reversed[phase]; }

/* ---------------------------------------------------------------- the device */

static void row_changed(Xv *xv, int n);
static void decode_row(Xv *xv, int n);
static void hold_parameters(Xv *xv);
static void update_irq(Xv *xv);
static void present_finished(Xv *xv);
static void raise_irq(Xv *xv, int reason, int voice);
static void present_switch(Xv *xv);
static void present_host(Xv *xv);
static void run_mask_w(Xv *xv, int word, uint16_t data);
static void object_w(Xv *xv, int voice, int word, uint16_t data);
static void fifo_rewind(Xv *xv);
static void fifo_push(Xv *xv, uint16_t data);
static void transfer_read(Xv *xv);
static void transfer_write(Xv *xv);
static void pram_w(Xv *xv, uint16_t data);
static uint16_t pram_r(Xv *xv);
static void pram_step(Xv *xv, bool write);
static void space_w(Xv *xv, uint16_t address, uint32_t data);
static uint32_t space_r(const Xv *xv, uint16_t address);
static bool sixteen_bit(uint16_t address);
static bool write_only(int word);
static bool answers_latch(int word);
static void launch(Xv *xv, int n);
static inline void fill(Xv *xv, int n);
static void decode_io(Xv *xv);
static void decode_transfers(Xv *xv);
static void clear_memories(Xv *xv);

static inline bool fetches(uint16_t control)
{
	const int format = (control >> 12) & 3;
	return format != XV_FORMAT_FULL && format != XV_FORMAT_IDLE;
}

static inline bool one_shot(uint16_t control) { return ((control >> 10) & 3) == XV_LOOP_NONE; }
static inline int consumer_of(uint32_t phase) { return (phase >> 16) & XV_CURSOR_MASK; }
static inline int producer_of(uint16_t control2) { return (control2 >> 8) & XV_CURSOR_MASK; }
static inline bool cache_behind(int producer, int consumer)
{
	return ((producer - consumer - XV_CACHE_LEAD_MIN) & XV_CURSOR_MASK) > XV_CACHE_LEAD_MAX - XV_CACHE_LEAD_MIN;
}

static void bind_work(Xv *xv)
{
	xv->bus = xv->work.data() + (xv->dsp.work_phase ? XV_WORK_CELLS : 0);
	xv->bus_other = xv->work.data() + (xv->dsp.work_phase ? 0 : XV_WORK_CELLS);
}

bool Xv::init(const Xv::Link *wiring, JitAlloc *alloc, const Bus *wave_bus, uint32_t clock_hz)
{
	renew(this);
	if (wiring)
		link = *wiring;
	jit = alloc;
	wave = wave_bus;
	int16_t weights[3][XV_FRACTIONS];
	pcm_interp_gp_weights(weights);
	for (int p = 0; p < XV_FRACTIONS; p++)
	{
		tap_weights[p][0] = 4096 - weights[0][p];
		tap_weights[p][1] = weights[0][p] - weights[1][p];
		tap_weights[p][2] = weights[1][p] - weights[2][p];
		tap_weights[p][3] = weights[2][p];
	}
	tap_weights[XV_FRACTIONS][0] = tap_weights[XV_FRACTIONS][2] = tap_weights[XV_FRACTIONS][3] = 0;
	tap_weights[XV_FRACTIONS][1] = 4096;
	clock = clock_hz;
	space.reset(new (std::nothrow) uint32_t[0x10000]());
	eram.reset(new (std::nothrow) int32_t[XV_ERAM_CELLS]());
	if (!space || !eram)
		return false;
	eram_cells = eram.get();
	eram_mask = XV_ERAM_CELLS - 1;
	address_mask = XV_ADDRESS_MASK;
	byte_wide_bank = XV_BANK_BYTE_WIDE;
	recompiler.reset(xv_recompiler_create(this, alloc));
	bind_work(this);
	rows_end = -1;
	clear_memories(this);
	fill_constants();
	return true;
}

void Xv::set_link(Xv *partner)
{
	other = partner;
	if (partner)
	{
		partner->master = this;
		partner->clock = clock;
	}
}

uint32_t Xv::internal_clock() const { return clock * 2; }
uint32_t Xv::sample_rate() const { return internal_clock() / XV_CLOCKS_PER_SAMPLE; }

void Xv::set_clock(uint32_t hz)
{
	clock = hz;
	if (other)
		other->set_clock(hz);
}

void Xv::reset()
{
	regs = {};
	regs[0x5b] = 0x000f;
	for (int i = 0; i < 4; i++)
		regs[0x5c + i] = 0x8000;
	address = 0;
	high_latch = 0;
	bus_latch = 0;
	read_latch = 0;
	run_pending = true;
	fifo = {};
	fifo_rewind(this);
	irq_enable = 0;
	irq_pending = 0;
	std::ranges::fill(irq_voice, 0);
	finished_waiting = XV_NONE_WAITING;
	int_state = false;
	if (link.irq)
		link.irq(link.user, false);
	scan_select = -1;
	scan_read = 0;
	scan_write = 0;
	led_select = -1;
	std::ranges::fill(scan, 0x1111);
	led = {};
	switch_state = 0;
	switch_changed = 0;
	switch_index = 0;
	scan_phase = 0;
	run_mask = 0;
	ramp_phase = 0;
	threshold = 0;
	tap_cell = {};
	tap_delay = {};
	tap_slot = {};
	std::ranges::fill(late_cell, 0);
	host_fired = {};
	host_waiting = {};
	host_any = 0;
	host_row = 0;
	fill_constants();
	dsp = {};
	dsp.last_hold = 1;
	bind_work(this);
	transfer_count = 0;
	transfers_stale = true;
	io_transmit_count = 0;
	io_receive_count = 0;
	std::ranges::fill(io_out, -1);
	io_stale = true;
	out = {};
	if (recompiler)
		xv_recompiler_reset(recompiler.get());
}

static void clear_memories(Xv *xv)
{
	memset(xv->object_regs, 0, sizeof(xv->object_regs));
	memset(xv->cache, 0, sizeof(xv->cache));
	for (int n = 0; n < XV_OBJECTS; n++)
	{
		xv->mark[n] = XV_UNCOUNTED;
		static const int ramps[5] = { XV_CUTOFF_RAMP, XV_RESONANCE_RAMP, XV_AMPLITUDE_RAMP, XV_SEND_PORT_A, XV_SEND_PORT_B };
		for (int i = 0; i < 5; i++)
			*object_ref(xv, n, ramps[i]) = XV_RAMP_HOLD | XV_RAMP_REUSE;
		*object_ref(xv, n, XV_PITCH_RAMP) = XV_PITCH_HOLD | XV_PITCH_REUSE;
	}
	memset(xv->space.get(), 0, 0x10000 * sizeof(uint32_t));
	for (int n = 0; n < XV_DSP_ROWS; n++)
	{
		memset(&xv->rows[n], 0, sizeof(xv->rows[n]));
		decode_row(xv, n);
	}
	xv->rows_end = -1;
	std::ranges::fill(xv->row_stage, 0);
	xv->ring.clear();
	xv->iram_static = {};
	xv->work = {};
	hold_parameters(xv);
	xv->transfers_stale = true;
	xv->io_stale = true;
	if (xv->recompiler)
		xv_recompiler_reset(xv->recompiler.get());
}

/* ---------------------------------------------------------------- the frame */

void Xv::run_frame()
{
	if (master)
		return;
	if (other)
		other->frame();
	frame();
	serial_out();
	exchange();
	const uint32_t rate = sample_rate();
	for (Xv *chip = this; chip; chip = chip == this ? other : nullptr)
	{
		chip->scan_phase += 250;
		if (chip->scan_phase >= rate)
		{
			chip->scan_phase -= rate;
			chip->scan_switches();
		}
	}
}

int32_t Xv::output(int channel) const
{
	return (int32_t)clamp64(out[channel], -(1 << (XV_CELL_BITS - 1)), (1 << (XV_CELL_BITS - 1)) - 1);
}

/* the structure of a running voice */
static inline __attribute__((always_inline)) int structure(const Xv *xv, int n)
{
	const int kind = (object_word(xv, n, XV_FILTER_TYPE) >> 8) & 0xf;
	return n + 1 < XV_OBJECTS && bit(XV_STRUCTURES, kind) ? kind : XV_STRUCTURE_NONE;
}

static void run_pair(Xv *xv, int n, int kind, int64_t *mix, uint64_t *claimed);
static inline __attribute__((always_inline)) void run_voice(Xv *xv, int n, int64_t *mix, uint64_t *claimed);

void Xv::frame()
{
	int64_t mix[XV_BUSES] = { 0 };
	uint64_t claimed = 0;
	run_voices(mix, claimed);
	run_dsp(mix, claimed);
}

void Xv::run_voices(int64_t *mix, uint64_t &claimed)
{
	threshold = xv_ramp_threshold(ramp_phase);
	for (uint64_t live = run_mask; live; )
	{
		const int n = std::countr_zero(live);
		const int kind = structure(this, n);
		if (kind != XV_STRUCTURE_NONE)
		{
			run_pair(this, n, kind, mix, &claimed);
			live &= ~((uint64_t)3 << n);
		}
		else
		{
			run_voice(this, n, mix, &claimed);
			live &= live - 1;
		}
	}
}

/* ---------------------------------------------------------------- the I/O sequencer */

static void decode_io(Xv *xv)
{
	xv->io_stale = false;
	xv->io_transmit_count = 0;
	xv->io_receive_count = 0;
	std::ranges::fill(xv->io_out, -1);
	int transmit = 0, receive = 0, primary = 0;
	int strobes[XV_SERIAL_OUTS] = { 0 };
	for (int n = 0; n < XV_IORAM_WORDS; n++)
	{
		const uint16_t word = (uint16_t)xv->space[XV_SPACE_IORAM + n];
		if (word == XV_IO_END)
			break;
		switch (word & XV_IO_FAMILY)
		{
		case XV_IO_SET_TRANSMIT:
			transmit = word & (XV_IBUS_SERIAL_CELLS - 1);
			break;

		case XV_IO_SET_RECEIVE:
			receive = word & (XV_IBUS_SERIAL_CELLS - 1);
			break;

		case 0:
			if (word == XV_IO_TRANSMIT)
			{
				xv->io_transmit[xv->io_transmit_count++] = XV_IBUS_TRANSPORT + transmit;
				transmit = (transmit + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			else if (word == XV_IO_RECEIVE || word == XV_IO_RECEIVE_AUX)
			{
				xv->io_receive[xv->io_receive_count].cell = XV_IBUS_TRANSPORT + receive;
				xv->io_receive[xv->io_receive_count].index = word == XV_IO_RECEIVE ? primary++ : -1;
				xv->io_receive_count++;
				receive = (receive + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			else if (word == XV_IO_SDO3 || (word >= XV_IO_SDO4 && word <= XV_IO_SDO7 && !(word & 0x0f)))
			{
				const int out = word == XV_IO_SDO3 ? XV_OUT_SDO3 : (word - XV_IO_SDO4) >> 4;
				if (strobes[out] < 2)
					xv->io_out[2 * out + strobes[out]++] = XV_IBUS_TRANSPORT + transmit;
				transmit = (transmit + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			break;
		}
	}
}

static bool dsp_runs(const Xv *xv) { return xv->recompiler && !xv_recompiler_failed(xv->recompiler.get()); }

void Xv::serial_out()
{
	if (io_stale)
		decode_io(this);
	for (int n = 0; n < XV_OUTPUTS; n++)
		out[n] = io_out[n] < 0 || !dsp_runs(this) ? 0 : bus[io_out[n] - XV_IBUS_MIX];
}

static void serial_in(Xv *xv, const int32_t *words, int count)
{
	for (int n = 0; n < xv->io_receive_count; n++)
	{
		const Xv::IoReceive *r = &xv->io_receive[n];
		if (r->index < 0)
			xv->bus[r->cell - XV_IBUS_MIX] = -1;
		else if (r->index < count)
			xv->bus[r->cell - XV_IBUS_MIX] = words[r->index];
	}
}

void Xv::exchange()
{
	if (io_stale)
		decode_io(this);
	if (!other)
	{
		serial_in(this, nullptr, 0);
		return;
	}
	Xv *partner = other;
	if (partner->io_stale)
		decode_io(partner);
	int32_t mine[XV_IORAM_WORDS], theirs[XV_IORAM_WORDS];
	for (int n = 0; n < io_transmit_count; n++)
		mine[n] = bus[io_transmit[n] - XV_IBUS_MIX];
	for (int n = 0; n < partner->io_transmit_count; n++)
		theirs[n] = partner->bus[partner->io_transmit[n] - XV_IBUS_MIX];
	serial_in(this, theirs, partner->io_transmit_count);
	serial_in(partner, mine, io_transmit_count);
}

/* ---------------------------------------------------------------- the window */

static uint16_t word_peek(Xv *xv, int word)
{
	switch (word)
	{
	case XV_IDENTITY:
		return 0x0022;

	case XV_FIFO:
		if (xv->scan_select >= 0)
			return xv->scan[(xv->scan_select + xv->scan_read) & 15];
		if (xv->led_select >= 0)
			return xv->led[(xv->led_select + xv->scan_read) & 15];
		return xv->fifo[xv->fifo_read];

	case XV_IRQ_MASK:
		return xv->irq_pending & xv->irq_enable;

	case 0x24:
		return 0xffff;

	case XV_SWITCH_INDEX:
		return xv->switch_index;

	case XV_STATUS:
		return 0;

	case XV_RUN_COMMIT:
		return (xv->run_pending << 7) | (std::popcount(xv->regs[XV_RUN_MASK]) + std::popcount(xv->regs[XV_RUN_MASK + 1])
				+ std::popcount(xv->regs[XV_RUN_MASK + 2]) + std::popcount(xv->regs[XV_RUN_MASK + 3]));

	default:
		if (word == (int)XV_IRQ_VOICE + (int)XV_IRQ_HOST)
			return xv->host_row;
		if (word >= XV_IRQ_VOICE && word < XV_IRQ_VOICE + (int)XV_IRQ_REASONS)
			return xv->irq_voice[word - XV_IRQ_VOICE];
		if (word == XV_PITCH_RAMP + 2 || word == XV_PITCH_RAMP + 3)
			word -= 2;
		if (word >= XV_OBJECT_BASE && word < XV_OBJECT_END)
			return xv->object_regs[object(xv)][word - XV_OBJECT_BASE];
		return xv->regs[word];
	}
}

/* a read loads the bus latch with what it read, a word 0x04 of a wide cell and an even
 * half of a voice long with the half that pairs with it */
static void word_taken(Xv *xv, int word, uint16_t data)
{
	const bool data_port = word == XV_DATA_HIGH || word == XV_DATA_LOW;
	if (data_port && (xv->address & 0xf000) != XV_SPACE_PRAM && !sixteen_bit(xv->address))
	{
		if (word == XV_DATA_HIGH)
			xv->bus_latch = xv->read_latch & 0xffff;
	}
	else if (!answers_latch(word))
		xv->bus_latch = (!bit(word, 0) && word >= XV_PHASE && answers_latch(word | 1)) ? word_peek(xv, (word | 1) & 0xff) : data;
	switch (word)
	{
	case XV_DATA_HIGH:
	case XV_DATA_LOW:
		if ((xv->address & 0xf000) == XV_SPACE_PRAM)
			pram_step(xv, false);
		else if ((word == XV_DATA_LOW || sixteen_bit(xv->address)) && !(xv->address >= XV_IBUS_BANK && xv->address < XV_IBUS_BANK_END))
			xv->address++;
		break;

	case XV_FIFO:
		if (xv->scan_select >= 0 || xv->led_select >= 0)
			xv->scan_read++;
		else
			xv->fifo_read = (xv->fifo_read + 1) % XV_FIFO_DEPTH;
		break;
	}
}

static uint8_t window_read(Xv *xv, uint32_t offset, bool side_effects)
{
	const int word = (offset >> 1) & 0xff;
	const bool data_port = word == XV_DATA_HIGH || word == XV_DATA_LOW;
	if (!side_effects)
	{
		const uint16_t data = data_port ? (uint16_t)(space_r(xv, xv->address) >> (word == XV_DATA_HIGH ? 16 : 0)) : word_peek(xv, word);
		return bit(offset, 0) ? data & 0xff : data >> 8;
	}
	uint16_t data;
	if (data_port && (xv->address & 0xf000) == XV_SPACE_PRAM)
		data = pram_r(xv);
	else if (data_port && sixteen_bit(xv->address))
		data = space_r(xv, xv->address) & 0xffff;
	else if (word == XV_DATA_HIGH)
	{
		if (!bit(offset, 0))
			xv->read_latch = space_r(xv, xv->address);
		data = xv->read_latch >> 16;
	}
	else if (answers_latch(word))
		data = xv->bus_latch;
	else
		data = word_peek(xv, word);

	if (!bit(offset, 0))
		return data >> 8;
	word_taken(xv, word, data);
	return data & 0xff;
}

uint8_t Xv::read(uint32_t offset) { return window_read(this, offset, true); }
uint8_t Xv::peek(uint32_t offset) { return window_read(this, offset, false); }

static void word_w(Xv *xv, int word, uint16_t data)
{
	xv->regs[word] = data;
	switch (word)
	{
	case XV_MODE:
		if (data & XV_MODE_CLEAR)
			clear_memories(xv);
		break;

	case XV_DATA_HIGH:
	case XV_DATA_LOW:
		if ((xv->address & 0xf000) == XV_SPACE_PRAM)
			pram_w(xv, data);
		else if (word == XV_DATA_LOW || sixteen_bit(xv->address))
		{
			space_w(xv, xv->address, word == XV_DATA_LOW ? ((uint32_t)xv->high_latch << 16) | data : data);
			xv->address++;
		}
		break;

	case XV_ADDRESS:
		xv->address = data;
		break;

	case XV_FIFO:
		if (xv->scan_select >= 0)
		{
			const int w = (xv->scan_select + xv->scan_write) & 15;
			xv->scan[w] = (xv->scan[w] & 0x1111) | (data & 0xeeee);
			xv->scan_write++;
		}
		else if (xv->led_select >= 0)
		{
			const int w = (xv->led_select + xv->scan_write) & 15;
			xv->scan_write++;
			if (xv->led[w] != data)
			{
				const uint16_t changed = xv->led[w] ^ data;
				xv->led[w] = data;
				for (int k = 0; k < 4; k++)
					if ((changed >> (k * 4)) & 15)
						if (xv->link.led)
							xv->link.led(xv->link.user, (w >> 1) * 8 + (w & 1) * 4 + k, (data >> (k * 4)) & 15);
			}
		}
		else
			fifo_push(xv, data);
		break;

	case XV_FIFO_CONTROL:
		xv->scan_select = -1;
		xv->led_select = -1;
		xv->scan_read = 0;
		xv->scan_write = 0;
		if ((data & 0xfff0) == 0x0240)
			xv->scan_select = data & 15;
		else if ((data & 0xfff0) == 0x0260)
			xv->led_select = data & 15;
		else if ((data & 0xffc0) == 0x0200)
			xv->fifo_write = xv->fifo_read = data & 0x3f;
		else if (data < 0x0200)
			xv->fifo_write = xv->fifo_read = data;
		else
			fifo_rewind(xv);
		break;

	case XV_COMMAND_STROBE:
		if (!bit(data, 15))
			break;
		if ((xv->regs[XV_MODE] & 0xffc0) == 0)
		{
			const int count = max32(1, (data >> 8) & 0x3f);
			for (int i = 0; i < count; i++)
				if (xv->link.lcd)
					xv->link.lcd(xv->link.user, bit(xv->fifo[i], 8), xv->fifo[i] & 0xff);
		}
		fifo_rewind(xv);
		break;

	case XV_XFER_COMMAND:
		if (bit(data, 0))
			transfer_write(xv);
		break;

	case XV_READ_GO:
		if (bit(data, 0))
			transfer_read(xv);
		break;

	case XV_RUN_MASK: case XV_RUN_MASK + 1: case XV_RUN_MASK + 2: case XV_RUN_MASK + 3:
		run_mask_w(xv, word, data);
		break;

	case XV_RUN_COMMIT:
		run_mask_w(xv, word, data);
		break;

	case XV_IRQ_MASK:
		xv->irq_enable = data;
		update_irq(xv);
		break;

	case XV_IRQ_ACK:
		xv->irq_pending &= ~data;
		if (bit(data, XV_IRQ_FINISHED))
			present_finished(xv);
		if (bit(data, XV_IRQ_HOST))
			present_host(xv);
		present_switch(xv);
		update_irq(xv);
		break;

	default:
		if (word >= XV_OBJECT_BASE && word < XV_OBJECT_END)
			object_w(xv, object(xv), word, data);
		break;
	}
}

void Xv::write(uint32_t offset, uint8_t data)
{
	const int word = (offset >> 1) & 0xff;
	if (!bit(offset, 0))
		regs[word] = (regs[word] & 0x00ff) | (data << 8);
	else
	{
		const uint16_t value = (regs[word] & 0xff00) | data;
		if (!bit(word, 0))
			high_latch = value;
		bus_latch = value;
		word_w(this, word, value);
	}
}

static bool write_only(int word)
{
	return word == 0x01 || word == 0x03 || word == 0x07 || (word >= 0x26 && word <= 0x5a);
}

/* the words a read answers from the bus latch: the write-only ones, word 0x05 on a
 * wide cell, and the odd halves of the voice longs */
static bool answers_latch(int word)
{
	return word == XV_DATA_LOW || write_only(word) || (bit(word, 0) && ((word >= XV_PHASE && word < 0xc0) || word >= 0xe0));
}

static void object_w(Xv *xv, int voice, int word, uint16_t data)
{
	if ((word >= XV_PHASE && word < XV_CUTOFF) || (word >= 0xe0 && word < 0xfc))
	{
		if (!bit(word, 0) || (bit(xv->regs[XV_MODE], 6) && (word == XV_BLOCK_CONTROL + 1 || word == XV_PARAMETER_SLOPE + 1)))
			return;
		const uint16_t width = word < XV_START ? 0x3f : word <= XV_END + 1 ? (uint16_t)(xv->address_mask >> 16) : word < XV_CUTOFF_RAMP ? 0xfff : word < XV_CUTOFF_SLOPE ? 0x3ff
				: word < XV_FILTER_BAND ? 0xf : word < XV_SEND_BASE ? 0xff : 0x3f;
		xv->object_regs[voice][word - 1 - XV_OBJECT_BASE] = xv->high_latch & width;
	}
	if (word == XV_VOICE_CONTROL2)
		data = (data & ~XV_ACCUMULATOR_TOP) | (object_word(xv, voice, XV_VOICE_CONTROL2) & XV_ACCUMULATOR_TOP);
	xv->object_regs[voice][word - XV_OBJECT_BASE] = data;
	switch (word)
	{
	case XV_START + 1:
		launch(xv, voice);
		[[fallthrough]];
	case XV_VOICE_CONTROL:
	case XV_VOICE_CONTROL2:
	case XV_PHASE + 1:
		if (xv->running(voice))
			fill(xv, voice);
		break;

	case XV_AMPLITUDE_RAMP + 1:
		return;

	case XV_BLOCK_CONTROL + 1:
		xv->bank_live |= (uint64_t)1 << voice;
		return;
	}
}

static void run_mask_w(Xv *xv, int word, uint16_t data)
{
	if (word == XV_RUN_COMMIT)
	{
		if (!data)
		{
			const uint64_t before = xv->run_mask;
			xv->run_pending = false;
			xv->run_mask = 0;
			for (int w = 0; w < 4; w++)
				xv->run_mask |= (uint64_t)xv->regs[XV_RUN_MASK + 3 - w] << (16 * w);
			for (uint64_t rose = xv->run_mask & ~before; rose; rose &= rose - 1)
				fill(xv, std::countr_zero(rose));
		}
		return;
	}
	xv->run_pending = true;
	xv->run_mask &= ~((uint64_t)(uint16_t)~data << (16 * (XV_RUN_MASK + 3 - word)));
}

/* ---------------------------------------------------------------- the spaces behind word 0x06 */

static bool sixteen_bit(uint16_t address)
{
	return (address >= XV_IBUS_BANK && address < XV_IBUS_BANK_END) || (address & 0xf000) == XV_SPACE_IORAM;
}

static void pram_step(Xv *xv, bool write)
{
	const uint16_t slot = xv->address & 3;
	if (slot == 3)
		return;
	if (slot < 2)
		xv->address++;
	else if (!(xv->regs[XV_MODE] & (write ? XV_MODE_WRITE_STEP : XV_MODE_READ_STEP)))
		xv->address &= ~3;
	else
		xv->address = XV_SPACE_PRAM | ((xv->address + ((xv->regs[XV_MODE] & XV_MODE_STEP_DOWN) ? -6 : 2)) & 0xffc);
}

static uint16_t pram_r(Xv *xv)
{
	const int n = (xv->address >> 2) & (XV_DSP_ROWS - 1);
	switch (xv->address & 3)
	{
	case 3: return xv->bus_latch;
	case 0: if (n < XV_DSP_ROWS_MAPPED) return xv->rows[n].w0; break;
	case 1: if (n < XV_DSP_ROWS_MAPPED) return xv->rows[n].w1; break;
	}
	return xv->rows[min32(n, XV_DSP_ROWS_MAPPED - 1)].operand;
}

static void pram_w(Xv *xv, uint16_t data)
{
	const int n = (xv->address >> 2) & (XV_DSP_ROWS - 1);
	const uint16_t slot = xv->address & 3;
	if (slot < 2)
		xv->row_stage[slot] = data;
	else if (n < XV_DSP_ROWS_MAPPED)
	{
		if (slot == 2)
		{
			xv->rows[n].w0 = xv->row_stage[0];
			xv->rows[n].w1 = xv->row_stage[1];
		}
		xv->rows[n].operand = data;
		row_changed(xv, n);
	}
	pram_step(xv, true);
}

static uint32_t space_r(const Xv *xv, uint16_t address)
{
	if (address < XV_IBUS_IRAM_END)
		return xv->iram_r(address) & 0xffffff;
	if (address < XV_IBUS_BANK)
		return (uint32_t)xv->bus[address - XV_IBUS_MIX] & 0xffffff;
	if (address < XV_IBUS_BANK_END)
	{
		const uint16_t word = xv->bank_next[address - XV_IBUS_BANK] >> 8;
		return ((uint32_t)word << 16) | word;
	}
	if ((address & 0xf000) == XV_SPACE_PRAM)
	{
		const int n = min32((address >> 2) & (XV_DSP_ROWS - 1), XV_DSP_ROWS_MAPPED - 1);
		switch (address & 3)
		{
		case 0: return xv->rows[n].w0;
		case 1: return xv->rows[n].w1;
		default: return xv->rows[n].operand;
		}
	}
	if (address >= XV_SPACE_CACHE && address < XV_SPACE_CACHE_END)
		return xv->cache[address & (XV_OBJECTS - 1)][(address - XV_SPACE_CACHE) / XV_OBJECTS] & ~XV_CELL_CLOSED;
	return xv->space[address];
}

static void space_w(Xv *xv, uint16_t address, uint32_t data)
{
	if (address < XV_IBUS_STATIC)
		xv->ring.at(address) = data & 0xffffff;
	else if (address < XV_IBUS_IRAM_END)
		xv->iram_static[address - XV_IBUS_STATIC] = data & 0xffffff;
	else if (address < XV_IBUS_BANK)
		xv->bus[address - XV_IBUS_MIX] = wrap24(data);
	else if (address < XV_IBUS_BANK_END)
	{
		if (!bit(xv->regs[XV_MODE], 6))
			xv->bank[address - XV_IBUS_BANK] = xv->bank_next[address - XV_IBUS_BANK] = (int32_t)(int16_t)data * 256;
	}
	else if (address >= XV_SPACE_CACHE && address < XV_SPACE_CACHE_END)
		xv->cache[address & (XV_OBJECTS - 1)][(address - XV_SPACE_CACHE) / XV_OBJECTS] = data & 0xfffff;
	else switch (address & 0xf000)
	{
	case XV_SPACE_IORAM:
		xv->space[address] = data & 0x3ff;
		if (address < XV_SPACE_IORAM + (int)XV_IORAM_WORDS)
			xv->io_stale = true;
		break;

	case XV_SPACE_RECORDS:
		xv->space[address] = data;
		if (address < XV_SPACE_RECORDS + (int)XV_RECORDS)
			xv->transfers_stale = true;
		break;

	default:
		xv->space[address] = data;
		break;
	}
}

/* ---------------------------------------------------------------- the FIFO and the transfer engine */

static void fifo_rewind(Xv *xv)
{
	xv->fifo_write = 0;
	xv->fifo_read = 0;
}

static void fifo_push(Xv *xv, uint16_t data)
{
	xv->fifo[xv->fifo_write] = data;
	xv->fifo_write = (xv->fifo_write + 1) % XV_FIFO_DEPTH;
}

static void transfer_read(Xv *xv)
{
	const uint32_t address = ((uint32_t)xv->regs[XV_READ_ADDRESS] << 16) | xv->regs[XV_READ_ADDRESS + 1];
	const uint32_t length = ((uint32_t)xv->regs[XV_READ_LENGTH] << 16) | xv->regs[XV_READ_LENGTH + 1];
	fifo_rewind(xv);
	for (uint32_t i = 0; i < length && i < XV_FIFO_DEPTH; i++)
		fifo_push(xv, xv->wave->load16((address + i) & xv->address_mask));
}

static void transfer_write(Xv *xv)
{
	const uint32_t address = ((uint32_t)xv->regs[XV_WRITE_ADDRESS] << 16) | xv->regs[XV_WRITE_ADDRESS + 1];
	const uint32_t length = ((uint32_t)xv->regs[XV_WRITE_LENGTH] << 16) | xv->regs[XV_WRITE_LENGTH + 1];
	for (uint32_t i = 0; i < length && i < XV_FIFO_DEPTH; i++)
		xv->wave->store((address + i) & xv->address_mask, xv->fifo[i]);
	fifo_rewind(xv);
}

/* ---------------------------------------------------------------- interrupts */

static void update_irq(Xv *xv)
{
	const bool state = (xv->irq_pending & xv->irq_enable) != 0;
	if (state != xv->int_state)
	{
		xv->int_state = state;
		if (xv->link.irq)
			xv->link.irq(xv->link.user, state);
	}
}

/* the next mode-5 row waiting, as reason 10 with the row in word 0x1a */
static void present_host(Xv *xv)
{
	if (bit(xv->irq_pending, XV_IRQ_HOST))
		return;
	for (int w = 0; w < XV_HOST_WORDS; w++)
		if (xv->host_waiting[w])
		{
			const int b = std::countr_zero(xv->host_waiting[w]);
			xv->host_waiting[w] &= ~(1u << b);
			xv->host_row = (uint16_t)(32 * w + b);
			xv->irq_pending |= 1 << XV_IRQ_HOST;
			return;
		}
}

/* the mode-5 rows that fired in the sample, in row order, waiting their turn on reason 10 */
static void host_events(Xv *xv)
{
	for (int w = 0; w < XV_HOST_WORDS; w++)
	{
		xv->host_waiting[w] |= xv->host_fired[w];
		xv->host_fired[w] = 0;
	}
	xv->host_any = 0;
	present_host(xv);
	update_irq(xv);
}

static void present_finished(Xv *xv)
{
	if (bit(xv->irq_pending, XV_IRQ_FINISHED) || xv->finished_waiting == XV_NONE_WAITING)
		return;
	xv->irq_voice[XV_IRQ_FINISHED] = (uint8_t)xv->finished_waiting;
	xv->finished_waiting = XV_NONE_WAITING;
	xv->irq_pending |= 1 << XV_IRQ_FINISHED;
}

static void raise_irq(Xv *xv, int reason, int voice)
{
	if (bit(xv->irq_pending, reason))
	{
		if (reason == XV_IRQ_FINISHED)
			xv->finished_waiting = (int16_t)voice;
		return;
	}
	xv->irq_voice[reason] = voice;
	xv->irq_pending |= 1 << reason;
	update_irq(xv);
}

/* ---------------------------------------------------------------- the panel scanner */

void Xv::scan_switches()
{
	const uint64_t now = link.switches ? link.switches(link.user) : 0;
	const uint64_t changed = now ^ switch_state;
	if (!changed)
		return;
	for (int n = 0; n < 64; n++)
		if (bit(changed, n))
		{
			const int shift = (n & 3) * 4;
			uint16_t *w = &scan[n >> 2];
			*w = (*w & ~(1 << shift)) | ((bit(now, n) ^ 1) << shift) | ((bit(now, n) ? 2 : 4) << shift);
			if (bit(now, n))
				switch_changed |= (uint64_t)1 << n;
		}
	switch_state = now;
	present_switch(this);
	update_irq(this);
}

static void present_switch(Xv *xv)
{
	if (bit(xv->irq_pending, XV_IRQ_SWITCH) || !xv->switch_changed)
		return;
	const int n = std::countr_zero(xv->switch_changed);
	xv->switch_changed &= ~((uint64_t)1 << n);
	xv->switch_index = n;
	xv->irq_pending |= 1 << XV_IRQ_SWITCH;
}

/* ---------------------------------------------------------------- ramps */

static inline __attribute__((always_inline)) int32_t ramp_step(int32_t current, int32_t target, uint16_t *control_p, int32_t *slope_p, int use, bool event_free, uint8_t threshold, int32_t limit)
{
	uint16_t control = *control_p;
	int32_t slope = *slope_p;
	int32_t result;
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		return current;
	const bool curve = control & XV_RAMP_CURVE;
	if (!curve && !(control & XV_RAMP_REUSE))
	{
		const int32_t product = (target - current) * ramp_rate[control & 15];
		slope = (product >> 7) | ((product & 0x7f) ? 1 : 0);
		control |= XV_RAMP_REUSE;
		if (!(use & XV_RAMP_STEPS_FIRST))
		{
			*control_p = control;
			*slope_p = slope;
			return current;
		}
	}
	control |= XV_RAMP_REUSE;
	const bool event = control & XV_RAMP_EVENT;
	const bool lands = !event || event_free;
	const bool short_end = (use & XV_RAMP_SHORT_END) && !event;
	if (!short_end && (!curve || (use & XV_RAMP_CURVE_LANDS)) && current == target && lands)
	{
		control |= XV_RAMP_HOLD;
		result = current;
		goto out;
	}
	{
		int32_t next = current + (slope >> 8) + ((slope & 0xff) > threshold);
		const bool done = (curve || slope < 0) ? next < target : short_end ? next >= target : next > target;
		if (done)
		{
			if (short_end)
			{
				control |= XV_RAMP_HOLD;
				result = current;
				goto out;
			}
			next = target;
			if (lands)
				control |= XV_RAMP_HOLD;
		}
		else if (curve)
			slope = max32(-0x80000, slope - ramp_acceleration[control & 15]);
		result = (int32_t)clamp64(next, 0, limit);
	}
out:
	*control_p = control;
	*slope_p = slope;
	return result;
}

int32_t xv_ramp(int32_t current, int32_t target, uint16_t *control, int32_t *slope, int use, bool event_free, uint8_t threshold, int32_t limit)
{
	return ramp_step(current, target, control, slope, use, event_free, threshold, limit);
}

static inline __attribute__((always_inline)) void service_coefficient(Xv *xv, int n, int i)
{
	const int command = XV_CUTOFF_RAMP + 2 * i;
	uint16_t control = object_word(xv, n, command);
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		return;
	const int reason = XV_IRQ_CUTOFF_LANDED + i;
	int32_t slope = sext(object_long(xv, n, XV_CUTOFF_SLOPE + 2 * i), 20);
	*object_ref(xv, n, XV_CUTOFF + i) = ramp_step(object_word(xv, n, XV_CUTOFF + i), object_word(xv, n, command + 1), &control, &slope, XV_USE_COEFFICIENT, !bit(xv->irq_pending, reason), xv->threshold, 0xffff);
	*object_ref(xv, n, command) = control;
	set_long(xv, n, XV_CUTOFF_SLOPE + 2 * i, slope & 0xfffff);
	if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
		raise_irq(xv, reason, n);
}

static inline __attribute__((always_inline)) void service_send(Xv *xv, int n, int i)
{
	const int command = XV_SEND_PORT_A + 2 * i;
	uint16_t control = object_word(xv, n, command);
	const int slot = (control >> 7) & 7;
	if (slot >= XV_SENDS)
		return;
	const int reason = XV_IRQ_SEND_A_LANDED + i;
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
	{
		if (control & XV_RAMP_EVENT)
			raise_irq(xv, reason, n);
		return;
	}
	const int level = XV_SEND_BASE + 2 * slot + 1;
	int32_t slope = sext(object_long(xv, n, XV_SEND_SLOPE_A + 2 * i), 20);
	*object_ref(xv, n, level) = ramp_step(object_word(xv, n, level), object_word(xv, n, command + 1), &control, &slope, XV_USE_SEND, !bit(xv->irq_pending, reason), xv->threshold, 0xffff);
	*object_ref(xv, n, command) = control;
	set_long(xv, n, XV_SEND_SLOPE_A + 2 * i, slope & 0xfffff);
	if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
		raise_irq(xv, reason, n);
}

static inline __attribute__((always_inline)) void service_pitch(Xv *xv, int n)
{
	const uint16_t pitch = object_word(xv, n, XV_PITCH_RAMP);
	if ((pitch & (XV_PITCH_REUSE | XV_PITCH_HOLD)) == (XV_PITCH_REUSE | XV_PITCH_HOLD))
		return;
	uint16_t control = ((pitch >> 3) & 15) | (pitch & XV_PITCH_EVENT ? XV_RAMP_EVENT : 0) | (pitch & XV_PITCH_REUSE ? XV_RAMP_REUSE : 0);
	int32_t slope = sext(object_long(xv, n, XV_PITCH_SLOPE), 22);
	const int32_t target = ((pitch & 7) << 16) | object_word(xv, n, XV_PITCH_RAMP + 1);
	set_long(xv, n, XV_PITCH_STEP, ramp_step(object_long(xv, n, XV_PITCH_STEP) & XV_PITCH_MASK, target, &control, &slope, XV_USE_COEFFICIENT, !bit(xv->irq_pending, XV_IRQ_PITCH_LANDED), xv->threshold, XV_PITCH_MASK));
	set_long(xv, n, XV_PITCH_SLOPE, slope & XV_PITCH_MASK);
	const bool landed = (control & XV_RAMP_HOLD) == XV_RAMP_HOLD;
	*object_ref(xv, n, XV_PITCH_RAMP) = pitch | XV_PITCH_REUSE | (landed ? XV_PITCH_HOLD : 0);
	if (landed && (pitch & XV_PITCH_EVENT))
		raise_irq(xv, XV_IRQ_PITCH_LANDED, n);
}

static void service_parameters(Xv *xv)
{
	xv->threshold = xv_ramp_threshold(xv->ramp_phase);
	for (uint64_t live = xv->bank_live; live; live &= live - 1)
	{
		const int p = std::countr_zero(live);
		xv->bank[p] = xv->bank_next[p];
		uint16_t control = object_word(xv, p, XV_BLOCK_CONTROL);
		if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		{
			xv->bank_live &= ~((uint64_t)1 << p);
			continue;
		}
		int32_t slope = sext(object_long(xv, p, XV_PARAMETER_SLOPE), 20);
		const uint16_t next = xv_ramp((uint16_t)(xv->bank[p] >> 8), object_word(xv, p, XV_BLOCK_CONTROL + 1), &control, &slope, XV_USE_PARAMETER, !bit(xv->irq_pending, XV_IRQ_PARAMETER_LANDED), xv->threshold);
		xv->bank_next[p] = (int32_t)(int16_t)next * 256;
		*object_ref(xv, p, XV_BLOCK_CONTROL) = control;
		set_long(xv, p, XV_PARAMETER_SLOPE, slope & 0xfffff);
		if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
			raise_irq(xv, XV_IRQ_PARAMETER_LANDED, p);
	}
}

static void hold_parameters(Xv *xv)
{
	xv->bank = {};
	xv->bank_next = {};
	for (int p = 0; p < XV_IBUS_BANK_END - XV_IBUS_BANK; p++)
	{
		*object_ref(xv, p, XV_BLOCK_CONTROL) = XV_RAMP_HOLD | XV_RAMP_REUSE;
		*object_ref(xv, p, XV_BLOCK_CONTROL + 1) = 0;
		set_long(xv, p, XV_PARAMETER_SLOPE, 0);
	}
	xv->bank_live = 0;
}

/* ---------------------------------------------------------------- the wave reader */

static inline __attribute__((always_inline)) uint32_t cell_of(const Xv *xv, uint32_t sample, bool wide)
{
	if (wide)
		return sample & xv->address_mask;
	return (sample & xv->address_mask & ~0x1ffffffu) | ((sample & xv->address_mask) >> 1 & 0x1ffffffu);
}

static inline __attribute__((always_inline)) uint8_t sample_byte(const Xv *xv, uint32_t sample)
{
	if (((sample >> 25) & 7) == xv->byte_wide_bank)
		return xv->wave->load8(sample & xv->address_mask);
	const uint16_t cell = xv->wave->load16(cell_of(xv, sample, false));
	return bit(sample, 0) ? cell >> 8 : cell & 0xff;
}

static inline __attribute__((always_inline)) uint16_t exponent_word(const Xv *xv, uint32_t address)
{
	const uint32_t at = in_page(address, (address & XV_PAGE_MASK & ~0x3fu) >> 5);
	return sample_byte(xv, at) | (sample_byte(xv, at + 1) << 8);
}

static void launch(Xv *xv, int n)
{
	if (bit(object_word(xv, n, XV_VOICE_CONTROL), 12))
	{
		*object_ref(xv, n, XV_VOICE_CONTROL2) &= ~XV_ACCUMULATOR_TOP;
		*object_ref(xv, n, XV_ACCUMULATOR) = 0;
	}
}

static inline __attribute__((always_inline)) address_step_t advance(uint32_t loop_at, uint32_t end_at, int mode, address_step_t s)
{
	const uint32_t index = s.address & XV_INDEX_MASK;
	const bool turns = mode == XV_LOOP_ALTERNATE && s.backward ? index <= (loop_at & XV_INDEX_MASK) : s.address == end_at;
	if (!turns)
		return (address_step_t){ in_bank(s.address, s.backward ? index - 1 : index + 1), s.backward, false, false };
	switch (mode)
	{
	case XV_LOOP_FORWARD: return (address_step_t){ in_bank(s.address, loop_at), s.backward, true, true };
	case XV_LOOP_ALTERNATE: return (address_step_t){ s.address, !s.backward, true, !s.backward };
	default: return (address_step_t){ s.address, s.backward, false, false };
	}
}

static void fetch_groups(Xv *xv, int n, int consumer)
{
	int8_t *mark = &xv->mark[n];
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const bool wide = !bit(control, 12);
	const bool once = one_shot(control);
	const int mode = xv->fetch_mode[(control >> 10) & 3];
	const bool counts_wrap = bit(control, 6);
	const int lag = counts_wrap ? 0 : XV_LOOP_START_LAG;
	const bool reports = ((control >> 8) & 3) & XV_END_AT_END;
	const bool takes = !bit(xv->irq_pending, XV_IRQ_FINISHED) || xv->finished_waiting == XV_NONE_WAITING;
	const uint32_t loop = object_long(xv, n, XV_LOOP_START) & xv->address_mask;
	const uint32_t end = object_long(xv, n, XV_END) & xv->address_mask;
	uint16_t *word = object_ref(xv, n, XV_VOICE_CONTROL2);
	uint16_t flags = *word & XV_FETCH_FLAGS & ~XV_FETCH_CLEARS;
	int producer = producer_of(*word);
	uint32_t acc = ((*word & XV_ACCUMULATOR_TOP) << 3) | object_word(xv, n, XV_ACCUMULATOR);
	address_step_t s = { object_long(xv, n, XV_START) & xv->address_mask, (flags & XV_FETCH_BACKWARD) != 0, false, false };
	bool finished = false;
	uint32_t *cache = xv->cache[n];
	uint32_t shifts_at = ~0u, decoded = ~0u;
	uint8_t shifts = 0;
	do
	{
		for (int cells = s.backward ? (s.address & (XV_GROUP_CELLS - 1)) + 1 : XV_GROUP_CELLS - (s.address & (XV_GROUP_CELLS - 1)); cells && !s.wrapped; cells--)
		{
			const bool closed = once && (flags & XV_LAP_TURNED);
			uint32_t value;
			if (wide)
				value = (flags & XV_LAP_TURNED ? XV_CELL_LAP : 0) | ((uint32_t)(int16_t)xv->wave->load16(cell_of(xv, s.address, true)) & (XV_CELL_LAP - 1));
			else
			{
				const uint8_t byte = sample_byte(xv, s.address);
				const uint32_t at = in_page(s.address, (s.address & XV_PAGE_MASK) >> 5);
				if (at != shifts_at)
				{
					shifts = sample_byte(xv, at);
					shifts_at = at;
				}
				const int exponent = bit(s.address, 4) ? (shifts >> 4) : (shifts & 0x0f);
				acc = (acc + (uint32_t)((int8_t)byte * (1 << (exponent < 11 ? exponent : 11)))) & 0x7ffff;
				value = acc;
				decoded = s.address;
			}
			if (closed)
				value = (value & XV_CELL_LAP) | XV_CELL_CLOSED;
			cache[producer & (XV_CACHE_CELLS - 1)] = value;

			if (takes)
			{
				finished |= (flags & XV_WRAP_REPORTED) != 0;
				flags &= ~XV_WRAP_REPORTED;
			}
			const bool at_loop = s.address == loop;
			s = advance(loop, end, mode, s);
			if (s.ended && reports)
				flags |= XV_WRAP_REPORTED;
			if (counts_wrap ? s.wrapped : at_loop)
			{
				if (!(flags & XV_LOOP_COUNTED))
					*mark = (int8_t)((producer + lag) & XV_CURSOR_MASK);
				flags |= XV_LOOP_COUNTED;
			}
			if (s.wrapped)
				flags ^= XV_LAP_TURNED;
			producer = (producer + 1) & XV_CURSOR_MASK;
		}
		s.wrapped = false;
	} while (cache_behind(producer, consumer));
	if (decoded != ~0u)
		*object_ref(xv, n, XV_EXPONENTS) = exponent_word(xv, decoded);
	*word = (flags & ~XV_FETCH_BACKWARD) | (s.backward ? XV_FETCH_BACKWARD : 0) | (producer << 8) | ((acc >> 3) & XV_ACCUMULATOR_TOP);
	*object_ref(xv, n, XV_ACCUMULATOR) = acc & 0xffff;
	set_long(xv, n, XV_START, s.address);
	if (!(flags & XV_LOOP_COUNTED))
		*mark = XV_UNCOUNTED;
	else if (*mark == XV_UNCOUNTED)
		*mark = XV_COUNTED;
	if (finished)
		raise_irq(xv, XV_IRQ_FINISHED, n);
}

static inline __attribute__((always_inline)) void fill(Xv *xv, int n)
{
	const int consumer = consumer_of(object_long(xv, n, XV_PHASE));
	if (fetches(object_word(xv, n, XV_VOICE_CONTROL)) && cache_behind(producer_of(object_word(xv, n, XV_VOICE_CONTROL2)), consumer))
		fetch_groups(xv, n, consumer);
}

static inline __attribute__((always_inline)) int32_t source_gain(int32_t quarters, int gain)
{
	const int e = gain >> 1;
	if (bit(gain, 0))
		return clamp24(((int64_t)quarters * odd_gain[e]) >> (17 - e));
	return clamp24(e >= 3 ? (int64_t)quarters * ((int64_t)1 << (e - 3)) : (int64_t)quarters >> (3 - e));
}

static inline __attribute__((always_inline)) int32_t interpolate(const Xv *xv, int n, uint32_t phase, uint16_t control)
{
	const int bits = bit(control, 12) ? 19 : 18;
	const int consumer = phase >> 16;
	const int16_t *const weight = xv->tap_weights[bit(control, 4) ? XV_FRACTIONS : (phase >> 9) & (XV_FRACTIONS - 1)];
	int32_t sum = 0;
	for (int i = 0; i < 4; i++)
	{
		const uint32_t cell = xv->cache[n][(consumer + i) & (XV_CACHE_CELLS - 1)];
		const int32_t open = (int32_t)((cell >> XV_CELL_CLOSED_BIT) & 1) - 1;
		sum += (int32_t)(((int64_t)(sext(cell, bits) & open) * weight[i]) >> 8);
	}
	return source_gain(sext(sum, 21) >> 2, control & 0xf);
}

/* under word 0x60 bit 7, once the cache is filled: the phase less the low byte
 * of word 0x75 in 256ths, and if the cell four past it is on another lap, the
 * phase moves there and on by the high byte, on that cell's lap */
static inline __attribute__((always_inline)) uint32_t seam(const Xv *xv, int n, uint32_t phase)
{
	const uint16_t seams = object_word(xv, n, XV_LOOP_FRACTION + 1);
	const uint32_t probe = ((phase & XV_PHASE_MASK) - ((uint32_t)(seams & 0xff) << 8)) & XV_PHASE_MASK;
	const bool lap = xv->cache[n][((probe >> 16) + 4) & (XV_CACHE_CELLS - 1)] & XV_CELL_LAP;
	if (lap == bit(phase, 21))
		return phase;
	return ((probe + (4u << 16) + ((uint32_t)(seams >> 8) << 8)) & XV_PHASE_MASK) | (lap ? XV_PHASE_LAP : 0);
}

/* the sample at the phase; a voice of format 2 fetches nothing and sources
 * the phase's low twenty bits as sixteenths, one of format 3 full scale */
static inline __attribute__((always_inline)) int32_t step_source(Xv *xv, int n)
{
	int8_t *mark = &xv->mark[n];
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const bool fetching = fetches(control);
	uint32_t phase = object_long(xv, n, XV_PHASE) & (XV_PHASE_MASK | XV_PHASE_LAP);
	int32_t sample;
	if (!fetching)
		sample = source_gain(bit(control, 12) ? 0x7fff * 4 : sext(phase & 0xfffff, 20) >> 2, control & 0xf);
	else
	{
		if (bit(control, 7))
			phase = seam(xv, n, phase);
		sample = interpolate(xv, n, phase, control);
	}
	if ((uint8_t)*mark < XV_COUNTED && ((consumer_of(phase) - *mark) & XV_CURSOR_MASK) < XV_MARK_REACH)
		*mark = XV_COUNTED;
	const bool counted = *mark == XV_COUNTED;
	if (counted && one_shot(control) && fetching)
		return 0;

	const uint32_t scale = counted ? object_word(xv, n, XV_WAVE_SCALE + 1) : 0x8000;
	const uint32_t step = ((uint64_t)(object_long(xv, n, XV_PITCH_STEP) & XV_STEP_MASK) * scale) >> 15;
	set_long(xv, n, XV_PHASE, ((phase + step) & XV_PHASE_MASK) | (phase & XV_PHASE_LAP));
	fill(xv, n);
	return sample;
}

/* the hold of words 0x78/79: the sample counter stepped, and true while the voice is held */
static inline __attribute__((always_inline)) bool hold(Xv *xv, int n)
{
	const uint32_t count = object_long(xv, n, XV_SAMPLE_COUNT);
	if (!(count & XV_HOLD_COUNT))
		return false;
	const uint32_t next = (count + 1) & XV_SAMPLE_COUNT_MASK;
	set_long(xv, n, XV_SAMPLE_COUNT, next & XV_HOLD_COUNT ? next : 0);
	return true;
}

/* ---------------------------------------------------------------- the filter, the amplitude, the sends */

static inline __attribute__((always_inline)) int32_t filter(Xv *xv, int n, int type, int32_t sample)
{
	enum { TAP_ZERO, TAP_INPUT, TAP_BAND, TAP_LOW, TAP_NEXT_BAND, TAP_HIGH, TAP_SUM, TAPS };
	static constexpr uint8_t base[XV_FILTER_HIGH_POLE] = { TAP_LOW, TAP_NEXT_BAND, TAP_HIGH, TAP_LOW, TAP_SUM, TAP_INPUT, TAP_INPUT, TAP_INPUT };
	static constexpr uint8_t scaled[XV_FILTER_HIGH_POLE] = { TAP_ZERO, TAP_ZERO, TAP_ZERO, TAP_HIGH, TAP_HIGH, TAP_LOW, TAP_BAND, TAP_HIGH };
	static constexpr int16_t unity[XV_FILTER_HIGH_POLE] = { 0, 0, 0, -0x4000, 0x4000, 0, 0, 0 };

	const int32_t f = object_word(xv, n, XV_CUTOFF);
	const int32_t q = object_word(xv, n, XV_RESONANCE);
	const int32_t band = wrap24(object_long(xv, n, XV_FILTER_BAND));
	int32_t out = sample;

	if (type < XV_FILTER_HIGH_POLE)
	{
		const bool shelving = type >= XV_FILTER_LOW_SHELF;
		int32_t tap[TAPS];
		tap[TAP_ZERO] = 0;
		tap[TAP_INPUT] = sample;
		tap[TAP_BAND] = band;
		tap[TAP_SUM] = wrap24(object_long(xv, n, XV_FILTER_LOW)) + (int32_t)(((int64_t)f * band) >> 15);
		tap[TAP_LOW] = clamp24(tap[TAP_SUM]);
		tap[TAP_HIGH] = clamp24((int64_t)sample - tap[TAP_SUM] - (shelving ? band : (int32_t)(((int64_t)q * band) >> 15)));
		tap[TAP_NEXT_BAND] = clamp24(band + (((int64_t)f * tap[TAP_HIGH]) >> 15));
		out = clamp24(tap[base[type]] + (((int64_t)(shelving ? q : (int32_t)unity[type]) * tap[scaled[type]]) >> 14));
		set_long(xv, n, XV_FILTER_BAND, (uint32_t)tap[TAP_NEXT_BAND] & 0xffffff);
		set_long(xv, n, XV_FILTER_LOW, (uint32_t)tap[TAP_LOW] & 0xffffff);
	}
	else if (type < XV_FILTER_TYPES)
	{
		const int32_t high = clamp24((int64_t)sample - band);
		const int32_t tap = type == XV_FILTER_HIGH_POLE ? band : high;
		out = clamp24((type == XV_FILTER_HIGH_POLE ? high : band) + (((int64_t)q * tap) >> 15));
		set_long(xv, n, XV_FILTER_BAND, (uint32_t)clamp24(band + (((int64_t)f * high) >> 15)) & 0xffffff);
	}
	set_long(xv, n, XV_FILTER_OUTPUT, (uint32_t)out & 0xffffff);
	return out;
}

static inline __attribute__((always_inline)) void service_ramps(Xv *xv, int n)
{
	for (int i = 0; i < 3; i++)
		service_coefficient(xv, n, i);
	service_pitch(xv, n);
}

static inline __attribute__((always_inline)) void service_sends(Xv *xv, int n)
{
	for (int i = 0; i < 2; i++)
		service_send(xv, n, i);
}

static inline __attribute__((always_inline)) int32_t amplitude(Xv *xv, int n, int32_t sample)
{
	const int32_t out = clamp24(((int64_t)sample * object_word(xv, n, XV_AMPLITUDE)) >> 15);
	set_long(xv, n, XV_VOICE_OUTPUT, (uint32_t)out & 0xffffff);
	return out;
}

static inline __attribute__((always_inline)) void emit(const Xv *xv, int n, int32_t output, int64_t *mix, uint64_t *claimed)
{
	int previous = -1;
	int64_t base = 0;
	uint64_t seen = 0;
	for (int slot = 0; slot < XV_SENDS; slot++)
	{
		const int bus = object_word(xv, n, XV_SEND_BASE + slot * 2) & (XV_BUSES - 1);
		const int64_t level = object_word(xv, n, XV_SEND_BASE + slot * 2 + 1);
		const int64_t old = mix[bus];
		const int64_t deposit = ((int64_t)output * level) >> 15;
		if (deposit || bus == previous)
			mix[bus] = clamp24((bus == previous ? base : old) + deposit);
		previous = bus;
		base = old;
		seen |= (uint64_t)1 << bus;
	}
	*claimed |= seen;
}

static inline __attribute__((always_inline)) void run_voice(Xv *xv, int n, int64_t *mix, uint64_t *claimed)
{
	if (hold(xv, n))
	{
		emit(xv, n, 0, mix, claimed);
		return;
	}
	const int32_t input = step_source(xv, n);
	service_ramps(xv, n);
	const int32_t previous = wrap24(object_long(xv, n, XV_FILTER_OUTPUT));
	filter(xv, n, object_word(xv, n, XV_FILTER_TYPE) & 0xf, input);
	emit(xv, n, amplitude(xv, n, previous), mix, claimed);
	service_sends(xv, n);
}

/* ---------------------------------------------------------------- the paired structures */

static inline __attribute__((always_inline)) int32_t pair_smooth(int32_t *state, int32_t rate, int32_t x)
{
	const int32_t d = clamp24((int64_t)x - *state);
	*state = clamp24(*state + (((int64_t)d * rate) >> 15));
	return d;
}

static inline int pair_clip(int code)
{
	switch (code)
	{
	case 0xc: return 14;
	case 0xd: return 15;
	case 0xe: return 16;
	case 0xf: return 23;
	default: return 19;
	}
}

static inline __attribute__((always_inline)) int32_t pair_boost(int32_t gain, int clip, int32_t x)
{
	return (int32_t)clamp64(((int64_t)x * gain) >> 12, -((int64_t)1 << clip), ((int64_t)1 << clip) - 1);
}

static inline __attribute__((always_inline)) int32_t pair_ring(int32_t a, int32_t b)
{
	return clamp24(((int64_t)(a >> 4) * b) >> 15);
}

static void run_pair(Xv *xv, int n, int kind, int64_t *mix, uint64_t *claimed)
{
	if (hold(xv, n))
	{
		emit(xv, n, 0, mix, claimed);
		if (xv->running(n + 1))
			run_voice(xv, n + 1, mix, claimed);
		return;
	}
	const bool partner = xv->running(n + 1);
	const bool stands = partner && hold(xv, n + 1);
	const int32_t previous = wrap24(object_long(xv, n, XV_FILTER_OUTPUT));
	const int32_t w1 = step_source(xv, n);
	service_ramps(xv, n);
	if (stands)
	{
		emit(xv, n, wrap24(object_long(xv, n, XV_VOICE_OUTPUT)), mix, claimed);
		service_sends(xv, n);
		return;
	}
	int32_t w2 = 0;
	if (partner)
	{
		w2 = step_source(xv, n + 1);
		service_ramps(xv, n + 1);
	}

	const uint16_t types = object_word(xv, n, XV_FILTER_TYPE);
	const int type1 = types & 0xf, type2 = (types >> 4) & 0xf;
	int32_t state = wrap24(object_long(xv, n + 1, XV_PAIR_SMOOTH));
	const int clip = pair_clip(types >> 12);
	const int32_t rate = object_word(xv, n + 1, XV_PAIR_BOOST);
	const int32_t gain = object_word(xv, n, XV_PAIR_BOOST);

	int32_t out;
	switch (kind)
	{
	case XV_STRUCTURE_SUM:
		out = filter(xv, n, type1, pair_smooth(&state, rate, clamp24((int64_t)amplitude(xv, n, w1) + w2)));
		break;
	case XV_STRUCTURE_BOOST:
		out = filter(xv, n, type1, pair_smooth(&state, rate, pair_boost(gain, clip, clamp24((int64_t)amplitude(xv, n, w1) + w2))));
		break;
	case XV_STRUCTURE_BOOST_FILTERED:
		out = pair_smooth(&state, rate, pair_boost(gain, clip, filter(xv, n, type1, clamp24((int64_t)amplitude(xv, n, w1) + w2))));
		break;
	case XV_STRUCTURE_RING:
	case XV_STRUCTURE_RING_CARRIER:
		out = filter(xv, n, type1, pair_smooth(&state, rate, clamp24((int64_t)pair_ring(amplitude(xv, n, w1), w2) + (kind == XV_STRUCTURE_RING_CARRIER ? w2 : 0))));
		break;
	case XV_STRUCTURE_RING_FILTERED:
	case XV_STRUCTURE_RING_FILTERED_CARRIER:
		out = pair_smooth(&state, rate, clamp24((int64_t)pair_ring(amplitude(xv, n, filter(xv, n, type1, w1)), w2) + (kind == XV_STRUCTURE_RING_FILTERED_CARRIER ? w2 : 0)));
		break;
	default:
	{
		const int32_t y2 = filter(xv, n + 1, type2, w2);
		out = clamp24((int64_t)pair_ring(amplitude(xv, n, filter(xv, n, type1, w1)), y2) + (kind == XV_STRUCTURE_RING_BOTH_CARRIER ? y2 : 0));
		break;
	}
	}
	if (kind < XV_STRUCTURE_RING_BOTH)
		out = filter(xv, n + 1, type2, out);
	set_long(xv, n + 1, XV_PAIR_SMOOTH, (uint32_t)state & 0xffffff);
	set_long(xv, n, XV_FILTER_OUTPUT, (uint32_t)out & 0xffffff);
	const int32_t output = clamp24(((int64_t)previous * object_word(xv, n + 1, XV_AMPLITUDE)) >> 15);
	set_long(xv, n, XV_VOICE_OUTPUT, (uint32_t)output & 0xffffff);
	emit(xv, n, output, mix, claimed);
	service_sends(xv, n);
}

/* ---------------------------------------------------------------- the DSP */

static void row_changed(Xv *xv, int n)
{
	decode_row(xv, n);
	if (xv->recompiler)
		xv_recompiler_touched(xv->recompiler.get(), n);
}

static void decode_row(Xv *xv, int n)
{
	Xv::Row *r = &xv->rows[n];
	uint16_t control = r->w0;
	uint16_t bus = r->w1;
	const bool conditional = bit(r->w0, 15);
	if (!conditional)
		r->kind = XV_ROW_PLAIN;
	else if (bit(r->w0, 14))
		r->kind = XV_ROW_BRANCH;
	else if ((r->w1 & 0x0c00) == 0x0c00)
		r->kind = XV_ROW_JUMP;
	else
		r->kind = XV_ROW_PREDICATED;
	const bool predicated = r->kind == XV_ROW_PREDICATED;
	r->condition = r->w1 & 0xf;
	r->predicate = predicated ? (r->w1 >> 8) & 0xf : 0;
	r->argument = (r->w1 >> 4) & 0x3f;
	r->target = r->w1 & 0x3ff;
	r->displacement = (int8_t)((r->w1 >> 4) & 0xff);
	const bool parameter = predicated && r->predicate >= XV_PREDICATE_PARAMETER && r->predicate <= XV_PREDICATE_PARAMETER_STORE;
	const bool flow_memory = (r->kind == XV_ROW_BRANCH || r->kind == XV_ROW_JUMP) && bit(r->w1, 12);
	if (conditional)
	{
		control &= 0x3fff;
		if (bit(r->w1, 12) && (!bit(r->w1, 15) || predicated))
			control |= 0x4000;
		bus &= 0xe000;
	}
	r->mode = (bus >> 10) & 7;
	r->address = bus & 0x3ff;
	r->mode2 = (r->operand >> 10) & 7;
	r->address2 = r->operand & 0x3ff;
	const bool immediate_memory = !conditional && bit(control, 14) && bit(bus, 15);
	const bool second_tap = r->mode2 == XV_MEM_NONE && bit(r->address2, 9);
	r->second = flow_memory || ((parameter || bit(control, 14)) && (r->mode2 != XV_MEM_NONE || second_tap));
	const uint16_t literal = (flow_memory || immediate_memory || (r->second && (parameter || (predicated && bit(r->w1, 15))))) ? (r->operand & 0xe000) : r->second ? 0 : r->operand;
	r->coefficient = (int32_t)(int16_t)literal * 256;
	r->gated = predicated && (r->predicate == XV_PREDICATE_WRITE || r->predicate == XV_PREDICATE_SHIFT || r->predicate == XV_PREDICATE_SPECIAL);
	r->special = predicated && (r->predicate == XV_PREDICATE_SHIFT || r->predicate == XV_PREDICATE_SPECIAL);
	r->hold = !(control & 0x3ff0) && !(predicated && r->predicate <= XV_PREDICATE_SPECIAL);
	r->wrap = bit(control, 13);
	r->to_b = bit(control, 12);
	for (int f = 0; f < 2; f++)
	{
		uint16_t c = control;
		unsigned coefficient_mode = ((bus >> 13) & 7) | ((control & 1) << 3);
		unsigned source = (control >> 1) & 7;
		if (f && predicated)
		{
			const unsigned alternate = r->argument & 0xf;
			switch (r->predicate)
			{
			case XV_PREDICATE_LEFT: c = (c & ~0x0f00) | (alternate << 8); break;
			case XV_PREDICATE_RIGHT: c = (c & ~0x00f0) | (alternate << 4); break;
			case XV_PREDICATE_SOURCE: source = alternate & 7; break;
			case XV_PREDICATE_COEFFICIENT: coefficient_mode = alternate; break;
			}
		}
		Xv::Fields *d = &r->fields[f];
		d->left = (c >> 8) & 7;
		d->right = (c >> 4) & 7;
		d->negate_left = bit(c, 11);
		d->negate_right = bit(c, 7);
		d->source = source;
		d->multiply = bit(coefficient_mode, 2);
		d->cell_coefficient = bit(coefficient_mode, 3);
		d->shift = (0x4210 >> (4 * (coefficient_mode & 3))) & 0xf;
		const bool immediate = d->right == XV_RIGHT_K23 || d->right == XV_RIGHT_K19 || d->right == XV_RIGHT_K15;
		d->clamp = immediate && (d->left != XV_LEFT_ZERO || d->negate_right);
		if (d->right == XV_RIGHT_K23)
			d->immediate = (int32_t)literal * 16;
		else if (d->right == XV_RIGHT_K19)
			d->immediate = (int32_t)literal * 256;
		else
			d->immediate = (int32_t)(int16_t)literal * 4096;
	}
	const Xv::Fields *f = &r->fields[0];
	r->inert = !predicated && r->hold && !r->second && r->mode == XV_MEM_NONE && !r->address
			&& !f->multiply && !f->cell_coefficient && f->source == XV_SOURCE_R;

	const bool nop = !r->w0 && !r->w1;
	if (!nop && n > xv->rows_end)
		xv->rows_end = n;
	else if (nop && n == xv->rows_end)
		while (xv->rows_end >= 0 && !xv->rows[xv->rows_end].w0 && !xv->rows[xv->rows_end].w1)
			xv->rows_end--;
}

static void sort_transfers(Xv::Transfer *t, int count)
{
	for (int i = 1; i < count; i++)
	{
		const Xv::Transfer e = t[i];
		int j = i;
		for ( ; j > 0 && t[j - 1].slot > e.slot; j--)
			t[j] = t[j - 1];
		t[j] = e;
	}
}

static Xv::Transfer make_transfer(uint16_t slot, uint8_t kind, uint16_t cell, uint32_t offset)
{
	Xv::Transfer t = { slot, kind, cell, 0, offset };
	return t;
}

/* a fixed write whose cell a fixed read also returns to: the slot of that return, where a tap's component reaches it first */
static void share_returns(Xv *xv)
{
	const int lag = XV_SHARED_RETURN_LAG;
	for (int w = 0; w < xv->transfer_count; w++)
	{
		Xv::Transfer &t = xv->transfers[w];
		if (t.kind != XV_XFER_WRITE)
			continue;
		for (int r = 0; r < xv->transfer_count; r++)
		{
			const Xv::Transfer &e = xv->transfers[r];
			if (e.kind == XV_XFER_RETURN && e.cell == t.cell && e.slot + lag > t.slot)
			{
				t.shared = e.slot;
				break;
			}
		}
	}
}

static int32_t forwarded(const Xv *xv, const Xv::Transfer &t, int32_t value)
{
	for (uint32_t n = 0; n < xv->dsp.tap_count; n++)
	{
		const int component = t.cell - xv->tap_cell[n];
		if (component >= 0 && component < 3 && xv->tap_slot[n] < t.slot && xv->tap_slot[n] + 4 < t.shared)
			value = component == 2 ? (xv->tap_delay[n] & 15) * 0x80000 : xv->tap_fetched[n][component];
	}
	return value;
}

static void decode_transfers(Xv *xv)
{
	xv->transfer_count = 0;
	xv->transfers_stale = false;
	bool open = false, first = false;
	uint16_t read = 0, write = 0;
	unsigned fetch = 0, ready = 0;
	for (int n = 0; n < XV_RECORDS; n++)
	{
		const uint32_t word = xv->space[XV_SPACE_RECORDS + n] & 0xfffff;
		if ((word & 0xfc000) == 0xfc000)
		{
			write = XV_IBUS_STAGING | ((word >> 7) & 0x7f);
			read = XV_IBUS_STAGING | (word & 0x7f);
			open = first = true;
			fetch = ready = maxu32(fetch, ready) + 1;
		}
		else if (open && word)
		{
			const uint16_t slot = maxu32(fetch, ready);
			const uint32_t offset = word & 0x7ffff;
			if (bit(word, 19))
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_WRITE, write, offset);
				write = XV_IBUS_STAGING | ((write + 1) & 0x7f);
			}
			else
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_READ, n, offset);
				xv->transfers[xv->transfer_count++] = make_transfer(slot + 4, XV_XFER_RETURN, read, n);
				read = XV_IBUS_STAGING | ((read + 1) & 0x7f);
			}
			fetch = slot + 2;
			ready = slot + (first ? 3 : 2);
			first = false;
		}
		else
			fetch++;
	}
	sort_transfers(xv->transfers, xv->transfer_count);
	share_returns(xv);
}

uint32_t Xv::iram_r(uint16_t address) const
{
	return address < XV_IBUS_STATIC ? ring.at(address) : iram_static[address - XV_IBUS_STATIC];
}

int32_t Xv::cell_r(uint16_t at) const
{
	if (at < XV_IBUS_STATIC)
		return wrap24((int32_t)ring.at(ring_index(this, at)));
	if (at < XV_IBUS_MIX)
		return wrap24(iram_static[at - XV_IBUS_STATIC]);
	if (at < XV_IBUS_BANK)
		return bus[at - XV_IBUS_MIX];
	if (at < XV_IBUS_BANK_END)
		return bank_r(this, at - XV_IBUS_BANK);
	return high_cells[(at - XV_IBUS_BANK_END) & (XV_HIGH_CELLS - 1)];
}

void Xv::cell_w(uint16_t at, int32_t value)
{
	if (at < XV_IBUS_STATIC)
		ring.at(ring_index(this, at)) = value;
	else if (at < XV_IBUS_MIX)
		iram_static[at - XV_IBUS_STATIC] = value;
	else if (at < XV_IBUS_BANK)
		bus[at - XV_IBUS_MIX] = value;
}

static void swap_work(Xv *xv)
{
	xv->dsp.work_phase ^= 1;
	bind_work(xv);
}

static void return_w(Xv *xv, uint16_t cell, int32_t value, int order, bool later)
{
	if (cell >= XV_IBUS_MIX && cell < XV_IBUS_BANK)
	{
		int16_t *previous = &xv->return_order[later ? 1 : 0][cell - XV_IBUS_MIX];
		if (order < *previous)
			return;
		*previous = order;
		(later ? xv->bus_other : xv->bus)[cell - XV_IBUS_MIX] = value;
	}
	else
		xv->cell_w(cell, value);
}

static void run_transfers(Xv *xv)
{
	if (xv->transfers_stale)
		decode_transfers(xv);
	Xv::DspState *s = &xv->dsp;
	if (!xv->transfer_count && !s->tap_count)
		return;
	for (int i = 0; i < 2 * XV_WORK_CELLS; i++)
		(&xv->return_order[0][0])[i] = -1;

	int taps = 0;
	int tapped_low = 0x10000, tapped_high = -1;
	for (uint32_t n = 0; n < s->tap_count; n++)
	{
		tapped_low = min32(tapped_low, xv->tap_cell[n]);
		tapped_high = max32(tapped_high, xv->tap_cell[n] + 2);
		const uint16_t slot = xv->tap_slot[n];
		const int32_t whole = xv->tap_delay[n] >> 4;
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_FIRST, n, whole - (slot + 2) / XV_DSP_ROW_BUDGET);
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_SECOND, n, whole + 1 - (slot + 5) / XV_DSP_ROW_BUDGET);
		xv->tap_events[taps++] = make_transfer(slot + 4, XV_XFER_TAP_FRACTION, n, 0);
		xv->tap_events[taps++] = make_transfer(slot + 5, XV_XFER_TAP_FIRST_RETURN, n, 0);
		xv->tap_events[taps++] = make_transfer(slot + 7, XV_XFER_TAP_SECOND_RETURN, n, 0);
	}
	sort_transfers(xv->tap_events, taps);

	const auto run = [&](const Xv::Transfer &t) __attribute__((always_inline))
	{
		switch (t.kind)
		{
		case XV_XFER_WRITE:
			xv->eram_cells[eram_index(xv, t.offset)] = t.shared && t.cell >= tapped_low && t.cell <= tapped_high ? forwarded(xv, t, xv->cell_r(t.cell)) : xv->cell_r(t.cell);
			break;
		case XV_XFER_READ:
			xv->fetched[t.cell] = xv->eram_cells[eram_index(xv, t.offset)];
			break;
		case XV_XFER_RETURN:
			return_w(xv, t.cell, xv->fetched[t.offset], 2 * (t.slot - 4), false);
			break;
		case XV_XFER_TAP_FIRST:
		case XV_XFER_TAP_SECOND:
			xv->tap_fetched[t.cell][t.kind - XV_XFER_TAP_FIRST] = xv->eram_cells[eram_index(xv, t.offset)];
			break;
		default:
		{
			const int component = t.kind == XV_XFER_TAP_FRACTION ? 2 : t.kind - XV_XFER_TAP_FIRST_RETURN;
			int32_t value = 0;
			if (t.slot != XV_DSP_ROW_BUDGET - 1)
				value = component == 2 ? (xv->tap_delay[t.cell] & 15) * 0x80000 : xv->tap_fetched[t.cell][component];
			return_w(xv, xv->tap_cell[t.cell] + component, value, 2 * xv->tap_slot[t.cell] + 1, t.slot >= XV_DSP_ROW_BUDGET);
			break;
		}
		}
	};
	const Xv::Transfer *fixed = xv->transfers, *const fixed_end = fixed + xv->transfer_count;
	for (const Xv::Transfer *tap = xv->tap_events, *const tap_end = tap + taps; tap != tap_end; tap++)
	{
		for ( ; fixed != fixed_end && fixed->slot <= tap->slot; fixed++)
			run(*fixed);
		run(*tap);
	}
	for ( ; fixed != fixed_end; fixed++)
		run(*fixed);
	s->tap_count = 0;
}

void Xv::run_dsp(const int64_t *mix, uint64_t claimed)
{
	Xv::DspState *s = &dsp;
	swap_work(this);
	for (int line = 0; claimed; line++, claimed >>= 1)
		if (bit(claimed, 0))
			bus[line] = clamp24(mix[line]);
	run_transfers(this);
	for (uint32_t n = 0; n < s->late_count; n++)
		bus[late_cell[n] - XV_IBUS_MIX] = 0;
	s->late_count = 0;
	service_parameters(this);

	ring.seek(s->cursor & (XV_RING_CELLS - 1));
	if (recompiler)
		xv_recompiler_run(recompiler.get());
	if (host_any)
		host_events(this);
	s->cursor--;
	ramp_phase++;
}

/* ---------------------------------------------------------------- the state */

static void put_iram(StateWriter *w, void *user)
{
	const Xv *xv = static_cast<const Xv *>(user);
	for (int n = 0; n < XV_IBUS_IRAM_END; n++)
		w->put32(xv->iram_r(n));
}

static void get_iram(StateReader *r, void *user)
{
	Xv *xv = static_cast<Xv *>(user);
	xv->ring.pos = 0;
	for (int n = 0; n < XV_RING_CELLS; n++)
		xv->ring.cells[n] = r->get32();
	for (uint32_t &cell : xv->iram_static)
		cell = r->get32();
}

static bool state_restored(void *user)
{
	Xv *xv = static_cast<Xv *>(user);
	/* a stream from before the count register holds neither hint: every mark and the waiting place read zero */
	if (xv->finished_waiting == 0 && std::ranges::all_of(xv->mark, [](int8_t m) { return m == 0; }))
	{
		for (int n = 0; n < XV_OBJECTS; n++)
			xv->mark[n] = object_word(xv, n, XV_VOICE_CONTROL2) & XV_LOOP_COUNTED ? XV_COUNTED : XV_UNCOUNTED;
		xv->finished_waiting = XV_NONE_WAITING;
	}
	xv->rows_end = -1;
	for (int n = 0; n < XV_DSP_ROWS; n++)
		decode_row(xv, n);
	xv->transfers_stale = true;
	xv->io_stale = true;
	bind_work(xv);
	if (xv->recompiler)
		xv_recompiler_reset(xv->recompiler.get());
	return true;
}

void Xv::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->block(2, &object_regs[0][0], XV_OBJECTS * (XV_OBJECT_END - XV_OBJECT_BASE));
	reg->block(3, &cache[0][0], XV_OBJECTS * XV_CACHE_CELLS);
	reg->var(4, high_latch);
	reg->var(5, bus_latch);
	reg->var(6, read_latch);
	reg->var(7, run_pending);
	reg->array(8, row_stage);
	reg->block(9, space.get(), 0x10000);
	reg->custom(10, put_iram, get_iram, this);
	reg->var(11, address);
	reg->array(12, fifo);
	reg->var(13, fifo_write);
	reg->var(14, fifo_read);
	reg->var(15, irq_enable);
	reg->var(16, irq_pending);
	reg->array(17, irq_voice);
	reg->var(19, scan_select);
	reg->var(20, scan_read);
	reg->var(21, scan_write);
	reg->var(22, led_select);
	reg->array(23, led);
	reg->array(24, scan);
	reg->var(25, switch_state);
	reg->var(26, switch_changed);
	reg->var(27, switch_index);
	reg->var(28, scan_phase);
	reg->flag(29, int_state);
	reg->var(30, run_mask);
	for (unsigned id : { 18, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 74, 75, 76, 77, 78, 79, 80, 81, 82 })
		reg->retired(id);
	reg->array(state_hint(83), mark);
	reg->var(state_hint(84), finished_waiting);
	reg->field(41, rows.data(), XV_DSP_ROWS, &rows[0].w0);
	reg->field(42, rows.data(), XV_DSP_ROWS, &rows[0].w1);
	reg->field(43, rows.data(), XV_DSP_ROWS, &rows[0].operand);
	reg->block(44, eram.get(), XV_ERAM_CELLS);
	reg->array(45, work);
	reg->array(46, bank);
	reg->array(47, bank_next);
	reg->var(48, bank_live);
	reg->var(49, ramp_phase);
	reg->var(50, dsp.cursor);
	reg->var(51, dsp.work_phase);
	reg->array(52, dsp.acc);
	reg->var(53, dsp.product);
	reg->var(54, dsp.product_shift);
	reg->array(55, dsp.latch);
	reg->var(56, dsp.flag);
	reg->var(57, dsp.flag_carry);
	reg->var(58, dsp.last);
	reg->var(59, dsp.last_carry);
	reg->var(60, dsp.last_hold);
	reg->array(61, tap_cell);
	reg->array(62, tap_delay);
	reg->array(63, tap_slot);
	reg->var(64, dsp.tap_count);
	reg->array(65, late_cell);
	reg->var(66, dsp.late_count);
	reg->array(67, out);
	reg->array(state_hint(70), host_waiting);
	reg->var(state_hint(71), host_row);
	reg->after_load(state_restored, this);
}
}
