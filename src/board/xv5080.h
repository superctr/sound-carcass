#ifndef SCEMU_XV5080_H
#define SCEMU_XV5080_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "periph/sed1335.h"
#include "periph/esp53c9x.h"
#include "periph/smartmedia.h"
#include "periph/scsi.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/tc160g22af.h"
#include "analog/xv_out.h"

namespace scemu::core
{
class StateRegistry;
class StateWriter;
class StateReader;
}

namespace scemu::board
{

/* The XV-5080 board.  One frame of the XV chips' sample clock is the unit of time (44.1 kHz, or 48 kHz when the
 * firmware selects it): the SH7042A runs its share of 33 MHz, the gate array ticks, the SCSI controller runs its
 * share of 25 MHz and chip #0 produces its sample and then #1, which #0's frame clocks. */

#define XV5080_SH2_CLOCK 33000000u
#define XV5080_ESP_CLOCK 25000000u
#define XV5080_CLOCK_44K 16934400u
#define XV5080_CLOCK_48K 18432000u
#define XV5080_DEFAULT_RATE 44100u

#define XV5080_BOOT_ROM_SIZE 0x40000
#define XV5080_PROGRAM_ROM_SIZE 0x200000
#define XV5080_WAVE_ROM_SIZE 0x2000000
#define XV5080_WINDOW_BASE 0x00400000u
#define XV5080_WINDOW_SIZE 0x00400000u
#define XV5080_DRAM_SIZE 0x400000
#define XV5080_SRAM_SIZE 0x40000
#define XV5080_OUTPUTS 4
#define XV5080_MIDI_PORTS 2
#define XV5080_SETTLE_SECONDS 4u
#define XV5080_SCREEN_WIDTH 320
#define XV5080_SCREEN_HEIGHT 80

#define XV5080_SRJV80_SLOTS 4
#define XV5080_SRX_SLOTS 4
#define XV5080_SRJV80_CELLS 0x800000u
#define XV5080_SRX_CELLS 0x1000000u

#define XV5080_DISPLAY_REQUEST_CYCLES 1320u
#define XV5080_DISPLAY_TAKEN_CYCLES 33u
#define XV5080_DISPLAY_PROBE_CYCLES 4u
#define XV5080_ESP_SLICE_CYCLES 64u

#define XV5080_IPC_SIZE 0x100

#define XV5080_SIMM_SLOTS 2
#define XV5080_SIMM_BASE 0x0c000000u
#define XV5080_SIMM_WINDOW 0x02000000u
#define XV5080_SCSI_UNITS 7
#define XV5080_CD_SPEED 48
#define XV5080_SCSI_DMA 0

class Xv5080 final : public Board, public Slots, public DataCard, public Simms, public Drives
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static uint32_t fixes_known(const void *rom, size_t size);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Xv5080(const Xv5080 &) = delete;
	Xv5080 &operator=(const Xv5080 &) = delete;

	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	/* a SIMM slot's module, 16, 32 or 64 MB, or none with 0; a slot whose size changes starts cleared */
	const char *set_simm(int slot, unsigned mb) override;
	unsigned simm(int slot) const override;
	/* a unit at a SCSI ID (0-6): a disk or a CD-ROM drive over its medium (a drive with none is empty), or none */
	const char *set_scsi(int id, bool present, periph::ScsiTarget::Kind kind, const core::Media *media);
	bool has_scsi(int id) const;
	void set_cd_speed(int drive, unsigned speed) override;
	/* MAME's two simplifications: the M38881 window as plain RAM and a selection nobody takes ending in about 200 us
	 * rather than the programmed time (Esp53c9x::set_fast_selection_timeout); the traces and the traffic of MAME's
	 * machine are compared with them on. */
	void set_mame_compat(bool on);
	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint32_t leds() const override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t fixes() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	const char *set_data_card(const void *image, size_t size, bool write_protected) override;
	void set_data_card_protect(bool write_protected) override;
	bool has_data_card() const override;
	bool data_card_protected() const override;
	uint32_t data_card_writes() const override;
	size_t data_card_get(void *buffer, size_t size) const override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	periph::ScsiTarget *cd_drive(int drive) override;
	periph::ScsiHost *scsi_host() override { return &initiator; }
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	bool memory_damaged() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	int unit_setting(const char *key) const override;
	const char *set_unit_setting(const char *key, int value) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return this; }
	Simms *simms() override { return this; }
	Drives *drives() override { return this; }

	/* a write to the display controller has started its request timer again, for the tests */
	bool display_rearm() const { return display_rearm_; }

	std::unique_ptr<uint8_t[]> boot_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint16_t[]> wave_cells;
	std::unique_ptr<uint8_t[]> window;
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint8_t[]> sram;
	core::Space wave{};
	cpu::Sh2 cpu{};
	dsp::Xv chip[2]{};
	periph::Tc160g22af ga{};
	periph::Sed1335 sed{};
	periph::Esp53c9x esp{};
	periph::Smartmedia card{};
	periph::ScsiTarget scsi[XV5080_SCSI_UNITS]{};
	periph::ScsiHost initiator{};
	analog::Stage analog_out{};

