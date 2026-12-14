#ifndef SCEMU_CS8427_H
#define SCEMU_CS8427_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The Cirrus Logic CS8427, a digital audio transceiver, as its control port in SPI mode sees it: chip select, clock
 * and data in, the chip address 0010000 with the write or read bit, a memory address pointer (bit 7 auto-increment),
 * then data, and for a read a second select with the read address and the data out on CDOUT.  The registers hold what
 * was written; the reads that answer are the receiver errors (UNLOCK from the board's lock, as the error mask lets it
 * show) and the receiver channel status.  The channel status buffers, the interrupts and the serial formats are not
 * modelled.  The board asks how the data flows: whether the AES3 receiver feeds the serial audio output port. */

constexpr int CS8427_REGISTERS = 128;

class Cs8427
{
public:
	void reset();
	/* the control port's pins as the host drives them: chip select (low selects), CCLK, CDIN */
	void pins(bool cs, bool cclk, bool cdin);
	/* the CDOUT pin's level */
	bool cdout_level() const;
	/* whether the receiver's PLL is locked to an AES3 signal */
	void set_lock(bool lock);
	/* the part running with the AES3 receiver's data on the serial audio output port, the port not muted */
	bool receiver_out() const;
	void state(core::StateRegistry *reg);

	std::array<uint8_t, CS8427_REGISTERS> regs;
	uint8_t map;
	uint8_t shift, bits, bytes;
	uint8_t out, out_bits;
	bool selected, clock, ignore, reading, cdout;
	bool locked;
};

}

#endif
