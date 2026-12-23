/*
 * Interrupts: the GIC's registers, which interrupt a processor gets, how the
 * processor takes it from each level, and the timers. Everything here runs as
 * Non-secure software at EL2, as a kernel on the Raspberry Pi 4 starts.
 */
#include "../exception/probe.h"

#define GICD(offset) (*(volatile uint32_t *)(0x08000000UL + (offset)))
#define GICD8(offset) (*(volatile uint8_t *)(0x08000000UL + (offset)))
#define GICC(offset) (*(volatile uint32_t *)(0x08010000UL + (offset)))

#define CTLR 0x000U
#define TYPER 0x004U
#define ISENABLER 0x100U
#define ICENABLER 0x180U
#define ISPENDR 0x200U
#define ICPENDR 0x280U
#define ISACTIVER 0x300U
#define ICACTIVER 0x380U
#define IPRIORITYR 0x400U
#define ITARGETSR 0x800U
#define ICFGR 0xC00U
#define SGIR 0xF00U
#define CPENDSGIR 0xF10U
#define SPENDSGIR 0xF20U

#define PMR 0x04U
#define BPR 0x08U
#define IAR 0x0CU
#define EOIR 0x10U
#define RPR 0x14U
#define HPPIR 0x18U
#define DIR 0x1000U

#define SPURIOUS 1023U
#define FIRST_SPI 64U		/* of the SPIs that no device of the machine has */

#define HCR_RW (1UL << 31)
#define HCR_TGE (1UL << 27)
#define HCR_VSE (1UL << 8)
#define HCR_VI (1UL << 7)
#define HCR_VF (1UL << 6)
#define HCR_AMO (1UL << 5)
#define HCR_IMO (1UL << 4)
#define HCR_FMO (1UL << 3)

#define INSN_B_SELF 0x14000000U
#define INSN_WFI 0xD503207FU
#define INSN_DAIFCLR(imm) (0xD50340FFU | ((imm) << 8))
#define INSN_DAIFSET(imm) (0xD50340DFU | ((imm) << 8))
#define INSN_ISR_X0 0xD538C100U		/* mrs x0, isr_el1 */

static void barrier(void)
{
	__asm__ volatile("dsb sy\n\tisb" : : : "memory");
}

static void set_bit(uint32_t reg, uint32_t id)
{
	GICD(reg + (4U * (id / 32U))) = 1U << (id % 32U);
}

/* Nothing enabled, pending or active; every interrupt at priority 0xA0; Linux's settings */
static void reset_gic(void)
{
	uint32_t i;

	GICC(0U) = 1U;
	while ((GICC(RPR) & 0xFFU) != 0xFFU) {
		GICC(EOIR) = 0U;
	}
	GICD(CTLR) = 0U;
	for (i = 0U; i < 0x20U; i += 4U) {
		GICD(ICENABLER + i) = 0xFFFFFFFFU;
		GICD(ICPENDR + i) = 0xFFFFFFFFU;
		GICD(ICACTIVER + i) = 0xFFFFFFFFU;
	}
	for (i = 0U; i < 0x10U; i += 4U) {
		GICD(CPENDSGIR + i) = 0xFFFFFFFFU;
	}
	for (i = 0U; i < 0x100U; i += 4U) {
		GICD(IPRIORITYR + i) = 0xA0A0A0A0U;
	}
	for (i = 8U; i < 0x40U; i += 4U) {
		GICD(ICFGR + i) = 0U;
	}
	GICC(PMR) = 0xF0U;
	GICC(BPR) = 3U;
	GICD(CTLR) = 1U;
	barrier();
}

/* ------------------------------------------------------------------ */
/* The registers */

static void show(const char *what, uint32_t offset)
{
	put(what);
	put_hex(offset, 3);
	put_hex(GICD(offset), 8);
	put_char('\n');
}

