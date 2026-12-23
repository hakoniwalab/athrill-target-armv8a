#!/usr/bin/env python3
"""Generate the A64 instruction test cases (test/insn/cases.S).

For every instruction the target executes, CASES instruction words with
random operands (from a fixed seed) are made from the generated decoder's own
tables. Each word sits in a small stub that prepares what the word needs (a
stack pointer, a base address, branch targets) and returns; runner.S and
harness.c run every stub with VECTORS register inputs and print one line per
word: a hash of all the results.

Left out, because processors may differ: operands that are UNDEFINED or
CONSTRAINED UNPREDICTABLE, WFI (nothing would wake a bare-metal QEMU), and
the hints later architectures gave a meaning (the real processor the results
are compared with is newer than a Cortex-A72).

Usage:
  python3 tools/generate_insn_tests.py [--check]
"""
import os
import random
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import glue_table  # noqa: E402

SEED = 20261223
CASES = 20
MEMORY = 0x40500000     # harness.c: the memory a load or store may touch
TARGET = MEMORY + 48    # around the middle of its 96 bytes
MASK64 = (1 << 64) - 1

# Tested after the others: the system registers here are the flags only.
LAST = ["NOP_HI_hints", "YIELD_HI_hints", "WFE_HI_hints", "SEV_HI_hints", "SEVL_HI_hints", "CSDB_HI_hints",
        "HINT_HM_hints", "DSB_BO_barriers", "DMB_BO_barriers", "ISB_BI_barriers", "PRFM_P_loadlit",
        "PRFUM_P_ldst_unscaled", "PRFM_P_ldst_pos", "MSR_SR_systemmove", "MRS_RS_systemmove"]
# Tested by test/exception instead: they take an exception, or act on the system.
EXCEPTION_TEST = ["SVC_EX_exception", "HVC_EX_exception", "SMC_EX_exception", "BRK_EX_exception", "ERET_64E_branch_reg",
                  "MSR_SI_pstate", "SYS_CR_systeminstrs", "SYSL_RC_systeminstrs", "WFI_HI_hints"]

rng = random.Random(SEED)


def decoder_tables():
    """{id: (mask, match)} and {id: {field: (shift, field mask)}}"""
    directory = os.path.join(ROOT, "src", "cpu", "decoder")
    source = open(os.path.join(directory, "a64_decode.c")).read()
    header = open(os.path.join(directory, "a64_decode.h")).read()
    bits = {}
    for mask, match, name in re.findall(
            r"if \(\(\(?insn & 0x([0-9A-F]{8})U\) == 0x([0-9A-F]{8})U\)[^\n]*\{\n\t\treturn A64_(\w+);", source):
        bits[name] = (int(mask, 16), int(match, 16))
    fields = {name: {} for name in bits}
    for name, field, shift, mask in re.findall(
            r"uint32_t a64_(\w+)_([A-Za-z0-9]+)\(uint32_t insn\)\s*\{\s*return \(?insn(?: >> (\d+)U?\))? & 0x([0-9A-Fa-f]+)U;",
            header + source):
        fields[name][field] = (int(shift or 0), int(mask, 16))
    return bits, fields


BITS, FIELDS = decoder_tables()


def should_be_one(id):
    """The bits that are neither fixed nor in a field: the unused register
    fields of the exclusives, STLR, LDAR, SMULH and UMULH. Architecturally
    they should be 1; a processor may take 0 for an undefined instruction."""
    known = BITS[id][0]
    for shift, mask in FIELDS[id].values():
        known |= mask << shift
    return ~known & 0xFFFFFFFF


class Word:
    def __init__(self, id):
        self.id = id
        mask, match = BITS[id]
        self.value = (rng.getrandbits(32) & ~mask & 0xFFFFFFFF) | match | should_be_one(id)

    def has(self, field):
        return field in FIELDS[self.id]

    def __getitem__(self, field):
        shift, mask = FIELDS[self.id][field]
        return (self.value >> shift) & mask

    def __setitem__(self, field, value):
        shift, mask = FIELDS[self.id][field]
        self.value = (self.value & ~(mask << shift)) | ((value & mask) << shift)


def sign_extend(value, bits):
    return value - (1 << bits) if value >> (bits - 1) & 1 else value


def random_register(zero=True):
    """x0 to x15, or number 31 once in eight"""
    if zero and rng.randrange(8) == 0:
        return 31
    return rng.randrange(16)


def make_word(id):
    word = Word(id)
    for field in ("Rd", "Rn", "Rm", "Ra", "Rt", "Rt2", "Rs"):
        if word.has(field):
            word[field] = random_register()
    return word


def highest_bit(x):
    return x.bit_length() - 1


def valid(word):
    """No UNDEFINED operand combination"""
    id = word.id
    datasize = 32 if "_32" in id else 64
    if "_addsub_shift" in id and (word["shift"] == 3 or word["imm6"] >= datasize):
        return False
    if "_log_shift" in id and word["imm6"] >= datasize:
        return False
    if "_addsub_ext" in id and word["imm3"] > 4:
        return False
    if "_bitfield" in id and (word["immr"] >= datasize or word["imms"] >= datasize):
        return False
    if "_extract" in id and word["imms"] >= datasize:
        return False
    if "_log_imm" in id:
        n = word["N"] if word.has("N") else 0
        length = highest_bit((n << 6) | (~word["imms"] & 0x3F))
        levels = (1 << max(length, 0)) - 1
        return length >= 1 and (word["imms"] & levels) != levels
    if "_ldst_regoff" in id and word.has("option") and not word["option"] & 2:
        return False
    if id == "HINT_HM_hints" and word["CRm"] < 8:
        return False
    return True


def random_word(id):
    while True:
        word = make_word(id)
        if valid(word):
            return word


def uses_sp(word):
    """Number 31 is SP in this instruction's Rn or Rd."""
    id = word.id
    if id == "":
        return False
    if re.search(r"_addsub_(imm|ext)$", id):
        return word["Rn"] == 31 or (word["Rd"] == 31 and not re.match(r"(ADDS|SUBS)_", id))
    if id.endswith("_log_imm"):
        return word["Rd"] == 31 and not id.startswith("ANDS")
    return False


# ---------------------------------------------------------------------------
# Stubs: lines of assembly. A stub may use x16 (a result as well), x17 and
# x18; it returns with ret.
# ---------------------------------------------------------------------------

def inst(word):
    return "\t.inst 0x%08x" % word.value


def plain_stub(word):
    if uses_sp(word):
        return ["\tmov x17, sp", "\tmov sp, x15", "0:", inst(word), "\tmov x16, sp", "\tmov sp, x17", "\tret"]
    return ["0:", inst(word), "\tret"]


def memory_operation(id):
    """(bytes of the whole access, bytes it must be aligned to)"""
    name = id.split("_")[0]
    if re.search(r"_ldstexclr$|_ldstord$", id):
        size = 1 if name.endswith("B") else 2 if name.endswith("H") else 8 if id.split("_")[1].endswith("64") else 4
        return size, size
    if id.endswith("_ldstexclp"):
        size = 16 if id.split("_")[1].endswith("64") else 8
        return size, size
    if "pair" in id:
        return (8 if name == "LDPSW" or "_32_" in id else 16), 1
    size = (1 if name.endswith("B") else 2 if name.endswith("H") else 4 if name.endswith("SW") else
            4 if "_32_" in id else 8)
    return size, 1


