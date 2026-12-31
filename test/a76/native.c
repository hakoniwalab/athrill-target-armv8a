#include "model.h"
#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <sys/sysctl.h>

static int feature(const char *name)
{
	int value;
	size_t size = sizeof(value);

	return sysctlbyname(name, &value, &size, NULL, 0U) == 0 && value != 0;
}

static int supported(void)
{
	return (feature("hw.optional.arm.FEAT_LSE") || feature("hw.optional.armv8_1_atomics"))
		&& feature("hw.optional.arm.FEAT_LRCPC");
}
#elif defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>

static int supported(void)
{
	unsigned long caps = getauxval(AT_HWCAP);

	return (caps & HWCAP_ATOMICS) && (caps & HWCAP_LRCPC);
}
#else
static int supported(void)
{
	return 0;
}
#endif

extern void run_native(State *state, uint32_t index);

int main(void)
{
	_Alignas(16) State actual;
	State expected;
	uint32_t i;

	if (!supported()) {
		puts("FEAT_LSE and FEAT_LRCPC are needed");
		return 77;
	}
	for (i = 0U; i < ALL_CASES; i++) {
		case_input(&actual, i, (uintptr_t)(actual.data + DATA_OFFSET));
		expected = actual;
		model(&expected, case_word(i));
		run_native(&actual, i);
		actual.saved_sp = 0U;
		if (memcmp(&actual, &expected, sizeof(actual)) != 0) {
			fprintf(stderr, "native case %u, word %08x\n", i, case_word(i));
			return 1;
		}
	}
	printf("%u native cases passed\n", i);
	return 0;
}
