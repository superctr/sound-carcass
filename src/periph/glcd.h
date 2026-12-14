#ifndef SCEMU_GLCD_H
#define SCEMU_GLCD_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

constexpr int GLCD_WIDTH = 160;
constexpr int GLCD_HEIGHT = 64;

/* SED1335F0B graphic LCD controller with 32 KB of its own SRAM, behind the
 * SC-8850's 160 x 64 panel. */
class Glcd
{
public:
	/* The screen-side copy of the graphic page: 64 lines of 27 bytes, six dots to a byte, bit 7 of byte 0 the leftmost dot
	 * of a line; the last two dots of byte 26 hang off the 160 dot panel. */
	struct Frame
	{
		std::array<uint8_t, 64 * 27> bitmap;
		bool display_on;
		bool changed;
	};

	void init();
	void reset();
	uint8_t read(uint32_t offset);
	void write(uint32_t offset, uint8_t data);
	void frame();
	const Frame *screen();
	void state(core::StateRegistry *reg);

	Frame out;
	std::array<uint8_t, 0x8000> vram;

	uint8_t command;
	uint8_t param;

	bool display;
	bool sleep;
	bool dirty;

	uint8_t m0, m1, m2, ws, iv, wf;
	uint8_t fx, fy;
	uint16_t cr, tcr, lf, ap;

	uint16_t sad1, sad2, sad3, sad4;
	uint16_t sl1, sl2;

	uint16_t sag;
	uint8_t hdotscr;
	uint8_t mx, dm1, dm3, ov;
	uint8_t fc, fp;
	uint8_t crx, cry, cm;

	uint16_t csr;
	uint8_t csrdir;

	uint32_t flash_count;
	uint32_t flash_period;
	uint32_t flash_phase;
};

/* the panel's dots, a byte each, 255 lit, GLCD_WIDTH to a line */
void glcd_bitmap(const Glcd::Frame *f, uint8_t *frame);

}

#endif
