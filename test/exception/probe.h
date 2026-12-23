/*
 * What the exception and the MMU test share: running a few instructions at a
 * level (probe.S) and printing how they end.
 *
 * A line is: what ran, at which level (t: with SP_EL0, h: with its own stack
 * pointer), and "completed" or the level and vector the exception went to
 * with ESR, ELR (from the start of the code), SPSR and FAR. The handler's DAIF
 * is shown when it does not mask everything.
 */
#ifndef PROBE_H
#define PROBE_H

#include <stdint.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define COMPLETED 0x7A7AU		/* the comment of the BRK behind the code */
#define INSN_BRK(imm) (0xD4200000U | ((imm) << 5))
#define INSN_NOP 0xD503201FU
#define NO_MEMORY 0x60000000UL		/* behind the RAM of both machines */

struct probe {
	uint64_t x[4];
	uint64_t spsr;
	uint64_t pc;
	uint64_t sp_el0;
	uint64_t sp_el1;
	uint64_t sp_el2;
	uint64_t taken_el;
	uint64_t vector;
	uint64_t esr;
	uint64_t elr;
	uint64_t taken_spsr;
	uint64_t far;
	uint64_t daif;		/* in the handler */
};

void run_probe(struct probe *p);

/* The code is in a page of its own, which a test may map for execution only and write elsewhere. */
static uint32_t code[1024] __attribute__((aligned(4096)));
static uint64_t code_write_offset;
static uint64_t stacks[3][32] __attribute__((aligned(256)));

#define READ(name) ({ uint64_t v_; __asm__ volatile("mrs %0, " #name : "=r"(v_)); v_; })
#define WRITE(name, value) __asm__ volatile("msr " #name ", %0\n\tisb" : : "r"((uint64_t)(value)))

/* The compiler calls these for structures. */
void *memcpy(void *to, const void *from, unsigned long size)
{
	unsigned long i;

	for (i = 0U; i < size; i += 8U) {	/* the structures here consist of 64-bit words */
		((volatile uint64_t *)to)[i / 8U] = ((const uint64_t *)from)[i / 8U];
	}
	return to;
}

void *memset(void *to, int value, unsigned long size)
{
	unsigned long i;

	for (i = 0U; i < size; i++) {
		((volatile uint8_t *)to)[i] = (uint8_t)value;
	}
	return to;
}

static void put_char(char c)
{
	*(volatile uint32_t *)0x09000000UL = (unsigned char)c;
}

static void put(const char *text)
{
	while (*text != '\0') {
		put_char(*text);
		text++;
	}
}

static void put_hex(uint64_t value, int digits)
{
	put_char(' ');
	while (digits > 0) {
		digits--;
		put_char("0123456789abcdef"[(value >> (4 * digits)) & 15U]);
	}
}

static void put_number(uint64_t value)
{
	if (value >= 10U) {
		put_number(value / 10U);
	}
	put_char((char)('0' + (value % 10U)));
}

/* PSTATE for a level: M, with all interrupts masked */
#define EL0T 0x3C0U
#define EL1T 0x3C4U
#define EL1H 0x3C5U
#define EL2T 0x3C8U
#define EL2H 0x3C9U
static const uint32_t levels[] = { EL0T, EL1T, EL1H, EL2T, EL2H };

static uint32_t el_of(uint64_t spsr)
{
	return (uint32_t)(spsr >> 2) & 3U;
}

static void sync_code(void)
{
	__asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" : : : "memory");
}

/* Runs the words at the level; the BRK behind them ends them. */
static struct probe run(const uint32_t *words, uint32_t count, uint64_t spsr, uint64_t x0, uint64_t x1)
{
	struct probe p = { .x = { x0, x1 }, .spsr = spsr, .pc = (uint64_t)code };
	uint32_t *writable = (uint32_t *)((uint64_t)code + code_write_offset);
	uint32_t i;

	for (i = 0U; i < count; i++) {
		writable[i] = words[i];
	}
	writable[count] = INSN_BRK(COMPLETED);
	sync_code();
	p.sp_el0 = (uint64_t)&stacks[0][16];
	p.sp_el1 = (uint64_t)&stacks[1][16];
	p.sp_el2 = (uint64_t)&stacks[2][16];
	run_probe(&p);
	return p;
}

static int completed(const struct probe *p)
{
	return (p->esr & 0xFC00FFFFU) == (0xF0000000U | COMPLETED);
}

static void put_level(uint64_t spsr)
{
	put(" EL");
	put_number(el_of(spsr));
	put_char(((spsr & 1U) != 0U) ? 'h' : 't');
}

static void put_exception(const struct probe *p)
{
	uint32_t ec = (uint32_t)(p->esr >> 26);

	put(" -> EL");
	put_number(p->taken_el);
	put_hex(p->vector, 3);
	put_hex(p->esr, 8);
	put_hex(p->elr - (uint64_t)code, 16);
	put_hex(p->taken_spsr, 8);
	if (((ec >= 0x20U) && (ec <= 0x25U))) {
		put(" FAR");
		put_hex(p->far, 16);
	}
}

static __attribute__((unused)) void report(const char *what, uint64_t spsr, const struct probe *p)
{
	put(what);
	put_level(spsr);
	if (completed(p)) {
		put(" completed");
		put_hex(p->taken_spsr, 8);
	}
	else {
		put_exception(p);
	}
	if (p->daif != 0x3C0U) {
		put(" DAIF");
		put_hex(p->daif, 3);
	}
	put_char('\n');
}

#endif
