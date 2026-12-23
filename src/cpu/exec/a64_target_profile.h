/*
 * The operations athrill-arm-common's A64 pseudo-code calls (a64_profile.h),
 * on this target's core.
 */
#ifndef ATHRILL_ARMV8A_A64_TARGET_PROFILE_H
#define ATHRILL_ARMV8A_A64_TARGET_PROFILE_H

#include "target_cpu.h"
#include "armv8a_memory.h"

static inline uint64 A64X(const TargetCoreType *core, uint32 n)
{
	return core->reg.x[n];
}

static inline void A64XWrite(TargetCoreType *core, uint32 n, uint64 value)
{
	core->reg.x[n] = value;
}

static inline uint64 A64SP(const TargetCoreType *core)
{
	return core->reg.sp;
}

static inline void A64SPWrite(TargetCoreType *core, uint64 value)
{
	core->reg.sp = value;
}

static inline uint64 A64PC(const TargetCoreType *core)
{
	return core->reg.pc;
}

static inline void A64BranchTo(TargetCoreType *core, uint64 address)
{
	core->next_pc = address;
}

static inline A64FlagsType A64Flags(const TargetCoreType *core)
{
	return core->reg.flags;
}

static inline void A64FlagsWrite(TargetCoreType *core, A64FlagsType flags)
{
	core->reg.flags = flags;
}

static inline Std_ReturnType A64CheckSPAlignment(TargetCoreType *core)
{
	if ((core->reg.sp & 15U) != 0U) {
		return armv8a_fault(core, "SP alignment fault", core->reg.sp);
	}
	return STD_E_OK;
}

static inline Std_ReturnType A64AlignmentFault(TargetCoreType *core, uint64 address)
{
	return armv8a_fault(core, "alignment fault", address);
}

static inline Std_ReturnType A64MemRead(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value)
{
	if (((type == A64AccessType_ORDERED) || (type == A64AccessType_EXCLUSIVE)) && ((address & (size - 1U)) != 0U)) {
		return A64AlignmentFault(core, address);
	}
	return armv8a_memory_read(core, address, size, value);
}

static inline Std_ReturnType A64MemWrite(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value)
{
	if (((type == A64AccessType_ORDERED) || (type == A64AccessType_EXCLUSIVE)) && ((address & (size - 1U)) != 0U)) {
		return A64AlignmentFault(core, address);
	}
	return armv8a_memory_write(core, address, size, value);
}

static inline void A64SetExclusiveMonitors(TargetCoreType *core, uint64 address, uint32 size)
{
	core->exclusive.valid = TRUE;
	core->exclusive.address = address;
	core->exclusive.size = size;
}

/* A store-exclusive passes for the address and size of the last load-exclusive, once. */
static inline std_bool A64ExclusiveMonitorsPass(TargetCoreType *core, uint64 address, uint32 size)
{
	std_bool pass = core->exclusive.valid && (core->exclusive.address == address) && (core->exclusive.size == size);

	core->exclusive.valid = FALSE;
	return pass;
}

static inline void A64ClearExclusiveLocal(TargetCoreType *core)
{
	core->exclusive.valid = FALSE;
}

#endif
