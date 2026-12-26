#include "device_host.h"
#include "a64_jit.h"
#include "bus.h"
#include "cpu.h"
#include "concrete_executor/target/dbg_target_serial.h"
#include "cpuemu_ops.h"
#include "device_access.h"
#include "gic.h"
#include "mmio_region.h"
#include "mpu_ops.h"
#include "std_errno.h"
#include <stdio.h>
#include <string.h>

#define SPI 0U
#define SPI_BASE 32U
#define SPI_NUM 224U		/* a GIC-400 with 256 interrupts */

static Std_ReturnType device_read(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 *value)
{
	const Armv8aDeviceRegisters *device = instance;
	uint64 data = 0U;

	(void)core_id;
	if (device->ops->read(device->instance, device->address + offset, size, &data) != 0) {
		return STD_E_INVALID;
	}
	*value = (uint32)data;
	return STD_E_OK;
}

static Std_ReturnType device_write(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 value)
{
	const Armv8aDeviceRegisters *device = instance;

	(void)core_id;
	return (device->ops->write(device->instance, device->address + offset, size, value) == 0) ? STD_E_OK : STD_E_INVALID;
}

static const Armv8aMmioOps device_ops = { device_read, device_write };

sint32 armv8a_host_mmio_register(void *target, uint64 address, uint64 size, const AthrillDeviceMmioOps *ops,
	void *instance, AthrillDeviceMmioToken *token)
{
	Armv8aDeviceRegisters *devices = ((Armv8aDeviceState *)target)->devices;
	uint32 i = 0U;

	while ((i < ARMV8A_DEVICES_MAX) && (devices[i].ops != NULL)) {
		i++;
	}
	if (i == ARMV8A_DEVICES_MAX) {
		return -1;
	}
	devices[i].region = armv8a_mmio_register(address, size, &device_ops, &devices[i]);
	if (devices[i].region < 0) {
		return -1;
	}
	devices[i].ops = ops;
	devices[i].instance = instance;
	devices[i].address = address;
	token->value = i;
	return 0;
}

void armv8a_host_mmio_unregister(void *target, AthrillDeviceMmioToken token)
{
	Armv8aDeviceRegisters *devices = ((Armv8aDeviceState *)target)->devices;

	armv8a_mmio_unregister(devices[token.value].region);
	devices[token.value].ops = NULL;
}

/* <0 number flags>: an SPI of the GIC. Its trigger is what software writes to GICD_ICFGR. */
sint32 armv8a_host_irq_resolve(void *target, const AthrillDeviceSpecifier *spec, AthrillDeviceIrqLine *line)
{
	(void)target;
	if ((spec->cell_count != 3U) || (spec->cells[0] != SPI) || (spec->cells[1] >= SPI_NUM)) {
		return -1;
	}
	line->value = SPI_BASE + spec->cells[1];
	return 0;
}

sint32 armv8a_host_irq_set(void *target, AthrillDeviceIrqLine line, std_bool asserted)
{
	(void)target;
	armv8a_gic_set_interrupt((uint32)line.value, asserted);
	return 0;
}

std_bool armv8a_host_irq_is_active(void *target, AthrillDeviceIrqLine line)
{
	(void)target;
	return armv8a_gic_is_asserted((uint32)line.value);
}

uint64 armv8a_host_time_now(void *target)
{
	(void)target;
	return cpuemu_get_clock();
}

/* From the configuration: Athrill sets its own value only after the devices are made. */
void armv8a_host_read_configuration(Armv8aDeviceState *device)
{
	uint32 mhz = DEFAULT_CPU_FREQ;

	(void)cpuemu_get_devcfg_value("DEVICE_CPU_FREQ", &mhz);
	device->cpu_frequency_hz = (uint64)mhz * 1000000U;
}

/* Models ask often: some at every tick */
uint64 armv8a_host_time_frequency_hz(void *target)
{
	return ((const Armv8aDeviceState *)target)->cpu_frequency_hz;
}

/* There is no clock tree: the models get the CPU's clock. */
sint32 armv8a_host_clock_frequency_hz(void *target, AthrillDeviceNodeId node, const char *clock_name, uint64 *frequency)
{
	(void)node;
	(void)clock_name;
	*frequency = armv8a_host_time_frequency_hz(target);
	return 0;
}

