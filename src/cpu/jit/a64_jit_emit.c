/*
 * The translation of single instructions. The comments of the pseudo-code are
 * in athrill-arm-common (a64_pseudo_dp.h, a64_pseudo_branch.h).
 *
 * The registers stay in the core's structure. T0 and T1 are host registers,
 * S0 and S1 fields of the context; none of them keeps a value from one
 * instruction to the next. Combinations that are undefined, or that make no
 * sense in a program, are left to the executor (A64_JIT_CALL).
 */
#include "a64_jit_emit.h"
#include <stddef.h>

#define T0(size) athrill_jit_temp(0U, (uint8)(size))
#define T1(size) athrill_jit_temp(1U, (uint8)(size))
#define S0(size) athrill_jit_ctx((uint32)offsetof(A64JitContext, scratch), (uint8)(size))
#define S1(size) athrill_jit_ctx((uint32)offsetof(A64JitContext, scratch2), (uint8)(size))
#define IMM(value) athrill_jit_imm((sint64)(value))
#define PC athrill_jit_core((uint32)offsetof(TargetCoreType, reg.pc), 8U)

/* PSTATE.<N,Z,C,V> as one word: a byte for each flag */
#define FLAGS athrill_jit_core((uint32)offsetof(TargetCoreType, reg.flags), 4U)
#define FLAG_N 0x00000001U
#define FLAG_Z 0x00000100U
#define FLAG_C 0x00010000U
#define FLAG_V 0x01000000U
#define SHIFT_Z 8U
#define SHIFT_C 16U
#define SHIFT_V 24U

typedef char a64_flags_are_a_word[(sizeof(A64FlagsType) == 4U) ? 1 : -1];

/* ------------------------------------------------------------------ */
/* Operands */

/* X[n, size * 8]: register 31 is zero */
static AthrillJitOperand source(uint32 n, uint32 size)
{
	if (n == A64_REG_ZR) {
		return IMM(0);
	}
	return athrill_jit_core((uint32)(offsetof(TargetCoreType, reg.x) + (8U * n)), (uint8)size);
}

static AthrillJitOperand stack_pointer(uint32 size)
{
	return athrill_jit_core((uint32)offsetof(TargetCoreType, reg.sp), (uint8)size);
}

/* Register 31 is SP. */
static AthrillJitOperand source_or_sp(uint32 n, uint32 size)
{
	if (n == A64_REG_ZR) {
		return stack_pointer(size);
	}
	return source(n, size);
}

static std_bool is_immediate(AthrillJitOperand operand)
{
	return operand.kind == ATHRILL_JIT_OPERAND_IMM;
}

/* X[d, size * 8] = value: the upper half of the register becomes zero for 4 bytes. */
static void write_register(A64JitEmitter *e, uint32 d, AthrillJitOperand value)
{
	if (d != A64_REG_ZR) {
		athrill_jit_mov(e->b, source(d, 8U), value);
	}
}

static void write_register_or_sp(A64JitEmitter *e, uint32 d, AthrillJitOperand value)
{
	if (d == A64_REG_ZR) {
		athrill_jit_mov(e->b, stack_pointer(8U), value);
	}
	else {
		write_register(e, d, value);
	}
}

/* ShiftReg(): the operand itself without a shift, else T1 */
static AthrillJitOperand shifted_register(A64JitEmitter *e, uint32 m, uint32 size, A64ShiftType type, uint32 amount)
{
	AthrillJitOperand value = source(m, size);

	if ((amount == 0U) || is_immediate(value)) {
		return value;
	}
	switch (type) {
	case A64ShiftType_LSL:
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T1(size), value, IMM(amount));
		break;
	case A64ShiftType_LSR:
		athrill_jit_alu(e->b, ATHRILL_JIT_SHR, T1(size), value, IMM(amount));
		break;
	case A64ShiftType_ASR:
		athrill_jit_alu(e->b, ATHRILL_JIT_SAR, T1(size), value, IMM(amount));
		break;
	default:
		athrill_jit_alu(e->b, ATHRILL_JIT_SHR, T1(size), value, IMM(amount));
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(size), value, IMM((size * 8U) - amount));
		athrill_jit_alu(e->b, ATHRILL_JIT_OR, T1(size), T1(size), T0(size));
		break;
	}
	return T1(size);
}

