/*
 * What one core sees of the others while all four run: the order of their
 * writes, changed translations, and changed code. Each part counts what the
 * architecture forbids, so every count has to be 0.
 *
 * The parts about the order are the usual small programs ("litmus tests"): in
 * MP a core writes a message and then a flag, another one reads the flag and
 * then the message. Lines with "# " count the same without barriers, where it
 * is allowed: they show that the test meets cores at the right moment. They
 * are different in each run and not compared.
 */
#include <stdint.h>

#define CORES 4U
#define UART_DR (*(volatile uint32_t *)0x09000000UL)

#define PAGE 4096U
#define TEST_ADDRESS 0x80000000UL	/* a page whose translation changes */
#define DESC_TABLE 3UL
#define DESC_BLOCK 1UL
#define DESC_PAGE 3UL
#define DESC_AF (1UL << 10)
#define DESC_INNER (3UL << 8)
#define DESC_DEVICE (1UL << 2)

#define CELLS 64U
#define ROUNDS 150U
#define REMAPS 300U
#define PATCHES 3000U
#define LOCKS 4000U
#define TARGETS 64U
#define POISON 0xDEADDEADU

#define READ(name) ({ uint64_t v; __asm__ volatile("mrs %0, " #name : "=r"(v)); v; })
#define WRITE(name, value) __asm__ volatile("msr " #name ", %0" : : "r"((uint64_t)(value)))
#define ACQUIRE(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define RELEASE(p, value) __atomic_store_n(p, value, __ATOMIC_RELEASE)

uint32_t changing_function(void);
void unexpected_exception(uint64_t esr, uint64_t elr, uint64_t far);
void order_main(uint32_t core);

static uint64_t level1[512] __attribute__((aligned(4096)));
static uint64_t level2[512] __attribute__((aligned(4096)));
static uint64_t level3[512] __attribute__((aligned(4096)));
static uint32_t pages[2][PAGE / 4U] __attribute__((aligned(4096)));

static uint32_t ready = 0U;
static uint32_t arrived = 0U;
static uint32_t phase = 0U;

/* ------------------------------------------------------------------ */
/* Output, from core 0 */

static void print(const char *text)
{
	while (*text != '\0') {
		UART_DR = (uint8_t)*text;
		text++;
	}
}

static void print_value(const char *name, uint64_t value)
{
	char digits[21];
	uint32_t i = 20U;

	digits[20] = '\0';
	do {
		i--;
		digits[i] = (char)('0' + (value % 10U));
		value /= 10U;
	} while (value != 0U);
	print(name);
	print(" ");
	print(&digits[i]);
	print("\n");
}

void unexpected_exception(uint64_t esr, uint64_t elr, uint64_t far)
{
	print_value("exception, ESR", esr);
	print_value("ELR", elr);
	print_value("FAR", far);
	print("end\n");
	for (;;) {
		__asm__ volatile("wfi");
	}
}

/* ------------------------------------------------------------------ */
/* Waiting for each other: more order than what is tested needs */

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

static void barrier(void)
{
	uint32_t now;

	__asm__ volatile("dsb ish");
	now = ACQUIRE(&phase);
	if (atomic_add(&arrived, 1U) == (CORES - 1U)) {
		arrived = 0U;
		RELEASE(&phase, now + 1U);
	}
	else {
		while (ACQUIRE(&phase) == now) {
		}
	}
	__asm__ volatile("dsb ish");
}

/* ------------------------------------------------------------------ */
/* The order: what each core does with the numbers x and y, both 0 before */

typedef struct {
	uint64_t value;
	uint64_t space[15];	/* not in one cache line */
} NumberType;

typedef struct {
	NumberType x;
	NumberType y;
} CellType;

typedef struct {
	uint32_t a;
	uint32_t b;
} SeenType;

typedef void (*RoleType)(uint64_t *x, uint64_t *y, SeenType *seen);

typedef struct {
	const char *name;
	uint32_t cores;		/* 2: another two do the same with other numbers */
	RoleType roles[CORES];
	uint32_t (*is_forbidden)(const CellType *cell, const SeenType *const seen[CORES]);
} OrderTestType;

static CellType cells[2][CELLS];
static SeenType seen[CORES][CELLS];

