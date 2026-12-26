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
#include "a64_jit.h"
#include "armv8a_system.h"
#include "arm_common/a64_pseudo_interrupt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ATHRILL_CPU_DEFINITION

#define A64_INSN_BRANCH_TO_SELF 0x14000000U	/* B . */

static std_bool armv8a_branch_to_self(CoreIdType core_id, AthrillAddrType pc)
{
	const TargetCoreType *core = &virtual_cpu.cores[core_id].core;
	uint32 insn;

	if ((core->code_page == NULL) || ((pc & ~(uint64)ARMV8A_PAGE_MASK) != core->code_address)) {
		return FALSE;
	}
	memcpy(&insn, &core->code_page->code[pc & ARMV8A_PAGE_MASK], 4U);
	return insn == A64_INSN_BRANCH_TO_SELF;
}

static std_bool armv8a_halt_ready(CoreIdType core_id)
{
	return !a64_interrupt_pending(&virtual_cpu.cores[core_id].core);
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
		if (core->decode_pages[i] != NULL) {
			a64_jit_forget_page(core, core->decode_pages[i]);
			free(core->decode_pages[i]);
			core->decode_pages[i] = NULL;
		}
	}
}

/* The machine is gone: what its cores have */
void armv8a_cpu_destroy(void)
{
	CpuType *cpu = &virtual_cpu;
	uint32 i;

	for (i = 0U; i < cpu->core_id_num; i++) {
		clear_decode_cache(&cpu->cores[i].core);
		a64_jit_forget_core(&cpu->cores[i].core);
	}
}

void cpu_init(void)
{
	int i;

	if (cpu_config_get_core_id_num() > CPU_CONFIG_CORE_NUM) {
		printf("ERROR: -c %d: at most %d cores\n", cpu_config_get_core_id_num(), CPU_CONFIG_CORE_NUM);
		exit(1);
	}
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
	a64_jit_forget_core(core);
	memset(core, 0, sizeof(*core));
	core->core_id = id;
	core->order_limit = ARMV8A_ORDER_FREE;
	armv8a_system_reset(core);
}

/* The instruction at the pc on the bus: its page is not wholly in memory. */
static Std_ReturnType fetch_from_bus(TargetCoreType *core, uint32 *insn, A64Executor *execute)
{
	uint8 *code;

	if (bus_get_pointer(core->core_id, core->code_physical + (core->reg.pc & ARMV8A_PAGE_MASK), &code) != STD_E_OK) {
		return armv8a_fetch_abort(core, A64_FSC_EXTERNAL);
	}
	memcpy(insn, code, 4U);
	*execute = a64_find_executor(*insn);
	return STD_E_OK;
}

