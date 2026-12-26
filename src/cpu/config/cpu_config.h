#ifndef ATHRILL_ARMV8A_CPU_CONFIG_H
#define ATHRILL_ARMV8A_CPU_CONFIG_H

#include "std_types.h"
#include "device_state.h"

#define CPU_CONFIG_CORE_NUM 4	/* the most; option -c has the number that run */
#define CPU_CONFIG_CORE_ID_0 0
#define ATHRILL_TARGET_CPU_CONTEXT	/* CpuType has the TargetCpuStateType of device_state.h */
#define ATHRILL_TARGET_DEVICE_CONTEXT	/* and DeviceClockType a pointer to its TargetDeviceState */

#endif