#define ROLE(name, ...) \
static __attribute__((noinline)) void name(uint64_t *x, uint64_t *y, SeenType *s) \
{ \
	uint64_t a = 0U; \
	uint64_t b = 0U; \
	uint64_t t = 0U; \
	__asm__ volatile(__VA_ARGS__ \
		: [a] "+&r"(a), [b] "+&r"(b), [t] "+&r"(t) \
		: [x] "r"(x), [y] "r"(y), [one] "r"(1UL), [two] "r"(2UL) : "memory", "cc"); \
	s->a = (uint32_t)a; \
	s->b = (uint32_t)b; \
}

#define SWAP_IN(load, store, address) \
	"9: " load " %[t], [" address "]\n\t" store " %w[t], %[one], [" address "]\n\tcbnz %w[t], 9b\n\t"

ROLE(write_xy, "str %[one], [%[x]]\n\tstr %[one], [%[y]]")
ROLE(write_xy_dmb, "str %[one], [%[x]]\n\tdmb ish\n\tstr %[one], [%[y]]")
ROLE(write_xy_dmbst, "str %[one], [%[x]]\n\tdmb ishst\n\tstr %[one], [%[y]]")
ROLE(write_xy_dsb, "str %[one], [%[x]]\n\tdsb ish\n\tstr %[one], [%[y]]")
ROLE(write_xy_stlr, "str %[one], [%[x]]\n\tstlr %[one], [%[y]]")
ROLE(write_xy_stlxr, "str %[one], [%[x]]\n\t" SWAP_IN("ldxr", "stlxr", "%[y]"))
ROLE(write_x2_y1_dmb, "str %[two], [%[x]]\n\tdmb ish\n\tstr %[one], [%[y]]")
ROLE(write_x1_y2_dmb, "str %[one], [%[x]]\n\tdmb ish\n\tstr %[two], [%[y]]")
ROLE(write_y1_x2_dmb, "str %[one], [%[y]]\n\tdmb ish\n\tstr %[two], [%[x]]")
ROLE(write_x, "str %[one], [%[x]]")
ROLE(write_y, "str %[one], [%[y]]")
ROLE(read_yx, "ldr %[a], [%[y]]\n\tldr %[b], [%[x]]")
ROLE(read_yx_dmb, "ldr %[a], [%[y]]\n\tdmb ish\n\tldr %[b], [%[x]]")
ROLE(read_yx_dmbld, "ldr %[a], [%[y]]\n\tdmb ishld\n\tldr %[b], [%[x]]")
ROLE(read_yx_ldar, "ldar %[a], [%[y]]\n\tldr %[b], [%[x]]")
ROLE(read_yx_ldaxr, "ldaxr %[a], [%[y]]\n\tclrex\n\tldr %[b], [%[x]]")
/* The dependencies: AND with a bit that is never set. A translator may know that an EOR with itself is 0. */
ROLE(read_yx_address, "ldr %[a], [%[y]]\n\tand %[t], %[a], #2\n\tldr %[b], [%[x], %[t]]")
ROLE(read_yx_isb, "ldr %[a], [%[y]]\n\tcbz %[a], 1f\n1:\tisb\n\tldr %[b], [%[x]]")
ROLE(read_yx_svc, "ldr %[a], [%[y]]\n\tcbz %[a], 1f\n1:\tsvc #0\n\tldr %[b], [%[x]]")
ROLE(read_xy_ldar, "ldar %[a], [%[x]]\n\tldar %[b], [%[y]]")
ROLE(read_yx_ldar_both, "ldar %[a], [%[y]]\n\tldar %[b], [%[x]]")
ROLE(read_xy_dmb, "ldr %[a], [%[x]]\n\tdmb ish\n\tldr %[b], [%[y]]")
ROLE(write_x_read_y, "str %[one], [%[x]]\n\tldr %[b], [%[y]]")
ROLE(write_y_read_x, "str %[one], [%[y]]\n\tldr %[b], [%[x]]")
ROLE(write_x_read_y_dmb, "str %[one], [%[x]]\n\tdmb ish\n\tldr %[b], [%[y]]")
ROLE(write_y_read_x_dmb, "str %[one], [%[y]]\n\tdmb ish\n\tldr %[b], [%[x]]")
ROLE(write_x_read_y_ordered, "stlr %[one], [%[x]]\n\tldar %[b], [%[y]]")
ROLE(write_y_read_x_ordered, "stlr %[one], [%[y]]\n\tldar %[b], [%[x]]")
ROLE(swap_x_read_y, SWAP_IN("ldaxr", "stlxr", "%[x]") "ldar %[b], [%[y]]")
ROLE(swap_y_read_x, SWAP_IN("ldaxr", "stlxr", "%[y]") "ldar %[b], [%[x]]")
ROLE(swap_x_acquire_read_y, SWAP_IN("ldxr", "stxr", "%[x]") "ldar %[a], [%[x]]\n\tldr %[b], [%[y]]")
ROLE(swap_y_acquire_read_x, SWAP_IN("ldxr", "stxr", "%[y]") "ldar %[a], [%[y]]\n\tldr %[b], [%[x]]")
ROLE(read_x_write_y, "ldr %[a], [%[x]]\n\tstr %[one], [%[y]]")
ROLE(read_y_write_x, "ldr %[a], [%[y]]\n\tstr %[one], [%[x]]")
ROLE(read_x_write_y_ldar, "ldar %[a], [%[x]]\n\tstr %[one], [%[y]]")
ROLE(read_y_write_x_ldar, "ldar %[a], [%[y]]\n\tstr %[one], [%[x]]")
ROLE(read_x_write_y_dmb, "ldr %[a], [%[x]]\n\tdmb ish\n\tstr %[one], [%[y]]")
ROLE(read_x_write_y_stlr, "ldr %[a], [%[x]]\n\tstlr %[one], [%[y]]")
ROLE(read_y_write_x_data, "ldr %[a], [%[y]]\n\tand %[t], %[a], #2\n\tadd %[t], %[t], #1\n\tstr %[t], [%[x]]")

