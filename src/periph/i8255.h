#ifndef SCEMU_I8255_H
#define SCEMU_I8255_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* Intel 8255 programmable peripheral interface, in mode 0: three 8-bit ports, A, B and C's two halves each in or out
 * by the mode word, and C's bits set and cleared one at a time.  A mode word clears the output latches; a port's
 * output pins float high while it is an input.  Modes 1 and 2 (the strobed handshakes) are not there. */

constexpr int I8255_PORTS = 3;

class I8255
{
public:
	enum { PORT_A, PORT_B, PORT_C };
	struct Pins
	{
		/* what a port's pins read; the levels it drives (an input's floating high), at each change */
		uint8_t (*in)(void *user, int port);
		void (*out)(void *user, int port, uint8_t data);
		void *user;
	};

	void init(const Pins &pins);
	/* every port an input */
	void reset();
	uint8_t read(int offset);
	void write(int offset, uint8_t data);
	void state(core::StateRegistry *reg);

	bool input(int port) const;
	uint8_t control;
	std::array<uint8_t, I8255_PORTS> output;

private:
	void set_mode(uint8_t data);
	void output_c();

	Pins pins_;
};

}

#endif