static void test_registers(void)
{
	static const uint32_t pairs[] = { ISENABLER, ISPENDR, ISACTIVER };
	static const uint32_t patterns[] = { 0x00000001U, 0x80000000U, 0xA5A50F0FU, 0xFFFFFFFFU, 0x12345678U };
	uint32_t i;
	uint32_t p;
	uint32_t word;

	reset_gic();
	GICD(CTLR) = 0U;
	show("ctlr", CTLR);
	for (i = 0U; i < ARRAY_SIZE(pairs); i++) {
		for (word = 0U; word < 0x20U; word += 4U) {
			if (word == 4U) {
				continue;	/* the machine's devices */
			}
			for (p = 0U; p < ARRAY_SIZE(patterns); p++) {
				GICD(pairs[i] + word) = patterns[p];
				show("set", pairs[i] + word);
				GICD(pairs[i] + 0x80U + word) = patterns[(p + 1U) % ARRAY_SIZE(patterns)];
				show("clear", pairs[i] + 0x80U + word);
			}
			GICD(pairs[i] + 0x80U + word) = 0xFFFFFFFFU;
		}
	}
	for (i = 0U; i < 256U; i += 4U) {
		GICD(IPRIORITYR + i) = 0xF0804010U + (0x10101010U * (i & 0xFU));
		show("priority", IPRIORITYR + i);
	}
	GICD8(IPRIORITYR + 70U) = 0x30U;
	*(volatile uint16_t *)(0x08000000UL + IPRIORITYR + 72U) = 0x5060U;
	show("priority", IPRIORITYR + 68U);
	show("priority", IPRIORITYR + 72U);
	put_hex(GICD8(IPRIORITYR + 73U), 2);
	put_char('\n');
	for (i = 0U; i < 0x40U; i += 4U) {
		if (i == 4U) {
			continue;		/* the PPIs' can be written on QEMU */
		}
		GICD(ICFGR + i) = 0xAAAAAAAAU ^ (0x22000000U << (i & 3U));
		show("trigger", ICFGR + i);
	}
	for (i = 0U; i < 256U; i += 4U) {
		GICD(ITARGETSR + i) = 0xFFFFFFFFU;	/* fixed with one processor */
		show("target", ITARGETSR + i);
	}
	for (i = 0U; i < 16U; i += 3U) {	/* bytes: QEMU takes a byte of 0 for a sender */
		GICD8(SPENDSGIR + i) = 1U;
		show("sgi", SPENDSGIR + (i & 0xCU));
		show("pending", ISPENDR);
	}
	for (i = 0U; i < 16U; i += 2U) {
		GICD8(CPENDSGIR + i) = 1U;
		show("sgi", CPENDSGIR + (i & 0xCU));
		show("pending", ISPENDR);
	}
	for (i = 0U; i < 256U; i += 16U) {
		GICC(PMR) = i;
		put_hex(GICC(PMR), 2);
	}
	for (i = 3U; i < 8U; i++) {
		GICC(BPR) = i;
		put_hex(GICC(BPR), 1);
	}
	for (i = 0U; i < 4U; i++) {
		GICC(0U) = ((i & 2U) << 8) | (i & 1U);
		put_hex(GICC(0U), 3);
	}
	put_char('\n');
}

/* ------------------------------------------------------------------ */
/* Random operations: after each one, what the GIC presents and signals */

static uint32_t random_state = 1U;

static uint32_t random_below(uint32_t n)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return (random_state >> 4) % n;
}

/* 16 SGIs, 4 PPIs without a device, 12 SPIs */
static uint32_t random_interrupt(void)
{
	uint32_t n = random_below(32U);

	if (n < 16U) {
		return n;
	}
	return (n < 20U) ? n : (FIRST_SPI + n);
}

static uint32_t stack[64];
static uint32_t depth;

