/*
 * For operations on independent halves, read each half before storing it,
 * even when Vd is Vn or Vm. For Q = 0 clear the upper half after the low
 * one. Moves that cross halves take their sources before writing Vd.
 */
#include "a64_jit_parts.h"
#include "a64_exec.h"

static AthrillJitOperand half(uint32 reg, uint32 part)
{
	return athrill_jit_core((uint32)offsetof(TargetCoreType, reg.v[reg].part[part]), 8U);
}

static AthrillJitOperand system_register(uint32 id)
{
	return athrill_jit_core((uint32)offsetof(TargetCoreType, reg.system[id]), 8U);
}

/* The block fixes EL. Check the live controls before touching Vd, leaving
 * the exception, including HCR_EL2.TGE routing, to a64_check_fp_enabled(). */
static const A64JitRareCase *check_access(A64JitEmitter *e)
{
	const A64JitRareCase *rare = a64_jit_new_rare_case(e);

	if (e->el < 2U) {
		uint64 required = (e->el == 0U) ? 3ULL << 20U : 1ULL << 20U;

		athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(8U), system_register(A64_SYSREG_CPACR_EL1), IMM(required));
		athrill_jit_jump_if(e->b, ATHRILL_JIT_NE, T0(8U), IMM(required), rare->label);
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(8U), system_register(A64_SYSREG_CPTR_EL2), IMM(A64_CPTR_TFP));
	athrill_jit_jump_if(e->b, ATHRILL_JIT_NE, T0(8U), IMM(0), rare->label);
	return rare;
}

static A64JitResult finish(A64JitEmitter *e, const A64JitRareCase *rare, uint32 d, uint32 Q)
{
	if (Q == 0U) {
		athrill_jit_mov(e->b, half(d, 1U), IMM(0));
	}
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

static void logical(AthrillJitBuilder *b, A64VectorLogic op, AthrillJitOperand d, AthrillJitOperand n, AthrillJitOperand m)
{
	if ((op == A64VectorLogic_BIC) || (op == A64VectorLogic_ORN) || (op == A64VectorLogic_BIF)) {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, T1(8U), m, IMM(~0ULL));
		m = T1(8U);
	}
	switch (op) {
	case A64VectorLogic_AND:
	case A64VectorLogic_BIC:
		athrill_jit_alu(b, ATHRILL_JIT_AND, d, n, m);
		break;
	case A64VectorLogic_ORR:
	case A64VectorLogic_ORN:
		athrill_jit_alu(b, ATHRILL_JIT_OR, d, n, m);
		break;
	case A64VectorLogic_EOR:
		athrill_jit_alu(b, ATHRILL_JIT_XOR, d, n, m);
		break;
	default: {
		/* Select n where mask is set, otherwise base. */
		AthrillJitOperand base = (op == A64VectorLogic_BSL) ? m : d;
		AthrillJitOperand mask = (op == A64VectorLogic_BSL) ? d : m;

		athrill_jit_alu(b, ATHRILL_JIT_XOR, T0(8U), base, n);
		athrill_jit_alu(b, ATHRILL_JIT_AND, T0(8U), T0(8U), mask);
		athrill_jit_alu(b, ATHRILL_JIT_XOR, d, base, T0(8U));
		break;
	}
	}
}

A64JitResult a64_jit_simd_logical(A64JitEmitter *e, const a64_simd_logical_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	uint32 i;

	for (i = 0U; i <= in->Q; i++) {
		logical(e->b, in->op, half(in->d, i), half(in->n, i), half(in->m, i));
	}
	return finish(e, rare, in->d, in->Q);
}

/* Repeat a lane mask across a half. */
static uint64 repeat(uint64 mask, uint32 bits)
{
	return mask * (~0ULL / A64Ones(bits));
}

/*
 * Reserve the high bit of each lane for the carry or borrow. Adding the
 * low bits cannot carry out of the lane. For subtraction, set the high
 * bit of the minuend so a borrow stops there, then invert that bit to
 * get the borrow. In both cases XOR in the two original high bits.
 */
