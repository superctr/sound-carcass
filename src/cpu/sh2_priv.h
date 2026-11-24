#ifndef SCEMU_SH2_PRIV_H
#define SCEMU_SH2_PRIV_H

#include "cpu/sh2.h"

/* What sh7042.c takes from the shared part of the core. */

void sh2_intc_raise(sh2_t *cpu, int vector);
void sh2_intc_clear(sh2_t *cpu, int vector);
void sh2_intc_set(sh2_t *cpu, int vector, bool state);
void sh2_irq_pins_update(sh2_t *cpu);

/* a pin changes: the peripherals catch up with a translated run first */
void sh2_pin_sync(sh2_t *cpu);

uint8_t sh2_sci_read(sh2_t *cpu, int ch, int reg);
void sh2_sci_write(sh2_t *cpu, int ch, int reg, uint8_t data);
void sh2_sci_update(sh2_t *cpu, int ch, uint32_t cycles);
uint32_t sh2_sci_horizon(sh2_t *cpu, int ch);
void sh2_sci_dma_ack(sh2_t *cpu, int ch, bool receive);

void sh2_wdt_update(sh2_t *cpu, uint32_t cycles);
uint32_t sh2_wdt_horizon(sh2_t *cpu);
void sh2_wdt_write16(sh2_t *cpu, uint16_t data);
void sh2_wdt_reset_write16(sh2_t *cpu, uint16_t data);

#endif
