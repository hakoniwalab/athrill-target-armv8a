/*
 * void run_probe(struct probe *p)
 *
 * At EL2: returns from an "exception" into p's code with p's PSTATE, stack
 * pointers and x0 to x3, and comes back with the next exception that is
 * taken, wherever to. The code must leave x19 to x30 alone.
 *
 * struct probe: x[4], spsr, pc, sp_el0, sp_el1, sp_el2 (in);
 * el, vector, esr, elr, spsr, far, daif (out, from 72): daif is the handler's
 */
	.section .text.entry, "ax"
	.globl _start
_start:
	ldr	x0, =__stack_top
	mov	sp, x0
	ldr	x0, =vectors_el2
	msr	vbar_el2, x0
	ldr	x0, =vectors_el1
	msr	vbar_el1, x0
	bl	main
	b	.

	.text
	.globl run_probe
run_probe:
	stp	x29, x30, [sp, #-96]!
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]
	mov	x1, sp
	ldr	x2, =saved_sp
	str	x1, [x2]
	mov	x26, x0
	mov	x25, #0
	mrs	x27, hcr_el2
	and	x27, x27, #(1 << 29)	/* HCD: how EL1 comes back */
	ldp	x2, x3, [x26, #32]
	msr	spsr_el2, x2
	msr	elr_el2, x3
	ldp	x2, x3, [x26, #48]
	msr	sp_el0, x2
	msr	sp_el1, x3
	ldr	x2, [x26, #64]
	mov	sp, x2
	ldp	x0, x1, [x26]
	ldp	x2, x3, [x26, #16]
	isb
	eret

	/* x20: the vector's offset, x25: the level it was taken to first */
finish:
	stp	x0, x1, [x26]
	stp	x2, x3, [x26, #16]
	stp	x25, x20, [x26, #72]
	stp	x21, x22, [x26, #88]
	stp	x23, x24, [x26, #104]
	str	x28, [x26, #120]
	msr	spsel, #1
	ldr	x2, =saved_sp
	ldr	x1, [x2]
	mov	sp, x1
	ldp	x19, x20, [sp, #16]
	ldp	x21, x22, [sp, #32]
	ldp	x23, x24, [sp, #48]
	ldp	x25, x26, [sp, #64]
	ldp	x27, x28, [sp, #80]
	ldp	x29, x30, [sp], #96
	ret

taken_to_el2:
	cbnz	x25, 1f
	mov	x25, #2
	mrs	x28, daif
	mov	x20, x19
	mrs	x21, esr_el2
	mrs	x22, elr_el2
	mrs	x23, spsr_el2
	mrs	x24, far_el2
	b	finish
1:	/* the EL1 handler handed over */
	mrs	x21, esr_el1
	mrs	x22, elr_el1
	mrs	x23, spsr_el1
	mrs	x24, far_el1
	b	finish

	/* EL1 hands over at once: its accesses to ESR_EL1 and the like may be trapped. */
	.macro	vector_el1 offset
	.balign	128
	mov	x20, #\offset
	mov	x25, #1
	mrs	x28, daif
	cbnz	x27, 1f
	hvc	#0
1:	smc	#0	/* with HCR_EL2.HCD (and TSC) set */
	b	.
	.endm

	.macro	vector_el2 offset
	.balign	128
	mov	x19, #\offset
	b	taken_to_el2
	.endm

	.balign	2048
vectors_el1:
	.irp	offset, 0x000, 0x080, 0x100, 0x180, 0x200, 0x280, 0x300, 0x380, 0x400, 0x480, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780
	vector_el1 \offset
	.endr
	.balign	2048
vectors_el2:
	.irp	offset, 0x000, 0x080, 0x100, 0x180, 0x200, 0x280, 0x300, 0x380, 0x400, 0x480, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780
	vector_el2 \offset
	.endr

	.bss
	.balign	8
saved_sp:
	.quad	0
