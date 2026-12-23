#include "concrete_executor/target/dbg_target_cpu.h"
#include "cpu.h"
#include <stdio.h>

void dbg_target_print_cpu(uint32 id)
{
	const TargetCoreType *core = &virtual_cpu.cores[id].core;
	uint32 i;

	printf("***CPU<%u> AArch64***\n", id);
	printf("PC  0x%016llx SP  0x%016llx N=%u Z=%u C=%u V=%u\n", core->reg.pc, core->reg.sp, core->reg.flags.n,
		core->reg.flags.z, core->reg.flags.c, core->reg.flags.v);
	for (i = 0U; i < 31U; i++) {
		printf("x%-2u 0x%016llx%c", i, core->reg.x[i], ((i % 4U) == 3U) ? '\n' : ' ');
	}
	printf("\n");
}

void cpu_debug_print_mpu_status(uint32 id)
{
	(void)id;
}
