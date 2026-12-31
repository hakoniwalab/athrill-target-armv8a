/*
 * The JIT against the interpreter: random programs from random registers have
 * to leave the same registers, flags, memory, clock and exceptions behind.
 *   armv8a-jit-diff-test [programs] [seed]
 * The interpreter is cpu_supply_clock(), the JIT cpu_supply_clocks(). A
 * program runs five times: with the interpreter, with the JIT that finds the
 * blocks of the program before, twice with the JIT that has its own, and once
 * as on one of several cores, which stops where it has to wait for them. Most
 * programs run with address translation, at two addresses in turn, and the
 * ones of EL1 and EL0 at both levels. The scenarios are loops that change
 * code, translations and address spaces behind blocks that lead to each other.
 * SIMD instructions have their own programs with every arrangement and shift.
 * Then the same with A32 and T32 programs at EL0. The test also fails when an
 * instruction that has a translation of its own did not run.
 */
#include "cpu.h"
#include "bus.h"
#include "std_cpu_ops.h"
#include "device_access.h"
#include "interrupt_controller.h"
#include "mpu_ops.h"
#include "a64_jit.h"
#include "a64_jit_emit.h"
#include "aarch32_jit.h"
#include "armv8a_memory.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "armv8a_tlb.h"
#include "armv8a_system.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu_fixture.h"

#ifdef _WIN32
#define NO_OUTPUT	"NUL"
#else
#define NO_OUTPUT	"/dev/null"
#endif

#define CODE 0x1000U
#define CODE_WORDS 64U
#define VECTORS 0x2000U
#define DATA 0x4000U
#define TABLES 0xD000U		/* three levels of translation tables */
#define ALIAS 0x200000U		/* the same memory once more */
#define DEFAULT_PROGRAMS 200000U
#define CLOCKS_MAX 100U
#define REPORTS_MAX 10U

static uint8 initial_memory[RAM_SIZE];
static uint32 batch_max;		/* clocks of one call of the JIT */

/* ------------------------------------------------------------------ */
/* Random programs */

/* A family of instructions: the bits in free are random. */
typedef struct {
	uint32 value;
	uint32 free;
} Family;

static const Family families[] = {
	{ 0x10000000U, 0xE0FFFFFFU },	/* ADR, ADRP */
	{ 0x11000000U, 0xE07FFFFFU },	/* ADD, SUB (immediate) */
	{ 0x12000000U, 0xE07FFFFFU },	/* AND, ORR, EOR (immediate) */
	{ 0x12800000U, 0xE07FFFFFU },	/* MOVN, MOVZ, MOVK */
	{ 0x13000000U, 0x607FFFFFU },	/* SBFM, BFM, UBFM */
	{ 0x93400000U, 0x603FFFFFU },
	{ 0x13800000U, 0x001FFFFFU },	/* EXTR */
	{ 0x93C00000U, 0x001FFFFFU },
	{ 0x0A000000U, 0xE0FFFFFFU },	/* AND, ORR, EOR (shifted register) */
	{ 0x0B000000U, 0xE0DFFFFFU },	/* ADD, SUB (shifted register) */
	{ 0x0B200000U, 0xE01FFFFFU },	/* ADD, SUB (extended register) */
	{ 0x1A000000U, 0xE01F03FFU },	/* ADC, SBC */
	{ 0x1AC00000U, 0x801F0FFFU },	/* UDIV, SDIV */
	{ 0x1AC02000U, 0x801F0FFFU },	/* LSLV, LSRV, ASRV, RORV */
	{ 0x5AC00000U, 0x800017FFU },	/* RBIT, REV, CLZ, CLS */
	{ 0x1B000000U, 0x801FFFFFU },	/* MADD, MSUB */
	{ 0x9B200000U, 0x00DFFFFFU },	/* SMADDL, UMADDL, SMULH, UMULH */
	{ 0x1A800000U, 0xC01FF7FFU },	/* CSEL, CSINC, CSINV, CSNEG */
	{ 0x3A400000U, 0xC01FFBEFU },	/* CCMN, CCMP */
	{ 0x14000000U, 0x8000001FU },	/* B, BL: a short way ahead */
	{ 0x17FFFFE0U, 0x8000001FU },	/* and back */
	{ 0x54000000U, 0x000001EFU },	/* B.cond */
	{ 0x54FFFE00U, 0x000001EFU },
	{ 0x34000000U, 0x810001FFU },	/* CBZ, CBNZ */
	{ 0x34FFFE00U, 0x810001FFU },
	{ 0x36000000U, 0x81F801FFU },	/* TBZ, TBNZ */
	{ 0x3607FE00U, 0x81F801FFU },
	{ 0xD61F0000U, 0x006003E0U },	/* BR, BLR, RET */
	{ 0x39000000U, 0xC0C003FFU },	/* loads and stores of one register: small offsets */
	{ 0x39000000U, 0xC0FFFFFFU },
	{ 0x38000000U, 0xC0DFFFFFU },	/* unscaled, pre- and post-indexed, unprivileged */
	{ 0x38200800U, 0xC0DFF3FFU },	/* register offset */
	{ 0x18000000U, 0xC00007FFU },	/* literal */
	{ 0x38000800U, 0xC0DFF3FFU },	/* unprivileged once more: only EL1 sees the difference */
	{ 0x28000000U, 0xC1FFFFFFU },	/* of two registers */
	{ 0x28800000U, 0xC07FFFFFU },	/* post-indexed: at the base, often at a page's end */
	{ 0x089FFC00U, 0xC04003FFU },	/* LDAR, STLR */
	{ 0x085F7C00U, 0xC00083FFU },	/* LDXR */
	{ 0x08007C00U, 0xC01F83FFU },	/* STXR */
	{ 0xD503201FU, 0x00000020U },	/* NOP, YIELD */
	{ 0xD503309FU, 0x00000F20U },	/* DSB, DMB */
	{ 0xD50330DFU, 0x00000F00U },	/* ISB */
	{ 0xD5380000U, 0x000000FFU },	/* MRS */
	{ 0xD538D080U, 0x0000001FU },	/* MRS TPIDR_EL1, SP_EL0, TPIDR_EL0 */
	{ 0xD5384100U, 0x0000001FU },
	{ 0xD53BD040U, 0x0000001FU },
	{ 0xD518D080U, 0x0000001FU },	/* MSR to them */
	{ 0xD5184100U, 0x0000001FU },
	{ 0xD51BD040U, 0x0000001FU },
	{ 0xD5184000U, 0x0000003FU },	/* MSR SPSR_EL1, ELR_EL1 */
	{ 0xD500409FU, 0x00000120U },	/* MSR SPSel */
	{ 0xD50340DFU, 0x00000F20U },	/* MSR DAIFSet, DAIFClr */
	{ 0xD508871FU, 0x00000000U },	/* TLBI VMALLE1 */
	{ 0xD5088720U, 0x0000005FU },	/* TLBI VAE1, ASIDE1 */
	{ 0xD50B7420U, 0x0000001FU },	/* DC ZVA */
	{ 0xD5287400U, 0x0000001FU },	/* a SYSL */
	{ 0xD4000001U, 0x001FFFE0U },	/* SVC */
	{ 0xD69F03E0U, 0x00000000U },	/* ERET */
};
#define FAMILY_NUM (sizeof(families) / sizeof(families[0]))

static uint64 random_state;

static uint64 random64(void)
{
	uint64 z;

	random_state += 0x9E3779B97F4A7C15ULL;
	z = random_state;
	z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31U);
}

static uint32 random_below(uint32 limit)
{
	return (uint32)(random64() % limit);
}

static uint32 random_simd_memory(void);

static uint32 random_instruction(void)
{
	const Family *family = &families[random_below(FAMILY_NUM)];

	if (random_below(8U) == 0U) {
		return random_simd_memory();
	}
	return family->value | ((uint32)random64() & family->free);
}

/* An address in the data pages: aligned or not, near a page's end or not */
static uint64 random_data_address(void)
{
	uint64 address = DATA + 0x1000U + (ARMV8A_PAGE_SIZE * random_below(3U)) + (8U * random_below(0x100U));

	if (random_below(4U) == 0U) {
		address |= (random_below(2U) == 0U) ? 0xFE0U : 0xFF8U;
	}
	if (random_below(4U) == 0U) {
		address += random_below(8U);
	}
	if (random_below(8U) == 0U) {
		address |= random64() << 56U;	/* a top byte that may be ignored */
	}
	return address;
}

/* Values at the limits, small ones, addresses of data, code and the device, and any others */
static uint64 random_register(void)
{
	static const uint64 limits[] = {
		0U, 1U, ~0ULL, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU, 0x7FFFFFFFFFFFFFFFULL, 0x8000000000000000ULL,
		0xFFFFFFFF80000000ULL, 0x100000000ULL,
	};

	switch (random_below(10U)) {
	case 0U:
	case 1U:
		return limits[random_below(sizeof(limits) / sizeof(limits[0]))];
	case 2U:
		return random_below(128U);
	case 3U:
	case 4U:
	case 8U:
	case 9U:
		return random_data_address();
	case 5U:
		return (CODE + (4U * random_below(CODE_WORDS))) | ((random_below(4U) == 0U) ? (random64() << 56U) : 0U);
	case 6U:
		return DEVICE + (4U * random_below(16U));
	default:
		return random64();
	}
}

/* ------------------------------------------------------------------ */
/* Running */

typedef struct {
	CpuRegisterType reg;
	uint64 instructions;
	uint64 elaps;
	uint64 clock;
	uint64 vector;
	uint64 fault_address;
	uint64 device_writes;
	std_bool is_halt;
	Std_ReturnType err;
	uint8 memory[RAM_SIZE];
} Outcome;

static uint32 covered[A64_ID_NUM];
static uint32 covered_arm[ARM_ID_NUM];
static uint32 covered_thumb[THUMB_ID_NUM];
static uint32 stops_for_order;

static void set_up(const CpuRegisterType *reg)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	uint32 i;

	for (i = 0U; i < RAM_SIZE; i += 4U) {	/* as a device writes it: the JIT hears of what changes */
		if (memcmp(&memory[i], &initial_memory[i], 4U) != 0) {
			memcpy(&memory[i], &initial_memory[i], 4U);
			a64_jit_memory_written(i, 4U);
		}
	}
	core->reg = *reg;
	core->top_byte_ignored = ((reg->system[A64_SYSREG_TCR_EL1] & A64_TCR_TBI0) != 0U)
		|| ((reg->system[A64_SYSREG_TCR_EL2] & A64_TCR_EL2_TBI) != 0U);
	core->exclusive.valid = FALSE;
	core->is_halt = FALSE;
	core->event = FALSE;
	core->instructions = 0U;
	core->vector = 0U;
	core->fault_address = 0U;
	virtual_cpu.cores[0].elaps = 0U;
	test_clock = 1000U;
	device_writes = 0U;
	core->device_accessed = FALSE;
	armv8a_interrupts_changed(core);
	armv8a_tlb_flush(core);
	(void)armv8a_fetch_page(core);	/* so that the JIT can begin with the first instruction */
}

static void record(Outcome *outcome, Std_ReturnType err)
{
	const TargetCoreType *core = &virtual_cpu.cores[0].core;

	memset(outcome, 0, sizeof(*outcome));
	outcome->reg = core->reg;
	outcome->instructions = core->instructions;
	outcome->elaps = virtual_cpu.cores[0].elaps;
	outcome->clock = test_clock;
	outcome->vector = core->vector;
	outcome->fault_address = core->fault_address;
	outcome->device_writes = device_writes;
	outcome->is_halt = core->is_halt;
	outcome->err = err;
	memcpy(outcome->memory, memory, RAM_SIZE);
}

