/* Identification registers at EL2 and guest MRS at EL1. */
#include "../cpu_fixture.h"
#include "std_cpu_ops.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "armv8a_system.h"
#include <stdio.h>

static uint32 failures;

static uint64 read_register(TargetCoreType *core, uint32 id)
{
	uint64 value = 0U;

	if (A64SystemRead(core, id, &value) != STD_E_OK) {
		fprintf(stderr, "core %u: cannot read register %u\n", (uint32)core->core_id, id);
		failures++;
	}
	return value;
}

static void check(TargetCoreType *core, uint32 id, uint64 expected)
{
	uint64 value = read_register(core, id);

	if (value != expected) {
		fprintf(stderr, "processor %u, core %u, register %u: %llx, expected %llx\n",
			(uint32)core->processor, (uint32)core->core_id, id, value, expected);
		failures++;
	}
}

static void test_isar(TargetCoreType *core, Armv8aProcessor processor)
{
	uint64 isar0 = (processor == ARMV8A_CORTEX_A76) ? 0x00210000U : 0x00010000U;
	uint64 isar1 = (processor == ARMV8A_CORTEX_A76) ? 0x00100000U : 0U;
	uint64 *system = core->reg.system;

	check(core, A64_SYSREG_ID_AA64ISAR0_EL1, isar0);
	check(core, A64_SYSREG_ID_AA64ISAR1_EL1, isar1);
	armv8a_host_write(&memory[0x1000U], 4U, 0xD5380600U);	/* MRS X0, ID_AA64ISAR0_EL1 */
	armv8a_host_write(&memory[0x1004U], 4U, 0xD5380621U);	/* MRS X1, ID_AA64ISAR1_EL1 */
	core->reg.pc = 0x1000U;
	core->reg.pstate.el = 1U;
	system[A64_SYSREG_HCR_EL2] = 0x80000000U;
	core->reg.x[0] = UINT64_MAX;
	core->reg.x[1] = UINT64_MAX;
	if ((cpu_supply_clock(core->core_id) != STD_E_OK) || (cpu_supply_clock(core->core_id) != STD_E_OK)
		|| (core->reg.x[0] != isar0) || (core->reg.x[1] != isar1) || (core->reg.pstate.el != 1U)) {
		fprintf(stderr, "processor %u: wrong ISAR at EL1\n", (uint32)processor);
		failures++;
	}
	core->reg.pc = 0x1000U;
	core->reg.x[0] = UINT64_MAX;
	system[A64_SYSREG_HCR_EL2] |= 0x40000U;	/* TID3 */
	if ((cpu_supply_clock(core->core_id) != STD_E_OK) || (core->reg.pstate.el != 2U)
		|| (system[A64_SYSREG_ESR_EL2] != 0x6230000DU) || (system[A64_SYSREG_ELR_EL2] != 0x1000U)
		|| (core->reg.x[0] != UINT64_MAX)) {
		fprintf(stderr, "processor %u: wrong ISAR0 trap at EL2\n", (uint32)processor);
		failures++;
	}
	system[A64_SYSREG_HCR_EL2] = 0U;
}

static void test_processor(TargetCoreType *core, Armv8aProcessor processor)
{
	static const struct {
		uint32 midr;
		uint32 mpidr[2];	/* cores 0 and 3 */
		uint32 mmfr0;
		uint32 clidr;
		uint32 ctr;
		uint32 ccsidr[5];
		uint32 idcode;
	} expected[] = {
		[ARMV8A_CORTEX_A72] = {
			0x410FD083U, { 0x80000000U, 0x80000003U }, 0x1024U, 0x0A200023U, 0x8444C004U,
			{ 0x701FE00AU, 0x201FE012U, 0x707FE07AU, 0U, 0U }, 0x02U
		},
		[ARMV8A_CORTEX_A53] = {
			0x410FD034U, { 0x80000000U, 0x80000003U }, 0x1022U, 0x0A200023U, 0x84448004U,
			{ 0x700FE01AU, 0x201FE00AU, 0x701FE07AU, 0U, 0U }, 0x03U
		},
		[ARMV8A_CORTEX_A76] = {
			0x414FD0B1U, { 0x81000000U, 0x81000300U }, 0x00101022U, 0xC3000123U, 0x8444C004U,
			{ 0x701FE01AU, 0x201FE01AU, 0x707FE03AU, 0U, 0x70FFE07AU }, 0x0BU
		},
	};
	uint32 mpidr = expected[processor].mpidr[core->core_id == 3U];
	uint32 granule = (processor == ARMV8A_CORTEX_A76) ? 14U : 12U;
	uint32 i;

	armv8a_system_set_processor(core, processor);
	test_isar(core, processor);
	check(core, A64_SYSREG_MIDR_EL1, expected[processor].midr);
	check(core, A64_SYSREG_VPIDR_EL2, expected[processor].midr);
	check(core, A64_SYSREG_MPIDR_EL1, mpidr);
	check(core, A64_SYSREG_VMPIDR_EL2, mpidr);
	check(core, A64_SYSREG_ID_AA64MMFR0_EL1, expected[processor].mmfr0);
	if ((a64_granule_bits(core, 2U, FALSE) != granule) || (a64_granule_bits(core, 1U, TRUE) != granule)) {
		fprintf(stderr, "processor %u: expected %u bits for TG0 = 2 and TG1 = 1\n", (uint32)processor, granule);
		failures++;
	}
	check(core, A64_SYSREG_ID_AA64PFR0_EL1, aarch32_enabled ? 0x112U : 0x111U);
	check(core, A64_SYSREG_CLIDR_EL1, expected[processor].clidr);
	check(core, A64_SYSREG_CTR_EL0, expected[processor].ctr);
	check(core, A64_SYSREG_PMCR_EL0, 0x41003000U | (expected[processor].idcode << 16U));
	for (i = 0U; i < 5U; i++) {
		core->reg.system[A64_SYSREG_CSSELR_EL1] = i;
		check(core, A64_SYSREG_CCSIDR_EL1, expected[processor].ccsidr[i]);
	}
	core->reg.system[A64_SYSREG_CSSELR_EL1] = 5U;
	check(core, A64_SYSREG_CCSIDR_EL1, 0U);
}

