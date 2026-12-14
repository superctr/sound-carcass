#include <type_traits>
#include <cstring>
#include "dsp/ep.h"
#include "dsp/pcm_interp.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Ep> && std::is_trivially_copyable_v<Ep>, "the chip is plain data");
using namespace scemu::core;


namespace
{
typedef struct wave_cell
{
	int32_t mantissa;
	int exponent;
} wave_cell_t;
}

static inline int32_t wrap20(int32_t value)
{
	return (int32_t)((uint32_t)value << 12) >> 12;
}

static inline int32_t saturate17(int32_t value)
{
	return value > 0xffff ? 0xffff : value < -0x10000 ? -0x10000 : value;
}

static void irq_update(Ep *ep)
{
	const bool state = ep->irq_pending != 0;
	if (state != ep->irq)
	{
		ep->irq = state;
		if (ep->link.irq)
			ep->link.irq(ep->link.user, state);
	}
}

void Ep::init(const Link *wiring, const Bus *wave_bus)
{
	*this = Ep{};
	if (wiring)
		link = *wiring;
	wave = wave_bus;
	pcm_interp_gp_weights(interp_weights);
}

void Ep::reset()
{
	regs = {};
	key_mask = 0;
	irq_pending = 0;
	voices = {};
	out = {};
	irq_update(this);
}

/* ---------------------------------------------------------------- the window */

static unsigned lowest(uint32_t mask)
{
	unsigned n = 0;
	while (!((mask >> n) & 1))
		n++;
	return n;
}

uint16_t Ep::peek(unsigned offset) const
{
	const unsigned word = offset & (EP_WORDS - 1);
	if (word == EP_READ_DATA)
	{
		const uint32_t address = (((uint32_t)regs[EP_READ_HIGH] << 16) | regs[EP_READ_LOW]) >> 8;
		return wave->load8(address & EP_ADDRESS_MASK);
	}
	if (word == EP_IRQ_VOICE)
		return irq_pending ? (uint16_t)lowest(irq_pending) : 0;
	return 0;
}

uint16_t Ep::read(unsigned offset)
{
	const uint16_t data = peek(offset);
	if ((offset & (EP_WORDS - 1)) == EP_IRQ_VOICE && irq_pending)
	{
		irq_pending &= ~(1u << data);
		irq_update(this);
	}
	return data;
}

static uint32_t address_of(const Ep::Voice *v, int high)
{
	const uint32_t page = (v->regs[EP_WAVE] >> 4) & 0xf;
	return (page << 20) | ((uint32_t)v->regs[high + 1] << 4) | (v->regs[high] >> 12);
}

static void launch(Ep *ep, int n)
{
	Ep::Voice *v = &ep->voices[n];
	v->address = address_of(v, EP_START_HIGH);
	v->phase = (v->regs[EP_START_HIGH] & 0xfff) << 4;
	v->predictor = 0;
	v->backward = false;
	v->running = true;
	v->wrapped = false;
	if ((ep->irq_pending >> n) & 1)
	{
		ep->irq_pending &= ~(1u << n);
		irq_update(ep);
	}
}

static void key_w(Ep *ep, unsigned word, uint16_t data)
{
	ep->regs[word] = data;
	const uint32_t mask = ((uint32_t)ep->regs[EP_KEY_HIGH] << 16) | ep->regs[EP_KEY_LOW];
	const uint32_t rising = mask & ~ep->key_mask;
	ep->key_mask = mask;
	for (int n = 0; n < EP_VOICES; n++)
	{
		if ((rising >> n) & 1)
			launch(ep, n);
		else if (!((mask >> n) & 1))
			ep->voices[n].running = false;
	}
}

void Ep::write(unsigned offset, uint16_t data)
{
	const unsigned word = offset & (EP_WORDS - 1);
	switch (word)
	{
	case EP_READ_LOW:
	case EP_READ_HIGH:
	case EP_SELECT:
	case EP_CONFIG:
	case EP_VOICES_IN_USE:
	case EP_RESET:
		regs[word] = data;
		return;

	case EP_KEY_LOW:
	case EP_KEY_HIGH:
		key_w(this, word, data);
		return;

	default:
		voices[regs[EP_SELECT] & (EP_VOICES - 1)].regs[word] = data;
		return;
	}
}

void Ep::voice_pitch_w(unsigned voice, uint16_t data)
{
	voices[voice & (EP_VOICES - 1)].regs[EP_PITCH] = data;
}

void Ep::voice_restart(unsigned voice, uint16_t start_high, uint16_t start_low)
{
	Voice *v = &voices[voice & (EP_VOICES - 1)];
	const uint32_t page = (v->regs[EP_WAVE] >> 4) & 0xf;
	v->address = (page << 20) | ((uint32_t)start_low << 4) | (start_high >> 12);
	v->phase = (start_high & 0xfff) << 4;
	v->predictor = 0;
	v->backward = false;
}

