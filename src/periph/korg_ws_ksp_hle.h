#ifndef SCEMU_KORG_WS_KSP_HLE_H
#define SCEMU_KORG_WS_KSP_HLE_H

#include <array>
#include <cstdint>
#include "periph/korg_ksp_hle.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A stand-in for the program of the Wavestation's panel processor (an M37450's mask ROM, not dumped), from the main
 * CPU's side of the clocked serial line between them: let out of reset, it waits, then raises its ready line with a byte
 * on its output, takes the CPU's eight clocked bits, acts on them and is ready again a while later.  It reports the
 * analog inputs after a reset and then the switches and inputs that change, and keeps the two port nibbles the CPU
 * sends. */

constexpr int KORG_WS_KSP_PORTS = 2;

class KorgWsKspHle : public KorgKspEvents
{
public:
	/* `clock` the rate of the times given and returned; `channels` the analog inputs the panel has */
	void init(uint32_t clock, int channels);
	/* power-on: held in reset */
	void power_on();
	/* its RESET pin, let go or held, at a time */
	void run(bool on, uint64_t now);
	/* when it next raises its ready line, UINT64_MAX for never; ready at that time raises it */
	uint64_t next() const { return due; }
	void ready(uint64_t now);
	/* a bit the CPU clocks out, at a time */
	void bit(bool level, uint64_t now);
	void state(core::StateRegistry *reg);

	/* its ready line, to the CPU's interrupt; the level it drives on the CPU's receive line */
	bool request;
	bool rxd;
	/* P20-P23 and P30-P33, as last sent; whether the CPU has sent either since power-on */
	std::array<uint8_t, KORG_WS_KSP_PORTS> port;
	bool port_sent;

private:
	static bool state_restored(void *user);

	uint32_t start_, gap_;
	int channels_;
	uint64_t due;
	bool running_;
	bool srdy_;
	uint8_t tx_, rx_, bits_, select_;
};

}

#endif
