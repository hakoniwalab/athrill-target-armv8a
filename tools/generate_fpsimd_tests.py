#!/usr/bin/env python3
"""Generate the test cases of the floating-point and SIMD instructions
(test/fpsimd/cases.S).

For every such instruction of the glue table, words are made from the
generated decoder's own tables: all combinations of the fields that select
what it does (Q, size, cmode, ...), or a random choice of them where there are
too many, with random registers and immediates from a fixed seed. harness.c
runs every word with many register contents and prints one line per
instruction.

valid() leaves out the UNDEFINED combinations, from the Arm ARM and not from
the glue table; test/fptrap checks which words are undefined.

Usage:
  python3 tools/generate_fpsimd_tests.py [--check]
"""
import itertools
import os
import random
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import glue_table  # noqa: E402

FIRST = len(glue_table.ENTRIES)
import glue_table_fp  # noqa: E402,F401
import generate_insn_tests as insn_tests  # noqa: E402

SEED = 20261224
MEMORY = 0x40700000     # harness.c: 128 bytes, of which an access touches at most 64
RET = 0xD65F03C0
MASK64 = (1 << 64) - 1
MAX_COMBINATIONS = 64
MIN_CASES = {"fp": 96, "integer": 24, "memory": 12}
# What the V registers hold (harness.c): numbers of 16, 32 or 64 bits, or integers
POOL = {16: 0, 32: 1, 64: 2, "integer": 3}
REGISTERS = ("Rd", "Rn", "Rm", "Ra", "Rt", "Rt2")
IMMEDIATES = ("imm7", "imm9", "imm12", "imm19", "imm8", "a", "b", "c", "d", "e", "f", "g", "h", "nzcv")

rng = random.Random(SEED)


def conditions():
    """{id: the decoder's condition, as a Python expression of insn}"""
    source = open(os.path.join(ROOT, "src", "cpu", "decoder", "a64_decode.c")).read()
    found = {}
    for condition, id in re.findall(r"\tif \((.*)\) \{\n\t\treturn A64_(\w+);", source):
        condition = re.sub(r"/\*.*?\*/", "", condition).replace("&&", " and ").replace("||", " or ")
        condition = re.sub(r"(0x[0-9A-F]+)U", r"\1", re.sub(r"!(?!=)", " not ", condition))
        found[id] = compile(condition.strip(), id, "eval")
    return found


CONDITIONS = conditions()


class Word(insn_tests.Word):
    def __init__(self, id):
        self.id = id
        mask, match = insn_tests.BITS[id]
        self.value = match      # bits that are in no field (FCMP with zero): 0
        self.fields = insn_tests.FIELDS[id]


def lowest_bit(x):
    return (x & -x).bit_length() - 1


def valid(word):
    """No UNDEFINED combination, and a word of this instruction"""
    id = word.id
    name, group = id.split("_")[:2]
    q = word["Q"] if word.has("Q") else None
    size = word["size"] if word.has("size") else None
    sz = word["sz"] if word.has("sz") else None
    if not eval(CONDITIONS[id], {"insn": word.value}):
        return False
    if group.startswith("asisdlso"):
        return True if "R_" in id[:5] or not re.search(r"_HX?\d", id) else size & 1 == 0
    if group.startswith("asisdlse"):
        return not (size == 3 and q == 0 and name[2] != "1")
    if word.has("option"):
        return word["option"] & 2 != 0
    if word.has("scale"):
        return "X" in glue_text(id) or word["scale"] >= 32
    if word.has("immh"):
        size = insn_tests.highest_bit(word["immh"])
        if name in ("FCVTZS", "FCVTZU", "SCVTF", "UCVTF"):
            return size >= 2 and not (size == 3 and q == 0)
        if id.endswith(("_N", "_L")):
            return size <= 2
        if group == "asisdshf":
            return size == 3 or name in ("SQSHL", "UQSHL", "SQSHLU")
        return not (size == 3 and q == 0)
    if word.has("imm5"):
        size = lowest_bit(word["imm5"]) if word["imm5"] & 15 else 9
        if name == "SMOV":
            return size <= (1 if "_W_" in id else 2)
        if name == "UMOV":
            return size <= 2 if "_W_" in id else size == 3
        return size <= 3 and not (size == 3 and q == 0)
    if name == "EXT":
        return q == 1 or word["imm4"] < 8
    if group in ("asimdelem", "asisdelem"):
        if sz is not None:
            return not (sz == 1 and (word["L"] == 1 or q == 0))
        return size in (1, 2)
    if sz is not None:
        if name in ("FCVTN", "FCVTL"):
            return True
        return not (sz == 1 and (q == 0 or name in ("URECPE", "URSQRTE")))
    if size is None:
        return True
    if name.startswith("REV"):
        return 8 << size < int(name[3:])
    if name in ("SQDMULH", "SQRDMULH", "SQDMLAL", "SQDMLSL", "SQDMULL"):
        return size in (1, 2)
    if name in ("PMUL", "CNT", "PMULL"):    # PMULL of 64 bits is an extension the Raspberry Pi 4 does not have
        return size == 0
    if group == "asimdall":
        return size < 2 or (size == 2 and q == 1)
    if group in ("asimddiff", "asisddiff") or id.endswith(("misc_N", "misc_S", "misc_P")):
        return size < 3
    if re.match(r"[SU]R?H(ADD|SUB)|[SU](MAX|MIN|ABD|ABA)|ML[AS]|MUL|CL[SZ]", name):
        return size < 3
    return not (size == 3 and q == 0)