static uint32_t random_operation(uint32_t what, uint32_t id, uint32_t value)
{
	uint32_t taken;

	switch (what) {
	case 0U:
	case 1U:
	case 2U:
		set_bit(ISENABLER, id);
		return id;
	case 3U:
		set_bit(ICENABLER, id);
		return id;
	case 4U:
	case 5U:
	case 6U:
	case 7U:
		if (id < 16U) {
			GICD(SGIR) = 0x02000000U | id;
		}
		else {
			set_bit(ISPENDR, id);
		}
		return id;
	case 8U:
		if (id < 16U) {
			GICD8(CPENDSGIR + id) = 1U;
		}
		else {
			set_bit(ICPENDR, id);
		}
		return id;
	case 9U:
	case 10U:
		GICD8(IPRIORITYR + id) = (uint8_t)(value << 4);
		return id;
	case 11U:
		GICC(PMR) = (value < 4U) ? (value << 4) : 0xF0U;
		return value;
	case 12U:
		GICC(BPR) = 3U + (value % 5U);
		return value;
	case 13U:
		GICC(0U) = (value < 8U) ? 1U : 0x201U;
		return value;
	case 14U:
		GICC(DIR) = id;
		return id;
	case 15U:
		set_bit(ICACTIVER, id);
		return id;
	case 16U:
		if (value < 2U) {
			set_bit(ISACTIVER, id);
		}
		return id;
	case 17U:
		GICD(CTLR) = (value != 0U) ? 1U : 0U;
		return value;
	case 18U:
	case 19U:
	case 20U:
	case 21U:
		taken = GICC(IAR);
		if (taken != SPURIOUS) {
			stack[depth] = taken;
			depth++;
		}
		return taken;
	default:
		if (depth == 0U) {
			return SPURIOUS;
		}
		depth--;
		GICC(EOIR) = stack[depth];
		return stack[depth];
	}
}

static void test_random(void)
{
	uint32_t i;

	reset_gic();
	for (i = 0U; i < 6000U; i++) {
		uint32_t what = random_below(25U);
		uint32_t result = random_operation(what, random_interrupt(), random_below(16U));

		barrier();
		put_number(what);
		put_hex(result, 3);
		put_hex(GICC(HPPIR), 3);
		put_hex(GICC(RPR), 2);
		put_hex(READ(isr_el1), 3);
		put_char('\n');
	}
	for (i = 0U; i < 0x20U; i += 4U) {
		show("enabled", ISENABLER + i);
		show("pending", ISPENDR + i);
		show("active", ISACTIVER + i);
	}
}

/* ------------------------------------------------------------------ */
/* How the processor takes one */

#define PHYSICAL 1U

/* An interrupt leaves ESR as it was, perhaps with the last BRK: the vector tells. */
static int interrupted(const struct probe *p)
{
	return (p->vector & 0x180U) != 0U;
}

static void report_taken(const struct probe *p)
{
	if (!interrupted(p) && completed(p)) {
		put(" completed");
	}
	else {
		put(" -> EL");
		put_number(p->taken_el);
		put_hex(p->vector, 3);
		put_hex(p->elr - (uint64_t)code, 2);
	}
	put_hex(p->taken_spsr, 8);
	put_hex(p->daif, 3);
}

static void pend(uint32_t id)
{
	set_bit(ISENABLER, id);
	set_bit(ISPENDR, id);
	barrier();
}

static void unpend(uint32_t id)
{
	set_bit(ICPENDR, id);
	barrier();
}

/* Pending before the return to the level */
static void test_routing(void)
{
	static const uint32_t words[] = { INSN_NOP, INSN_NOP };
	static const uint64_t virtuals[] = { 0U, HCR_VI, HCR_VF, HCR_VSE };
	static const uint64_t routes[] = { 0U, HCR_IMO, HCR_FMO, HCR_AMO, HCR_IMO | HCR_FMO | HCR_AMO, HCR_TGE };
	uint32_t level;
	uint32_t route;
	uint32_t source;
	uint32_t masks;

	reset_gic();
	for (level = 0U; level < ARRAY_SIZE(levels); level++) {
		for (route = 0U; route < ARRAY_SIZE(routes); route++) {
			if ((routes[route] == HCR_TGE) && (el_of(levels[level]) == 1U)) {
				continue;	/* an illegal return: test/exception */
			}
			for (source = 0U; source < (2U * ARRAY_SIZE(virtuals)); source++) {
				for (masks = 0U; masks < 16U; masks++) {
					uint64_t spsr = (levels[level] & 0xFU) | ((uint64_t)masks << 6);
					uint64_t hcr = HCR_RW | routes[route] | virtuals[source / 2U];
					struct probe p;

					if ((source & PHYSICAL) != 0U) {
						pend(FIRST_SPI);
					}
					WRITE(hcr_el2, hcr);
					p = run(words, ARRAY_SIZE(words), spsr, 0U, 0U);
					put_hex(READ(hcr_el2) ^ hcr, 3);	/* VSE goes when it is taken */
					WRITE(hcr_el2, HCR_RW);
					unpend(FIRST_SPI);
					put_level(spsr);
					put_hex(routes[route] | virtuals[source / 2U] | (source & PHYSICAL), 8);
					put_hex(masks, 1);
					report_taken(&p);
					if ((virtuals[source / 2U] == HCR_VSE) && (p.vector == 0x380U)) {
						put_hex(p.esr, 8);
					}
					put_char('\n');
				}
			}
		}
	}
}

