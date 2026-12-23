/*
 * The executors of the A64 instructions, indexed by the decoder's id.
 */
#ifndef ATHRILL_ARMV8A_A64_EXEC_H
#define ATHRILL_ARMV8A_A64_EXEC_H

#include "target_cpu.h"
#include "a64_decode.h"

/* From tools/glue_table.py (a64_gen.c); NULL where there is none. */
extern const A64Executor a64_generated_executors[A64_ID_NUM];

/* The instruction's executor; never NULL (an undefined one reports itself). */
A64Executor a64_find_executor(uint32 insn);

#endif
