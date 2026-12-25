#include <type_traits>
#include "dsp/sp.h"
#include "dsp/pcm_interp.h"
#include "core/state.h"

#include <cstring>

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Sp> && std::is_trivially_copyable_v<Sp>, "the chip is plain data");
using namespace scemu::core;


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

constexpr uint32_t STATE_NO_LOOP_EVENT = 1u << 31;
constexpr uint32_t STATE_NO_END_EVENT = 1u << 30;
constexpr uint32_t STATE_BACKWARD = 1u << 27;
constexpr uint32_t STATE_FLAGS = ~0x07ffffffu;
constexpr uint32_t MODE_REVERSE = 1u << 31;
constexpr uint32_t MODE_ALTERNATE = 1u << 30;
constexpr uint32_t MODE_ONE_SHOT = 1u << 29;

/* Hack: silence a one-shot (end word bit 29) once it has crossed its loop, which the chip as measured does
   not do; without it the firmware's park plays the volume's first words until the voice is stopped. */
#ifndef SCEMU_SP_ONE_SHOT_MUTE
#define SCEMU_SP_ONE_SHOT_MUTE 1
#endif
constexpr uint32_t END_ADDRESS = 0x00ffffffu;

enum { EVENT_LOOP = 0x00, EVENT_END = 0x20 };

enum { BLOCK_NONE = 0, BLOCK_STATE, BLOCK_PLAYBACK, BLOCK_LEVEL };

static const int record_voices[2] = { 20, 4 };

/* ---------------------------------------------------------------- the chip */

void Sp::init(const Sp::Link *wiring, uint32_t hz, bool records)
{
	*this = Sp{};
	if (wiring)
		link = *wiring;
	rate = hz;
	record_inputs = records;
	pcm_interp_sp_weights(interp_weights);
}

void Sp::set_rate(uint32_t hz)
{
	rate = hz;
}

static void set_int(Sp *sp, bool state)
{
	if (sp->link.irq)
		sp->link.irq(sp->link.user, state);
}

void Sp::reset()
{
	voices = {};
	key[0] = key[1] = 0;
	sel_block = BLOCK_NONE;
	event_head = event_count = 0;
	int_state = false;
	int_pending = false;
	set_int(this, false);
}

void Sp::set_wave_block(unsigned block, uint16_t *words)
{
	blocks[block % SP_WAVE_BLOCKS] = words;
}

static inline uint16_t wave_word(const Sp *sp, int64_t adr)
{
	const uint16_t *b = sp->blocks[(adr >> 16) & 0xff];
	return b ? b[adr & 0xffff] : 0xffff;
}

static inline uint16_t *wave_ptr(const Sp *sp, int64_t adr)
{
	uint16_t *b = sp->blocks[(adr >> 16) & 0xff];
	return b ? &b[adr & 0xffff] : nullptr;
}

uint16_t Sp::wave_data_r()
{
	const uint16_t data = wave_latch;
	wave_addr++;
	wave_latch = wave_word(this, wave_addr);
	return data;
}

static void wave_store(Sp *sp, uint16_t data, uint16_t mem_mask)
{
	uint16_t *w = wave_ptr(sp, sp->wave_addr);
	if (w)
		*w = (*w & ~mem_mask) | (data & mem_mask);
}

void Sp::wave_data_w(uint16_t data, uint16_t mem_mask)
{
	wave_store(this, data, mem_mask);
	wave_addr++;
}

static uint32_t state_r(const Sp::Voice *v)
{
	return (v->state & STATE_FLAGS) | ((uint32_t)(v->pos >> (SP_POS_FRACTION - 3)) & ~STATE_FLAGS);
}

static void state_w(Sp::Voice *v, uint32_t data)
{
	v->state = data & STATE_FLAGS;
	v->pos = (int64_t)(data & ~STATE_FLAGS) << (SP_POS_FRACTION - 3);
}

static uint16_t playback_r(const Sp::Voice *v, int word)
{
	switch (word)
	{
	case PLAY_END_LOW:         return v->end;
	case PLAY_END_HIGH:        return v->end >> 16;
	case PLAY_PITCH:           return v->pitch;
	case PLAY_LOOP_START_LOW:  return v->loop_start;
	case PLAY_LOOP_START_HIGH: return v->loop_start >> 16;
	case PLAY_LOOP_END_LOW:    return v->loop_end;
	case PLAY_LOOP_END_HIGH:   return v->loop_end >> 16;
	case PLAY_UNKNOWN_E:       return 0; /* C40E: writes change nothing audible */
	default:                   return 0;
	}
}

