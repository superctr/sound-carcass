#include <algorithm>
#include <bit>
#include <new>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "board/sp700.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr int IO_SP = 0xc000;
constexpr int IO_SP_END = 0xc800;
constexpr int IO_TVF = 0xd000;
constexpr int IO_TVF_END = 0xd080;
constexpr int IO_MEQ = 0xd400;
constexpr int IO_MEQ_END = 0xd40c;
constexpr int IO_SPC = 0xd800;
constexpr int IO_SPC_END = 0xd820;
constexpr int IO_LCD = 0xdc00;
constexpr int IO_LCD_END = 0xdc04;
constexpr int IO_AES = 0xf400;
constexpr int IO_AES_END = 0xf420;
constexpr int AES_RATE = 3;
constexpr int DAC_DROPPED = 0x3f;
constexpr uint32_t DRAM_EXCLUSIVE_RX = 0x46c75;
constexpr uint32_t FLASH_EXCLUSIVE_RX = 0x429;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;


static const uint16_t LATCH_STEPS[MEQ_LATCHES] = { 0x01d, 0x03d, 0x05d, 0x07d, 0x09d, 0x0bd, 0x0dd, 0x0ff };

static_assert(SP700_SCSI_UNITS == S7_SCSI_UNITS, "s7_shared.h's units");

const char *Sp700::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != SP700_IC54_SIZE)
		return "IC54 must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != SP700_IC55_SIZE)
		return "IC55 must be 128 KB";
	return nullptr;
}

/* ---------------------------------------------------------------- the sample clock */

void Sp700::set_rate(uint32_t rate)
{
	if (rate == rate_)
		return;
	rate_ = rate;
	sp.set_rate(rate);
	tvf.set_rate(rate);
	midi_.set_rate(rate);
}

/* ---------------------------------------------------------------- wave memory */

void Sp700::wave_map()
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp.set_wave_block(blk, nullptr);
	for (int s = 0; s <= SP700_WAVE_SOCKETS; s++)
	{
		if (!wave_[s])
			continue;
		const unsigned first = (unsigned)s * SP700_WAVE_MB * SP700_WAVE_BLOCKS_PER_MB;
		for (unsigned n = 0; n < wave_mb_[s] * SP700_WAVE_BLOCKS_PER_MB && first + n < SP_WAVE_BLOCKS; n++)
			sp.set_wave_block(first + n, wave_[s].get() + (size_t)n * SP_BLOCK_WORDS);
	}
}

const char *Sp700::fit_wave(int s, unsigned mb)
{
	if (mb == wave_mb_[s])
		return nullptr;
	std::unique_ptr<uint16_t[]> words;
	if (mb)
	{
		words.reset(new (std::nothrow) uint16_t[(size_t)mb << 19]());
		if (!words)
			return "out of memory for the wave memory";
	}
	wave_[s] = std::move(words);
	wave_mb_[s] = mb;
	wave_map();
	return nullptr;
}

const char *Sp700::set_simm(int slot, unsigned mb)
{
	if (slot < 0 || slot >= SP700_WAVE_SOCKETS)
		return "no such SIM-8 socket";
	if (mb != 0 && mb != SP700_WAVE_MB)
		return "a SIM-8 is 8 MB";
	return fit_wave(slot + 1, mb);
}

unsigned Sp700::simm(int slot) const
{
	return slot >= 0 && slot < SP700_WAVE_SOCKETS ? wave_mb_[slot + 1] : 0;
}

/* ---------------------------------------------------------------- SCSI */

void Sp700::spc_dreq(void *user, bool state)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	b->ga.set_dreq(S7_GA_DEVICE_SCSI, state);
}

/* ---------------------------------------------------------------- the gate array's side */

const uint8_t *Sp700::boot_page(void *user, uint32_t address)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	if ((address & 0xe0000) == SP700_FLASH_BASE)
		return b->flash.in_array() ? b->flash_data.get() + (address & (SP700_FLASH_SIZE - 1) & ~0xffu) : nullptr;
	return b->boot_.get() + (address & ~0xffu);
}

