/* The Cortex-A76 instructions in the middle of a translated block. */
#include "../cpu_fixture.h"
#include "model.h"
#include "std_cpu_ops.h"
#include "a64_jit.h"
#include "armv8a_memory.h"
#include "armv8a_system.h"
#include "armv8a_tlb.h"
#include "arm_common/a64_pseudo_mmu.h"
#include <stdio.h>
#include <string.h>

#define CODE 0x1000U
#define VECTORS 0x2000U
#define DATA 0x4000U
#define VALUE 0xFEDCBA98876543A5ULL
#define CLOCK 0x89ABCDE0U
#define SCTLR_A 2U

static uint8 initial_memory[RAM_SIZE];
static uint8 expected_memory[RAM_SIZE];
static CpuRegisterType reset;
static uint32 failures;

static uint32 ldapr(uint32 size, uint32 n, uint32 t)
{
	return 0x38BFC000U | (size << 30U) | (n << 5U) | t;
}

/* Only a translated block can return a count here. An exception ends it
 * at the instruction under test, before the second ADD. */
static uint64 run_block(TargetCoreType *core)
{
	std_bool start = TRUE;
	Std_ReturnType err = STD_E_OK;
	uint64 count;

	if (armv8a_fetch_page(core) != STD_E_OK) {
		return 0U;
	}
	count = a64_jit_run(core, 3U, &test_clock, &start, &err);
	return (err == STD_E_OK) ? count : 0U;
}

static uint64 interpret(uint32 count)
{
	uint32 i;

	for (i = 0U; i < count; i++) {
		test_clock++;
		if (cpu_supply_clock(0U) != STD_E_OK) {
			return 0U;
		}
	}
	return count;
}

static void check(Armv8aProcessor processor, uint32 word, uint32 address, uint32 align)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	CpuRegisterType initial;
	CpuRegisterType expected;
	uint32 size = word >> 30U;
	uint32 n = (word >> 5U) & 31U;
	uint32 t = word & 31U;
	std_bool undefined = processor != ARMV8A_CORTEX_A76;
	std_bool fault = (address & ((1U << size) - 1U)) != 0U;
	std_bool device = address == DEVICE;
	uint32 count = (undefined || fault || device) ? 2U : 3U;
	uint32 code[] = {
		0x91000400U,	/* ADD X0, X0, #1 */
		word,
		0x91000421U,	/* ADD X1, X1, #1 */
		0xD4200000U,	/* BRK: end of the block */
	};
	uint32 i;

	memcpy(&core->reg, &reset, sizeof(reset));
	armv8a_system_set_processor(core, processor);
	core->reg.pc = CODE;
	core->reg.system[A64_SYSREG_VBAR_EL2] = VECTORS;
	core->reg.system[A64_SYSREG_SCTLR_EL2] &= ~SCTLR_A;
	core->reg.system[A64_SYSREG_SCTLR_EL2] |= align;
	core->reg.pstate.daif = 5U;
	core->reg.flags.n = 1U;
	core->reg.flags.c = 1U;
	core->reg.sp = address;
	core->reg.sp_el2 = address;
	for (i = 0U; i < 31U; i++) {
		core->reg.x[i] = 0xFFFFFFFF00000000ULL | i;
	}
	if (n != 31U) {
		core->reg.x[n] = address;
	}
	core->reg.x[0]--;
	memcpy(&initial, &core->reg, sizeof(initial));
	memcpy(&expected, &initial, sizeof(expected));
	expected.x[0]++;
	if (undefined || fault) {
		expected.pc = VECTORS + 0x200U;
		expected.pstate.daif = 0xFU;
		expected.system[A64_SYSREG_ELR_EL2] = CODE + 4U;
		expected.system[A64_SYSREG_SPSR_EL2] = 0xA0000149U;	/* N, C, DAIF, EL2h */
		expected.system[A64_SYSREG_ESR_EL2] = 0x02000000U;	/* EC 0, IL 1 */
		if (fault) {
			expected.system[A64_SYSREG_ESR_EL2] = 0x96000021U;	/* same EL, alignment, read */
			expected.system[A64_SYSREG_FAR_EL2] = address;
		}
	}
	else {
		uint64 value = device ? CLOCK + 2U : VALUE;

		/* The device returns the clock for each of the two word reads. */
		if (device && (size == 3U)) {
			value |= value << 32U;
		}
		if (t != 31U) {
			expected.x[t] = value & (~0ULL >> (64U - (8U << size)));
		}
		if (!device) {
			expected.x[1]++;
		}
		expected.pc += count * 4U;
	}

	memcpy(&initial_memory[CODE], code, sizeof(code));
	a64_jit_memory_written(CODE, sizeof(code));
	for (i = 0U; i < 2U; i++) {
		uint64 ran;

		memcpy(memory, initial_memory, RAM_SIZE);
		memcpy(&core->reg, &initial, sizeof(initial));
		core->vector = 0U;
		core->device_accessed = FALSE;
		device_clock = 0U;
		device_writes = 0U;
		test_clock = CLOCK;
		ran = (i == 0U) ? interpret(count) : run_block(core);
		if ((ran != count) || (test_clock != CLOCK + count) || (device_clock != (device ? CLOCK + 2U : 0U))
			|| (core->device_accessed != device) || (device_writes != 0U)
			|| (core->vector != ((undefined || fault) ? expected.pc : 0U))
			|| memcmp(&core->reg, &expected, sizeof(expected)) || memcmp(memory, initial_memory, RAM_SIZE)) {
			fprintf(stderr, "processor %u, %s, %08x at %x, SCTLR.A=%u: ran %u, pc=%llx, ESR=%llx\n",
				(uint32)processor, i ? "JIT" : "interpreter", word, address, align / SCTLR_A, (uint32)ran,
				(unsigned long long)core->reg.pc, (unsigned long long)core->reg.system[A64_SYSREG_ESR_EL2]);
			failures++;
		}
	}
}

