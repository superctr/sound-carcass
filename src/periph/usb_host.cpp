#include <algorithm>
#include <cstring>
#include "periph/usb_host.h"

namespace scemu::periph
{

constexpr uint64_t BUS_BITS = 12000000u;
constexpr uint64_t MS = BUS_BITS / 1000u;

/* a transaction's bits: token, data packet and handshake, with a turnaround between each */
constexpr uint32_t TOKEN = 35u;
constexpr uint32_t HANDSHAKE = 19u;
constexpr uint32_t TURN = 8u;
constexpr uint32_t data_bits(unsigned n) { return 35u + 8u * n; }
constexpr uint32_t SOF_BITS = TOKEN + TURN;
constexpr uint32_t NO_DATA = TOKEN + TURN + HANDSHAKE + TURN;
constexpr uint32_t with_data(unsigned n) { return TOKEN + TURN + data_bits(n) + TURN + HANDSHAKE + TURN; }

constexpr uint64_t DEBOUNCE_BITS = 100 * MS;
constexpr uint64_t RESET_BITS = 20 * MS;
constexpr uint64_t SET_ADDRESS_BITS = 2 * MS;
constexpr uint64_t CONTROL_TIMEOUT = 5000 * MS;
constexpr uint64_t BULK_TIMEOUT = 20000 * MS;
constexpr uint64_t RETRY_BITS = 1 * MS;
constexpr uint64_t NOT_READY_BITS = 100 * MS;
constexpr int NOT_READY_TRIES = 600;
constexpr int REQUEST_TRIES = 3;
constexpr int ENUMERATE_TRIES = 3;
constexpr unsigned MAX_FAILS = 3u;
constexpr uint32_t CHUNK_BLOCKS = 128u;

constexpr int STEP_STORAGE = 100;
constexpr int STEP_REQUEST = 200;
constexpr int STEP_EJECT = 210;
constexpr int STEP_POLL = 300;
constexpr int STEP_IDLE = 1000;
constexpr int STEP_MIDI_OUT = 1100;
constexpr int STEP_MIDI_IN = 1110;
constexpr uint64_t POLL_BITS = 1000 * MS;

constexpr uint16_t ROLAND = 0x0582;

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

void UsbHost::init(M66291 *device, uint32_t sample_rate)
{
	dev_ = device;
	rate_ = sample_rate;
	plugged_ = false;
	restart();
}

void UsbHost::restart()
{
	frames_ = now_ = limit_ = next_sof_ = wait_until_ = 0;
	disconnect();
	if (!dev_)
		return;
	powering_up_ = dev_->resets != resets_seen_;
	resets_seen_ = dev_->resets;
	if (powering_up_)
		dev_->vbus_level(plugged_);
	else
		dev_->bus(plugged_ ? M66291::VBUS_ON : M66291::VBUS_OFF);
}

void UsbHost::plug(bool in)
{
	if (in == plugged_)
		return;
	plugged_ = in;
	disconnect();
	if (powering_up_)
		dev_->vbus_level(in);
	else
		dev_->bus(in ? M66291::VBUS_ON : M66291::VBUS_OFF);
}

void UsbHost::disconnect()
{
	link_ = plugged_ ? Link::POWERED : Link::OFF;
	xfer_ = Xfer::NONE;
	cmd_active_ = false;
	wait_until_ = 0;
	addr_ = 0;
	mxps0_ = 8;
	toggle_in_ = toggle_out_ = false;
	step_ = 0;
	info_ = scemu_usb_function_t{};
	xpoll_ = false;
	for (UsbMidi &p : midi_parse_)
		p = UsbMidi{};
	midi_head_ = midi_count_ = midi_sent_ = 0;
	midi_in_at_ = midi_out_at_ = 0;
	midi_last_out_ = false;
	if (job_ == SCEMU_USB_BUSY)
		job_ = SCEMU_USB_FAILED;
	req_ = Req::NONE;
}

void UsbHost::wait(uint64_t bits)
{
	wait_until_ = now_ + bits;
}

/* ---------------------------------------------------------------- the bus's time */

void UsbHost::run()
{
	frames_++;
	limit_ = frames_ * BUS_BITS / rate_;
	const bool connected = dev_->connected();
	if (link_ >= Link::DEBOUNCE && !connected)
		disconnect();
	if (link_ == Link::POWERED && connected)
	{
		link_ = Link::DEBOUNCE;
		wait(DEBOUNCE_BITS);
	}
	while (now_ < limit_)
	{
		const bool sofs = link_ >= Link::RESET;
		if (sofs && now_ >= next_sof_)
		{
			dev_->sof(sof_number_);
			sof_number_ = (sof_number_ + 1) & 0x7ff;
			now_ += SOF_BITS;
			next_sof_ += MS;
			continue;
		}
		if (wait_until_ > now_)
		{
			now_ = std::min(wait_until_, sofs ? std::min(limit_, next_sof_) : limit_);
			continue;
		}
		switch (link_)
		{
		case Link::OFF:
		case Link::POWERED:
			now_ = limit_;
			break;

		case Link::DEBOUNCE:
			if (dev_->bus(M66291::RESET) != M66291::ACK)
			{
				link_ = Link::POWERED;
				break;
			}
			link_ = Link::RESET;
			next_sof_ = now_ + RESET_BITS;
			wait(RESET_BITS);
			break;

		case Link::RESET:
			link_ = Link::ENUMERATE;
			step_ = 0;
			tries_ = 0;
			break;

		case Link::ENUMERATE:
		case Link::READY:
			if (xfer_ != Xfer::NONE)
				now_ += transaction();
			else if (cmd_active_)
				command_step();
			else
			{
				const int before = step_;
				procedure_step();
				if (xfer_ == Xfer::NONE && !cmd_active_ && wait_until_ <= now_ && step_ == before)
					now_ = std::min(limit_, next_sof_);
			}
			break;
		}
	}
}

/* ---------------------------------------------------------------- transactions */

void UsbHost::finish(Result r)
{
	result_ = r;
	xfer_ = Xfer::NONE;
}

void UsbHost::control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length)
{
	const uint8_t s[8] = { type, request, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index, (uint8_t)(index >> 8),
	                       (uint8_t)length, (uint8_t)(length >> 8) };
	memcpy(xsetup_, s, 8);
	xfer_ = Xfer::CONTROL;
	result_ = Result::RUNNING;
	xstage_ = 0;
	xin_ = buf_;
	xout_ = nullptr;
	xlen_ = std::min<uint32_t>(length, sizeof(buf_));
	xpos_ = xfails_ = 0;
	xdeadline_ = now_ + CONTROL_TIMEOUT;
}

