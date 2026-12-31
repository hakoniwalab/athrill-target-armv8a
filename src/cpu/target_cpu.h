/*
 * The Armv8-A core's state.
 */
#ifndef ATHRILL_ARMV8A_TARGET_CPU_H
#define ATHRILL_ARMV8A_TARGET_CPU_H

#include "std_types.h"
#include "arm_common/a64_types.h"
#include "a64_sysreg.h"

#define ATHRILL_TARGET_ARCH "Armv8-A (AArch64)"
#define ATHRILL_TARGET_VERSION "0.2.0"

typedef enum {
	CpuMemoryAccess_NONE = 0,
	CpuMemoryAccess_READ,
	CpuMemoryAccess_WRITE,
	CpuMemoryAccess_EXEC,
} CpuMemoryAccessType;

typedef enum {
	OpCodeId_Illegal = 0,
	OpCodeId_Num
} OpCodeId;

typedef struct {
	uint32 instruction;
} OpDecodedCodeType;

struct TargetCoreTypeTag;
typedef Std_ReturnType (*A64Executor)(struct TargetCoreTypeTag *core, uint32 insn);

#define ARMV8A_PAGE_SHIFT 12U
#define ARMV8A_PAGE_SIZE (1U << ARMV8A_PAGE_SHIFT)
#define ARMV8A_PAGE_MASK (ARMV8A_PAGE_SIZE - 1U)

/*
 * Decode cache: for each physical 4 KiB page of code an array with one entry
 * per instruction, allocated when the page is first run and found through a
 * directory indexed by the page number. Pages that share a slot replace
 * each other. An entry is used only while the instruction in memory is still
 * the one it was decoded from.
 */
#define ARMV8A_DECODE_PAGE_ENTRIES (ARMV8A_PAGE_SIZE / 4U)
#define ARMV8A_DECODE_DIRECTORY_SIZE 262144U	/* pages: 1 GiB without two at one place */

typedef struct {
	uint32 insn;
	A64Executor execute;	/* NULL: not decoded yet */
} Armv8aDecodedInsn;

/* The same for A32 and T32: a place every two bytes. An instruction that goes over the page's end has none. */
#define ARMV8A_DECODE_PAGE_ENTRIES32 (ARMV8A_PAGE_SIZE / 2U)

typedef enum {
	Armv8aInsn_NONE = 0,	/* not decoded yet */
	Armv8aInsn_A32,
	Armv8aInsn_T32,		/* of 2 bytes */
	Armv8aInsn_T32_WIDE,	/* of 4 bytes */
} Armv8aInsnKind;

#define ARMV8A_CONDITION_NONE 15U	/* it runs whatever the flags and the IT state say */

typedef struct {
	uint32 insn;		/* the first half of a wide T32 instruction is the upper one */
	uint8 kind;		/* Armv8aInsnKind */
	uint8 condition;	/* of an A32 instruction */
	A64Executor execute;
} Armv8aDecodedInsn32;

typedef struct {
	uint64 base;
	const uint8 *code;	/* the page's instructions in the host */
	Armv8aDecodedInsn32 *entries32;	/* NULL: no A32 or T32 instruction has run in the page */
	Armv8aDecodedInsn entries[ARMV8A_DECODE_PAGE_ENTRIES];
#ifdef ATHRILL_ENABLE_JIT
	struct Armv8aJitPageTag *jit;	/* the blocks of host code (a64_jit.c); NULL: none */
#endif
} Armv8aDecodePage;

/*
 * The TLB: for each exception level a table of 4 KiB pages, indexed by the
 * page number. It holds translations of the current ASID only: a write of
 * TTBR0_EL1 or TTBR1_EL1 removes the ones that are not global.
 *
 * read_tag and write_tag are for the fast way: the virtual address of the
 * page when such an access may go to the host's memory at once, else
 * armv8a_tlb_none(). What the level may do is in the flags of page.
 */
#define ARMV8A_LEVELS 3U
#define ARMV8A_TLB_ENTRIES 256U
#define ARMV8A_TLB_NONE 0x800ULL	/* no page address, whatever an access adds below its alignment */

typedef struct {
	uint64 read_tag;
	uint64 write_tag;
	uint64 execute_tag;
	uint64 host;		/* the host's address of the page minus the virtual one; with TLB_MEMORY */
	uint64 physical;
	uint64 mask;		/* the size of the page or block in the table, minus 1 */
	uint64 page;		/* the virtual address, and the flags below */
	uint64 unused;		/* 64 bytes: the JIT's code shifts by it */
} Armv8aTlbEntry;

#define ARMV8A_TLB_VALID 1U
#define ARMV8A_TLB_NOT_GLOBAL 2U
#define ARMV8A_TLB_DEVICE 4U	/* Device memory: accesses have to be aligned */
#define ARMV8A_TLB_READ 8U	/* the level may read, write */
#define ARMV8A_TLB_WRITE 0x10U
#define ARMV8A_TLB_MEMORY 0x20U	/* ROM or RAM: the host has it */
#define ARMV8A_TLB_WRITABLE 0x40U	/* RAM */

/* In a tag of the entry for the address: a page of another entry, so no access that comes here has it */
static inline uint64 armv8a_tlb_none(uint64 address)
{
	return (~address & ARMV8A_PAGE_SIZE) | ARMV8A_TLB_NONE;
}

/* The ROM or RAM region found last */
typedef struct {
	std_bool valid;
	std_bool writable;
	uint64 start;
	uint64 end;
	uint8 *data;
} Armv8aMemoryWindow;

/*
 * The exclusive monitor. Stores of other cores and devices do not reach it:
 * a store-exclusive looks whether the memory still has what the load found.
 */
