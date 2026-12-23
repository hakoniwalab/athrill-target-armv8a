/*
 * The PL011: its registers, its interrupts at the GIC, and characters that
 * are typed into it. Runs at EL2 with the interrupts masked: a pending one
 * ends WFI, and the program takes it from the GIC itself.
 */
#include <stdint.h>

#define UART(offset) (*(volatile uint32_t *)(0x09000000UL + (offset)))
#define GICD(offset) (*(volatile uint32_t *)(0x08000000UL + (offset)))
#define GICC(offset) (*(volatile uint32_t *)(0x08010000UL + (offset)))

#define DR 0x000U
#define FR 0x018U
#define LCR_H 0x02CU
#define CR 0x030U
#define IFLS 0x034U
#define IMSC 0x038U
#define RIS 0x03CU
#define MIS 0x040U
#define ICR 0x044U

#define FR_RXFE 0x10U
#define FEN_8BITS 0x70U
#define RX_AND_TIMEOUT 0x50U
#define TX 0x20U
#define UART_INTERRUPT 33U

static void put_char(char c)
{
	while ((UART(FR) & 0x20U) != 0U) {
	}
	UART(DR) = (uint32_t)c;
}

static void put(const char *text)
{
	while (*text != '\0') {
		put_char(*text);
		text++;
	}
}

static void show(const char *what, uint32_t value)
{
	int shift;

	put(what);
	for (shift = 12; shift >= 0; shift -= 4) {
		put_char("0123456789abcdef"[(value >> shift) & 0xFU]);
	}
	put_char('\n');
}

static uint32_t is_pending(void)
{
	__asm__ volatile("dsb sy");
	return (GICD(0x204U) >> (UART_INTERRUPT - 32U)) & 1U;
}

static void enable_gic(void)
{
	GICD(0x000U) = 1U;
	GICD(0x420U) = 0U;		/* its priority */
	GICD(0x820U) = 0x01010101U;	/* to core 0 */
	GICD(0x104U) = 1U << (UART_INTERRUPT - 32U);
	GICC(0x004U) = 0xF0U;
	GICC(0x000U) = 1U;
}

/* Written values are the ones the registers can hold. */
static void test_registers(void)
{
	static const uint16_t registers[][3] = {
		{ 0x020U, 0x00FFU, 0x0000U }, { 0x024U, 0xFFFFU, 0x000DU }, { 0x028U, 0x003FU, 0x0001U },
		{ LCR_H, 0x00FEU, 0x0060U }, { IFLS, 0x003FU, 0x0012U }, { IMSC, 0x07FFU, 0x0000U },
	};
	uint32_t reset[9];
	uint32_t written[2];
	uint32_t i;

	/* before the first character is sent */
	reset[0] = UART(DR);
	reset[1] = UART(FR);
	reset[2] = UART(LCR_H);
	reset[3] = UART(CR);
	reset[4] = UART(IFLS);
	reset[5] = UART(IMSC);
	reset[6] = UART(RIS);
	reset[7] = UART(MIS);
	reset[8] = UART(0x048U);
	UART(CR) = 0x301U;
	for (i = 0U; i < 9U; i++) {
		show("reset ", reset[i]);
	}
	for (i = 0xFE0U; i < 0x1000U; i += 4U) {
		show("id ", UART(i));
	}
	for (i = 0U; i < 6U; i++) {
		UART(registers[i][0]) = registers[i][1];
		written[0] = UART(registers[i][0]);
		UART(registers[i][0]) = registers[i][2];
		written[1] = UART(registers[i][0]);
		show("register ", registers[i][0]);
		show("  ", written[0]);
		show("  ", written[1]);
	}
}

static void test_transmit_interrupt(void)
{
	uint32_t seen[7];
	uint32_t i;

	UART(ICR) = 0x7FFU;
	UART(IMSC) = TX;
	seen[0] = (UART(RIS) << 8U) | is_pending();	/* nothing was sent since */
	UART(DR) = '.';
	while ((UART(FR) & 0x88U) != 0x80U) {
	}
	seen[1] = (UART(RIS) << 8U) | is_pending();
	seen[2] = UART(MIS);
	UART(IMSC) = 0U;
	seen[3] = (UART(MIS) << 8U) | is_pending();
	UART(IMSC) = TX;
	seen[4] = (UART(MIS) << 8U) | is_pending();
	UART(ICR) = TX;
	seen[5] = (UART(RIS) << 8U) | is_pending();
	UART(IMSC) = 0U;
	seen[6] = UART(MIS);
	put_char('\n');
	for (i = 0U; i < 7U; i++) {
		show("transmit ", seen[i]);
	}
}

/* A line, a character at a time from the holding register */
static void echo_by_polling(void)
{
	uint32_t c = 0U;
	uint32_t pending = 0U;

	UART(LCR_H) = 0x60U;
	UART(ICR) = 0x7FFU;
	put("> ");
	while (c != '\n') {
		while ((UART(FR) & FR_RXFE) != 0U) {
		}
		pending |= UART(RIS) & 0x10U;
		c = UART(DR);
		put_char((char)c);
	}
	show("receive interrupt ", pending);
	show("  after the last ", UART(RIS) & RX_AND_TIMEOUT);
}

/* A line, with the FIFO: each interrupt takes what is there. */
static void echo_by_interrupt(void)
{
	uint32_t c = 0U;
	uint32_t interrupts = 0U;
	uint32_t spurious = 0U;
	uint32_t id;

	UART(LCR_H) = FEN_8BITS;
	UART(ICR) = 0x7FFU;
	UART(IMSC) = RX_AND_TIMEOUT;
	put("> ");
	while (c != '\n') {
		__asm__ volatile("dsb sy\n\twfi");
		id = GICC(0x00CU);
		if (id != UART_INTERRUPT) {
			spurious++;
			continue;
		}
		interrupts++;
		while ((UART(FR) & FR_RXFE) == 0U) {
			c = UART(DR);
			put_char((char)c);
		}
		GICC(0x010U) = id;
	}
	UART(IMSC) = 0U;
	put((interrupts != 0U) ? "came by interrupts\n" : "no interrupt\n");
	show("  others ", spurious);
	show("  pending ", is_pending());
}

int main(void)
{
	test_registers();
	enable_gic();
	test_transmit_interrupt();
	echo_by_polling();
	echo_by_interrupt();
	echo_by_interrupt();
	echo_by_polling();
	put("end\n");
	return 0;
}
