/* RAM of a Raspberry Pi 3, which QEMU's raspi3b is */
ENTRY(_start)
PHDRS
{
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
}
SECTIONS
{
	. = 0x200000;
	.text : { *(.text.entry) *(.text*) } :text
	.rodata : { *(.rodata*) } :text
	. = 0x210000;
	.data : { *(.data*) } :data
	.bss : { *(.bss*) *(COMMON) } :data
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
}
