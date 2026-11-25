#include "dsp/sp.h"
#include "core/state.h"

#include <string.h>

enum
{
	REG_KEY_LOW = 0x00, REG_STATUS = 0x00,
	REG_KEY_HIGH = 0x01, REG_EVENT = 0x01,
	REG_RECORD = 0x02,
	REG_UNKNOWN_06 = 0x03,
	REG_WAVE_STORE = 0x04, REG_WAVE_DATA = 0x05,
	REG_WAVE_ADDR_HIGH = 0x06, REG_WAVE_ADDR_LOW = 0x07,
	REG_STATE_LOW = 0x08, REG_STATE_HIGH = 0x09,
	REG_PLAYBACK = 0x0a,
	REG_ACK = 0x0b,
	REG_UNKNOWN_18 = 0x0c,
	REG_LEVEL = 0x0d,
	REG_INPUT = 0x0e, REG_INPUT_TAP = 0x0f
};

enum { RECORD_WRITE = 0x0001, RECORD_AUX = 0x0002 };

enum
{
	PLAY_END_LOW = 0, PLAY_END_HIGH, PLAY_PITCH, PLAY_LOOP_START_LOW, PLAY_LOOP_START_HIGH, PLAY_LOOP_END_LOW, PLAY_LOOP_END_HIGH,
	PLAY_UNKNOWN_E
};

enum { LEVEL_UNKNOWN_0 = 0, LEVEL_LOW, LEVEL_HIGH, LEVEL_UNKNOWN_6 };

#define STATE_NO_LOOP_EVENT (1u << 31)
#define STATE_NO_END_EVENT (1u << 30)
#define STATE_BACKWARD (1u << 27)
#define STATE_FLAGS (~0x07ffffffu)
#define MODE_REVERSE (1u << 31)
#define MODE_ALTERNATE (1u << 30)
#define MODE_ONE_SHOT (1u << 29)

/* Hack: silence a one-shot (end word bit 29) once it has crossed its loop, which the chip as measured does
   not do; without it the firmware's park plays the volume's first words until the voice is stopped. */
#ifndef SCEMU_SP_ONE_SHOT_MUTE
#define SCEMU_SP_ONE_SHOT_MUTE 1
#endif
#define END_ADDRESS 0x00ffffffu

enum { EVENT_LOOP = 0x00, EVENT_END = 0x20 };

enum { BLOCK_NONE = 0, BLOCK_STATE, BLOCK_PLAYBACK, BLOCK_LEVEL };

static const int record_voices[2] = { 20, 4 };