void UsbHost::bulk(bool in, uint8_t *data_in, const uint8_t *data_out, uint32_t length)
{
	xfer_ = in ? Xfer::BULK_IN : Xfer::BULK_OUT;
	result_ = Result::RUNNING;
	xpoll_ = false;
	xep_ = in ? ep_in_ : ep_out_;
	xin_ = data_in;
	xout_ = data_out;
	xlen_ = length;
	xpos_ = xfails_ = 0;
	xdeadline_ = now_ + BULK_TIMEOUT;
}

uint32_t UsbHost::control_transaction()
{
	uint8_t packet[1024];
	unsigned n = 0;
	const bool data_in = (xsetup_[0] & 0x80) && xlen_;
	M66291::Answer a;
	uint32_t cost;
	switch (xstage_)
	{
	case 0:
		a = dev_->setup(addr_, 0, xsetup_);
		cost = with_data(8);
		if (a == M66291::ACK)
		{
			xstage_ = xlen_ ? 1 : 2;
			xtoggle_ = true;
			xpos_ = 0;
		}
		else if (++xfails_ > MAX_FAILS)
			finish(Result::FAILED);
		else
			wait(RETRY_BITS);
		return cost;

	case 1:
		if (data_in)
		{
			a = dev_->in(addr_, 0, packet, sizeof(packet), &n);
			if (a == M66291::DATA0 || a == M66291::DATA1)
			{
				if ((a == M66291::DATA1) == xtoggle_)
				{
					const unsigned take = std::min(n, xlen_ - xpos_);
					memcpy(xin_ + xpos_, packet, take);
					xpos_ += take;
					xtoggle_ = !xtoggle_;
					if (n < mxps0_ || xpos_ >= xlen_)
						xstage_ = 2;
				}
				return with_data(n);
			}
		}
		else
		{
			n = std::min<unsigned>(mxps0_, xlen_ - xpos_);
			a = dev_->out(addr_, 0, xtoggle_, xout_ + xpos_, n);
			if (a == M66291::ACK)
			{
				xpos_ += n;
				xtoggle_ = !xtoggle_;
				if (xpos_ >= xlen_)
					xstage_ = 2;
				return with_data(n);
			}
		}
		break;

	default:
		if (data_in)
		{
			a = dev_->out(addr_, 0, true, nullptr, 0);
			if (a == M66291::ACK)
			{
				finish(Result::OK);
				return with_data(0);
			}
		}
		else
		{
			a = dev_->in(addr_, 0, packet, sizeof(packet), &n);
			if (a == M66291::DATA0 || a == M66291::DATA1)
			{
				finish(Result::OK);
				return with_data(n);
			}
		}
		break;
	}
	if (a == M66291::STALL)
		finish(Result::STALLED);
	else if (a == M66291::NONE && ++xfails_ > MAX_FAILS)
		finish(Result::FAILED);
	return NO_DATA;
}

