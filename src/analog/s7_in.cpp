#include "analog/s7_in.h"
#include "analog/s7_in_tab.h"

#define ROUTES(m, r) { { &s7_in_##m##_##r, 0, 0 }, { &s7_in_##m##_##r, 1, 1 } }
#define VOLTS(M, R) { S7_IN_##M##_##R##_VOLTS, S7_IN_##M##_##R##_VOLTS }

namespace scemu::analog
{

static const Route s770_441[2] = ROUTES(s770, 441), s770_480[2] = ROUTES(s770, 480), s770_320[2] = ROUTES(s770, 320);
static const double s770_441_volts[2] = VOLTS(S770, 441), s770_480_volts[2] = VOLTS(S770, 480),
	s770_320_volts[2] = VOLTS(S770, 320);
static const Route s760_441[2] = ROUTES(s760, 441), s760_480[2] = ROUTES(s760, 480), s760_320[2] = ROUTES(s760, 320);
static const double s760_441_volts[2] = VOLTS(S760, 441), s760_480_volts[2] = VOLTS(S760, 480),
	s760_320_volts[2] = VOLTS(S760, 320);

#define CIRCUIT(n, m, M, r, R, next) \
	.name = n, .inputs = 2, .outputs = 2, .rate = r * 100, .latency = S7_IN_##M##_##R##_LATENCY, \
	.volts = m##_##r##_volts, .model = model_ops<Linear>, .routes = m##_##r, .route_count = 2, .other = next

static const Circuit s770_32k = { CIRCUIT("s770_in", s770, S770, 320, 320, nullptr) };
static const Circuit s770_48k = { CIRCUIT("s770_in", s770, S770, 480, 480, &s770_32k) };
const Circuit s7_in_s770_circuit = { CIRCUIT("s770_in", s770, S770, 441, 441, &s770_48k) };

const Circuit s7_in_dj70_circuit = { CIRCUIT("dj70_in", s770, S770, 441, 441, nullptr) };

static const Circuit s760_32k = { CIRCUIT("s760_in", s760, S760, 320, 320, nullptr) };
static const Circuit s760_48k = { CIRCUIT("s760_in", s760, S760, 480, 480, &s760_32k) };
const Circuit s7_in_s760_circuit = { CIRCUIT("s760_in", s760, S760, 441, 441, &s760_48k) };
}
