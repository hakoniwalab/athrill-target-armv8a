/*
 * Address translation: the EL1&0 and the EL2 regime, stage 1.
 *
 * This program runs at EL2 with its own translation on. The tests build
 * tables for a window of addresses, access it from EL0, EL1 and EL2, or let
 * AT translate addresses, and print the results.
 */
#include "../exception/probe.h"

#define RAM 0x40000000UL
#define TARGET 0x40400000UL		/* 2 MiB of RAM that only the windows show */
#define TARGET_PAGES 32U
#define ALIAS 0xC0000000UL		/* where EL2 sees all the RAM writable */

/* Descriptors */
#define TABLE 3UL
#define PAGE 3UL
#define BLOCK 1UL
#define ATTR(index) ((uint64_t)(index) << 2)
#define AP1 (1UL << 6)			/* EL0 too */
#define AP2 (1UL << 7)			/* read-only */
#define INNER (3UL << 8)
#define AF (1UL << 10)
#define NG (1UL << 11)
#define PXN (1UL << 53)
#define UXN (1UL << 54)
#define MEMORY (ATTR(1) | INNER | AF)
#define DEVICE (ATTR(0) | AF)

/* Attr0 Device-nGnRnE, 1 Write-Back, 2 Non-cacheable, 3 Device-nGnRE, 4 Device-GRE, 5 Write-Through, 6, 7 mixed */
#define MAIR 0xF44FBB0C0444FF00UL
/* 4 KiB, 39 bits of address, 44 bits of output */
#define TCR_EL2_VALUE (25UL | (4UL << 16) | 0x3500UL)
#define TCR_EL1_VALUE (25UL | (25UL << 16) | (2UL << 30) | (4UL << 32) | 0x35003500UL)

#define SCTLR_M 0x1UL
#define SCTLR_A 0x2UL
#define SCTLR_WXN (1UL << 19)
#define HCR_RW (1UL << 31)
#define HCR_TGE (1UL << 27)

/* The windows of 1 GiB: the same tables below, at a low address of both regimes and a high one of EL1's */
#define LOW 0x80000000UL
#define HIGH 0xFFFFFF8080000000UL

static uint64_t el2_level1[512] __attribute__((aligned(4096)));
static uint64_t el1_level1[512] __attribute__((aligned(4096)));
static uint64_t high_level1[512] __attribute__((aligned(4096)));
static uint64_t ram_level2[512] __attribute__((aligned(4096)));
static uint64_t ram_level3[512] __attribute__((aligned(4096)));
static uint64_t window_level2[512] __attribute__((aligned(4096)));
static uint64_t window_level3[512] __attribute__((aligned(4096)));
static uint64_t other_level1[512] __attribute__((aligned(4096)));
static uint64_t other_level2[512] __attribute__((aligned(4096)));
static uint64_t other_level3[512] __attribute__((aligned(4096)));
/* Tables of every level for both granules, and of random descriptors */
static uint64_t path[4][8192] __attribute__((aligned(65536)));

/* Instructions on the address in x0 */
#define LDR_X1 0xF9400001U
#define STR_X1 0xF9000001U
#define LDR_W1 0xB9400001U
#define LDTR_X1 0xF8400801U
#define STTR_X1 0xF8000801U
#define LDP_X1_X2 0xA9400801U
#define STP_X1_X2 0xA9000801U
#define LDRH_W1 0x79400001U
#define STRH_W1 0x79000001U
#define LDXR_X1 0xC85F7C01U
#define LDAR_X1 0xC8DFFC01U
#define BR_X0 0xD61F0000U
#define BLR_X0 0xD63F0000U
#define DC_ZVA 0xD50B7420U
#define DC_IVAC 0xD5087620U
#define DC_CVAC 0xD50B7A20U
#define DC_CVAU 0xD50B7B20U
#define DC_CIVAC 0xD50B7E20U
#define IC_IVAU 0xD50B7520U

static void forget_all(void)
{
	__asm__ volatile("dsb sy\n\ttlbi alle1\n\ttlbi alle2\n\tdsb sy\n\tisb" : : : "memory");
}

static volatile uint64_t *target_word(uint32_t page, uint32_t offset)
{
	return (volatile uint64_t *)(ALIAS - RAM + TARGET + (page * 4096UL) + offset);
}

/* Each 4 KiB of the target: a BRK, its number, and data */
static void fill_target(void)
{
	uint32_t page;
	uint32_t i;

	for (page = 0U; page < TARGET_PAGES; page++) {
		*target_word(page, 0U) = INSN_BRK(COMPLETED);
		for (i = 8U; i < 128U; i += 8U) {
			*target_word(page, i) = ((uint64_t)page << 32) | i;
			*target_word(page, 4096U - i) = ((uint64_t)page << 32) | (4096U - i);
		}
	}
	sync_code();
}

/*
 * The program itself: text and the code page read-only and executable, data
 * not executable, so that SCTLR_ELx.WXN changes nothing. At EL1 and EL0
 * everything is read-only.
 */
static void start_translation(void)
{
	uint32_t i;

	for (i = 0U; i < 512U; i++) {
		uint64_t page = 0x40200000UL + (i * 4096UL);
		int executable = (page < 0x40300000UL) || (page == (uint64_t)code);

		ram_level3[i] = page | MEMORY | PAGE | AP1 | (executable ? AP2 : UXN);
	}
	ram_level2[1] = (uint64_t)ram_level3 | TABLE;
	ram_level2[2] = TARGET | MEMORY | BLOCK | UXN;
	el2_level1[0] = DEVICE | BLOCK | UXN;
	el2_level1[1] = (uint64_t)ram_level2 | TABLE;
	el2_level1[3] = RAM | MEMORY | BLOCK | UXN;
	el1_level1[1] = RAM | MEMORY | BLOCK | AP1 | AP2;
	el2_level1[2] = (uint64_t)window_level2 | TABLE;
	el1_level1[2] = (uint64_t)window_level2 | TABLE;
	high_level1[2] = (uint64_t)window_level2 | TABLE;
	window_level2[0] = (uint64_t)window_level3 | TABLE;
	WRITE(mair_el1, MAIR);
	WRITE(mair_el2, MAIR);
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(tcr_el2, TCR_EL2_VALUE);
	WRITE(ttbr0_el1, el1_level1);
	WRITE(ttbr1_el1, high_level1);
	WRITE(ttbr0_el2, el2_level1);
	forget_all();
	WRITE(sctlr_el1, SCTLR_M);
	WRITE(sctlr_el2, SCTLR_M);
	code_write_offset = ALIAS - RAM;
}

