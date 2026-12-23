	/* The first core runs the program; QEMU's raspi3b starts four. */
	.section .text.entry, "ax"
	.globl _start
_start:
	mrs	x0, mpidr_el1
	and	x0, x0, #3
	cbnz	x0, 1f
	ldr	x0, =__stack_top
	mov	sp, x0
	bl	main
1:	b	1b