def memory_offset(word, index):
    """The offset the instruction adds to its base, with index in Xm"""
    id = word.id
    size, _ = memory_operation(id)
    if word.has("imm7"):
        return sign_extend(word["imm7"], 7) * (size // 2)
    if word.has("imm9"):
        return sign_extend(word["imm9"], 9)
    if word.has("imm12"):
        return word["imm12"] * size
    if word.has("Rm"):
        option = word["option"] if word.has("option") else 3
        if option == 2:
            index &= 0xFFFFFFFF
        elif option == 6:
            index = sign_extend(index & 0xFFFFFFFF, 32)
        return index << (highest_bit(size) if word["S"] and word.has("option") else 0)
    return 0


def memory_word(id):
    """No CONSTRAINED UNPREDICTABLE register overlap"""
    while True:
        word = random_word(id)
        n = word["Rn"]
        data = [word["Rt"]] + ([word["Rt2"]] if word.has("Rt2") else [])
        if id.startswith("PRF"):
            data = []
            word["Rt"] = rng.randrange(32)
        if re.search(r"_(immpre|immpost|ldstpair_pre|ldstpair_post)$", id) and n != 31 and n in data:
            continue
        if len(data) == 2 and id.startswith("LD") and data[0] == data[1]:
            continue
        if word.has("Rs") and word["Rs"] in data + [n]:
            continue
        if word.has("Rm") and word["Rm"] == n:
            continue
        return word


def memory_stub(word, number):
    size, alignment = memory_operation(word.id)
    n = word["Rn"]
    index = rng.choice([rng.getrandbits(64), rng.randrange(256), MASK64 - rng.randrange(256)])
    offset = memory_offset(word, index)
    postindex = word.id.endswith(("_immpost", "_ldstpair_post"))
    address = TARGET + rng.randrange(-8, 9)
    if word.has("Rm") and word["Rm"] == 31:
        offset = 0
    base = address if postindex else address - offset
    if alignment > 1:
        base &= ~(alignment - 1)
    if n == 31:
        base &= ~15
    base &= MASK64
    lines = []
    if word.has("Rm") and word["Rm"] != 31:
        lines.append("\tldr x%d, =0x%x" % (word["Rm"], index))
    if n == 31:
        lines += ["\tldr x16, =0x%x" % base, "\tmov x17, sp", "\tmov sp, x16"]
    else:
        lines.append("\tldr x%d, =0x%x" % (n, base))
    if re.match(r"STL?X", word.id):
        if number % 4 == 0:
            lines += ["\tclrex", "0:", inst(word)]      # fails: no store, status 1
        else:
            if word["Rs"] == 31:
                word["Rs"] = 14 if 14 not in (word["Rt"], n, word["Rt2"] if word.has("Rt2") else 31) else 13
                while word["Rs"] in (word["Rt"], n, word["Rt2"] if word.has("Rt2") else 31):
                    word["Rs"] -= 1
            # a real processor may fail at any time: try again
            load = (word.value & ~0x001F801F) | 0x00400000 | (31 << 16) | 16
            load |= 31 << 10    # no second register: x16 only, or XZR
            lines += ["1:", "\t.inst 0x%08x" % load, "0:", inst(word), "\tcbnz w%d, 1b" % word["Rs"]]
    else:
        lines += ["0:", inst(word)]
    if n == 31:
        lines += ["\tmov x16, sp", "\tmov sp, x17"]
    return lines + ["\tret", "\t.ltorg"]


def data_words(count):
    return "\t.word " + ", ".join("0x%08x" % rng.getrandbits(32) for _ in range(count))


def literal_stub(word, number):
    if number % 5 == 4:
        name = {"LDR_32_loadlit": "ldr w%d", "LDR_64_loadlit": "ldr x%d", "LDRSW_64_loadlit": "ldrsw x%d"}[word.id]
        register = "zr" if word["Rt"] == 31 else str(word["Rt"])
        target = rng.choice(["far_before_data", "far_after_data"]) + " + %d" % (4 * rng.randrange(8))
        return ["0:", "\t" + (name.replace("%d", "%s") % register) + ", " + target, "\tret"]
    offset = rng.choice([rng.randrange(-16, -1), rng.randrange(2, 16)])
    word["imm19"] = offset
    return ["\tb 0f", data_words(16), "0:", inst(word), "\tret", data_words(16)]


PADS = 8


def branch_stub(word, number):
    """Each pad leaves its number in x16; the instruction's x30 goes to x15."""
    id = word.id
    lines = ["\tmov x17, x30", "\tmov x30, #77", "\tb 1f"]
    lines += ["2%d:\tmov x16, #%d\n\tb 9f" % (k, k) for k in range(PADS)]
    lines += ["1:"]
    far = None
    if id.endswith("_branch_reg"):
        n = 30 if number % 5 == 0 else rng.randrange(15)
        word["Rn"] = n
        lines.append("\tadr x%d, %s" % (n, rng.choice(["2%db" % rng.randrange(PADS), "3%df" % rng.randrange(PADS)])))
    elif number % 5 == 4 and "testbranch" not in id:
        target = rng.choice(["far_before", "far_after"]) + " + %d" % (8 * rng.randrange(PADS))
        t = "" if not word.has("Rt") else "zr" if word["Rt"] == 31 else str(word["Rt"])
        size = "w" if "_32_" in id else "x"
        condition = ("eq ne cs cc mi pl vs vc hi ls ge lt gt le al nv".split()[word["cond"]] if word.has("cond") else "")
        far = {"B_only_condbranch": "b.%s " % condition, "B_only_branch_imm": "b ", "BL_only_branch_imm": "bl "}.get(
            id, "%s %s%s, " % (id.split("_")[0].lower(), size, t)) + target
    else:
        # from the instruction: the pads before end right at it, those after begin 2 words after it
        offset = rng.choice([rng.randrange(-2 * PADS, 0), rng.randrange(1, 3 + 2 * PADS)])
        for field in ("imm26", "imm19", "imm14"):
            if word.has(field):
                word[field] = offset
    lines += ["0:", "\t" + far if far else inst(word), "\tmov x16, #100", "\tb 9f"]
    lines += ["3%d:\tmov x16, #%d\n\tb 9f" % (k, 50 + k) for k in range(PADS)]
    return lines + ["9:", "\tmov x15, x30", "\tmov x30, x17", "\tret"]


def stub(id, number):
    """(word or None, lines, uses memory)"""
    if id.endswith("_loadlit") and not id.startswith("PRFM"):
        return literal_stub(random_word(id), number), 0
    if re.search(r"(branch|branch_imm|branch_reg)$", id):
        return branch_stub(random_word(id), number), 0
    if "ldst" in id:
        return memory_stub(memory_word(id), number), 1
    word = random_word(id)
    if id == "WFE_HI_hints":
        return ["\tsevl", "0:", inst(word), "\tret"], 0
    if id in ("MSR_SR_systemmove", "MRS_RS_systemmove"):    # NZCV
        for field, value in (("o0", 1), ("op1", 3), ("CRn", 4), ("CRm", 2), ("op2", 0)):
            word[field] = value
    return plain_stub(word), 0


def far_pads(name):
    lines = ["%s:" % name]
    lines += ["\tmov x16, #%d\n\tb 8f" % (200 + k) for k in range(PADS)]
    return lines + ["8:", "\tmov x15, x30", "\tmov x30, x17", "\tret", "%s_data:" % name, data_words(16)]


def write_or_check(path, text):
    """Write the generated file; with --check, only tell whether it is up to date."""
    if "--check" in sys.argv[1:]:
        if open(path).read() != text:
            sys.exit("%s is not what the generator makes" % path)
        return
    with open(path, "w") as f:
        f.write(text)


def main():
    ids = [e.id for e in glue_table.ENTRIES if e.id not in LAST + EXCEPTION_TEST] + LAST
    out = ["/* Generated by tools/generate_insn_tests.py. Do not edit. */", "\t.section .cases, \"ax\"", ""]
    out += far_pads("far_before")
    table = []
    for index, id in enumerate(ids):
        for number in range(CASES):
            lines, memory = stub(id, number)
            label = "c%d" % len(table)
            text = "\n".join(lines).split("\n")
            text = [("%s_word:" % label) if line == "0:" else line.replace(" 0f", " %s_word" % label) for line in text]
            out += ["", "\t.balign 4", "%s:\t/* %s */" % (label, id)] + text
            table.append((label, index, memory))
    out += [""] + far_pads("far_after")
    out += ["", "\t.section .rodata", "\t.balign 8", "\t.globl test_cases, test_case_count, test_names",
            "/* struct test_case: stub, instruction, name, uses memory */", "test_cases:"]
    out += ["\t.quad %s, %s_word\n\t.word %d, %d" % (label, label, index, memory) for label, index, memory in table]
    out += ["test_case_count:", "\t.quad %d" % len(table), "test_names:"]
    out += ["\t.quad n%d" % i for i in range(len(ids))]
    out += ["n%d:\t.asciz \"%s\"" % (i, id) for i, id in enumerate(ids)]
    write_or_check(os.path.join(ROOT, "test", "insn", "cases.S"), "\n".join(out) + "\n")
    print("%d instructions, %d cases" % (len(ids), len(table)))


if __name__ == "__main__":
    main()
