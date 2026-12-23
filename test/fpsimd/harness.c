/*
 * Runs the generated tests of the floating-point and SIMD instructions
 * (cases.S): each instruction word with VECTORS register contents. One output
 * line per instruction:
 *   <instruction> <words> <hash of all the results>
 * The results are x0 to x16, SP, NZCV, FPCR, FPSR, v0 to v31 and, for a load
 * or store, the memory around the address.
 *
 * With DETAIL="<instruction>" it prints a line per word of that instruction
 * instead, and with DETAIL_CASE=<n> too the inputs and results of its nth.
 */
#include <stdint.h>

#define VECTORS 16
#define MEMORY_WORDS 16
#define POOLS 4
#define POOL_WORDS 512		/* a power of two */

struct state {
	uint64_t x[17];
	uint64_t sp;
	uint64_t nzcv;
	uint64_t fpcr;
	uint64_t fpsr;
	uint64_t unused;
	uint64_t v[64];
};

struct test_group {
	const char *name;
	uint32_t first;
	uint32_t cases;
	int32_t first_operand;		/* -1: no memory */
	uint32_t unused;
};

extern const uint32_t test_code[][2];
extern const uint64_t test_operands[][2];
extern const uint8_t test_pools[];
extern const struct test_group test_groups[];
extern const uint64_t test_group_count;
void run_case(struct state *state, void (*code)(void));

/* At a fixed address (link.ld), which the generated addresses point at */
uint64_t test_memory[MEMORY_WORDS] __attribute__((section(".test_memory")));
static uint64_t pools[POOLS][POOL_WORDS];

#ifdef LINUX
long linux_write(const char *data, unsigned long size);
static char output[4096];
static unsigned long output_size;

static void flush_output(void)
{
	linux_write(output, output_size);
	output_size = 0U;
}

static void put_char(char c)
{
	output[output_size] = c;
	output_size++;
	if ((c == '\n') || (output_size == sizeof(output))) {
		flush_output();
	}
}
#else
static void put_char(char c)
{
	*(volatile uint32_t *)0x09000000UL = (unsigned char)c;
}

static void flush_output(void)
{
}
#endif

static void put_string(const char *text)
{
	while (*text != '\0') {
		put_char(*text);
		text++;
	}
}

static void put_hex(uint64_t value, int digits)
{
	while (digits > 0) {
		digits--;
		put_char("0123456789abcdef"[(value >> (4 * digits)) & 15U]);
	}
}

static void put_decimal(uint64_t value)
{
	if (value >= 10U) {
		put_decimal(value / 10U);
	}
	put_char((char)('0' + (value % 10U)));
}

static uint64_t random_state;

static uint64_t next_random(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return random_state;
}

static uint64_t ones(uint32_t bits)
{
	return 0xFFFFFFFFFFFFFFFFU >> (64U - bits);
}

/*
 * A floating-point number: a special one, one whose exponent is near that of
 * 1.0 or of the other formats' and the integers' limits, one at an end of the
 * range (among them denormals of any size), or any bits
 */
