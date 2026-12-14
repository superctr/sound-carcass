#ifndef SCEMU_H8500_JIT_H
#define SCEMU_H8500_JIT_H

#include "cpu/h8500.h"

namespace scemu::cpu
{

/* Execution states, from the H8/520 hardware manual's appendix A.4: Table
 * A-7's figures, Table A-8's adjustment for a fetch from the 16-bit 2-state
 * space, a fetch's states, and what an operand access adds. */
enum { H8500_ADJ_OTHER = 0, H8500_ADJ_MOVB, H8500_ADJ_MOVW };
constexpr int H8500_IRQ_STATES = 23;

int h8500_general_states(uint8_t op, int mode, int sz);
int h8500_divxu_states(int mode, int sz, int outcome);
int h8500_adjust(int cls, int mode, uint16_t pc);
int h8500_general_adjust(uint8_t op, int mode, uint16_t pc);
int h8500_fetch_states(int fetch_area, int jk, int adj, int waits);

}

#endif
