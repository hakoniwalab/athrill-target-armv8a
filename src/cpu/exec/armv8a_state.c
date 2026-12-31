/*
 * The state of a core for snapshots.
 *
 * The TLB is not saved, but empty after each save, in the run that goes on too.
 * An Armv8-A TLB may lose an entry at any time. Saving it would not do: the JIT goes
 * on with pages that the TLB has lost, so what is in the TLB depends on which
 * blocks there are, and a restored run begins without any.
 */
#include "armv8a_state.h"
#include "armv8a_system.h"
#include "armv8a_tlb.h"
#include "device_state.h"

#define AARCH32_USER 0x10U
#define PMSELR_LAST 31U
#define NOWHERE UINT64_MAX	/* the exclusive's address is not in the host's memory */

static void processor_state(CpuRegisterType *reg, const AthrillStateIo *io)
{
	A64FlagsType *flags = &reg->flags;
	A64PstateType *pstate = &reg->pstate;
	uint8 ge = pstate->ge;		/* two bit-fields */
	uint8 big_endian = pstate->big_endian;
	uint8 el;
	uint8 mode;

	ATHRILL_STATE_U8(io, flags, n, 1U);
	ATHRILL_STATE_U8(io, flags, z, 1U);
	ATHRILL_STATE_U8(io, flags, c, 1U);
	ATHRILL_STATE_U8(io, flags, v, 1U);
	el = ATHRILL_STATE_U8(io, pstate, el, ARMV8A_LEVELS - 1U);
	ATHRILL_STATE_U8(io, pstate, sp, 1U);
	ATHRILL_STATE_U8(io, pstate, daif, 0xFU);
	ATHRILL_STATE_U8(io, pstate, ss, 1U);
	io->value(io->context, "il", ATHRILL_STATE_TYPE_U8, &pstate->il, 1U);
	mode = (uint8)io->value(io->context, "mode", ATHRILL_STATE_TYPE_U8, &pstate->mode, AARCH32_USER);
	if ((mode != 0U) && ((mode != AARCH32_USER) || (el != 0U))) {
		io->refuse(io->context, "invalid CPU mode");
	}
	ATHRILL_STATE_U8(io, pstate, thumb, 1U);
	ATHRILL_STATE_U8(io, pstate, it, UINT8_MAX);
	ATHRILL_STATE_U8(io, pstate, q, 1U);
	io->value(io->context, "ge", ATHRILL_STATE_TYPE_U8, &ge, 0xFU);
	io->value(io->context, "big_endian", ATHRILL_STATE_TYPE_U8, &big_endian, 1U);
	if (io->mode == ATHRILL_STATE_LOAD) {
		pstate->ge = ge & 0xFU;
		pstate->big_endian = big_endian & 1U;
	}
}

/* Each field is a separate feature level. An older state can advertise less. */
static std_bool newer_features(uint64 saved, uint64 supported)
{
	while (saved != 0U) {
		if ((saved & 0xFU) > (supported & 0xFU)) {
			return TRUE;
		}
		saved >>= 4U;
		supported >>= 4U;
	}
	return FALSE;
}

static void registers(TargetCoreType *core, const AthrillStateIo *io)
{
	CpuRegisterType *reg = &core->reg;
	std_bool newer = FALSE;
	uint32 i;

	for (i = 0U; i < 31U; i++) {
		ATHRILL_STATE_U64(io, reg, x[i]);
	}
	for (i = 0U; i < 32U; i++) {
		A64VectorType *v = &reg->v[i];

		ATHRILL_STATE_U64(io, v, part[0]);
		ATHRILL_STATE_U64(io, v, part[1]);
	}
	ATHRILL_STATE_U64(io, reg, sp);
	ATHRILL_STATE_U64(io, reg, pc);
	processor_state(reg, io);
	ATHRILL_STATE_U64(io, reg, sp_el2);
	for (i = 0U; i < A64_SYSREG_NUM; i++) {
		uint64 value = ATHRILL_STATE_U64(io, reg, system[i]);

		if ((i == A64_SYSREG_PMSELR_EL0) && (value > PMSELR_LAST)) {
			io->refuse(io->context, "invalid event counter");	/* it selects among system[] */
		}
		if ((io->mode == ATHRILL_STATE_CHECK) && (core->processor == ARMV8A_CORTEX_A76)) {
			if (((i == A64_SYSREG_ID_AA64ISAR0_EL1) && newer_features(value, ARMV8A_A76_ISAR0))
				|| ((i == A64_SYSREG_ID_AA64ISAR1_EL1) && newer_features(value, ARMV8A_A76_ISAR1))) {
				newer = TRUE;
			}
		}
	}
	if (newer) {
		io->refuse(io->context, "Cortex-A76 ID_AA64ISAR0 or ID_AA64ISAR1 requires a newer Athrill");
	}
}