static void playback_w(Sp::Voice *v, int word, uint16_t data)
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

static uint16_t level_r(const Sp::Voice *v, int word)
{
	switch (word)
	{
	case LEVEL_UNKNOWN_0: return 0; /* C600: writes change nothing audible */
	case LEVEL_LOW:       return v->level; /* C602, the current level, reads back */
	case LEVEL_HIGH:      return v->level >> 16; /* C604, the target level */
	case LEVEL_UNKNOWN_6: return 0; /* C606: writes change nothing audible */
	default:              return 0;
	}
}

static void level_w(Sp::Voice *v, int word, uint16_t data)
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

static void key_w(Sp *sp, int base, uint16_t data)
{
	const uint16_t rise = data & ~sp->key[base >> 4];
	sp->key[base >> 4] = data;
	for (int i = 0; i != 16; i++)
	{
		Sp::Voice *v = &sp->voices[base + i];
		v->on = (data >> i) & 1;
		if ((rise >> i) & 1)
			v->looped = v->ended = false;
	}
}

static void event(Sp *sp, int voice, uint8_t kind)
{
	if (sp->event_count == SP_EVENTS)
		return;
	sp->events[(sp->event_head + sp->event_count++) % SP_EVENTS] = kind | voice;
	sp->int_pending = true;
}

void Sp::update_int()
{
	if (!int_pending)
		return;
	int_pending = false;
	const bool state = event_count != 0;
	if (state != int_state)
	{
		int_state = state;
		set_int(this, state);
	}
}

static void select_w(Sp *sp, unsigned offset)
{
	sp->sel_block = BLOCK_STATE + (offset >> 8) - 1;
	sp->sel_voice = (offset >> 3) & 0x1f;
	sp->sel_word = offset & 7;
}

static uint16_t read_common(const Sp *sp, unsigned offset)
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
		return sp->state_port;
	case REG_STATE_HIGH:
		return sp->state_port >> 16;
	case REG_PLAYBACK:
		return sp->sel_block == BLOCK_PLAYBACK ? playback_r(&sp->voices[sp->sel_voice], sp->sel_word) : 0;
	case REG_ACK:
		return 0;
	case REG_LEVEL:
		return sp->sel_block == BLOCK_LEVEL ? level_r(&sp->voices[sp->sel_voice], sp->sel_word) : 0;
	case REG_INPUT: /* the recorders' input words in turn, the top 13 bits */
		return sp->record_in[sp->level_channel ^ 1] >> 11;
	case REG_INPUT_TAP: /* write only */
		return sp->regs[REG_INPUT_TAP];
	default:
		return sp->regs[offset & 0xf];
	}
}

uint16_t Sp::wave_peek(uint32_t address) const
{
	return wave_word(this, address);
}

uint16_t Sp::peek(unsigned offset) const
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
		return 0;
	switch (offset)
	{
	case REG_STATUS: /* what the next read answers: bit 7 set while C01C reads voice 20's word, bit 6 voice 4's */
		return (level_channel ^ 1) ? 0x0082 : 0x0042;
	case REG_WAVE_DATA:
		return wave_latch;
	default:
		return read_common(this, offset);
	}
}

uint16_t Sp::read(unsigned offset)
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
	{
		select_w(this, offset);
		if (sel_block == BLOCK_STATE)
			state_port = state_r(&voices[sel_voice]);
		return 0;
	}

	switch (offset)
	{
	case REG_STATUS: /* bit 7 set while C01C reads voice 20's word, bit 6 voice 4's; bit 1 a completed wave store */
		level_channel ^= 1;
		return level_channel ? 0x0082 : 0x0042;
	case REG_WAVE_DATA: /* the fetched word, then the next word fetched */
		return wave_data_r();
	case REG_ACK: /* drops the oldest event */
		if (event_count)
		{
			event_head = (event_head + 1) % SP_EVENTS;
			event_count--;
			int_state = false;
			set_int(this, false);
			int_pending = true;
		}
		return 0;
	default:
		return read_common(this, offset);
	}
}

