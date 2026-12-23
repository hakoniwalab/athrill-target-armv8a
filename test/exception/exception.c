/*
 * The exceptions and the system registers of EL0, EL1 and EL2: runs short
 * pieces of code at each level and prints which exception ends them.
 *
 * A line is: what ran, at which level (t: with SP_EL0, h: with its own stack
 * pointer), and "completed" or the level and vector the exception went to
 * with ESR, ELR (from the start of the code), SPSR and FAR. The handler's DAIF
 * is shown when it does not mask everything.
 */
#include <stdint.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define COMPLETED 0x7A7AU		/* the comment of the BRK behind the code */
#define INSN_BRK(imm) (0xD4200000U | ((imm) << 5))
#define INSN_NOP 0xD503201FU
#define NO_MEMORY 0x60000000UL		/* behind the RAM of both machines */

struct probe {
	uint64_t x[4];
	uint64_t spsr;
	uint64_t pc;
	uint64_t sp_el0;
	uint64_t sp_el1;
	uint64_t sp_el2;
	uint64_t taken_el;
	uint64_t vector;
	uint64_t esr;
	uint64_t elr;
	uint64_t taken_spsr;
	uint64_t far;
	uint64_t daif;		/* in the handler */
};

void run_probe(struct probe *p);

enum kind { NORMAL, ACCESS_ONLY, OPERATION, TRANSLATION, TIMER, SKIPPED };

struct system_entry {
	uint32_t encoding;	/* op0:op1:CRn:CRm:op2 */
	const char *name;
	int readable;
	int writable;
	enum kind kind;
	uint64_t compared;
};

#include "registers.h"

static uint32_t code[16] __attribute__((aligned(64)));
static uint32_t landing[2] __attribute__((aligned(64)));
static uint64_t data[32] __attribute__((aligned(256)));
static uint64_t stacks[3][32] __attribute__((aligned(256)));

#define READ(name) ({ uint64_t v_; __asm__ volatile("mrs %0, " #name : "=r"(v_)); v_; })
#define WRITE(name, value) __asm__ volatile("msr " #name ", %0\n\tisb" : : "r"((uint64_t)(value)))

/* The compiler calls these for structures. */
void *memcpy(void *to, const void *from, unsigned long size)
{
	unsigned long i;

	for (i = 0U; i < size; i += 8U) {	/* the structures here consist of 64-bit words */
		((volatile uint64_t *)to)[i / 8U] = ((const uint64_t *)from)[i / 8U];
	}
	return to;
}

void *memset(void *to, int value, unsigned long size)
{
	unsigned long i;

	for (i = 0U; i < size; i++) {
		((volatile uint8_t *)to)[i] = (uint8_t)value;
	}
	return to;
}

static void put_char(char c)
{
	*(volatile uint32_t *)0x09000000UL = (unsigned char)c;
}

static void put(const char *text)
{
	while (*text != '\0') {
		put_char(*text);
		text++;
	}
}

static void put_hex(uint64_t value, int digits)
{
	put_char(' ');
	while (digits > 0) {
		digits--;
		put_char("0123456789abcdef"[(value >> (4 * digits)) & 15U]);
	}
}

static void put_number(uint64_t value)
{
	if (value >= 10U) {
		put_number(value / 10U);
	}
	put_char((char)('0' + (value % 10U)));
}

/* PSTATE for a level: M, with all interrupts masked */
#define EL0T 0x3C0U
#define EL1T 0x3C4U
#define EL1H 0x3C5U
#define EL2T 0x3C8U
#define EL2H 0x3C9U
static const uint32_t levels[] = { EL0T, EL1T, EL1H, EL2T, EL2H };

static uint32_t el_of(uint64_t spsr)
{
	return (uint32_t)(spsr >> 2) & 3U;
}

static void sync_code(void)
{
	__asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" : : : "memory");
}

/* Runs the words at the level; the BRK behind them ends them. */
static struct probe run(const uint32_t *words, uint32_t count, uint64_t spsr, uint64_t x0, uint64_t x1)
{
	struct probe p = { .x = { x0, x1 }, .spsr = spsr, .pc = (uint64_t)code };
	uint32_t i;

	for (i = 0U; i < count; i++) {
		code[i] = words[i];
	}
	code[count] = INSN_BRK(COMPLETED);
	sync_code();
	p.sp_el0 = (uint64_t)&stacks[0][16];
	p.sp_el1 = (uint64_t)&stacks[1][16];
	p.sp_el2 = (uint64_t)&stacks[2][16];
	run_probe(&p);
	return p;
}

static int completed(const struct probe *p)
{
	return (p->esr & 0xFC00FFFFU) == (0xF0000000U | COMPLETED);
}

static void put_level(uint64_t spsr)
{
	put(" EL");
	put_number(el_of(spsr));
	put_char(((spsr & 1U) != 0U) ? 'h' : 't');
}

static void put_exception(const struct probe *p)
{
	uint32_t ec = (uint32_t)(p->esr >> 26);

	put(" -> EL");
	put_number(p->taken_el);
	put_hex(p->vector, 3);
	put_hex(p->esr, 8);
	put_hex(p->elr - (uint64_t)code, 16);
	put_hex(p->taken_spsr, 8);
	if (((ec >= 0x20U) && (ec <= 0x25U))) {
		put(" FAR");
		put_hex(p->far, 16);
	}
}

static void report(const char *what, uint64_t spsr, const struct probe *p)
{
	put(what);
	put_level(spsr);
	if (completed(p)) {
		put(" completed");
		put_hex(p->taken_spsr, 8);
	}
	else {
		put_exception(p);
	}
	if (p->daif != 0x3C0U) {
		put(" DAIF");
		put_hex(p->daif, 3);
	}
	put_char('\n');
}

