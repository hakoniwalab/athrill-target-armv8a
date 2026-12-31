/*
 * What an allowed MRS, MSR or SYS does. Whether it is allowed is decided
 * before, by the generated access rules (src/cpu/decoder/a64_sysreg.c).
 */
#include "armv8a_system.h"
#include "armv8a_timer.h"
#include "armv8a_tlb.h"
#include "a64_jit.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "arm_common/a64_pseudo_system.h"
#include "arm_common/a64_pseudo_timer.h"
#include "cpu.h"
#include "cpu_config_ops.h"
#include "cpuemu_ops.h"
#include "device_access.h"

#define PMCR_IDENTIFICATION 0x41003000U	/* IMP, N = 6; and IDCODE of the processor */
#define PMCR_WRITABLE 0x59U		/* LC, X, D, E */
#define PMCR_C 0x4U
#define PMCR_P 0x2U
#define EVENT_COUNTERS 6U
#define PMU_COUNTER_BITS 0x8000003FU	/* the cycle counter and the event counters */
#define PMSELR_CYCLE_COUNTER 31U
#define OSLSR_OSLM 0x8U			/* the OS lock is implemented */
#define OSLSR_OSLK 0x2U
#define DBG_CLAIM_TAGS 0xFFU
#define DCZID_DZP 0x10U
#define HCR_VM_DC 0x1001U		/* stage 2 translation, and default cacheable */
#define RMR_RR 0x2U

typedef struct {
	uint32 id;
	uint64 value;
} RegisterValueType;

/*
 * The registers that are not zero after reset. The identification registers
 * have the Cortex-A72's values, which is the processor unless the board has another (Technical Reference Manual, and what the
 * Raspberry Pi 4's lacks), but tell what this simulator does not have: no
 * full AArch32 (ID_AA64PFR0_EL1: EL0 to EL2 are 1), no EL3, no big-endian data
 * (ID_AA64MMFR0_EL1.BigEnd is 0), no counted events (PMCEID).
 */
static const RegisterValueType reset_values[] = {
	{ A64_SYSREG_ID_PFR0_EL1, 0x00000131U },
	{ A64_SYSREG_ID_PFR1_EL1, 0x00011001U },
	{ A64_SYSREG_ID_DFR0_EL1, 0x03000006U },
	{ A64_SYSREG_ID_MMFR0_EL1, 0x10201105U },
	{ A64_SYSREG_ID_MMFR1_EL1, 0x40000000U },
	{ A64_SYSREG_ID_MMFR2_EL1, 0x01260000U },
	{ A64_SYSREG_ID_MMFR3_EL1, 0x02102211U },
	{ A64_SYSREG_ID_ISAR0_EL1, 0x02101110U },
	{ A64_SYSREG_ID_ISAR1_EL1, 0x13112111U },
	{ A64_SYSREG_ID_ISAR2_EL1, 0x21232042U },
	{ A64_SYSREG_ID_ISAR3_EL1, 0x01112131U },
	{ A64_SYSREG_ID_ISAR4_EL1, 0x00011142U },
	{ A64_SYSREG_ID_ISAR5_EL1, 0x00010001U },	/* no Cryptographic Extension */
	{ A64_SYSREG_MVFR0_EL1, 0x10110222U },
	{ A64_SYSREG_MVFR1_EL1, 0x12111111U },
	{ A64_SYSREG_MVFR2_EL1, 0x00000043U },
	{ A64_SYSREG_ID_AA64PFR0_EL1, 0x00000111U },
	{ A64_SYSREG_ID_AA64DFR0_EL1, 0x10305106U },
	{ A64_SYSREG_DCZID_EL0, 0x4U },			/* DC ZVA: 64 bytes */
	{ A64_SYSREG_OSLSR_EL1, OSLSR_OSLM | OSLSR_OSLK },
	{ A64_SYSREG_MDCR_EL2, EVENT_COUNTERS },	/* HPMN */
	{ A64_SYSREG_CNTHCTL_EL2, 0x3U },
	{ A64_SYSREG_RMR_EL2, 0x1U },			/* AArch64 */
};

