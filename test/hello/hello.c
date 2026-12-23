/*
 * The first program: prints on the UART of QEMU's `virt` machine, which is
 * also the target's console. The numbers use division, 64-bit arithmetic,
 * loads and stores, and calls.
 */
#define UART_DR (*(volatile unsigned int *)0x09000000UL)

static void put_string(const char *text)
{
	while (*text != '\0') {
		UART_DR = (unsigned char)*text;
		text++;
	}
}

static void put_decimal(unsigned long value)
{
	if (value >= 10UL) {
		put_decimal(value / 10UL);
	}
	UART_DR = (unsigned int)('0' + (value % 10UL));
}

static unsigned long fibonacci(unsigned int n)
{
	return (n < 2U) ? n : (fibonacci(n - 1U) + fibonacci(n - 2U));
}

int main(void)
{
	put_string("Hello from AArch64 on Athrill\n");
	put_string("fibonacci(20) = ");
	put_decimal(fibonacci(20U));
	put_string("\n2^63 / 7 = ");
	put_decimal((1UL << 63) / 7UL);
	put_string("\nend\n");
	return 0;
}
