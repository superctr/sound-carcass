#ifndef SCEMU_XV_GA_H
#define SCEMU_XV_GA_H

#include <stdint.h>
#include <stdbool.h>
#include "cpu/sh2.h"

/* The TC160G22AF gate array of the XV-3080 and the XV-5080: sixteen sources on IRQ0, the key FIFO, the encoder,
 * the matrix rows and the direct switches.  The boards own the registers' other meanings. */

#define XV_GA_KEY_FIFO 64

#define XV_GA_SOURCE_KEY 0
#define XV_GA_SOURCE_ENCODER 1
#define XV_GA_SOURCE_SENSING 7
#define XV_GA_SOURCE_TICK 9

#define XV_GA_LEDS 0x10
#define XV_GA_DIRECT_ROW 0x3a
#define XV_GA_SWITCHES 0x3b
#define XV_GA_ENABLE_LOW 0x3e
#define XV_GA_ENABLE_HIGH 0x3f
#define XV_GA_SOURCE 0x40
#define XV_GA_ENCODER 0x42
#define XV_GA_KEY 0x43

typedef struct xv_ga
{
	uint8_t regs[0x100];
	uint16_t requests;
	uint8_t key;
	uint8_t fifo[XV_GA_KEY_FIFO];
	uint8_t head;
	uint8_t tail;
	bool busy;
	uint8_t key_state[8];
	uint8_t keys[8];
	uint8_t direct;
	int32_t encoder;
	int32_t dial;
	uint32_t scan_phase;
	uint32_t tick_frames;
	uint32_t sensing_frames;
} xv_ga_t;

void xv_ga_reset(xv_ga_t *ga);
void xv_ga_raise(xv_ga_t *ga, sh2_t *cpu, int source);

/* PREVIEW and the encoder's push come back on register 0x3b, active low, `switch_shift` bits up from bit 0 */
uint8_t xv_ga_read(xv_ga_t *ga, sh2_t *cpu, uint32_t reg, unsigned switch_shift);

/* the matrix and the dial as the scan takes them, at the board's scan rate */
void xv_ga_scan(xv_ga_t *ga, sh2_t *cpu);

uint32_t xv_ga_leds(const xv_ga_t *ga);
void xv_ga_key(xv_ga_t *ga, int code, bool down);
void xv_ga_direct(xv_ga_t *ga, uint8_t mask, bool down);

struct state_registry;
void xv_ga_state(xv_ga_t *ga, struct state_registry *reg);

#endif
