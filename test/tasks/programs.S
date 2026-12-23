/* The two programs, linked on their own for the same addresses (user.ld) */
	.macro	image name, file
	.balign	16
	.globl	\name
\name:
	.incbin	"\file"
	.globl	\name\()_end
\name\()_end:
	.endm

	.section .rodata, "a"
	image	program_a_code, a_code.bin
	image	program_a_data, a_data.bin
	image	program_b_code, b_code.bin
	image	program_b_data, b_data.bin
