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

static inline A64PstateType A64PSTATE(const TargetCoreType *core)
{
	return core->reg.pstate;
}

/* Where the stack pointer that PSTATE selects is kept while it is not the current one */
static inline uint64 *armv8a_banked_sp(TargetCoreType *core, A64PstateType pstate)
{
	if (pstate.sp == 0U) {
		return &core->reg.system[A64_SYSREG_SP_EL0];
	}
	if (pstate.el == 1U) {
		return &core->reg.system[A64_SYSREG_SP_EL1];
	}
	return &core->reg.sp_el2;
}

static inline void A64PSTATEWrite(TargetCoreType *core, A64PstateType pstate)
{
	*armv8a_banked_sp(core, core->reg.pstate) = core->reg.sp;
	core->reg.pstate = pstate;
	core->reg.sp = *armv8a_banked_sp(core, pstate);
}

static inline uint64 A64SysReg(const TargetCoreType *core, uint32 id)
{
	return core->reg.system[id];
}

static inline void A64SysRegWrite(TargetCoreType *core, uint32 id, uint64 value)
{
	core->reg.system[id] = value;
}

/* armv8a_system.c */
Std_ReturnType A64SystemRead(TargetCoreType *core, uint32 id, uint64 *value);
Std_ReturnType A64SystemWrite(TargetCoreType *core, uint32 id, uint64 value);

static inline std_bool A64EventRegister(const TargetCoreType *core)
{
	return core->event;
}

static inline void A64EventRegisterWrite(TargetCoreType *core, std_bool set)
{
	core->event = set;
}

/* There is no interrupt controller yet. */
static inline std_bool A64InterruptPending(const TargetCoreType *core)
{
	(void)core;
	return FALSE;
}

#define ARMV8A_SCTLR_M 0x1U
#define ARMV8A_SCTLR_A 0x2U
#define ARMV8A_SCTLR_SA 0x8U
#define ARMV8A_SCTLR_SA0 0x10U

/* SCTLR_ELx of the current translation regime */
static inline uint64 armv8a_sctlr(const TargetCoreType *core)
{
	return core->reg.system[(core->reg.pstate.el == 2U) ? A64_SYSREG_SCTLR_EL2 : A64_SYSREG_SCTLR_EL1];
}

static inline Std_ReturnType A64CheckSPAlignment(TargetCoreType *core)
{
	uint64 check;

	if ((core->reg.sp & 15U) == 0U) {
		return STD_E_OK;
	}
	check = (core->reg.pstate.el == 0U) ? ARMV8A_SCTLR_SA0 : ARMV8A_SCTLR_SA;
	if ((armv8a_sctlr(core) & check) == 0U) {
		return STD_E_OK;
	}
	return armv8a_sp_alignment_fault(core);
}

static inline Std_ReturnType A64AlignmentFault(TargetCoreType *core, uint64 address, std_bool write)
{
	return armv8a_alignment_fault(core, address, write);
}

/* An unaligned access faults when it is ordered or exclusive, and any one with SCTLR_ELx.A. */
static inline std_bool armv8a_misaligned(const TargetCoreType *core, uint64 address, uint32 size, A64AccessType type)
{
	if ((address & (size - 1U)) == 0U) {
		return FALSE;
	}
	return (type == A64AccessType_ORDERED) || (type == A64AccessType_EXCLUSIVE) || ((armv8a_sctlr(core) & ARMV8A_SCTLR_A) != 0U);
}

static inline Std_ReturnType A64MemRead(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value)
{
	if (armv8a_misaligned(core, address, size, type)) {
		return armv8a_alignment_fault(core, address, FALSE);
	}
	return armv8a_memory_read(core, address, size, value);
}

static inline Std_ReturnType A64MemWrite(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value)
{
	if (armv8a_misaligned(core, address, size, type)) {
		return armv8a_alignment_fault(core, address, TRUE);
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
