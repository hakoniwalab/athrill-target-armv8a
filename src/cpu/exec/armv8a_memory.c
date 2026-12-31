/*
 * The slow way of the memory accesses: translation, alignment, devices, and
 * the exceptions.
 */
#include "armv8a_memory.h"
#include "armv8a_atomic.h"
#include "a64_jit.h"
#include "arm_common/a64_pseudo_mmu.h"
#include "bus.h"
#include "device_access.h"
#include "mpu_ops.h"
#include <stdlib.h>

#define ZVA_SIZE 64U

/* ------------------------------------------------------------------ */
/* Physical memory */

/* Look up the address accessed, then check that the entire requested range is
 * in that region of ROM or RAM. A device can start partway through a page
 * (e.g. the Pi 5 GPIO at 0x107d508500), with no mapping at the page base. */
static uint8 *host_memory(TargetCoreType *core, uint64 physical, uint64 first, uint32 size, std_bool *writable)
{
	Armv8aMemoryWindow *window = &core->memory_window;
	AthrillAddrType start;
	AthrillAddrType length;

	if (!window->valid || (physical < window->start) || (physical >= window->end)) {
		window->valid = FALSE;
		if (mpu_get_memory_window(core->core_id, physical, &start, &length, &window->data, &window->writable) != STD_E_OK) {
			return NULL;
		}
		window->start = start;
		window->end = start + length;
		window->valid = TRUE;
	}
	if ((first < window->start) || (first >= window->end) || (size > (window->end - first))) {
		return NULL;
	}
	*writable = window->writable;
	return window->data + (first - window->start);
}

Std_ReturnType A64PhysicalRead64(TargetCoreType *core, uint64 address, uint64 *value)
{
	std_bool writable;
	const uint8 *data = host_memory(core, address, address, 8U, &writable);
	uint32 low;
	uint32 high;

	if (data != NULL) {
		*value = armv8a_host_read(data, 8U);
		return STD_E_OK;
	}
	if ((bus_get_data32(core->core_id, address, &low) != STD_E_OK)
		|| (bus_get_data32(core->core_id, address + 4U, &high) != STD_E_OK)) {
		return STD_E_SEGV;
	}
	*value = ((uint64)high << 32U) | low;
	return STD_E_OK;
}

/* One access of 1, 2 or 4 bytes on the bus */
static Std_ReturnType bus_read(TargetCoreType *core, uint64 physical, uint32 size, uint32 *value)
{
	uint8 data8 = 0U;
	uint16 data16 = 0U;
	Std_ReturnType err;

	core->device_accessed = TRUE;
	switch (size) {
	case 1U:
		err = bus_get_data8(core->core_id, physical, &data8);
		*value = data8;
		return err;
	case 2U:
		err = bus_get_data16(core->core_id, physical, &data16);
		*value = data16;
		return err;
	default:
		return bus_get_data32(core->core_id, physical, value);
	}
}

static Std_ReturnType bus_write(TargetCoreType *core, uint64 physical, uint32 size, uint32 value)
{
	core->device_accessed = TRUE;
	switch (size) {
	case 1U:
		return bus_put_data8(core->core_id, physical, (uint8)value);
	case 2U:
		return bus_put_data16(core->core_id, physical, (uint16)value);
	default:
		return bus_put_data32(core->core_id, physical, value);
	}
}

/* ------------------------------------------------------------------ */
/* Translation, through the TLB */

/* The tags of the fast way. Writes to code the JIT has blocks from are not for it. */
static void set_tags(Armv8aTlbEntry *entry)
{
	uint64 page = entry->page & ~(uint64)ARMV8A_PAGE_MASK;
	uint64 read = ARMV8A_TLB_READ | ARMV8A_TLB_MEMORY;
	uint64 write = ARMV8A_TLB_WRITE | ARMV8A_TLB_WRITABLE;

	entry->read_tag = ((entry->page & read) == read) ? page : armv8a_tlb_none(page);
	entry->write_tag = armv8a_tlb_none(page);
	if (((entry->page & write) == write) && !a64_jit_has_code(entry->physical)) {
		entry->write_tag = page;
	}
}

