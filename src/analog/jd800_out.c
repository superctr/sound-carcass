#include "analog/jd800_out.h"
#include "analog/jd800_out_tab.h"

static const analog_route_t jd800_routes[6] = {
	{ &jd800_out_mix_l, 0, 0 }, { &jd800_out_mix_r, 1, 1 }, { &jd800_out_direct_l, 2, 2 }, { &jd800_out_direct_r, 3, 3 },
	{ &jd800_out_normal_l, 2, 0 }, { &jd800_out_normal_r, 3, 1 },
};

static const double jd800_volts[JD800_OUT_CHANNELS] = {
	JD800_OUT_VOLTS_MIX_L, JD800_OUT_VOLTS_MIX_R, JD800_OUT_VOLTS_DIRECT_L, JD800_OUT_VOLTS_DIRECT_R,
};

#define SP700_ROUTES(k) { \
	{ &sp700##k##_out_a_l, 0, 0 }, { &sp700##k##_out_a_r, 1, 1 }, { &sp700##k##_out_b_l, 2, 2 }, { &sp700##k##_out_b_r, 3, 3 }, \
	{ &sp700##k##_out_c_l, 4, 4 }, { &sp700##k##_out_c_r, 5, 5 }, { &sp700##k##_out_d_l, 6, 6 }, { &sp700##k##_out_d_r, 7, 7 } }
#define SP700_VOLTS(K) { \
	SP700##K##_OUT_VOLTS_A_L, SP700##K##_OUT_VOLTS_A_R, SP700##K##_OUT_VOLTS_B_L, SP700##K##_OUT_VOLTS_B_R, \
	SP700##K##_OUT_VOLTS_C_L, SP700##K##_OUT_VOLTS_C_R, SP700##K##_OUT_VOLTS_D_L, SP700##K##_OUT_VOLTS_D_R }

static const analog_route_t sp700_routes[SP700_OUT_CHANNELS] = SP700_ROUTES(), sp700_44k_routes[SP700_OUT_CHANNELS] = SP700_ROUTES(_44k);
static const double sp700_volts[SP700_OUT_CHANNELS] = SP700_VOLTS(), sp700_44k_volts[SP700_OUT_CHANNELS] = SP700_VOLTS(_44K);

#define JD800(routes_used) \
	.inputs = JD800_OUT_CHANNELS, .outputs = JD800_OUT_CHANNELS, .rate = JD800_OUT_RATE, .latency = JD800_OUT_LATENCY, \
	ANALOG_ONE_VARIANT, .volts = jd800_volts, ANALOG_LINEAR(jd800_routes), .route_count = routes_used

const analog_circuit_t jd800_out_circuit = { .name = "jd800", JD800(6) };
const analog_circuit_t jd800_out_plugged_circuit = { .name = "jd800 plugged", JD800(4) };

#define SP700(k, K, next) \
	.name = "sp700", .inputs = SP700_OUT_CHANNELS, .outputs = SP700_OUT_CHANNELS, .rate = SP700##K##_OUT_RATE, \
	.latency = SP700##K##_OUT_LATENCY, ANALOG_ONE_VARIANT, .volts = sp700##k##_volts, ANALOG_LINEAR(sp700##k##_routes), \
	.route_count = SP700_OUT_CHANNELS, .other = next

static const analog_circuit_t sp700_44k_circuit = { SP700(_44k, _44K, NULL) };
const analog_circuit_t sp700_out_circuit = { SP700(, , &sp700_44k_circuit) };
