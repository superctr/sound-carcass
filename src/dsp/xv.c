#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "dsp/xv.h"
#include "core/state.h"

#define BIT(x, n) (((x) >> (n)) & 1)

static const int16_t interp_weights[3][128] = {
	{
		3385, 3401, 3417, 3432, 3448, 3463, 3478, 3492, 3506, 3521, 3535, 3548, 3562, 3575, 3588, 3601,
		3614, 3626, 3638, 3650, 3662, 3673, 3685, 3696, 3707, 3718, 3728, 3739, 3749, 3759, 3768, 3778,
		3787, 3796, 3805, 3814, 3823, 3831, 3839, 3847, 3855, 3863, 3870, 3878, 3885, 3892, 3899, 3905,
		3912, 3918, 3924, 3930, 3936, 3942, 3948, 3953, 3958, 3963, 3968, 3973, 3978, 3983, 3987, 3991,
		3995, 4000, 4004, 4007, 4011, 4015, 4018, 4022, 4025, 4028, 4031, 4034, 4037, 4040, 4042, 4045,
		4047, 4050, 4052, 4054, 4057, 4059, 4061, 4063, 4064, 4066, 4068, 4070, 4071, 4073, 4074, 4076,
		4077, 4078, 4079, 4081, 4082, 4083, 4084, 4085, 4086, 4086, 4087, 4088, 4089, 4089, 4090, 4091,
		4091, 4092, 4092, 4093, 4093, 4094, 4094, 4094, 4094, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
	},
	{
		 710,  726,  742,  758,  775,  792,  809,  826,  844,  861,  879,  897,  915,  933,  952,  971,
		 990, 1009, 1028, 1047, 1067, 1087, 1106, 1126, 1147, 1167, 1188, 1208, 1229, 1250, 1271, 1292,
		1314, 1335, 1357, 1379, 1400, 1423, 1445, 1467, 1489, 1512, 1534, 1557, 1580, 1602, 1625, 1648,
		1671, 1695, 1718, 1741, 1764, 1788, 1811, 1835, 1858, 1882, 1906, 1929, 1953, 1977, 2000, 2024,
		2048, 2071, 2095, 2119, 2143, 2166, 2190, 2214, 2237, 2261, 2284, 2308, 2331, 2355, 2378, 2401,
		2425, 2448, 2471, 2494, 2517, 2539, 2562, 2585, 2607, 2630, 2652, 2674, 2696, 2718, 2740, 2762,
		2783, 2805, 2826, 2847, 2868, 2889, 2910, 2931, 2951, 2971, 2991, 3011, 3031, 3051, 3070, 3089,
		3108, 3127, 3146, 3164, 3182, 3200, 3218, 3236, 3253, 3271, 3288, 3304, 3321, 3338, 3354, 3370,
	},
	{
		   0,    0,    0,    1,    1,    1,    2,    2,    3,    3,    3,    4,    4,    5,    5,    6,
		   6,    7,    8,    8,    9,   10,   10,   11,   12,   13,   14,   15,   16,   17,   18,   19,
		  20,   22,   23,   24,   26,   27,   29,   30,   32,   34,   36,   38,   40,   42,   44,   46,
		  49,   51,   53,   56,   59,   62,   65,   68,   71,   74,   77,   81,   84,   88,   92,   96,
		 100,  104,  109,  113,  118,  122,  127,  132,  137,  143,  148,  154,  160,  165,  171,  178,
		 184,  191,  197,  204,  211,  219,  226,  234,  241,  249,  257,  266,  274,  283,  292,  301,
		 310,  319,  329,  339,  349,  359,  369,  380,  391,  402,  413,  424,  436,  448,  460,  472,
		 484,  497,  510,  523,  536,  549,  563,  577,  591,  605,  619,  634,  648,  663,  679,  694,
	},
};

static const int32_t ramp_rate[XV_RATE_CODES] = {
	368, 184, 124, 92, 74, 62, 54, 46, 41, 37, 31, 27, 23, 21, 19, 15 };

static const int32_t ramp_acceleration[XV_RATE_CODES] = {
	896, 768, 640, 512, 448, 384, 320, 256, 224, 192, 160, 128, 112, 96, 80, 64 };

static const int32_t odd_gain[8] = { 0x5a40, 0x5a60, 0x5a60, 0x5a60, 0x5a64, 0x5a66, 0x5a67, 0x5a67 };

typedef struct wave_cell
{
	int32_t mantissa;
	int exponent;
} wave_cell_t;

typedef struct address_step
{
	uint32_t address;
	bool backward;
	bool wrapped;
} address_step_t;

static int32_t sext(uint32_t value, int bits) { return (int32_t)(value << (32 - bits)) >> (32 - bits); }
static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
static uint32_t maxu32(uint32_t a, uint32_t b) { return a > b ? a : b; }
static int32_t clamp24(int64_t value) { return (int32_t)clamp64(value, -0x800000, 0x7fffff); }
static int32_t wrap19(int32_t value) { return (int32_t)((uint32_t)value << 13) >> 13; }
static int32_t wrap18(int32_t value) { return (int32_t)((uint32_t)value << 14) >> 14; }
static int32_t wrap24(int32_t value) { return (int32_t)((uint32_t)value << 8) >> 8; }
static int countr_zero64(uint64_t value) { return value ? __builtin_ctzll(value) : 64; }

static uint16_t object_word(const xv_t *xv, int voice, int word) { return xv->object_regs[voice][word - XV_OBJECT_BASE]; }
static uint16_t *object_ref(xv_t *xv, int voice, int word) { return &xv->object_regs[voice][word - XV_OBJECT_BASE]; }
static uint32_t object_long(const xv_t *xv, int voice, int word) { return ((uint32_t)object_word(xv, voice, word) << 16) | object_word(xv, voice, word + 1); }
bool xv_running(const xv_t *xv, int voice) { return BIT(xv->run_mask, voice); }
static int object(const xv_t *xv) { return xv->regs[XV_MODE] & (XV_OBJECTS - 1); }

static uint32_t ring_index(const xv_t *xv, uint16_t address) { return (xv->dsp.cursor + address) & (XV_RING_CELLS - 1); }
static uint32_t eram_index(const xv_t *xv, int32_t offset) { return (xv->dsp.cursor + offset) & (XV_ERAM_CELLS - 1); }
uint32_t xv_bank_slot(int index) { return (12 * index + XV_DSP_ROW_BUDGET - 42) % XV_DSP_ROW_BUDGET; }
static int32_t bank_r(const xv_t *xv, int index) { return xv->dsp.steps >= xv_bank_slot(index) ? xv->bank_next[index] : xv->bank[index]; }
static uint32_t in_page(uint32_t address, uint32_t index) { return (address & ~XV_PAGE_MASK) | (index & XV_PAGE_MASK); }
static uint32_t in_bank(uint32_t address, uint32_t index) { return (address & ~XV_INDEX_MASK) | (index & XV_INDEX_MASK); }

uint8_t xv_ramp_threshold(uint8_t phase)
{
	uint8_t r = 0;
	for (int i = 0; i < 8; i++)
		r = (uint8_t)((r << 1) | BIT(phase, i));
	return r;
}

/* ---------------------------------------------------------------- the device */