uint8_t Sp700::boot_read(void *user, uint32_t address)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	if ((address & 0xe0000) == SP700_FLASH_BASE)
		return b->flash.read8(address);
	return b->boot_[address];
}

void Sp700::boot_write(void *user, uint32_t address, uint8_t data)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	if ((address & 0xe0000) != SP700_FLASH_BASE)
		return;
	const bool was = b->flash.in_array();
	b->flash.write8(address, data);
	if (was != b->flash.in_array())
		b->ga.map();
}

uint8_t Sp700::dma_read(void *user, int device)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	b->io_touched_ = true;
	return device == S7_GA_DEVICE_SCSI ? b->spc.dma_read(b->cpu.states) : 0xff;
}

void Sp700::dma_write(void *user, int device, uint8_t data)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	b->io_touched_ = true;
	if (device == S7_GA_DEVICE_SCSI)
		b->spc.dma_write(data, b->cpu.states);
}

uint16_t Sp700::wave_read(void *user)
{
	return static_cast<Sp700 *>(user)->sp.wave_data_r();
}

void Sp700::wave_write(void *user, uint16_t data)
{
	static_cast<Sp700 *>(user)->sp.wave_data_w(data, 0xffff);
}

void Sp700::midi_tx(void *user, uint8_t data)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	if (b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

void Sp700::sp_irq(void *user, bool state)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	b->ga.irq(S7_GA_IRQ_SAMPLER, state);
}

/* ---------------------------------------------------------------- the I/O window */

uint16_t Sp700::io_read(void *user, uint16_t address, uint16_t mask)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	uint16_t data = 0;
	if (address >= IO_SP && address < IO_SP_END)
	{
		data = b->sp.read((address - IO_SP) >> 1);
		b->sp.update_int();
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
		data = b->tvf.read((address - IO_TVF) >> 1);
	else if (address >= IO_MEQ && address < IO_MEQ_END)
		data = b->meq.read((address - IO_MEQ) >> 1);
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			data = b->spc.read((address - IO_SPC) >> 1, b->cpu.states);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
			data = address & 2 ? b->t6963c.status() : b->t6963c.data_read();
	}
	return data;
}