static const int16_t interp_weights[3][128] = {
	{
		5350, 5348, 5346, 5343, 5339, 5334, 5328, 5322, 5315, 5307, 5298, 5289, 5279, 5268, 5256, 5243,
		5230, 5216, 5201, 5186, 5169, 5152, 5135, 5116, 5097, 5077, 5057, 5035, 5013, 4991, 4967, 4943,
		4919, 4894, 4868, 4841, 4814, 4786, 4758, 4729, 4700, 4670, 4639, 4608, 4576, 4544, 4512, 4479,
		4445, 4411, 4377, 4342, 4306, 4271, 4235, 4198, 4161, 4124, 4086, 4049, 4010, 3972, 3933, 3894,
		3855, 3815, 3775, 3736, 3695, 3655, 3614, 3574, 3533, 3492, 3451, 3410, 3368, 3327, 3286, 3244,
		3203, 3161, 3120, 3078, 3037, 2995, 2954, 2912, 2871, 2830, 2789, 2748, 2707, 2666, 2625, 2585,
		2544, 2504, 2464, 2424, 2385, 2345, 2306, 2267, 2228, 2190, 2151, 2113, 2076, 2038, 2001, 1964,
		1928, 1891, 1855, 1820, 1785, 1750, 1715, 1681, 1647, 1613, 1580, 1547, 1515, 1483, 1451, 1419,
	},
	{
		1451, 1483, 1515, 1547, 1580, 1613, 1647, 1681, 1715, 1750, 1785, 1820, 1855, 1891, 1928, 1964,
		2001, 2038, 2076, 2113, 2151, 2190, 2228, 2267, 2306, 2345, 2385, 2424, 2464, 2504, 2544, 2585,
		2625, 2666, 2707, 2748, 2789, 2830, 2871, 2912, 2954, 2995, 3037, 3078, 3120, 3161, 3203, 3244,
		3286, 3327, 3368, 3410, 3451, 3492, 3533, 3574, 3614, 3655, 3695, 3736, 3775, 3815, 3855, 3894,
		3933, 3972, 4010, 4049, 4086, 4124, 4161, 4198, 4235, 4271, 4306, 4342, 4377, 4411, 4445, 4479,
		4512, 4544, 4576, 4608, 4639, 4670, 4700, 4729, 4758, 4786, 4814, 4841, 4868, 4894, 4919, 4943,
		4967, 4991, 5013, 5035, 5057, 5077, 5097, 5116, 5135, 5152, 5169, 5186, 5201, 5216, 5230, 5243,
		5256, 5268, 5279, 5289, 5298, 5307, 5315, 5322, 5328, 5334, 5339, 5343, 5346, 5348, 5350, 5351,
	},
	{
		   0,    1,    2,    2,    3,    4,    5,    6,    6,    7,    8,    9,   10,   11,   12,   13,
		  15,   16,   17,   18,   20,   21,   23,   25,   26,   28,   30,   32,   34,   36,   39,   41,
		  44,   46,   49,   52,   55,   58,   61,   65,   68,   72,   76,   80,   84,   88,   93,   98,
		 102,  107,  113,  118,  124,  130,  136,  142,  148,  155,  162,  169,  177,  184,  192,  200,
		 209,  217,  226,  236,  245,  255,  265,  275,  286,  297,  308,  319,  331,  343,  356,  369,
		 382,  395,  409,  423,  437,  452,  467,  483,  499,  515,  531,  548,  566,  583,  601,  620,
		 639,  658,  678,  697,  718,  739,  760,  781,  803,  826,  848,  871,  895,  919,  943,  968,
		 993, 1019, 1045, 1071, 1098, 1125, 1153, 1181, 1209, 1238, 1267, 1297, 1327, 1357, 1388, 1419,
	},
};

/* ---------------------------------------------------------------- the chip */

void sp_init(sp_t *sp, const sp_link_t *link, uint32_t rate, bool record_inputs)
{
	memset(sp, 0, sizeof(*sp));
	if (link)
		sp->link = *link;
	sp->rate = rate;
	sp->record_inputs = record_inputs;
}

void sp_set_rate(sp_t *sp, uint32_t rate)
{
	sp->rate = rate;
}

static void set_int(sp_t *sp, bool state)
{
	if (sp->link.irq)
		sp->link.irq(sp->link.user, state);
}

void sp_reset(sp_t *sp)
{
	memset(sp->voices, 0, sizeof(sp->voices));
	sp->key[0] = sp->key[1] = 0;
	sp->sel_block = BLOCK_NONE;
	sp->event_head = sp->event_count = 0;
	sp->int_state = false;
	sp->int_pending = false;
	set_int(sp, false);
}

void sp_set_wave_block(sp_t *sp, unsigned block, uint16_t *words)
{
	sp->blocks[block % SP_WAVE_BLOCKS] = words;
}

static inline uint16_t wave_word(const sp_t *sp, int64_t adr)
{
	const uint16_t *b = sp->blocks[(adr >> 16) & 0xff];
	return b ? b[adr & 0xffff] : 0xffff;
}

static inline uint16_t *wave_ptr(const sp_t *sp, int64_t adr)
{
	uint16_t *b = sp->blocks[(adr >> 16) & 0xff];
	return b ? &b[adr & 0xffff] : NULL;
}

uint16_t sp_wave_data_r(sp_t *sp)
{
	const uint16_t data = sp->wave_latch;
	sp->wave_addr++;
	sp->wave_latch = wave_word(sp, sp->wave_addr);
	return data;
}

static void wave_store(sp_t *sp, uint16_t data, uint16_t mem_mask)
{
	uint16_t *w = wave_ptr(sp, sp->wave_addr);
	if (w)
		*w = (uint16_t)((*w & ~mem_mask) | (data & mem_mask));
}

void sp_wave_data_w(sp_t *sp, uint16_t data, uint16_t mem_mask)
{
	wave_store(sp, data, mem_mask);
	sp->wave_addr++;
}

static uint32_t state_r(const sp_voice_t *v)
{
	return (v->state & STATE_FLAGS) | ((uint32_t)(v->pos >> (SP_POS_FRACTION - 3)) & ~STATE_FLAGS);
}

