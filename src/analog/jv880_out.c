#include "analog/jv880_out.h"
#include "analog/jv880_out_tab.h"

#include <math.h>

enum { OUT_JACK, OUT_CURRENT, OUT_VOLTAGE, OUT_NODE_M };

typedef struct entry
{
	const analog_bank_def_t *u, *e, *j, *m;
	const float *e_tab, *j_tab;
} entry_t;

#define ENTRY_MAIN(name, NAME) { &jv880_out_main_##name##_u, &jv880_out_main_##name##_e, &jv880_out_main_##name##_j, \
	&jv880_out_main_##name##_m, jv880_out_main_##name##_e_tab, jv880_out_main_##name##_j_tab }
#define ENTRY_SUB(name, NAME) { &jv880_out_sub_##name##_u, &jv880_out_sub_##name##_e, &jv880_out_sub_##name##_j, \
	NULL, jv880_out_sub_##name##_e_tab, jv880_out_sub_##name##_j_tab }

static const entry_t ENTRIES[2] = {
	ENTRY_MAIN(middle, MIDDLE),
	ENTRY_SUB(middle, MIDDLE),
};

static void init(void *model, const analog_circuit_t *circuit, int variant)
{
	jv880_out_t *o = model;
	const bool sub = circuit == &jv880_out_sub_circuit;
	const entry_t *t = &ENTRIES[sub];
	(void)variant;
	analog_bank_init(&o->u, JV880_OUT_CHANNELS);
	analog_bank_init(&o->e, JV880_OUT_CHANNELS);
	analog_bank_init(&o->j, JV880_OUT_CHANNELS);
	analog_bank_init(&o->m, JV880_OUT_CHANNELS);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
	{
		analog_bank_set(&o->u, c, t->u);
		analog_bank_set(&o->e, c, t->e);
		analog_bank_set(&o->j, c, t->j);
		if (t->m)
			analog_bank_set(&o->m, c, t->m);
		analog_halfband_init(&o->decimator[c], sub ? &jv880_out_sub_halfband : &jv880_out_main_halfband);
	}
	for (int r = 0; r < JV880_OUT_ROWS; r++)
		o->e_tab[r] = (analog_table_t){ JV880_OUT_I0, JV880_OUT_PER_I, JV880_OUT_POINTS, t->e_tab + r * JV880_OUT_POINTS };
	o->j_tab = (analog_table_t){ JV880_OUT_I0, JV880_OUT_PER_I, JV880_OUT_POINTS, t->j_tab };
	o->phones = t->m != NULL;
	const double rin = JV880_OUT_MAIN_MIDDLE_PHONES_RIN, rf = JV880_OUT_MAIN_MIDDLE_PHONES_RF;
	o->phones_gain = rf / rin;
	o->phones_swing = JV880_OUT_MAIN_MIDDLE_PHONES_SWING;
	o->phones_a = rf / ((rin + rf) * rin);
	o->phones_b = o->phones_swing / (rin + rf);
}

static void reset(void *model)
{
	jv880_out_t *o = model;
	analog_bank_reset(&o->u);
	analog_bank_reset(&o->e);
	analog_bank_reset(&o->j);
	analog_bank_reset(&o->m);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		analog_halfband_reset(&o->decimator[c]);
}

static inline double residual(const jv880_out_t *o, double i, double vo)
{
	const double p = (vo - JV880_OUT_VO0) * JV880_OUT_PER_VO;
	int r = (int)p;
	r = r < 0 ? 0 : r > JV880_OUT_ROWS - 2 ? JV880_OUT_ROWS - 2 : r;
	const double a = analog_table_at(&o->e_tab[r], i, NULL), b = analog_table_at(&o->e_tab[r + 1], i, NULL);
	return a + (p - r) * (b - a);
}

