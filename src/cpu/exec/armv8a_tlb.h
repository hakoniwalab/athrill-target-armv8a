/*
 * Forgetting translations. Each core has its own TLB; the translation tables
 * are in the memory all the cores share.
 */
#ifndef ATHRILL_ARMV8A_TLB_H
#define ATHRILL_ARMV8A_TLB_H

#include "target_cpu.h"

/* This core's: everything, or what is not global (another ASID) */
void armv8a_tlb_flush(TargetCoreType *core);
void armv8a_tlb_flush_not_global(TargetCoreType *core);

/*
 * A TLBI instruction (an A64SystemId) with its operand: on this core, or on
 * all of them when it is Inner Shareable. Other ids do nothing.
 */
void armv8a_tlb_maintain(TargetCoreType *core, uint32 id, uint64 value);

#endif
