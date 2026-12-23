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

/*
 * Decode cache: for each 4 KiB page of code an array with one entry per
 * instruction, allocated when the page is first run and found through a
 * directory indexed by the page number. Pages that share a slot replace
 * each other. An entry is used only while the instruction in memory is still
 * the one it was decoded from.
 */
#define ARMV8A_DECODE_PAGE_SHIFT 12U
#define ARMV8A_DECODE_PAGE_SIZE (1U << ARMV8A_DECODE_PAGE_SHIFT)
#define ARMV8A_DECODE_PAGE_ENTRIES (ARMV8A_DECODE_PAGE_SIZE / 4U)
#define ARMV8A_DECODE_DIRECTORY_SIZE 4096U

typedef struct {
	uint32 insn;
	A64Executor execute;	/* NULL: not decoded yet */
} Armv8aDecodedInsn;

typedef struct {
	uint64 base;
	const uint8 *code;	/* the page's instructions in the host */
	Armv8aDecodedInsn entries[ARMV8A_DECODE_PAGE_ENTRIES];
} Armv8aDecodePage;

/* The ROM or RAM region the core accessed last, for direct loads and stores */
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
	std_bool is_halt;
	const char *fault;	/* why the simulator stopped the core; NULL: running */
	uint64 fault_address;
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
