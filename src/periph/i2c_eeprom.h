#ifndef SCEMU_I2C_EEPROM_H
#define SCEMU_I2C_EEPROM_H

#include <array>
#include <cstdint>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* A serial EEPROM of the 24C01-24C64 kind on two lines: SCL in, SDA open drain.  Up to 2 KB the byte address is eight
 * bits with the blocks above it in bits 3-1 of the device byte (device address 1010); from 4 KB it is two bytes, high
 * first, and the device byte's bits 3-1 are the E2-E0 pins.  Page writes are held until the stop.
 * The board hands it the level the master drives on each line (1 released) and reads back what the memory drives;
 * the wire is the AND of the two. */

constexpr uint32_t I2C_EEPROM_MAX_SIZE = 0x2000u;
constexpr uint32_t I2C_EEPROM_MAX_PAGE = 32u;

constexpr uint32_t I2C_EEPROM_24C08_SIZE = 0x400u;
constexpr uint32_t I2C_EEPROM_24C08_PAGE = 16u;
constexpr uint32_t I2C_EEPROM_24C32_SIZE = 0x1000u;
constexpr uint32_t I2C_EEPROM_24C32_PAGE = 32u;

class I2cEeprom
{
public:
	/* `bytes` a power of two up to 8 KB, `page_bytes` a power of two up to 32; blank, every byte FF */
	void init(unsigned bytes, unsigned page_bytes);
	/* the E0-E2 pins, bits 0-2 */
	void set_pins(unsigned pins);

	void write_scl(int level);
	void write_sda(int level);
	/* the memory's side of SDA, 1 released */
	int read_sda() const;

	void state(core::StateRegistry *reg);

	std::array<uint8_t, I2C_EEPROM_MAX_SIZE> data;
	std::array<uint8_t, I2C_EEPROM_MAX_PAGE> page;

	uint16_t size;
	uint8_t page_size;
	uint8_t device;

	uint8_t scl, sdaw, sdar;
	uint8_t phase;
	uint8_t bits;
	uint8_t shift;
	uint8_t devsel;
	uint16_t byteaddr;
	uint8_t page_offset;
	uint8_t page_written;
	bool written;
};
}

#endif