/* The identification registers that depend on the processor. */
static const RegisterValueType cortex_a72_values[] = {
	{ A64_SYSREG_ID_AA64ISAR0_EL1, 0x00010000U },	/* CRC32, no Cryptographic Extension */
	{ A64_SYSREG_ID_AA64ISAR1_EL1, 0U },
	{ A64_SYSREG_MIDR_EL1, 0x410FD083U },		/* Cortex-A72 r0p3 */
	{ A64_SYSREG_VPIDR_EL2, 0x410FD083U },
	{ A64_SYSREG_ID_AA64MMFR0_EL1, 0x00001024U },
	{ A64_SYSREG_CLIDR_EL1, 0x0A200023U },
	{ A64_SYSREG_CTR_EL0, 0x8444C004U },
};

/* Where the Cortex-A53 differs (Technical Reference Manual, r0p4; as above without what is not here) */
static const RegisterValueType cortex_a53_values[] = {
	{ A64_SYSREG_MIDR_EL1, 0x410FD034U },
	{ A64_SYSREG_VPIDR_EL2, 0x410FD034U },
	{ A64_SYSREG_ID_AA64MMFR0_EL1, 0x00001022U },	/* 40 bits of physical address */
	{ A64_SYSREG_CTR_EL0, 0x84448004U },		/* L1 instruction cache: VIPT */
};

/* Cortex-A76 r4p1. Only advertise the features the simulator implements. */
static const RegisterValueType cortex_a76_values[] = {
	{ A64_SYSREG_ID_AA64ISAR0_EL1, ARMV8A_A76_ISAR0 },
	{ A64_SYSREG_ID_AA64ISAR1_EL1, ARMV8A_A76_ISAR1 },
	{ A64_SYSREG_MIDR_EL1, 0x414FD0B1U },
	{ A64_SYSREG_VPIDR_EL2, 0x414FD0B1U },
	{ A64_SYSREG_ID_AA64MMFR0_EL1, 0x00101022U },	/* 40 bits of physical address, also 16 KiB granules */
	{ A64_SYSREG_CLIDR_EL1, 0xC3000123U },
};

Std_ReturnType armv8a_sp_alignment_fault(TargetCoreType *core)
{
	return a64_sp_alignment_fault(core);
}

Std_ReturnType A64AlignmentFault(TargetCoreType *core, uint64 address, std_bool write)
{
	return a64_data_abort(core, address, A64_FSC_ALIGNMENT, write);
}

uint64 armv8a_branch_address(const TargetCoreType *core, uint64 address)
{
	return a64_branch_address(core, address);
}

static void set_registers(TargetCoreType *core, const RegisterValueType *values, uint32 number)
{
	uint32 i;

	for (i = 0U; i < number; i++) {
		core->reg.system[values[i].id] = values[i].value;
	}
}

void armv8a_system_set_processor(TargetCoreType *core, Armv8aProcessor processor)
{
	uint64 mpidr = 0x80000000U | core->core_id;	/* Aff0 */

	core->processor = processor;
	set_registers(core, cortex_a72_values, sizeof(cortex_a72_values) / sizeof(cortex_a72_values[0]));
	if (processor == ARMV8A_CORTEX_A53) {
		set_registers(core, cortex_a53_values, sizeof(cortex_a53_values) / sizeof(cortex_a53_values[0]));
	}
	else if (processor == ARMV8A_CORTEX_A76) {
		set_registers(core, cortex_a76_values, sizeof(cortex_a76_values) / sizeof(cortex_a76_values[0]));
		mpidr = 0x81000000U | (core->core_id << 8U);	/* MT, Aff1 */
	}
	core->reg.system[A64_SYSREG_MPIDR_EL1] = mpidr;
	core->reg.system[A64_SYSREG_VMPIDR_EL2] = mpidr;
}

void armv8a_system_set_counter_frequency(TargetCoreType *core, uint32 hz)
{
	core->counter_hz = hz;
	core->reg.system[A64_SYSREG_CNTFRQ_EL0] = hz;
}

void armv8a_reset_registers(TargetCoreType *core)
{
	set_registers(core, reset_values, sizeof(reset_values) / sizeof(reset_values[0]));
	armv8a_system_set_processor(core, core->processor);
	core->reg.system[A64_SYSREG_CNTFRQ_EL0] = core->counter_hz;
	if (core->aarch32_el0) {
		core->reg.system[A64_SYSREG_ID_AA64PFR0_EL1] = 0x00000112U;	/* EL0 has both states */
	}
	core->reg.pstate.el = 2U;
	core->reg.pstate.sp = 1U;
	core->reg.pstate.daif = 0xFU;
	armv8a_tlb_flush(core);
}

