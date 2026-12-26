/*
 * The board from the Devicetree that DEVICE_CONFIG_DEVICE_TREE names (a .dtb
 * file): the GIC and the timer's interrupts are this target's, the devices
 * are athrill-device's models.
 */
#ifndef ATHRILL_ARMV8A_DEVICE_TREE_H
#define ATHRILL_ARMV8A_DEVICE_TREE_H

#include "cpu.h"
#include "std_device_ops.h"

/* Builds the board; without the key there is none. An error ends the machine with its reason. */
void armv8a_device_tree_build(Armv8aDeviceState *device);
void armv8a_device_tree_tick(Armv8aDeviceState *device, DeviceClockType *clock);
void armv8a_device_tree_finish(Armv8aDeviceState *device);
void armv8a_device_tree_destroy(Armv8aDeviceState *device);

#endif
