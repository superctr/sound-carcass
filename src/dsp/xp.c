#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>
#include "dsp/xp.h"
#include "core/state.h"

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

static const uint32_t hold_masks[4] = { 0, 7, 31, 127 };
static const uint8_t hold_shifts[4] = { 0, 3, 5, 7 };
static const uint8_t phase_dither[4] = { 0, 2, 1, 3 };
static const uint8_t shift_select[4] = { 0, 1, 2, 4 };

enum { RAMP_PITCH, RAMP_TVF, RAMP_RESO, RAMP_TVA2, RAMP_TVA1 };

typedef struct ramp_pages
{
	uint8_t current, control, target, step, reason;
} ramp_pages_t;

static const ramp_pages_t RAMPS[5] = {
	{ XP_PAGE_PITCH_SEED, XP_PAGE_PITCH_CONTROL, XP_PAGE_PITCH_TARGET, XP_PAGE_PITCH_STEP, XP_IRQ_PITCH_DONE },
	{ XP_PAGE_TVF_SEED, XP_PAGE_TVF_CONTROL, XP_PAGE_TVF_TARGET, XP_PAGE_TVF_STEP, XP_IRQ_TVF_DONE },
	{ XP_PAGE_RESO_SEED, XP_PAGE_RESO_CONTROL, XP_PAGE_RESO_TARGET, 0, XP_IRQ_RESO_DONE },
	{ XP_PAGE_TVA2_SEED, XP_PAGE_TVA2_CONTROL, XP_PAGE_TVA2_TARGET, 0, XP_IRQ_TVA2_DONE },
	{ XP_PAGE_TVA1_SEED, XP_PAGE_TVA1_CONTROL, XP_PAGE_TVA1_TARGET, XP_PAGE_TVA1_STEP, XP_IRQ_VOICE_DONE },
};

static inline int32_t clamp24(int64_t v) { return (int32_t)(v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v); }
static inline int32_t clamp16(int64_t v) { return (int32_t)(v > 0x7fff ? 0x7fff : v < -0x8000 ? -0x8000 : v); }
static inline int32_t wrap29(int64_t v) { return (int32_t)((int64_t)((uint64_t)v << 35) >> 35); }
static inline int32_t wrap24(int32_t v) { return (int32_t)((uint32_t)v << 8) >> 8; }
static inline int32_t wrap20(int32_t v) { return (int32_t)((uint32_t)v << 12) >> 12; }
static inline int32_t wrap18(int32_t v) { return (int32_t)((uint32_t)v << 14) >> 14; }
static inline int32_t gain_current(int32_t cell) { return (int16_t)(cell >> 10); }
static inline int voice_count(const xp_t *xp) { return (xp->regs[XP_HIGHEST_VOICE >> 1] & 0x3f) + 1; }
static inline int slot_count(const xp_t *xp) { return voice_count(xp) * 4; }
static inline uint32_t rate_of(const xp_t *xp) { return XP_CLOCK / (3u * (uint32_t)slot_count(xp)); }
static inline int ramp_base(const xp_t *xp) { return 256 - ((xp->regs[XP_DSP_CONFIG >> 1] >> 8) & 0x1f); }
static inline int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
static inline bool bit(uint32_t v, int n) { return (v >> n) & 1; }

static inline int cell_of(int word, int parity)
{
	if (word < 0x80)
		return ((bit(word, 6) ^ parity) << 6) | (word & 0x3f);
	if (word < 0xc0)
		return (bit(word, 5) << 6) | 0x20 | (word & 0x1f);
	return 0x80 | (word & 0x3f);
}

static inline int cell(const xp_t *xp, int word) { return cell_of(word, xp->parity); }

static int32_t gain_goal(int32_t cell)
{
	const int target = cell & 0x3ff;
	int32_t goal = (int16_t)(uint16_t)(target << 6);
	if (target > 0 && target < 0x1ff)
		goal++;
	return goal;
}

static uint32_t page_mask(int index)
{
	if (index <= 0x04 || (index >= 0x20 && index <= 0x26))
		return 0xfffff;
	if (index >= 0x08 && index <= 0x0b)
		return 0xfff;
	if (index >= 0x0c && index <= 0x1e)
		return 0x3ffff;
	if (index == 0x27)
		return 0xffff;
	if (index >= 0x28 && index <= 0x2a)
		return 0xffffff;
	return 0xffffffff;
}

static int bit_reverse4(int v)
{
	return ((v & 1) << 3) | ((v & 2) << 1) | ((v & 4) >> 1) | ((v & 8) >> 3);
}

/* ---------------------------------------------------------------- device */

static inline int32_t exp_sum(const xp_t *xp, int32_t value)
{
	const int index = (value >> 6) & 0xff;
	const int fraction = value & 0x3f;
	return (((64 - fraction) * xp->exp_table[index]) >> 2) + ((fraction * xp->exp_table[index + 1]) >> 2);
}

static int32_t exp_decode(const xp_t *xp, int32_t value)
{
	if (value == 0)
		return 0;
	return (exp_sum(xp, value) >> 1) >> (15 - ((value >> 14) & 15));
}

static int32_t cutoff_decode(const xp_t *xp, int32_t value)
{
	if (value == 0)
		return 0;
	return ((exp_sum(xp, value) << 1) >> (15 - ((value >> 14) & 15))) & 0xffffe;
}

bool xp_init(xp_t *xp, const xp_link_t *link, jit_alloc_t *jit, const bus_t *wave)
{
	memset(xp, 0, sizeof(*xp));
	xp->state_strobes = XP_STROBES_STATE;
	xp->frame_rate = XP_CLOCK / 768;
	xp->link = *link;
	xp->jit = jit;
	xp->wave = wave;
	xp->eram = calloc(XP_ERAM_SIZE, sizeof(int32_t));
	if (!xp->eram)
		return false;
	for (int i = 0; i <= 256; i++)
		xp->exp_table[i] = (int32_t)floor(exp2(14.0 + i / 256.0) + 0.5);
	return true;
}

void xp_release(xp_t *xp)
{
	jit_code_free(xp->jit, &xp->code[0]);
	jit_code_free(xp->jit, &xp->code[1]);
	xp->frame[0] = xp->frame[1] = NULL;
	free(xp->eram);
	xp->eram = NULL;
}

static void update_int(xp_t *xp)
{
	if (xp->irq_active != xp->int_state)
	{
		xp->int_state = xp->irq_active;
		xp->link.irq(xp->link.user, xp->int_state);
	}
}

void xp_reset(xp_t *xp)
{
	memset(xp->regs, 0, sizeof(xp->regs));
	memset(xp->eram, 0, XP_ERAM_SIZE * sizeof(int32_t));
	memset(xp->iram, 0, sizeof(xp->iram));
	memset(xp->iram_ramping, 0, sizeof(xp->iram_ramping));
	memset(xp->voices, 0, sizeof(xp->voices));
	memset(xp->still, 0, sizeof(xp->still));
	memset(&xp->dsp, 0, sizeof(xp->dsp));
	xp->dsp.latch = -0x800000;
	memset(xp->port_word, 0, sizeof(xp->port_word));
	memset(xp->port_a_out, 0, sizeof(xp->port_a_out));
	xp->program_dirty = true;
	xp->dsp_enabled = false;
	xp->parity = 0;
	xp->named_words = 0;
	xp->send_mask = 0;
	xp->sends_dirty = true;
	memset(xp->live, 0, sizeof(xp->live));
	xp->strobe_count = 0;
	xp->run_mask = 0;
	xp->run_pending = 0;
	xp->read_latch = 0;
	xp->write_latch = 0;
	xp->frame_counter = 0;
	xp->irq_event = 0;
	xp->irq_active = false;
	xp->irq_frame_used = false;
	update_int(xp);
}

static bool offer_irq(xp_t *xp, int voice, int reason)
{
	if (!bit(xp->regs[XP_IRQ_STATUS >> 1], reason))
		return true;
	if (xp->irq_active || xp->irq_frame_used)
		return false;

	xp->irq_event = (uint16_t)((voice << 8) | reason);
	xp->irq_active = true;
	xp->irq_frame_used = true;
	update_int(xp);
	return true;
}

/* ---------------------------------------------------------------- host interface */

static inline uint32_t page(const xp_t *xp, int voice, int index)
{
	return xp->voices[voice & 63].page[index];
}

static inline void set_page(xp_t *xp, int voice, int index, uint32_t value)
{
	xp->voices[voice & 63].page[index] = value;
}

static inline uint16_t page_half(const xp_t *xp, uint32_t address)
{
	const uint32_t value = xp->voices[(address >> 2) & 63].page[address >> 8];
	return (uint16_t)(bit(address, 1) ? value : value >> 16);
}

static inline uint16_t send(const xp_t *xp, int voice, int bank)
{
	return xp->regs[(XP_SEND_BASE >> 1) + (bank & 3) * 64 + (voice & 63)];
}

static inline bool running(const xp_t *xp, int voice) { return bit((uint32_t)(xp->run_mask >> (voice & 63)), 0); }

static inline uint8_t wave_byte(const xp_t *xp, uint32_t address)
{
	return bus_load8(xp->wave, address);
}

static inline uint8_t rom_byte(const xp_t *xp, int region, uint32_t offset)
{
	return wave_byte(xp, ((uint32_t)(region & 0x7f) << 20) | (offset & 0xfffff));
}

static inline int host_cell(uint32_t address) { return (int)((address - XP_IRAM_BASE) >> 2); }

static void write_iram(xp_t *xp, int c, uint32_t value)
{
	xp->iram[c] = c >= 0x80 ? (int32_t)(value << 6) >> 6 : wrap24((int32_t)value);
	if (c >= 0x80)
		xp->iram_ramping[c & 0x3f] = 0;
}

static void write_iram_target(xp_t *xp, int word, uint16_t value)
{
	const int c = cell(xp, word);
	if (word >= ramp_base(xp))
	{
		xp->iram[c] = (xp->iram[c] & ~0x3ff) | (value & 0x3ff);
		xp->iram_ramping[c & 0x3f] = 1;
	}
	else
	{
		xp->iram[c] = value;
		xp->iram_ramping[c & 0x3f] = 0;
	}
}

static void load_latch(xp_t *xp, uint32_t address, uint32_t lane)
{
	if (address < XP_CRAM_BASE)
	{
		if (bit(address, 1))
			xp->read_latch = xp->voices[(address >> 2) & 63].page[address >> 8] & page_mask(address >> 8);
	}
	else if (address < XP_IRAM_BASE)
		xp->read_latch = xp->regs[address >> 1];
	else if (address < XP_IRAM3_TARGET_BASE)
	{
		if (bit(address, 1))
		{
			const int c = host_cell(address);
			xp->read_latch = c >= 128 ? (uint32_t)xp->iram[c] & 0x3ffffff : (uint32_t)clamp24(xp->iram[c]) & 0xffffff;
		}
	}
	else if (address < XP_PRAM_BASE)
		xp->read_latch = 0;
	else if (address < XP_RUN_MASK)
	{
		if (bit(address, 1))
			xp->read_latch = (((uint32_t)xp->regs[(address >> 1) & ~1] << 16) | xp->regs[address >> 1]) & 0x0fffffff;
	}
	else if (address >= XP_SEND_BASE && address < XP_ROM_WINDOW)
		xp->read_latch = xp->regs[address >> 1];
	else if (address >= XP_ROM_WINDOW)
	{
		const uint32_t base = ((uint32_t)(xp->regs[XP_ROM_BANK >> 1] & 0x7f) << 20) | ((uint32_t)(xp->regs[XP_ROM_PAGE >> 1] & 0x3ff) << 10);
		const unsigned select = base >> 24;
		const uint8_t descriptor = (uint8_t)(xp->regs[(XP_ROM_SELECT >> 1) + (select >> 1)] >> (bit(select, 0) ? 8 : 0));
		const uint32_t byte = base | ((address - XP_ROM_WINDOW) + (bit(descriptor, 0) ? 0 : lane));
		if (bit(descriptor, 0))
			xp->read_latch = wave_byte(xp, byte) | ((uint32_t)wave_byte(xp, byte + 1) << 8);
		else
			xp->read_latch = wave_byte(xp, byte);
	}
}

static uint32_t translate(const xp_t *xp, uint32_t address)
{
	if (address >= XP_VOICE_WINDOW && address < XP_VOICE_WINDOW_END)
		return ((address - XP_VOICE_WINDOW) >> 2) * 0x100 + (xp->regs[XP_VOICE_SELECT >> 1] & 0x3f) * 4 + (address & 2);
	if (address >= XP_SEND_WINDOW && address < XP_SEND_BASE)
		return XP_SEND_BASE + ((address - XP_SEND_WINDOW) >> 1) * 0x80 + (xp->regs[XP_VOICE_SELECT >> 1] & 0x3f) * 2;
	return address;
}

