/*
 * The blocks: where they begin and end, how they are kept and how they run.
 *
 * A block is a run of instructions in one page, from an instruction some
 * jump or exit leads to. It ends at a branch that is always taken, before an
 * instruction that may change the processor's state (a64_jit_gen.c), or at
 * the page's end; a conditional branch leaves it when it is taken. Blocks belong
 * to the pages of the decode cache, so they are found by the physical
 * address; an address the code makes from its pc is the one of the virtual
 * address the block was translated for.
 *
 * The interpreter takes an interrupt only when a line or a device changed, and
 * nothing in a block changes one without ending it. So the loop asks between
 * blocks, and an exception, a device access or a stop ends the block after
 * its instruction, as it ends the interpreter's batch.
 */
#include "a64_jit.h"
#include "a64_jit_emit.h"
#include "a64_exec.h"
#include "athrill_idle_spin_halt.h"
#include "cpuemu_ops.h"
#include "device_access.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How often the pc has to come to an instruction before it is translated */
#define DEFAULT_THRESHOLD 16U
#define THRESHOLD_MAX 60000U
#define REFUSED 0xFFFFU		/* no block can begin with the instruction in refused[] */

/* An instruction the block calls */
typedef struct {
	A64Executor execute;
	uint32 insn;
	uint32 number;		/* in the block, from 1 */
	uint64 pc;
} CalledInsn;

typedef struct {
	AthrillJitCode *code;
	uint64 pc;		/* the virtual address it was translated for */
	uint32 el;		/* and the exception level: its loads and stores use that TLB */
	uint32 count;
	uint32 words[A64_JIT_BLOCK_MAX];	/* the instructions it was translated from */
	CalledInsn *called;
} Block;

struct Armv8aJitPageTag {
	uint16 visits[ARMV8A_DECODE_PAGE_ENTRIES];
	uint32 refused[ARMV8A_DECODE_PAGE_ENTRIES];
	Block *blocks[ARMV8A_DECODE_PAGE_ENTRIES];
};

static uint32 threshold;
static std_bool enabled;
static uint64 blocks_made;
static uint64 blocks_failed;
static uint64 blocks_dropped;
static uint64 blocks_run;
static uint64 instructions_run;
static uint64 code_bytes;

static void report(void)
{
	fprintf(stderr, "INFO: JIT: %llu blocks (%llu bytes) made, %llu failed, %llu dropped; %llu runs, %llu instructions\n",
		(unsigned long long)blocks_made, (unsigned long long)code_bytes, (unsigned long long)blocks_failed,
		(unsigned long long)blocks_dropped, (unsigned long long)blocks_run, (unsigned long long)instructions_run);
}

/* DEVICE_CONFIG_ARMV8A_JIT 1; DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD is for the tests */
static void read_configuration(void)
{
	uint32 value = 0U;

	threshold = DEFAULT_THRESHOLD;
	if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_JIT", &value) != STD_E_OK) || (value != 1U)) {
		return;
	}
	enabled = TRUE;
	if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD", &value) == STD_E_OK) && (value <= THRESHOLD_MAX)) {
		threshold = value;
	}
	(void)atexit(report);
}

std_bool a64_jit_enabled(void)
{
	static std_bool known = FALSE;

	if (!known) {
		known = TRUE;
		read_configuration();
	}
	return enabled;
}

/* ------------------------------------------------------------------ */
/* Keeping blocks */

static void free_block(Block *block)
{
	athrill_jit_code_free(block->code);
	free(block->called);
	free(block);
}

void a64_jit_forget_page(Armv8aDecodePage *page)
{
	uint32 i;

	if (page->jit == NULL) {
		return;
	}
	for (i = 0U; i < ARMV8A_DECODE_PAGE_ENTRIES; i++) {
		if (page->jit->blocks[i] != NULL) {
			free_block(page->jit->blocks[i]);
			blocks_dropped++;
		}
	}
	free(page->jit);
	page->jit = NULL;
}

