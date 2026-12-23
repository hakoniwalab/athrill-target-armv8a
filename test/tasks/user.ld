/* A program: code and constants in one part, data in the other (kernel.h) */
ENTRY(_user)
SECTIONS
{
	. = 0x10000;
	_user = .;
	.text : { *(.text.start) *(.text*) *(.rodata*) }
	ASSERT(. <= 0x12000, "code too large")
	. = 0x20000;
	.data : { *(.page) *(.data*) *(.bss*) *(COMMON) }
	ASSERT(. <= 0x23000, "data too large")
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
