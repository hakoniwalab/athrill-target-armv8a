/*
 * The JIT: blocks of A64 instructions become host code, through Athrill's
 * block builder (src/main/jit/athrill_jit.h in the core). It is built with
 * ATHRILL_ENABLE_JIT=ON and used with DEVICE_CONFIG_ARMV8A_JIT 1; clocks,
 * counters and results are those of the interpreter.
 */
#ifndef ATHRILL_ARMV8A_A64_JIT_H
#define ATHRILL_ARMV8A_A64_JIT_H

#include "target_cpu.h"
#include <stdio.h>

#define A64_JIT_ALL_ASIDS 0x10000U

#ifdef ATHRILL_ENABLE_JIT

/* DEVICE_CONFIG_ARMV8A_JIT */
std_bool a64_jit_enabled(void);

/* What the machine's JIT did, when it was used; a process does it by itself at its end. */
void a64_jit_report(FILE *stream);

/*
 * Runs blocks from the pc on, up to max_clocks instructions, and advances the
 * clock. The result is the number of instructions; 0: the interpreter has to
 * run the next one. *start says whether a block may begin at the pc; when the
 * result is 0 it is set for the instruction after the next one, if that comes
 * next in memory. An error is one of cpu_supply_clock().
 */
uint64 a64_jit_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, std_bool *start, Std_ReturnType *err);

/* Before a page of the decode cache is used for other code: its blocks go. No block may be running. */
void a64_jit_forget_page(TargetCoreType *core, Armv8aDecodePage *page);

/* Before the core is reset: all blocks are gone already. */
void a64_jit_forget_core(TargetCoreType *core);

/*
 * Translations are not valid any more: all, the ones of an ASID, or the ones
 * of an address (with A64_JIT_ALL_ASIDS or an ASID). No block may lead to one
 * there without a new look.
 */
void a64_jit_forget_addresses(TargetCoreType *core);
void a64_jit_forget_asid(TargetCoreType *core, uint32 asid);
void a64_jit_forget_address(TargetCoreType *core, uint64 address, uint32 asid);

/* TTBR0_EL1 or TTBR1_EL1 has a new value. What is known of the old address space is kept for its return. */
void a64_jit_change_space(TargetCoreType *core);

/* Whether any core has blocks made from the physical page. Writes to it must not go past a64_jit_memory_written(). */
std_bool a64_jit_has_code(uint64 physical);

/*
 * A write to physical memory, by a core or a device: blocks any core made from
 * it are not used again. The core that writes ends its own after this
 * instruction; the others are not running and look before they do.
 */
void a64_jit_memory_written(uint64 physical, uint32 size);

#else

static inline void a64_jit_report(FILE *stream)
{
	(void)stream;
}

static inline void a64_jit_forget_page(TargetCoreType *core, Armv8aDecodePage *page)
{
	(void)core;
	(void)page;
}

static inline void a64_jit_forget_core(TargetCoreType *core)
{
	(void)core;
}

static inline void a64_jit_forget_addresses(TargetCoreType *core)
{
	(void)core;
}

static inline void a64_jit_forget_asid(TargetCoreType *core, uint32 asid)
{
	(void)core;
	(void)asid;
}

static inline void a64_jit_forget_address(TargetCoreType *core, uint64 address, uint32 asid)
{
	(void)core;
	(void)address;
	(void)asid;
}

static inline void a64_jit_change_space(TargetCoreType *core)
{
	(void)core;
}

static inline std_bool a64_jit_has_code(uint64 physical)
{
	(void)physical;
	return FALSE;
}

static inline void a64_jit_memory_written(uint64 physical, uint32 size)
{
	(void)physical;
	(void)size;
}

#endif

/*
 * What follows an executor (cpu_config.c): the exception of an undefined
 * instruction, the stop of the simulator, the new pc. An error: the core stops.
 */
Std_ReturnType armv8a_complete_instruction(TargetCoreType *core, uint32 insn, Std_ReturnType err);

#endif
