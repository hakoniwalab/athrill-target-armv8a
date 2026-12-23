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

static inline A64VectorType A64V(const TargetCoreType *core, uint32 n)
{
	return core->reg.v[n];
}

static inline void A64VWrite(TargetCoreType *core, uint32 n, A64VectorType value)
{
	core->reg.v[n] = value;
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

/* The address without an ignored top byte (armv8a_system.c) */
uint64 armv8a_branch_address(const TargetCoreType *core, uint64 address);

static inline void A64BranchTo(TargetCoreType *core, uint64 address)
{
	core->next_pc = core->top_byte_ignored ? armv8a_branch_address(core, address) : address;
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
	if (pstate.el != core->reg.pstate.el) {
		core->code_address = ARMV8A_TLB_NONE;
	}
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
	return armv8a_is_parallel(core) ? __atomic_load_n(&core->event, __ATOMIC_RELAXED) : core->event;
}

/*
 * Another core in its own thread may send an event at the same moment: either
 * it is still there after the clearing, or this core sees what came before it.
 */
static inline void A64EventRegisterWrite(TargetCoreType *core, std_bool set)
{
	if (armv8a_is_parallel(core)) {
		(void)__atomic_exchange_n(&core->event, set, __ATOMIC_ACQ_REL);
	}
	else {
		core->event = set;
	}
}

/* armv8a_system.c */
void A64SendEvent(TargetCoreType *core);
void A64WaitForEvent(TargetCoreType *core);

static inline uint32 A64InterruptLines(const TargetCoreType *core)
{
	return core->interrupt_lines;
}

/* The core halts; cpu_supply_clock() goes on when an interrupt is pending. */
static inline void A64WaitForInterrupt(TargetCoreType *core)
{
	core->is_halt = TRUE;
}

/* armv8a_timer.c */
uint64 A64PhysicalCounter(const TargetCoreType *core);

#define ARMV8A_SCTLR_SA 0x8U
#define ARMV8A_SCTLR_SA0 0x10U

/* The exceptions of the alignment checks (armv8a_system.c) */
Std_ReturnType armv8a_sp_alignment_fault(TargetCoreType *core);
Std_ReturnType A64AlignmentFault(TargetCoreType *core, uint64 address, std_bool write);

static inline Std_ReturnType A64CheckSPAlignment(TargetCoreType *core)
{
	uint64 sctlr;
	uint64 check;

	if ((core->reg.sp & 15U) == 0U) {
		return STD_E_OK;
	}
	sctlr = core->reg.system[(core->reg.pstate.el == 2U) ? A64_SYSREG_SCTLR_EL2 : A64_SYSREG_SCTLR_EL1];
	check = (core->reg.pstate.el == 0U) ? ARMV8A_SCTLR_SA0 : ARMV8A_SCTLR_SA;
	if ((sctlr & check) == 0U) {
		return STD_E_OK;
	}
	return armv8a_sp_alignment_fault(core);
}

static inline Std_ReturnType A64MemRead(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value)
{
	return armv8a_memory_read(core, address, size, type, value);
}

static inline Std_ReturnType A64MemWrite(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value)
{
	return armv8a_memory_write(core, address, size, type, value);
}

static inline void A64SetExclusiveMonitors(TargetCoreType *core, uint64 address, uint32 size)
{
	core->exclusive.valid = TRUE;
	core->exclusive.address = address;
	core->exclusive.size = size;
	core->exclusive.host = armv8a_memory_pointer(core, address, size, A64AccessType_EXCLUSIVE, FALSE);
	if (core->exclusive.host != NULL) {
		memcpy(core->exclusive.data, core->exclusive.host, size);
	}
}

/*
 * A store-exclusive passes once, for the address and size of the last
 * load-exclusive, when the memory still has what that one found.
 */
static inline std_bool A64ExclusiveMonitorsPass(TargetCoreType *core, uint64 address, uint32 size)
{
	const Armv8aExclusiveMonitor *monitor = &core->exclusive;
	std_bool pass = monitor->valid && (monitor->address == address) && (monitor->size == size);

	core->exclusive.valid = FALSE;
	if (pass && (monitor->host != NULL)) {
		pass = memcmp(monitor->data, monitor->host, size) == 0;
	}
	return pass;
}

static inline void A64ClearExclusiveLocal(TargetCoreType *core)
{
	core->exclusive.valid = FALSE;
}

#endif
