/*
 * The kernel's start and its way in and out: at EL0, SP_EL1 points to the
 * running task's registers; the kernel itself has one stack.
 */
#include "kernel.h"

	.section .text.start, "ax"
	.globl _start
_start:					/* at EL2, physical addresses */
	mov	x0, #(1 << 31)		/* RW */
	msr	hcr_el2, x0
	mov	x0, #3
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	msr	vttbr_el2, xzr
	mov	x0, #0x33ff
	msr	cptr_el2, x0
	ldr	x0, =0x30d00800
	msr	sctlr_el1, x0
	mov	x0, #0x3c5		/* EL1h, all masked */
	msr	spsr_el2, x0
	adr	x0, 1f
	msr	elr_el2, x0
	eret
1:	mov	x0, #(3 << 20)		/* FPEN: floating point for the tasks and here */
	msr	cpacr_el1, x0
	/* EL1: the same table for both halves, until the pc is in the upper one */
	adrp	x0, kernel_table
	add	x0, x0, :lo12:kernel_table
	msr	ttbr0_el1, x0
	msr	ttbr1_el1, x0
	ldr	x0, =TCR_VALUE
	msr	tcr_el1, x0
	mov	x0, #0x04ff		/* 0: write-back memory, 1: Device-nGnRE */
	msr	mair_el1, x0
	tlbi	vmalle1
	dsb	nsh
	isb
	ldr	x0, =0x30d0181d		/* I, SA0, SA, C, M */
	msr	sctlr_el1, x0
	isb
	ldr	x0, =2f
	br	x0
2:	ldr	x0, =vectors
	msr	vbar_el1, x0
	ldr	x0, =__stack_top
	mov	sp, x0
	bl	kernel_main
	b	resume

	/* All the SIMD&FP registers to or from the task (SP) */
	.altmacro
	.macro	vector_pair op, n, m
	\op	q\n, q\m, [sp, #(TASK_V + (16 * \n))]
	.endm
	.macro	vectors_all op
	.irp	n, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30
	vector_pair \op, \n, %(\n + 1)
	.endr
	.endm

	/* (the task in x0): its address space is on already */
resume:
	mov	sp, x0
	ldp	x1, x2, [sp, #TASK_SP]
	msr	sp_el0, x1
	msr	elr_el1, x2
	ldp	x1, x2, [sp, #TASK_PSTATE]
	msr	spsr_el1, x1
	msr	tpidr_el0, x2
	ldp	x1, x2, [sp, #TASK_FPCR]
	msr	fpcr, x1
	msr	fpsr, x2
	vectors_all ldp
	ldp	x0, x1, [sp, #0]
	ldp	x2, x3, [sp, #16]
	ldp	x4, x5, [sp, #32]
	ldp	x6, x7, [sp, #48]
	ldp	x8, x9, [sp, #64]
	ldp	x10, x11, [sp, #80]
	ldp	x12, x13, [sp, #96]
	ldp	x14, x15, [sp, #112]
	ldp	x16, x17, [sp, #128]
	ldp	x18, x19, [sp, #144]
	ldp	x20, x21, [sp, #160]
	ldp	x22, x23, [sp, #176]
	ldp	x24, x25, [sp, #192]
	ldp	x26, x27, [sp, #208]
	ldp	x28, x29, [sp, #224]
	ldr	x30, [sp, #240]
	eret

	.macro	from_task handler
	.balign	128
	stp	x0, x1, [sp, #0]
	ldr	x1, =\handler
	b	save
	.endm

	.macro	from_kernel offset
	.balign	128
	mov	x0, #\offset
	b	kernel_fault
	.endm

save:
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	stp	x18, x19, [sp, #144]
	stp	x20, x21, [sp, #160]
	stp	x22, x23, [sp, #176]
	stp	x24, x25, [sp, #192]
	stp	x26, x27, [sp, #208]
	stp	x28, x29, [sp, #224]
	mrs	x2, sp_el0
	stp	x30, x2, [sp, #240]
	mrs	x2, elr_el1
	mrs	x3, spsr_el1
	stp	x2, x3, [sp, #TASK_PC]
	mrs	x2, tpidr_el0
	mrs	x3, fpcr
	stp	x2, x3, [sp, #TASK_TPIDR]
	mrs	x2, fpsr
	str	x2, [sp, #TASK_FPSR]
	vectors_all stp
	mov	x0, sp
	ldr	x2, =__stack_top
	mov	sp, x2
	blr	x1			/* struct task *handler(struct task *) */
	b	resume

	.text
	.balign	2048
vectors:
	.irp	offset, 0x000, 0x080, 0x100, 0x180, 0x200, 0x280, 0x300, 0x380
	from_kernel \offset
	.endr
	from_task on_exception		/* 0x400: from EL0 */
	from_task on_interrupt		/* 0x480 */
	.irp	offset, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780
	from_kernel \offset
	.endr