void Sp700::io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	if (address >= IO_SP && address < IO_SP_END)
	{
		b->sp.write((address - IO_SP) >> 1, data, mask);
		b->sp.update_int();
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
	{
		const unsigned offset = (address - IO_TVF) >> 1;
		b->tvf.write(offset, mask == 0xffff ? data : s7_merge(b->tvf.read(offset), data, mask));
	}
	else if (address >= IO_MEQ && address < IO_MEQ_END)
	{
		const unsigned offset = (address - IO_MEQ) >> 1;
		b->meq.write(offset, mask == 0xffff ? data : s7_merge(b->meq.read(offset), data, mask));
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			b->spc.write((address - IO_SPC) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
		{
			if (address & 2)
				b->t6963c.command(data);
			else
				b->t6963c.data_write(data);
		}
	}
	else if (address >= IO_AES && address < IO_AES_END)
	{
		const unsigned offset = ((address - IO_AES) >> 1) & 15;
		b->aes_[offset] = s7_merge(b->aes_[offset], data, mask);
		if (offset == AES_RATE)
			b->set_rate((b->aes_[AES_RATE] & 2) ? 48000 : 44100);
	}
}

/* ---------------------------------------------------------------- the ports */

uint8_t Sp700::read_port(void *user, int port)
{
	const Sp700 *b = static_cast<const Sp700 *>((static_cast<S7Ga *>(user))->link.user);
	if (port != 0)
		return 0xff;
	uint8_t keys = 0;
	for (int c = 0; c < 4; c++)
		if (!((b->p1_ >> c) & 1))
			keys |= b->keys_[c];
	return keys;
}

void Sp700::write_port(void *user, int port, uint8_t latch)
{
	Sp700 *b = static_cast<Sp700 *>((static_cast<S7Ga *>(user))->link.user);
	if (port != 1)
		return;
	b->p1_ = latch;
	const unsigned columns = ~latch & 0x0fu;
	if (columns && !(columns & (columns - 1)))
		b->lamps_[std::countr_zero(columns)] = latch >> 4;
}

/* ---------------------------------------------------------------- lifetime */

bool Sp700::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	jit_.init(config);
	midi_.init(SP700_MIDI_PORTS, SP700_DEFAULT_RATE);
	boot_.reset(new (std::nothrow) uint8_t[SP700_BOOT_SPACE]);
	dram.reset(new (std::nothrow) uint8_t[S7_GA_DRAM_SIZE]());
	flash_data.reset(new (std::nothrow) uint8_t[SP700_FLASH_SIZE]);
	if (!boot_ || !dram || !flash_data)
		return false;
	memset(boot_.get(), 0xff, SP700_BOOT_SPACE);
	memcpy(boot_.get() + SP700_IC55_BASE, roms->program_rom, SP700_IC55_SIZE);
	memcpy(boot_.get() + SP700_IC54_BASE, roms->boot_rom, SP700_IC54_SIZE);
	memset(flash_data.get(), 0xff, SP700_FLASH_SIZE);
	flash.init_28f010(flash_data.get(), SP700_FLASH_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	rom_id_ = id;

	const S7Ga::Link link = { boot_page, boot_read, boot_write, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, nullptr, midi_tx, this };
	ga.init(&cpu, dram.get(), SP700_STATE_CLOCK, &link);
	I80c196kb::Bus bus;
	bus = {};
	ga.bus(&bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	cpu.init(&bus);

	const Sp::Link sl = { sp_irq, this };
	sp.init(&sl, SP700_DEFAULT_RATE, false);
	tvf.init(SP700_DEFAULT_RATE);
	rate_ = SP700_DEFAULT_RATE;
	analog_out.init(&sp700_out_circuit, &analog_model_);
	if (!meq.init(&jit_))
		return false;
	meq_ok_ = true;
	meq.set_latch_steps(1, LATCH_STEPS);

	const Mb89352::Link ml = { nullptr, spc_dreq, this };
	spc.init(SP700_STATE_CLOCK, 8000000u, &ml);
	scsi.init();

	t6963c.init(SP700_LCD_RAM, 6, 40, 8);
	if (fit_wave(0, SP700_WAVE_MB))
		return false;
	return true;
}

Sp700::~Sp700()
{
}

void Sp700::set_mame_compat(bool on)
{
	mame_compat_ = on;
	cpu.pwm_to_hsi(on ? 0 : 1);
}

void Sp700::reset()
{
	frame_ = 0;
	stable_since_ = 0;
	lcd_hash_ = 0;
	lcd_content_ = false;
	state_rest_ = 0;
	p1_ = 0xff;
	std::ranges::fill(lamps_, 0);
	dial_pending_ = 0;
	dial_next_ = 0;
	hsi_level_ = false;
	hsi_next_ = SP700_MAME_HSI_STATES;
	io_touched_ = false;
	std::ranges::fill(aes_, 0);
	memset(out_, 0, sizeof(out_));
	analog_out.reset();
	midi_.reset();

	set_rate(SP700_DEFAULT_RATE);
	sp.reset();
	tvf.reset();
	meq.reset();
	flash.reset();
	t6963c.reset();
	ga.reset();
	cpu.states = 0;
	cpu.reset();
	cpu.states = 0;
	spc.reset(0);
	scsi.reset();
	cpu.pwm_to_hsi(mame_compat_ ? 0 : 1);
	ga.map();
	frame_end_ = 0;
	watch_exclusive();
}

/* MIDI Volume Dump's Exclusive RX: the system sets up a blank memory with it off, so it is turned on at the end of
 * that boot, in the running system and in its backup, so that an editor reaches the machine; a memory that is not
 * blank keeps its own */
void Sp700::watch_exclusive()
{
	const uint8_t *f = flash_data.get();
	exclusive_pending_ = std::all_of(f, f + SP700_FLASH_SIZE, [](uint8_t b) { return b == 0xff; });
}

/* ---------------------------------------------------------------- the frame */

bool Sp700::midi_take(void *user, int port, uint8_t byte)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	(void)port;
	return b->ga.receive_midi(byte);
}

void Sp700::dial_step()
{
	const bool down = dial_pending_ < 0;
	dial_pending_ += down ? 1 : -1;
	cpu.set_pin(I80c196kb::T2UPDN, down);
	cpu.set_pin(I80c196kb::T2CLK, true);
	cpu.set_pin(I80c196kb::HSI1, true);
	cpu.set_pin(I80c196kb::T2CLK, false);
	cpu.set_pin(I80c196kb::HSI1, false);
	dial_next_ = cpu.states + SP700_DIAL_STATES;
}

void Sp700::run_cpu(uint64_t target)
{
	I80c196kb *const c = &cpu;
	while (c->states < target)
	{
		uint64_t limit = target;
		const uint64_t ev = spc.next_event();
		if (ev > c->states && ev < limit)
			limit = ev;
		if (mame_compat_ && hsi_next_ < limit)
			limit = hsi_next_;
		if (dial_pending_ && dial_next_ < limit)
			limit = dial_next_ > c->states ? dial_next_ : c->states + 1;
		io_touched_ = false;
		while (c->states < limit && !io_touched_)
			c->step();
		spc.advance(c->states);
		if (mame_compat_)
			while (c->states >= hsi_next_)
			{
				hsi_level_ = !hsi_level_;
				c->set_pin(I80c196kb::HSI0, hsi_level_);
				hsi_next_ += SP700_MAME_HSI_STATES;
			}
		if (dial_pending_ && c->states >= dial_next_)
			dial_step();
	}
}

uint32_t Sp700::lcd_hash(bool *content) const
{
	uint8_t dots[SP700_SCREEN_WIDTH * SP700_SCREEN_HEIGHT];
	t6963c.render(dots, SP700_SCREEN_WIDTH, SP700_SCREEN_HEIGHT);
	bool any = false;
	for (size_t n = 0; n < sizeof(dots); n++)
		any |= dots[n] != 0;
	*content = any;
	return s7_dots_hash(dots, sizeof(dots));
}

void Sp700::run_frame()
{
	midi_.deliver(frame_, midi_take, this);

	state_rest_ += SP700_STATE_CLOCK;
	frame_end_ += state_rest_ / rate_;
	state_rest_ %= rate_;
	run_cpu(frame_end_);

	sp.run(nullptr);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += sp.out[v];
	tvf.run(in);
	for (int v = 0; v < MEQ_VOICES; v++)
		meq.set_voice(v, meq_word(tvf_output_float(tvf.out[v]) * 0.5f));
	meq.run_sample();
	for (int p = 0; p < SP700_OUTPUTS; p++)
	{
		const int left = p ? 2 * (p - 1) : 6;
		out_[p][0] = meq.output(1, left);
		out_[p][1] = meq.output(1, left + 1);
	}
	if (analog_out.on)
	{
		int32_t words[SP700_OUT_CHANNELS];
		for (int n = 0; n < SP700_OUT_CHANNELS; n++)
			words[n] = out_[n >> 1][n & 1] & ~DAC_DROPPED;
		analog_out.run(words, rate_);
	}

	if ((frame_ & 1023) == 0)
	{
		bool content;
		const uint32_t h = lcd_hash(&content);
		if (h != lcd_hash_ || !content)
		{
			lcd_hash_ = h;
			stable_since_ = frame_;
		}
		lcd_content_ = content;
		if (exclusive_pending_ && idle())
		{
			exclusive_pending_ = false;
			dram[DRAM_EXCLUSIVE_RX] = 1;
			flash_data[FLASH_EXCLUSIVE_RX] = 1;
		}
	}
	frame_++;
}

/* a play page: its title in brackets at the top left of the text layer, held for the settling time */
bool Sp700::idle() const
{
	const T6963c *l = &t6963c;
	return lcd_content_ && l->memory[l->text_home & l->ram_mask] == '[' &&
		frame_ - stable_since_ >= (uint64_t)rate_ * SP700_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const S7Key KEYS[] =
{
	{ SCEMU_BUTTON_PERFORM, 0, 0 }, { SCEMU_BUTTON_PATCH, 0, 1 }, { SCEMU_BUTTON_PARTIAL, 0, 2 }, { SCEMU_BUTTON_DISK, 0, 3 },
	{ SCEMU_BUTTON_SYSTEM, 0, 4 }, { SCEMU_BUTTON_JUMP, 0, 5 }, { SCEMU_BUTTON_F1, 0, 6 }, { SCEMU_BUTTON_F2, 0, 7 },
	{ SCEMU_BUTTON_LIST, 1, 0 }, { SCEMU_BUTTON_NEXT, 1, 1 }, { SCEMU_BUTTON_INC, 1, 2 }, { SCEMU_BUTTON_CURSOR_RIGHT, 1, 3 },
	{ SCEMU_BUTTON_SHIFT, 1, 4 },
	{ SCEMU_BUTTON_NAME, 2, 0 }, { SCEMU_BUTTON_CURSOR_UP, 2, 2 }, { SCEMU_BUTTON_CURSOR_DOWN, 2, 3 }, { SCEMU_BUTTON_HOME, 2, 4 },
	{ SCEMU_BUTTON_F3, 2, 7 },
	{ SCEMU_BUTTON_COMMAND, 3, 0 }, { SCEMU_BUTTON_PREVIOUS, 3, 1 }, { SCEMU_BUTTON_DEC, 3, 2 }, { SCEMU_BUTTON_CURSOR_LEFT, 3, 3 },
	{ SCEMU_BUTTON_MARK, 3, 4 }, { SCEMU_BUTTON_EXIT, 3, 5 }, { SCEMU_BUTTON_F5, 3, 6 }, { SCEMU_BUTTON_F4, 3, 7 },
};

void Sp700::button(scemu_button_t button, bool down)
{
	s7_press(KEYS, keys_, button, down);
}

void Sp700::dial(int steps)
{
	if (!dial_pending_ && dial_next_ < cpu.states)
		dial_next_ = cpu.states;
	dial_pending_ += steps;
}

/* ---------------------------------------------------------------- the factory state */

bool Sp700::factory_reset()
{
	memset(flash_data.get(), 0xff, SP700_FLASH_SIZE);
	reset();
	const uint64_t limit = 120 * (uint64_t)SP700_DEFAULT_RATE;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* ---------------------------------------------------------------- the state */

void Sp700::wave_put(StateWriter *w, void *user)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	for (int s = 0; s <= SP700_WAVE_SOCKETS; s++)
	{
		w->put8(b->wave_mb_[s]);
		s7_put_wave(w, b->wave_[s].get(), (uint32_t)b->wave_mb_[s] << 19);
	}
}

void Sp700::wave_get(StateReader *r, void *user)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	for (int s = 0; s <= SP700_WAVE_SOCKETS && r->ok; s++)
	{
		const unsigned mb = r->get8();
		if ((s == 0 && mb != SP700_WAVE_MB) || (s && mb != 0 && mb != SP700_WAVE_MB) || b->fit_wave(s, mb))
		{
			r->ok = false;
			return;
		}
		s7_get_wave(r, b->wave_[s].get(), (uint32_t)mb << 19);
	}
}

bool Sp700::state_restored(void *user)
{
	Sp700 *b = static_cast<Sp700 *>(user);
	const uint32_t rate = b->rate_;
	b->rate_ = 0;
	b->set_rate(rate);
	b->wave_map();
	b->ga.map();
	return true;
}

void Sp700::state_register(StateRegistry *reg)
{
	reg->add_flags(mame_compat_ ? 1u : 0u);

	reg->chunk("BRD7");
	reg->var(1, rate_);
	reg->var(2, state_rest_);
	reg->var(3, frame_end_);
	reg->var(4, p1_);
	reg->array(5, keys_);
	reg->var(6, dial_pending_);
	reg->var(7, dial_next_);
	reg->flag(8, hsi_level_);
	reg->var(9, hsi_next_);
	reg->array(10, aes_);
	reg->var(11, frame_);
	reg->var(12, stable_since_);
	reg->var(13, lcd_hash_);
	reg->flag(14, lcd_content_);
	reg->flag(state_hint(15), exclusive_pending_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), S7_GA_DRAM_SIZE);

	reg->chunk("GA7 ");
	ga.state(reg);

	reg->chunk("FLSD");
	reg->block(1, flash_data.get(), SP700_FLASH_SIZE);
	reg->chunk("FLSH");
	flash.state(reg);

	reg->chunk("SP  ");
	sp.state(reg);

	reg->chunk("TVF ");
	tvf.state(reg);

	reg->chunk("MEQ ");
	meq.state(reg);

	reg->chunk("WAVE");
	reg->custom(1, wave_put, wave_get, this);

	reg->chunk("LCD ");
	t6963c.state(reg);

	reg->chunk("SPC ");
	spc.state(reg);
	scsi.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Sp700::type = { Sp700::validate_roms, nullptr, Sp700::create };

std::unique_ptr<Board> Sp700::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Sp700> b(new (std::nothrow) Sp700());
	if (!b)
	{
		*error = "out of memory";
		return nullptr;
	}
	if (!b->init(roms, config))
	{
		*error = "machine initialisation failed";
		return nullptr;
	}
	return b;
}