uint32_t UsbHost::transaction()
{
	if (now_ > xdeadline_)
	{
		finish(Result::FAILED);
		return 0;
	}
	if (xfer_ == Xfer::CONTROL)
		return control_transaction();
	M66291::Answer a;
	uint8_t packet[1024];
	unsigned n = 0;
	if (xfer_ == Xfer::BULK_OUT)
	{
		n = std::min<unsigned>(bulk_mxps_, xlen_ - xpos_);
		a = dev_->out(addr_, xep_, toggle_out_, xout_ + xpos_, n);
		if (a == M66291::ACK)
		{
			xpos_ += n;
			toggle_out_ = !toggle_out_;
			if (xpos_ >= xlen_)
				finish(Result::OK);
			return with_data(n);
		}
	}
	else
	{
		a = dev_->in(addr_, xep_, packet, sizeof(packet), &n);
		if (a == M66291::DATA0 || a == M66291::DATA1)
		{
			if ((a == M66291::DATA1) == toggle_in_)
			{
				const unsigned take = std::min(n, xlen_ - xpos_);
				memcpy(xin_ + xpos_, packet, take);
				xpos_ += take;
				toggle_in_ = !toggle_in_;
				if (n < bulk_mxps_ || xpos_ >= xlen_)
					finish(Result::OK);
			}
			return with_data(n);
		}
	}
	if (a == M66291::STALL)
		finish(Result::STALLED);
	else if (a == M66291::NAK && xpoll_)
		finish(Result::OK);
	else if (a == M66291::NONE && ++xfails_ > MAX_FAILS)
		finish(Result::FAILED);
	return NO_DATA;
}

/* ---------------------------------------------------------------- mass storage's bulk-only transport */

void UsbHost::clear_halt(uint8_t ep_address)
{
	control(0x02, 1, 0, ep_address, 0);
	if (ep_address & 0x80)
		toggle_in_ = false;
	else
		toggle_out_ = false;
}

void UsbHost::command(const uint8_t *cdb, unsigned cdb_len, bool in, uint8_t *data_in, const uint8_t *data_out,
                      uint32_t length)
{
	memset(cbw_, 0, sizeof(cbw_));
	memcpy(cbw_, "USBC", 4);
	put_le32(cbw_ + 4, ++cmd_tag_);
	put_le32(cbw_ + 8, length);
	cbw_[12] = in ? 0x80 : 0x00;
	cbw_[14] = (uint8_t)cdb_len;
	memcpy(cbw_ + 15, cdb, cdb_len);
	cmd_in_ = in;
	cmd_data_in_ = data_in;
	cmd_data_out_ = data_out;
	cmd_len_ = length;
	cmd_status_ = -1;
	cmd_step_ = 0;
	csw_tries_ = 0;
	cmd_active_ = true;
}

