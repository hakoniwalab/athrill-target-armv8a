/*
 * The target's devices: the console of the memory map, the timers of the
 * cores, and the board's from the Devicetree.
 */
#include "cpu.h"
#include "armv8a_timer.h"
#include "cpu_config_ops.h"
#include "device_access.h"
#include "device_tree.h"
#include "gic.h"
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
	armv8a_device_tree_build();
}

void device_reset(CpuType *cpu, DeviceClockType *clock)
{
	device_init(cpu, clock);
}

void device_supply_clock(DeviceClockType *clock)
{
	int i;

	clock->can_skip_clock = TRUE;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		uint64 interval = armv8a_timer_tick(&virtual_cpu.cores[i].core);

		clock->min_intr_interval = (interval < clock->min_intr_interval) ? interval : clock->min_intr_interval;
	}
	armv8a_device_tree_tick(clock);
}

void device_get_clock(DeviceClockType *clock)
{
	(void)clock;
}

void device_raise_int(uint16 intno)
{
	(void)intc_raise_intr(intno);
}

/* The debugger's interrupt command: an edge of an SPI, by its GIC number */
int intc_raise_intr(uint32 intno)
{
	if ((intno < 32U) || (intno > 255U)) {
		return STD_E_INVALID;
	}
	armv8a_gic_set_interrupt(intno, TRUE);
	armv8a_gic_set_interrupt(intno, FALSE);
	return STD_E_OK;
}
