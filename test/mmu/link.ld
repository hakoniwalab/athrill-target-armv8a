/* RAM of QEMU's `virt` machine; from 0x40400000 on the test uses it itself */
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
	.rodata : { *(.rodata*) } :text
	ASSERT(. <= 0x40300000, "text too large")
	. = 0x40300000;
	.data : { *(.data*) } :data
	.bss : { *(.bss*) *(COMMON) } :data
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
	ASSERT(. <= 0x40400000, "data too large")
}
