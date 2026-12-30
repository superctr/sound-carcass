#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "scemu/scemu_internal.h"
#include "board/jd990.h"
#include "board/model.h"
#include "periph/wave_rom.h"
#include "board/matrix.h"

namespace scemu::board
{

constexpr int ADC_CELL = 0x266;
constexpr int PORT_SENSE = 0x80;
constexpr int PORT6_CTRL5 = 0x01;
constexpr int CARD_STATUS_IN = 0x02;
constexpr int CARD_STATUS_WRITABLE = 0x01;

constexpr int IFCS_INPUTS = 24;
constexpr int IFCS_INPUT_OFFSET = 4;
constexpr float IFCS_SCALE = 4194304.0f;
constexpr int IFCS_WORD_MAX = 8388607;
constexpr int IFCS_WORD_MIN = -8388608;
constexpr int IFCS_DAC_DROPPED = 0x3f;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;

const char *Jd990::validate_roms(const scemu_roms_t *roms)
{
	if (!roms->program_rom || roms->program_rom_size != JD990_PROGRAM_ROM_SIZE)
		return "program ROM must be 512 KB";
	return WAVE_SET_JD990.check(roms);
}

bool Jd990::ram_blank() const
{
	return std::all_of(ram.get(), ram.get() + JD990_RAM_SIZE, [](uint8_t b) { return b == 0; });
}

/* ---------------------------------------------------------------- the output stage */

void Jd990::ifcs_run(Csp *csp1, Csp *csp2, const int32_t *tvf_out, int32_t *out)
{
	static const uint8_t SLOTS[2 * JD990_OUTPUTS] = { 4, 7, 18, 21, 24, 27, 30, 1 };
	for (unsigned n = 0; n < IFCS_INPUTS; n++)
	{
		float sample = tvf_output_float(tvf_out[n]) * IFCS_SCALE;
		if (sample < (float)IFCS_WORD_MIN)
			sample = IFCS_WORD_MIN;
		else if (sample > (float)IFCS_WORD_MAX)
			sample = IFCS_WORD_MAX;
		csp1->sc_write((n + IFCS_INPUT_OFFSET) % IFCS_INPUTS, sample);
	}
	csp1->run_sample(JD990_CSP_SLOTS);
	for (unsigned n = 0; n < CSP_SERIAL; n++)
		csp2->serial_write(n, csp1->serial_read(n));
	csp2->run_sample(JD990_CSP_SLOTS);
	for (unsigned n = 0; n < 2 * JD990_OUTPUTS; n++)
	{
		const int32_t word = csp2->serial_read(SLOTS[n]);
		out[n] = (word < IFCS_WORD_MIN ? IFCS_WORD_MIN : word > IFCS_WORD_MAX ? IFCS_WORD_MAX : word) & ~IFCS_DAC_DROPPED;
	}
}

/* ---------------------------------------------------------------- the H8's bus */

enum { DEV_NONE, DEV_EP, DEV_TVF, DEV_CSP1, DEV_CSP2, DEV_CARD, DEV_CARD_STATUS, DEV_LCD_DATA, DEV_LCD_COMMAND };

int Jd990::decode(uint32_t address, uint32_t *offset) const
{
	if (address >= 0xe0000 && address < 0xe0080)
	{
		*offset = address & 0x7f;
		return DEV_EP;
	}
	if (address >= 0xe4000 && address < 0xe4080)
	{
		*offset = address & 0x7f;
		return DEV_TVF;
	}
	if (address >= 0xf0000 && address < 0xf8000)
	{
		if (ctrl5_)
		{
			*offset = address & 0x7fff;
			return DEV_CARD;
		}
		*offset = address & 0x3fff;
		return address < 0xf4000 ? DEV_CSP1 : DEV_CSP2;
	}
	if (address >= 0xf8000 && address < 0xfa000)
		return ctrl5_ ? DEV_CARD_STATUS : DEV_NONE;
	if (address == 0xfa000)
		return DEV_LCD_DATA;
	if (address == 0xfa002)
		return DEV_LCD_COMMAND;
	return DEV_NONE;
}

uint8_t Jd990::card_status() const
{
	return (card.size ? CARD_STATUS_IN : 0) | ((card.size && !card.write_protected) ? CARD_STATUS_WRITABLE : 0);
}

uint16_t Jd990::bus_read16(void *user, uint32_t address)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_EP:  return b->ep.read(offset >> 1);
	case DEV_TVF: return b->tvf.read(offset >> 1);
	case DEV_CSP1: case DEV_CSP2:
	{
		Csp *chip = &b->csp[address >= 0xf4000];
		return (chip->window_read(offset) << 8) | chip->window_read(offset + 1);
	}
	case DEV_CARD:         return (b->card.read(offset) << 8) | b->card.read(offset + 1);
	case DEV_CARD_STATUS:  return b->card_status() * 0x0101;
	case DEV_LCD_DATA:     return b->sed.data_read() << 8;
	case DEV_LCD_COMMAND:  return b->sed.status() << 8;
	default: return 0;
	}
}