static void check_undefined(uint32 word)
{
	check(ARMV8A_CORTEX_A53, word, DATA, 0U);
	check(ARMV8A_CORTEX_A72, word, DATA, 0U);
}

/* Sample distinct combinations of size, Rn and Rt with a fixed seed. */
static void random_words(void)
{
	std_bool seen[4096] = { FALSE };
	uint32 state = 1U;
	uint32 count = 0U;

	while (count < 2000U) {
		uint32 bits;

		state ^= state << 13U;
		state ^= state >> 17U;
		state ^= state << 5U;
		bits = state & 0xFFFU;
		if (!seen[bits]) {
			seen[bits] = TRUE;
			check_undefined(ldapr(bits >> 10U, (bits >> 5U) & 31U, bits & 31U));
			count++;
		}
	}
}

static void set_code(uint32 address, uint32 word)
{
	uint32 code[] = { 0x91000400U, word, 0x91000421U, 0xD4200000U };

	memcpy(initial_memory + address, code, sizeof(code));
	a64_jit_memory_written(address, sizeof(code));
}

static void set_state(CpuRegisterType *reg, const State *state)
{
	memcpy(reg->x, state->x, sizeof(state->x));
	reg->sp = state->sp;
	reg->flags.n = (state->nzcv >> 31U) & 1U;
	reg->flags.z = (state->nzcv >> 30U) & 1U;
	reg->flags.c = (state->nzcv >> 29U) & 1U;
	reg->flags.v = (state->nzcv >> 28U) & 1U;
}

static void exception(CpuRegisterType *reg, uint32 esr, uint64 far)
{
	uint64 spsr = ((uint64)reg->flags.n << 31U) | ((uint64)reg->flags.z << 30U)
		| ((uint64)reg->flags.c << 29U) | ((uint64)reg->flags.v << 28U) | 0x140U;

	reg->pstate.daif = 0xFU;
	if (reg->pstate.el == 0U) {
		reg->system[A64_SYSREG_SP_EL0] = reg->sp;
		reg->sp = reg->system[A64_SYSREG_SP_EL1];
		reg->pstate.el = 1U;
		reg->pstate.sp = 1U;
		reg->pc = VECTORS + 0x400U;
		reg->system[A64_SYSREG_SPSR_EL1] = spsr;
		reg->system[A64_SYSREG_ESR_EL1] = esr;
		reg->system[A64_SYSREG_ELR_EL1] = CODE + 4U;
		reg->system[A64_SYSREG_FAR_EL1] = far;
	}
	else {
		reg->sp_el2 = reg->sp;
		reg->pc = VECTORS + 0x200U;
		reg->system[A64_SYSREG_SPSR_EL2] = spsr | 9U;
		reg->system[A64_SYSREG_ESR_EL2] = esr;
		reg->system[A64_SYSREG_ELR_EL2] = CODE + 4U;
		reg->system[A64_SYSREG_FAR_EL2] = far;
	}
}

/* The operation numbers after SWP; only LDAPR uses one of them. */
static std_bool is_unused_operation(uint32 word)
{
	return ((word & 0x3F208C00U) == 0x38208000U) && ((word & 0x7000U) != 0U) && ((word & 0x3FFFFC00U) != 0x38BFC000U);
}