static struct probe run_one(uint32_t word, uint64_t spsr, uint64_t address)
{
	return run(&word, 1U, spsr, address, 0x1122334455667788UL);
}

static uint64_t mix(uint64_t hash, uint64_t value)
{
	return (hash ^ value) * 0x100000001B3U;
}

static uint64_t mix_probe(uint64_t hash, const struct probe *p)
{
	hash = mix(hash, p->taken_el);
	hash = mix(hash, p->vector);
	hash = mix(hash, p->esr);
	hash = mix(hash, p->elr - (uint64_t)code);
	hash = mix(hash, p->taken_spsr);
	if (!completed(p)) {
		hash = mix(hash, p->far);
	}
	return hash;
}

/* "ok", or the last byte of ESR: WnR and the fault status */
static uint64_t put_outcome(uint64_t hash, uint32_t word, uint64_t spsr, uint64_t address)
{
	struct probe p = run_one(word, spsr, address);

	if (completed(&p)) {
		put(" ok");
	}
	else {
		put_hex(p.esr & 0xFFU, 2);
	}
	return mix_probe(hash, &p);
}

/* PAR_EL1 after AT; its bit 9 (NS) is UNKNOWN */
#define TRANSLATE(operation, address) ({ \
	__asm__ volatile("at " #operation ", %0\n\tisb" : : "r"((uint64_t)(address))); \
	uint64_t par_ = READ(par_el1); \
	((par_ & 1U) != 0U) ? par_ : (par_ & ~0x200UL); })

static void report_access(const char *what, uint32_t word, uint64_t spsr, uint64_t address)
{
	struct probe p = run_one(word, spsr, address);

	put(what);
	put_hex(address, 16);
	report("", spsr, &p);
}

/* ------------------------------------------------------------------ */
/* Permissions */

/* The page's bits: every AP, UXN and PXN, below every table limit, with and without WXN */
static void test_permissions(void)
{
	uint32_t place;
	uint32_t wxn;
	uint32_t limits;
	uint32_t page;

	put("permissions: AT S1E0R S1E0W S1E1R S1E1W; EL0 ldr str br; EL1 ldr str br ldtr sttr; EL2 AT ldr str br ldtr\n");
	for (place = 0U; place < 2U; place++) {
		for (wxn = 0U; wxn < 2U; wxn++) {
			WRITE(sctlr_el1, SCTLR_M | (wxn ? SCTLR_WXN : 0U));
			WRITE(sctlr_el2, SCTLR_M | (wxn ? SCTLR_WXN : 0U));
			for (limits = 0U; limits < 16U; limits++) {
				uint64_t table = (uint64_t)limits << 59;	/* PXNTable, UXNTable, APTable */

				window_level2[0] = (uint64_t)window_level3 | TABLE | ((place == 0U) ? table : 0U);
				el1_level1[2] = (uint64_t)window_level2 | TABLE | ((place == 1U) ? table : 0U);
				el2_level1[2] = el1_level1[2];
				for (page = 0U; page < 16U; page++) {
					uint64_t hash = 0U;

					window_level3[0] = TARGET | MEMORY | PAGE | ((uint64_t)(page & 3U) << 6) | ((uint64_t)(page >> 2) << 53);
					forget_all();
					put_hex((place << 9) | (wxn << 8) | (limits << 4) | page, 3);
					put(":");
					hash = mix(hash, TRANSLATE(s1e0r, LOW));
					hash = mix(hash, TRANSLATE(s1e0w, LOW));
					hash = mix(hash, TRANSLATE(s1e1r, LOW));
					hash = mix(hash, TRANSLATE(s1e1w, LOW));
					hash = mix(hash, TRANSLATE(s12e0r, LOW));
					hash = mix(hash, TRANSLATE(s12e1w, LOW));
					hash = put_outcome(hash, LDR_X1, EL0T, LOW + 8U);
					hash = put_outcome(hash, STR_X1, EL0T, LOW + 64U);
					hash = put_outcome(hash, BR_X0, EL0T, LOW);
					hash = put_outcome(hash, LDR_X1, EL1H, LOW + 8U);
					hash = put_outcome(hash, STR_X1, EL1H, LOW + 64U);
					hash = put_outcome(hash, BR_X0, EL1H, LOW);
					hash = put_outcome(hash, LDTR_X1, EL1H, LOW + 8U);
					hash = put_outcome(hash, STTR_X1, EL1H, LOW + 64U);
					hash = mix(hash, TRANSLATE(s1e2r, LOW));
					hash = mix(hash, TRANSLATE(s1e2w, LOW));
					hash = put_outcome(hash, LDR_X1, EL2H, LOW + 8U);
					hash = put_outcome(hash, STR_X1, EL2H, LOW + 64U);
					hash = put_outcome(hash, BR_X0, EL2H, LOW);
					hash = put_outcome(hash, LDTR_X1, EL2H, LOW + 8U);
					put_hex(hash, 16);
					put_char('\n');
				}
			}
		}
	}
	window_level2[0] = (uint64_t)window_level3 | TABLE;
	el1_level1[2] = (uint64_t)window_level2 | TABLE;
	el2_level1[2] = el1_level1[2];
	WRITE(sctlr_el1, SCTLR_M);
	WRITE(sctlr_el2, SCTLR_M);
	forget_all();
}

/* ------------------------------------------------------------------ */
/* Every level of the walk, through TTBR1_EL1 */

