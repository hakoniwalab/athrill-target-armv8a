/*
 * The target's devices: none but the console of the memory map yet.
 */
#include "cpu.h"
#include "device_access.h"
#include "std_device_ops.h"
#include "std_errno.h"

std_bool armv8a_device_accessed = FALSE;

void device_init(CpuType *cpu, DeviceClockType *clock)
{
	(void)cpu;
	clock->clock = 0U;
	clock->intclock = 0U;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	clock->can_skip_clock = TRUE;
	clock->is_halt = FALSE;
}

void device_reset(CpuType *cpu, DeviceClockType *clock)
{
	device_init(cpu, clock);
}

void device_supply_clock(DeviceClockType *clock)
{
	clock->can_skip_clock = TRUE;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
}

void device_get_clock(DeviceClockType *clock)
{
	(void)clock;
}

void device_raise_int(uint16 intno)
{
	(void)intno;
}

/* The debugger's interrupt command: there is no interrupt controller yet. */
int intc_raise_intr(uint32 intno)
{
	(void)intno;
	return STD_E_INVALID;
}
