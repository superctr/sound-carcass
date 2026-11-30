#include "analog/analog.h"

#include <string.h>

/* ---------------------------------------------------------------- the bank */

void analog_bank_init(analog_bank_t *b, int channels)
{
	memset(b, 0, sizeof(*b));
	b->channels = channels < 1 ? 1 : channels > ANALOG_CHANNELS ? ANALOG_CHANNELS : channels;
}

static bool def_fits(const analog_bank_t *b, int channel, const analog_bank_def_t *def)
{
	return def && channel >= 0 && channel < b->channels && def->sections >= 0 && def->sections <= ANALOG_SECTIONS
	       && def->outputs >= 1 && def->outputs <= ANALOG_OUTPUTS;
}

bool analog_bank_blend(analog_bank_t *b, int channel, const analog_bank_def_t *from, const analog_bank_def_t *to, double t)
{
	if (!def_fits(b, channel, from) || !def_fits(b, channel, to) || from->sections != to->sections || from->outputs != to->outputs)
		return false;
	const int outputs = from->outputs, stride = 2 + 2 * outputs;
	const double *p = from->coef, *q = to->coef;
	for (int s = 0; s < ANALOG_SECTIONS; s++)
	{
		const bool has = s < from->sections;
		const double *x = p + s * stride, *y = q + s * stride;
		b->a1[s][channel] = has ? x[0] + t * (y[0] - x[0]) : 0.0;
		b->a2[s][channel] = has ? x[1] + t * (y[1] - x[1]) : 0.0;
		for (int o = 0; o < ANALOG_OUTPUTS; o++)
		{
			const bool on = has && o < outputs;
			b->c1[o][s][channel] = on ? x[2 + 2 * o] + t * (y[2 + 2 * o] - x[2 + 2 * o]) : 0.0;
			b->c2[o][s][channel] = on ? x[3 + 2 * o] + t * (y[3 + 2 * o] - x[3 + 2 * o]) : 0.0;
		}
	}
	p += from->sections * stride;
	q += from->sections * stride;
	for (int o = 0; o < ANALOG_OUTPUTS; o++)
		b->direct[o][channel] = o < outputs ? p[o] + t * (q[o] - p[o]) : 0.0;
	if (from->sections > b->sections)
		b->sections = from->sections;
	if (outputs > b->outputs)
		b->outputs = outputs;
	return true;
}

bool analog_bank_set(analog_bank_t *b, int channel, const analog_bank_def_t *def)
{
	return analog_bank_blend(b, channel, def, def, 0.0);
}

void analog_bank_reset(analog_bank_t *b)
{
	memset(b->w1, 0, sizeof(b->w1));
	memset(b->w2, 0, sizeof(b->w2));
}

/* ---------------------------------------------------------------- the junction */

void analog_junction_init(analog_junction_t *j, const analog_junction_def_t *def, double g, double c, double rate)
{
	j->def = def;
	j->g = g;
	j->m = 0.0;
	for (int k = 0; k < ANALOG_JUNCTION_POINTS; k++)
	{
		const double v = def->v0 + k * def->dv;
		j->t[k] = def->i[k] + (g + c * rate) * v + (def->q ? rate * def->q[k] : 0.0);
	}
	for (int k = 0; k < ANALOG_JUNCTION_POINTS - 1; k++)
		j->r[k] = 1.0 / (j->t[k + 1] - j->t[k]);
	j->r[ANALOG_JUNCTION_POINTS - 1] = 0.0;
	analog_junction_reset(j);
}

void analog_junction_reset(analog_junction_t *j)
{
	const analog_junction_def_t *def = j->def;
	int k = (int)(-def->v0 / def->dv);
	k = k < 0 ? 0 : k > ANALOG_JUNCTION_POINTS - 2 ? ANALOG_JUNCTION_POINTS - 2 : k;
	const double f = -def->v0 / def->dv - k;
	j->m = j->t[k] + f * (j->t[k + 1] - j->t[k]) - (def->i[k] + f * ((double)def->i[k + 1] - def->i[k]));
}

/* ---------------------------------------------------------------- the pair */

void analog_pair_init(analog_pair_t *p, const analog_pair_def_t *def, double g, double c, double rate)
{
	p->def = def;
	p->per_v = 1.0 / def->dv;
	p->rate = rate;
	p->c_rate = c * rate;
	p->per_gc = 1.0 / (g + c * rate);
	for (int k = 0; k < ANALOG_PAIR_POINTS; k++)
		p->y[k] = def->i[k] + rate * def->q[k];
	for (int k = 0; k < ANALOG_PAIR_POINTS - 1; k++)
		p->dy[k] = p->y[k + 1] - p->y[k];
	p->dy[ANALOG_PAIR_POINTS - 1] = 0.0;
	analog_pair_reset(p);
}