static void write_run_mask(xp_t *xp, int word, uint16_t data);
static void commit_run_mask(xp_t *xp);
static void decode_cram(xp_slot_t *s, uint16_t c);
static uint16_t decode_offset(const xp_t *xp, int i);

uint16_t xp_read(xp_t *xp, uint32_t offset, uint16_t mask)
{
	const uint32_t address = translate(xp, (offset << 1) & 0x3ffe);
	uint16_t data = 0;

	if (address < XP_RUN_MASK || address >= XP_SEND_BASE)
		load_latch(xp, address, mask == 0x00ff ? 1 : 0);
	else
	{
		if (address < XP_ROM_SELECT)
			commit_run_mask(xp);
		switch (address)
		{
		case XP_RUN_MASK: case XP_RUN_MASK + 2: case XP_RUN_MASK + 4: case XP_RUN_MASK + 6:
		case XP_DSP_MODE:
		case XP_VOICE_SELECT:
			break;
		case XP_READBACK_LOW:
			data = xp->read_latch & 0xffff;
			break;
		case XP_READBACK_HIGH:
			data = (uint16_t)(xp->read_latch >> 16);
			break;
		case XP_IRQ_STATUS:
			data = xp->irq_event;
			break;
		case XP_IRQ_ACK:
			xp->irq_active = false;
			update_int(xp);
			break;
		case XP_STATUS:
			data = (xp->regs[XP_STATUS >> 1] & ~0x40) | (((xp->regs[XP_DIAG_SELECT >> 1] & 0x7ff) >= 0x5a0) ? 0x40 : 0);
			break;
		default:
			data = xp->regs[address >> 1];
			break;
		}
	}
	return data;
}

void xp_write(xp_t *xp, uint32_t offset, uint16_t data, uint16_t mask)
{
	const uint32_t address = translate(xp, (offset << 1) & 0x3ffe);
	const uint16_t old = address < XP_CRAM_BASE ? page_half(xp, address) : xp->regs[address >> 1];
	data = (uint16_t)((old & ~mask) | (data & mask));

	if (address < XP_CRAM_BASE)
	{
		if (!bit(address, 1))
			xp->write_latch = data;
		else
		{
			xp_voice_t *v = &xp->voices[(address >> 2) & 63];
			const int index = (int)(address >> 8);
			uint32_t value = ((uint32_t)xp->write_latch << 16) | data;
			if (index == XP_PAGE_CONTROL && v->phase == XP_RUNNING && !bit(value, 10))
				value |= v->page[XP_PAGE_CONTROL] & 0x20080;
			else if (index == XP_PAGE_TVA1_CONTROL && ((value >> 14) & 3) == 2)
			{
				value |= 0x4000;
				v->fade_entry = 1;
			}
			v->page[index] = value;
			xp->still[(address >> 2) & 63] = 0;
		}
	}
	else if (address < XP_IRAM_BASE)
	{
		const int i = (int)((address - XP_CRAM_BASE) >> 1);
		if (xp->regs[address >> 1] == data)
			return;
		xp->regs[address >> 1] = data;
		if ((xp->live[i] & XP_LIVE_CRAM) && !xp->program_dirty && xp->slots[i].function != 0)
			decode_cram(&xp->slots[i], data);
		else
		{
			if (xp->frame[0])
				xp->live[i] |= XP_LIVE_CRAM;
			xp->program_dirty = true;
		}
	}
	else if (address < XP_IRAM3_TARGET_BASE)
	{
		if (!bit(address, 1))
			xp->write_latch = data;
		else
			write_iram(xp, host_cell(address), ((uint32_t)xp->write_latch << 16) | data);
	}
	else if (address < XP_PRAM_BASE)
	{
		xp->regs[address >> 1] = data;
		write_iram_target(xp, 0xe0 + ((address >> 1) & 0x1f), data);
	}
	else if (address < XP_RUN_MASK)
	{
		if (!bit(address, 1))
			xp->write_latch = data;
		else
		{
			const int j = (int)((address - XP_PRAM_BASE) >> 2);
			const uint32_t was = ((uint32_t)xp->regs[(address >> 1) & ~1] << 16) | xp->regs[address >> 1];
			const uint32_t now = ((uint32_t)xp->write_latch << 16) | data;
			const uint32_t changed = was ^ now;
			xp->regs[(address >> 1) & ~1] = xp->write_latch;
			xp->regs[address >> 1] = data;
			if (!changed)
				return;
			const int first = xp->slots[j].eram_op && !(changed & ~(0x7fu << 16)) ? j
				: xp->slots[j].eram_second && !(changed & ~(0x1ffu << 16)) ? j - 1 : -1;
			if (first >= 0 && (xp->live[first] & XP_LIVE_OFFSET) && !xp->program_dirty)
				xp->slots[first].eram_offset = decode_offset(xp, first);
			else
			{
				if (first >= 0 && xp->frame[0])
					xp->live[first] |= XP_LIVE_OFFSET;
				xp->program_dirty = true;
			}
		}
	}
	else if (address < XP_SEND_BASE)
	{
		xp->regs[address >> 1] = data;
		if (address < XP_ROM_SELECT)
			write_run_mask(xp, (int)((address - XP_RUN_MASK) >> 1), data);
		else if (address == XP_HIGHEST_VOICE || address == XP_DSP_CONFIG)
		{
			if (address == XP_HIGHEST_VOICE)
				xp->frame_rate = rate_of(xp);
			xp->program_dirty = true;
			xp->sends_dirty = true;
		}
	}
	else if (address < XP_ROM_WINDOW)
	{
		xp->regs[address >> 1] = data;
		xp->sends_dirty = true;
	}
}

static void write_run_mask(xp_t *xp, int word, uint16_t data)
{
	const uint64_t written = (uint64_t)data << (word * 16);
	const uint64_t field = (uint64_t)0xffff << (word * 16);
	const uint64_t cleared = xp->run_mask & field & ~written;

	xp->run_mask &= ~cleared;
	xp->run_pending = (xp->run_pending & ~field) | (written & ~xp->run_mask);
	for (int n = word * 16; n < word * 16 + 16; n++)
		if ((cleared >> n) & 1)
		{
			xp->voices[n].phase = XP_IDLE;
			xp->still[n] = 0;
		}
}

static void commit_run_mask(xp_t *xp)
{
	const uint64_t launched = xp->run_pending;
	if (!launched)
		return;
	xp->run_mask |= launched;
	xp->run_pending = 0;
	for (int n = 0; n < XP_VOICES; n++)
		if ((launched >> n) & 1)
		{
			xp->voices[n].phase = XP_PRELOAD;
			xp->still[n] = 0;
		}
}

/* ---------------------------------------------------------------- ramps */

static bool linear_law(int index, uint32_t control)
{
	switch (index)
	{
	case RAMP_PITCH: case RAMP_TVF: case RAMP_TVA1: return ((control >> 14) & 3) == 1;
	default: return false;
	}
}

static int32_t linear_step(int32_t target, int32_t current, int rate)
{
	const int32_t diff = target - current;
	return 2 * (((diff >> 3) * rate) >> 10) + (diff > 0 ? 1 : 0);
}

static bool s_curve_law(int index, uint32_t control)
{
	return index == RAMP_TVA1 && ((control >> 14) & 3) >= 2;
}

static inline void offer_terminal(xp_t *xp, int n, uint32_t *p, const ramp_pages_t *rp, uint32_t control)
{
	if (bit(control, 16) && bit(xp->regs[XP_IRQ_STATUS >> 1], rp->reason) && offer_irq(xp, n, rp->reason))
		p[rp->control] = control | 0x20000;
}

/* whether a visit is a service, and the parity bit its step takes */
typedef struct ramp_clock
{
	bool service;
	int32_t parity;
} ramp_clock_t;

static inline ramp_clock_t ramp_clock_of(const xp_t *xp, int k, uint32_t control)
{
	const uint32_t clock = (k == RAMP_TVA1) ? (xp->frame_counter >> 1) : (xp->frame_counter >> 3);
	const int divider = (control >> 12) & 3;
	return (ramp_clock_t){ !(clock & hold_masks[divider]), k == RAMP_RESO ? 0 : (int32_t)(((clock >> hold_shifts[divider]) & 1) ^ 1) };
}

static inline int32_t ramp_target(const uint32_t *p, int k)
{
	const int32_t target = (int32_t)(p[RAMPS[k].target] & 0x3fffe);
	return k == RAMP_RESO ? target << 2 : target;
}

static inline int32_t ramp_current(const uint32_t *p, int k)
{
	return (int32_t)(p[RAMPS[k].current] & (k == RAMP_RESO ? 0xfffff : 0x3ffff));
}

static inline __attribute__((always_inline)) int32_t step_ramp(uint32_t *p, int k, uint32_t control, int32_t current, int32_t target, int32_t step, int32_t parity)
{
	const bool reso = k == RAMP_RESO;
	if (linear_law(k, control))
	{
		if (current != target)
		{
			const int32_t moved = current + ((step + (current < target ? parity : 0)) >> 1);
			current = (target > current) ? min32(moved, target) : max32(moved, target);
		}
	}
	else
	{
		const int rate = control & 0xfff;
		const int32_t diff = target - current;
		const int quantum = reso ? 4 : 1;
		int32_t s = ((((reso ? diff / 4 : diff) >> 3) * rate) >> 10) * quantum;
		if ((diff > 0 && current + s < target) || (!rate && diff))
			s += reso ? 2 : parity;
		current = max32(current + s, 0) & (reso ? 0xffffe : 0x3ffff);
	}
	p[RAMPS[k].current] = (uint32_t)current;
	return current;
}

static void launch_ramp(xp_t *xp, int n, int k)
{
	uint32_t *p = xp->voices[n].page;
	const ramp_pages_t *rp = &RAMPS[k];
	const uint32_t control = p[rp->control];
	if (bit(control, 17))
		return;
	const ramp_clock_t clock = ramp_clock_of(xp, k, control);
	if (!clock.service)
		return;
	const int32_t target = ramp_target(p, k);
	const int32_t current = ramp_current(p, k);
	const int32_t step = linear_law(k, control) ? linear_step(target, current, control & 0xfff) : 0;
	if (step_ramp(p, k, control, current, target, step, clock.parity) == target)
		offer_terminal(xp, n, p, rp, control);
}

static __attribute__((noinline)) void enter_fade(xp_t *xp, int n, uint32_t *p)
{
	const ramp_pages_t *rp = &RAMPS[RAMP_TVA1];
	const uint32_t control = p[rp->control];
	xp->voices[n].fade_entry = 0;
	p[rp->target] = (((uint32_t)ramp_current(p, RAMP_TVA1) >> 3) << 2) | 1;
	if (!bit(control, 17) && ramp_clock_of(xp, RAMP_TVA1, control).service)
		p[rp->step] = 0;
}

static void fade_ramp(xp_t *xp, int n, uint32_t *p, uint32_t control)
{
	const ramp_pages_t *rp = &RAMPS[RAMP_TVA1];
	if (bit(control, 17))
		return;

	const int32_t previous = ramp_current(p, RAMP_TVA1);
	if (!(previous >> 1))
		offer_terminal(xp, n, p, rp, control);
	const ramp_clock_t clock = ramp_clock_of(xp, RAMP_TVA1, control);
	if (!clock.service)
		return;

	const int rate = control & 0xfff;
	const int32_t velocity = wrap20((int32_t)p[rp->step]);
	const int32_t next = previous + ((velocity + clock.parity) >> 1);
	p[rp->current] = (uint32_t)((next < 0 || next > 0x3ffff) ? 0 : next);

	int32_t steer;
	if (!(previous >> 1))
		steer = velocity < 0 ? velocity + rate : -1;
	else
		steer = previous > ramp_target(p, RAMP_TVA1) ? velocity - rate : velocity + rate;
	p[rp->step] = (uint32_t)min32(steer, -1) & 0xfffff;
}

static inline __attribute__((always_inline)) void service_ramp(xp_t *xp, int n, uint32_t *p, int k)
{
	const ramp_pages_t *rp = &RAMPS[k];
	if (k == RAMP_TVA1 && __builtin_expect(xp->voices[n].fade_entry, 0))
	{
		enter_fade(xp, n, p);
		return;
	}

	const uint32_t control = p[rp->control];
	if (s_curve_law(k, control))
	{
		fade_ramp(xp, n, p, control);
		return;
	}

	const bool linear = linear_law(k, control);
	if (linear && !bit(p[rp->target], 0))
	{
		p[rp->target] |= 1;
		p[rp->step] = (uint32_t)linear_step(ramp_target(p, k), ramp_current(p, k), control & 0xfff) & 0xfffff;
		return;
	}

	if (bit(control, 17))
		return;

	const int32_t target = ramp_target(p, k);
	const int32_t current = ramp_current(p, k);
	const bool reports_on_service = linear && (k == RAMP_TVF || k == RAMP_TVA1);
	if (!reports_on_service && current == target)
	{
		offer_terminal(xp, n, p, rp, control);
		return;
	}

	const ramp_clock_t clock = ramp_clock_of(xp, k, control);
	if (!clock.service)
		return;

	const int32_t step = linear ? wrap20((int32_t)p[rp->step]) : 0;
	if (step_ramp(p, k, control, current, target, step, clock.parity) == target && reports_on_service)
		offer_terminal(xp, n, p, rp, control);
}