/* ------------------------------------------------------------------ */
/* Translation */

/*
 * Runs one instruction of the block by its executor. The clock and the pc are
 * brought up to date before it: a device or an exception reads them. Not 0:
 * the block ends here.
 */
static int run_called(void *core_pointer, void *context, const void *argument)
{
	TargetCoreType *core = core_pointer;
	A64JitContext *ctx = context;
	const CalledInsn *called = argument;
	Std_ReturnType err;

	core->reg.pc = called->pc;
	core->next_pc = called->pc + 4U;
	*ctx->clock = ctx->start_clock + called->number;
	err = called->execute(core, called->insn);
	if (err != STD_E_OK) {
		ctx->err = armv8a_complete_instruction(core, called->insn, err);
		return 1;
	}
	core->reg.pc = core->next_pc;
	return armv8a_device_accessed ? 1 : 0;
}

/* Calls the executor of the emitter's instruction. */
static void emit_call(A64JitEmitter *e, Block *block)
{
	CalledInsn *called = &block->called[e->count - 1U];

	called->execute = a64_find_executor(e->insn);
	called->insn = e->insn;
	called->number = e->count;
	called->pc = e->pc;
	athrill_jit_call(e->b, run_called, called);
	athrill_jit_jump_if(e->b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0), a64_jit_new_exit(e, FALSE, 0U));
}

static void emit_rare_cases(A64JitEmitter *e, Block *block)
{
	uint32 i;

	for (i = 0U; i < e->rare_case_num; i++) {
		const A64JitRareCase *rare = &e->rare_cases[i];

		athrill_jit_label_place(e->b, rare->label);
		e->insn = rare->insn;
		e->count = rare->count;
		e->pc = rare->pc;
		emit_call(e, block);
		athrill_jit_jump(e->b, rare->resume);
	}
}

/* The code of the exits in the block's middle */
static void emit_exits(A64JitEmitter *e)
{
	uint32 i;

	for (i = 0U; i < e->exit_num; i++) {
		athrill_jit_label_place(e->b, e->exits[i].label);
		e->count = e->exits[i].count;
		if (e->exits[i].to_target) {
			a64_jit_exit_to(e, e->exits[i].target);
		}
		else {
			athrill_jit_count(e->b, e->count);
			athrill_jit_exit(e->b);
		}
	}
}

/* Translates from the block's pc on; the result is whether there is a block. */
static std_bool translate(TargetCoreType *core, Block *block, const uint8 *code, uint32 available)
{
	A64JitEmitter e;
	A64JitResult result = A64_JIT_DONE;
	uint64 idle_pc = athrill_idle_spin_halt_idle_pc();

	memset(&e, 0, sizeof(e));
	e.b = athrill_jit_builder_create();
	if (e.b == NULL) {
		return FALSE;
	}
	e.core = core;
	e.el = block->el;
	e.pc = block->pc;
	while ((result != A64_JIT_END) && (e.count < available) && ((idle_pc == 0U) || (e.pc != idle_pc))) {
		A64JitTranslator translator;

		memcpy(&e.insn, &code[4U * e.count], 4U);
		translator = a64_jit_translators[a64_decode(e.insn)];
		if (translator == NULL) {
			break;
		}
		block->words[e.count] = e.insn;
		e.count++;
		result = translator(&e, e.insn);
		if (result == A64_JIT_STOP) {
			e.count--;
			break;
		}
		if (result == A64_JIT_CALL) {
			emit_call(&e, block);
		}
		e.pc += 4U;
	}
	if (e.count == 0U) {
		athrill_jit_builder_abort(e.b);
		return FALSE;
	}
	block->count = e.count;
	if (result != A64_JIT_END) {
		a64_jit_exit_to(&e, e.pc);
	}
	emit_rare_cases(&e, block);
	emit_exits(&e);
	block->code = athrill_jit_builder_finish(e.b);
	if (block->code == NULL) {
		fprintf(stderr, "WARNING: JIT: no code for pc=0x%llx: %s\n", (unsigned long long)block->pc, athrill_jit_last_error());
		blocks_failed++;
		return FALSE;
	}
	return TRUE;
}

