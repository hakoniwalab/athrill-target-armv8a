/* The vectors of the nested handlers */
	.text
	/* An IRQ from EL2h to EL2h: on_irq() may let the next one in. */
	.balign	2048
	.globl nesting_vectors
nesting_vectors:
	.irp	offset, 0x000, 0x080, 0x100, 0x180, 0x200
	.balign	128
	mov	x0, #\offset
	b	unexpected_vector
	.endr
	.balign	128				/* 0x280 */
	stp	x29, x30, [sp, #-192]!
	stp	x0, x1, [sp, #16]
	stp	x2, x3, [sp, #32]
	stp	x4, x5, [sp, #48]
	stp	x6, x7, [sp, #64]
	stp	x8, x9, [sp, #80]
	stp	x10, x11, [sp, #96]
	stp	x12, x13, [sp, #112]
	stp	x14, x15, [sp, #128]
	stp	x16, x17, [sp, #144]
	str	x18, [sp, #160]
	mrs	x0, elr_el2
	mrs	x1, spsr_el2
	stp	x0, x1, [sp, #176]
	bl	on_irq
	b	return_from_irq
	.balign	128				/* 0x300 */
	mov	x0, #0x300
	b	unexpected_vector
	.balign	128
	mov	x0, #0x380
	b	unexpected_vector
	.irp	offset, 0x400, 0x480, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780
	.balign	128
	mov	x0, #\offset
	b	unexpected_vector
	.endr

return_from_irq:
	ldp	x0, x1, [sp, #176]
	msr	elr_el2, x0
	msr	spsr_el2, x1
	ldp	x0, x1, [sp, #16]
	ldp	x2, x3, [sp, #32]
	ldp	x4, x5, [sp, #48]
	ldp	x6, x7, [sp, #64]
	ldp	x8, x9, [sp, #80]
	ldp	x10, x11, [sp, #96]
	ldp	x12, x13, [sp, #112]
	ldp	x14, x15, [sp, #128]
	ldp	x16, x17, [sp, #144]
	ldr	x18, [sp, #160]
	ldp	x29, x30, [sp], #192
	eret
