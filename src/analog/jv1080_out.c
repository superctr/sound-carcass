#include "analog/jv1080_out.h"
#include "analog/jv1080_out_tab.h"

static const analog_route_t jv1080_routes[JV1080_OUT_JV1080_CHANNELS] = {
	{ &jv1080_out_mix, 0, 0 }, { &jv1080_out_mix, 1, 1 }, { &jv1080_out_direct, 2, 2 },
	{ &jv1080_out_direct, 3, 3 }, { &jv1080_out_direct, 4, 4 }, { &jv1080_out_direct, 5, 5 },
};

static const double jv1080_volts[JV1080_OUT_JV1080_CHANNELS] = {
	JV1080_OUT_MIX_VOLTS, JV1080_OUT_MIX_VOLTS, JV1080_OUT_DIRECT_VOLTS,
	JV1080_OUT_DIRECT_VOLTS, JV1080_OUT_DIRECT_VOLTS, JV1080_OUT_DIRECT_VOLTS,
};

static const analog_route_t xp50_routes[JV1080_OUT_XP50_CHANNELS] = { { &jv1080_out_xp50, 0, 0 }, { &jv1080_out_xp50, 1, 1 } };

static const double xp50_volts[JV1080_OUT_XP50_CHANNELS] = { JV1080_OUT_XP50_VOLTS, JV1080_OUT_XP50_VOLTS };

const analog_circuit_t jv1080_out_circuits[JV1080_OUT_MACHINES] = {
	[JV1080_OUT_JV1080] = { .name = "jv1080", .inputs = JV1080_OUT_JV1080_CHANNELS, .outputs = JV1080_OUT_JV1080_CHANNELS,
	                        .rate = JV1080_OUT_MIX_RATE, .latency = JV1080_OUT_MIX_LATENCY, ANALOG_ONE_VARIANT,
	                        .volts = jv1080_volts, ANALOG_LINEAR(jv1080_routes), .route_count = JV1080_OUT_JV1080_CHANNELS },
	[JV1080_OUT_XP50] = { .name = "xp50", .inputs = JV1080_OUT_XP50_CHANNELS, .outputs = JV1080_OUT_XP50_CHANNELS,
	                      .rate = JV1080_OUT_XP50_RATE, .latency = JV1080_OUT_XP50_LATENCY, ANALOG_ONE_VARIANT,
	                      .volts = xp50_volts, ANALOG_LINEAR(xp50_routes), .route_count = JV1080_OUT_XP50_CHANNELS },
};