static void state_w(sp_voice_t *v, uint32_t data)
{
	v->state = data & STATE_FLAGS;
	v->pos = (int64_t)(data & ~STATE_FLAGS) << (SP_POS_FRACTION - 3);
}

static uint16_t playback_r(const sp_voice_t *v, int word)
{
	switch (word)
	{
	case PLAY_END_LOW:         return (uint16_t)v->end;
	case PLAY_END_HIGH:        return (uint16_t)(v->end >> 16);
	case PLAY_PITCH:           return v->pitch;
	case PLAY_LOOP_START_LOW:  return (uint16_t)v->loop_start;
	case PLAY_LOOP_START_HIGH: return (uint16_t)(v->loop_start >> 16);
	case PLAY_LOOP_END_LOW:    return (uint16_t)v->loop_end;
	case PLAY_LOOP_END_HIGH:   return (uint16_t)(v->loop_end >> 16);
	case PLAY_UNKNOWN_E:       return 0; /* C40E: writes change nothing audible */
	default:                   return 0;
	}
}

static void playback_w(sp_voice_t *v, int word, uint16_t data)
{
	switch (word)
	{
	case PLAY_END_LOW:         v->end = (v->end & 0xffff0000u) | data; break;
	case PLAY_END_HIGH:        v->end = (v->end & 0x0000ffffu) | ((uint32_t)data << 16); break;
	case PLAY_PITCH:           v->pitch = data; break;
	case PLAY_LOOP_START_LOW:  v->loop_start = (v->loop_start & 0xffff0000u) | data; break;
	case PLAY_LOOP_START_HIGH: v->loop_start = (v->loop_start & 0x0000ffffu) | ((uint32_t)data << 16); break;
	case PLAY_LOOP_END_LOW:    v->loop_end = (v->loop_end & 0xffff0000u) | data; break;
	case PLAY_LOOP_END_HIGH:   v->loop_end = (v->loop_end & 0x0000ffffu) | ((uint32_t)data << 16); break;
	case PLAY_UNKNOWN_E:       break; /* C40E: writes change nothing audible */
	default:                   break;
	}
}

static uint16_t level_r(const sp_voice_t *v, int word)
{
	switch (word)
	{
	case LEVEL_UNKNOWN_0: return 0; /* C600: writes change nothing audible */
	case LEVEL_LOW:       return (uint16_t)v->level; /* C602, the current level, reads back */
	case LEVEL_HIGH:      return (uint16_t)(v->level >> 16); /* C604, the target level */
	case LEVEL_UNKNOWN_6: return 0; /* C606: writes change nothing audible */
	default:              return 0;
	}
}

static void level_w(sp_voice_t *v, int word, uint16_t data)
{
	switch (word)
	{
	case LEVEL_UNKNOWN_0: break; /* C600: writes change nothing audible */
	case LEVEL_LOW:       v->level = (v->level & 0xffff0000u) | data; break; /* C602, the current level */
	case LEVEL_HIGH:      v->level = (v->level & 0x0000ffffu) | ((uint32_t)data << 16); break; /* C604, the target level */
	case LEVEL_UNKNOWN_6: break; /* C606: writes change nothing audible */
	default:              break;
	}
}

static void key_w(sp_t *sp, int base, uint16_t data)
{
	const uint16_t rise = data & ~sp->key[base >> 4];
	sp->key[base >> 4] = data;
	for (int i = 0; i != 16; i++)
	{
		sp_voice_t *v = &sp->voices[base + i];
		v->on = (data >> i) & 1;
		if ((rise >> i) & 1)
			v->looped = v->ended = false;
	}
}

static void event(sp_t *sp, int voice, uint8_t kind)
{
	if (sp->event_count == SP_EVENTS)
		return;
	sp->events[(sp->event_head + sp->event_count++) % SP_EVENTS] = (uint8_t)(kind | voice);
	sp->int_pending = true;
}

void sp_update_int(sp_t *sp)
{
	if (!sp->int_pending)
		return;
	sp->int_pending = false;
	const bool state = sp->event_count != 0;
	if (state != sp->int_state)
	{
		sp->int_state = state;
		set_int(sp, state);
	}
}

static void select_w(sp_t *sp, unsigned offset)
{
	sp->sel_block = (uint8_t)(BLOCK_STATE + (offset >> 8) - 1);
	sp->sel_voice = (offset >> 3) & 0x1f;
	sp->sel_word = offset & 7;
}

