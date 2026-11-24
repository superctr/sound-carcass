#ifndef SCEMU_SH7042_H
#define SCEMU_SH7042_H

#include <stdint.h>
#include <stdbool.h>

/*
 * The peripherals of the SH7042 (SH7040 series) as the SH-2 core models them:
 * the interrupt controller's vector table, the five MTU channels, the four DMA
 * channels with their DREQ pins, the compare match timer, the ports A to F,
 * the two A/D converter generations, and the register file of the modules
 * that only store.  The watchdog, the serial ports and the CPU are the
 * SH7016's.  sh7042.c implements them; sh2.c calls in on the model.
 */

#define SH7042_MTU_CHANNELS 5
#define SH7042_DMA_CHANNELS 4
#define SH7042_IO_SIZE 0x800

struct sh2;

/* what the timer code derives from a channel's registers, kept beside the
 * state and checked against the registers before use */
typedef struct sh7042_mtu_memo
{
	/* tcr, tmdr, tiorh and tiorl as last decoded, and what they select */
	bool dec_ok;
	uint8_t dec_key[4];
	int8_t dec_kind, dec_shift, dec_source;
	uint8_t dec_cmp;
	uint32_t dec_phase;
	/* a channel that runs alone: the registers last looked at, and whether a
	 * period leaves them as they are */
	bool steady, fixed;
	uint8_t steady_regs[6];
	uint16_t steady_tgr[4];
	uint32_t steady_gen;
} sh7042_mtu_memo_t;

typedef struct sh7042_mtu
{
	uint8_t tcr, tmdr, tiorh, tiorl, tier, tsr;
	uint16_t tcnt;
	uint16_t tgr[4];
	uint8_t req;
	bool active;
} sh7042_mtu_t;

typedef struct sh7042_dma
{
	uint32_t sar, dar, tcr, chcr;
	uint32_t sar_start;
	uint32_t timer;
	uint32_t units;
	bool active;
	bool dreq, edge, req;
	bool int_req;
} sh7042_dma_t;

typedef struct sh7042_adc
{
	uint16_t addr[8];
	uint8_t csr, cr;
	uint8_t channel, count;
	bool first;
	bool req;
	uint32_t timer;
} sh7042_adc_t;

typedef struct sh7042
{
	uint64_t phi;

	sh7042_mtu_t mtu[SH7042_MTU_CHANNELS];
	uint8_t tsyr, sync_cleared;

	sh7042_dma_t dma[SH7042_DMA_CHANNELS];
	uint16_t dmaor;
	uint8_t dma_last;

	uint16_t cmstr, cmcsr[2], cmcnt[2], cmcor[2];
	uint8_t cmt_req;

	uint32_t pa_dr, pa_ior, pd_dr, pd_ior;
	uint16_t pb_dr, pb_ior, pc_dr, pc_ior, pe_dr, pe_ior;
	uint32_t port_out32[2];
	uint32_t port_ior32[2];
	uint16_t port_out16[3];
	uint16_t port_ior16[3];

	sh7042_adc_t adc[2];

	uint8_t io[SH7042_IO_SIZE];
} sh7042_t;

typedef struct sh7042_memo
{
	sh7042_mtu_memo_t mtu[SH7042_MTU_CHANNELS];
	/* gen counts writes to the register block, state loads and resets; epoch
	 * the events of the channels that are not run alone */
	uint32_t gen, epoch;
	uint32_t dec_gen;
	bool dec_ok;
	/* the running channels on the internal clock, alone or not */
	uint8_t quiet, loud;
	/* the next event of those channels, and the next interrupt of any channel,
	 * as phi counts, with the gen and epoch they hold for */
	bool next_ok, hz_ok;
	uint8_t next_loud;
	uint32_t next_gen, next_epoch, hz_gen, hz_epoch;
	uint64_t next_at, hz_at;
} sh7042_memo_t;

struct state_registry;

void sh7042_reset(struct sh2 *cpu);
uint32_t sh7042_io_read(struct sh2 *cpu, uint32_t off, int width);
void sh7042_io_write(struct sh2 *cpu, uint32_t off, int width, uint32_t data);
void sh7042_tick(struct sh2 *cpu, uint32_t cycles);
uint32_t sh7042_horizon(struct sh2 *cpu);
int sh7042_vector_level(const struct sh2 *cpu, int vector);
int sh7042_dma_activate(struct sh2 *cpu, int vector);
void sh7042_nmi(struct sh2 *cpu);
void sh7042_dreq_changed(struct sh2 *cpu, int channel, bool was, bool now);
void sh7042_state(struct sh2 *cpu, struct state_registry *reg);

#endif