void armv8a_system_reset(TargetCoreType *core)
{
	uint32 enabled = 0U;

	core->aarch32_el0 = (cpuemu_get_devcfg_value("DEVICE_CONFIG_ARMV8A_AARCH32_EL0", &enabled) == STD_E_OK)
		&& (enabled == 1U);
	core->counter_hz = ARMV8A_COUNTER_HZ;
	armv8a_reset_registers(core);
}

void armv8a_interrupts_changed(TargetCoreType *core)
{
	uint64 virtual_interrupts = core->reg.system[A64_SYSREG_HCR_EL2] & (A64_HCR_VSE | A64_HCR_VI | A64_HCR_VF);

	core->interrupts = (core->power == ARMV8A_POWER_ON) && ((core->interrupt_lines != 0U) || (virtual_interrupts != 0U));
}

/* SEV beside cores in other threads: what this core wrote before it is seen with the event. */
static void send_event_in_parallel(void)
{
	uint32 i;

	for (i = 0U; (i < CPU_CONFIG_CORE_NUM) && (i < (uint32)cpu_config_get_core_id_num()); i++) {
		__atomic_store_n(&virtual_cpu.cores[i].core.event, TRUE, __ATOMIC_RELEASE);
	}
}

/* SEV */
void A64SendEvent(TargetCoreType *core)
{
	int i;

	if (armv8a_is_parallel(core)) {
		send_event_in_parallel();
		return;
	}
	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		virtual_cpu.cores[i].core.event = TRUE;
	}
}

/*
 * WFE without an event. One core goes on at once: there is nobody to wait for.
 * One of several ends its batch, and Athrill's core lets it go on when others
 * have run: they may have cleared its monitor, which is an event too.
 */
void A64WaitForEvent(TargetCoreType *core)
{
	if (cpu_config_get_core_id_num() > 1) {
		core->waits = TRUE;
		core->device_accessed = TRUE;
	}
}

/* The system counter and the timers: they depend on the clock, which is common to all cores. */
static std_bool depends_on_clock(uint32 id)
{
	switch (id) {
	case A64_SYSREG_CNTPCT_EL0:
	case A64_SYSREG_CNTVCT_EL0:
	case A64_SYSREG_CNTVOFF_EL2:
	case A64_SYSREG_CNTP_TVAL_EL0:
	case A64_SYSREG_CNTP_CTL_EL0:
	case A64_SYSREG_CNTP_CVAL_EL0:
	case A64_SYSREG_CNTV_TVAL_EL0:
	case A64_SYSREG_CNTV_CTL_EL0:
	case A64_SYSREG_CNTV_CVAL_EL0:
	case A64_SYSREG_CNTHP_TVAL_EL2:
	case A64_SYSREG_CNTHP_CTL_EL2:
	case A64_SYSREG_CNTHP_CVAL_EL2:
		return TRUE;
	default:
		return FALSE;
	}
}

/* The access is allowed, but this simulator does not have what it is for. */
static Std_ReturnType not_supported(TargetCoreType *core, const char *what, uint64 value)
{
	core->fault = what;
	core->fault_address = value;
	return STD_E_EXEC;
}

/* CCSIDR_EL1: the cache CSSELR_EL1 selects */
static uint64 cache_size(const TargetCoreType *core)
{
	/* L1 data, L1 instruction, L2, no L2 instruction cache, L3 */
	static const uint32 sizes[][5] = {
		[ARMV8A_CORTEX_A72] = { 0x701FE00AU, 0x201FE012U, 0x707FE07AU, 0U, 0U },
		[ARMV8A_CORTEX_A53] = { 0x700FE01AU, 0x201FE00AU, 0x701FE07AU, 0U, 0U },
		[ARMV8A_CORTEX_A76] = { 0x701FE01AU, 0x201FE01AU, 0x707FE03AU, 0U, 0x70FFE07AU },
	};
	uint64 selected = core->reg.system[A64_SYSREG_CSSELR_EL1];

	return (selected < 5U) ? sizes[core->processor][selected] : 0U;
}