static void row_changed(xv_t *xv, int n);
static void decode_row(xv_t *xv, int n);
static void hold_parameters(xv_t *xv);
static void set_long(xv_t *xv, int n, int word, uint32_t value);
static void update_irq(xv_t *xv);
static void raise_irq(xv_t *xv, int reason, int voice);
static void present_switch(xv_t *xv);
static void run_mask_w(xv_t *xv, int word, uint16_t data);
static void object_w(xv_t *xv, int voice, int word, uint16_t data);
static void fifo_rewind(xv_t *xv);
static void fifo_push(xv_t *xv, uint16_t data);
static void transfer_read(xv_t *xv);
static void transfer_write(xv_t *xv);
static void pram_w(xv_t *xv, uint16_t data);
static uint16_t pram_r(xv_t *xv);
static void pram_step(xv_t *xv, bool write);
static void space_w(xv_t *xv, uint16_t address, uint32_t data);
static uint32_t space_r(const xv_t *xv, uint16_t address);
static bool sixteen_bit(uint16_t address);
static bool write_only(int word);
static bool answers_latch(int word);
static void launch(xv_t *xv, int n);
static void decode_io(xv_t *xv);
static void decode_transfers(xv_t *xv);
static void clear_memories(xv_t *xv);

static void voice_default(xv_voice_t *v)
{
	memset(v, 0, sizeof(*v));
	v->fetching = true;
	v->region = XV_REGION_BEFORE;
	v->end_cell = -1;
	v->pair_ceiling = 1 << 19;
}

static void bind_work(xv_t *xv)
{
	xv->bus = xv->work + (xv->dsp.work_phase ? XV_WORK_CELLS : 0);
	xv->bus_other = xv->work + (xv->dsp.work_phase ? 0 : XV_WORK_CELLS);
}

bool xv_init(xv_t *xv, const xv_link_t *link, jit_alloc_t *jit, const bus_t *wave, uint32_t clock)
{
	memset(xv, 0, sizeof(*xv));
	if (link)
		xv->link = *link;
	xv->jit = jit;
	xv->wave = wave;
	xv->clock = clock;
	xv->space = calloc(0x10000, sizeof(uint32_t));
	xv->eram = calloc(XV_ERAM_CELLS, sizeof(int32_t));
	if (!xv->space || !xv->eram)
	{
		xv_release(xv);
		return false;
	}
	xv->recompiler = xv_recompiler_create(xv, jit);
	bind_work(xv);
	xv->rows_end = -1;
	clear_memories(xv);
	return true;
}

void xv_release(xv_t *xv)
{
	xv_recompiler_release(xv->recompiler);
	xv->recompiler = NULL;
	free(xv->space);
	free(xv->eram);
	xv->space = NULL;
	xv->eram = NULL;
}

void xv_set_link(xv_t *xv, xv_t *other)
{
	xv->other = other;
	if (other)
	{
		other->master = xv;
		other->clock = xv->clock;
	}
}

uint32_t xv_internal_clock(const xv_t *xv) { return xv->clock * 2; }
uint32_t xv_sample_rate(const xv_t *xv) { return xv_internal_clock(xv) / XV_CLOCKS_PER_SAMPLE; }

void xv_set_clock(xv_t *xv, uint32_t clock)
{
	xv->clock = clock;
	if (xv->other)
		xv_set_clock(xv->other, clock);
}

void xv_reset(xv_t *xv)
{
	memset(xv->regs, 0, sizeof(xv->regs));
	xv->regs[0x5b] = 0x000f;
	for (int i = 0; i < 4; i++)
		xv->regs[0x5c + i] = 0x8000;
	xv->address = 0;
	xv->high_latch = 0;
	xv->bus_latch = 0;
	xv->read_latch = 0;
	xv->run_pending = true;
	memset(xv->fifo, 0, sizeof(xv->fifo));
	fifo_rewind(xv);
	xv->irq_enable = 0;
	xv->irq_pending = 0;
	memset(xv->irq_voice, 0, sizeof(xv->irq_voice));
	memset(xv->irq_waiting, 0, sizeof(xv->irq_waiting));
	xv->int_state = false;
	if (xv->link.irq)
		xv->link.irq(xv->link.user, false);
	xv->scan_select = -1;
	xv->scan_read = 0;
	xv->scan_write = 0;
	xv->led_select = -1;
	for (int i = 0; i < 16; i++)
		xv->scan[i] = 0x1111;
	memset(xv->led, 0, sizeof(xv->led));
	xv->switch_state = 0;
	xv->switch_changed = 0;
	xv->switch_index = 0;
	xv->scan_phase = 0;
	xv->run_mask = 0;
	xv->ramp_phase = 0;
	xv->threshold = 0;
	memset(xv->tap_cell, 0, sizeof(xv->tap_cell));
	memset(xv->tap_delay, 0, sizeof(xv->tap_delay));
	memset(xv->tap_slot, 0, sizeof(xv->tap_slot));
	memset(xv->late_cell, 0, sizeof(xv->late_cell));
	memset(&xv->dsp, 0, sizeof(xv->dsp));
	xv->dsp.last_hold = 1;
	bind_work(xv);
	xv->transfer_count = 0;
	xv->transfers_stale = true;
	xv->io_transmit_count = 0;
	xv->io_receive_count = 0;
	for (int i = 0; i < XV_OUTPUTS; i++)
		xv->io_out[i] = -1;
	xv->io_stale = true;
	memset(xv->out, 0, sizeof(xv->out));
	if (xv->recompiler)
		xv_recompiler_reset(xv->recompiler);
}

static void clear_memories(xv_t *xv)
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
	memset(xv->space, 0, 0x10000 * sizeof(uint32_t));
	for (int n = 0; n < XV_DSP_ROWS; n++)
	{
		memset(&xv->rows[n], 0, sizeof(xv->rows[n]));
		decode_row(xv, n);
	}
	xv->rows_end = -1;
	memset(xv->row_stage, 0, sizeof(xv->row_stage));
	memset(xv->iram, 0, sizeof(xv->iram));
	memset(xv->work, 0, sizeof(xv->work));
	hold_parameters(xv);
	xv->transfers_stale = true;
	xv->io_stale = true;
	if (xv->recompiler)
		xv_recompiler_reset(xv->recompiler);
}

/* ---------------------------------------------------------------- the frame */

void xv_run_frame(xv_t *xv)
{
	if (xv->master)
		return;
	if (xv->other)
		xv_frame(xv->other);
	xv_frame(xv);
	xv_serial_out(xv);
	xv_exchange(xv);
	const uint32_t rate = xv_sample_rate(xv);
	for (xv_t *chip = xv; chip; chip = chip == xv ? xv->other : NULL)
	{
		chip->scan_phase += 250;
		if (chip->scan_phase >= rate)
		{
			chip->scan_phase -= rate;
			xv_scan_switches(chip);
		}
	}
}

int32_t xv_output(const xv_t *xv, int channel)
{
	return (int32_t)clamp64(xv->out[channel], -(1 << (XV_CELL_BITS - 1)), (1 << (XV_CELL_BITS - 1)) - 1);
}

static int structure(const xv_t *xv, int n);
static void run_pair(xv_t *xv, int n, int kind, int64_t *mix, uint64_t *claimed);
static void run_voice(xv_t *xv, int n, int64_t *mix, uint64_t *claimed);

void xv_frame(xv_t *xv)
{
	int64_t mix[XV_BUSES] = { 0 };
	uint64_t claimed = 0;
	xv->threshold = xv_ramp_threshold(xv->ramp_phase);
	for (int n = 0; n < XV_OBJECTS; n++)
	{
		const int kind = structure(xv, n);
		if (kind != XV_STRUCTURE_NONE)
		{
			run_pair(xv, n, kind, mix, &claimed);
			n++;
		}
		else
			run_voice(xv, n, mix, &claimed);
	}
	xv_run_dsp(xv, mix, claimed);
}

/* ---------------------------------------------------------------- the I/O sequencer */

