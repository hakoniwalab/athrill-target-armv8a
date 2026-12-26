/*
 * The blocks: where they begin and end, how they are kept and how they run.
 *
 * A block is a run of instructions in one page, from an instruction some
 * jump or exit leads to. It ends at a branch that is always taken, before an
 * instruction that stops the processor (a64_jit_gen.c), after one that may
 * change its state, or at the page's end; a conditional branch leaves it when it is taken.
 *
 * Blocks belong to a page of the decode cache, so to physical memory, and
 * there to a mapping: the virtual address and the exception level they were
 * made for. core->jit_map says which mapping the TLB leads to for a page, and
 * forgets with the TLB. It keeps more than the TLB does: pages whose entry had
 * to go for another one, and the last address spaces.
 *
 * Blocks lead to each other without coming back here: an exit to a known
 * address is a link, a branch to a register looks into a table. Neither has to
 * be right: a block begins with a check that jit_map still has its own
 * mapping, and that all its instructions fit into the clocks that are left.
 *
 * Writes to a page with blocks take the slow way through armv8a_memory.c. One
 * that changes an instruction of a block ends the run after its instruction,
 * and the page's blocks are thrown away before the next one.
 *
 * An interrupt is taken when a line, a device or the processor's state changed,
 * and a run ends after each instruction that may change one of them. So it is
 * enough to ask between runs. And an exception, a device access or a stop ends a run after
 * its instruction, as it ends the interpreter's batch.
 */
#include "a64_jit.h"
#include "a64_jit_emit.h"
#include "a64_exec.h"
#include "arm_common/a64_pseudo_interrupt.h"
#include "armv8a_memory.h"
#include "athrill_idle_spin_halt.h"
#include "cpu.h"
#include "cpu_config_ops.h"
#include "cpuemu_ops.h"
#include "device_access.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How often the pc has to come to an instruction before it is translated */
#define DEFAULT_THRESHOLD 16U
#define THRESHOLD_MAX 60000U
#define REFUSED 0xFFFFU		/* no block can begin with the instruction in refused[] */
#define BLOCK_COMPARED 0x00FFFFFFC0000000ULL	/* VA[55:30] */
#define SPACES 32U		/* address spaces that are kept */
#define ASID_COMPARED 0xFFU	/* an ASID may have 8 bits only; more pages go than have to with 16 */
#define MAPPINGS_MAX 32U	/* of one page; more of them start again */

/* An instruction the block calls */
typedef struct {
	A64Executor execute;
	uint32 insn;
	uint32 number;		/* in the block, from 1 */
	uint64 pc;
} CalledInsn;

typedef struct {
	AthrillJitCode *code;
	uint32 count;		/* the instructions the clocks have to be enough for */
	CalledInsn *called;
} Block;

/* A page's blocks for one virtual address and exception level */
typedef struct Armv8aJitMappingTag {
	struct Armv8aJitMappingTag *next;
	Armv8aDecodePage *page;
	uint64 address;
	uint32 el;
	uint16 visits[ARMV8A_DECODE_PAGE_ENTRIES];
	uint32 refused[ARMV8A_DECODE_PAGE_ENTRIES];
	Block *blocks[ARMV8A_DECODE_PAGE_ENTRIES];
} Mapping;

struct Armv8aJitPageTag {
	Mapping *mappings;
	uint32 mapping_num;
	std_bool has_blocks;
	std_bool written;		/* the blocks have to go: core->jit->written has the page */
	Armv8aDecodePage *next_written;
	uint64 covered[ARMV8A_DECODE_PAGE_ENTRIES / 64U];	/* a bit for each instruction that is in a block */
};

/* What jit_map had for EL0 when the address space was left */
typedef struct {
	std_bool valid;
	uint64 ttbr[2];
	Mapping *map[ARMV8A_TLB_ENTRIES];
} AddressSpace;

