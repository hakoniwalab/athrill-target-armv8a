/*
 * The hand-written A64 executors: hints, barriers, prefetches and the
 * system registers. The others are generated (a64_gen.c).
 */
#include "a64_exec.h"
#include "arm_common/a64_profile.h"

/* An instruction word that no instruction has, or UDF: UNDEFINED */
static Std_ReturnType exec_undefined(TargetCoreType *core, uint32 insn)
{
	(void)core;
	(void)insn;
	return STD_E_DECODE;
}

/* An instruction the decoder knows and this target does not have yet */
static Std_ReturnType exec_unsupported(TargetCoreType *core, uint32 insn)
{
	core->fault = "instruction not supported yet";
	core->fault_address = insn;
	return STD_E_EXEC;
}

/*
 * NOP, YIELD, SEV, SEVL, CSDB, the unallocated hints, the prefetches and the
 * barriers: one core that runs its instructions in order sees no effect.
 * WFE and WFI may complete at any time; until there are interrupts to wait
 * for they complete at once.
 */
static Std_ReturnType exec_no_operation(TargetCoreType *core, uint32 insn)
{
	(void)core;
	(void)insn;
	return STD_E_OK;
}

/* op0:op1:CRn:CRm:op2 of an MRS or MSR (register) */
#define SYSTEM_REGISTER(op0, op1, crn, crm, op2) (((op0) << 14U) | ((op1) << 11U) | ((crn) << 7U) | ((crm) << 3U) | (op2))
#define SYSTEM_REGISTER_NZCV SYSTEM_REGISTER(3U, 3U, 4U, 2U, 0U)

static Std_ReturnType unknown_system_register(TargetCoreType *core, uint32 id)
{
	core->fault = "system register not supported yet (op0:op1:CRn:CRm:op2)";
	core->fault_address = id;
	return STD_E_EXEC;
}

/* MRS <Xt>, <systemreg> */
static Std_ReturnType exec_MRS_RS_systemmove(TargetCoreType *core, uint32 insn)
{
	uint32 id = SYSTEM_REGISTER(2U + a64_MRS_RS_systemmove_o0(insn), a64_MRS_RS_systemmove_op1(insn),
		a64_MRS_RS_systemmove_CRn(insn), a64_MRS_RS_systemmove_CRm(insn), a64_MRS_RS_systemmove_op2(insn));
	A64FlagsType flags = core->reg.flags;
	uint64 value;

	if (id != SYSTEM_REGISTER_NZCV) {
		return unknown_system_register(core, id);
	}
	value = ((uint64)flags.n << 31U) | ((uint64)flags.z << 30U) | ((uint64)flags.c << 29U) | ((uint64)flags.v << 28U);
	A64XZRWrite(core, a64_MRS_RS_systemmove_Rt(insn), 64U, value);
	return STD_E_OK;
}

/* MSR <systemreg>, <Xt> */
static Std_ReturnType exec_MSR_SR_systemmove(TargetCoreType *core, uint32 insn)
{
	uint32 id = SYSTEM_REGISTER(2U + a64_MSR_SR_systemmove_o0(insn), a64_MSR_SR_systemmove_op1(insn),
		a64_MSR_SR_systemmove_CRn(insn), a64_MSR_SR_systemmove_CRm(insn), a64_MSR_SR_systemmove_op2(insn));
	uint64 value = A64XZR(core, a64_MSR_SR_systemmove_Rt(insn), 64U);

	if (id != SYSTEM_REGISTER_NZCV) {
		return unknown_system_register(core, id);
	}
	core->reg.flags.n = (uint8)((value >> 31U) & 1U);
	core->reg.flags.z = (uint8)((value >> 30U) & 1U);
	core->reg.flags.c = (uint8)((value >> 29U) & 1U);
	core->reg.flags.v = (uint8)((value >> 28U) & 1U);
	return STD_E_OK;
}

static const A64Executor a64_hand_executors[A64_ID_NUM] = {
	[A64_UNDEFINED] = exec_undefined,
	[A64_UDF_only_perm_undef] = exec_undefined,
	[A64_NOP_HI_hints] = exec_no_operation,
	[A64_YIELD_HI_hints] = exec_no_operation,
	[A64_WFE_HI_hints] = exec_no_operation,
	[A64_WFI_HI_hints] = exec_no_operation,
	[A64_SEV_HI_hints] = exec_no_operation,
	[A64_SEVL_HI_hints] = exec_no_operation,
	[A64_CSDB_HI_hints] = exec_no_operation,
	[A64_HINT_HM_hints] = exec_no_operation,
	[A64_DSB_BO_barriers] = exec_no_operation,
	[A64_DMB_BO_barriers] = exec_no_operation,
	[A64_ISB_BI_barriers] = exec_no_operation,
	[A64_PRFM_P_loadlit] = exec_no_operation,
	[A64_PRFUM_P_ldst_unscaled] = exec_no_operation,
	[A64_PRFM_P_ldst_pos] = exec_no_operation,
	[A64_MSR_SR_systemmove] = exec_MSR_SR_systemmove,
	[A64_MRS_RS_systemmove] = exec_MRS_RS_systemmove,
};

A64Executor a64_find_executor(uint32 insn)
{
	uint32 id = (uint32)a64_decode(insn);

	if (a64_generated_executors[id] != NULL) {
		return a64_generated_executors[id];
	}
	if (a64_hand_executors[id] != NULL) {
		return a64_hand_executors[id];
	}
	return exec_unsupported;
}
