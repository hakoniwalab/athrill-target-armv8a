"""The glue table: for each A64 instruction the generated decoder gives, how
its fields become the inputs of athrill-arm-common's pseudo-code.

An entry is one instruction (a generated decoder id). In the C expressions,
{field} is the instruction's field (the generated accessor). The text of the
entry (syntax and the decode pseudo-code) is the generated executor's comment.
tools/generate_glue.py writes src/cpu/exec/a64_gen.c from the entries.
"""


class Entry:
    def __init__(self, id, syntax, call, kind, members, decode="", feature=None):
        self.id = id
        self.syntax = syntax
        self.call = call          # pseudo-code function
        self.kind = kind          # its input structure: a64_<kind>_input_type; None: no input
        self.members = members    # [(member, C expression)]
        self.decode = decode      # the encoding's decode pseudo-code
        self.feature = feature    # checked by the executor on the running core


ENTRIES = []


def entry(*args, **kwargs):
    ENTRIES.append(Entry(*args, **kwargs))


def flag(value):
    return "TRUE" if value else "FALSE"


SIZES = ((32, "W"), (64, "X"))
WSP = {32: "WSP", 64: "SP"}

# ---------------------------------------------------------------------------
# Data processing, immediate
# ---------------------------------------------------------------------------

for size, r in SIZES:
    for name, sub, s in (("ADD", 0, 0), ("ADDS", 0, 1), ("SUB", 1, 0), ("SUBS", 1, 1)):
        d = "%sd" % r if s else "%sd|%s" % (r, WSP[size])
        entry("%s_%d%s_addsub_imm" % (name, size, "S" if s else ""),
              "%s <%s>, <%sn|%s>, #<imm>{, LSL #12}" % (name, d, r, WSP[size]),
              "a64_pseudo_addsub_imm", "addsub_imm",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("imm12", "{imm12}"), ("sh", "{sh}"),
               ("sub_op", flag(sub)), ("setflags", flag(s))],
              "d = UInt(Rd); n = UInt(Rn);")
    for name, op, s in (("AND", "AND", 0), ("ORR", "ORR", 0), ("EOR", "EOR", 0), ("ANDS", "AND", 1)):
        entry("%s_%d%s_log_imm" % (name, size, "S" if s else ""), "%s <%sd>, <%sn>, #<imm>" % (name, r, r),
              "a64_pseudo_logical_imm", "logical_imm",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"),
               ("immN", "0U" if size == 32 else "{N}"), ("imms", "{imms}"), ("immr", "{immr}"),
               ("op", "A64LogicalOp_" + op), ("setflags", flag(s))],
              "(imm, -) = DecodeBitMasks(N, imms, immr, TRUE, datasize);")
    for name in ("MOVN", "MOVZ", "MOVK"):
        entry("%s_%d_movewide" % (name, size), "%s <%sd>, #<imm16>{, LSL #<shift>}" % (name, r),
              "a64_pseudo_" + name.lower(), "movewide",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("imm16", "{imm16}"), ("pos", "{hw} * 16U")],
              "pos = UInt(hw:'0000');")
    for name in ("SBFM", "BFM", "UBFM"):
        entry("%s_%dM_bitfield" % (name, size), "%s <%sd>, <%sn>, #<immr>, #<imms>" % (name, r, r),
              "a64_pseudo_" + name.lower(), "bitfield",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("immr", "{immr}"), ("imms", "{imms}")])
    entry("EXTR_%d_extract" % size, "EXTR <%sd>, <%sn>, <%sm>, #<lsb>" % (r, r, r), "a64_pseudo_extr", "extract",
          [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"), ("lsb", "{imms}")])

entry("ADR_only_pcreladdr", "ADR <Xd>, <label>", "a64_pseudo_adr", "adr",
      [("d", "{Rd}"), ("imm", "A64SignExtend(({immhi} << 2U) | {immlo}, 21U, 64U)")],
      "imm = SignExtend(immhi:immlo, 64);")
entry("ADRP_only_pcreladdr", "ADRP <Xd>, <label>", "a64_pseudo_adrp", "adr",
      [("d", "{Rd}"), ("imm", "A64SignExtend(({immhi} << 2U) | {immlo}, 21U, 64U) << 12U")],
      "imm = SignExtend(immhi:immlo:Zeros(12), 64);")

# ---------------------------------------------------------------------------
# Data processing, register
# ---------------------------------------------------------------------------

for size, r in SIZES:
    for name, sub, s in (("ADD", 0, 0), ("ADDS", 0, 1), ("SUB", 1, 0), ("SUBS", 1, 1)):
        entry("%s_%d_addsub_shift" % (name, size), "%s <%sd>, <%sn>, <%sm>{, <shift> #<amount>}" % (name, r, r, r),
              "a64_pseudo_addsub_shift", "addsub_shift",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"),
               ("shift_type", "(A64ShiftType){shift}"), ("shift_amount", "{imm6}"),
               ("sub_op", flag(sub)), ("setflags", flag(s))])
        entry("%s_%d%s_addsub_ext" % (name, size, "S" if s else ""),
              "%s <%sd>, <%sn|%s>, <R><m>{, <extend> {#<amount>}}" % (name, r, r, WSP[size]),
              "a64_pseudo_addsub_ext", "addsub_ext",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"),
               ("extend_type", "(A64ExtendType){option}"), ("shift", "{imm3}"),
               ("sub_op", flag(sub)), ("setflags", flag(s))])
    for name, sub, s in (("ADC", 0, 0), ("ADCS", 0, 1), ("SBC", 1, 0), ("SBCS", 1, 1)):
        entry("%s_%d_addsub_carry" % (name, size), "%s <%sd>, <%sn>, <%sm>" % (name, r, r, r),
              "a64_pseudo_addsub_carry", "addsub_carry",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"),
               ("sub_op", flag(sub)), ("setflags", flag(s))])
    for name, op, invert, s in (("AND", "AND", 0, 0), ("BIC", "AND", 1, 0), ("ORR", "ORR", 0, 0), ("ORN", "ORR", 1, 0),
                                ("EOR", "EOR", 0, 0), ("EON", "EOR", 1, 0), ("ANDS", "AND", 0, 1), ("BICS", "AND", 1, 1)):
        entry("%s_%d_log_shift" % (name, size), "%s <%sd>, <%sn>, <%sm>{, <shift> #<amount>}" % (name, r, r, r),
              "a64_pseudo_logical_shift", "logical_shift",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"),
               ("shift_type", "(A64ShiftType){shift}"), ("shift_amount", "{imm6}"),
               ("op", "A64LogicalOp_" + op), ("invert", flag(invert)), ("setflags", flag(s))])
    for name in ("RBIT", "REV16", "CLZ", "CLS", "REV"):
        entry("%s_%d_dp_1src" % (name, size), "%s <%sd>, <%sn>" % (name, r, r), "a64_pseudo_" + name.lower(), "unary",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}")])
    for name in ("UDIV", "SDIV", "LSLV", "LSRV", "ASRV", "RORV"):
        entry("%s_%d_dp_2src" % (name, size), "%s <%sd>, <%sn>, <%sm>" % (name, r, r, r),
              "a64_pseudo_" + name.lower(), "binary",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}")])
    for name, sub in (("MADD", 0), ("MSUB", 1)):
        entry("%s_%dA_dp_3src" % (name, size), "%s <%sd>, <%sn>, <%sm>, <%sa>" % (name, r, r, r, r),
              "a64_pseudo_madd", "madd",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"), ("a", "{Ra}"),
               ("sub_op", flag(sub))])
    for name, inv, inc in (("CSEL", 0, 0), ("CSINC", 0, 1), ("CSINV", 1, 0), ("CSNEG", 1, 1)):
        entry("%s_%d_condsel" % (name, size), "%s <%sd>, <%sn>, <%sm>, <cond>" % (name, r, r, r),
              "a64_pseudo_condsel", "condsel",
              [("datasize", "%dU" % size), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"), ("cond", "{cond}"),
               ("else_inv", flag(inv)), ("else_inc", flag(inc))])
    for name, sub in (("CCMN", 0), ("CCMP", 1)):
        for form, operand, text in (("reg", "A64XZR(core, {Rm}, %dU)" % size, "<%sm>" % r), ("imm", "{imm5}", "#<imm>")):
            entry("%s_%d_condcmp_%s" % (name, size, form), "%s <%sn>, %s, #<nzcv>, <cond>" % (name, r, text),
                  "a64_pseudo_condcmp", "condcmp",
                  [("datasize", "%dU" % size), ("n", "{Rn}"), ("operand2", operand), ("cond", "{cond}"),
                   ("nzcv", "{nzcv}"), ("sub_op", flag(sub))])

