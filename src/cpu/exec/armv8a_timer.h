/*
 * The Generic Timer of a core: the system counter on Athrill's clock, and the
 * timers' interrupts.
 */
#ifndef ATHRILL_ARMV8A_TIMER_H
#define ATHRILL_ARMV8A_TIMER_H

#include "target_cpu.h"

#define ARMV8A_COUNTER_HZ 54000000U	/* the Raspberry Pi 4's; CNTFRQ_EL0 tells it */

/* A register of a timer has a new value: its interrupt may change, and the CPU's batch ends. */
void armv8a_timer_changed(TargetCoreType *core);

/*
 * At a device tick: drives the timers' interrupts for the current clock.
 * Returns after how many clocks one of them changes by itself, or
 * DEVICE_CLOCK_MAX_INTERVAL.
 */
uint64 armv8a_timer_tick(TargetCoreType *core);

#endif