/* What the report at the end of the run tells */
struct Armv8aJitCoreTag {
	Armv8aJitCounts counts;
	uint32 threshold;			/* Armv8aJitState's */
	uint64 ttbr[2];				/* the current space */
	uint32 next_space;
	AddressSpace spaces[SPACES];
	AthrillJitState *links[ARMV8A_LEVELS];	/* a block never leads to one of another level */
	Armv8aDecodePage *written;
	AthrillJitChainSlot *open_link;		/* the last run ended here */
	const Mapping *open_link_mapping;	/* of the block that ended, when the link leads into its own page */
	std_bool open_look_up;			/* or before a block the table did not have */
};

/* total: of the cores whose part is gone */
static void add_to_total(Armv8aJitCounts *total, const Armv8aJitCounts *counts)
{
	total->blocks_made += counts->blocks_made;
	total->blocks_failed += counts->blocks_failed;
	total->blocks_dropped += counts->blocks_dropped;
	total->runs += counts->runs;
	total->instructions += counts->instructions;
	total->code_bytes += counts->code_bytes;
}

void a64_jit_report(FILE *stream)
{
	CpuType *cpu = &virtual_cpu;
	Armv8aJitCounts total = cpu->target_state.jit.total;
	uint32 i;

	if (!cpu->target_state.jit.enabled) {
		return;
	}
	for (i = 0U; i < cpu->core_id_num; i++) {
		if (cpu->cores[i].core.jit != NULL) {
			add_to_total(&total, &cpu->cores[i].core.jit->counts);
		}
	}
	fprintf(stream, "INFO: JIT: %llu blocks (%llu bytes) made, %llu failed, %llu dropped; %llu runs with %llu instructions\n",
		(unsigned long long)total.blocks_made, (unsigned long long)total.code_bytes, (unsigned long long)total.blocks_failed,
		(unsigned long long)total.blocks_dropped, (unsigned long long)total.runs, (unsigned long long)total.instructions);
}

static void report_at_exit(void)
{
	a64_jit_report(stderr);
}

/* DEVICE_CONFIG_ARMV8A_JIT 1; DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD is for the tests */
static void read_configuration(Armv8aJitState *state)
{
	uint32 value = 0U;

	state->threshold = DEFAULT_THRESHOLD;
	if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_JIT", &value) != STD_E_OK) || (value != 1U)) {
		return;
	}
	state->enabled = TRUE;
	if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD", &value) == STD_E_OK) && (value <= THRESHOLD_MAX)) {
		state->threshold = value;
	}
	if (armv8a_is_process()) {
		(void)atexit(report_at_exit);
	}
}

std_bool a64_jit_enabled(void)
{
	Armv8aJitState *state = &virtual_cpu.target_state.jit;

	if (!state->known) {
		state->known = TRUE;
		read_configuration(state);
	}
	return state->enabled;
}

/* ------------------------------------------------------------------ */
/* Keeping blocks */

static void free_block(Block *block)
{
	athrill_jit_code_free(block->code);
	free(block->called);
	free(block);
}

static void free_mapping(TargetCoreType *core, Mapping *mapping)
{
	uint32 i;

	for (i = 0U; i < ARMV8A_DECODE_PAGE_ENTRIES; i++) {
		if (mapping->blocks[i] != NULL) {
			free_block(mapping->blocks[i]);
			core->jit->counts.blocks_dropped++;
		}
	}
	free(mapping);
}

/* ------------------------------------------------------------------ */
/* Addresses */

static uint32 asid_of(uint64 ttbr)
{
	return (uint32)(ttbr >> 48U) & ASID_COMPARED;
}

/* The spaces that are not the current one; an ASID may be the one of either register. */
static void forget_spaces(TargetCoreType *core, uint32 asid)
{
	AddressSpace *space;
	std_bool all = (asid == A64_JIT_ALL_ASIDS);
	uint32 i;

	asid &= ASID_COMPARED;
	for (i = 0U; (core->jit != NULL) && (i < SPACES); i++) {
		space = &core->jit->spaces[i];
		if (all || (asid == asid_of(space->ttbr[0])) || (asid == asid_of(space->ttbr[1]))) {
			space->valid = FALSE;
		}
	}
}

static void forget_not_global(TargetCoreType *core)
{
	uint32 i;

	memset(core->jit_map[0], 0, sizeof(core->jit_map[0]));
	for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
		if (!core->jit_map_global[1][i]) {
			core->jit_map[1][i] = NULL;
		}
	}
}

