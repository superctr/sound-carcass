#include "analog/korg_out.h"
#include "analog/korg_out_tab.h"

namespace scemu::analog
{

static const Route m1_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_m1, 0, 0 }, { &korg_out_m1, 1, 1 }, { &korg_out_m1, 2, 2 }, { &korg_out_m1, 3, 3 },
};

/* outputs 1 and 2 have the volume behind them, whose load takes the difference */
static const double m1_volts[KORG_OUT_CHANNELS] = { KORG_OUT_M1_VOLTS, KORG_OUT_M1_VOLTS, KORG_OUT_M1_VOLTS34, KORG_OUT_M1_VOLTS34 };

static const Route w01r_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_01rw, 0, 0 }, { &korg_out_01rw, 1, 1 }, { &korg_out_01rw, 2, 2 }, { &korg_out_01rw, 3, 3 },
};

static const double w01r_volts[KORG_OUT_CHANNELS] = {
	KORG_OUT_01RW_VOLTS, KORG_OUT_01RW_VOLTS, KORG_OUT_01RW_VOLTS34, KORG_OUT_01RW_VOLTS34,
};

static const Route wsad_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_wsad, 0, 0 }, { &korg_out_wsad, 1, 1 }, { &korg_out_wsad, 2, 2 }, { &korg_out_wsad, 3, 3 },
};

static const double wsad_volts[KORG_OUT_CHANNELS] = {
	KORG_OUT_WSAD_VOLTS, KORG_OUT_WSAD_VOLTS, KORG_OUT_WSAD_VOLTS34, KORG_OUT_WSAD_VOLTS34,
};

const Circuit korg_out_circuits[KORG_OUT_MACHINES] = {
	{ .name = "korg m1", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_M1_LATENCY, .volts = m1_volts, .model = model_ops<Linear>, .routes = m1_routes, .route_count = KORG_OUT_CHANNELS },
	{ .name = "korg 01rw", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_01RW_LATENCY, .volts = w01r_volts, .model = model_ops<Linear>, .routes = w01r_routes, .route_count = KORG_OUT_CHANNELS },
	{ .name = "korg wsad", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_WSAD_LATENCY, .volts = wsad_volts, .model = model_ops<Linear>, .routes = wsad_routes, .route_count = KORG_OUT_CHANNELS },
};
}
