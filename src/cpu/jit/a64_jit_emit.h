/*
 * The translation of single instructions. Each instruction the JIT makes host
 * code of has a function here, named after its pseudo-code in
 * athrill-arm-common and with the same inputs; a64_jit_gen.c (generated) fills
 * them in from the instruction's fields.
 */
#ifndef ATHRILL_ARMV8A_A64_JIT_EMIT_H
#define ATHRILL_ARMV8A_A64_JIT_EMIT_H

#include "target_cpu.h"
#include "arm_common/a64_pseudo_system.h"
#include "a64_decode.h"
#include "athrill_jit.h"
#include "arm_common/a64_pseudo_dp.h"
#include "arm_common/a64_pseudo_branch.h"
#include "arm_common/a64_pseudo_ls.h"
#include "arm_common/a64_pseudo_simd.h"
#include "arm_common/a64_pseudo_simd_ls.h"
#include <string.h>

#define A64_JIT_BLOCK_MAX 64U		/* instructions */

typedef enum {
	A64_JIT_DONE = 0,	/* host code; the block goes on */
	A64_JIT_END,		/* host code, and the block ends here: the pc is set */
	A64_JIT_CALL,		/* the block calls the instruction's executor */
	A64_JIT_CALL_LAST,	/* the same, and the run ends after it */
	A64_JIT_STOP,		/* not in a block: the interpreter runs it */
} A64JitResult;

/* What a running block needs besides the core */
typedef struct {
	uint64 *clock;
	uint64 start_clock;	/* when the first block began */
	uint64 budget;		/* instructions that may run */
	uint64 done;		/* the ones of the blocks before, for a called executor */
	uint64 chain_slot;	/* the run ended at this link to a block that was not there yet */
	uint64 look_up;		/* 1: it ended before a block that has to be looked up by the pc */
	Std_ReturnType err;	/* of a called executor: the core stops */
	uint64 scratch;
	uint64 scratch2;
} A64JitContext;

/* An exit in the middle of the block; its code is behind the block's end. */
typedef struct {
	AthrillJitLabel *label;
	uint32 count;		/* the instructions up to it */
	std_bool to_target;	/* a taken branch; FALSE: the pc is set already, and the run ends */
	uint64 target;
} A64JitExit;

/*
 * An instruction whose host code leaves the rare cases to its executor. The
 * call is behind the block's end too, and goes back to resume.
 */
typedef struct {
	AthrillJitLabel *label;
	AthrillJitLabel *resume;
	uint32 insn;
	uint32 count;
	uint64 pc;
	uint32 size;
	uint32 it;
} A64JitRareCase;

/* The block that is being translated */
typedef struct {
	AthrillJitBuilder *b;
	TargetCoreType *core;
	uint32 el;		/* the exception level it is for */
	uint32 state;		/* and the state: 0 for AArch64, see a64_jit_state() */
	uint64 page;		/* the virtual address of its page */
	uint32 insn;
	uint64 pc;		/* the instruction's virtual address */
	uint32 size;		/* its bytes */
	uint32 it;		/* PSTATE.IT before it, known here: the core has it only for an executor */
	uint32 next_it;		/* and after it */
	uint32 count;		/* the block's instructions, this one included */
	A64JitExit exits[A64_JIT_BLOCK_MAX];
	uint32 exit_num;
	A64JitRareCase rare_cases[A64_JIT_BLOCK_MAX];
	uint32 rare_case_num;
	std_bool sp_aligned;	/* SP is a multiple of 16 here, or that does not matter */
} A64JitEmitter;

typedef A64JitResult (*A64JitTranslator)(A64JitEmitter *e, uint32 insn);

/* a64_jit_gen.c; NULL: not in a block */
extern const A64JitTranslator a64_jit_translators[A64_ID_NUM];

/*
 * What decides about a block besides the exception level and the address: the
 * bytes il, mode, thumb and it of PSTATE as a word. A block runs with il and it
 * 0; the whole word is 0 for AArch64.
 */
#define A64_JIT_STATE_MODE(mode) ((uint32)(mode) << 8U)
#define A64_JIT_STATE_THUMB 0x10000U
#define A64_JIT_STATE_IT(it) ((uint32)(it) << 24U)

static inline uint32 a64_jit_state(const TargetCoreType *core)
{
	uint32 state;

	memcpy(&state, &core->reg.pstate.il, sizeof(state));
	return state;
}

/* The address and the state of a link's target. Bits 63 to 55 of an A64 address are all the same: is_plain_target(). */
static inline uint64 a64_jit_key(uint32 state, uint64 pc)
{
	return (state == 0U) ? pc : ((1ULL << 63U) | ((uint64)(state >> 8U) << 32U) | (uint32)pc);
}

/* The number by which a branch to a register looks up its target: half of an address that is a multiple of 4 */
static inline uint64 a64_jit_look_up_key(uint64 pc)
{
	return pc >> 1U;
}

/* In the tag of a link, whose rest is a64_jit_key() of the target: the target is in the page of the block that leaves. */
#define A64_JIT_SAME_PAGE 1U

/* Leaves the block for a known address: the next block there follows at once when the two are linked. */
void a64_jit_exit_to(A64JitEmitter *e, uint32 state, uint64 target);

/* Leaves the block in its middle: the label to jump to for it. */
AthrillJitLabel *a64_jit_new_exit(A64JitEmitter *e, std_bool to_target, uint64 target);

/* Any instruction whose executor changes only registers and memory */
A64JitResult a64_jit_call(A64JitEmitter *e, uint32 insn);

/* The same, and the run ends after it: the pc is the executor's. */
A64JitResult a64_jit_call_last(A64JitEmitter *e, uint32 insn);

/* The hints and prefetches of exec_no_operation() */
A64JitResult a64_jit_no_operation(A64JitEmitter *e, uint32 insn);

/* DMB, DSB */
A64JitResult a64_jit_memory_barrier(A64JitEmitter *e, uint32 insn);

/* ISB: what follows is fetched again, so the block ends */
A64JitResult a64_jit_synchronize(A64JitEmitter *e, uint32 insn);

