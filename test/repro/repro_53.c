/* Issue 53: interrupts that do not fit the board, and limits. SPDX-License-Identifier: MIT */
#include "bcm2837_interrupts.h"
#include "gic.h"
#include "device_host.h"
#include "interrupt_controller.h"
#include "mmio_region.h"
#include "arm_common/arm_gicv2.h"
#include "armv8a_system.h"
#include "cpu.h"
#include "cpu_config_ops.h"
#include "cpuemu_ops.h"
#include "mpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define TEST_CHECK(x) do { if (!(x)) { printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
#include "repro.h"

#define LOCAL 0x40000000U
#define DEVICES 0x3F00B200U
#define GICD 0xFF841000U
#define GICC 0xFF842000U

CpuType virtual_cpu;
MpuAddressMapType mpu_address_map;

void armv8a_interrupts_changed(TargetCoreType *core) { core->interrupts = (core->interrupt_lines != 0U); }
int cpu_config_get_core_id_num(void) { return 2; }

/* Every key is a setting of digits only. */
Std_ReturnType cpuemu_get_devcfg_value(const char *key, uint32 *value)
{
	*value = (uint32)atoi(strrchr(key, '_') + 1);
	return STD_E_OK;
}
Std_ReturnType cpuemu_get_devcfg_string(const char *key, char **value)
{
	(void)key; (void)value;
	return STD_E_NOENT;
}

static const Armv8aMmioRegion *region(uint64 start)
{
	uint32 i;

	for (i = 0U; i < ARMV8A_REGIONS_MAX; i++) {
		const Armv8aMmioRegion *r = &virtual_cpu.target_state.device.regions[i];

		if ((r->ops != NULL) && (mpu_address_map.dynamic_map[r->map_index].start == start)) {
			return r;
		}
	}
	TEST_CHECK(0);
	return NULL;
}
static uint32 rd(uint64 base, CoreIdType core, uint32 offset)
{
	uint32 value = 0U;

	TEST_CHECK(region(base)->ops->read(region(base)->instance, core, offset, 4U, &value) == STD_E_OK);
	return value;
}
static void wr(uint64 base, CoreIdType core, uint32 offset, uint32 value)
{
	TEST_CHECK(region(base)->ops->write(region(base)->instance, core, offset, 4U, value) == STD_E_OK);
}

static sint32 resolve(uint32 count, uint32 a, uint32 b, AthrillDeviceIrqLine *line)
{
	AthrillDeviceSpecifier spec = {0};

	spec.cell_count = count;
	spec.cells[0] = a;
	spec.cells[1] = b;
	line->value = 0U;
	return armv8a_host_irq_resolve(&virtual_cpu.target_state.device, &spec, line);
}

/* interrupts = <0 n 4> on the board with the BCM2837's controller */
static int bcm_three_cells(uint32 number)
{
	AthrillDeviceIrqLine line;
	uint32 before[3];
	uint32 after[3];

	virtual_cpu.core_id_num = 4;
	TEST_CHECK(armv8a_bcm2837_attach(LOCAL, DEVICES) == STD_E_OK);
	if (resolve(3U, 0U, number, &line) != 0) {
		return repro_result(0, "<0 %u 4> is refused", number);
	}
	before[0] = rd(DEVICES, 0, 0x18U); before[1] = rd(DEVICES, 0, 0x10U); before[2] = rd(DEVICES, 0, 0x14U);
	printf("REPRO accepted: <0 %u 4> is the line %u of %u\n", number, (uint32)line.value, BCM2837_LINES);
	(void)fflush(stdout);
	TEST_CHECK(armv8a_host_irq_set(NULL, line, TRUE) == 0);
	after[0] = rd(DEVICES, 0, 0x18U); after[1] = rd(DEVICES, 0, 0x10U); after[2] = rd(DEVICES, 0, 0x14U);
	return repro_result(1, "line %u: the enable registers go from 0x%x 0x%x 0x%x to 0x%x 0x%x 0x%x", (uint32)line.value,
		before[0], before[1], before[2], after[0], after[1], after[2]);
}
static int bcm_64(void) { return bcm_three_cells(64U); }
static int bcm_192(void) { return bcm_three_cells(192U); }