static void check_atomic(Armv8aProcessor processor, uint32 word, State input, uint32 esr, uint32 sctlr, std_bool el0)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	CpuRegisterType initial;
	CpuRegisterType expected;
	uint32 count = esr ? 2U : 3U;
	uint32 i;

	core->reg = reset;
	armv8a_system_set_processor(core, processor);
	initial = core->reg;
	initial.pc = CODE;
	initial.pstate.daif = 5U;
	initial.system[A64_SYSREG_VBAR_EL2] = VECTORS;
	initial.system[A64_SYSREG_SCTLR_EL2] = sctlr;
	if (el0) {
		initial.pstate.el = 0U;
		initial.pstate.sp = 0U;
		initial.system[A64_SYSREG_HCR_EL2] = 0U;
		initial.system[A64_SYSREG_VBAR_EL1] = VECTORS;
		initial.system[A64_SYSREG_SCTLR_EL1] = A64_SCTLR_M;
		initial.system[A64_SYSREG_TCR_EL1] = 25U | A64_TCR_EPD1;
		initial.system[A64_SYSREG_TTBR0_EL1] = 0x8000U;
		initial.system[A64_SYSREG_MAIR_EL1] = 0xFFU;
	}
	set_state(&initial, &input);
	initial.x[0]--;
	set_code(CODE, word);
	memcpy(initial_memory + DATA - DATA_OFFSET, input.data, sizeof(input.data));
	memcpy(expected_memory, initial_memory, RAM_SIZE);
	expected = initial;
	expected.x[0]++;
	if (esr) {
		exception(&expected, esr, (esr & 0xF8000000U) == 0x90000000U ? input.sp : 0U);
	}
	else {
		model(&input, word);
		set_state(&expected, &input);
		expected.x[1]++;
		expected.pc += 12U;
		memcpy(expected_memory + DATA - DATA_OFFSET, input.data, sizeof(input.data));
	}
	for (i = 0U; i < 2U; i++) {
		uint64 ran;

		memcpy(memory, initial_memory, RAM_SIZE);
		core->reg = initial;
		core->vector = 0U;
		core->device_accessed = FALSE;
		device_clock = 0U;
		device_writes = 0U;
		test_clock = CLOCK;
		armv8a_tlb_flush(core);
		ran = i ? run_block(core) : interpret(count);
		if (i && (ran == 1U) && is_unused_operation(word)) {
			ran += interpret(1U);	/* no instruction: the block ends before it */
		}
		if ((ran != count) || (test_clock != CLOCK + count) || device_clock || device_writes
			|| core->device_accessed || (core->vector != (esr ? expected.pc : 0U))
			|| memcmp(&core->reg, &expected, sizeof(expected)) || memcmp(memory, expected_memory, RAM_SIZE)) {
			if (failures < 5U) {
				fprintf(stderr, "processor %u, %s, %08x: ran %u, pc=%llx, ESR=%llx, expected ESR=%x\n",
					(uint32)processor, i ? "JIT" : "interpreter", word, (uint32)ran,
					(unsigned long long)core->reg.pc,
					(unsigned long long)core->reg.system[el0 ? A64_SYSREG_ESR_EL1 : A64_SYSREG_ESR_EL2], esr);
			}
			failures++;
		}
	}
}

static void atomic_undefined(uint32 word, State input)
{
	check_atomic(ARMV8A_CORTEX_A53, word, input, 0x02000000U, 0U, FALSE);
	check_atomic(ARMV8A_CORTEX_A72, word, input, 0x02000000U, 0U, FALSE);
}

static void atomic_cases(void)
{
	static uint8 seen[168][4096];
	uint32 seed = 24U;
	uint32 i;
	State input;

	for (i = 0U; i < ALL_CASES; i++) {
		uint32 word = case_word(i);

		case_input(&input, i, DATA);
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0U, 0U, FALSE);
		if ((i < LSE_CASES) && (i % 200U == 0U)) {
			atomic_undefined(word, input);
			if ((word & 0x3FA07C00U) == 0x08207C00U) {
				check_atomic(ARMV8A_CORTEX_A76, word | 1U, input, 0x02000000U, 0U, FALSE);
				check_atomic(ARMV8A_CORTEX_A76, word | 0x10000U, input, 0x02000000U, 0U, FALSE);
				check_atomic(ARMV8A_CORTEX_A76, word | 0x10001U, input, 0x02000000U, 0U, FALSE);
			}
		}
	}
	for (i = 0U; i < 20000U;) {
		uint32 form;
		uint32 bits;
		uint32 word;
		uint32 n;
		std_bool odd;

		seed ^= seed << 13U;
		seed ^= seed >> 17U;
		seed ^= seed << 5U;
		form = (seed >> 15U) % 168U;
		bits = seed & 0x7FFFU;
		if ((seen[form][bits / 8U] & (1U << (bits % 8U))) != 0U) {
			continue;
		}
		seen[form][bits / 8U] |= 1U << (bits % 8U);
		word = case_word(form * 200U) & 0xFFE0FC00U;
		word |= ((bits & 0x7C00U) << 6U) | (bits & 0x3FFU);
		n = (word >> 5U) & 31U;
		case_input(&input, form * 200U + i % 200U, DATA);
		if (n != 31U) {
			input.x[n] = DATA;
		}
		atomic_undefined(word, input);
		odd = ((word & 0x3FA07C00U) == 0x08207C00U) && ((word & 0x10001U) != 0U);
		check_atomic(ARMV8A_CORTEX_A76, word, input, odd ? 0x02000000U : 0U, 0U, FALSE);
		i++;
	}
}