/* ------------------------------------------------------------------ */
/* System registers and instructions */

static uint32_t system_word(uint32_t encoding, int read, uint32_t t)
{
	return 0xD5000000U | (read ? (1U << 21) : 0U) | (encoding << 5) | t;
}

/* Where this simulator does not have the timer or the translation yet: only its traps are compared. */
static int not_yet(const struct system_entry *entry, uint32_t el)
{
	uint32_t crm = (entry->encoding >> 3) & 15U;
	uint32_t op1 = (entry->encoding >> 11) & 7U;
	uint32_t op2 = entry->encoding & 7U;
	uint64_t cnthctl = READ(cnthctl_el2);
	uint64_t cntkctl = READ(cntkctl_el1);
	int hyp = (op1 == 4U);
	int allowed;

	if (entry->kind == TRANSLATION) {
		return (el == 2U) || ((el == 1U) && !hyp);
	}
	if (entry->kind != TIMER) {
		return 0;
	}
	if (hyp || (el == 2U)) {
		return el == 2U;
	}
	if (crm == 0U) {			/* CNTPCT_EL0, CNTVCT_EL0 */
		allowed = (op2 == 2U) || ((cnthctl & 1U) != 0U);
		return allowed && ((el == 1U) || ((cntkctl & ((op2 == 1U) ? 1U : 2U)) != 0U));
	}
	allowed = (crm == 3U) || ((cnthctl & 2U) != 0U);	/* CNTV_*, CNTP_* */
	return allowed && ((el == 1U) || ((cntkctl & ((crm == 2U) ? 0x200U : 0x100U)) != 0U));
}

/*
 * Accesses left out: the write of RMR_EL2, which would reset the processor,
 * and of the read-only CBAR_EL1, which HCR_EL2.TIDCP may trap or leave
 * undefined.
 */
static int never(uint32_t encoding, int read)
{
	return !read && ((encoding == 0xE602U) || (encoding == 0xCF98U));
}

static uint64_t hash_of(const struct probe *p)
{
	uint64_t hash = 0xCBF29CE484222325U;

	hash = (hash ^ p->taken_el) * 0x100000001B3U;
	hash = (hash ^ p->vector) * 0x100000001B3U;
	hash = (hash ^ p->esr) * 0x100000001B3U;
	hash = (hash ^ (p->elr - (uint64_t)code)) * 0x100000001B3U;
	hash = (hash ^ p->taken_spsr) * 0x100000001B3U;
	return hash;
}

static uint16_t entry_numbers[0x10000];	/* by encoding, from 1 */

static void number_entries(void)
{
	uint32_t i;

	for (i = 0U; i < ARRAY_SIZE(system_entries); i++) {
		entry_numbers[system_entries[i].encoding] = (uint16_t)(i + 1U);
	}
}

static const struct system_entry *find_entry(uint32_t encoding)
{
	uint32_t number = entry_numbers[encoding & 0xFFFFU];

	return (number == 0U) ? 0 : &system_entries[number - 1U];
}

/* The access at the level: a register is written with its own value, an operation gets an address. */
static struct probe access(uint32_t encoding, int read, uint64_t spsr)
{
	const struct system_entry *entry = find_entry(encoding);
	uint32_t word;
	uint64_t value = 0U;

	if (!read && (entry != 0) && (entry->kind != TIMER)) {
		if ((encoding >> 14) == 1U) {
			value = (uint64_t)data;
		}
		else {
			struct probe current;

			word = system_word(encoding, 1, 0U);
			current = run(&word, 1U, EL2H, 0U, 0U);
			if (completed(&current)) {
				value = current.x[0];
			}
		}
	}
	word = system_word(encoding, read, 0U);
	return run(&word, 1U, spsr, value, 0U);
}

static void put_access(const char *name, int read)
{
	put(read ? "read " : "write ");
	put(name);
}

static uint64_t baseline[ARRAY_SIZE(system_entries)][2][3];
static const uint32_t access_levels[3] = { EL0T, EL1H, EL2H };

/* Every encoding of MRS, MSR, SYS and SYSL at every level: a line for each allocated one, a count for the others */
static void test_all_encodings(void)
{
	uint32_t encoding;
	uint32_t el;
	int read;

	for (el = 0U; el < 3U; el++) {
		uint32_t undefined = 0U;
		uint32_t others = 0U;

		for (encoding = 0x4000U; encoding < 0x10000U; encoding++) {
			const struct system_entry *entry = find_entry(encoding);

			if ((encoding & 0xFFF8U) == 0xFF10U) {
				continue;	/* CNTPS_*_EL1 of EL3, which QEMU has */
			}
			if ((entry != 0) && ((entry->kind == SKIPPED) || not_yet(entry, el))) {
				continue;
			}
			for (read = 0; read < 2; read++) {
				struct probe p;

				if (never(encoding, read)) {
					continue;
				}
				p = access(encoding, read, access_levels[el]);
				if (entry != 0) {
					put_access(entry->name, read);
					report("", access_levels[el], &p);
				}
				else if (!completed(&p) && (p.esr == 0x02000000U) && (p.elr == (uint64_t)code)) {
					undefined++;
				}
				else {
					others++;
					put_access("unallocated", read);
					put_hex(encoding, 4);
					report("", access_levels[el], &p);
				}
			}
		}
		put("unallocated encodings");
		put_level(access_levels[el]);
		put(": undefined ");
		put_number(undefined);
		put(", others ");
		put_number(others);
		put_char('\n');
	}
}

