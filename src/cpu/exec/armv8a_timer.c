/*
 * The Generic Timer. The system counter follows the virtual clock, so that
 * every run counts the same: counter = clock * 54 MHz / CPU frequency.
 * A count is not a whole number of nanoseconds: never go through a time.
 */
#include "armv8a_timer.h"
#include "athrill_clock_rate.h"
#include "arm_common/a64_pseudo_timer.h"
#include "cpu.h"
#include "cpuemu_ops.h"
#include "device_access.h"
#include "gic.h"
#include "std_device_ops.h"

#define FAR_AWAY (1ULL << 48U)	/* counts: more than a month */

static AthrillClockRate cpu_rate(void)
{
	AthrillClockRate rate = { cpuemu_get_cpu_frequency() * ATHRILL_USEC_PER_SECOND };

	return rate;
}

uint64 A64PhysicalCounter(const TargetCoreType *core)
{
	(void)core;
	return athrill_clock_to_units(cpu_rate(), cpuemu_get_clock(), ARMV8A_COUNTER_HZ);
}

static void drive_interrupts(TargetCoreType *core)
{
	uint32 lines = 0U;
	uint32 i;

	for (i = 0U; i < A64Timer_NUM; i++) {
		if (a64_timer_interrupt(core, (A64TimerType)i)) {
			lines |= 1U << i;
		}
	}
	for (i = 0U; i < A64Timer_NUM; i++) {
		if (((lines ^ core->timer_lines) & (1U << i)) != 0U) {
			armv8a_gic_set_timer(core->core_id, i, (lines >> i) & 1U);
		}
	}
	core->timer_lines = lines;
}

void armv8a_timer_changed(TargetCoreType *core)
{
	drive_interrupts(core);
	core->device_accessed = TRUE;
}

/* The clocks until the counter has gone on by that many counts */
static uint64 clocks_until(const TargetCoreType *core, uint64 counts)
{
	uint64 target = A64PhysicalCounter(core) + ((counts < FAR_AWAY) ? counts : FAR_AWAY);

	return athrill_clock_at_units_up(cpu_rate(), target, ARMV8A_COUNTER_HZ) - cpuemu_get_clock();
}

uint64 armv8a_timer_tick(TargetCoreType *core)
{
	uint64 interval = DEVICE_CLOCK_MAX_INTERVAL;
	uint32 i;

	drive_interrupts(core);
	for (i = 0U; i < A64Timer_NUM; i++) {
		uint64 counts = a64_timer_counts_to_change(core, (A64TimerType)i);

		if (counts != 0U) {
			uint64 clocks = clocks_until(core, counts);

			interval = (clocks < interval) ? clocks : interval;
		}
	}
	return interval;
}
