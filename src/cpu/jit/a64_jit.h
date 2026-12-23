/*
 * The JIT: blocks of A64 instructions become host code, through Athrill's
 * block builder (src/main/jit/athrill_jit.h in the core). It is built with
 * ATHRILL_ENABLE_JIT=ON and used with DEVICE_CONFIG_ARMV8A_JIT 1; clocks,
 * counters and results are those of the interpreter.
 */
#ifndef ATHRILL_ARMV8A_A64_JIT_H
#define ATHRILL_ARMV8A_A64_JIT_H

#include "target_cpu.h"

#ifdef ATHRILL_ENABLE_JIT

/* DEVICE_CONFIG_ARMV8A_JIT */
std_bool a64_jit_enabled(void);

/*
 * Runs the block at the pc, up to max_clocks instructions, and advances the
 * clock. The result is the number of instructions; 0: the interpreter has to
 * run the next one. *start says whether a block may begin at the pc; when the
 * result is 0 it is set for the instruction after the next one, if that comes
 * next in memory. An error is one of cpu_supply_clock().
 */
uint64 a64_jit_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, std_bool *start, Std_ReturnType *err);

/* Forgets the blocks of a page of the decode cache, before the page is used for other code. */
void a64_jit_forget_page(Armv8aDecodePage *page);

#else

static inline void a64_jit_forget_page(Armv8aDecodePage *page)
{
	(void)page;
}

#endif

/*
 * What follows an executor (cpu_config.c): the exception of an undefined
 * instruction, the stop of the simulator, the new pc. An error: the core stops.
 */
Std_ReturnType armv8a_complete_instruction(TargetCoreType *core, uint32 insn, Std_ReturnType err);

#endif
