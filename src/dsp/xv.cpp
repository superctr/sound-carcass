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
static_assert(sizeof(std::unique_ptr<xv_recompiler_t, XvRecompilerFree>) == sizeof(xv_recompiler_t *),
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
bool Xv::running(int voice) const { return bit(run_mask, voice); }
static int object(const Xv *xv) { return xv->regs[XV_MODE] & (XV_OBJECTS - 1); }

static uint32_t ring_index(const Xv *xv, uint16_t address) { return (xv->dsp.cursor + address) & (XV_RING_CELLS - 1); }
static uint32_t eram_index(const Xv *xv, int32_t offset) { return (xv->dsp.cursor + offset) & (XV_ERAM_CELLS - 1); }
uint32_t xv_bank_slot(int index) { return (12 * index + XV_DSP_ROW_BUDGET - 42) % XV_DSP_ROW_BUDGET; }
static int32_t bank_r(const Xv *xv, int index) { return xv->dsp.steps >= xv_bank_slot(index) ? xv->bank_next[index] : xv->bank[index]; }
static inline __attribute__((always_inline)) uint32_t in_page(uint32_t address, uint32_t index) { return (address & ~XV_PAGE_MASK) | (index & XV_PAGE_MASK); }
static inline __attribute__((always_inline)) uint32_t in_bank(uint32_t address, uint32_t index) { return (address & ~XV_INDEX_MASK) | (index & XV_INDEX_MASK); }

uint8_t xv_ramp_threshold(uint8_t phase)
{
	uint8_t r = 0;
	for (int i = 0; i < 8; i++)
		r = (r << 1) | bit(phase, i);
	return r;
}

/* ---------------------------------------------------------------- the device */

static void row_changed(Xv *xv, int n);
static void decode_row(Xv *xv, int n);
static void hold_parameters(Xv *xv);
static void update_irq(Xv *xv);
static void raise_irq(Xv *xv, int reason, int voice);
static void present_switch(Xv *xv);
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
static void decode_io(Xv *xv);
static void decode_transfers(Xv *xv);
static void clear_memories(Xv *xv);

static void voice_default(Xv::Voice *v)
{
	memset(v, 0, sizeof(*v));
	v->fetching = true;
	v->region = XV_REGION_BEFORE;
	v->end_cell = -1;
	v->pair_ceiling = 1 << 19;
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
	pcm_interp_gp_weights(interp_weights);
	clock = clock_hz;
	space.reset(new (std::nothrow) uint32_t[0x10000]());
	eram.reset(new (std::nothrow) int32_t[XV_ERAM_CELLS]());
	if (!space || !eram)
		return false;
	recompiler.reset(xv_recompiler_create(this, alloc));
	bind_work(this);
	rows_end = -1;
	clear_memories(this);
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
	irq_waiting = {};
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
		voice_default(&xv->voices[n]);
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

static inline __attribute__((always_inline)) int structure(const Xv *xv, int n)
{
	if (n + 1 >= XV_OBJECTS || !xv->running(n))
		return XV_STRUCTURE_NONE;
	const int kind = (object_word(xv, n, XV_FILTER_TYPE) >> 8) & 0xf;
	switch (kind)
	{
	case XV_STRUCTURE_SUM: case XV_STRUCTURE_BOOST: case XV_STRUCTURE_BOOST_FILTERED:
	case XV_STRUCTURE_RING: case XV_STRUCTURE_RING_CARRIER: case XV_STRUCTURE_RING_FILTERED: case XV_STRUCTURE_RING_FILTERED_CARRIER:
	case XV_STRUCTURE_RING_BOTH: case XV_STRUCTURE_RING_BOTH_CARRIER:
		return kind;
	}
	return XV_STRUCTURE_NONE;
}

static void run_pair(Xv *xv, int n, int kind, int64_t *mix, uint64_t *claimed);
static void run_voice(Xv *xv, int n, int64_t *mix, uint64_t *claimed);

void Xv::frame()
{
	int64_t mix[XV_BUSES] = { 0 };
	uint64_t claimed = 0;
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
	run_dsp(mix, claimed);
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
		else if (word == XV_DATA_LOW || sixteen_bit(xv->address))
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
		for (int reason = 0; reason < XV_IRQ_REASONS; reason++)
			if (bit(data, reason) && xv->irq_waiting[reason])
			{
				const int voice = std::countr_zero(xv->irq_waiting[reason]);
				xv->irq_waiting[reason] &= ~((uint64_t)1 << voice);
				xv->irq_voice[reason] = voice;
				xv->irq_pending |= 1 << reason;
			}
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
		const uint16_t width = word < XV_START ? 0x3f : word < XV_CUTOFF_RAMP ? 0xfff : word < XV_CUTOFF_SLOPE ? 0x3ff
				: word < XV_FILTER_BAND ? 0xf : word < XV_SEND_BASE ? 0xff : 0x3f;
		xv->object_regs[voice][word - 1 - XV_OBJECT_BASE] = xv->high_latch & width;
	}
	xv->object_regs[voice][word - XV_OBJECT_BASE] = data;
	switch (word)
	{
	case XV_START + 1:
		launch(xv, voice);
		break;

	case XV_FILTER_BAND + 1:
		xv->voices[voice].filter_band = wrap24(object_long(xv, voice, XV_FILTER_BAND));
		break;

	case XV_FILTER_LOW + 1:
		xv->voices[voice].filter_low = wrap24(object_long(xv, voice, XV_FILTER_LOW));
		break;

	case XV_PAIR_SMOOTH + 1:
		xv->voices[voice].pair_smooth = wrap24(object_long(xv, voice, XV_PAIR_SMOOTH));
		break;

	case XV_FILTER_TYPE:
		switch (data >> 12)
		{
		case 0x9: case 0xa: case 0xb: break;
		case 0xc: xv->voices[voice].pair_ceiling = 1 << 14; break;
		case 0xd: xv->voices[voice].pair_ceiling = 1 << 15; break;
		case 0xe: xv->voices[voice].pair_ceiling = 1 << 16; break;
		case 0xf: xv->voices[voice].pair_ceiling = 1 << 23; break;
		default: xv->voices[voice].pair_ceiling = 1 << 19; break;
		}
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
			xv->run_pending = false;
			xv->run_mask = 0;
			for (int w = 0; w < 4; w++)
				xv->run_mask |= (uint64_t)xv->regs[XV_RUN_MASK + 3 - w] << (16 * w);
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
		return xv->cache[address & (XV_OBJECTS - 1)][(address - XV_SPACE_CACHE) / XV_OBJECTS];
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
		fifo_push(xv, xv->wave->load16((address + i) & XV_ADDRESS_MASK));
}

static void transfer_write(Xv *xv)
{
	const uint32_t address = ((uint32_t)xv->regs[XV_WRITE_ADDRESS] << 16) | xv->regs[XV_WRITE_ADDRESS + 1];
	const uint32_t length = ((uint32_t)xv->regs[XV_WRITE_LENGTH] << 16) | xv->regs[XV_WRITE_LENGTH + 1];
	for (uint32_t i = 0; i < length && i < XV_FIFO_DEPTH; i++)
		xv->wave->store((address + i) & XV_ADDRESS_MASK, xv->fifo[i]);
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

static void raise_irq(Xv *xv, int reason, int voice)
{
	if (bit(xv->irq_pending, reason))
	{
		xv->irq_waiting[reason] |= (uint64_t)1 << voice;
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

static inline __attribute__((always_inline)) uint16_t ramp_step(uint16_t current, uint16_t target, uint16_t *control_p, int32_t *slope_p, int use, bool event_free, uint8_t threshold)
{
	uint16_t control = *control_p;
	int32_t slope = *slope_p;
	uint16_t result;
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		return current;
	const bool curve = control & XV_RAMP_CURVE;
	if (!curve && !(control & XV_RAMP_REUSE))
	{
		const int32_t product = ((int32_t)target - (int32_t)current) * ramp_rate[control & 15];
		slope = (product >> 7) | ((product & 0x7f) ? 1 : 0);
	}
	control |= XV_RAMP_REUSE;
	const bool event = control & XV_RAMP_EVENT;
	const bool short_end = use == XV_USE_SEND && !event;
	if (!short_end && (!curve || use == XV_USE_PARAMETER) && current == target && (!event || event_free))
	{
		control |= XV_RAMP_HOLD;
		result = current;
		goto out;
	}
	{
		int32_t next = (int32_t)current + (slope >> 8) + ((slope & 0xff) > threshold);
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
			if (!event || event_free)
				control |= XV_RAMP_HOLD;
		}
		else if (curve)
			slope = max32(-0x80000, slope - ramp_acceleration[control & 15]);
		result = clamp64(next, 0, 0xffff);
	}
out:
	*control_p = control;
	*slope_p = slope;
	return result;
}

uint16_t xv_ramp(uint16_t current, uint16_t target, uint16_t *control, int32_t *slope, int use, bool event_free, uint8_t threshold)
{
	return ramp_step(current, target, control, slope, use, event_free, threshold);
}

static inline __attribute__((always_inline)) void service_coefficient(Xv *xv, int n, int i)
{
	const int command = XV_CUTOFF_RAMP + 2 * i;
	uint16_t control = object_word(xv, n, command);
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		return;
	const int reason = XV_IRQ_CUTOFF_LANDED + i;
	int32_t slope = sext(object_long(xv, n, XV_CUTOFF_SLOPE + 2 * i), 20);
	*object_ref(xv, n, XV_CUTOFF + i) = ramp_step(object_word(xv, n, XV_CUTOFF + i), object_word(xv, n, command + 1), &control, &slope, XV_USE_COEFFICIENT, !bit(xv->irq_pending, reason), xv->threshold);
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
	*object_ref(xv, n, level) = ramp_step(object_word(xv, n, level), object_word(xv, n, command + 1), &control, &slope, XV_USE_SEND, !bit(xv->irq_pending, reason), xv->threshold);
	*object_ref(xv, n, command) = control;
	set_long(xv, n, XV_SEND_SLOPE_A + 2 * i, slope & 0xfffff);
	if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
		raise_irq(xv, reason, n);
}

static inline __attribute__((always_inline)) void service_pitch(Xv *xv, int n)
{
	uint16_t control = object_word(xv, n, XV_PITCH_RAMP);
	if ((control & (XV_PITCH_REUSE | XV_PITCH_HOLD)) == (XV_PITCH_REUSE | XV_PITCH_HOLD))
		return;
	const int32_t current = object_long(xv, n, XV_PITCH_STEP) & 0x3fffff;
	const int32_t target = ((control & 7) << 16) | object_word(xv, n, XV_PITCH_RAMP + 1);
	int32_t slope = sext(object_long(xv, n, XV_PITCH_SLOPE), 22);
	if (!(control & XV_PITCH_REUSE))
	{
		const int32_t product = (target - current) * ramp_rate[(control >> 3) & 15];
		slope = (product >> 7) | ((product & 0x7f) ? 1 : 0);
		control |= XV_PITCH_REUSE;
		set_long(xv, n, XV_PITCH_SLOPE, slope & 0x3fffff);
	}
	if (!(control & XV_PITCH_HOLD))
	{
		int32_t next = current + (slope >> 8) + ((slope & 0xff) > xv->threshold);
		if (current == target || (slope < 0 ? next < target : next > target))
		{
			next = target;
			if (!(control & XV_PITCH_EVENT) || !bit(xv->irq_pending, XV_IRQ_PITCH_LANDED))
			{
				control |= XV_PITCH_HOLD;
				if (control & XV_PITCH_EVENT)
					raise_irq(xv, XV_IRQ_PITCH_LANDED, n);
			}
		}
		set_long(xv, n, XV_PITCH_STEP, clamp64(next, 0, 0x3fffff));
	}
	*object_ref(xv, n, XV_PITCH_RAMP) = control;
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
		const uint16_t next = xv_ramp(xv->bank[p] >> 8, object_word(xv, p, XV_BLOCK_CONTROL + 1), &control, &slope, XV_USE_PARAMETER, !bit(xv->irq_pending, XV_IRQ_PARAMETER_LANDED), xv->threshold);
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

static inline __attribute__((always_inline)) uint32_t cell_of(uint32_t sample, bool wide)
{
	const int bank = (sample >> 25) & 7;
	if (wide || bank == XV_BANK_BYTE_WIDE)
		return sample & XV_ADDRESS_MASK;
	return (sample & XV_ADDRESS_MASK & ~0x1ffffffu) | ((sample & XV_ADDRESS_MASK) >> 1 & 0x1ffffffu);
}

static inline __attribute__((always_inline)) uint8_t sample_byte(const Xv *xv, uint32_t sample)
{
	if (((sample >> 25) & 7) == XV_BANK_BYTE_WIDE)
		return xv->wave->load8(cell_of(sample, false));
	const uint16_t cell = xv->wave->load16(cell_of(sample, false));
	return bit(sample, 0) ? cell >> 8 : cell & 0xff;
}

static inline __attribute__((always_inline)) uint16_t exponent_word(const Xv *xv, uint32_t address)
{
	const uint32_t at = in_page(address, (address & XV_PAGE_MASK & ~0x3fu) >> 5);
	return sample_byte(xv, at) | (sample_byte(xv, at + 1) << 8);
}

static void launch(Xv *xv, int n)
{
	Xv::Voice *v = &xv->voices[n];
	v->fetching = true;
	v->backward = bit(object_word(xv, n, XV_VOICE_CONTROL2), 5);
	v->region = XV_REGION_BEFORE;
	v->scaled = false;
	v->end_cell = -1;
	v->lap = false;
	set_long(xv, n, XV_PHASE, 0);
	*object_ref(xv, n, XV_VOICE_CONTROL2) &= 0x1fff;
	*object_ref(xv, n, XV_ACCUMULATOR) = 0;
}

static inline __attribute__((always_inline)) address_step_t advance(uint32_t loop, uint32_t end, int mode, address_step_t s)
{
	const uint32_t index = s.address & XV_INDEX_MASK;

	if (!s.backward)
	{
		if (index < end)
			return (address_step_t){ in_bank(s.address, index + 1), false, false };
		switch (mode)
		{
		case XV_LOOP_FORWARD: return (address_step_t){ in_bank(s.address, loop), false, true };
		case XV_LOOP_ALTERNATE: return (address_step_t){ s.address, true, true };
		default: return (address_step_t){ s.address, false, false };
		}
	}

	if (mode == XV_LOOP_ALTERNATE)
		return index <= loop ? (address_step_t){ s.address, false, true } : (address_step_t){ in_bank(s.address, index - 1), true, false };
	if (index > end)
		return (address_step_t){ in_bank(s.address, index - 1), true, false };
	return mode == XV_LOOP_FORWARD ? (address_step_t){ in_bank(s.address, loop), true, true } : (address_step_t){ s.address, true, false };
}

static inline __attribute__((always_inline)) void cross(Xv *xv, int n, uint32_t loop, uint32_t end, uint16_t control, uint32_t address)
{
	Xv::Voice *v = &xv->voices[n];
	const uint32_t index = address & XV_INDEX_MASK;
	uint8_t region;
	if (index == end)
		region = XV_REGION_END;
	else if (index == loop)
		region = XV_REGION_LOOP;
	else
	{
		v->region = XV_REGION_BEFORE;
		return;
	}
	const bool arrived = region != v->region;
	v->region = region;
	const int condition = (control >> 8) & 3;
	if (region == (bit(control, 6) ? XV_REGION_LOOP : XV_REGION_END))
		v->scaled = true;
	if (arrived && ((region == XV_REGION_END && condition == XV_END_AT_END) || (region == XV_REGION_LOOP && condition == XV_END_INSIDE_LOOP)))
		raise_irq(xv, XV_IRQ_FINISHED, n);
}

static void fill(Xv *xv, int n, int consumer)
{
	Xv::Voice *v = &xv->voices[n];
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const bool wide = !bit(control, 12);
	const int mode = (control >> 10) & 3;
	const uint32_t loop = object_long(xv, n, XV_LOOP_START) & XV_INDEX_MASK;
	const uint32_t end = object_long(xv, n, XV_END) & XV_INDEX_MASK;
	uint16_t *flags = object_ref(xv, n, XV_VOICE_CONTROL2);
	int producer = (*flags >> 8) & 31;
	uint32_t acc = ((*flags & 0xe000) << 3) | object_word(xv, n, XV_ACCUMULATOR);
	address_step_t s = { object_long(xv, n, XV_START) & XV_ADDRESS_MASK, v->backward, false };
	uint32_t *cache = xv->cache[n];
	uint32_t shifts_at = ~0u, last = ~0u;
	uint8_t shifts = 0;
	while (((producer - consumer - 1) & 31) < XV_CACHE_AHEAD)
		for (int count = 4 - (s.address & 3); count; count--)
		{
			const bool fetched = v->fetching;
			if (fetched)
			{
				if (wide)
					acc = ((uint32_t)(int16_t)xv->wave->load16(cell_of(s.address, true)) & 0x3ffff) | ((uint32_t)v->lap << 18);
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
					acc = (acc + (uint32_t)(exponent > 10 ? 0 : (int8_t)byte * (1 << exponent))) & 0x7ffff;
					last = s.address;
				}
				cross(xv, n, loop, end, control, s.address);
				if (mode == XV_LOOP_NONE && v->region == XV_REGION_END)
				{
					v->fetching = false;
					v->end_cell = producer;
				}
				else
				{
					s = advance(loop, end, mode, s);
					v->lap ^= s.wrapped;
				}
			}
			cache[producer & (XV_CACHE_CELLS - 1)] = fetched ? acc : 0;
			producer = (producer + 1) & 31;
		}
	if (last != ~0u)
		*object_ref(xv, n, XV_EXPONENTS) = exponent_word(xv, last);
	*flags = (*flags & 0x00df) | (s.backward << 5) | (producer << 8) | ((acc >> 3) & 0xe000);
	*object_ref(xv, n, XV_ACCUMULATOR) = acc & 0xffff;
	set_long(xv, n, XV_START, s.address);
	v->backward = s.backward;
}

static inline __attribute__((always_inline)) int32_t source_gain(int32_t quarters, int gain)
{
	const int e = gain >> 1;
	if (bit(gain, 0))
		return clamp24(((int64_t)quarters * odd_gain[e]) >> (17 - e));
	return clamp24(e >= 3 ? (int64_t)quarters * ((int64_t)1 << (e - 3)) : (int64_t)quarters >> (3 - e));
}

static inline __attribute__((always_inline)) int32_t interpolate(const Xv *xv, int n, uint32_t phase, int gain)
{
	const int narrow = bit(object_word(xv, n, XV_VOICE_CONTROL), 12) ? 13 : 14;
	const int consumer = phase >> 16;
	const int fraction = (phase >> 9) & 0x7f;
	const int32_t c0 = xv->interp_weights[0][fraction], c1 = xv->interp_weights[1][fraction], c2 = xv->interp_weights[2][fraction];
	const int32_t weight[4] = { 4096 - c0, c0 - c1, c1 - c2, c2 };
	int32_t sum = 0;
	for (int i = 0; i < 4; i++)
	{
		const uint32_t cell = xv->cache[n][(consumer + i) & (XV_CACHE_CELLS - 1)];
		sum += (int32_t)(((int64_t)((int32_t)(cell << narrow) >> narrow) * weight[i]) >> 8);
	}
	return source_gain(sext(sum, 21) >> 2, gain);
}

/* under word 0x60 bit 7, once the cache is filled: the phase less the low byte
 * of word 0x75 in 256ths, and if the cell four past it is on another lap, the
 * phase moves there and on by the high byte, on that cell's lap */
static inline __attribute__((always_inline)) uint32_t seam(const Xv *xv, int n, uint32_t phase)
{
	const uint16_t seams = object_word(xv, n, XV_LOOP_FRACTION + 1);
	const uint32_t probe = ((phase & XV_PHASE_MASK) - ((uint32_t)(seams & 0xff) << 8)) & XV_PHASE_MASK;
	const bool lap = bit(xv->cache[n][((probe >> 16) + 4) & (XV_CACHE_CELLS - 1)], 18);
	if (lap == bit(phase, 21))
		return phase;
	return ((probe + (4u << 16) + ((uint32_t)(seams >> 8) << 8)) & XV_PHASE_MASK) | (lap ? XV_PHASE_LAP : 0);
}

/* the sample at the phase; a voice of format 2 fetches nothing and sources
 * the phase's low twenty bits as sixteenths, one of format 3 full scale */
static inline __attribute__((always_inline)) int32_t source(Xv *xv, int n, int gain)
{
	Xv::Voice *v = &xv->voices[n];
	uint32_t phase = object_long(xv, n, XV_PHASE) & (XV_PHASE_MASK | XV_PHASE_LAP);
	int consumer = (phase >> 16) & 31;
	if (v->end_cell == consumer)
	{
		set_long(xv, n, XV_PHASE, (phase & XV_PHASE_LAP) | ((uint32_t)consumer << 16));
		return 0;
	}
	int32_t sample;
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const int format = (control >> 12) & 3;
	if (format == XV_FORMAT_FULL)
		sample = source_gain(0x7fff * 4, gain);
	else if (format == XV_FORMAT_IDLE)
		sample = source_gain(sext(phase & 0xfffff, 20) >> 2, gain);
	else
	{
		if ((((object_word(xv, n, XV_VOICE_CONTROL2) >> 8) - consumer - 1) & 31) < XV_CACHE_AHEAD)
			fill(xv, n, consumer);
		if (bit(control, 7))
		{
			phase = seam(xv, n, phase);
			consumer = (phase >> 16) & 31;
		}
		sample = interpolate(xv, n, phase, gain);
	}

	uint32_t step = object_long(xv, n, XV_PITCH_STEP) & 0x3fffff;
	if (v->scaled)
		step = ((uint64_t)step * object_word(xv, n, XV_WAVE_SCALE + 1)) >> 15;
	int64_t next = (int64_t)(phase & XV_PHASE_MASK) + step;
	if (v->end_cell >= 0 && (next >> 16) - consumer >= ((v->end_cell - consumer) & 31))
		next = (int64_t)v->end_cell << 16;
	set_long(xv, n, XV_PHASE, ((uint32_t)next & XV_PHASE_MASK) | (phase & XV_PHASE_LAP));
	return sample;
}

/* ---------------------------------------------------------------- the filter, the amplitude, the sends */

static inline __attribute__((always_inline)) int32_t filter(Xv *xv, int n, int type, int32_t sample)
{
	Xv::Voice *v = &xv->voices[n];
	const int32_t f = object_word(xv, n, XV_CUTOFF);
	const int32_t q = object_word(xv, n, XV_RESONANCE);
	const int32_t band = v->filter_band;
	int32_t out = sample;

	if (type >= XV_FILTER_HIGH_POLE && type < XV_FILTER_TYPES)
	{
		const int32_t high = clamp24((int64_t)sample - band);
		v->filter_band = clamp24(band + (((int64_t)f * high) >> 15));
		const int32_t tap = type == XV_FILTER_HIGH_POLE ? band : high;
		out = clamp24((type == XV_FILTER_HIGH_POLE ? high : band) + (((int64_t)q * tap) >> 15));
	}
	else if (type < XV_FILTER_HIGH_POLE)
	{
		const int32_t damping = type < XV_FILTER_LOW_SHELF ? (int32_t)(((int64_t)q * band) >> 15) : band;
		const int32_t low = clamp24(v->filter_low + (((int64_t)f * band) >> 15));
		const int32_t high = clamp24((int64_t)sample - low - damping);
		v->filter_low = low;
		v->filter_band = clamp24(band + (((int64_t)f * high) >> 15));

		switch (type)
		{
		case XV_FILTER_LPF: out = low; break;
		case XV_FILTER_BPF: out = v->filter_band; break;
		case XV_FILTER_HPF: out = high; break;
		case XV_FILTER_PKG: out = clamp24((int64_t)low - high); break;
		case XV_FILTER_NOTCH: out = clamp24((int64_t)sample - damping); break;
		case XV_FILTER_LOW_SHELF: out = clamp24(sample + (((int64_t)q * low) >> 14)); break;
		case XV_FILTER_PEAK: out = clamp24(sample + (((int64_t)q * v->filter_band) >> 14)); break;
		default: out = clamp24(sample + ((q * ((int64_t)sample - low - band)) >> 14)); break;
		}
	}
	set_long(xv, n, XV_FILTER_BAND, (uint32_t)v->filter_band & 0xffffff);
	set_long(xv, n, XV_FILTER_LOW, (uint32_t)v->filter_low & 0xffffff);
	set_long(xv, n, XV_FILTER_OUTPUT, (uint32_t)out & 0xffffff);
	return out;
}

static inline __attribute__((always_inline)) void service_ramps(Xv *xv, int n)
{
	for (int i = 0; i < 3; i++)
		service_coefficient(xv, n, i);
	for (int i = 0; i < 2; i++)
		service_send(xv, n, i);
	service_pitch(xv, n);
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

static void run_voice(Xv *xv, int n, int64_t *mix, uint64_t *claimed)
{
	if (!xv->running(n))
		return;
	const int32_t input = source(xv, n, object_word(xv, n, XV_VOICE_CONTROL) & 0xf);
	service_ramps(xv, n);
	emit(xv, n, amplitude(xv, n, filter(xv, n, object_word(xv, n, XV_FILTER_TYPE) & 0xf, input)), mix, claimed);
}

/* ---------------------------------------------------------------- the paired structures */

static inline __attribute__((always_inline)) int32_t pair_smooth(Xv::Voice *partner, int32_t rate, int32_t x)
{
	const int32_t d = clamp24((int64_t)x - partner->pair_smooth);
	partner->pair_smooth = clamp24(partner->pair_smooth + ((int64_t)d * rate) / (1 << 15));
	return d;
}

static inline __attribute__((always_inline)) int32_t pair_boost(int32_t gain, int32_t ceiling, int32_t x)
{
	return (int32_t)clamp64(((int64_t)x * gain) / (1 << 8), -ceiling, ceiling);
}

static inline __attribute__((always_inline)) int32_t pair_ring(int32_t a, int32_t b)
{
	return clamp24(((int64_t)a * b) / (1 << 15));
}

static void run_pair(Xv *xv, int n, int kind, int64_t *mix, uint64_t *claimed)
{
	const int32_t w1 = source(xv, n, object_word(xv, n, XV_VOICE_CONTROL) & 7);
	service_ramps(xv, n);
	int32_t w2 = 0;
	if (xv->running(n + 1))
	{
		w2 = source(xv, n + 1, object_word(xv, n + 1, XV_VOICE_CONTROL) & 7);
		service_ramps(xv, n + 1);
	}

	const uint16_t types = object_word(xv, n, XV_FILTER_TYPE);
	const int type1 = types & 0xf, type2 = (types >> 4) & 0xf;
	Xv::Voice *partner = &xv->voices[n + 1];
	const int32_t ceiling = xv->voices[n].pair_ceiling;
	const int32_t rate = object_word(xv, n + 1, XV_PAIR_BOOST);
	const int32_t gain = object_word(xv, n, XV_PAIR_BOOST);

	int32_t out;
	switch (kind)
	{
	case XV_STRUCTURE_SUM:
		out = filter(xv, n, type1, pair_smooth(partner, rate, clamp24((int64_t)amplitude(xv, n, w1) + w2)));
		break;
	case XV_STRUCTURE_BOOST:
		out = filter(xv, n, type1, pair_smooth(partner, rate, pair_boost(gain, ceiling, clamp24((int64_t)amplitude(xv, n, w1) + w2))));
		break;
	case XV_STRUCTURE_BOOST_FILTERED:
		out = pair_smooth(partner, rate, pair_boost(gain, ceiling, filter(xv, n, type1, clamp24((int64_t)amplitude(xv, n, w1) + w2))));
		break;
	case XV_STRUCTURE_RING:
	case XV_STRUCTURE_RING_CARRIER:
		out = filter(xv, n, type1, pair_smooth(partner, rate, clamp24((int64_t)pair_ring(amplitude(xv, n, w1), w2) + (kind == XV_STRUCTURE_RING_CARRIER ? w2 : 0))));
		break;
	case XV_STRUCTURE_RING_FILTERED:
	case XV_STRUCTURE_RING_FILTERED_CARRIER:
		out = pair_smooth(partner, rate, clamp24((int64_t)pair_ring(amplitude(xv, n, filter(xv, n, type1, w1)), w2) + (kind == XV_STRUCTURE_RING_FILTERED_CARRIER ? w2 : 0)));
		break;
	default:
	{
		const int32_t y2 = filter(xv, n + 1, type2, w2);
		out = clamp24((int64_t)pair_ring(amplitude(xv, n, filter(xv, n, type1, w1)), y2) + (kind == XV_STRUCTURE_RING_BOTH_CARRIER ? y2 : 0));
		emit(xv, n, amplitude(xv, n + 1, out), mix, claimed);
		return;
	}
	}
	emit(xv, n, amplitude(xv, n + 1, filter(xv, n + 1, type2, out)), mix, claimed);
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
		if (bit(r->w1, 12) && !bit(r->w1, 15))
			control |= 0x4000;
		bus &= 0xe000;
	}
	r->mode = (bus >> 10) & 7;
	r->address = bus & 0x3ff;
	r->mode2 = (r->operand >> 10) & 7;
	r->address2 = r->operand & 0x3ff;
	const bool immediate_memory = !conditional && bit(control, 14) && bit(bus, 15);
	r->second = flow_memory || ((parameter || bit(control, 14)) && r->mode2 != XV_MEM_NONE);
	const uint16_t literal = (flow_memory || immediate_memory || (r->second && parameter)) ? (r->operand & 0xe000) : r->second ? 0 : r->operand;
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
	Xv::Transfer t = { slot, kind, cell, offset };
	return t;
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
			if (bit(word, 19))
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_WRITE, write, word & 0x7ffff);
				write = XV_IBUS_STAGING | ((write + 1) & 0x7f);
			}
			else
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_READ, n, word & 0x7ffff);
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
	return xv_high_cell(at);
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
	for (uint32_t n = 0; n < s->tap_count; n++)
	{
		const uint16_t slot = xv->tap_slot[n];
		const int32_t whole = xv->tap_delay[n] >> 4;
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_FIRST, n, whole - (slot + 2) / XV_DSP_ROW_BUDGET);
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_SECOND, n, whole + 1 - (slot + 5) / XV_DSP_ROW_BUDGET);
		xv->tap_events[taps++] = make_transfer(slot + 4, XV_XFER_TAP_FRACTION, n, 0);
		xv->tap_events[taps++] = make_transfer(slot + 5, XV_XFER_TAP_FIRST_RETURN, n, 0);
		xv->tap_events[taps++] = make_transfer(slot + 7, XV_XFER_TAP_SECOND_RETURN, n, 0);
	}
	sort_transfers(xv->tap_events, taps);

	int fixed = 0, tap = 0;
	while (fixed < xv->transfer_count || tap < taps)
	{
		const bool record = tap == taps || (fixed < xv->transfer_count && xv->transfers[fixed].slot <= xv->tap_events[tap].slot);
		Xv::Transfer t = record ? xv->transfers[fixed++] : xv->tap_events[tap++];
		switch (t.kind)
		{
		case XV_XFER_WRITE:
			xv->eram[eram_index(xv, t.offset)] = xv->cell_r(t.cell);
			break;
		case XV_XFER_READ:
			xv->fetched[t.cell] = xv->eram[eram_index(xv, t.offset)];
			break;
		case XV_XFER_RETURN:
			return_w(xv, t.cell, xv->fetched[t.offset], 2 * (t.slot - 4), false);
			break;
		case XV_XFER_TAP_FIRST:
		case XV_XFER_TAP_SECOND:
			xv->tap_fetched[t.cell][t.kind - XV_XFER_TAP_FIRST] = xv->eram[eram_index(xv, t.offset)];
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
	}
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
	reg->array(18, irq_waiting);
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
	reg->flag_field(31, voices.data(), XV_OBJECTS, &voices[0].backward);
	reg->flag_field(32, voices.data(), XV_OBJECTS, &voices[0].fetching);
	reg->field(33, voices.data(), XV_OBJECTS, &voices[0].lap);
	reg->field(34, voices.data(), XV_OBJECTS, &voices[0].region);
	reg->flag_field(35, voices.data(), XV_OBJECTS, &voices[0].scaled);
	reg->field(36, voices.data(), XV_OBJECTS, &voices[0].end_cell);
	reg->field(37, voices.data(), XV_OBJECTS, &voices[0].filter_low);
	reg->field(38, voices.data(), XV_OBJECTS, &voices[0].filter_band);
	reg->field(39, voices.data(), XV_OBJECTS, &voices[0].pair_smooth);
	reg->field(40, voices.data(), XV_OBJECTS, &voices[0].pair_ceiling);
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
	reg->after_load(state_restored, this);
}
}
