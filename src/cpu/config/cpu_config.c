/*
 * The Armv8-A core behind Athrill's CPU interface: reset, fetch, the decode
 * cache and the execution loop.
 */
#include "cpu.h"
#include "bus.h"
#include "cpuemu_ops.h"
#include "std_cpu_ops.h"
#include "athrill_idle_spin_halt.h"
#include "device_access.h"
#include "a64_exec.h"
#include "armv8a_system.h"
#include "arm_common/a64_pseudo_exception.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

CpuType virtual_cpu;

#define A64_INSN_BRANCH_TO_SELF 0x14000000U	/* B . */

static std_bool armv8a_branch_to_self(CoreIdType core_id, AthrillAddrType pc)
{
	uint8 *code;
	uint32 insn;

	if (bus_get_pointer(core_id, pc, &code) != STD_E_OK) {
		return FALSE;
	}
	memcpy(&insn, code, 4U);
	return insn == A64_INSN_BRANCH_TO_SELF;
}

/* Nothing can interrupt the core yet. */
static std_bool armv8a_halt_ready(CoreIdType core_id)
{
	(void)core_id;
	return TRUE;
}

static const AthrillIdleSpinHaltTargetOps armv8a_idle_spin_halt_ops = {
	.name = "Armv8-A",
	.is_branch_to_self = armv8a_branch_to_self,
	.halt_ready = armv8a_halt_ready,
};

static void clear_decode_cache(TargetCoreType *core)
{
	uint32 i;

	for (i = 0U; i < ARMV8A_DECODE_DIRECTORY_SIZE; i++) {
		free(core->decode_pages[i]);
		core->decode_pages[i] = NULL;
	}
}

void cpu_init(void)
{
	int i;

	athrill_idle_spin_halt_register_target(&armv8a_idle_spin_halt_ops);
	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		virtual_cpu.cores[i].core.core_id = (CoreIdType)i;
		cpu_reset((CoreIdType)i);
	}
}

void cpu_reset(CoreIdType id)
{
	TargetCoreType *core = &virtual_cpu.cores[id].core;

	clear_decode_cache(core);
	memset(core, 0, sizeof(*core));
	core->core_id = id;
	armv8a_system_reset(core);
}

/* The decode cache's page for the pc; NULL when the pc is not in memory. */
static Armv8aDecodePage *decode_page(TargetCoreType *core, uint64 pc)
{
	uint64 base = pc & ~(uint64)(ARMV8A_DECODE_PAGE_SIZE - 1U);
	Armv8aDecodePage **slot = &core->decode_pages[(pc >> ARMV8A_DECODE_PAGE_SHIFT) % ARMV8A_DECODE_DIRECTORY_SIZE];
	Armv8aDecodePage *page = *slot;
	AthrillAddrType start;
	AthrillAddrType size;
	uint8 *data;
	std_bool writable;

	if ((page != NULL) && (page->base == base)) {
		return page;
	}
	if (mpu_get_memory_window(core->core_id, pc, &start, &size, &data, &writable) != STD_E_OK) {
		return NULL;
	}
	if ((base < start) || ((base + ARMV8A_DECODE_PAGE_SIZE) > (start + size))) {
		return NULL;	/* memory regions are whole KiB: a part of a page is not cached */
	}
	if (page == NULL) {
		page = malloc(sizeof(*page));
		if (page == NULL) {
			return NULL;
		}
		*slot = page;
	}
	memset(page, 0, sizeof(*page));
	page->base = base;
	page->code = data + (base - start);
	return page;
}

/*
 * No memory at the pc: an Instruction Abort, unless the pc is the handler of
 * an exception. The processor would take that same exception for ever, so the
 * simulator stops the core.
 */
static Std_ReturnType fetch_abort(TargetCoreType *core)
{
	if (core->reg.pc == core->vector) {
		core->fault = "exception with no memory at its handler";
		core->fault_address = core->reg.pc;
		return STD_E_SEGV;
	}
	return a64_instruction_abort(core, A64_FSC_EXTERNAL);
}

/* Fetch and decode the instruction at the pc. */
static Std_ReturnType fetch(TargetCoreType *core, uint32 *insn, A64Executor *execute)
{
	uint64 pc = core->reg.pc;
	Armv8aDecodePage *page;
	Armv8aDecodedInsn *entry;
	uint8 *code;

	if ((pc & 3U) != 0U) {
		return a64_pc_alignment_fault(core);
	}
	page = decode_page(core, pc);
	if (page == NULL) {
		if (bus_get_pointer(core->core_id, pc, &code) != STD_E_OK) {
			return fetch_abort(core);
		}
		memcpy(insn, code, 4U);
		*execute = a64_find_executor(*insn);
		return STD_E_OK;
	}
	memcpy(insn, &page->code[pc - page->base], 4U);
	entry = &page->entries[(pc - page->base) / 4U];
	if ((entry->execute == NULL) || (entry->insn != *insn)) {
		entry->insn = *insn;
		entry->execute = a64_find_executor(*insn);
	}
	*execute = entry->execute;
	return STD_E_OK;
}

