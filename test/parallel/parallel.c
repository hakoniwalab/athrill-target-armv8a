/*
 * Four cores add to the same numbers at the same time, with load- and
 * store-exclusives of every size: no addition may get lost. Only the
 * exclusives matter here, not the order in which other stores are seen.
 */
#include <stdint.h>

#define CORES 4U
#define UART_DR (*(volatile uint32_t *)0x09000000UL)
#define ROUNDS 20000U

typedef struct {
	uint64_t low;
	uint64_t high;
} __attribute__((aligned(16))) PairType;

static uint8_t sum8;
static uint16_t sum16;
static uint32_t sum32;
static uint64_t sum64;
static uint32_t pair32[2] __attribute__((aligned(8)));
static PairType pair64;
static PairType halves;		/* some cores add to the low half, some to the high one */
static uint64_t mixed __attribute__((aligned(8)));	/* cores add to all of it, or to its low half */
static uint64_t shared __attribute__((aligned(8)));	/* one core stores to a byte the others do not add to */
static uint32_t torn[CORES];				/* pairs whose halves did not belong together */
static uint32_t arrived;

/* ------------------------------------------------------------------ */
/* Output, from core 0 */

static void print(const char *text)
{
	while (*text != '\0') {
		UART_DR = (uint8_t)*text;
		text++;
	}
}

static void print_value(const char *name, uint64_t value)
{
	char digits[21];
	uint32_t i = 20U;

	digits[20] = '\0';
	do {
		i--;
		digits[i] = (char)('0' + (value % 10U));
		value /= 10U;
	} while (value != 0U);
	print(name);
	print(" ");
	print(&digits[i]);
	print("\n");
}

/* ------------------------------------------------------------------ */
/* An addition for each size; the plain and the ordered instructions take turns */

#define ADD(address, value, load, store, registers) do { \
	uint64_t old; \
	uint32_t failed; \
	do { \
		__asm__ volatile(load " %" registers "0, [%2]\n\tadd %0, %0, %3\n\t" store " %w1, %" registers "0, [%2]" \
			: "=&r"(old), "=&r"(failed) : "r"(address), "r"((uint64_t)(value)) : "memory"); \
	} while (failed != 0U); \
} while (0)

static void add_pair32(uint32_t low, uint32_t high)
{
	uint32_t a;
	uint32_t b;
	uint32_t failed;

	do {
		__asm__ volatile("ldxp %w0, %w1, [%3]\n\tadd %w0, %w0, %w4\n\tadd %w1, %w1, %w5\n\tstxp %w2, %w0, %w1, [%3]"
			: "=&r"(a), "=&r"(b), "=&r"(failed) : "r"(pair32), "r"(low), "r"(high) : "memory");
	} while (failed != 0U);
}

/* The high half is always three times the low one: a store that passes had both of one time. */
static void add_pair64(uint32_t core, uint64_t value)
{
	uint64_t a;
	uint64_t b;
	uint32_t failed;

	do {
		__asm__ volatile("ldxp %0, %1, [%2]" : "=&r"(a), "=&r"(b) : "r"(&pair64) : "memory");
		__asm__ volatile("stxp %w0, %1, %2, [%3]"
			: "=&r"(failed) : "r"(a + value), "r"(b + (3U * value)), "r"(&pair64) : "memory");
	} while (failed != 0U);
	torn[core] += (b != (3U * a)) ? 1U : 0U;
}

static void add_half(uint32_t core, uint64_t value)
{
	uint64_t a;
	uint64_t b;
	uint32_t failed;

	do {
		__asm__ volatile("ldaxp %0, %1, [%2]" : "=&r"(a), "=&r"(b) : "r"(&halves) : "memory");
		if (core < 2U) {
			a += value;
		}
		else {
			b += value;
		}
		__asm__ volatile("stlxp %w0, %1, %2, [%3]" : "=&r"(failed) : "r"(a), "r"(b), "r"(&halves) : "memory");
	} while (failed != 0U);
}

static void add_together(uint32_t core)
{
	uint64_t value = core + 1U;
	uint32_t i;

	for (i = 0U; i < ROUNDS; i++) {
		if ((i & 1U) == 0U) {
			ADD(&sum8, value, "ldxrb", "stxrb", "w");
			ADD(&sum16, value, "ldxrh", "stxrh", "w");
			ADD(&sum32, value, "ldxr", "stxr", "w");
			ADD(&sum64, value << 30U, "ldxr", "stxr", "");
		}
		else {
			ADD(&sum8, value, "ldaxrb", "stlxrb", "w");
			ADD(&sum16, value, "ldaxrh", "stlxrh", "w");
			ADD(&sum32, value, "ldaxr", "stlxr", "w");
			ADD(&sum64, value << 30U, "ldaxr", "stlxr", "");
		}
		add_pair32((uint32_t)value, (uint32_t)value * 5U);
		add_pair64(core, value);
		add_half(core, value);
		if ((core & 1U) == 0U) {
			ADD(&mixed, value << 32U, "ldxr", "stxr", "");
		}
		else {
			ADD((uint32_t *)&mixed, value, "ldxr", "stxr", "w");
		}
		if (core == 3U) {
			((volatile uint8_t *)&shared)[7] = (uint8_t)i;
		}
		else {
			ADD(&shared, value, "ldxr", "stxr", "");
		}
	}
}

static void wait_for_all(uint32_t number)
{
	uint32_t found;

	ADD(&arrived, 1U, "ldaxr", "stlxr", "w");
	do {
		__asm__ volatile("ldaxr %w0, [%1]\n\tclrex" : "=&r"(found) : "r"(&arrived) : "memory");
	} while (found < number);
}

void smp_main(uint32_t core)
{
	wait_for_all(CORES);
	add_together(core);
	wait_for_all(2U * CORES);
	if (core == 0U) {
		print_value("8 bits", sum8);
		print_value("16 bits", sum16);
		print_value("32 bits", sum32);
		print_value("64 bits", sum64);
		print_value("pair of 32 bits, low", pair32[0]);
		print_value("pair of 32 bits, high", pair32[1]);
		print_value("pair of 64 bits, low", pair64.low);
		print_value("pair of 64 bits, high", pair64.high);
		print_value("halves of two times", torn[0] + torn[1] + torn[2] + torn[3]);
		print_value("low half alone", halves.low);
		print_value("high half alone", halves.high);
		print_value("two sizes", mixed);
		print_value("beside a stored byte", shared & 0xFFFFFFFFFFFFFFUL);
		print_value("the stored byte", shared >> 56U);
		print("end\n");
	}
	for (;;) {
		__asm__ volatile("wfi");
	}
}