/* The descriptors that lead to an address, down to the leaf's level; returns the table of the first level */
static uint32_t first_level(uint32_t granule, uint32_t bits)
{
	uint32_t stride = granule - 3U;

	return 4U - (((bits - granule) + (stride - 1U)) / stride);
}

static uint64_t *descriptor_at(uint32_t granule, uint32_t bits, uint32_t level, uint64_t address)
{
	uint32_t stride = granule - 3U;
	uint32_t shift = granule + ((3U - level) * stride);
	uint64_t index = (address & ((1UL << bits) - 1U)) >> shift;

	return &path[level][index & ((1UL << stride) - 1U)];
}

static void build_path(uint32_t granule, uint32_t bits, uint32_t leaf, uint64_t address, uint64_t descriptor)
{
	uint32_t level;

	for (level = first_level(granule, bits); level < leaf; level++) {
		*descriptor_at(granule, bits, level, address) = (uint64_t)path[level + 1U] | TABLE;
	}
	*descriptor_at(granule, bits, leaf, address) = descriptor;
}

static void put_walk(const char *what, uint32_t granule, uint32_t bits, uint32_t level)
{
	put(what);
	put(" granule ");
	put_number(granule);
	put(" bits ");
	put_number(bits);
	put(" level ");
	put_number(level);
}

/* The results of the address: PAR_EL1, and what a load, a store and a branch do */
static void put_address(uint64_t address)
{
	uint64_t hash = 0U;
	struct probe p;

	forget_all();
	put_hex(TRANSLATE(s1e1r, address), 16);
	put_hex(TRANSLATE(s1e0w, address), 16);
	p = run_one(LDR_X1, EL1H, address + 8U);
	put_hex(p.x[1], 16);
	hash = mix_probe(hash, &p);
	put_hex(p.esr, 8);
	put_hex(completed(&p) ? 0U : p.far, 16);
	hash = put_outcome(hash, STR_X1, EL0T, address + 64U);
	hash = put_outcome(hash, BR_X0, EL1H, address);
	put_hex(hash, 16);
	put_char('\n');
}

static void use_path(uint32_t granule, uint32_t bits)
{
	uint64_t tcr = TCR_EL1_VALUE & ~((3UL << 30) | (0x3FUL << 16));

	WRITE(tcr_el1, tcr | ((uint64_t)(64U - bits) << 16) | ((granule == 16U) ? (3UL << 30) : (2UL << 30)));
	WRITE(ttbr1_el1, path[first_level(granule, bits)]);
}

static void test_levels(void)
{
	static const uint8_t sizes[] = { 25, 27, 30, 31, 35, 39, 40, 42, 43, 47, 48 };
	static const struct { const char *name; uint64_t clear; uint64_t set; } changes[] = {
		{ "invalid", ~0UL, 0U },
		{ "invalid with other bits", 1U, 0U },
		{ "no access flag", AF, 0U },
		{ "output beyond 44 bits", 0U, 1UL << 45 },
		{ "output and no access flag", AF, 1UL << 47 },
		{ "read-only", 0U, AP2 },
		{ "not for EL0", AP1, 0U },
	};
	uint32_t granule;
	uint32_t i;
	uint32_t k;
	uint32_t leaf;

	for (granule = 12U; granule <= 16U; granule += 4U) {
		for (i = 0U; i < ARRAY_SIZE(sizes); i++) {
			uint32_t bits = sizes[i];
			uint64_t address = ~((1UL << bits) - 1U) | (0x5A5AC0400000UL & ((1UL << bits) - 1U));
			uint32_t first = first_level(granule, bits);

			use_path(granule, bits);
			for (leaf = first; leaf <= 3U; leaf++) {
				uint32_t shift = granule + ((3U - leaf) * (granule - 3U));
				uint64_t output = TARGET & ~((1UL << shift) - 1U);
				uint64_t good = output | MEMORY | AP1 | ((leaf == 3U) ? PAGE : BLOCK);
				uint64_t *descriptor = descriptor_at(granule, bits, leaf, address);

				if (shift < bits) {
					build_path(granule, bits, leaf, address, good);
					put_walk("walk", granule, bits, leaf);
					put_address(address);
					for (k = 0U; k < ARRAY_SIZE(changes); k++) {
						*descriptor = (good & ~changes[k].clear) | changes[k].set;
						put_walk(changes[k].name, granule, bits, leaf);
						put_address(address);
					}
					if (leaf == 3U) {
						*descriptor = good & ~2UL;	/* a block where there are pages only */
						put_walk("reserved", granule, bits, leaf);
						put_address(address);
					}
					else {
						*descriptor = (1UL << 46) | TABLE;
						put_walk("table beyond 44 bits", granule, bits, leaf);
						put_address(address);
						*descriptor = NO_MEMORY | TABLE;
						put_walk("table without memory", granule, bits, leaf);
						put_char('\n');	/* Athrill's core tells of the address: on its own line */
						forget_all();
						report_access("  ldr", LDR_X1, EL1H, address);
						report_access("  str", STR_X1, EL0T, address);
						report_access("  br", BR_X0, EL0T, address);
						report_access("  at s1e1r", 0xD5087800U, EL1H, address);
						report_access("  at s1e0w", 0xD5087860U, EL2H, address);
					}
				}
			}
		}
		use_path(granule, 42U);
		WRITE(ttbr1_el1, NO_MEMORY);
		put("TTBR1_EL1 without memory\n");
		forget_all();
		report_access("  ldr", LDR_X1, EL0T, ~0UL << 40);
		WRITE(ttbr1_el1, 1UL << 46);
		put("TTBR1_EL1 beyond 44 bits");
		put_address(~0UL << 40);
	}
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(ttbr1_el1, high_level1);
	forget_all();
}

/* ------------------------------------------------------------------ */
/* Ranges: TnSZ, EPDn, TBIn, IPS */

static void test_ranges(void)
{
	static const uint64_t edges[] = {
		0U, 0x0000007FFFFFF000UL, 0x0000008000000000UL, 0x0000FFFFFFFFF000UL, 0x0001000000000000UL,
		0x007FFFFFFFFFF000UL, 0x0080000000000000UL, 0x00FFFFFFFFFFF000UL, 0x5A00000000000000UL, 0x5A80000000000000UL,
		0x5AFFFFFFFFFFF000UL, 0xFF00000000000000UL, 0xFF7FFFFFFFFFF000UL, 0xFF80000000000000UL, 0xFFFEFFFFFFFFF000UL,
		0xFFFF000000000000UL, 0xFFFFFF7FFFFFF000UL, 0xFFFFFF8000000000UL, 0xFFFFFFFFFFFFF000UL,
	};
	uint32_t size;
	uint32_t setting;
	uint32_t i;
	uint32_t level;

	/* every first entry of every level: 4 KiB pages of the target */
	for (level = 0U; level < 4U; level++) {
		for (i = 0U; i < 512U; i++) {
			path[level][i] = (level == 3U) ? (TARGET | MEMORY | PAGE | AP1) : ((uint64_t)path[level + 1U] | TABLE);
		}
	}
	put("ranges: PAR_EL1 of S1E1R at each edge, F and FST only\n");
	for (size = 0U; size < 64U; size++) {
		for (setting = 0U; setting < 16U; setting++) {
			uint64_t tcr = TCR_EL1_VALUE & ~((0x3FUL << 16) | 0x3FUL);
			uint32_t first = ((size < 16U) || (size > 39U)) ? 3U : first_level(12U, 64U - size);

			tcr |= size | ((uint64_t)size << 16) | ((uint64_t)(setting & 3U) << 37);	/* TBI */
			tcr |= ((setting & 4U) != 0U) ? (1UL << 7) : 0U;				/* EPD0 */
			tcr |= ((setting & 8U) != 0U) ? (1UL << 23) : 0U;				/* EPD1 */
			WRITE(tcr_el1, tcr);
			WRITE(ttbr0_el1, path[first]);
			WRITE(ttbr1_el1, path[first]);
			forget_all();
			put_hex(size, 2);
			put_hex(setting, 1);
			put(":");
			for (i = 0U; i < ARRAY_SIZE(edges); i++) {
				uint64_t par = TRANSLATE(s1e1r, edges[i]);

				put_hex(((par & 1U) != 0U) ? (par & 0xFFU) : 0U, 2);
			}
			put_char('\n');
		}
	}
	/* EL2: TBI and the one range */
	for (setting = 0U; setting < 2U; setting++) {
		WRITE(tcr_el2, TCR_EL2_VALUE | ((uint64_t)setting << 20));
		put("EL2 TBI");
		put_hex(setting, 1);
		put(":");
		for (i = 0U; i < ARRAY_SIZE(edges); i++) {
			put_hex(TRANSLATE(s1e2r, edges[i] | RAM) & 0xFFFUL, 3);
		}
		put_char('\n');
	}
	WRITE(tcr_el2, TCR_EL2_VALUE);
	/* IPS: the output address may have as many bits, at most the processor's 44 */
	WRITE(ttbr0_el1, el1_level1);
	WRITE(ttbr1_el1, high_level1);
	for (size = 0U; size < 8U; size++) {
		WRITE(tcr_el1, (TCR_EL1_VALUE & ~(7UL << 32)) | ((uint64_t)size << 32));
		put("IPS");
		put_hex(size, 1);
		put(":");
		for (i = 30U; i < 48U; i++) {
			window_level3[0] = (1UL << i) | MEMORY | PAGE | AP1;
			forget_all();
			put_hex(TRANSLATE(s1e1r, HIGH), 16);
		}
		put_char('\n');
	}
	WRITE(tcr_el1, TCR_EL1_VALUE);
	forget_all();
}

/* ------------------------------------------------------------------ */
/* Random tables, registers and addresses, translated by AT */

static uint64_t random_state = 20261223U;

static uint64_t random_bits(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return random_state * 0x2545F4914F6CDD1DUL;
}

static uint64_t random_table(void)
{
	return (uint64_t)path + ((random_bits() % 64U) * 4096U);
}

static uint64_t random_descriptor(void)
{
	uint64_t bits = random_bits();
	uint64_t high = bits & 0xFFF0000000000000UL;		/* limits, UXN, PXN, contiguous, software's */
	uint64_t kind = random_bits() % 16U;
	uint64_t output = random_bits() & 0x00000FFFFFFFF000UL;

	if ((random_bits() % 16U) == 0U) {
		output |= random_bits() & 0x0000F00000000000UL;
	}
	if ((random_bits() % 4U) != 0U) {
		high &= ~0x7800000000000000UL;
	}
	if (kind == 0U) {
		return bits & 0xFFF0FFFFFFFFFFFEUL;		/* invalid */
	}
	if (kind < 12U) {	/* a page at level 3; the tables have to be in RAM, or beyond the output size */
		return high | random_table() | (output & 0x0000F00000000000UL) | (bits & 0xBFCUL)
			| ((((bits >> 12) & 7U) != 0U) ? AF : 0U) | TABLE;
	}
	return high | output | (bits & 0xBFCUL) | ((((bits >> 12) & 7U) != 0U) ? AF : 0U) | BLOCK;
}

static uint64_t random_tsz(void)
{
	return ((random_bits() % 16U) == 0U) ? (random_bits() % 64U) : (16U + (random_bits() % 24U));
}

static uint64_t random_address(uint64_t tcr)
{
	uint64_t address = random_bits();
	uint32_t bits;

	if ((random_bits() % 8U) == 0U) {
		return address;
	}
	if ((address >> 63) != 0U) {
		bits = 64U - ((tcr >> 16) & 0x3FU);
		return (bits > 63U) ? address : (address | ~((1UL << bits) - 1U));
	}
	bits = 64U - (tcr & 0x3FU);
	return (bits > 63U) ? address : (address & ((1UL << bits) - 1U));
}

