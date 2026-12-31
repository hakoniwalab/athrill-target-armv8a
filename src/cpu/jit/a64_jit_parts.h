/*
 * What the translations of A64 and of AArch32 have in common
 * (a64_jit_emit.c and aarch32_jit_emit.c).
 *
 * The registers stay in the core's structure. T0 and T1 are host registers,
 * S0 and S1 fields of the context; none of them keeps a value from one
 * instruction to the next.
 */
#ifndef ATHRILL_ARMV8A_A64_JIT_PARTS_H
#define ATHRILL_ARMV8A_A64_JIT_PARTS_H

#include "a64_jit_emit.h"
#include <stddef.h>

#define T0(size) athrill_jit_temp(0U, (uint8)(size))
#define T1(size) athrill_jit_temp(1U, (uint8)(size))
#define S0(size) athrill_jit_ctx((uint32)offsetof(A64JitContext, scratch), (uint8)(size))
#define S1(size) athrill_jit_ctx((uint32)offsetof(A64JitContext, scratch2), (uint8)(size))
#define IMM(value) athrill_jit_imm((sint64)(value))
#define PC athrill_jit_core((uint32)offsetof(TargetCoreType, reg.pc), 8U)

/* X[n, size * 8]: register 31 is zero */
static inline AthrillJitOperand a64_jit_xzr(uint32 n, uint32 size)
{
	if (n == A64_REG_ZR) {
		return IMM(0);
	}
	return athrill_jit_core((uint32)(offsetof(TargetCoreType, reg.x) + (8U * n)), (uint8)size);
}

/* X[d, size * 8] = value: the upper half of the register becomes zero for 4 bytes. */
static inline void a64_jit_write_xzr(A64JitEmitter *e, uint32 d, AthrillJitOperand value)
{
	if (d != A64_REG_ZR) {
		athrill_jit_mov(e->b, a64_jit_xzr(d, 8U), value);
	}
}

/* PSTATE.<N,Z,C,V> as one word: a byte for each flag */
#define FLAGS athrill_jit_core((uint32)offsetof(TargetCoreType, reg.flags), 4U)
#define FLAG_N 0x00000001U
#define FLAG_Z 0x00000100U
#define FLAG_C 0x00010000U
#define FLAG_V 0x01000000U
#define SHIFT_Z 8U
#define SHIFT_C 16U
#define SHIFT_V 24U

static inline std_bool is_immediate(AthrillJitOperand operand)
{
	return operand.kind == ATHRILL_JIT_OPERAND_IMM;
}

/* The labels for this instruction's rare cases: jump there, or go on at resume, which the caller places. */
const A64JitRareCase *a64_jit_new_rare_case(A64JitEmitter *e);

/* FLAGS |= S0<0> << shift */
void a64_jit_add_flag(A64JitEmitter *e, uint32 shift);

/*
 * The flags of T0 = operand1 + operand2 or operand1 - operand2:
 *     C: the sum is below an operand; the difference does not borrow
 *     V: the operands' signs would not give this result's sign
 */
void a64_jit_write_sum_flags(A64JitEmitter *e, uint32 size, std_bool sub_op, AthrillJitOperand operand1, AthrillJitOperand operand2);

/*
 * if ConditionHolds(cond) then goto label. The conditions come in pairs, the
 * second the opposite of the first (not so AL and NV, which both hold).
 */
void a64_jit_jump_if_holds(A64JitEmitter *e, uint32 cond, AthrillJitLabel *label);

/* T0 = base + offset, checking SP before adding the offset. */
void a64_jit_base_address(A64JitEmitter *e, uint32 n, uint64 offset, const A64JitRareCase *rare);
void a64_jit_register_address(A64JitEmitter *e, uint32 n, uint32 m, A64ExtendType type, uint32 shift,
	const A64JitRareCase *rare);

/* option<1> == '0' is UNDEFINED. */
static inline std_bool a64_jit_index_is_undefined(A64ExtendType type)
{
	return ((uint32)type & 2U) == 0U;
}

/* T0 still holds the address of the access. A register offset can change SP alignment. */
void a64_jit_write_back(A64JitEmitter *e, uint32 n, AthrillJitOperand offset, A64IndexType index);

/*
 * armv8a_memory_pointer(): T1 = what to add to the address in T0 to get the
 * host's. An access of count times size bytes lies in one page, or it is a
 * rare case, as what is not aligned, not in the TLB, or a device.
 *
 * The exclusive or of the address and the tag of its page is the offset in the page.
 */
void a64_jit_find_host_memory(A64JitEmitter *e, uint32 size, uint32 count, A64AccessType type, std_bool write,
	const A64JitRareCase *rare);

#endif