static void arithmetic(AthrillJitBuilder *b, AthrillJitOperand d, AthrillJitOperand n, AthrillJitOperand m,
	uint32 bits, std_bool sub)
{
	uint64 high = repeat(1ULL << (bits - 1U), bits);

	if (bits == 64U) {
		athrill_jit_alu(b, sub ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, d, n, m);
		return;
	}
	athrill_jit_alu(b, sub ? ATHRILL_JIT_OR : ATHRILL_JIT_AND, T0(8U), n, IMM(sub ? high : ~high));
	athrill_jit_alu(b, ATHRILL_JIT_AND, T1(8U), m, IMM(~high));
	athrill_jit_alu(b, sub ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, T0(8U), T0(8U), T1(8U));
	if (sub) {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, T0(8U), T0(8U), IMM(high));
	}
	athrill_jit_alu(b, ATHRILL_JIT_XOR, T1(8U), n, m);
	athrill_jit_alu(b, ATHRILL_JIT_AND, T1(8U), T1(8U), IMM(high));
	athrill_jit_alu(b, ATHRILL_JIT_XOR, d, T0(8U), T1(8U));
}

/* Turn each selected high bit into a full lane of ones. The shift puts
 * one bit at the foot of each lane, so multiplying by the lane mask
 * fills disjoint ranges. */
static void lane_mask(AthrillJitBuilder *b, AthrillJitOperand d, uint32 bits, uint64 high, std_bool invert)
{
	athrill_jit_alu(b, ATHRILL_JIT_AND, T0(8U), T0(8U), IMM(high));
	if (invert) {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, T0(8U), T0(8U), IMM(high));
	}
	athrill_jit_alu(b, ATHRILL_JIT_SHR, T0(8U), T0(8U), IMM(bits - 1U));
	athrill_jit_alu(b, ATHRILL_JIT_MUL, d, T0(8U), IMM(A64Ones(bits)));
}

/* For equality, test n XOR m for zero. For CMTST, test n AND m for
 * nonzero. Adding the low bits to all low bits set raises the high bit
 * iff the low bits were nonzero. Even their maximum sum fits the lane. */
static void test_bits(AthrillJitBuilder *b, AthrillJitOperand d, AthrillJitOperand n, AthrillJitOperand m,
	uint32 bits, std_bool equal)
{
	uint64 high = repeat(1ULL << (bits - 1U), bits);

	if (bits == 64U && equal) {
		athrill_jit_set_if(b, ATHRILL_JIT_EQ, T0(8U), n, m);
		athrill_jit_alu(b, ATHRILL_JIT_SUB, d, IMM(0), T0(8U));
		return;
	}
	if (is_immediate(m)) {
		athrill_jit_mov(b, T1(8U), n);
	}
	else {
		athrill_jit_alu(b, equal ? ATHRILL_JIT_XOR : ATHRILL_JIT_AND, T1(8U), n, m);
	}
	if (bits == 64U) {
		athrill_jit_set_if(b, ATHRILL_JIT_NE, T0(8U), T1(8U), IMM(0));
		athrill_jit_alu(b, ATHRILL_JIT_SUB, d, IMM(0), T0(8U));
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_AND, T0(8U), T1(8U), IMM(~high));
	athrill_jit_alu(b, ATHRILL_JIT_ADD, T0(8U), T0(8U), IMM(~high));
	athrill_jit_alu(b, ATHRILL_JIT_OR, T0(8U), T0(8U), T1(8U));
	lane_mask(b, d, bits, high, equal);
}

/* Compare a >= b. Setting a's high bit and clearing b's prevents a
 * borrow into the next lane. The result's high bit then says whether
 * a's low bits were >= b's. Where the original high bits differ, use
 * a's high bit for unsigned or b's for signed. GT is the inverse of
 * GE with the operands swapped. */