entry("REV32_64_dp_1src", "REV32 <Xd>, <Xn>", "a64_pseudo_rev32", "unary",
      [("datasize", "64U"), ("d", "{Rd}"), ("n", "{Rn}")])
for name, sub, unsigned in (("SMADDL", 0, 0), ("SMSUBL", 1, 0), ("UMADDL", 0, 1), ("UMSUBL", 1, 1)):
    entry("%s_64WA_dp_3src" % name, "%s <Xd>, <Wn>, <Wm>, <Xa>" % name, "a64_pseudo_maddl", "maddl",
          [("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"), ("a", "{Ra}"), ("sub_op", flag(sub)),
           ("is_unsigned", flag(unsigned))])
for name in ("SMULH", "UMULH"):
    entry("%s_64_dp_3src" % name, "%s <Xd>, <Xn>, <Xm>" % name, "a64_pseudo_" + name.lower(), "binary",
          [("datasize", "64U"), ("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}")])
for letter, bytes_ in (("B", 1), ("H", 2), ("W", 4), ("X", 8)):
    for c in ("", "C"):
        entry("CRC32%s%s_%dC_dp_2src" % (c, letter, 64 if letter == "X" else 32),
              "CRC32%s%s <Wd>, <Wn>, <%sm>" % (c, letter, "X" if letter == "X" else "W"), "a64_pseudo_crc32", "crc32",
              [("d", "{Rd}"), ("n", "{Rn}"), ("m", "{Rm}"), ("size", "%dU" % bytes_), ("crc32c", flag(c))])