static void cover(const TargetCoreType *core)
{
	uint32 address = (uint32)core->reg.pc & ~ALIAS;
	uint32 insn;

	if ((core->reg.pc & ~(uint64)ALIAS) > (RAM_SIZE - 4U)) {
		return;
	}
	memcpy(&insn, &memory[address], 4U);
	if (core->reg.pstate.mode == 0U) {
		covered[a64_decode(insn)]++;
	}
	else if (core->reg.pstate.thumb == 0U) {
		covered_arm[arm_decode32(insn)]++;
	}
	else if (thumb_decode16((uint16)insn) != THUMB_WIDE) {
		covered_thumb[thumb_decode16((uint16)insn)]++;
	}
	else {
		covered_thumb[thumb_decode32((insn << 16U) | (insn >> 16U))]++;
	}
}

/* The interpreter; the instructions that ran are covered. */
static Std_ReturnType interpret(uint32 clocks)
{
	const TargetCoreType *core = &virtual_cpu.cores[0].core;
	Std_ReturnType err = STD_E_OK;
	uint32 n;

	for (n = 0U; (n < clocks) && !core->is_halt && (err == STD_E_OK); n++) {
		cover(core);
		test_clock++;
		err = cpu_supply_clock(0U);
	}
	return err;
}

/* The JIT: a batch has to end with the instruction that accesses a device. */
static Std_ReturnType run_jit(uint32 clocks)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	Std_ReturnType err = STD_E_OK;
	uint64 executed;
	uint32 n = 0U;

	core->device_accessed = FALSE;
	while ((n < clocks) && !core->is_halt && (err == STD_E_OK)) {
		executed = 0U;
		device_clock = 0U;
		err = cpu_supply_clocks(0U, ((clocks - n) < batch_max) ? (clocks - n) : batch_max, &test_clock, &executed);
		n += (uint32)executed;
		if ((device_clock != 0U) && (device_clock != test_clock)) {
			fprintf(stderr, "%llu clocks went on after a device access\n", (unsigned long long)(test_clock - device_clock));
			return STD_E_INVALID;
		}
	}
	return err;
}

/*
 * The JIT as on one of several cores: it stops before an access to a device
 * or a read of the counter that is later than the limit, which then goes on.
 */
static Std_ReturnType run_jit_in_order(uint32 clocks)
{
	const TargetCoreType *core = &virtual_cpu.cores[0].core;
	Std_ReturnType err = STD_E_OK;
	CpuBatchEndType end;
	uint64 limit;
	uint64 before;
	uint64 executed;
	uint32 n = 0U;

	while ((n < clocks) && !core->is_halt && (err == STD_E_OK)) {
		executed = 0U;
		device_clock = 0U;
		before = test_clock;
		limit = test_clock + 1U + random_below(20U);
		err = cpu_supply_clocks_in_order(0U, ((clocks - n) < batch_max) ? (clocks - n) : batch_max, limit, &test_clock,
			&executed, &end);
		n += (uint32)executed;
		if ((test_clock != (before + executed)) || (device_clock > limit) || (executed == 0U)) {
			fprintf(stderr, "%llu clocks for %llu instructions, device access at %llu, limit %llu\n",
				(unsigned long long)(test_clock - before), (unsigned long long)executed,
				(unsigned long long)device_clock, (unsigned long long)limit);
			return STD_E_INVALID;
		}
		if (end == CpuBatchEnd_ORDER) {
			stops_for_order++;
			if (test_clock < limit) {
				fprintf(stderr, "stopped at %llu, before the limit %llu\n", (unsigned long long)test_clock,
					(unsigned long long)limit);
				return STD_E_INVALID;
			}
		}
	}
	return err;
}

static void print_difference(const Outcome *expected, const Outcome *actual)
{
	const uint8 *a = (const uint8 *)expected;
	const uint8 *b = (const uint8 *)actual;
	uint32 i;

	fprintf(stderr, "  pc %llx/%llx sp %llx/%llx flags %u%u%u%u/%u%u%u%u clock %llu/%llu err %d/%d\n",
		(unsigned long long)expected->reg.pc, (unsigned long long)actual->reg.pc,
		(unsigned long long)expected->reg.sp, (unsigned long long)actual->reg.sp,
		expected->reg.flags.n, expected->reg.flags.z, expected->reg.flags.c, expected->reg.flags.v,
		actual->reg.flags.n, actual->reg.flags.z, actual->reg.flags.c, actual->reg.flags.v,
		(unsigned long long)expected->clock, (unsigned long long)actual->clock, (int)expected->err, (int)actual->err);
	for (i = 0U; i < 31U; i++) {
		if (expected->reg.x[i] != actual->reg.x[i]) {
			fprintf(stderr, "  x%u %llx/%llx\n", i, (unsigned long long)expected->reg.x[i], (unsigned long long)actual->reg.x[i]);
		}
	}
	for (i = 0U; i < sizeof(*expected); i++) {
		if (a[i] != b[i]) {
			fprintf(stderr, "  first different byte of the outcome: %u\n", i);
			break;
		}
	}
}

/* From one state: the interpreter once, the JIT four times; the result is whether they did the same. */
static std_bool compare(uint32 number, const CpuRegisterType *reg, uint32 clocks)
{
	static Outcome expected;
	static Outcome actual;
	uint32 i;

	set_up(reg);
	record(&expected, interpret(clocks));
	for (i = 1U; i <= 4U; i++) {
		set_up(reg);
		record(&actual, (i <= 3U) ? run_jit(clocks) : run_jit_in_order(clocks));
		if (memcmp(&expected, &actual, sizeof(expected)) != 0) {
			fprintf(stderr, "program %u, run %u with the JIT: %u clocks from pc %llx (interpreter/JIT)\n", number, i, clocks,
				(unsigned long long)reg->pc);
			print_difference(&expected, &actual);
			return FALSE;
		}
	}
	return TRUE;
}

/* One program; with translation on it runs at both of its virtual addresses. */
static std_bool run_program(uint32 number, const CpuRegisterType *reset)
{
	CpuRegisterType reg = *reset;
	uint32 clocks = 1U + random_below(CLOCKS_MAX);
	uint32 insn;
	uint32 i;

	for (i = 0U; i < CODE_WORDS; i++) {
		insn = random_instruction();
		memcpy(&initial_memory[CODE + (4U * i)], &insn, 4U);
	}
	for (i = 0U; i < 31U; i++) {
		reg.x[i] = random_register();
	}
	for (i = 0U; i < 32U; i++) {
		reg.v[i].part[0] = random64();
		reg.v[i].part[1] = random64();
	}
	reg.system[A64_SYSREG_CPACR_EL1] = 3U << 20U;
	reg.system[A64_SYSREG_CPTR_EL2] = 0U;
	reg.sp = DATA + 0x1000U + (16U * random_below(0x100U));
	reg.flags.n = (uint8)random_below(2U);
	reg.flags.z = (uint8)random_below(2U);
	reg.flags.c = (uint8)random_below(2U);
	reg.flags.v = (uint8)random_below(2U);
	reg.pc = CODE + (4U * random_below(CODE_WORDS));
	batch_max = (random_below(2U) == 0U) ? CLOCKS_MAX : (1U + random_below(CLOCKS_MAX));
	reg.system[A64_SYSREG_VBAR_EL2] = VECTORS;
	reg.system[A64_SYSREG_VBAR_EL1] = VECTORS;
	reg.system[A64_SYSREG_SCTLR_EL1] |= random_below(16U) << 1U;	/* A, C, SA, SA0 */
	reg.system[A64_SYSREG_SCTLR_EL2] |= random_below(8U) << 1U;
	if (random_below(16U) == 0U) {
		reg.sp += 8U;
	}
	if (random_below(4U) == 0U) {
		if (!compare(number, &reg, clocks)) {
			return FALSE;
		}
		reg.pstate.il = 1U;	/* the blocks are there now, but an Illegal Execution state comes first */
		return compare(number, &reg, clocks);
	}
	reg.system[A64_SYSREG_MAIR_EL2] = 0xFFU;	/* memory of the normal kind */
	reg.system[A64_SYSREG_TCR_EL2] = 25U;		/* T0SZ: 39 bits of address, 4 KiB pages */
	if (random_below(2U) == 0U) {
		reg.system[A64_SYSREG_TCR_EL2] |= A64_TCR_EL2_TBI;
	}
	reg.system[A64_SYSREG_TTBR0_EL2] = TABLES;
	reg.system[A64_SYSREG_SCTLR_EL2] |= A64_SCTLR_M;
	reg.system[A64_SYSREG_MAIR_EL1] = 0xFFU;
	reg.system[A64_SYSREG_TCR_EL1] = 25U | A64_TCR_EPD1;
	if (random_below(2U) == 0U) {
		reg.system[A64_SYSREG_TCR_EL1] |= A64_TCR_TBI0;
	}
	reg.system[A64_SYSREG_TTBR0_EL1] = TABLES;
	reg.system[A64_SYSREG_SCTLR_EL1] |= A64_SCTLR_M;
	if (random_below(8U) == 0U) {	/* a virtual interrupt that waits for its mask to go */
		reg.system[A64_SYSREG_HCR_EL2] |= A64_HCR_VI | A64_HCR_IMO;
	}
	if (random_below(3U) != 0U) {	/* the same code at EL1, then at EL0 */
		reg.pstate.el = 1U;
		if (!compare(number, &reg, clocks)) {
			return FALSE;
		}
		reg.pstate.el = 0U;
		reg.pstate.sp = 0U;
	}
	if (!compare(number, &reg, clocks)) {
		return FALSE;
	}
	reg.pc += ALIAS;
	return compare(number, &reg, clocks);
}

static void write_descriptor(uint32 table, uint32 index, uint64 value)
{
	memcpy(&initial_memory[TABLES + (table * ARMV8A_PAGE_SIZE) + (8U * index)], &value, 8U);
}

/* ------------------------------------------------------------------ */
/* Scenarios: what the blocks were made for changes */

#define FUNCTION_ADDRESS 0xB000U	/* the page that changes; the code of the scenarios branches there */
#define FUNCTION_1 0x9000U		/* the two functions in the physical memory */
#define FUNCTION_2 0xA000U
#define SPACE_2 0x3000U			/* the tables of the second address space */
#define SPACE_2_LEVEL_2 0xB000U
#define SPACE_2_LEVEL_3 0xC000U
#define ASID(n) ((uint64)(n) << 48U)
#define SCENARIO_CLOCKS 3000U

static const uint32 function_1[] = { 0x91000421U, 0xD65F03C0U };	/* ADD X1, X1, #1; RET */
static const uint32 function_2[] = { 0x91019021U, 0xD65F03C0U };	/* ADD X1, X1, #100; RET */

/* The page of the function gets another translation between two calls, direct and through X2. */
static const uint32 remap_code[] = {
	0x94002800U,	/* loop: BL FUNCTION_ADDRESS */
	0xD63F0040U,	/* BLR X2 */
	0xF9000083U,	/* STR X3, [X4] */
	0xD5033A9FU,	/* DSB ISHST */
	0xD5088725U,	/* TLBI VAE1, X5 */
	0xD5033B9FU,	/* DSB ISH */
	0xD5033FDFU,	/* ISB */
	0x940027F9U,	/* BL FUNCTION_ADDRESS */
	0xD63F0040U,	/* BLR X2 */
	0xCA060063U,	/* EOR X3, X3, X6 */
	0xF10004E7U,	/* SUBS X7, X7, #1 */
	0x54FFFEA1U,	/* B.NE loop */
	0x14000000U,	/* B . */
};