static uint64 flag_when(std_bool condition, uint64 flag)
{
	return condition ? flag : 0U;
}

static void fill(TargetCoreType *core, uint32 el, uint64 address, const A64TranslationType *translation, Armv8aTlbEntry *entry)
{
	uint32 allowed = (el == 0U) ? translation->allowed_el0 : translation->allowed_high;
	uint64 page = address & ~(uint64)ARMV8A_PAGE_MASK;
	std_bool writable = FALSE;
	const uint8 *data;

	entry->execute_tag = ((allowed & A64_ALLOWED(A64Permission_EXECUTE)) != 0U) ? page : armv8a_tlb_none(page);
	entry->physical = translation->address & ~(uint64)ARMV8A_PAGE_MASK;
	entry->mask = translation->mask;
	data = host_memory(core, translation->address, entry->physical, ARMV8A_PAGE_SIZE, &writable);
	entry->host = (uint64)(uintptr_t)data - page;
	entry->page = page | ARMV8A_TLB_VALID;
	entry->page |= flag_when((allowed & A64_ALLOWED(A64Permission_READ)) != 0U, ARMV8A_TLB_READ);
	entry->page |= flag_when((allowed & A64_ALLOWED(A64Permission_WRITE)) != 0U, ARMV8A_TLB_WRITE);
	entry->page |= flag_when(data != NULL, ARMV8A_TLB_MEMORY);
	entry->page |= flag_when((data != NULL) && writable, ARMV8A_TLB_WRITABLE);
	entry->page |= flag_when(!translation->disabled && a64_is_device_memory(translation), ARMV8A_TLB_DEVICE);
	if (!translation->global) {
		entry->page |= ARMV8A_TLB_NOT_GLOBAL;
		core->tlb_not_global = TRUE;
	}
	set_tags(entry);
}

/* Whether the entry is of the address's page and allows to access it this way */
static std_bool allows(const Armv8aTlbEntry *entry, uint64 address, A64PermissionType permission)
{
	uint64 flag = (permission == A64Permission_READ) ? ARMV8A_TLB_READ : ARMV8A_TLB_WRITE;
	uint64 page = address & ~(uint64)ARMV8A_PAGE_MASK;

	if (permission == A64Permission_EXECUTE) {
		return entry->execute_tag == page;
	}
	return ((entry->page & flag) != 0U) && ((entry->page & ~(uint64)ARMV8A_PAGE_MASK) == page);
}

/* The entry that allows the access; A64_FSC_NONE, or the fault */
static uint32 look_up(TargetCoreType *core, uint32 el, uint64 address, A64PermissionType permission, Armv8aTlbEntry **found)
{
	Armv8aTlbEntry *entry = armv8a_tlb_entry(core, el, address);
	A64TranslationType translation;
	uint32 fault;

	*found = entry;
	if (allows(entry, address, permission)) {
		return A64_FSC_NONE;
	}
	a64_translate(core, el, address, &translation);
	fault = a64_access_fault(&translation, el, permission);
	if (fault == A64_FSC_NONE) {
		fill(core, el, address, &translation, entry);
	}
	return fault;
}

/* ------------------------------------------------------------------ */
/* Data accesses */

/* A part of an access that lies in one page */
typedef struct {
	uint64 address;
	uint32 size;
	uint8 *data;		/* NULL: on the bus */
	uint64 physical;
} PartType;

#define SCTLR_A 0x2U

/*
 * The checks of an access, in the architecture's order: alignment, the
 * translation of each page, the alignment Device memory needs. Both pages
 * are checked before the first is accessed.
 */