void Sp::write(unsigned offset, uint16_t data, uint16_t mem_mask)
{
	offset &= 0x3ff; /* C800-CFFF mirror C000-C7FF */
	if (offset >= 0x100)
	{
		select_w(this, offset);
		return;
	}

	switch (offset)
	{
	case REG_KEY_LOW: /* voices 0-15 keyed, a voice starting on a rising bit */
		key_w(this, 0, data);
		break;
	case REG_KEY_HIGH: /* voices 16-31 keyed */
		key_w(this, 16, data);
		break;
	case REG_RECORD: /* bit 0 lets voices 20 and 4 record, bit 1 takes serial input 2 */
		regs[REG_RECORD] = data;
		break;
	case REG_UNKNOWN_06: /* 0060 during set-up, 0064 after; playback needs 0064 */
		regs[REG_UNKNOWN_06] = data;
		break;
	case REG_WAVE_STORE: /* stores at the address, which does not move */
		wave_store(this, data, mem_mask);
		break;
	case REG_WAVE_DATA: /* advances, then stores; a byte access advances per byte and leaves the other lane undriven */
		wave_addr++;
		wave_store(this, data, mem_mask);
		break;
	case REG_WAVE_ADDR_HIGH: /* the wave port's address, bits 16-23; not readable */
		wave_addr = (wave_addr & 0x0000ffffu) | ((uint32_t)data << 16);
		wave_latch = wave_word(this, wave_addr);
		break;
	case REG_WAVE_ADDR_LOW: /* the wave port's address, bits 0-15; not readable */
		wave_addr = (wave_addr & 0xffff0000u) | data;
		wave_latch = wave_word(this, wave_addr);
		break;
	case REG_STATE_LOW:
		state_port = (state_port & 0xffff0000u) | data;
		break;
	case REG_STATE_HIGH:
		state_port = (state_port & 0x0000ffffu) | ((uint32_t)data << 16);
		if (sel_block == BLOCK_STATE)
			state_w(&voices[sel_voice], state_port);
		break;
	case REG_PLAYBACK:
		if (sel_block == BLOCK_PLAYBACK)
			playback_w(&voices[sel_voice], sel_word, data);
		break;
	case REG_ACK: /* written zero at set-up */
		regs[REG_ACK] = data;
		break;
	case REG_UNKNOWN_18: /* no firmware uses it; writes change nothing audible */
		regs[REG_UNKNOWN_18] = data;
		break;
	case REG_LEVEL:
		if (sel_block == BLOCK_LEVEL)
			level_w(&voices[sel_voice], sel_word, data);
		break;
	case REG_INPUT: /* the input filter's outer taps, signed bytes: the second and fourth high, the first and fifth low */
		regs[REG_INPUT] = data;
		break;
	case REG_INPUT_TAP: /* the input filter's centre tap, a signed low byte */
		regs[REG_INPUT_TAP] = data;
		break;
	default:
		regs[offset & 0xf] = data;
		break;
	}
}

/* ---------------------------------------------------------------- the voices */

static void looped(Sp *sp, int n, Sp::Voice *v)
{
	if (!v->looped && !(v->state & STATE_NO_LOOP_EVENT))
	{
		v->looped = true;
		event(sp, n, EVENT_LOOP);
	}
}

static void advance(Sp *sp, int n, Sp::Voice *v)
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

static int32_t step(Sp *sp, int n, Sp::Voice *v)
{
	const int64_t adr = v->pos >> SP_POS_FRACTION;
	const int phase = (v->pos >> (SP_POS_FRACTION - 7)) & 0x7f;
	const int32_t first = (int16_t)wave_word(sp, adr);
	int32_t sum = 0;
	for (int i = 0; i != 3; i++)
		sum += (sp->interp_weights[i][phase] * ((int16_t)wave_word(sp, adr + i + 1) - first)) >> 12;
	const int32_t sample = first + (sum >> 1);

	const uint32_t target = (v->level >> 16) & 0x1fff;
	const uint32_t level = ((3 * (target << 2) + (v->level & 0x7fff)) >> 2) >> 2;
	v->level = (v->level & 0xffff0000u) | (target << 2);
	const bool muted = SCEMU_SP_ONE_SHOT_MUTE && (v->end & MODE_ONE_SHOT) && v->looped;
	advance(sp, n, v);
	return muted ? 0 : (int32_t)((4 * (int64_t)sample * level) >> 14);
}