typedef struct {
	std_bool valid;
	uint64 address;
	uint32 size;
	union {
		const uint8 *host;	/* NULL: not in the host's memory */
		uint64 physical;	/* instead, while a snapshot is loaded (armv8a_state.c) */
	};
	uint8 data[16];
} Armv8aExclusiveMonitor;

/* An instruction that has to wait for cores at an earlier clock; nothing of it was done. After A64_E_EXCEPTION. */
#define ARMV8A_E_ORDER 9U

typedef struct {
	uint64 x[31];
	A64VectorType v[32];
	uint64 sp;		/* the current one of the stack pointers */
	uint64 pc;
	A64FlagsType flags;
	A64PstateType pstate;
	uint64 sp_el2;		/* while it is not the current one; the others are system registers */
	uint64 system[A64_SYSREG_NUM];
} CpuRegisterType;

typedef enum {
	ARMV8A_CORTEX_A72 = 0,
	ARMV8A_CORTEX_A53,
	ARMV8A_CORTEX_A76,
} Armv8aProcessor;

typedef enum {
	ARMV8A_FEATURE_LRCPC,
	ARMV8A_FEATURE_LSE,
} Armv8aFeature;

typedef enum {
	ARMV8A_POWER_ON = 0,
	ARMV8A_POWER_OFF,
	ARMV8A_POWER_STARTING,
} Armv8aPower;

typedef struct TargetCoreTypeTag {
	CoreIdType core_id;
	CpuRegisterType reg;
	uint64 next_pc;		/* where execution goes on after this instruction */
	uint64 instructions;	/* since reset, the ones that took an exception included */
	uint64 vector;		/* the handler's address of the last exception */
	std_bool event;		/* the event register of WFE */
	std_bool waits;		/* a WFE ended the batch, with several cores */
	std_bool device_accessed;	/* the batch ends: the devices have to see the clock of the access */
	uint64 order_limit;	/* the clock up to which the core may do what has to happen in the clocks' order */
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
	std_bool parallel;	/* other cores run in other threads now */
#endif
	uint32 interrupt_lines;	/* the physical interrupts, as bits of PSTATE.<A,I,F> */
	std_bool interrupts;	/* any interrupt, physical or virtual, may be pending */
	uint32 counter_hz;	/* of the system counter */
	Armv8aProcessor processor;
	uint32 timer_lines;	/* the timers' interrupts, a bit for each A64TimerType */
	std_bool is_halt;
	const char *fault;	/* why the simulator stopped the core; NULL: running */
	uint64 fault_address;
	std_bool aarch32_el0;
	Armv8aPower power;
	uint64 code_address;	/* armv8a_code_address() of the page of the pc; NONE: to be looked up */
	uint64 code_physical;
	Armv8aDecodePage *code_page;	/* NULL: not in the decode cache */
	std_bool top_byte_ignored;	/* TCR_EL1 or TCR_EL2 has a TBI bit set */
	std_bool tlb_not_global;	/* the TLB has such entries */
	Armv8aTlbEntry tlb[ARMV8A_LEVELS][ARMV8A_TLB_ENTRIES];
	Armv8aMemoryWindow memory_window;
	Armv8aExclusiveMonitor exclusive;
	Armv8aDecodePage *decode_pages[ARMV8A_DECODE_DIRECTORY_SIZE];
#ifdef ATHRILL_ENABLE_JIT
	struct Armv8aJitCoreTag *jit;	/* a64_jit.c */
	std_bool jit_code_written;	/* there are blocks to be thrown away */
	/* The mapping whose blocks run at a page's virtual address; NULL: look again */
	struct Armv8aJitMappingTag *jit_map[ARMV8A_LEVELS][ARMV8A_TLB_ENTRIES];
	std_bool jit_map_global[ARMV8A_LEVELS][ARMV8A_TLB_ENTRIES];	/* the mapping is for all ASIDs */
#endif
} TargetCoreType;

static inline std_bool armv8a_has_feature(const TargetCoreType *core, Armv8aFeature feature)
{
	return (core->processor == ARMV8A_CORTEX_A76)
		&& ((feature == ARMV8A_FEATURE_LRCPC) || (feature == ARMV8A_FEATURE_LSE));
}

/*
 * Whether other cores run in other threads at this moment. Then the core has
 * to stop (ARMV8A_E_ORDER) before it uses a device, or reads or changes what
 * belongs to another core or to all of them, but for the guest's memory.
 */
static inline std_bool armv8a_is_parallel(const TargetCoreType *core)
{
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
	return core->parallel;
#else
	(void)core;
	return FALSE;
#endif
}

/*
 * The page of the pc as code_address has it. One found for AArch32 has a bit
 * that no page of AArch64 has: that one needs no look at the state.
 */
static inline uint64 armv8a_code_address(const TargetCoreType *core)
{
	return (core->reg.pc & ~(uint64)ARMV8A_PAGE_MASK) | ((core->reg.pstate.mode != 0U) ? 0x400U : 0U);
}

static inline AthrillAddrType cpu_get_pc(const TargetCoreType *core)
{
	return core->reg.pc;
}

/* Where the core keeps R[n] of an AArch32 mode: x[...]. User mode has X0 to X14; it is the only one yet. */
static inline uint32 armv8a_register_place(uint32 mode, uint32 n)
{
	(void)mode;
	return n;
}

static inline uint32 armv8a_user_register(const TargetCoreType *core, uint32 n)
{
	return (uint32)core->reg.x[armv8a_register_place(core->reg.pstate.mode, n)];
}

/* The core's interface has a 32-bit stack pointer here. */
static inline uint32 cpu_get_sp(const TargetCoreType *core)
{
	return core->reg.pstate.mode ? armv8a_user_register(core, 13U) : (uint32)core->reg.sp;
}

#endif