/* The core cannot go on: something this simulator does not have yet, or no exception handler. */
static void report_stop(const TargetCoreType *core, uint32 insn)
{
	std_bool el2 = (core->reg.pstate.el == 2U);

	printf("ARMV8A: %s: pc=0x%016llx insn=0x%08x (%s) value=0x%llx\n", core->fault, core->reg.pc, insn,
		a64_decode_names[a64_decode(insn)], core->fault_address);
	printf("ARMV8A: EL%u, last exception here: ESR=0x%08llx ELR=0x%016llx FAR=0x%016llx\n", core->reg.pstate.el,
		core->reg.system[el2 ? A64_SYSREG_ESR_EL2 : A64_SYSREG_ESR_EL1],
		core->reg.system[el2 ? A64_SYSREG_ELR_EL2 : A64_SYSREG_ELR_EL1],
		core->reg.system[el2 ? A64_SYSREG_FAR_EL2 : A64_SYSREG_FAR_EL1]);
}

/* One instruction, one clock; an instruction that takes an exception too */
static inline Std_ReturnType execute_one(TargetCoreType *core)
{
	uint32 insn = 0U;
	A64Executor execute;
	Std_ReturnType err;

	core->next_pc = core->reg.pc + 4U;
	err = fetch(core, &insn, &execute);
	if (err == STD_E_OK) {
		err = (core->reg.pstate.il == 0U) ? execute(core, insn) : a64_illegal_state(core);
	}
	if (err != STD_E_OK) {
		if (err == STD_E_DECODE) {
			err = a64_undefined(core);
		}
		if (err != A64_E_EXCEPTION) {
			report_stop(core, insn);
			return err;
		}
		core->vector = core->next_pc;
	}
	core->reg.pc = core->next_pc;
	core->instructions++;
	virtual_cpu.cores[core->core_id].elaps++;
	return STD_E_OK;
}

Std_ReturnType cpu_supply_clock(CoreIdType id)
{
	TargetCoreType *core = &virtual_cpu.cores[id].core;
	uint64 pc = core->reg.pc;
	Std_ReturnType err;

	if (athrill_idle_spin_halt_before_execute(id)) {
		virtual_cpu.cores[id].elaps++;
		return STD_E_OK;
	}
	err = execute_one(core);
	if ((err == STD_E_OK) && (core->reg.pc == pc)) {
		athrill_idle_spin_halt_after_execute(id, pc);
	}
	return err;
}

/*
 * Batched execution (ATHRILL_TARGET_BATCH_CLOCKS, see std_cpu_ops.h): it goes
 * on until the core halts or accesses a device.
 */
Std_ReturnType cpu_supply_clocks(CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	TargetCoreType *core = &virtual_cpu.cores[core_id].core;
	Std_ReturnType err = STD_E_OK;
	uint64 n = 0U;

	while ((n < max_clocks) && !core->is_halt && !armv8a_device_accessed) {
		(*clock)++;
		n++;
		err = cpu_supply_clock(core_id);
		if (err != STD_E_OK) {
			break;
		}
	}
	armv8a_device_accessed = FALSE;
	*executed = n;
	return err;
}

void cpu_set_current_core(CoreIdType id)
{
	virtual_cpu.current_core = &virtual_cpu.cores[id];
}

std_bool cpu_is_halt(CoreIdType id)
{
	return virtual_cpu.cores[id].core.is_halt;
}

std_bool cpu_is_halt_all(void)
{
	return cpu_is_halt(0U);
}

void cpu_mpu_construct_containers(CoreIdType id)
{
	(void)id;
}

void cpu_illegal_opcode_trap(CoreIdType id)
{
	(void)id;
}

/* FALSE: an error of cpu_supply_clock() ends the run. */
std_bool cpu_illegal_access(CoreIdType id)
{
	(void)id;
	return FALSE;
}

uint32 cpu_get_current_core_id(void)
{
	return (virtual_cpu.current_core != NULL) ? virtual_cpu.current_core->core.core_id : 0U;
}

uint32 cpu_get_ep(const TargetCoreType *core)
{
	(void)core;
	return 0U;
}

uint32 cpu_get_current_core_register(uint32 i)
{
	return (uint32)virtual_cpu.current_core->core.reg.x[i];
}

AthrillAddrType cpu_get_current_core_pc(void)
{
	return virtual_cpu.current_core->core.reg.pc;
}

void cpu_set_core_pc(CoreIdType id, AthrillAddrType pc)
{
	virtual_cpu.cores[id].core.reg.pc = pc;
}

uint32 cpu_get_current_core_sp(void)
{
	return cpu_get_sp(&virtual_cpu.current_core->core);
}

uint32 cpu_get_current_core_ep(void)
{
	return 0U;
}

AthrillAddrType cpu_get_return_addr(const TargetCoreType *core)
{
	return core->reg.x[A64_REG_LR];
}

CoreIdType cpu_get_core_id(const TargetCoreType *core)
{
	return core->core_id;
}
