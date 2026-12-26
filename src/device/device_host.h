/*
 * What athrill-device's models ask of this target (AthrillDeviceTargetOps):
 * registers on the bus, interrupts at the GIC, the clock, memory, the console.
 * Their target is the machine's Armv8aDeviceState.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_HOST_H
#define ATHRILL_ARMV8A_DEVICE_HOST_H

#include "athrill_device_if.h"
#include "device_state.h"

sint32 armv8a_host_mmio_register(void *target, uint64 address, uint64 size, const AthrillDeviceMmioOps *ops,
	void *instance, AthrillDeviceMmioToken *token);
void armv8a_host_mmio_unregister(void *target, AthrillDeviceMmioToken token);
sint32 armv8a_host_irq_resolve(void *target, const AthrillDeviceSpecifier *spec, AthrillDeviceIrqLine *line);
sint32 armv8a_host_irq_set(void *target, AthrillDeviceIrqLine line, std_bool asserted);
std_bool armv8a_host_irq_is_active(void *target, AthrillDeviceIrqLine line);
uint64 armv8a_host_time_now(void *target);
std_bool armv8a_host_stop_requested(void);
/* What the operations need of Athrill's configuration; before the models are made */
void armv8a_host_read_configuration(Armv8aDeviceState *device);
uint64 armv8a_host_time_frequency_hz(void *target);
sint32 armv8a_host_clock_frequency_hz(void *target, AthrillDeviceNodeId node, const char *clock_name, uint64 *frequency);
sint32 armv8a_host_memory_read(void *target, uint64 address, void *data, uint32 size);
sint32 armv8a_host_memory_write(void *target, uint64 address, const void *data, uint32 size);
sint32 armv8a_host_value(void *target, const char *key, const char **value);
sint32 armv8a_host_console_write(void *target, uint32 channel, uint8 data);
void armv8a_host_end_batch(void *target);

#endif