# ---------------------------------------------------------------------------
# Branches
# ---------------------------------------------------------------------------

IMM19 = "A64SignExtend({imm19}, 19U, 62U) << 2U"

entry("B_only_condbranch", "B.<cond> <label>", "a64_pseudo_bcond", "bcond",
      [("cond", "{cond}"), ("offset", IMM19)], "offset = SignExtend(imm19:'00', 64);")
for name in ("B", "BL"):
    entry("%s_only_branch_imm" % name, "%s <label>" % name, "a64_pseudo_" + name.lower(), "b",
          [("offset", "A64SignExtend({imm26}, 26U, 62U) << 2U")], "offset = SignExtend(imm26:'00', 64);")
for size, r in SIZES:
    for name, iszero in (("CBZ", 1), ("CBNZ", 0)):
        entry("%s_%d_compbranch" % (name, size), "%s <%st>, <label>" % (name, r), "a64_pseudo_cb", "cb",
              [("datasize", "%dU" % size), ("t", "{Rt}"), ("offset", IMM19), ("iszero", flag(iszero))],
              "offset = SignExtend(imm19:'00', 64);")
for name, value in (("TBZ", 0), ("TBNZ", 1)):
    entry("%s_only_testbranch" % name, "%s <R><t>, #<imm>, <label>" % name, "a64_pseudo_tb", "tb",
          [("t", "{Rt}"), ("bit_pos", "({b5} << 5U) | {b40}"), ("offset", "A64SignExtend({imm14}, 14U, 62U) << 2U"),
           ("bit_val", "%dU" % value)], "bit_pos = UInt(b5:b40); offset = SignExtend(imm14:'00', 64);")