void UsbHost::command_step()
{
	switch (cmd_step_)
	{
	case 0:
		bulk(false, nullptr, cbw_, sizeof(cbw_));
		cmd_step_ = 1;
		return;

	case 1:
		if (result_ != Result::OK)
		{
			cmd_step_ = 10;
			return;
		}
		if (!cmd_len_)
		{
			cmd_step_ = 3;
			return;
		}
		bulk(cmd_in_, cmd_data_in_, cmd_data_out_, cmd_len_);
		cmd_step_ = 2;
		return;

	case 2:
		if (result_ == Result::FAILED)
		{
			cmd_step_ = 10;
			return;
		}
		cmd_step_ = 3;
		if (result_ == Result::STALLED)
			clear_halt(cmd_in_ ? (uint8_t)(0x80 | ep_in_) : ep_out_);
		return;

	case 3:
		bulk(true, csw_, nullptr, sizeof(csw_));
		cmd_step_ = 4;
		return;

	case 4:
		if (result_ == Result::STALLED && !csw_tries_)
		{
			csw_tries_ = 1;
			clear_halt((uint8_t)(0x80 | ep_in_));
			cmd_step_ = 3;
			return;
		}
		if (result_ == Result::OK && xpos_ == sizeof(csw_) && !memcmp(csw_, "USBS", 4)
		    && !memcmp(csw_ + 4, cbw_ + 4, 4) && csw_[12] < 2)
		{
			cmd_status_ = csw_[12];
			cmd_active_ = false;
			return;
		}
		cmd_step_ = 10;
		return;

	case 10:
		control(0x21, 0xff, 0, interface_, 0);
		cmd_step_ = 11;
		return;

	case 11:
		clear_halt((uint8_t)(0x80 | ep_in_));
		cmd_step_ = 12;
		return;

	case 12:
		clear_halt(ep_out_);
		cmd_step_ = 13;
		return;

	default:
		cmd_status_ = -1;
		cmd_active_ = false;
		return;
	}
}

void UsbHost::sense_command()
{
	static const uint8_t cdb[6] = { 0x03, 0, 0, 0, sizeof(sense_), 0 };
	memset(sense_, 0, sizeof(sense_));
	command(cdb, sizeof(cdb), true, sense_, nullptr, sizeof(sense_));
}

/* ---------------------------------------------------------------- enumeration */

void UsbHost::string_to(char *to, size_t size) const
{
	size_t k = 0;
	const unsigned len = std::min<unsigned>(xpos_, buf_[0]);
	for (unsigned i = 2; i + 1 < len && k + 1 < size; i += 2)
	{
		const unsigned c = buf_[i] | buf_[i + 1] << 8;
		to[k++] = c >= 0x20 && c < 0x7f ? (char)c : '?';
	}
	to[k] = 0;
}

bool UsbHost::parse_config()
{
	int found = 0;
	int klass = -1, subclass = -1, alt = 0, number = 0;
	uint8_t in = 0, out = 0;
	uint16_t mxps = 64;
	int best = 0;
	auto rank = [&](int c, int s) {
		if (c == 8)
			return 3;
		if (c == 1 && s == 3)
			return 2;
		if (c == 0xff && info_.vendor == ROLAND)
			return 2;
		return 1;
	};
	auto close = [&]() {
		if (klass < 0 || alt || !in || !out)
			return;
		const int r = rank(klass, subclass);
		if (r > best)
		{
			best = r;
			interface_ = (uint8_t)number;
			ep_in_ = in;
			ep_out_ = out;
			bulk_mxps_ = mxps;
			found = r;
		}
	};
	for (unsigned i = 0; i + 2 <= config_len_ && config_[i] >= 2; i += config_[i])
	{
		const uint8_t *d = config_ + i;
		if (d[1] == 4 && d[0] >= 9)
		{
			close();
			number = d[2];
			alt = d[3];
			klass = d[5];
			subclass = d[6];
			in = out = 0;
		}
		else if (d[1] == 5 && d[0] >= 7 && (d[3] & 3) == 2)
		{
			if (d[2] & 0x80)
				in = in ? in : (uint8_t)(d[2] & 0xf);
			else
				out = out ? out : (uint8_t)(d[2] & 0xf);
			mxps = (uint16_t)(d[4] | d[5] << 8);
		}
	}
	close();
	info_.kind = found == 3 ? SCEMU_USB_STORAGE : found == 2 ? SCEMU_USB_MIDI : SCEMU_USB_OTHER;
	return found != 0;
}