/* What jit_map is for from now on */
static void remember_space(TargetCoreType *core)
{
	core->jit->ttbr[0] = core->reg.system[A64_SYSREG_TTBR0_EL1];
	core->jit->ttbr[1] = core->reg.system[A64_SYSREG_TTBR1_EL1];
}

void a64_jit_forget_addresses(TargetCoreType *core)
{
	memset(core->jit_map, 0, sizeof(core->jit_map));
	forget_spaces(core, A64_JIT_ALL_ASIDS);
	if (core->jit != NULL) {
		remember_space(core);
	}
}

void a64_jit_forget_asid(TargetCoreType *core, uint32 asid)
{
	forget_not_global(core);
	forget_spaces(core, asid);
}

/* The page may have been a part of a block of up to 1 GiB. */
void a64_jit_forget_address(TargetCoreType *core, uint64 address, uint32 asid)
{
	uint32 el;
	uint32 i;

	for (el = 0U; el < ARMV8A_LEVELS; el++) {
		for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
			const Mapping *mapping = core->jit_map[el][i];

			if ((mapping != NULL) && (((mapping->address ^ address) & BLOCK_COMPARED) == 0U)) {
				core->jit_map[el][i] = NULL;
			}
		}
	}
	forget_spaces(core, asid);
}

static AddressSpace *find_space(struct Armv8aJitCoreTag *jit, const uint64 ttbr[2])
{
	uint32 i;

	for (i = 0U; i < SPACES; i++) {
		if (jit->spaces[i].valid && (jit->spaces[i].ttbr[0] == ttbr[0]) && (jit->spaces[i].ttbr[1] == ttbr[1])) {
			return &jit->spaces[i];
		}
	}
	return NULL;
}

/* EL0's part of the map goes with the address space; EL1's keeps what is global. */
void a64_jit_change_space(TargetCoreType *core)
{
	struct Armv8aJitCoreTag *jit = core->jit;
	AddressSpace *space;
	uint32 i;

	if (jit == NULL) {
		return;
	}
	space = find_space(jit, jit->ttbr);
	if (space == NULL) {
		space = &jit->spaces[jit->next_space];
		jit->next_space = (jit->next_space + 1U) % SPACES;
	}
	space->valid = TRUE;
	memcpy(space->ttbr, jit->ttbr, sizeof(space->ttbr));
	for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {	/* a TLBI for one ASID reaches a global page in all of them */
		space->map[i] = core->jit_map_global[0][i] ? NULL : core->jit_map[0][i];
	}
	forget_not_global(core);
	remember_space(core);
	space = find_space(jit, jit->ttbr);
	if (space != NULL) {
		memcpy(core->jit_map[0], space->map, sizeof(space->map));
		memset(core->jit_map_global[0], 0, sizeof(core->jit_map_global[0]));
	}
}

void a64_jit_forget_page(TargetCoreType *core, Armv8aDecodePage *page)
{
	struct Armv8aJitPageTag *jit = page->jit;
	Armv8aDecodePage **link;
	Mapping *next;

	if (jit == NULL) {
		return;
	}
	for (link = &core->jit->written; jit->written && (*link != NULL); link = &(*link)->jit->next_written) {
		if (*link == page) {
			*link = jit->next_written;
			break;
		}
	}
	while (jit->mappings != NULL) {
		next = jit->mappings->next;
		free_mapping(core, jit->mappings);
		jit->mappings = next;
	}
	free(jit);
	page->jit = NULL;
	core->jit->open_link = NULL;	/* it may have been one of these blocks' */
	a64_jit_forget_addresses(core);
}

void a64_jit_forget_core(TargetCoreType *core)
{
	uint32 el;

	if (core->jit != NULL) {
		for (el = 0U; el < ARMV8A_LEVELS; el++) {
			athrill_jit_state_destroy(core->jit->links[el]);
		}
		add_to_total(&virtual_cpu.target_state.jit.total, &core->jit->counts);
		free(core->jit);
		core->jit = NULL;
	}
}

/* The core's part of the JIT; NULL: no memory */
static struct Armv8aJitCoreTag *core_part(TargetCoreType *core)
{
	uint32 el;

