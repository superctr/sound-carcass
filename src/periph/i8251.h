#ifndef SCEMU_I8251_H
#define SCEMU_I8251_H

#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* An 8251 USART (the SC-55's MB89251A, MIDI IN 2) from the receiving side: a whole byte
 * arrives at once, and the host sees the data and status registers, and RXRDY.  Its
 * transmitter is wired to nothing, so it only ever reports itself empty and ready. */

enum
{
	I8251_TXRDY = 0x01,
	I8251_RXRDY = 0x02,
	I8251_TXEMPTY = 0x04,
	I8251_PE = 0x08,
	I8251_OE = 0x10,
	I8251_FE = 0x20
};

class I8251
{
public:
	enum class Next
	{
		MODE,
		SYNC1,
		SYNC2,
		COMMAND
	};

	void reset();
	uint8_t read(int cd);
	void write(int cd, uint8_t data);
	/* a byte off the wire; lost while the receiver is disabled, and over one not yet read */
	void receive(uint8_t byte);
	bool rxrdy() const;
	void state(core::StateRegistry *reg);

	Next next;
	uint8_t mode;
	uint8_t command;
	uint8_t status;
	uint8_t rx_data;
};

}

#endif