uint8_t Jd990::bus_read8(void *user, uint32_t address)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_EP:  return b->ep.read(offset >> 1) >> ((offset & 1) ? 0 : 8);
	case DEV_TVF: return b->tvf.read(offset >> 1) >> ((offset & 1) ? 0 : 8);
	case DEV_CSP1: return b->csp[0].window_read(offset);
	case DEV_CSP2: return b->csp[1].window_read(offset);
	case DEV_CARD: return b->card.read(offset);
	case DEV_CARD_STATUS:  return b->card_status();
	case DEV_LCD_DATA:     return b->sed.data_read();
	case DEV_LCD_COMMAND:  return b->sed.status();
	default: return 0;
	}
}

void Jd990::bus_write8(void *user, uint32_t address, uint8_t data)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_EP:
	{
		const uint16_t word = b->ep.peek(offset >> 1);
		b->ep.write(offset >> 1, (offset & 1) ? (uint16_t)((word & 0xff00) | data) : (uint16_t)((word & 0x00ff) | (data << 8)));
		break;
	}
	case DEV_TVF:
	{
		const uint16_t word = b->tvf.read(offset >> 1);
		b->tvf.write(offset >> 1, (offset & 1) ? (uint16_t)((word & 0xff00) | data) : (uint16_t)((word & 0x00ff) | (data << 8)));
		break;
	}
	case DEV_CSP1: b->csp[0].window_write(offset, data); break;
	case DEV_CSP2: b->csp[1].window_write(offset, data); break;
	case DEV_CARD: b->card.write(offset, data); break;
	case DEV_LCD_DATA:    b->sed.data_write(data); break;
	case DEV_LCD_COMMAND: b->sed.write_command(data); break;
	default: break;
	}
}

void Jd990::bus_write16(void *user, uint32_t address, uint16_t data)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	uint32_t offset;
	switch (b->decode(address, &offset))
	{
	case DEV_EP:  b->ep.write(offset >> 1, data); break;
	case DEV_TVF: b->tvf.write(offset >> 1, data); break;
	case DEV_LCD_DATA: case DEV_LCD_COMMAND:
		bus_write8(user, address, data >> 8);
		break;
	default:
		bus_write8(user, address, data >> 8);
		bus_write8(user, address + 1, data);
		break;
	}
}

uint8_t Jd990::bus_read_port(void *user, int port)
{
	const Jd990 *b = static_cast<const Jd990 *>(user);
	if (port == H8500_PORT9)
		return b->socket_present_[JD990_SOCKET_PCM] ? 0xff : (uint8_t)~PORT_SENSE;
	if (port == H8500_PORT11)
		return b->socket_present_[JD990_SOCKET_EXP] ? 0xff : (uint8_t)~PORT_SENSE;
	return 0xff;
}

void Jd990::bus_write_port(void *user, int port, uint8_t data, uint8_t ddr)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	(void)ddr;
	if (port != H8500_PORT6)
		return;
	b->ctrl5_ = (data & PORT6_CTRL5) != 0;
	b->isp.ctrl5(b->ctrl5_);
}