/* Two address spaces in turn; the system call changes from one to the other. */
static const uint32 spaces_code[] = {
	0x94002800U,	/* loop: BL FUNCTION_ADDRESS */
	0xD4000001U,	/* SVC #0 */
	0xF10004E7U,	/* SUBS X7, X7, #1 */
	0x54FFFFA1U,	/* B.NE loop */
	0x14000000U,	/* B . */
};

/* With X14, every fourth call gives the page at X4 another translation: X7 says in which space. */
static const uint32 spaces_handler[] = {
	0xD518200AU,	/* MSR TTBR0_EL1, X10 */
	0xD5033FDFU,	/* ISB */
	0xCA0B014AU,	/* EOR X10, X10, X11 */
	0xB400012EU,	/* CBZ X14, out */
	0xF24004FFU,	/* TST X7, #3 */
	0x540000E1U,	/* B.NE out */
	0xF9000083U,	/* STR X3, [X4] */
	0xD5033A9FU,	/* DSB ISHST */
	0xD5088725U,	/* TLBI VAE1, X5 */
	0xD5033B9FU,	/* DSB ISH */
	0xD5033FDFU,	/* ISB */
	0xCA060063U,	/* EOR X3, X3, X6 */
	0xD69F03E0U,	/* out: ERET */
};

#define TLBI_IN_HANDLER 8U
#define TLBI_ASIDE1_X5 0xD5088745U

/* The same function at EL1 and at EL0, where its MRS is undefined */
static const uint32 levels_code[] = {
	0xD63F0040U,	/* loop: BLR X2 */
	0xD518401FU,	/* MSR SPSR_EL1, XZR */
	0xD518402CU,	/* MSR ELR_EL1, X12 */
	0xD69F03E0U,	/* ERET */
	0xD63F0040U,	/* X12: BLR X2 */
	0xD4000001U,	/* SVC #0 */
	0xF10004E7U,	/* X14: SUBS X7, X7, #1 */
	0x54FFFF21U,	/* B.NE loop */
	0x14000000U,	/* B . */
};

/* The system call goes back to EL1, any other exception to the next instruction. */
static const uint32 levels_handler[] = {
	0xD538520FU,	/* MRS X15, ESR_EL1 */
	0xD35AFDEFU,	/* LSR X15, X15, #26 */
	0xF10055FFU,	/* CMP X15, #0x15 */
	0x540000C0U,	/* B.EQ call */
	0xD538402FU,	/* MRS X15, ELR_EL1 */
	0x910011EFU,	/* ADD X15, X15, #4 */
	0xD518402FU,	/* MSR ELR_EL1, X15 */
	0x91000421U,	/* ADD X1, X1, #1 */
	0xD69F03E0U,	/* ERET */
	0xD518400DU,	/* call: MSR SPSR_EL1, X13 */
	0xD518402EU,	/* MSR ELR_EL1, X14 */
	0xD69F03E0U,	/* ERET */
};

static const uint32 levels_function[] = { 0xD538D089U, 0xD65F03C0U };	/* MRS X9, TPIDR_EL1; RET */

/* Code that is written: in the block that writes, and in another page */
static const uint32 patch_code[] = {
	0xB9000083U,	/* loop: STR W3, [X4] */
	0xB90000A3U,	/* STR W3, [X5] */
	0xD50B7B24U,	/* DC CVAU, X4 */
	0xD5033B9FU,	/* DSB ISH */
	0xD50B7524U,	/* IC IVAU, X4 */
	0xD5033B9FU,	/* DSB ISH */
	0xD5033FDFU,	/* ISB */
	0x91000421U,	/* ADD X1, X1, #1: X4 */
	0xD63F0040U,	/* BLR X2: X5 is the function's ADD */
	0x4A060063U,	/* EOR W3, W3, W6 */
	0xF10004E7U,	/* SUBS X7, X7, #1 */
	0x54FFFEA1U,	/* B.NE loop */
	0x14000000U,	/* B . */
};

static void write_code(uint32 address, const uint32 *code, uint32 size)
{
	memcpy(&initial_memory[address], code, size);
}

/* A page of code: readable for all, writable for nobody, of one ASID */
static uint64 function_descriptor(uint32 physical)
{
	return physical | 0x300U | A64_DESC_AF | A64_DESC_AP1 | A64_DESC_AP2 | A64_DESC_NG | A64_DESC_TABLE | A64_DESC_VALID;
}

/* The second space is the first one with the other function. */
static void make_spaces(void)
{
	uint64 descriptor;

	descriptor = function_descriptor(FUNCTION_1);
	write_descriptor(2U, FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT, descriptor);
	memset(&initial_memory[SPACE_2], 0, ARMV8A_PAGE_SIZE);
	memset(&initial_memory[SPACE_2_LEVEL_2], 0, ARMV8A_PAGE_SIZE);
	descriptor = SPACE_2_LEVEL_2 | 3U;
	memcpy(&initial_memory[SPACE_2], &descriptor, 8U);
	descriptor = SPACE_2_LEVEL_3 | 3U;
	memcpy(&initial_memory[SPACE_2_LEVEL_2], &descriptor, 8U);
	memcpy(&initial_memory[SPACE_2_LEVEL_3], &initial_memory[TABLES + (2U * ARMV8A_PAGE_SIZE)], ARMV8A_PAGE_SIZE);
	descriptor = function_descriptor(FUNCTION_2);
	memcpy(&initial_memory[SPACE_2_LEVEL_3 + (8U * (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT))], &descriptor, 8U);
}

/* A scenario, which counts X7 down to 0, with batches of all the clocks, and with short ones that end anywhere */
static uint32 run_scenario(const char *name, const CpuRegisterType *reg)
{
	uint32 failures = 0U;

	for (batch_max = SCENARIO_CLOCKS; batch_max > 0U; batch_max = (batch_max == SCENARIO_CLOCKS) ? 40U : (batch_max - 1U)) {
		if (!compare(batch_max, reg, SCENARIO_CLOCKS)) {
			fprintf(stderr, "scenario %s, with batches of %u clocks at EL%u\n", name, batch_max, reg->pstate.el);
			failures++;
		}
		if (virtual_cpu.cores[0].core.reg.x[7] != 0U) {
			fprintf(stderr, "scenario %s at EL%u did not come to its end\n", name, reg->pstate.el);
			failures++;
		}
	}
	return failures;
}

static uint32 run_at_both_levels(const char *name, const CpuRegisterType *reg)
{
	CpuRegisterType at_el0 = *reg;

	at_el0.pstate.el = 0U;
	at_el0.pstate.sp = 0U;	/* else a return to this state is illegal */
	return run_scenario(name, reg) + run_scenario(name, &at_el0);
}

static uint32 run_scenarios(const CpuRegisterType *reset)
{
	static const uint32 aside1 = TLBI_ASIDE1_X5;
	uint64 descriptor;
	static uint8 saved[RAM_SIZE];
	CpuRegisterType reg = *reset;
	uint32 failures = 0U;

	memcpy(saved, initial_memory, RAM_SIZE);
	write_code(FUNCTION_1, function_1, sizeof(function_1));
	write_code(FUNCTION_2, function_2, sizeof(function_2));
	reg.pc = CODE;
	reg.system[A64_SYSREG_VBAR_EL1] = VECTORS;
	reg.system[A64_SYSREG_VBAR_EL2] = VECTORS;
	reg.x[7] = 60U;

	/* at EL2, without translation */
	write_code(CODE, patch_code, sizeof(patch_code));
	reg.x[2] = FUNCTION_1;
	reg.x[3] = function_2[0];
	reg.x[4] = CODE + 0x1CU;
	reg.x[5] = FUNCTION_1;
	reg.x[6] = function_1[0] ^ function_2[0];
	failures += run_scenario("patch", &reg);

	make_spaces();
	reg.system[A64_SYSREG_MAIR_EL1] = 0xFFU;
	reg.system[A64_SYSREG_TCR_EL1] = 25U | A64_TCR_EPD1;
	reg.system[A64_SYSREG_TTBR0_EL1] = TABLES | ASID(1U);
	reg.system[A64_SYSREG_SCTLR_EL1] |= A64_SCTLR_M;
	reg.pstate.el = 1U;
	write_code(CODE, remap_code, sizeof(remap_code));
	reg.x[2] = FUNCTION_ADDRESS;
	reg.x[3] = function_descriptor(FUNCTION_2);
	reg.x[4] = TABLES + (2U * ARMV8A_PAGE_SIZE) + (8U * (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT));
	reg.x[5] = (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT) | ASID(1U);
	reg.x[6] = FUNCTION_1 ^ FUNCTION_2;
	failures += run_scenario("remap", &reg);

	write_code(CODE, spaces_code, sizeof(spaces_code));
	write_code(VECTORS + 0x200U, spaces_handler, sizeof(spaces_handler));
	write_code(VECTORS + 0x400U, spaces_handler, sizeof(spaces_handler));
	reg.x[3] = function_descriptor(FUNCTION_1);
	reg.x[4] = SPACE_2_LEVEL_3 + (8U * (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT));
	reg.x[5] = (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT) | ASID(2U);
	reg.x[10] = SPACE_2 | ASID(2U);
	reg.x[11] = (SPACE_2 | ASID(2U)) ^ (TABLES | ASID(1U));
	reg.x[14] = 0U;
	failures += run_at_both_levels("spaces", &reg);
	reg.x[14] = 1U;
	failures += run_at_both_levels("spaces, remap in the current one", &reg);
	reg.x[7] = 61U;
	failures += run_at_both_levels("spaces, remap in the other one", &reg);
	write_code(VECTORS + 0x200U + (4U * TLBI_IN_HANDLER), &aside1, sizeof(aside1));
	write_code(VECTORS + 0x400U + (4U * TLBI_IN_HANDLER), &aside1, sizeof(aside1));
	failures += run_at_both_levels("spaces, TLBI ASIDE1 for the other one", &reg);

	/* both spaces have the first one's tables, and the function's page is global */
	descriptor = (TABLES + ARMV8A_PAGE_SIZE) | 3U;
	memcpy(&initial_memory[SPACE_2], &descriptor, 8U);
	write_descriptor(2U, FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT, function_descriptor(FUNCTION_1) & ~(uint64)A64_DESC_NG);
	write_code(VECTORS + 0x200U, spaces_handler, sizeof(spaces_handler));
	write_code(VECTORS + 0x400U, spaces_handler, sizeof(spaces_handler));
	reg.x[3] = function_descriptor(FUNCTION_2) & ~(uint64)A64_DESC_NG;
	reg.x[4] = TABLES + (2U * ARMV8A_PAGE_SIZE) + (8U * (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT));
	failures += run_at_both_levels("spaces, a global page", &reg);
	reg.x[7] = 60U;
	failures += run_at_both_levels("spaces, a global page", &reg);

	write_code(CODE, levels_code, sizeof(levels_code));
	write_code(FUNCTION_1, levels_function, sizeof(levels_function));
	write_code(VECTORS + 0x400U, levels_handler, sizeof(levels_handler));
	reg.x[12] = CODE + 0x10U;
	reg.x[13] = 5U;		/* EL1h */
	reg.x[14] = CODE + 0x18U;
	reg.pstate.el = 1U;
	failures += run_scenario("levels", &reg);
	memcpy(initial_memory, saved, RAM_SIZE);
	return failures;
}

/* One instruction as on the first of two cores, which may go on up to the limit */
static CpuBatchEndType run_one(uint32 insn, uint64 limit, uint64 *executed)
{
	CpuBatchEndType end = CpuBatchEnd_CLOCKS;

	memcpy(&memory[CODE], &insn, 4U);
	a64_jit_memory_written(CODE, 4U);
	virtual_cpu.cores[0].core.reg.pc = CODE;
	*executed = 0U;
	if (cpu_supply_clocks_in_order(0U, 1U, limit, &test_clock, executed, &end) != STD_E_OK) {
		return (CpuBatchEndType)-1;
	}
	return end;
}

