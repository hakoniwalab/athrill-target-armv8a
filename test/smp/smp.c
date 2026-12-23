/*
 * Four cores: what one of them does to the others. All run the same steps at
 * EL2 with the MMU on; core 0 prints what they found.
 */
#include <stdint.h>

#define CORES 4U
#define UART_DR (*(volatile uint32_t *)0x09000000UL)
#define GICD(offset) (*(volatile uint32_t *)(0x08000000UL + (offset)))
#define GICD8(offset) (*(volatile uint8_t *)(0x08000000UL + (offset)))
#define GICC(offset) (*(volatile uint32_t *)(0x08010000UL + (offset)))
#define GICD_CTLR 0x000U
#define GICD_TYPER 0x004U
#define GICD_ISENABLER 0x100U
#define GICD_ITARGETSR 0x800U
#define GICD_SGIR 0xF00U
#define SGIR_OTHERS (1U << 24)
#define SGIR_SELF (2U << 24)
#define GICC_CTLR 0x00U
#define GICC_PMR 0x04U
#define GICC_IAR 0x0CU
#define GICC_EOIR 0x10U
#define SPURIOUS 1023U
#define EL2_TIMER 26U

#define PAGE 4096U
#define TEST_ADDRESS 0x80000000UL	/* a page whose translation changes */
#define DESC_TABLE 3UL
#define DESC_BLOCK 1UL
#define DESC_PAGE 3UL
#define DESC_AF (1UL << 10)
#define DESC_INNER (3UL << 8)
#define DESC_DEVICE (1UL << 2)

#define ADDS 20000U
#define LOCKS 3000U
#define ITEMS 5000U
#define CHANGES 12U
#define HANDOVERS 2000U

#define READ(name) ({ uint64_t v; __asm__ volatile("mrs %0, " #name : "=r"(v)); v; })
#define WRITE(name, value) __asm__ volatile("msr " #name ", %0" : : "r"((uint64_t)(value)))
#define ACQUIRE(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define RELEASE(p, value) __atomic_store_n(p, value, __ATOMIC_RELEASE)

uint32_t changing_function(void);
uint32_t written_function(void);

static uint64_t level1[512] __attribute__((aligned(4096)));
static uint64_t level2[512] __attribute__((aligned(4096)));
static uint64_t level3[512] __attribute__((aligned(4096)));
static uint32_t pages[3][PAGE / 4U] __attribute__((aligned(4096)));

static uint32_t ready = 0U;		/* core 0 has made the tables */
static uint32_t arrived = 0U;
static uint32_t phase = 0U;
static uint32_t results[CORES][16];

/* ------------------------------------------------------------------ */
/* Output, from core 0 */

static void print(const char *text)
{
	while (*text != '\0') {
		UART_DR = (uint8_t)*text;
		text++;
	}
}

static void print_number(uint64_t value)
{
	char digits[21];
	uint32_t i = 20U;

	digits[20] = '\0';
	do {
		i--;
		digits[i] = (char)('0' + (value % 10U));
		value /= 10U;
	} while (value != 0U);
	print(&digits[i]);
}

static void print_value(const char *name, uint64_t value)
{
	print(name);
	print(" ");
	print_number(value);
	print("\n");
}

/* One column of the results, a number for each core */
static void print_results(const char *name, uint32_t column)
{
	uint32_t i;

	print(name);
	for (i = 0U; i < CORES; i++) {
		print(" ");
		print_number(results[i][column]);
	}
	print("\n");
}

/* ------------------------------------------------------------------ */
/* Waiting for each other */

static uint32_t atomic_add(uint32_t *address, uint32_t value)
{
	uint32_t old;
	uint32_t new;
	uint32_t failed;

	do {
		__asm__ volatile("ldaxr %w0, [%3]\n\tadd %w1, %w0, %w4\n\tstlxr %w2, %w1, [%3]"
			: "=&r"(old), "=&r"(new), "=&r"(failed) : "r"(address), "r"(value) : "memory");
	} while (failed != 0U);
	return old;
}

/* Until *address has the value: the store that makes it so clears the monitor, which ends WFE. */
static void wait_for(uint32_t *address, uint32_t value)
{
	uint32_t found;

	__asm__ volatile("sevl");
	do {
		__asm__ volatile("wfe\n\tldaxr %w0, [%1]" : "=&r"(found) : "r"(address) : "memory");
	} while (found != value);
	__asm__ volatile("clrex");
}

static void barrier(void)
{
	uint32_t now = ACQUIRE(&phase);

	if (atomic_add(&arrived, 1U) == (CORES - 1U)) {
		arrived = 0U;
		RELEASE(&phase, now + 1U);
	}
	else {
		wait_for(&phase, now + 1U);
	}
}

