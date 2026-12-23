/* The kernel is linked for the upper half and loaded at 0x40200000. */
OFFSET = 0xFFFFFF8000000000;
ENTRY(_physical_start)
PHDRS
{
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
}
SECTIONS
{
	. = OFFSET + 0x40200000;
	.text : AT(ADDR(.text) - OFFSET) { *(.text.entry) *(.text.start) *(.text*) } :text
	.rodata : AT(ADDR(.rodata) - OFFSET) { *(.rodata*) } :text
	_physical_start = _firmware - OFFSET;
	. = ALIGN(0x10000);
	.data : AT(ADDR(.data) - OFFSET) { *(.data*) } :data
	.bss : AT(ADDR(.bss) - OFFSET) { *(.bss*) *(COMMON) } :data
	. = ALIGN(16) + 0x4000;
	__stack_top = .;
	ASSERT(. <= OFFSET + 0x40400000, "too large")
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