/* The register behind PMXEVTYPER_EL0 or PMXEVCNTR_EL0; the access rule has checked PMSELR_EL0. */
static uint32 selected_event_type(const TargetCoreType *core)
{
	uint32 selected = (uint32)core->reg.system[A64_SYSREG_PMSELR_EL0];

	if (selected == PMSELR_CYCLE_COUNTER) {
		return A64_SYSREG_PMCCFILTR_EL0;
	}
	return A64_SYSREG_PMEVTYPER0_EL0 + selected;
}

static uint32 selected_event_counter(const TargetCoreType *core)
{
	return A64_SYSREG_PMEVCNTR0_EL0 + (uint32)core->reg.system[A64_SYSREG_PMSELR_EL0];
}

/* DCZID_EL0.DZP: DC ZVA is prohibited where it does not go through */
static uint64 dc_zva_prohibited(const TargetCoreType *core)
{
	uint32 access = a64_system_entry(A64_SYSOP_DC_ZVA)->write(core, core->reg.pstate.el);

	return (access == A64_ACCESS_SELF) ? 0U : DCZID_DZP;
}

Std_ReturnType A64SystemRead(TargetCoreType *core, uint32 id, uint64 *value)
{
	static const uint32 pmcr_idcode[] = {
		[ARMV8A_CORTEX_A72] = 0x02U,
		[ARMV8A_CORTEX_A53] = 0x03U,
		[ARMV8A_CORTEX_A76] = 0x0BU,
	};
	const uint64 *system = core->reg.system;
	A64TimerRegisterType reg;
	A64TimerType timer;

	if (depends_on_clock(id) && !armv8a_in_order(core)) {
		return ARMV8A_E_ORDER;
	}
	switch (id) {
	case A64_SYSREG_CCSIDR_EL1:
		*value = cache_size(core);
		return STD_E_OK;
	case A64_SYSREG_DCZID_EL0:
		*value = system[id] | dc_zva_prohibited(core);
		return STD_E_OK;
	case A64_SYSREG_PMCR_EL0:
		*value = PMCR_IDENTIFICATION | (pmcr_idcode[core->processor] << 16U) | system[id];
		return STD_E_OK;
	case A64_SYSREG_PMCNTENCLR_EL0:
		*value = system[A64_SYSREG_PMCNTENSET_EL0];
		return STD_E_OK;
	case A64_SYSREG_PMOVSCLR_EL0:
		*value = system[A64_SYSREG_PMOVSSET_EL0];
		return STD_E_OK;
	case A64_SYSREG_PMINTENCLR_EL1:
		*value = system[A64_SYSREG_PMINTENSET_EL1];
		return STD_E_OK;
	case A64_SYSREG_PMXEVTYPER_EL0:
		*value = system[selected_event_type(core)];
		return STD_E_OK;
	case A64_SYSREG_PMXEVCNTR_EL0:
		*value = system[selected_event_counter(core)];
		return STD_E_OK;
	case A64_SYSREG_DBGCLAIMSET_EL1:
		*value = DBG_CLAIM_TAGS;
		return STD_E_OK;
	case A64_SYSREG_ISR_EL1:
		*value = a64_isr_el1(core);
		return STD_E_OK;
	case A64_SYSREG_CNTPCT_EL0:
		*value = A64PhysicalCounter(core);
		return STD_E_OK;
	case A64_SYSREG_CNTVCT_EL0:
		*value = a64_virtual_counter(core);
		return STD_E_OK;
	case A64_SYSREG_CNTP_TVAL_EL0:
	case A64_SYSREG_CNTP_CTL_EL0:
	case A64_SYSREG_CNTP_CVAL_EL0:
	case A64_SYSREG_CNTV_TVAL_EL0:
	case A64_SYSREG_CNTV_CTL_EL0:
	case A64_SYSREG_CNTV_CVAL_EL0:
	case A64_SYSREG_CNTHP_TVAL_EL2:
	case A64_SYSREG_CNTHP_CTL_EL2:
	case A64_SYSREG_CNTHP_CVAL_EL2:
		reg = a64_timer_register(id, &timer);
		*value = a64_timer_read(core, timer, reg);
		return STD_E_OK;
	default:
		*value = system[id] | a64_system_entry(id)->ones;
		return STD_E_OK;
	}
}

