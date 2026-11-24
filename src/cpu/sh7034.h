#ifndef SCEMU_SH7034_H
#define SCEMU_SH7034_H

#include <stdint.h>
#include <stdbool.h>

/*
 * The peripherals of the SH7034 (SH7032 group, an SH-1) as the SH-2 core models
 * them: the interrupt controller's vector table, the five ITU channels, the four
 * DMA channels with their DREQ pins, the A/D converter, the ports A to C, the
 * bus state controller's registers with the refresh timer, and the register
 * file of the modules that only store.  The watchdog and the serial ports are
 * the SH7016's.  sh7034.c implements them; sh2.c calls in on the model.
 */

#define SH7034_ITU_CHANNELS 5
#define SH7034_DMA_CHANNELS 4
#define SH7034_IO_BASE 0x05fffe00u
#define SH7034_IO_SIZE 0x200u
#define SH7034_RAM_BASE 0x07fff000u
#define SH7034_ADDRESS_MASK 0x07ffffffu

struct sh2;

typedef struct sh7034_itu
{
	uint8_t tcr, tior, tier, tsr;
	uint16_t tcnt;
	uint16_t gr[2], br[2];
	uint8_t req;
	bool active;
} sh7034_itu_t;

typedef struct sh7034_dma
{
	uint32_t sar, dar, tcr, chcr;
	uint32_t timer;
	bool active;
	bool dreq, edge, req;
	bool int_req;
} sh7034_dma_t;

typedef struct sh7034
{
	uint64_t phi;

	sh7034_itu_t itu[SH7034_ITU_CHANNELS];
	uint8_t tsnc, tmdr, tfcr, tocr;
	uint8_t sync_cleared;

	sh7034_dma_t dma[SH7034_DMA_CHANNELS];
	uint16_t dmaor;
	uint8_t dma_last;

	uint16_t adc_addr[4];
	uint8_t adc_csr, adc_cr;
	bool adc_req;
	uint32_t adc_timer;

	uint16_t pa_dr, pa_ior, pb_dr, pb_ior;
	uint16_t port_out[2];
	uint16_t port_ior[2];

	uint16_t bcr, wcr1, wcr2, wcr3, dcr, pcr, rcr;
	uint8_t rtcsr, rtcnt, rtcor;
	bool rt_req;

	uint8_t io[0x200];
} sh7034_t;

struct state_registry;

void sh7034_reset(struct sh2 *cpu);
uint32_t sh7034_io_read(struct sh2 *cpu, uint32_t off, int width);
void sh7034_io_write(struct sh2 *cpu, uint32_t off, int width, uint32_t data);
void sh7034_tick(struct sh2 *cpu, uint32_t cycles);
uint32_t sh7034_horizon(struct sh2 *cpu);
int sh7034_vector_level(const struct sh2 *cpu, int vector);
int sh7034_dma_activate(struct sh2 *cpu, int vector);
void sh7034_nmi(struct sh2 *cpu);
void sh7034_dreq_changed(struct sh2 *cpu, int channel, bool was, bool now);
void sh7034_state(struct sh2 *cpu, struct state_registry *reg);

/* A channel finished in no time at all, the way MAME's controller moves a
 * whole count at once; for the tests that replay its traces. */
void sh7034_dma_complete(struct sh2 *cpu, int channel);

#endif
