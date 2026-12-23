/*
 * The hand-written A64 executors: hints, barriers and prefetches. The others
 * are generated (a64_gen.c).
 */
#include "a64_exec.h"

/*
 * An instruction word that no instruction has, or UDF: UNDEFINED. The
 * instructions of Debug state are too: HLT without halting debug, DCPS and
 * DRPS outside of it.
 */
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
 * NOP, YIELD, CSDB, the unallocated hints, the prefetches and the barriers:
 * one core that runs its instructions in order sees no effect.
 */
static Std_ReturnType exec_no_operation(TargetCoreType *core, uint32 insn)
{
	(void)core;
	(void)insn;
	return STD_E_OK;
}

static const A64Executor a64_hand_executors[A64_ID_NUM] = {
	[A64_UNDEFINED] = exec_undefined,
	[A64_UDF_only_perm_undef] = exec_undefined,
	[A64_HLT_EX_exception] = exec_undefined,
	[A64_DCPS1_DC_exception] = exec_undefined,
	[A64_DCPS2_DC_exception] = exec_undefined,
	[A64_DCPS3_DC_exception] = exec_undefined,
	[A64_DRPS_64E_branch_reg] = exec_undefined,
	[A64_NOP_HI_hints] = exec_no_operation,
	[A64_YIELD_HI_hints] = exec_no_operation,
	[A64_CSDB_HI_hints] = exec_no_operation,
	[A64_HINT_HM_hints] = exec_no_operation,
	[A64_DSB_BO_barriers] = exec_no_operation,
	[A64_DMB_BO_barriers] = exec_no_operation,
	[A64_ISB_BI_barriers] = exec_no_operation,
	[A64_PRFM_P_loadlit] = exec_no_operation,
	[A64_PRFUM_P_ldst_unscaled] = exec_no_operation,
	[A64_PRFM_P_ldst_pos] = exec_no_operation,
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
