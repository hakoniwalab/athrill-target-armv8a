/*
 * What the kernel, its entry code and the programs share.
 *
 * The kernel runs at EL1 in the upper half of the addresses (TTBR1_EL1), as
 * Linux does. Each task has its own lower half (TTBR0_EL1 with an ASID).
 */
#ifndef KERNEL_H
#define KERNEL_H

#define KERNEL_OFFSET 0xFFFFFF8000000000	/* virtual - physical, with 39 bits */
#define TCR_VALUE 0x12B5193519	/* 39 bits for each half, 4 KiB, write-back, inner shareable, 16-bit ASIDs, 40 bits physical */

/* A task's addresses: the same for both */
#define USER_CODE 0x10000
#define USER_DATA 0x20000
#define USER_STACK 0x30000	/* one page; nothing below or above it */
#define PAGE 4096
#define CODE_PAGES 2
#define DATA_PAGES 3

#define SYS_EXIT 0
#define SYS_WRITE 1		/* (text, length): the length, or -1 */
#define SYS_YIELD 2
#define SYS_SLEEP 3		/* (ticks) */
#define SYS_SWITCHES 4		/* how often the kernel has changed the task */
#define SYS_OTHER_DONE 5	/* the other task will not run again */

/* struct task: the registers come first */
#define TASK_SP 248
#define TASK_PC 256
#define TASK_PSTATE 264
#define TASK_TPIDR 272
#define TASK_FPCR 280
#define TASK_FPSR 288
#define TASK_V 304

#endif