/* PMCR_EL0: C and P reset the counters and read as zero. */
static void write_pmcr(TargetCoreType *core, uint64 value)
{
	uint32 i;

	core->reg.system[A64_SYSREG_PMCR_EL0] = value & PMCR_WRITABLE;
	if ((value & PMCR_C) != 0U) {
		core->reg.system[A64_SYSREG_PMCCNTR_EL0] = 0U;
	}
	if ((value & PMCR_P) != 0U) {
		for (i = 0U; i < EVENT_COUNTERS; i++) {
			core->reg.system[A64_SYSREG_PMEVCNTR0_EL0 + i] = 0U;
		}
	}
}

/*
 * A SYS instruction. Caches are not modelled: their maintenance by set and
 * way has nothing to do. The rest is TLB maintenance (armv8a_tlb.c).
 */
static Std_ReturnType operation(TargetCoreType *core, uint32 id, uint64 value)
{
	switch (id) {
	case A64_SYSOP_DC_ZVA:
		return armv8a_zero_block(core, value);
	case A64_SYSOP_DC_IVAC:
		return armv8a_maintain(core, value, TRUE);
	case A64_SYSOP_DC_CVAC:
	case A64_SYSOP_DC_CVAU:
	case A64_SYSOP_DC_CIVAC:
	case A64_SYSOP_IC_IVAU:
		return armv8a_maintain(core, value, FALSE);
	case A64_SYSOP_AT_S1E1R:
	case A64_SYSOP_AT_S12E1R:
		return a64_pseudo_at(core, 1U, FALSE, value);
	case A64_SYSOP_AT_S1E1W:
	case A64_SYSOP_AT_S12E1W:
		return a64_pseudo_at(core, 1U, TRUE, value);
	case A64_SYSOP_AT_S1E0R:
	case A64_SYSOP_AT_S12E0R:
		return a64_pseudo_at(core, 0U, FALSE, value);
	case A64_SYSOP_AT_S1E0W:
	case A64_SYSOP_AT_S12E0W:
		return a64_pseudo_at(core, 0U, TRUE, value);
	case A64_SYSOP_AT_S1E2R:
		return a64_pseudo_at(core, 2U, FALSE, value);
	case A64_SYSOP_AT_S1E2W:
		return a64_pseudo_at(core, 2U, TRUE, value);
	default:
		if (armv8a_is_parallel(core)) {
			return ARMV8A_E_ORDER;	/* it may be for the other cores' TLBs */
		}
		armv8a_tlb_maintain(core, id, value);
		return STD_E_OK;
	}
}

static void look_for_tags(TargetCoreType *core)
{
	const uint64 *system = core->reg.system;

	core->top_byte_ignored = ((system[A64_SYSREG_TCR_EL1] & (A64_TCR_TBI0 | A64_TCR_TBI1)) != 0U)
		|| ((system[A64_SYSREG_TCR_EL2] & A64_TCR_EL2_TBI) != 0U);
}

void armv8a_system_loaded(TargetCoreType *core)
{
	look_for_tags(core);
	armv8a_interrupts_changed(core);
}

/* A register that decides how addresses are translated: with a new value the TLB starts again. */
static void write_translation_control(TargetCoreType *core, uint32 id, uint64 value)
{
	uint64 *system = core->reg.system;

	if (system[id] == value) {
		return;
	}
	system[id] = value;
	look_for_tags(core);
	armv8a_tlb_flush(core);
}