static void gic(void)
{
	static const Armv8aGicConfig config = { .distributor = GICD, .cpu_interface = GICC, .timers = { 30U, 27U, 26U } };
	CoreIdType i;

	virtual_cpu.core_id_num = 2;
	TEST_CHECK(armv8a_gic_attach(&config) == STD_E_OK);
	wr(GICD, 0, GICD_CTLR, 1U);
	for (i = 0; i < 2; i++) {
		wr(GICC, i, GICC_PMR, 0xFFU);
		wr(GICC, i, GICC_CTLR, 1U);
	}
}

/* interrupts = <0 5> on the board with the GIC */
static int gic_sgi(void)
{
	AthrillDeviceIrqLine line;

	gic();
	if (resolve(2U, 0U, 5U, &line) != 0) {
		return repro_result(0, "<0 5> is refused");
	}
	TEST_CHECK(armv8a_host_irq_set(NULL, line, TRUE) == 0);
	printf("REPRO accepted: <0 5> is the interrupt %u, IRQ of core 0: %d; now GICC_IAR is read\n", (uint32)line.value,
		virtual_cpu.cores[0].core.interrupt_lines != 0U);
	(void)fflush(stdout);
	repro_limit(3U);
	return repro_result(1, "GICC_IAR gives 0x%x", rd(GICC, 0, GICC_IAR));
}

static int gic_ppi(void)
{
	AthrillDeviceIrqLine line;

	gic();
	if (resolve(2U, 0U, 20U, &line) != 0) {
		return repro_result(0, "<0 20> is refused");
	}
	wr(GICD, 0, GICD_ISENABLER, 1U << 20U);
	wr(GICD, 1, GICD_ISENABLER, 1U << 20U);
	TEST_CHECK(armv8a_host_irq_set(NULL, line, TRUE) == 0);
	return repro_result(1, "<0 20> is the interrupt %u: GICC_IAR of core 0 gives %u, of core 1 %u", (uint32)line.value,
		rd(GICC, 0, GICC_IAR), rd(GICC, 1, GICC_IAR));
}

static int number_settings(void)
{
	uint32 i;

	for (i = 1U; i <= 20U; i++) {
		char key[64];
		const char *value = NULL;

		(void)snprintf(key, sizeof(key), "DEVICE_CONFIG_NUMBER_%u", i);
		if (armv8a_host_value(&virtual_cpu.target_state.device, key, &value) != 0) {
			return repro_result(1, "the setting %u of digits only is not found", i);
		}
		TEST_CHECK((uint32)atoi(value) == i);
	}
	return repro_result(0, "20 settings are found");
}

/* What a reset of the devices does with their registers */
static int map_grows(void)
{
	static const Armv8aMmioOps ops = { 0 };
	uint32 first;
	uint32 i;

	armv8a_mmio_unregister(armv8a_mmio_register(0x1000U, 0x100U, &ops, NULL));
	first = mpu_address_map.dynamic_map_num;
	for (i = 0U; i < 1000U; i++) {
		armv8a_mmio_unregister(armv8a_mmio_register(0x1000U, 0x100U, &ops, NULL));
	}
	return repro_result(mpu_address_map.dynamic_map_num != first, "dynamic_map has %u entries after the first time and %u after 1000 more",
		first, mpu_address_map.dynamic_map_num);
}

static const ReproCase cases[] = {
	{ "bcm-three-cells-64", bcm_64 }, { "bcm-three-cells-192", bcm_192 }, { "gic-two-cells-sgi", gic_sgi },
	{ "gic-two-cells-ppi", gic_ppi }, { "number-settings", number_settings }, { "map-grows", map_grows }
};
REPRO_MAIN(cases)