/* MP: the flag, but not the message */
static uint32_t is_late_message(const CellType *cell, const SeenType *const s[CORES])
{
	(void)cell;
	return (s[1]->a == 1U) && (s[1]->b == 0U);
}

/* SB: each wrote before it read, and none saw the other's */
static uint32_t is_both_missed(const CellType *cell, const SeenType *const s[CORES])
{
	(void)cell;
	return (s[0]->b == 0U) && (s[1]->b == 0U);
}

/* LB: each read what the other wrote afterwards */
static uint32_t is_both_early(const CellType *cell, const SeenType *const s[CORES])
{
	(void)cell;
	return (s[0]->a == 1U) && (s[1]->a == 1U);
}

/* 2+2W: the first write of each is the last one of the number */
static uint32_t is_first_writes_last(const CellType *cell, const SeenType *const s[CORES])
{
	(void)s;
	return (cell->x.value == 1U) && (cell->y.value == 1U);
}

/* S: core 1 answered the message, and its answer came before it */
static uint32_t is_answer_before(const CellType *cell, const SeenType *const s[CORES])
{
	return (s[1]->a == 1U) && (cell->x.value == 2U);
}

/* WRC: core 1 saw x and wrote y, core 2 saw y and not x */
static uint32_t is_chain_broken(const CellType *cell, const SeenType *const s[CORES])
{
	(void)cell;
	return (s[1]->a == 1U) && (s[2]->a == 1U) && (s[2]->b == 0U);
}

/* IRIW: cores 2 and 3 saw the writes of cores 0 and 1 in different orders */
static uint32_t is_two_orders(const CellType *cell, const SeenType *const s[CORES])
{
	(void)cell;
	return (s[2]->a == 1U) && (s[2]->b == 0U) && (s[3]->a == 1U) && (s[3]->b == 0U);
}

static const OrderTestType order_tests[] = {
	{ "# MP", 2U, { write_xy, read_yx }, is_late_message },
	{ "MP dmb, dmb", 2U, { write_xy_dmb, read_yx_dmb }, is_late_message },
	{ "MP dmb st, dmb ld", 2U, { write_xy_dmbst, read_yx_dmbld }, is_late_message },
	{ "MP dsb, address", 2U, { write_xy_dsb, read_yx_address }, is_late_message },
	{ "MP dmb, isb", 2U, { write_xy_dmb, read_yx_isb }, is_late_message },
	{ "MP dmb, exception", 2U, { write_xy_dmb, read_yx_svc }, is_late_message },
	{ "MP stlr, ldar", 2U, { write_xy_stlr, read_yx_ldar }, is_late_message },
	{ "MP stlxr, ldaxr", 2U, { write_xy_stlxr, read_yx_ldaxr }, is_late_message },
	{ "# SB", 2U, { write_x_read_y, write_y_read_x }, is_both_missed },
	{ "SB dmb", 2U, { write_x_read_y_dmb, write_y_read_x_dmb }, is_both_missed },
	{ "SB stlr, ldar", 2U, { write_x_read_y_ordered, write_y_read_x_ordered }, is_both_missed },
	{ "SB stlxr, ldar", 2U, { swap_x_read_y, swap_y_read_x }, is_both_missed },
	{ "SB stxr, ldar of the same", 2U, { swap_x_acquire_read_y, swap_y_acquire_read_x }, is_both_missed },
	{ "# LB", 2U, { read_x_write_y, read_y_write_x }, is_both_early },
	{ "LB ldar", 2U, { read_x_write_y_ldar, read_y_write_x_ldar }, is_both_early },
	{ "LB stlr, data", 2U, { read_x_write_y_stlr, read_y_write_x_data }, is_both_early },
	{ "2+2W dmb", 2U, { write_x1_y2_dmb, write_y1_x2_dmb }, is_first_writes_last },
	{ "S dmb, data", 2U, { write_x2_y1_dmb, read_y_write_x_data }, is_answer_before },
	{ "WRC dmb, dmb", 3U, { write_x, read_x_write_y_dmb, read_yx_dmb }, is_chain_broken },
	{ "WRC stlr, ldar", 3U, { write_x, read_x_write_y_stlr, read_yx_ldar }, is_chain_broken },
	{ "IRIW ldar", 4U, { write_x, write_y, read_xy_ldar, read_yx_ldar_both }, is_two_orders },
	{ "IRIW dmb", 4U, { write_x, write_y, read_xy_dmb, read_yx_dmb }, is_two_orders },
};

/* How often the forbidden happened in the cells; they are 0 again afterwards. */
static uint32_t look_at_cells(const OrderTestType *test)
{
	const SeenType *found[CORES];
	uint32_t forbidden = 0U;
	uint32_t group;
	uint32_t i;
	uint32_t k;

	for (group = 0U; group < ((test->cores == 2U) ? 2U : 1U); group++) {
		for (i = 0U; i < CELLS; i++) {
			for (k = 0U; k < CORES; k++) {
				found[k] = &seen[((group * 2U) + k) % CORES][i];
			}
			forbidden += test->is_forbidden(&cells[group][i], found);
			cells[group][i].x.value = 0U;
			cells[group][i].y.value = 0U;
		}
	}
	return forbidden;
}

static void test_order(uint32_t core, const OrderTestType *test)
{
	CellType *own = cells[(test->cores == 2U) ? (core / 2U) : 0U];
	RoleType role = test->roles[(test->cores == 2U) ? (core % 2U) : core];
	uint32_t forbidden = 0U;
	uint32_t round;
	uint32_t i;

	for (round = 0U; round < ROUNDS; round++) {
		barrier();
		for (i = 0U; (role != 0) && (i < CELLS); i++) {
			role(&own[i].x.value, &own[i].y.value, &seen[core][i]);
		}
		barrier();
		if (core == 0U) {
			forbidden += look_at_cells(test);
		}
	}
	if (core == 0U) {
		print_value(test->name, forbidden);
	}
}

/* ------------------------------------------------------------------ */
/* A lock with nothing but the exclusives and the release */

static void test_lock(uint32_t core)
{
	static uint32_t lock = 0U;
	static uint64_t counts[32];	/* in several cache lines */
	uint64_t wrong = 0U;
	uint32_t taken;
	uint32_t i;
	uint32_t k;

	for (i = 0U; i < LOCKS; i++) {
		__asm__ volatile("1: ldaxr %w0, [%1]\n\tcbnz %w0, 1b\n\tstxr %w0, %w2, [%1]\n\tcbnz %w0, 1b"
			: "=&r"(taken) : "r"(&lock), "r"(1U) : "memory");
		for (k = 0U; k < 32U; k += 8U) {
			counts[k]++;
		}
		__asm__ volatile("stlr wzr, [%0]" : : "r"(&lock) : "memory");
	}
	barrier();
	if (core == 0U) {
		for (k = 0U; k < 32U; k += 8U) {
			wrong += (uint64_t)(CORES * LOCKS) - counts[k];
		}
		print_value("additions lost with a lock", wrong);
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

static void map_test_page(uint64_t descriptor)
{
	*(volatile uint64_t *)&level3[0] = descriptor;
	__asm__ volatile("dsb ish");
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

/*
 * Core 0 gives the address another page again and again, and uses the old one
 * for something else at once, as a system does with memory that was freed. The
 * others read and write there all the time. After the TLBI nobody may reach
 * the old page: neither read what is new in it, nor write into it.
 */
static void test_translation(uint32_t core)
{
	static uint32_t stop = 0U;
	static uint32_t reads[CORES];
	static uint32_t stale[CORES];
	volatile uint32_t *test = (volatile uint32_t *)TEST_ADDRESS;
	volatile uint32_t *old;
	uint32_t written = 0U;
	uint32_t i;
	uint32_t k;

	if (core == 0U) {
		pages[0][0] = 1U;
		map_test_page((uint64_t)(uintptr_t)pages[0] | DESC_AF | DESC_INNER | DESC_PAGE);
	}
	barrier();
	for (i = 1U; (core == 0U) && (i <= REMAPS); i++) {
		old = pages[(i - 1U) % 2U];
		for (k = 0U; k < CORES; k++) {
			((volatile uint32_t *)pages[i % 2U])[k] = i;
		}
		map_test_page(0U);
		if ((i & 4U) == 0U) {
			__asm__ volatile("tlbi vae2is, %0\n\tdsb ish" : : "r"(TEST_ADDRESS >> 12));
		}
		else {
			__asm__ volatile("tlbi alle2is\n\tdsb ish");
		}
		for (k = 0U; k < CORES; k++) {
			old[k] = POISON;
		}
		map_test_page((uint64_t)(uintptr_t)pages[i % 2U] | DESC_AF | DESC_INNER | DESC_PAGE);
		for (k = 0U; k < 200U; k++) {
			written += (old[1U + (k % 3U)] != POISON) ? 1U : 0U;
		}
	}
	if (core == 0U) {
		RELEASE(&stop, 1U);
	}
	while ((core != 0U) && (ACQUIRE(&stop) == 0U)) {
		stale[core] += (*test == POISON) ? 1U : 0U;
		test[core] = reads[core];
		reads[core]++;
	}
	barrier();
	if (core == 0U) {
		print_value("reads of a page that is gone", stale[1] + stale[2] + stale[3]);
		print_value("writes to a page that is gone", written);
		print_value("# accesses meanwhile", reads[1] + reads[2] + reads[3]);
	}
}

/* ------------------------------------------------------------------ */
/* Code */

/*
 * Core 0 changes a branch, which the architecture allows while others run it,
 * and tells its number afterwards. Who knows the number may not come to an
 * older place any more.
 */
static void test_code(uint32_t core)
{
	static uint32_t number = 0U;
	static uint32_t old_code[CORES];
	static uint32_t calls[CORES];
	volatile uint32_t *code = (volatile uint32_t *)(uintptr_t)changing_function;
	uint32_t known;
	uint32_t latest;
	uint32_t found;
	uint32_t i;
	uint32_t k;

	barrier();
	for (i = 1U; (core == 0U) && (i <= PATCHES); i++) {
		*code = 0x14000000U | ((PAGE / 4U) + (2U * (i % TARGETS)));	/* B */
		__asm__ volatile("dc cvau, %0\n\tdsb ish\n\tic ivau, %0\n\tdsb ish\n\tisb" : : "r"(code) : "memory");
		RELEASE(&number, i);
		/* The next change comes at any moment of what the others do about this one. DC takes a simulator some time. */
		for (k = 0U; k < ((i * 37U) % 256U); k++) {
			__asm__ volatile("dc cvac, %0" : : "r"(&number));
		}
	}
	if (core == 0U) {
		RELEASE(&number, PATCHES + 1U);
	}
	while (core != 0U) {
		known = ACQUIRE(&number);
		if (known > PATCHES) {
			break;
		}
		__asm__ volatile("isb");
		found = changing_function();
		/* Any place from the known one to the one after the latest is right. */
		latest = ACQUIRE(&number) + 1U;
		if ((latest - known) < TARGETS) {
			old_code[core] += (((found - known) % TARGETS) > (latest - known)) ? 1U : 0U;
			calls[core]++;
		}
	}
	barrier();
	if (core == 0U) {
		print_value("calls of old code", old_code[1] + old_code[2] + old_code[3]);
		print_value("# calls meanwhile", calls[1] + calls[2] + calls[3]);
	}
}

void order_main(uint32_t core)
{
	uint32_t i;

	if (core == 0U) {
		make_tables();
		__asm__ volatile("dsb sy");
		RELEASE(&ready, 1U);
		__asm__ volatile("dsb sy\n\tsev");
	}
	while (ACQUIRE(&ready) == 0U) {
		__asm__ volatile("wfe");
	}
	start_mmu();
	for (i = 0U; i < (sizeof(order_tests) / sizeof(order_tests[0])); i++) {
		test_order(core, &order_tests[i]);
	}
	test_lock(core);
	test_translation(core);
	test_code(core);
	if (core == 0U) {
		print("end\n");
	}
	for (;;) {
		__asm__ volatile("wfi");
	}
}