	if (core->jit != NULL) {
		return core->jit;
	}
	core->jit = calloc(1U, sizeof(*core->jit));
	if (core->jit == NULL) {
		return NULL;
	}
	core->jit->threshold = virtual_cpu.target_state.jit.threshold;
	remember_space(core);
	for (el = 0U; el < ARMV8A_LEVELS; el++) {
		core->jit->links[el] = athrill_jit_state_create();
		if (core->jit->links[el] == NULL) {
			a64_jit_forget_core(core);
			return NULL;
		}
	}
	return core->jit;
}

static Mapping *existing_mapping(const Armv8aDecodePage *page, uint64 address, uint32 el)
{
	Mapping *mapping = (page->jit != NULL) ? page->jit->mappings : NULL;

	while ((mapping != NULL) && ((mapping->address != address) || (mapping->el != el))) {
		mapping = mapping->next;
	}
	return mapping;
}

/* The page's mapping for the virtual address and the level, made when it is not there; NULL: no memory */
static Mapping *find_mapping(TargetCoreType *core, Armv8aDecodePage *page, uint64 address, uint32 el)
{
	Mapping *mapping;

	if (armv8a_is_parallel(core)) {		/* only one that is there: see must_be_alone() */
		return existing_mapping(page, address, el);
	}
	if ((page->jit != NULL) && (page->jit->mapping_num >= MAPPINGS_MAX)) {
		for (mapping = page->jit->mappings; mapping != NULL; mapping = mapping->next) {
			if ((mapping->address == address) && (mapping->el == el)) {
				return mapping;
			}
		}
		a64_jit_forget_page(core, page);
	}
	if (page->jit == NULL) {
		page->jit = calloc(1U, sizeof(*page->jit));
		if (page->jit == NULL) {
			return NULL;
		}
	}
	for (mapping = page->jit->mappings; mapping != NULL; mapping = mapping->next) {
		if ((mapping->address == address) && (mapping->el == el)) {
			return mapping;
		}
	}
	mapping = calloc(1U, sizeof(*mapping));
	if (mapping != NULL) {
		mapping->page = page;
		mapping->address = address;
		mapping->el = el;
		mapping->next = page->jit->mappings;
		page->jit->mappings = mapping;
		page->jit->mapping_num++;
	}
	return mapping;
}

/* ------------------------------------------------------------------ */
/* Writes to code */

static Armv8aDecodePage *page_with_code(const TargetCoreType *core, uint64 physical)
{
	Armv8aDecodePage *page = core->decode_pages[(physical >> ARMV8A_PAGE_SHIFT) % ARMV8A_DECODE_DIRECTORY_SIZE];

	if ((page == NULL) || (page->base != (physical & ~(uint64)ARMV8A_PAGE_MASK))) {
		return NULL;
	}
	return ((page->jit != NULL) && page->jit->has_blocks) ? page : NULL;
}

std_bool a64_jit_has_code(uint64 physical)
{
	int i;

	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		if (page_with_code(&virtual_cpu.cores[i].core, physical) != NULL) {
			return TRUE;
		}
	}
	return FALSE;
}

/* A write within one page */
static void page_written(TargetCoreType *core, uint64 physical, uint32 size)
{
	Armv8aDecodePage *page = page_with_code(core, physical);
	uint32 first = (uint32)(physical & ARMV8A_PAGE_MASK) / 4U;
	uint32 last = ((uint32)(physical & ARMV8A_PAGE_MASK) + size - 1U) / 4U;
	uint32 i;

	if ((page == NULL) || page->jit->written) {
		return;
	}
	for (i = first; i <= last; i++) {
		if ((page->jit->covered[i / 64U] & (1ULL << (i % 64U))) != 0U) {
			page->jit->written = TRUE;
			page->jit->next_written = core->jit->written;
			core->jit->written = page;
			core->jit_code_written = TRUE;
			return;
		}
	}
}

void a64_jit_memory_written(uint64 physical, uint32 size)
{
	uint32 left;
	int i;

	while (size != 0U) {
		left = ARMV8A_PAGE_SIZE - (uint32)(physical & ARMV8A_PAGE_MASK);
		if (left > size) {
			left = size;
		}
		for (i = 0; i < cpu_config_get_core_id_num(); i++) {
			page_written(&virtual_cpu.cores[i].core, physical, left);
		}
		physical += left;
		size -= left;
	}
}

