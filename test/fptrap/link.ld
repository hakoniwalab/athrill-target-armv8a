/* RAM of QEMU's `virt` machine */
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
	.cases : { *(.cases) } :text
	.rodata : { *(.rodata*) } :text
	. = 0x40400000;
	.data : { *(.data*) } :data
	.bss : { *(.bss*) *(COMMON) } :data
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
}