def glue_text(id):
    """The general register's size in <id>: X or W"""
    return "X" if re.search(r"_(64[SD]|[SD]64)_float2fix$", id) else "W"


def general_registers(id):
    """The register fields that are X or W registers"""
    if re.search(r"_floatdp|_floatcmp|_floatccmp|_floatsel|_floatimm", id):
        return ()
    if re.search(r"_(float2int|float2fix)$", id):
        return ("Rn",) if re.search(r"CVTF|FMOV_(S32|D64|V64I)", id) else ("Rd",)
    if id.startswith(("SMOV", "UMOV")):
        return ("Rd",)
    if id.endswith(("_DR_r", "_IR_r")):
        return ("Rn",)
    return ()


def kind_of(id):
    if re.search(r"_(ldst|ldp|loadlit|asisdls)", id):
        return "memory"
    name = id.split("_")[0]
    if name[0] == "F" and not re.match(r"FMOV", name) or name in ("SCVTF", "UCVTF", "URECPE", "URSQRTE"):
        return "fp"
    return "integer"


def pool_of(word):
    """The kind of values this word works on"""
    id = word.id
    if kind_of(id) != "fp" or id.startswith("U") or id.startswith("S"):
        return POOL["integer"]
    if id.startswith("FCVT_"):
        return POOL[{"H": 16, "S": 32, "D": 64}[id[6]]]
    if word.has("sz"):
        return POOL[(16 if id.startswith("FCVTL") else 32) << word["sz"]]
    if word.has("immh"):
        return POOL[8 << insn_tests.highest_bit(word["immh"])]
    m = re.search(r"_(?:32|64)?([SD])Z?_", id)
    return POOL[{"S": 32, "D": 64}[m.group(1)] if m else 32]


def memory_operand(word):
    """(base register's value, index register's value)"""
    id = word.id
    n = word["Rn"]
    address = MEMORY + rng.randrange(0, 49)
    index = rng.choice([rng.getrandbits(64), rng.randrange(256), MASK64 - rng.randrange(256)])
    offset = 0
    letter = id.split("_")[1][0]
    scale = "BHSDQ".find(letter)
    if word.has("imm7") and not id.endswith("_post"):
        offset = insn_tests.sign_extend(word["imm7"], 7) << scale
    elif word.has("imm9") and not id.endswith("_ldst_immpost"):
        offset = insn_tests.sign_extend(word["imm9"], 9)
    elif word.has("imm12"):
        offset = word["imm12"] << scale
    elif id.endswith("_ldst_regoff"):
        option = word["option"] if word.has("option") else 3
        offset = {2: index & 0xFFFFFFFF, 6: insn_tests.sign_extend(index & 0xFFFFFFFF, 32)}.get(option, index)
        offset <<= scale if word["S"] else 0
        if word["Rm"] == 31:
            offset = 0
    base = (address - offset) & MASK64
    if n == 31:
        base = (base + 15) & MASK64 & ~15
    return base, index


