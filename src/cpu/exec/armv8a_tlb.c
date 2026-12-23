/*
 * TLB maintenance. It forgets at least what the architecture asks for: the
 * TLB has the current ASID's translations only, and stage 2 has none of its
 * own.
 */
#include "armv8a_tlb.h"
#include "a64_jit.h"
#include "arm_common/a64_system.h"
#include "cpu.h"
#include "cpu_config_ops.h"

#define VA_COMPARED 0x00FFFFFFFFFFF000ULL	/* by address: VA[55:12] */
#define HCR_FB (1ULL << 9U)			/* EL1's maintenance is Inner Shareable */

static void forget(Armv8aTlbEntry *entry, uint32 index)
{
	uint64 none = armv8a_tlb_none((uint64)index << ARMV8A_PAGE_SHIFT);

	entry->read_tag = none;
	entry->write_tag = none;
	entry->execute_tag = none;
	entry->page = 0U;
}

void armv8a_tlb_flush(TargetCoreType *core)
{
	uint32 el;
	uint32 i;

	for (el = 0U; el < ARMV8A_LEVELS; el++) {
		for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
			forget(&core->tlb[el][i], i);
		}
	}
	core->tlb_not_global = FALSE;
	core->code_address = ARMV8A_TLB_NONE;
	a64_jit_forget_addresses(core);
}

void armv8a_tlb_flush_not_global(TargetCoreType *core)
{
	uint32 el;
	uint32 i;

	if (core->tlb_not_global) {
		for (el = 0U; el < 2U; el++) {
			for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
				if ((core->tlb[el][i].page & ARMV8A_TLB_NOT_GLOBAL) != 0U) {
					forget(&core->tlb[el][i], i);
				}
			}
		}
	}
	core->tlb_not_global = FALSE;
	core->code_address = ARMV8A_TLB_NONE;
}

/* A block has many entries: each whose page or block contains the address goes. */
static void flush_address(TargetCoreType *core, uint64 address)
{
	uint32 el;
	uint32 i;

	for (el = 0U; el < ARMV8A_LEVELS; el++) {
		for (i = 0U; i < ARMV8A_TLB_ENTRIES; i++) {
			Armv8aTlbEntry *entry = &core->tlb[el][i];

			if (((entry->page ^ address) & VA_COMPARED & ~entry->mask) == 0U) {
				forget(entry, i);
			}
		}
	}
	core->code_address = ARMV8A_TLB_NONE;
}

/* What a TLBI does to the TLB of one core */
typedef enum {
	Maintenance_NONE = 0,
	Maintenance_ALL,
	Maintenance_ASID,
	Maintenance_ADDRESS,
} MaintenanceType;

/* The instruction as what it does and whom it reaches */
static MaintenanceType decode_maintenance(uint32 id, std_bool *shareable)
{
	*shareable = FALSE;
	switch (id) {
	case A64_SYSOP_TLBI_VAE1IS:
	case A64_SYSOP_TLBI_VALE1IS:
	case A64_SYSOP_TLBI_VAAE1IS:
	case A64_SYSOP_TLBI_VAALE1IS:
	case A64_SYSOP_TLBI_VAE2IS:
	case A64_SYSOP_TLBI_VALE2IS:
		*shareable = TRUE;
		return Maintenance_ADDRESS;
	case A64_SYSOP_TLBI_VAE1:
	case A64_SYSOP_TLBI_VALE1:
	case A64_SYSOP_TLBI_VAAE1:
	case A64_SYSOP_TLBI_VAALE1:
	case A64_SYSOP_TLBI_VAE2:
	case A64_SYSOP_TLBI_VALE2:
		return Maintenance_ADDRESS;
	case A64_SYSOP_TLBI_ASIDE1IS:
		*shareable = TRUE;
		return Maintenance_ASID;
	case A64_SYSOP_TLBI_ASIDE1:
		return Maintenance_ASID;
	case A64_SYSOP_TLBI_VMALLE1IS:
	case A64_SYSOP_TLBI_VMALLS12E1IS:
	case A64_SYSOP_TLBI_ALLE1IS:
	case A64_SYSOP_TLBI_ALLE2IS:
		*shareable = TRUE;
		return Maintenance_ALL;
	case A64_SYSOP_TLBI_VMALLE1:
	case A64_SYSOP_TLBI_VMALLS12E1:
	case A64_SYSOP_TLBI_ALLE1:
	case A64_SYSOP_TLBI_ALLE2:
		return Maintenance_ALL;
	default:
		return Maintenance_NONE;
	}
}

static std_bool is_for_all_asids(uint32 id)
{
	switch (id) {
	case A64_SYSOP_TLBI_VAAE1IS:
	case A64_SYSOP_TLBI_VAALE1IS:
	case A64_SYSOP_TLBI_VAAE1:
	case A64_SYSOP_TLBI_VAALE1:
		return TRUE;
	default:
		return FALSE;
	}
}

/* The ASID in the operand matters to the JIT only: the TLB has the current one's translations. */
static void maintain_one(TargetCoreType *core, uint32 id, MaintenanceType maintenance, uint64 value)
{
	uint32 asid = is_for_all_asids(id) ? A64_JIT_ALL_ASIDS : (uint32)(value >> 48U);

	switch (maintenance) {
	case Maintenance_ADDRESS:
		flush_address(core, value << 12U);
		a64_jit_forget_address(core, value << 12U, asid);
		break;
	case Maintenance_ASID:
		armv8a_tlb_flush_not_global(core);
		a64_jit_forget_asid(core, asid);
		break;
	default:
		armv8a_tlb_flush(core);
		break;
	}
}

/*
 * The cores run one after the other in one thread, so the others' TLBs can be
 * changed at once; the DSB that follows has nothing to wait for. Cores in
 * threads of their own would need a request to each here.
 */
void armv8a_tlb_maintain(TargetCoreType *core, uint32 id, uint64 value)
{
	std_bool shareable;
	MaintenanceType maintenance = decode_maintenance(id, &shareable);
	int i;

	if (maintenance == Maintenance_NONE) {
		return;
	}
	if ((core->reg.pstate.el == 1U) && ((core->reg.system[A64_SYSREG_HCR_EL2] & HCR_FB) != 0U)) {
		shareable = TRUE;
	}
	if (!shareable) {
		maintain_one(core, id, maintenance, value);
		return;
	}
	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		maintain_one(&virtual_cpu.cores[i].core, id, maintenance, value);
	}
}
