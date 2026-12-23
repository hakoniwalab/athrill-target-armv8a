/*
 * A small operating system with two tasks: a timer interrupt changes the
 * task, each has its own memory at the same addresses, and a task that does
 * something forbidden is stopped alone.
 *
 * What a task writes is kept and printed at the end, task by task, because
 * QEMU's timer runs in real time. A line that starts with "# " depends on the
 * time and is not compared.
 */
#include <stdint.h>
#include "kernel.h"

#define DEVICE(address) (*(volatile uint32_t *)(KERNEL_OFFSET + (address)))
#define GICD(offset) DEVICE(0x08000000UL + (offset))
#define GICC(offset) DEVICE(0x08010000UL + (offset))
#define CONSOLE DEVICE(0x09000000UL)

#define TIMER_INTERRUPT 27U	/* the virtual timer */
#define TICK 10000U		/* counts: some 0.2 ms */

#define READ(name) ({ uint64_t v_; __asm__ volatile("mrs %0, " #name : "=r"(v_)); v_; })
#define WRITE(name, value) __asm__ volatile("msr " #name ", %0\n\tisb" : : "r"((uint64_t)(value)))

enum state { READY, SLEEPING, DONE };

struct task {
	uint64_t x[31];
	uint64_t sp;
	uint64_t pc;
	uint64_t pstate;
	uint64_t tpidr;
	uint64_t fpcr;
	uint64_t fpsr;
	uint64_t v[64] __attribute__((aligned(16)));
	uint64_t space;			/* TTBR0_EL1: the tables and the ASID */
	enum state state;
	uint64_t wake;			/* SLEEPING: the tick */
	uint32_t number;
	uint32_t run;			/* how often it has started */
	uint32_t runs;			/* how often it shall */
	uint32_t length;
	char output[4096];
} __attribute__((aligned(16)));			/* SP_EL1 points to it */

_Static_assert(__builtin_offsetof(struct task, sp) == TASK_SP, "entry.S");
_Static_assert(__builtin_offsetof(struct task, pc) == TASK_PC, "entry.S");
_Static_assert(__builtin_offsetof(struct task, pstate) == TASK_PSTATE, "entry.S");
_Static_assert(__builtin_offsetof(struct task, tpidr) == TASK_TPIDR, "entry.S");
_Static_assert(__builtin_offsetof(struct task, fpcr) == TASK_FPCR, "entry.S");
_Static_assert(__builtin_offsetof(struct task, fpsr) == TASK_FPSR, "entry.S");
_Static_assert(__builtin_offsetof(struct task, v) == TASK_V, "entry.S");

/* The first two GiB: devices, memory. Not for EL0; the memory's code is for EL1. */
uint64_t kernel_table[512] __attribute__((aligned(PAGE))) = {
	0x0060000000000405UL,		/* a block, access flag, Device, never executable */
	0x0040000040000701UL,		/* a block, access flag, inner shareable, not executable at EL0 */
};

static struct task tasks[2];
static uint64_t tables[2][3][512] __attribute__((aligned(PAGE)));
static uint8_t code_pages[2][CODE_PAGES * PAGE] __attribute__((aligned(PAGE)));
static uint8_t data_pages[2][DATA_PAGES * PAGE] __attribute__((aligned(PAGE)));
static uint8_t stack_pages[2][PAGE] __attribute__((aligned(PAGE)));

/* The programs (programs.S) */
extern const uint8_t program_a_code[], program_a_code_end[], program_a_data[], program_a_data_end[];
extern const uint8_t program_b_code[], program_b_code_end[], program_b_data[], program_b_data_end[];
static const uint8_t *const programs[2][4] = {
	{ program_a_code, program_a_code_end, program_a_data, program_a_data_end },
	{ program_b_code, program_b_code_end, program_b_data, program_b_data_end },
};

static uint64_t ticks;
static uint64_t switches;
static uint64_t idle_ticks;
static uint64_t history = 0xCBF29CE484222325U;	/* a hash of every change of the task */

/* ------------------------------------------------------------------ */
/* Output */

static void put_char(char c)
{
	CONSOLE = (unsigned char)c;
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
	while (digits > 0) {
		digits--;
		put_char("0123456789abcdef"[(value >> (4 * digits)) & 15U]);
	}
}

static void __attribute__((noreturn)) stop(void)
{
	WRITE(cntv_ctl_el0, 0U);
	put("end\n");
	for (;;) {
	}
}

/* An exception in the kernel itself */
void __attribute__((noreturn)) kernel_fault(uint64_t vector)
{
	put("KERNEL FAULT ");
	put_hex(vector, 3);
	put(" ESR ");
	put_hex(READ(esr_el1), 8);
	put(" ELR ");
	put_hex(READ(elr_el1), 16);
	put(" FAR ");
	put_hex(READ(far_el1), 16);
	put("\n");
	stop();
}