static void run_and_report(const char *what, const uint32_t *words, uint32_t count, uint64_t spsr, uint64_t x0)
{
	struct probe p = run(words, count, spsr, x0, 0U);

	put(what);
	put_level(spsr);
	report_taken(&p);
	put_char('\n');
}

/* ISR_EL1, WFI with a masked interrupt, and unmasking in the middle of the code */
static void test_instructions(void)
{
	static const uint32_t isr[] = { INSN_ISR_X0 };
	static const uint32_t unmask[] = { INSN_NOP, INSN_DAIFCLR(2U), INSN_NOP, INSN_NOP };
	static const uint32_t unmask_others[] = { INSN_DAIFCLR(13U), INSN_NOP, INSN_DAIFCLR(2U), INSN_NOP };
	static const uint32_t mask_again[] = { INSN_DAIFSET(2U), INSN_DAIFCLR(5U), INSN_NOP };
	static const uint32_t write_daif[] = { INSN_NOP, INSN_NOP, 0xD51B4220U, INSN_NOP };	/* msr daif, x0 */
	static const uint32_t wfi[] = { INSN_WFI, INSN_DAIFCLR(2U), INSN_NOP };
	static const uint32_t modes[] = { EL1T, EL1H, EL2T, EL2H };
	static const uint64_t hcrs[] = { 0U, HCR_IMO, HCR_FMO | HCR_VF, HCR_IMO | HCR_VI, HCR_AMO | HCR_VSE, HCR_VI | HCR_VF | HCR_VSE,
		HCR_IMO | HCR_FMO | HCR_AMO | HCR_VI | HCR_VF | HCR_VSE };
	uint32_t m;
	uint32_t h;
	uint32_t physical;

	reset_gic();
	for (physical = 0U; physical < 2U; physical++) {
		if (physical != 0U) {
			pend(FIRST_SPI);
		}
		for (m = 0U; m < ARRAY_SIZE(modes); m++) {
			for (h = 0U; h < ARRAY_SIZE(hcrs); h++) {
				struct probe p;

				if ((physical != 0U) && (el_of(modes[m]) == 1U) && ((hcrs[h] & HCR_IMO) != 0U)) {
					continue;	/* it goes to EL2 at once */
				}
				WRITE(hcr_el2, HCR_RW | hcrs[h]);
				p = run(isr, 1U, modes[m], 0U, 0U);
				WRITE(hcr_el2, HCR_RW);
				put("isr");
				put_level(modes[m]);
				put_hex(hcrs[h], 3);
				put_hex(p.x[0], 3);
				put_char('\n');
			}
		}
	}
	for (h = 0U; h < 2U; h++) {
		for (m = 0U; m < ARRAY_SIZE(modes); m++) {
			if ((h != 0U) && (el_of(modes[m]) == 1U)) {
				continue;
			}
			WRITE(hcr_el2, HCR_RW | ((h != 0U) ? HCR_IMO : 0U));
			run_and_report("unmask", unmask, ARRAY_SIZE(unmask), modes[m], 0U);
			run_and_report("unmask others", unmask_others, ARRAY_SIZE(unmask_others), modes[m], 0U);
			run_and_report("mask", mask_again, ARRAY_SIZE(mask_again), modes[m], 0U);
			run_and_report("write daif", write_daif, ARRAY_SIZE(write_daif), modes[m], 0x340U);
			run_and_report("wfi", wfi, ARRAY_SIZE(wfi), modes[m], 0U);
		}
	}
	WRITE(hcr_el2, HCR_RW);
	unpend(FIRST_SPI);
}