void UsbHost::enumerate_step()
{
	switch (step_)
	{
	case 0:
		addr_ = 0;
		control(0x80, 6, 0x0100, 0, 8);
		step_ = 1;
		return;

	case 1:
		if (result_ != Result::OK || xpos_ < 8)
			break;
		mxps0_ = buf_[7] == 8 || buf_[7] == 16 || buf_[7] == 32 || buf_[7] == 64 ? buf_[7] : 8;
		control(0x00, 5, 1, 0, 0);
		step_ = 2;
		return;

	case 2:
		if (result_ != Result::OK)
			break;
		addr_ = 1;
		wait(SET_ADDRESS_BITS);
		step_ = 3;
		return;

	case 3:
		control(0x80, 6, 0x0100, 0, 18);
		step_ = 4;
		return;

	case 4:
		if (result_ != Result::OK || xpos_ < 18)
			break;
		info_.vendor = (uint16_t)(buf_[8] | buf_[9] << 8);
		info_.product = (uint16_t)(buf_[10] | buf_[11] << 8);
		info_.release = (uint16_t)(buf_[12] | buf_[13] << 8);
		string_index_[0] = buf_[14];
		string_index_[1] = buf_[15];
		string_index_[2] = buf_[16];
		control(0x80, 6, 0x0200, 0, 9);
		step_ = 5;
		return;

	case 5:
		if (result_ != Result::OK || xpos_ < 9)
			break;
		control(0x80, 6, 0x0200, 0, std::min<uint16_t>((uint16_t)(buf_[2] | buf_[3] << 8), sizeof(config_)));
		step_ = 6;
		return;

	case 6:
		if (result_ != Result::OK || xpos_ < 9)
			break;
		memcpy(config_, buf_, xpos_);
		config_len_ = (uint16_t)xpos_;
		config_value_ = config_[5];
		control(0x80, 6, 0x0300, 0, 255);
		step_ = 7;
		return;

	case 7:
		langid_ = result_ == Result::OK && xpos_ >= 4 ? (uint16_t)(buf_[2] | buf_[3] << 8) : 0x0409;
		string_at_ = 0;
		step_ = 8;
		[[fallthrough]];
	case 8:
		while (string_at_ < 3 && !string_index_[string_at_])
			string_at_++;
		if (string_at_ < 3)
		{
			control(0x80, 6, (uint16_t)(0x0300 | string_index_[string_at_]), langid_, 255);
			step_ = 9;
			return;
		}
		control(0x00, 9, config_value_, 0, 0);
		step_ = 10;
		return;

	case 9:
		if (result_ == Result::OK)
		{
			char *to[3] = { info_.manufacturer, info_.name, info_.serial };
			string_to(to[string_at_], sizeof(info_.name));
		}
		string_at_++;
		step_ = 8;
		return;

	case 10:
	{
		if (result_ != Result::OK)
			break;
		parse_config();
		link_ = Link::READY;
		toggle_in_ = toggle_out_ = false;
		job_ = SCEMU_USB_IDLE;
		step_ = info_.kind == SCEMU_USB_STORAGE ? STEP_STORAGE : STEP_IDLE;
		return;
	}
	}
	if (++tries_ >= ENUMERATE_TRIES)
	{
		link_ = Link::POWERED;
		return;
	}
	wait(10 * MS);
	step_ = 0;
}

/* ---------------------------------------------------------------- the storage's start and requests */