static void test_random(void)
{
	uint32_t round;
	uint32_t i;
	uint32_t k;

	put("random: how many translate, and the hash of all PAR_EL1\n");
	for (round = 0U; round < 400U; round++) {
		uint64_t hash = 0U;
		uint32_t good = 0U;

		if ((round % 20U) == 0U) {
			for (i = 0U; i < 4U; i++) {
				for (k = 0U; k < 8192U; k++) {
					path[i][k] = random_descriptor();
				}
			}
		}
		for (i = 0U; i < 50U; i++) {
			uint64_t tcr = random_tsz() | (random_tsz() << 16) | (random_bits() & 0x3F003F00UL);
			uint64_t address;
			uint64_t par[6];

			tcr |= (random_bits() & 1U) << 14;				/* TG0: 4 or 64 KiB */
			tcr |= (2UL + (random_bits() & 1U)) << 30;			/* TG1: 4 or 64 KiB */
			tcr |= ((random_bits() % 4U) == 0U) ? ((random_bits() % 8U) << 32) : (5UL << 32);
			tcr |= (random_bits() & 3U) << 37;
			tcr |= ((random_bits() % 16U) == 0U) ? ((1UL << 7) | (1UL << 23)) : 0U;
			WRITE(tcr_el1, tcr);
			WRITE(ttbr0_el1, random_table());
			WRITE(ttbr1_el1, random_table());
			WRITE(sctlr_el1, SCTLR_M | ((random_bits() & 1U) << 19));
			address = random_address(tcr);
			par[0] = TRANSLATE(s1e1r, address);
			par[1] = TRANSLATE(s1e1w, address);
			par[2] = TRANSLATE(s1e0r, address);
			par[3] = TRANSLATE(s1e0w, address);
			par[4] = TRANSLATE(s12e1r, address);
			par[5] = TRANSLATE(s12e0w, address);
			for (k = 0U; k < 6U; k++) {
				hash = mix(hash, par[k]);
			}
			good += ((par[0] & 1U) == 0U) ? 1U : 0U;
		}
		put("random");
		put_hex(round, 3);
		put_hex(good, 2);
		put_hex(hash, 16);
		put_char('\n');
	}
	WRITE(sctlr_el1, SCTLR_M);
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(ttbr0_el1, el1_level1);
	WRITE(ttbr1_el1, high_level1);
	forget_all();
}

/* ------------------------------------------------------------------ */
/* Accesses over a page's end, the order of the faults, tags */

static uint64_t window_page(uint32_t page)
{
	return (TARGET + (page * 4096UL)) | MEMORY | PAGE | AP1;
}

static void test_accesses(void)
{
	static const struct { const char *name; uint32_t word; uint32_t offset; } accesses[] = {
		{ "ldr", LDR_X1, 0xFFC }, { "str", STR_X1, 0xFFC }, { "ldr by 1", LDR_X1, 0xFF9 }, { "str by 7", STR_X1, 0xFFF },
		{ "ldrh", LDRH_W1, 0xFFF }, { "strh", STRH_W1, 0xFFF }, { "ldr w", LDR_W1, 0xFFE }, { "ldtr", LDTR_X1, 0xFFC },
		{ "sttr", STTR_X1, 0xFFD }, { "ldp", LDP_X1_X2, 0xFF8 }, { "stp", STP_X1_X2, 0xFF8 }, { "ldr inside", LDR_X1, 0xFF1 },
		{ "str inside", STR_X1, 0xFF3 },
	};
	static const struct { const char *name; uint64_t first; uint64_t second; } pages[] = {
		{ "both", 0U, 0U },
		{ "second invalid", 0U, 1U },
		{ "first invalid", 1U, 0U },
		{ "both invalid", 1U, 1U },
		{ "second read-only", 0U, AP2 },
		{ "first read-only", AP2, 0U },
		{ "second for EL1", 0U, AP1 },
		{ "second without access flag", 0U, AF },
	};
	uint32_t i;
	uint32_t k;
	uint32_t el;
	uint32_t check;

	for (check = 0U; check < 2U; check++) {
		WRITE(sctlr_el1, SCTLR_M | (check ? SCTLR_A : 0U));
		for (k = 0U; k < ARRAY_SIZE(pages); k++) {
			window_level3[0] = window_page(3U) ^ pages[k].first;
			window_level3[1] = window_page(5U) ^ pages[k].second;	/* not the next one in memory */
			forget_all();
			for (i = 0U; i < ARRAY_SIZE(accesses); i++) {
				for (el = 0U; el < 2U; el++) {
					uint64_t spsr = (el == 0U) ? EL0T : EL1H;
					struct probe p;

					fill_target();
					p = run_one(accesses[i].word, spsr, HIGH + accesses[i].offset);
					put(check ? "checked " : "");
					put(pages[k].name);
					put_char(' ');
					put(accesses[i].name);
					report("", spsr, &p);
					if (completed(&p)) {
						put_hex(p.x[1], 16);
						put_hex(p.x[2], 16);
						put_hex(*target_word(3U, 0xFF0U), 16);
						put_hex(*target_word(3U, 0xFF8U), 16);
						put_hex(*target_word(5U, 0U), 16);
						put_hex(*target_word(5U, 8U), 16);
						put_char('\n');
					}
				}
			}
		}
	}
	/* alignment comes before the translation */
	window_level3[0] = 0U;
	forget_all();
	report_access("ldxr", LDXR_X1, EL1H, HIGH + 4U);
	report_access("ldar", LDAR_X1, EL0T, HIGH + 4U);
	report_access("ldr", LDR_X1, EL1H, HIGH + 4U);
	report_access("ldxr", LDXR_X1, EL1H, HIGH + 8U);
	WRITE(sctlr_el1, SCTLR_M);
	fill_target();
}

/* An ignored top byte: data addresses keep it in FAR, branches drop it */
static void test_top_byte(void)
{
	static const uint64_t addresses[] = {
		HIGH, 0x5AFFFF8080000000UL, 0x00FFFF8080000000UL, LOW, 0x5A00000080000000UL, 0xFF00000080000000UL,
		0x5A7FFF8080000000UL, 0x5A80000080000000UL,
	};
	static const uint32_t eret_el1[] = { 0xD5184020U, 0xD5384002U, 0xD69F03E0U };	/* msr elr_el1, x0; mrs x2, spsr_el1; eret */
	uint32_t setting;
	uint32_t valid;
	uint32_t i;
	uint32_t k;

	for (setting = 0U; setting < 8U; setting++) {
		WRITE(tcr_el1, TCR_EL1_VALUE | ((uint64_t)(setting & 3U) << 37));
		WRITE(tcr_el2, TCR_EL2_VALUE | ((uint64_t)(setting >> 2) << 20));
		for (valid = 0U; valid < 2U; valid++) {
			window_level3[0] = valid ? (window_page(0U) | AP2) : 0U;
			forget_all();
			put("top byte: TBI");
			put_hex(setting, 1);
			put(valid ? "\n" : ", nothing there\n");
			for (i = 0U; i < ARRAY_SIZE(addresses); i++) {
				static const uint64_t all[3] = { EL0T, EL1H, EL2H };

				for (k = 0U; k < 3U; k++) {
					report_access("ldr", LDR_X1, all[k], addresses[i] + 8U);
					report_access("br", BR_X0, all[k], addresses[i]);
					report_access("blr", BLR_X0, all[k], addresses[i]);
				}
				WRITE(spsr_el1, EL0T);
				{
					struct probe p = run(eret_el1, 3U, EL1H, addresses[i], 0U);

					put("eret");
					put_hex(addresses[i], 16);
					report("", EL1H, &p);
				}
				WRITE(spsr_el1, EL1H);
				{
					struct probe p = run(eret_el1, 3U, EL1H, addresses[i], 0U);

					put("eret");
					put_hex(addresses[i], 16);
					report("", EL1H, &p);
				}
			}
		}
	}
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(tcr_el2, TCR_EL2_VALUE);
	forget_all();
}

/* ------------------------------------------------------------------ */
/* TLB maintenance, ASIDs, global pages */

static void put_page(const char *what, uint64_t address)
{
	struct probe p = run_one(LDR_X1, EL1H, address + 8U);

	put(what);
	if (completed(&p)) {
		put(" page");
		put_hex(p.x[1] >> 32, 2);
		put_char('\n');
	}
	else {
		report("", EL1H, &p);
	}
}

