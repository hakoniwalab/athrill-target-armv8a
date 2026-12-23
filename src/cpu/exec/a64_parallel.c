/*
 * The instructions that matter between cores which run at the same time, each
 * in a thread of the host (DEBUG_FUNC_PARALLEL_CORES 1): the load- and
 * store-exclusives, and those that make an order.
 *
 * The order: a guest's load is one load of the host and a store is one store,
 * so the host's order holds where the guest has no rule. For the rules there is
 * the host's barrier
 * - in DMB, DSB, ISB and ERET;
 * - after LDAR, before STLR, and also after STLR and each store-exclusive, as a
 *   later LDAR may not come before them. LDAR itself then needs nothing before it.
 * Whatever makes the core stop orders everything: the threads wait for each
 * other. That is so for devices, TLBI and new code (armv8a_is_parallel()).
 *
 * The usual exclusives (athrill-arm-common) look whether the memory still has what
 * the load found, and then write: another thread may write in between. Here
 * both are one atomic operation of the host. And the monitor keeps the very
 * value the program got, not one read a second time.
 *
 * Where that is not enough (a device, no entry in the TLB, a page with
 * translated code), the core stops, and the usual executor does it while the
 * other cores stand still.
 */
#include "a64_exec.h"
#include "armv8a_memory.h"
#include "arm_common/a64_pseudo_ls.h"
#include <string.h>

typedef struct {
	uint32 bytes;		/* of each register: 1, 2, 4 or 8 */
	std_bool pair;
	uint32 size;		/* of the access */
	uint32 s;
	uint32 t;
	uint32 t2;
	uint32 n;
} ExclusiveType;

/* The class has its fields in the same places in all its instructions. */
static ExclusiveType decode(uint32 insn)
{
	ExclusiveType in;

	in.bytes = 1U << (insn >> 30U);
	in.pair = ((insn >> 21U) & 1U) != 0U;
	in.size = in.pair ? (2U * in.bytes) : in.bytes;
	in.s = (insn >> 16U) & 0x1FU;
	in.t2 = (insn >> 10U) & 0x1FU;
	in.n = (insn >> 5U) & 0x1FU;
	in.t = insn & 0x1FU;
	return in;
}

static Std_ReturnType run_usual(TargetCoreType *core, uint32 insn)
{
	return a64_generated_executors[a64_decode(insn)](core, insn);
}

/* ------------------------------------------------------------------ */
/* The host's memory */

static uint64 load(const uint8 *host, uint32 size)
{
	switch (size) {
	case 1U:
		return __atomic_load_n(host, __ATOMIC_SEQ_CST);
	case 2U:
		return __atomic_load_n((const uint16 *)(const void *)host, __ATOMIC_SEQ_CST);
	case 4U:
		return __atomic_load_n((const uint32 *)(const void *)host, __ATOMIC_SEQ_CST);
	default:
		return __atomic_load_n((const uint64 *)(const void *)host, __ATOMIC_SEQ_CST);
	}
}

