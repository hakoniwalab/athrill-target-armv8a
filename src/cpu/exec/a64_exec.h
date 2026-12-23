/*
 * The executors of the A64 instructions, indexed by the decoder's id.
 */
#ifndef ATHRILL_ARMV8A_A64_EXEC_H
#define ATHRILL_ARMV8A_A64_EXEC_H

#include "target_cpu.h"
#include "a64_decode.h"

/* From tools/glue_table.py (a64_gen.c); NULL where there is none. */
extern const A64Executor a64_generated_executors[A64_ID_NUM];

#ifdef ATHRILL_ENABLE_PARALLEL_CORES
/* a64_find_executor() gives those of a64_parallel.c from now on, where there is one. */
void a64_use_parallel_executors(void);
std_bool a64_uses_parallel_executors(void);
A64Executor a64_find_parallel_executor(A64DecodeId id);
#else
static inline std_bool a64_uses_parallel_executors(void)
{
	return FALSE;
}
#endif

/* The instruction's executor; never NULL (an undefined one reports itself). */
A64Executor a64_find_executor(uint32 insn);

#endif