/* Fetch and decode the instruction at the pc. */
static inline Std_ReturnType fetch(TargetCoreType *core, uint32 *insn, A64Executor *execute)
{
	uint64 pc = core->reg.pc;
	Armv8aDecodePage *page;
	Armv8aDecodedInsn *entry;
	Std_ReturnType err;

	if ((pc & (~(uint64)ARMV8A_PAGE_MASK | 3U)) != core->code_address) {	/* another page, or not aligned */
		err = armv8a_fetch_page(core);
		if (err != STD_E_OK) {
			return err;
		}
	}
	page = core->code_page;
	if (page == NULL) {
		return fetch_from_bus(core, insn, execute);
	}
	memcpy(insn, &page->code[pc & ARMV8A_PAGE_MASK], 4U);
	entry = &page->entries[(pc & ARMV8A_PAGE_MASK) / 4U];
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

/* An exception is a context synchronization event as ISB is: what the core reads after it, it reads later. */
static void synchronize_context(const TargetCoreType *core)
{
	if (armv8a_is_parallel(core)) {
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
	}
}

/* The core goes on in the interrupt's handler. In a function of its own: the loop is faster without it. */
static __attribute__((noinline)) void enter_handler(TargetCoreType *core)
{
	synchronize_context(core);
	core->vector = core->next_pc;
	core->reg.pc = core->next_pc;
	armv8a_interrupts_changed(core);
}

/* An interrupt before the next instruction; its handler starts with this clock. */
static void take_interrupt(TargetCoreType *core)
{
	if (a64_take_interrupt(core)) {
		enter_handler(core);
	}
}

/* The rare cases of armv8a_complete_instruction(), in a function of their own: the loop is faster without them. */
static __attribute__((noinline)) Std_ReturnType complete_failed(TargetCoreType *core, uint32 insn, Std_ReturnType err)
{
	if (err == ARMV8A_E_ORDER) {	/* the same instruction again, later */
		return err;
	}
	if (err == STD_E_DECODE) {
		err = a64_undefined(core);
	}
	if (err != A64_E_EXCEPTION) {
		report_stop(core, insn);
		return err;
	}
	synchronize_context(core);
	core->vector = core->next_pc;
	core->reg.pc = core->next_pc;
	return STD_E_OK;
}

Std_ReturnType armv8a_complete_instruction(TargetCoreType *core, uint32 insn, Std_ReturnType err)
{
	if (err != STD_E_OK) {
		return complete_failed(core, insn, err);
	}
	core->reg.pc = core->next_pc;
	return STD_E_OK;
}

static inline void count_instructions(CpuCoreType *cpu_core, uint64 count)
{
	cpu_core->core.instructions += count;
	cpu_core->elaps += count;
}

/* One instruction, one clock; an instruction that takes an exception too */
static inline Std_ReturnType execute_one(CpuCoreType *cpu_core)
{
	TargetCoreType *core = &cpu_core->core;
	uint32 insn = 0U;
	A64Executor execute;
	Std_ReturnType err;

	core->next_pc = core->reg.pc + 4U;
	err = fetch(core, &insn, &execute);
	if (err == STD_E_OK) {
		err = (core->reg.pstate.il == 0U) ? execute(core, insn) : a64_illegal_state(core);
	}
	err = armv8a_complete_instruction(core, insn, err);
	if (err == STD_E_OK) {
		count_instructions(cpu_core, 1U);
	}
	return err;
}

/* The machine comes as an argument: to look for the thread's own at each instruction is slow. */
static inline Std_ReturnType supply_clock(CpuType *cpu, CoreIdType id)
{
	CpuCoreType *cpu_core = &cpu->cores[id];
	TargetCoreType *core = &cpu_core->core;
	uint64 pc;
	Std_ReturnType err;

	if (core->interrupts) {
		if (cpu_is_woken(id)) {
			core->is_halt = FALSE;
		}
		take_interrupt(core);
	}
	if (core->is_halt) {
		cpu_core->elaps++;
		return STD_E_OK;
	}
	pc = core->reg.pc;
	if ((pc == cpu->halt.idle_pc) && athrill_idle_spin_halt_before_execute(id)) {
		cpu_core->elaps++;
		return STD_E_OK;
	}
	err = execute_one(cpu_core);
	if ((err == STD_E_OK) && (core->reg.pc == pc)) {
		athrill_idle_spin_halt_after_execute(id, pc);
	}
	return err;
}

Std_ReturnType cpu_supply_clock_for(CpuType *cpu, CoreIdType id)
{
	return supply_clock(cpu, id);
}

Std_ReturnType cpu_supply_clock(CoreIdType id)
{
	return supply_clock(&virtual_cpu, id);
}

#ifdef ATHRILL_ENABLE_JIT
/* cpu_supply_clocks() with blocks of host code where there are any */
static Std_ReturnType supply_clocks_jit(CpuType *cpu, CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed)
{
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err = STD_E_OK;
	std_bool start = TRUE;		/* a batch often begins in the middle of a block, and again there */
	uint64 n = 0U;

	while ((n < max_clocks) && !core->is_halt && !core->device_accessed) {
		uint64 pc = core->reg.pc;
		uint64 count = a64_jit_run(core, max_clocks - n, clock, &start, &err);

		if (count == 0U) {
			(*clock)++;
			count = 1U;
			err = supply_clock(cpu, core_id);
			if (core->reg.pc != (pc + 4U)) {
				start = TRUE;
			}
		}
		else {
			/* not the one that stopped the core */
			count_instructions(&cpu->cores[core_id], (err == STD_E_OK) ? count : (count - 1U));
		}
		n += count;
		if (err != STD_E_OK) {
			break;
		}
	}
	*executed = n;
	return err;
}
#endif

/* Instructions until the clocks are over, the core halts or a device was accessed */
static Std_ReturnType supply_clocks(CpuType *cpu, CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed)
{
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err = STD_E_OK;
	uint64 n = 0U;

#ifdef ATHRILL_ENABLE_JIT
	if (a64_jit_enabled()) {
		return supply_clocks_jit(cpu, core_id, max_clocks, clock, executed);
	}
#endif
	while ((n < max_clocks) && !core->is_halt && !core->device_accessed) {
		(*clock)++;
		n++;
		err = supply_clock(cpu, core_id);
		if (err != STD_E_OK) {
			break;
		}
	}
	*executed = n;
	return err;
}

/*
 * Batched execution (ATHRILL_TARGET_BATCH_CLOCKS, see std_cpu_ops.h): it goes
 * on until the core halts or accesses a device.
 */
Std_ReturnType cpu_supply_clocks_for(CpuType *cpu, CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed)
{
	std_bool *tick_asked = &cpu->target_state.device.tick_asked;
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err;

	if (*tick_asked) {
		core->device_accessed = TRUE;
	}
	err = supply_clocks(cpu, core_id, max_clocks, clock, executed);
	core->device_accessed = FALSE;
	*tick_asked = FALSE;
	return err;
}

Std_ReturnType cpu_supply_clocks(CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	return cpu_supply_clocks_for(&virtual_cpu, core_id, max_clocks, clock, executed);
}

/* One of several cores up to a clock, an access to a device or an instruction that has to wait */
static inline Std_ReturnType supply_clocks_of_one(CpuType *cpu, CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed, CpuBatchEndType *end)
{
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err;

	if (cpu_is_woken(core_id)) {
		core->is_halt = FALSE;
	}
	core->waits = FALSE;
	err = supply_clocks(cpu, core_id, max_clocks, clock, executed);
	*end = CpuBatchEnd_CLOCKS;
	if (err == ARMV8A_E_ORDER) {
		(*clock)--;
		(*executed)--;
		*end = CpuBatchEnd_ORDER;
		err = STD_E_OK;
	}
	else if (core->waits) {
		*end = CpuBatchEnd_WAIT;
	}
	else if (core->device_accessed) {
		*end = CpuBatchEnd_DEVICE;
	}
	core->device_accessed = FALSE;
	return err;
}

/* cpu_supply_clocks() for one of several cores (ATHRILL_TARGET_MULTI_CORE_BATCH) */
Std_ReturnType cpu_supply_clocks_in_order(CoreIdType core_id, uint64 max_clocks, uint64 order_limit, uint64 *clock,
	uint64 *executed, CpuBatchEndType *end)
{
	CpuType *cpu = &virtual_cpu;
	std_bool *tick_asked = &cpu->target_state.device.tick_asked;
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err;

	if (*tick_asked) {
		*tick_asked = FALSE;
		max_clocks = 1U;
	}
	core->order_limit = order_limit;
	err = supply_clocks_of_one(cpu, core_id, max_clocks, clock, executed, end);
	core->order_limit = ARMV8A_ORDER_FREE;
	*tick_asked = FALSE;
	return err;
}

#ifdef ATHRILL_ENABLE_PARALLEL_CORES
/* The same while the others run in their threads */
Std_ReturnType cpu_supply_clocks_in_parallel(CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed,
	CpuBatchEndType *end)
{
	CpuType *cpu = &virtual_cpu;
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err;

	if (core->code_page == NULL) {
		core->code_address = ARMV8A_TLB_NONE;	/* code on the bus: armv8a_fetch_page() stops the core */
	}
	core->parallel = TRUE;
	err = supply_clocks_of_one(cpu, core_id, max_clocks, clock, executed, end);
	core->parallel = FALSE;
	return err;
}

void cpu_prepare_parallel(void)
{
	a64_use_parallel_executors();
#ifdef ATHRILL_ENABLE_JIT
	(void)a64_jit_enabled();	/* reads the configuration, before there are threads that ask for it */
#endif
}
#endif

void cpu_set_current_core(CoreIdType id)
{
	virtual_cpu.current_core = &virtual_cpu.cores[id];
}

std_bool cpu_is_halt(CoreIdType id)
{
	return virtual_cpu.cores[id].core.is_halt;
}

/* The core is halted, and an interrupt ends that. */
std_bool cpu_is_woken(CoreIdType id)
{
	const TargetCoreType *core = &virtual_cpu.cores[id].core;

	return core->is_halt && core->interrupts && a64_interrupt_pending(core);
}

std_bool cpu_is_halt_all(void)
{
	int i;

	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		if (!cpu_is_halt((CoreIdType)i)) {
			return FALSE;
		}
	}
	return TRUE;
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
