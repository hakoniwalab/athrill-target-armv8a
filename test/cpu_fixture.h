#ifndef ATHRILL_ARMV8A_CPU_FIXTURE_H
#define ATHRILL_ARMV8A_CPU_FIXTURE_H

#include "cpu.h"

#define RAM_SIZE 0x10000U
#define DEVICE 0x20000U
#define DEVICE_SIZE 0x1000U

extern uint8 memory[RAM_SIZE];
extern uint64 test_clock;
extern int core_num;
extern uint64 device_writes;
extern uint64 device_clock;
extern std_bool aarch32_enabled;
extern uint32 end_reason;
extern uint64 window_address;	/* where the core last looked for memory */

#endif
