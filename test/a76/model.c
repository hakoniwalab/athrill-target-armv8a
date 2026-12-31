/* DDI 0487, Compare and Swap, Atomic Memory Operations and LDAPR.
 * Work on the bytes of the access, including each half of a pair. */
#include "model.h"
#include "a76_words.h"
#include <string.h>

uint32_t case_word(uint32_t index)
{
	return words[index];
}

static uint64_t random_value(uint64_t *seed)
{
	*seed ^= *seed << 13U;
	*seed ^= *seed >> 7U;
	*seed ^= *seed << 17U;
	return *seed;
}

static uint64_t read_reg(const State *state, uint32_t reg)
{
	return (reg == 31U) ? 0U : state->x[reg];
}

static void write_reg(State *state, uint32_t reg, uint64_t value)
{
	if (reg != 31U) {
		state->x[reg] = value;
	}
}

static uint64_t load(const uint8_t *data, uint32_t bytes)
{
	uint64_t value = 0U;
	uint32_t i;

	for (i = 0U; i < bytes; i++) {
		value |= (uint64_t)data[i] << (8U * i);
	}
	return value;
}

static void store(uint8_t *data, uint32_t bytes, uint64_t value)
{
	uint32_t i;

	for (i = 0U; i < bytes; i++) {
		data[i] = (uint8_t)(value >> (8U * i));
	}
}

void case_input(State *state, uint32_t index, uint64_t address)
{
	static const uint64_t edges[] = {
		0U, 1U, UINT64_MAX, 0x80U, 0x8000U, 0x80000000U, 0x8000000000000000ULL,
	};
	uint64_t seed = 0x123456789ABCDEF0ULL + index;
	uint32_t word = case_word(index);
	uint32_t s = (word >> 16U) & 31U;
	uint32_t n = (word >> 5U) & 31U;
	uint32_t bytes = 1U << (word >> 30U);
	uint32_t count = 1U;
	uint32_t i;
	uint8_t *data = state->data + DATA_OFFSET;

	memset(state, 0, sizeof(*state));
	for (i = 0U; i < 31U; i++) {
		uint64_t value = random_value(&seed);

		state->x[i] = (value & 1U) ? value : edges[(value >> 1U) % 7U];
	}
	state->nzcv = (random_value(&seed) & 15U) << 28U;
	state->sp = address;
	write_reg(state, n, address);
	for (i = 0U; i < sizeof(state->data); i++) {
		state->data[i] = (uint8_t)random_value(&seed);
	}
	if ((word & 0x3F000000U) == 0x08000000U) {
		if ((word & 0x00800000U) == 0U) {
			bytes *= 4U;
			count = 2U;
		}
		for (i = 0U; i < count; i++) {
			store(data + i * bytes, bytes, read_reg(state, s + i));
		}
		/* Miss in either half, with all the other bytes equal. */
		if ((index % 200U == 1U) || (index % 200U >= 11U && (index & 1U))) {
			data[random_value(&seed) % (bytes * count)] ^= 1U;
		}
	}
	else if (index % 200U < 7U) {
		store(data, bytes, edges[index % 200U]);
	}
}

static int signed_less(uint64_t a, uint64_t b, uint32_t bytes)
{
	uint64_t sign = 1ULL << (8U * bytes - 1U);

	if ((a & sign) != (b & sign)) {
		return (a & sign) != 0U;
	}
	return a < b;
}

static uint64_t update(uint32_t op, uint32_t bytes, uint64_t value, uint64_t source)
{
	switch (op) {
	case 0U:
		return value + source;
	case 1U:
		return value & ~source;
	case 2U:
		return value ^ source;
	case 3U:
		return value | source;
	case 4U:
		return signed_less(value, source, bytes) ? source : value;
	case 5U:
		return signed_less(value, source, bytes) ? value : source;
	case 6U:
		return value < source ? source : value;
	case 7U:
		return value < source ? value : source;
	default:
		return source;
	}
}

static void compare_swap(State *state, uint32_t s, uint32_t t, uint32_t bytes, uint32_t count)
{
	uint8_t *data = state->data + DATA_OFFSET;
	uint64_t mask = UINT64_MAX >> (64U - bytes * 8U);
	uint64_t old[2];
	int equal = 1;
	uint32_t i;

	for (i = 0U; i < count; i++) {
		old[i] = load(data + i * bytes, bytes);
		if (old[i] != (read_reg(state, s + i) & mask)) {
			equal = 0;
		}
	}
	for (i = 0U; i < count; i++) {
		if (equal) {
			store(data + i * bytes, bytes, read_reg(state, t + i));
		}
		write_reg(state, s + i, old[i]);
	}
}

void model(State *state, uint32_t word)
{
	uint32_t s = (word >> 16U) & 31U;
	uint32_t t = word & 31U;
	uint32_t bytes = 1U << (word >> 30U);
	uint8_t *data = state->data + DATA_OFFSET;
	uint64_t old = load(data, bytes);
	uint64_t source = read_reg(state, s) & (UINT64_MAX >> (64U - bytes * 8U));

	if ((word & 0x3F000000U) == 0x08000000U) {
		if ((word & 0x00800000U) == 0U) {
			compare_swap(state, s, t, bytes * 4U, 2U);
		}
		else {
			compare_swap(state, s, t, bytes, 1U);
		}
		return;
	}
	if ((word & 0x3FFFFC00U) != 0x38BFC000U) {
		store(data, bytes, update((word >> 12U) & 15U, bytes, old, source));
	}
	write_reg(state, t, old);
}
