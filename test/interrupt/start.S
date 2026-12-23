/*
 * The start, before probe.S's _start: what the Raspberry Pi 4's firmware does
 * at EL3 where there is an EL3 (QEMU with secure=on), and the vectors of the
 * nested handlers.
 */
	.equ	GICD, 0x08000000
	.equ	GICC, 0x08010000

	.section .text.entry, "ax"
	.globl _firmware
_firmware:
	mrs	x0, CurrentEL
	cmp	x0, #(3 << 2)
	b.ne	_start
	ldr	x1, =GICD			/* every interrupt is in Group 1: Non-secure */
	str	wzr, [x1]
	mov	w2, #-1
	mov	x3, #0
1:	add	x4, x1, #0x80
	str	w2, [x4, x3]
	add	x3, x3, #4
	cmp	x3, #0x40
	b.ne	1b
	ldr	x1, =GICC
	mov	w2, #0xff
	str	w2, [x1, #4]
	mov	x0, #0x531			/* RW, HCE, NS */
	msr	scr_el3, x0
	msr	cptr_el3, xzr
	mov	x0, #0x3c9			/* EL2h, all masked */
	msr	spsr_el3, x0
	adr	x0, _start
	msr	elr_el3, x0
	isb
	eret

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