/* ExtendReg(): T1 */
static AthrillJitOperand extended_register(A64JitEmitter *e, uint32 m, uint32 size, A64ExtendType type, uint32 shift)
{
	uint32 bits = size * 8U;
	uint32 length = 8U << ((uint32)type & 3U);
	std_bool is_signed = (((uint32)type & 4U) != 0U);

	if (m == A64_REG_ZR) {
		return IMM(0);
	}
	if (length >= bits) {
		athrill_jit_mov(e->b, T1(size), source(m, size));
	}
	else if (is_signed) {
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T1(size), source(m, size), IMM(bits - length));
		athrill_jit_alu(e->b, ATHRILL_JIT_SAR, T1(size), T1(size), IMM(bits - length));
	}
	else {
		athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(size), source(m, size), IMM(A64Ones(length)));
	}
	if (shift != 0U) {
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T1(size), T1(size), IMM(shift));
	}
	return T1(size);
}

/* ------------------------------------------------------------------ */
/* Flags */

/* FLAGS |= S0<0> << shift */
static void add_flag(A64JitEmitter *e, uint32 shift)
{
	athrill_jit_alu(e->b, ATHRILL_JIT_SHL, S0(4U), S0(4U), IMM(shift));
	athrill_jit_alu(e->b, ATHRILL_JIT_OR, FLAGS, FLAGS, S0(4U));
}

/* N and Z of the result in T0; C and V are 0 */
static void write_logical_flags(A64JitEmitter *e, uint32 size)
{
	athrill_jit_alu(e->b, ATHRILL_JIT_SHR, S0(size), T0(size), IMM((size * 8U) - 1U));
	athrill_jit_mov(e->b, FLAGS, S0(4U));
	athrill_jit_set_if(e->b, ATHRILL_JIT_EQ, S0(4U), T0(size), IMM(0));
	add_flag(e, SHIFT_Z);
}

/*
 * The flags of T0 = operand1 + operand2 or operand1 - operand2:
 *     C: the sum is below an operand; the difference does not borrow
 *     V: the operands' signs would not give this result's sign
 */
static void write_sum_flags(A64JitEmitter *e, uint32 size, std_bool sub_op, AthrillJitOperand operand1, AthrillJitOperand operand2)
{
	write_logical_flags(e, size);
	if (sub_op) {
		athrill_jit_set_if(e->b, ATHRILL_JIT_GEU, S0(4U), operand1, operand2);
	}
	else {
		athrill_jit_set_if(e->b, ATHRILL_JIT_LTU, S0(4U), T0(size), operand1);
	}
	add_flag(e, SHIFT_C);
	athrill_jit_alu(e->b, ATHRILL_JIT_XOR, S0(size), T0(size), operand1);
	if (sub_op) {
		athrill_jit_alu(e->b, ATHRILL_JIT_XOR, S1(size), operand1, operand2);
	}
	else {
		athrill_jit_alu(e->b, ATHRILL_JIT_XOR, S1(size), T0(size), operand2);
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, S0(size), S0(size), S1(size));
	athrill_jit_alu(e->b, ATHRILL_JIT_SHR, S0(size), S0(size), IMM((size * 8U) - 1U));
	add_flag(e, SHIFT_V);
}

/*
 * if ConditionHolds(cond) then goto label. The conditions come in pairs, the
 * second the opposite of the first (not so AL and NV, which both hold).
 */
static void jump_if_holds(A64JitEmitter *e, uint32 cond, AthrillJitLabel *label)
{
	std_bool opposite = ((cond & 1U) != 0U);
	uint32 mask = 0U;
	uint32 when_holds = 0U;

	switch (cond >> 1U) {
	case 0U:	/* EQ: Z */
		mask = FLAG_Z;
		when_holds = FLAG_Z;
		break;
	case 1U:	/* CS: C */
		mask = FLAG_C;
		when_holds = FLAG_C;
		break;
	case 2U:	/* MI: N */
		mask = FLAG_N;
		when_holds = FLAG_N;
		break;
	case 3U:	/* VS: V */
		mask = FLAG_V;
		when_holds = FLAG_V;
		break;
	case 4U:	/* HI: C && !Z */
		mask = FLAG_C | FLAG_Z;
		when_holds = FLAG_C;
		break;
	case 5U:	/* GE: N == V */
		mask = FLAG_N;
		break;
	case 6U:	/* GT: N == V && !Z */
		mask = FLAG_N | FLAG_Z;
		break;
	default:	/* AL */
		athrill_jit_jump(e->b, label);
		return;
	}
	if (((cond >> 1U) == 5U) || ((cond >> 1U) == 6U)) {	/* bit 0: N != V */
		athrill_jit_alu(e->b, ATHRILL_JIT_SHR, T1(4U), FLAGS, IMM(SHIFT_V));
		athrill_jit_alu(e->b, ATHRILL_JIT_XOR, T1(4U), T1(4U), FLAGS);
		athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(4U), T1(4U), IMM(mask));
	}
	else {
		athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(4U), FLAGS, IMM(mask));
	}
	athrill_jit_jump_if(e->b, opposite ? ATHRILL_JIT_NE : ATHRILL_JIT_EQ, T1(4U), IMM(when_holds), label);
}