void analog_pair_reset(analog_pair_t *p)
{
	p->u = p->w = 0.0;
	p->qu = p->qw = analog_pair_q(p, 0.0);
}

/* ---------------------------------------------------------------- the decimator */

void analog_halfband_init(analog_halfband_t *h, const analog_halfband_def_t *def)
{
	h->def = def;
	analog_halfband_reset(h);
}

void analog_halfband_reset(analog_halfband_t *h)
{
	memset(h->odd, 0, sizeof(h->odd));
	memset(h->even, 0, sizeof(h->even));
	h->pos = 0;
}

/* ---------------------------------------------------------------- a linear circuit */

const char *const analog_standard[1] = { "standard" };

void analog_linear_init(void *model, const analog_circuit_t *circuit, int variant)
{
	analog_linear_t *l = model;
	analog_bank_init(&l->bank, circuit->route_count);
	l->routes = circuit->routes + variant * circuit->route_count;
	l->route_count = circuit->route_count;
	l->outputs = circuit->outputs;
	for (int n = 0; n < l->route_count; n++)
		analog_bank_set(&l->bank, n, l->routes[n].def);
}

void analog_linear_reset(void *model)
{
	analog_bank_reset(&((analog_linear_t *)model)->bank);
}

static inline void linear_run(analog_linear_t *l, const int32_t *words, int32_t *out, const int count, const int outputs)
{
	const analog_route_t *routes = l->routes;
	double x[ANALOG_CHANNELS], y[ANALOG_CHANNELS], jack[ANALOG_CHANNELS] = { 0.0 };
	for (int n = 0; n < count; n++)
		x[n] = words[routes[n].in] * (1.0 / ANALOG_WORD_ONE);
	analog_bank_run_n(&l->bank, x, y, count);
	for (int n = 0; n < count; n++)
		jack[routes[n].out] += y[n];
	for (int n = 0; n < outputs; n++)
		out[n] = analog_word(jack[n]);
}

/* the circuits' shapes with their sizes constant: with a count known only at run time the loops' small arrays
 * go through memory, which costs two to three times the bank itself */
void analog_linear_run(void *model, const int32_t *words, int32_t *out)
{
	analog_linear_t *l = model;
	switch (l->route_count * (ANALOG_CHANNELS + 1) + l->outputs)
	{
	case 2 * (ANALOG_CHANNELS + 1) + 2: linear_run(l, words, out, 2, 2); break;
	case 4 * (ANALOG_CHANNELS + 1) + 4: linear_run(l, words, out, 4, 4); break;
	case 6 * (ANALOG_CHANNELS + 1) + 6: linear_run(l, words, out, 6, 6); break;
	case 8 * (ANALOG_CHANNELS + 1) + 8: linear_run(l, words, out, 8, 8); break;
	default: linear_run(l, words, out, l->route_count, l->outputs); break;
	}
}

/* ---------------------------------------------------------------- a board's stage */

void analog_stage_init(analog_stage_t *s, const analog_circuit_t *circuit, void *model)
{
	memset(s, 0, sizeof(*s));
	s->first = s->circuit = circuit;
	s->model = model;
	s->rate = (uint32_t)circuit->rate;
	circuit->init(model, circuit, 0);
}

void analog_stage_reset(analog_stage_t *s)
{
	if (!s->circuit)
		return;
	s->circuit->reset(s->model);
	s->aside = false;
	memset(s->out, 0, sizeof(s->out));
}

void analog_stage_rate(analog_stage_t *s, uint32_t rate)
{
	if (!s->circuit)
		return;
	const analog_circuit_t *c = s->first;
	while (c && (uint32_t)c->rate != rate)
		c = c->other;
	s->rate = rate;
	if (!c)
	{
		s->aside = true;
		return;
	}
	if (c != s->circuit)
	{
		s->circuit = c;
		c->init(s->model, c, s->variant);
	}
	else if (s->aside)
		c->reset(s->model);
	s->aside = false;
}

bool analog_stage_set(analog_stage_t *s, bool on, int variant)
{
	if (!s->circuit || variant < 0 || variant >= s->circuit->variant_count)
		return false;
	const bool changed = variant != s->variant;
	if (changed)
		s->circuit->init(s->model, s->circuit, variant);
	else if (on && !s->on)
		s->circuit->reset(s->model);
	if (changed || !s->on)
		memset(s->out, 0, sizeof(s->out));
	s->variant = variant;
	s->on = on;
	return true;
}
