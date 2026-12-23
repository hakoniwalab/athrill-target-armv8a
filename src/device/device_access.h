/*
 * What the CPU's batches and the devices have to know of each other.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_ACCESS_H
#define ATHRILL_ARMV8A_DEVICE_ACCESS_H

#include "cpuemu_ops.h"
#include "target_cpu.h"

#define ARMV8A_ORDER_FREE (~(uint64)0U)	/* an order_limit: no other core is behind this one */

/* A device asks for a tick after the next instruction, whichever core has it. */
extern std_bool armv8a_tick_asked;

/* FALSE: the instruction has to wait for cores at an earlier clock (ARMV8A_E_ORDER). */
static inline std_bool armv8a_in_order(const TargetCoreType *core)
{
	return !armv8a_is_parallel(core) && (cpuemu_get_clock() <= core->order_limit);
}

#endif