/* The region i as they are looked up, the ones of the Devicetree first; NULL: no more */
static const MpuAddressRegionType *memory_region(const MpuAddressMapType *map, uint32 i)
{
	if (i < map->dynamic_map_num) {
		return &map->dynamic_map[i];
	}
	i -= map->dynamic_map_num;
	return (i < MPU_CONFIG_REGION_NUM) ? &map->map[i] : NULL;
}

static uint64 physical_address(const MpuAddressMapType *map, const uint8 *host)
{
	const MpuAddressRegionType *region;
	uint32 i;

	for (i = 0U; (region = memory_region(map, i)) != NULL; i++) {
		if ((region->type != DEVICE) && (region->data != NULL) && (host >= region->data)
			&& ((uint64)(host - region->data) < region->size)) {
			return region->start + (uint64)(host - region->data);
		}
	}
	return NOWHERE;
}

/* NULL: not all of it is in one region of ROM or RAM */
static const MpuAddressRegionType *region_of(const MpuAddressMapType *map, uint64 physical, uint32 size)
{
	const MpuAddressRegionType *region;
	uint32 i;

	for (i = 0U; (region = memory_region(map, i)) != NULL; i++) {
		if ((region->type != DEVICE) && (physical >= region->start) && (size <= region->size)
			&& ((physical - region->start) <= (region->size - size))) {
			return region;
		}
	}
	return NULL;
}

/*
 * Without the place in the memory a store-exclusive would pass whatever another core
 * has written meanwhile, and a lock would have two owners.
 */
static void monitor_state(Armv8aExclusiveMonitor *monitor, const MpuAddressMapType *map, const AthrillStateIo *io)
{
	uint64 physical = NOWHERE;
	uint32 size;
	uint32 i;

	if (!ATHRILL_STATE_BOOL(io, monitor, valid)) {
		return;
	}
	if (monitor->host != NULL) {
		physical = physical_address(map, monitor->host);
		if ((io->mode == ATHRILL_STATE_ASK) && (physical == NOWHERE)) {
			io->refuse(io->context, "the memory of an exclusive access is not found");
		}
	}
	ATHRILL_STATE_U64(io, monitor, address);
	size = ATHRILL_STATE_U32(io, monitor, size, sizeof(monitor->data));
	physical = io->value(io->context, "physical", ATHRILL_STATE_TYPE_U64, &physical, UINT64_MAX);
	if ((size == 0U) || ((size & (size - 1U)) != 0U)
		|| ((physical != NOWHERE) && (region_of(map, physical, size) == NULL))) {
		io->refuse(io->context, "invalid exclusive access");
		return;
	}
	if (io->mode == ATHRILL_STATE_LOAD) {
		monitor->physical = physical;
	}
	for (i = 0U; (physical != NOWHERE) && (i < size); i++) {
		ATHRILL_STATE_U8(io, monitor, data[i], UINT8_MAX);
	}
}

void armv8a_core_state(TargetCoreType *core, const MpuAddressMapType *map, const AthrillStateIo *io)
{
	if ((io->mode == ATHRILL_STATE_ASK) && (core->fault != NULL)) {
		io->refuse(io->context, "the core has stopped");
	}
	registers(core, io);
	ATHRILL_STATE_U64(io, core, instructions);
	ATHRILL_STATE_U64(io, core, vector);
	ATHRILL_STATE_BOOL(io, core, event);
	ATHRILL_STATE_BOOL(io, core, device_accessed);
	ATHRILL_STATE_BOOL(io, core, is_halt);
	/* With the controller's lines: it hears of changes only. */
	ATHRILL_STATE_U32(io, core, timer_lines, (1U << ARMV8A_TIMER_NUM) - 1U);
	monitor_state(&core->exclusive, map, io);
	if ((io->mode == ATHRILL_STATE_SAVE) || (io->mode == ATHRILL_STATE_LOAD)) {
		armv8a_tlb_flush(core);
		core->memory_window.valid = FALSE;
	}
}

void armv8a_core_loaded(TargetCoreType *core, const MpuAddressMapType *map, const AthrillStateParts *parts)
{
	Armv8aExclusiveMonitor *monitor = &core->exclusive;
	const MpuAddressRegionType *region;
	uint64 physical = monitor->physical;

	armv8a_system_loaded(core);
	monitor->host = NULL;
	if (!monitor->valid || (physical == NOWHERE)) {
		return;
	}
	region = region_of(map, physical, monitor->size);
	if ((region == NULL) || (region->data == NULL)) {
		parts->refuse(parts->context, "cpu", "", "no memory for an exclusive access");
		return;
	}
	monitor->host = region->data + (physical - region->start);
}