private:
	/* a wave expansion board's socket: its image descrambled, and the first cell of its window */
	struct Slot
	{
		std::unique_ptr<uint8_t[]> image;
		uint32_t size = 0;
		uint32_t first = 0;
	};

	Xv5080() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void update_rom_id();
	void simm_map(int slot);
	uint8_t ipc_read(uint32_t offset) const;
	void ipc_write(uint32_t offset, uint8_t data);
	void ipc_reset();
	void ga_write(uint32_t reg, uint8_t data);
	void esp_sync();
	void esp_dack();
	uint8_t esp_dma_take();
	void esp_dma_give(uint8_t data);
	uint8_t card_read();
	void card_write(uint8_t data);
	void apply_fixes(uint32_t wanted);
	bool text_has(const char *text) const;
	void run_seconds(double seconds);
	bool tap(scemu_button_t button);
	const char *card_insert(const core::Media *media, const void *image, size_t size, bool write_protected);
	static void simm_put(core::StateWriter *w, void *user);
	static void simm_get(core::StateReader *r, void *user);
	static void chip0_irq(void *user, bool state);
	static void chip1_irq(void *user, bool state);
	static void esp_irq(void *user, bool state);
	static void esp_drq(void *user, bool state);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint16_t bus_read_port(void *user, int port);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);
	static void card_back_put(core::StateWriter *w, void *user);
	static void card_back_get(core::StateReader *r, void *user);

	core::JitAlloc jit_{};
	uint64_t base_id_{};
	uint64_t rom_id_{};

	Slot srjv80_[XV5080_SRJV80_SLOTS];
	Slot srx_[XV5080_SRX_SLOTS];
	uint64_t board_id_[XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS]{};
	bool board_present_[XV5080_SRJV80_SLOTS + XV5080_SRX_SLOTS]{};

	uint32_t cpu_overshoot_{};
	uint64_t cycle_acc_{};
	uint64_t esp_acc_{};
	uint64_t card_busy_until_{};           /* the CPU's cycle the card's R/B line rises after a page program or block erase */
	uint64_t card_back_{};                 /* the CPU's cycle the card is sensed again after a state's load or a swap */
	std::unique_ptr<uint16_t[]> simm_[XV5080_SIMM_SLOTS];
	uint8_t simm_mb_[XV5080_SIMM_SLOTS]{};
	bool scsi_present_[XV5080_SCSI_UNITS]{};
	bool scsi_drq_{};
	uint64_t esp_mark_{};

	uint8_t ipc_[XV5080_IPC_SIZE]{};
	bool ipc_ram_{};

	uint32_t display_cycles_{};
	bool display_probe_{};
	bool display_rearm_{};
	bool damaged_{};
	uint32_t fixes_{};              /* SCEMU_FIX_* made to the on-chip ROM */

	uint64_t frame_{};
	analog::Linear analog_model_{};
	uint64_t stable_since_{};
	uint32_t sed_seen_{};
	scemu_lcd_t lcd_view_{};
	Sh2Midi midi_{};
};


}

#endif