entry("BR_64_branch_reg", "BR <Xn>", "a64_pseudo_br", "br", [("n", "{Rn}")])
entry("BLR_64_branch_reg", "BLR <Xn>", "a64_pseudo_blr", "br", [("n", "{Rn}")])
entry("RET_64R_branch_reg", "RET {<Xn>}", "a64_pseudo_br", "br", [("n", "{Rn}")])

# ---------------------------------------------------------------------------
# Loads and stores
# ---------------------------------------------------------------------------

# (store, id suffix of the data, datasize, register size, signed)
SINGLE = [
    ("STR", "B", 8, 32, 0), ("LDR", "B", 8, 32, 0), ("LDR", "SB", 8, 64, 1), ("LDR", "SB", 8, 32, 1),
    ("STR", "H", 16, 32, 0), ("LDR", "H", 16, 32, 0), ("LDR", "SH", 16, 64, 1), ("LDR", "SH", 16, 32, 1),
    ("STR", "", 32, 32, 0), ("LDR", "", 32, 32, 0), ("LDR", "SW", 32, 64, 1),
    ("STR", "", 64, 64, 0), ("LDR", "", 64, 64, 0),
]


def scale(datasize):
    return {8: 0, 16: 1, 32: 2, 64: 3}[datasize]


def register(regsize):
    return "W" if regsize == 32 else "X"


for op, suffix, datasize, regsize, signed in SINGLE:
    call = "a64_pseudo_%s" % op.lower()
    unscaled = op[:2] + "U" + op[2:] + suffix       # LDURB, STUR, ...
    unprivileged = op[:2] + "T" + op[2:] + suffix   # LDTRB, STTR, ...
    normal = op + suffix
    data = [("datasize", "%dU" % datasize), ("regsize", "%dU" % regsize), ("is_signed", flag(signed)),
            ("t", "{Rt}"), ("n", "{Rn}")]
    forms = [
        (normal, "ldst_pos", "[<Xn|SP>{, #<pimm>}]", "(uint64){imm12} << %dU" % scale(datasize), "OFFSET", "NORMAL",
         "offset = LSL(ZeroExtend(imm12, 64), scale);"),
        (normal, "ldst_immpre", "[<Xn|SP>, #<simm>]!", "A64SignExtend({imm9}, 9U, 64U)", "PRE", "NORMAL",
         "offset = SignExtend(imm9, 64);"),
        (normal, "ldst_immpost", "[<Xn|SP>], #<simm>", "A64SignExtend({imm9}, 9U, 64U)", "POST", "NORMAL",
         "offset = SignExtend(imm9, 64);"),
        (unscaled, "ldst_unscaled", "[<Xn|SP>{, #<simm>}]", "A64SignExtend({imm9}, 9U, 64U)", "OFFSET", "NORMAL",
         "offset = SignExtend(imm9, 64);"),
        (unprivileged, "ldst_unpriv", "[<Xn|SP>{, #<simm>}]", "A64SignExtend({imm9}, 9U, 64U)", "OFFSET", "UNPRIV",
         "offset = SignExtend(imm9, 64);"),
    ]
    for name, group, address, offset, index, access, decode in forms:
        entry("%s_%d_%s" % (name, regsize, group), "%s <%st>, %s" % (name, register(regsize), address),
              call + "_imm", "ls_imm",
              data + [("offset", offset), ("index", "A64Index_" + index), ("access", "A64AccessType_" + access)], decode)
    reg = [("m", "{Rm}")]
    if datasize == 8:
        entry("%s_%dB_ldst_regoff" % (normal, regsize),
              "%s <%st>, [<Xn|SP>, (<Wm>|<Xm>), <extend> {<amount>}]" % (normal, register(regsize)),
              call + "_reg", "ls_reg", data + reg + [("extend_type", "(A64ExtendType){option}"), ("shift", "0U")])
        entry("%s_%dBL_ldst_regoff" % (normal, regsize),
              "%s <%st>, [<Xn|SP>, <Xm>{, LSL <amount>}]" % (normal, register(regsize)),
              call + "_reg", "ls_reg", data + reg + [("extend_type", "A64ExtendType_UXTX"), ("shift", "0U")])
    else:
        entry("%s_%d_ldst_regoff" % (normal, regsize),
              "%s <%st>, [<Xn|SP>, (<Wm>|<Xm>){, <extend> {<amount>}}]" % (normal, register(regsize)),
              call + "_reg", "ls_reg",
              data + reg + [("extend_type", "(A64ExtendType){option}"), ("shift", "{S} * %dU" % scale(datasize))],
              "shift = if S == '1' then scale else 0;")