/* The listed accesses at every level; prints the ones that end otherwise than in the first call. */
static void sweep(const char *setting, int first)
{
	uint32_t i;
	uint32_t el;
	int read;
	uint32_t count = 0U;

	for (i = 0U; i < ARRAY_SIZE(system_entries); i++) {
		const struct system_entry *entry = &system_entries[i];

		if ((entry->kind == SKIPPED) || ((entry->encoding >> 14) == 0U)) {
			continue;
		}
		for (el = 0U; el < 2U; el++) {
			if (not_yet(entry, el)) {
				continue;
			}
			for (read = 0; read < 2; read++) {
				struct probe p;
				uint64_t hash;

				if (never(entry->encoding, read)) {
					continue;
				}
				p = access(entry->encoding, read, access_levels[el]);
				hash = hash_of(&p);
				if (first) {
					baseline[i][read][el] = hash;
					continue;
				}
				count++;
				if (hash != baseline[i][read][el]) {
					put(setting);
					put(": ");
					put_access(entry->name, read);
					report("", access_levels[el], &p);
				}
			}
		}
	}
	if (!first) {
		put(setting);
		put(": ");
		put_number(count);
		put(" accesses\n");
	}
}

static void put_setting(char *text, const char *name, uint64_t value)
{
	int digit;

	while (*name != '\0') {
		*text = *name;
		text++;
		name++;
	}
	*text = '=';
	text++;
	for (digit = 8; digit >= 0; digit--) {
		*text = "0123456789abcdef"[(value >> (4 * digit)) & 15U];
		text++;
	}
	*text = '\0';
}

