/*
 * What the Raspberry Pi 4's firmware does at EL3 where there is an EL3 (QEMU
 * with secure=on). Then, as without EL3, _start at EL2.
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