void UsbHost::storage_step()
{
	static const uint8_t INQUIRY[6] = { 0x12, 0, 0, 0, 36, 0 };
	static const uint8_t TEST_UNIT_READY[6] = { 0 };
	static const uint8_t READ_CAPACITY[10] = { 0x25 };
	switch (step_)
	{
	case STEP_STORAGE:
		control(0xa1, 0xfe, 0, interface_, 1);
		step_ = STEP_STORAGE + 1;
		return;

	case STEP_STORAGE + 1:
		memset(buf_, 0, 36);
		command(INQUIRY, sizeof(INQUIRY), true, buf_, nullptr, 36);
		step_ = STEP_STORAGE + 2;
		return;

	case STEP_STORAGE + 2:
		if (cmd_status_ == 0)
		{
			info_.removable = (buf_[1] & 0x80) != 0;
			for (int i = 0; i < 28; i++)
				info_.inquiry[i] = buf_[8 + i] >= 0x20 && buf_[8 + i] < 0x7f ? (char)buf_[8 + i] : ' ';
			info_.inquiry[28] = 0;
		}
		tries_ = 0;
		step_ = STEP_STORAGE + 6;
		[[fallthrough]];
	case STEP_STORAGE + 6:
		command(TEST_UNIT_READY, sizeof(TEST_UNIT_READY), false, nullptr, nullptr, 0);
		step_ = STEP_STORAGE + 3;
		return;

	case STEP_STORAGE + 3:
		if (cmd_status_ == 0)
		{
			memset(buf_, 0, 8);
			command(READ_CAPACITY, sizeof(READ_CAPACITY), true, buf_, nullptr, 8);
			step_ = STEP_STORAGE + 5;
			return;
		}
		sense_command();
		step_ = STEP_STORAGE + 4;
		return;

	case STEP_STORAGE + 4:
		info_.sense = (uint32_t)(sense_[2] & 15) << 16 | sense_[12] << 8 | sense_[13];
		if (++tries_ > NOT_READY_TRIES)
		{
			idle();
			return;
		}
		wait(NOT_READY_BITS);
		step_ = STEP_STORAGE + 6;
		return;

	case STEP_STORAGE + 5:
		if (cmd_status_ == 0)
		{
			info_.blocks = (uint64_t)be32(buf_) + 1;
			info_.block_size = be32(buf_ + 4);
			info_.ready = info_.block_size != 0;
			idle();
			return;
		}
		sense_command();
		step_ = STEP_STORAGE + 4;
		return;
	}
}

void UsbHost::request_done(bool ok)
{
	job_ = ok ? SCEMU_USB_DONE : SCEMU_USB_FAILED;
	req_ = Req::NONE;
	idle();
}

void UsbHost::idle()
{
	step_ = STEP_IDLE;
	next_poll_ = now_ + POLL_BITS;
}

/* a removable medium's state, asked each second as a computer asks it: lent again after an eject, or taken back */
void UsbHost::poll_step()
{
	static const uint8_t TEST_UNIT_READY[6] = { 0 };
	static const uint8_t READ_CAPACITY[10] = { 0x25 };
	switch (step_)
	{
	case STEP_POLL:
		command(TEST_UNIT_READY, sizeof(TEST_UNIT_READY), false, nullptr, nullptr, 0);
		step_ = STEP_POLL + 1;
		return;

	case STEP_POLL + 1:
		if (cmd_status_ == 0 && info_.ready)
			break;
		if (cmd_status_ == 0)
		{
			memset(buf_, 0, 8);
			command(READ_CAPACITY, sizeof(READ_CAPACITY), true, buf_, nullptr, 8);
			step_ = STEP_POLL + 2;
			return;
		}
		sense_command();
		step_ = STEP_POLL + 3;
		return;

	case STEP_POLL + 2:
		if (cmd_status_ == 0)
		{
			info_.blocks = (uint64_t)be32(buf_) + 1;
			info_.block_size = be32(buf_ + 4);
			info_.ready = info_.block_size != 0;
			break;
		}
		sense_command();
		step_ = STEP_POLL + 3;
		return;

	case STEP_POLL + 3:
		info_.sense = (uint32_t)(sense_[2] & 15) << 16 | sense_[12] << 8 | sense_[13];
		info_.ready = false;
		break;
	}
	idle();
}