entry("PRFM_P_ldst_regoff", "PRFM <prfop>, [<Xn|SP>, (<Wm>|<Xm>){, <extend> {<amount>}}]", "a64_pseudo_prfm_reg", "ls_reg",
      [("datasize", "64U"), ("regsize", "64U"), ("is_signed", "FALSE"), ("t", "{Rt}"), ("n", "{Rn}"), ("m", "{Rm}"),
       ("extend_type", "(A64ExtendType){option}"), ("shift", "{S} * 3U")])

for name, datasize, signed in (("LDR_32", 32, 0), ("LDR_64", 64, 0), ("LDRSW_64", 32, 1)):
    entry("%s_loadlit" % name, "%s <%st>, <label>" % (name.split("_")[0], "W" if name == "LDR_32" else "X"),
          "a64_pseudo_ldr_lit", "ls_lit",
          [("datasize", "%dU" % datasize), ("is_signed", flag(signed)), ("t", "{Rt}"), ("offset", IMM19)],
          "offset = SignExtend(imm19:'00', 64);")

for name, datasize, size, signed in (("STP", 32, 32, 0), ("LDP", 32, 32, 0), ("LDPSW", 32, 64, 1),
                                     ("STP", 64, 64, 0), ("LDP", 64, 64, 0)):
    forms = [("ldstpair_off", name, "[<Xn|SP>{, #<imm>}]", "OFFSET"), ("ldstpair_pre", name, "[<Xn|SP>, #<imm>]!", "PRE"),
             ("ldstpair_post", name, "[<Xn|SP>], #<imm>", "POST")]
    if not signed:
        forms.append(("ldstnapair_offs", name[:2] + "N" + name[2:], "[<Xn|SP>{, #<imm>}]", "OFFSET"))
    for group, mnemonic, address, index in forms:
        r = register(size)
        entry("%s_%d_%s" % (mnemonic, size, group), "%s <%st1>, <%st2>, %s" % (mnemonic, r, r, address),
              "a64_pseudo_%s" % name.lower()[:3], "ls_pair",
              [("datasize", "%dU" % datasize), ("is_signed", flag(signed)), ("t", "{Rt}"), ("t2", "{Rt2}"), ("n", "{Rn}"),
               ("offset", "A64SignExtend({imm7}, 7U, 64U) << %dU" % scale(datasize)), ("index", "A64Index_" + index)],
              "offset = LSL(SignExtend(imm7, 64), scale);")

for suffix, datasize, size in (("B", 8, 32), ("H", 16, 32), ("", 32, 32), ("", 64, 64)):
    r = register(size)
    for name in ("STXR", "STLXR"):
        entry("%s%s_SR%d_ldstexclr" % (name, suffix, size), "%s%s <Ws>, <%st>, [<Xn|SP>{, #0}]" % (name, suffix, r),
              "a64_pseudo_stxr", "ls_exclusive",
              [("datasize", "%dU" % datasize), ("pair", "FALSE"), ("s", "{Rs}"), ("t", "{Rt}"), ("t2", "A64_REG_ZR"),
               ("n", "{Rn}")])
    for name in ("LDXR", "LDAXR"):
        entry("%s%s_LR%d_ldstexclr" % (name, suffix, size), "%s%s <%st>, [<Xn|SP>{, #0}]" % (name, suffix, r),
              "a64_pseudo_ldxr", "ls_exclusive",
              [("datasize", "%dU" % datasize), ("pair", "FALSE"), ("s", "A64_REG_ZR"), ("t", "{Rt}"), ("t2", "A64_REG_ZR"),
               ("n", "{Rn}")])
    for name, id, call in (("STLR", "SL", "a64_pseudo_str_imm"), ("LDAR", "LR", "a64_pseudo_ldr_imm")):
        entry("%s%s_%s%d_ldstord" % (name, suffix, id, size), "%s%s <%st>, [<Xn|SP>{, #0}]" % (name, suffix, r),
              call, "ls_imm",
              [("datasize", "%dU" % datasize), ("regsize", "%dU" % size), ("is_signed", "FALSE"), ("t", "{Rt}"),
               ("n", "{Rn}"), ("offset", "0U"), ("index", "A64Index_OFFSET"), ("access", "A64AccessType_ORDERED")])