/* The host's memory at the address; NULL when it is none for all of the size */
static uint8 *host_memory(uint64 address, uint32 size, std_bool write)
{
	uint64 start;
	uint64 length;
	uint8 *data;
	std_bool writable;

	if ((mpu_get_memory_window(0U, address, &start, &length, &data, &writable) != STD_E_OK) || (write && !writable)
		|| ((address - start) > length) || (size > (length - (address - start)))) {
		return NULL;
	}
	return &data[address - start];
}

sint32 armv8a_host_memory_read(void *target, uint64 address, void *data, uint32 size)
{
	const uint8 *memory = host_memory(address, size, FALSE);
	uint8 *bytes = data;
	uint32 i;

	(void)target;
	if (memory != NULL) {
		memcpy(data, memory, size);
		return 0;
	}
	for (i = 0U; i < size; i++) {
		if (bus_get_data8(0U, address + i, &bytes[i]) != STD_E_OK) {
			return -1;
		}
	}
	return 0;
}

sint32 armv8a_host_memory_write(void *target, uint64 address, const void *data, uint32 size)
{
	uint8 *memory = host_memory(address, size, TRUE);
	const uint8 *bytes = data;
	uint32 i;

	(void)target;
	if (memory != NULL) {
		memcpy(memory, data, size);
		a64_jit_memory_written(address, size);
		return 0;
	}
	for (i = 0U; i < size; i++) {
		if (bus_put_data8(0U, address + i, bytes[i]) != STD_E_OK) {
			return -1;
		}
	}
	a64_jit_memory_written(address, size);
	return 0;
}

/*
 * Athrill's configuration keeps a value of digits only as a number; the models
 * want its text, which has to stay. One place for each key is enough.
 */
static sint32 number_as_text(Armv8aNumber *numbers, const char *key, const char **value)
{
	uint32 number;
	uint32 i;

	if ((cpuemu_get_devcfg_value(key, &number) != STD_E_OK) || (strlen(key) >= sizeof(numbers[0].key))) {
		return -1;
	}
	for (i = 0U; i < ARMV8A_NUMBERS_MAX; i++) {
		if ((numbers[i].key[0] == '\0') || (strcmp(numbers[i].key, key) == 0)) {
			(void)snprintf(numbers[i].key, sizeof(numbers[i].key), "%s", key);
			(void)snprintf(numbers[i].text, sizeof(numbers[i].text), "%u", number);
			*value = numbers[i].text;
			return 0;
		}
	}
	return -1;
}

/* Somebody ends this machine from outside. */
std_bool armv8a_host_stop_requested(void)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	return athrill_machine_stop_requested(athrill_current_thread_machine()) != 0;
#else
	return FALSE;
#endif
}

sint32 armv8a_host_value(void *target, const char *key, const char **value)
{
	Armv8aDeviceState *device = target;
	char *configured = NULL;

	if (strcmp(key, ATHRILL_DEVICE_INDEPENDENT_HOST_VALUE) == 0) {
		*value = armv8a_is_process() ? "0" : "1";
		return 0;
	}
	if (strcmp(key, ATHRILL_DEVICE_STOP_REQUESTED_HOST_VALUE) == 0) {
		*value = armv8a_host_stop_requested() ? "1" : "0";
		return 0;
	}
	if (strcmp(key, ATHRILL_DEVICE_MACHINE_INDEX_HOST_VALUE) == 0) {
		*value = device->machine_index;
		return 0;
	}
	if (cpuemu_get_devcfg_string(key, &configured) == STD_E_OK) {
		*value = configured;
		return 0;
	}
	return number_as_text(device->numbers, key, value);
}

sint32 armv8a_host_console_write(void *target, uint32 channel, uint8 data)
{
	(void)target;
	return ((channel <= 0xFFU) && dbg_serial_putchar((uint8)channel, data)) ? 0 : -1;
}

void armv8a_host_end_batch(void *target)
{
	((Armv8aDeviceState *)target)->tick_asked = TRUE;
}