static void compare(AthrillJitBuilder *b, AthrillJitOperand d, AthrillJitOperand a, AthrillJitOperand c,
	uint32 bits, std_bool is_unsigned, std_bool invert)
{
	uint64 high = repeat(1ULL << (bits - 1U), bits);
	AthrillJitOperand different = is_unsigned ? a : c;

	if (bits == 64U) {
		AthrillJitCond cond = is_unsigned ? ATHRILL_JIT_GEU : ATHRILL_JIT_GES;

		if (invert) {
			cond = is_unsigned ? ATHRILL_JIT_LTU : ATHRILL_JIT_LTS;
		}
		athrill_jit_set_if(b, cond, T0(8U), a, c);
		athrill_jit_alu(b, ATHRILL_JIT_SUB, d, IMM(0), T0(8U));
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_OR, T0(8U), a, IMM(high));
	athrill_jit_alu(b, ATHRILL_JIT_AND, T1(8U), c, IMM(~high));
	athrill_jit_alu(b, ATHRILL_JIT_SUB, T0(8U), T0(8U), T1(8U));
	/* Select the high bit of "different" where a XOR c has a high bit. */
	athrill_jit_alu(b, ATHRILL_JIT_XOR, T1(8U), a, c);
	athrill_jit_alu(b, ATHRILL_JIT_XOR, T0(8U), T0(8U), different);
	athrill_jit_alu(b, ATHRILL_JIT_XOR, T1(8U), T1(8U), IMM(high));
	athrill_jit_alu(b, ATHRILL_JIT_AND, T0(8U), T0(8U), T1(8U));
	athrill_jit_alu(b, ATHRILL_JIT_XOR, T0(8U), T0(8U), different);
	lane_mask(b, d, bits, high, invert);
}