/* ------------------------------------------------------------------ */
/* Handlers in handlers */

extern char nesting_vectors[];
static uint32_t nesting;

void unexpected_vector(uint64_t offset)
{
	put("unexpected vector");
	put_hex(offset, 3);
	put("\nend\n");
	for (;;) {
	}
}

/* Each handler makes the next interrupts pending and lets them in, as a preemptive kernel would. */
void on_irq(void)
{
	uint32_t id = GICC(IAR);
	uint32_t i;

	put("enter");
	put_number(nesting);
	put_hex(id, 3);
	put_hex(GICC(RPR), 2);
	put_char('\n');
	nesting++;
	if (id < (FIRST_SPI + 8U)) {
		for (i = 1U; i <= 2U; i++) {
			set_bit(ISPENDR, id + (3U * i) - 2U);
		}
		barrier();
		__asm__ volatile("msr daifclr, #2\n\tnop\n\tmsr daifset, #2");
	}
	nesting--;
	put("leave");
	put_number(nesting);
	put_hex(id, 3);
	put_char('\n');
	GICC(EOIR) = id;
	barrier();
}

static void test_nesting(void)
{
	uint64_t vectors = READ(vbar_el2);
	uint32_t i;
	uint32_t point;

	for (point = 3U; point < 8U; point++) {
		reset_gic();
		GICC(BPR) = point;
		for (i = 0U; i < 16U; i++) {
			GICD8(IPRIORITYR + FIRST_SPI + i) = (uint8_t)(0xE0U - (0x10U * (i ^ (i >> 2))));
			set_bit(ISENABLER, FIRST_SPI + i);
		}
		put("binary point");
		put_number(point);
		put_char('\n');
		WRITE(vbar_el2, nesting_vectors);
		WRITE(hcr_el2, HCR_RW | HCR_IMO);
		set_bit(ISPENDR, FIRST_SPI);
		barrier();
		__asm__ volatile("msr daifclr, #2\n\tnop\n\tmsr daifset, #2");
		WRITE(hcr_el2, HCR_RW);
		WRITE(vbar_el2, vectors);
	}
}

/* ------------------------------------------------------------------ */
/* The timers */

#define COUNTS 200000U		/* some milliseconds on both */
#define UNIT (8U * COUNTS)	/* far more than QEMU's timers may be late */

static void write_ctl(uint32_t timer, uint64_t value)
{
	switch (timer) {
	case 0U:
		WRITE(cntp_ctl_el0, value);
		break;
	case 1U:
		WRITE(cntv_ctl_el0, value);
		break;
	default:
		WRITE(cnthp_ctl_el2, value);
		break;
	}
}

static uint64_t read_ctl(uint32_t timer)
{
	return (timer == 0U) ? READ(cntp_ctl_el0) : (timer == 1U) ? READ(cntv_ctl_el0) : READ(cnthp_ctl_el2);
}

static void write_cval(uint32_t timer, uint64_t value)
{
	switch (timer) {
	case 0U:
		WRITE(cntp_cval_el0, value);
		break;
	case 1U:
		WRITE(cntv_cval_el0, value);
		break;
	default:
		WRITE(cnthp_cval_el2, value);
		break;
	}
}

static uint64_t read_cval(uint32_t timer)
{
	return (timer == 0U) ? READ(cntp_cval_el0) : (timer == 1U) ? READ(cntv_cval_el0) : READ(cnthp_cval_el2);
}

static void write_tval(uint32_t timer, uint64_t value)
{
	switch (timer) {
	case 0U:
		WRITE(cntp_tval_el0, value);
		break;
	case 1U:
		WRITE(cntv_tval_el0, value);
		break;
	default:
		WRITE(cnthp_tval_el2, value);
		break;
	}
}