static void ramp_pitch(xp_t *xp, int n, uint32_t *p) { service_ramp(xp, n, p, RAMP_PITCH); }
static void ramp_tvf(xp_t *xp, int n, uint32_t *p) { service_ramp(xp, n, p, RAMP_TVF); }
static void ramp_reso(xp_t *xp, int n, uint32_t *p) { service_ramp(xp, n, p, RAMP_RESO); }
static void ramp_tva2(xp_t *xp, int n, uint32_t *p) { service_ramp(xp, n, p, RAMP_TVA2); }
static void ramp_tva1(xp_t *xp, int n, uint32_t *p) { service_ramp(xp, n, p, RAMP_TVA1); }

static inline void update_amplitude(uint32_t *p)
{
	const int32_t tva1 = p[XP_PAGE_TVA1_SEED] & 0x3ffff;
	const int32_t tva2 = p[XP_PAGE_TVA2_SEED] & 0x3ffff;
	int32_t amplitude;
	if (bit(p[XP_PAGE_TVA2_CONTROL], 14))
	{
		int64_t sum = ((int64_t)tva1 + tva2) << 2;
		amplitude = (int32_t)(sum > 0xffffe ? 0xffffe : sum < 0 ? 0 : sum) & ~1;
	}
	else
		amplitude = (int32_t)(((int64_t)(tva1 >> 3) * (tva2 >> 4)) >> 8) & ~1;
	p[XP_PAGE_AMPLITUDE] = (uint32_t)amplitude;
}

/* ---------------------------------------------------------------- address generator and DPCM */

typedef struct address_step
{
	uint32_t address;
	bool backward;
} address_step_t;

typedef struct reader_bounds
{
	uint32_t loop, end, pair;
	bool looping, alternate, marks;
} reader_bounds_t;

static inline bool wide_bus(const xp_t *xp, uint32_t control)
{
	const unsigned select = (control >> 4) & 7;
	return bit((uint32_t)xp->regs[(XP_ROM_SELECT >> 1) + (select >> 1)] >> (bit(select, 0) ? 8 : 0), 0);
}

static reader_bounds_t reader_bounds(const xp_t *xp, int n, uint32_t control)
{
	const uint32_t *p = xp->voices[n].page;
	reader_bounds_t b;
	b.loop = p[XP_PAGE_LOOP] & 0xfffff;
	b.end = p[XP_PAGE_END] & 0xfffff;
	b.looping = b.loop < b.end;
	b.alternate = bit(control, 12);
	b.marks = !(b.alternate && bit(control, 14));
	b.pair = wide_bus(xp, control) ? 1 : 0;
	return b;
}

static const uint8_t *region_base(const xp_t *xp, int region)
{
	return xp->wave->page8[region & 0x7f];
}

static inline uint8_t region_byte(const xp_t *xp, int region, const uint8_t *base, uint32_t offset)
{
	return base ? base[offset & 0xfffff] : rom_byte(xp, region, offset);
}

/* a decoded cell: the mantissa and the power of two its exponent scales it by (zero when the cell is silent) */
typedef struct wave_cell
{
	int32_t mantissa;
	int32_t scale;
} wave_cell_t;

static const uint16_t gap_scale[16] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 0, 0, 0, 0, 0 };

static inline wave_cell_t cell_at(const xp_t *xp, int region, const uint8_t *base, int format, uint32_t address)
{
	const uint8_t byte = region_byte(xp, region, base, address);
	if (bit(format, 1))
	{
		const int shift = (byte >> 4) & 7;
		const int mantissa = shift ? (byte & 0x0f) + 16 : (byte & 0x0f);
		return (wave_cell_t){ bit(byte, 7) ? -mantissa : mantissa, 1 << (shift ? shift + 5 : 6) };
	}
	if (bit(format, 0))
		return (wave_cell_t){ (int8_t)byte, 1 };

	const uint8_t shifts = region_byte(xp, region, base, address >> 5);
	return (wave_cell_t){ (int8_t)byte, gap_scale[(shifts >> ((address >> 2) & 4)) & 15] };
}

static inline int32_t delta_of(wave_cell_t c) { return (int32_t)((uint32_t)c.mantissa * (uint32_t)c.scale); }

static inline int32_t tap(int32_t weight, wave_cell_t c) { return (((weight * c.mantissa) & ~3) * c.scale) >> 10; }

static void launch(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	xp_voice_t *v = &xp->voices[n];
	const uint32_t control = p[XP_PAGE_CONTROL];

	v->format = (uint8_t)((bit(control, 9) << 1) | bit(control, 7));
	v->advanced = 0;
	v->preloaded = !(bit(control, 19) && !bit(control, 18));
	if (!v->preloaded)
		return;
	p[XP_PAGE_CONTROL] = control | 0x80;

	const uint32_t address = p[XP_PAGE_ADDRESS] & 0xfffff;
	const uint32_t span = (address >> 5) & ~1u;
	p[XP_PAGE_EXPONENTS] = rom_byte(xp, (int)control, span) | ((uint32_t)rom_byte(xp, (int)control, span + 1) << 8);
}

static inline address_step_t advance(const reader_bounds_t *b, address_step_t s)
{
	const uint32_t loop = b->loop;
	const uint32_t end = b->end;
	const bool looping = b->looping;
	const bool alternate = b->alternate;

	if (!s.backward)
	{
		if (s.address < end)
			return (address_step_t){ s.address + 1, false };
		if (!looping)
			return (address_step_t){ s.address >= end ? s.address : s.address + 1, false };
		if (s.address >= end)
			return alternate ? (address_step_t){ s.address, true } : (address_step_t){ loop, false };
		return (address_step_t){ s.address + 1, false };
	}

	if (s.address <= loop)
	{
		if (alternate && looping)
			return (address_step_t){ s.address, false };
		return (address_step_t){ s.address, true };
	}
	return (address_step_t){ s.address - 1, true };
}

static inline bool at_marker(const reader_bounds_t *b, address_step_t s)
{
	return b->marks && (s.backward ? ((s.address & ~b->pair) <= b->loop) : ((s.address | b->pair) >= b->loop));
}

static void marker_reached(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	const uint32_t control = p[XP_PAGE_CONTROL];
	if (bit(control, 16) || (bit(control, 12) && bit(control, 14)))
		return;
	if (bit(control, 15) && !offer_irq(xp, n, bit(control, 14) ? XP_IRQ_LOOP_ALTERNATE : XP_IRQ_LOOP_REACHED))
		return;
	p[XP_PAGE_CONTROL] = control | (bit(control, 17) ? 0x10000 : 0x20000);
}

static void update_mute(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	const uint32_t control = p[XP_PAGE_CONTROL];
	if (bit(control, 19) == bit(control, 18))
		return;
	if (bit(control, 19))
	{
		if (!bit(xp->regs[XP_IRQ_STATUS >> 1], XP_IRQ_MUTE_CHANGED) || !offer_irq(xp, n, XP_IRQ_MUTE_CHANGED))
			return;
	}
	else if (bit(control, 15) && !offer_irq(xp, n, XP_IRQ_MUTE_CHANGED))
		return;
	p[XP_PAGE_CONTROL] = control ^ 0x40000;
}

/* ---------------------------------------------------------------- the voice */

static void build_sends(xp_t *xp)
{
	xp->named_words = 0;
	xp->send_mask = 0;
	for (int n = 0; n < voice_count(xp); n++)
	{
		xp_voice_t *v = &xp->voices[n];
		v->send_count = 0;
		for (int bank = 0; bank < 4; bank++)
		{
			const uint16_t s = send(xp, n, bank);
			xp->named_words |= (uint64_t)1 << (s & 63);
			if ((s >> 6) && !(bank == 2 && (s & 63) == (send(xp, n, 3) & 63)))
			{
				v->send_word[v->send_count] = s & 63;
				v->send_level[v->send_count] = s >> 6;
				v->send_count++;
			}
		}
		if (v->send_count)
			xp->send_mask |= (uint64_t)1 << n;
	}
	xp->sends_dirty = false;
}

static void clear_named_words(xp_t *xp)
{
	if (xp->sends_dirty)
		build_sends(xp);
	for (uint64_t named = xp->named_words; named; named &= named - 1)
		xp->iram[cell_of(0x40 + __builtin_ctzll(named), xp->parity ^ 1)] = 0;
}

static inline __attribute__((always_inline)) void deposit_sends(int32_t *bus, const xp_voice_t *v, int64_t magnitude, bool negative)
{
	const int count = v->send_count;
	for (int i = 0; i < count; i++)
	{
		int32_t *cell = bus + v->send_word[i];
		const int64_t step = (magnitude * v->send_level[i]) >> 9;
		const int64_t sum = negative ? *cell - step : *cell + step;
		const int64_t high = sum > 0x7fffff ? 0x7fffff : sum;
		*cell = (int32_t)(high < -0x800000 ? -0x800000 : high);
	}
}

static void deposit_all(xp_t *xp)
{
	int32_t *bus = xp->iram + (xp->parity << 6);
	for (uint64_t mask = xp->send_mask; mask; mask &= mask - 1)
	{
		const xp_voice_t *v = &xp->voices[__builtin_ctzll(mask)];
		const int32_t output = wrap24((int32_t)v->page[XP_PAGE_OUTPUT]);
		if (output > 0)
			deposit_sends(bus, v, output, false);
		else if (output < 0)
			deposit_sends(bus, v, -(int64_t)output, true);
	}
}

static inline __attribute__((always_inline)) int32_t filter(uint32_t *p, int mode, int32_t in)
{
	const int32_t f = p[XP_PAGE_CUTOFF] & 0xffff0;
	const int32_t q = p[XP_PAGE_RESO_SEED] & 0xffff0;
	int32_t low = wrap24((int32_t)p[XP_PAGE_FILTER_LOW]);
	int32_t band = wrap24((int32_t)p[XP_PAGE_FILTER_BAND]);
	low = clamp24(low + ((int64_t)f * band) / (1 << 19));
	const int64_t node = in - ((int32_t)(((int64_t)q * band) / (1 << 19)) + low);
	const int32_t high = (int32_t)(node > 0x7fffff ? 0x7fffff : node < -0x7fffff ? -0x7fffff : node);
	band = clamp24(band + ((int64_t)f * high) / (1 << 19));
	p[XP_PAGE_FILTER_LOW] = (uint32_t)low & 0xffffff;
	p[XP_PAGE_FILTER_BAND] = (uint32_t)band & 0xffffff;
	switch (mode)
	{
	case 0: return low;
	case 1: return band;
	case 2: return high;
	default: return clamp24((int64_t)high - low);
	}
}

static inline __attribute__((always_inline)) int32_t amplify(const uint32_t *p, int32_t value)
{
	return clamp24(((int64_t)value * ((p[XP_PAGE_SMOOTH] & 0xffff) << 4)) / (1 << 19));
}

static inline bool pairs(const xp_t *xp, int n)
{
	const uint32_t control = xp->voices[n].page[XP_PAGE_FILTER];
	const int structure = (control >> 12) & 15;
	return !bit(n, 0) && bit(control, 4) && structure >= 1 && structure <= 9;
}

static inline bool sounds(uint32_t control) { return bit(control, 10) || bit(control, 18) || !bit(control, 19); }

static inline bool reads(const xp_voice_t *v, uint32_t control) { return v->preloaded && !bit(control, 10) && !(control & 0xc0000); }

static bool sounding(const xp_t *xp, int n)
{
	const uint32_t *p = xp->voices[n].page;
	return xp->voices[n].phase == XP_RUNNING && sounds(p[XP_PAGE_CONTROL]);
}

enum { READ_GAPPED, READ_PCM8, READ_NIBBLE, READ_ANY };

