/*
 * Data accesses through the bus.
 */
#include "armv8a_memory.h"
#include "bus.h"
#include "device_access.h"

/*
 * The size of the bus accesses an access is made of: the access itself when
 * it is aligned (a 64-bit one as two words, the bus is 32 bits wide), bytes
 * when it is not.
 */
static uint32 bus_unit(uint64 address, uint32 size)
{
	if ((address & (size - 1U)) != 0U) {
		return 1U;
	}
	if (size == 8U) {
		return 4U;
	}
	return size;
}

Std_ReturnType armv8a_memory_read_bus(TargetCoreType *core, uint64 address, uint32 size, uint64 *value)
{
	uint32 unit = bus_unit(address, size);
	uint64 result = 0U;
	uint32 offset;
	Std_ReturnType err;

	armv8a_device_accessed = TRUE;
	for (offset = 0U; offset < size; offset += unit) {
		uint8 data8 = 0U;
		uint16 data16 = 0U;
		uint32 data32 = 0U;

		if (unit == 1U) {
			err = bus_get_data8(core->core_id, address + offset, &data8);
			data32 = data8;
		}
		else if (unit == 2U) {
			err = bus_get_data16(core->core_id, address + offset, &data16);
			data32 = data16;
		}
		else {
			err = bus_get_data32(core->core_id, address + offset, &data32);
		}
		if (err != STD_E_OK) {
			return armv8a_fault(core, "read of an address with no memory or device", address + offset);
		}
		result |= (uint64)data32 << (8U * offset);
	}
	*value = result;
	return STD_E_OK;
}

Std_ReturnType armv8a_memory_write_bus(TargetCoreType *core, uint64 address, uint32 size, uint64 value)
{
	uint32 unit = bus_unit(address, size);
	uint32 offset;
	Std_ReturnType err;

	armv8a_device_accessed = TRUE;
	for (offset = 0U; offset < size; offset += unit) {
		uint64 data = value >> (8U * offset);

		if (unit == 1U) {
			err = bus_put_data8(core->core_id, address + offset, (uint8)data);
		}
		else if (unit == 2U) {
			err = bus_put_data16(core->core_id, address + offset, (uint16)data);
		}
		else {
			err = bus_put_data32(core->core_id, address + offset, (uint32)data);
		}
		if (err != STD_E_OK) {
			return armv8a_fault(core, "write to an address with no writable memory or device", address + offset);
		}
	}
	return STD_E_OK;
}
