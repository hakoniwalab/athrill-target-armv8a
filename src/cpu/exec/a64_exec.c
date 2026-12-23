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

/*
 * NOP, YIELD, CSDB, the unallocated hints, the prefetches and the barriers:
 * one core that runs its instructions in order sees no effect. Cores in
 * threads of their own have other barriers (a64_parallel.c).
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

#ifdef ATHRILL_ENABLE_PARALLEL_CORES
/*
 * The generated table or, for cores in threads of their own, a copy with other
 * executors in it. So the interpreter's loop is the same with and without them.
 */
static const A64Executor *first_executors = a64_generated_executors;
static A64Executor parallel_executors[A64_ID_NUM];

void a64_use_parallel_executors(void)
{
	A64Executor execute;
	uint32 id;

	for (id = 0U; id < (uint32)A64_ID_NUM; id++) {
		execute = a64_find_parallel_executor((A64DecodeId)id);
		parallel_executors[id] = (execute != NULL) ? execute : a64_generated_executors[id];
	}
	first_executors = parallel_executors;
}

std_bool a64_uses_parallel_executors(void)
{
	return first_executors == parallel_executors;
}
#else
#define first_executors a64_generated_executors
#endif

/* Every instruction of the decoder is in one of the two tables: tools/generate_glue.py checks it. */
A64Executor a64_find_executor(uint32 insn)
{
	uint32 id = (uint32)a64_decode(insn);

	if (first_executors[id] != NULL) {
		return first_executors[id];
	}
	return a64_hand_executors[id];
}
