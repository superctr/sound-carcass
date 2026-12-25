#ifndef SCEMU_USB_HOST_H
#define SCEMU_USB_HOST_H

#include <cstdint>
#include "scemu/scemu.h"
#include "periph/m66291.h"
#include "periph/usb_midi.h"

namespace scemu::periph
{

/* A USB host on the machine's USB port, as a computer is: the cable and Vbus, a function's attach seen on its pull-up,
 * the bus reset, enumeration (descriptors, the address, the configuration), and the mass storage class over its
 * bulk-only transport (SCSI's TEST UNIT READY, REQUEST SENSE, INQUIRY, READ CAPACITY, READ(10), WRITE(10), PREVENT
 * ALLOW MEDIUM REMOVAL, START STOP UNIT), or USB MIDI's event packets over a MIDI function's bulk pair (the class's
 * own or a maker's).  It runs in the machine's time: a full-speed bus of 12 Mbit/s, each
 * transaction costing its packets' bits, a start of frame each millisecond.  It is the host's to keep, not the
 * machine's: a state holds none of it, and a state loaded or a reset starts the link anew. */

class UsbHost
{
public:
	void init(M66291 *device, uint32_t sample_rate);
	//! The link from scratch, the cable as it was: after a reset of the machine or a state loaded.
	void restart();
	//! The cable in or out: a change of Vbus, or before the first frame after a reset, its level from power-on.
	void plug(bool in);
	bool plugged() const { return plugged_; }
	//! A frame of the machine's sample clock: the bus's share of it.
	void run_frame()
	{
		powering_up_ = false;
		if (plugged_)
			run();
	}
	const scemu_usb_function_t &function() const { return info_; }
	bool storage_read(uint64_t block, uint32_t count, void *data);
	bool storage_write(uint64_t block, uint32_t count, const void *data);
	bool storage_eject();
	scemu_usb_job_t job(uint32_t *blocks_done) const;
	void cancel() { cancel_ = true; }

	//! What a MIDI function sends: each event packet's MIDI bytes, on its cable.
	using MidiOut = void (*)(void *user, int cable, const uint8_t *bytes, size_t count);
	void set_midi_out(MidiOut fn, void *user)
	{
		midi_out_ = fn;
		midi_user_ = user;
	}
	//! A wire byte from the computer on `cable`, into event packets for a MIDI function; false, nothing taken, while
	//! the host's queue for it is full.  Without a MIDI function configured the byte is dropped.
	bool midi_write(int cable, uint8_t byte);
	//! The event packets waiting for the function.
	uint32_t midi_waiting() const { return midi_count_; }

private:
	enum class Link : uint8_t { OFF, POWERED, DEBOUNCE, RESET, ENUMERATE, READY };
	enum class Xfer : uint8_t { NONE, CONTROL, BULK_IN, BULK_OUT };
	enum class Result : uint8_t { RUNNING, OK, STALLED, FAILED };
	enum class Req : uint8_t { NONE, READ, WRITE, EJECT };

	void run();
	void disconnect();
	void wait(uint64_t bits);
	uint32_t transaction();
	uint32_t control_transaction();
	void finish(Result r);
	void control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length);
	void bulk(bool in, uint8_t *data_in, const uint8_t *data_out, uint32_t length);
	void command(const uint8_t *cdb, unsigned cdb_len, bool in, uint8_t *data_in, const uint8_t *data_out,
	             uint32_t length);
	void command_step();
	void procedure_step();
	void enumerate_step();
	void storage_step();
	void request_step();
	void poll_step();
	void idle();
	bool parse_config();
	void string_to(char *to, size_t size) const;
	void sense_command();
	void request_done(bool ok);
	void clear_halt(uint8_t ep_address);
	void midi_step();
	void midi_take(const uint8_t *data, uint32_t length);

	M66291 *dev_{};
	uint64_t rate_{};
	uint64_t frames_{}, now_{}, limit_{}, next_sof_{}, wait_until_{}, next_poll_{};
	uint16_t sof_number_{};
	bool plugged_{};
	/* no frame run since the chip's reset: the cable as it is then is the pin's level at power-on, no change */
	bool powering_up_{};
	uint32_t resets_seen_{};
	Link link_{};
	uint8_t addr_{}, mxps0_{8};

	/* the transfer under way */
	Xfer xfer_{};
	Result result_{};
	uint8_t xep_{};
	uint8_t xsetup_[8]{};
	int xstage_{};
	bool xtoggle_{};
	uint8_t *xin_{};
	const uint8_t *xout_{};
	uint32_t xlen_{}, xpos_{}, xfails_{};
	uint64_t xdeadline_{};
	bool toggle_in_{}, toggle_out_{};
	/* a transfer that a NAK ends, as a poll: USB MIDI's, asked again later */
	bool xpoll_{};

	/* the procedure: enumeration, the storage's start, a request */
	int step_{};
	uint8_t buf_[512]{};
	uint8_t config_[512]{};
	uint16_t config_len_{}, langid_{};
	uint8_t config_value_{}, interface_{}, ep_in_{}, ep_out_{};
	uint16_t bulk_mxps_{64};
	uint8_t string_index_[3]{};
	int tries_{};
	int string_at_{};

	/* the mass storage command under way */
	bool cmd_active_{};
	int cmd_step_{};
	uint8_t cbw_[31]{};
	uint8_t csw_[13]{};
	bool cmd_in_{};
	uint8_t *cmd_data_in_{};
	const uint8_t *cmd_data_out_{};
	uint32_t cmd_len_{}, cmd_tag_{};
	int cmd_status_{};
	int csw_tries_{};
	uint8_t sense_[18]{};

	/* the request the API made */
	Req req_{};
	scemu_usb_job_t job_{};
	uint64_t req_block_{};
	uint32_t req_count_{}, req_done_{}, req_chunk_{};
	uint8_t *req_in_{};
	const uint8_t *req_out_{};
	int req_tries_{};
	bool cancel_{};

	scemu_usb_function_t info_{};

	/* USB MIDI: the packets waiting for the function's OUT, the IN's next poll, what the function sent */
	static constexpr uint32_t MIDI_PACKETS = 256u;
	static constexpr int MIDI_CABLES = 16;
	UsbMidi midi_parse_[MIDI_CABLES]{};
	uint8_t midi_queue_[MIDI_PACKETS][4]{};
	uint32_t midi_head_{}, midi_count_{}, midi_sent_{};
	uint64_t midi_in_at_{}, midi_out_at_{};
	bool midi_last_out_{};
	uint8_t midi_buf_[64]{};
	MidiOut midi_out_{};
	void *midi_user_{};
};
}

#endif
