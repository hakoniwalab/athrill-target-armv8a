#include "kernel.h"
	.section .text.start, "ax"
	mov	x1, v31.d[0]
	bl	main			/* (the run, v31 at the start) */
	mov	x8, #SYS_EXIT
	svc	#0

	.text
	.globl check_registers
check_registers:
	stp	x29, x30, [sp, #-176]!
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]
	str	x0, [sp, #96]
	stp	d8, d9, [sp, #112]
	stp	d10, d11, [sp, #128]
	stp	d12, d13, [sp, #144]
	stp	d14, d15, [sp, #160]
	msr	tpidr_el0, x0
	mov	x30, x0
	and	x0, x30, #0x07c00000	/* AHP, DN, FZ, RMode */
	msr	fpcr, x0
	and	x0, x30, #0x1f
	msr	fpsr, x0
	.irp	n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	add	x0, x30, #\n
	fmov	d\n, x0
	mvn	x0, x0
	mov	v\n\().d[1], x0
	.endr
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
	.irp	n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fmov	x0, d\n
	add	x1, x30, #\n
	cmp	x0, x1
	b.ne	2f
	mov	x0, v\n\().d[1]
	mvn	x1, x1
	cmp	x0, x1
	b.ne	2f
	.endr
	mrs	x0, fpcr
	and	x1, x30, #0x07c00000
	cmp	x0, x1
	b.ne	2f
	mrs	x0, fpsr
	and	x1, x30, #0x1f
	cmp	x0, x1
	b.ne	2f
	mrs	x0, tpidr_el0
	subs	x0, x0, x30
	b.eq	3f
2:	mov	x0, #1
3:	msr	fpcr, xzr
	ldp	d8, d9, [sp, #112]
	ldp	d10, d11, [sp, #128]
	ldp	d12, d13, [sp, #144]
	ldp	d14, d15, [sp, #160]
	ldp	x19, x20, [sp, #16]
	ldp	x21, x22, [sp, #32]
	ldp	x23, x24, [sp, #48]
	ldp	x25, x26, [sp, #64]
	ldp	x27, x28, [sp, #80]
	ldp	x29, x30, [sp], #176
	ret