static inline __attribute__((always_inline)) Std_ReturnType prepare(TargetCoreType *core, uint64 address, uint32 size,
	A64AccessType type, std_bool write, PartType parts[2], uint32 *count, uint64 address_mask)
{
	uint32 el = armv8a_access_level(core, type);
	uint64 sctlr = core->reg.system[(core->reg.pstate.el == 2U) ? A64_SYSREG_SCTLR_EL2 : A64_SYSREG_SCTLR_EL1];
	std_bool aligned = (address & (size - 1U)) == 0U;
	uint32 left = ARMV8A_PAGE_SIZE - (uint32)(address & ARMV8A_PAGE_MASK);
	Armv8aTlbEntry *entry;
	uint32 fault;
	uint32 i;

	if (!aligned && ((type == A64AccessType_ORDERED) || (type == A64AccessType_EXCLUSIVE) || ((sctlr & SCTLR_A) != 0U))) {
		return a64_data_abort(core, address, A64_FSC_ALIGNMENT, write);
	}
	parts[0].address = address;
	parts[0].size = (size < left) ? size : left;
	parts[1].address = (address + left) & address_mask;
	parts[1].size = size - parts[0].size;
	*count = (parts[1].size == 0U) ? 1U : 2U;
	for (i = 0U; i < *count; i++) {
		fault = look_up(core, el, parts[i].address, write ? A64Permission_WRITE : A64Permission_READ, &entry);
		if (fault != A64_FSC_NONE) {
			return a64_data_abort(core, parts[i].address, fault, write);
		}
		if (!aligned && ((entry->page & ARMV8A_TLB_DEVICE) != 0U)) {
			return a64_data_abort(core, parts[i].address, A64_FSC_ALIGNMENT, write);
		}
		if (write) {
			set_tags(entry);	/* the blocks may be gone */
		}
		parts[i].physical = entry->physical + (parts[i].address & ARMV8A_PAGE_MASK);
		parts[i].data = NULL;
		if (write && armv8a_is_parallel(core) && a64_jit_has_code(parts[i].physical)) {
			return ARMV8A_E_ORDER;	/* other cores' blocks may have to go */
		}
		if ((entry->page & (write ? ARMV8A_TLB_WRITABLE : ARMV8A_TLB_MEMORY)) != 0U) {
			parts[i].data = (uint8 *)(uintptr_t)(parts[i].address + entry->host);
		}
		else if (!armv8a_in_order(core)) {
			if (write && (type == A64AccessType_EXCLUSIVE)) {
				core->exclusive.valid = TRUE;	/* the store-exclusive has passed, and will again */
			}
			return ARMV8A_E_ORDER;
		}
	}
	return STD_E_OK;
}

/* STREX must check the current write mapping before using the saved reservation. */
Std_ReturnType armv8a_exclusive_destination(TargetCoreType *core, uint32 address, uint32 size, uint8 **host)
{
	PartType parts[2];
	uint32 count;
	Std_ReturnType err;

	*host = armv8a_memory_pointer(core, address, size, A64AccessType_EXCLUSIVE, TRUE);
	if (*host != NULL) {
		return STD_E_OK;
	}
	err = prepare(core, address, size, A64AccessType_EXCLUSIVE, TRUE, parts, &count, UINT64_MAX);
	if (err == STD_E_OK) {
		*host = parts[0].data;
	}
	return err;
}

/* What the bus does at once: the whole access when it is aligned (64 bits as two words), bytes when it is not */
static uint32 bus_unit(uint64 address, uint32 size, uint32 part_size)
{
	if ((part_size != size) || ((address & (size - 1U)) != 0U)) {
		return 1U;
	}
	return (size == 8U) ? 4U : size;
}

