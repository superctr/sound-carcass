#include <algorithm>
#include <new>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "board/s760.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr int IO_SP = 0xc000;
constexpr int IO_SP_END = 0xc800;
constexpr int IO_TVF = 0xd000;
constexpr int IO_TVF_END = 0xd080;
constexpr int IO_MEQ = 0xdc00;
constexpr int IO_MEQ_END = 0xdc0c;
constexpr int IO_FDC = 0xe000;
constexpr int IO_FDC_END = 0xe004;
constexpr int IO_SPC = 0xe400;
constexpr int IO_SPC_END = 0xe420;
constexpr int IO_VDP = 0xe800;
constexpr int IO_VDP_END = 0xe820;
constexpr int IO_PANEL = 0xf000;
constexpr int IO_PANEL_END = 0xf020;
constexpr int IO_LCD = 0xf800;
constexpr int IO_LCD_END = 0xf804;

constexpr int PANEL_PORT_A = 0;
constexpr int PANEL_PORT_B = 1;
constexpr int PANEL_EXT_MODE = 3;
constexpr int PANEL_EXT = 4;
constexpr int PANEL_KEYS = 5;
constexpr int PANEL_LAMPS = 8;
constexpr int PANEL_DIAL = 9;
constexpr int OPTION_NONE = 0xc0;
constexpr int P1_VCOSEL = 0x20;
#define CD_IDENTITY "PLEXTOR CD-ROM PX-4XCS  "
constexpr int P1_RESET = 0xff;
constexpr int OPTION_OP760 = 0x00;
constexpr int EEPROM_CONTROLLER_WORD = 4;
constexpr int CONTROLLER_PANEL_LCD = 0x00;
constexpr int CONTROLLER_MOUSE_CRT = 0x01;
constexpr int CRT_BAR_ROWS = 8;

constexpr int LOADER_BANK = 0x0790;
constexpr int SYSTEM_ENTRY = 0xc000;
constexpr int BOOT_SIGNATURE_BYTES = 15;
#define BOOT_TYPE 'P'
constexpr int EEPROM_BOOT_WORD = 4;
constexpr int EEPROM_VERSION_WORD = 14;
constexpr int BOOT_FROM_FLOPPY = 0x08;
constexpr int PSW_I = 0x0200;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;


/* the boot ROMs whose floppy loader an instant boot takes the place of, by their hash */
typedef struct loader
{
	uint64_t id;
	uint16_t entry;
	uint16_t signature;
	uint16_t version;            /* the minor version's point and first digit in the EEPROM's "RolandVer. 1.016" */
} loader_t;

static const loader_t LOADERS[] =
{
	{ 0x8cc44392e96e22b4ull, 0x42f7, 0x5f5a, 0x302e },   /* 1.01 */
	{ 0x4ac8775c804ae266ull, 0x433b, 0x635a, 0x312e },   /* 1.11 */
};

static_assert(S760_SCSI_UNITS == S7_SCSI_UNITS && S760_EEPROM_BYTES == 2 * EE93C46_WORDS, "s7_shared.h's sizes");

static const uint32_t RATES[4] = { 44100, 44100, 48000, 32000 };

static const uint16_t EEPROM_DEFAULT[64] =
{
	0x0702, 0x0000, 0x0001, 0x0000, 0x0800, 0x0000, 0x2e31, 0x3030,
	0x6f52, 0x616c, 0x646e, 0x6556, 0x2e72, 0x3120, 0x302e, 0x3631,
	0x0100, 0x00ff, 0x0000, 0x0100, 0x0000, 0x0000, 0x00e1, 0x00e1,
	0x00e1, 0x00e1, 0x0000, 0x0000, 0x0001, 0x0000, 0x0000, 0x0000,
	0x7f08, 0x0000, 0x0001, 0x00ff, 0x0001, 0x3c3c, 0x3c3c, 0x7f7f,
	0x7f7f, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x1918, 0x1b1a, 0x1d1c, 0x1f1e, 0x4f4e, 0x5150, 0x5352, 0x5554,
	0x1110, 0x1312, 0x1514, 0x1716, 0x4746, 0x4948, 0x4b4a, 0x4d4c,
};

static void put_controller(uint16_t words[64], uint8_t controller)
{
	uint16_t *w = &words[EEPROM_CONTROLLER_WORD];
	*w = (*w & 0xff00) | controller;
}

void S760::eeprom_default(uint16_t words[64], bool option)
{
	memcpy(words, EEPROM_DEFAULT, sizeof(EEPROM_DEFAULT));
	put_controller(words, option ? CONTROLLER_MOUSE_CRT : CONTROLLER_PANEL_LCD);
}

/* the boot ROM clears an EEPROM without its own version, the Controller with it */
void S760::eeprom_fresh()
{
	eeprom_default(eeprom.data.data(), option_);
	if (loader_ >= 0)
		eeprom.data[EEPROM_VERSION_WORD] = LOADERS[loader_].version;
}