static uint32 check(std_bool condition, const char *what)
{
	if (!condition) {
		fprintf(stderr, "two cores: %s\n", what);
	}
	return condition ? 0U : 1U;
}

/* How a core's batch ends, and what it does to the other core */
static uint32 run_two_cores(const CpuRegisterType *reset)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	TargetCoreType *other = &virtual_cpu.cores[1].core;
	uint64 never = ~(uint64)0U;
	uint32 failures = 0U;
	uint64 executed;
	uint64 half;

	core_num = 2;
	cpu_init();
	set_up(reset);
	core->event = FALSE;
	other->event = FALSE;
	failures += check(run_one(0xD503205FU, never, &executed) == CpuBatchEnd_WAIT, "WFE without an event waits");
	failures += check(executed == 1U, "WFE is done");
	failures += check(run_one(0xD503209FU, never, &executed) == CpuBatchEnd_CLOCKS, "SEV does not end the batch");
	failures += check(core->event && other->event, "SEV reaches both");
	failures += check(run_one(0xD503205FU, never, &executed) == CpuBatchEnd_CLOCKS, "WFE with an event does not wait");
	failures += check(!core->event && other->event, "WFE takes its own event only");
	failures += check(run_one(0xD53BE040U, test_clock, &executed) == CpuBatchEnd_ORDER, "MRS CNTVCT_EL0 needs the order");
	failures += check((executed == 0U) && (core->reg.pc == CODE), "MRS CNTVCT_EL0 has not run");
	failures += check(run_one(0xD53BE040U, test_clock + 1U, &executed) == CpuBatchEnd_CLOCKS, "MRS CNTVCT_EL0 in its turn");
	failures += check((executed == 1U) && (core->reg.pc == (CODE + 4U)), "MRS CNTVCT_EL0 has run");
	core->reg.x[1] = DEVICE;
	failures += check(run_one(0xB9000020U, test_clock, &executed) == CpuBatchEnd_ORDER, "STR to a device needs the order");
	failures += check(run_one(0xB9000020U, never, &executed) == CpuBatchEnd_DEVICE, "STR to a device ends the batch");
	core->reg.x[1] = DATA;
	(void)run_one(0xC87F0C22U, never, &executed);	/* LDXP X2, X3, [X1] */
	failures += check(run_one(0xC8240C22U, never, &executed) == CpuBatchEnd_CLOCKS, "STXP W4, X2, X3, [X1]");
	failures += check(core->reg.x[4] == 0U, "STXP passes");
	(void)run_one(0xC87F0C22U, never, &executed);
	memcpy(&half, &memory[DATA + 8U], 8U);
	half ^= 1ULL << 63U;
	memcpy(&memory[DATA + 8U], &half, 8U);		/* the other core */
	(void)run_one(0xC8240C22U, never, &executed);
	failures += check(core->reg.x[4] == 1U, "STXP fails when the end of the pair has changed");
	core_num = 1;
	return failures;
}

/* ------------------------------------------------------------------ */
/* A64 SIMD */

typedef enum {
	SIMD_LOGICAL, SIMD_INTEGER, SIMD_SHIFT, SIMD_ZERO, SIMD_EXT,
	SIMD_DUP, SIMD_COPY, SIMD_INS, SIMD_SMOV_W, SIMD_SMOV_X, SIMD_UMOV_W, SIMD_UMOV_X,
	SIMD_REGISTER, SIMD_FP_IMM, SIMD_IMM_LSL32, SIMD_IMM_LSL16, SIMD_IMM_MSL, SIMD_IMM, SIMD_IMM_FIXED,
} SimdForm;

static const struct {
	uint32 id;
	uint32 base;
	SimdForm form;
} simd[] = {
	{ A64_AND_asimdsame_only, 0x0E201C00U, SIMD_LOGICAL },
	{ A64_BIC_asimdsame_only, 0x0E601C00U, SIMD_LOGICAL },
	{ A64_ORR_asimdsame_only, 0x0EA01C00U, SIMD_LOGICAL },
	{ A64_ORN_asimdsame_only, 0x0EE01C00U, SIMD_LOGICAL },
	{ A64_EOR_asimdsame_only, 0x2E201C00U, SIMD_LOGICAL },
	{ A64_BSL_asimdsame_only, 0x2E601C00U, SIMD_LOGICAL },
	{ A64_BIT_asimdsame_only, 0x2EA01C00U, SIMD_LOGICAL },
	{ A64_BIF_asimdsame_only, 0x2EE01C00U, SIMD_LOGICAL },
	{ A64_ADD_asimdsame_only, 0x0E208400U, SIMD_INTEGER },
	{ A64_SUB_asimdsame_only, 0x2E208400U, SIMD_INTEGER },
	{ A64_ADD_asisdsame_only, 0x5EE08400U, SIMD_INTEGER },
	{ A64_SUB_asisdsame_only, 0x7EE08400U, SIMD_INTEGER },
	{ A64_SHL_asimdshf_R, 0x0F005400U, SIMD_SHIFT },
	{ A64_SLI_asimdshf_R, 0x2F005400U, SIMD_SHIFT },
	{ A64_USHR_asimdshf_R, 0x2F000400U, SIMD_SHIFT },
	{ A64_USRA_asimdshf_R, 0x2F001400U, SIMD_SHIFT },
	{ A64_SRI_asimdshf_R, 0x2F004400U, SIMD_SHIFT },
	{ A64_SHL_asisdshf_R, 0x5F005400U, SIMD_SHIFT },
	{ A64_SLI_asisdshf_R, 0x7F005400U, SIMD_SHIFT },
	{ A64_USHR_asisdshf_R, 0x7F000400U, SIMD_SHIFT },
	{ A64_USRA_asisdshf_R, 0x7F001400U, SIMD_SHIFT },
	{ A64_SRI_asisdshf_R, 0x7F004400U, SIMD_SHIFT },
	{ A64_EXT_asimdext_only, 0x2E000000U, SIMD_EXT },
	{ A64_DUP_asisdone_only, 0x5E000400U, SIMD_COPY },
	{ A64_DUP_asimdins_DV_v, 0x0E000400U, SIMD_DUP },
	{ A64_DUP_asimdins_DR_r, 0x0E000C00U, SIMD_DUP },
	{ A64_INS_asimdins_IR_r, 0x4E001C00U, SIMD_COPY },
	{ A64_INS_asimdins_IV_v, 0x6E000400U, SIMD_INS },
	{ A64_SMOV_asimdins_W_w, 0x0E002C00U, SIMD_SMOV_W },
	{ A64_SMOV_asimdins_X_x, 0x4E002C00U, SIMD_SMOV_X },
	{ A64_UMOV_asimdins_W_w, 0x0E003C00U, SIMD_UMOV_W },
	{ A64_UMOV_asimdins_X_x, 0x4E083C00U, SIMD_UMOV_X },
	{ A64_FMOV_32S_float2int, 0x1E260000U, SIMD_REGISTER },
	{ A64_FMOV_S32_float2int, 0x1E270000U, SIMD_REGISTER },
	{ A64_FMOV_64D_float2int, 0x9E660000U, SIMD_REGISTER },
	{ A64_FMOV_D64_float2int, 0x9E670000U, SIMD_REGISTER },
	{ A64_FMOV_64VX_float2int, 0x9EAE0000U, SIMD_REGISTER },
	{ A64_FMOV_V64I_float2int, 0x9EAF0000U, SIMD_REGISTER },
	{ A64_FMOV_S_floatdp1, 0x1E204000U, SIMD_REGISTER },
	{ A64_FMOV_S_floatimm, 0x1E201000U, SIMD_FP_IMM },
	{ A64_FMOV_D_floatdp1, 0x1E604000U, SIMD_REGISTER },
	{ A64_FMOV_D_floatimm, 0x1E601000U, SIMD_FP_IMM },
	{ A64_MOVI_asimdimm_L_sl, 0x0F000400U, SIMD_IMM_LSL32 },
	{ A64_MOVI_asimdimm_L_hl, 0x0F008400U, SIMD_IMM_LSL16 },
	{ A64_MOVI_asimdimm_M_sm, 0x0F00C400U, SIMD_IMM_MSL },
	{ A64_MOVI_asimdimm_N_b, 0x0F00E400U, SIMD_IMM },
	{ A64_MOVI_asimdimm_D_ds, 0x2F00E400U, SIMD_IMM_FIXED },
	{ A64_MOVI_asimdimm_D2_d, 0x6F00E400U, SIMD_IMM_FIXED },
	{ A64_MVNI_asimdimm_L_sl, 0x2F000400U, SIMD_IMM_LSL32 },
	{ A64_MVNI_asimdimm_L_hl, 0x2F008400U, SIMD_IMM_LSL16 },
	{ A64_MVNI_asimdimm_M_sm, 0x2F00C400U, SIMD_IMM_MSL },
	{ A64_ORR_asimdimm_L_sl, 0x0F001400U, SIMD_IMM_LSL32 },
	{ A64_ORR_asimdimm_L_hl, 0x0F009400U, SIMD_IMM_LSL16 },
	{ A64_BIC_asimdimm_L_sl, 0x2F001400U, SIMD_IMM_LSL32 },
	{ A64_BIC_asimdimm_L_hl, 0x2F009400U, SIMD_IMM_LSL16 },
	{ A64_FMOV_asimdimm_S_s, 0x0F00F400U, SIMD_IMM },
	{ A64_FMOV_asimdimm_D2_d, 0x6F00F400U, SIMD_IMM_FIXED },
	{ A64_CMEQ_asimdsame_only, 0x2E208C00U, SIMD_INTEGER },
	{ A64_CMEQ_asisdsame_only, 0x7EE08C00U, SIMD_INTEGER },
	{ A64_CMHS_asimdsame_only, 0x2E203C00U, SIMD_INTEGER },
	{ A64_CMHS_asisdsame_only, 0x7EE03C00U, SIMD_INTEGER },
	{ A64_CMHI_asimdsame_only, 0x2E203400U, SIMD_INTEGER },
	{ A64_CMHI_asisdsame_only, 0x7EE03400U, SIMD_INTEGER },
	{ A64_CMGE_asimdsame_only, 0x0E203C00U, SIMD_INTEGER },
	{ A64_CMGE_asisdsame_only, 0x5EE03C00U, SIMD_INTEGER },
	{ A64_CMGT_asimdsame_only, 0x0E203400U, SIMD_INTEGER },
	{ A64_CMGT_asisdsame_only, 0x5EE03400U, SIMD_INTEGER },
	{ A64_CMTST_asimdsame_only, 0x0E208C00U, SIMD_INTEGER },
	{ A64_CMTST_asisdsame_only, 0x5EE08C00U, SIMD_INTEGER },
	{ A64_CMEQ_asimdmisc_Z, 0x0E209800U, SIMD_ZERO },
	{ A64_CMEQ_asisdmisc_Z, 0x5EE09800U, SIMD_ZERO },
	{ A64_CMGE_asimdmisc_Z, 0x2E208800U, SIMD_ZERO },
	{ A64_CMGE_asisdmisc_Z, 0x7EE08800U, SIMD_ZERO },
	{ A64_CMGT_asimdmisc_Z, 0x0E208800U, SIMD_ZERO },
	{ A64_CMGT_asisdmisc_Z, 0x5EE08800U, SIMD_ZERO },
	{ A64_CMLE_asimdmisc_Z, 0x2E209800U, SIMD_ZERO },
	{ A64_CMLE_asisdmisc_Z, 0x7EE09800U, SIMD_ZERO },
	{ A64_CMLT_asimdmisc_Z, 0x0E20A800U, SIMD_ZERO },
	{ A64_CMLT_asisdmisc_Z, 0x5EE0A800U, SIMD_ZERO },
};

