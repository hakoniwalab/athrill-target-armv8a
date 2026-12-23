/*
 * The JIT against the interpreter: random programs from random registers have
 * to leave the same registers, flags, memory, clock and exceptions behind.
 *   armv8a-jit-diff-test [programs] [seed]
 * The interpreter is cpu_supply_clock(), the JIT cpu_supply_clocks(). A
 * program runs three times: with the interpreter, with the JIT that finds
 * the blocks of the program before, and with the JIT that has its own. Most
 * programs run with address translation, at two addresses in turn, and the
 * ones of EL1 and EL0 at both levels.
 * The test also fails when an instruction that has a translation of its own
 * did not run.
 */
#include "cpu.h"
#include "bus.h"
#include "std_cpu_ops.h"
#include "device_access.h"
#include "gic.h"
#include "mpu_ops.h"
#include "a64_jit_emit.h"
#include "armv8a_memory.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "armv8a_tlb.h"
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
static uint64 test_clock;
static uint64 device_writes;
static uint64 device_clock;		/* of the last access */
std_bool armv8a_device_accessed = FALSE;

/* ------------------------------------------------------------------ */
/* What the processor needs from the simulator */

int cpu_config_get_core_id_num(void)
{
	return 1;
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

static void set_up(const CpuRegisterType *reg)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;

	memcpy(memory, initial_memory, RAM_SIZE);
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
	armv8a_device_accessed = FALSE;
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
	const TargetCoreType *core = &virtual_cpu.cores[0].core;
	Std_ReturnType err = STD_E_OK;
	uint64 executed;
	uint32 n = 0U;

	armv8a_device_accessed = FALSE;
	while ((n < clocks) && !core->is_halt && (err == STD_E_OK)) {
		executed = 0U;
		device_clock = 0U;
		err = cpu_supply_clocks(0U, clocks - n, &test_clock, &executed);
		n += (uint32)executed;
		if ((device_clock != 0U) && (device_clock != test_clock)) {
			fprintf(stderr, "%llu clocks went on after a device access\n", (unsigned long long)(test_clock - device_clock));
			return STD_E_INVALID;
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

/* From one state: the interpreter once, the JIT twice; the result is whether they did the same. */
static std_bool compare(uint32 number, const CpuRegisterType *reg, uint32 clocks)
{
	static Outcome expected;
	static Outcome actual;
	uint32 i;

	set_up(reg);
	record(&expected, interpret(clocks));
	if (memcmp(&expected.memory[CODE], &initial_memory[CODE], ARMV8A_PAGE_SIZE) != 0) {
		return TRUE;	/* changed its own code without the barriers that needs */
	}
	for (i = 1U; i <= 2U; i++) {
		set_up(reg);
		record(&actual, run_jit(clocks));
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
	if (random_below(3U) != 0U) {	/* the same code at EL1, then at EL0 */
		reg.pstate.el = 1U;
		if (!compare(number, &reg, clocks)) {
			return FALSE;
		}
		reg.pstate.el = 0U;
	}
	if (!compare(number, &reg, clocks)) {
		return FALSE;
	}
	reg.pc += ALIAS;
	return compare(number, &reg, clocks);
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

static void write_descriptor(uint32 table, uint32 index, uint64 value)
{
	memcpy(&initial_memory[TABLES + (table * ARMV8A_PAGE_SIZE) + (8U * index)], &value, 8U);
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
	for (i = 0U; (i < programs) && (failures < REPORTS_MAX); i++) {
		if (!run_program(i, &reset)) {
			failures++;
		}
	}
	fprintf(stderr, "%u programs, %u different\n", i, failures);
	failures += report_coverage();
	return (failures == 0U) ? 0 : 1;
}