static uint64_t read_tval(uint32_t timer)
{
	return (timer == 0U) ? READ(cntp_tval_el0) : (timer == 1U) ? READ(cntv_tval_el0) : READ(cnthp_tval_el2);
}

static uint64_t counter(uint32_t timer)
{
	__asm__ volatile("isb");
	return (timer == 1U) ? READ(cntvct_el0) : READ(cntpct_el0);
}

static const uint32_t ppis[] = { 30U, 27U, 26U };

static void test_timer_registers(void)
{
	static const uint64_t values[] = { 0U, 1U, 0x7FFFFFFFFFFFFFFFU, 0x8000000000000000U, 0xFFFFFFFFFFFFFFFFU };
	uint32_t timer;
	uint32_t i;
	uint32_t ctl;

	reset_gic();
	WRITE(cntvoff_el2, 0x123456789ABU);
	for (timer = 0U; timer < 3U; timer++) {
		for (i = 0U; i < ARRAY_SIZE(values); i++) {
			write_cval(timer, values[i]);
			put("cval");
			put_number(timer);
			put_hex(read_cval(timer), 16);
			for (ctl = 0U; ctl < 8U; ctl++) {
				if (timer == 1U && i == 3U) {
					continue;	/* the virtual count starts below 0: near this value */
				}
				write_ctl(timer, 0xF0U | ctl);
				put_hex(read_ctl(timer), 2);
				put_hex(GICD(ISPENDR) >> 16, 4);
			}
			write_ctl(timer, 0U);
			GICD(ICPENDR) = 0xFFFF0000U;
			put_char('\n');
		}
		for (i = 0U; i < 6U; i++) {
			static const uint64_t distances[] = { 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU, 0U, 0x40000000U, 0xFFFFFFFF10000000U };
			uint64_t before = counter(timer);
			uint64_t written;
			uint64_t after;
			uint64_t distance = (uint64_t)(int64_t)(int32_t)distances[i];
			uint32_t left;

			write_tval(timer, distances[i]);
			after = counter(timer);
			written = read_cval(timer) - distance;
			left = (uint32_t)read_tval(timer);
			put("tval");
			put_number(timer);
			put_number((written >= before) && (written <= after));
			put_number(((uint32_t)distance - left) < 0x1000000U);
			put_char('\n');
		}
	}
	put("offset");
	put_number(((READ(cntpct_el0) - READ(cntvct_el0)) - 0x123456789ABU + 0x100000U) < 0x200000U);
	put_char('\n');
	WRITE(cntvoff_el2, 0U);
}

/* The interrupt comes to code that waits for it, at each level */
static void test_timer_interrupts(void)
{
	static const uint32_t spin[] = { INSN_B_SELF };
	static const uint32_t wait[] = { INSN_WFI, INSN_DAIFCLR(2U), INSN_NOP };
	uint32_t timer;
	uint32_t level;
	uint32_t i;

	reset_gic();
	for (timer = 0U; timer < 3U; timer++) {
		set_bit(ISENABLER, ppis[timer]);
		for (level = 0U; level < ARRAY_SIZE(levels); level++) {
			WRITE(hcr_el2, HCR_RW | ((el_of(levels[level]) == 2U) ? HCR_IMO : 0U));
			for (i = 0U; i < 3U; i++) {
				write_tval(timer, COUNTS / 4U);
				write_ctl(timer, 1U);
				if ((i == 2U) && (el_of(levels[level]) != 0U)) {
					run_and_report("wfi", wait, ARRAY_SIZE(wait), levels[level], 0U);
				}
				else {
					run_and_report("spin", spin, 1U, levels[level] & ~0x80UL, 0U);
				}
				put_hex(read_ctl(timer), 1);
				put_hex(GICC(HPPIR), 3);
				put_number(counter(timer) >= read_cval(timer));
				put_hex(GICC(IAR), 3);
				write_ctl(timer, 0U);
				barrier();
				put_hex(GICD(ISPENDR), 8);
				GICC(EOIR) = ppis[timer];
				put_hex(GICC(IAR), 3);
				put_char('\n');
			}
		}
	}
	WRITE(hcr_el2, HCR_RW);
}