/* Where there is no memory or device, the access is a synchronous External abort. */
static inline __attribute__((always_inline)) Std_ReturnType read_parts(TargetCoreType *core, uint64 address, uint32 size, PartType parts[2],
	uint32 count, uint64 *value)
{
	uint64 result = 0U;
	uint32 done = 0U;
	uint32 unit;
	uint32 data;
	uint32 i;
	uint32 k;

	if ((count == 1U) && (parts[0].data != NULL)) {
		*value = armv8a_host_read(parts[0].data, size);
		return STD_E_OK;
	}
	for (i = 0U; i < count; i++) {
		unit = (parts[i].data != NULL) ? 1U : bus_unit(address, size, parts[i].size);
		for (k = 0U; k < parts[i].size; k += unit) {
			if (parts[i].data != NULL) {
				data = parts[i].data[k];
			}
			else if (bus_read(core, parts[i].physical + k, unit, &data) != STD_E_OK) {
				return a64_data_abort(core, parts[i].address + k, A64_FSC_EXTERNAL, FALSE);
			}
			result |= (uint64)data << (8U * done);
			done += unit;
		}
	}
	*value = result;
	return STD_E_OK;
}

Std_ReturnType armv8a_memory_read_slow(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value)
{
	PartType parts[2];
	uint32 count;
	Std_ReturnType err = prepare(core, address, size, type, FALSE, parts, &count, UINT64_MAX);

	if (err != STD_E_OK) {
		return err;
	}
	return read_parts(core, address, size, parts, count, value);
}

static inline __attribute__((always_inline)) Std_ReturnType write_parts(TargetCoreType *core, uint64 address, uint32 size, PartType parts[2],
	uint32 count, uint64 value)
{
	uint32 done = 0U;
	uint32 unit;
	uint32 i;
	uint32 k;

	for (i = 0U; i < count; i++) {
		a64_jit_memory_written(parts[i].physical, parts[i].size);
	}
	if ((count == 1U) && (parts[0].data != NULL)) {
		armv8a_host_write(parts[0].data, size, value);
		return STD_E_OK;
	}
	for (i = 0U; i < count; i++) {
		unit = (parts[i].data != NULL) ? 1U : bus_unit(address, size, parts[i].size);
		for (k = 0U; k < parts[i].size; k += unit) {
			if (parts[i].data != NULL) {
				parts[i].data[k] = (uint8)(value >> (8U * done));
			}
			else if (bus_write(core, parts[i].physical + k, unit, (uint32)(value >> (8U * done))) != STD_E_OK) {
				return a64_data_abort(core, parts[i].address + k, A64_FSC_EXTERNAL, TRUE);
			}
			done += unit;
		}
	}
	return STD_E_OK;
}

Std_ReturnType armv8a_memory_write_slow(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value)
{
	PartType parts[2];
	uint32 count;
	Std_ReturnType err = prepare(core, address, size, type, TRUE, parts, &count, UINT64_MAX);

	if (err != STD_E_OK) {
		return err;
	}
	return write_parts(core, address, size, parts, count, value);
}

/* Signed comparisons use the sign bit of the memory operand. */
static uint64 atomic_result(A64MemAtomicOp op, uint32 size, uint64 old, uint64 operand)
{
	uint64 sign = 1ULL << (size * 8U - 1U);

	switch (op) {
	case A64MemAtomic_ADD:
		return old + operand;
	case A64MemAtomic_CLR:
		return old & ~operand;
	case A64MemAtomic_EOR:
		return old ^ operand;
	case A64MemAtomic_SET:
		return old | operand;
	case A64MemAtomic_SMAX:
		return ((old ^ sign) > (operand ^ sign)) ? old : operand;
	case A64MemAtomic_SMIN:
		return ((old ^ sign) < (operand ^ sign)) ? old : operand;
	case A64MemAtomic_UMAX:
		return (old > operand) ? old : operand;
	case A64MemAtomic_UMIN:
		return (old < operand) ? old : operand;
	default:	/* SWP or a successful CAS */
		return operand;
	}
}

/* Two loads may see different writes. Even a failed CASP must confirm
 * the pair it returns, by swapping it for itself. */