const char *S760::set_option_board(bool fitted)
{
	if (fitted == option_)
		return nullptr;
	option_ = fitted;
	put_controller(eeprom.data.data(), fitted ? CONTROLLER_MOUSE_CRT : CONTROLLER_PANEL_LCD);
	eeprom.written = true;
	return nullptr;
}

const char *S760::validate_roms(const scemu_roms_t *roms)
{
	size_t size;
	if (!s7_boot_rom(roms, &size) || size != S760_BOOT_ROM_SIZE)
		return "the boot ROM must be 32 KB";
	return nullptr;
}

/* ---------------------------------------------------------------- the sample clock */

void S760::set_rate(uint32_t rate)
{
	if (rate == rate_)
		return;
	rate_ = rate;
	sp.set_rate(rate);
	tvf.set_rate(rate);
	midi_.set_rate(rate);
}

/* ---------------------------------------------------------------- wave memory */

void S760::map_blocks(unsigned at, uint16_t *words, unsigned count)
{
	for (unsigned n = 0; n < count && at + n < SP_WAVE_BLOCKS; n++)
		sp.set_wave_block(at + n, words + (size_t)n * SP_BLOCK_WORDS);
}

void S760::wave_map()
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp.set_wave_block(blk, nullptr);
	const bool sel = wave_bank_ & 2, cnt = wave_bank_ & 1;
	uint16_t *const a = simm_[0].get(), *const bs = simm_[1].get();
	const size_t quarter = (size_t)0x10 * SP_BLOCK_WORDS;
	if (simm_mb_[1] == 16)
		map_blocks(0x00, bs, 0x80);
	else if (simm_mb_[1] == 8)
		map_blocks(0x40, bs, 0x40);
	if (simm_mb_[0] == 16 && !sel)
		map_blocks(0x80, a, 0x80);
	else if (simm_mb_[0] == 16)
	{
		map_blocks(0x80, a, 0x10);
		map_blocks(0xa0, a + 6 * quarter, 0x10);
	}
	else if (simm_mb_[0] == 8 && sel)
		map_blocks(0x80, a, 0x40);
	else if (simm_mb_[0] == 8)
	{
		map_blocks(0x80, a, 0x10);
		map_blocks(0xc0, a + 2 * quarter, 0x10);
	}
	if (!cnt && !sel)
		map_blocks(0x70, internal.get(), S760_INTERNAL_BLOCKS);
	else if (!cnt)
		for (unsigned at = 0xc0; at < SP_WAVE_BLOCKS; at += S760_INTERNAL_BLOCKS)
			map_blocks(at, internal.get(), S760_INTERNAL_BLOCKS);
}

const char *S760::fit_simm(int s, unsigned mb)
{
	if (mb == simm_mb_[s])
		return nullptr;
	std::unique_ptr<uint16_t[]> words;
	if (mb)
	{
		words.reset(new (std::nothrow) uint16_t[(size_t)mb << 19]());
		if (!words)
			return "out of memory for the wave memory";
	}
	simm_[s] = std::move(words);
	simm_mb_[s] = mb;
	wave_map();
	return nullptr;
}

const char *S760::set_simm(int slot, unsigned mb)
{
	if (slot < 0 || slot >= S760_SIMM_SOCKETS)
		return "no such SIMM socket";
	if (mb != 0 && mb != 8 && mb != 16)
		return "a SIMM is 8 or 16 MB";
	return fit_simm(slot, mb);
}

unsigned S760::simm(int slot) const
{
	return slot >= 0 && slot < S760_SIMM_SOCKETS ? simm_mb_[slot] : 0;
}

/* ---------------------------------------------------------------- drives */

const char *S760::set_system_disk(const void *image, size_t size)
{
	if (!image)
	{
		system_.reset();
		return nullptr;
	}
	if (size < S760_SYSTEM_BYTES)
		return "a system disk holds at least cylinders 0-56";
	std::unique_ptr<uint8_t[]> copy(new (std::nothrow) uint8_t[S760_SYSTEM_BYTES]);
	if (!copy)
		return "out of memory for the system disk";
	memcpy(copy.get(), image, S760_SYSTEM_BYTES);
	system_ = std::move(copy);
	return nullptr;
}

void S760::spc_dreq(void *user, bool state)
{
	S760 *b = static_cast<S760 *>(user);
	b->ga.set_dreq(S7_GA_DEVICE_SCSI, state);
}

void S760::fdc_intrq(void *user, bool state)
{
	S760 *b = static_cast<S760 *>(user);
	b->ga.irq(S7_GA_IRQ_FDC, state);
}

void S760::fdc_drq(void *user, bool state)
{
	S760 *b = static_cast<S760 *>(user);
	b->io_touched_ = true;
	b->ga.set_dreq(S7_GA_DEVICE_FDC, state);
}

void S760::fdc_motor(void *user, unsigned drive, bool on)
{
	S760 *b = static_cast<S760 *>(user);
	if (on)
		b->disk_wait_.reset();
	if (b->drive_event_)
		b->drive_event_(b->drive_user_, SCEMU_DRIVE_FLOPPY(drive), on ? SCEMU_DRIVE_MOTOR_ON : SCEMU_DRIVE_MOTOR_OFF,
		               b->fdc.drive[drive].present, b->frame_);
}

