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
#include "cpuemu_ops.h"
#include <stdio.h>
#include <stdlib.h>

std_bool armv8a_device_accessed = FALSE;

/* At the end of a run: two runs that did the same have the same numbers. */
static void print_instructions(void)
{
	int i;

	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		printf("ARMV8A: core %d: %llu instructions\n", i, (unsigned long long)virtual_cpu.cores[i].core.instructions);
	}
	(void)fflush(stdout);
}

/* DEVICE_CONFIG_ARMV8A_INSTRUCTIONS 1 */
static void count_instructions(void)
{
	static std_bool registered = FALSE;
	uint32 on = 0U;

	if (!registered && (cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_INSTRUCTIONS", &on) == STD_E_OK) && (on != 0U)) {
		registered = (atexit(print_instructions) == 0);
	}
}

void device_init(CpuType *cpu, DeviceClockType *clock)
{
	(void)cpu;
	clock->clock = 0U;
	clock->intclock = 0U;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	clock->can_skip_clock = TRUE;
	clock->is_halt = FALSE;
	armv8a_device_tree_build();
	count_instructions();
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