/* ------------------------------------------------------------------ */
/* The MMU at EL2: devices, the RAM, and the page that changes */

static void make_tables(void)
{
	level1[0] = 0x00000000UL | DESC_AF | DESC_DEVICE | DESC_BLOCK;
	level1[1] = 0x40000000UL | DESC_AF | DESC_INNER | DESC_BLOCK;
	level1[2] = (uint64_t)(uintptr_t)level2 | DESC_TABLE;
	level2[0] = (uint64_t)(uintptr_t)level3 | DESC_TABLE;
}

static void map_test_page(const uint32_t *page)
{
	*(volatile uint64_t *)&level3[0] = (uint64_t)(uintptr_t)page | DESC_AF | DESC_INNER | DESC_PAGE;
}

static void start_mmu(void)
{
	WRITE(mair_el2, 0x00FFUL);		/* 0: Normal, 1: Device */
	WRITE(tcr_el2, 0x80803519UL);		/* 39 bits, 4 KiB pages, write-back, Inner Shareable, 32-bit PA */
	WRITE(ttbr0_el2, (uint64_t)(uintptr_t)level1);
	__asm__ volatile("tlbi alle2\n\tdsb sy\n\tisb");
	WRITE(sctlr_el2, READ(sctlr_el2) | 0x1005UL);
	__asm__ volatile("isb");
}

/* ------------------------------------------------------------------ */
/* The steps */

/* Who the cores are, to themselves and to the GIC */
static void identify(uint32_t core)
{
	results[core][0] = (uint32_t)READ(mpidr_el1) & 0xFFFFFFU;
	results[core][1] = GICD8(GICD_ITARGETSR);
	results[core][2] = ((GICD(GICD_TYPER) >> 5) & 7U) + 1U;
	barrier();
	if (core == 0U) {
		print_results("MPIDR", 0U);
		print_results("GIC target", 1U);
		print_results("cores of the GIC", 2U);
	}
}

static uint64_t pair[2] __attribute__((aligned(16)));

static void add_pair(uint64_t low, uint64_t high)
{
	uint64_t a;
	uint64_t b;
	uint32_t failed;

	do {
		__asm__ volatile("ldaxp %0, %1, [%3]\n\tadd %0, %0, %4\n\tadd %1, %1, %5\n\tstlxp %w2, %0, %1, [%3]"
			: "=&r"(a), "=&r"(b), "=&r"(failed) : "r"(pair), "r"(low), "r"(high) : "memory");
	} while (failed != 0U);
}

/* No increment gets lost. */
static void count_together(uint32_t core)
{
	static uint32_t counter = 0U;
	uint32_t i;

	for (i = 0U; i < ADDS; i++) {
		(void)atomic_add(&counter, core + 1U);
		add_pair(1U, core);
	}
	barrier();
	if (core == 0U) {
		print_value("sum", counter);
		print_value("low half", pair[0]);
		print_value("high half", pair[1]);
	}
}

static uint32_t next_ticket = 0U;
static uint32_t now_serving = 0U;

static void unlock(uint32_t ticket)
{
	RELEASE(&now_serving, ticket + 1U);
	__asm__ volatile("dsb ishst\n\tsev");
}

/* Between lock and unlock a core is alone. */
static void lock_together(uint32_t core)
{
	static volatile uint32_t inside = 0U;
	static volatile uint32_t collisions = 0U;
	static volatile uint32_t values[3];
	uint32_t ticket;
	uint32_t i;

	for (i = 0U; i < LOCKS; i++) {
		ticket = atomic_add(&next_ticket, 1U);
		wait_for(&now_serving, ticket);
		inside++;
		collisions += (inside != 1U) ? 1U : 0U;
		values[0] = values[0] + 1U;
		values[1] = values[1] + values[0];
		values[2] = values[2] ^ values[1];
		inside--;
		unlock(ticket);
	}
	barrier();
	if (core == 0U) {
		print_value("collisions", collisions);
		print_value("locked", values[0]);
		print_value("sum of the counts", values[1]);
		print_value("exclusive or of the sums", values[2]);
	}
}

/* A store of another core between load-exclusive and store-exclusive: the latter fails. */
static void lose_exclusive(uint32_t core)
{
	static uint32_t word = 5U;
	static uint32_t loaded = 0U;
	static uint32_t stored = 0U;
	uint32_t value;
	uint32_t failed = 2U;

	if (core == 0U) {
		__asm__ volatile("ldxr %w0, [%1]" : "=&r"(value) : "r"(&word) : "memory");
		RELEASE(&loaded, 1U);
		while (ACQUIRE(&stored) == 0U) {
		}
		__asm__ volatile("stxr %w0, %w1, [%2]" : "=&r"(failed) : "r"(value + 1U), "r"(&word) : "memory");
	}
	if (core == 2U) {
		while (ACQUIRE(&loaded) == 0U) {
		}
		word = 77U;
		RELEASE(&stored, 1U);
	}
	barrier();
	if (core == 0U) {
		print_value("store-exclusive failed", failed);
		print_value("word", word);
	}
}

/* The next interrupt, masked in the processor: WFI waits for it. */
static uint32_t take_interrupt(void)
{
	uint32_t iar = GICC(GICC_IAR);

	while ((iar & 0x3FFU) == SPURIOUS) {
		__asm__ volatile("dsb sy\n\twfi");
		iar = GICC(GICC_IAR);
	}
	GICC(GICC_EOIR) = iar;
	return iar;
}

static void send(uint32_t value)
{
	__asm__ volatile("dsb ish");
	GICD(GICD_SGIR) = value;
}

/* Software interrupts: from core 0 to one after the other, then from each to all others and to itself */
static void interrupt_each_other(uint32_t core)
{
	uint32_t iar;
	uint32_t sources = 0U;
	uint32_t i;

	GICC(GICC_PMR) = 0xFFU;
	GICC(GICC_CTLR) = 1U;
	GICD(GICD_ISENABLER) = 0xFFFFU | (1U << EL2_TIMER);
	if (core == 0U) {
		GICD(GICD_CTLR) = 1U;
	}
	barrier();
	if (core == 0U) {
		for (i = 1U; i < CORES; i++) {
			send((1U << (16U + i)) | (i + 2U));
		}
		for (i = 1U; i < CORES; i++) {
			sources |= 1U << ((take_interrupt() >> 10) & 7U);
		}
		results[0][3] = sources;
	}
	else {
		results[core][3] = take_interrupt();
		send((1U << 16) | 1U);
	}
	barrier();
	send(SGIR_OTHERS | 9U);
	sources = 0U;
	for (i = 1U; i < CORES; i++) {
		iar = take_interrupt();
		sources += ((iar & 0x3FFU) == 9U) ? (1U << ((iar >> 10) & 7U)) : 1000U;
	}
	results[core][4] = sources;
	barrier();
	send(SGIR_SELF | 11U);
	results[core][5] = take_interrupt();
	barrier();
	if (core == 0U) {
		print_results("SGI from core 0, answers", 3U);
		print_results("SGI from the others", 4U);
		print_results("SGI from itself", 5U);
	}
}

/* Each core has a timer of its own. */
static void use_timers(uint32_t core)
{
	uint32_t good = 0U;
	uint32_t i;

	for (i = 0U; i < 20U; i++) {
		WRITE(cnthp_tval_el2, 200U + (150U * core) + (10U * i));
		WRITE(cnthp_ctl_el2, 1U);
		__asm__ volatile("isb");
		while (((READ(cnthp_ctl_el2) >> 2) & 1U) == 0U) {
			__asm__ volatile("wfi");
		}
		good += ((GICC(GICC_IAR) & 0x3FFU) == EL2_TIMER) ? 1U : 0U;
		WRITE(cnthp_ctl_el2, 0U);
		__asm__ volatile("isb");
		GICC(GICC_EOIR) = EL2_TIMER;
	}
	results[core][6] = good;
	barrier();
	if (core == 0U) {
		print_results("timer interrupts", 6U);
	}
}

/* One core changes a translation all of them have used. */
static void change_translation(uint32_t core)
{
	volatile uint32_t *test = (volatile uint32_t *)TEST_ADDRESS;
	uint32_t wrong = 0U;
	uint32_t i;

	for (i = 0U; i < CHANGES; i++) {
		if (core == (i % CORES)) {
			*(volatile uint64_t *)&level3[0] = 0U;
			__asm__ volatile("dsb ish");
			if ((i & 4U) == 0U) {
				__asm__ volatile("tlbi vae2is, %0" : : "r"(TEST_ADDRESS >> 12));
			}
			else {
				__asm__ volatile("tlbi alle2is");
			}
			__asm__ volatile("dsb ish");
			map_test_page(pages[i % 3U]);
			__asm__ volatile("dsb ish\n\tisb");
		}
		barrier();
		wrong += (*test != (100U + (i % 3U))) ? 1U : 0U;
		if (core == ((i + 1U) % CORES)) {
			test[1U + core] = i;
		}
		barrier();
		wrong += (test[1U + ((i + 1U) % CORES)] != i) ? 1U : 0U;
		barrier();
	}
	results[core][7] = wrong;
	barrier();
	if (core == 0U) {
		print_results("wrong translations", 7U);
	}
}

/* One core writes code all of them have run often. */
static void change_code(uint32_t core)
{
	volatile uint32_t *code = (volatile uint32_t *)(uintptr_t)changing_function;
	uint32_t wrong = 0U;
	uint32_t i;
	uint32_t k;

	for (i = 0U; i < CHANGES; i++) {
		if (core == (i % CORES)) {
			*code = 0x52800000U | ((i + 7U) << 5);	/* MOV W0, #(i + 7) */
			__asm__ volatile("dc cvau, %0\n\tdsb ish\n\tic ivau, %0\n\tdsb ish" : : "r"(code));
		}
		barrier();
		__asm__ volatile("isb");
		for (k = 0U; k < 200U; k++) {
			wrong += (changing_function() != (i + 7U)) ? 1U : 0U;
		}
		barrier();
	}
	results[core][8] = wrong;
	barrier();
	if (core == 0U) {
		print_results("calls of old code", 8U);
	}
}

/* Core 0 writes code that only the others run. Now and then it has to translate the address again. */
static void write_code_of_others(uint32_t core)
{
	volatile uint32_t *code = (volatile uint32_t *)(uintptr_t)written_function;
	uint32_t wrong = 0U;
	uint32_t i;
	uint32_t k;

	for (i = 0U; i < CHANGES; i++) {
		if (core == 0U) {
			if ((i % 3U) == 2U) {
				__asm__ volatile("tlbi vae2is, %0\n\tdsb ish\n\tisb" : : "r"((uint64_t)(uintptr_t)code >> 12U));
			}
			*code = 0x52800000U | ((i + 7U) << 5);	/* MOV W0, #(i + 7) */
			__asm__ volatile("dc cvau, %0\n\tdsb ish\n\tic ivau, %0\n\tdsb ish" : : "r"(code));
		}
		barrier();
		__asm__ volatile("isb");
		for (k = 0U; (core != 0U) && (k < 200U); k++) {
			wrong += (written_function() != (i + 7U)) ? 1U : 0U;
		}
		barrier();
	}
	results[core][9] = wrong;
	barrier();
	if (core == 0U) {
		print_results("calls of old code of another core", 9U);
	}
}

/* The system counter is one for all: what a core reads after another one is not earlier. */
static void compare_counters(uint32_t core)
{
	static uint32_t turn = 0U;
	static uint64_t last = 0U;
	uint32_t backwards = 0U;
	uint32_t i;
	uint64_t now;

	for (i = core; i < HANDOVERS; i += CORES) {
		while (ACQUIRE(&turn) != i) {
		}
		__asm__ volatile("isb");
		now = READ(cntpct_el0);
		backwards += (now < last) ? 1U : 0U;
		last = now;
		RELEASE(&turn, i + 1U);
	}
	results[core][9] = backwards;
	barrier();
	if (core == 0U) {
		print_results("counter went back", 9U);
	}
}

/* A ring from each core to the next one */
static void pass_messages(uint32_t core)
{
	static struct {
		uint32_t data[8];
		uint32_t head;
		uint32_t tail;
	} rings[CORES];
	uint32_t from = (core + CORES - 1U) % CORES;
	uint32_t sent = 0U;
	uint32_t received = 0U;
	uint32_t sum = 0U;

	while ((sent < ITEMS) || (received < ITEMS)) {
		if ((sent < ITEMS) && ((sent - ACQUIRE(&rings[core].tail)) < 8U)) {
			rings[core].data[sent % 8U] = (sent * 7U) + core;
			sent++;
			RELEASE(&rings[core].head, sent);
		}
		if ((received < ITEMS) && (ACQUIRE(&rings[from].head) != received)) {
			sum = (sum * 31U) + rings[from].data[received % 8U];
			received++;
			RELEASE(&rings[from].tail, received);
		}
	}
	results[core][10] = sum;
	barrier();
	if (core == 0U) {
		print_results("messages", 10U);
	}
}

void smp_main(uint32_t core)
{
	uint32_t i;

	if (core == 0U) {
		make_tables();
		for (i = 0U; i < 3U; i++) {
			pages[i][0] = 100U + i;
		}
		__asm__ volatile("dsb sy");
		RELEASE(&ready, 1U);
		__asm__ volatile("dsb sy\n\tsev");
	}
	while (ACQUIRE(&ready) == 0U) {
		__asm__ volatile("wfe");
	}
	start_mmu();
	identify(core);
	count_together(core);
	lock_together(core);
	lose_exclusive(core);
	interrupt_each_other(core);
	use_timers(core);
	change_translation(core);
	change_code(core);
	write_code_of_others(core);
	compare_counters(core);
	pass_messages(core);
	if (core == 0U) {
		print("end\n");
	}
	for (;;) {
		__asm__ volatile("wfi");
	}
}