/* ------------------------------------------------------------------ */
/* Additions and subtractions */

static A64JitResult add_or_subtract(A64JitEmitter *e, uint32 d, uint32 size, AthrillJitOperand operand1,
	AthrillJitOperand operand2, std_bool sub_op, std_bool setflags, std_bool d_is_sp)
{
	AthrillJitAluOp op = sub_op ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD;

	if (is_immediate(operand1) && is_immediate(operand2)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, op, T0(size), operand1, operand2);
	if (setflags) {
		write_sum_flags(e, size, sub_op, operand1, operand2);
	}
	if (d_is_sp) {
		write_register_or_sp(e, d, T0(size));
	}
	else {
		write_register(e, d, T0(size));
	}
	return A64_JIT_DONE;
}

A64JitResult a64_jit_addsub_imm(A64JitEmitter *e, const a64_addsub_imm_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitOperand operand2 = IMM((uint64)in->imm12 << (12U * in->sh));

	return add_or_subtract(e, in->d, size, source_or_sp(in->n, size), operand2, in->sub_op, in->setflags, !in->setflags);
}

A64JitResult a64_jit_addsub_shift(A64JitEmitter *e, const a64_addsub_shift_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitOperand operand2;

	if ((in->shift_type == A64ShiftType_ROR) || (in->shift_amount >= in->datasize)) {
		return A64_JIT_CALL;
	}
	operand2 = shifted_register(e, in->m, size, in->shift_type, in->shift_amount);
	return add_or_subtract(e, in->d, size, source(in->n, size), operand2, in->sub_op, in->setflags, FALSE);
}

A64JitResult a64_jit_addsub_ext(A64JitEmitter *e, const a64_addsub_ext_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitOperand operand2;

	if (in->shift > 4U) {
		return A64_JIT_CALL;
	}
	operand2 = extended_register(e, in->m, size, in->extend_type, in->shift);
	return add_or_subtract(e, in->d, size, source_or_sp(in->n, size), operand2, in->sub_op, in->setflags, !in->setflags);
}

/* ------------------------------------------------------------------ */
/* Logical operations */

static AthrillJitAluOp logical_operation(A64LogicalOp op)
{
	if (op == A64LogicalOp_AND) {
		return ATHRILL_JIT_AND;
	}
	if (op == A64LogicalOp_ORR) {
		return ATHRILL_JIT_OR;
	}
	return ATHRILL_JIT_XOR;
}

A64JitResult a64_jit_logical_imm(A64JitEmitter *e, const a64_logical_imm_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitOperand operand1 = source(in->n, size);
	uint64 imm;
	uint64 tmask;

	if (!A64DecodeBitMasks(in->immN, in->imms, in->immr, TRUE, &imm, &tmask) || is_immediate(operand1)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, logical_operation(in->op), T0(size), operand1, IMM(imm & A64Ones(in->datasize)));
	if (in->setflags) {
		write_logical_flags(e, size);
		write_register(e, in->d, T0(size));
	}
	else {
		write_register_or_sp(e, in->d, T0(size));
	}
	return A64_JIT_DONE;
}

