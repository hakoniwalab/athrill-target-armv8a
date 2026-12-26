#include "mmio_region.h"
#include "cpu.h"
#include "mpu.h"
#include <stdlib.h>

static Std_ReturnType get(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint32 size, uint32 *value)
{
	const Armv8aMmioRegion *region = (const Armv8aMmioRegion *)map->data;

	return region->ops->read(region->instance, core_id, addr - map->start, size, value);
}

static Std_ReturnType put(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint32 size, uint32 value)
{
	const Armv8aMmioRegion *region = (const Armv8aMmioRegion *)map->data;

	return region->ops->write(region->instance, core_id, addr - map->start, size, value);
}

static Std_ReturnType get8(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint8 *data)
{
	uint32 value = 0U;
	Std_ReturnType err = get(map, core_id, addr, 1U, &value);

	*data = (uint8)value;
	return err;
}

static Std_ReturnType get16(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint16 *data)
{
	uint32 value = 0U;
	Std_ReturnType err = get(map, core_id, addr, 2U, &value);

	*data = (uint16)value;
	return err;
}

static Std_ReturnType get32(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint32 *data)
{
	*data = 0U;
	return get(map, core_id, addr, 4U, data);
}

static Std_ReturnType put8(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint8 data)
{
	return put(map, core_id, addr, 1U, data);
}

static Std_ReturnType put16(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint16 data)
{
	return put(map, core_id, addr, 2U, data);
}

static Std_ReturnType put32(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint32 data)
{
	return put(map, core_id, addr, 4U, data);
}

/* Registers are not memory: every access goes through the functions. */
static Std_ReturnType get_pointer(MpuAddressRegionType *map, CoreIdType core_id, AthrillAddrType addr, uint8 **data)
{
	(void)map;
	(void)core_id;
	(void)addr;
	(void)data;
	return STD_E_SEGV;
}

static MpuAddressRegionOperationType region_ops = {
	.get_data8 = get8,
	.get_data16 = get16,
	.get_data32 = get32,
	.put_data8 = put8,
	.put_data16 = put16,
	.put_data32 = put32,
	.get_pointer = get_pointer,
};

/* A device of the board takes the place of the console of mpu_config.c. */
static void make_room(MpuAddressMapType *memory, uint64 start, uint64 size)
{
	uint32 i;

	for (i = 0U; i < MPU_CONFIG_REGION_NUM; i++) {
		MpuAddressRegionType *fixed = &memory->map[i];

		if ((start < (fixed->start + fixed->size)) && (fixed->start < (start + size))) {
			fixed->size = 0U;
		}
	}
}

sint32 armv8a_mmio_register(uint64 start, uint64 size, const Armv8aMmioOps *ops, void *instance)
{
	Armv8aMmioRegion *regions = virtual_cpu.target_state.device.regions;
	MpuAddressMapType *memory = &mpu_address_map;
	MpuAddressRegionType *maps;
	MpuAddressRegionType *map;
	sint32 i = 0;

	while ((i < ARMV8A_REGIONS_MAX) && (regions[i].ops != NULL)) {
		i++;
	}
	if ((i == ARMV8A_REGIONS_MAX) || (size == 0U) || ((start + size) < start)) {
		return -1;
	}
	make_room(memory, start, size);
	maps = realloc(memory->dynamic_map, sizeof(*maps) * (memory->dynamic_map_num + 1U));
	if (maps == NULL) {
		return -1;
	}
	memory->dynamic_map = maps;
	regions[i].ops = ops;
	regions[i].instance = instance;
	regions[i].map_index = memory->dynamic_map_num;
	map = &maps[regions[i].map_index];
	map->type = DEVICE;
	map->is_malloc = FALSE;
	map->permission = MPU_ADDRESS_REGION_PERM_ALL;
	map->start = start;
	map->size = size;
	map->mask = MPU_ADDRESS_REGION_MASK_ALL;
	map->data = (uint8 *)&regions[i];
	map->ops = &region_ops;
	memory->dynamic_map_num++;
	return i;
}

void armv8a_mmio_unregister(sint32 region)
{
	Armv8aMmioRegion *regions = virtual_cpu.target_state.device.regions;

	mpu_address_map.dynamic_map[regions[region].map_index].size = 0U;
	regions[region].ops = NULL;
}
