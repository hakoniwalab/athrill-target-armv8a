/*
 * The target's devices: the console of the memory map, the timers of the
 * cores, and the board's from the Devicetree.
 */
#include "cpu.h"
#include "a64_jit.h"
#include "armv8a_system.h"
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

/* At the end of a run: two runs that did the same have the same numbers. */
static void print_instructions_to(FILE *stream)
{
	const CpuType *cpu = &virtual_cpu;
	uint32 i;

	for (i = 0U; i < cpu->core_id_num; i++) {
		fprintf(stream, "ARMV8A: core %u: %llu instructions\n", i, (unsigned long long)cpu->cores[i].core.instructions);
	}
	(void)fflush(stream);
}

static void print_instructions(void)
{
	print_instructions_to(stdout);
}

/* DEVICE_CONFIG_ARMV8A_INSTRUCTIONS 1 */
static void count_instructions(Armv8aDeviceState *device)
{
	uint32 on = 0U;

	if (device->print_instructions || (cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_INSTRUCTIONS", &on) != STD_E_OK)
		|| (on == 0U)) {
		return;
	}
	device->print_instructions = TRUE;
	if (armv8a_is_process()) {
		(void)atexit(print_instructions);
	}
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
/* Nothing of the configuration is refused: what a plugin cannot do beside other machines, the core has asked it. */
int target_machine_validate_config(void *machine, void *process_state_plugin)
{
	(void)machine;
	(void)process_state_plugin;
	return 0;
}

/* The run of one of several machines is over: the others go on without it. Then what a process does at its exit */
void target_machine_finish(void)
{
	FILE *stream = athrill_machine_diagnostics(athrill_current_thread_machine());

	armv8a_device_tree_finish(&virtual_cpu.target_state.device);
	if (virtual_cpu.target_state.device.print_instructions) {
		print_instructions_to(stream);
	}
	a64_jit_report(stream);
}

void target_machine_destroy(void)
{
	armv8a_device_tree_destroy(&virtual_cpu.target_state.device);
	armv8a_gic_destroy();
	armv8a_cpu_destroy();
}
#endif

void device_init(CpuType *cpu, DeviceClockType *clock)
{
	Armv8aDeviceState *device = &cpu->target_state.device;

	clock->target_device = device;
	clock->clock = 0U;
	clock->intclock = 0U;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	clock->can_skip_clock = TRUE;
	clock->is_halt = FALSE;
	device->failed = FALSE;
	(void)snprintf(device->machine_index, sizeof(device->machine_index), "%u",
		athrill_machine_index(athrill_current_thread_machine()));
	armv8a_device_tree_build(device);
	count_instructions(device);
}

void device_reset(CpuType *cpu, DeviceClockType *clock)
{
	device_init(cpu, clock);
}

void device_supply_clock(DeviceClockType *clock)
{
	CpuType *cpu = &virtual_cpu;
	uint32 i;

	clock->can_skip_clock = TRUE;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	for (i = 0U; i < cpu->core_id_num; i++) {
		uint64 interval = armv8a_timer_tick(&cpu->cores[i].core);

		clock->min_intr_interval = (interval < clock->min_intr_interval) ? interval : clock->min_intr_interval;
	}
	armv8a_device_tree_tick(&cpu->target_state.device, clock);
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
