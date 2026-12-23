/*
 * The board's GIC-400 (arm_common/arm_gicv2.h) on the bus and at the cores.
 * Its addresses and the timers' interrupts come from the Devicetree; without
 * one there is no GIC, and no interrupt reaches a core.
 */
#ifndef ATHRILL_ARMV8A_GIC_H
#define ATHRILL_ARMV8A_GIC_H

#include "std_types.h"

#define ARMV8A_TIMER_NUM 3U	/* A64TimerType: physical, virtual, hypervisor */

typedef struct {
	uint64 distributor;
	uint64 cpu_interface;
	uint32 timers[ARMV8A_TIMER_NUM];	/* the interrupt of each A64TimerType: a PPI */
} Armv8aGicConfig;

/* Puts the GIC on the bus, reset. An error when there is no memory for it. */
Std_ReturnType armv8a_gic_attach(const Armv8aGicConfig *config);

/* A device's interrupt line: an SPI, by its GIC number */
void armv8a_gic_set_interrupt(uint32 id, std_bool asserted);
std_bool armv8a_gic_is_asserted(uint32 id);

/* The interrupt of a core's timer */
void armv8a_gic_set_timer(CoreIdType core_id, uint32 timer, std_bool asserted);

#endif