int32_t Sp700::output(int pair, int channel) const
{
	if (pair < 0 || pair >= SP700_OUTPUTS)
		return 0;
	return analog_out.on ? analog_out.out[pair * 2 + (channel & 1)] : out_[pair][channel & 1];
}

void Sp700::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

uint32_t Sp700::leds() const
{
	static const uint8_t lamp[4][4] = {
		{ SCEMU_S7_LED_PARTIAL, SCEMU_S7_LED_DISK, SCEMU_S7_LED_PERFORM, SCEMU_S7_LED_PATCH },
		{ SCEMU_S7_LED_SHIFT, SCEMU_S7_LED_MIDI, SCEMU_S7_LED_LIST_RED, SCEMU_S7_LED_LIST },
		{ SCEMU_S7_LED_HOME, SCEMU_S7_LED_SYSTEM, SCEMU_S7_LED_NAME_RED, SCEMU_S7_LED_NAME },
		{ SCEMU_S7_LED_MARK, SCEMU_S7_LED_SCSI, SCEMU_S7_LED_COMMAND_RED, SCEMU_S7_LED_COMMAND } };
	uint32_t leds = 0;
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++)
			if ((lamps_[c] >> r) & 1)
				leds |= 1u << lamp[c][r];
	return leds;
}

bool Sp700::bitmap(uint8_t *frame)
{
	t6963c.render(frame, SP700_SCREEN_WIDTH, SP700_SCREEN_HEIGHT);
	for (int n = 0; n < SP700_SCREEN_WIDTH * SP700_SCREEN_HEIGHT; n++)
		frame[n] = 255 - frame[n];
	return true;
}