uint16_t Jd990::bus_read_adc(void *user, int channel)
{
	const Jd990 *b = static_cast<const Jd990 *>(user);
	if (channel == 0)
		return ADC_CELL;
	return channel == 1 && b->card.size ? ADC_CELL : 0;
}

void Jd990::bus_sci_tx(void *user, int channel, uint8_t byte)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	if (channel == H8500_SCI1 && b->midi_out_)
		b->midi_out_(0, &byte, 1, b->midi_out_user_);
}

void Jd990::isp_dr_write(void *user, int offset, uint8_t data)
{
	static_cast<Jd990 *>(user)->isp.dr_write(offset, data);
}

void Jd990::isp_held(void *user, bool held)
{
	static_cast<Jd990 *>(user)->isp.held(held);
}

void Jd990::ep_irq(void *user, bool state)
{
	static_cast<Jd990 *>(user)->cpu.set_irq(H8500_IRQ0, state);
}

/* ---------------------------------------------------------------- the expansion board and the cards */

void Jd990::update_rom_id()
{
	uint64_t id = base_id_;
	for (int n = 0; n < JD990_SOCKETS; n++)
		if (socket_present_[n])
		{
			id = wave_hash_add(id, &n, sizeof(n));
			id = wave_hash_add(id, &socket_id_[n], sizeof(socket_id_[n]));
		}
	rom_id_ = id;
}

static int socket_of(scemu_slot_kind_t kind, int slot)
{
	if (kind == SCEMU_SLOT_SRJV80 && slot == 0)
		return JD990_SOCKET_EXP;
	if (kind == SCEMU_SLOT_PCM && slot == 0)
		return JD990_SOCKET_PCM;
	return -1;
}

const char *Jd990::set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	const int socket = socket_of(kind, slot);
	if (socket < 0)
		return "no such socket";
	const bool pcm = socket == JD990_SOCKET_PCM;
	const size_t base = pcm ? JD990_PCM_BASE : JD990_EXP_BASE;
	const size_t window = pcm ? JD990_PCM_SIZE : JD990_EXP_SIZE;
	if (image)
	{
		if (pcm ? (size != 0x100000 && size != 0x200000) : (size < 0x200000 || size > JD990_EXP_SIZE || (size & 0x7ffff)))
			return pcm ? "PCM cards are 1 or 2 MB" : "expansion boards are 2 to 8 MB, a multiple of 512 KB";
	}
	if (!image && !socket_present_[socket])
		return nullptr;
	wave_space.unmap(base);
	socket_present_[socket] = image != nullptr;
	socket_id_[socket] = 0;
	if (image)
	{
		wave_descramble(wave.get() + base, static_cast<const uint8_t *>(image), size, WaveWiring::SRJV80);
		wave_space.map_memory(base, window, wave.get() + base, size, false);
		socket_id_[socket] = wave_hash_add(WAVE_ID_SEED, image, size);
	}
	update_rom_id();
	if (frame_ && pcm)
		isp.card(image != nullptr);
	else if (frame_)
		reset();
	return nullptr;
}

bool Jd990::has_board(scemu_slot_kind_t kind, int slot) const
{
	const int socket = socket_of(kind, slot);
	return socket >= 0 && socket_present_[socket];
}

/* ---------------------------------------------------------------- the firmware's mistakes mended */
/* SCEMU_FIX_DT1_DP: version 1.05's exclusive dispatch sets DP to 0 to read the message's length and then stores the
 * receive message, meant for 08:F9F5, with DP still 0: the low byte of task 5's timer period.  In its place a call to
 * the erased end of page 0, which stores it with DP at 8 and gives DP back at 0, as the dispatch has it after. */
constexpr uint32_t DT1_STORE_AT = 0x5872u;
constexpr uint32_t DT1_STUB_AT = 0x7f00u;

static const uint8_t dt1_store_v105[5] = { 0x15, 0xf9, 0xf5, 0x06, 0x15 };
static const uint8_t dt1_store_fixed[5] = { 0x18, 0x7f, 0x00, 0x00, 0x00 };
static const uint8_t dt1_stub[12] =
{
	0x04, 0x08, 0x8d,               /* ldc.b #8,dp */
	0x15, 0xf9, 0xf5, 0x06, 0x15,   /* mov.b #0x15,@0xf9f5 */
	0x04, 0x00, 0x8d,               /* ldc.b #0,dp */
	0x19,                           /* rts */
};

uint32_t Jd990::fixes_known(const void *rom, size_t size)
{
	uint32_t known = 0;
	if (size != JD990_PROGRAM_ROM_SIZE)
		return 0;
	const uint8_t *program = static_cast<const uint8_t *>(rom);
	bool erased = true;
	for (size_t n = 0; n < sizeof(dt1_stub); n++)
		erased = erased && program[DT1_STUB_AT + n] == 0xff;
	if (erased && !memcmp(program + DT1_STORE_AT, dt1_store_v105, sizeof(dt1_store_v105)))
		known |= SCEMU_FIX_DT1_DP;
	return known;
}

void Jd990::apply_fixes(uint32_t wanted)
{
	fixes_ = wanted & fixes_known(program_rom.get(), JD990_PROGRAM_ROM_SIZE);
	if (fixes_ & SCEMU_FIX_DT1_DP)
	{
		memcpy(program_rom.get() + DT1_STUB_AT, dt1_stub, sizeof(dt1_stub));
		memcpy(program_rom.get() + DT1_STORE_AT, dt1_store_fixed, sizeof(dt1_store_fixed));
	}
}

/* ---------------------------------------------------------------- lifetime */

bool Jd990::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	midi_.init(JD990_MIDI_PORTS, JD990_SAMPLE_RATE);
	jit_.init(config);

	program_rom.reset(new (std::nothrow) uint8_t[JD990_PROGRAM_ROM_SIZE]);
	wave.reset(new (std::nothrow) uint8_t[JD990_WAVE_SPACE_SIZE]());
	ram.reset(new (std::nothrow) uint8_t[JD990_RAM_SIZE]());
	if (!program_rom || !wave || !ram)
		return false;
	memcpy(program_rom.get(), roms->program_rom, JD990_PROGRAM_ROM_SIZE);
	WaveImage set;
	if (!set.take(&WAVE_SET_JD990, roms))
		return false;
	memcpy(wave.get(), set.data, JD990_WAVE_ROM_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, wave.get(), JD990_WAVE_ROM_SIZE);
	base_id_ = id;
	rom_id_ = id;
	apply_fixes(config->fixes);

	H8500::Bus bus =
	{
		bus_read8, bus_write8, bus_read16, bus_write16,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, this
	};
	cpu.init_model(&bus, H8500_H8570);
	cpu.isp.dr_write = isp_dr_write;
	cpu.isp.reset = isp_held;
	cpu.map(0x00000, 0x08000, program_rom.get(), false);
	cpu.map(0x08000, 0x08000, ram.get() + 0x8000, true);
	cpu.map(0x10000, 0x70000, program_rom.get() + 0x10000, false);
	cpu.map(0x80000, JD990_RAM_SIZE, ram.get(), true);
	cpu.map(0xe8000, 0x08000, ram.get() + 0x8000, true);
	cpu.jit_attach(&jit_);
	if (config->sh2_interpreter)
		cpu.jit_enabled = false;

	wave_space.init(8, space_pulled_up, this);
	wave_space.map_memory(0, JD990_WAVE_ROM_SIZE, wave.get(), 0, false);
	Ep::Link link = { ep_irq, this };
	ep.init(&link, &wave_space.bus);
	tvf.init(JD990_SAMPLE_RATE);
	analog_out.init(&jd990_out_circuit, &analog_model_);
	if (!csp[0].init(&jit_, CSP_ERAM_DEFAULT) || !csp[1].init(&jit_, CSP_ERAM_MAX))
		return false;
	csp[1].set_eram_bits(JD990_CSP2_ERAM_BITS);
	sed.init();
	sed.set_memory_size(JD990_LCD_RAM);
	isp.init(&cpu, ram.get(), &sed, &ep);
	return true;
}

