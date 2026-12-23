/*
 * The Armv8-A core's state (AArch64).
 */
#ifndef ATHRILL_ARMV8A_TARGET_CPU_H
#define ATHRILL_ARMV8A_TARGET_CPU_H

#include "std_types.h"
#include "arm_common/a64_types.h"
#include "a64_sysreg.h"

#define ATHRILL_TARGET_ARCH "Armv8-A (AArch64)"
#define ATHRILL_TARGET_VERSION "0.1.0"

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

typedef struct {
	uint64 base;
	const uint8 *code;	/* the page's instructions in the host */
	Armv8aDecodedInsn entries[ARMV8A_DECODE_PAGE_ENTRIES];
#ifdef ATHRILL_ENABLE_JIT
	struct Armv8aJitPageTag *jit;	/* the blocks of host code (a64_jit.c); NULL: none */
#endif
} Armv8aDecodePage;

/*
 * The TLB: for each exception level a table of 4 KiB pages, indexed by the
 * page number. A tag is the virtual address of the page, and NONE when the
 * level may not access it that way. It holds translations of the current
 * ASID only: a write of TTBR0_EL1 or TTBR1_EL1 removes the ones that are not
 * global.
 */
#define ARMV8A_LEVELS 3U
#define ARMV8A_TLB_ENTRIES 256U
#define ARMV8A_TLB_NONE 0x800ULL	/* no page address, whatever an access adds below its alignment */
#define ARMV8A_TLB_SLOW 0x400ULL	/* in a tag: the level may access the page, but it is no memory of the host */

typedef struct {
	uint64 read_tag;
	uint64 write_tag;
	uint64 execute_tag;
	uint64 read_host;	/* the host's address of the page minus the virtual one; not with TLB_SLOW */
	uint64 write_host;
	uint64 physical;
	uint64 mask;		/* the size of the page or block in the table, minus 1 */
	uint64 page;		/* the virtual address, and the flags below */
} Armv8aTlbEntry;

#define ARMV8A_TLB_VALID 1U
#define ARMV8A_TLB_NOT_GLOBAL 2U
#define ARMV8A_TLB_DEVICE 4U	/* Device memory: accesses have to be aligned */

/* The ROM or RAM region found last */
typedef struct {
	std_bool valid;
	std_bool writable;
	uint64 start;
	uint64 end;
	uint8 *data;
} Armv8aMemoryWindow;

/* The local exclusive monitor */
typedef struct {
	std_bool valid;
	uint64 address;
	uint32 size;
} Armv8aExclusiveMonitor;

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

typedef struct TargetCoreTypeTag {
	CoreIdType core_id;
	CpuRegisterType reg;
	uint64 next_pc;		/* where execution goes on after this instruction */
	uint64 instructions;	/* since reset, the ones that took an exception included */
	uint64 vector;		/* the handler's address of the last exception */
	std_bool event;		/* the event register of WFE */
	uint32 interrupt_lines;	/* the physical interrupts, as bits of PSTATE.<A,I,F> */
	std_bool interrupts;	/* any interrupt, physical or virtual, may be pending */
	uint32 timer_lines;	/* the timers' interrupts, a bit for each A64TimerType */
	std_bool is_halt;
	const char *fault;	/* why the simulator stopped the core; NULL: running */
	uint64 fault_address;
	uint64 code_address;	/* the page of the pc; NONE: to be looked up */
	uint64 code_physical;
	Armv8aDecodePage *code_page;	/* NULL: not in the decode cache */
	std_bool top_byte_ignored;	/* TCR_EL1 or TCR_EL2 has a TBI bit set */
	std_bool tlb_not_global;	/* the TLB has such entries */
	Armv8aTlbEntry tlb[ARMV8A_LEVELS][ARMV8A_TLB_ENTRIES];
	Armv8aMemoryWindow memory_window;
	Armv8aExclusiveMonitor exclusive;
	Armv8aDecodePage *decode_pages[ARMV8A_DECODE_DIRECTORY_SIZE];
} TargetCoreType;

static inline AthrillAddrType cpu_get_pc(const TargetCoreType *core)
{
	return core->reg.pc;
}

/* The core's interface has a 32-bit stack pointer here. */
static inline uint32 cpu_get_sp(const TargetCoreType *core)
{
	return (uint32)core->reg.sp;
}

#endif
