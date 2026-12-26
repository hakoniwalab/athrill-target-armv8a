/*
 * What belongs to one machine beside its cores: there may be several in one
 * process, so nothing that changes is a global variable.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_STATE_H
#define ATHRILL_ARMV8A_DEVICE_STATE_H

#include "std_types.h"
#include "athrill_machine_thread.h"

#define ARMV8A_REGIONS_MAX 64
#define ARMV8A_DEVICES_MAX 64
#define ARMV8A_PLUGINS_MAX 8U
#define ARMV8A_NUMBERS_MAX 16U
#define ARMV8A_TIMER_NUM 3U	/* A64TimerType: physical, virtual, hypervisor */

struct AthrillDeviceMmioOps;
struct AthrillDeviceRuntime;
struct Armv8aGicTag;
struct Armv8aMmioOpsTag;

typedef struct {
	uint64 distributor;
	uint64 cpu_interface;
	uint32 timers[ARMV8A_TIMER_NUM];	/* the interrupt of each A64TimerType: a PPI */
} Armv8aGicConfig;

/* mmio_region.c */
typedef struct {
	const struct Armv8aMmioOpsTag *ops;	/* NULL: free */
	void *instance;
	uint32 map_index;
} Armv8aMmioRegion;

/* device_host.c: a model's registers. Its functions take addresses, not offsets. */
typedef struct {
	const struct AthrillDeviceMmioOps *ops;	/* NULL: free */
	void *instance;
	uint64 address;
	sint32 region;
} Armv8aDeviceRegisters;

/* device_host.c: a number of the configuration as the text that models want */
typedef struct {
	char key[64];
	char text[12];
} Armv8aNumber;

typedef struct TargetDeviceState {
	std_bool failed;		/* a machine beside others ends; a process ends at once */
	std_bool tick_asked;		/* a device asks for a tick after the next instruction, whichever core has it */
	std_bool exit_registered;
	std_bool print_instructions;
	Armv8aGicConfig gic_config;
	struct Armv8aGicTag *gic;	/* gic.c; NULL: the board has none */
	uint64 cpu_frequency_hz;
	struct AthrillDeviceRuntime *runtime;
	char *plugins[ARMV8A_PLUGINS_MAX];
	Armv8aMmioRegion regions[ARMV8A_REGIONS_MAX];
	Armv8aDeviceRegisters devices[ARMV8A_DEVICES_MAX];
	Armv8aNumber numbers[ARMV8A_NUMBERS_MAX];
	char machine_index[11];
} Armv8aDeviceState;

/* Of all cores that are gone (a64_jit.c) */
typedef struct {
	uint64 blocks_made;
	uint64 blocks_failed;
	uint64 blocks_dropped;
	uint64 runs;
	uint64 instructions;
	uint64 code_bytes;
} Armv8aJitCounts;

typedef struct {
	std_bool known;			/* the configuration was read */
	std_bool enabled;
	uint32 threshold;
	Armv8aJitCounts total;
} Armv8aJitState;

typedef struct {
	Armv8aDeviceState device;
	Armv8aJitState jit;
} TargetCpuStateType;

/* FALSE: the machine is one of several of a process, which goes on after it. */
static inline std_bool armv8a_is_process(void)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	return athrill_machine_is_process(athrill_current_thread_machine()) != 0;
#else
	return TRUE;
#endif
}

#endif
