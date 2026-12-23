/*
 * The GIC-400 between the bus and the cores. A register access comes with the
 * number of its core: the GIC keeps SGIs, PPIs and the CPU interface for each.
 */
#include "gic.h"
#include "arm_common/arm_gicv2.h"
#include "armv8a_system.h"
#include "arm_common/a64_pseudo_interrupt.h"
#include "cpu.h"
#include "cpu_config_ops.h"
#include "device_access.h"
#include "mmio_region.h"

static GicV2Type gic;
static std_bool attached = FALSE;
static Armv8aGicConfig gic_config;

/* The IRQ line of each core follows every change of the GIC. */
static void update_cores(void)
{
	int i;

	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		TargetCoreType *core = &virtual_cpu.cores[i].core;

		core->interrupt_lines = gicv2_irq(&gic, (uint32)i) ? A64_INTERRUPT_IRQ : 0U;
		armv8a_interrupts_changed(core);
	}
}

void armv8a_gic_set_interrupt(uint32 id, std_bool asserted)
{
	if (attached && (armv8a_gic_is_asserted(id) != asserted)) {
		gicv2_set_line(&gic, 0U, id, asserted);
		update_cores();
	}
}

std_bool armv8a_gic_is_asserted(uint32 id)
{
	return attached && (gicv2_interrupt(&gic, 0U, id)->line != 0U);
}

void armv8a_gic_set_timer(CoreIdType core_id, uint32 timer, std_bool asserted)
{
	if (attached && ((gicv2_interrupt(&gic, core_id, gic_config.timers[timer])->line != 0U) != asserted)) {
		gicv2_set_line(&gic, core_id, gic_config.timers[timer], asserted);
		update_cores();
	}
}

/* Accesses of 1, 2 or 4 bytes; an access of 8 arrives as two. */
static Std_ReturnType distributor_read(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 *value)
{
	(void)instance;
	*value = gicv2_dist_read(&gic, core_id, (uint32)offset, size);
	return STD_E_OK;
}

static Std_ReturnType distributor_write(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 value)
{
	(void)instance;
	gicv2_dist_write(&gic, core_id, (uint32)offset, size, value);
	update_cores();
	return STD_E_OK;
}

/* The CPU interface has words only. */
static Std_ReturnType cpu_interface_read(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 *value)
{
	(void)instance;
	if (size != 4U) {
		return STD_E_SEGV;
	}
	*value = gicv2_cpu_read(&gic, core_id, (uint32)offset);
	update_cores();
	return STD_E_OK;
}

static Std_ReturnType cpu_interface_write(void *instance, CoreIdType core_id, uint64 offset, uint32 size, uint32 value)
{
	(void)instance;
	if (size != 4U) {
		return STD_E_SEGV;
	}
	gicv2_cpu_write(&gic, core_id, (uint32)offset, value);
	update_cores();
	return STD_E_OK;
}

static const Armv8aMmioOps distributor_ops = { distributor_read, distributor_write };
static const Armv8aMmioOps cpu_interface_ops = { cpu_interface_read, cpu_interface_write };

Std_ReturnType armv8a_gic_attach(const Armv8aGicConfig *config)
{
	if (!attached) {
		if ((armv8a_mmio_register(config->distributor, GICV2_DIST_SIZE, &distributor_ops, NULL) < 0)
			|| (armv8a_mmio_register(config->cpu_interface, GICV2_CPU_SIZE, &cpu_interface_ops, NULL) < 0)) {
			return STD_E_INVALID;
		}
	}
	gic_config = *config;
	attached = TRUE;
	gicv2_reset(&gic, (uint32)cpu_config_get_core_id_num());
	update_cores();
	return STD_E_OK;
}