core::Size Sp700::bitmap_size() const
{
	return { SP700_SCREEN_WIDTH, SP700_SCREEN_HEIGHT };
}

size_t Sp700::nvram_get(void *buffer, size_t size) const
{
	if (size < SP700_FLASH_SIZE)
		return 0;
	memcpy(buffer, flash_data.get(), SP700_FLASH_SIZE);
	return SP700_FLASH_SIZE;
}

bool Sp700::nvram_set(const void *buffer, size_t size)
{
	if (size != SP700_FLASH_SIZE)
		return false;
	memcpy(flash_data.get(), buffer, SP700_FLASH_SIZE);
	watch_exclusive();
	return true;
}

bool Sp700::clear_memory()
{
	memset(flash_data.get(), 0xff, SP700_FLASH_SIZE);
	watch_exclusive();
	return true;
}

const char *Sp700::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	return scsi.set(spc, drive, kind, media, SP700_CD_SPEED, nullptr);
}

ScsiTarget *Sp700::cd_drive(int drive)
{
	return scsi.cd_drive(drive);
}

scemu_medium_kind_t Sp700::medium(int drive) const
{
	return scsi.medium(drive);
}

void Sp700::set_cd_speed(int drive, unsigned speed)
{
	scsi.set_cd_speed(drive, speed);
}

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot space at 100000-1FFFFF; the wave space a
 * word an address, as MAME's share holds it, and from S7_WAVE_AS_CHIP as the voice chip addresses it */
