/*
 * void run_case(struct state *state, void (*code)(void))
 *
 * Loads the registers from state, calls the code, and stores them back.
 * struct state: x0 to x16, sp, nzcv, fpcr, fpsr, one unused word, v0 to v31.
 * The code is one instruction and ret; x19, x20 and x30 are the runner's.
 */
	.section .text.entry, "ax"
	.arch_extension fp
	.globl _start
_start:
#ifndef LINUX
	ldr	x0, =__stack_top
	mov	sp, x0
	mrs	x0, currentel
	cmp	x0, #8
	b.ne	1f
	msr	cptr_el2, xzr
1:	mov	x0, #(3 << 20)		/* CPACR_EL1.FPEN: no traps */
	msr	cpacr_el1, x0
	isb
	bl	main
	b	.
#else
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

	.macro	all_vectors op
	add	x17, x19, #176
	.irp	n, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30
	vector_pair \op, \n
	.endr
	.endm
	.macro	vector_pair op, n
	vector_pair_ \op, \n, %(\n + 1)
	.endm
	.altmacro
	.macro	vector_pair_ op, n, m
	\op	q\n, q\m, [x17], #32
	.endm

	.text
	.globl run_case
run_case:
	stp	x29, x30, [sp, #-32]!
	stp	x19, x20, [sp, #16]
	mov	x19, x0
	mov	x30, x1
	mov	x20, sp
	all_vectors ldp
	ldp	x0, x1, [x19, #136]	/* sp, nzcv */
	mov	sp, x0
	msr	nzcv, x1
	ldp	x0, x1, [x19, #152]
	msr	fpcr, x0
	msr	fpsr, x1
	ldp	x0, x1, [x19]
	ldp	x2, x3, [x19, #16]
	ldp	x4, x5, [x19, #32]
	ldp	x6, x7, [x19, #48]
	ldp	x8, x9, [x19, #64]
	ldp	x10, x11, [x19, #80]
	ldp	x12, x13, [x19, #96]
	ldp	x14, x15, [x19, #112]
	ldr	x16, [x19, #128]
	blr	x30
	stp	x0, x1, [x19]
	stp	x2, x3, [x19, #16]
	stp	x4, x5, [x19, #32]
	stp	x6, x7, [x19, #48]
	stp	x8, x9, [x19, #64]
	stp	x10, x11, [x19, #80]
	stp	x12, x13, [x19, #96]
	stp	x14, x15, [x19, #112]
	str	x16, [x19, #128]
	mov	x0, sp
	mrs	x1, nzcv
	stp	x0, x1, [x19, #136]
	mrs	x0, fpcr
	mrs	x1, fpsr
	stp	x0, x1, [x19, #152]
	mov	sp, x20
	all_vectors stp
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret
