/* RAM of QEMU's `virt` machine */
ENTRY(_firmware)
PHDRS
{
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(7);
}
SECTIONS
{
	. = 0x40200000;
	.text : { *(.text.entry) *(.text*) } :text
	.rodata : { *(.rodata*) } :text
	/* not 1 MiB after the code: Athrill's TLB has one place for both pages then, and the JIT no turn */
	. = 0x40310000;
	.changing : { *(.changing) } :data
	.data : { *(.data*) } :data
	.bss : { *(.bss*) *(COMMON) } :data
	. = ALIGN(4096);
	__stacks = .;
	. = . + 4 * 0x4000;
}