/* A register's value for the sweeps, and back */
#define SWEEP(name, value) \
	do { \
		uint64_t before_ = READ(name); \
		WRITE(name, value); \
		put_setting(setting, #name, value); \
		sweep(setting, 0); \
		WRITE(name, before_); \
	} while (0)

#define HCR_RW (1UL << 31)
#define HCR_TGE (1UL << 27)
#define HCR_TSC (1UL << 19)
#define HCR_HCD (1UL << 29)

/* Each bit that traps accesses, one at a time */
static void test_traps(void)
{
	static const uint8_t hcr_bits[] = { 9, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 30, 32, 33 };
	static const uint8_t mdcr_bits[] = { 6, 7, 8, 9, 10, 11 };
	static const uint8_t sctlr_bits[] = { 1, 2, 3, 4, 9, 12, 14, 15, 16, 18, 26 };
	char setting[64];
	uint64_t sctlr = READ(sctlr_el1);
	uint32_t i;

	/* nothing trapped by EL2; at EL0 what SCTLR_EL1, PMUSERENR_EL0 and CNTKCTL_EL1 do not enable */
	WRITE(sctlr_el1, 0U);
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(cntkctl_el1, 0U);
	WRITE(cnthctl_el2, 3U);
	sweep("", 1);
	for (i = 0U; i < ARRAY_SIZE(hcr_bits); i++) {
		SWEEP(hcr_el2, HCR_RW | (1UL << hcr_bits[i]));
	}
	for (i = 0U; i < ARRAY_SIZE(mdcr_bits); i++) {
		SWEEP(mdcr_el2, 6U | (1UL << mdcr_bits[i]));
	}
	for (i = 0U; i < ARRAY_SIZE(sctlr_bits); i++) {
		SWEEP(sctlr_el1, 1UL << sctlr_bits[i]);
	}
	for (i = 0U; i < 4U; i++) {
		SWEEP(cpacr_el1, (uint64_t)i << 20);
		SWEEP(pmuserenr_el0, 1UL << i);
	}
	SWEEP(cptr_el2, 0x33FFU | (1UL << 10));
	SWEEP(cptr_el2, 0x33FFU | (1UL << 31));
	SWEEP(mdscr_el1, 1UL << 12);
	SWEEP(cntkctl_el1, 0x1U);
	SWEEP(cntkctl_el1, 0x2U);
	SWEEP(cntkctl_el1, 0x100U);
	SWEEP(cntkctl_el1, 0x200U);
	SWEEP(cnthctl_el2, 0U);
	SWEEP(cnthctl_el2, 1U);
	SWEEP(cnthctl_el2, 2U);
	WRITE(cntkctl_el1, 0x303U);
	SWEEP(cnthctl_el2, 0U);
	WRITE(cntkctl_el1, 0U);

	/* combinations: which trap comes first */
	WRITE(cpacr_el1, 0U);
	SWEEP(cptr_el2, 0x33FFU | (1UL << 10) | (1UL << 31));
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(sctlr_el1, 0x404C200U);		/* everything enabled at EL0 */
	WRITE(pmuserenr_el0, 1U);
	SWEEP(hcr_el2, HCR_RW | (0x1F7EUL << 16));	/* all the traps but TGE and HCD */
	SWEEP(mdcr_el2, 0xF46U);
	WRITE(pmuserenr_el0, 0U);
	WRITE(sctlr_el1, sctlr);
}

/* HCR_EL2.TGE: EL0's exceptions and traps go to EL2 (EL1 cannot run). */
static void test_general_exceptions(void)
{
	uint32_t i;
	int read;

	WRITE(hcr_el2, HCR_RW | HCR_TGE);
	for (i = 0U; i < ARRAY_SIZE(system_entries); i++) {
		const struct system_entry *entry = &system_entries[i];

		if ((entry->kind == SKIPPED) || ((entry->encoding >> 14) == 0U) || not_yet(entry, 0U)) {
			continue;
		}
		for (read = 0; read < 2; read++) {
			struct probe p = access(entry->encoding, read, EL0T);

			if (p.esr != 0x02000000U) {
				put("TGE ");
				put_access(entry->name, read);
				report("", EL0T, &p);
			}
		}
	}
	WRITE(cpacr_el1, 0U);
	{
		struct probe p = access(0xDA20U, 1, EL0T);	/* FPCR */

		report("TGE, CPACR_EL1=0 read FPCR", EL0T, &p);
	}
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(hcr_el2, HCR_RW);
}

/* DCZID_EL0 tells whether DC ZVA is allowed at the level that reads it. */
static void test_dczid(void)
{
	static const uint32_t word = 0xD53B00E0U;	/* mrs x0, dczid_el0 */
	uint32_t setting;
	uint32_t el;

	for (setting = 0U; setting < 4U; setting++) {
		WRITE(sctlr_el1, (setting & 1U) << 14);				/* DZE */
		WRITE(hcr_el2, HCR_RW | ((uint64_t)(setting >> 1) << 28));	/* TDZ */
		put("DCZID_EL0 DZE, TDZ =");
		put_hex(setting & 1U, 1);
		put_hex(setting >> 1, 1);
		put(":");
		for (el = 0U; el < 3U; el++) {
			put_hex(run(&word, 1U, access_levels[el], 0U, 0U).x[0], 2);
		}
		put_char('\n');
	}
	WRITE(hcr_el2, HCR_RW);
	WRITE(sctlr_el1, 0U);
}

/* What the registers hold after a write: the bits with a meaning */
static void test_values(void)
{
	static const uint64_t patterns[] = {
		0U, 0xFFFFFFFFFFFFFFFFU, 0xAAAAAAAAAAAAAAAAU, 0x5555555555555555U, 0x123456789ABCDEF0U, 0x0FEDCBA987654321U,
	};
	uint32_t i;
	uint32_t k;

	for (i = 0U; i < ARRAY_SIZE(system_entries); i++) {
		const struct system_entry *entry = &system_entries[i];
		uint32_t words[4];
		struct probe p;

		if (!entry->readable || (entry->kind != NORMAL)) {
			continue;
		}
		put("value ");
		put(entry->name);
		words[0] = system_word(entry->encoding, 1, 0U);
		p = run(words, 1U, EL2H, 0U, 0U);
		if (!entry->writable) {
			put_hex(p.x[0] & entry->compared, 16);
			put_char('\n');
			continue;
		}
		words[0] = system_word(entry->encoding, 1, 2U);	/* keep it in x2 */
		words[1] = system_word(entry->encoding, 0, 0U);
		words[2] = system_word(entry->encoding, 1, 1U);
		words[3] = system_word(entry->encoding, 0, 2U);
		for (k = 0U; k < ARRAY_SIZE(patterns); k++) {
			p = run(words, 4U, EL2H, patterns[k] & entry->compared, 0U);
			put_hex(p.x[1] & entry->compared, 16);
		}
		put_char('\n');
	}
	for (i = 0U; i < 8U; i++) {
		WRITE(csselr_el1, i);
		put("CCSIDR_EL1");
		put_hex(i, 1);
		if (i == 2U) {
			put(" not compared: QEMU has an L2 cache of another size\n");
			continue;
		}
		put_hex(READ(ccsidr_el1), 16);
		put_char('\n');
	}
	WRITE(csselr_el1, 0U);
	WRITE(pmcntenset_el0, 0x80000005U);
	WRITE(pmcntenclr_el0, 0x4U);
	WRITE(pmovsset_el0, 0x80000005U);
	WRITE(pmovsclr_el0, 0x80000000U);
	WRITE(pmintenset_el1, 0x3U);
	WRITE(pmintenclr_el1, 0x1U);
	put("PMU set and clear");
	put_hex(READ(pmcntenset_el0), 8);
	put_hex(READ(pmcntenclr_el0), 8);
	put_hex(READ(pmovsset_el0), 8);
	put_hex(READ(pmovsclr_el0), 8);
	put_hex(READ(pmintenset_el1), 8);
	put_hex(READ(pmintenclr_el1), 8);
	put_char('\n');
	WRITE(pmcntenclr_el0, 0xFFFFFFFFU);
	WRITE(pmovsclr_el0, 0xFFFFFFFFU);
	WRITE(pmintenclr_el1, 0xFFFFFFFFU);
	WRITE(pmselr_el0, 3U);
	WRITE(pmxevtyper_el0, 0x11U);
	WRITE(pmxevcntr_el0, 0x1234U);
	WRITE(pmselr_el0, 31U);
	WRITE(pmxevtyper_el0, 0x80000000U);
	put("PMU selected");
	put_hex(READ(pmevtyper3_el0), 8);
	put_hex(READ(pmevcntr3_el0), 8);
	put_hex(READ(pmccfiltr_el0), 8);
	put_hex(READ(pmxevtyper_el0), 8);
	WRITE(pmcr_el0, 2U);
	put_hex(READ(pmevcntr3_el0), 8);
	put_hex(READ(pmcr_el0), 8);
	put_char('\n');
	WRITE(pmccfiltr_el0, 0U);
	WRITE(pmselr_el0, 0U);
	WRITE(oslar_el1, 1U);
	put("OSLSR_EL1");
	put_hex(READ(oslsr_el1), 8);
	WRITE(oslar_el1, 0U);
	put_hex(READ(oslsr_el1), 8);
	put_char('\n');
}

/* ------------------------------------------------------------------ */
/* Instructions that take an exception */

struct code_case {
	const char *name;
	uint32_t words[5];
	uint32_t count;
	uint64_t x0;
	int qemu;	/* what QEMU 8.2 does otherwise */
};

/*
 * SMC without a trap: QEMU's `virt` machine takes it as a call of its
 * firmware. Here it is undefined, as there is no EL3.
 */
#define QEMU_SMC 1
/*
 * MSR (immediate) trapped from EL0: QEMU exchanges op1 and op2 in ESR_ELx.ISS,
 * so only the class is compared.
 */
#define QEMU_ISS 2

static void run_everywhere(const struct code_case *cases, uint32_t count, const char *setting, uint32_t from)
{
	uint32_t i;
	uint32_t k;

	for (i = 0U; i < count; i++) {
		for (k = from; k < ARRAY_SIZE(levels); k++) {
			/* flags and masks of each case differ */
			uint64_t spsr = (levels[k] & ~0x3C0UL) | ((uint64_t)((i * 5U) + k) << 28 & 0xF0000000U)
				| ((uint64_t)((i * 3U) + k) << 6 & 0x3C0U);
			struct probe p;

			if (((READ(hcr_el2) & HCR_TGE) != 0U) && (el_of(spsr) == 1U)) {
				continue;
			}
			if ((cases[i].qemu == QEMU_SMC) && (el_of(spsr) != 0U)
				&& ((el_of(spsr) == 2U) || ((READ(hcr_el2) & HCR_TSC) == 0U))) {
				continue;
			}
			p = run(cases[i].words, cases[i].count, spsr, cases[i].x0, 0U);
			if ((cases[i].qemu == QEMU_ISS) && ((p.esr >> 26) == 0x18U)) {
				p.esr &= 0xFE000000U;
			}
			put(setting);
			report(cases[i].name, spsr, &p);
		}
	}
}

static void test_instructions(void)
{
	static const struct code_case cases[] = {
		{ "svc #0", { 0xD4000001U }, 1U, 0U },
		{ "svc #0xffff", { 0xD41FFFE1U }, 1U, 0U },
		{ "hvc #0x1234", { 0xD4024682U }, 1U, 0U },
		{ "smc #0x1234", { 0xD4024683U }, 1U, 0U, QEMU_SMC },
		{ "brk #0x1234", { 0xD4224680U }, 1U, 0U },
		{ "hlt #0x1234", { 0xD4424680U }, 1U, 0U },
		{ "dcps1", { 0xD4A00001U }, 1U, 0U },
		{ "dcps2", { 0xD4A00002U }, 1U, 0U },
		{ "dcps3", { 0xD4A00003U }, 1U, 0U },
		{ "drps", { 0xD6BF03E0U }, 1U, 0U },
		{ "udf #0", { 0x00000000U }, 1U, 0U },
		{ "udf #0xffff", { 0x0000FFFFU }, 1U, 0U },
		{ "unallocated word", { 0xFFFFFFFFU }, 1U, 0U },
		{ "behind a nop", { INSN_NOP, 0x00000000U }, 2U, 0U },
		{ "add with imm6 >= 32", { 0x0B008000U }, 1U, 0U },
		{ "msr daifset, #15", { 0xD5034FDFU }, 1U, 0U, QEMU_ISS },
		{ "msr daifset, #5", { 0xD50345DFU }, 1U, 0U, QEMU_ISS },
		{ "msr daifclr, #15", { 0xD5034FFFU }, 1U, 0U, QEMU_ISS },
		{ "msr daifclr, #10", { 0xD5034AFFU }, 1U, 0U, QEMU_ISS },
		{ "msr daif, x0", { 0xD51B4220U }, 1U, 0x280U },
		{ "mrs x0, daif", { 0xD53B4220U }, 1U, 0U },
		{ "msr spsel, #0", { 0xD50040BFU }, 1U, 0U },
		{ "msr spsel, #1", { 0xD50041BFU }, 1U, 0U },
		{ "msr spsel, x0", { 0xD5184200U }, 1U, 1U },
		{ "msr nzcv, x0", { 0xD51B4200U }, 1U, 0xA0000000U },
		{ "msr pan, #1", { 0xD500419FU }, 1U, 0U },
		{ "msr uao, #1", { 0xD500417FU }, 1U, 0U },
		{ "msr dit, #1", { 0xD503415FU }, 1U, 0U },
		{ "msr tco, #1", { 0xD503419FU }, 1U, 0U },
		{ "msr ssbs, #1", { 0xD503413FU }, 1U, 0U },
		{ "cfinv", { 0xD500401FU }, 1U, 0U },
		{ "wfe", { 0xD503205FU }, 0U, 0U },
	};
	static const struct { const char *name; uint64_t hcr; uint64_t mdcr; } settings[] = {
		{ "", HCR_RW, 6U },
		{ "TGE ", HCR_RW | HCR_TGE, 6U },
		{ "TDE ", HCR_RW, 0x106U },
		{ "TSC ", HCR_RW | HCR_TSC, 6U },
		{ "TSC HCD ", HCR_RW | HCR_TSC | HCR_HCD, 6U },
	};
	uint32_t i;

	for (i = 0U; i < ARRAY_SIZE(settings); i++) {
		WRITE(hcr_el2, settings[i].hcr);
		WRITE(mdcr_el2, settings[i].mdcr);
		run_everywhere(cases, ARRAY_SIZE(cases), settings[i].name, 0U);
	}
	WRITE(hcr_el2, HCR_RW);
	WRITE(mdcr_el2, 6U);
}

/* WFI only where it traps: nothing would wake it. */
static void test_wfi(void)
{
	static const uint32_t wfi = 0xD503207FU;
	uint64_t sctlr = READ(sctlr_el1);
	struct probe p;

	WRITE(sctlr_el1, 0U);
	p = run(&wfi, 1U, EL0T, 0U, 0U);
	report("wfi", EL0T, &p);
	WRITE(hcr_el2, HCR_RW | (1UL << 13));
	p = run(&wfi, 1U, EL0T, 0U, 0U);
	report("TWI wfi", EL0T, &p);
	p = run(&wfi, 1U, EL1H, 0U, 0U);
	report("TWI wfi", EL1H, &p);
	WRITE(sctlr_el1, 1UL << 16);
	p = run(&wfi, 1U, EL0T, 0U, 0U);
	report("nTWI TWI wfi", EL0T, &p);
	WRITE(hcr_el2, HCR_RW | HCR_TGE);
	WRITE(sctlr_el1, 0U);
	p = run(&wfi, 1U, EL0T, 0U, 0U);
	report("TGE wfi", EL0T, &p);
	WRITE(hcr_el2, HCR_RW);
	WRITE(sctlr_el1, sctlr);
}

/* The stack pointers of the levels, and SPSel */
static void test_stack_pointers(void)
{
	static const uint32_t words[] = {
		0xD50040BFU,	/* msr spsel, #0 */
		0x910003E0U,	/* mov x0, sp */
		0x910083FFU,	/* add sp, sp, #32 */
		0xD50041BFU,	/* msr spsel, #1 */
		0x910003E1U,	/* mov x1, sp */
		0x910043FFU,	/* add sp, sp, #16 */
		0xD5384102U,	/* mrs x2, sp_el0 */
	};
	uint32_t k;

	for (k = 1U; k < ARRAY_SIZE(levels); k++) {
		struct probe p = run(words, ARRAY_SIZE(words), levels[k], 0U, 0U);

		report("stack pointers", levels[k], &p);
		put_hex(p.x[0] - (uint64_t)stacks, 4);
		put_hex(p.x[1] - (uint64_t)stacks, 4);
		put_hex(p.x[2] - (uint64_t)stacks, 4);
		put_hex(READ(sp_el0) - (uint64_t)stacks, 4);
		put_hex(READ(sp_el1) - (uint64_t)stacks, 4);
		put_char('\n');
	}
}

/* ------------------------------------------------------------------ */
/* Faults */

static void test_faults(void)
{
	static const struct code_case aligned_cases[] = {
		{ "ldr x1, [x0]", { 0xF9400001U }, 1U, 4U },
		{ "str x1, [x0]", { 0xF9000001U }, 1U, 4U },
		{ "ldr w1, [x0]", { 0xB9400001U }, 1U, 2U },
		{ "strh w1, [x0]", { 0x79000001U }, 1U, 1U },
		{ "ldp x1, x2, [x0]", { 0xA9400801U }, 1U, 8U },
		{ "stp x1, x2, [x0]", { 0xA9000801U }, 1U, 4U },
		{ "ldtr x1, [x0]", { 0xF8400801U }, 1U, 4U },
		{ "ldar x1, [x0]", { 0xC8DFFC01U }, 1U, 4U },
		{ "stlr x1, [x0]", { 0xC89FFC01U }, 1U, 4U },
		{ "ldxr x1, [x0]", { 0xC85F7C01U }, 1U, 4U },
		{ "ldxp x1, x2, [x0]", { 0xC87F0801U }, 1U, 8U },
		{ "ldr x1, [x0], #8", { 0xF8408401U }, 1U, 1U },
	};
	static const struct code_case sp_cases[] = {
		{ "sub sp, #8; ldr x1, [sp]", { 0xD10023FFU, 0xF94003E1U }, 2U, 0U },
		{ "sub sp, #8; str x1, [sp, #8]", { 0xD10023FFU, 0xF90007E1U }, 2U, 0U },
		{ "sub sp, #8; stp x1, x2, [sp, #-16]!", { 0xD10023FFU, 0xA9BF0BE1U }, 2U, 0U },
		{ "sub sp, #8; ldxr x1, [sp]", { 0xD10023FFU, 0xC85F7FE1U }, 2U, 0U },
		{ "sub sp, #8; mov x1, sp", { 0xD10023FFU, 0x910003E1U }, 2U, 0U },
	};
	static const struct code_case memory_cases[] = {
		{ "no memory: ldr x1, [x0]", { 0xF9400001U }, 1U, NO_MEMORY },
		{ "no memory: str x1, [x0]", { 0xF9000001U }, 1U, NO_MEMORY + 8U },
		{ "no memory: ldrb w1, [x0]", { 0x39400001U }, 1U, NO_MEMORY + 3U },
		{ "no memory: ldp x1, x2, [x0]", { 0xA9400801U }, 1U, NO_MEMORY },
		{ "no memory: ldr x1, [x0], #8", { 0xF8408401U }, 1U, NO_MEMORY },
		{ "no memory: br x0", { 0xD61F0000U }, 1U, NO_MEMORY },
		{ "no memory: blr x0", { 0xD63F0000U }, 1U, NO_MEMORY + 64U },
	};
	struct code_case branch_cases[] = {
		{ "br x0 + 1", { 0xD61F0000U }, 1U, (uint64_t)landing + 1U },
		{ "br x0 + 2", { 0xD61F0000U }, 1U, (uint64_t)landing + 2U },
		{ "ret x0 + 3", { 0xD65F0000U }, 1U, (uint64_t)landing + 3U },
	};
	struct code_case moved[ARRAY_SIZE(aligned_cases)];
	uint64_t sctlr1 = READ(sctlr_el1);
	uint64_t sctlr2 = READ(sctlr_el2);
	uint32_t i;
	uint32_t check;

	for (i = 0U; i < ARRAY_SIZE(aligned_cases); i++) {
		moved[i] = aligned_cases[i];
		moved[i].x0 += (uint64_t)data;
	}
	for (check = 0U; check < 2U; check++) {
		uint64_t bits = check * 0x1AUL;		/* A, SA, SA0 */

		WRITE(sctlr_el1, (sctlr1 & ~0x1AUL) | bits);
		WRITE(sctlr_el2, (sctlr2 & ~0xAUL) | (bits & 0xAUL));
		run_everywhere(moved, ARRAY_SIZE(moved), check ? "checked " : "", 0U);
		if (check == 0U) {	/* checked: see test_beyond_qemu() */
			run_everywhere(sp_cases, ARRAY_SIZE(sp_cases), "", 0U);
		}
	}
	WRITE(sctlr_el1, sctlr1);
	WRITE(sctlr_el2, sctlr2);
	run_everywhere(memory_cases, ARRAY_SIZE(memory_cases), "", 0U);
	run_everywhere(branch_cases, ARRAY_SIZE(branch_cases), "", 0U);
	WRITE(hcr_el2, HCR_RW | HCR_TGE);
	run_everywhere(memory_cases, ARRAY_SIZE(memory_cases), "TGE ", 0U);
	run_everywhere(branch_cases, ARRAY_SIZE(branch_cases), "TGE ", 0U);
	WRITE(hcr_el2, HCR_RW);
}

/* ------------------------------------------------------------------ */
/* ERET: every mode, with changing flags and masks */

static void test_return(uint64_t from, uint64_t hcr)
{
	static const uint32_t to_el2[] = { 0xD51C4000U, 0xD51C4021U, 0xD69F03E0U };	/* msr spsr_el2, x0; msr elr_el2, x1; eret */
	static const uint32_t to_el1[] = { 0xD5184000U, 0xD5184021U, 0xD69F03E0U };	/* the same for EL1 */
	uint32_t mode;

	landing[0] = INSN_BRK(COMPLETED);
	WRITE(hcr_el2, hcr);
	for (mode = 0U; mode < 64U; mode++) {
		uint64_t spsr = (mode & 31U) | (((mode * 7U) & 15U) << 28) | ((mode * 11U) & 15U) << 6;
		struct probe p;

		if ((mode & 31U) == 0x10U) {
			continue;	/* AArch32 at EL0, which this simulator does not have */
		}
		if (mode >= 32U) {
			spsr |= 1U << 20;	/* IL */
		}
		p = run((el_of(from) == 2U) ? to_el2 : to_el1, 3U, from, spsr, (uint64_t)landing);
		put("eret");
		put_hex(spsr, 8);
		put(((hcr & HCR_TGE) != 0U) ? " TGE" : "");
		p.elr = p.elr - (uint64_t)landing + (uint64_t)code;
		put_level(from);
		put_exception(&p);
		put_char('\n');
	}
	WRITE(hcr_el2, HCR_RW);
}

/* ------------------------------------------------------------------ */
/*
 * What QEMU 8.2 does not do, or does otherwise. The expected results are the
 * Arm Architecture Reference Manual's and are written here; on QEMU, which is
 * told by its missing DBGAUTHSTATUS_EL1, nothing runs.
 */
static uint32_t failures;

static void expect(const char *what, uint64_t spsr, const struct probe *p, uint32_t el, uint64_t esr, uint64_t elr)
{
	if ((p->taken_el == el) && (p->esr == esr) && ((p->elr - (uint64_t)code) == elr) && (p->taken_spsr == spsr)) {
		return;
	}
	failures++;
	put("FAILED: ");
	report(what, spsr, p);
}

/* ESR_ELx of a trapped MRS or MSR with x0 */
static uint64_t trapped_access(uint32_t encoding, int read)
{
	uint32_t op0 = encoding >> 14;
	uint32_t op1 = (encoding >> 11) & 7U;
	uint32_t crn = (encoding >> 7) & 15U;
	uint32_t crm = (encoding >> 3) & 15U;
	uint32_t op2 = encoding & 7U;

	return 0x62000000U | (op0 << 20) | (op2 << 17) | (op1 << 14) | (crn << 10) | (crm << 1) | (read ? 1U : 0U);
}

/* MDCR_EL2.TPM and TPMCR trap the performance monitors also where PMUSERENR_EL0 lets EL0 use them. */
static void test_monitor_traps(void)
{
	static const uint32_t reads[] = {	/* PMSELR, PMCCNTR, PMXEVCNTR, PMEVCNTR0 to 5 */
		0xDCE5U, 0xDCE8U, 0xDCEAU, 0xDF40U, 0xDF41U, 0xDF42U, 0xDF43U, 0xDF44U, 0xDF45U,
	};
	static const uint32_t writes[] = { 0xDCE4U, 0xDCE5U };	/* PMSWINC, PMSELR */
	static const uint32_t pmcr = 0xDCE0U;
	struct probe p;
	uint32_t i;
	int read;

	WRITE(pmuserenr_el0, 0xFU);
	WRITE(mdcr_el2, 0x46U);
	for (i = 0U; i < ARRAY_SIZE(reads); i++) {
		p = access(reads[i], 1, EL0T);
		expect("TPM read", EL0T, &p, 2U, trapped_access(reads[i], 1), 0U);
	}
	for (i = 0U; i < ARRAY_SIZE(writes); i++) {
		p = access(writes[i], 0, EL0T);
		expect("TPM write", EL0T, &p, 2U, trapped_access(writes[i], 0), 0U);
	}
	WRITE(mdcr_el2, 0x26U);
	for (read = 0; read < 2; read++) {
		p = access(pmcr, read, EL0T);
		expect("TPMCR", EL0T, &p, 2U, trapped_access(pmcr, read), 0U);
		p = access(pmcr, read, EL1H);
		expect("TPMCR", EL1H, &p, 2U, trapped_access(pmcr, read), 0U);
	}
	WRITE(mdcr_el2, 6U);
	WRITE(pmuserenr_el0, 0U);
}

/* An access with SP as its base needs it aligned to 16: SCTLR_EL1.SA0 for EL0, .SA for EL1, SCTLR_EL2.SA for EL2. */
static void test_sp_alignment(uint64_t level)
{
	static const uint32_t words[][2] = {
		{ 0xD10023FFU, 0xF94003E1U },	/* sub sp, sp, #8; ldr x1, [sp] */
		{ 0xD10023FFU, 0xF90007E1U },	/* str x1, [sp, #8] */
		{ 0xD10023FFU, 0xA9BF0BE1U },	/* stp x1, x2, [sp, #-16]! */
		{ 0xD10023FFU, 0xF85F03E1U },	/* ldur x1, [sp, #-16] */
	};
	uint64_t sctlr1 = READ(sctlr_el1);
	uint64_t sctlr2 = READ(sctlr_el2);
	uint32_t el = el_of(level);
	uint32_t checked;
	uint32_t i;

	for (checked = 0U; checked < 3U; checked++) {	/* the level whose check is on */
		WRITE(sctlr_el1, (sctlr1 & ~0x18UL) | ((checked == 0U) ? 0x10U : 0U) | ((checked == 1U) ? 0x8U : 0U));
		WRITE(sctlr_el2, (sctlr2 & ~0x8UL) | ((checked == 2U) ? 0x8U : 0U));
		for (i = 0U; i < ARRAY_SIZE(words); i++) {
			struct probe p = run(words[i], 2U, level, 0U, 0U);

			if (checked == el) {
				expect("SP alignment", level, &p, (el == 2U) ? 2U : 1U, 0x9A000000U, 4U);
			}
			else if (!completed(&p)) {
				failures++;
				report("FAILED: SP alignment not checked", level, &p);
			}
		}
	}
	WRITE(sctlr_el1, sctlr1);
	WRITE(sctlr_el2, sctlr2);
}

static void test_beyond_qemu(void)
{
	static const uint32_t smc = 0xD4024683U;
	static const uint32_t stxr = 0xC8037C01U;	/* stxr w3, x1, [x0]: checked before the monitor here */
	static const uint32_t daifset = 0xD50345DFU;	/* msr daifset, #5 */
	static const uint32_t registers[] = { 0x83F6U, 0x80A4U, 0x9820U };	/* DBGAUTHSTATUS, DBGPRCR, DBGDTR_EL0 */
	uint64_t sctlr1 = READ(sctlr_el1);
	struct probe p = access(registers[0], 1, EL2H);
	uint32_t i;
	uint32_t k;

	if (completed(&p)) {
		for (k = 0U; k < ARRAY_SIZE(levels); k++) {
			uint32_t el = (el_of(levels[k]) == 2U) ? 2U : 1U;
			uint32_t same = (el_of(levels[k]) == 0U) ? 0U : (1U << 26);

			if (el_of(levels[k]) != 0U) {
				p = run(&smc, 1U, levels[k], 0U, 0U);
				expect("smc", levels[k], &p, el, 0x02000000U, 0U);
			}
			p = run(&stxr, 1U, levels[k], (uint64_t)data + 4U, 0U);
			expect("stxr", levels[k], &p, el, 0x92000061U | same, 0U);
			test_sp_alignment(levels[k]);
		}
		WRITE(sctlr_el1, sctlr1 & ~(1UL << 9));	/* UMA */
		p = run(&daifset, 1U, EL0T, 0U, 0U);
		expect("msr daifset", EL0T, &p, 1U, 0x620CD3EAU, 0U);
		WRITE(sctlr_el1, sctlr1);
		for (i = 0U; i < ARRAY_SIZE(registers); i++) {
			p = access(registers[i], 1, EL1H);
			if (!completed(&p)) {
				failures++;
				report("FAILED: debug register", EL1H, &p);
			}
		}
		for (i = 0U; i < 2U; i++) {
			p = access(registers[i], 1, EL0T);
			expect("debug register", EL0T, &p, 1U, 0x02000000U, 0U);
		}
		WRITE(mdcr_el2, 0x206U);		/* TDA */
		p = access(registers[0], 1, EL1H);
		expect("TDA", EL1H, &p, 2U, trapped_access(registers[0], 1), 0U);
		WRITE(mdcr_el2, 0x406U);		/* TDOSA */
		p = access(registers[1], 1, EL1H);
		expect("TDOSA", EL1H, &p, 2U, trapped_access(registers[1], 1), 0U);
		WRITE(mdcr_el2, 6U);
		test_monitor_traps();
	}
	put("beyond QEMU: failures ");
	put_number(failures);
	put_char('\n');
}

int main(void)
{
	number_entries();
	WRITE(hcr_el2, HCR_RW);
	WRITE(oslar_el1, 0U);
	WRITE(sctlr_el1, 0U);
	WRITE(sctlr_el2, 0U);
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(cptr_el2, 0x33FFU);
	WRITE(pmuserenr_el0, 0U);
	WRITE(pmselr_el0, 0U);
	WRITE(cntkctl_el1, 0U);
	WRITE(esr_el1, 0U);
	WRITE(far_el1, 0U);
	test_instructions();
	test_wfi();
	test_stack_pointers();
	test_faults();
	test_return(EL2H, HCR_RW);
	test_return(EL2T, HCR_RW | HCR_TGE);
	test_return(EL1H, HCR_RW);
	test_return(EL0T, HCR_RW);
	test_values();
	test_dczid();
	test_all_encodings();
	test_traps();
	test_general_exceptions();
	test_beyond_qemu();
	put("end\n");
	return 0;
}