static uint16_t read_common(const sp_t *sp, unsigned offset)
{
	switch (offset)
	{
	case REG_EVENT: /* the oldest event: the voice in bits 0-4, bit 5 set for the end event */
		return sp->event_count ? sp->events[sp->event_head] : 0;
	case REG_RECORD: /* write only */
		return sp->regs[REG_RECORD];
	case REG_WAVE_STORE: /* reads FFFF */
		return 0xffff;
	case REG_WAVE_ADDR_HIGH: /* not readable */
		return 0;
	case REG_WAVE_ADDR_LOW: /* not readable */
		return 0;
	case REG_STATE_LOW:
		return (uint16_t)sp->state_port;
	case REG_STATE_HIGH:
		return (uint16_t)(sp->state_port >> 16);
	case REG_PLAYBACK:
		return sp->sel_block == BLOCK_PLAYBACK ? playback_r(&sp->voices[sp->sel_voice], sp->sel_word) : 0;
	case REG_ACK:
		return 0;
	case REG_LEVEL:
		return sp->sel_block == BLOCK_LEVEL ? level_r(&sp->voices[sp->sel_voice], sp->sel_word) : 0;
	case REG_INPUT: /* the recorders' input words in turn, the top 13 bits */
		return (uint16_t)(sp->record_in[sp->level_channel ^ 1] >> 11);
	case REG_INPUT_TAP: /* write only */
		return sp->regs[REG_INPUT_TAP];
	default:
		return sp->regs[offset & 0xf];
	}
}

uint16_t sp_peek(const sp_t *sp, unsigned offset)
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
		return 0;
	switch (offset)
	{
	case REG_STATUS: /* what the next read answers: bit 7 set while C01C reads voice 20's word, bit 6 voice 4's */
		return (sp->level_channel ^ 1) ? 0x0082 : 0x0042;
	case REG_WAVE_DATA:
		return sp->wave_latch;
	default:
		return read_common(sp, offset);
	}
}

uint16_t sp_read(sp_t *sp, unsigned offset)
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
	{
		select_w(sp, offset);
		if (sp->sel_block == BLOCK_STATE)
			sp->state_port = state_r(&sp->voices[sp->sel_voice]);
		return 0;
	}

	switch (offset)
	{
	case REG_STATUS: /* bit 7 set while C01C reads voice 20's word, bit 6 voice 4's; bit 1 a completed wave store */
		sp->level_channel ^= 1;
		return sp->level_channel ? 0x0082 : 0x0042;
	case REG_WAVE_DATA: /* the fetched word, then the next word fetched */
		return sp_wave_data_r(sp);
	case REG_ACK: /* drops the oldest event */
		if (sp->event_count)
		{
			sp->event_head = (sp->event_head + 1) % SP_EVENTS;
			sp->event_count--;
			sp->int_state = false;
			set_int(sp, false);
			sp->int_pending = true;
		}
		return 0;
	default:
		return read_common(sp, offset);
	}
}