static void keep(struct task *task, const char *text, uint64_t length)
{
	uint64_t i;

	for (i = 0U; (i < length) && (task->length < sizeof(task->output)); i++) {
		task->output[task->length] = text[i];
		task->length++;
	}
}

static void keep_text(struct task *task, const char *text)
{
	uint64_t length = 0U;

	while (text[length] != '\0') {
		length++;
	}
	keep(task, text, length);
}

static void keep_hex(struct task *task, uint64_t value, int digits)
{
	while (digits > 0) {
		digits--;
		keep(task, &"0123456789abcdef"[(value >> (4 * digits)) & 15U], 1U);
	}
}

/* ------------------------------------------------------------------ */
/* Memory */

static uint64_t physical(const void *address)
{
	return (uint64_t)address - KERNEL_OFFSET;
}

/* A page for EL0, of this task only (nG) */
#define USER_PAGE 0x0020000000000F43UL		/* never executable at EL1, access flag, inner shareable, EL0 */
#define READ_ONLY 0x80UL
#define NOT_EXECUTABLE 0x0040000000000000UL

static void map(uint64_t *level3, uint64_t address, const uint8_t *memory, uint32_t pages, uint64_t attributes)
{
	uint32_t i;

	for (i = 0U; i < pages; i++) {
		level3[(address / PAGE) + i] = (physical(memory) + ((uint64_t)i * PAGE)) | USER_PAGE | attributes;
	}
}

static void copy(uint8_t *to, uint32_t size, const uint8_t *from, const uint8_t *end)
{
	uint32_t i;

	for (i = 0U; i < size; i++) {
		to[i] = (&from[i] < end) ? from[i] : 0U;
	}
}

static void make_space(uint32_t n)
{
	tables[n][0][0] = physical(tables[n][1]) | 3U;
	tables[n][1][0] = physical(tables[n][2]) | 3U;
	map(tables[n][2], USER_CODE, code_pages[n], CODE_PAGES, READ_ONLY);
	map(tables[n][2], USER_DATA, data_pages[n], DATA_PAGES, NOT_EXECUTABLE);
	map(tables[n][2], USER_STACK, stack_pages[n], 1U, NOT_EXECUTABLE);
	tasks[n].space = physical(tables[n][0]) | ((uint64_t)(n + 1U) << 48);
	__asm__ volatile("dsb ishst" : : : "memory");
}

/* The program from its start, with fresh memory */
static void start(struct task *task)
{
	uint32_t n = task->number;
	uint32_t i;

	copy(code_pages[n], sizeof(code_pages[n]), programs[n][0], programs[n][1]);
	copy(data_pages[n], sizeof(data_pages[n]), programs[n][2], programs[n][3]);
	copy(stack_pages[n], sizeof(stack_pages[n]), 0, 0);
	__asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" : : : "memory");
	for (i = 0U; i < 31U; i++) {
		task->x[i] = 0U;
	}
	task->x[0] = task->run;
	task->sp = USER_STACK + PAGE;
	task->pc = USER_CODE;
	task->pstate = 0U;		/* EL0, interrupts on */
	task->tpidr = 0U;
	task->fpcr = 0U;
	task->fpsr = 0U;
	for (i = 0U; i < 64U; i++) {
		task->v[i] = 0U;
	}
	task->state = READY;
	task->run++;
}

/* ------------------------------------------------------------------ */
/* Which task runs */

static void acknowledge(void)
{
	uint32_t interrupt = GICC(0x0CU);

	if ((interrupt & 0x3FFU) == TIMER_INTERRUPT) {
		ticks++;
		WRITE(cntv_tval_el0, TICK);
		GICC(0x10U) = interrupt;
		__asm__ volatile("dsb sy" : : : "memory");
	}
}

static void wake_sleepers(void)
{
	uint32_t i;

	for (i = 0U; i < 2U; i++) {
		if ((tasks[i].state == SLEEPING) && (tasks[i].wake <= ticks)) {
			tasks[i].state = READY;
		}
	}
}

static void remember(uint64_t value)
{
	history = (history ^ value) * 0x100000001B3U;
}

static void __attribute__((noreturn)) finish(void)
{
	uint32_t n;
	uint32_t i;

	for (n = 0U; n < 2U; n++) {
		for (i = 0U; i < tasks[n].length; i++) {
			put_char(tasks[n].output[i]);
		}
	}
	put((switches >= 1000U) ? "at least 1000 switches\n" : "too few switches\n");
	put((idle_ticks != 0U) ? "the kernel has waited\n" : "the kernel has never waited\n");
	put("# ticks ");
	put_hex(ticks, 8);
	put(" idle ");
	put_hex(idle_ticks, 8);
	put(" switches ");
	put_hex(switches, 8);
	put(" history ");
	put_hex(history, 16);
	put("\n");
	stop();
}