void S760::fdc_step(void *user, unsigned drive)
{
	S760 *b = static_cast<S760 *>(user);
	if (b->drive_event_)
		b->drive_event_(b->drive_user_, SCEMU_DRIVE_FLOPPY(drive), SCEMU_DRIVE_STEP, b->fdc.drive[drive].present, b->frame_);
}

/* ---------------------------------------------------------------- the gate array's side */

const uint8_t *S760::boot_page(void *user, uint32_t address)
{
	S760 *b = static_cast<S760 *>(user);
	return b->boot_.get() + (address & (S760_BOOT_ROM_SIZE - 1) & ~0xffu);
}

uint8_t S760::boot_read(void *user, uint32_t address)
{
	S760 *b = static_cast<S760 *>(user);
	return b->boot_[address & (S760_BOOT_ROM_SIZE - 1)];
}

uint8_t S760::dma_read(void *user, int device)
{
	S760 *b = static_cast<S760 *>(user);
	b->io_touched_ = true;
	if (device == S7_GA_DEVICE_SCSI)
		return b->spc.dma_read(b->cpu.states);
	return b->fdc.dma_read(b->cpu.states);
}

void S760::dma_write(void *user, int device, uint8_t data)
{
	S760 *b = static_cast<S760 *>(user);
	b->io_touched_ = true;
	if (device == S7_GA_DEVICE_SCSI)
		b->spc.dma_write(data, b->cpu.states);
	else
		b->fdc.dma_write(data, b->cpu.states);
}

uint16_t S760::wave_read(void *user)
{
	return static_cast<S760 *>(user)->sp.wave_data_r();
}

void S760::wave_write(void *user, uint16_t data)
{
	static_cast<S760 *>(user)->sp.wave_data_w(data, 0xffff);
}

void S760::fdc_tc(void *user, bool state)
{
	S760 *b = static_cast<S760 *>(user);
	if (state)
		b->fdc.terminal_count(b->cpu.states);
}