/* one wave cell as the format decodes it; READ_ANY also covers a region the ROM backs only in part */
static inline __attribute__((always_inline)) wave_cell_t fetch(const xp_t *xp, int kind, int format, int region, const uint8_t *base, uint32_t address)
{
	if (kind == READ_ANY)
		return cell_at(xp, region, base, format, address);
	const uint8_t byte = base[address];
	if (kind == READ_NIBBLE)
	{
		const int shift = (byte >> 4) & 7;
		const int mantissa = shift ? (byte & 0x0f) + 16 : (byte & 0x0f);
		return (wave_cell_t){ bit(byte, 7) ? -mantissa : mantissa, 1 << (shift ? shift + 5 : 6) };
	}
	if (kind == READ_PCM8)
		return (wave_cell_t){ (int8_t)byte, 1 };
	const uint8_t shifts = base[address >> 5];
	return (wave_cell_t){ (int8_t)byte, gap_scale[(shifts >> ((address >> 2) & 4)) & 15] };
}

/* the phase, address and predictor pages advanced by one frame of the reader; returns the interpolated sample */
static inline __attribute__((always_inline)) int32_t play(xp_t *xp, int n, uint32_t *p, uint32_t control, uint32_t service, int kind, int format, int region, const uint8_t *base)
{
	const uint32_t packed = p[XP_PAGE_PHASE];
	uint32_t phase = (packed >> 4) & 0x3fff;
	const uint32_t address = p[XP_PAGE_ADDRESS] & 0xfffff;
	int32_t predictor = wrap18((int32_t)p[XP_PAGE_PREDICTOR]);
	const bool backward = bit(control, 11) ^ bit(control, 13);
	const reader_bounds_t bounds = reader_bounds(xp, n, control);

	const address_step_t s0 = { address, backward };
	address_step_t s1, s2;
	if (__builtin_expect(!backward && address + 2 < bounds.end, 1))
	{
		s1 = (address_step_t){ address + 1, false };
		s2 = (address_step_t){ address + 2, false };
	}
	else
	{
		s1 = advance(&bounds, s0);
		s2 = advance(&bounds, s1);
	}
	const wave_cell_t c0 = fetch(xp, kind, format, region, base, s0.address);
	const wave_cell_t c1 = fetch(xp, kind, format, region, base, s1.address);
	const wave_cell_t c2 = fetch(xp, kind, format, region, base, s2.address);
	const int32_t sum = 4 * predictor + tap(interp_weights[0][phase >> 7], c0) + tap(interp_weights[1][phase >> 7], c1) + tap(interp_weights[2][phase >> 7], c2);
	const int32_t sample = wrap20(sum) >> (3 - ((service >> 3) & 3));

	const uint32_t increment = p[XP_PAGE_INCREMENT] & 0x3ffff;
	const uint32_t span = address >> 6;
	const uint32_t accumulated = phase + (increment >> 2) + (((increment & 3) > phase_dither[xp->frame_counter & 3]) ? 1 : 0);
	phase = accumulated & 0x3fff;
	address_step_t current = s0;
	for (uint32_t carry = accumulated >> 14; carry; carry--)
	{
		predictor = wrap18(predictor + delta_of(fetch(xp, kind, format, region, base, current.address)));
		if (at_marker(&bounds, current) && !bit(p[XP_PAGE_CONTROL], 16))
			marker_reached(xp, n);
		const address_step_t next = advance(&bounds, current);
		if (next.backward != current.backward)
		{
			control ^= 0x2000;
			p[XP_PAGE_CONTROL] = control;
		}
		current = next;
	}
	if ((current.address >> 6) != span)
	{
		const uint32_t exponents = (current.address >> 5) & ~1u;
		p[XP_PAGE_EXPONENTS] = rom_byte(xp, (int)control, exponents) | ((uint32_t)rom_byte(xp, (int)control, exponents + 1) << 8);
	}
	p[XP_PAGE_PHASE] = (phase << 4) | ((packed + (accumulated >> 14)) & 15);
	p[XP_PAGE_ADDRESS] = current.address;
	p[XP_PAGE_PREDICTOR] = (uint32_t)predictor & 0x3ffff;
	return sample;
}

static __attribute__((noinline)) int32_t play_any(xp_t *xp, int n, uint32_t *p, uint32_t control, uint32_t service, int format, int region, const uint8_t *base)
{
	return play(xp, n, p, control, service, READ_ANY, format, region, base);
}

static __attribute__((noinline)) int32_t play_nibble(xp_t *xp, int n, uint32_t *p, uint32_t control, uint32_t service, int format, int region, const uint8_t *base)
{
	return play(xp, n, p, control, service, READ_NIBBLE, format, region, base);
}

static __attribute__((noinline)) int32_t play_pcm8(xp_t *xp, int n, uint32_t *p, uint32_t control, uint32_t service, int format, int region, const uint8_t *base)
{
	return play(xp, n, p, control, service, READ_PCM8, format, region, base);
}

static __attribute__((noinline)) int32_t play_gapped(xp_t *xp, int n, uint32_t *p, uint32_t control, uint32_t service, int format, int region, const uint8_t *base)
{
	return play(xp, n, p, control, service, READ_GAPPED, format, region, base);
}

/* the sample at the reader's frozen position */
static __attribute__((noinline)) int32_t held_sample(const xp_t *xp, int n, const uint32_t *p, uint32_t control, uint32_t service)
{
	const uint32_t phase = (p[XP_PAGE_PHASE] >> 4) & 0x3fff;
	const reader_bounds_t bounds = reader_bounds(xp, n, control);
	const int region = (int)control;
	const uint8_t *base = region_base(xp, region);
	address_step_t s = { p[XP_PAGE_ADDRESS] & 0xfffff, bit(control, 11) ^ bit(control, 13) };
	int32_t sum = 4 * wrap18((int32_t)p[XP_PAGE_PREDICTOR]);
	for (int i = 0; i < 3; i++)
	{
		sum += tap(interp_weights[i][phase >> 7], cell_at(xp, region, base, xp->voices[n].format, s.address));
		s = advance(&bounds, s);
	}
	return wrap20(sum) >> (3 - ((service >> 3) & 3));
}

/* the phases before RUNNING; false for a voice that is in none of them */
static __attribute__((noinline)) bool start_up(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	xp_voice_t *v = &xp->voices[n];
	switch (v->phase)
	{
	case XP_PRELOAD:
		launch(xp, n);
		v->phase = XP_INITIALIZE;
		return true;
	case XP_INITIALIZE:
		p[XP_PAGE_INCREMENT] = (uint32_t)exp_decode(xp, p[XP_PAGE_PITCH_SEED] & 0x3ffff) & 0x3ffff;
		p[XP_PAGE_CUTOFF] = (uint32_t)cutoff_decode(xp, p[XP_PAGE_TVF_SEED] & 0x3ffff);
		launch_ramp(xp, n, RAMP_PITCH);
		p[XP_PAGE_SERVICE] = (p[XP_PAGE_SERVICE] & 0x1f) | 0x10000;
		v->phase = XP_STARTING;
		return true;
	case XP_STARTING:
		launch_ramp(xp, n, RAMP_TVF);
		p[XP_PAGE_SERVICE] = (p[XP_PAGE_SERVICE] & 0x1f) | 0x30000;
		v->phase = XP_RUNNING;
		return true;
	default:
		return false;
	}
}

static void run_voice(xp_t *xp, int n, bool paired)
{
	xp_voice_t *v = &xp->voices[n];
	uint32_t *p = v->page;

	if (__builtin_expect(!running(xp, n), 0))
	{
		p[XP_PAGE_FILTER_BAND] = 0;
		p[XP_PAGE_FILTER_LOW] = 0;
		p[XP_PAGE_OUTPUT] = 0;
		return;
	}

	const uint8_t phase = v->phase;
	if (phase == XP_STARTING || phase == XP_RUNNING)
	{
		int32_t smooth = p[XP_PAGE_SMOOTH] & 0xffff;
		smooth = (7 * smooth + (int32_t)((p[XP_PAGE_AMPLITUDE] & 0xfffff) >> 4) + 3) >> 3;
		smooth = max32(min32(smooth, 0xffff), 0);
		p[XP_PAGE_SMOOTH] = (uint32_t)smooth;
	}

	if (__builtin_expect(bit(p[XP_PAGE_CONTROL], 19) != bit(p[XP_PAGE_CONTROL], 18), 0))
		update_mute(xp, n);

	if (__builtin_expect(phase != XP_RUNNING, 0) && start_up(xp, n))
		return;

	const uint32_t service = p[XP_PAGE_SERVICE];
	const int counter = (int)(service + 1) & 7;
	p[XP_PAGE_SERVICE] = (service & ~7u) | (uint32_t)counter;

	const uint32_t control = p[XP_PAGE_CONTROL];
	const bool sounding = sounds(control);
	int32_t sample = 0;
	if (__builtin_expect(reads(v, control), 1))
	{
		const int region = (int)control;
		const uint8_t *base = region_base(xp, region);
		const int format = v->format;
		if (!base)
			sample = play_any(xp, n, p, control, service, format, region, base);
		else if (bit(format, 1))
			sample = play_nibble(xp, n, p, control, service, format, region, base);
		else if (bit(format, 0))
			sample = play_pcm8(xp, n, p, control, service, format, region, base);
		else
			sample = play_gapped(xp, n, p, control, service, format, region, base);
		v->advanced = 1;
	}
	else if (sounding && v->advanced)
		sample = held_sample(xp, n, p, control, service);

	if (counter == 6)
		p[XP_PAGE_INCREMENT] = (uint32_t)exp_decode(xp, p[XP_PAGE_PITCH_SEED] & 0x3ffff) & 0x3ffff;

	if (counter & 1)
	{
		update_amplitude(p);
		ramp_tva1(xp, n, p);
	}
	else
	{
		switch (counter)
		{
		case 0:
			ramp_tva2(xp, n, p);
			break;
		case 2:
			ramp_reso(xp, n, p);
			break;
		case 4:
			p[XP_PAGE_CUTOFF] = (uint32_t)cutoff_decode(xp, p[XP_PAGE_TVF_SEED] & 0x3ffff);
			ramp_tvf(xp, n, p);
			break;
		default:
			ramp_pitch(xp, n, p);
			break;
		}
	}

	if (!sounding)
		return;

	if (paired)
	{
		v->sample = sample;
		return;
	}

	p[XP_PAGE_OUTPUT] = (uint32_t)amplify(p, filter(p, (p[XP_PAGE_FILTER] >> 10) & 3, sample)) & 0xffffff;
}

static int32_t boost(int booster, int32_t x) { return clamp16((int64_t)x << booster); }
static int32_t ring(int32_t modulator, int32_t carrier) { return clamp24(((int64_t)clamp16(modulator) * carrier) / 32768); }

static void run_pair(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	const int m = n + 1;
	uint32_t *q = xp->voices[m].page;
	const bool sounding1 = running(xp, n) && sounding(xp, n);
	const bool sounding2 = running(xp, m) && sounding(xp, m);
	if (!sounding1 && !sounding2)
		return;

	set_page(xp, m, XP_PAGE_OUTPUT, 0);

	const uint32_t control = p[XP_PAGE_FILTER];
	const int booster = (control >> 6) & 3;
	const int mode1 = (control >> 10) & 3;
	const int mode2 = (control >> 8) & 3;
	const int32_t w1 = sounding1 ? xp->voices[n].sample : 0;
	const int32_t w2 = sounding2 ? xp->voices[m].sample : 0;

	int32_t out, modulator, carrier;
	switch ((control >> 12) & 15)
	{
	case 1: out = filter(q, mode2, filter(p, mode1, clamp24((int64_t)amplify(p, w1) + w2))); break;
	case 2: out = filter(q, mode2, boost(booster, filter(p, mode1, clamp24((int64_t)amplify(p, w1) + w2)))); break;
	case 3: out = filter(q, mode2, filter(p, mode1, boost(booster, clamp24((int64_t)amplify(p, w1) + w2)))); break;
	case 4: out = filter(q, mode2, filter(p, mode1, ring(amplify(p, w1), w2))); break;
	case 5: out = filter(q, mode2, filter(p, mode1, clamp24((int64_t)ring(amplify(p, w1), w2) + w2))); break;
	case 6: out = filter(q, mode2, ring(amplify(p, filter(p, mode1, w1)), w2)); break;
	case 7: out = filter(q, mode2, clamp24((int64_t)ring(amplify(p, filter(p, mode1, w1)), w2) + w2)); break;
	case 8:
		modulator = amplify(p, filter(p, mode1, w1));
		out = ring(modulator, filter(q, mode2, w2));
		break;
	default:
		modulator = amplify(p, filter(p, mode1, w1));
		carrier = filter(q, mode2, w2);
		out = clamp24((int64_t)ring(modulator, carrier) + carrier);
		break;
	}

	p[XP_PAGE_OUTPUT] = (uint32_t)amplify(q, out) & 0xffffff;
}

/* --- a voice whose frame is the identity but for its service counter is stepped by that counter alone */

