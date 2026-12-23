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
#define PLUGINS_MAX 8U
#define PPI 1U
#define PPI_BASE 16U
#define PPI_NUM 16U

static AthrillDeviceRuntime *runtime = NULL;
static AthrillDevicePluginPath plugins[PLUGINS_MAX];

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

static void fail(const char *reason)
{
	printf("ERROR: DEVICE_CONFIG_DEVICE_TREE: %s\n", reason);
	(void)fflush(stdout);
	exit(1);
}

static uint32 cell(const char *const *compatibles, const char *property, uint32 index)
{
	uint32 value;
	uint32 i;

	for (i = 0U; compatibles[i] != NULL; i++) {
		if (athrill_device_target_node_u32(runtime, compatibles[i], property, index, &value) == 0) {
			return value;
		}
	}
	fail("needs an arm,gic-400 node with reg (2 address and 2 size cells) and an arm,armv8-timer node with interrupts");
	return 0U;
}

/* An address of reg: with 2 address and 2 size cells, and not translated by a bus's ranges */
static uint64 gic_address(uint32 index)
{
	static const char *const gics[] = { "arm,gic-400", "arm,cortex-a15-gic", NULL };
	uint64 address = ((uint64)cell(gics, "reg", 4U * index) << 32U) | cell(gics, "reg", (4U * index) + 1U);

	if ((cell(gics, "reg", (4U * index) + 2U) != 0U) || (cell(gics, "reg", (4U * index) + 3U) < 0x1000U)) {
		fail("the GIC's reg needs 2 address and 2 size cells");
	}
	return address;
}

/* The timer's interrupts are: secure physical, non-secure physical, virtual, hypervisor. */
static uint32 timer_interrupt(uint32 index)
{
	static const char *const timers[] = { "arm,armv8-timer", NULL };
	uint32 type = cell(timers, "interrupts", 3U * index);
	uint32 number = cell(timers, "interrupts", (3U * index) + 1U);

	if ((type != PPI) || (number >= PPI_NUM)) {
		fail("the timer's interrupts are not PPIs");
	}
	return PPI_BASE + number;
}

static void attach_gic(void)
{
	Armv8aGicConfig config;

	config.distributor = gic_address(0U);
	config.cpu_interface = gic_address(1U);
	config.timers[0] = timer_interrupt(1U);
	config.timers[1] = timer_interrupt(2U);
	config.timers[2] = timer_interrupt(3U);
	if (armv8a_gic_attach(&config) != STD_E_OK) {
		fail("no room for the GIC");
	}
}

static void destroy(void)
{
	if (runtime != NULL) {
		athrill_device_destroy(runtime);
		runtime = NULL;
	}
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
static uint32 find_plugins(void)
{
	char key[64];
	char *mapping = NULL;
	uint32 i;

	for (i = 0U; i < PLUGINS_MAX; i++) {
		char *path;

		(void)snprintf(key, sizeof(key), "DEVICE_CONFIG_DEVICE_PLUGIN_%u", i);
		if (cpuemu_get_devcfg_string(key, &mapping) != STD_E_OK) {
			break;
		}
		free((void *)plugins[i].compatible);	/* of an earlier build */
		mapping = strdup(mapping);
		path = (mapping != NULL) ? strchr(mapping, '=') : NULL;
		if ((path == NULL) || (path == mapping) || (path[1] == '\0')) {
			fail("DEVICE_CONFIG_DEVICE_PLUGIN_<n> needs <compatible>=<path of the library>");
		}
		*path = '\0';
		decode_commas(mapping);
		plugins[i].compatible = mapping;
		plugins[i].library_path = path + 1;
	}
	return i;
}

void armv8a_device_tree_build(void)
{
	/* The cores, the GIC and the timer are this target's. */
	static const char *const target_compatibles[] = {
		"arm,cortex-a72", "arm,gic-400", "arm,cortex-a15-gic", "arm,armv8-timer"
	};
	static std_bool registered = FALSE;
	AthrillDeviceHostValue tick_skip = { ATHRILL_DEVICE_TICK_SKIP_HOST_VALUE, NULL };
	AthrillDeviceBuildOptions options;
	char *path = NULL;

	if (cpuemu_get_devcfg_string("DEVICE_CONFIG_DEVICE_TREE", &path) != STD_E_OK) {
		return;
	}
	destroy();
	armv8a_host_read_configuration();
	memset(&options, 0, sizeof(options));
	options.dtb_path = path;
	options.plugins = plugins;
	options.plugin_count = find_plugins();
	options.target_compatibles = target_compatibles;
	options.target_compatible_count = sizeof(target_compatibles) / sizeof(target_compatibles[0]);
	options.maximum_dtb_size = DTB_SIZE_MAX;
	if (armv8a_host_value(NULL, tick_skip.key, &tick_skip.value) == 0) {
		options.host_values = &tick_skip;
		options.host_value_count = 1U;
	}
	if (athrill_device_build(&options, &target_ops, NULL, &runtime) != 0) {
		fail("the board could not be built");
	}
	attach_gic();
	if (!registered) {
		registered = (atexit(destroy) == 0);
	}
}

void armv8a_device_tree_tick(DeviceClockType *clock)
{
	AthrillDeviceTickResult result;

	if (runtime == NULL) {
		return;
	}
	if (athrill_device_tick(runtime, clock->clock, &result) != 0) {
		fail("a device's tick failed");
	}
	if (result.next_event_interval < clock->min_intr_interval) {
		clock->min_intr_interval = result.next_event_interval;
	}
	if (!result.can_skip) {
		clock->can_skip_clock = FALSE;
	}
}