/* A device may start within a page: the core looks for memory where the access is, not at the page's start. */
static void test_device_within_page(TargetCoreType *core)
{
	uint64 value;

	window_address = 0U;
	if ((armv8a_memory_read(core, DEVICE + 0x500U, 4U, A64AccessType_NORMAL, &value) != STD_E_OK)
		|| (window_address != DEVICE + 0x500U)) {
		fprintf(stderr, "device within a page: looked for memory at %llx\n", (unsigned long long)window_address);
		failures++;
	}
}

/* A single level 3 table maps two 16 KiB pages. Fetch each of their 4 KiB parts into the TLB. */
static void test_invalidation(TargetCoreType *core)
{
	uint32 i;

	armv8a_system_set_processor(core, ARMV8A_CORTEX_A76);
	core->reg.pstate.el = 1U;
	core->reg.system[A64_SYSREG_TCR_EL1] = 39U | (2U << 14U);
	core->reg.system[A64_SYSREG_TTBR0_EL1] = 0x4000U;
	core->reg.system[A64_SYSREG_SCTLR_EL1] = A64_SCTLR_M;
	armv8a_host_write(&memory[0x4000U], 8U, 0x8000U | A64_DESC_AF | A64_DESC_VALID | A64_DESC_TABLE);
	armv8a_host_write(&memory[0x4008U], 8U, 0xC000U | A64_DESC_AF | A64_DESC_VALID | A64_DESC_TABLE);
	for (i = 0U; i < 8U; i++) {
		core->reg.pc = i * ARMV8A_PAGE_SIZE;
		if ((armv8a_fetch_page(core) != STD_E_OK) || (core->code_physical != 0x8000U + core->reg.pc)) {
			fprintf(stderr, "16 KiB: fetch of part %u failed\n", i);
			failures++;
			return;
		}
	}
	if ((A64SystemWrite(core, A64_SYSOP_TLBI_VAE1, 2U) != STD_E_OK) || (core->code_address != ARMV8A_TLB_NONE)) {
		fprintf(stderr, "16 KiB: TLBI VAE1 failed\n");
		failures++;
	}
	for (i = 0U; i < 8U; i++) {
		Armv8aTlbEntry *entry = armv8a_tlb_entry(core, 1U, i * ARMV8A_PAGE_SIZE);

		if (((entry->page & ARMV8A_TLB_VALID) != 0U) != (i >= 4U)) {
			fprintf(stderr, "16 KiB: wrong TLB entry for part %u after TLBI VAE1\n", i);
			failures++;
		}
	}
}

int main(void)
{
	uint32 enabled;
	uint32 id;

	core_num = 4;
	virtual_cpu.core_id_num = 4U;
	cpu_init();
	for (id = 0U; id <= 3U; id += 3U) {
		TargetCoreType *core = &virtual_cpu.cores[id].core;

		for (enabled = 0U; enabled < 2U; enabled++) {
			aarch32_enabled = (enabled != 0U);
			cpu_reset(id);
			test_processor(core, ARMV8A_CORTEX_A72);
			test_processor(core, ARMV8A_CORTEX_A53);
			test_processor(core, ARMV8A_CORTEX_A76);
			test_processor(core, ARMV8A_CORTEX_A72);
		}
	}
	cpu_reset(0U);
	test_device_within_page(&virtual_cpu.cores[0].core);
	test_invalidation(&virtual_cpu.cores[0].core);
	armv8a_cpu_destroy();
	return failures ? 1 : 0;
}