static bool ramp_settled(const xp_t *xp, int n, int k)
{
	const uint32_t *p = xp->voices[n].page;
	const ramp_pages_t *rp = &RAMPS[k];
	const uint32_t control = p[rp->control];
	if (k == RAMP_TVA1 && xp->voices[n].fade_entry)
		return false;
	if (s_curve_law(k, control))
		return bit(control, 17) || (!bit(control, 16) && p[rp->current] == 0 && p[rp->step] == 0xfffff);
	if (linear_law(k, control) && !bit(p[rp->target], 0))
		return false;
	if (bit(control, 17))
		return true;
	if (bit(control, 16))
		return false;
	const uint32_t cpage = p[rp->current];
	if (cpage & ~(k == RAMP_RESO ? 0xfffffu : 0x3ffffu))
		return false;
	return (int32_t)cpage == ramp_target(p, k);
}

static bool voice_settled(const xp_t *xp, int n)
{
	const uint32_t *p = xp->voices[n].page;
	if (xp->voices[n].phase != XP_RUNNING)
		return false;
	const uint32_t control = p[XP_PAGE_CONTROL];
	if (reads(&xp->voices[n], control) && (p[XP_PAGE_INCREMENT] & 0x3ffff))
		return false;
	if (bit(control, 19) != bit(control, 18))
		return false;
	for (int k = 0; k < 5; k++)
		if (!ramp_settled(xp, n, k))
			return false;
	return true;
}

#define XP_STILL_FRAMES 8

static const uint8_t moving_pages[4] = { XP_PAGE_SMOOTH, XP_PAGE_FILTER_BAND, XP_PAGE_FILTER_LOW, XP_PAGE_OUTPUT };

static void run_voice_watched(xp_t *xp, int n)
{
	uint32_t *p = xp->voices[n].page;
	if (xp->still[n] == 0)
	{
		uint32_t moving[4];
		for (int i = 0; i < 4; i++)
			moving[i] = p[moving_pages[i]];
		run_voice(xp, n, false);
		for (int i = 0; i < 4; i++)
			if (moving[i] != p[moving_pages[i]])
				return;
		xp->still[n] = 1;
		return;
	}
	if (!voice_settled(xp, n))
	{
		xp->still[n] = 0;
		run_voice(xp, n, false);
		return;
	}
	uint32_t before[XP_PAGES];
	memcpy(before, p, sizeof before);
	run_voice(xp, n, false);
	before[XP_PAGE_SERVICE] = (before[XP_PAGE_SERVICE] ^ p[XP_PAGE_SERVICE]) & ~7u;
	uint32_t diff = before[XP_PAGE_SERVICE];
	for (int i = 0; i < XP_PAGES; i++)
		if (i != XP_PAGE_SERVICE)
			diff |= before[i] ^ p[i];
	xp->still[n] = diff ? 0 : xp->still[n] + 1;
}

/* ---------------------------------------------------------------- the DSP */

static void update_iram_ramps(xp_t *xp)
{
	if (!(xp->frame_counter & 1))
		return;

	const int threshold = bit_reverse4((xp->frame_counter >> 1) & 15);
	for (int word = ramp_base(xp); word < 256; word++)
	{
		const int c = cell(xp, word);
		if (!xp->iram_ramping[c & 0x3f])
			continue;

		const int32_t code = xp->iram[c] & 0x3ff;
		if (code == 0x200)
		{
			xp->iram_ramping[c & 0x3f] = 0;
			continue;
		}

		const int32_t exact = (int16_t)(uint16_t)(code << 6);
		int32_t current = gain_current(xp->iram[c]);
		if (current == exact)
		{
			xp->iram_ramping[c & 0x3f] = 0;
			continue;
		}

		int32_t diff = gain_goal(xp->iram[c]) - current;
		if (current > exact && !diff)
			diff = -2;
		const int64_t product = (int64_t)(diff < 0 ? -diff : diff) * xp->regs[(XP_IRAM3_RATE >> 1) + (word & 3)];
		int32_t step = (int32_t)(product >> 17);
		int fraction = (int)(((product & 0x1ffff) + 0x1000) >> 13);
		if (fraction >= 16)
		{
			step++;
			fraction -= 16;
		}
		if (current < exact)
		{
			if (threshold < fraction)
				step++;
			current = min32(current + step, exact);
		}
		else
		{
			if (threshold >= 16 - fraction)
				step++;
			current = max32(current - step, exact);
		}
		xp->iram[c] = ((current << 10) | code) & 0x3ffffff;
		if (current == exact)
			xp->iram_ramping[c & 0x3f] = 0;
	}
}

static bool special(const xp_slot_t *s, int which)
{
	return s->function == 0 && s->input == which;
}

static uint16_t decode_offset(const xp_t *xp, int i)
{
	const uint16_t *pram = &xp->regs[XP_PRAM_BASE >> 1];
	const uint32_t w = ((uint32_t)pram[i * 2] << 16) | pram[i * 2 + 1];
	const uint32_t next = ((uint32_t)pram[i * 2 + 2] << 16) | pram[i * 2 + 3];
	return (uint16_t)((((w >> 16) & 0x7f) << 9) | ((next >> 16) & 0x1ff));
}

static void decode_cram(xp_slot_t *s, uint16_t c)
{
	const int32_t mantissa = (int32_t)(int16_t)(c << 2) >> 2;
	s->cram = c;
	s->coefficient = mantissa << shift_select[c >> 14];
	s->raw = bit(c, 15) ? (int32_t)((uint32_t)((int32_t)(int16_t)(c << 1) >> 1) << 13) : mantissa;
	s->logic = bit(c, 15) ? (int32_t)((uint32_t)(c & 0x7fff) << 13) : (((int32_t)(int16_t)(c << 1) >> 1) & 0xffffff);
}

void xp_decode_program(xp_t *xp)
{
	const uint16_t *pram = &xp->regs[XP_PRAM_BASE >> 1];
	const uint16_t *cram = &xp->regs[XP_CRAM_BASE >> 1];
	xp->branching = false;
	for (int i = 0; i < XP_DSP_SLOTS; i++)
	{
		const uint32_t w = ((uint32_t)pram[i * 2] << 16) | pram[i * 2 + 1];
		const uint16_t c = cram[i];
		xp_slot_t *s = &xp->slots[i];
		s->st = (w >> 14) & 3;
		s->word = (w >> 6) & 0xff;
		s->input = (w >> 4) & 3;
		s->function = w & 0xf;
		s->ext = (w >> 25) & 7;
		s->eram_op = 0;
		s->eram_second = 0;
		s->eram_offset = 0;
		decode_cram(s, c);
		if (special(s, XP_SPECIAL_BRANCH) && i < slot_count(xp))
			xp->branching = true;
	}
	for (int i = 0; i < XP_DSP_SLOTS - 1; )
	{
		const uint32_t w = ((uint32_t)pram[i * 2] << 16) | pram[i * 2 + 1];
		const int op = (w >> 23) & 3;
		if (op)
		{
			xp->slots[i].eram_op = (uint8_t)op;
			xp->slots[i].eram_offset = decode_offset(xp, i);
			xp->slots[i + 1].eram_second = 1;
			i += 2;
		}
		else
			i++;
	}
}

void xp_schedule(xp_t *xp)
{
	const xp_slot_t *s = xp->slots;
	xp_sched_t *o = xp->sched;
	uint8_t reads[XP_DSP_SLOTS];
	int strobes_a = 0, strobes_bcd = 0, position = 0;

	const int base = ramp_base(xp);
	xp->strobe_count = 0;
	for (int i = 0; i < XP_DSP_SLOTS; i++)
		reads[i] = s[i].eram_op == 1 || (special(&s[i], XP_SPECIAL_INDEXED_READ) && !s[i].eram_second);
	for (int i = 0; i < XP_DSP_SLOTS; i++)
	{
		if ((s[i].ext == 1 || s[i].ext == 2) && i < slot_count(xp))
			xp->strobe_slots[xp->strobe_count++] = (uint16_t)i;
		o[i].lands = i >= 2 && reads[i - 2];
		o[i].now_valid = s[i].st == 1 && s[i].word < base;
		o[i].gain_load = s[i].st == 1 && s[i].word >= base;
		o[i].strobe_a = 0xff;
		o[i].strobe_bcd = 0xff;
		o[i].position = 0xff;
		if (s[i].ext == 1)
		{
			o[i].strobe_a = (uint8_t)(strobes_a++ & (XP_STROBES - 1));
			o[i].position = (uint8_t)position++;
		}
		else if (s[i].ext == 2)
		{
			o[i].strobe_bcd = (uint8_t)strobes_bcd++;
			o[i].position = (uint8_t)position++;
		}
	}
}

static int32_t wire_word(const xp_t *xp, int32_t word)
{
	return word & (bit(xp->regs[XP_SERIAL_FORMAT >> 1], 5) ? ~0x3ff : ~0x3f);
}

/* an `ext=2` strobe clocks the previous frame's word at its position out on its port */
static void emit_port(xp_t *xp, int position, int k)
{
	const int port = k % 3;
	const int32_t cell = xp->iram[cell_of(position, xp->parity ^ 1)];
	const int32_t word = clamp24(cell);
	const int half = (k / 3) & 1;
	const int descriptor = port == XP_PORT_B ? (xp->regs[XP_SERIAL_CONFIG >> 1] >> 8) : (xp->regs[XP_DSP_CONFIG >> 1] & 0xff);
	const int32_t out = (descriptor & 0xc0) ? wire_word(xp, word) : 0;
	xp->port_word[port][half] = out;
	if ((descriptor & 0xc0) && (xp->regs[XP_DSP_MODE >> 1] & 3) == 3 && xp->link.port_out)
		xp->link.port_out(xp->link.user, port * 2 + half, out);
}

static int32_t take_port_a(xp_t *xp, int strobe)
{
	const bool enabled = bit(xp->regs[XP_DSP_MODE >> 1], 1);
	return (enabled && xp->link.port_a_in) ? wrap24(xp->link.port_a_in(xp->link.user, strobe)) : 0;
}

static int32_t take_port_b(xp_t *xp, int group)
{
	const bool enabled = bit(xp->regs[XP_DSP_MODE >> 1], 1);
	return (enabled && xp->link.port_b_in) ? wrap24(xp->link.port_b_in(xp->link.user, group)) : 0;
}

/* --- the straight-line frame: what the compiled pass cannot do at slot time, done at the frame start */

static void frame_ports(xp_t *xp)
{
	const int n = xp->strobe_count;
	for (int k = 0; k < n; k++)
	{
		const xp_sched_t *o = &xp->sched[xp->strobe_slots[k]];
		if (o->strobe_a != 0xff)
		{
			xp->port_a_out[o->strobe_a] = clamp24(xp->iram[cell_of(o->position, xp->parity ^ 1)]);
			xp->dsp.port_a_return[o->strobe_a] = take_port_a(xp, o->strobe_a);
		}
	}
	for (int k = 0; k < n; k++)
	{
		const xp_sched_t *o = &xp->sched[xp->strobe_slots[k]];
		if (o->strobe_bcd != 0xff && o->strobe_bcd % 3 == 0)
			xp->dsp.port_b_pair[(o->strobe_bcd / 3) & 1] = take_port_b(xp, o->strobe_bcd / 3);
	}
	for (int k = 0; k < n; k++)
	{
		const xp_sched_t *o = &xp->sched[xp->strobe_slots[k]];
		if (o->strobe_bcd != 0xff)
			emit_port(xp, o->position, o->strobe_bcd);
	}
}

/* --- a branching program: compiled by pc, its cycle, landings and strobes counted in the state as it runs */

static void clock_strobe_a(xp_t *xp)
{
	xp_dsp_state_t *d = &xp->dsp;
	xp->port_a_out[d->strobe_a & (XP_STROBES - 1)] = clamp24(xp->iram[cell_of(d->position, xp->parity ^ 1)]);
	d->port_a_in = take_port_a(xp, d->strobe_a);
	d->strobe_a++;
	d->position++;
}

static void clock_strobe_bcd(xp_t *xp)
{
	xp_dsp_state_t *d = &xp->dsp;
	emit_port(xp, d->position, d->strobe_bcd);
	if (d->strobe_bcd % 3 == 0)
		d->port_b_in = take_port_b(xp, d->strobe_bcd / 3);
	d->strobe_bcd++;
	d->position++;
}

#if (defined SLJIT_64BIT_ARCHITECTURE && SLJIT_64BIT_ARCHITECTURE)

#define XP_REG_ACC SLJIT_S1
#define XP_REG_PPREV SLJIT_S2
#define XP_REG_ABEF SLJIT_S3
#define XP_REG_ERAM SLJIT_S5

