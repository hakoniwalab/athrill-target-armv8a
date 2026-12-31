/* A core's memory, clock and device for tests without a guest ELF. */
#include "cpu_fixture.h"
#include "mpu_ops.h"
#include "cpuemu_ops.h"
#include "interrupt_controller.h"
#include "device_tree.h"
#include <string.h>

uint8 memory[RAM_SIZE] = { 0U };
uint64 test_clock;
int core_num = 1;
uint64 device_writes;
uint64 device_clock;
std_bool aarch32_enabled;
uint32 end_reason;
uint64 window_address;

/* A machine beside others: the process goes on. */
void armv8a_device_tree_end(uint32 reason)
{
	end_reason = reason;
}

/* ------------------------------------------------------------------ */
/* What the processor needs from the simulator */

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
/* The processor of this thread's machine; there is one */
CpuType *athrill_current_cpu(void)
{
	static CpuType cpu;

	return &cpu;
}
#endif

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
void *athrill_current_thread_machine(void)
{
	return NULL;
}

int athrill_machine_is_process(void *machine)
{
	(void)machine;
	return 1;
}
#endif

int cpu_config_get_core_id_num(void)
{
	return core_num;
}

uint64 cpuemu_get_clock(void)
{
	return test_clock;
}

uint32 cpuemu_get_cpu_frequency(void)
{
	return 100U;
}

Std_ReturnType cpuemu_get_devcfg_value(const char *key, uint32 *value)
{
	if (strcmp(key, "DEVICE_CONFIG_ARMV8A_AARCH32_EL0") == 0) {
		*value = aarch32_enabled;
		return STD_E_OK;
	}
	if (strcmp(key, "DEVICE_CONFIG_ARMV8A_JIT") == 0) {
		*value = 1U;
		return STD_E_OK;
	}
	if (strcmp(key, "DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD") == 0) {
		*value = 0U;
		return STD_E_OK;
	}
	return STD_E_INVALID;
}

Std_ReturnType cpuemu_get_devcfg_string(const char *key, char **value)
{
	(void)key;
	(void)value;
	return STD_E_INVALID;
}

int symbol_get_func(char *name, uint32 length, AthrillAddrType *address, uint32 *size)
{
	(void)name;
	(void)length;
	(void)address;
	(void)size;
	return -1;
}

Std_ReturnType mpu_get_memory_window(CoreIdType id, AthrillAddrType address, AthrillAddrType *start,
	AthrillAddrType *size, uint8 **data, std_bool *writable)
{
	(void)id;
	window_address = address;
	if (address >= RAM_SIZE) {
		return STD_E_NOENT;
	}
	*start = 0U;
	*size = RAM_SIZE;
	*data = memory;
	*writable = TRUE;
	return STD_E_OK;
}

/* The timers' interrupts do not reach the core here. */
void armv8a_interrupt_set_timer(CoreIdType core_id, uint32 timer, std_bool asserted)
{
	(void)core_id;
	(void)timer;
	(void)asserted;
}

static Std_ReturnType device_read(AthrillAddrType address, void *data, uint32 size)
{
	uint64 value = test_clock ^ (device_writes << 32U);

	device_clock = test_clock;
	if ((address < DEVICE) || (address >= (DEVICE + DEVICE_SIZE))) {
		return STD_E_SEGV;
	}
	memcpy(data, &value, size);
	return STD_E_OK;
}

static Std_ReturnType device_write(AthrillAddrType address, uint64 data)
{
	device_clock = test_clock;
	if ((address < DEVICE) || (address >= (DEVICE + DEVICE_SIZE))) {
		return STD_E_SEGV;
	}
	device_writes = (device_writes * 31U) + data + test_clock;
	return STD_E_OK;
}

Std_ReturnType mpu_get_data8(CoreIdType id, AthrillAddrType address, uint8 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data8(CoreIdType id, AthrillAddrType address, uint8 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_data16(CoreIdType id, AthrillAddrType address, uint16 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data16(CoreIdType id, AthrillAddrType address, uint16 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_data32(CoreIdType id, AthrillAddrType address, uint32 *data)
{
	(void)id;
	return device_read(address, data, sizeof(*data));
}

Std_ReturnType mpu_put_data32(CoreIdType id, AthrillAddrType address, uint32 data)
{
	(void)id;
	return device_write(address, data);
}

Std_ReturnType mpu_get_pointer(CoreIdType id, AthrillAddrType address, uint8 **data)
{
	(void)id;
	(void)address;
	(void)data;
	return STD_E_SEGV;
}
