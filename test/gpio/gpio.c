/*
 * The Raspberry Pi's GPIO, at the addresses of a Raspberry Pi 3: functions and
 * outputs, used as the Raspberry Pi Mouse's driver uses them. The levels of
 * inputs are not shown: on QEMU they are what was last set, here what is on
 * the line (athrill-device's tests/test_bcm2835_gpio.c has them).
 */
#include <stdint.h>

#define UART(offset) (*(volatile uint32_t *)(0x3F201000UL + (offset)))
#define GPIO(offset) (*(volatile uint32_t *)(0x3F200000UL + (offset)))
#define GPFSEL(n) GPIO(4U * (n))
#define GPSET(n) GPIO(0x1CU + (4U * (n)))
#define GPCLR(n) GPIO(0x28U + (4U * (n)))
#define GPLEV(n) GPIO(0x34U + (4U * (n)))

#define OUTPUT 1U
#define ALT0 4U
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* The outputs of the Raspberry Pi Mouse: LEDs, sensor LEDs, buzzer, the motors' direction and power, and the green LED */
static const uint8_t outputs[] = { 25, 24, 23, 18, 22, 4, 27, 17, 19, 16, 6, 5, 42 };

static void put_char(char c)
{
	while ((UART(0x18U) & 0x20U) != 0U) {
	}
	UART(0U) = (uint32_t)c;
}

static void put(const char *text)
{
	while (*text != '\0') {
		put_char(*text);
		text++;
	}
}

static void put_hex(uint32_t value)
{
	int shift;

	for (shift = 28; shift >= 0; shift -= 4) {
		put_char("0123456789abcdef"[(value >> shift) & 0xFU]);
	}
}

static void set_function(uint32_t pin, uint32_t function)
{
	uint32_t shift = (pin % 10U) * 3U;

	GPFSEL(pin / 10U) = (GPFSEL(pin / 10U) & ~(7U << shift)) | (function << shift);
}

/* The pins that are outputs now, by their functions */
static uint32_t output_mask(uint32_t bank)
{
	uint32_t mask = 0U;
	uint32_t pin;

	for (pin = bank * 32U; (pin < 54U) && (pin < ((bank + 1U) * 32U)); pin++) {
		if (((GPFSEL(pin / 10U) >> ((pin % 10U) * 3U)) & 7U) == OUTPUT) {
			mask |= 1U << (pin % 32U);
		}
	}
	return mask;
}

static void show_levels(const char *what)
{
	put(what);
	put(" ");
	put_hex(GPLEV(0U) & output_mask(0U));
	put(" ");
	put_hex(GPLEV(1U) & output_mask(1U));
	put("\n");
}

static void show_functions(const char *what)
{
	uint32_t i;

	put(what);
	for (i = 0U; i < 6U; i++) {
		put(" ");
		put_hex(GPFSEL(i));
	}
	put("\n");
}

int main(void)
{
	uint32_t i;

	UART(0x2CU) = 0x70U;
	UART(0x30U) = 0x301U;
	show_functions("reset");
	for (i = 0U; i < ARRAY_SIZE(outputs); i++) {
		set_function(outputs[i], OUTPUT);
	}
	set_function(12U, ALT0);		/* the motors' steps come from the PWM */
	set_function(13U, ALT0);
	show_functions("functions");
	show_levels("start");
	for (i = 0U; i < ARRAY_SIZE(outputs); i++) {
		GPSET(outputs[i] / 32U) = 1U << (outputs[i] % 32U);
		show_levels("set");
	}
	GPSET(0U) = 0U;
	GPCLR(0U) = 0U;
	show_levels("zeros");
	for (i = 0U; i < ARRAY_SIZE(outputs); i += 2U) {
		GPCLR(outputs[i] / 32U) = 1U << (outputs[i] % 32U);
		show_levels("clear");
	}
	set_function(25U, 0U);
	GPSET(0U) = 1U << 25U;			/* kept until the pin is an output again */
	show_levels("not an output");
	set_function(25U, OUTPUT);
	show_levels("an output again");
	for (i = 30U; i < 40U; i++) {		/* a function register of both banks */
		set_function(i, OUTPUT);
	}
	GPSET(0U) = 0xC0000000U;
	GPSET(1U) = 0xAAU;
	show_functions("30 to 39");
	show_levels("30 to 39");
	put("end\n");
	return 0;
}