static Block *make_block(TargetCoreType *core, const Armv8aDecodePage *page, uint64 pc, uint32 index)
{
	uint32 available = ARMV8A_DECODE_PAGE_ENTRIES - index;
	Block *block = calloc(1U, sizeof(*block));

	if (block == NULL) {
		return NULL;
	}
	if (available > A64_JIT_BLOCK_MAX) {
		available = A64_JIT_BLOCK_MAX;
	}
	block->called = calloc(available, sizeof(*block->called));
	block->pc = pc;
	block->el = core->reg.pstate.el;
	if ((block->called == NULL) || !translate(core, block, &page->code[4U * index], available)) {
		free(block->called);
		free(block);
		return NULL;
	}
	blocks_made++;
	code_bytes += athrill_jit_code_size(block->code);
	return block;
}

/* ------------------------------------------------------------------ */
/* Running */

/* No block here yet: count the visit, and translate when there were enough. */
static Block *visit(TargetCoreType *core, Armv8aDecodePage *page, uint64 pc, uint32 index, std_bool *start)
{
	struct Armv8aJitPageTag *jit = page->jit;
	uint32 insn;

	memcpy(&insn, &page->code[4U * index], 4U);
	if (jit->visits[index] == REFUSED) {
		if (jit->refused[index] == insn) {
			*start = TRUE;		/* the interpreter runs this one; a block may follow it */
			return NULL;
		}
		jit->visits[index] = 0U;	/* other code by now */
	}
	jit->visits[index]++;
	if (jit->visits[index] <= threshold) {
		return NULL;
	}
	jit->blocks[index] = make_block(core, page, pc, index);
	if (jit->blocks[index] == NULL) {
		jit->visits[index] = REFUSED;
		jit->refused[index] = insn;
		*start = TRUE;
	}
	return jit->blocks[index];
}

/* The block of the pc, when it is there or can be made and still has the instructions in memory */
static Block *find_block(TargetCoreType *core, Armv8aDecodePage *page, uint64 pc, std_bool *start)
{
	uint32 index = (uint32)(pc & ARMV8A_PAGE_MASK) / 4U;
	std_bool may_start = *start;
	Block *block;

	*start = FALSE;
	if (page->jit == NULL) {
		page->jit = calloc(1U, sizeof(*page->jit));
		if (page->jit == NULL) {
			return NULL;
		}
	}
	block = page->jit->blocks[index];
	if (block == NULL) {
		return may_start ? visit(core, page, pc, index, start) : NULL;
	}
	if ((block->pc != pc) || (block->el != core->reg.pstate.el) || (memcmp(block->words, &page->code[4U * index], 4U * block->count) != 0)) {
		page->jit->blocks[index] = NULL;
		page->jit->visits[index] = 0U;
		free_block(block);
		blocks_dropped++;
		return NULL;
	}
	return block;
}

uint64 a64_jit_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, std_bool *start, Std_ReturnType *err)
{
	uint64 pc = core->reg.pc;
	A64JitContext ctx;
	const Block *block;
	uint64 count;

	if (core->interrupts || (core->reg.pstate.il != 0U)) {
		return 0U;
	}
	if (((pc & (~(uint64)ARMV8A_PAGE_MASK | 3U)) != core->code_address) || (core->code_page == NULL)) {
		return 0U;
	}
	block = find_block(core, core->code_page, pc, start);
	if ((block == NULL) || (block->count > max_clocks)) {
		return 0U;
	}
	ctx.clock = clock;
	ctx.start_clock = *clock;
	ctx.err = STD_E_OK;
	count = athrill_jit_code_run(block->code, core, &ctx);
	*clock = ctx.start_clock + count;
	*err = ctx.err;
	*start = TRUE;
	blocks_run++;
	instructions_run += count;
	return count;
}