void Jd990::reset()
{
	cpu_fraction_ = 0;
	cpu_overshoot_ = 0;
	ctrl5_ = false;
	frame_ = 0;
	stable_since_ = 0;
	memset(out, 0, sizeof(out));
	analog_out.reset();
	midi_.reset();
	ep.reset();
	tvf.reset();
	csp[0].reset();
	csp[1].reset();
	sed.reset();
	lcd_seen_ = sed.generation;
	isp.reset();
	cpu.set_irq(H8500_IRQ0, false);
	cpu.reset();
	blank_ram_ = ram_blank();
}

/* ---------------------------------------------------------------- the frame */

bool Jd990::midi_take(void *user, int port, uint8_t byte)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	(void)port;
	if (b->cpu.sci[H8500_SCI1].rx_pending)
		return false;
	b->cpu.sci_rx(H8500_SCI1, byte);
	return true;
}

void Jd990::run_cpu()
{
	cpu_fraction_ += JD990_H8_CLOCK;
	const int32_t cycles = (int32_t)(cpu_fraction_ / JD990_SAMPLE_RATE) - cpu_overshoot_;
	cpu_fraction_ %= JD990_SAMPLE_RATE;
	if (cycles > 0)
	{
		const int ran = cpu.run(cycles);
		cpu_overshoot_ = ran > cycles ? ran - cycles : 0;
	}
	else
		cpu_overshoot_ = -cycles;
}

void Jd990::run_frame()
{
	ep.run();
	tvf.run(ep.out.data());
	ifcs_run(&csp[0], &csp[1], tvf.out.data(), out);
	if (analog_out.on)
		analog_out.run(out, JD990_SAMPLE_RATE);

	midi_.deliver(frame_, midi_take, this);
	isp.frame();
	run_cpu();

	if (sed.generation != lcd_seen_)
	{
		lcd_seen_ = sed.generation;
		stable_since_ = frame_;
	}
	frame_++;
}

