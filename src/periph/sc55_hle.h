#ifndef PERIPH_SC55_HLE_H
#define PERIPH_SC55_HLE_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* M37409M2 sub-CPU, high-level: MIDI IN 1 and 2 and the computer port into
 * the dual-port window the main CPU sees at 0EC00-0ECFF, the front panel
 * matrix through the port passthrough, and MIDI OUT off its own UART.  The
 * main CPU never sees a byte stream: the sub parses each input into whole
 * messages and hands them over one byte at a time, and every dual-port byte
 * carries an access flag that is the real handshake. */

constexpr int SC55_HLE_DPRAM_SIZE = 0xc0;
#define SC55_HLE_FLAG_BYTES (SC55_HLE_DPRAM_SIZE / 8)

/* the three inputs, in the order the sub's UARTs carry them */
enum { SC55_HLE_MIDI1 = 0, SC55_HLE_MIDI2 = 1, SC55_HLE_COMPUTER = 2 };
constexpr int SC55_HLE_SOURCES = 3;

/* the two byte channels the main CPU reads, EC20 and EC21 */
constexpr int SC55_HLE_CHANNELS = 2;
constexpr int SC55_HLE_FIFO_SIZE = 256;

/* the sub's software transmit queue behind the UART */
constexpr int SC55_HLE_TX_SIZE = 64;

/* the transmit block the main CPU fills, EC00-EC0F */
constexpr int SC55_HLE_TX_BLOCK = 16;

class Sc55Hle
{
public:
	/* one message being assembled, with the running status it was assembled under */
	struct Source
	{
		uint8_t status;      /* running status */
		uint8_t data[2];
		uint8_t count;
		uint8_t sense;       /* the 500 ms watchdog in 10 ms ticks; 0 = disarmed */
	};

	/* a byte channel: what the parser and the delivery filter have left to deposit */
	struct Channel
	{
		std::array<uint8_t, SC55_HLE_FIFO_SIZE> fifo;
		uint16_t head, count;
		uint8_t last_status;  /* the filter's memory; 0 = none */
	};

	/* `rate` is the board's frame rate, which sets the 10 ms tick and the byte time */
	void init(uint32_t rate, void (*on_attention)(void *user), void (*on_midi_out)(void *user, uint8_t byte), void *owner);
	void reset();
	/* the window at 0EC00-0ECFF, offset 00-FF, from the main CPU's side */
	uint8_t read(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	/* room for the messages one more byte on that input can produce */
	bool ready(int source) const;
	void midi_byte(int source, uint8_t byte);
	/* the matrix, and the three LEDs on the same port: bit 0 ALL, 1 MUTE, 2 STANDBY */
	void set_key(int row, int bit, bool down);
	uint8_t leds() const;
	void frame();
	void state(core::StateRegistry *reg);

	std::array<uint8_t, SC55_HLE_DPRAM_SIZE> dpram;
	uint8_t flags[SC55_HLE_FLAG_BYTES];
	uint8_t reason;       /* ECF8 read side */
	uint8_t sem;          /* ECFF, bit 7 = the sub is idle and ECB9 is free */
	uint8_t p0, p0_dir;   /* ECF6 and ECF7 */
	uint8_t keys[4];      /* the matrix columns per row, active low */
	bool started;

	Source src[SC55_HLE_SOURCES];
	std::array<Channel, SC55_HLE_CHANNELS> ch;

	std::array<uint8_t, SC55_HLE_TX_SIZE> tx;
	uint8_t tx_head, tx_count;
	uint8_t tx_status;    /* running status on the way out */
	uint32_t tx_frames;   /* until the transmitter takes the next byte */

	uint32_t boot_frames; /* the 2.4 ms the sub takes to come up, before which it answers as cleared */
	uint32_t tick_frames; /* until the next 10 ms tick */
	uint32_t tick_reload, tx_reload, boot_reload;
	uint32_t command_frames; /* until the sub's handler reads the command the doorbell rang for */
	uint32_t command_reload, walk_start_reload, walk_byte_reload;
	bool walking;         /* reading the transmit block, one byte a step */
	uint8_t walk_index;
	uint32_t walk_frames; /* until the walk's next step */
	uint8_t sense_div;    /* the 25-tick divider under the 250 ms generator */
	bool sensing;
	bool sense_out_on;

	void (*attention)(void *user);
	void (*midi_out)(void *user, uint8_t byte);
	void *user;
};

}

#endif