void sp_write(sp_t *sp, unsigned offset, uint16_t data, uint16_t mem_mask)
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
	{
		select_w(sp, offset);
		return;
	}

	switch (offset)
	{
	case REG_KEY_LOW: /* voices 0-15 keyed, a voice starting on a rising bit */
		key_w(sp, 0, data);
		break;
	case REG_KEY_HIGH: /* voices 16-31 keyed */
		key_w(sp, 16, data);
		break;
	case REG_RECORD: /* bit 0 lets voices 20 and 4 record, bit 1 takes serial input 2 */
		sp->regs[REG_RECORD] = data;
		break;
	case REG_UNKNOWN_06: /* 0060 during set-up, 0064 after; playback needs 0064 */
		sp->regs[REG_UNKNOWN_06] = data;
		break;
	case REG_WAVE_STORE: /* stores at the address, which does not move */
		wave_store(sp, data, mem_mask);
		break;
	case REG_WAVE_DATA: /* advances, then stores; a byte access advances per byte and leaves the other lane undriven */
		sp->wave_addr++;
		wave_store(sp, data, mem_mask);
		break;
	case REG_WAVE_ADDR_HIGH: /* the wave port's address, bits 16-23; not readable */
		sp->wave_addr = (sp->wave_addr & 0x0000ffffu) | ((uint32_t)data << 16);
		sp->wave_latch = wave_word(sp, sp->wave_addr);
		break;
	case REG_WAVE_ADDR_LOW: /* the wave port's address, bits 0-15; not readable */
		sp->wave_addr = (sp->wave_addr & 0xffff0000u) | data;
		sp->wave_latch = wave_word(sp, sp->wave_addr);
		break;
	case REG_STATE_LOW:
		sp->state_port = (sp->state_port & 0xffff0000u) | data;
		break;
	case REG_STATE_HIGH:
		sp->state_port = (sp->state_port & 0x0000ffffu) | ((uint32_t)data << 16);
		if (sp->sel_block == BLOCK_STATE)
			state_w(&sp->voices[sp->sel_voice], sp->state_port);
		break;
	case REG_PLAYBACK:
		if (sp->sel_block == BLOCK_PLAYBACK)
			playback_w(&sp->voices[sp->sel_voice], sp->sel_word, data);
		break;
	case REG_ACK: /* written zero at set-up */
		sp->regs[REG_ACK] = data;
		break;
	case REG_UNKNOWN_18: /* no firmware uses it; writes change nothing audible */
		sp->regs[REG_UNKNOWN_18] = data;
		break;
	case REG_LEVEL:
		if (sp->sel_block == BLOCK_LEVEL)
			level_w(&sp->voices[sp->sel_voice], sp->sel_word, data);
		break;
	case REG_INPUT: /* the input filter's outer taps, signed bytes: the second and fourth high, the first and fifth low */
		sp->regs[REG_INPUT] = data;
		break;
	case REG_INPUT_TAP: /* the input filter's centre tap, a signed low byte */
		sp->regs[REG_INPUT_TAP] = data;
		break;
	default:
		sp->regs[offset & 0xf] = data;
		break;
	}
}

/* ---------------------------------------------------------------- the voices */

static void looped(sp_t *sp, int n, sp_voice_t *v)
{
	if (!v->looped && !(v->state & STATE_NO_LOOP_EVENT))
	{
		v->looped = true;
		event(sp, n, EVENT_LOOP);
	}
}

static void advance(sp_t *sp, int n, sp_voice_t *v)
{
	const uint32_t end = v->end;
	const int64_t loop_start = (int64_t)v->loop_start << (SP_POS_FRACTION - 8);
	const int64_t loop_end = (int64_t)v->loop_end << (SP_POS_FRACTION - 8);
	const int64_t pitch = v->pitch;

	if (end & MODE_REVERSE)
	{
		v->pos -= pitch;
		if (v->pos <= loop_end)
		{
			looped(sp, n, v);
			v->pos += loop_start - loop_end;
		}
	}
	else if (v->state & STATE_BACKWARD)
	{
		v->pos -= pitch;
		if (v->pos <= loop_start)
		{
			v->state &= ~STATE_BACKWARD;
			v->pos = 2 * loop_start - v->pos;
		}
	}
	else
	{
		v->pos += pitch;
		if (v->pos > loop_end)
		{
			looped(sp, n, v);
			if (end & MODE_ALTERNATE)
			{
				v->state |= STATE_BACKWARD;
				v->pos = 2 * loop_end - v->pos;
			}
			else
				v->pos -= loop_end - loop_start;
		}
		if (!(v->state & STATE_NO_END_EVENT) && !v->ended && v->pos >= (int64_t)(end & END_ADDRESS) << SP_POS_FRACTION)
		{
			v->ended = true;
			event(sp, n, EVENT_END);
		}
	}
}

static int32_t step(sp_t *sp, int n, sp_voice_t *v)
{
	const int64_t adr = v->pos >> SP_POS_FRACTION;
	const int phase = (int)((v->pos >> (SP_POS_FRACTION - 7)) & 0x7f);
	const int32_t first = (int16_t)wave_word(sp, adr);
	int32_t sum = 0;
	for (int i = 0; i != 3; i++)
		sum += (interp_weights[i][phase] * ((int16_t)wave_word(sp, adr + i + 1) - first)) >> 12;
	const int32_t sample = first + (sum >> 1);

	const uint32_t target = (v->level >> 16) & 0x1fff;
	const uint32_t level = ((3 * (target << 2) + (v->level & 0x7fff)) >> 2) >> 2;
	v->level = (v->level & 0xffff0000u) | (target << 2);
	const bool muted = SCEMU_SP_ONE_SHOT_MUTE && (v->end & MODE_ONE_SHOT) && v->looped;
	advance(sp, n, v);
	return muted ? 0 : (int32_t)((4 * (int64_t)sample * level) >> 14);
}

