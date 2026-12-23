/*
 * Runs the generated instruction tests (cases.S): each instruction word with
 * VECTORS register inputs, one output line per word:
 *   <case number> <word> <hash of all the results>
 * under a line with the instruction's name. The results are x0 to x16, the
 * flags and, for a load or store, the memory around the address.
 *
 * With DETAIL_CASE=<case number> it prints that case's inputs and results
 * instead, to look at a difference.
 */
#include <stdint.h>

#define VECTORS 16
#define REGISTERS 18		/* x0 to x16, NZCV */
#define MEMORY_WORDS 12

struct test_case {
	void (*stub)(void);
	const uint32_t *instruction;
	uint32_t name;
	uint32_t uses_memory;
};

extern const struct test_case test_cases[];
extern const uint64_t test_case_count;
extern const char *const test_names[];
void run_stub(uint64_t registers[REGISTERS], void (*stub)(void));

/* At a fixed address (link.ld), which the generated addresses point at */
uint64_t test_memory[MEMORY_WORDS] __attribute__((section(".test_memory")));

#ifdef LINUX
long linux_write(const char *data, unsigned long size);
static char output[4096];
static unsigned long output_size;

static void put_char(char c)
{
	output[output_size] = c;
	output_size++;
	if ((c == '\n') && (output_size > (sizeof(output) - 256U))) {
		linux_write(output, output_size);
		output_size = 0U;
	}
}

static void flush_output(void)
{
	linux_write(output, output_size);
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

/* A random value, or one at the edge of a range */
static uint64_t next_input(void)
{
	static const uint64_t edges[16] = {
		0U, 1U, 2U, 0xFFFFFFFFFFFFFFFFU, 0x8000000000000000U, 0x7FFFFFFFFFFFFFFFU, 0x80000000U, 0x7FFFFFFFU,
		0xFFFFFFFFU, 0x100000000U, 0xFFFFFFFF80000000U, 0x80U, 0x7FU, 0x8000U, 31U, 64U,
	};
	uint64_t value = next_random();

	switch ((value >> 60) & 3U) {
	case 0U:
		return edges[(value >> 52) & 15U];
	case 1U:
		return value & 0xFFU;
	default:
		return next_random();
	}
}

static uint64_t mix(uint64_t hash, uint64_t value)
{
	hash = (hash ^ value) * 0x100000001B3U;
	return hash ^ (hash >> 29);
}

#ifdef DETAIL_CASE
static void put_state(const char *title, const uint64_t registers[REGISTERS], int uses_memory)
{
	int i;

	put_string(title);
	for (i = 0; i < REGISTERS; i++) {
		put_char(' ');
		put_hex(registers[i], 16);
	}
	if (uses_memory) {
		put_string(" memory");
		for (i = 0; i < MEMORY_WORDS; i++) {
			put_char(' ');
			put_hex(test_memory[i], 16);
		}
	}
	put_char('\n');
}
#endif

static uint64_t run_case(const struct test_case *test)
{
	uint64_t registers[REGISTERS];
	uint64_t hash = 0xCBF29CE484222325U;
	int vector;
	int i;

	for (vector = 0; vector < VECTORS; vector++) {
		for (i = 0; i < (REGISTERS - 1); i++) {
			registers[i] = next_input();
		}
		registers[REGISTERS - 1] = next_random() & 0xF0000000U;
		if (test->uses_memory) {
			for (i = 0; i < MEMORY_WORDS; i++) {
				test_memory[i] = next_random();
			}
		}
#ifdef DETAIL_CASE
		put_state("in ", registers, (int)test->uses_memory);
#endif
		run_stub(registers, test->stub);
#ifdef DETAIL_CASE
		put_state("out", registers, (int)test->uses_memory);
#endif
		for (i = 0; i < REGISTERS; i++) {
			hash = mix(hash, registers[i]);
		}
		if (test->uses_memory) {
			for (i = 0; i < MEMORY_WORDS; i++) {
				hash = mix(hash, test_memory[i]);
			}
		}
	}
	return hash;
}

int main(void)
{
	uint64_t i;
	uint32_t name = 0xFFFFFFFFU;

	for (i = 0U; i < test_case_count; i++) {
		const struct test_case *test = &test_cases[i];

#ifdef DETAIL_CASE
		if (i != DETAIL_CASE) {
			continue;
		}
#endif
		/* Every case has its own inputs, whatever ran before it. */
		random_state = 0x9E3779B97F4A7C15U * (i + 1U);
		if (test->name != name) {
			name = test->name;
			put_string(test_names[name]);
			put_char('\n');
		}
		put_decimal(i);
		put_char(' ');
		put_hex(*test->instruction, 8);
		put_char(' ');
		put_hex(run_case(test), 16);
		put_char('\n');
	}
	put_string("end\n");
	flush_output();
	return 0;
}