/* ---------------------------------------------------------------- the voices */

static inline wave_cell_t cell_at(const Ep *ep, uint32_t address)
{
	const uint8_t byte = ep->wave->load8(address);
	const uint8_t shifts = ep->wave->load8((address & ~EP_PAGE_MASK) | ((address & EP_PAGE_MASK) >> 5));
	const int exponent = (address >> 4) & 1 ? shifts >> 4 : shifts & 0x0f;
	const wave_cell_t c = { exponent > 10 ? 0 : (int8_t)byte, exponent };
	return c;
}

static inline bool advance(const Ep *ep, const Ep::Voice *v, uint32_t *address, bool *backward, wave_cell_t *c)
{
	if (*backward && *address <= address_of(v, EP_LOOP_HIGH))
		*backward = false;

	if (*backward)
	{
		*c = cell_at(ep, (*address - 1) & EP_ADDRESS_MASK);
		*address = (*address - 1) & EP_ADDRESS_MASK;
	}
	else
	{
		*c = cell_at(ep, *address);
		*address = (*address + 1) & EP_ADDRESS_MASK;
		if (*address > address_of(v, EP_END_HIGH))
		{
			if ((v->regs[EP_WAVE] >> 2) & 1)
				*backward = true;
			else
				*address = address_of(v, EP_LOOP_HIGH);
			return true;
		}
	}
	return false;
}

static inline int32_t tap(int32_t weight, wave_cell_t c)
{
	const int32_t p = (weight * c.mantissa) & ~3;
	return c.exponent > 10 ? 0 : p >> (10 - c.exponent);
}

static int32_t run_voice(Ep *ep, int n)
{
	Ep::Voice *v = &ep->voices[n];
	if (!v->running || !(v->regs[EP_GATE] & 0x8000))
		return 0;

	uint32_t address = v->address;
	bool backward = v->backward;
	wave_cell_t c;
	int32_t sum = 4 * v->predictor;
	for (int i = 0; i < 3; i++)
	{
		advance(ep, v, &address, &backward, &c);
		sum += tap(ep->interp_weights[i][v->phase >> 9], c);
	}
	const int32_t sample = wrap20((sum * ((v->regs[EP_GATE] >> 12) & 3)) >> 3);

	const uint32_t accumulated = (uint32_t)v->phase + ((uint32_t)v->regs[EP_PITCH] << 2);
	v->phase = accumulated;
	for (uint32_t carry = accumulated >> 16; carry; carry--)
	{
		if (advance(ep, v, &v->address, &v->backward, &c) && !v->wrapped)
		{
			v->wrapped = true;
			ep->irq_pending |= 1u << n;
		}
		v->predictor = saturate17(v->predictor + (int32_t)((uint32_t)c.mantissa << c.exponent));
	}
	return sample;
}

void Ep::run()
{
	for (int n = 0; n < EP_VOICES; n++)
		out[n] = run_voice(this, n);
	irq_update(this);
}

/* ---------------------------------------------------------------- the state */

static void voice_regs_put(StateWriter *w, void *user)
{
	const Ep *ep = static_cast<const Ep *>(user);
	for (int n = 0; n != EP_VOICES; n++)
		for (int i = 0; i != EP_WORDS; i++)
			w->put16(ep->voices[n].regs[i]);
}

static void voice_regs_get(StateReader *r, void *user)
{
	Ep *ep = static_cast<Ep *>(user);
	for (int n = 0; n != EP_VOICES; n++)
		for (int i = 0; i != EP_WORDS; i++)
			ep->voices[n].regs[i] = r->get16();
}

static bool after_load(void *user)
{
	Ep *ep = static_cast<Ep *>(user);
	ep->key_mask = ((uint32_t)ep->regs[EP_KEY_HIGH] << 16) | ep->regs[EP_KEY_LOW];
	for (int n = 0; n != EP_VOICES; n++)
		ep->voices[n].running = (ep->key_mask >> n) & 1;
	ep->irq = ep->irq_pending != 0;
	return true;
}

void Ep::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->custom(2, voice_regs_put, voice_regs_get, this);
	reg->field(3, voices.data(), EP_VOICES, &voices[0].address);
	reg->field(4, voices.data(), EP_VOICES, &voices[0].phase);
	reg->field(5, voices.data(), EP_VOICES, &voices[0].predictor);
	reg->flag_field(6, voices.data(), EP_VOICES, &voices[0].backward);
	reg->flag_field(7, voices.data(), EP_VOICES, &voices[0].wrapped);
	reg->var(8, irq_pending);
	reg->after_load(after_load, this);
}
}
