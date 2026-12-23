/*
 * Data accesses through the bus, and the exceptions of data accesses.
 */
#include "armv8a_memory.h"
#include "arm_common/a64_pseudo_exception.h"
#include "bus.h"
#include "device_access.h"

Std_ReturnType armv8a_alignment_fault(TargetCoreType *core, uint64 address, std_bool write)
{
	return a64_data_abort(core, address, A64_FSC_ALIGNMENT, write);
}

Std_ReturnType armv8a_sp_alignment_fault(TargetCoreType *core)
{
	return a64_sp_alignment_fault(core);
}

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

/* Where there is no memory or device, the access is a synchronous External abort. */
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
			return a64_data_abort(core, address + offset, A64_FSC_EXTERNAL, FALSE);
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
			return a64_data_abort(core, address + offset, A64_FSC_EXTERNAL, TRUE);
		}
	}
	return STD_E_OK;
}
