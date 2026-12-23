#include "kernel.h"
	.section .text.start, "ax"
	bl	main
	mov	x8, #SYS_EXIT
	svc	#0

	.text
	.globl check_registers
check_registers:
	stp	x29, x30, [sp, #-112]!
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]
	str	x0, [sp, #96]
	msr	tpidr_el0, x0
	mov	x30, x0
	mov	x0, x1
	add	x1, x30, #1
	.irp	n, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29
	add	x\n, x30, #\n
	.endr
1:	subs	x0, x0, #1
	b.ne	1b
	ldr	x0, [sp, #96]
	cmp	x30, x0
	b.ne	2f
	.irp	n, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29
	sub	x0, x\n, x30
	cmp	x0, #\n
	b.ne	2f
	.endr
	mrs	x0, tpidr_el0
	subs	x0, x0, x30
	b.eq	3f
2:	mov	x0, #1
3:	ldp	x19, x20, [sp, #16]
	ldp	x21, x22, [sp, #32]
	ldp	x23, x24, [sp, #48]
	ldp	x25, x26, [sp, #64]
	ldp	x27, x28, [sp, #80]
	ldp	x29, x30, [sp], #112
	ret
