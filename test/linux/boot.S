/*
 * One file with everything that the Raspberry Pi 4's firmware puts into the
 * memory: the kernel, its Devicetree and the root file system; and what the
 * firmware does at last: the UART is on, and the kernel starts at EL2 with the
 * Devicetree's address in x0 (Linux: Documentation/arch/arm64/booting.rst).
 */
	.section .boot, "ax"
	.globl _start
_start:
	ldr	x1, =0x09000000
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

	.section .devicetree, "a"
devicetree:
	.incbin "board.dtb"

	.section .kernel, "a"
kernel:
	.incbin "Image"

	.section .rootfs, "a"
	.incbin "rootfs.cpio"