void S760::midi_tx(void *user, uint8_t data)
{
	S760 *b = static_cast<S760 *>(user);
	if (b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

void S760::sp_irq(void *user, bool state)
{
	S760 *b = static_cast<S760 *>(user);
	b->ga.irq(S7_GA_IRQ_SAMPLER, state);
}

void S760::meq_port3(void *user, int latch, uint32_t word)
{
	S760 *b = static_cast<S760 *>(user);
	b->sp.record_w((unsigned)latch ^ 1, word);
}

/* ---------------------------------------------------------------- the panel gate array */

uint8_t S760::panel_read(unsigned offset)
{
	switch (offset)
	{
	case PANEL_PORT_B:
		disk_wait_.sensed(frame_, rate_);
		return (fdc.disk_changed(0) || frame_ < swap_until_ ? 0x00 : 0x01) | (fdc.disk_hd(0) ? 0x00 : 0x02)
		                 | (option_ ? s7_digital_status(digital_rate_, digital_emphasis_) : 0x00);
	case PANEL_KEYS:
	{
		const uint8_t option = option_ ? OPTION_OP760 : OPTION_NONE;
		const uint8_t data = ((uint8_t)~keys_[key_row_ & 3] & 0x3f) | option;
		key_row_++;
		return data;
	}
	case PANEL_EXT:
		return option_ ? ext.read(cpu.states) : 0xff;
	case PANEL_DIAL:
		return dial_.read(0x02, 0x03);
	default:
		return panel_[offset];
	}
}

void S760::panel_write(unsigned offset, uint8_t data)
{
	if (offset == PANEL_PORT_A && ((data >> 4) & 3) != wave_bank_)
	{
		wave_bank_ = (data >> 4) & 3;
		wave_map();
	}
	else if (offset == PANEL_KEYS)
		key_row_ = data;
	else if (offset == PANEL_EXT_MODE && option_)
		ext.write_mode(data, cpu.states);
	else if (offset == PANEL_EXT && option_)
		ext.write(data, cpu.states);
	panel_[offset] = data;
}

/* ---------------------------------------------------------------- the I/O window */

uint16_t S760::io_read(void *user, uint16_t address, uint16_t mask)
{
	S760 *b = static_cast<S760 *>(user);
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
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			data = b->fdc.read((address - IO_FDC) >> 1, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			data = b->spc.read((address - IO_SPC) >> 1, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (b->option_ && (mask & 0x00ff))
			data = b->vdp.read((address - IO_VDP) >> 1, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			data = b->panel_read((address - IO_PANEL) >> 1);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
			data = address & 2 ? b->sed.data_read() : 0x00;
	}
	return data;
}

void S760::io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	S760 *b = static_cast<S760 *>(user);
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
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			b->fdc.write((address - IO_FDC) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		b->disk_wait_.reset();
		if (mask & 0x00ff)
			b->spc.write((address - IO_SPC) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (b->option_ && (mask & 0x00ff))
			b->vdp.write((address - IO_VDP) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			b->panel_write((address - IO_PANEL) >> 1, data);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
		{
			if (address & 2)
				b->sed.write_command(data);
			else
				b->sed.data_write(data);
		}
	}
}

/* ---------------------------------------------------------------- the ports */

uint8_t S760::read_port(void *user, int port)
{
	S760 *b = static_cast<S760 *>((static_cast<S7Ga *>(user))->link.user);
	if (port == 2)
		return 0x7f | (b->eeprom.data_out(b->cpu.states) ? 0x80 : 0x00);
	return 0xff;
}

uint32_t S760::clock_rate() const
{
	return (p1_ & P1_VCOSEL) && option_ && digital_rate_ ? digital_rate_ : RATES[p1_ >> 6];
}

void S760::write_port(void *user, int port, uint8_t latch)
{
	S760 *b = static_cast<S760 *>((static_cast<S7Ga *>(user))->link.user);
	if (port != 1)
		return;
	b->p1_ = latch;
	b->set_rate(b->clock_rate());
	b->eeprom.write_pins(latch & 1, (latch >> 1) & 1, (latch >> 2) & 1, b->cpu.states);
}

/* ---------------------------------------------------------------- lifetime */

bool S760::init(const scemu_roms_t *roms, const scemu_config_t *config)
{
	analog_out.init(&xv_out_circuits[XV_OUT_S760], &analog_model_);
	analog_in.init(&s7_in_s760_circuit, &analog_in_model_);
	analog_out.join(&analog_in);
	jit_.init(config);
	midi_.init(S760_MIDI_PORTS, S760_DEFAULT_RATE);
	boot_.reset(new (std::nothrow) uint8_t[S760_BOOT_ROM_SIZE]);
	dram.reset(new (std::nothrow) uint8_t[S7_GA_DRAM_SIZE]());
	internal.reset(new (std::nothrow) uint16_t[(size_t)S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS]());
	if (!boot_ || !dram || !internal)
		return false;
	size_t size;
	const void *rom = s7_boot_rom(roms, &size);
	memcpy(boot_.get(), rom, S760_BOOT_ROM_SIZE);

	rom_id_ = wave_hash_add(WAVE_ID_SEED, rom, size);
	for (int n = 0; n < std::ssize(LOADERS); n++)
		if (LOADERS[n].id == rom_id_)
			loader_ = n;

	const S7Ga::Link link = { boot_page, boot_read, nullptr, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, fdc_tc, midi_tx, this };
	ga.init(&cpu, dram.get(), S760_STATE_CLOCK, &link);
	I80c196kb::Bus bus;
	bus = {};
	ga.bus(&bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	cpu.init(&bus);

	const Sp::Link sl = { sp_irq, this };
	sp.init(&sl, S760_DEFAULT_RATE, false);
	tvf.init(S760_DEFAULT_RATE);
	rate_ = S760_DEFAULT_RATE;
	if (!meq.init(&jit_))
		return false;
	meq_ok_ = true;
	meq.set_serial_right_first(1, true);
	meq.set_port3_callback(meq_port3, this);

	const Upd765::Link fl = { fdc_intrq, fdc_drq, fdc_motor, fdc_step, this };
	const Upd765::Config fc = { S760_FLOPPY_DRIVES, true, true, 255 };
	fdc.init(S760_STATE_CLOCK, &fc, &fl);

	const Mb89352::Link ml = { nullptr, spc_dreq, this };
	spc.init(S760_STATE_CLOCK, 8000000u, &ml);
	const ScsiHost::Port hp = spc.host_port();
	initiator.init(S760_STATE_CLOCK, &hp);
	spc.attach_host(&initiator);
	scsi.init();

	sed.init();
	sed.set_memory_size(S760_LCD_RAM);
	vdp.init(S760_STATE_CLOCK);
	eeprom.init(S760_STATE_CLOCK);
	eeprom_fresh();
	ext.init(S760_STATE_CLOCK);
	return true;
}

S760::~S760()
{
}

void S760::reset()
{
	analog_out.reset();
	frame_ = 0;
	stable_since_ = 0;
	lcd_hash_ = 0;
	lcd_content_ = false;
	crt_generation_ = 0;
	crt_since_ = 0;
	system_since_ = 0;
	disk_wait_.reset();
	swap_until_ = 0;
	state_rest_ = 0;
	p1_ = P1_RESET;
	key_row_ = 0;
	dial_.pending = 0;
	dial_.idle = 0;
	io_touched_ = false;
	trap_armed_ = loader_ >= 0;
	std::ranges::fill(panel_, 0);
	memset(out_, 0, sizeof(out_));
	midi_.reset();

	set_rate(S760_DEFAULT_RATE);
	wave_bank_ = 0;
	wave_map();
	sp.reset();
	tvf.reset();
	meq.reset();
	sed.reset();
	eeprom.reset();
	ga.reset();
	cpu.states = 0;
	cpu.reset();
	cpu.states = 0;
	set_rate(S760_DEFAULT_RATE);
	fdc.reset(0);
	initiator.abort();
	spc.reset(0);
	vdp.reset(0);
	ext.reset(0);
	pointer_.pending = false;
	scsi.reset();
	ga.map();
	frame_end_ = 0;
}

/* ---------------------------------------------------------------- the instant boot */

bool S760::system_disk_fits() const
{
	const uint8_t *sector = system_.get();
	return !memcmp(sector, boot_.get() + LOADERS[loader_].signature, BOOT_SIGNATURE_BYTES) && sector[BOOT_SIGNATURE_BYTES] == BOOT_TYPE;
}

void S760::instant_boot()
{
	trap_armed_ = false;
	if (!system_ || loader_ < 0 || !system_disk_fits())
		return;
	memcpy(dram.get(), system_.get() + S760_SYSTEM_FIRST, S760_SYSTEM_BYTES - S760_SYSTEM_FIRST);
	uint16_t *w = &eeprom.data[EEPROM_BOOT_WORD];
	*w = (*w & 0x00ff) | (BOOT_FROM_FLOPPY << 8);
	eeprom.written = true;
	ga.write(3, 0x0000, 0xffff);
	cpu.psw &= ~PSW_I;
	cpu.pc = SYSTEM_ENTRY;
}

bool S760::at_loader() const
{
	return cpu.pc == LOADERS[loader_].entry && ga.regs[1] == LOADER_BANK;
}

/* ---------------------------------------------------------------- the frame */

bool S760::midi_take(void *user, int port, uint8_t byte)
{
	S760 *b = static_cast<S760 *>(user);
	(void)port;
	return b->ga.receive_midi(byte);
}

void S760::run_cpu(uint64_t target)
{
	I80c196kb *const c = &cpu;
	while (c->states < target)
	{
		uint64_t limit = target;
		const uint64_t spc_at = spc.next_event(), fdc_at = fdc.next_event();
		if (spc_at > c->states && spc_at < limit)
			limit = spc_at;
		if (fdc_at > c->states && fdc_at < limit)
			limit = fdc_at;
		io_touched_ = false;
		if (trap_armed_)
			while (c->states < limit && !io_touched_)
			{
				if (at_loader())
				{
					instant_boot();
					break;
				}
				c->step();
			}
		else if (pointer_.pending)
			while (c->states < limit && !io_touched_ && pointer_.pending)
			{
				pointer_.watch(&ga);
				c->step();
			}
		else
			while (c->states < limit && !io_touched_)
				c->step();
		spc.advance(c->states);
		fdc.advance(c->states);
	}
}

/* a page of the system's has its title bar dark at the top left; the boot ROM's screens and the system's start-up
 * messages have none */
uint32_t S760::lcd_hash(bool *page) const
{
	uint8_t dots[S760_SCREEN_WIDTH * S760_SCREEN_HEIGHT];
	sed.render(dots, S760_SCREEN_WIDTH, S760_SCREEN_HEIGHT);
	const uint32_t h = s7_dots_hash(dots, sizeof(dots));
	*page = true;
	for (unsigned x = 0; x < 6; x++)
		*page &= dots[x] != 0;
	return h;
}

/* a page of the system's on the CRT has its menu bar along the top, in more than one colour; the boot ROM's and the
 * start-up's screens have a plain top row */
bool S760::crt_page() const
{
	uint8_t codes[CRT_BAR_ROWS * RF5C16_WIDTH];
	vdp.render_rows(codes, 0, CRT_BAR_ROWS);
	unsigned count[16] = { 0 }, most = 0;
	for (size_t n = 0; n < sizeof(codes); n++)
		if (++count[codes[n]] > most)
			most = count[codes[n]];
	return most < sizeof(codes) * 9 / 10;
}

void S760::run_sound()
{
	sp.run(nullptr);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += sp.out[v];
	tvf.run(in);
	for (int v = 0; v < MEQ_VOICES; v++)
		meq.set_voice(v, meq_word(tvf_output_float(tvf.out[v]) * 0.5f));
	const int32_t *adc = in_[0];
	if (analog_out.on)
	{
		analog_in.run(in_[0], rate_);
		adc = analog_in.out;
	}
	meq.set_serial(0, adc[0], adc[1]);
	if (option_)
		meq.set_serial(1, in_[1][0], in_[1][1]);
	meq.run_sample();
	out_[0][0] = meq.output(0, 3);
	out_[0][1] = meq.output(0, 1);
	out_[1][0] = meq.output(1, 3);
	out_[1][1] = meq.output(1, 1);
	out_[2][0] = meq.output(0, 0);
	out_[2][1] = meq.output(0, 2);
	out_[3][0] = meq.output(1, 0);
	out_[3][1] = meq.output(1, 2);
}

void S760::run_frame()
{
	midi_.deliver(frame_, midi_take, this);
	initiator.service(cpu.states);
	ext.advance(cpu.states);
	pointer_.apply(&ga, frame_, rate_);

	state_rest_ += S760_STATE_CLOCK;
	frame_end_ += state_rest_ / rate_;
	state_rest_ %= rate_;
	run_cpu(frame_end_);
	run_sound();

	if ((frame_ & 1023) == 0)
	{
		bool content;
		const uint32_t h = lcd_hash(&content);
		content = content || (option_ && crt_page());
		const uint32_t g = vdp.generation;
		if (g != crt_generation_)
		{
			crt_generation_ = g;
			crt_since_ = frame_;
		}
		if (h != lcd_hash_ || !content)
		{
			lcd_hash_ = h;
			stable_since_ = frame_;
		}
		lcd_content_ = content;
		if (!system_since_ && !s7_ga_boot(ga.regs[0]))
			system_since_ = frame_;
	}
	if (analog_out.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = out_[n >> 1][n & 1];
		analog_out.run(words, rate_);
	}
	frame_++;
}

/* the system is up: DRAM's program running (window 0000 off the boot ROM), a page of its own drawn on the LCD or the
 * CRT, and both settled; or the boot ROM waits for a system disk */
bool S760::idle() const
{
	if (!system_since_)
		return disk_wait_.holds(frame_, rate_);
	const uint64_t settle = (uint64_t)rate_ * S760_SETTLE_SECONDS;
	return lcd_content_ && frame_ - stable_since_ >= settle
	       && frame_ - crt_since_ >= settle;
}

/* ---------------------------------------------------------------- the panel */

static const S7Key KEYS[] =
{
	{ SCEMU_BUTTON_COMMAND, 0, 0 }, { SCEMU_BUTTON_DEC, 0, 1 }, { SCEMU_BUTTON_INC, 0, 2 }, { SCEMU_BUTTON_CURSOR_RIGHT, 0, 3 },
	{ SCEMU_BUTTON_VALUE, 0, 4 }, { SCEMU_BUTTON_PREVIEW, 0, 5 },
	{ SCEMU_BUTTON_MODE, 1, 0 }, { SCEMU_BUTTON_EXIT, 1, 1 }, { SCEMU_BUTTON_CURSOR_UP, 1, 2 },
	{ SCEMU_BUTTON_F1, 2, 0 }, { SCEMU_BUTTON_F3, 2, 1 }, { SCEMU_BUTTON_CURSOR_LEFT, 2, 2 },
	{ SCEMU_BUTTON_F2, 3, 0 }, { SCEMU_BUTTON_SHIFT, 3, 1 }, { SCEMU_BUTTON_CURSOR_DOWN, 3, 2 },
};

void S760::button(scemu_button_t button, bool down)
{
	s7_press(KEYS, keys_, button, down);
}


/* ---------------------------------------------------------------- the factory state */

bool S760::factory_reset()
{
	eeprom_fresh();
	reset();
	const uint64_t limit = 120 * (uint64_t)S760_DEFAULT_RATE;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* ---------------------------------------------------------------- the state */

void S760::wave_put(StateWriter *w, void *user)
{
	S760 *b = static_cast<S760 *>(user);
	s7_put_wave(w, b->internal.get(), S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS);
	for (int s = 0; s < S760_SIMM_SOCKETS; s++)
	{
		w->put8(b->simm_mb_[s]);
		if (b->simm_mb_[s])
			s7_put_wave(w, b->simm_[s].get(), (uint32_t)b->simm_mb_[s] << 19);
	}
}

void S760::wave_get(StateReader *r, void *user)
{
	S760 *b = static_cast<S760 *>(user);
	s7_get_wave(r, b->internal.get(), S760_INTERNAL_BLOCKS * SP_BLOCK_WORDS);
	for (int s = 0; s < S760_SIMM_SOCKETS && r->ok; s++)
	{
		const unsigned mb = r->get8();
		if ((mb != 0 && mb != 8 && mb != 16) || b->fit_simm(s, mb))
		{
			r->ok = false;
			return;
		}
		if (mb)
			s7_get_wave(r, b->simm_[s].get(), (uint32_t)mb << 19);
	}
}

bool S760::state_restored(void *user)
{
	S760 *b = static_cast<S760 *>(user);
	const uint32_t rate = b->rate_;
	b->rate_ = 0;
	b->set_rate(rate);
	b->wave_map();
	b->ga.map();
	b->crt_generation_ = b->vdp.generation;
	b->ext.restored();
	b->pointer_.pending = false;
	return true;
}

void S760::state_register(StateRegistry *reg)
{
	reg->chunk("BRD6");
	reg->var(1, rate_);
	reg->var(2, state_rest_);
	reg->var(3, frame_end_);
	reg->var(4, p1_);
	reg->array(5, panel_);
	reg->var(6, key_row_);
	reg->array(7, keys_);
	reg->var(8, wave_bank_);
	reg->var(9, dial_.pending);
	reg->var(10, dial_.idle);
	reg->flag(11, trap_armed_);
	reg->var(12, frame_);
	reg->var(13, stable_since_);
	reg->var(14, lcd_hash_);
	reg->flag(15, lcd_content_);
	reg->var(16, crt_since_);
	reg->var(17, system_since_);
	reg->flag(18, option_);
	reg->var(core::state_hint(19), disk_wait_.since);
	reg->var(core::state_hint(20), disk_wait_.last);
	reg->var(core::state_hint(21), swap_until_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), S7_GA_DRAM_SIZE);

	reg->chunk("GA7 ");
	ga.state(reg);

	reg->chunk("EEPR");
	eeprom.state(reg);

	reg->chunk("SP  ");
	sp.state(reg);

	reg->chunk("TVF ");
	tvf.state(reg);

	reg->chunk("MEQ ");
	meq.state(reg);

	reg->chunk("WAVE");
	reg->custom(1, wave_put, wave_get, this);

	reg->chunk("LCD ");
	sed.state(reg);

	reg->chunk("VDP ");
	vdp.state(reg);

	reg->chunk("EXT ");
	ext.state(reg);

	reg->chunk("FDC ");
	fdc.state(reg);

	reg->chunk("SPC ");
	spc.state(reg);
	scsi.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType S760::type = { S760::validate_roms, nullptr, S760::create };

std::unique_ptr<Board> S760::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	std::unique_ptr<S760> b(new (std::nothrow) S760());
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

int32_t S760::output(int pair, int channel) const
{
	if (pair < 0 || pair >= S760_OUTPUTS)
		return 0;
	return analog_out.on && pair < 2 ? analog_out.out[pair * 2 + (channel & 1)] : out_[pair][channel & 1];
}

void S760::input(int pair, int32_t left, int32_t right)
{
	if (pair >= 0 && pair < S760_INPUTS)
	{
		in_[pair][0] = left;
		in_[pair][1] = right;
	}
}

void S760::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

uint32_t S760::leds() const
{
	static const uint8_t LAMPS[7] = { SCEMU_S7_LED_COMMAND, SCEMU_S7_LED_COMMAND_RED, SCEMU_S7_LED_MODE, SCEMU_S7_LED_SHIFT,
	                                  SCEMU_S7_LED_F1, SCEMU_S7_LED_F2, SCEMU_S7_LED_F3 };
	uint32_t leds = 0;
	for (int n = 0; n < 7; n++)
		if (panel_[PANEL_LAMPS] & (1u << n))
			leds |= 1u << LAMPS[n];
	if (!(panel_[PANEL_PORT_A] & 0x80))
		leds |= 1u << SCEMU_S7_LED_MIDI;
	if (!(panel_[PANEL_PORT_A] & 0x40))
		leds |= 1u << SCEMU_S7_LED_SCSI;
	if (fdc.drive[0].motor)
		leds |= 1u << SCEMU_S7_LED_DRIVE;
	return leds;
}

bool S760::bitmap(uint8_t *frame)
{
	sed.render(frame, S760_SCREEN_WIDTH, S760_SCREEN_HEIGHT);
	return true;
}

core::Size S760::bitmap_size() const
{
	return { S760_SCREEN_WIDTH, S760_SCREEN_HEIGHT };
}

size_t S760::nvram_get(void *buffer, size_t size) const
{
	return s7_eeprom_get(eeprom, buffer, size);
}

bool S760::nvram_set(const void *buffer, size_t size)
{
	return s7_eeprom_set(eeprom, buffer, size);
}

bool S760::clear_memory()
{
	eeprom_fresh();
	return true;
}

ScsiTarget *S760::cd_drive(int drive)
{
	return scsi.cd_drive(drive);
}

const char *S760::set_digital_input(int pair, uint32_t rate, bool emphasis)
{
	(void)pair;
	if (!s7_digital_rate_ok(rate))
		return "a digital input runs at 44100, 48000 or 32000 Hz";
	digital_rate_ = rate;
	digital_emphasis_ = emphasis;
	if (p1_ != P1_RESET)
		set_rate(clock_rate());
	return nullptr;
}

int S760::controller() const
{
	return eeprom.data[EEPROM_CONTROLLER_WORD] & 0xff;
}

void S760::set_controller(int controller)
{
	put_controller(eeprom.data.data(), controller);
	eeprom.written = true;
}

static const scemu_video_output_t VIDEO[] = { { "CRT", "crt", 4, 3 } };

const scemu_video_output_t *S760::video_outputs(int *count) const
{
	*count = option_ ? 1 : 0;
	return VIDEO;
}

core::Size S760::video_size(int output) const
{
	(void)output;
	return { RF5C16_WIDTH, RF5C16_HEIGHT };
}

void S760::video(int output, uint8_t *rgba)
{
	(void)output;
	vdp.render_rgba(S760_CRT_MIDDLE, rgba);
}

uint32_t S760::video_generation(int output) const
{
	(void)output;
	return vdp.generation;
}

const char *S760::set_ext_port(scemu_ext_port_t device)
{
	if ((unsigned)device > SCEMU_EXT_PORT_REMOTE_MOUSE)
		return "no such device for the port";
	ext.plug(device, cpu.states);
	return nullptr;
}

void S760::mouse(int dx, int dy, unsigned buttons)
{
	ext.move_mouse(dx, dy, buttons);
}

bool S760::pointer_set(int output, int x, int y)
{
	return option_ && output == 0 && pointer_.set_dots(&ga, &vdp, frame_, rate_, x, y);
}

std::optional<PointerAt> S760::pointer_get()
{
	if (!option_)
		return std::nullopt;
	const std::optional<core::Point> p = pointer_.get_dots(&ga, &vdp, frame_, rate_);
	return p ? std::optional<PointerAt>(PointerAt{ 0, p->x, p->y }) : std::nullopt;
}

void S760::remote_key(scemu_remote_key_t key, bool down)
{
	ext.remote_key(key, down);
}

void S760::remote_dial(int steps)
{
	ext.remote_dial(steps);
}

uint32_t S760::remote_leds() const
{
	return ext.remote_leds();
}

void S760::set_drive_events(void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame), void *user)
{
	drive_event_ = fn;
	drive_user_ = user;
}

/* asking for another disk, the boot ROM waits to see the drive empty: a disk put in another's place comes a second after it */
const char *S760::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0) && kind != SCEMU_MEDIUM_NONE && fdc.has_disk(0) && frame_ && !system_since_)
		swap_until_ = frame_ + (uint64_t)rate_ * S7_SWAP_SECONDS;
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return fdc.insert(0, kind == SCEMU_MEDIUM_NONE ? nullptr : media, cpu.states);
	return scsi.set(spc, drive, kind, media, S760_CD_SPEED, CD_IDENTITY);
}

scemu_medium_kind_t S760::medium(int drive) const
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return fdc.has_disk(0) ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
	return scsi.medium(drive);
}

void S760::set_cd_speed(int drive, unsigned speed)
{
	scsi.set_cd_speed(drive, speed);
}

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot ROM at 100000 (mirrored); the wave space a
 * word an address, as MAME's share holds it: the 2 MB on the board, socket A from 100000, socket B from 900000; and
 * from S7_WAVE_AS_CHIP as the voice chip addresses it */
uint16_t S760::wave_word(uint32_t a) const
{
	if (a < 0x100000u)
		return internal[a];
	const int s = a < 0x900000u ? 0 : 1;
	const uint32_t o = a - (s ? 0x900000u : 0x100000u);
	return simm_[s] && o < ((uint32_t)simm_mb_[s] << 19) ? simm_[s][o] : 0;
}

void S760::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		if (space == SCEMU_SPACE_WAVE)
		{
			const uint16_t word = a >= S7_WAVE_AS_CHIP ? sp.wave_peek(a - S7_WAVE_AS_CHIP) : wave_word(a);
			if (width == 16)
			{
				buffer[2 * n] = word;
				buffer[2 * n + 1] = word >> 8;
			}
			else
				buffer[n] = word;
		}
		else
		{
			const uint32_t p = a & 0x1fffff;
			buffer[n] = p < S7_GA_DRAM_SIZE ? dram[p] : boot_[p & (S760_BOOT_ROM_SIZE - 1)];
		}
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_S760[] = { { "STEREO OUT 1", "out1", true, false }, { "STEREO OUT 2", "out2", true, false },
                                         { "DIGITAL OUT 1", "digital1", false, true }, { "DIGITAL OUT 2", "digital2", false, true } };
const scemu_pair_t IN_S760[] = { { "INPUT", "in", true, false }, { "DIGITAL IN", "digital", false, true } };
const scemu_jack_t JACKS_S760[] = { { "INPUT L (MONO)", "in-l", 0, 0, -1 }, { "INPUT R", "in-r", 0, 1, -1 } };

/* STEREO OUT 1's jacks cross-wired through their contacts, 2's not connected */
const scemu_jack_t OUT_JACKS_S760[] = {
	{ "STEREO OUT 1 L (MONO)", "out-1-l", 0, 0, 1, 0.50039 },
	{ "STEREO OUT 1 R", "out-1-r", 0, 1, 0, 0.50039 },
	{ "STEREO OUT 2 L", "out-2-l", 1, 0, -1 },
	{ "STEREO OUT 2 R", "out-2-r", 1, 1, -1 }
};

const Model MODELS[] = {
	{ 28, { SCEMU_MODEL("s760", "S-760", "S-7xx"), .emulated = true, .headless = false,
		  .sockets = { .simm_slots = S760_SIMM_SOCKETS, .scsi_ids = S760_SCSI_UNITS, .cd_speed = S760_CD_SPEED,
		               .floppy_drives = S760_FLOPPY_DRIVES, .option_board = "OP-760-1", .ext_port = "EXT CTRL" },
		  SCEMU_PAIRS(OUT_S760, 4), .inputs = IN_S760, .input_count = S760_INPUTS, SCEMU_JACKS(JACKS_S760), SCEMU_OUT_JACKS(OUT_JACKS_S760), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants),
		  .category = "Samplers", .cd_input = true },
	  &S760::type, 25, 0, 0, true, false, false },
};

}

extern const Models s760_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