static uint64_t random_fp(uint32_t size)
{
	uint32_t e = (size == 16U) ? 5U : ((size == 32U) ? 8U : 11U);
	uint32_t f = size - e - 1U;
	uint64_t bias = ones(e - 1U);
	uint64_t random = next_random();
	uint64_t sign = (random >> 63) << (size - 1U);
	uint64_t fraction = next_random() & ones(f);
	static const int16_t near[8] = { 14, 31, 32, 52, 63, 64, -14, -126 };
	uint64_t exponent;

	switch ((random >> 8) & 3U) {
	case 0U:
		switch (random & 15U) {
		case 0U:
		case 1U:
			return sign;					/* 0.0 */
		case 2U:
		case 3U:
			return sign | (ones(e) << f);			/* infinity */
		case 4U:
			return sign | (ones(e) << f) | (1ULL << (f - 1U)) | fraction;	/* quiet NaN */
		case 5U:
			return sign | (ones(e) << f) | (fraction & ones(f - 1U)) | 1U;	/* signalling NaN */
		case 6U:
			return sign | 1U;				/* the smallest */
		case 7U:
			return sign | fraction;				/* denormal */
		case 8U:
			return sign | ones(f);
		case 9U:
			return sign | (1ULL << f);			/* the smallest normal */
		case 10U:
			return sign | ((ones(e) - 1U) << f) | ones(f);	/* the largest */
		case 11U:
		case 12U:
			return sign | (bias << f);			/* 1.0 */
		case 13U:
			return sign | ((bias - 1U) << f);		/* 0.5 */
		case 14U:
			return sign | (bias << f) | (1ULL << (f - 1U));	/* 1.5 */
		default:
			return sign | ((bias + 1U) << f) | (1ULL << (f - 2U));	/* 2.5 */
		}
	case 1U:
		exponent = bias + (random & 7U) - 3U;
		return sign | (exponent << f) | ((random & 16U) ? fraction : (fraction & ~ones(f - 3U)));
	case 2U:
		exponent = (bias + (uint64_t)(int64_t)near[random & 7U] + ((random >> 4) & 3U) - 2U) & ones(e);
		return sign | (exponent << f) | ((random & 64U) ? fraction : 0U);
	default:
		if ((random & 1U) == 0U) {
			return next_random() & ones(size);
		}
		exponent = (random >> 1) & 3U;
		if ((random & 8U) == 0U) {
			return sign | (exponent << f) | (fraction >> ((random >> 16) % f));
		}
		return sign | ((ones(e) - 1U - exponent) << f) | ((random & 16U) ? fraction : 0U);
	}
}

/* Elements of a random size: any bits, small ones, or ones at the edge of the range */
static uint64_t random_integers(void)
{
	uint64_t random = next_random();
	uint32_t size = 8U << (random & 3U);
	uint64_t value = 0U;
	uint64_t element;
	uint32_t i;

	for (i = 0U; i < 64U; i += size) {
		random = next_random();
		switch ((random >> 8) & 3U) {
		case 0U:
			element = (random & 1U) ? (1ULL << (size - 1U)) : ones(size - 1U);
			break;
		case 1U:
			element = (random & 1U) ? (random >> 60) : (0U - (random >> 60));
			break;
		default:
			element = next_random();
			break;
		}
		value |= (element & ones(size)) << i;
	}
	return value;
}

static void make_pools(void)
{
	uint32_t size;
	uint32_t p;
	uint32_t i;
	uint32_t bit;

	random_state = 0x9E3779B97F4A7C15U;
	for (p = 0U; p < POOLS; p++) {
		size = 16U << p;
		for (i = 0U; i < POOL_WORDS; i++) {
			pools[p][i] = 0U;
			if (size > 64U) {
				pools[p][i] = random_integers();
				continue;
			}
			for (bit = 0U; bit < 64U; bit += size) {
				pools[p][i] |= random_fp(size) << bit;
			}
		}
	}
}

static uint64_t mix(uint64_t hash, uint64_t value)
{
	hash = (hash ^ value) * 0x100000001B3U;
	return hash ^ (hash >> 29);
}

#ifdef DETAIL_CASE
static void put_state(const char *title, const struct state *s, uint32_t word, int uses_memory)
{
	uint32_t numbers[4] = { word & 31U, (word >> 5) & 31U, (word >> 16) & 31U, (word >> 10) & 31U };
	uint32_t i;

	put_string(title);
	for (i = 0U; i < 4U; i++) {
		put_string(" v");
		put_decimal(numbers[i]);
		put_char(' ');
		put_hex(s->v[(2U * numbers[i]) + 1U], 16);
		put_char('_');
		put_hex(s->v[2U * numbers[i]], 16);
	}
	for (i = 0U; i < 3U; i++) {
		put_string(" x");
		put_decimal(numbers[i]);
		put_char(' ');
		put_hex((numbers[i] < 17U) ? s->x[numbers[i]] : s->sp, 16);
	}
	put_string(" nzcv ");
	put_hex(s->nzcv >> 28, 1);
	put_string(" fpcr ");
	put_hex(s->fpcr, 8);
	put_string(" fpsr ");
	put_hex(s->fpsr, 8);
	if (uses_memory) {
		put_string(" memory");
		for (i = 0U; i < MEMORY_WORDS; i++) {
			put_char(' ');
			put_hex(test_memory[i], 16);
		}
	}
	put_char('\n');
}
#endif

