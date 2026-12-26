#include "device_tree.h"
#include "device_host.h"
#include "gic.h"
#include "athrill_device_if.h"
#include "cpuemu_ops.h"
#include "std_errno.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DTB_SIZE_MAX (16U * 1024U * 1024U)
#define PPI 1U
#define PPI_BASE 16U
#define PPI_NUM 16U

static const AthrillDeviceTargetOps target_ops = {
	.abi_major = ATHRILL_DEVICE_ABI_MAJOR,
	.abi_minor = ATHRILL_DEVICE_ABI_MINOR,
	.struct_size = sizeof(AthrillDeviceTargetOps),
	.mmio_register = armv8a_host_mmio_register,
	.mmio_unregister = armv8a_host_mmio_unregister,
	.irq_resolve = armv8a_host_irq_resolve,
	.irq_set = armv8a_host_irq_set,
	.irq_is_active = armv8a_host_irq_is_active,
	.time_now = armv8a_host_time_now,
	.time_frequency_hz = armv8a_host_time_frequency_hz,
	.clock_frequency_hz = armv8a_host_clock_frequency_hz,
	.memory_read = armv8a_host_memory_read,
	.memory_write = armv8a_host_memory_write,
	.host_value = armv8a_host_value,
	.console_write = armv8a_host_console_write,
	.end_batch = armv8a_host_end_batch,
};

/*
 * A process ends here. One of several machines goes on to the caller, and ends by itself while the others run: only its
 * first reason is told, as what follows may be wrong because of it.
 */
static void fail(Armv8aDeviceState *device, const char *reason)
{
	if (device->failed) {
		return;
	}
	printf("ERROR: DEVICE_CONFIG_DEVICE_TREE: %s\n", reason);
	(void)fflush(stdout);
	if (armv8a_is_process()) {
		exit(1);
	}
	device->failed = TRUE;
}

/* 0 after a failure */
static uint32 cell(Armv8aDeviceState *device, const char *const *compatibles, const char *property, uint32 index)
{
	uint32 value;
	uint32 i;

	for (i = 0U; compatibles[i] != NULL; i++) {
		if (athrill_device_target_node_u32(device->runtime, compatibles[i], property, index, &value) == 0) {
			return value;
		}
	}
	fail(device, "needs an arm,gic-400 node with reg (2 address and 2 size cells) and an arm,armv8-timer node with interrupts");
	return 0U;
}

/* An address of reg: with 2 address and 2 size cells, and not translated by a bus's ranges */
static uint64 gic_address(Armv8aDeviceState *device, uint32 index)
{
	static const char *const gics[] = { "arm,gic-400", "arm,cortex-a15-gic", NULL };
	uint64 address = ((uint64)cell(device, gics, "reg", 4U * index) << 32U) | cell(device, gics, "reg", (4U * index) + 1U);

	if ((cell(device, gics, "reg", (4U * index) + 2U) != 0U) || (cell(device, gics, "reg", (4U * index) + 3U) < 0x1000U)) {
		fail(device, "the GIC's reg needs 2 address and 2 size cells");
	}
	return address;
}

/* The timer's interrupts are: secure physical, non-secure physical, virtual, hypervisor. */
static uint32 timer_interrupt(Armv8aDeviceState *device, uint32 index)
{
	static const char *const timers[] = { "arm,armv8-timer", NULL };
	uint32 type = cell(device, timers, "interrupts", 3U * index);
	uint32 number = cell(device, timers, "interrupts", (3U * index) + 1U);

	if ((type != PPI) || (number >= PPI_NUM)) {
		fail(device, "the timer's interrupts are not PPIs");
	}
	return PPI_BASE + number;
}

static void attach_gic(Armv8aDeviceState *device)
{
	Armv8aGicConfig config;

	config.distributor = gic_address(device, 0U);
	config.cpu_interface = gic_address(device, 1U);
	config.timers[0] = timer_interrupt(device, 1U);
	config.timers[1] = timer_interrupt(device, 2U);
	config.timers[2] = timer_interrupt(device, 3U);
	if (!device->failed && (armv8a_gic_attach(&config) != STD_E_OK)) {
		fail(device, "no room for the GIC");
	}
}

void armv8a_device_tree_destroy(Armv8aDeviceState *device)
{
	uint32 i;

	if (device->runtime != NULL) {
		athrill_device_destroy(device->runtime);
		device->runtime = NULL;
	}
	for (i = 0U; i < ARMV8A_PLUGINS_MAX; i++) {
		free(device->plugins[i]);
		device->plugins[i] = NULL;
	}
}