Std_ReturnType A64SystemWrite(TargetCoreType *core, uint32 id, uint64 raw)
{
	uint64 value = raw;
	uint64 *system = core->reg.system;
	A64TimerRegisterType reg;
	A64TimerType timer;

	if (id >= A64_SYSREG_NUM) {
		return operation(core, id, value);
	}
	if (depends_on_clock(id) && !armv8a_in_order(core)) {
		return ARMV8A_E_ORDER;
	}
	value &= a64_system_entry(id)->defined;
	switch (id) {
	case A64_SYSREG_SCTLR_EL1:
		if (core->aarch32_el0) {
			value |= raw & (A64_SCTLR_E0E | A64_SCTLR_SED);
		}
		write_translation_control(core, id, value);
		return STD_E_OK;
	case A64_SYSREG_SCTLR_EL2:
	case A64_SYSREG_TCR_EL1:
	case A64_SYSREG_TCR_EL2:
	case A64_SYSREG_MAIR_EL1:
	case A64_SYSREG_MAIR_EL2:
	case A64_SYSREG_TTBR0_EL2:
	case A64_SYSREG_VTTBR_EL2:
		write_translation_control(core, id, value);
		return STD_E_OK;
	case A64_SYSREG_TTBR0_EL1:
	case A64_SYSREG_TTBR1_EL1:
		if (system[id] != value) {
			system[id] = value;
			armv8a_tlb_flush_not_global(core);
			a64_jit_change_space(core);
		}
		return STD_E_OK;
	case A64_SYSREG_HCR_EL2:
		if ((value & HCR_VM_DC) != 0U) {
			return not_supported(core, "the MMU's stage 2 is not supported yet", value);
		}
		write_translation_control(core, id, value);
		armv8a_interrupts_changed(core);
		return STD_E_OK;
	case A64_SYSREG_RMR_EL2:
		if ((value & RMR_RR) != 0U) {
			return not_supported(core, "a warm reset is not supported yet", value);
		}
		return STD_E_OK;
	case A64_SYSREG_OSLAR_EL1:
		system[A64_SYSREG_OSLSR_EL1] = OSLSR_OSLM | (((value & 1U) != 0U) ? OSLSR_OSLK : 0U);
		return STD_E_OK;
	case A64_SYSREG_DBGCLAIMSET_EL1:
		system[A64_SYSREG_DBGCLAIMCLR_EL1] |= value;
		return STD_E_OK;
	case A64_SYSREG_DBGCLAIMCLR_EL1:
		system[A64_SYSREG_DBGCLAIMCLR_EL1] &= ~value;
		return STD_E_OK;
	case A64_SYSREG_PMCR_EL0:
		write_pmcr(core, value);
		return STD_E_OK;
	case A64_SYSREG_PMCNTENSET_EL0:
	case A64_SYSREG_PMOVSSET_EL0:
	case A64_SYSREG_PMINTENSET_EL1:
		system[id] |= value & PMU_COUNTER_BITS;
		return STD_E_OK;
	case A64_SYSREG_PMCNTENCLR_EL0:
		system[A64_SYSREG_PMCNTENSET_EL0] &= ~value;
		return STD_E_OK;
	case A64_SYSREG_PMOVSCLR_EL0:
		system[A64_SYSREG_PMOVSSET_EL0] &= ~value;
		return STD_E_OK;
	case A64_SYSREG_PMINTENCLR_EL1:
		system[A64_SYSREG_PMINTENSET_EL1] &= ~value;
		return STD_E_OK;
	case A64_SYSREG_PMXEVTYPER_EL0:
		id = selected_event_type(core);
		system[id] = value & a64_system_entry(id)->defined;
		return STD_E_OK;
	case A64_SYSREG_PMXEVCNTR_EL0:
		system[selected_event_counter(core)] = value;
		return STD_E_OK;
	case A64_SYSREG_CNTP_TVAL_EL0:
	case A64_SYSREG_CNTP_CTL_EL0:
	case A64_SYSREG_CNTP_CVAL_EL0:
	case A64_SYSREG_CNTV_TVAL_EL0:
	case A64_SYSREG_CNTV_CTL_EL0:
	case A64_SYSREG_CNTV_CVAL_EL0:
	case A64_SYSREG_CNTHP_TVAL_EL2:
	case A64_SYSREG_CNTHP_CTL_EL2:
	case A64_SYSREG_CNTHP_CVAL_EL2:
		reg = a64_timer_register(id, &timer);
		a64_timer_write(core, timer, reg, value);
		armv8a_timer_changed(core);
		return STD_E_OK;
	case A64_SYSREG_CNTVOFF_EL2:
		system[id] = value;
		armv8a_timer_changed(core);
		return STD_E_OK;
	default:
		system[id] = value;
		return STD_E_OK;
	}
}
