/* A stack for each core at EL2, then order_main(core), and vectors for the pages that come and go. */
	.equ	STACK_SHIFT, 14
	.equ	EC_SVC, 0x15
	.equ	EC_DATA_ABORT_SAME_EL, 0x25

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
	adr	x1, vectors
	msr	vbar_el2, x1
	isb
	b	order_main

	/* SVC: only there and back. A page without a translation is about to get one: the access is made again. */
	.balign	2048
vectors:
	.space	0x200
	msr	tpidr_el2, x0
	mrs	x0, esr_el2
	lsr	x0, x0, #26
	cmp	x0, #EC_SVC
	b.eq	1f
	cmp	x0, #EC_DATA_ABORT_SAME_EL
	b.ne	unexpected
1:	mrs	x0, tpidr_el2
	eret
	.balign	2048
unexpected:
	mrs	x0, esr_el2
	mrs	x1, elr_el2
	mrs	x2, far_el2
	b	unexpected_exception

	/*
	 * The code that changes: one branch, alone in its page, and where it may lead.
	 * So there is no other code in the page while a core translates the branch.
	 */
	.section .changing, "awx"
	.balign	4096
	.globl	changing_function
changing_function:
	b	1f
	.balign	4096
1:	.set	number, 0
	.rept	64
	mov	w0, #number
	ret
	.set	number, number + 1
	.endr
	.balign	4096
