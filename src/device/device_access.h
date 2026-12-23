/*
 * What the CPU's batches and the devices have to know of each other.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_ACCESS_H
#define ATHRILL_ARMV8A_DEVICE_ACCESS_H

#include "std_types.h"
#include "cpuemu_ops.h"

/* Set by every access through the bus: it ends the batch, so that the devices see the clock of the access. */
extern std_bool armv8a_device_accessed;

/*
 * With several cores, the clock up to which the running one may do what has
 * to happen in the order of the clocks: the others are not behind it then.
 */
extern uint64 armv8a_order_limit;

/* FALSE: the instruction has to wait (ARMV8A_E_ORDER). */
static inline std_bool armv8a_in_order(void)
{
	return cpuemu_get_clock() <= armv8a_order_limit;
}

#endif