#define CELL(field) SLJIT_MEM1(SLJIT_S0), (sljit_sw)offsetof(xp_t, field)
#define SLOT_CELL(i, field) SLJIT_MEM1(SLJIT_S0), (sljit_sw)(offsetof(xp_t, slots) + (size_t)(i) * sizeof(xp_slot_t) + offsetof(xp_slot_t, field))
#define IRAM_CELL(c) SLJIT_MEM1(SLJIT_S0), (sljit_sw)(offsetof(xp_t, iram) + (size_t)(c) * 4)

static void e_mov(jit_builder_t *b, sljit_s32 dst, sljit_s32 src, sljit_sw srcw)
{
	sljit_emit_op1(b->c, SLJIT_MOV, dst, 0, src, srcw);
}

static void e_load(jit_builder_t *b, sljit_s32 dst, sljit_s32 mem, sljit_sw memw)
{
	sljit_emit_op1(b->c, SLJIT_MOV_S32, dst, 0, mem, memw);
}

static void e_store(jit_builder_t *b, sljit_s32 mem, sljit_sw memw, sljit_s32 src)
{
	sljit_emit_op1(b->c, SLJIT_MOV32, mem, memw, src, 0);
}

/* reg = wrap29(reg) */
static void e_wrap29(jit_builder_t *b, sljit_s32 reg)
{
	sljit_emit_op2(b->c, SLJIT_SHL, reg, 0, reg, 0, SLJIT_IMM, 35);
	sljit_emit_op2(b->c, SLJIT_ASHR, reg, 0, reg, 0, SLJIT_IMM, 35);
}

static void e_wrap24(jit_builder_t *b, sljit_s32 reg)
{
	sljit_emit_op2(b->c, SLJIT_SHL, reg, 0, reg, 0, SLJIT_IMM, 40);
	sljit_emit_op2(b->c, SLJIT_ASHR, reg, 0, reg, 0, SLJIT_IMM, 40);
}

/* reg = clamp(reg, lo, hi) */
static void e_clamp(jit_builder_t *b, sljit_s32 reg, sljit_sw lo, sljit_sw hi)
{
	struct sljit_jump *below = sljit_emit_cmp(b->c, SLJIT_SIG_LESS_EQUAL, reg, 0, SLJIT_IMM, hi);
	e_mov(b, reg, SLJIT_IMM, hi);
	sljit_set_label(below, sljit_emit_label(b->c));
	struct sljit_jump *above = sljit_emit_cmp(b->c, SLJIT_SIG_GREATER_EQUAL, reg, 0, SLJIT_IMM, lo);
	e_mov(b, reg, SLJIT_IMM, lo);
	sljit_set_label(above, sljit_emit_label(b->c));
}

static void e_clamp24(jit_builder_t *b, sljit_s32 reg) { e_clamp(b, reg, -0x800000, 0x7fffff); }
static void e_clamp29(jit_builder_t *b, sljit_s32 reg) { e_clamp(b, reg, -0x10000000, 0x0fffffff); }

/* dst = dst / 2^bits towards zero */
static void e_divide(jit_builder_t *b, sljit_s32 dst, int bits)
{
	struct sljit_jump *positive = sljit_emit_cmp(b->c, SLJIT_SIG_GREATER_EQUAL, dst, 0, SLJIT_IMM, 0);
	sljit_emit_op2(b->c, SLJIT_ADD, dst, 0, dst, 0, SLJIT_IMM, (1 << bits) - 1);
	sljit_set_label(positive, sljit_emit_label(b->c));
	sljit_emit_op2(b->c, SLJIT_ASHR, dst, 0, dst, 0, SLJIT_IMM, bits);
}

static void e_add(jit_builder_t *b, sljit_s32 dst, sljit_s32 a, sljit_s32 bb, sljit_sw bw)
{
	sljit_emit_op2(b->c, SLJIT_ADD, dst, 0, a, 0, bb, bw);
	e_wrap29(b, dst);
}

static void e_sub(jit_builder_t *b, sljit_s32 dst, sljit_s32 a, sljit_sw aw, sljit_s32 bb, sljit_sw bw)
{
	sljit_emit_op2(b->c, SLJIT_SUB, dst, 0, a, aw, bb, bw);
	e_wrap29(b, dst);
}

/* payback_next = whether the exact product in dst is negative and not a multiple of 2^bits; uses R3 */
static void e_discarded(jit_builder_t *b, sljit_s32 dst, int bits)
{
	e_mov(b, SLJIT_R3, SLJIT_IMM, 0);
	struct sljit_jump *positive = sljit_emit_cmp(b->c, SLJIT_SIG_GREATER_EQUAL, dst, 0, SLJIT_IMM, 0);
	sljit_emit_op2u(b->c, SLJIT_AND | SLJIT_SET_Z, dst, 0, SLJIT_IMM, (1 << bits) - 1);
	struct sljit_jump *exact = sljit_emit_jump(b->c, SLJIT_ZERO);
	e_mov(b, SLJIT_R3, SLJIT_IMM, 1);
	struct sljit_label *done = sljit_emit_label(b->c);
	sljit_set_label(positive, done);
	sljit_set_label(exact, done);
	e_store(b, CELL(dsp.payback_next), SLJIT_R3);
}

/* dst = clamp29(a * c / 8192), towards zero */
static void e_mul13(jit_builder_t *b, sljit_s32 dst, sljit_s32 a, sljit_s32 c, sljit_sw cw, bool payback)
{
	sljit_emit_op2(b->c, SLJIT_MUL, dst, 0, a, 0, c, cw);
	if (payback)
		e_discarded(b, dst, 13);
	e_divide(b, dst, 13);
	e_clamp29(b, dst);
}

/* dst = clamp29((a * f) << shift / 32768), towards zero */
static void e_mulq15(jit_builder_t *b, sljit_s32 dst, sljit_s32 a, sljit_s32 f, int shift, bool payback)
{
	sljit_emit_op2(b->c, SLJIT_MUL, dst, 0, a, 0, f, 0);
	if (shift)
		sljit_emit_op2(b->c, SLJIT_SHL, dst, 0, dst, 0, SLJIT_IMM, shift);
	if (payback)
		e_discarded(b, dst, 15);
	e_divide(b, dst, 15);
	e_clamp29(b, dst);
}

/* R3 += the payback flag, or twice it; uses R4 */
static void e_add_payback(jit_builder_t *b, bool twice)
{
	e_load(b, SLJIT_R4, CELL(dsp.payback));
	if (twice)
		sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 1);
	sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
}

/* R3 = ((offset + cursor) & 0xffff) * 4, an ERAM byte offset */
static void e_eram_index(jit_builder_t *b, int i, const xp_slot_t *s, bool live)
{
	sljit_emit_op1(b->c, SLJIT_MOV_U16, SLJIT_R3, 0, CELL(dsp.cursor));
	if (live)
	{
		sljit_emit_op1(b->c, SLJIT_MOV_U16, SLJIT_R4, 0, SLOT_CELL(i, eram_offset));
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
	}
	else
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, s->eram_offset);
	sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 0xffff);
	sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 2);
}

/* R0 = the multiply input named by mode: the previous multiply's input, the accumulator saturated,
   the IRAM read latch, or the ERAM read latch */
static void e_operand(jit_builder_t *b, int mode)
{
	switch (mode)
	{
	case 0:
		e_load(b, SLJIT_R0, CELL(dsp.input));
		return;
	case 1:
		e_mov(b, SLJIT_R0, XP_REG_ACC, 0);
		e_clamp24(b, SLJIT_R0);
		return;
	case 2:
		e_load(b, SLJIT_R0, CELL(dsp.r));
		return;
	default:
		e_load(b, SLJIT_R0, CELL(dsp.latch));
		return;
	}
}

/* dst = min or max of dst and (src, srcw) */
static void e_minmax(jit_builder_t *b, sljit_s32 dst, sljit_s32 src, sljit_sw srcw, bool max)
{
	struct sljit_jump *keep = sljit_emit_cmp(b->c, max ? SLJIT_SIG_GREATER_EQUAL : SLJIT_SIG_LESS_EQUAL, dst, 0, src, srcw);
	e_mov(b, dst, src, srcw);
	sljit_set_label(keep, sljit_emit_label(b->c));
}

/* acc = |acc| */
static void e_abs(jit_builder_t *b)
{
	sljit_emit_op2(b->c, SLJIT_SUB, SLJIT_R3, 0, SLJIT_IMM, 0, XP_REG_ACC, 0);
	struct sljit_jump *positive = sljit_emit_cmp(b->c, SLJIT_SIG_GREATER_EQUAL, XP_REG_ACC, 0, SLJIT_IMM, 0);
	e_mov(b, XP_REG_ACC, SLJIT_R3, 0);
	sljit_set_label(positive, sljit_emit_label(b->c));
}

/* acc = fold24(acc): reflect the halves beyond half scale */
static void e_fold(jit_builder_t *b)
{
	sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R3, 0, XP_REG_ACC, 0, SLJIT_IMM, 0xffffff);
	sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R4, 0, SLJIT_R3, 0, SLJIT_IMM, 22);
	sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, 23);
	sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R0, 0);
	sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 1);
	struct sljit_jump *same = sljit_emit_cmp(b->c, SLJIT_EQUAL, SLJIT_R4, 0, SLJIT_IMM, 0);
	sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 0x7fffff);
	sljit_set_label(same, sljit_emit_label(b->c));
	e_mov(b, XP_REG_ACC, SLJIT_R3, 0);
	e_wrap24(b, XP_REG_ACC);
}

/* R4 = the parallel op's factor as Q15 */
static void e_factor(jit_builder_t *b, int factor_select, bool complement)
{
	if (factor_select == 3)
	{
		e_load(b, SLJIT_R4, CELL(dsp.gain));
		if (complement)
			sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, -1);
		return;
	}
	e_mov(b, SLJIT_R4, XP_REG_ACC, 0);
	e_clamp24(b, SLJIT_R4);
	switch (factor_select)
	{
	case 0:
		sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 0xfff);
		sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 3);
		if (complement)
			sljit_emit_op2(b->c, SLJIT_SUB, SLJIT_R4, 0, SLJIT_IMM, 0x7fff, SLJIT_R4, 0);
		break;
	case 1:
		sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 0x7fffff);
		sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 8);
		if (complement)
			sljit_emit_op2(b->c, SLJIT_SUB, SLJIT_R4, 0, SLJIT_IMM, 0x7fff, SLJIT_R4, 0);
		break;
	default:
		sljit_emit_op2(b->c, SLJIT_ASHR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 8);
		if (complement)
			sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, -1);
		break;
	}
}

/* the ALU functions both encodings share: p is XP_REG_PPREV, r the read latch */
static void e_alu(jit_builder_t *b, int fn, int mode, sljit_s32 raw, sljit_sw raww)
{
	switch (fn)
	{
	case 0x2:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		e_add(b, XP_REG_ACC, XP_REG_ACC, SLJIT_R3, 0);
		break;
	case 0x3:
		e_add(b, XP_REG_ACC, XP_REG_ACC, XP_REG_PPREV, 0);
		break;
	case 0x4:
		e_load(b, XP_REG_ACC, CELL(dsp.r));
		break;
	case 0x5:
		e_mov(b, XP_REG_ACC, XP_REG_PPREV, 0);
		break;
	case 0x6:
		e_sub(b, XP_REG_ACC, SLJIT_IMM, 0, XP_REG_ACC, 0);
		break;
	case 0x7:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		e_sub(b, XP_REG_ACC, SLJIT_R3, 0, XP_REG_ACC, 0);
		break;
	case 0x8:
		e_sub(b, XP_REG_ACC, XP_REG_PPREV, 0, XP_REG_ACC, 0);
		break;
	case 0x9:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		e_add(b, XP_REG_ACC, SLJIT_R3, XP_REG_PPREV, 0);
		break;
	case 0xa:
	case 0xb:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		e_minmax(b, XP_REG_ACC, SLJIT_R3, 0, fn == 0xb);
		break;
	case 0xc:
		if (mode == 2)
		{
			sljit_emit_op2(b->c, SLJIT_ASHR, SLJIT_R3, 0, XP_REG_PPREV, 0, SLJIT_IMM, 13);
			e_add(b, XP_REG_ACC, XP_REG_ACC, SLJIT_R3, 0);
		}
		else if (mode == 3)
			sljit_emit_op2(b->c, SLJIT_ASHR, XP_REG_ACC, 0, XP_REG_PPREV, 0, SLJIT_IMM, 13);
		break;
	case 0xd:
		if (mode)
		{
			sljit_emit_op2(b->c, mode == 1 ? SLJIT_AND : mode == 2 ? SLJIT_OR : SLJIT_XOR, XP_REG_ACC, 0, XP_REG_ACC, 0, raw, raww);
			e_wrap29(b, XP_REG_ACC);
		}
		break;
	case 0xe:
		if (mode < 2)
			e_minmax(b, XP_REG_ACC, raw, raww, mode == 1);
		else
		{
			sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R3, 0, XP_REG_ACC, 0, raw, raww);
			struct sljit_jump *differ = sljit_emit_cmp(b->c, SLJIT_SIG_LESS, SLJIT_R3, 0, SLJIT_IMM, 0);
			e_minmax(b, XP_REG_ACC, raw, raww, mode == 3);
			struct sljit_jump *done = sljit_emit_jump(b->c, SLJIT_JUMP);
			sljit_set_label(differ, sljit_emit_label(b->c));
			e_minmax(b, XP_REG_ACC, raw, raww, mode == 2);
			sljit_set_label(done, sljit_emit_label(b->c));
		}
		break;
	case 0xf:
		switch (mode)
		{
		case 0:
			e_add(b, XP_REG_ACC, XP_REG_ACC, raw, raww);
			break;
		case 1:
			e_load(b, SLJIT_R3, CELL(dsp.r));
			e_add(b, XP_REG_ACC, SLJIT_R3, raw, raww);
			break;
		case 2:
			e_add(b, XP_REG_ACC, XP_REG_PPREV, raw, raww);
			break;
		default:
			e_sub(b, XP_REG_ACC, raw, raww, XP_REG_ACC, 0);
			break;
		}
		break;
	default:
		break;
	}
}

