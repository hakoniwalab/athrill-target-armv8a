/*
 * void run_stub(uint64_t registers[18], stub)
 *
 * Loads x0 to x16 and the flags (registers[17]) from registers, calls the
 * stub, and stores them back.
 */
	.section .text.entry, "ax"
#ifndef LINUX
	.globl _start
_start:
	ldr	x0, =__stack_top
	mov	sp, x0
	bl	main
	b	.
#else
	.globl _start
_start:
	bl	main
	mov	x0, #0
	mov	x8, #93		/* exit */
	svc	#0
	.globl linux_write
linux_write:
	mov	x2, x1
	mov	x1, x0
	mov	x0, #1
	mov	x8, #64		/* write */
	svc	#0
	ret
#endif

	.text
	.globl run_stub
run_stub:
	stp	x29, x30, [sp, #-32]!
	stp	x19, x20, [sp, #16]
	mov	x19, x0
	mov	x20, x1
	ldr	x0, [x19, #136]
	msr	nzcv, x0
	ldp	x0, x1, [x19]
	ldp	x2, x3, [x19, #16]
	ldp	x4, x5, [x19, #32]
	ldp	x6, x7, [x19, #48]
	ldp	x8, x9, [x19, #64]
	ldp	x10, x11, [x19, #80]
	ldp	x12, x13, [x19, #96]
	ldp	x14, x15, [x19, #112]
	ldr	x16, [x19, #128]
	blr	x20
	stp	x0, x1, [x19]
	stp	x2, x3, [x19, #16]
	stp	x4, x5, [x19, #32]
	stp	x6, x7, [x19, #48]
	stp	x8, x9, [x19, #64]
	stp	x10, x11, [x19, #80]
	stp	x12, x13, [x19, #96]
	stp	x14, x15, [x19, #112]
	str	x16, [x19, #128]
	mrs	x0, nzcv
	str	x0, [x19, #136]
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret
