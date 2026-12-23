/*
 * The exceptions of the floating-point and SIMD instructions:
 *   - the traps that CPACR_EL1.FPEN and CPTR_EL2.TFP enable, at every level,
 *     and with HCR_EL2.TGE;
 *   - the data aborts of the loads and stores;
 *   - which words are UNDEFINED. With CPTR_EL2.TFP set no instruction runs:
 *     each word gives an Unknown exception if it is undefined, else the trap.
 *     The words are those of test/fpsimd, the same with one bit changed, and
 *     random ones. One line per WORDS_PER_LINE words: how many were undefined,
 *     and a hash of which ones.
 *
 * The cryptographic instructions are left out: QEMU's Cortex-A72 has them,
 * the Raspberry Pi 4's does not.
 */
#include "../exception/probe.h"

#define WORDS_PER_LINE 2000U
#define CHANGED_PER_WORD 5U
#define RANDOM_WORDS 100000U
#define CPTR_TFP (1UL << 10)
#define HCR_TGE (1UL << 27)
#define HCR_RW (1UL << 31)

extern const uint32_t test_code[][2];		/* ../fpsimd/cases.S */
extern const uint32_t test_code_words;

static const struct {
	const char *name;
	uint32_t word;
} instructions[] = {
	{ "fadd s0, s1, s2", 0x1E222820U },
	{ "fmov x0, d1", 0x9E660020U },
	{ "fcsel d0, d1, d2, eq", 0x1E620C20U },
	{ "fcmp s0, #0.0", 0x1E202008U },
	{ "add v0.16b, v1.16b, v2.16b", 0x4E228420U },
	{ "movi v0.2d, #0", 0x6F00E400U },
	{ "dup v0.2d, x1", 0x4E080C20U },
	{ "umov w0, v1.s[0]", 0x0E043C20U },
	{ "tbl v0.16b, {v1.16b}, v2.16b", 0x4E020020U },
	{ "ldr q0, [x0]", 0x3DC00000U },
	{ "stp d0, d1, [sp]", 0x6D0007E0U },
	{ "ld1 {v0.8b}, [x0]", 0x0C407000U },
	{ "ldr s0, .", 0x1C000000U },
	{ "mrs x0, fpcr", 0xD53B4400U },
	{ "msr fpsr, x0", 0xD51B4420U },
	{ "add x0, x0, x1", 0x8B010000U },
};

static const struct {
	const char *name;
	uint32_t word;
} accesses[] = {
	{ "ldr b0, [x0]", 0x3D400000U },
	{ "ldr q0, [x0]", 0x3DC00000U },
	{ "str h0, [x0]", 0x7D000000U },
	{ "str q0, [x0], #16", 0x3C810400U },
	{ "ldp s0, s1, [x0]", 0x2D400400U },
	{ "ldp q0, q1, [x0]", 0xAD400400U },
	{ "stp q0, q1, [x0]", 0xAD000400U },
	{ "ld4 {v0.4s-v3.4s}, [x0]", 0x4C400800U },
	{ "st1 {v0.16b-v3.16b}, [x0], x1", 0x4C812000U },
	{ "ld1 {v0.d}[1], [x0]", 0x4D408400U },
	{ "ld2r {v0.4s, v1.4s}, [x0]", 0x4D60C800U },
};

static uint64_t memory[4];