static uint64_t run_word(uint32_t number, const uint64_t *operand)
{
	uint32_t word = test_code[number][0];
	const uint64_t *pool = pools[test_pools[number]];
	uint64_t hash = 0xCBF29CE484222325U;
	struct state s;
	uint64_t random;
	uint32_t start;
	uint32_t step;
	uint32_t vector;
	uint32_t i;

	s.unused = 0U;
	/* Every word has its own inputs, whatever ran before it. */
	random_state = 0x9E3779B97F4A7C15U * (number + 1U);
	for (vector = 0U; vector < VECTORS; vector++) {
		random = next_random();
		for (i = 0U; i < 17U; i++) {
			s.x[i] = pools[3][(random + (i * 7U)) % POOL_WORDS];
		}
		s.sp = (uint64_t)&test_memory[0];
		s.nzcv = random & 0xF0000000U;
		start = (uint32_t)(random >> 32);
		step = (uint32_t)(random >> 48) | 1U;
		/* AHP, DN, FZ and RMode in half of the runs; exception bits from before in a quarter */
		random = next_random();
		s.fpcr = (random & 1U) * ((random >> 8) & 0x07C00000U);
		s.fpsr = ((random & 6U) == 0U) ? ((random >> 36) & 0x0800009FU) : 0U;
		for (i = 0U; i < 64U; i++) {
			s.v[i] = pool[(start + (i * step)) % POOL_WORDS];
		}
		if (operand != 0) {
			for (i = 0U; i < MEMORY_WORDS; i++) {
				test_memory[i] = next_random();
			}
			i = (word >> 16) & 31U;
			if (i < 17U) {
				s.x[i] = operand[1];
			}
			i = (word >> 5) & 31U;
			if (i < 17U) {
				s.x[i] = operand[0];
			}
			else if (operand[0] != 0U) {
				s.sp = operand[0];
			}
		}
#ifdef DETAIL_CASE
		put_state("in ", &s, word, operand != 0);
#endif
		run_case(&s, (void (*)(void))(uintptr_t)test_code[number]);
#ifdef DETAIL_CASE
		put_state("out", &s, word, operand != 0);
#endif
		for (i = 0U; i < 17U; i++) {
			hash = mix(hash, s.x[i]);
		}
		hash = mix(mix(mix(mix(hash, s.sp), s.nzcv), s.fpcr), s.fpsr);
		for (i = 0U; i < 64U; i++) {
			hash = mix(hash, s.v[i]);
		}
		if (operand != 0) {
			for (i = 0U; i < MEMORY_WORDS; i++) {
				hash = mix(hash, test_memory[i]);
			}
		}
	}
	return hash;
}

#ifdef DETAIL
static int is_same(const char *a, const char *b)
{
	while ((*a != '\0') && (*a == *b)) {
		a++;
		b++;
	}
	return *a == *b;
}
#endif

int main(void)
{
	uint64_t g;
	uint32_t i;
	uint64_t hash;
	uint64_t one;

	make_pools();
	for (g = 0U; g < test_group_count; g++) {
		const struct test_group *group = &test_groups[g];

#ifdef DETAIL
		if (!is_same(group->name, DETAIL)) {
			continue;
		}
#endif
		hash = 0U;
		for (i = 0U; i < group->cases; i++) {
#ifdef DETAIL_CASE
			if (i != DETAIL_CASE) {
				continue;
			}
#endif
			one = run_word(group->first + i,
				(group->first_operand < 0) ? 0 : test_operands[(uint32_t)group->first_operand + i]);
			hash = mix(hash, one);
#ifdef DETAIL
			put_decimal(i);
			put_char(' ');
			put_hex(test_code[group->first + i][0], 8);
			put_char(' ');
			put_hex(one, 16);
			put_char('\n');
#endif
		}
		put_string(group->name);
		put_char(' ');
		put_decimal(group->cases);
		put_char(' ');
		put_hex(hash, 16);
		put_char('\n');
	}
	put_string("end\n");
	flush_output();
	return 0;
}