static void forget_written_pages(TargetCoreType *core)
{
	while (core->jit->written != NULL) {
		a64_jit_forget_page(core, core->jit->written);
	}
	core->jit_code_written = FALSE;
}

/* The core's writes to the physical page take the slow way from now on. */
static void watch_writes(TargetCoreType *core, uint64 physical)
{
	Armv8aTlbEntry *entry;
	uint32 el;
	uint32 i;

	for (el = 0U; el < ARMV8A_LEVELS; el++) {
		for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
			entry = &core->tlb[el][i];
			if (((entry->page & ARMV8A_TLB_VALID) != 0U) && (entry->physical == physical)) {
				entry->write_tag = armv8a_tlb_none(entry->page);
			}
		}
	}
}

/* The instructions are in a block now: from the page's first one on, every core's writes to it are watched. */
static void cover(Armv8aDecodePage *page, uint32 index, uint32 count)
{
	uint32 i;
	int id;

	for (i = index; i < (index + count); i++) {
		page->jit->covered[i / 64U] |= 1ULL << (i % 64U);
	}
	if (page->jit->has_blocks) {
		return;
	}
	page->jit->has_blocks = TRUE;
	for (id = 0; id < cpu_config_get_core_id_num(); id++) {
		watch_writes(&virtual_cpu.cores[id].core, page->base);
	}
}

/* ------------------------------------------------------------------ */
/* Translation */

/*
 * Runs one instruction of the block by its executor. The clock and the pc are
 * brought up to date before it: a device or an exception reads them. Not 0:
 * the run ends here.
 */
static int run_called(void *core_pointer, void *context, const void *argument)
{
	TargetCoreType *core = core_pointer;
	A64JitContext *ctx = context;
	const CalledInsn *called = argument;
	Std_ReturnType err;

	core->reg.pc = called->pc;
	core->next_pc = called->pc + 4U;
	*ctx->clock = ctx->start_clock + ctx->done + called->number;
	err = called->execute(core, called->insn);
	if (err != STD_E_OK) {
		ctx->err = armv8a_complete_instruction(core, called->insn, err);
		return 1;
	}
	core->reg.pc = core->next_pc;
	return (core->device_accessed || core->jit_code_written) ? 1 : 0;
}

