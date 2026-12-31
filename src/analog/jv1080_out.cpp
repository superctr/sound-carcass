#include "analog/jv1080_out.h"
#include "analog/jv1080_out_tab.h"

namespace scemu::analog
{

static const Route jv1080_routes[JV1080_OUT_JV1080_CHANNELS] = {
	{ &jv1080_out_mix, 0, 0 }, { &jv1080_out_mix, 1, 1 }, { &jv1080_out_direct, 2, 2 },
	{ &jv1080_out_direct, 3, 3 }, { &jv1080_out_direct, 4, 4 }, { &jv1080_out_direct, 5, 5 },
};

static const double jv1080_volts[JV1080_OUT_JV1080_CHANNELS] = {
	JV1080_OUT_MIX_VOLTS, JV1080_OUT_MIX_VOLTS, JV1080_OUT_DIRECT_VOLTS,
	JV1080_OUT_DIRECT_VOLTS, JV1080_OUT_DIRECT_VOLTS, JV1080_OUT_DIRECT_VOLTS,
};

static const Route xp50_routes[JV1080_OUT_XP50_CHANNELS] = { { &jv1080_out_xp50, 0, 0 }, { &jv1080_out_xp50, 1, 1 } };

static const double xp50_volts[JV1080_OUT_XP50_CHANNELS] = { JV1080_OUT_XP50_VOLTS, JV1080_OUT_XP50_VOLTS };

const Circuit jv1080_out_circuits[JV1080_OUT_MACHINES] = {
	{ .name = "jv1080", .inputs = JV1080_OUT_JV1080_CHANNELS, .outputs = JV1080_OUT_JV1080_CHANNELS,
	                        .rate = JV1080_OUT_MIX_RATE, .latency = JV1080_OUT_MIX_LATENCY,
	                        .volts = jv1080_volts, .model = model_ops<Linear>, .routes = jv1080_routes, .route_count = JV1080_OUT_JV1080_CHANNELS },
	{ .name = "xp50", .inputs = JV1080_OUT_XP50_CHANNELS, .outputs = JV1080_OUT_XP50_CHANNELS,
	                      .rate = JV1080_OUT_XP50_RATE, .latency = JV1080_OUT_XP50_LATENCY,
	                      .volts = xp50_volts, .model = model_ops<Linear>, .routes = xp50_routes, .route_count = JV1080_OUT_XP50_CHANNELS },
};

static_assert(JV1080_OUT_PHASES == JV1080_OUT_TAB_PHASES && JV1080_OUT_PHASES == MAX_PHASES);
static_assert(JV1080_OUT_MIX_PH_LATENCY == JV1080_OUT_DIRECT_PH_LATENCY, "the JV-1080's three pairs are one circuit at one latency");

static const Route jv1080_phased_routes[JV1080_OUT_JV1080_CHANNELS] = {
	{ &jv1080_out_mix_ph, 0, 0 }, { &jv1080_out_mix_ph, 1, 1 }, { &jv1080_out_direct_ph, 2, 2 },
	{ &jv1080_out_direct_ph, 3, 3 }, { &jv1080_out_direct_ph, 4, 4 }, { &jv1080_out_direct_ph, 5, 5 },
};

const Circuit jv1080_out_jv1080_phased_circuit = {
	.name = "jv1080 phased", .inputs = JV1080_OUT_JV1080_CHANNELS, .outputs = JV1080_OUT_JV1080_CHANNELS,
	.rate = JV1080_OUT_MIX_RATE, .latency = JV1080_OUT_MIX_PH_LATENCY, .volts = jv1080_volts, .model = model_ops<Phased>,
	.routes = jv1080_phased_routes, .route_count = JV1080_OUT_JV1080_CHANNELS, .phases = JV1080_OUT_PHASES,
};
}
