/* Sorts numbers in its first run; in each of the others it does one forbidden thing. */
#include "user.h"

static uint32_t numbers[700];
static uint32_t initialized = 0x12345678U;
static uint32_t code_in_data[2] = { 0xD503201FU, 0xD65F03C0U };	/* nop; ret */

static uint64_t sort(void)
{
	uint64_t hash = 0xCBF29CE484222325U;
	uint32_t state = 1U;
	uint32_t i;
	uint32_t j;

	for (i = 0U; i < 700U; i++) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		numbers[i] = state;
	}
	for (i = 1U; i < 700U; i++) {
		uint32_t value = numbers[i];

		for (j = i; (j > 0U) && (numbers[j - 1U] > value); j--) {
			numbers[j] = numbers[j - 1U];
		}
		numbers[j] = value;
	}
	for (i = 0U; i < 700U; i++) {
		hash = mix(hash, numbers[i]);
	}
	return hash;
}

static float matrix[3][8][8];

/* Products of matrices in single precision, which the compiler does with vectors */
static uint64_t calculate(void)
{
	uint64_t hash = 0xCBF29CE484222325U;
	uint32_t i;
	uint32_t j;
	uint32_t k;

	for (i = 0U; i < 8U; i++) {
		for (j = 0U; j < 8U; j++) {
			matrix[0][i][j] = 1.0f / (float)(i + j + 1U);
			matrix[1][i][j] = (float)(int32_t)(i - j) * 0.7f;
			matrix[2][i][j] = 0.0f;
		}
	}
	for (i = 0U; i < 8U; i++) {
		for (k = 0U; k < 8U; k++) {
			for (j = 0U; j < 8U; j++) {
				matrix[2][i][j] += matrix[0][i][k] * matrix[1][k][j];
			}
		}
	}
	for (i = 0U; i < 8U; i++) {
		for (j = 0U; j < 8U; j++) {
			hash = mix(hash, ((union { float value; uint32_t bits; }){ matrix[2][i][j] }).bits);
		}
	}
	return hash;
}

static uint64_t __attribute__((noinline)) deeper(uint64_t n)
{
	volatile uint64_t local[8];

	local[n & 7U] = n;
	return deeper(n + 1U) + local[n & 7U];
}

static uint64_t load(uint64_t address)
{
	return *(volatile uint64_t *)address;
}

static uint64_t forbidden(uint64_t run)
{
	uint64_t value = 0U;

	switch (run) {
	case 1U:
		write_text("B: reads the kernel\n");
		return load(KERNEL_OFFSET + 0x40200000UL);
	case 2U:
		write_text("B: reads nothing\n");
		return load(0x40000UL);
	case 3U:
		write_text("B: reads a device\n");
		return load(0x09000000UL);
	case 4U:
		write_text("B: writes its code\n");
		*(volatile uint64_t *)USER_CODE = 0U;
		return 0U;
	case 5U:
		write_text("B: runs its data\n");
		((void (*)(void))(uint64_t)code_in_data)();
		return 0U;
	case 6U:
		write_text("B: uses all its stack\n");
		return deeper(0U);
	case 7U:
		write_text("B: reads a register of the kernel\n");
		__asm__ volatile("mrs %0, ttbr0_el1" : "=r"(value));
		return value;
	case 8U:
		write_text("B: masks the interrupts\n");
		__asm__ volatile("msr daifset, #2");
		return 0U;
	case 9U:
		write_text("B: jumps to an odd address\n");
		((void (*)(void))(USER_CODE + 2UL))();
		return 0U;
	default:
		write_result("B: write from the kernel ", call(SYS_WRITE, KERNEL_OFFSET + 0x40200000UL, 8U));
		write_result("B: write over the end ", call(SYS_WRITE, USER_STACK + PAGE - 4UL, 8U));
		write_result("B: an unknown call ", call(99U, 0U, 0U));
		return 0xBU;
	}
}

uint64_t main(uint64_t run, uint64_t v31)
{
	uint64_t errors;

	if ((initialized != 0x12345678U) || (page[7] != 0U)) {
		write_text("B: memory of an earlier run\n");
	}
	if (v31 != 0U) {
		write_text("B: a register of an earlier run\n");
	}
	initialized = 0U;
	page[7] = 1U;
	if (run == 0U) {
		write_result("B: sorted ", sort());
		write_result("B: matrix ", calculate());
		errors = check_until(1200U, 0x2222222222222222U);
		write_result("B: mixed up ", errors);
		return 0U;
	}
	call(SYS_SLEEP, 3U, 0U);
	return forbidden(run);
}