A64JitResult a64_jit_logical_shift(A64JitEmitter *e, const a64_logical_shift_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitOperand operand1 = source(in->n, size);
	AthrillJitOperand operand2;

	if (in->shift_amount >= in->datasize) {
		return A64_JIT_CALL;
	}
	operand2 = shifted_register(e, in->m, size, in->shift_type, in->shift_amount);
	if (is_immediate(operand1) && (in->op == A64LogicalOp_ORR) && !in->invert && !in->setflags) {	/* MOV */
		write_register(e, in->d, operand2);
		return A64_JIT_DONE;
	}
	if (is_immediate(operand2)) {
		return A64_JIT_CALL;
	}
	if (in->invert) {
		athrill_jit_alu(e->b, ATHRILL_JIT_XOR, T1(size), operand2, IMM(-1));
		operand2 = T1(size);
	}
	athrill_jit_alu(e->b, logical_operation(in->op), T0(size), operand1, operand2);
	if (in->setflags) {
		write_logical_flags(e, size);
	}
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

/* ------------------------------------------------------------------ */
/* Moves of immediates, addresses */

A64JitResult a64_jit_movn(A64JitEmitter *e, const a64_movewide_input_type *in)
{
	if (in->pos >= in->datasize) {
		return A64_JIT_CALL;
	}
	write_register(e, in->d, IMM(~((uint64)in->imm16 << in->pos) & A64Ones(in->datasize)));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_movz(A64JitEmitter *e, const a64_movewide_input_type *in)
{
	if (in->pos >= in->datasize) {
		return A64_JIT_CALL;
	}
	write_register(e, in->d, IMM((uint64)in->imm16 << in->pos));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_movk(A64JitEmitter *e, const a64_movewide_input_type *in)
{
	uint32 size = in->datasize / 8U;

	if ((in->pos >= in->datasize) || (in->d == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(size), source(in->d, size), IMM(~(0xFFFFULL << in->pos) & A64Ones(in->datasize)));
	athrill_jit_alu(e->b, ATHRILL_JIT_OR, T0(size), T0(size), IMM((uint64)in->imm16 << in->pos));
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_adr(A64JitEmitter *e, const a64_adr_input_type *in)
{
	write_register(e, in->d, IMM(e->pc + in->imm));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_adrp(A64JitEmitter *e, const a64_adr_input_type *in)
{
	write_register(e, in->d, IMM((e->pc & ~0xFFFULL) + in->imm));
	return A64_JIT_DONE;
}

/* ------------------------------------------------------------------ */
/* Bitfields and shifts */

static std_bool bitfield_is_called(const a64_bitfield_input_type *in)
{
	return (in->immr >= in->datasize) || (in->imms >= in->datasize) || (in->n == A64_REG_ZR);
}

/*
 * SBFM and UBFM: src<s:0> goes to the top of the register, and down again with
 * the sign or with zeros. With s >= r its bits below r fall out; else the
 * field ends up at bit datasize - r.
 */
static A64JitResult bitfield_move(A64JitEmitter *e, const a64_bitfield_input_type *in, AthrillJitAluOp shift_right)
{
	uint32 size = in->datasize / 8U;
	uint32 up = in->datasize - 1U - in->imms;

	if (bitfield_is_called(in)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(size), source(in->n, size), IMM(up));
	if (in->imms >= in->immr) {
		athrill_jit_alu(e->b, shift_right, T0(size), T0(size), IMM(up + in->immr));
	}
	else {
		athrill_jit_alu(e->b, shift_right, T0(size), T0(size), IMM(up));
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(size), T0(size), IMM(in->datasize - in->immr));
	}
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_sbfm(A64JitEmitter *e, const a64_bitfield_input_type *in)
{
	return bitfield_move(e, in, ATHRILL_JIT_SAR);
}

A64JitResult a64_jit_ubfm(A64JitEmitter *e, const a64_bitfield_input_type *in)
{
	return bitfield_move(e, in, ATHRILL_JIT_SHR);
}

/* BFM: the field of UBFM, between the other bits of the destination */
A64JitResult a64_jit_bfm(A64JitEmitter *e, const a64_bitfield_input_type *in)
{
	uint32 size = in->datasize / 8U;
	uint64 field;

	if (bitfield_is_called(in) || (in->d == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	if (in->imms >= in->immr) {
		field = A64Ones(in->imms - in->immr + 1U);
		athrill_jit_alu(e->b, ATHRILL_JIT_SHR, T0(size), source(in->n, size), IMM(in->immr));
	}
	else {
		field = A64Ones(in->imms + 1U) << (in->datasize - in->immr);
		athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T0(size), source(in->n, size), IMM(in->datasize - in->immr));
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(size), T0(size), IMM(field));
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, T1(size), source(in->d, size), IMM(~field & A64Ones(in->datasize)));
	athrill_jit_alu(e->b, ATHRILL_JIT_OR, T0(size), T0(size), T1(size));
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_extr(A64JitEmitter *e, const a64_extract_input_type *in)
{
	uint32 size = in->datasize / 8U;

	if ((in->lsb >= in->datasize) || (in->n == A64_REG_ZR) || (in->m == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	if (in->lsb == 0U) {
		write_register(e, in->d, source(in->m, size));
		return A64_JIT_DONE;
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_SHR, T0(size), source(in->m, size), IMM(in->lsb));
	athrill_jit_alu(e->b, ATHRILL_JIT_SHL, T1(size), source(in->n, size), IMM(in->datasize - in->lsb));
	athrill_jit_alu(e->b, ATHRILL_JIT_OR, T0(size), T0(size), T1(size));
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

/* The builder takes the shift modulo the width, as the instructions do. */
static A64JitResult shift_by_register(A64JitEmitter *e, const a64_binary_input_type *in, AthrillJitAluOp op)
{
	uint32 size = in->datasize / 8U;

	if ((in->n == A64_REG_ZR) || (in->m == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, op, T0(size), source(in->n, size), source(in->m, size));
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_lslv(A64JitEmitter *e, const a64_binary_input_type *in)
{
	return shift_by_register(e, in, ATHRILL_JIT_SHL);
}

A64JitResult a64_jit_lsrv(A64JitEmitter *e, const a64_binary_input_type *in)
{
	return shift_by_register(e, in, ATHRILL_JIT_SHR);
}

A64JitResult a64_jit_asrv(A64JitEmitter *e, const a64_binary_input_type *in)
{
	return shift_by_register(e, in, ATHRILL_JIT_SAR);
}

/* ------------------------------------------------------------------ */
/* Multiplications and divisions */

/* The result is 0 for a divisor of 0. */
A64JitResult a64_jit_udiv(A64JitEmitter *e, const a64_binary_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitLabel *end;

	if ((in->n == A64_REG_ZR) || (in->m == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	end = athrill_jit_label_new(e->b);
	athrill_jit_mov(e->b, T0(size), IMM(0));
	athrill_jit_jump_if(e->b, ATHRILL_JIT_EQ, source(in->m, size), IMM(0), end);
	athrill_jit_alu(e->b, ATHRILL_JIT_DIVU, T0(size), source(in->n, size), source(in->m, size));
	athrill_jit_label_place(e->b, end);
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_madd(A64JitEmitter *e, const a64_madd_input_type *in)
{
	uint32 size = in->datasize / 8U;

	if ((in->n == A64_REG_ZR) || (in->m == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_MUL, T0(size), source(in->n, size), source(in->m, size));
	athrill_jit_alu(e->b, in->sub_op ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, T0(size), source(in->a, size), T0(size));
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_maddl(A64JitEmitter *e, const a64_maddl_input_type *in)
{
	if ((in->n == A64_REG_ZR) || (in->m == A64_REG_ZR)) {
		return A64_JIT_CALL;
	}
	if (in->is_unsigned) {
		athrill_jit_mov(e->b, T0(8U), source(in->n, 4U));
		athrill_jit_mov(e->b, T1(8U), source(in->m, 4U));
	}
	else {
		athrill_jit_movs(e->b, T0(8U), source(in->n, 4U));
		athrill_jit_movs(e->b, T1(8U), source(in->m, 4U));
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_MUL, T0(8U), T0(8U), T1(8U));
	athrill_jit_alu(e->b, in->sub_op ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, T0(8U), source(in->a, 8U), T0(8U));
	write_register(e, in->d, T0(8U));
	return A64_JIT_DONE;
}

/* ------------------------------------------------------------------ */
/* Conditional select */

A64JitResult a64_jit_condsel(A64JitEmitter *e, const a64_condsel_input_type *in)
{
	uint32 size = in->datasize / 8U;
	AthrillJitLabel *holds = athrill_jit_label_new(e->b);
	AthrillJitLabel *end = athrill_jit_label_new(e->b);

	jump_if_holds(e, in->cond, holds);
	athrill_jit_mov(e->b, T0(size), source(in->m, size));
	if (in->else_inv) {
		athrill_jit_alu(e->b, ATHRILL_JIT_XOR, T0(size), T0(size), IMM(-1));
	}
	if (in->else_inc) {
		athrill_jit_alu(e->b, ATHRILL_JIT_ADD, T0(size), T0(size), IMM(1));
	}
	athrill_jit_jump(e->b, end);
	athrill_jit_label_place(e->b, holds);
	athrill_jit_mov(e->b, T0(size), source(in->n, size));
	athrill_jit_label_place(e->b, end);
	write_register(e, in->d, T0(size));
	return A64_JIT_DONE;
}

/* ------------------------------------------------------------------ */
/* Branches */

/* The pc is set: count the block's instructions and leave. */
static void leave(A64JitEmitter *e)
{
	athrill_jit_count(e->b, e->count);
	athrill_jit_exit(e->b);
}

void a64_jit_exit_to(A64JitEmitter *e, uint64 target)
{
	athrill_jit_mov(e->b, PC, IMM(target));
	leave(e);
}

AthrillJitLabel *a64_jit_new_exit(A64JitEmitter *e, std_bool to_target, uint64 target)
{
	A64JitExit *exit = &e->exits[e->exit_num];

	e->exit_num++;
	exit->label = athrill_jit_label_new(e->b);
	exit->count = e->count;
	exit->to_target = to_target;
	exit->target = target;
	return exit->label;
}

/* A branch to itself may halt the core: the interpreter's loop sees to that. */
A64JitResult a64_jit_b(A64JitEmitter *e, const a64_b_input_type *in)
{
	if (in->offset == 0U) {
		return A64_JIT_STOP;
	}
	a64_jit_exit_to(e, e->pc + in->offset);
	return A64_JIT_END;
}

A64JitResult a64_jit_bl(A64JitEmitter *e, const a64_b_input_type *in)
{
	write_register(e, A64_REG_LR, IMM(e->pc + 4U));
	a64_jit_exit_to(e, e->pc + in->offset);
	return A64_JIT_END;
}

A64JitResult a64_jit_bcond(A64JitEmitter *e, const a64_bcond_input_type *in)
{
	jump_if_holds(e, in->cond, a64_jit_new_exit(e, TRUE, e->pc + in->offset));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_cb(A64JitEmitter *e, const a64_cb_input_type *in)
{
	AthrillJitCond cond = in->iszero ? ATHRILL_JIT_EQ : ATHRILL_JIT_NE;

	if (in->t == A64_REG_ZR) {
		return A64_JIT_STOP;
	}
	athrill_jit_jump_if(e->b, cond, source(in->t, in->datasize / 8U), IMM(0), a64_jit_new_exit(e, TRUE, e->pc + in->offset));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_tb(A64JitEmitter *e, const a64_tb_input_type *in)
{
	AthrillJitCond cond = (in->bit_val == 0U) ? ATHRILL_JIT_EQ : ATHRILL_JIT_NE;

	if (in->t == A64_REG_ZR) {
		return A64_JIT_STOP;
	}
	athrill_jit_alu(e->b, ATHRILL_JIT_AND, T0(8U), source(in->t, 8U), IMM(1ULL << in->bit_pos));
	athrill_jit_jump_if(e->b, cond, T0(8U), IMM(0), a64_jit_new_exit(e, TRUE, e->pc + in->offset));
	return A64_JIT_DONE;
}

A64JitResult a64_jit_br(A64JitEmitter *e, const a64_br_input_type *in)
{
	athrill_jit_mov(e->b, PC, source(in->n, 8U));
	leave(e);
	return A64_JIT_END;
}

/* The target is read first: it may be in the link register. */
A64JitResult a64_jit_blr(A64JitEmitter *e, const a64_br_input_type *in)
{
	athrill_jit_mov(e->b, PC, source(in->n, 8U));
	write_register(e, A64_REG_LR, IMM(e->pc + 4U));
	leave(e);
	return A64_JIT_END;
}

A64JitResult a64_jit_no_operation(A64JitEmitter *e, uint32 insn)
{
	(void)e;
	(void)insn;
	return A64_JIT_DONE;
}

A64JitResult a64_jit_synchronize(A64JitEmitter *e, uint32 insn)
{
	(void)insn;
	a64_jit_exit_to(e, e->pc + 4U);
	return A64_JIT_END;
}

A64JitResult a64_jit_call(A64JitEmitter *e, uint32 insn)
{
	(void)e;
	(void)insn;
	return A64_JIT_CALL;
}
