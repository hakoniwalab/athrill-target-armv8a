/*
 * The core's data accesses. An address is looked up in the TLB; an entry
 * leads straight to the host's memory of a page of ROM or RAM. Everything
 * else (no entry, a device, an access that is not aligned) is in
 * armv8a_memory.c.
 */
#ifndef ATHRILL_ARMV8A_MEMORY_H
#define ATHRILL_ARMV8A_MEMORY_H

#include "target_cpu.h"
#include <stdint.h>
#include <string.h>

Std_ReturnType armv8a_memory_read_slow(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value);
Std_ReturnType armv8a_memory_write_slow(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value);
Std_ReturnType A64MemAtomic(TargetCoreType *core, uint64 address, uint32 size, A64MemAtomicOp op,
	const uint64 operand[2], const uint64 expected[2], uint64 old[2]);

/* A descriptor of a translation table (athrill-arm-common's walk) */
Std_ReturnType A64PhysicalRead64(TargetCoreType *core, uint64 address, uint64 *value);

/*
 * The page of the pc: sets core->code_page, or core->code_physical when the
 * decode cache cannot hold the page. An error: an exception was taken, or
 * the core stops.
 */
Std_ReturnType armv8a_fetch_page(TargetCoreType *core);
Std_ReturnType armv8a_fetch_aarch32(TargetCoreType *core, uint32 address, uint32 size, uint32 *value);
Std_ReturnType armv8a_user_wrap(TargetCoreType *core, uint32 address, uint32 size, bool write, uint64 *value);
Std_ReturnType armv8a_user_write(TargetCoreType *core, uint32 address, uint32 size, uint64 value);
Std_ReturnType armv8a_exclusive_destination(TargetCoreType *core, uint32 address, uint32 size, uint8 **host);

/* An Instruction Abort at the pc */
Std_ReturnType armv8a_fetch_abort(TargetCoreType *core, uint32 fault);

/* DC ZVA */
Std_ReturnType armv8a_zero_block(TargetCoreType *core, uint64 address);

/* The faults of cache maintenance by address */
Std_ReturnType armv8a_maintain(TargetCoreType *core, uint64 address, std_bool invalidate);

/* The level whose permissions an access has */
static inline uint32 armv8a_access_level(const TargetCoreType *core, A64AccessType type)
{
	uint32 el = core->reg.pstate.el;

	return ((type == A64AccessType_UNPRIV) && (el == 1U)) ? 0U : el;
}

static inline Armv8aTlbEntry *armv8a_tlb_entry(TargetCoreType *core, uint32 el, uint64 address)
{
	return &core->tlb[el][(address >> ARMV8A_PAGE_SHIFT) % ARMV8A_TLB_ENTRIES];
}

/* The host address of an aligned access to ROM or RAM the TLB knows; NULL: the slow way */
static inline uint8 *armv8a_memory_pointer(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, std_bool write)
{
	Armv8aTlbEntry *entry = armv8a_tlb_entry(core, armv8a_access_level(core, type), address);
	uint64 page = address & (~(uint64)ARMV8A_PAGE_MASK | (size - 1U));	/* never a tag when it is not aligned */

	if ((write ? entry->write_tag : entry->read_tag) != page) {
		return NULL;
	}
	return (uint8 *)(uintptr_t)(address + entry->host);
}

/* Little endian, as the hosts. Each size is its own copy: one host load. */
static inline uint64 armv8a_host_read(const uint8 *data, uint32 size)
{
	uint16 value16;
	uint32 value32;
	uint64 value64;

	switch (size) {
	case 1U:
		return *data;
	case 2U:
		memcpy(&value16, data, 2U);
		return value16;
	case 4U:
		memcpy(&value32, data, 4U);
		return value32;
	default:
		memcpy(&value64, data, 8U);
		return value64;
	}
}

static inline void armv8a_host_write(uint8 *data, uint32 size, uint64 value)
{
	uint16 value16 = (uint16)value;
	uint32 value32 = (uint32)value;

	switch (size) {
	case 1U:
		*data = (uint8)value;
		break;
	case 2U:
		memcpy(data, &value16, 2U);
		break;
	case 4U:
		memcpy(data, &value32, 4U);
		break;
	default:
		memcpy(data, &value, 8U);
		break;
	}
}

static inline Std_ReturnType armv8a_memory_read(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 *value)
{
	const uint8 *data = armv8a_memory_pointer(core, address, size, type, FALSE);

	if (data == NULL) {
		return armv8a_memory_read_slow(core, address, size, type, value);
	}
	*value = armv8a_host_read(data, size);
	return STD_E_OK;
}

static inline Std_ReturnType armv8a_memory_write(TargetCoreType *core, uint64 address, uint32 size, A64AccessType type, uint64 value)
{
	uint8 *data = armv8a_memory_pointer(core, address, size, type, TRUE);

	if (data == NULL) {
		return armv8a_memory_write_slow(core, address, size, type, value);
	}
	armv8a_host_write(data, size, value);
	return STD_E_OK;
}

#endif
