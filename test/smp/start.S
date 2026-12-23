/*
 * Every core comes here at EL2, as the Raspberry Pi 4's firmware releases
 * them all at one address: a stack for each, then smp_main(core).
 */
	.equ	STACK_SHIFT, 14

	.text
	.globl	_start
_start:
	mrs	x0, mpidr_el1
	and	x0, x0, #0xff
	adrp	x1, __stacks
	add	x1, x1, :lo12:__stacks
	add	x2, x0, #1
	add	x1, x1, x2, lsl #STACK_SHIFT
	mov	sp, x1
	b	smp_main

	/* The code that changes: each function in a page of its own */
	.section .changing, "awx"
	.balign	4096
	.globl	changing_function
changing_function:
	mov	w0, #1
	ret
	.balign	4096
	.globl	written_function
written_function:
	mov	w0, #1
	ret
	.balign	4096