static void step(jv880_out_t *o, const double *x, double *y)
{
	double u[ANALOG_OUTPUTS][ANALOG_CHANNELS], e[ANALOG_OUTPUTS][ANALOG_CHANNELS], j[ANALOG_OUTPUTS][ANALOG_CHANNELS];
	double m[ANALOG_OUTPUTS][ANALOG_CHANNELS];
	double ev[JV880_OUT_CHANNELS], jv[JV880_OUT_CHANNELS], mv[JV880_OUT_CHANNELS];
	analog_bank_peek_n(&o->u, u, JV880_OUT_CHANNELS, OUT_NODE_M + 1);
	analog_bank_peek_n(&o->e, e, JV880_OUT_CHANNELS, OUT_VOLTAGE + 1);
	analog_bank_peek_n(&o->j, j, JV880_OUT_CHANNELS, OUT_VOLTAGE + 1);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
	{
		const double i0 = u[OUT_CURRENT][c] + analog_bank_direct(&o->u, OUT_CURRENT, c) * x[c] + e[OUT_CURRENT][c] + j[OUT_CURRENT][c];
		const double vo = u[OUT_VOLTAGE][c] + analog_bank_direct(&o->u, OUT_VOLTAGE, c) * x[c] + e[OUT_VOLTAGE][c] + j[OUT_VOLTAGE][c];
		const double de = analog_bank_direct(&o->e, OUT_CURRENT, c);
		double i = i0 + de * residual(o, i0, vo);
		i = i0 + de * residual(o, i, vo);
		ev[c] = residual(o, i, vo);
		jv[c] = analog_table_at(&o->j_tab, i, NULL);
		y[c] = u[OUT_JACK][c] + analog_bank_direct(&o->u, OUT_JACK, c) * x[c] + e[OUT_JACK][c]
		       + analog_bank_direct(&o->e, OUT_JACK, c) * ev[c] + j[OUT_JACK][c] + analog_bank_direct(&o->j, OUT_JACK, c) * jv[c];
	}
	if (o->phones)
	{
		analog_bank_peek_n(&o->m, m, JV880_OUT_CHANNELS, OUT_JACK + 1);
		for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		{
			const double node = u[OUT_NODE_M][c] + analog_bank_direct(&o->u, OUT_NODE_M, c) * x[c];
			const double v = -node * o->phones_gain;
			mv[c] = v > o->phones_swing ? node * o->phones_a + o->phones_b : v < -o->phones_swing ? node * o->phones_a - o->phones_b : 0.0;
			y[c] += m[OUT_JACK][c] + analog_bank_direct(&o->m, OUT_JACK, c) * mv[c];
		}
		analog_bank_push_n(&o->m, mv, JV880_OUT_CHANNELS);
	}
	analog_bank_push_n(&o->u, x, JV880_OUT_CHANNELS);
	analog_bank_push_n(&o->e, ev, JV880_OUT_CHANNELS);
	analog_bank_push_n(&o->j, jv, JV880_OUT_CHANNELS);
}

static void run(void *model, const int32_t *words, int32_t *out)
{
	jv880_out_t *o = model;
	double x[JV880_OUT_CHANNELS], first[JV880_OUT_CHANNELS], second[JV880_OUT_CHANNELS];
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		x[c] = words[c] * (1.0 / ANALOG_WORD_ONE);
	step(o, x, first);
	step(o, x, second);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		out[c] = analog_word(analog_halfband_run(&o->decimator[c], first[c], second[c]));
}

#define VOLTS(PATH, NAME) JV880_OUT_##PATH##_##NAME##_VOLTS, JV880_OUT_##PATH##_##NAME##_VOLTS
static const double main_volts[JV880_OUT_CHANNELS] = { VOLTS(MAIN, MIDDLE) };
static const double sub_volts[JV880_OUT_CHANNELS] = { VOLTS(SUB, MIDDLE) };

#define CIRCUIT(RATE, LATENCY, volts_of) \
	.inputs = JV880_OUT_CHANNELS, .outputs = JV880_OUT_CHANNELS, .rate = RATE, .latency = LATENCY, \
	ANALOG_ONE_VARIANT, .volts = volts_of, .size = sizeof(jv880_out_t), \
	.init = init, .reset = reset, .run = run

const analog_circuit_t jv880_out_main_circuit = { .name = "jv880 main", CIRCUIT(64000, JV880_OUT_MAIN_LATENCY, main_volts) };
const analog_circuit_t jv880_out_sub_circuit = { .name = "jv880 sub", CIRCUIT(32000, JV880_OUT_SUB_LATENCY, sub_volts) };