/* Writes when the memory has what is expected; FALSE: it does not. */
static std_bool compare_and_swap(uint8 *host, uint32 size, uint64 expected, uint64 value)
{
	uint8 expected8 = (uint8)expected;
	uint16 expected16 = (uint16)expected;
	uint32 expected32 = (uint32)expected;

	switch (size) {
	case 1U:
		return __atomic_compare_exchange_n(host, &expected8, (uint8)value, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	case 2U:
		return __atomic_compare_exchange_n((uint16 *)(void *)host, &expected16, (uint16)value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	case 4U:
		return __atomic_compare_exchange_n((uint32 *)(void *)host, &expected32, (uint32)value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	default:
		return __atomic_compare_exchange_n((uint64 *)(void *)host, &expected, value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	}
}

/*
 * The same for 16 bytes, with the host's own instructions: compilers call a
 * library for them, and it may use a lock that other accesses do not know.
 */
#if defined(__aarch64__)
#define HAS_SWAP_16 1

static std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	uint64 low;
	uint64 high;
	uint32 failed;

	do {
		__asm__ volatile("ldaxp %0, %1, [%2]" : "=&r"(low), "=&r"(high) : "r"(host) : "memory");
		if ((low != expected[0]) || (high != expected[1])) {
			__asm__ volatile("clrex");
			return FALSE;
		}
		__asm__ volatile("stlxp %w0, %1, %2, [%3]" : "=&r"(failed) : "r"(value[0]), "r"(value[1]), "r"(host) : "memory");
	} while (failed != 0U);
	return TRUE;
}
#elif defined(__x86_64__)
#define HAS_SWAP_16 1

static std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	uint64 low = expected[0];
	uint64 high = expected[1];
	uint8 swapped;

	__asm__ volatile("lock cmpxchg16b %1\n\tsete %0"
		: "=q"(swapped), "+m"(*(uint8 (*)[16])host), "+a"(low), "+d"(high)
		: "b"(value[0]), "c"(value[1]) : "cc", "memory");
	return swapped != 0U;
}
#else
#define HAS_SWAP_16 0

static std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	(void)host;
	(void)expected;
	(void)value;
	return FALSE;
}
#endif

/* ------------------------------------------------------------------ */
/* The instructions */

/* LDXR, LDXRB, LDXRH, LDXP and the ones with A: a64_pseudo_ldxr() */
static Std_ReturnType exec_load_exclusive(TargetCoreType *core, uint32 insn)
{
	const ExclusiveType in = decode(insn);
	const uint8 *host;
	uint64 address;
	uint64 data[2] = { 0U, 0U };
	uint32 i;
	Std_ReturnType err;

	if (!armv8a_is_parallel(core)) {
		return run_usual(core, insn);
	}
	err = A64LoadStoreBase(core, in.n, &address);
	if (err != STD_E_OK) {
		return err;
	}
	host = armv8a_memory_pointer(core, address, in.size, A64AccessType_EXCLUSIVE, FALSE);
	if (host == NULL) {
		return ARMV8A_E_ORDER;
	}
	/* The halves of a pair may be of two times: then the store fails, as the architecture says. */
	for (i = 0U; i < (in.pair ? 2U : 1U); i++) {
		data[i] = load(&host[i * in.bytes], in.bytes);
		memcpy(&core->exclusive.data[i * in.bytes], &data[i], in.bytes);
	}
	core->exclusive.valid = TRUE;
	core->exclusive.address = address;
	core->exclusive.size = in.size;
	core->exclusive.host = host;
	if (in.pair) {
		A64XZRWrite(core, in.t2, 64U, data[1]);
	}
	A64XZRWrite(core, in.t, 64U, data[0]);
	return STD_E_OK;
}

static std_bool store(const TargetCoreType *core, const ExclusiveType *in, uint8 *host)
{
	uint64 value[2];
	uint64 expected[2] = { 0U, 0U };

	value[0] = A64XZR(core, in->t, 8U * in->bytes);
	value[1] = in->pair ? A64XZR(core, in->t2, 8U * in->bytes) : 0U;
	memcpy(expected, core->exclusive.data, in->size);
	if (in->size == 16U) {
		return compare_and_swap_16(host, expected, value);
	}
	if (in->pair) {
		value[0] = (value[1] << 32U) | value[0];
	}
	return compare_and_swap(host, in->size, expected[0], value[0]);
}

/* STXR, STXRB, STXRH, STXP and the ones with L: a64_pseudo_stxr() */
static Std_ReturnType exec_store_exclusive(TargetCoreType *core, uint32 insn)
{
	const ExclusiveType in = decode(insn);
	const Armv8aExclusiveMonitor *monitor = &core->exclusive;
	uint8 *host;
	uint64 address;
	uint32 status = 1U;
	Std_ReturnType err;

	if (!armv8a_is_parallel(core)) {
		return run_usual(core, insn);
	}
	err = A64LoadStoreBase(core, in.n, &address);
	if (err != STD_E_OK) {
		return err;
	}
	if ((address & (in.size - 1U)) != 0U) {
		return A64AlignmentFault(core, address, TRUE);
	}
	if (monitor->valid && (monitor->address == address) && (monitor->size == in.size)) {
		host = armv8a_memory_pointer(core, address, in.size, A64AccessType_EXCLUSIVE, TRUE);
		if ((host == NULL) || (monitor->host == NULL) || ((in.size == 16U) && (HAS_SWAP_16 == 0))) {
			return ARMV8A_E_ORDER;
		}
		status = store(core, &in, host) ? 0U : 1U;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	}
	core->exclusive.valid = FALSE;
	A64XZRWrite(core, in.s, 32U, status);
	return STD_E_OK;
}

/* DMB and DSB of any kind, and ISB: always the strongest one */
static Std_ReturnType exec_barrier(TargetCoreType *core, uint32 insn)
{
	(void)core;
	(void)insn;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	return STD_E_OK;
}

/* LDAR and ERET: what follows is read later. */
static Std_ReturnType exec_then_barrier(TargetCoreType *core, uint32 insn)
{
	Std_ReturnType err = run_usual(core, insn);

	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	return err;
}

/* STLR */
static Std_ReturnType exec_store_release(TargetCoreType *core, uint32 insn)
{
	Std_ReturnType err;

	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	err = run_usual(core, insn);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	return err;
}

A64Executor a64_find_parallel_executor(A64DecodeId id)
{
	switch (id) {
	case A64_DMB_BO_barriers:
	case A64_DSB_BO_barriers:
	case A64_ISB_BI_barriers:
		return exec_barrier;
	case A64_LDARB_LR32_ldstord:
	case A64_LDARH_LR32_ldstord:
	case A64_LDAR_LR32_ldstord:
	case A64_LDAR_LR64_ldstord:
	case A64_ERET_64E_branch_reg:
		return exec_then_barrier;
	case A64_STLRB_SL32_ldstord:
	case A64_STLRH_SL32_ldstord:
	case A64_STLR_SL32_ldstord:
	case A64_STLR_SL64_ldstord:
		return exec_store_release;
	case A64_LDXP_LP32_ldstexclp:
	case A64_LDAXP_LP32_ldstexclp:
	case A64_LDXP_LP64_ldstexclp:
	case A64_LDAXP_LP64_ldstexclp:
	case A64_LDXRB_LR32_ldstexclr:
	case A64_LDAXRB_LR32_ldstexclr:
	case A64_LDXRH_LR32_ldstexclr:
	case A64_LDAXRH_LR32_ldstexclr:
	case A64_LDXR_LR32_ldstexclr:
	case A64_LDAXR_LR32_ldstexclr:
	case A64_LDXR_LR64_ldstexclr:
	case A64_LDAXR_LR64_ldstexclr:
		return exec_load_exclusive;
	case A64_STXP_SP32_ldstexclp:
	case A64_STLXP_SP32_ldstexclp:
	case A64_STXP_SP64_ldstexclp:
	case A64_STLXP_SP64_ldstexclp:
	case A64_STXRB_SR32_ldstexclr:
	case A64_STLXRB_SR32_ldstexclr:
	case A64_STXRH_SR32_ldstexclr:
	case A64_STLXRH_SR32_ldstexclr:
	case A64_STXR_SR32_ldstexclr:
	case A64_STLXR_SR32_ldstexclr:
	case A64_STXR_SR64_ldstexclr:
	case A64_STLXR_SR64_ldstexclr:
		return exec_store_exclusive;
	default:
		return NULL;
	}
}
