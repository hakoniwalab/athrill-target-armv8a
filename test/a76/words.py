"""The same words for the model, the emulator and the host's processor."""
import random
import sys


def encodings():
    for size in range(4):
        for order in range(4):
            yield 0x08A07C00 | size << 30 | (order & 2) << 21 | (order & 1) << 15
            for op in range(9):
                yield 0x38200000 | size << 30 | order << 22 | op << 12
    for size in range(2):
        for order in range(4):
            yield 0x08207C00 | size << 30 | (order & 2) << 21 | (order & 1) << 15


def words():
    rng = random.Random(24)
    # X16 and X17 belong to the runner. X18 is reserved on macOS.
    regs = list(range(16)) + list(range(19, 32))
    pairs = [r for r in regs if r % 2 == 0 and r + 1 in regs]
    for base in encodings():
        pair = (base & 0x3FA07C00) == 0x08207C00
        operands = pairs if pair else regs
        last = 30 if pair else 31
        layouts = [(2, 6, 4), (2, 6, 4), (2, 6, 2), (2, 6, last), (last, 6, 4),
                   (2, 31, 4), (2, 2, 4), (2, 4, 4), (last, 31, last), (2, 3, 4), (2, 5, 4)]
        for i in range(200):
            if i < len(layouts):
                s, n, t = layouts[i]
            else:
                s, n, t = rng.choice(operands), rng.choice(regs), rng.choice(operands)
            yield base | s << 16 | n << 5 | t
    for size in range(4):
        for i in range(200):
            n = rng.choice(regs)
            t = rng.choice(regs)
            yield 0x38BFC000 | size << 30 | n << 5 | t


def assembly(out, cases):
    print("""#ifdef __APPLE__
#define RUN _run_native
#else
#define RUN run_native
#endif
	.text
	.p2align 2
	.globl RUN
RUN:
	sub sp, sp, #96""", file=out)
    for r in range(19, 31, 2):
        print(f"	stp x{r}, x{r+1}, [sp, #{(r-19)*8}]", file=out)
    print("""	mov x16, x0
	adr x17, 1f
	add x17, x17, x1, lsl #3
	mov x0, sp
	str x0, [x16, #264]
	ldr x0, [x16, #248]
	mov sp, x0
	ldr x0, [x16, #256]
	msr nzcv, x0""", file=out)
    registers = list(range(16)) + list(range(19, 31))
    for r in registers:
        print(f"	ldr x{r}, [x16, #{r*8}]", file=out)
    print("	br x17\n1:", file=out)
    for word in cases:
        print(f"	.inst 0x{word:08x}\n	b 2f", file=out)
    print("2:", file=out)
    for r in registers:
        print(f"	str x{r}, [x16, #{r*8}]", file=out)
    print("""	mov x17, sp
	str x17, [x16, #248]
	mrs x17, nzcv
	str x17, [x16, #256]
	ldr x17, [x16, #264]
	mov sp, x17""", file=out)
    for r in range(19, 31, 2):
        print(f"	ldp x{r}, x{r+1}, [sp, #{(r-19)*8}]", file=out)
    print("""	add sp, sp, #96
	ret
#ifndef __APPLE__
	.section .note.GNU-stack,"",%progbits
#endif""", file=out)


if __name__ == "__main__":
    cases = list(words())
    assert len(cases) == (168 + 4) * 200
    with open(sys.argv[1], "w") as header:
        print("static const uint32_t words[] = {", file=header)
        for word in cases:
            print(f"	0x{word:08x}U,", file=header)
        print("};", file=header)
    with open(sys.argv[2], "w") as asm:
        assembly(asm, cases)