/* Visit each arrangement and index with all four alias patterns. For
 * INS, advance the source index independently of the destination. */
static uint32 simd_copy_fields(SimdForm form, uint32 number)
{
	uint32 sizes = (form == SIMD_SMOV_W) ? 2U : 4U;
	uint32 size;
	uint32 index;
	uint32 fields;

	if ((form == SIMD_SMOV_X) || (form == SIMD_UMOV_W)) {
		sizes = 3U;
	}
	size = (form == SIMD_UMOV_X) ? 3U : number % sizes;
	index = (number / sizes) % (16U >> size);
	fields = ((2U * index + 1U) << size) << 16U;
	if (form == SIMD_INS) {
		uint32 source = (index + number / (16U * sizes)) % (16U >> size);

		fields |= source << (11U + size);
	}
	return fields;
}

static uint32 simd_instruction(uint32 index, uint32 number)
{
	uint32 base = simd[index].base;
	SimdForm form = simd[index].form;
	std_bool scalar = (base & (1U << 28U)) != 0U;
	uint32 arrangements = scalar ? 1U : (form == SIMD_LOGICAL ? 2U : 7U);
	uint32 step = number / 4U;
	uint32 arrangement = step % arrangements;
	uint32 size = scalar ? 3U : arrangement / 2U;
	uint32 Q = (arrangement & 1U) || (size == 3U);
	uint32 d = (number % 32U == 0U) ? A64_REG_ZR : random_below(32U);
	uint32 n = (number & 1U) ? d : random_below(32U);
	uint32 m = (number & 2U) ? d : random_below(32U);
	uint32 fields = 0U;

	if (number % 32U == 0U) {
		n = A64_REG_ZR;
	}
	switch (form) {
	case SIMD_SHIFT: {
		uint32 bits = 8U << size;
		uint32 offset = (step / arrangements) % bits;

		fields = (bits + offset) << 16U;
		break;
	}
	case SIMD_INTEGER:
	case SIMD_ZERO:
		fields = size << 22U;
		if (form == SIMD_INTEGER) {
			fields |= m << 16U;
		}
		break;
	case SIMD_LOGICAL:
		fields = m << 16U;
		break;
	case SIMD_EXT:
		/* Eight positions for 8B, then sixteen for 16B. */
		Q = (step % 24U) >= 8U;
		fields = (m << 16U) | (((step % 24U) - 8U * Q) << 11U);
		break;
	case SIMD_DUP:
		fields = simd_copy_fields(form, step / 2U);
		Q = (step & 1U) || (((step / 2U) % 4U) == 3U);
		break;
	case SIMD_COPY:
	case SIMD_INS:
	case SIMD_SMOV_W:
	case SIMD_SMOV_X:
	case SIMD_UMOV_W:
	case SIMD_UMOV_X:
		fields = simd_copy_fields(form, step);
		Q = 0U;
		break;
	case SIMD_REGISTER:
		Q = 0U;
		break;
	case SIMD_FP_IMM:
		Q = 0U;
		fields = (number & 255U) << 13U;
		n = 0U;
		break;
	case SIMD_IMM_LSL32:
	case SIMD_IMM_LSL16:
	case SIMD_IMM_MSL:
	case SIMD_IMM:
	case SIMD_IMM_FIXED:
		/* Sweep imm8 for each Q and each permitted shift in cmode. */
		Q = (form != SIMD_IMM_FIXED) && ((number >> 8U) & 1U);
		fields = ((number & 0xE0U) << 11U) | ((number & 31U) << 5U);
		if (form == SIMD_IMM_LSL32) {
			fields |= ((number >> 9U) & 3U) << 13U;
		}
		else if (form == SIMD_IMM_LSL16) {
			fields |= ((number >> 9U) & 1U) << 13U;
		}
		else if (form == SIMD_IMM_MSL) {
			fields |= ((number >> 9U) & 1U) << 12U;
		}
		n = 0U;
		break;
	}
	return base | (Q << 30U) | fields | (n << 5U) | d;
}

static void simd_registers(CpuRegisterType *reg, uint32 number, uint32 insn, SimdForm form)
{
	static const uint64 edges[] = {
		0U, 1U, ~0ULL, 0x0101010101010101ULL, 0x7F7F7F7F7F7F7F7FULL, 0x8080808080808080ULL,
		0x7FFF7FFF7FFF7FFFULL, 0x8000800080008000ULL, 0x7FFFFFFF7FFFFFFFULL, 0x8000000080000000ULL,
		0x7FFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0xAAAAAAAAAAAAAAAAULL, 0x5555555555555555ULL,
	};
	uint32 i;
	uint32 j;

	for (i = 0U; i < 32U; i++) {
		if (i < A64_REG_ZR) {
			reg->x[i] = random64();
		}
		for (j = 0U; j < 2U; j++) {
			reg->v[i].part[j] = (number % 4U == 0U) ? edges[random_below(sizeof(edges) / sizeof(edges[0]))] : random64();
		}
	}
	if ((form == SIMD_INTEGER) || (form == SIMD_ZERO)) {
		uint32 bits = 8U << ((insn >> 22U) & 3U);
		uint64 sign = 1ULL << (bits - 1U);
		uint64 mask = A64Ones(bits);
		uint64 lanes[] = { 0U, sign - 1U, sign, mask, 1U };
		uint32 n = (insn >> 5U) & 31U;
		uint32 m = (insn >> 16U) & 31U;

		for (j = 0U; j < 2U; j++) {
			for (i = 0U; i < 64U; i += bits) {
				uint64 a = lanes[random_below(5U)];
				uint64 b = lanes[random_below(5U)];

				if (random_below(2U) == 0U) {
					reg->v[n].part[j] = (reg->v[n].part[j] & ~(mask << i)) | (a << i);
					if (form == SIMD_INTEGER) {
						reg->v[m].part[j] = (reg->v[m].part[j] & ~(mask << i)) | (b << i);
					}
				}
				if ((form == SIMD_INTEGER) && (random_below(4U) == 0U)) {
					reg->v[m].part[j] = (reg->v[m].part[j] & ~(mask << i)) | (reg->v[n].part[j] & (mask << i));
				}
			}
		}
	}
	reg->system[A64_SYSREG_FPSR] = random64();
}

/* An executor call (or an interpreter fallback) sets next_pc. The two
 * native instructions in this block only set reg.pc on leaving it. */
static const Outcome *simd_compare(const CpuRegisterType *reg, uint32 id, uint32 insn, uint64 warm, uint32 clocks)
{
	static Outcome expected;
	static Outcome actual;
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	/* ADD; SIMD; BRK, with an extra ADD for a store into the block. */
	const uint32 code[] = { 0x91000400U, insn, (clocks == 2U) ? 0xD4200000U : 0x91000400U, 0xD4200000U };
	uint64 executed = 0U;
	uint64 value;

	if (a64_decode(insn) != id) {
		fprintf(stderr, "%08x did not decode as %s\n", insn, a64_decode_names[id]);
		return NULL;
	}
	write_code(CODE, code, (clocks + 1U) * sizeof(uint32));
	set_up(reg);
	record(&expected, interpret(clocks));
	set_up(reg);
	if ((warm != 0U) && (armv8a_memory_read(core, warm, 1U, A64AccessType_NORMAL, &value) != STD_E_OK)) {
		fprintf(stderr, "could not prime the TLB at %llx\n", (unsigned long long)warm);
		return NULL;
	}
	core->next_pc = ~0ULL;
	record(&actual, cpu_supply_clocks(0U, clocks, &test_clock, &executed));
	if ((executed != clocks) || (actual.err != STD_E_OK) || (memcmp(&expected, &actual, sizeof(expected)) != 0)) {
		fprintf(stderr, "%s %08x at EL%u (interpreter/JIT)\n", a64_decode_names[id], insn, reg->pstate.el);
		print_difference(&expected, &actual);
		return NULL;
	}
	return &actual;
}

static std_bool simd_case(const CpuRegisterType *reg, uint32 id, uint32 insn, uint32 trap_el, uint64 warm)
{
	const Outcome *actual = simd_compare(reg, id, insn, warm, 2U);
	TargetCoreType *core = &virtual_cpu.cores[0].core;

	if (actual == NULL) {
		return FALSE;
	}
	if (trap_el == 0U) {
		if (core->next_pc != ~0ULL) {
			fprintf(stderr, "%s %08x ran an executor\n", a64_decode_names[id], insn);
			return FALSE;
		}
	}
	else {
		uint32 elr = (trap_el == 1U) ? A64_SYSREG_ELR_EL1 : A64_SYSREG_ELR_EL2;
		uint32 esr = (trap_el == 1U) ? A64_SYSREG_ESR_EL1 : A64_SYSREG_ESR_EL2;
		uint32 ec = (reg->system[A64_SYSREG_HCR_EL2] & A64_HCR_TGE) ? A64_EC_UNKNOWN : A64_EC_FP_ACCESS;

		if ((actual->reg.pstate.el != trap_el) || (actual->reg.system[elr] != CODE + 4U)
			|| ((actual->reg.system[esr] >> 26U) != ec) || (memcmp(actual->reg.v, reg->v, sizeof(reg->v)) != 0)) {
			fprintf(stderr, "%s %08x: expected exception at %x to EL%u\n", a64_decode_names[id], insn, CODE + 4U, trap_el);
			return FALSE;
		}
	}
	return TRUE;
}

/* Change the controls under the same block, including FPEN=01 which
 * admits EL1 alone, and a trap routed by TGE ahead of CPTR_EL2.TFP. */
static std_bool simd_access(CpuRegisterType reg, uint32 id, uint32 insn, uint64 warm)
{
	uint32 el;
	uint32 fpen;

	for (el = 0U; el <= 2U; el++) {
		reg.pstate.el = (uint8)el;
		reg.pstate.sp = (el == 0U) ? 0U : 1U;
		reg.system[A64_SYSREG_HCR_EL2] = 0U;
		reg.system[A64_SYSREG_CPTR_EL2] = 0U;
		for (fpen = 0U; fpen <= 3U; fpen++) {
			std_bool enabled = (el == 2U) || (fpen == 3U) || ((el == 1U) && (fpen == 1U));

			reg.system[A64_SYSREG_CPACR_EL1] = fpen << 20U;
			if (!simd_case(&reg, id, insn, enabled ? 0U : 1U, warm)) {
				return FALSE;
			}
		}
		reg.system[A64_SYSREG_CPTR_EL2] = A64_CPTR_TFP;
		if (!simd_case(&reg, id, insn, 2U, warm)) {
			return FALSE;
		}
		if (el < 2U) {
			reg.system[A64_SYSREG_CPACR_EL1] = 0U;
			reg.system[A64_SYSREG_HCR_EL2] = A64_HCR_TGE;
			if (!simd_case(&reg, id, insn, 2U, warm)) {
				return FALSE;
			}
		}
	}
	return TRUE;
}

/* The fixed fields of each memory id. For structures, count is the
 * number of registers and the element width comes from the instruction. */
typedef enum {
	SIMD_POS, SIMD_PRE, SIMD_POST, SIMD_UNSCALED, SIMD_REG, SIMD_BL, SIMD_LIT,
	SIMD_PAIR, SIMD_PAIR_PRE, SIMD_PAIR_POST, SIMD_MULTIPLE, SIMD_REPLICATE,
} SimdMemoryForm;

typedef struct {
	uint32 id;
	uint32 base;
	SimdMemoryForm form;
	uint32 bytes;
	uint32 count;
} SimdMemory;