void UsbHost::request_step()
{
	static const uint8_t ALLOW[6] = { 0x1e, 0, 0, 0, 0, 0 };
	static const uint8_t EJECT[6] = { 0x1b, 0, 0, 0, 0x02, 0 };
	switch (step_)
	{
	case STEP_REQUEST:
	{
		if (cancel_ || req_done_ >= req_count_)
		{
			request_done(!cancel_);
			return;
		}
		req_chunk_ = std::min(CHUNK_BLOCKS, req_count_ - req_done_);
		const uint64_t lba = req_block_ + req_done_;
		const bool in = req_ == Req::READ;
		const uint8_t cdb[10] = { (uint8_t)(in ? 0x28 : 0x2a), 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
		                          (uint8_t)(lba >> 8), (uint8_t)lba, 0, (uint8_t)(req_chunk_ >> 8), (uint8_t)req_chunk_, 0 };
		const size_t at = (size_t)req_done_ * info_.block_size;
		command(cdb, sizeof(cdb), in, in ? req_in_ + at : nullptr, in ? nullptr : req_out_ + at,
		        req_chunk_ * info_.block_size);
		step_ = STEP_REQUEST + 1;
		return;
	}

	case STEP_REQUEST + 1:
		if (cmd_status_ == 0)
		{
			req_done_ += req_chunk_;
			req_tries_ = 0;
			step_ = STEP_REQUEST;
			return;
		}
		sense_command();
		step_ = STEP_REQUEST + 2;
		return;

	case STEP_REQUEST + 2:
		info_.sense = (uint32_t)(sense_[2] & 15) << 16 | sense_[12] << 8 | sense_[13];
		if (++req_tries_ > REQUEST_TRIES || cancel_)
		{
			request_done(false);
			return;
		}
		step_ = STEP_REQUEST;
		return;

	case STEP_EJECT:
		command(ALLOW, sizeof(ALLOW), false, nullptr, nullptr, 0);
		step_ = STEP_EJECT + 1;
		return;

	case STEP_EJECT + 1:
		command(EJECT, sizeof(EJECT), false, nullptr, nullptr, 0);
		step_ = STEP_EJECT + 2;
		return;

	case STEP_EJECT + 2:
		info_.ready = false;
		request_done(cmd_status_ == 0);
		return;
	}
}

void UsbHost::procedure_step()
{
	if (link_ == Link::ENUMERATE)
		enumerate_step();
	else if (step_ >= STEP_STORAGE && step_ < STEP_REQUEST)
		storage_step();
	else if (step_ >= STEP_REQUEST && step_ < STEP_POLL)
		request_step();
	else if (step_ >= STEP_POLL && step_ < STEP_IDLE)
		poll_step();
	else if (step_ == STEP_IDLE && info_.kind == SCEMU_USB_STORAGE && now_ >= next_poll_)
		step_ = STEP_POLL;
	else if (info_.kind == SCEMU_USB_MIDI)
		midi_step();
}

/* ---------------------------------------------------------------- USB MIDI */

bool UsbHost::midi_write(int cable, uint8_t byte)
{
	cable &= MIDI_CABLES - 1;
	if (link_ != Link::READY || info_.kind != SCEMU_USB_MIDI)
	{
		midi_parse_[cable] = UsbMidi{};
		return true;
	}
	if (midi_count_ >= MIDI_PACKETS)
		return false;
	uint8_t packet[4];
	if (midi_parse_[cable].take(cable, byte, packet))
	{
		memcpy(midi_queue_[(midi_head_ + midi_count_) % MIDI_PACKETS], packet, 4);
		midi_count_++;
	}
	return true;
}

void UsbHost::midi_take(const uint8_t *data, uint32_t length)
{
	for (uint32_t i = 0; i + 4 <= length; i += 4)
	{
		const size_t n = usb_midi_length(data + i);
		if (n && midi_out_)
			midi_out_(midi_user_, data[i] >> 4, data + i + 1, n);
	}
}