#define INVALIDATE(operation, value) \
	__asm__ volatile("dsb sy\n\ttlbi " #operation ", %0\n\tdsb sy\n\tisb" : : "r"((uint64_t)(value)) : "memory")
#define INVALIDATE_ALL(operation) __asm__ volatile("dsb sy\n\ttlbi " #operation "\n\tdsb sy\n\tisb" : : : "memory")

/* The page is used, changed, and after the maintenance the new one is there. */
#define TEST_MAINTENANCE(name, bits, maintain) \
	do { \
		window_level3[0] = window_page(1U) | (bits); \
		forget_all(); \
		put_page(name, HIGH); \
		window_level3[0] = window_page(2U) | (bits); \
		maintain; \
		put_page(name, HIGH); \
		window_level3[0] = 0U; \
		maintain; \
		put_page(name, HIGH); \
	} while (0)

static void test_maintenance(void)
{
	uint64_t operand = (HIGH >> 12) & 0xFFFFFFFFFFFUL;
	uint32_t i;

	fill_target();
	TEST_MAINTENANCE("vae1", 0U, INVALIDATE(vae1, operand));
	TEST_MAINTENANCE("vae1is", NG, INVALIDATE(vae1is, operand));
	TEST_MAINTENANCE("vaae1", NG, INVALIDATE(vaae1, operand));
	TEST_MAINTENANCE("vaae1is", 0U, INVALIDATE(vaae1is, operand));
	TEST_MAINTENANCE("vale1", 0U, INVALIDATE(vale1, operand));
	TEST_MAINTENANCE("vale1is", NG, INVALIDATE(vale1is, operand));
	TEST_MAINTENANCE("vaale1", NG, INVALIDATE(vaale1, operand));
	TEST_MAINTENANCE("vaale1is", 0U, INVALIDATE(vaale1is, operand));
	TEST_MAINTENANCE("aside1", NG, INVALIDATE(aside1, 0U));
	TEST_MAINTENANCE("aside1is", NG, INVALIDATE(aside1is, 0U));
	TEST_MAINTENANCE("vmalle1", 0U, INVALIDATE_ALL(vmalle1));
	TEST_MAINTENANCE("vmalle1is", NG, INVALIDATE_ALL(vmalle1is));
	TEST_MAINTENANCE("vmalls12e1", 0U, INVALIDATE_ALL(vmalls12e1));
	TEST_MAINTENANCE("vmalls12e1is", 0U, INVALIDATE_ALL(vmalls12e1is));
	TEST_MAINTENANCE("alle1", 0U, INVALIDATE_ALL(alle1));
	TEST_MAINTENANCE("alle1is", NG, INVALIDATE_ALL(alle1is));

	/* a block: maintenance of one address in it covers all of it */
	window_level2[1] = TARGET | MEMORY | BLOCK | AP1;
	forget_all();
	for (i = 0U; i < 8U; i++) {
		put_page("block", HIGH + 0x200000UL + (i * 4096UL));
	}
	window_level2[1] = 0U;
	INVALIDATE(vae1, operand + 0x200U + 5U);
	for (i = 0U; i < 8U; i++) {
		put_page("block gone", HIGH + 0x200000UL + (i * 4096UL));
	}

	/* EL2's own */
	window_level3[0] = window_page(1U);
	forget_all();
	put("el2");
	put_hex(*(volatile uint64_t *)(LOW + 8U) >> 32, 2);
	window_level3[0] = window_page(2U);
	INVALIDATE(vae2, LOW >> 12);
	put_hex(*(volatile uint64_t *)(LOW + 8U) >> 32, 2);
	window_level3[0] = window_page(3U);
	INVALIDATE(vale2is, LOW >> 12);
	put_hex(*(volatile uint64_t *)(LOW + 8U) >> 32, 2);
	window_level3[0] = window_page(4U);
	INVALIDATE_ALL(alle2);
	put_hex(*(volatile uint64_t *)(LOW + 8U) >> 32, 2);
	put_char('\n');

	/* instructions: another page at the same address */
	for (i = 1U; i < 3U; i++) {
		struct probe p;

		*(volatile uint32_t *)target_word(i, 0U) = 0xD2800001U | (i << 5);	/* mov x1, #i */
		*((volatile uint32_t *)target_word(i, 0U) + 1) = INSN_BRK(COMPLETED);
		sync_code();
		window_level3[0] = window_page(i) | AP2;
		INVALIDATE(vae1, operand);
		p = run_one(BR_X0, EL1H, HIGH);
		put("instructions of page");
		put_hex(p.x[1], 2);
		put_char('\n');
	}
	fill_target();
}

static void test_asids(void)
{
	uint32_t a1;
	uint32_t i;

	/* two sets of tables: page 6 and 7 not global, page 8 global in both */
	window_level3[0] = window_page(6U) | NG;
	window_level3[1] = window_page(8U);
	other_level1[2] = (uint64_t)other_level2 | TABLE;
	other_level2[0] = (uint64_t)other_level3 | TABLE;
	other_level3[0] = window_page(7U) | NG;
	other_level3[1] = window_page(8U);
	for (a1 = 0U; a1 < 2U; a1++) {
		WRITE(tcr_el1, TCR_EL1_VALUE | (1UL << 36) | ((uint64_t)a1 << 22));	/* 16 bits, TTBR0's or TTBR1's */
		forget_all();
		for (i = 0U; i < 6U; i++) {
			uint64_t asid = (uint64_t)((i & 1U) ? 0x8001U : 0x0001U) << 48;

			if (a1 != 0U) {
				WRITE(ttbr1_el1, asid | (uint64_t)((i & 1U) ? other_level1 : high_level1));
			}
			else {
				WRITE(ttbr0_el1, asid | (uint64_t)el1_level1);
				WRITE(ttbr1_el1, (i & 1U) ? other_level1 : high_level1);
			}
			put_page("asid", HIGH);
			put_page("asid, global", HIGH + 4096U);
		}
	}
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(ttbr0_el1, el1_level1);
	WRITE(ttbr1_el1, high_level1);
	forget_all();
}

/* Changes that need no TLB maintenance: the exception level, and SCTLR_EL1.M */
static void test_changes(void)
{
	static const uint64_t bits[] = { AP2 | UXN, AP1 | AP2, AP1 | AP2 | PXN, AP1 | AP2 | UXN };
	uint32_t i;

	*(volatile uint32_t *)target_word(0U, 0U) = 0xD69F03E0U;	/* eret, to the BRK behind it in the same page */
	*((volatile uint32_t *)target_word(0U, 0U) + 1) = INSN_BRK(COMPLETED);
	sync_code();
	for (i = 0U; i < ARRAY_SIZE(bits); i++) {
		window_level3[0] = TARGET | MEMORY | PAGE | bits[i];
		forget_all();
		WRITE(spsr_el1, EL0T);
		WRITE(elr_el1, HIGH + 4U);
		report_access("eret in a page", BR_X0, EL1H, HIGH);
	}
	fill_target();
	window_level3[0] = window_page(0U);
	forget_all();
	for (i = 0U; i < 4U; i++) {
		WRITE(sctlr_el1, ((i & 1U) == 0U) ? SCTLR_M : 0U);
		report_access("SCTLR_EL1.M", LDR_X1, EL1H, LOW + 8U);
		report_access("SCTLR_EL1.M", LDR_X1, EL0T, HIGH + 8U);
	}
	WRITE(sctlr_el1, SCTLR_M);
}

/* ------------------------------------------------------------------ */
/* Translation off, HCR_EL2.TGE, attributes, DC ZVA */

static void test_others(void)
{
	static const uint64_t addresses[] = {
		TARGET, 0x00000FFFFFFFF000UL & ~0xFFF00000000UL, 0x0000100000000000UL, 0x0001000000000000UL,
		0x0080000000000000UL, 0xFF00000040400000UL, HIGH,
	};
	uint32_t i;
	uint32_t k;

	WRITE(sctlr_el1, 0U);
	for (k = 0U; k < 4U; k++) {
		WRITE(tcr_el1, TCR_EL1_VALUE | ((uint64_t)k << 37));
		forget_all();
		for (i = 0U; i < ARRAY_SIZE(addresses); i++) {
			put("off: PAR_EL1");
			put_hex(TRANSLATE(s1e1r, addresses[i]), 16);
			put_hex(TRANSLATE(s1e0w, addresses[i]), 16);
			put_char('\n');
			if (i != 1U) {
				report_access("off: ldr", LDR_X1, EL1H, addresses[i] + 8U);
				report_access("off: br", BR_X0, EL0T, addresses[i]);
			}
		}
	}
	WRITE(tcr_el1, TCR_EL1_VALUE);
	WRITE(sctlr_el1, SCTLR_M);
	window_level3[0] = window_page(0U) | AP2;
	forget_all();
	report_access("without TGE", LDR_X1, EL0T, LOW + 8U);

	for (i = 0U; i < 32U; i++) {
		window_level3[0] = TARGET | AF | PAGE | ATTR(i & 7U) | ((uint64_t)(i >> 3) << 8);
		forget_all();
		put("attributes");
		put_hex(TRANSLATE(s1e1r, HIGH), 16);
		put_hex(TRANSLATE(s1e2r, LOW), 16);
		put_char('\n');
	}

	WRITE(sctlr_el1, SCTLR_M | (1UL << 14) | (1UL << 26));		/* DZE, UCI */
	for (k = 0U; k < 4U; k++) {
		static const uint64_t bits[] = { 0U, AP2, AP1, AF };

		window_level3[0] = window_page(9U) ^ bits[k];
		forget_all();
		fill_target();
		report_access("dc zva", DC_ZVA, EL0T, HIGH + 0x44U);
		report_access("dc zva", DC_ZVA, EL1H, HIGH + 0x64U);
		put_hex(*target_word(9U, 0x38U), 16);
		put_hex(*target_word(9U, 0x40U), 16);
		put_hex(*target_word(9U, 0x78U), 16);
		put_char('\n');
	}
	window_level3[0] = 0U;
	forget_all();
	report_access("dc zva", DC_ZVA, EL0T, HIGH + 0x44U);
	window_level3[0] = NO_MEMORY | MEMORY | PAGE | AP1;
	forget_all();
	report_access("no memory", LDR_X1, EL0T, HIGH + 8U);
	report_access("no memory", STR_X1, EL1H, HIGH + 8U);
	report_access("no memory", LDR_X1, EL2H, LOW + 8U);
	window_level3[0] |= AP2;
	forget_all();
	report_access("no memory", BR_X0, EL0T, HIGH + 8U);
	report_access("no memory", BR_X0, EL1H, HIGH + 8U);
	WRITE(sctlr_el1, SCTLR_M);
}

/* ------------------------------------------------------------------ */
/*
 * What QEMU 8.2 leaves out: the alignment Device memory needs, the faults of
 * cache maintenance by address, and that HCR_EL2.TGE turns EL0's translation
 * off. The expected results are the Arm
 * Architecture Reference Manual's. On QEMU, which is told by its missing
 * DBGAUTHSTATUS_EL1, nothing runs.
 */
static uint32_t failures;

static void expect(const char *what, uint32_t word, uint64_t spsr, uint64_t address, uint64_t esr, uint64_t far)
{
	struct probe p = run_one(word, spsr, address);

	if ((esr == 0U) ? completed(&p) : ((p.esr == esr) && (p.far == far))) {
		return;
	}
	failures++;
	put("FAILED: ");
	put(what);
	report("", spsr, &p);
}

static void test_beyond_qemu(void)
{
	struct probe p = run_one(0xD5307EC0U, EL2H, 0U);	/* mrs x0, dbgauthstatus_el1 */

	if (completed(&p)) {
		window_level3[0] = TARGET | DEVICE | PAGE | AP1 | UXN | PXN;
		window_level3[1] = window_page(1U);
		forget_all();
		expect("device, aligned", LDR_X1, EL1H, HIGH + 8U, 0U, 0U);
		expect("device, ldr", LDR_X1, EL1H, HIGH + 12U, 0x96000021U, HIGH + 12U);
		expect("device, str", STR_X1, EL0T, HIGH + 12U, 0x92000061U, HIGH + 12U);
		expect("device, over the end", LDR_X1, EL1H, HIGH + 0xFFCU, 0x96000021U, HIGH + 0xFFCU);
		expect("device, el2", LDR_X1, EL2H, LOW + 12U, 0x96000021U, LOW + 12U);
		expect("device, dc zva", DC_ZVA, EL1H, HIGH + 0x40U, 0x96000061U, HIGH + 0x40U);
		window_level3[0] = window_page(0U);
		window_level3[1] = (TARGET + 4096U) | DEVICE | PAGE | AP1;
		forget_all();
		expect("into a device", STR_X1, EL1H, HIGH + 0xFFCU, 0x96000061U, HIGH + 0x1000U);

		WRITE(sctlr_el1, SCTLR_M | (1UL << 26));		/* UCI */
		window_level3[0] = 0U;
		window_level3[1] = (window_page(1U) | AP2) & ~AP1;
		forget_all();
		expect("dc cvac", DC_CVAC, EL1H, HIGH + 4U, 0x96000147U, HIGH + 4U);
		expect("dc cvau", DC_CVAU, EL0T, HIGH + 4U, 0x92000147U, HIGH + 4U);
		expect("dc civac", DC_CIVAC, EL2H, LOW + 4U, 0x96000147U, LOW + 4U);
		expect("ic ivau", IC_IVAU, EL1H, HIGH + 4U, 0x96000147U, HIGH + 4U);
		window_level3[0] = window_page(1U) & ~AF;
		forget_all();
		expect("dc cvau, no access flag", DC_CVAU, EL1H, HIGH + 4U, 0x9600014BU, HIGH + 4U);
		expect("dc ivac", DC_IVAC, EL1H, HIGH + 0x1000U, 0x9600014FU, HIGH + 0x1000U);
		expect("dc cvac, read-only", DC_CVAC, EL1H, HIGH + 0x1000U, 0U, 0U);
		expect("dc cvac, not for EL0", DC_CVAC, EL0T, HIGH + 0x1000U, 0x9200014FU, HIGH + 0x1000U);
		WRITE(sctlr_el1, SCTLR_M);

		window_level3[0] = window_page(0U) | AP2;
		WRITE(hcr_el2, HCR_RW | HCR_TGE);
		forget_all();
		expect("TGE, no memory", LDR_X1, EL0T, LOW + 8U, 0x92000010U, LOW + 8U);
		expect("TGE, memory", LDR_X1, EL0T, TARGET + 8U, 0U, 0U);
		expect("TGE, beyond the output size", LDR_X1, EL0T, HIGH + 8U, 0x92000000U, HIGH + 8U);
		expect("TGE, br", BR_X0, EL0T, HIGH, 0x82000000U, HIGH);
		WRITE(hcr_el2, HCR_RW);
		forget_all();
		expect("without TGE", LDR_X1, EL0T, LOW + 8U, 0U, 0U);
	}
	put("beyond QEMU: failures ");
	put_number(failures);
	put_char('\n');
}

int main(void)
{
	WRITE(hcr_el2, HCR_RW);
	WRITE(cptr_el2, 0x33FFU);
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(vttbr_el2, 0U);
	start_translation();
	fill_target();
	test_permissions();
	test_levels();
	test_ranges();
	test_random();
	test_accesses();
	test_top_byte();
	test_maintenance();
	test_asids();
	test_changes();
	test_others();
	test_beyond_qemu();
	put("end\n");
	return 0;
}