/* Periodic timers with 2, 3 and 5 units: the order of their interrupts while the core waits in WFI */
static void test_periodic(void)
{
	static const uint32_t periods[] = { 2U, 3U, 5U };
	uint64_t next[3];
	uint32_t counts[3] = { 0U, 0U, 0U };
	uint64_t start;
	uint32_t timer;
	uint32_t i;

	reset_gic();
	WRITE(cntvoff_el2, 0U);
	start = counter(0U);
	for (timer = 0U; timer < 3U; timer++) {
		set_bit(ISENABLER, ppis[timer]);
		next[timer] = start + (periods[timer] * (uint64_t)UNIT) + (timer * (UNIT / 4U));
		write_cval(timer, next[timer]);
		write_ctl(timer, 1U);
	}
	put("periodic");
	for (i = 0U; i < 60U; i++) {
		uint32_t id;

		__asm__ volatile("wfi");
		id = GICC(IAR);
		if (id == SPURIOUS) {
			i--;
			continue;
		}
		timer = (id == ppis[0]) ? 0U : (id == ppis[1]) ? 1U : 2U;
		put_number(timer);
		counts[timer]++;
		next[timer] += periods[timer] * (uint64_t)UNIT;
		write_cval(timer, next[timer]);
		barrier();
		GICC(EOIR) = id;
		barrier();
	}
	for (timer = 0U; timer < 3U; timer++) {
		write_ctl(timer, 0U);
		put_hex(counts[timer], 2);
	}
	put_char('\n');
}

/* ------------------------------------------------------------------ */
/*
 * What QEMU 8.2 has in another way than the Raspberry Pi 4's GIC-400 (more
 * bits of the priorities, PPIs with a trigger that can be written, a byte of
 * 0 in GICD_SPENDSGIR), and the exact time of a timer's interrupt. On
 * QEMU, which is told by its missing DBGAUTHSTATUS_EL1, nothing runs.
 */
static uint32_t failures;

static void expect(const char *what, uint64_t actual, uint64_t expected)
{
	if (actual != expected) {
		failures++;
		put("FAILED: ");
		put(what);
		put_hex(actual, 16);
		put_char('\n');
	}
}

/*
 * The board's serial port, a model of athrill-device: it sends the first
 * word of the last line, and its interrupt says when it has sent it.
 */
#define UART(offset) (*(volatile uint32_t *)(0x0A100000UL + (offset)))
#define UART_INTERRUPT 80U

static void test_device(void)
{
	const char *text = "beyond";
	uint32_t i = 0U;

	reset_gic();
	set_bit(ISENABLER, UART_INTERRUPT);
	while (text[i] != '\0') {
		UART(0x08U) = (uint32_t)text[i];
		i++;
	}
	UART(0x30U) = 1U;		/* interrupt when all is sent */
	barrier();
	expect("the device's interrupt, early", GICC(HPPIR), SPURIOUS);
	__asm__ volatile("wfi");
	expect("the device's interrupt", GICC(IAR), UART_INTERRUPT);
	expect("the device's status", UART(0x18U) & 1U, 1U);
	UART(0x30U) = 0U;
	barrier();
	GICC(EOIR) = UART_INTERRUPT;
	expect("the device's interrupt, afterwards", GICC(IAR), SPURIOUS);
}

