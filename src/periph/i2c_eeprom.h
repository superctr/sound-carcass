#ifndef SCEMU_I2C_EEPROM_H
#define SCEMU_I2C_EEPROM_H

#include <stdint.h>
#include <stdbool.h>

/* A serial EEPROM of the 24C01-24C16 kind on two lines: SCL in, SDA open drain.  Up to 2 KB, the byte address eight
 * bits with the blocks above it in bits 3-1 of the device byte (device address 1010), page writes held until the stop.
 * The board hands it the level the master drives on each line (1 released) and reads back what the memory drives;
 * the wire is the AND of the two. */

#define I2C_EEPROM_MAX_SIZE 0x800u
#define I2C_EEPROM_MAX_PAGE 16u

#define I2C_EEPROM_24C08_SIZE 0x400u
#define I2C_EEPROM_24C08_PAGE 16u

typedef struct i2c_eeprom
{
	uint8_t data[I2C_EEPROM_MAX_SIZE];
	uint8_t page[I2C_EEPROM_MAX_PAGE];

	uint16_t size;
	uint8_t page_size;
	uint8_t device;

	uint8_t scl, sdaw, sdar;
	uint8_t state;
	uint8_t bits;
	uint8_t shift;
	uint8_t devsel;
	uint16_t byteaddr;
	uint8_t page_offset;
	uint8_t page_written;
	bool written;
} i2c_eeprom_t;

/* `size` a power of two up to 2 KB, `page_size` a power of two up to 16; blank, every byte FF */
void i2c_eeprom_init(i2c_eeprom_t *e, unsigned size, unsigned page_size);
/* the E0-E2 pins, bits 0-2 */
void i2c_eeprom_set_pins(i2c_eeprom_t *e, unsigned pins);

void i2c_eeprom_write_scl(i2c_eeprom_t *e, int state);
void i2c_eeprom_write_sda(i2c_eeprom_t *e, int state);
/* the memory's side of SDA, 1 released */
int i2c_eeprom_read_sda(const i2c_eeprom_t *e);

/* set when a write reaches the memory, for the board to save it; the board clears it */
static inline bool i2c_eeprom_written(const i2c_eeprom_t *e) { return e->written; }

struct state_registry;
void i2c_eeprom_state(i2c_eeprom_t *e, struct state_registry *reg);

#endif