static void test_traps(void)
{
	uint32_t i;
	uint32_t level;
	uint32_t setting;
	struct probe p;

	for (setting = 0U; setting < 16U; setting++) {
		uint64_t fpen = setting & 3U;
		uint64_t tfp = ((setting & 4U) != 0U) ? CPTR_TFP : 0U;
		uint64_t tge = ((setting & 8U) != 0U) ? HCR_TGE : 0U;

		put("FPEN");
		put_hex(fpen, 1);
		put((tfp != 0U) ? " TFP" : "");
		put((tge != 0U) ? " TGE" : "");
		put_char('\n');
		WRITE(cpacr_el1, fpen << 20);
		WRITE(cptr_el2, 0x33FFU | tfp);
		WRITE(hcr_el2, HCR_RW | tge);
		for (level = 0U; level < ARRAY_SIZE(levels); level++) {
			if ((tge != 0U) && (el_of(levels[level]) == 1U)) {
				continue;	/* EL1 cannot be entered */
			}
			for (i = 0U; i < ARRAY_SIZE(instructions); i++) {
				p = run(&instructions[i].word, 1U, levels[level], (uint64_t)memory, 0U);
				report(instructions[i].name, levels[level], &p);
			}
		}
	}
	WRITE(cpacr_el1, 3UL << 20);
	WRITE(cptr_el2, 0x33FFU);
	WRITE(hcr_el2, HCR_RW);
}

static void test_aborts(void)
{
	uint32_t i;
	struct probe p;

	for (i = 0U; i < ARRAY_SIZE(accesses); i++) {
		p = run(&accesses[i].word, 1U, EL1H, NO_MEMORY, 64U);
		report(accesses[i].name, EL1H, &p);
		put(" x0");
		put_hex(p.x[0], 16);
		put_char('\n');
	}
}

static uint64_t random_state = 0x9E3779B97F4A7C15U;

static uint64_t next_random(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return random_state;
}

/* In the encodings of the SIMD and floating-point data processing or loads and stores */
static int is_tested(uint32_t word)
{
	int fp = ((word & 0x0E000000U) == 0x0E000000U) || ((word & 0x0E000000U) == 0x0C000000U);
	int crypto = ((word & 0xFF3E0C00U) == 0x4E280800U)		/* AES */
		|| ((word & 0xFF208C00U) == 0x5E000000U)		/* SHA, three registers */
		|| ((word & 0xFF3E0C00U) == 0x5E280800U)		/* SHA, two registers */
		|| ((word & 0xBFE0FC00U) == 0x0EE0E000U);		/* PMULL of 64 bits */

	return fp && !crypto;
}

static uint32_t words;
static uint32_t undefined;
static uint32_t others;
static uint64_t hash;

static void end_line(void)
{
	put("words");
	put_hex(words, 6);
	put(" undefined");
	put_hex(undefined, 4);
	put(" other");
	put_hex(others, 4);
	put_hex(hash, 16);
	put_char('\n');
	undefined = 0U;
	others = 0U;
}

static void test_word(uint32_t word)
{
	struct probe p;
	uint32_t ec;

	if (!is_tested(word)) {
		return;
	}
	p = run(&word, 1U, EL1H, 0U, 0U);
	ec = (uint32_t)(p.esr >> 26);
	undefined += (ec == 0U) ? 1U : 0U;
	others += ((ec != 0U) && (ec != 7U)) ? 1U : 0U;
	hash = (hash ^ ((uint64_t)word << 8) ^ ec) * 0x100000001B3U;
	hash ^= hash >> 29;
#ifdef DETAIL
	put_hex(word, 8);
	put_hex(ec, 2);
	put_char('\n');
#endif
	words++;
	if ((words % WORDS_PER_LINE) == 0U) {
		end_line();
	}
}

static void test_undefined(void)
{
	uint32_t i;
	uint32_t k;

	WRITE(cptr_el2, 0x33FFU | CPTR_TFP);
	for (i = 0U; i < test_code_words; i++) {
		test_word(test_code[i][0]);
		for (k = 0U; k < CHANGED_PER_WORD; k++) {
			test_word(test_code[i][0] ^ (1U << (next_random() >> 59)));
		}
	}
	for (i = 0U; i < RANDOM_WORDS; i++) {
		test_word((uint32_t)(next_random() >> 32) | 0x0C000000U);
	}
	end_line();
	WRITE(cptr_el2, 0x33FFU);
}

int main(void)
{
	test_traps();
	test_aborts();
	test_undefined();
	put("end\n");
	return 0;
}