A64JitResult a64_jit_simd_integer(A64JitEmitter *e, const a64_simd_integer_input_type *in)
{
	const A64JitRareCase *rare;
	uint32 bits = 8U << in->size;
	uint32 i;

	if (in->pairwise || in->by_element || ((in->sizes & (1U << in->size)) == 0U)
		|| A64IsReservedArrangement(in->scalar, in->Q, in->size)) {
		return A64_JIT_CALL;
	}
	switch (in->op) {
	case A64IntegerOp_ADD:
	case A64IntegerOp_SUB:
	case A64IntegerOp_CMEQ:
	case A64IntegerOp_CMTST:
	case A64IntegerOp_CMGE:
	case A64IntegerOp_CMGT:
		break;
	default:
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	for (i = 0U; i <= in->Q; i++) {
		AthrillJitOperand d = half(in->d, i);
		AthrillJitOperand n = half(in->n, i);
		AthrillJitOperand m = half(in->m, i);

		if ((in->op == A64IntegerOp_ADD) || (in->op == A64IntegerOp_SUB)) {
			arithmetic(e->b, d, n, m, bits, in->op == A64IntegerOp_SUB);
		}
		else if ((in->op == A64IntegerOp_CMEQ) || (in->op == A64IntegerOp_CMTST)) {
			test_bits(e->b, d, n, m, bits, in->op == A64IntegerOp_CMEQ);
		}
		else if (in->op == A64IntegerOp_CMGT) {
			compare(e->b, d, m, n, bits, in->is_unsigned, TRUE);
		}
		else {
			compare(e->b, d, n, m, bits, in->is_unsigned, FALSE);
		}
	}
	return finish(e, rare, in->d, in->Q);
}

A64JitResult a64_jit_simd_unary(A64JitEmitter *e, const a64_simd_unary_input_type *in)
{
	const A64JitRareCase *rare;
	uint32 bits = 8U << in->size;
	uint32 i;

	if ((in->op < A64UnaryOp_CMGT0) || (in->op > A64UnaryOp_CMLT0) || ((in->sizes & (1U << in->size)) == 0U)
		|| A64IsReservedArrangement(in->scalar, in->Q, in->size)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	for (i = 0U; i <= in->Q; i++) {
		AthrillJitOperand d = half(in->d, i);
		AthrillJitOperand n = half(in->n, i);

		if (in->op == A64UnaryOp_CMEQ0) {
			test_bits(e->b, d, n, IMM(0), bits, TRUE);
		}
		else if ((in->op == A64UnaryOp_CMGT0) || (in->op == A64UnaryOp_CMLE0)) {
			compare(e->b, d, IMM(0), n, bits, FALSE, in->op == A64UnaryOp_CMGT0);
		}
		else if (bits == 64U) {
			compare(e->b, d, n, IMM(0), bits, FALSE, in->op == A64UnaryOp_CMLT0);
		}
		else {
			/* For >= 0 and < 0 the sign bit suffices. */
			athrill_jit_mov(e->b, T0(8U), n);
			lane_mask(e->b, d, bits, repeat(1ULL << (bits - 1U), bits), in->op == A64UnaryOp_CMGE0);
		}
	}
	return finish(e, rare, in->d, in->Q);
}

/* The shifted operand in T0 has no lane high bits, so only the original
 * destination contributes high bits to the sum. */
static void accumulate(AthrillJitBuilder *b, AthrillJitOperand d, uint32 bits)
{
	uint64 high = repeat(1ULL << (bits - 1U), bits);

	if (bits == 64U) {
		athrill_jit_alu(b, ATHRILL_JIT_ADD, d, d, T0(8U));
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_AND, T1(8U), d, IMM(~high));
	athrill_jit_alu(b, ATHRILL_JIT_ADD, T0(8U), T0(8U), T1(8U));
	athrill_jit_alu(b, ATHRILL_JIT_AND, T1(8U), d, IMM(high));
	athrill_jit_alu(b, ATHRILL_JIT_XOR, d, T0(8U), T1(8U));
}

A64JitResult a64_jit_simd_shift(A64JitEmitter *e, const a64_simd_shift_input_type *in)
{
	uint32 size = A64ShiftSize(in->immh);
	uint32 bits = 8U << size;
	uint32 immediate = (in->immh << 3U) | in->immb;
	std_bool left = (in->op == A64ShiftOp_SHL) || (in->op == A64ShiftOp_SLI);
	std_bool insert = (in->op == A64ShiftOp_SLI) || (in->op == A64ShiftOp_SRI);
	uint32 amount = left ? immediate - bits : (2U * bits) - immediate;
	const A64JitRareCase *rare;
	uint64 mask;
	uint32 i;

	if ((!left && !insert && ((in->op != A64ShiftOp_SHR) || !in->is_unsigned || in->rounding))
		|| ((in->sizes & (1U << size)) == 0U) || A64IsReservedArrangement(in->scalar, in->Q, size)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	/* Keep only the bits that stayed in their lane. A full-width right
	 * shift contributes zero, including when the host would mask 64 to 0. */
	mask = repeat(A64Ones(bits - amount), bits);
	if (left) {
		mask <<= amount;
	}
	for (i = 0U; i <= in->Q; i++) {
		AthrillJitOperand d = half(in->d, i);
		AthrillJitOperand n = half(in->n, i);

		if (mask == 0U) {
			if (!insert && !in->accumulate) {
				athrill_jit_mov(e->b, d, IMM(0));
			}
			continue;
		}
		if (amount == 0U) {
			athrill_jit_mov(e->b, d, n);
			continue;
		}
		athrill_jit_alu(e->b, left ? ATHRILL_JIT_SHL : ATHRILL_JIT_SHR, T0(8U), n, IMM(amount));
		if (bits != 64U) {
			athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(8U), T0(8U), IMM(mask));
		}
		if (insert) {
			athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(8U), d, IMM(~mask));
			athrill_jit_alu(e->b, ATHRILL_JIT_OR, d, T0(8U), T1(8U));
		}
		else if (in->accumulate) {
			accumulate(e->b, d, bits);
		}
		else {
			athrill_jit_mov(e->b, d, T0(8U));
		}
	}
	return finish(e, rare, in->d, in->Q);
}

/* Extract a half at a byte offset in the concatenation of two halves. */
static void extract(AthrillJitBuilder *b, AthrillJitOperand d, AthrillJitOperand low, AthrillJitOperand high,
	uint32 shift)
{
	if (shift == 0U) {
		athrill_jit_mov(b, d, low);
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_SHR, T0(8U), low, IMM(shift));
	athrill_jit_alu(b, ATHRILL_JIT_SHL, T1(8U), high, IMM(64U - shift));
	athrill_jit_alu(b, ATHRILL_JIT_OR, d, T0(8U), T1(8U));
}

A64JitResult a64_jit_simd_ext(A64JitEmitter *e, const a64_simd_extract_input_type *in)
{
	const A64JitRareCase *rare;
	uint32 first = in->position / 8U;
	uint32 shift = (in->position % 8U) * 8U;
	AthrillJitOperand low = half(in->n, first);
	AthrillJitOperand middle = (in->Q && !first) ? half(in->n, 1U) : half(in->m, 0U);

	if (in->position >= (8U << in->Q)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	if (in->Q) {
		/* Save the low result until the upper one has read Vm[0]. */
		extract(e->b, S0(8U), low, middle, shift);
		extract(e->b, half(in->d, 1U), middle, half(in->m, first), shift);
		athrill_jit_mov(e->b, half(in->d, 0U), S0(8U));
	}
	else {
		extract(e->b, half(in->d, 0U), low, middle, shift);
	}
	return finish(e, rare, in->d, in->Q);
}

/* Take an element into T0, right justified. A general register supplies
 * its low bits, with register 31 read as zero. */
static void element(AthrillJitBuilder *b, uint32 n, std_bool general, uint32 index, uint32 bits)
{
	uint32 offset = general ? 0U : index * bits;
	AthrillJitOperand src = general ? a64_jit_xzr(n, 8U) : half(n, offset / 64U);

	if ((offset % 64U) != 0U) {
		athrill_jit_alu(b, ATHRILL_JIT_SHR, T0(8U), src, IMM(offset % 64U));
		src = T0(8U);
	}
	if (bits < 64U) {
		athrill_jit_alu(b, ATHRILL_JIT_AND, T0(8U), src, IMM(A64Ones(bits)));
	}
	else {
		athrill_jit_mov(b, T0(8U), src);
	}
}

A64JitResult a64_jit_simd_dup(A64JitEmitter *e, const a64_simd_dup_input_type *in)
{
	uint32 size = A64CopySize(in->imm5);
	uint32 bits = 8U << size;
	const A64JitRareCase *rare;

	if ((size > 3U) || A64IsReservedArrangement(in->scalar, in->Q, size)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	element(e->b, in->n, in->from_general, in->imm5 >> (size + 1U), bits);
	if (!in->scalar && (bits < 64U)) {
		athrill_jit_alu(e->b, ATHRILL_JIT_MUL, T0(8U), T0(8U), IMM(repeat(1U, bits)));
	}
	athrill_jit_mov(e->b, half(in->d, 0U), T0(8U));
	if (in->Q) {
		athrill_jit_mov(e->b, half(in->d, 1U), T0(8U));
	}
	return finish(e, rare, in->d, in->Q);
}

A64JitResult a64_jit_simd_ins(A64JitEmitter *e, const a64_simd_ins_input_type *in)
{
	uint32 size = A64CopySize(in->imm5);
	uint32 bits = 8U << size;
	uint32 offset = (in->imm5 >> (size + 1U)) * bits;
	uint32 shift = offset % 64U;
	AthrillJitOperand d = half(in->d, offset / 64U);
	const A64JitRareCase *rare;

	if (size > 3U) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	element(e->b, in->n, in->from_general, in->imm4 >> size, bits);
	if (bits == 64U) {
		athrill_jit_mov(e->b, d, T0(8U));
	}
	else {
		if (shift != 0U) {
			athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(8U), T0(8U), IMM(shift));
		}
		athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(8U), d, IMM(~(A64Ones(bits) << shift)));
		athrill_jit_alu(e->b, ATHRILL_JIT_OR, d, T0(8U), T1(8U));
	}
	return finish(e, rare, in->d, 1U);
}

A64JitResult a64_jit_simd_to_general(A64JitEmitter *e, const a64_simd_to_general_input_type *in)
{
	uint32 size = A64CopySize(in->imm5);
	uint32 bits = 8U << size;
	const A64JitRareCase *rare;

	if ((in->sizes & (1U << size)) == 0U) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	element(e->b, in->n, FALSE, in->imm5 >> (size + 1U), bits);
	if (in->is_signed) {
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(8U), T0(8U), IMM(64U - bits));
		athrill_jit_alu(e->b, ATHRILL_JIT_SAR, T0(8U), T0(8U), IMM(64U - bits));
	}
	a64_jit_write_xzr(e, in->d, T0(in->regsize / 8U));
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_fmov_to_general(A64JitEmitter *e, const a64_fp_transfer_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	AthrillJitOperand src = half(in->n, in->part);

	src.width = (uint8)(in->size / 8U);
	a64_jit_write_xzr(e, in->d, src);
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_fmov_from_general(A64JitEmitter *e, const a64_fp_transfer_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);

	athrill_jit_mov(e->b, half(in->d, in->part), a64_jit_xzr(in->n, in->size / 8U));
	return finish(e, rare, in->d, in->part);
}

A64JitResult a64_jit_fp_unary(A64JitEmitter *e, const a64_fp_unary_input_type *in)
{
	const A64JitRareCase *rare;
	AthrillJitOperand src = half(in->n, 0U);

	if ((in->op != A64FPUnaryOp_MOV) || ((in->fltsize != 32U) && (in->fltsize != 64U))) {
		return A64_JIT_CALL;
	}
	/* FMOV returns the bits unchanged and sets no FPSR exception bits. */
	rare = check_access(e);
	src.width = (uint8)(in->fltsize / 8U);
	athrill_jit_mov(e->b, half(in->d, 0U), src);
	return finish(e, rare, in->d, 0U);
}

A64JitResult a64_jit_fmov_imm(A64JitEmitter *e, const a64_fp_imm_input_type *in)
{
	const A64JitRareCase *rare;

	if ((in->fltsize != 32U) && (in->fltsize != 64U)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	athrill_jit_mov(e->b, half(in->d, 0U), IMM(A64VFPExpandImm(in->imm8, in->fltsize)));
	return finish(e, rare, in->d, 0U);
}

A64JitResult a64_jit_simd_imm(A64JitEmitter *e, const a64_simd_imm_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	uint64 value = A64ExpandImm(in->op, in->cmode, in->imm8);
	uint32 i;

	if ((in->operation == A64ImmediateOp_MVNI) || (in->operation == A64ImmediateOp_BIC)) {
		value = ~value;
	}
	for (i = 0U; i <= in->Q; i++) {
		AthrillJitOperand d = half(in->d, i);

		if ((in->operation == A64ImmediateOp_ORR) || (in->operation == A64ImmediateOp_BIC)) {
			athrill_jit_alu(e->b, in->operation == A64ImmediateOp_ORR ? ATHRILL_JIT_OR : ATHRILL_JIT_AND, d, d, IMM(value));
		}
		else {
			athrill_jit_mov(e->b, d, IMM(value));
		}
	}
	return finish(e, rare, in->d, in->Q);
}

/* SIMD loads and stores. A64MemRead/Write use little-endian data. Check
 * the whole span before changing anything, then use host accesses in
 * address order: with cores in threads one aligned access per executor
 * part, else LD1 and ST1 take 8 bytes at once, at any alignment. */
static void transfer_half(A64JitEmitter *e, std_bool load, AthrillJitOperand reg, uint32 bytes, uint32 size)
{
	uint32 offset;

	for (offset = 0U; offset < bytes; offset += size) {
		if (offset != 0U) {
			athrill_jit_alu(e->b, ATHRILL_JIT_ADD, T1(8U), T1(8U), IMM(size));
		}
		if (load) {
			AthrillJitOperand part = (offset == 0U) ? reg : S0(8U);

			athrill_jit_load_host(e->b, part, T0(8U), T1(8U), (uint8)size, FALSE);
			if (offset != 0U) {
				athrill_jit_alu(e->b, ATHRILL_JIT_SHL, part, part, IMM(8U * offset));
				athrill_jit_alu(e->b, ATHRILL_JIT_OR, reg, reg, part);
			}
		}
		else {
			AthrillJitOperand part = reg;

			if (offset != 0U) {
				part = S0(8U);
				athrill_jit_alu(e->b, ATHRILL_JIT_SHR, part, reg, IMM(8U * offset));
			}
			athrill_jit_store_host(e->b, part, T0(8U), T1(8U), (uint8)size);
		}
	}
}

/* T0 stays at the first address for write-back. T1 advances to the last
 * part of this register. A Q has two parts, LD1/ST1 one per element. */
static void transfer_vector(A64JitEmitter *e, std_bool load, uint32 t, uint32 bytes, uint32 size)
{
	transfer_half(e, load, half(t, 0U), bytes < 8U ? bytes : 8U, size);
	if (bytes == 16U) {
		athrill_jit_alu(e->b, ATHRILL_JIT_ADD, T1(8U), T1(8U), IMM(size));
		transfer_half(e, load, half(t, 1U), 8U, size);
	}
	else if (load) {
		athrill_jit_mov(e->b, half(t, 1U), IMM(0));
	}
}

static void transfer_single(A64JitEmitter *e, const A64JitRareCase *rare, std_bool load, uint32 t, uint32 bytes)
{
	uint32 size = bytes < 8U ? bytes : 8U;

	a64_jit_find_host_memory(e, size, bytes / size, A64AccessType_NORMAL, !load, rare);
	transfer_vector(e, load, t, bytes, size);
}

A64JitResult a64_jit_simd_ls_imm(A64JitEmitter *e, const a64_simd_ls_imm_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);

	a64_jit_base_address(e, in->n, (in->index == A64Index_POST) ? 0U : in->offset, rare);
	transfer_single(e, rare, in->load, in->t, in->datasize / 8U);
	a64_jit_write_back(e, in->n, IMM(in->offset), in->index);
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_simd_ls_reg(A64JitEmitter *e, const a64_simd_ls_reg_input_type *in)
{
	const A64JitRareCase *rare;

	if (a64_jit_index_is_undefined(in->extend_type)) {
		return A64_JIT_CALL;
	}
	rare = check_access(e);
	a64_jit_register_address(e, in->n, in->m, in->extend_type, in->shift, rare);
	transfer_single(e, rare, in->load, in->t, in->datasize / 8U);
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_simd_ldr_lit(A64JitEmitter *e, const a64_simd_ls_lit_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);

	athrill_jit_mov(e->b, T0(8U), IMM(e->pc + in->offset));
	transfer_single(e, rare, TRUE, in->t, in->datasize / 8U);
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_simd_ls_pair(A64JitEmitter *e, const a64_simd_ls_pair_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	uint32 bytes = in->datasize / 8U;
	uint32 size = bytes < 8U ? bytes : 8U;

	a64_jit_base_address(e, in->n, (in->index == A64Index_POST) ? 0U : in->offset, rare);
	a64_jit_find_host_memory(e, size, 2U * bytes / size, A64AccessType_NORMAL, !in->load, rare);
	transfer_vector(e, in->load, in->t, bytes, size);
	athrill_jit_alu(e->b, ATHRILL_JIT_ADD, T1(8U), T1(8U), IMM(size));
	transfer_vector(e, in->load, in->t2, bytes, size);
	a64_jit_write_back(e, in->n, IMM(in->offset), in->index);
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

static void structure_write_back(A64JitEmitter *e, uint32 n, uint32 m, uint32 transferred)
{
	AthrillJitOperand offset = (m == A64_REG_ZR) ? IMM(transferred) : a64_jit_xzr(m, 8U);

	a64_jit_write_back(e, n, offset, A64Index_POST);
}

A64JitResult a64_jit_simd_ls_multiple(A64JitEmitter *e, const a64_simd_ls_multiple_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	uint32 bytes = 8U << in->Q;
	uint32 size = 1U << in->size;
	uint32 total = bytes * in->repeat;
	/* Elements one by one only matter to cores in other threads. */
	uint32 part = a64_uses_parallel_executors() ? size : 8U;
	uint32 r;

	a64_jit_base_address(e, in->n, 0U, rare);
	a64_jit_find_host_memory(e, size, total / size, A64AccessType_NORMAL, !in->load, rare);
	for (r = 0U; r < in->repeat; r++) {
		if (r != 0U) {
			athrill_jit_alu(e->b, ATHRILL_JIT_ADD, T1(8U), T1(8U), IMM(part));
		}
		transfer_vector(e, in->load, (in->t + r) % 32U, bytes, part);
	}
	if (in->wback) {
		structure_write_back(e, in->n, in->m, total);
	}
	athrill_jit_label_place(e->b, rare->resume);
	return A64_JIT_DONE;
}

A64JitResult a64_jit_simd_ls_replicate(A64JitEmitter *e, const a64_simd_ls_replicate_input_type *in)
{
	const A64JitRareCase *rare = check_access(e);
	uint32 size = 1U << in->size;
	AthrillJitOperand low = half(in->t, 0U);

	a64_jit_base_address(e, in->n, 0U, rare);
	a64_jit_find_host_memory(e, size, 1U, A64AccessType_NORMAL, FALSE, rare);
	athrill_jit_load_host(e->b, low, T0(8U), T1(8U), (uint8)size, FALSE);
	if (size != 8U) {
		athrill_jit_alu(e->b, ATHRILL_JIT_MUL, low, low, IMM(repeat(1U, size * 8U)));
	}
	if (in->Q) {
		athrill_jit_mov(e->b, half(in->t, 1U), low);
	}
	if (in->wback) {
		structure_write_back(e, in->n, in->m, size);
	}
	return finish(e, rare, in->t, in->Q);
}