for size, r in SIZES:
    for name in ("STXP", "STLXP"):
        entry("%s_SP%d_ldstexclp" % (name, size), "%s <Ws>, <%st1>, <%st2>, [<Xn|SP>{, #0}]" % (name, r, r),
              "a64_pseudo_stxr", "ls_exclusive",
              [("datasize", "%dU" % size), ("pair", "TRUE"), ("s", "{Rs}"), ("t", "{Rt}"), ("t2", "{Rt2}"), ("n", "{Rn}")])
    for name in ("LDXP", "LDAXP"):
        entry("%s_LP%d_ldstexclp" % (name, size), "%s <%st1>, <%st2>, [<Xn|SP>{, #0}]" % (name, r, r),
              "a64_pseudo_ldxr", "ls_exclusive",
              [("datasize", "%dU" % size), ("pair", "TRUE"), ("s", "A64_REG_ZR"), ("t", "{Rt}"), ("t2", "{Rt2}"),
               ("n", "{Rn}")])

entry("CLREX_BN_barriers", "CLREX {#<imm>}", "a64_pseudo_clrex", None, [])

# ---------------------------------------------------------------------------
# Exceptions, system registers and system instructions
# ---------------------------------------------------------------------------

for name in ("SVC", "HVC", "BRK"):
    entry("%s_EX_exception" % name, "%s #<imm>" % name, "a64_pseudo_" + name.lower(), "exception", [("imm16", "{imm16}")])
entry("ERET_64E_branch_reg", "ERET", "a64_pseudo_eret", None, [])
entry("MRS_RS_systemmove", "MRS <Xt>, <systemreg>", "a64_pseudo_mrs", "system",
      [("op0", "2U + {o0}"), ("op1", "{op1}"), ("crn", "{CRn}"), ("crm", "{CRm}"), ("op2", "{op2}"), ("t", "{Rt}")])
entry("MSR_SR_systemmove", "MSR <systemreg>, <Xt>", "a64_pseudo_msr", "system",
      [("op0", "2U + {o0}"), ("op1", "{op1}"), ("crn", "{CRn}"), ("crm", "{CRm}"), ("op2", "{op2}"), ("t", "{Rt}")])
entry("MSR_SI_pstate", "MSR <pstatefield>, #<imm>", "a64_pseudo_msr_imm", "system",
      [("op0", "0U"), ("op1", "{op1}"), ("crn", "4U"), ("crm", "{CRm}"), ("op2", "{op2}"), ("t", "A64_REG_ZR")])
entry("SYS_CR_systeminstrs", "SYS #<op1>, <Cn>, <Cm>, #<op2>{, <Xt>}", "a64_pseudo_msr", "system",
      [("op0", "1U"), ("op1", "{op1}"), ("crn", "{CRn}"), ("crm", "{CRm}"), ("op2", "{op2}"), ("t", "{Rt}")])
entry("SYSL_RC_systeminstrs", "SYSL <Xt>, #<op1>, <Cn>, <Cm>, #<op2>", "a64_pseudo_mrs", "system",
      [("op0", "1U"), ("op1", "{op1}"), ("crn", "{CRn}"), ("crm", "{CRm}"), ("op2", "{op2}"), ("t", "{Rt}")])
for name, call in (("WFI", "wfi"), ("WFE", "wfe"), ("SEV", "sev"), ("SEVL", "sevl")):
    entry("%s_HI_hints" % name, name, "a64_pseudo_" + call, None, [])
