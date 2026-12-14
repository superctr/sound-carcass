#ifndef PERIPH_SC88_HLE_H
#define PERIPH_SC88_HLE_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* M38881 sub-CPU, high-level: MIDI IN A/B and the computer port into the IPC
 * window on /CS5, the panel matrix, MIDI OUT. */

constexpr int SC88_HLE_SOURCES = 3;
constexpr int SC88_HLE_MAX_EXCLUSIVE = 0x8a;
constexpr int SC88_HLE_SYSEX_MAX = SC88_HLE_MAX_EXCLUSIVE + 9;
constexpr int SC88_HLE_BLOCK_SIZE = 0x24;
constexpr int SC88_HLE_QUEUE_SIZE = 64;

/* one 31.25 us frame per frame() call */
constexpr int SC88_HLE_DELIVER_FRAMES = 1;
constexpr int SC88_HLE_BLOCK_RETRY_FRAMES = 3;
constexpr int SC88_HLE_BLOCK_TIMEOUT_FRAMES = 32;
constexpr int SC88_HLE_TX_BYTE_FRAMES = 10;
/* the unit of a pause packet, FF hi lo: 1 ms */
constexpr int SC88_HLE_PAUSE_UNIT_FRAMES = 32;
constexpr int SC88_HLE_SENSE_PERIOD_FRAMES = 1280;
constexpr int SC88_HLE_SENSE_PERIODS = 12;
constexpr int SC88_HLE_SENSE_OUT_FRAMES = 7680;
constexpr int SC88_HLE_LOST_ERROR = 0;
constexpr int SC88_HLE_LOST_SENSING = 1;
constexpr int SC88_HLE_LOST_QUEUE = 2;

class Sc88Hle
{
public:
	struct Message
	{
		uint8_t code, flags, d1, d2;
		uint8_t block_size;
		std::array<uint8_t, SC88_HLE_BLOCK_SIZE> block;
	};

	struct Source
	{
		uint8_t status;
		uint8_t data[2];
		uint8_t count;
		uint8_t sysex[SC88_HLE_SYSEX_MAX];
		uint16_t sysex_size;
		bool in_sysex;
	};

	void init(void (*on_irq)(void *user, bool state), void (*on_midi_out)(void *user, uint8_t byte), void *owner);
	void reset();
	/* Room for the messages one more byte can produce. */
	bool ready() const;
	/* /RST from the main CPU's P4-0 (SC-88VL); active low */
	void reset_w(bool state);
	uint8_t read(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	void midi_byte(int source, uint8_t byte);
	void midi_error(int source);
	void set_key(int row, int bit, bool down);
	void set_unpaced(bool on);
	void frame();
	void state(core::StateRegistry *reg);

	std::array<uint8_t, 0xd8> dpram;
	uint8_t ipcm[4];
	uint8_t ipcer[4];
	uint8_t flags[0x1b];
	uint8_t sem;
	uint8_t spcon;
	uint8_t pa, pa_dir, pb, pb_dir;
	bool int_state;
	bool in_reset;
	bool xg;   /* passes Yamaha exclusive on (SC-88Pro) */
	bool strobes_low;   /* the matrix row is selected by a low strobe (SC-880) */
	bool raw_45;   /* passes model 45H exclusive on unsorted, code EB (SC-880) */

	std::array<Source, SC88_HLE_SOURCES> src;
	Message queue[SC88_HLE_QUEUE_SIZE];
	uint8_t queue_head, queue_count;
	bool busy;
	uint32_t deliver_frames;
	uint32_t sem_wait_frames;
	uint32_t queue_drops;
	uint32_t sysex_drops;
	uint32_t block_drops;

	uint8_t tx_rd, tx_left, tx_end;
	bool tx_running;
	uint32_t tx_frames;
	uint8_t pause_need;
	uint16_t pause_count;
	bool unpaced;

	uint8_t sense_seen;
	uint8_t sense_left[SC88_HLE_SOURCES];
	uint16_t sense_phase;
	uint16_t sense_out_phase;
	uint8_t lost_pending;
	bool sense_out_on;

	uint8_t keys[4];

	void (*irq)(void *user, bool state);
	void (*midi_out)(void *user, uint8_t byte);
	/* whether the main CPU takes the interrupt yet; messages wait for it (nullptr: always) */
	bool (*listening)(void *user);
	void *user;
};

}

#endif