/* One level-3 entry for the data, with a separate executable page for the block. */
static void map_el0(uint64 descriptor)
{
	uint64 table = 0x9003U;
	uint64 code = CODE | A64_DESC_AF | A64_DESC_AP1 | A64_DESC_AP2 | 3U;

	memset(initial_memory + 0x8000U, 0, 3U * ARMV8A_PAGE_SIZE);
	memcpy(initial_memory + 0x8000U, &table, sizeof(table));
	table = 0xA003U;
	memcpy(initial_memory + 0x9000U, &table, sizeof(table));
	memcpy(initial_memory + 0xA000U + 8U, &code, sizeof(code));
	memcpy(initial_memory + 0xA000U + 32U, &descriptor, sizeof(descriptor));
}

static void atomic_faults(void)
{
	static const uint32 words[] = {
		0xC8A27CC4U, 0x08227CC4U, 0x48227CC4U, 0xF82280C4U, 0xF82200C4U,
	};
	uint64 page = DATA | A64_DESC_AF | 3U;
	State input;
	uint32 i;

	for (i = 0U; i < sizeof(words) / sizeof(words[0]); i++) {
		uint32 word = words[i];

		/* The compare fails, so a missing write check would be visible. */
		case_input(&input, 1U, DATA);
		input.x[6] = DATA;
		map_el0(0U);
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x92000007U, 0U, TRUE);
		map_el0(page);
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x9200000FU, 0U, TRUE);
		map_el0(page | A64_DESC_AP1 | A64_DESC_AP2);
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x9200004FU, 0U, TRUE);
		map_el0(page | A64_DESC_AP1);
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0U, 0U, TRUE);
		map_el0(page | A64_DESC_AP1 | 8U);	/* Device attributes, backed by RAM */
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x92000035U, 0U, TRUE);
		input.x[6] = DEVICE;
		input.sp = DEVICE;
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x96000035U, 0U, FALSE);
		input.x[6] = RAM_SIZE;
		input.sp = RAM_SIZE;
		check_atomic(ARMV8A_CORTEX_A76, word, input, 0x96000035U, 0U, FALSE);
	}
	for (i = 0U; i < LSE_CASES; i += 200U) {
		uint32 word = case_word(i);
		uint32 size = 1U << (word >> 30U);

		if ((word & 0x3FA07C00U) == 0x08207C00U) {
			size *= 8U;
		}
		if (size > 1U) {
			case_input(&input, i, DATA + size / 2U);
			check_atomic(ARMV8A_CORTEX_A76, word, input, 0x96000021U, 0U, FALSE);
			check_atomic(ARMV8A_CORTEX_A76, word, input, 0x96000021U, SCTLR_A, FALSE);
		}
	}
	case_input(&input, 5U, DATA + 1U);
	check_atomic(ARMV8A_CORTEX_A76, case_word(5U), input, 0x9A000000U, ARMV8A_SCTLR_SA, FALSE);
}

/* Undefined on the Cortex-A76 too */
static void unused_operations(void)
{
	State input;
	uint32 size;
	uint32 op;

	case_input(&input, 0U, DATA);
	input.x[6] = DATA;
	for (size = 0U; size < 4U; size++) {
		for (op = 9U; op < 16U; op++) {
			check_atomic(ARMV8A_CORTEX_A76, 0x382200C4U | (size << 30U) | (op << 12U), input, 0x02000000U, 0U, FALSE);
		}
	}
}

