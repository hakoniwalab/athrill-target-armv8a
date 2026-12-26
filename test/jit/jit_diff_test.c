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
 * The test also fails when an instruction that has a translation of its own
 * did not run.
 */
#include "cpu.h"
#include "bus.h"
#include "std_cpu_ops.h"
#include "device_access.h"
#include "gic.h"
#include "mpu_ops.h"
#include "a64_jit.h"
#include "a64_jit_emit.h"
#include "armv8a_memory.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "armv8a_tlb.h"
#include "armv8a_system.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAM_SIZE 0x10000U
#define CODE 0x1000U
#define CODE_WORDS 64U
#define VECTORS 0x2000U
#define DATA 0x4000U
#define TABLES 0xD000U		/* three levels of translation tables */
#define ALIAS 0x200000U		/* the same memory once more */
#define DEVICE 0x20000U		/* a device that shows the clock */
#define DEVICE_SIZE 0x1000U
#define DEFAULT_PROGRAMS 200000U
#define CLOCKS_MAX 100U
#define REPORTS_MAX 10U

static uint8 memory[RAM_SIZE];
static uint8 initial_memory[RAM_SIZE];
static uint32 batch_max;		/* clocks of one call of the JIT */
static uint64 test_clock;
static int core_num = 1;
static uint64 device_writes;
static uint64 device_clock;		/* of the last access */

/* ------------------------------------------------------------------ */
/* What the processor needs from the simulator */

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
/* The processor of this thread's machine; there is one */
CpuType *athrill_current_cpu(void)
{
	static CpuType cpu;

	return &cpu;
}
#endif

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
void *athrill_current_thread_machine(void)
{
	return NULL;
}

int athrill_machine_is_process(void *machine)
{
	(void)machine;
	return 1;
}
#endif

int cpu_config_get_core_id_num(void)
{
	return core_num;
}

uint64 cpuemu_get_clock(void)
{
	return test_clock;
}

uint32 cpuemu_get_cpu_frequency(void)
{
	return 100U;
}

Std_ReturnType cpuemu_get_devcfg_value(const char *key, uint32 *value)
{
	if (strcmp(key, "DEVICE_CONFIG_ARMV8A_JIT") == 0) {
		*value = 1U;
		return STD_E_OK;
	}
	if (strcmp(key, "DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD") == 0) {
		*value = 0U;
		return STD_E_OK;
	}
	return STD_E_INVALID;
}

Std_ReturnType cpuemu_get_devcfg_string(const char *key, char **value)
{
	(void)key;
	(void)value;
	return STD_E_INVALID;
}

int symbol_get_func(char *name, uint32 length, AthrillAddrType *address, uint32 *size)
{
	(void)name;
	(void)length;
	(void)address;
	(void)size;
	return -1;
}

Std_ReturnType mpu_get_memory_window(CoreIdType id, AthrillAddrType address, AthrillAddrType *start,
	AthrillAddrType *size, uint8 **data, std_bool *writable)
{
	(void)id;
	if (address >= RAM_SIZE) {
		return STD_E_NOENT;
	}
	*start = 0U;
	*size = RAM_SIZE;
	*data = memory;
	*writable = TRUE;
	return STD_E_OK;
}

/* The timers' interrupts do not reach the core here. */
void armv8a_gic_set_timer(CoreIdType core_id, uint32 timer, std_bool asserted)
{
	(void)core_id;
	(void)timer;
	(void)asserted;
}

static Std_ReturnType device_read(AthrillAddrType address, void *data, uint32 size)
{
	uint64 value = test_clock ^ (device_writes << 32U);

	device_clock = test_clock;
	if ((address < DEVICE) || (address >= (DEVICE + DEVICE_SIZE))) {
		return STD_E_SEGV;
	}
	memcpy(data, &value, size);
	return STD_E_OK;
}

static Std_ReturnType device_write(AthrillAddrType address, uint64 data)
{
	device_clock = test_clock;
	if ((address < DEVICE) || (address >= (DEVICE + DEVICE_SIZE))) {
		return STD_E_SEGV;
	}
	device_writes = (device_writes * 31U) + data + test_clock;
	return STD_E_OK;
}

Std_ReturnType mpu_get_data8(CoreIdType id, AthrillAddrType address, uint8 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data8(CoreIdType id, AthrillAddrType address, uint8 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_data16(CoreIdType id, AthrillAddrType address, uint16 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data16(CoreIdType id, AthrillAddrType address, uint16 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_data32(CoreIdType id, AthrillAddrType address, uint32 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data32(CoreIdType id, AthrillAddrType address, uint32 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_pointer(CoreIdType id, AthrillAddrType address, uint8 **data)
{
	(void)id;
	(void)address;
	(void)data;
	return STD_E_SEGV;
}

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

static uint32 random_instruction(void)
{
	const Family *family = &families[random_below(FAMILY_NUM)];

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

/* The interpreter; the instructions that ran are covered. */
static Std_ReturnType interpret(uint32 clocks)
{
	const TargetCoreType *core = &virtual_cpu.cores[0].core;
	Std_ReturnType err = STD_E_OK;
	uint32 insn;
	uint32 n;

	for (n = 0U; (n < clocks) && !core->is_halt && (err == STD_E_OK); n++) {
		if ((core->reg.pc & ~(uint64)ALIAS) <= (RAM_SIZE - 4U)) {
			memcpy(&insn, &memory[core->reg.pc & ~(uint64)ALIAS], 4U);
			covered[a64_decode(insn)]++;
		}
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

	if (freopen("/dev/null", "w", stdout) == NULL) {	/* the processor's messages about addresses without memory */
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
	return (failures == 0U) ? 0 : 1;
}
