#ifndef PERIPH_SC88_HLE_H
#define PERIPH_SC88_HLE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* M38881 sub-CPU, high-level: MIDI IN A/B and the computer port into the IPC
 * window on /CS5, the panel matrix, MIDI OUT. */

#define SC88_HLE_SOURCES 3
#define SC88_HLE_MAX_EXCLUSIVE 0x8a
#define SC88_HLE_SYSEX_MAX (SC88_HLE_MAX_EXCLUSIVE + 9)
#define SC88_HLE_BLOCK_SIZE 0x24
#define SC88_HLE_QUEUE_SIZE 64

/* one 31.25 us frame per sc88_hle_frame() call */
#define SC88_HLE_DELIVER_FRAMES 1
#define SC88_HLE_BLOCK_RETRY_FRAMES 3
#define SC88_HLE_BLOCK_TIMEOUT_FRAMES 32
#define SC88_HLE_TX_BYTE_FRAMES 10
/* the unit of a pause packet, FF hi lo: 1 ms */
#define SC88_HLE_PAUSE_UNIT_FRAMES 32
#define SC88_HLE_SENSE_PERIOD_FRAMES 1280
#define SC88_HLE_SENSE_PERIODS 12
#define SC88_HLE_SENSE_OUT_FRAMES 7680
#define SC88_HLE_LOST_ERROR 0
#define SC88_HLE_LOST_SENSING 1
#define SC88_HLE_LOST_QUEUE 2

typedef struct sub_message
{
	uint8_t code, flags, d1, d2;
	uint8_t block_size;
	uint8_t block[SC88_HLE_BLOCK_SIZE];
} sub_message_t;

typedef struct sub_source
{
	uint8_t status;
	uint8_t data[2];
	uint8_t count;
	uint8_t sysex[SC88_HLE_SYSEX_MAX];
	uint16_t sysex_size;
	bool in_sysex;
} sub_source_t;

typedef struct sc88_hle
{
	uint8_t dpram[0xd8];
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

	sub_source_t src[SC88_HLE_SOURCES];
	sub_message_t queue[SC88_HLE_QUEUE_SIZE];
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
	/* whether the main CPU takes the interrupt yet; messages wait for it (NULL: always) */
	bool (*listening)(void *user);
	void *user;
} sc88_hle_t;

void sc88_hle_init(sc88_hle_t *sub, void (*irq)(void *user, bool state), void (*midi_out)(void *user, uint8_t byte), void *user);
void sc88_hle_reset(sc88_hle_t *sub);
/* /RST from the main CPU's P4-0 (SC-88VL); active low */
/* Room for the messages one more byte can produce. */
bool sc88_hle_ready(const sc88_hle_t *sub);
void sc88_hle_reset_w(sc88_hle_t *sub, bool state);
uint8_t sc88_hle_read(sc88_hle_t *sub, uint32_t offset);
void sc88_hle_write(sc88_hle_t *sub, uint32_t offset, uint8_t data);
void sc88_hle_midi_byte(sc88_hle_t *sub, int source, uint8_t byte);
void sc88_hle_midi_error(sc88_hle_t *sub, int source);
void sc88_hle_set_key(sc88_hle_t *sub, int row, int bit, bool down);
void sc88_hle_set_unpaced(sc88_hle_t *sub, bool on);
void sc88_hle_frame(sc88_hle_t *sub);

struct state_registry;
void sc88_hle_state(sc88_hle_t *sub, struct state_registry *reg);

#endif
