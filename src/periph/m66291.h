#ifndef SCEMU_M66291_H
#define SCEMU_M66291_H

#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The Renesas (Mitsubishi) M66291 USB full-speed function controller:
 *   FIFO     endpoint 0 and six configurable endpoints (bulk, interrupt, isochronous), single or double buffered,
 *            single or continuous transfer
 *   ports    EP0, CPU and two DMA FIFO ports, 8 or 16 bits, either byte order
 *   control  the control transfer sequencer, SET_ADDRESS and SET_CONFIGURATION answered by itself where asked
 *   pins     INT0/INT1 (edge or level, either polarity), DREQ0/DREQ1; the general purpose pins P0-P6 are not modelled
 *
 * The CPU side is 16-bit registers by byte offset (read, write, with a mask of the bytes taken).  The USB side is one
 * transaction at a time as a host issues it (bus, sof, setup, out, in), each answered as a function answers. */

constexpr unsigned M66291_ENDPOINTS = 7u;
constexpr unsigned M66291_BUFFER = 2048u;
constexpr unsigned M66291_REGISTERS = 0x80u;

class M66291
{
public:
	//! A function's answer to a transaction.
	enum Answer : uint8_t
	{
		ACK,
		NAK,
		STALL,
		NONE,     //!< no answer: not on the bus, not its address, or the bus idle
		DATA0,
		DATA1
	};

	//! The bus as the host drives it.
	enum BusOp : uint8_t
	{
		VBUS_OFF,
		VBUS_ON,
		RESET,
		SUSPEND,
		RESUME
	};

	struct Ep
	{
		uint8_t idx;
		bool in, valid, dbl, cont, nulmd, octl;
		uint16_t mxps, cap;
		bool seq, ival, sie_full, zlp_pending;
		uint16_t rd, sie_pos, trn;
		uint16_t cpu_len, sie_len, acc_len;
		uint8_t cpu[M66291_BUFFER], sie[M66291_BUFFER], acc[M66291_BUFFER];
	};

	void init(void (*int_pin)(void *user, int pin, bool level), void (*dreq_pin)(void *user, int pin, bool level),
	          void *user);
	void reset();
	uint16_t read(unsigned offset, uint16_t mask = 0xffff);
	void write(unsigned offset, uint16_t data, uint16_t mask = 0xffff);
	//! An INT pin's pulse in edge mode, ended: the board calls it a microsecond or more after it began.
	void pulse_end();
	bool pulsing() const { return pin_pulsing[0] || pin_pulsing[1]; }
	void state(core::StateRegistry *reg);

	//! Whether the function is on the bus: the SIE running with its D+ pull-up on, and Vbus there.
	bool connected() const { return sie_active() && vbus; }
	//! The Vbus pin as it stands with no change seen: a cable in or out at power-on.
	void vbus_level(bool high);
	Answer bus(BusOp op);
	Answer sof(uint16_t frame_number);
	Answer setup(uint8_t addr, uint8_t ep, const uint8_t packet[8]);
	Answer out(uint8_t addr, uint8_t ep, bool data1, const uint8_t *data, unsigned len);
	//! An IN token: DATA0 or DATA1 with up to `max` bytes in `data` and their count in `*len`.
	Answer in(uint8_t addr, uint8_t ep, uint8_t *data, unsigned max, unsigned *len);

	uint16_t enable, isoc, sof_cnt, pol;
	uint16_t en[4];
	uint16_t frame;
	bool vbus, vbus_int, resm, sofr, dvst, ctrt;
	uint32_t resets;
	uint8_t dvsq;
	bool suspended, valid;
	uint8_t ctsq, rdy, nrdy, emp, usb_addr;
	uint8_t setup_packet[8];
	uint16_t ctrl, ep0_mxps, auto_resp_on, ep0_sdln;
	uint16_t sel[4];
	uint8_t ep0_pid;
	bool ccpl, data_acked, req_in;
	uint16_t trn_cmp[2];
	bool tren[2];
	uint16_t port_cntl, port_data, iadj;
	uint16_t cfg0[M66291_ENDPOINTS], cfg1[M66291_ENDPOINTS];
	bool pin_active[2], pin_pulsing[2], dreq_active[2];
	bool auto_resp;
	Ep ep[M66291_ENDPOINTS];
	Ep e0o, e0i;
	void (*int_pin_)(void *user, int pin, bool level);
	void (*dreq_pin_)(void *user, int pin, bool level);
	void *user_;

private:
	bool sie_active() const;
	bool pin_pending(int pin) const;
	uint8_t pid(const Ep &e) const;
	void reset_buffers();
	void reset_soft();
	void config_ep(int n);
	void config_ep0();
	Ep *port_ep(int port);
	uint16_t status0() const;
	void set_rdy(int idx, bool state);
	void set_nrdy(int idx);
	void set_emp(int idx);
	void update_irq(bool cleared = false);
	void drive_int(int pin, bool active);
	void update_dreq();
	void set_dvst(uint16_t cause);
	void set_ctrt(uint16_t cause);
	void ival_set(Ep &e, bool state);
	void complete_write(Ep &e);
	void tx_complete(Ep &e);
	void rx_store(Ep &e, const uint8_t *data, unsigned len);
	void read_done(Ep &e);
	void bclr(Ep &e);
	void write_byte(Ep &e, uint8_t data);
	uint8_t read_byte(Ep &e);
	uint16_t fifo_read(int port, uint16_t mask);
	void fifo_write(int port, uint16_t data, uint16_t mask);
	uint16_t fifo_control_r(int port);
	void fifo_control_w(int port, uint16_t data);
	uint16_t data_length(const Ep *e, bool countdown) const;
	uint16_t peek(unsigned reg);
	Answer ep0_in(uint8_t *data, unsigned max, unsigned *len, bool *data1);
	Answer ep0_out(const uint8_t *data, unsigned len);
	Answer generic_in(Ep &e, uint8_t *data, unsigned max, unsigned *len, bool *data1);
	Answer generic_out(Ep &e, const uint8_t *data, unsigned len, bool pid1);
	void status_complete();
	void seq_error();
	bool is_request(uint8_t type, uint8_t request) const;
	bool addressed(uint8_t addr, uint8_t ep) const;
	static void clear(Ep &e);
};
}

#endif
