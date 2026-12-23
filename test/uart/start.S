	/* Behind the interrupt test's _firmware: a stack, then the program */
	.text
	.globl _start
_start:
	ldr	x0, =__stack_top
	mov	sp, x0
	bl	main
1:	b	1b