static void atomic_pair(uint8 *host, const uint64 operand[2], const uint64 expected[2], uint64 old[2])
{
	const uint64 *value;

	do {
		old[0] = armv8a_atomic_load(host, 8U);
		old[1] = armv8a_atomic_load(host + 8U, 8U);
		value = ((old[0] == expected[0]) && (old[1] == expected[1])) ? operand : old;
	} while (!compare_and_swap_16(host, old, value));
}

static void atomic_word(uint8 *host, uint32 size, A64MemAtomicOp op, uint64 operand, uint64 expected, uint64 *old)
{
	uint64 value;

	do {
		*old = armv8a_atomic_load(host, size);
		if ((op == A64MemAtomic_CAS) && (*old != expected)) {
			return;
		}
		value = atomic_result(op, size, *old, operand);
	} while (!armv8a_compare_and_swap(host, size, *old, value));
}

static Std_ReturnType parallel_atomic(TargetCoreType *core, uint64 address, uint32 size, A64MemAtomicOp op,
	const uint64 operand[2], const uint64 expected[2], uint64 old[2])
{
	uint8 *host = armv8a_memory_pointer(core, address, size, A64AccessType_NORMAL, FALSE);

	if ((host == NULL) || (host != armv8a_memory_pointer(core, address, size, A64AccessType_NORMAL, TRUE))
		|| ((size == 16U) && (HAS_SWAP_16 == 0))) {
		return ARMV8A_E_ORDER;
	}
	if (size == 16U) {
		atomic_pair(host, operand, expected, old);
	}
	else {
		old[1] = 0U;
		atomic_word(host, size, op, operand[0], expected[0], &old[0]);
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	return STD_E_OK;
}

/* An aligned atomic access fits in one page. Check both permissions even
 * for a compare that fails, before reading the data or calling the bus. */
static Std_ReturnType atomic_prepare(TargetCoreType *core, uint64 address, uint32 size, PartType *part, std_bool *writable)
{
	uint32 el = core->reg.pstate.el;
	Armv8aTlbEntry *entry;
	uint32 fault;

	fault = look_up(core, el, address, A64Permission_READ, &entry);
	if (fault != A64_FSC_NONE) {
		return a64_data_abort(core, address, fault, FALSE);
	}
	fault = look_up(core, el, address, A64Permission_WRITE, &entry);
	if (fault != A64_FSC_NONE) {
		return a64_data_abort(core, address, fault, TRUE);
	}
	set_tags(entry);
	part->physical = entry->physical + (address & ARMV8A_PAGE_MASK);
	if ((entry->page & ARMV8A_TLB_DEVICE) != 0U) {
		return a64_data_abort(core, address, A64_FSC_UNSUPPORTED_ATOMIC, FALSE);
	}
	if ((entry->page & ARMV8A_TLB_MEMORY) != 0U) {
		part->data = (uint8 *)(uintptr_t)(address + entry->host);
		*writable = (entry->page & ARMV8A_TLB_WRITABLE) != 0U;
	}
	else {
		/* A region of RAM or ROM may cover only part of the page. */
		part->data = host_memory(core, part->physical, part->physical, size, writable);
		if (part->data == NULL) {
			return a64_data_abort(core, address, A64_FSC_UNSUPPORTED_ATOMIC, FALSE);
		}
	}
	return STD_E_OK;
}

Std_ReturnType A64MemAtomic(TargetCoreType *core, uint64 address, uint32 size, A64MemAtomicOp op,
	const uint64 operand[2], const uint64 expected[2], uint64 old[2])
{
	PartType part;
	std_bool writable;
	uint32 bytes = (size == 16U) ? 8U : size;
	uint64 value;
	Std_ReturnType err;

	if ((address & (size - 1U)) != 0U) {
		return a64_data_abort(core, address, A64_FSC_ALIGNMENT, FALSE);
	}
	if (armv8a_is_parallel(core)) {
		return parallel_atomic(core, address, size, op, operand, expected, old);
	}
	err = atomic_prepare(core, address, size, &part, &writable);
	if (err != STD_E_OK) {
		return err;
	}
	old[0] = armv8a_host_read(part.data, bytes);
	old[1] = (size == 16U) ? armv8a_host_read(part.data + 8U, 8U) : 0U;
	if ((op == A64MemAtomic_CAS) && ((old[0] != expected[0]) || (old[1] != expected[1]))) {
		return STD_E_OK;
	}
	value = atomic_result(op, bytes, old[0], operand[0]);
	if (!writable) {
		/* As for a normal store to ROM, the bus reports the write fault. */
		err = armv8a_memory_write_slow(core, address, bytes, A64AccessType_NORMAL, value);
		if ((err == STD_E_OK) && (size == 16U)) {
			err = armv8a_memory_write_slow(core, address + 8U, 8U, A64AccessType_NORMAL, operand[1]);
		}
		return err;
	}
	a64_jit_memory_written(part.physical, size);
	armv8a_host_write(part.data, bytes, value);
	if (size == 16U) {
		armv8a_host_write(part.data + 8U, 8U, operand[1]);
	}
	return STD_E_OK;
}

/* An unaligned AArch32 access can wrap from the last page to page zero. */
Std_ReturnType armv8a_user_wrap(TargetCoreType *core, uint32 address, uint32 size, bool write, uint64 *value)
{
	PartType parts[2];
	uint32 count;
	Std_ReturnType err = prepare(core, address, size, A64AccessType_NORMAL, write, parts, &count, UINT32_MAX);

	if (err != STD_E_OK) {
		return err;
	}
	if (write) {
		return write_parts(core, address, size, parts, count, *value);
	}
	return read_parts(core, address, size, parts, count, value);
}

/*
 * DC ZVA: zeros in the block of 64 bytes around the address. A fault has the
 * address given; in Device memory it is an Alignment fault.
 */
Std_ReturnType armv8a_zero_block(TargetCoreType *core, uint64 address)
{
	uint32 el = core->reg.pstate.el;
	uint64 block = address & ~(uint64)(ZVA_SIZE - 1U);
	Armv8aTlbEntry *entry;
	uint32 fault = look_up(core, el, address, A64Permission_WRITE, &entry);
	uint32 offset;
	Std_ReturnType err;

	if ((fault == A64_FSC_NONE) && ((entry->page & ARMV8A_TLB_DEVICE) != 0U)) {
		fault = A64_FSC_ALIGNMENT;
	}
	if (fault != A64_FSC_NONE) {
		return a64_data_abort(core, address, fault, TRUE);
	}
	for (offset = 0U; offset < ZVA_SIZE; offset += 8U) {
		err = armv8a_memory_write(core, block + offset, 8U, A64AccessType_NORMAL, 0U);
		if (err != STD_E_OK) {
			return err;
		}
	}
	return STD_E_OK;
}

/*
 * Caches are not modelled, but maintenance by address needs a translation;
 * DC IVAC, which throws data away, needs to be allowed to write.
 */
Std_ReturnType armv8a_maintain(TargetCoreType *core, uint64 address, std_bool invalidate)
{
	uint32 el = core->reg.pstate.el;
	A64TranslationType translation;
	uint32 fault;

	a64_translate(core, el, address, &translation);
	fault = a64_access_fault(&translation, el, invalidate ? A64Permission_WRITE : A64Permission_MAINTENANCE);
	if (fault != A64_FSC_NONE) {
		return a64_maintenance_abort(core, address, fault);
	}
	return STD_E_OK;
}

/* ------------------------------------------------------------------ */
/* Instructions */

/* The decode cache's page of a physical page; NULL when it is not wholly in memory. */
static Armv8aDecodePage *decode_page(TargetCoreType *core, uint64 physical)
{
	Armv8aDecodePage **slot = &core->decode_pages[(physical >> ARMV8A_PAGE_SHIFT) % ARMV8A_DECODE_DIRECTORY_SIZE];
	Armv8aDecodePage *page = *slot;
	const uint8 *code;
	std_bool writable;

	if ((page != NULL) && (page->base == physical)) {
		return page;
	}
	code = host_memory(core, physical, physical, ARMV8A_PAGE_SIZE, &writable);
	if (code == NULL) {
		return NULL;
	}
	if (page == NULL) {
		page = malloc(sizeof(*page));
		if (page == NULL) {
			return NULL;
		}
		*slot = page;
	}
	else {
		a64_jit_forget_page(core, page);
		free(page->entries32);
	}
	memset(page, 0, sizeof(*page));
	page->base = physical;
	page->code = code;
	return page;
}

static std_bool has_decode_page(const TargetCoreType *core, uint64 physical)
{
	const Armv8aDecodePage *page = core->decode_pages[(physical >> ARMV8A_PAGE_SHIFT) % ARMV8A_DECODE_DIRECTORY_SIZE];

	return (page != NULL) && (page->base == physical);
}

/*
 * An Instruction Abort, unless the pc is the handler of an exception. The
 * processor would take that same exception for ever, so the simulator stops
 * the core.
 */
Std_ReturnType armv8a_fetch_abort(TargetCoreType *core, uint32 fault)
{
	if (core->reg.pc == core->vector) {
		core->fault = "exception whose handler cannot be fetched";
		core->fault_address = core->reg.pc;
		return STD_E_SEGV;
	}
	return a64_instruction_abort(core, fault);
}

static Std_ReturnType fetch_translation(TargetCoreType *core, uint64 address, Armv8aTlbEntry **entry)
{
	uint32 fault = look_up(core, core->reg.pstate.el, address, A64Permission_EXECUTE, entry);

	if (fault == A64_FSC_NONE) {
		return STD_E_OK;
	}
	if (address == core->reg.pc) {
		return armv8a_fetch_abort(core, fault);
	}
	return a64_address_exception(core, A64_EC_INSTRUCTION_ABORT, fault, address);
}

/* The second half of a wide Thumb instruction can have a translation of its own. */
Std_ReturnType armv8a_fetch_aarch32(TargetCoreType *core, uint32 address, uint32 size, uint32 *value)
{
	Armv8aTlbEntry *entry;
	Std_ReturnType err = fetch_translation(core, address, &entry);

	if (err != STD_E_OK) {
		return err;
	}
	if ((entry->page & ARMV8A_TLB_MEMORY) != 0U) {
		*value = (uint32)armv8a_host_read((const uint8 *)(uintptr_t)(address + entry->host), size);
		return STD_E_OK;
	}
	if (!armv8a_in_order(core)) {
		return ARMV8A_E_ORDER;
	}
	*value = 0U;
	err = bus_read(core, entry->physical + (address & ARMV8A_PAGE_MASK), size, value);
	if (err != STD_E_OK) {
		return a64_address_exception(core, A64_EC_INSTRUCTION_ABORT, A64_FSC_EXTERNAL, address);
	}
	return STD_E_OK;
}

Std_ReturnType armv8a_fetch_page(TargetCoreType *core)
{
	uint64 pc = core->reg.pc;
	Armv8aTlbEntry *entry;
	Std_ReturnType err;

	if (((pc & 3U) != 0U) && (core->reg.pstate.mode == 0U)) {	/* aarch32_fetch() has its own rule */
		return a64_pc_alignment_fault(core);
	}
	err = fetch_translation(core, pc, &entry);
	if (err != STD_E_OK) {
		return err;
	}
	if (armv8a_is_parallel(core) && !has_decode_page(core, entry->physical)) {
		return ARMV8A_E_ORDER;	/* other cores look into the directory when they write to memory */
	}
	core->code_physical = entry->physical;
	core->code_page = decode_page(core, entry->physical);
	core->code_address = armv8a_code_address(core);
	return STD_E_OK;
}
