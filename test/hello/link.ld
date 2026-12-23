/* RAM of QEMU's `virt` machine, above the Devicetree QEMU puts at its start */
ENTRY(_start)
SECTIONS
{
	. = 0x40200000;
	.text : { *(.text.entry) *(.text*) *(.rodata*) }
	.data : { *(.data*) }
	.bss : { *(.bss*) *(COMMON) }
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
}