A64JitResult a64_jit_mrs(A64JitEmitter *e, const a64_system_input_type *in);
A64JitResult a64_jit_addsub_imm(A64JitEmitter *e, const a64_addsub_imm_input_type *in);
A64JitResult a64_jit_addsub_shift(A64JitEmitter *e, const a64_addsub_shift_input_type *in);
A64JitResult a64_jit_addsub_ext(A64JitEmitter *e, const a64_addsub_ext_input_type *in);
A64JitResult a64_jit_logical_imm(A64JitEmitter *e, const a64_logical_imm_input_type *in);
A64JitResult a64_jit_logical_shift(A64JitEmitter *e, const a64_logical_shift_input_type *in);
A64JitResult a64_jit_movn(A64JitEmitter *e, const a64_movewide_input_type *in);
A64JitResult a64_jit_movz(A64JitEmitter *e, const a64_movewide_input_type *in);
A64JitResult a64_jit_movk(A64JitEmitter *e, const a64_movewide_input_type *in);
A64JitResult a64_jit_sbfm(A64JitEmitter *e, const a64_bitfield_input_type *in);
A64JitResult a64_jit_bfm(A64JitEmitter *e, const a64_bitfield_input_type *in);
A64JitResult a64_jit_ubfm(A64JitEmitter *e, const a64_bitfield_input_type *in);
A64JitResult a64_jit_extr(A64JitEmitter *e, const a64_extract_input_type *in);
A64JitResult a64_jit_adr(A64JitEmitter *e, const a64_adr_input_type *in);
A64JitResult a64_jit_adrp(A64JitEmitter *e, const a64_adr_input_type *in);
A64JitResult a64_jit_lslv(A64JitEmitter *e, const a64_binary_input_type *in);
A64JitResult a64_jit_lsrv(A64JitEmitter *e, const a64_binary_input_type *in);
A64JitResult a64_jit_asrv(A64JitEmitter *e, const a64_binary_input_type *in);
A64JitResult a64_jit_udiv(A64JitEmitter *e, const a64_binary_input_type *in);
A64JitResult a64_jit_madd(A64JitEmitter *e, const a64_madd_input_type *in);
A64JitResult a64_jit_maddl(A64JitEmitter *e, const a64_maddl_input_type *in);
A64JitResult a64_jit_condsel(A64JitEmitter *e, const a64_condsel_input_type *in);
A64JitResult a64_jit_b(A64JitEmitter *e, const a64_b_input_type *in);
A64JitResult a64_jit_bl(A64JitEmitter *e, const a64_b_input_type *in);
A64JitResult a64_jit_bcond(A64JitEmitter *e, const a64_bcond_input_type *in);
A64JitResult a64_jit_cb(A64JitEmitter *e, const a64_cb_input_type *in);
A64JitResult a64_jit_tb(A64JitEmitter *e, const a64_tb_input_type *in);
A64JitResult a64_jit_br(A64JitEmitter *e, const a64_br_input_type *in);
A64JitResult a64_jit_blr(A64JitEmitter *e, const a64_br_input_type *in);
A64JitResult a64_jit_ldr_imm(A64JitEmitter *e, const a64_ls_imm_input_type *in);
A64JitResult a64_jit_str_imm(A64JitEmitter *e, const a64_ls_imm_input_type *in);
A64JitResult a64_jit_ldr_reg(A64JitEmitter *e, const a64_ls_reg_input_type *in);
A64JitResult a64_jit_str_reg(A64JitEmitter *e, const a64_ls_reg_input_type *in);
A64JitResult a64_jit_ldr_lit(A64JitEmitter *e, const a64_ls_lit_input_type *in);
A64JitResult a64_jit_ldp(A64JitEmitter *e, const a64_ls_pair_input_type *in);
A64JitResult a64_jit_stp(A64JitEmitter *e, const a64_ls_pair_input_type *in);
A64JitResult a64_jit_simd_ls_imm(A64JitEmitter *e, const a64_simd_ls_imm_input_type *in);
A64JitResult a64_jit_simd_ls_reg(A64JitEmitter *e, const a64_simd_ls_reg_input_type *in);
A64JitResult a64_jit_simd_ldr_lit(A64JitEmitter *e, const a64_simd_ls_lit_input_type *in);
A64JitResult a64_jit_simd_ls_pair(A64JitEmitter *e, const a64_simd_ls_pair_input_type *in);
A64JitResult a64_jit_simd_ls_multiple(A64JitEmitter *e, const a64_simd_ls_multiple_input_type *in);
A64JitResult a64_jit_simd_ls_replicate(A64JitEmitter *e, const a64_simd_ls_replicate_input_type *in);
A64JitResult a64_jit_simd_logical(A64JitEmitter *e, const a64_simd_logical_input_type *in);
A64JitResult a64_jit_simd_integer(A64JitEmitter *e, const a64_simd_integer_input_type *in);
A64JitResult a64_jit_simd_shift(A64JitEmitter *e, const a64_simd_shift_input_type *in);
A64JitResult a64_jit_simd_unary(A64JitEmitter *e, const a64_simd_unary_input_type *in);
A64JitResult a64_jit_simd_ext(A64JitEmitter *e, const a64_simd_extract_input_type *in);
A64JitResult a64_jit_simd_dup(A64JitEmitter *e, const a64_simd_dup_input_type *in);
A64JitResult a64_jit_simd_ins(A64JitEmitter *e, const a64_simd_ins_input_type *in);
A64JitResult a64_jit_simd_to_general(A64JitEmitter *e, const a64_simd_to_general_input_type *in);
A64JitResult a64_jit_fmov_to_general(A64JitEmitter *e, const a64_fp_transfer_input_type *in);
A64JitResult a64_jit_fmov_from_general(A64JitEmitter *e, const a64_fp_transfer_input_type *in);
A64JitResult a64_jit_fp_unary(A64JitEmitter *e, const a64_fp_unary_input_type *in);
A64JitResult a64_jit_fmov_imm(A64JitEmitter *e, const a64_fp_imm_input_type *in);
A64JitResult a64_jit_simd_imm(A64JitEmitter *e, const a64_simd_imm_input_type *in);

#endif