static bool recording(const Sp *sp, int n)
{
	return (sp->regs[REG_RECORD] & RECORD_WRITE) && (n == record_voices[0] || n == record_voices[1]) && !(sp->voices[n].level >> 16);
}

static int16_t filtered(Sp *sp, int c)
{
	int16_t *h = sp->record_history[c];
	memmove(h, h + 1, 4 * sizeof *h);
	h[4] = sp->record_in[c] >> 8;
	const int32_t a = (int8_t)(sp->regs[REG_INPUT] >> 8), b = (int8_t)sp->regs[REG_INPUT], m = (int8_t)sp->regs[REG_INPUT_TAP];
	return ((b * h[0]) >> 6) + ((a * h[1]) >> 6) + ((m * h[2]) >> 6) + ((a * h[3]) >> 6) + ((b * h[4]) >> 6);
}

static void record(Sp *sp)
{
	for (int c = 0; c != 2; c++)
	{
		const int16_t word = filtered(sp, c);
		const int n = record_voices[c];
		Sp::Voice *v = &sp->voices[n];
		if (!v->on || !recording(sp, n))
			continue;
		uint16_t *w = wave_ptr(sp, v->pos >> SP_POS_FRACTION);
		if (w)
			*w = word;
		advance(sp, n, v);
	}
}

static int32_t sext24(uint32_t data)
{
	return (int32_t)(data << 8) >> 8;
}

void Sp::record_w(unsigned channel, uint32_t data)
{
	if (channel > 1 || (record_inputs && !(regs[REG_RECORD] & RECORD_AUX)))
		return;
	record_in[channel] = sext24(data);
	record_got |= 1 << channel;
	if (record_got == 3)
	{
		record_got = 0;
		record(this);
	}
}

void Sp::run(const int32_t *in)
{
	if (record_inputs && !(regs[REG_RECORD] & RECORD_AUX))
	{
		for (int c = 0; c != 2; c++)
		{
			const int32_t s = in ? in[c] : 0;
			record_in[c] = s < -0x800000 ? -0x800000 : s > 0x7fffff ? 0x7fffff : s;
		}
		record(this);
	}
	for (int n = 0; n != SP_VOICES; n++)
	{
		Sp::Voice *v = &voices[n];
		out[n] = v->on && !recording(this, n) ? step(this, n, v) : 0;
	}
	update_int();
}

/* ---------------------------------------------------------------- the state */

void Sp::state(StateRegistry *reg)
{
	reg->field(1, voices.data(), SP_VOICES, &voices[0].end);
	reg->field(2, voices.data(), SP_VOICES, &voices[0].pitch);
	reg->field(3, voices.data(), SP_VOICES, &voices[0].loop_start);
	reg->field(4, voices.data(), SP_VOICES, &voices[0].loop_end);
	reg->field(5, voices.data(), SP_VOICES, &voices[0].level);
	reg->field(6, voices.data(), SP_VOICES, &voices[0].pos);
	reg->field(7, voices.data(), SP_VOICES, &voices[0].state);
	reg->flag_field(8, voices.data(), SP_VOICES, &voices[0].on);
	reg->flag_field(9, voices.data(), SP_VOICES, &voices[0].looped);
	reg->flag_field(10, voices.data(), SP_VOICES, &voices[0].ended);
	reg->array(11, key);
	reg->array(12, regs);
	reg->var(13, sel_block);
	reg->var(14, sel_voice);
	reg->var(15, sel_word);
	reg->var(16, state_port);
	reg->array(17, events);
	reg->var(18, event_head);
	reg->var(19, event_count);
	reg->flag(20, int_state);
	reg->flag(21, int_pending);
	reg->var(22, wave_addr);
	reg->var(23, wave_latch);
	reg->array(24, record_in);
	reg->var(25, level_channel);
	reg->var(26, rate);
	reg->var(27, record_got);
	reg->block(28, &record_history[0][0], 2 * 5);
}
}
