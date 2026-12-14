#ifndef SCEMU_SH2_JIT_H
#define SCEMU_SH2_JIT_H

#include "cpu/sh2.h"

namespace scemu::cpu
{

bool sh2_irq_disabling(uint16_t op);

}

#endif