/* The run is over, and the devices are still there: those that share something with other machines leave it. */
void armv8a_device_tree_finish(Armv8aDeviceState *device)
{
	athrill_device_finish(device->runtime);
}

/* At the end of the process: the machine that has it */
static void destroy_at_exit(void)
{
	armv8a_device_tree_destroy(&virtual_cpu.target_state.device);
}

/* The configuration's words cannot have a comma: it is written as %2C. */
static void decode_commas(char *text)
{
	char *code = strstr(text, "%2C");

	while (code != NULL) {
		*code = ',';
		memmove(code + 1, code + 3, strlen(code + 3) + 1U);
		code = strstr(code, "%2C");
	}
}

/* Models in libraries: DEVICE_CONFIG_DEVICE_PLUGIN_<n> <compatible>=<path>, from 0 without a gap */
static uint32 find_plugins(Armv8aDeviceState *device, AthrillDevicePluginPath *plugins)
{
	char key[64];
	char *mapping = NULL;
	uint32 i;

	for (i = 0U; i < ARMV8A_PLUGINS_MAX; i++) {
		char *path;

		(void)snprintf(key, sizeof(key), "DEVICE_CONFIG_DEVICE_PLUGIN_%u", i);
		if (cpuemu_get_devcfg_string(key, &mapping) != STD_E_OK) {
			break;
		}
		mapping = strdup(mapping);
		device->plugins[i] = mapping;
		path = (mapping != NULL) ? strchr(mapping, '=') : NULL;
		if ((path == NULL) || (path == mapping) || (path[1] == '\0')) {
			fail(device, "DEVICE_CONFIG_DEVICE_PLUGIN_<n> needs <compatible>=<path of the library>");
			break;
		}
		*path = '\0';
		decode_commas(mapping);
		plugins[i].compatible = mapping;
		plugins[i].library_path = path + 1;
	}
	return i;
}

void armv8a_device_tree_build(Armv8aDeviceState *device)
{
	/* The cores, the GIC and the timer are this target's. */
	static const char *const target_compatibles[] = {
		"arm,cortex-a72", "arm,gic-400", "arm,cortex-a15-gic", "arm,armv8-timer"
	};
	AthrillDevicePluginPath plugins[ARMV8A_PLUGINS_MAX];
	AthrillDeviceHostValue tick_skip = { ATHRILL_DEVICE_TICK_SKIP_HOST_VALUE, NULL };
	AthrillDeviceBuildOptions options;
	AthrillMachineDeviceBus bus;
	char *path = NULL;

	if (cpuemu_get_devcfg_string("DEVICE_CONFIG_DEVICE_TREE", &path) != STD_E_OK) {
		return;
	}
	armv8a_device_tree_destroy(device);
	armv8a_host_read_configuration(device);
	memset(&options, 0, sizeof(options));
	options.dtb_path = path;
	options.plugins = plugins;
	options.plugin_count = find_plugins(device, plugins);
	if (device->failed) {
		return;
	}
	options.target_compatibles = target_compatibles;
	options.target_compatible_count = sizeof(target_compatibles) / sizeof(target_compatibles[0]);
	options.maximum_dtb_size = DTB_SIZE_MAX;
	if (armv8a_host_value(device, tick_skip.key, &tick_skip.value) == 0) {
		options.host_values = &tick_skip;
		options.host_value_count = 1U;
	}
	bus = athrill_machine_device_bus(athrill_current_thread_machine());
	options.bus.ops = bus.ops;
	options.bus.bus = bus.bus;
	options.bus.machine = bus.machine;
	if (athrill_device_build(&options, &target_ops, device, &device->runtime) != 0) {
		fail(device, "the board could not be built");
		return;
	}
	attach_gic(device);
	if (!device->exit_registered && armv8a_is_process()) {
		device->exit_registered = (atexit(destroy_at_exit) == 0);
	}
}

void armv8a_device_tree_tick(Armv8aDeviceState *device, DeviceClockType *clock)
{
	AthrillDeviceTickResult result;

	if (device->runtime == NULL) {
		return;
	}
	if (athrill_device_tick(device->runtime, clock->clock, &result) != 0) {
		if (!armv8a_host_stop_requested()) {	/* a device may give up its waiting */
			fail(device, "a device's tick failed");
		}
		return;
	}
	if (result.next_event_interval < clock->min_intr_interval) {
		clock->min_intr_interval = result.next_event_interval;
	}
	if (!result.can_skip) {
		clock->can_skip_clock = FALSE;
	}
}