void Sp700::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		for (size_t n = 0; n < count; n++)
		{
			const uint32_t a = address + (uint32_t)n;
			const unsigned s = a >> 22;
			const uint16_t word = a >= S7_WAVE_AS_CHIP ? sp.wave_peek(a - S7_WAVE_AS_CHIP)
				: s <= SP700_WAVE_SOCKETS && wave_[s] && (a & 0x3fffff) < ((uint32_t)wave_mb_[s] << 19) ? wave_[s][a & 0x3fffff] : 0;
			if (width == 16)
			{
				buffer[2 * n] = word;
				buffer[2 * n + 1] = word >> 8;
			}
			else
				buffer[n] = word;
		}
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0x1fffff;
		if (a < S7_GA_DRAM_SIZE)
			buffer[n] = dram[a];
		else if ((a & 0xe0000) == SP700_FLASH_BASE)
			buffer[n] = flash_data[a & (SP700_FLASH_SIZE - 1)];
		else
			buffer[n] = boot_[a & (SP700_BOOT_SPACE - 1)];
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_SP700[] = { { "STEREO OUT A", "a", true, false }, { "STEREO OUT B", "b", true, false }, { "STEREO OUT C", "c", true, false },
                                          { "STEREO OUT D", "d", true, false } };

/* A's jacks cross-wired through their contacts, the others' open */
const scemu_jack_t OUT_JACKS_SP700[] = {
	{ "A L (MONO)", "out-a-l", 0, 0, 1, 0.50039 },
	{ "A R", "out-a-r", 0, 1, 0, 0.50039 },
	{ "B L", "out-b-l", 1, 0, -1 },
	{ "B R", "out-b-r", 1, 1, -1 },
	{ "C L", "out-c-l", 2, 0, -1 },
	{ "C R", "out-c-r", 2, 1, -1 },
	{ "D L", "out-d-l", 3, 0, -1 },
	{ "D R", "out-d-r", 3, 1, -1 }
};

const Model MODELS[] = {
	{ 26, { SCEMU_MODEL("sp700", "SP-700", "S-7xx"), .emulated = true, .headless = false,
		  .sockets = { .simm_slots = SP700_WAVE_SOCKETS, .scsi_ids = SP700_SCSI_UNITS, .cd_speed = SP700_CD_SPEED },
		  SCEMU_PAIRS(OUT_SP700, 4), SCEMU_OUT_JACKS(OUT_JACKS_SP700), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .category = "Samplers" },
	  &Sp700::type, 22, 0, 0, true, false, false },
};

}

extern const Models sp700_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
