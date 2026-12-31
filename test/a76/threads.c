/* Four cores use the executors on one page of RAM. */
#include "../cpu_fixture.h"
#include "std_cpu_ops.h"
#include "a64_exec.h"
#include "a64_jit.h"
#include "armv8a_atomic.h"
#include "armv8a_memory.h"
#include "armv8a_system.h"
#include "armv8a_tlb.h"
#include "arm_common/a64_pseudo_exception.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define CORES 4U
#define ROUNDS 12000U
#define DATA 0x4000U
#define ADD (DATA + 0x00U)
#define BITS (DATA + 0x40U)
#define TOKEN (DATA + 0x60U)
#define MAXIMUM (DATA + 0x68U)
#define MINIMUM (DATA + 0x70U)
#define CAS (DATA + 0x78U)
#define PAIR32 (DATA + 0x80U)
#define PAIR64 (DATA + 0x90U)
#define FLAG (DATA + 0xA0U)
#define MESSAGE (DATA + 0xA8U)

/* X6 is the address. The LSE operands are X2 and X4, or pairs starting there. */
#define LDADD 0xF82200C4U
#define SWP 0xF82280C4U
#define SWPL 0xF86280C4U
#define LDADDL 0xF86200C4U
#define LDADDA 0xF8A200C4U
#define LDAPR 0xF8BFC0C4U
#define LDXR 0xC85F7CC3U
#define STXR 0xC8057CC4U
#define LDXP 0x887F0CC2U
#define STXP 0x882714C4U

static uint64 added[CORES][4][ROUNDS];
static uint64 tokens[CORES][ROUNDS];
static uint8 seen[CORES * ROUNDS + 1U];
static uint32 start;

static void fail(const char *reason)
{
	fprintf(stderr, "%s\n", reason);
	exit(1);
}

static uint64 read64(uint32 address)
{
	return armv8a_host_read(memory + address, 8U);
}

static void execute(TargetCoreType *core, uint32 word)
{
	if (a64_find_executor(word)(core, word) != STD_E_OK) {
		fprintf(stderr, "core %u: %08x at %llx failed\n", (uint32)core->core_id, word, core->reg.x[6]);
		exit(1);
	}
}

static uint64 update(TargetCoreType *core, uint32 word, uint64 value)
{
	core->reg.x[2] = value;
	execute(core, word);
	return core->reg.x[4];
}

static uint32 rounds(uint32 size)
{
	return (size == 0U) ? 63U : ROUNDS;
}

static uint64 exclusive_add(TargetCoreType *core, uint32 size)
{
	do {
		execute(core, (LDXR & 0x3FFFFFFFU) | (size << 30U));
		core->reg.x[4] = core->reg.x[3] + 1U;
		execute(core, (STXR & 0x3FFFFFFFU) | (size << 30U));
	} while (core->reg.x[5] != 0U);
	return core->reg.x[3];
}

/* Every successful addition must return a different number, even when
 * an exclusive store wins between the load and the swap. */
static void add(TargetCoreType *core)
{
	uint32 id = core->core_id;
	uint32 size;
	uint32 i;

	for (size = 0U; size < 4U; size++) {
		uint32 word = 0x382200C4U | (size << 30U);

		core->reg.x[6] = ADD + size * 8U;
		for (i = 0U; i < rounds(size); i++) {
			added[id][size][i] = (id == 0U) ? exclusive_add(core, size) : update(core, word, 1U);
		}
	}
}

static void bits_and_limits(TargetCoreType *core)
{
	uint64 bit = 1ULL << core->core_id;
	uint32 i;

	for (i = 0U; i < ROUNDS; i++) {
		core->reg.x[6] = BITS;
		if ((update(core, LDADD | 0x3000U, bit) & bit) != 0U) {
			fail("LDSET found its bit set");
		}
		if ((update(core, LDADD | 0x1000U, bit) & bit) == 0U) {
			fail("LDCLR lost its bit");
		}
		core->reg.x[6] = BITS + 8U;
		if (((update(core, LDADD | 0x2000U, bit) & bit) != 0U) != ((i & 1U) != 0U)) {
			fail("LDEOR lost its bit");
		}
		core->reg.x[6] = MAXIMUM;
		update(core, LDADD | 0x4000U, i + core->core_id);	/* LDSMAX */
		core->reg.x[6] = MINIMUM;
		update(core, LDADD | 0x7000U, ROUNDS - i + core->core_id);	/* LDUMIN */
	}
}

static void swap(TargetCoreType *core)
{
	uint32 id = core->core_id;
	uint32 i;

	core->reg.x[6] = TOKEN;
	for (i = 0U; i < ROUNDS; i++) {
		tokens[id][i] = update(core, SWP, 1U + id * ROUNDS + i);
	}
}

static void compare(TargetCoreType *core)
{
	uint64 *x = core->reg.x;
	uint32 i;

	x[6] = CAS;
	x[2] = 0U;
	for (i = 0U; i < ROUNDS; i++) {
		if (core->core_id == 0U) {
			exclusive_add(core, 3U);
			continue;
		}
		do {
			x[4] = x[2] + 1U;
			execute(core, 0xC8A27CC4U);	/* CAS */
		} while (x[2] + 1U != x[4]);
		x[2] = x[4];
	}
}

static void exclusive_pair(TargetCoreType *core, uint32 width)
{
	uint64 *x = core->reg.x;

	do {
		execute(core, LDXP | width);
		x[4] = x[2] + 1U;
		x[5] = 3U * x[4];
		execute(core, STXP | width);
	} while (x[7] != 0U);
}

static void pairs(TargetCoreType *core, uint32 address, uint32 width)
{
	uint64 *x = core->reg.x;
	uint32 word = 0x08227CC4U | width;
	uint32 i;

	x[6] = address;
	for (i = 0U; i < ROUNDS; i++) {
		if (core->core_id == 0U) {
			exclusive_pair(core, width);
			continue;
		}
		/* The compare must fail. The two returned halves must still agree. */
		x[2] = UINT64_MAX;
		x[3] = UINT64_MAX;
		x[4] = 0U;
		x[5] = 0U;
		do {
			execute(core, word);
			if ((x[2] > CORES * ROUNDS) || (x[3] != 3U * x[2])) {
				fprintf(stderr, "CASP at %x returned a torn pair: %llu, %llu\n", address, x[2], x[3]);
				exit(1);
			}
			if (x[2] + 1U == x[4]) {
				break;
			}
			x[4] = x[2] + 1U;
			x[5] = 3U * x[4];
		} while (TRUE);
	}
}

/* The reader clears the flag only after reading the data. */
static void message(TargetCoreType *core, uint32 release, uint32 acquire)
{
	uint32 i;

	core->reg.x[6] = FLAG;
	for (i = 1U; i <= ROUNDS; i++) {
		if (core->core_id == 0U) {
			while (update(core, LDAPR, 0U) != 0U) {
			}
			if (armv8a_memory_write(core, MESSAGE, 8U, A64AccessType_NORMAL, i) != STD_E_OK
				|| update(core, release, 1U) != 0U) {
				fail("message write");
			}
		}
		else {
			uint64 value;

			while (update(core, acquire, 0U) == 0U) {
			}
			if ((armv8a_memory_read(core, MESSAGE, 8U, A64AccessType_NORMAL, &value) != STD_E_OK)
				|| (value != i) || (update(core, SWPL, 0U) != 1U)) {
				fail("message read");
			}
		}
	}
}

static void *worker(void *arg)
{
	TargetCoreType *core = arg;

	while (__atomic_load_n(&start, __ATOMIC_ACQUIRE) == 0U) {
	}
	add(core);
	bits_and_limits(core);
	swap(core);
	compare(core);
	pairs(core, PAIR32, 0U);
	if (HAS_SWAP_16) {
		pairs(core, PAIR64, 0x40000000U);
	}
	if (core->core_id < 2U) {
		message(core, SWPL, LDAPR);
		message(core, LDADDL, LDADDA);
	}
	return NULL;
}

static void once(uint64 value, uint32 limit, const char *reason)
{
	if ((value >= limit) || seen[value]) {
		fail(reason);
	}
	seen[value] = 1U;
}

static void check(void)
{
	uint32 sum = CORES * ROUNDS;
	uint32 size;
	uint32 id;
	uint32 i;

	for (size = 0U; size < 4U; size++) {
		uint32 count = rounds(size);

		if (read64(ADD + size * 8U) != CORES * count) {
			fail("wrong LDADD sum");
		}
		memset(seen, 0, sizeof(seen));
		for (id = 0U; id < CORES; id++) {
			for (i = 0U; i < count; i++) {
				once(added[id][size][i], CORES * count, "wrong LDADD old value");
			}
		}
	}
	memset(seen, 0, sizeof(seen));
	for (id = 0U; id < CORES; id++) {
		for (i = 0U; i < ROUNDS; i++) {
			once(tokens[id][i], sum + 1U, "lost or doubled SWP token");
		}
	}
	once(read64(TOKEN), sum + 1U, "wrong last SWP token");
	if ((read64(BITS) != 0U) || (read64(BITS + 8U) != 0U)
		|| (read64(MAXIMUM) != ROUNDS + CORES - 2U) || (read64(MINIMUM) != 1U)) {
		fail("wrong bits or limits");
	}
	if ((read64(CAS) != sum) || (read64(PAIR32) != (sum | ((uint64)(3U * sum) << 32U)))
		|| (HAS_SWAP_16 && ((read64(PAIR64) != sum) || (read64(PAIR64 + 8U) != 3U * sum)))) {
		fail("wrong CAS or CASP sum");
	}
}

static void stopped(TargetCoreType *core, uint32 address, uint32 word)
{
	static uint8 before[RAM_SIZE];
	CpuRegisterType reg;

	core->reg.x[6] = address;
	core->reg.x[2] = 1U;
	core->reg.x[4] = UINT64_MAX;
	reg = core->reg;
	memcpy(before, memory, sizeof(before));
	if ((a64_find_executor(word)(core, word) != ARMV8A_E_ORDER)
		|| memcmp(&reg, &core->reg, sizeof(reg)) || memcmp(before, memory, sizeof(before))
		|| (device_writes != 0U)) {
		fail("atomic access did not stop cleanly");
	}
}

static void faults(TargetCoreType *core)
{
	uint32 word = 0x48227CC4U;	/* CASP of two X registers */

	stopped(core, DATA, LDADD);
	stopped(core, DEVICE, SWP);
	core->parallel = FALSE;
	if (armv8a_memory_read_slow(core, DEVICE, 8U, A64AccessType_NORMAL, &core->reg.x[0]) != STD_E_OK) {
		fail("device setup");
	}
	core->parallel = TRUE;
	stopped(core, DEVICE, word);
#ifdef ATHRILL_ENABLE_JIT
	{
		uint32 code = 0x91000400U;	/* ADD X0, X0, #1 */
		std_bool begin = TRUE;
		Std_ReturnType err = STD_E_OK;

		core->parallel = FALSE;
		core->reg.pc = 0x1000U;
		armv8a_host_write(memory + 0x1000U, 4U, code);
		armv8a_host_write(memory + 0x1004U, 4U, 0xD4200000U);
		if ((armv8a_fetch_page(core) != STD_E_OK)
			|| (a64_jit_run(core, 1U, &test_clock, &begin, &err) != 1U) || !a64_jit_has_code(0x1000U)
			|| (armv8a_memory_read_slow(core, 0x1000U, 8U, A64AccessType_NORMAL, &core->reg.x[0]) != STD_E_OK)
			|| (armv8a_memory_pointer(core, 0x1000U, 8U, A64AccessType_NORMAL, FALSE) == NULL)) {
			fail("translated page setup");
		}
		core->parallel = TRUE;
		stopped(core, 0x1000U, LDADD);
	}
#endif
	core->reg.x[6] = DATA + 8U;
	if ((a64_find_executor(word)(core, word) != A64_E_EXCEPTION)
		|| (core->reg.system[A64_SYSREG_ESR_EL2] != 0x96000021U)
		|| (core->reg.system[A64_SYSREG_FAR_EL2] != DATA + 8U)) {
		fail("unaligned CASP");
	}
}

int main(void)
{
	pthread_t threads[CORES - 1U];
	uint32 i;

	core_num = CORES;
	virtual_cpu.core_id_num = CORES;
	cpu_init();
	a64_use_parallel_executors();
	for (i = 0U; i < CORES; i++) {
		TargetCoreType *core = &virtual_cpu.cores[i].core;
		uint64 value;

		armv8a_system_set_processor(core, ARMV8A_CORTEX_A76);
		if (i == 0U) {
			core->parallel = TRUE;
			faults(core);
			cpu_reset(0U);
			armv8a_system_set_processor(core, ARMV8A_CORTEX_A76);
		}
		if (armv8a_memory_read_slow(core, DATA, 8U, A64AccessType_NORMAL, &value) != STD_E_OK) {
			fail("RAM setup");
		}
		core->parallel = TRUE;
		if (!HAS_SWAP_16) {
			stopped(core, PAIR64, 0x48227CC4U);
		}
		if ((i != 0U) && pthread_create(&threads[i - 1U], NULL, worker, core)) {
			fail("pthread_create");
		}
	}
	armv8a_host_write(memory + MAXIMUM, 8U, UINT64_MAX);
	armv8a_host_write(memory + MINIMUM, 8U, UINT64_MAX);
	__atomic_store_n(&start, 1U, __ATOMIC_RELEASE);
	worker(&virtual_cpu.cores[0].core);
	for (i = 0U; i < CORES - 1U; i++) {
		if (pthread_join(threads[i], NULL)) {
			fail("pthread_join");
		}
	}
	check();
	armv8a_cpu_destroy();
	return 0;
}
