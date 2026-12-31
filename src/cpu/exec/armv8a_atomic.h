#ifndef ATHRILL_ARMV8A_ATOMIC_H
#define ATHRILL_ARMV8A_ATOMIC_H

#include "target_cpu.h"

static inline uint64 armv8a_atomic_load(const uint8 *host, uint32 size)
{
	switch (size) {
	case 1U:
		return __atomic_load_n(host, __ATOMIC_SEQ_CST);
	case 2U:
		return __atomic_load_n((const uint16 *)(const void *)host, __ATOMIC_SEQ_CST);
	case 4U:
		return __atomic_load_n((const uint32 *)(const void *)host, __ATOMIC_SEQ_CST);
	default:
		return __atomic_load_n((const uint64 *)(const void *)host, __ATOMIC_SEQ_CST);
	}
}

/* Writes when the memory has what is expected; FALSE: it does not. */
static inline std_bool armv8a_compare_and_swap(uint8 *host, uint32 size, uint64 expected, uint64 value)
{
	uint8 expected8 = (uint8)expected;
	uint16 expected16 = (uint16)expected;
	uint32 expected32 = (uint32)expected;

	switch (size) {
	case 1U:
		return __atomic_compare_exchange_n(host, &expected8, (uint8)value, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	case 2U:
		return __atomic_compare_exchange_n((uint16 *)(void *)host, &expected16, (uint16)value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	case 4U:
		return __atomic_compare_exchange_n((uint32 *)(void *)host, &expected32, (uint32)value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	default:
		return __atomic_compare_exchange_n((uint64 *)(void *)host, &expected, value, 0,
			__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	}
}

/*
 * Compare and swap 16 bytes, with the host's own instructions: compilers call a
 * library for them, and it may use a lock that other accesses do not know.
 */
#if defined(__aarch64__)
#define HAS_SWAP_16 1

static inline std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	uint64 low;
	uint64 high;
	uint32 failed;

	do {
		__asm__ volatile("ldaxp %0, %1, [%2]" : "=&r"(low), "=&r"(high) : "r"(host) : "memory");
		if ((low != expected[0]) || (high != expected[1])) {
			__asm__ volatile("clrex");
			return FALSE;
		}
		__asm__ volatile("stlxp %w0, %1, %2, [%3]" : "=&r"(failed) : "r"(value[0]), "r"(value[1]), "r"(host) : "memory");
	} while (failed != 0U);
	return TRUE;
}
#elif defined(__x86_64__)
#define HAS_SWAP_16 1

static inline std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	uint64 low = expected[0];
	uint64 high = expected[1];
	uint8 swapped;

	__asm__ volatile("lock cmpxchg16b %1\n\tsete %0"
		: "=q"(swapped), "+m"(*(uint8 (*)[16])host), "+a"(low), "+d"(high)
		: "b"(value[0]), "c"(value[1]) : "cc", "memory");
	return swapped != 0U;
}
#else
#define HAS_SWAP_16 0

static inline std_bool compare_and_swap_16(uint8 *host, const uint64 expected[2], const uint64 value[2])
{
	(void)host;
	(void)expected;
	(void)value;
	return FALSE;
}
#endif

#endif