static void decode_io(xv_t *xv)
{
	xv->io_stale = false;
	xv->io_transmit_count = 0;
	xv->io_receive_count = 0;
	for (int i = 0; i < XV_OUTPUTS; i++)
		xv->io_out[i] = -1;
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
				xv->io_transmit[xv->io_transmit_count++] = (uint16_t)(XV_IBUS_TRANSPORT + transmit);
				transmit = (transmit + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			else if (word == XV_IO_RECEIVE || word == XV_IO_RECEIVE_AUX)
			{
				xv->io_receive[xv->io_receive_count].cell = (uint16_t)(XV_IBUS_TRANSPORT + receive);
				xv->io_receive[xv->io_receive_count].index = (int16_t)(word == XV_IO_RECEIVE ? primary++ : -1);
				xv->io_receive_count++;
				receive = (receive + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			else if (word == XV_IO_SDO3 || (word >= XV_IO_SDO4 && word <= XV_IO_SDO7 && !(word & 0x0f)))
			{
				const int out = word == XV_IO_SDO3 ? XV_OUT_SDO3 : (word - XV_IO_SDO4) >> 4;
				if (strobes[out] < 2)
					xv->io_out[2 * out + strobes[out]++] = (int16_t)(XV_IBUS_TRANSPORT + transmit);
				transmit = (transmit + 1) & (XV_IBUS_SERIAL_CELLS - 1);
			}
			break;
		}
	}
}

static bool dsp_runs(const xv_t *xv) { return xv->recompiler && !xv_recompiler_failed(xv->recompiler); }

void xv_serial_out(xv_t *xv)
{
	if (xv->io_stale)
		decode_io(xv);
	for (int n = 0; n < XV_OUTPUTS; n++)
		xv->out[n] = xv->io_out[n] < 0 || !dsp_runs(xv) ? 0 : xv->bus[xv->io_out[n] - XV_IBUS_MIX];
}

static void serial_in(xv_t *xv, const int32_t *words, int count)
{
	for (int n = 0; n < xv->io_receive_count; n++)
	{
		const xv_io_receive_t *r = &xv->io_receive[n];
		if (r->index < 0)
			xv->bus[r->cell - XV_IBUS_MIX] = -1;
		else if (r->index < count)
			xv->bus[r->cell - XV_IBUS_MIX] = words[r->index];
	}
}

void xv_exchange(xv_t *xv)
{
	if (xv->io_stale)
		decode_io(xv);
	if (!xv->other)
	{
		serial_in(xv, NULL, 0);
		return;
	}
	xv_t *other = xv->other;
	if (other->io_stale)
		decode_io(other);
	int32_t mine[XV_IORAM_WORDS], theirs[XV_IORAM_WORDS];
	for (int n = 0; n < xv->io_transmit_count; n++)
		mine[n] = xv->bus[xv->io_transmit[n] - XV_IBUS_MIX];
	for (int n = 0; n < other->io_transmit_count; n++)
		theirs[n] = other->bus[other->io_transmit[n] - XV_IBUS_MIX];
	serial_in(xv, theirs, other->io_transmit_count);
	serial_in(other, mine, xv->io_transmit_count);
}

/* ---------------------------------------------------------------- the window */

static uint16_t word_peek(xv_t *xv, int word)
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
		return (uint16_t)((xv->run_pending << 7) | (__builtin_popcount(xv->regs[XV_RUN_MASK]) + __builtin_popcount(xv->regs[XV_RUN_MASK + 1])
				+ __builtin_popcount(xv->regs[XV_RUN_MASK + 2]) + __builtin_popcount(xv->regs[XV_RUN_MASK + 3])));

	default:
		if (word >= XV_IRQ_VOICE && word < XV_IRQ_VOICE + XV_IRQ_REASONS)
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
static void word_taken(xv_t *xv, int word, uint16_t data)
{
	const bool data_port = word == XV_DATA_HIGH || word == XV_DATA_LOW;
	if (data_port && (xv->address & 0xf000) != XV_SPACE_PRAM && !sixteen_bit(xv->address))
	{
		if (word == XV_DATA_HIGH)
			xv->bus_latch = xv->read_latch & 0xffff;
	}
	else if (!answers_latch(word))
		xv->bus_latch = (!BIT(word, 0) && word >= XV_PHASE && answers_latch(word | 1)) ? word_peek(xv, (word | 1) & 0xff) : data;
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

static uint8_t window_read(xv_t *xv, uint32_t offset, bool side_effects)
{
	const int word = (offset >> 1) & 0xff;
	const bool data_port = word == XV_DATA_HIGH || word == XV_DATA_LOW;
	if (!side_effects)
	{
		const uint16_t data = data_port ? (uint16_t)(space_r(xv, xv->address) >> (word == XV_DATA_HIGH ? 16 : 0)) : word_peek(xv, word);
		return BIT(offset, 0) ? data & 0xff : data >> 8;
	}
	uint16_t data;
	if (data_port && (xv->address & 0xf000) == XV_SPACE_PRAM)
		data = pram_r(xv);
	else if (data_port && sixteen_bit(xv->address))
		data = space_r(xv, xv->address) & 0xffff;
	else if (word == XV_DATA_HIGH)
	{
		if (!BIT(offset, 0))
			xv->read_latch = space_r(xv, xv->address);
		data = xv->read_latch >> 16;
	}
	else if (answers_latch(word))
		data = xv->bus_latch;
	else
		data = word_peek(xv, word);

	if (!BIT(offset, 0))
		return data >> 8;
	word_taken(xv, word, data);
	return data & 0xff;
}

uint8_t xv_read(xv_t *xv, uint32_t offset) { return window_read(xv, offset, true); }
uint8_t xv_peek(xv_t *xv, uint32_t offset) { return window_read(xv, offset, false); }

static void word_w(xv_t *xv, int word, uint16_t data)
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
		if (!BIT(data, 15))
			break;
		if ((xv->regs[XV_MODE] & 0xffc0) == 0)
		{
			const int count = max32(1, (data >> 8) & 0x3f);
			for (int i = 0; i < count; i++)
				if (xv->link.lcd)
					xv->link.lcd(xv->link.user, BIT(xv->fifo[i], 8), xv->fifo[i] & 0xff);
		}
		fifo_rewind(xv);
		break;

	case XV_XFER_COMMAND:
		if (BIT(data, 0))
			transfer_write(xv);
		break;

	case XV_READ_GO:
		if (BIT(data, 0))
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
			if (BIT(data, reason) && xv->irq_waiting[reason])
			{
				const int voice = countr_zero64(xv->irq_waiting[reason]);
				xv->irq_waiting[reason] &= ~((uint64_t)1 << voice);
				xv->irq_voice[reason] = (uint8_t)voice;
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

void xv_write(xv_t *xv, uint32_t offset, uint8_t data)
{
	const int word = (offset >> 1) & 0xff;
	if (!BIT(offset, 0))
		xv->regs[word] = (xv->regs[word] & 0x00ff) | (data << 8);
	else
	{
		const uint16_t value = (xv->regs[word] & 0xff00) | data;
		if (!BIT(word, 0))
			xv->high_latch = value;
		xv->bus_latch = value;
		word_w(xv, word, value);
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
	return word == XV_DATA_LOW || write_only(word) || (BIT(word, 0) && ((word >= XV_PHASE && word < 0xc0) || word >= 0xe0));
}

static void object_w(xv_t *xv, int voice, int word, uint16_t data)
{
	if ((word >= XV_PHASE && word < XV_CUTOFF) || (word >= 0xe0 && word < 0xfc))
	{
		if (!BIT(word, 0) || (BIT(xv->regs[XV_MODE], 6) && (word == XV_BLOCK_CONTROL + 1 || word == XV_PARAMETER_SLOPE + 1)))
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
		xv->voices[voice].filter_band = wrap24((int32_t)object_long(xv, voice, XV_FILTER_BAND));
		break;

	case XV_FILTER_LOW + 1:
		xv->voices[voice].filter_low = wrap24((int32_t)object_long(xv, voice, XV_FILTER_LOW));
		break;

	case XV_PAIR_SMOOTH + 1:
		xv->voices[voice].pair_smooth = wrap24((int32_t)object_long(xv, voice, XV_PAIR_SMOOTH));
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

static void run_mask_w(xv_t *xv, int word, uint16_t data)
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

static void pram_step(xv_t *xv, bool write)
{
	const uint16_t slot = xv->address & 3;
	if (slot == 3)
		return;
	if (slot < 2)
		xv->address++;
	else if (!(xv->regs[XV_MODE] & (write ? XV_MODE_WRITE_STEP : XV_MODE_READ_STEP)))
		xv->address &= ~3;
	else
		xv->address = (uint16_t)(XV_SPACE_PRAM | ((xv->address + ((xv->regs[XV_MODE] & XV_MODE_STEP_DOWN) ? -6 : 2)) & 0xffc));
}

static uint16_t pram_r(xv_t *xv)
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

static void pram_w(xv_t *xv, uint16_t data)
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

static uint32_t space_r(const xv_t *xv, uint16_t address)
{
	if (address < XV_IBUS_IRAM_END)
		return xv->iram[address] & 0xffffff;
	if (address < XV_IBUS_BANK)
		return (uint32_t)xv->bus[address - XV_IBUS_MIX] & 0xffffff;
	if (address < XV_IBUS_BANK_END)
	{
		const uint16_t word = (uint16_t)(xv->bank_next[address - XV_IBUS_BANK] >> 8);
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

static void space_w(xv_t *xv, uint16_t address, uint32_t data)
{
	if (address < XV_IBUS_IRAM_END)
		xv->iram[address] = data & 0xffffff;
	else if (address < XV_IBUS_BANK)
		xv->bus[address - XV_IBUS_MIX] = wrap24((int32_t)data);
	else if (address < XV_IBUS_BANK_END)
	{
		if (!BIT(xv->regs[XV_MODE], 6))
			xv->bank[address - XV_IBUS_BANK] = xv->bank_next[address - XV_IBUS_BANK] = (int32_t)(int16_t)data * 256;
	}
	else if (address >= XV_SPACE_CACHE && address < XV_SPACE_CACHE_END)
		xv->cache[address & (XV_OBJECTS - 1)][(address - XV_SPACE_CACHE) / XV_OBJECTS] = data & 0xfffff;
	else switch (address & 0xf000)
	{
	case XV_SPACE_IORAM:
		xv->space[address] = data & 0x3ff;
		if (address < XV_SPACE_IORAM + XV_IORAM_WORDS)
			xv->io_stale = true;
		break;

	case XV_SPACE_RECORDS:
		xv->space[address] = data;
		if (address < XV_SPACE_RECORDS + XV_RECORDS)
			xv->transfers_stale = true;
		break;

	default:
		xv->space[address] = data;
		break;
	}
}

/* ---------------------------------------------------------------- the FIFO and the transfer engine */

static void fifo_rewind(xv_t *xv)
{
	xv->fifo_write = 0;
	xv->fifo_read = 0;
}

static void fifo_push(xv_t *xv, uint16_t data)
{
	xv->fifo[xv->fifo_write] = data;
	xv->fifo_write = (xv->fifo_write + 1) % XV_FIFO_DEPTH;
}

static void transfer_read(xv_t *xv)
{
	const uint32_t address = ((uint32_t)xv->regs[XV_READ_ADDRESS] << 16) | xv->regs[XV_READ_ADDRESS + 1];
	const uint32_t length = ((uint32_t)xv->regs[XV_READ_LENGTH] << 16) | xv->regs[XV_READ_LENGTH + 1];
	fifo_rewind(xv);
	for (uint32_t i = 0; i < length && i < XV_FIFO_DEPTH; i++)
		fifo_push(xv, bus_load16(xv->wave, (address + i) & XV_ADDRESS_MASK));
}

static void transfer_write(xv_t *xv)
{
	const uint32_t address = ((uint32_t)xv->regs[XV_WRITE_ADDRESS] << 16) | xv->regs[XV_WRITE_ADDRESS + 1];
	const uint32_t length = ((uint32_t)xv->regs[XV_WRITE_LENGTH] << 16) | xv->regs[XV_WRITE_LENGTH + 1];
	for (uint32_t i = 0; i < length && i < XV_FIFO_DEPTH; i++)
		bus_store(xv->wave, (address + i) & XV_ADDRESS_MASK, xv->fifo[i]);
	fifo_rewind(xv);
}

/* ---------------------------------------------------------------- interrupts */

static void update_irq(xv_t *xv)
{
	const bool state = (xv->irq_pending & xv->irq_enable) != 0;
	if (state != xv->int_state)
	{
		xv->int_state = state;
		if (xv->link.irq)
			xv->link.irq(xv->link.user, state);
	}
}

static void raise_irq(xv_t *xv, int reason, int voice)
{
	if (BIT(xv->irq_pending, reason))
	{
		xv->irq_waiting[reason] |= (uint64_t)1 << voice;
		return;
	}
	xv->irq_voice[reason] = (uint8_t)voice;
	xv->irq_pending |= 1 << reason;
	update_irq(xv);
}

/* ---------------------------------------------------------------- the panel scanner */

void xv_scan_switches(xv_t *xv)
{
	const uint64_t now = xv->link.switches ? xv->link.switches(xv->link.user) : 0;
	const uint64_t changed = now ^ xv->switch_state;
	if (!changed)
		return;
	for (int n = 0; n < 64; n++)
		if (BIT(changed, n))
		{
			const int shift = (n & 3) * 4;
			uint16_t *w = &xv->scan[n >> 2];
			*w = (uint16_t)((*w & ~(1 << shift)) | ((BIT(now, n) ^ 1) << shift) | ((BIT(now, n) ? 2 : 4) << shift));
			if (BIT(now, n))
				xv->switch_changed |= (uint64_t)1 << n;
		}
	xv->switch_state = now;
	present_switch(xv);
	update_irq(xv);
}

static void present_switch(xv_t *xv)
{
	if (BIT(xv->irq_pending, XV_IRQ_SWITCH) || !xv->switch_changed)
		return;
	const int n = countr_zero64(xv->switch_changed);
	xv->switch_changed &= ~((uint64_t)1 << n);
	xv->switch_index = (uint8_t)n;
	xv->irq_pending |= 1 << XV_IRQ_SWITCH;
}

/* ---------------------------------------------------------------- ramps */

uint16_t xv_ramp(uint16_t current, uint16_t target, uint16_t *control_p, int32_t *slope_p, int use, bool event_free, uint8_t threshold)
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
		result = (uint16_t)clamp64(next, 0, 0xffff);
	}
out:
	*control_p = control;
	*slope_p = slope;
	return result;
}

static void service_coefficient(xv_t *xv, int n, int i)
{
	const int command = XV_CUTOFF_RAMP + 2 * i;
	uint16_t control = object_word(xv, n, command);
	if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		return;
	const int reason = XV_IRQ_CUTOFF_LANDED + i;
	int32_t slope = sext(object_long(xv, n, XV_CUTOFF_SLOPE + 2 * i), 20);
	*object_ref(xv, n, XV_CUTOFF + i) = xv_ramp(object_word(xv, n, XV_CUTOFF + i), object_word(xv, n, command + 1), &control, &slope, XV_USE_COEFFICIENT, !BIT(xv->irq_pending, reason), xv->threshold);
	*object_ref(xv, n, command) = control;
	set_long(xv, n, XV_CUTOFF_SLOPE + 2 * i, slope & 0xfffff);
	if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
		raise_irq(xv, reason, n);
}

static void service_send(xv_t *xv, int n, int i)
{
	const int command = XV_SEND_PORT_A + 2 * i;
	uint16_t control = object_word(xv, n, command);
	const int slot = (control >> 7) & 7;
	if (slot >= XV_SENDS)
		return;
	const int reason = XV_IRQ_SEND_A_LANDED + i;
	const int level = XV_SEND_BASE + 2 * slot + 1;
	int32_t slope = sext(object_long(xv, n, XV_SEND_SLOPE_A + 2 * i), 20);
	*object_ref(xv, n, level) = xv_ramp(object_word(xv, n, level), object_word(xv, n, command + 1), &control, &slope, XV_USE_SEND, !BIT(xv->irq_pending, reason), xv->threshold);
	*object_ref(xv, n, command) = control;
	set_long(xv, n, XV_SEND_SLOPE_A + 2 * i, slope & 0xfffff);
	if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
		raise_irq(xv, reason, n);
}

static void service_pitch(xv_t *xv, int n)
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
			if (!(control & XV_PITCH_EVENT) || !BIT(xv->irq_pending, XV_IRQ_PITCH_LANDED))
			{
				control |= XV_PITCH_HOLD;
				if (control & XV_PITCH_EVENT)
					raise_irq(xv, XV_IRQ_PITCH_LANDED, n);
			}
		}
		set_long(xv, n, XV_PITCH_STEP, (uint32_t)clamp64(next, 0, 0x3fffff));
	}
	*object_ref(xv, n, XV_PITCH_RAMP) = control;
}

static void service_parameters(xv_t *xv)
{
	xv->threshold = xv_ramp_threshold(xv->ramp_phase);
	for (uint64_t live = xv->bank_live; live; live &= live - 1)
	{
		const int p = countr_zero64(live);
		xv->bank[p] = xv->bank_next[p];
		uint16_t control = object_word(xv, p, XV_BLOCK_CONTROL);
		if ((control & XV_RAMP_HOLD) == XV_RAMP_HOLD)
		{
			xv->bank_live &= ~((uint64_t)1 << p);
			continue;
		}
		int32_t slope = sext(object_long(xv, p, XV_PARAMETER_SLOPE), 20);
		const uint16_t next = xv_ramp((uint16_t)(xv->bank[p] >> 8), object_word(xv, p, XV_BLOCK_CONTROL + 1), &control, &slope, XV_USE_PARAMETER, !BIT(xv->irq_pending, XV_IRQ_PARAMETER_LANDED), xv->threshold);
		xv->bank_next[p] = (int32_t)(int16_t)next * 256;
		*object_ref(xv, p, XV_BLOCK_CONTROL) = control;
		set_long(xv, p, XV_PARAMETER_SLOPE, slope & 0xfffff);
		if ((control & (XV_RAMP_HOLD | XV_RAMP_EVENT)) == (XV_RAMP_HOLD | XV_RAMP_EVENT))
			raise_irq(xv, XV_IRQ_PARAMETER_LANDED, p);
	}
}

static void hold_parameters(xv_t *xv)
{
	memset(xv->bank, 0, sizeof(xv->bank));
	memset(xv->bank_next, 0, sizeof(xv->bank_next));
	for (int p = 0; p < XV_IBUS_BANK_END - XV_IBUS_BANK; p++)
	{
		*object_ref(xv, p, XV_BLOCK_CONTROL) = XV_RAMP_HOLD | XV_RAMP_REUSE;
		*object_ref(xv, p, XV_BLOCK_CONTROL + 1) = 0;
		set_long(xv, p, XV_PARAMETER_SLOPE, 0);
	}
	xv->bank_live = 0;
}

/* ---------------------------------------------------------------- the wave reader */

static uint32_t cell_of(uint32_t sample, bool wide)
{
	const int bank = (sample >> 25) & 7;
	if (wide || bank == XV_BANK_BYTE_WIDE)
		return sample & XV_ADDRESS_MASK;
	return (sample & XV_ADDRESS_MASK & ~0x1ffffffu) | ((sample & XV_ADDRESS_MASK) >> 1 & 0x1ffffffu);
}

static uint8_t sample_byte(const xv_t *xv, uint32_t sample)
{
	if (((sample >> 25) & 7) == XV_BANK_BYTE_WIDE)
		return bus_load8(xv->wave, cell_of(sample, false));
	const uint16_t cell = bus_load16(xv->wave, cell_of(sample, false));
	return BIT(sample, 0) ? cell >> 8 : cell & 0xff;
}

static wave_cell_t cell_at(const xv_t *xv, uint32_t address, bool wide)
{
	if (wide)
		return (wave_cell_t){ (int16_t)bus_load16(xv->wave, cell_of(address, true)), 0 };
	const uint8_t byte = sample_byte(xv, address);
	const uint8_t shifts = sample_byte(xv, in_page(address, (address & XV_PAGE_MASK) >> 5));
	const int exponent = BIT(address, 4) ? (shifts >> 4) : (shifts & 0x0f);
	return (wave_cell_t){ exponent > 10 ? 0 : (int8_t)byte, exponent };
}

static int32_t delta_of(wave_cell_t c)
{
	return c.mantissa * (1 << c.exponent);
}

static uint16_t exponent_word(const xv_t *xv, uint32_t address)
{
	const uint32_t at = in_page(address, (address & XV_PAGE_MASK & ~0x3fu) >> 5);
	return sample_byte(xv, at) | (sample_byte(xv, at + 1) << 8);
}

static void set_long(xv_t *xv, int n, int word, uint32_t value)
{
	*object_ref(xv, n, word) = value >> 16;
	*object_ref(xv, n, word + 1) = value & 0xffff;
}

static void launch(xv_t *xv, int n)
{
	xv_voice_t *v = &xv->voices[n];
	v->fetching = true;
	v->backward = BIT(object_word(xv, n, XV_VOICE_CONTROL2), 5);
	v->region = XV_REGION_BEFORE;
	v->scaled = false;
	v->end_cell = -1;
	v->lap = false;
	set_long(xv, n, XV_PHASE, 0);
	*object_ref(xv, n, XV_VOICE_CONTROL2) &= 0x1fff;
	*object_ref(xv, n, XV_ACCUMULATOR) = 0;
}

static address_step_t advance(const xv_t *xv, int n, address_step_t s)
{
	const uint32_t loop = object_long(xv, n, XV_LOOP_START) & XV_INDEX_MASK;
	const uint32_t end = object_long(xv, n, XV_END) & XV_INDEX_MASK;
	const uint32_t index = s.address & XV_INDEX_MASK;
	const int mode = (object_word(xv, n, XV_VOICE_CONTROL) >> 10) & 3;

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

static void cross(xv_t *xv, int n, uint32_t address)
{
	xv_voice_t *v = &xv->voices[n];
	const uint32_t index = address & XV_INDEX_MASK;
	uint8_t region;
	if (index == (object_long(xv, n, XV_END) & XV_INDEX_MASK))
		region = XV_REGION_END;
	else if (index == (object_long(xv, n, XV_LOOP_START) & XV_INDEX_MASK))
		region = XV_REGION_LOOP;
	else
	{
		v->region = XV_REGION_BEFORE;
		return;
	}
	const bool arrived = region != v->region;
	v->region = region;
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const int condition = (control >> 8) & 3;
	if (v->region == (BIT(control, 6) ? XV_REGION_LOOP : XV_REGION_END))
		v->scaled = true;
	if (arrived && ((v->region == XV_REGION_END && condition == XV_END_AT_END) || (v->region == XV_REGION_LOOP && condition == XV_END_INSIDE_LOOP)))
		raise_irq(xv, XV_IRQ_FINISHED, n);
}

static void fill(xv_t *xv, int n, int consumer)
{
	xv_voice_t *v = &xv->voices[n];
	const uint16_t control = object_word(xv, n, XV_VOICE_CONTROL);
	const bool wide = !BIT(control, 12);
	const int mode = (control >> 10) & 3;
	uint16_t *flags = object_ref(xv, n, XV_VOICE_CONTROL2);
	int producer = (*flags >> 8) & 31;
	if (((producer - consumer - 1) & 31) >= XV_CACHE_AHEAD)
		return;
	uint32_t acc = ((*flags & 0xe000) << 3) | object_word(xv, n, XV_ACCUMULATOR);
	address_step_t s = { object_long(xv, n, XV_START) & XV_ADDRESS_MASK, v->backward, false };
	while (((producer - consumer - 1) & 31) < XV_CACHE_AHEAD)
		for (int count = 4 - (s.address & 3); count; count--)
		{
			const bool fetched = v->fetching;
			if (fetched)
			{
				const wave_cell_t c = cell_at(xv, s.address, wide);
				acc = (wide ? ((uint32_t)c.mantissa & 0x3ffff) | ((uint32_t)v->lap << 18) : acc + (uint32_t)delta_of(c)) & 0x7ffff;
				if (!wide)
					*object_ref(xv, n, XV_EXPONENTS) = exponent_word(xv, s.address);
				cross(xv, n, s.address);
				if (mode == XV_LOOP_NONE && v->region == XV_REGION_END)
				{
					v->fetching = false;
					v->end_cell = (int8_t)producer;
				}
				else
				{
					s = advance(xv, n, s);
					v->lap ^= s.wrapped;
				}
			}
			const int cell = producer & (XV_CACHE_CELLS - 1);
			xv->cache[n][cell] = fetched ? acc : 0;
			producer = (producer + 1) & 31;
		}
	*flags = (*flags & 0x00df) | (s.backward << 5) | (producer << 8) | ((acc >> 3) & 0xe000);
	*object_ref(xv, n, XV_ACCUMULATOR) = acc & 0xffff;
	set_long(xv, n, XV_START, s.address);
	v->backward = s.backward;
}

static int32_t source_gain(int32_t quarters, int gain)
{
	const int e = gain >> 1;
	if (BIT(gain, 0))
		return clamp24(((int64_t)quarters * odd_gain[e]) >> (17 - e));
	return clamp24(e >= 3 ? (int64_t)quarters * ((int64_t)1 << (e - 3)) : (int64_t)quarters >> (3 - e));
}

static int32_t interpolate(const xv_t *xv, int n, uint32_t phase, int gain)
{
	const bool wide = !BIT(object_word(xv, n, XV_VOICE_CONTROL), 12);
	const int consumer = phase >> 16;
	const int fraction = (phase >> 9) & 0x7f;
	const int32_t c0 = interp_weights[0][fraction], c1 = interp_weights[1][fraction], c2 = interp_weights[2][fraction];
	const int32_t weight[4] = { 4096 - c0, c0 - c1, c1 - c2, c2 };
	int32_t sum = 0;
	for (int i = 0; i < 4; i++)
	{
		const int32_t cell = (int32_t)xv->cache[n][(consumer + i) & (XV_CACHE_CELLS - 1)];
		sum += (int32_t)(((int64_t)(wide ? wrap18(cell) : wrap19(cell)) * weight[i]) >> 8);
	}
	return source_gain(sext((uint32_t)sum, 21) >> 2, gain);
}

/* under word 0x60 bit 7, once the cache is filled: the phase less the low byte
 * of word 0x75 in 256ths, and if the cell four past it is on another lap, the
 * phase moves there and on by the high byte, on that cell's lap */
static uint32_t seam(const xv_t *xv, int n, uint32_t phase)
{
	const uint16_t seams = object_word(xv, n, XV_LOOP_FRACTION + 1);
	const uint32_t probe = ((phase & XV_PHASE_MASK) - ((uint32_t)(seams & 0xff) << 8)) & XV_PHASE_MASK;
	const bool lap = BIT(xv->cache[n][((probe >> 16) + 4) & (XV_CACHE_CELLS - 1)], 18);
	if (lap == BIT(phase, 21))
		return phase;
	return ((probe + (4u << 16) + ((uint32_t)(seams >> 8) << 8)) & XV_PHASE_MASK) | (lap ? XV_PHASE_LAP : 0);
}

/* the sample at the phase; a voice of format 2 fetches nothing and sources
 * the phase's low twenty bits as sixteenths, one of format 3 full scale */
static int32_t source(xv_t *xv, int n, int gain)
{
	xv_voice_t *v = &xv->voices[n];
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
		fill(xv, n, consumer);
		if (BIT(control, 7))
		{
			phase = seam(xv, n, phase);
			consumer = (phase >> 16) & 31;
		}
		sample = interpolate(xv, n, phase, gain);
	}

	uint32_t step = object_long(xv, n, XV_PITCH_STEP) & 0x3fffff;
	if (v->scaled)
		step = (uint32_t)(((uint64_t)step * object_word(xv, n, XV_WAVE_SCALE + 1)) >> 15);
	int64_t next = (int64_t)(phase & XV_PHASE_MASK) + step;
	if (v->end_cell >= 0 && (next >> 16) - consumer >= ((v->end_cell - consumer) & 31))
		next = (int64_t)v->end_cell << 16;
	set_long(xv, n, XV_PHASE, ((uint32_t)next & XV_PHASE_MASK) | (phase & XV_PHASE_LAP));
	return sample;
}

/* ---------------------------------------------------------------- the filter, the amplitude, the sends */

static int32_t filter(xv_t *xv, int n, int type, int32_t sample)
{
	xv_voice_t *v = &xv->voices[n];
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

static void service_ramps(xv_t *xv, int n)
{
	for (int i = 0; i < 3; i++)
		service_coefficient(xv, n, i);
	for (int i = 0; i < 2; i++)
		service_send(xv, n, i);
	service_pitch(xv, n);
}

static int32_t amplitude(xv_t *xv, int n, int32_t sample)
{
	const int32_t out = clamp24(((int64_t)sample * object_word(xv, n, XV_AMPLITUDE)) >> 15);
	set_long(xv, n, XV_VOICE_OUTPUT, (uint32_t)out & 0xffffff);
	return out;
}

static void emit(const xv_t *xv, int n, int32_t output, int64_t *mix, uint64_t *claimed)
{
	int previous = -1;
	int64_t base = 0;
	for (int slot = 0; slot < XV_SENDS; slot++)
	{
		const int bus = object_word(xv, n, XV_SEND_BASE + slot * 2) & (XV_BUSES - 1);
		const int64_t level = object_word(xv, n, XV_SEND_BASE + slot * 2 + 1);
		const int64_t old = mix[bus];
		mix[bus] = clamp24((bus == previous ? base : old) + (((int64_t)output * level) >> 15));
		previous = bus;
		base = old;
		*claimed |= (uint64_t)1 << bus;
	}
}

static void run_voice(xv_t *xv, int n, int64_t *mix, uint64_t *claimed)
{
	if (!xv_running(xv, n))
		return;
	const int32_t input = source(xv, n, object_word(xv, n, XV_VOICE_CONTROL) & 0xf);
	service_ramps(xv, n);
	emit(xv, n, amplitude(xv, n, filter(xv, n, object_word(xv, n, XV_FILTER_TYPE) & 0xf, input)), mix, claimed);
}

/* ---------------------------------------------------------------- the paired structures */

static int structure(const xv_t *xv, int n)
{
	if (n + 1 >= XV_OBJECTS || !xv_running(xv, n))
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

static int32_t pair_smooth(xv_voice_t *partner, int32_t rate, int32_t x)
{
	const int32_t d = clamp24((int64_t)x - partner->pair_smooth);
	partner->pair_smooth = clamp24(partner->pair_smooth + ((int64_t)d * rate) / (1 << 15));
	return d;
}

static int32_t pair_boost(int32_t gain, int32_t ceiling, int32_t x)
{
	return (int32_t)clamp64(((int64_t)x * gain) / (1 << 8), -ceiling, ceiling);
}

static int32_t pair_ring(int32_t a, int32_t b)
{
	return clamp24(((int64_t)a * b) / (1 << 15));
}

static void run_pair(xv_t *xv, int n, int kind, int64_t *mix, uint64_t *claimed)
{
	const int32_t w1 = source(xv, n, object_word(xv, n, XV_VOICE_CONTROL) & 7);
	service_ramps(xv, n);
	int32_t w2 = 0;
	if (xv_running(xv, n + 1))
	{
		w2 = source(xv, n + 1, object_word(xv, n + 1, XV_VOICE_CONTROL) & 7);
		service_ramps(xv, n + 1);
	}

	const uint16_t types = object_word(xv, n, XV_FILTER_TYPE);
	const int type1 = types & 0xf, type2 = (types >> 4) & 0xf;
	xv_voice_t *partner = &xv->voices[n + 1];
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

static void row_changed(xv_t *xv, int n)
{
	decode_row(xv, n);
	if (xv->recompiler)
		xv_recompiler_touched(xv->recompiler, n);
}

static void decode_row(xv_t *xv, int n)
{
	xv_row_t *r = &xv->rows[n];
	uint16_t control = r->w0;
	uint16_t bus = r->w1;
	const bool conditional = BIT(r->w0, 15);
	if (!conditional)
		r->kind = XV_ROW_PLAIN;
	else if (BIT(r->w0, 14))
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
	const bool flow_memory = (r->kind == XV_ROW_BRANCH || r->kind == XV_ROW_JUMP) && BIT(r->w1, 12);
	if (conditional)
	{
		control &= 0x3fff;
		if (BIT(r->w1, 12) && !BIT(r->w1, 15))
			control |= 0x4000;
		bus &= 0xe000;
	}
	r->mode = (bus >> 10) & 7;
	r->address = bus & 0x3ff;
	r->mode2 = (r->operand >> 10) & 7;
	r->address2 = r->operand & 0x3ff;
	r->second = flow_memory || ((parameter || (BIT(control, 14) && !BIT(bus, 15))) && r->mode2 != XV_MEM_NONE);
	const uint16_t literal = (flow_memory || (r->second && parameter)) ? (r->operand & 0xe000) : r->second ? 0 : r->operand;
	r->coefficient = (int32_t)(int16_t)literal * 256;
	r->gated = predicated && (r->predicate == XV_PREDICATE_WRITE || r->predicate == XV_PREDICATE_SHIFT || r->predicate == XV_PREDICATE_SPECIAL);
	r->special = predicated && (r->predicate == XV_PREDICATE_SHIFT || r->predicate == XV_PREDICATE_SPECIAL);
	r->hold = !(control & 0x3ff0) && !(predicated && r->predicate <= XV_PREDICATE_SPECIAL);
	r->wrap = BIT(control, 13);
	r->to_b = BIT(control, 12);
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
		xv_fields_t *d = &r->fields[f];
		d->left = (c >> 8) & 7;
		d->right = (c >> 4) & 7;
		d->negate_left = BIT(c, 11);
		d->negate_right = BIT(c, 7);
		d->source = source;
		d->multiply = BIT(coefficient_mode, 2);
		d->cell_coefficient = BIT(coefficient_mode, 3);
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
	const xv_fields_t *f = &r->fields[0];
	r->inert = !predicated && r->hold && !r->second && r->mode == XV_MEM_NONE && !r->address
			&& !f->multiply && !f->cell_coefficient && f->source == XV_SOURCE_R;

	const bool nop = !r->w0 && !r->w1;
	if (!nop && n > xv->rows_end)
		xv->rows_end = n;
	else if (nop && n == xv->rows_end)
		while (xv->rows_end >= 0 && !xv->rows[xv->rows_end].w0 && !xv->rows[xv->rows_end].w1)
			xv->rows_end--;
}

static void sort_transfers(xv_transfer_t *t, int count)
{
	for (int i = 1; i < count; i++)
	{
		const xv_transfer_t e = t[i];
		int j = i;
		for ( ; j > 0 && t[j - 1].slot > e.slot; j--)
			t[j] = t[j - 1];
		t[j] = e;
	}
}

static xv_transfer_t make_transfer(uint16_t slot, uint8_t kind, uint16_t cell, uint32_t offset)
{
	xv_transfer_t t = { slot, kind, cell, offset };
	return t;
}

static void decode_transfers(xv_t *xv)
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
			const uint16_t slot = (uint16_t)maxu32(fetch, ready);
			if (BIT(word, 19))
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_WRITE, write, word & 0x7ffff);
				write = XV_IBUS_STAGING | ((write + 1) & 0x7f);
			}
			else
			{
				xv->transfers[xv->transfer_count++] = make_transfer(slot, XV_XFER_READ, (uint16_t)n, word & 0x7ffff);
				xv->transfers[xv->transfer_count++] = make_transfer((uint16_t)(slot + 4), XV_XFER_RETURN, read, (uint32_t)n);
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

int32_t xv_cell_r(const xv_t *xv, uint16_t address)
{
	if (address < XV_IBUS_STATIC)
		return wrap24((int32_t)xv->iram[ring_index(xv, address)]);
	if (address < XV_IBUS_MIX)
		return wrap24((int32_t)xv->iram[address]);
	if (address < XV_IBUS_BANK)
		return xv->bus[address - XV_IBUS_MIX];
	if (address < XV_IBUS_BANK_END)
		return bank_r(xv, address - XV_IBUS_BANK);
	return 0;
}

void xv_cell_w(xv_t *xv, uint16_t address, int32_t value)
{
	if (address < XV_IBUS_STATIC)
		xv->iram[ring_index(xv, address)] = (uint32_t)value;
	else if (address < XV_IBUS_MIX)
		xv->iram[address] = (uint32_t)value;
	else if (address < XV_IBUS_BANK)
		xv->bus[address - XV_IBUS_MIX] = value;
}

static void swap_work(xv_t *xv)
{
	xv->dsp.work_phase ^= 1;
	bind_work(xv);
}

static void return_w(xv_t *xv, uint16_t cell, int32_t value, int order, bool later)
{
	if (cell >= XV_IBUS_MIX && cell < XV_IBUS_BANK)
	{
		int16_t *previous = &xv->return_order[later ? 1 : 0][cell - XV_IBUS_MIX];
		if (order < *previous)
			return;
		*previous = (int16_t)order;
		(later ? xv->bus_other : xv->bus)[cell - XV_IBUS_MIX] = value;
	}
	else
		xv_cell_w(xv, cell, value);
}

static void run_transfers(xv_t *xv)
{
	if (xv->transfers_stale)
		decode_transfers(xv);
	xv_dsp_state_t *s = &xv->dsp;
	if (!xv->transfer_count && !s->tap_count)
		return;
	for (int i = 0; i < 2 * XV_WORK_CELLS; i++)
		(&xv->return_order[0][0])[i] = -1;

	int taps = 0;
	for (uint32_t n = 0; n < s->tap_count; n++)
	{
		const uint16_t slot = xv->tap_slot[n];
		const int32_t whole = xv->tap_delay[n] >> 4;
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_FIRST, (uint16_t)n, (uint32_t)(whole - (slot + 2) / XV_DSP_ROW_BUDGET));
		xv->tap_events[taps++] = make_transfer(slot, XV_XFER_TAP_SECOND, (uint16_t)n, (uint32_t)(whole + 1 - (slot + 5) / XV_DSP_ROW_BUDGET));
		xv->tap_events[taps++] = make_transfer((uint16_t)(slot + 4), XV_XFER_TAP_FRACTION, (uint16_t)n, 0);
		xv->tap_events[taps++] = make_transfer((uint16_t)(slot + 5), XV_XFER_TAP_FIRST_RETURN, (uint16_t)n, 0);
		xv->tap_events[taps++] = make_transfer((uint16_t)(slot + 7), XV_XFER_TAP_SECOND_RETURN, (uint16_t)n, 0);
	}
	sort_transfers(xv->tap_events, taps);

	int fixed = 0, tap = 0;
	while (fixed < xv->transfer_count || tap < taps)
	{
		const bool record = tap == taps || (fixed < xv->transfer_count && xv->transfers[fixed].slot <= xv->tap_events[tap].slot);
		const xv_transfer_t t = record ? xv->transfers[fixed++] : xv->tap_events[tap++];
		switch (t.kind)
		{
		case XV_XFER_WRITE:
			xv->eram[eram_index(xv, (int32_t)t.offset)] = xv_cell_r(xv, t.cell);
			break;
		case XV_XFER_READ:
			xv->fetched[t.cell] = xv->eram[eram_index(xv, (int32_t)t.offset)];
			break;
		case XV_XFER_RETURN:
			return_w(xv, t.cell, xv->fetched[t.offset], 2 * (t.slot - 4), false);
			break;
		case XV_XFER_TAP_FIRST:
		case XV_XFER_TAP_SECOND:
			xv->tap_fetched[t.cell][t.kind - XV_XFER_TAP_FIRST] = xv->eram[eram_index(xv, (int32_t)t.offset)];
			break;
		default:
		{
			const int component = t.kind == XV_XFER_TAP_FRACTION ? 2 : t.kind - XV_XFER_TAP_FIRST_RETURN;
			int32_t value = 0;
			if (t.slot != XV_DSP_ROW_BUDGET - 1)
				value = component == 2 ? (xv->tap_delay[t.cell] & 15) * 0x80000 : xv->tap_fetched[t.cell][component];
			return_w(xv, (uint16_t)(xv->tap_cell[t.cell] + component), value, 2 * xv->tap_slot[t.cell] + 1, t.slot >= XV_DSP_ROW_BUDGET);
			break;
		}
		}
	}
	s->tap_count = 0;
}

void xv_run_dsp(xv_t *xv, const int64_t *mix, uint64_t claimed)
{
	xv_dsp_state_t *s = &xv->dsp;
	swap_work(xv);
	for (int bus = 0; claimed; bus++, claimed >>= 1)
		if (BIT(claimed, 0))
			xv->bus[bus] = clamp24(mix[bus]);
	run_transfers(xv);
	for (uint32_t n = 0; n < s->late_count; n++)
		xv->bus[xv->late_cell[n] - XV_IBUS_MIX] = 0;
	s->late_count = 0;
	service_parameters(xv);

	if (xv->recompiler)
		xv_recompiler_run(xv->recompiler);
	s->cursor--;
	xv->ramp_phase++;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	xv_t *xv = user;
	xv->rows_end = -1;
	for (int n = 0; n < XV_DSP_ROWS; n++)
		decode_row(xv, n);
	xv->transfers_stale = true;
	xv->io_stale = true;
	bind_work(xv);
	if (xv->recompiler)
		xv_recompiler_reset(xv->recompiler);
	return true;
}

void xv_state(xv_t *xv, state_registry_t *reg)
{
	state_array(reg, 1, xv->regs);
	state_block(reg, 2, &xv->object_regs[0][0], XV_OBJECTS * (XV_OBJECT_END - XV_OBJECT_BASE));
	state_block(reg, 3, &xv->cache[0][0], XV_OBJECTS * XV_CACHE_CELLS);
	state_var(reg, 4, xv->high_latch);
	state_var(reg, 5, xv->bus_latch);
	state_var(reg, 6, xv->read_latch);
	state_var(reg, 7, xv->run_pending);
	state_array(reg, 8, xv->row_stage);
	state_block(reg, 9, xv->space, 0x10000);
	state_array(reg, 10, xv->iram);
	state_var(reg, 11, xv->address);
	state_array(reg, 12, xv->fifo);
	state_var(reg, 13, xv->fifo_write);
	state_var(reg, 14, xv->fifo_read);
	state_var(reg, 15, xv->irq_enable);
	state_var(reg, 16, xv->irq_pending);
	state_array(reg, 17, xv->irq_voice);
	state_array(reg, 18, xv->irq_waiting);
	state_var(reg, 19, xv->scan_select);
	state_var(reg, 20, xv->scan_read);
	state_var(reg, 21, xv->scan_write);
	state_var(reg, 22, xv->led_select);
	state_array(reg, 23, xv->led);
	state_array(reg, 24, xv->scan);
	state_var(reg, 25, xv->switch_state);
	state_var(reg, 26, xv->switch_changed);
	state_var(reg, 27, xv->switch_index);
	state_var(reg, 28, xv->scan_phase);
	state_bool(reg, 29, xv->int_state);
	state_var(reg, 30, xv->run_mask);
	state_bool_field(reg, 31, xv->voices, XV_OBJECTS, backward);
	state_bool_field(reg, 32, xv->voices, XV_OBJECTS, fetching);
	state_field(reg, 33, xv->voices, XV_OBJECTS, lap);
	state_field(reg, 34, xv->voices, XV_OBJECTS, region);
	state_bool_field(reg, 35, xv->voices, XV_OBJECTS, scaled);
	state_field(reg, 36, xv->voices, XV_OBJECTS, end_cell);
	state_field(reg, 37, xv->voices, XV_OBJECTS, filter_low);
	state_field(reg, 38, xv->voices, XV_OBJECTS, filter_band);
	state_field(reg, 39, xv->voices, XV_OBJECTS, pair_smooth);
	state_field(reg, 40, xv->voices, XV_OBJECTS, pair_ceiling);
	state_field(reg, 41, xv->rows, XV_DSP_ROWS, w0);
	state_field(reg, 42, xv->rows, XV_DSP_ROWS, w1);
	state_field(reg, 43, xv->rows, XV_DSP_ROWS, operand);
	state_block(reg, 44, xv->eram, XV_ERAM_CELLS);
	state_array(reg, 45, xv->work);
	state_array(reg, 46, xv->bank);
	state_array(reg, 47, xv->bank_next);
	state_var(reg, 48, xv->bank_live);
	state_var(reg, 49, xv->ramp_phase);
	state_var(reg, 50, xv->dsp.cursor);
	state_var(reg, 51, xv->dsp.work_phase);
	state_array(reg, 52, xv->dsp.acc);
	state_var(reg, 53, xv->dsp.product);
	state_var(reg, 54, xv->dsp.product_shift);
	state_array(reg, 55, xv->dsp.latch);
	state_var(reg, 56, xv->dsp.flag);
	state_var(reg, 57, xv->dsp.flag_carry);
	state_var(reg, 58, xv->dsp.last);
	state_var(reg, 59, xv->dsp.last_carry);
	state_var(reg, 60, xv->dsp.last_hold);
	state_array(reg, 61, xv->tap_cell);
	state_array(reg, 62, xv->tap_delay);
	state_array(reg, 63, xv->tap_slot);
	state_var(reg, 64, xv->dsp.tap_count);
	state_array(reg, 65, xv->late_cell);
	state_var(reg, 66, xv->dsp.late_count);
	state_array(reg, 67, xv->out);
	state_after_load(reg, state_restored, xv);
}
