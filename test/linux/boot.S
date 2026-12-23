/*
 * One file with everything that the Raspberry Pi 4's firmware puts into the
 * memory: the kernel, its Devicetree and the root file system; and what the
 * firmware does at last: the UART is on, and the kernel starts at EL2 with the
 * Devicetree's address in x0 (Linux: Documentation/arch/arm64/booting.rst).
 * The other cores wait in the memory's first page, as the firmware's do, until
 * Linux writes where they start (the Devicetree's "spin-table").
 */
	.section .boot, "ax"
	.globl _start
_start:
	mrs	x5, mpidr_el1
	and	x5, x5, #3
	cbnz	x5, others
	ldr	x1, =UART
	mov	w2, #0x70			/* 8 bits, FIFO */
	str	w2, [x1, #0x2c]
	mov	w2, #0x301			/* the UART, its transmitter and receiver */
	str	w2, [x1, #0x30]
	ldr	x0, =devicetree
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	ldr	x4, =kernel
	br	x4
others:
	ldr	x4, =pen
	br	x4

	.section .pen, "awx"
pen:
	adr	x6, release
1:	wfe
	ldr	x4, [x6, x5, lsl #3]
	cbz	x4, 1b
	mov	x0, xzr
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x4
	.org	0xd8
release:
	.quad	0, 0, 0, 0

	.section .devicetree, "a"
devicetree:
	.incbin DEVICETREE

	.section .kernel, "a"
kernel:
	.incbin "Image"

	.section .rootfs, "a"
	.incbin ROOTFS