/* The other task if it can run, else the same one; waits while both sleep. */
static struct task *schedule(struct task *current)
{
	struct task *other = &tasks[current->number ^ 1U];
	struct task *next;
	uint32_t i;

	if ((current->state == DONE) && (other->state == DONE)) {
		finish();
	}
	wake_sleepers();
	while ((current->state != READY) && (other->state != READY)) {
		__asm__ volatile("wfi");	/* with interrupts masked: it only ends the waiting */
		acknowledge();
		idle_ticks++;
		wake_sleepers();
	}
	next = (other->state == READY) ? other : current;
	if (next != current) {
		switches++;
		remember(READ(cntvct_el0));
		remember(current->pc);
		for (i = 0U; i < 31U; i++) {
			remember(current->x[i]);
		}
		for (i = 0U; i < 64U; i++) {
			remember(current->v[i]);
		}
		WRITE(ttbr0_el1, next->space);	/* the ASID keeps the translations apart */
	}
	return next;
}

/* The task is over, or starts again for its next run. */
static struct task *end_run(struct task *task)
{
	if (task->run < task->runs) {
		start(task);
	}
	else {
		task->state = DONE;
	}
	return schedule(task);
}

struct task *on_interrupt(struct task *task)
{
	acknowledge();
	return schedule(task);
}

/* The whole range is the task's own data or stack */
static int readable(uint64_t address, uint64_t length)
{
	if ((address >= USER_CODE) && (address < (USER_CODE + (CODE_PAGES * PAGE)))) {
		return length <= ((USER_CODE + (CODE_PAGES * PAGE)) - address);
	}
	if ((address >= USER_DATA) && (address < (USER_DATA + (DATA_PAGES * PAGE)))) {
		return length <= ((USER_DATA + (DATA_PAGES * PAGE)) - address);
	}
	return (address >= USER_STACK) && (address < (USER_STACK + PAGE)) && (length <= ((USER_STACK + PAGE) - address));
}

static struct task *system_call(struct task *task)
{
	uint64_t argument = task->x[0];

	switch (task->x[8]) {
	case SYS_EXIT:
		keep_text(task, "exit ");
		keep_hex(task, argument, 2);
		keep_text(task, "\n");
		return end_run(task);
	case SYS_WRITE:
		if (readable(argument, task->x[1])) {
			keep(task, (const char *)argument, task->x[1]);
			task->x[0] = task->x[1];
		}
		else {
			task->x[0] = ~0UL;
		}
		return task;
	case SYS_YIELD:
		return schedule(task);
	case SYS_SLEEP:
		task->state = SLEEPING;
		task->wake = ticks + argument;
		return schedule(task);
	case SYS_SWITCHES:
		task->x[0] = switches;
		return task;
	case SYS_OTHER_DONE:
		task->x[0] = (tasks[task->number ^ 1U].state == DONE) ? 1U : 0U;
		return task;
	default:
		task->x[0] = ~0UL;
		return task;
	}
}

struct task *on_exception(struct task *task)
{
	uint64_t esr = READ(esr_el1);
	uint32_t class = (uint32_t)(esr >> 26) & 0x3FU;

	if (class == 0x15U) {			/* SVC */
		return system_call(task);
	}
	if (class == 0x18U) {			/* QEMU 8.2 has another syndrome for MSR (immediate) */
		esr &= 0xFC000000U;
	}
	keep_text(task, "stopped: ESR ");
	keep_hex(task, esr, 8);
	keep_text(task, " pc ");
	keep_hex(task, task->pc, 8);
	if ((class >= 0x20U) && (class <= 0x25U)) {	/* aborts and an unaligned pc: FAR has the address */
		keep_text(task, " address ");
		keep_hex(task, READ(far_el1), 16);
	}
	keep_text(task, "\n");
	return end_run(task);
}

/* ------------------------------------------------------------------ */

struct task *kernel_main(void)
{
	uint32_t n;

	for (n = 0U; n < 2U; n++) {
		tasks[n].number = n;
		tasks[n].runs = (n == 0U) ? 1U : 11U;
		make_space(n);
		start(&tasks[n]);
	}
	WRITE(ttbr0_el1, tasks[0].space);
	__asm__ volatile("tlbi vmalle1is\n\tdsb ish\n\tisb");	/* the start's lower half */
	GICD(0x000U) = 1U;
	GICC(0x000U) = 1U;
	GICC(0x004U) = 0xF0U;
	((volatile uint8_t *)&GICD(0x400U))[TIMER_INTERRUPT] = 0xA0U;
	GICD(0x100U) = 1U << TIMER_INTERRUPT;
	WRITE(cntv_tval_el0, TICK);
	WRITE(cntv_ctl_el0, 1U);
	put("two tasks\n");
	return &tasks[0];
}