bool Jd990::idle() const
{
	return sed.display_on && frame_ - stable_since_ >= (uint64_t)JD990_SAMPLE_RATE * JD990_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */
static const MatrixKey KEYS[] =
{
	{ SCEMU_BUTTON_PERFORM, matrix_key(0, 0) }, { SCEMU_BUTTON_PATCH, matrix_key(0, 1) }, { SCEMU_BUTTON_RHYTHM, matrix_key(0, 2) },
	{ SCEMU_BUTTON_PREVIEW, matrix_key(0, 4) }, { SCEMU_BUTTON_VALUE, matrix_key(0, 5) },
	{ SCEMU_BUTTON_UNDO, matrix_key(1, 0) }, { SCEMU_BUTTON_SYSTEM, matrix_key(1, 1) }, { SCEMU_BUTTON_EFFECTS_ON_OFF, matrix_key(1, 2) },
	{ SCEMU_BUTTON_F4, matrix_key(1, 4) }, { SCEMU_BUTTON_F5, matrix_key(1, 5) }, { SCEMU_BUTTON_F6, matrix_key(1, 6) },
	{ SCEMU_BUTTON_EXIT, matrix_key(1, 7) },
	{ SCEMU_BUTTON_USER, matrix_key(2, 0) }, { SCEMU_BUTTON_USER_CARD, matrix_key(2, 1) }, { SCEMU_BUTTON_SOUND_A, matrix_key(2, 2) },
	{ SCEMU_BUTTON_SOUND_B, matrix_key(2, 3) }, { SCEMU_BUTTON_UTILITY, matrix_key(2, 4) }, { SCEMU_BUTTON_F1, matrix_key(2, 5) },
	{ SCEMU_BUTTON_F2, matrix_key(2, 6) }, { SCEMU_BUTTON_F3, matrix_key(2, 7) },
	{ SCEMU_BUTTON_PART_1, matrix_key(3, 0) }, { SCEMU_BUTTON_PART_2, matrix_key(3, 1) }, { SCEMU_BUTTON_PART_3, matrix_key(3, 2) },
	{ SCEMU_BUTTON_PART_4, matrix_key(3, 3) }, { SCEMU_BUTTON_DEC, matrix_key(3, 4) }, { SCEMU_BUTTON_INC, matrix_key(3, 5) },
	{ SCEMU_BUTTON_PART_5, matrix_key(4, 0) }, { SCEMU_BUTTON_PART_6, matrix_key(4, 1) }, { SCEMU_BUTTON_PART_7, matrix_key(4, 2) },
	{ SCEMU_BUTTON_PART_8, matrix_key(4, 3) }, { SCEMU_BUTTON_CURSOR_RIGHT, matrix_key(4, 4) }, { SCEMU_BUTTON_CURSOR_UP, matrix_key(4, 5) },
	{ SCEMU_BUTTON_CURSOR_DOWN, matrix_key(4, 6) }, { SCEMU_BUTTON_CURSOR_LEFT, matrix_key(4, 7) },
};

void Jd990::button(scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(isp.keys, code, down);
}

void Jd990::dial(int steps)
{
	isp.encoder += steps;
}

uint32_t Jd990::leds() const { return isp.lamps; }

void Jd990::screen_text(char *text) const
{
	for (unsigned row = 0; row < JD990_SCREEN_ROWS; row++)
	{
		for (unsigned column = 0; column < JD990_SCREEN_COLUMNS; column++)
		{
			const uint8_t c = sed.memory[(sed.sad[0] + row * sed.ap + column) & (JD990_LCD_RAM - 1)];
			*text++ = c >= 0x20 && c < 0x7f ? (char)c : ' ';
		}
		*text++ = '\n';
	}
	*text = 0;
}

/* ---------------------------------------------------------------- factory preset from the panel */

bool Jd990::screen_shows(const char *what) const
{
	char text[JD990_SCREEN_TEXT_SIZE];
	screen_text(text);
	return sed.display_on && strstr(text, what) != nullptr;
}

bool Jd990::panel_shows(void *user, const char *text)
{
	return static_cast<const Jd990 *>(user)->screen_shows(text);
}

bool Jd990::factory_reset()
{
	PanelScript panel(*this, panel_shows, this);
	const auto tap = [&](scemu_button_t key)
	{
		button(key, true);
		panel.run(0.2);
		button(key, false);
		panel.run(0.3);
	};
	if (!panel.wait_for("Factory Preset", 20))
		return false;
	tap(SCEMU_BUTTON_F6);
	if (!panel.wait_for("OK ?", 5))
		return false;
	tap(SCEMU_BUTTON_F5);
	const uint64_t limit = frame_ + 60 * (uint64_t)JD990_SAMPLE_RATE;
	do
		run_frame();
	while (!(idle() && screen_shows("Play")) && frame_ < limit);
	if (frame_ >= limit)
		return false;
	blank_ram_ = false;
	return true;
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType Jd990::type = { Jd990::validate_roms, Jd990::fixes_known, Jd990::create };

std::unique_ptr<Board> Jd990::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<Jd990> b(new (std::nothrow) Jd990());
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

uint32_t Jd990::fixes() const { return fixes_; }
uint64_t Jd990::frame() const { return frame_; }
uint64_t Jd990::rom_id() const { return rom_id_; }
uint32_t Jd990::sample_rate() const { return JD990_SAMPLE_RATE; }
int Jd990::output_count() const { return JD990_OUTPUTS; }

int32_t Jd990::output(int pair, int channel) const
{
	return analog_out.on ? analog_out.out[pair * 2 + channel] : out[pair * 2 + channel];
}

analog::Stage *Jd990::analog() { return &analog_out; }
MidiQueue *Jd990::midi() { return &midi_; }

void Jd990::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

const scemu_lcd_t *Jd990::lcd()
{
	memset(&lcd_view_, 0, sizeof(lcd_view_));
	memset(lcd_view_.ddram, ' ', sizeof(lcd_view_.ddram));
	return &lcd_view_;
}

bool Jd990::bitmap(uint8_t *frame)
{
	sed.render(frame, JD990_SCREEN_WIDTH, JD990_SCREEN_HEIGHT);
	return true;
}

core::Size Jd990::bitmap_size() const
{
	return { JD990_SCREEN_WIDTH, JD990_SCREEN_HEIGHT };
}

uint32_t Jd990::bitmap_generation() const { return sed.generation; }
scemu_display_kind_t Jd990::display_kind() const { return SCEMU_DISPLAY_GRAPHIC; }
bool Jd990::memory_damaged() const { return blank_ram_; }
size_t Jd990::nvram_size() const { return JD990_RAM_SIZE; }

size_t Jd990::nvram_get(void *buffer, size_t size) const
{
	if (size < JD990_RAM_SIZE)
		return 0;
	memcpy(buffer, ram.get(), JD990_RAM_SIZE);
	return JD990_RAM_SIZE;
}

bool Jd990::nvram_set(const void *buffer, size_t size)
{
	if (size != JD990_RAM_SIZE)
		return false;
	memcpy(ram.get(), buffer, JD990_RAM_SIZE);
	blank_ram_ = ram_blank();
	return true;
}

/* ---------------------------------------------------------------- the state */

bool Jd990::state_restored(void *user)
{
	Jd990 *b = static_cast<Jd990 *>(user);
	b->cpu.set_irq(H8500_IRQ0, b->ep.irq);
	b->lcd_seen_ = b->sed.generation;
	return true;
}

void Jd990::state_register(StateRegistry *reg)
{
	reg->chunk("BRDJ");
	reg->var(1, cpu_fraction_);
	reg->var(2, cpu_overshoot_);
	reg->flag(3, ctrl5_);
	reg->array(4, out);
	reg->var(5, frame_);
	reg->var(6, stable_since_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("ISP ");
	isp.state(reg);

	reg->chunk("RAM ");
	reg->block(1, ram.get(), JD990_RAM_SIZE);
	reg->flag(2, blank_ram_);

	reg->chunk("CARD");
	reg->var(1, card.size);
	reg->flag(2, card.write_protected);
	reg->array(3, card.bytes);

	reg->chunk("EP  ");
	ep.state(reg);

	reg->chunk("TVF ");
	tvf.state(reg);

	for (unsigned n = 0; n < 2; n++)
	{
		reg->chunk("CSP", n + 1);
		csp[n].state(reg);
	}

	reg->chunk("LCD ");
	sed.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

void Jd990::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	if (space == SCEMU_SPACE_WAVE)
	{
		wave_space.peek(address, buffer, count, width);
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		uint8_t v = 0;
		for (int r = 0; r < cpu.region_count; r++)
		{
			const H8500::Region *g = &cpu.regions[r];
			if (a >= g->base && a - g->base < g->size)
			{
				v = g->data[a - g->base];
				break;
			}
		}
		buffer[n] = v;
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_JD990[] = { { "MIX OUT", "mix", true, false }, { "DIRECT OUT 1", "direct1", true, false }, { "DIRECT OUT 2", "direct2", true, false },
                                          { "DIRECT OUT 3", "direct3", true, false } };

/* each pair's jacks cross-wired through their contacts */
const scemu_jack_t OUT_JACKS_JD990[] = {
	{ "MIX L", "mix-l", 0, 0, 1, 0.50027 },
	{ "MIX R", "mix-r", 0, 1, 0, 0.50027 },
	{ "DIRECT 1 L", "direct-1-l", 1, 0, 3, 0.50027 },
	{ "DIRECT 1 R", "direct-1-r", 1, 1, 2, 0.50027 },
	{ "DIRECT 2 L", "direct-2-l", 2, 0, 5, 0.50027 },
	{ "DIRECT 2 R", "direct-2-r", 2, 1, 4, 0.50027 },
	{ "DIRECT 3 L", "direct-3-l", 3, 0, 7, 0.50027 },
	{ "DIRECT 3 R", "direct-3-r", 3, 1, 6, 0.50027 }
};

const Model MODELS[] = {
	{ 17, { SCEMU_MODEL("jd990", "JD-990", "JD"), .emulated = true, .headless = false, .sockets = { 1, 0, true, true, "M-256E" },
		  SCEMU_PAIRS(OUT_JD990, JD990_OUTPUTS), SCEMU_OUT_JACKS(OUT_JACKS_JD990), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants), .fixes = SCEMU_FIX_DT1_DP },
	  &Jd990::type, 4, 0, JD990_DATA_CARD_SIZE, false, true, false },
};

}

extern const Models jd990_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