static bool recording(const sp_t *sp, int n)
{
	return (sp->regs[REG_RECORD] & RECORD_WRITE) && (n == record_voices[0] || n == record_voices[1]) && !(sp->voices[n].level >> 16);
}

static int16_t filtered(sp_t *sp, int c)
{
	int16_t *h = sp->record_history[c];
	memmove(h, h + 1, 4 * sizeof *h);
	h[4] = (int16_t)(sp->record_in[c] >> 8);
	const int32_t a = (int8_t)(sp->regs[REG_INPUT] >> 8), b = (int8_t)sp->regs[REG_INPUT], m = (int8_t)sp->regs[REG_INPUT_TAP];
	return (int16_t)(((b * h[0]) >> 6) + ((a * h[1]) >> 6) + ((m * h[2]) >> 6) + ((a * h[3]) >> 6) + ((b * h[4]) >> 6));
}

static void record(sp_t *sp)
{
	for (int c = 0; c != 2; c++)
	{
		const int16_t word = filtered(sp, c);
		const int n = record_voices[c];
		sp_voice_t *v = &sp->voices[n];
		if (!v->on || !recording(sp, n))
			continue;
		uint16_t *w = wave_ptr(sp, v->pos >> SP_POS_FRACTION);
		if (w)
			*w = (uint16_t)word;
		advance(sp, n, v);
	}
}

static int32_t sext24(uint32_t data)
{
	return (int32_t)(data << 8) >> 8;
}

void sp_record_w(sp_t *sp, unsigned channel, uint32_t data)
{
	if (channel > 1 || (sp->record_inputs && !(sp->regs[REG_RECORD] & RECORD_AUX)))
		return;
	sp->record_in[channel] = sext24(data);
	sp->record_got |= (uint8_t)(1 << channel);
	if (sp->record_got == 3)
	{
		sp->record_got = 0;
		record(sp);
	}
}

void sp_run(sp_t *sp, const int32_t *in)
{
	if (sp->record_inputs && !(sp->regs[REG_RECORD] & RECORD_AUX))
	{
		for (int c = 0; c != 2; c++)
		{
			const int32_t s = in ? in[c] : 0;
			sp->record_in[c] = s < -0x800000 ? -0x800000 : s > 0x7fffff ? 0x7fffff : s;
		}
		record(sp);
	}
	for (int n = 0; n != SP_VOICES; n++)
	{
		sp_voice_t *v = &sp->voices[n];
		sp->out[n] = v->on && !recording(sp, n) ? step(sp, n, v) : 0;
	}
	sp_update_int(sp);
}

/* ---------------------------------------------------------------- the state */

void sp_state(sp_t *sp, state_registry_t *reg)
{
	state_field(reg, 1, sp->voices, SP_VOICES, end);
	state_field(reg, 2, sp->voices, SP_VOICES, pitch);
	state_field(reg, 3, sp->voices, SP_VOICES, loop_start);
	state_field(reg, 4, sp->voices, SP_VOICES, loop_end);
	state_field(reg, 5, sp->voices, SP_VOICES, level);
	state_field(reg, 6, sp->voices, SP_VOICES, pos);
	state_field(reg, 7, sp->voices, SP_VOICES, state);
	state_bool_field(reg, 8, sp->voices, SP_VOICES, on);
	state_bool_field(reg, 9, sp->voices, SP_VOICES, looped);
	state_bool_field(reg, 10, sp->voices, SP_VOICES, ended);
	state_array(reg, 11, sp->key);
	state_array(reg, 12, sp->regs);
	state_var(reg, 13, sp->sel_block);
	state_var(reg, 14, sp->sel_voice);
	state_var(reg, 15, sp->sel_word);
	state_var(reg, 16, sp->state_port);
	state_array(reg, 17, sp->events);
	state_var(reg, 18, sp->event_head);
	state_var(reg, 19, sp->event_count);
	state_bool(reg, 20, sp->int_state);
	state_bool(reg, 21, sp->int_pending);
	state_var(reg, 22, sp->wave_addr);
	state_var(reg, 23, sp->wave_latch);
	state_array(reg, 24, sp->record_in);
	state_var(reg, 25, sp->level_channel);
	state_var(reg, 26, sp->rate);
	state_var(reg, 27, sp->record_got);
	state_block(reg, 28, &sp->record_history[0][0], 2 * 5);
}