static void test_beyond_qemu(void)
{
	static const uint32_t probe_word[] = { 0xD5307EC0U };	/* mrs x0, dbgauthstatus_el1 */
	static const uint32_t spin[] = { INSN_B_SELF };
	static const uint32_t start[] = { 0xD51BE200U, INSN_B_SELF };	/* msr cntp_tval_el0, x0; b . */
	static const uint32_t counting[] = { 0x91000400U, 0x17FFFFFFU };	/* 1: add x0, x0, #1; b 1b */
	struct probe p = run(probe_word, 1U, EL2H, 0U, 0U);
	uint32_t timer;
	uint64_t deadline;

	if (completed(&p)) {
		reset_gic();
		expect("GICD_TYPER", GICD(TYPER), 0xFC07U);
		expect("GICD_IIDR", GICD(8U), 0x0200143BU);
		expect("GICC_IIDR", GICC(0xFCU), 0x0202143BU);
		GICC(PMR) = 0xFFU;
		expect("GICC_PMR", GICC(PMR), 0xF0U);
		GICC(BPR) = 0U;
		expect("GICC_BPR", GICC(BPR), 3U);
		GICD(IPRIORITYR + 64U) = 0x1F2F3F4FU;
		expect("GICD_IPRIORITYR", GICD(IPRIORITYR + 64U), 0x10203040U);
		GICD(ICFGR + 4U) = 0xFFFFFFFFU;
		expect("GICD_ICFGR1", GICD(ICFGR + 4U), 0U);
		GICD(SPENDSGIR) = 0x01000101U;
		expect("GICD_ISPENDR", GICD(ISPENDR), 0xBU);
		GICD(CPENDSGIR) = 0x01000001U;
		expect("GICD_ISPENDR", GICD(ISPENDR), 0x2U);
		GICD(CPENDSGIR) = 0x00000100U;
		GICC(PMR) = 0xF0U;
		pend(FIRST_SPI);
		expect("GICC_IAR", GICC(IAR), FIRST_SPI);
		expect("GICC_APR0", GICC(0xD0U), 1U << 4);
		GICC(EOIR) = FIRST_SPI;
		expect("GICC_APR0 after the end", GICC(0xD0U), 0U);

		WRITE(hcr_el2, HCR_RW | HCR_IMO);
		for (timer = 0U; timer < 3U; timer++) {		/* at the count, not one instruction later */
			set_bit(ISENABLER, ppis[timer]);
			deadline = counter(timer) + 1000U;
			write_cval(timer, deadline);
			write_ctl(timer, 1U);
			p = run(spin, 1U, EL2H & ~0x80UL, 0U, 0U);
			expect("the vector", p.vector, 0x280U);
			expect("the time", (counter(timer) - deadline) < 100U, 1U);
			write_ctl(timer, 0U);
			deadline = counter(timer) + 5400U;	/* 10,000 clocks of 100 MHz */
			write_cval(timer, deadline);
			write_ctl(timer, 1U);
			p = run(counting, 2U, EL2H & ~0x80UL, 0U, 0U);
			expect("the instructions", (p.x[0] > 4500U) && (p.x[0] < 5000U), 1U);
			write_ctl(timer, 0U);
		}
		write_cval(0U, ~0UL);		/* a near time that is set by the code itself */
		write_ctl(0U, 1U);
		p = run(start, 2U, EL2H & ~0x80UL, 50U, 0U);
		expect("the vector", p.vector, 0x280U);
		expect("the near time", (counter(0U) - read_cval(0U)) < 100U, 1U);
		write_ctl(0U, 0U);
		WRITE(hcr_el2, HCR_RW | HCR_IMO | HCR_FMO | HCR_VI | HCR_VF);
		p = run(spin, 1U, 0x5U, 0U, 0U);		/* the order is the processor's choice */
		WRITE(hcr_el2, HCR_RW);
		expect("virtual FIQ and IRQ", p.vector, 0x300U);
		test_device();
	}
	else {
		put("beyond");
	}
	put(" QEMU: failures ");
	put_number(failures);
	put_char('\n');
}

int main(void)
{
	WRITE(hcr_el2, HCR_RW);
	WRITE(cptr_el2, 0x33FFU);
	WRITE(cntkctl_el1, 0U);
	WRITE(cnthctl_el2, 3U);
	write_ctl(0U, 0U);
	write_ctl(1U, 0U);
	write_ctl(2U, 0U);
	test_registers();
	test_random();
	test_routing();
	test_instructions();
	test_nesting();
	test_timer_registers();
	test_timer_interrupts();
	test_periodic();
	test_beyond_qemu();
	put("end\n");
	return 0;
}
