#include "analog/s770_out.h"
#include "analog/s770_out_tab.h"

#define S770_ROUTES(k) { \
	{ &s770##k##_out_stereo_l, 0, 0 }, { &s770##k##_out_stereo_r, 1, 1 }, { &s770##k##_out_indiv1, 2, 2 }, \
	{ &s770##k##_out_indiv2, 3, 3 }, { &s770##k##_out_indiv3, 4, 4 }, { &s770##k##_out_indiv4, 5, 5 }, \
	{ &s770##k##_out_indiv5, 6, 6 }, { &s770##k##_out_indiv6, 7, 7 } }
#define S770_VOLTS(K) { \
	S770##K##_OUT_VOLTS_STEREO_L, S770##K##_OUT_VOLTS_STEREO_R, S770##K##_OUT_VOLTS_INDIV1, \
	S770##K##_OUT_VOLTS_INDIV2, S770##K##_OUT_VOLTS_INDIV3, S770##K##_OUT_VOLTS_INDIV4, \
	S770##K##_OUT_VOLTS_INDIV5, S770##K##_OUT_VOLTS_INDIV6 }

static const analog_route_t s770_routes[S770_OUT_CHANNELS] = S770_ROUTES(),
	s770_48k_routes[S770_OUT_CHANNELS] = S770_ROUTES(_48k), s770_32k_routes[S770_OUT_CHANNELS] = S770_ROUTES(_32k);
static const double s770_volts[S770_OUT_CHANNELS] = S770_VOLTS(), s770_48k_volts[S770_OUT_CHANNELS] = S770_VOLTS(_48K),
	s770_32k_volts[S770_OUT_CHANNELS] = S770_VOLTS(_32K);

#define S770(k, K, next) \
	.name = "s770", .inputs = S770_OUT_SLOTS, .outputs = S770_OUT_CHANNELS, .rate = S770##K##_OUT_RATE, \
	.latency = S770##K##_OUT_LATENCY, ANALOG_ONE_VARIANT, .volts = s770##k##_volts, ANALOG_LINEAR(s770##k##_routes), \
	.route_count = S770_OUT_CHANNELS, .other = next

static const analog_circuit_t s770_32k_circuit = { S770(_32k, _32K, NULL) };
static const analog_circuit_t s770_48k_circuit = { S770(_48k, _48K, &s770_32k_circuit) };
const analog_circuit_t s770_out_circuit = { S770(, , &s770_48k_circuit) };

static const analog_route_t dj70_routes[DJ70_OUT_CHANNELS] = {
	{ &dj70_out_stereo_l, 0, 0 }, { &dj70_out_stereo_r, 1, 1 }, { &dj70_out_phones, 2, 2 },
};
static const double dj70_volts[DJ70_OUT_CHANNELS] = { DJ70_OUT_VOLTS_STEREO_L, DJ70_OUT_VOLTS_STEREO_R, DJ70_OUT_VOLTS_PHONES };

const analog_circuit_t dj70_out_circuit = {
	.name = "dj70", .inputs = S770_OUT_SLOTS, .outputs = DJ70_OUT_CHANNELS, .rate = DJ70_OUT_RATE,
	.latency = DJ70_OUT_LATENCY, ANALOG_ONE_VARIANT, .volts = dj70_volts, ANALOG_LINEAR(dj70_routes),
	.route_count = DJ70_OUT_CHANNELS,
};