/* Calls the executor of the emitter's instruction. */
static void emit_call(A64JitEmitter *e, Block *block)
{
	CalledInsn *called = &block->called[e->count - 1U];

	called->execute = a64_find_executor(e->insn);
	called->insn = e->insn;
	called->number = e->count;
	called->pc = e->pc;
	athrill_jit_mov(e->b, athrill_jit_ctx((uint32)offsetof(A64JitContext, done), 8U), athrill_jit_done());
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

static std_bool is_last_instruction(A64DecodeId id)
{
	switch (id) {
	case A64_B_only_branch_imm:
	case A64_BL_only_branch_imm:
	case A64_BR_64_branch_reg:
	case A64_BLR_64_branch_reg:
	case A64_RET_64R_branch_reg:
	case A64_ISB_BI_barriers:
		return TRUE;
	default:
		return a64_jit_translators[id] == a64_jit_call_last;
	}
}

/* The instructions from code on that make a block; a translator may stop before the last. */
static uint32 block_length(const uint8 *code, uint32 available, uint64 pc)
{
	uint64 idle_pc = athrill_idle_spin_halt_idle_pc();
	uint32 count = 0U;
	A64DecodeId id;
	uint32 insn;

	while ((count < available) && ((idle_pc == 0U) || ((pc + (4U * count)) != idle_pc))) {
		memcpy(&insn, &code[4U * count], 4U);
		id = a64_decode(insn);
		if (a64_jit_translators[id] == NULL) {
			break;
		}
		count++;
		if (is_last_instruction(id)) {
			break;
		}
	}
	return count;
}

/* The begin of a block: the way here may be out of date, or the clocks not enough. */
static AthrillJitLabel *emit_entry(A64JitEmitter *e, const Mapping *mapping, uint32 length)
{
	uint32 cell = (uint32)(offsetof(TargetCoreType, jit_map) + (sizeof(e->core->jit_map[0]) * mapping->el)
		+ (sizeof(Mapping *) * ((mapping->address >> ARMV8A_PAGE_SHIFT) % ARMV8A_TLB_ENTRIES)));
	AthrillJitOperand scratch = athrill_jit_temp(0U, 8U);
	AthrillJitLabel *elsewhere = athrill_jit_label_new(e->b);

	athrill_jit_mov(e->b, scratch, athrill_jit_core(cell, 8U));
	athrill_jit_jump_if(e->b, ATHRILL_JIT_NE, scratch, athrill_jit_imm((sint64)(uintptr_t)mapping), elsewhere);
	athrill_jit_near_entry(e->b);		/* a block of the same mapping has made sure of that */
	athrill_jit_alu(e->b, ATHRILL_JIT_ADD, scratch, athrill_jit_done(), athrill_jit_imm(length));
	athrill_jit_jump_if(e->b, ATHRILL_JIT_GTU, scratch, athrill_jit_ctx((uint32)offsetof(A64JitContext, budget), 8U), elsewhere);
	return elsewhere;
}

/* The run ends before this block. */
static void emit_elsewhere(A64JitEmitter *e, AthrillJitLabel *elsewhere, uint64 pc)
{
	athrill_jit_label_place(e->b, elsewhere);
	athrill_jit_mov(e->b, athrill_jit_core((uint32)offsetof(TargetCoreType, reg.pc), 8U), athrill_jit_imm((sint64)pc));
	athrill_jit_mov(e->b, athrill_jit_ctx((uint32)offsetof(A64JitContext, look_up), 8U), athrill_jit_imm(1));
	athrill_jit_exit(e->b);
}

/* Translates length instructions from code on; the result is how many it became, 0 for no block. */
static uint32 translate(TargetCoreType *core, Block *block, const Mapping *mapping, uint64 pc, const uint8 *code, uint32 length)
{
	AthrillJitLabel *elsewhere;
	A64JitEmitter e;
	A64JitResult result = A64_JIT_DONE;
	uint32 count;

	memset(&e, 0, sizeof(e));
	e.b = athrill_jit_builder_create_in(core->jit->links[mapping->el]);
	if (e.b == NULL) {
		return 0U;
	}
	e.core = core;
	e.el = mapping->el;
	e.page = mapping->address;
	e.pc = pc;
	elsewhere = emit_entry(&e, mapping, length);
	while ((result != A64_JIT_END) && (e.count < length)) {
		memcpy(&e.insn, &code[4U * e.count], 4U);
		e.count++;
		result = a64_jit_translators[a64_decode(e.insn)](&e, e.insn);
		if (result == A64_JIT_STOP) {
			e.count--;
			break;
		}
		if ((result == A64_JIT_CALL) || (result == A64_JIT_CALL_LAST)) {
			emit_call(&e, block);
		}
		if (result == A64_JIT_CALL_LAST) {
			athrill_jit_count(e.b, e.count);
			athrill_jit_exit(e.b);
			result = A64_JIT_END;
		}
		e.pc += 4U;
	}
	count = e.count;
	if (count == 0U) {
		athrill_jit_builder_abort(e.b);
		return 0U;
	}
	if (result != A64_JIT_END) {
		a64_jit_exit_to(&e, e.pc);
	}
	emit_rare_cases(&e, block);
	emit_exits(&e);
	emit_elsewhere(&e, elsewhere, pc);
	block->code = athrill_jit_builder_finish(e.b);
	if (block->code == NULL) {
		fprintf(stderr, "WARNING: JIT: no code for pc=0x%llx: %s\n", (unsigned long long)pc,
			athrill_jit_state_error(core->jit->links[mapping->el]));
		core->jit->counts.blocks_failed++;
		return 0U;
	}
	return count;
}

static Block *make_block(TargetCoreType *core, const Mapping *mapping, uint64 pc, uint32 index)
{
	const uint8 *code = &mapping->page->code[4U * index];
	uint32 available = ARMV8A_DECODE_PAGE_ENTRIES - index;
	Block *block = calloc(1U, sizeof(*block));
	uint32 count = 0U;

	if (block == NULL) {
		return NULL;
	}
	if (available > A64_JIT_BLOCK_MAX) {
		available = A64_JIT_BLOCK_MAX;
	}
	block->called = calloc(available, sizeof(*block->called));
	block->count = block_length(code, available, pc);
	if (block->called != NULL) {
		count = translate(core, block, mapping, pc, code, block->count);
	}
	if (count == 0U) {
		free(block->called);
		free(block);
		return NULL;
	}
	cover(mapping->page, index, count);
	core->jit->counts.blocks_made++;
	core->jit->counts.code_bytes += athrill_jit_code_size(block->code);
	return block;
}

/* ------------------------------------------------------------------ */
/* Running */

/* No block here yet: count the visit, and translate when there were enough. */
static Block *visit(TargetCoreType *core, Mapping *mapping, uint64 pc, uint32 index, std_bool *start)
{
	uint32 insn;

	memcpy(&insn, &mapping->page->code[4U * index], 4U);
	if (mapping->visits[index] == REFUSED) {
		if (mapping->refused[index] == insn) {
			*start = TRUE;		/* the interpreter runs this one; a block may follow it */
			return NULL;
		}
		mapping->visits[index] = 0U;	/* other code by now */
	}
	mapping->visits[index]++;
	if (mapping->visits[index] <= core->jit->threshold) {
		return NULL;
	}
	mapping->blocks[index] = make_block(core, mapping, pc, index);
	if (mapping->blocks[index] == NULL) {
		mapping->visits[index] = REFUSED;
		mapping->refused[index] = insn;
		*start = TRUE;
	}
	return mapping->blocks[index];
}

/* When the entry has gone for another page, nobody knows: kept with the space is wrong for EL0, kept without for EL1. */
static std_bool is_global(const Armv8aTlbEntry *entry, uint64 address, uint32 el)
{
	if (entry->execute_tag != address) {
		return el == 0U;
	}
	return (entry->page & ARMV8A_TLB_NOT_GLOBAL) == 0U;
}

/*
 * The mapping of the pc's page, when the TLB has the page: the interpreter
 * sees to the others, with their exceptions.
 */
static Mapping *mapping_of_pc(TargetCoreType *core, uint64 pc)
{
	uint32 el = core->reg.pstate.el;
	uint64 address = pc & ~(uint64)ARMV8A_PAGE_MASK;
	const Armv8aTlbEntry *entry;
	Mapping **cell = &core->jit_map[el][(pc >> ARMV8A_PAGE_SHIFT) % ARMV8A_TLB_ENTRIES];

	if ((*cell != NULL) && ((*cell)->address == address)) {
		return *cell;
	}
	if (core->code_address != address) {
		if ((armv8a_tlb_entry(core, el, pc)->execute_tag != address) || (armv8a_fetch_page(core) != STD_E_OK)) {
			return NULL;
		}
	}
	if (core->code_page == NULL) {
		return NULL;
	}
	entry = armv8a_tlb_entry(core, el, pc);
	core->jit_map_global[el][(pc >> ARMV8A_PAGE_SHIFT) % ARMV8A_TLB_ENTRIES] = is_global(entry, address, el);
	*cell = find_mapping(core, core->code_page, address, el);
	return *cell;
}

/* Whether the interpreter would take an interrupt before the next instruction */
static std_bool interrupt_taken(const TargetCoreType *core)
{
	uint32 virtual_interrupts = a64_virtual_interrupts(core) & ~(uint32)core->reg.pstate.daif;

	return (a64_physical_interrupts_taken(core) | virtual_interrupts) != 0U;
}

static uint64 target_of(const AthrillJitChainSlot *link)
{
	return athrill_jit_chain_tag(link) & ~(uint64)A64_JIT_SAME_PAGE;
}

/* The way that led here has the block at its end from now on. */
static void link_to(struct Armv8aJitCoreTag *jit, uint64 pc, const Mapping *mapping, const Block *block)
{
	if ((jit->open_link != NULL) && (target_of(jit->open_link) == pc)) {
		if (jit->open_link_mapping == mapping) {
			athrill_jit_chain_link_near(jit->open_link, block->code);
		}
		else {
			athrill_jit_chain_link(jit->open_link, block->code);
		}
	}
	if (jit->open_look_up) {
		athrill_jit_chain_indirect_set(a64_jit_look_up_key(pc), block->code);
	}
}

static uint64 run_block(TargetCoreType *core, const Block *block, uint64 max_clocks, uint64 *clock, Std_ReturnType *err)
{
	A64JitContext ctx;
	uint64 count;

	ctx.clock = clock;
	ctx.start_clock = *clock;
	ctx.budget = max_clocks;
	ctx.done = 0U;
	ctx.chain_slot = 0U;
	ctx.look_up = 0U;
	ctx.err = STD_E_OK;
	count = athrill_jit_code_run(block->code, core, &ctx);
	*clock = ctx.start_clock + count;
	*err = ctx.err;
	core->jit->open_link = (AthrillJitChainSlot *)(uintptr_t)ctx.chain_slot;
	core->jit->open_look_up = (ctx.look_up != 0U);
	if (core->jit->open_link != NULL) {
		core->reg.pc = target_of(core->jit->open_link);
		core->jit->open_link_mapping = NULL;
		if ((athrill_jit_chain_tag(core->jit->open_link) & A64_JIT_SAME_PAGE) != 0U) {
			core->jit->open_link_mapping = core->jit_map[core->reg.pstate.el][(core->reg.pc >> ARMV8A_PAGE_SHIFT) % ARMV8A_TLB_ENTRIES];
		}
	}
	core->jit->counts.runs++;
	core->jit->counts.instructions += count;
	return count;
}

/*
 * Other cores look into a page's JIT part when they write to memory, and a new
 * block changes their TLBs: while they run in other threads, no part, mapping or
 * block is made, and none goes. The core stops before the instruction then.
 */
static uint64 must_be_alone(uint64 *clock, Std_ReturnType *err)
{
	(*clock)++;
	*err = ARMV8A_E_ORDER;
	return 1U;
}

static std_bool will_translate(const Mapping *mapping, uint32 index, uint32 threshold)
{
	uint32 insn;

	if (mapping->visits[index] == REFUSED) {
		memcpy(&insn, &mapping->page->code[4U * index], 4U);
		return (mapping->refused[index] != insn) && (threshold == 0U);
	}
	return mapping->visits[index] >= threshold;
}

uint64 a64_jit_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, std_bool *start, Std_ReturnType *err)
{
	struct Armv8aJitCoreTag *jit = core_part(core);
	uint64 pc = core->reg.pc;
	uint32 index = (uint32)(pc & ARMV8A_PAGE_MASK) / 4U;
	std_bool may_start = *start;
	Mapping *mapping;
	Block *block;

	*start = FALSE;
	if (jit == NULL) {
		return 0U;
	}
	if (core->jit_code_written) {
		if (armv8a_is_parallel(core)) {
			return must_be_alone(clock, err);
		}
		forget_written_pages(core);
	}
	if ((core->interrupts && interrupt_taken(core)) || (core->reg.pstate.il != 0U) || ((pc & 3U) != 0U)) {
		return 0U;
	}
	mapping = mapping_of_pc(core, pc);
	if (mapping == NULL) {
		if (armv8a_is_parallel(core) && (core->code_page != NULL) && (core->code_address == (pc & ~(uint64)ARMV8A_PAGE_MASK))) {
			return must_be_alone(clock, err);
		}
		return 0U;
	}
	block = mapping->blocks[index];
	if ((block == NULL) && may_start) {
		if (armv8a_is_parallel(core) && will_translate(mapping, index, jit->threshold)) {
			return must_be_alone(clock, err);
		}
		block = visit(core, mapping, pc, index, start);
	}
	if (block == NULL) {
		return 0U;
	}
	link_to(jit, pc, mapping, block);
	jit->open_link = NULL;
	jit->open_look_up = FALSE;
	if (block->count > max_clocks) {
		return 0U;
	}
	*start = TRUE;
	return run_block(core, block, max_clocks, clock, err);
}