/* col 0x30: the CRAM word is a second instruction; the product is left in R2, the input in R0 */
static void e_parallel(jit_builder_t *b, const xp_slot_t *s, const xp_sched_t *o, bool payback)
{
	const uint16_t c = s->cram;
	const int fn = c & 0xf;
	const int input = (c >> 4) & 3;
	const int factor_select = (c >> 6) & 3;
	const bool complement = bit(c, 8);
	const bool multiply = bit(c, 9);
	const int post = (c >> 11) & 7;
	const int shift = shift_select[c >> 14];

	if (!multiply)
	{
		if (o->now_valid)
			e_mov(b, SLJIT_R0, SLJIT_R1, 0);
		else
			e_mov(b, SLJIT_R0, SLJIT_IMM, 0);
		e_mov(b, SLJIT_R2, SLJIT_R0, 0);
		if (payback)
			sljit_emit_op1(b->c, SLJIT_MOV32, CELL(dsp.payback_next), SLJIT_IMM, 0);
	}
	else
	{
		e_operand(b, input);
		e_factor(b, factor_select, complement);
		e_mulq15(b, SLJIT_R2, SLJIT_R0, SLJIT_R4, shift, payback);
	}
	e_store(b, CELL(dsp.input), SLJIT_R0);

	switch (fn)
	{
	case 0x0:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		e_add(b, XP_REG_ACC, XP_REG_ACC, XP_REG_PPREV, 0);
		e_add(b, XP_REG_ACC, XP_REG_ACC, SLJIT_R3, 0);
		break;
	case 0x1:
		break;
	case 0xc:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, XP_REG_PPREV, 0);
		e_sub(b, XP_REG_ACC, SLJIT_R3, 0, XP_REG_ACC, 0);
		break;
	case 0xd:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		if (payback)
			e_add_payback(b, false);
		sljit_emit_op2(b->c, SLJIT_ADD, XP_REG_ACC, 0, XP_REG_ACC, 0, XP_REG_PPREV, 0);
		e_sub(b, XP_REG_ACC, XP_REG_ACC, 0, SLJIT_R3, 0);
		break;
	case 0xe:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		if (payback)
			e_add_payback(b, true);
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, XP_REG_ACC, 0);
		e_sub(b, XP_REG_ACC, XP_REG_PPREV, 0, SLJIT_R3, 0);
		break;
	case 0xf:
		e_load(b, SLJIT_R3, CELL(dsp.r));
		if (payback)
			e_add_payback(b, true);
		e_sub(b, XP_REG_ACC, XP_REG_PPREV, 0, SLJIT_R3, 0);
		break;
	default:
		e_alu(b, fn, input, SLJIT_IMM, s->raw);
		break;
	}

	switch (post)
	{
	case 1:
		e_abs(b);
		break;
	case 2:
		e_wrap24(b, XP_REG_ACC);
		break;
	case 3:
		sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R3, 0, XP_REG_ACC, 0, SLJIT_IMM, 0xffffff);
		sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R4, 0, SLJIT_R3, 0, SLJIT_IMM, 23);
		sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, 6);
		sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R0, 0);
		sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
		sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R0, 0);
		sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 1);
		sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
		sljit_emit_op2(b->c, SLJIT_OR, XP_REG_ACC, 0, SLJIT_R3, 0, SLJIT_R4, 0);
		e_wrap24(b, XP_REG_ACC);
		break;
	case 4:
		e_fold(b);
		break;
	case 5:
		e_wrap24(b, XP_REG_ACC);
		{
			struct sljit_jump *positive = sljit_emit_cmp(b->c, SLJIT_SIG_GREATER_EQUAL, XP_REG_ACC, 0, SLJIT_IMM, 0);
			sljit_emit_op2(b->c, SLJIT_XOR, XP_REG_ACC, 0, XP_REG_ACC, 0, SLJIT_IMM, -1);
			sljit_set_label(positive, sljit_emit_label(b->c));
		}
		break;
	default:
		break;
	}
	if (bit(c, 10))
		e_wrap24(b, XP_REG_ACC);
}

/* the grid: the multiply input by col[5:4] and the function by col[3:0]; a slot's product is left in R2
   and its input in R0.  Returns 0 when the slot issued no multiply and the latches stand, 1 when both
   commit, 2 when the parallel op has already committed its input. */
static int e_execute(jit_builder_t *b, int i, const xp_slot_t *s, const xp_sched_t *o, bool live, bool payback)
{
	if (special(s, XP_SPECIAL_PARALLEL))
	{
		e_parallel(b, s, o, payback);
		return 2;
	}

	const int mode = s->input;
	const int fn = s->function;
	const bool issued = fn >= 1 && fn <= 0xc;

	if (issued)
	{
		if (fn == 0xc && mode == 0)
			e_load(b, SLJIT_R0, CELL(dsp.port_a_in));
		else if (fn == 0xc && mode == 1)
			e_load(b, SLJIT_R0, CELL(dsp.port_b_in));
		else
			e_operand(b, mode);
		if (live)
		{
			e_load(b, SLJIT_R3, SLOT_CELL(i, coefficient));
			e_mul13(b, SLJIT_R2, SLJIT_R0, SLJIT_R3, 0, payback);
		}
		else
			e_mul13(b, SLJIT_R2, SLJIT_R0, SLJIT_IMM, s->coefficient, payback);
	}
	if (live)
	{
		if (fn == 0xd)
			e_load(b, SLJIT_R4, SLOT_CELL(i, logic));
		else
			e_load(b, SLJIT_R4, SLOT_CELL(i, raw));
		e_alu(b, fn, mode, SLJIT_R4, 0);
	}
	else
		e_alu(b, fn, mode, SLJIT_IMM, (fn == 0xd) ? s->logic : s->raw);
	return issued ? 1 : 0;
}

static void e_slot(jit_builder_t *b, int i, const xp_slot_t *s, const xp_sched_t *o, int parity, bool by_pc, int live, bool payback)
{
	e_mov(b, XP_REG_ABEF, XP_REG_ACC, 0);

	const int pend = by_pc ? 1 : (i & 1);
	if (by_pc)
	{
		e_load(b, SLJIT_R3, CELL(dsp.land_valid));
		sljit_emit_op2u(b->c, SLJIT_AND | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, 1);
		struct sljit_jump *nothing_lands = sljit_emit_jump(b->c, SLJIT_ZERO);
		e_load(b, SLJIT_R4, CELL(dsp.pend[0]));
		e_store(b, CELL(dsp.latch), SLJIT_R4);
		sljit_set_label(nothing_lands, sljit_emit_label(b->c));
		e_load(b, SLJIT_R4, CELL(dsp.pend[1]));
		e_store(b, CELL(dsp.pend[0]), SLJIT_R4);
		sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
		e_store(b, CELL(dsp.land_valid), SLJIT_R3);
	}
	else if (o->lands)
	{
		e_load(b, SLJIT_R3, CELL(dsp.pend[pend]));
		e_store(b, CELL(dsp.latch), SLJIT_R3);
	}
	bool reads = false;
	const bool live_offset = (live & XP_LIVE_OFFSET) != 0;
	if (s->eram_op == 1)
	{
		e_eram_index(b, i, s, live_offset);
		e_load(b, SLJIT_R3, SLJIT_MEM2(XP_REG_ERAM, SLJIT_R3), 0);
		e_store(b, CELL(dsp.pend[pend]), SLJIT_R3);
		reads = true;
	}
	else if (special(s, XP_SPECIAL_INDEXED_READ) && !s->eram_second)
	{
		sljit_emit_op1(b->c, SLJIT_MOV_U16, SLJIT_R3, 0, CELL(dsp.cursor));
		sljit_emit_op2(b->c, SLJIT_ASHR, SLJIT_R4, 0, XP_REG_ACC, 0, SLJIT_IMM, 12);
		sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
		sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 0xffff);
		sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 2);
		e_load(b, SLJIT_R3, SLJIT_MEM2(XP_REG_ERAM, SLJIT_R3), 0);
		e_store(b, CELL(dsp.pend[pend]), SLJIT_R3);
		reads = true;
	}
	if (by_pc && reads)
	{
		e_load(b, SLJIT_R3, CELL(dsp.land_valid));
		sljit_emit_op2(b->c, SLJIT_OR, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 2);
		e_store(b, CELL(dsp.land_valid), SLJIT_R3);
	}
	if (s->st == 1)
		e_load(b, SLJIT_R1, IRAM_CELL(cell_of(s->word, parity)));

	const int issued = e_execute(b, i, s, o, (live & XP_LIVE_CRAM) && s->function != 0, payback);

	if (o->gain_load)
	{
		sljit_emit_op2(b->c, SLJIT_ASHR, SLJIT_R3, 0, SLJIT_R1, 0, SLJIT_IMM, 10);
		sljit_emit_op1(b->c, SLJIT_MOV_S16, SLJIT_R3, 0, SLJIT_R3, 0);
		e_store(b, CELL(dsp.gain), SLJIT_R3);
	}
	if (s->st == 2)
	{
		e_load(b, SLJIT_R3, CELL(dsp.latch));
		e_store(b, IRAM_CELL(cell_of(s->word, parity)), SLJIT_R3);
	}
	else if (s->st == 3)
	{
		e_mov(b, SLJIT_R3, XP_REG_ABEF, 0);
		e_clamp24(b, SLJIT_R3);
		e_store(b, IRAM_CELL(cell_of(s->word, parity)), SLJIT_R3);
	}
	if (s->eram_op == 3)
	{
		e_eram_index(b, i, s, live_offset);
		e_mov(b, SLJIT_R4, XP_REG_ABEF, 0);
		e_clamp24(b, SLJIT_R4);
		e_store(b, SLJIT_MEM2(XP_REG_ERAM, SLJIT_R3), 0, SLJIT_R4);
	}
	else if (s->eram_op == 2)
	{
		e_eram_index(b, i, s, live_offset);
		e_load(b, SLJIT_R4, CELL(dsp.r));
		e_store(b, SLJIT_MEM2(XP_REG_ERAM, SLJIT_R3), 0, SLJIT_R4);
	}
	if (o->now_valid)
		e_store(b, CELL(dsp.r), SLJIT_R1);
	if (!by_pc && o->strobe_a != 0xff)
	{
		e_load(b, SLJIT_R3, CELL(dsp.port_a_return[o->strobe_a]));
		e_store(b, CELL(dsp.port_a_in), SLJIT_R3);
	}
	if (!by_pc && o->strobe_bcd != 0xff && o->strobe_bcd % 3 == 0)
	{
		e_load(b, SLJIT_R3, CELL(dsp.port_b_pair[(o->strobe_bcd / 3) & 1]));
		e_store(b, CELL(dsp.port_b_in), SLJIT_R3);
	}
	if (issued == 1)
		e_store(b, CELL(dsp.input), SLJIT_R0);
	if (issued)
		e_mov(b, XP_REG_PPREV, SLJIT_R2, 0);
	if (issued && payback)
	{
		e_load(b, SLJIT_R3, CELL(dsp.payback_next));
		e_store(b, CELL(dsp.payback), SLJIT_R3);
	}
	if (by_pc && s->ext == 1)
		jit_call1(b, (void (*)(void *))clock_strobe_a, SLJIT_S0);
	else if (by_pc && s->ext == 2)
		jit_call1(b, (void (*)(void *))clock_strobe_bcd, SLJIT_S0);
}

static void e_prologue(jit_builder_t *b)
{
	e_load(b, XP_REG_ACC, CELL(dsp.acc));
	e_load(b, XP_REG_PPREV, CELL(dsp.product));
	e_mov(b, XP_REG_ABEF, XP_REG_ACC, 0);
	sljit_emit_op1(b->c, SLJIT_MOV_P, XP_REG_ERAM, 0, CELL(eram));
}