def make_word(id, control):
    while True:
        word = Word(id)
        for field, value in control.items():
            word[field] = value
        for field in word.fields:
            if field in REGISTERS:
                word[field] = rng.randrange(1 << word.fields[field][1].bit_length())
            elif field in IMMEDIATES:
                word[field] = rng.getrandbits(19)
        for field in general_registers(id):
            word[field] = insn_tests.random_register()
        if kind_of(id) == "memory" and word.has("Rn"):
            word["Rn"] = insn_tests.random_register()
            if word.has("Rm"):
                word["Rm"] = insn_tests.random_register(id.endswith("_ldst_regoff"))
                if word["Rm"] == word["Rn"]:
                    continue
            if id.startswith("LD") and word.has("Rt2") and word["Rt"] == word["Rt2"]:
                continue
        return word


def words_of(id):
    """All combinations of the control fields at least once, or MAX_COMBINATIONS of them"""
    fields = [f for f in insn_tests.FIELDS[id] if f not in REGISTERS + IMMEDIATES]
    values = [range(insn_tests.FIELDS[id][f][1] + 1) for f in fields]
    allowed = []
    for combination in itertools.product(*values):
        control = dict(zip(fields, combination))
        word = Word(id)
        for field, value in control.items():
            word[field] = value
        if valid(word):
            allowed.append(control)
    assert allowed, id
    rng.shuffle(allowed)
    count = max(min(len(allowed), MAX_COMBINATIONS), MIN_CASES[kind_of(id)])
    return [make_word(id, allowed[i % len(allowed)]) for i in range(count)]


def main():
    ids = [e.id for e in glue_table.ENTRIES[FIRST:]]
    code = []
    pools = []
    operands = []
    table = []
    for id in ids:
        table.append((id, len(code), kind_of(id) == "memory"))
        for word in words_of(id):
            base = index = 0
            if word.has("imm19"):       # somewhere in the cases before it, or in itself
                word["imm19"] = -rng.randrange(0, min(2 * len(code), 1 << 18)) if rng.randrange(8) else 0
            elif kind_of(id) == "memory":
                base, index = memory_operand(word)
            code.append(word.value)
            pools.append(pool_of(word))
            operands.append((base, index))
    out = ["/* Generated by tools/generate_fpsimd_tests.py. Do not edit. */",
           "\t.section .cases, \"ax\"", "\t.balign 16", "\t.globl test_code", "/* Each case: the word, and ret */", "test_code:"]
    row = 4
    for i in range(0, len(code), row):
        out.append("\t.inst " + ", ".join("0x%08x, 0x%08x" % (w, RET) for w in code[i:i + row]))
    out += ["", "\t.section .rodata", "\t.balign 8", "\t.globl test_operands, test_pools, test_groups, test_group_count, test_code_words",
            "/* The base and the index register of each case */", "test_operands:"]
    first_memory = min(first for _, first, memory in table if memory)
    assert all(memory for _, first, memory in table if first >= first_memory)
    out += ["\t.quad 0x%x, 0x%x" % o for o in operands[first_memory:]]
    out += ["/* struct test_group: name, first case, cases, first case in test_operands or -1 */", "test_groups:"]
    for i, (id, first, memory) in enumerate(table):
        end = table[i + 1][1] if i + 1 < len(table) else len(code)
        out.append("\t.quad n%d\n\t.word %d, %d, %d, 0" % (i, first, end - first, first - first_memory if memory else -1))
    out += ["test_group_count:", "\t.quad %d" % len(table),
            "test_code_words:", "\t.word %d" % len(code), "/* What the V registers hold in each case */", "test_pools:"]
    for i in range(0, len(pools), 32):
        out.append("\t.byte " + ",".join(str(p) for p in pools[i:i + 32]))
    out += ["n%d:\t.asciz \"%s\"" % (i, id) for i, (id, _, _) in enumerate(table)]
    insn_tests.write_or_check(os.path.join(ROOT, "test", "fpsimd", "cases.S"), "\n".join(out) + "\n")
    print("%d instructions, %d cases" % (len(ids), len(code)))


if __name__ == "__main__":
    main()