#define SIMD_SINGLE(op, unscaled, type, bits, width) \
	{ A64_##op##_##type##_ldst_pos, 0x3D000000U | bits, SIMD_POS, width, 1U }, \
	{ A64_##op##_##type##_ldst_immpre, 0x3C000C00U | bits, SIMD_PRE, width, 1U }, \
	{ A64_##op##_##type##_ldst_immpost, 0x3C000400U | bits, SIMD_POST, width, 1U }, \
	{ A64_##unscaled##_##type##_ldst_unscaled, 0x3C000000U | bits, SIMD_UNSCALED, width, 1U }, \
	{ A64_##op##_##type##_ldst_regoff, 0x3C200800U | bits, SIMD_REG, width, 1U }

#define SIMD_PAIRS(op, non_temporal, type, bits, width) \
	{ A64_##op##_##type##_ldstpair_off, 0x2D000000U | bits, SIMD_PAIR, width, 2U }, \
	{ A64_##op##_##type##_ldstpair_pre, 0x2D800000U | bits, SIMD_PAIR_PRE, width, 2U }, \
	{ A64_##op##_##type##_ldstpair_post, 0x2C800000U | bits, SIMD_PAIR_POST, width, 2U }, \
	{ A64_##non_temporal##_##type##_ldstnapair_offs, 0x2C000000U | bits, SIMD_PAIR, width, 2U }

#define SIMD_STRUCTURES(op, n, bits) \
	{ A64_##op##_asisdlse_R##n##_##n##v, 0x0C000000U | bits, SIMD_MULTIPLE, 0U, n }, \
	{ A64_##op##_asisdlsep_I##n##_i##n, 0x0C9F0000U | bits, SIMD_MULTIPLE, 0U, n }, \
	{ A64_##op##_asisdlsep_R##n##_r##n, 0x0C800000U | bits, SIMD_MULTIPLE, 0U, n }

static const SimdMemory simd_memory[] = {
	SIMD_SINGLE(STR, STUR, B, 0x00000000U, 1U),
	SIMD_SINGLE(STR, STUR, H, 0x40000000U, 2U),
	SIMD_SINGLE(STR, STUR, S, 0x80000000U, 4U),
	SIMD_SINGLE(STR, STUR, D, 0xC0000000U, 8U),
	SIMD_SINGLE(STR, STUR, Q, 0x00800000U, 16U),
	SIMD_SINGLE(LDR, LDUR, B, 0x00400000U, 1U),
	SIMD_SINGLE(LDR, LDUR, H, 0x40400000U, 2U),
	SIMD_SINGLE(LDR, LDUR, S, 0x80400000U, 4U),
	SIMD_SINGLE(LDR, LDUR, D, 0xC0400000U, 8U),
	SIMD_SINGLE(LDR, LDUR, Q, 0x00C00000U, 16U),
	{ A64_STR_BL_ldst_regoff, 0x3C206800U, SIMD_BL, 1U, 1U },
	{ A64_LDR_BL_ldst_regoff, 0x3C606800U, SIMD_BL, 1U, 1U },
	{ A64_LDR_S_loadlit, 0x1C000000U, SIMD_LIT, 4U, 1U },
	{ A64_LDR_D_loadlit, 0x5C000000U, SIMD_LIT, 8U, 1U },
	{ A64_LDR_Q_loadlit, 0x9C000000U, SIMD_LIT, 16U, 1U },
	SIMD_PAIRS(STP, STNP, S, 0x00000000U, 4U),
	SIMD_PAIRS(STP, STNP, D, 0x40000000U, 8U),
	SIMD_PAIRS(STP, STNP, Q, 0x80000000U, 16U),
	SIMD_PAIRS(LDP, LDNP, S, 0x00400000U, 4U),
	SIMD_PAIRS(LDP, LDNP, D, 0x40400000U, 8U),
	SIMD_PAIRS(LDP, LDNP, Q, 0x80400000U, 16U),
	SIMD_STRUCTURES(ST1, 1, 0x7000U),
	SIMD_STRUCTURES(ST1, 2, 0xA000U),
	SIMD_STRUCTURES(ST1, 3, 0x6000U),
	SIMD_STRUCTURES(ST1, 4, 0x2000U),
	SIMD_STRUCTURES(LD1, 1, 0x407000U),
	SIMD_STRUCTURES(LD1, 2, 0x40A000U),
	SIMD_STRUCTURES(LD1, 3, 0x406000U),
	SIMD_STRUCTURES(LD1, 4, 0x402000U),
	{ A64_LD1R_asisdlso_R1, 0x0D40C000U, SIMD_REPLICATE, 0U, 1U },
	{ A64_LD1R_asisdlsop_R1_i, 0x0DDFC000U, SIMD_REPLICATE, 0U, 1U },
	{ A64_LD1R_asisdlsop_RX1_r, 0x0DC0C000U, SIMD_REPLICATE, 0U, 1U },
};
#define SIMD_MEMORY_NUM (sizeof(simd_memory) / sizeof(simd_memory[0]))

static uint32 simd_memory_instruction(const SimdMemory *op, uint32 number)
{
	uint32 t = (number % 8U == 0U) ? 31U : random_below(32U);
	uint32 n = 1U + random_below(30U);	/* X0 changes in the leading ADD */
	uint32 m = 1U + random_below(31U);
	uint32 fields = (n << 5U) | t;
	uint32 option = 2U | (number & 1U) | ((number & 2U) << 1U);

	switch (op->form) {
	case SIMD_POS:
		fields |= random_below(4096U) << 10U;
		break;
	case SIMD_PRE:
	case SIMD_POST:
	case SIMD_UNSCALED:
		fields |= random_below(512U) << 12U;
		break;
	case SIMD_BL:
	case SIMD_REG:
		if (op->form == SIMD_BL) {
			option = 3U;
		}
		else if ((op->bytes == 1U) && (option == 3U)) {
			option = 7U;
		}
		fields |= (m << 16U) | (option << 13U) | ((number & 4U) << 10U);
		break;
	case SIMD_LIT:
		fields = (random_below(512U) << 5U) | t;
		break;
	case SIMD_PAIR:
	case SIMD_PAIR_PRE:
	case SIMD_PAIR_POST:
		fields |= (random_below(128U) << 15U) | (((number % 8U == 1U) ? t : m) << 10U);
		break;
	case SIMD_MULTIPLE:
	case SIMD_REPLICATE:
		fields |= ((number & 1U) << 30U) | ((number & 6U) << 9U);
		if ((op->base & 0x009F0000U) == 0x00800000U) {	/* post-index by Xm */
			m = (number % 8U == 1U) ? n : random_below(31U);
			fields |= m << 16U;
		}
		break;
	}
	return op->base | fields;
}

static uint32 random_simd_memory(void)
{
	return simd_memory_instruction(&simd_memory[random_below(SIMD_MEMORY_NUM)], (uint32)random64());
}

/* Use SP directly, retaining the post-index, arrangement and data registers. */
static uint32 simd_sp_instruction(const SimdMemory *op, uint32 insn)
{
	if (op->form == SIMD_LIT) {
		return insn;
	}
	insn |= 31U << 5U;
	switch (op->form) {
	case SIMD_REG:
	case SIMD_BL:
		return insn | (31U << 16U);
	case SIMD_POS:
		return insn & ~(4095U << 10U);
	case SIMD_PRE:
	case SIMD_UNSCALED:
		return insn & ~(511U << 12U);
	case SIMD_PAIR:
	case SIMD_PAIR_PRE:
		return insn & ~(127U << 15U);
	default:
		return insn;
	}
}

/* Arrange the base and index to hit a chosen address, even with a
 * negative displacement. For a post-index the base itself is used. */
static uint32 simd_address(const SimdMemory *op, CpuRegisterType *reg, uint32 insn, uint64 address)
{
	uint32 n = (insn >> 5U) & 31U;
	uint32 m = (insn >> 16U) & 31U;
	uint64 offset = 0U;

	switch (op->form) {
	case SIMD_LIT:
		return op->base | (((uint32)(address - (CODE + 4U)) & 0x1FFFFCU) << 3U) | (insn & 31U);
	case SIMD_POS:
		offset = ((insn >> 10U) & 4095U) * op->bytes;
		break;
	case SIMD_UNSCALED:
	case SIMD_PRE:
		offset = A64SignExtend((insn >> 12U) & 511U, 9U, 64U);
		break;
	case SIMD_PAIR:
	case SIMD_PAIR_PRE:
		offset = A64SignExtend((insn >> 15U) & 127U, 7U, 64U) * op->bytes;
		break;
	case SIMD_BL:
	case SIMD_REG:
		if (m != 31U) {
			A64ExtendType type = (A64ExtendType)((insn >> 13U) & 7U);
			uint32 shift = (insn & 0x1000U) ? A64HighestSetBit(op->bytes) : 0U;

			reg->x[m] = (random64() & ~0xFFFFFFFFULL) | (uint32)(random_below(512U) - 256U);
			offset = A64ExtendReg(64U, reg->x[m], type, shift);
		}
		break;
	default:
		break;
	}
	if (n == 31U) {
		reg->sp = address - offset;
	}
	else {
		reg->x[n] = address - offset;
	}
	return insn;
}

/* Prime just the first page. A crossing must leave to the executor before
 * any part runs, even when the first part has a usable tag. */
static std_bool simd_memory_case(const SimdMemory *op, CpuRegisterType *reg, uint32 number, std_bool patch)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	uint32 insn = simd_memory_instruction(op, number);
	uint32 size = op->bytes;
	uint32 span = size * op->count;
	uint32 edge = (number / 8U) % 16U;
	uint64 address = DATA + random_below(ARMV8A_PAGE_SIZE);
	std_bool warm = TRUE;
	std_bool native;
	const Outcome *actual;

	if (op->form == SIMD_MULTIPLE || op->form == SIMD_REPLICATE) {
		size = 1U << ((insn >> 10U) & 3U);
		span = (op->form == SIMD_REPLICATE) ? size : (8U << ((insn >> 30U) & 1U)) * op->count;
	}
	if (size == 16U) {
		size = 8U;
	}
	simd_registers(reg, number, insn, SIMD_REGISTER);
	reg->system[A64_SYSREG_SCTLR_EL2] = A64_SCTLR_M;
	if (patch) {
		/* Replace the next ADD X0, X0, #1 with ADD X1, X0, #1. */
		address = CODE + 8U;
		reg->v[insn & 31U].part[0] = 0x91000401U;
	}
	else if (edge == 0U) {
		address = DATA + ARMV8A_PAGE_SIZE - span;
	}
	else if (edge == 1U || edge == 2U || edge == 3U) {
		/* Cross into an absent, read-only or writable page. */
		uint32 next = (edge == 1U) ? 0x9000U : (edge == 2U) ? 0x7000U : DATA + ARMV8A_PAGE_SIZE;

		address = next - (span > size ? span / 2U : size);
	}
	else if (edge == 4U) {
		address = 0x9000U - 1U;
	}
	else if (edge == 5U || edge == 6U) {
		address |= 1U;
		if (edge == 6U) {
			reg->system[A64_SYSREG_SCTLR_EL2] |= 2U;	/* A */
		}
	}
	else if (edge == 7U) {
		warm = FALSE;
	}
	else if (edge == 8U) {
		address = DEVICE;
		warm = FALSE;
	}
	else if (edge == 9U && op->form != SIMD_LIT) {
		insn = simd_sp_instruction(op, insn);
		address |= 1U;
		reg->system[A64_SYSREG_SCTLR_EL2] |= ARMV8A_SCTLR_SA;
	}
	else if ((edge == 10U || edge == 11U) && op->form != SIMD_LIT) {
		insn = simd_sp_instruction(op, insn);
		address &= ~15ULL;
		if (edge == 11U) {
			address += 8U;	/* aligned data, misaligned SP, SA clear */
		}
	}
	else {
		address &= ~(uint64)(size - 1U);
	}
	if (op->form == SIMD_LIT) {
		address &= ~3ULL;
	}
	/* For a register offset, keep the index distinct from the base.
	 * A structure's post-index may deliberately use the base itself. */
	if ((op->form == SIMD_REG || op->form == SIMD_BL) && ((insn >> 5U) & 31U) == ((insn >> 16U) & 31U)) {
		insn |= 31U << 16U;
	}
	insn = simd_address(op, reg, insn, address);
	native = warm && !patch && ((address & (size - 1U)) == 0U) && ((address & ARMV8A_PAGE_MASK) + span <= ARMV8A_PAGE_SIZE)
		&& (((insn & 0x3E0U) != 0x3E0U) || (op->form == SIMD_LIT) || ((reg->sp & 15U) == 0U));
	actual = simd_compare(reg, op->id, insn, warm ? address : 0U, patch ? 3U : 2U);
	if (actual == NULL || (core->next_pc == ~0ULL) != native) {
		fprintf(stderr, "%s %08x case %u at %llx, expected %s\n", a64_decode_names[op->id], insn, number,
			(unsigned long long)address, native ? "host code" : "executor");
		return FALSE;
	}
	return TRUE;
}

static uint32 run_simd_memory(CpuRegisterType reg)
{
	uint32 i;
	uint32 stores = 0U;

	reg.system[A64_SYSREG_MAIR_EL2] = 0xFFU;
	reg.system[A64_SYSREG_TCR_EL2] = 25U;
	reg.system[A64_SYSREG_TTBR0_EL2] = TABLES;
	/* Allow a store into the running block and leave a hole after page eight. */
	write_descriptor(2U, CODE >> ARMV8A_PAGE_SHIFT, CODE | 0x300U | A64_DESC_AF | A64_DESC_AP1 | A64_DESC_TABLE | A64_DESC_VALID);
	write_descriptor(2U, 9U, 0U);
	for (i = 0U; i < SIMD_MEMORY_NUM; i++) {
		const SimdMemory *op = &simd_memory[i];
		uint32 count;
		uint32 insn;

		for (count = 0U; count < 2048U; count++) {
			if (!simd_memory_case(op, &reg, count, FALSE)) {
				return 1U;
			}
		}
		if ((op->base & 0x00400000U) == 0U && op->form != SIMD_LIT) {
			if (!simd_memory_case(op, &reg, 7U, TRUE)) {
				return 1U;
			}
			stores++;
		}
		/* Exercise the live access controls with a usable TLB entry. */
		reg.system[A64_SYSREG_SCTLR_EL2] = 0U;
		insn = simd_sp_instruction(op, simd_memory_instruction(op, 0U));
		insn = simd_address(op, &reg, insn, DATA);
		if (!simd_access(reg, op->id, insn, DATA)) {
			return 1U;
		}
		/* A disabled FP unit wins over an unaligned SP. */
		reg.sp = DATA + 1U;
		reg.system[A64_SYSREG_SCTLR_EL2] = ARMV8A_SCTLR_SA;
		reg.system[A64_SYSREG_CPTR_EL2] = A64_CPTR_TFP;
		if (!simd_case(&reg, op->id, insn, 2U, 0U)) {
			return 1U;
		}
		reg.system[A64_SYSREG_CPTR_EL2] = 0U;
	}
	fprintf(stderr, "%u SIMD memory cases across %u ids, plus access checks and %u code stores\n",
		(uint32)SIMD_MEMORY_NUM * 2048U, i, stores);
	return 0U;
}

static uint32 run_simd(const CpuRegisterType *reset)
{
	uint64 seed = random_state;
	CpuRegisterType reg = *reset;
	uint32 total = 0U;
	uint32 i;

	random_state = 1U;
	reg.pc = CODE;
	reg.system[A64_SYSREG_VBAR_EL1] = VECTORS;
	reg.system[A64_SYSREG_VBAR_EL2] = VECTORS;
	reg.system[A64_SYSREG_CPACR_EL1] = 3U << 20U;
	reg.system[A64_SYSREG_CPTR_EL2] = 0U;
	for (i = 0U; i < sizeof(simd) / sizeof(simd[0]); i++) {
		uint32 count;
		uint32 insn = 0U;

		for (count = 0U; count < 2048U; count++) {
			insn = simd_instruction(i, count);
			simd_registers(&reg, count, insn, simd[i].form);
			if (!simd_case(&reg, simd[i].id, insn, 0U, 0U)) {
				return 1U;
			}
		}
		if (!simd_access(reg, simd[i].id, insn, 0U)) {
			return 1U;
		}
		total += count;
	}
	if (run_simd_memory(reg) != 0U) {
		return 1U;
	}
	random_state = seed;
	fprintf(stderr, "%u native SIMD cases across %u ids, plus access checks\n", total, i);
	return 0U;
}

/* ------------------------------------------------------------------ */
/* A32 and T32 */

#define CODE32 0x1E00U		/* to the page's end: one half is A32, the other T32 */
#define HALF32 0x100U
#define HANDLER32 (VECTORS + 0x600U)
#define MODE_USER 0x10U
#define A32_BRANCHES 0x0E000000U

#include "../aarch32/arm_cases.inc"
#include "../aarch32/thumb_cases.inc"

/* Exceptions: back into the code, behind the instruction or anywhere else */
static const uint32 return_handler[] = {
	0xD5384034U,	/* MRS X20, ELR_EL1 */
	0x91001294U,	/* ADD X20, X20, #4 */
	0x927F1E94U,	/* AND X20, X20, #0x1FE */
	0xB2770E94U,	/* ORR X20, X20, #CODE32 */
	0xD5184034U,	/* MSR ELR_EL1, X20 */
	0xD69F03E0U,	/* ERET */
};

static uint32 decode32(std_bool thumb, uint32 insn)
{
	if (!thumb) {
		return arm_decode32(insn);
	}
	return ((insn >> 16U) == 0U) ? thumb_decode16((uint16)insn) : thumb_decode32(insn);
}

/* Another instruction with the same decoding: the bits that it does not depend on are random. */
static uint32 vary(std_bool thumb, uint32 word)
{
	uint32 id = decode32(thumb, word);
	uint32 bits = (thumb && ((word >> 16U) == 0U)) ? 16U : 32U;
	uint32 free = 0U;
	uint32 insn;
	uint32 i;

	for (i = 0U; i < bits; i++) {
		if (decode32(thumb, word ^ (1U << i)) == id) {
			free |= 1U << i;
		}
	}
	for (i = 0U; i < 20U; i++) {
		insn = word ^ ((uint32)random64() & free);
		if (decode32(thumb, insn) == id) {
			return insn;
		}
	}
	return word;
}

static uint32 random_a32(void)
{
	uint32 word = arm_cases[random_below(sizeof(arm_cases) / sizeof(arm_cases[0]))].word;
	uint32 insn;

	if ((arm_jit_translators[arm_decode32(word)] == a64_jit_call) && (random_below(8U) != 0U)) {
		return random_a32();	/* most have no translation */
	}
	insn = vary(FALSE, word);
	if ((insn & A32_BRANCHES) == 0x0A000000U) {	/* a short way ahead or back */
		insn = (insn & 0xFF00003FU) | ((random_below(2U) == 0U) ? 0U : 0x00FFFFC0U);
	}
	if (((insn >> 28U) != 15U) && (random_below(2U) == 0U)) {
		insn |= 0xE0000000U;
		insn &= 0xEFFFFFFFU;
	}
	return insn;
}

static uint32 random_t32(void)
{
	uint32 word;
	uint32 insn;

	switch (random_below(8U)) {
	case 0U:
		return 0xBF00U | (random_below(15U) << 4U) | (1U + random_below(15U));	/* IT */
	case 1U:
	case 2U:
	case 3U:
		word = narrow_cases[random_below(sizeof(narrow_cases) / sizeof(narrow_cases[0]))].first;
		break;
	default:
		word = thumb_cases[random_below(sizeof(thumb_cases) / sizeof(thumb_cases[0]))].word;
		break;
	}
	if ((thumb_jit_translators[decode32(TRUE, word)] == a64_jit_call) && (random_below(8U) != 0U)) {
		return random_t32();
	}
	insn = vary(TRUE, word);
	switch (decode32(TRUE, insn)) {
	case THUMB_B_T2:
		return (insn & 0xF83FU) | ((random_below(2U) == 0U) ? 0U : 0x7C0U);
	case THUMB_B_T3:
		insn &= 0xFBC0D03FU;
		return (random_below(2U) == 0U) ? insn : (insn | 0x043F2FC0U);
	case THUMB_B_T4:
	case THUMB_BL_i_T1:
	case THUMB_BL_i_T2:
		insn = (insn & 0xF800D03EU) | 0x2800U;
		return (random_below(2U) == 0U) ? insn : (insn | 0x07FF07C0U);
	default:
		return insn;
	}
}

static uint32 random_code32(uint32 thumb_half)
{
	uint32 offset = random_below(2U * HALF32);
	std_bool thumb = (offset & HALF32) == thumb_half;

	return CODE32 + (thumb ? (offset | 1U) : (offset & ~3U));
}

static void write_program32(uint32 thumb_half)
{
	uint32 address;
	uint32 insn;

	for (address = CODE32; address < (CODE32 + (2U * HALF32)); address += 2U) {
		if ((address & HALF32) == thumb_half) {
			insn = random_t32();
			if ((insn >> 16U) != 0U) {
				insn = (insn << 16U) | (insn >> 16U);
				memcpy(&initial_memory[address], &insn, 4U);	/* the last one may go over the page's end */
				address += 2U;
				continue;
			}
			memcpy(&initial_memory[address], &insn, 2U);
		}
		else if ((address & 2U) == 0U) {
			insn = random_a32();
			memcpy(&initial_memory[address], &insn, 4U);
		}
	}
	memcpy(&initial_memory[HANDLER32], return_handler, sizeof(return_handler));
}

static void begin_at_el0(CpuRegisterType *reg, uint32 address)
{
	reg->pstate.el = 0U;
	reg->pstate.sp = 0U;
	reg->pstate.mode = MODE_USER;
	reg->pstate.thumb = address & 1U;
	reg->pstate.daif = 0U;
	reg->pc = address & ~1U;
	reg->system[A64_SYSREG_VBAR_EL1] = VECTORS;
	reg->system[A64_SYSREG_MAIR_EL1] = 0xFFU;
	reg->system[A64_SYSREG_TCR_EL1] = 25U | A64_TCR_EPD1;
	reg->system[A64_SYSREG_TTBR0_EL1] = TABLES;
	reg->system[A64_SYSREG_SCTLR_EL1] |= A64_SCTLR_M;
}

static std_bool run_program32(uint32 number, const CpuRegisterType *reset)
{
	CpuRegisterType reg = *reset;
	uint32 thumb_half = random_below(2U) * HALF32;
	uint32 i;

	write_program32(thumb_half);
	begin_at_el0(&reg, random_code32(thumb_half));
	for (i = 0U; i < 15U; i++) {
		reg.x[i] = (random_below(6U) == 0U) ? random_code32(thumb_half) : (uint32)random_register();
	}
	reg.flags.n = (uint8)random_below(2U);
	reg.flags.z = (uint8)random_below(2U);
	reg.flags.c = (uint8)random_below(2U);
	reg.flags.v = (uint8)random_below(2U);
	if (random_below(16U) == 0U) {
		reg.pstate.daif = 8U;	/* PSTATE.E: the data is big-endian */
	}
	if (random_below(4U) == 0U) {
		reg.system[A64_SYSREG_SCTLR_EL1] |= 2U;		/* A */
	}
	if (random_below(4U) == 0U) {
		reg.system[A64_SYSREG_SCTLR_EL1] |= 0x80U;	/* ITD */
	}
	if (random_below(2U) == 0U) {
		reg.system[A64_SYSREG_CPACR_EL1] |= 3U << 20U;	/* FPEN */
	}
	batch_max = (random_below(2U) == 0U) ? CLOCKS_MAX : (1U + random_below(CLOCKS_MAX));
	if (!compare(number, &reg, 1U + random_below(CLOCKS_MAX))) {
		return FALSE;
	}
	reg.pc += ALIAS;
	return compare(number, &reg, 1U + random_below(CLOCKS_MAX));
}

/*
 * Loops that call two functions. An SVC gives the first one's page another
 * translation, a store changes the second one, which may be A32 and T32 in turn.
 */
static const uint32 calls_a32[] = {
	0xEF000000U,	/* loop: SVC #0 */
	0xE5853000U,	/* STR R3, [R5] */
	0xE12FFF32U,	/* BLX R2 */
	0xE12FFF38U,	/* BLX R8 */
	0xE0233006U,	/* EOR R3, R3, R6 */
	0xE0288009U,	/* EOR R8, R8, R9 */
	0xE2577001U,	/* SUBS R7, R7, #1 */
	0x1AFFFFF7U,	/* BNE loop */
	0xEAFFFFFEU,	/* B . */
};
static const uint16 calls_t32[] = {
	0xDF00U,	/* loop: SVC #0 */
	0x602BU,	/* STR R3, [R5] */
	0x4790U,	/* BLX R2 */
	0x47C0U,	/* BLX R8 */
	0x4073U,	/* EORS R3, R6 */
	0xEA88U, 0x0809U,	/* EOR R8, R8, R9 */
	0x3F01U,	/* SUBS R7, #1 */
	0xD1F6U,	/* BNE loop */
	0xE7FEU,	/* B . */
};
static const uint32 remap_handler[] = {
	0xF90002B4U,	/* STR X20, [X21] */
	0xD5088736U,	/* TLBI VAE1, X22 */
	0xCA170294U,	/* EOR X20, X20, X23 */
	0xD69F03E0U,	/* ERET */
};
/* The second function: what it begins with in turn, and its next word */
static const struct {
	const char *name;
	uint32 first;
	uint32 other;
	uint32 next;
	uint32 thumb;
	uint32 change;		/* of the state after each call */
} functions32[] = {
	{ "A32", 0xE2811001U, 0xE2811064U, 0xE12FFF1EU, 0U, 0U },	/* ADD R1, R1, #1 or #100; BX LR */
	{ "T32", 0x47703101U, 0x47703164U, 0U, 1U, 0U },		/* ADDS R1, #1 or #100; BX LR */
	/* ADD R4, R4 or R0, R0, ROR R7; BX LR, and as T32 at once BX LR */
	{ "A32 and T32", 0xE0844770U, 0xE0804770U, 0xE12FFF1EU, 0U, 1U },
};

static uint32 run_scenarios32(const CpuRegisterType *reset)
{
	static uint8 saved[RAM_SIZE];
	CpuRegisterType reg = *reset;
	uint32 failures = 0U;
	uint32 thumb;
	uint32 i;

	memcpy(saved, initial_memory, RAM_SIZE);
	make_spaces();
	write_code(HANDLER32, remap_handler, sizeof(remap_handler));
	reg.x[0] = 1U;
	reg.x[5] = DATA;
	reg.x[7] = 60U;
	reg.x[20] = function_descriptor(FUNCTION_2);
	reg.x[21] = TABLES + (2U * ARMV8A_PAGE_SIZE) + (8U * (FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT));
	reg.x[22] = FUNCTION_ADDRESS >> ARMV8A_PAGE_SHIFT;
	reg.x[23] = FUNCTION_1 ^ FUNCTION_2;
	for (i = 0U; i < (2U * (sizeof(functions32) / sizeof(functions32[0]))); i++) {
		uint32 kind = i / 2U;

		thumb = i % 2U;
		begin_at_el0(&reg, CODE | thumb);
		if (thumb == 0U) {
			write_code(CODE, calls_a32, sizeof(calls_a32));
		}
		else {
			memcpy(&initial_memory[CODE], calls_t32, sizeof(calls_t32));
		}
		write_code(FUNCTION_1, &functions32[thumb].first, 4U);
		write_code(FUNCTION_1 + 4U, &functions32[thumb].next, 4U);
		write_code(FUNCTION_2, &functions32[thumb].other, 4U);
		write_code(FUNCTION_2 + 4U, &functions32[thumb].next, 4U);
		reg.x[2] = FUNCTION_ADDRESS | thumb;
		write_code(DATA + 4U, &functions32[kind].next, 4U);
		reg.x[3] = functions32[kind].first;
		reg.x[6] = functions32[kind].first ^ functions32[kind].other;
		reg.x[8] = DATA | functions32[kind].thumb;
		reg.x[9] = functions32[kind].change;
		if (run_scenario(functions32[kind].name, &reg) != 0U) {
			fprintf(stderr, "called from %s\n", (thumb == 0U) ? "A32" : "T32");
			failures++;
		}
		if (virtual_cpu.cores[0].core.reg.x[1] < 60U) {
			fprintf(stderr, "scenario %s: the functions were not called\n", functions32[kind].name);
			failures++;
		}
	}
	memcpy(initial_memory, saved, RAM_SIZE);
	return failures;
}

static uint32 report_coverage32(const char *name, const A64JitTranslator *translators, const uint32 *count, uint32 num)
{
	uint32 native = 0U;
	uint32 missing = 0U;
	uint32 id;

	for (id = 0U; id < num; id++) {
		if ((translators[id] == NULL) || (translators[id] == a64_jit_call) || (translators[id] == a64_jit_no_operation)) {
			continue;
		}
		native++;
		if (count[id] == 0U) {
			fprintf(stderr, "%s instruction %u (%s_decode.h) did not run\n", name, id, name);
			missing++;
		}
	}
	fprintf(stderr, "%u %s instructions with host code of their own\n", native, name);
	return missing;
}

/* Every instruction with host code of its own has to have run. */
static uint32 report_coverage(void)
{
	uint32 native = 0U;
	uint32 missing = 0U;
	uint32 least = 0xFFFFFFFFU;
	uint32 id;

	for (id = 0U; id < A64_ID_NUM; id++) {
		A64JitTranslator translator = a64_jit_translators[id];

		if ((translator == NULL) || (translator == a64_jit_call) || (translator == a64_jit_no_operation)) {
			continue;
		}
		native++;
		if (covered[id] == 0U) {
			fprintf(stderr, "%s did not run\n", a64_decode_names[id]);
			missing++;
		}
		else if (covered[id] < least) {
			least = covered[id];
		}
	}
	fprintf(stderr, "%u instructions with host code of their own, each ran %u times or more\n", native, least);
	return missing;
}

/* Exceptions: the handlers go on in the program. */
static void make_vectors(void)
{
	uint32 insn;
	uint32 address;

	for (address = VECTORS; address < (VECTORS + 0x800U); address += 0x80U) {
		insn = 0x91000400U;	/* ADD X0, X0, #1 */
		memcpy(&initial_memory[address], &insn, 4U);
		insn = 0x14000000U | (((CODE + 0x40U - (address + 4U)) / 4U) & 0x03FFFFFFU);	/* B */
		memcpy(&initial_memory[address + 4U], &insn, 4U);
	}
}

/*
 * The memory and the device at address 0 and again at ALIAS. Everyone may
 * write the data, but the second page of random_data_address() is not for
 * EL0, and the third is read-only, as the code is: what EL0 can write
 * is not executable at EL1. The second page and the one after the third
 * change places in the memory, so that an access over a page's end shows.
 */
static void make_tables(void)
{
	uint64 attributes;
	uint32 page;
	uint32 i;

	memset(&initial_memory[TABLES], 0, 3U * ARMV8A_PAGE_SIZE);
	write_descriptor(0U, 0U, (TABLES + ARMV8A_PAGE_SIZE) | 3U);
	write_descriptor(1U, 0U, (TABLES + (2U * ARMV8A_PAGE_SIZE)) | 3U);
	write_descriptor(1U, ALIAS >> 21U, (TABLES + (2U * ARMV8A_PAGE_SIZE)) | 3U);
	for (i = 0U; i <= (DEVICE >> ARMV8A_PAGE_SHIFT); i++) {
		attributes = 0x300U | A64_DESC_AF | A64_DESC_AP1 | A64_DESC_TABLE | A64_DESC_VALID;
		if (i == ((DATA + 0x2000U) >> ARMV8A_PAGE_SHIFT)) {
			attributes &= ~(uint64)A64_DESC_AP1;
		}
		if ((i < (DATA >> ARMV8A_PAGE_SHIFT)) || (i == ((DATA + 0x3000U) >> ARMV8A_PAGE_SHIFT))) {
			attributes |= A64_DESC_AP2;
		}
		page = i;
		if (i == ((DATA + 0x2000U) >> ARMV8A_PAGE_SHIFT)) {
			page = i + 2U;
		}
		if (i == ((DATA + 0x4000U) >> ARMV8A_PAGE_SHIFT)) {
			page = i - 2U;
		}
		write_descriptor(2U, i, ((uint64)page << ARMV8A_PAGE_SHIFT) | attributes);
	}
}

int main(int argc, char **argv)
{
	uint32 programs = (argc > 1) ? (uint32)strtoul(argv[1], NULL, 0) : DEFAULT_PROGRAMS;
	CpuRegisterType reset;
	uint32 failures = 0U;
	uint32 i;

	if (freopen(NO_OUTPUT, "w", stdout) == NULL) {	/* the processor's messages about addresses without memory */
		return 1;
	}
	random_state = (argc > 2) ? strtoull(argv[2], NULL, 0) : 1U;
	for (i = 0U; i < RAM_SIZE; i++) {
		initial_memory[i] = (uint8)random64();
	}
	make_vectors();
	make_tables();
	cpu_init();
	reset = virtual_cpu.cores[0].core.reg;
	failures = run_two_cores(&reset);
	failures += run_scenarios(&reset);
	failures += run_simd(&reset);
	make_tables();
	for (i = 0U; (i < programs) && (failures < REPORTS_MAX); i++) {
		if (!run_program(i, &reset)) {
			failures++;
		}
	}
	fprintf(stderr, "%u programs, %u different; %u stops to wait for other cores\n", i, failures, stops_for_order);
	if (stops_for_order == 0U) {
		failures++;
	}
	failures += report_coverage();

	aarch32_enabled = TRUE;
	cpu_init();
	reset = virtual_cpu.cores[0].core.reg;
	failures += run_scenarios32(&reset);
	for (i = TABLES >> ARMV8A_PAGE_SHIFT; i <= ((TABLES >> ARMV8A_PAGE_SHIFT) + 2U); i++) {
		/* read-only: a program that changes them sends the table walk anywhere */
		write_descriptor(2U, i, (i << ARMV8A_PAGE_SHIFT) | 0x300U | A64_DESC_AF | A64_DESC_AP1 | A64_DESC_AP2
			| A64_DESC_TABLE | A64_DESC_VALID);
	}
	for (i = 0U; (i < (programs / 2U)) && (failures < REPORTS_MAX); i++) {
		if (!run_program32(i, &reset)) {
			failures++;
		}
	}
	fprintf(stderr, "%u programs of A32 and T32, %u different\n", i, failures);
	failures += report_coverage32("arm", arm_jit_translators, covered_arm, ARM_ID_NUM);
	failures += report_coverage32("thumb", thumb_jit_translators, covered_thumb, THUMB_ID_NUM);
	return (failures == 0U) ? 0 : 1;
}