static void changed_code(void)
{
	static const uint32 words[] = { 0x88A27CC4U, 0xB82280C4U, 0xB82200C4U };
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	uint32 before = 0x91000463U;	/* ADD X3, X3, #1 */
	uint32 after = 0x91000863U;	/* ADD X3, X3, #2 */
	uint32 i;

	for (i = 0U; i < 3U; i++) {
		core->reg = reset;
		armv8a_system_set_processor(core, ARMV8A_CORTEX_A76);
		armv8a_tlb_flush(core);
		set_code(DATA, before);
		set_code(CODE, words[i]);
		memcpy(memory, initial_memory, RAM_SIZE);
		core->reg.pc = DATA;
		core->reg.x[3] = 0U;
		if ((run_block(core) != 3U) || (core->reg.x[3] != 1U) || !a64_jit_has_code(DATA)) {
			failures++;
		}
		core->reg.x[6] = DATA + 4U;
		core->reg.x[4] = after;
		core->reg.x[2] = (i == 0U) ? before : ((i == 1U) ? after : after - before);
		core->reg.pc = CODE;
		if (i == 0U) {
			core->reg.x[2] = 0U;
			if ((run_block(core) != 3U) || core->jit_code_written || (core->reg.x[2] != before)) {
				fprintf(stderr, "failed CAS wrote to code\n");
				failures++;
			}
			core->reg.pc = CODE;
		}
		if ((run_block(core) != 2U) || !core->jit_code_written || memcmp(memory + DATA + 4U, &after, 4U)) {
			failures++;
		}
		core->reg.pc = DATA;
		if ((run_block(core) != 3U) || (core->reg.x[3] != 3U)) {
			fprintf(stderr, "stale code after %08x\n", words[i]);
			failures++;
		}
	}
}

static void exclusive(void)
{
	TargetCoreType *first = &virtual_cpu.cores[0].core;
	TargetCoreType *second = &virtual_cpu.cores[1].core;
	uint32 code[] = { 0xC85F7CC3U, 0xC8057CC4U };	/* LDXR X3, [X6] then STXR W5, X4, [X6] */
	uint64 value = VALUE;
	uint32 i;

	for (i = 0U; i < 2U; i++) {
		/* A CAS that fails, and a store of a new value. */
		set_code(CODE, i ? 0xF82280C4U : 0xC8A27CC4U);
		memcpy(initial_memory + VECTORS, code, sizeof(code));
		a64_jit_memory_written(VECTORS, sizeof(code));
		memcpy(memory, initial_memory, RAM_SIZE);
		memcpy(memory + DATA, &value, sizeof(value));
		first->reg = reset;
		second->reg = reset;
		armv8a_system_set_processor(first, ARMV8A_CORTEX_A76);
		armv8a_system_set_processor(second, ARMV8A_CORTEX_A76);
		armv8a_tlb_flush(first);
		armv8a_tlb_flush(second);
		first->reg.pc = VECTORS;
		first->reg.x[6] = DATA;
		first->reg.x[4] = 42U;
		second->reg.pc = CODE;
		second->reg.x[6] = DATA;
		second->reg.x[2] = 0U;
		if ((interpret(1U) != 1U) || !first->exclusive.valid || (first->reg.x[3] != value)
			|| (run_block(second) != 3U) || (interpret(1U) != 1U) || (first->reg.x[5] != (i != 0U))) {
			fprintf(stderr, "exclusive sequence %u, status %llu\n", i, (unsigned long long)first->reg.x[5]);
			failures++;
		}
	}
}

int main(void)
{
	uint64 value = VALUE;
	uint32 size;

	core_num = 2;
	virtual_cpu.core_id_num = 2U;
	cpu_init();
	memcpy(&reset, &virtual_cpu.cores[0].core.reg, sizeof(reset));
	memcpy(&initial_memory[DATA], &value, sizeof(value));
	for (size = 0U; size < 4U; size++) {
		uint32 word = ldapr(size, 2U, 3U);

		check_undefined(word);
		check(ARMV8A_CORTEX_A76, word, DATA, 0U);
		check(ARMV8A_CORTEX_A76, ldapr(size, 31U, 3U), DATA, 0U);
		check(ARMV8A_CORTEX_A76, ldapr(size, 2U, 31U), DATA, 0U);
		check(ARMV8A_CORTEX_A76, word, DEVICE, 0U);
		check(ARMV8A_CORTEX_A76, ldapr(size, 2U, 31U), DEVICE, 0U);
		if (size != 0U) {
			check(ARMV8A_CORTEX_A76, word, DATA + 1U, 0U);
			check(ARMV8A_CORTEX_A76, word, DATA + 1U, SCTLR_A);
		}
	}
	random_words();
	atomic_cases();
	atomic_faults();
	unused_operations();
	changed_code();
	exclusive();
	armv8a_cpu_destroy();
	return failures ? 1 : 0;
}
