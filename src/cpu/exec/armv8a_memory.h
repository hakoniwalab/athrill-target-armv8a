/*
 * The core's data accesses. ROM and RAM are read and written directly in the
 * host's buffer: the core keeps the region it accessed last (regions do not
 * move after loading). Everything else goes through the bus.
 */
#ifndef ATHRILL_ARMV8A_MEMORY_H
#define ATHRILL_ARMV8A_MEMORY_H

#include "target_cpu.h"
#include "mpu_ops.h"
#include <string.h>

/* Record why the core stops; returns the error to hand on. */
static inline Std_ReturnType armv8a_fault(TargetCoreType *core, const char *reason, uint64 address)
{
	core->fault = reason;
	core->fault_address = address;
	return STD_E_SEGV;
}

/* Through the bus (armv8a_memory.c): devices, and accesses that leave a region. */
Std_ReturnType armv8a_memory_read_bus(TargetCoreType *core, uint64 address, uint32 size, uint64 *value);
Std_ReturnType armv8a_memory_write_bus(TargetCoreType *core, uint64 address, uint32 size, uint64 value);

/* The host address of an access that lies wholly in ROM or RAM; NULL: use the bus. */
static inline uint8 *armv8a_memory_pointer(TargetCoreType *core, uint64 address, uint32 size, std_bool write)
{
	Armv8aMemoryWindow *window = &core->memory_window;
	AthrillAddrType start;
	AthrillAddrType length;

	if (!window->valid || (address < window->start) || (address > (window->end - size))) {
		if (mpu_get_memory_window(core->core_id, address, &start, &length, &window->data, &window->writable) != STD_E_OK) {
			window->valid = FALSE;
			return NULL;
		}
		window->start = start;
		window->end = start + length;
		window->valid = TRUE;
		if ((address < window->start) || (address > (window->end - size))) {
			return NULL;
		}
	}
	if (write && !window->writable) {
		return NULL;
	}
	return window->data + (address - window->start);
}

/* Little endian, as the hosts. Each size is its own copy: one host load. */
static inline Std_ReturnType armv8a_memory_read(TargetCoreType *core, uint64 address, uint32 size, uint64 *value)
{
	const uint8 *data = armv8a_memory_pointer(core, address, size, FALSE);
	uint16 value16;
	uint32 value32;

	if (data == NULL) {
		return armv8a_memory_read_bus(core, address, size, value);
	}
	switch (size) {
	case 1U:
		*value = *data;
		break;
	case 2U:
		memcpy(&value16, data, 2U);
		*value = value16;
		break;
	case 4U:
		memcpy(&value32, data, 4U);
		*value = value32;
		break;
	default:
		memcpy(value, data, 8U);
		break;
	}
	return STD_E_OK;
}

static inline Std_ReturnType armv8a_memory_write(TargetCoreType *core, uint64 address, uint32 size, uint64 value)
{
	uint8 *data = armv8a_memory_pointer(core, address, size, TRUE);
	uint16 value16 = (uint16)value;
	uint32 value32 = (uint32)value;

	if (data == NULL) {
		return armv8a_memory_write_bus(core, address, size, value);
	}
	switch (size) {
	case 1U:
		*data = (uint8)value;
		break;
	case 2U:
		memcpy(data, &value16, 2U);
		break;
	case 4U:
		memcpy(data, &value32, 4U);
		break;
	default:
		memcpy(data, &value, 8U);
		break;
	}
	return STD_E_OK;
}

#endif
