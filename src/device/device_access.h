/*
 * Set by every access through the bus: it ends the CPU's batch, so that the
 * devices see the clock of the access.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_ACCESS_H
#define ATHRILL_ARMV8A_DEVICE_ACCESS_H

#include "std_types.h"

extern std_bool armv8a_device_accessed;

#endif
