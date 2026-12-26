/*
 * Registers on the bus: a region of the memory map whose accesses go to
 * functions, with the number of the core that makes them. Every access ends
 * the CPU's batch (device_access.h, armv8a_memory.c).
 */
#ifndef ATHRILL_ARMV8A_MMIO_REGION_H
#define ATHRILL_ARMV8A_MMIO_REGION_H

#include "std_types.h"
#include "std_errno.h"

/* An access of 1, 2 or 4 bytes; offset is from the region's start. */
typedef struct Armv8aMmioOpsTag {
	Std_ReturnType (*read)(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 *value);
	Std_ReturnType (*write)(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 value);
} Armv8aMmioOps;

/* Returns the region's number, or -1 when there is no room. */
sint32 armv8a_mmio_register(uint64 start, uint64 size, const Armv8aMmioOps *ops, void *instance);
void armv8a_mmio_unregister(sint32 region);

#endif
