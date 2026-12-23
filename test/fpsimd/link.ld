/*
 * The same addresses for the cases and their memory in both builds: the
 * bare-metal one (RAM of QEMU's `virt` machine) and the Linux one.
 */
ENTRY(_start)
PHDRS
{
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
}
SECTIONS
{
	. = 0x40200000;
	.text : { *(.text.entry) *(.text*) } :text
	. = 0x40210000;
	.cases : { *(.cases) } :text
	.rodata : { *(.rodata*) } :text
	. = 0x40700000;
	.test_memory : { *(.test_memory) } :data
	.data : { *(.data*) } :data
	.bss : { *(.bss*) *(COMMON) } :data
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
}