/* a target outside the store parks the program counter: -1, the frame's remaining cycles fetch nothing */
static int branch_target(int pc, uint16_t cram)
{
	const int target = bit(cram, 9) ? pc + 1 + (int8_t)cram : (cram & 0xff);
	return (target >= 0 && target < XP_DSP_SLOTS) ? target : -1;
}

static sljit_s32 branch_condition(uint16_t cram)
{
	switch ((cram >> 10) & 0xf)
	{
	case 0: return SLJIT_EQUAL;
	case 1: return SLJIT_NOT_EQUAL;
	case 3: case 5: case 13: case 14: return SLJIT_JUMP;
	case 6: case 8: return SLJIT_SIG_GREATER_EQUAL;
	case 7: case 9: return SLJIT_SIG_LESS;
	case 10: return SLJIT_SIG_GREATER;
	case 11: return SLJIT_SIG_LESS_EQUAL;
	default: return -1;
	}
}

typedef struct block_jump
{
	struct sljit_jump *jump;
	int target;
} block_jump_t;

/* only parallel functions d-f read the payback flag, and a program without them need not keep it */
static bool pays_back(const xp_t *xp)
{
	for (int i = 0; i < XP_DSP_SLOTS; i++)
		if (special(&xp->slots[i], XP_SPECIAL_PARALLEL) && (xp->slots[i].cram & 0xf) >= 0xd)
			return true;
	return false;
}

static bool compile_by_pc(xp_t *xp, int parity)
{
	jit_builder_t b;
	jit_code_t *code = &xp->code[parity];
	struct sljit_label *labels[XP_DSP_SLOTS];
	block_jump_t jumps[XP_DSP_SLOTS * 3];
	int jump_count = 0;
	const bool payback = pays_back(xp);
	jit_code_free(xp->jit, code);
	xp->frame[parity] = NULL;
	if (!jit_begin(&b, xp->jit, 5, 6))
		return false;

	e_prologue(&b);
	sljit_emit_op1(b.c, SLJIT_MOV32, CELL(dsp.cycle), SLJIT_IMM, 0);
	sljit_emit_op1(b.c, SLJIT_MOV32, CELL(dsp.land_valid), SLJIT_IMM, 0);
	sljit_emit_op1(b.c, SLJIT_MOV32, CELL(dsp.strobe_a), SLJIT_IMM, 0);
	sljit_emit_op1(b.c, SLJIT_MOV32, CELL(dsp.strobe_bcd), SLJIT_IMM, 0);
	sljit_emit_op1(b.c, SLJIT_MOV32, CELL(dsp.position), SLJIT_IMM, 0);

	for (int pc = 0; pc < XP_DSP_SLOTS; pc++)
	{
		const xp_slot_t *s = &xp->slots[pc];
		labels[pc] = sljit_emit_label(b.c);
		e_slot(&b, pc, s, &xp->sched[pc], parity, true, xp->live[pc], payback);

		e_load(&b, SLJIT_R3, CELL(dsp.cycle));
		sljit_emit_op2(b.c, SLJIT_ADD, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
		e_store(&b, CELL(dsp.cycle), SLJIT_R3);
		jumps[jump_count++] = (block_jump_t){ sljit_emit_cmp(b.c, SLJIT_EQUAL, SLJIT_R3, 0, SLJIT_IMM, slot_count(xp)), -1 };

		if (special(s, XP_SPECIAL_BRANCH))
		{
			const sljit_s32 condition = branch_condition(s->cram);
			if (condition == SLJIT_JUMP)
				jumps[jump_count++] = (block_jump_t){ sljit_emit_jump(b.c, SLJIT_JUMP), branch_target(pc, s->cram) };
			else if (condition >= 0)
				jumps[jump_count++] = (block_jump_t){ sljit_emit_cmp(b.c, condition, XP_REG_ACC, 0, SLJIT_IMM, 0), branch_target(pc, s->cram) };
		}
		if (pc == XP_DSP_SLOTS - 1)
			jumps[jump_count++] = (block_jump_t){ sljit_emit_jump(b.c, SLJIT_JUMP), -1 };
	}
	struct sljit_label *done = sljit_emit_label(b.c);
	e_store(&b, CELL(dsp.acc), XP_REG_ACC);
	e_store(&b, CELL(dsp.product), XP_REG_PPREV);
	for (int j = 0; j < jump_count; j++)
		sljit_set_label(jumps[j].jump, jumps[j].target < 0 ? done : labels[jumps[j].target]);

	if (!jit_end(&b, xp->jit, code))
		return false;
	xp->frame[parity] = (xp_frame_fn)code->entry;
	return true;
}

static bool compile_parity(xp_t *xp, int parity)
{
	jit_builder_t b;
	jit_code_t *code = &xp->code[parity];
	jit_code_free(xp->jit, code);
	xp->frame[parity] = NULL;
	if (!jit_begin(&b, xp->jit, 5, 6))
		return false;

	e_prologue(&b);
	const bool payback = pays_back(xp);
	for (int i = 0; i < slot_count(xp); i++)
		e_slot(&b, i, &xp->slots[i], &xp->sched[i], parity, false, xp->live[i], payback);
	e_store(&b, CELL(dsp.acc), XP_REG_ACC);
	e_store(&b, CELL(dsp.product), XP_REG_PPREV);

	if (!jit_end(&b, xp->jit, code))
		return false;
	xp->frame[parity] = (xp_frame_fn)code->entry;
	return true;
}

static bool compile_program(xp_t *xp)
{
	xp_schedule(xp);
	xp->compiles++;
	if (xp->branching)
		return compile_by_pc(xp, 0) && compile_by_pc(xp, 1);
	return compile_parity(xp, 0) && compile_parity(xp, 1);
}

#else

static bool compile_program(xp_t *xp)
{
	xp_schedule(xp);
	xp->compiles++;
	xp->frame[0] = xp->frame[1] = NULL;
	return false;
}

#endif

static void run_dsp(xp_t *xp)
{
	xp->dsp_enabled = bit(xp->regs[XP_DSP_MODE >> 1], 2);
	if (!xp->dsp_enabled)
	{
		memset(xp->port_word, 0, sizeof(xp->port_word));
		return;
	}
	if (xp->program_dirty)
	{
		xp_decode_program(xp);
		xp->program_dirty = false;
		compile_program(xp);
	}
	update_iram_ramps(xp);

	const xp_frame_fn frame = xp->frame[xp->parity];
	if (!frame)
	{
		memset(xp->port_word, 0, sizeof(xp->port_word));
		return;
	}
	if (!xp->branching)
		frame_ports(xp);
	frame(xp);
	xp->dsp.cursor--;
}

uint32_t xp_frame_rate(const xp_t *xp)
{
	return xp->frame_rate;
}

void xp_run_frame(xp_t *xp)
{
	xp->irq_frame_used = false;
	clear_named_words(xp);
	deposit_all(xp);
	const int count = voice_count(xp);
	for (int n = 0; n < count; n++)
	{
		const bool paired = pairs(xp, n & ~1);
		if (!running(xp, n))
			run_voice(xp, n, false);
		else if (paired)
		{
			xp->still[n] = 0;
			run_voice(xp, n, true);
		}
		else if (xp->still[n] > XP_STILL_FRAMES)
		{
			uint32_t *p = xp->voices[n].page;
			const uint32_t service = p[XP_PAGE_SERVICE];
			p[XP_PAGE_SERVICE] = (service & ~7u) | ((service + 1) & 7);
		}
		else
			run_voice_watched(xp, n);
		if (paired && bit(n, 0))
			run_pair(xp, n - 1);
	}

	run_dsp(xp);
	xp->parity ^= 1;
	xp->frame_counter++;
}

int32_t xp_output(const xp_t *xp, int channel)
{
	return xp->port_word[(channel >> 1) % XP_OUTPUT_PORTS][channel & 1];
}

int32_t xp_port_a_out(const xp_t *xp, int strobe)
{
	return xp->port_a_out[strobe & (XP_STROBES - 1)];
}

void xp_regs_image(const xp_t *xp, uint16_t *out)
{
	memcpy(out, xp->regs, sizeof xp->regs);
	for (int n = 0; n < XP_VOICES; n++)
		for (int i = 0; i < XP_PAGES; i++)
		{
			const uint32_t value = xp->voices[n].page[i];
			out[(i << 7) + (n << 1)] = (uint16_t)(value >> 16);
			out[(i << 7) + (n << 1) + 1] = (uint16_t)value;
		}
}

int32_t xp_iram(const xp_t *xp, int word)
{
	return xp->iram[cell_of(word & 0xff, xp->parity ^ 1)];
}

int32_t xp_bus_word(const xp_t *xp, int n)
{
	return xp->iram[cell_of(0x40 + (n & 63), xp->parity)];
}

void xp_set_bus_word(xp_t *xp, int n, int32_t value)
{
	xp->iram[cell_of(0x40 + (n & 63), xp->parity)] = value;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	xp_t *xp = user;
	xp->named_words = 0;
	xp->send_mask = 0;
	xp->sends_dirty = true;
	xp->program_dirty = true;
	memset(xp->live, 0, sizeof(xp->live));
	return true;
}

static void put_regs(state_writer_t *w, void *user)
{
	uint16_t image[XP_REGS];
	xp_regs_image(user, image);
	for (int i = 0; i < XP_REGS; i++)
		put16(w, image[i]);
}

static void get_regs(state_reader_t *r, void *user)
{
	xp_t *xp = user;
	uint16_t image[XP_REGS];
	for (int i = 0; i < XP_REGS; i++)
		image[i] = get16(r);
	memcpy(&xp->regs[XP_CRAM_BASE >> 1], &image[XP_CRAM_BASE >> 1], sizeof xp->regs - XP_CRAM_BASE);
	for (int n = 0; n < XP_VOICES; n++)
		for (int i = 0; i < XP_PAGES; i++)
			xp->voices[n].page[i] = ((uint32_t)image[(i << 7) + (n << 1)] << 16) | image[(i << 7) + (n << 1) + 1];
	xp->frame_rate = xp->regs[XP_HIGHEST_VOICE >> 1] ? rate_of(xp) : XP_CLOCK / 768;
}

void xp_state(xp_t *xp, state_registry_t *reg)
{
	state_custom(reg, 1, put_regs, get_regs, xp);
	state_field(reg, 2, xp->voices, XP_VOICES, phase);
	state_field(reg, 3, xp->voices, XP_VOICES, format);
	state_field(reg, 4, xp->voices, XP_VOICES, fade_entry);
	state_field(reg, 5, xp->voices, XP_VOICES, preloaded);
	state_field(reg, 6, xp->voices, XP_VOICES, advanced);
	state_field(reg, 7, xp->voices, XP_VOICES, sample);
	state_array(reg, 8, xp->still);
	state_var(reg, 9, xp->run_mask);
	state_var(reg, 10, xp->run_pending);
	state_var(reg, 11, xp->read_latch);
	state_var(reg, 12, xp->write_latch);
	state_var(reg, 13, xp->frame_counter);
	state_var(reg, 14, xp->irq_event);
	state_bool(reg, 15, xp->irq_active);
	state_bool(reg, 16, xp->irq_frame_used);
	state_bool(reg, 17, xp->int_state);

	xp_dsp_state_t *d = &xp->dsp;
	state_var(reg, 18, d->acc);
	state_var(reg, 19, d->product);
	state_var(reg, 20, d->r);
	state_var(reg, 21, d->input);
	state_var(reg, 22, d->now);
	state_var(reg, 23, d->latch);
	state_var(reg, 24, d->gain);
	state_array(reg, 25, d->pend);
	state_var(reg, 26, d->now_valid);
	state_var(reg, 27, d->cursor);
	state_var(reg, 28, d->port_a_in);
	state_var(reg, 29, d->port_b_in);
	state_block(reg, 30, d->port_a_return, xp->state_strobes);
	state_array(reg, 31, d->port_b_pair);
	state_var(reg, 32, d->cycle);
	state_var(reg, 33, d->land_valid);
	state_var(reg, 34, d->strobe_a);
	state_var(reg, 35, d->strobe_bcd);
	state_var(reg, 36, d->position);

	state_array(reg, 37, xp->iram);
	state_array(reg, 38, xp->iram_ramping);
	state_var(reg, 39, xp->parity);
	state_block(reg, 40, &xp->port_word[0][0], XP_OUTPUT_PORTS * 2);
	state_block(reg, 41, xp->port_a_out, xp->state_strobes);
	state_block(reg, 42, xp->eram, XP_ERAM_SIZE);
	state_after_load(reg, state_restored, xp);
}