/* the OUT while packets wait (a NAK asks again at the next frame), the IN polled at once after data and at the next
 * frame after a NAK, each in turn when both are due */
void UsbHost::midi_step()
{
	switch (step_)
	{
	case STEP_MIDI_OUT:
		if (result_ == Result::OK && xpos_ >= xlen_)
		{
			midi_head_ = (midi_head_ + midi_sent_) % MIDI_PACKETS;
			midi_count_ -= midi_sent_;
		}
		else if (result_ == Result::STALLED)
		{
			clear_halt(ep_out_);
			step_ = STEP_IDLE;
			return;
		}
		else
			midi_out_at_ = next_sof_;
		midi_sent_ = 0;
		step_ = STEP_IDLE;
		return;

	case STEP_MIDI_IN:
		if (result_ == Result::OK && xpos_)
		{
			midi_take(midi_buf_, xpos_);
			midi_in_at_ = now_;
		}
		else if (result_ == Result::STALLED)
		{
			clear_halt((uint8_t)(0x80 | ep_in_));
			step_ = STEP_IDLE;
			return;
		}
		else
			midi_in_at_ = next_sof_;
		step_ = STEP_IDLE;
		return;
	}
	const bool out = midi_count_ && now_ >= midi_out_at_;
	const bool in = now_ >= midi_in_at_;
	if (out && (!in || !midi_last_out_))
	{
		const uint32_t most = std::max<uint32_t>(1u, std::min<uint32_t>(bulk_mxps_, sizeof(midi_buf_)) / 4u);
		midi_sent_ = std::min(midi_count_, most);
		uint8_t *to = midi_buf_;
		for (uint32_t n = 0; n < midi_sent_; n++, to += 4)
			memcpy(to, midi_queue_[(midi_head_ + n) % MIDI_PACKETS], 4);
		bulk(false, nullptr, midi_buf_, midi_sent_ * 4);
		xpoll_ = true;
		midi_last_out_ = true;
		step_ = STEP_MIDI_OUT;
	}
	else if (in)
	{
		bulk(true, midi_buf_, nullptr, std::min<uint32_t>(bulk_mxps_, sizeof(midi_buf_)));
		xpoll_ = true;
		midi_last_out_ = false;
		step_ = STEP_MIDI_IN;
	}
}

/* ---------------------------------------------------------------- the API's requests */

bool UsbHost::storage_read(uint64_t block, uint32_t count, void *data)
{
	if (link_ != Link::READY || !info_.ready || job_ == SCEMU_USB_BUSY || step_ != STEP_IDLE || !data)
		return false;
	req_ = Req::READ;
	req_in_ = static_cast<uint8_t *>(data);
	req_out_ = nullptr;
	req_block_ = block;
	req_count_ = count;
	req_done_ = 0;
	req_tries_ = 0;
	cancel_ = false;
	job_ = SCEMU_USB_BUSY;
	step_ = STEP_REQUEST;
	return true;
}

bool UsbHost::storage_write(uint64_t block, uint32_t count, const void *data)
{
	if (link_ != Link::READY || !info_.ready || job_ == SCEMU_USB_BUSY || step_ != STEP_IDLE || !data)
		return false;
	req_ = Req::WRITE;
	req_in_ = nullptr;
	req_out_ = static_cast<const uint8_t *>(data);
	req_block_ = block;
	req_count_ = count;
	req_done_ = 0;
	req_tries_ = 0;
	cancel_ = false;
	job_ = SCEMU_USB_BUSY;
	step_ = STEP_REQUEST;
	return true;
}

bool UsbHost::storage_eject()
{
	if (link_ != Link::READY || info_.kind != SCEMU_USB_STORAGE || job_ == SCEMU_USB_BUSY || step_ != STEP_IDLE)
		return false;
	req_ = Req::EJECT;
	req_done_ = req_count_ = 0;
	cancel_ = false;
	job_ = SCEMU_USB_BUSY;
	step_ = STEP_EJECT;
	return true;
}

scemu_usb_job_t UsbHost::job(uint32_t *blocks_done) const
{
	if (blocks_done)
		*blocks_done = req_done_;
	return job_;
}
}
