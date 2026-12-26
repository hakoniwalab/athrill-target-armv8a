/*
 * The system registers of the Cortex-A72 and the system instructions.
 */
#ifndef ATHRILL_ARMV8A_SYSTEM_H
#define ATHRILL_ARMV8A_SYSTEM_H

#include "target_cpu.h"

/*
 * The state after reset. The core starts at EL2, as the Raspberry Pi 4's
 * firmware hands it to the kernel.
 */
void armv8a_system_reset(TargetCoreType *core);

/* The interrupt lines or HCR_EL2 changed: whether the core has to look for an interrupt. */
void armv8a_interrupts_changed(TargetCoreType *core);

/* cpu_config.c: frees what the cores of a machine have. */
void armv8a_cpu_destroy(void);

#endif
