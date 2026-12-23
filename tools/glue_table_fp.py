"""The glue table's floating-point and SIMD instructions (see glue_table.py)."""
from glue_table import IMM19, entry, flag

FMT = {"S": 32, "D": 64, "H": 16}


def u(value):
    return "%dU" % value


def rounding(letter):
    return {"N": "FPRounding_TIEEVEN", "P": "FPRounding_POSINF", "M": "FPRounding_NEGINF", "Z": "FPRounding_ZERO",
            "A": "FPRounding_TIEAWAY", "X": "A64_ROUNDING_CURRENT", "I": "A64_ROUNDING_CURRENT"}[letter]


DN = [("d", "{Rd}"), ("n", "{Rn}")]
DNM = DN + [("m", "{Rm}")]

# ---------------------------------------------------------------------------
# Scalar floating point
# ---------------------------------------------------------------------------

for t in ("S", "D"):
    size = ("fltsize", u(FMT[t]))
    r = "<%sd>, <%sn>" % (t, t)
    for name, op in (("FMUL", "MUL"), ("FDIV", "DIV"), ("FADD", "ADD"), ("FSUB", "SUB"), ("FMAX", "MAX"), ("FMIN", "MIN"),
                     ("FMAXNM", "MAXNM"), ("FMINNM", "MINNM"), ("FNMUL", "NMUL")):
        entry("%s_%s_floatdp2" % (name, t), "%s %s, <%sm>" % (name, r, t), "a64_pseudo_fp_binary", "fp_binary",
              [("op", "A64FPOp_" + op), size] + DNM)
    for name, neg_a, neg_n in (("FMADD", 0, 0), ("FMSUB", 0, 1), ("FNMADD", 1, 1), ("FNMSUB", 1, 0)):
        entry("%s_%s_floatdp3" % (name, t), "%s %s, <%sm>, <%sa>" % (name, r, t, t), "a64_pseudo_fp_muladd", "fp_muladd",
              [size, ("negate_a", flag(neg_a)), ("negate_n", flag(neg_n))] + DNM + [("a", "{Ra}")])
    for name, op, mode in [("FMOV", "MOV", "X"), ("FABS", "ABS", "X"), ("FNEG", "NEG", "X"), ("FSQRT", "SQRT", "X")] \
            + [("FRINT" + m, "RINTX" if m == "X" else "RINT", m) for m in "NPMZAXI"]:
        entry("%s_%s_floatdp1" % (name, t), "%s %s" % (name, r), "a64_pseudo_fp_unary", "fp_unary",
              [("op", "A64FPUnaryOp_" + op), ("rounding", rounding(mode)), size] + DN)
    for name, signal in (("FCMP", 0), ("FCMPE", 1)):
        for suffix, zero, m in (("", 0, "{Rm}"), ("Z", 1, "0U")):
            entry("%s_%s%s_floatcmp" % (name, t, suffix), "%s <%sn>, %s" % (name, t, "#0.0" if zero else "<%sm>" % t),
                  "a64_pseudo_fp_compare", "fp_compare",
                  [size, ("signal_all_nans", flag(signal)), ("with_zero", flag(zero)), ("n", "{Rn}"), ("m", m),
                   ("cond", "14U"), ("nzcv", "0U")])
    for name, signal in (("FCCMP", 0), ("FCCMPE", 1)):
        entry("%s_%s_floatccmp" % (name, t), "%s <%sn>, <%sm>, #<nzcv>, <cond>" % (name, t, t),
              "a64_pseudo_fp_compare", "fp_compare",
              [size, ("signal_all_nans", flag(signal)), ("with_zero", "FALSE"), ("n", "{Rn}"), ("m", "{Rm}"),
               ("cond", "{cond}"), ("nzcv", "{nzcv}")])
    entry("FCSEL_%s_floatsel" % t, "FCSEL %s, <%sm>, <cond>" % (r, t), "a64_pseudo_fcsel", "fp_select",
          [size] + DNM + [("cond", "{cond}")])
    entry("FMOV_%s_floatimm" % t, "FMOV <%sd>, #<imm>" % t, "a64_pseudo_fmov_imm", "fp_imm",
          [size, ("imm8", "{imm8}"), ("d", "{Rd}")])
    for i, x in ((32, "W"), (64, "X")):
        for sign in "SU":
            unsigned = ("is_unsigned", flag(sign == "U"))
            for m in "NPMZA":
                entry("FCVT%s%s_%d%s_float2int" % (m, sign, i, t), "FCVT%s%s <%sd>, <%sn>" % (m, sign, x, t),
                      "a64_pseudo_fp_to_integer", "fp_integer",
                      [("intsize", u(i)), size, unsigned, ("rounding", rounding(m)), ("fraction_bits", "0U")] + DN)
            entry("FCVTZ%s_%d%s_float2fix" % (sign, i, t), "FCVTZ%s <%sd>, <%sn>, #<fbits>" % (sign, x, t),
                  "a64_pseudo_fp_to_integer", "fp_integer",
                  [("intsize", u(i)), size, unsigned, ("rounding", rounding("Z")), ("fraction_bits", "64U - {scale}")] + DN,
                  "fracbits = 64 - UInt(scale);")
            for group, bits, text in (("float2int", "0U", ""), ("float2fix", "64U - {scale}", ", #<fbits>")):
                entry("%sCVTF_%s%d_%s" % (sign, t, i, group), "%sCVTF <%sd>, <%sn>%s" % (sign, t, x, text),
                      "a64_pseudo_integer_to_fp", "fp_integer",
                      [("intsize", u(i)), size, unsigned, ("rounding", rounding("X")), ("fraction_bits", bits)] + DN)
for source, target in (("S", "D"), ("S", "H"), ("D", "S"), ("D", "H"), ("H", "S"), ("H", "D")):
    entry("FCVT_%s%s_floatdp1" % (target, source), "FCVT <%sd>, <%sn>" % (target, source), "a64_pseudo_fcvt", "fp_precision",
          [("srcsize", u(FMT[source])), ("dstsize", u(FMT[target]))] + DN)
for id, text, direction, size, part in (
        ("32S", "<Wd>, <Sn>", "to", 32, 0), ("S32", "<Sd>, <Wn>", "from", 32, 0), ("64D", "<Xd>, <Dn>", "to", 64, 0),
        ("D64", "<Dd>, <Xn>", "from", 64, 0), ("64VX", "<Xd>, <Vn>.D[1]", "to", 64, 1), ("V64I", "<Vd>.D[1], <Xn>", "from", 64, 1)):
    entry("FMOV_%s_float2int" % id, "FMOV " + text, "a64_pseudo_fmov_%s_general" % direction, "fp_transfer",
          [("size", u(size)), ("part", u(part))] + DN)

# ---------------------------------------------------------------------------
# SIMD integer arithmetic. In the generated comments T is an arrangement, V a scalar's size.
# ---------------------------------------------------------------------------

VD = "<Vd>.<T>, <Vn>.<T>"
SD = "<V><d>, <V><n>"
ANY, NOT_D, ONLY_D, HS = 0xF, 0x7, 0x8, 0x6


def integer(id, syntax, op, unsigned, scalar, pairwise, element, sizes, Q, size):
    if element:
        source = [("index", "A64ElementIndex({size}, {H}, {L}, {M})")]
        m = [("m", "A64ElementRegister({size}, {M}, {Rm})")]
    else:
        source, m = [("index", "0U")], [("m", "{Rm}")]
    entry(id, syntax, "a64_pseudo_simd_integer", "simd_integer",
          [("op", "A64IntegerOp_" + op), ("is_unsigned", flag(unsigned)), ("scalar", flag(scalar)), ("pairwise", flag(pairwise)),
           ("by_element", flag(element))] + source + [("sizes", "0x%XU" % sizes), ("Q", Q), ("size", size)] + DN + m)


# (name, operation, unsigned, sizes of the vector form, sizes of the scalar form or None)
for name, op, unsigned, sizes, scalar_sizes in (
        ("SHADD", "HADD", 0, NOT_D, None), ("UHADD", "HADD", 1, NOT_D, None),
        ("SRHADD", "RHADD", 0, NOT_D, None), ("URHADD", "RHADD", 1, NOT_D, None),
        ("SHSUB", "HSUB", 0, NOT_D, None), ("UHSUB", "HSUB", 1, NOT_D, None),
        ("SQADD", "QADD", 0, ANY, ANY), ("UQADD", "QADD", 1, ANY, ANY),
        ("SQSUB", "QSUB", 0, ANY, ANY), ("UQSUB", "QSUB", 1, ANY, ANY),
        ("CMGT", "CMGT", 0, ANY, ONLY_D), ("CMHI", "CMGT", 1, ANY, ONLY_D),
        ("CMGE", "CMGE", 0, ANY, ONLY_D), ("CMHS", "CMGE", 1, ANY, ONLY_D),
        ("CMEQ", "CMEQ", 0, ANY, ONLY_D), ("CMTST", "CMTST", 0, ANY, ONLY_D),
        ("SSHL", "SHL", 0, ANY, ONLY_D), ("USHL", "SHL", 1, ANY, ONLY_D),
        ("SQSHL", "QSHL", 0, ANY, ANY), ("UQSHL", "QSHL", 1, ANY, ANY),
        ("SRSHL", "RSHL", 0, ANY, ONLY_D), ("URSHL", "RSHL", 1, ANY, ONLY_D),
        ("SQRSHL", "QRSHL", 0, ANY, ANY), ("UQRSHL", "QRSHL", 1, ANY, ANY),
        ("SMAX", "MAX", 0, NOT_D, None), ("UMAX", "MAX", 1, NOT_D, None),
        ("SMIN", "MIN", 0, NOT_D, None), ("UMIN", "MIN", 1, NOT_D, None),
        ("SABD", "ABD", 0, NOT_D, None), ("UABD", "ABD", 1, NOT_D, None),
        ("SABA", "ABA", 0, NOT_D, None), ("UABA", "ABA", 1, NOT_D, None),
        ("ADD", "ADD", 0, ANY, ONLY_D), ("SUB", "SUB", 0, ANY, ONLY_D),
        ("MLA", "MLA", 0, NOT_D, None), ("MLS", "MLS", 0, NOT_D, None),
        ("MUL", "MUL", 0, NOT_D, None), ("PMUL", "PMUL", 0, 0x1, None),
        ("SQDMULH", "QDMULH", 0, HS, HS), ("SQRDMULH", "QRDMULH", 0, HS, HS)):
    integer(name + "_asimdsame_only", "%s %s, <Vm>.<T>" % (name, VD), op, unsigned, 0, 0, 0, sizes, "{Q}", "{size}")
    if scalar_sizes is not None:
        integer(name + "_asisdsame_only", "%s %s, <V><m>" % (name, SD), op, unsigned, 1, 0, 0, scalar_sizes, "0U",
                "3U" if scalar_sizes == ONLY_D else "{size}")
for name, op, unsigned, sizes in (("ADDP", "ADD", 0, ANY), ("SMAXP", "MAX", 0, NOT_D), ("SMINP", "MIN", 0, NOT_D),
                                  ("UMAXP", "MAX", 1, NOT_D), ("UMINP", "MIN", 1, NOT_D)):
    integer(name + "_asimdsame_only", "%s %s, <Vm>.<T>" % (name, VD), op, unsigned, 0, 1, 0, sizes, "{Q}", "{size}")
for name, op in (("MUL", "MUL"), ("MLA", "MLA"), ("MLS", "MLS"), ("SQDMULH", "QDMULH"), ("SQRDMULH", "QRDMULH")):
    integer(name + "_asimdelem_R", "%s %s, <Vm>.<Ts>[<index>]" % (name, VD), op, 0, 0, 0, 1, HS, "{Q}", "{size}")
    if name.startswith("SQ"):
        integer(name + "_asisdelem_R", "%s %s, <Vm>.<Ts>[<index>]" % (name, SD), op, 0, 1, 0, 1, HS, "0U", "{size}")

for op in ("AND", "BIC", "ORR", "ORN", "EOR", "BSL", "BIT", "BIF"):
    entry(op + "_asimdsame_only", "%s %s, <Vm>.<T>" % (op, VD), "a64_pseudo_simd_logical", "simd_logical",
          [("op", "A64VectorLogic_" + op), ("Q", "{Q}")] + DNM)

# One register: (name, operation, vector sizes, scalar sizes or None, fixed vector size or None)
for name, op, group, sizes, scalar_sizes, fixed in (
        ("SUQADD", "SUQADD", "R", ANY, ANY, None), ("USQADD", "USQADD", "R", ANY, ANY, None),
        ("SQABS", "QABS", "R", ANY, ANY, None), ("SQNEG", "QNEG", "R", ANY, ANY, None),
        ("ABS", "ABS", "R", ANY, ONLY_D, None), ("NEG", "NEG", "R", ANY, ONLY_D, None),
        ("CLS", "CLS", "R", NOT_D, None, None), ("CLZ", "CLZ", "R", NOT_D, None, None),
        ("CNT", "CNT", "R", 0x1, None, None), ("NOT", "NOT", "R", 0x1, None, "0U"), ("RBIT", "RBIT", "R", 0x1, None, "0U"),
        ("CMGT", "CMGT0", "Z", ANY, ONLY_D, None), ("CMGE", "CMGE0", "Z", ANY, ONLY_D, None),
        ("CMEQ", "CMEQ0", "Z", ANY, ONLY_D, None), ("CMLE", "CMLE0", "Z", ANY, ONLY_D, None),
        ("CMLT", "CMLT0", "Z", ANY, ONLY_D, None)):
    tail = ", #0" if group == "Z" else ""
    entry("%s_asimdmisc_%s" % (name, group), "%s %s%s" % (name, VD, tail), "a64_pseudo_simd_unary", "simd_unary",
          [("op", "A64UnaryOp_" + op), ("scalar", "FALSE"), ("sizes", "0x%XU" % sizes), ("Q", "{Q}"),
           ("size", fixed or "{size}")] + DN)
    if scalar_sizes is not None:
        entry("%s_asisdmisc_%s" % (name, group), "%s %s%s" % (name, SD, tail), "a64_pseudo_simd_unary", "simd_unary",
              [("op", "A64UnaryOp_" + op), ("scalar", "TRUE"), ("sizes", "0x%XU" % scalar_sizes), ("Q", "0U"),
               ("size", "3U" if scalar_sizes == ONLY_D else "{size}")] + DN)
for container in (16, 32, 64):
    entry("REV%d_asimdmisc_R" % container, "REV%d %s" % (container, VD), "a64_pseudo_simd_reverse", "simd_reverse",
          [("container", u(container)), ("Q", "{Q}"), ("size", "{size}")] + DN)

# Shifts by an immediate: (name, operation, unsigned, rounding, accumulate, scalar sizes)
for name, op, unsigned, rnd, accumulate, scalar_sizes in (
        ("SSHR", "SHR", 0, 0, 0, ONLY_D), ("USHR", "SHR", 1, 0, 0, ONLY_D), ("SSRA", "SHR", 0, 0, 1, ONLY_D),
        ("USRA", "SHR", 1, 0, 1, ONLY_D), ("SRSHR", "SHR", 0, 1, 0, ONLY_D), ("URSHR", "SHR", 1, 1, 0, ONLY_D),
        ("SRSRA", "SHR", 0, 1, 1, ONLY_D), ("URSRA", "SHR", 1, 1, 1, ONLY_D), ("SHL", "SHL", 0, 0, 0, ONLY_D),
        ("SRI", "SRI", 0, 0, 0, ONLY_D), ("SLI", "SLI", 0, 0, 0, ONLY_D), ("SQSHL", "QSHL", 0, 0, 0, ANY),
        ("UQSHL", "QSHL", 1, 0, 0, ANY), ("SQSHLU", "QSHLU", 0, 0, 0, ANY)):
    for group, scalar, text, sizes, Q in (("asimdshf_R", 0, VD, ANY, "{Q}"), ("asisdshf_R", 1, SD, scalar_sizes, "0U")):
        entry("%s_%s" % (name, group), "%s %s, #<shift>" % (name, text), "a64_pseudo_simd_shift", "simd_shift",
              [("op", "A64ShiftOp_" + op), ("is_unsigned", flag(unsigned)), ("rounding", flag(rnd)),
               ("accumulate", flag(accumulate)), ("scalar", flag(scalar)), ("sizes", "0x%XU" % sizes), ("Q", Q),
               ("immh", "{immh}"), ("immb", "{immb}")] + DN)

# Narrowing
IMMEDIATE = "(({immh} << 3U) | {immb})"
NARROW_SHIFT = "(16U << A64ShiftSize({immh})) - " + IMMEDIATE
for name, narrow, rnd, scalar in (("SHRN", "TRUNCATE", 0, 0), ("RSHRN", "TRUNCATE", 1, 0), ("SQSHRN", "SIGNED", 0, 1),
                                  ("SQRSHRN", "SIGNED", 1, 1), ("UQSHRN", "UNSIGNED", 0, 1), ("UQRSHRN", "UNSIGNED", 1, 1),
                                  ("SQSHRUN", "SIGNED_TO_UNSIGNED", 0, 1), ("SQRSHRUN", "SIGNED_TO_UNSIGNED", 1, 1)):
    for group, is_scalar, text, Q in (("asimdshf_N", 0, "<Vd>.<Tb>, <Vn>.<Ta>", "{Q}"), ("asisdshf_N", 1, "<Vb><d>, <Va><n>", "0U")):
        if is_scalar and not scalar:
            continue
        entry("%s_%s" % (name, group), "%s%s %s, #<shift>" % (name, "" if is_scalar else "{2}", text), "a64_pseudo_simd_narrow",
              "simd_narrow",
              [("narrow", "A64Narrow_" + narrow), ("rounding", flag(rnd)), ("scalar", flag(is_scalar)), ("Q", Q),
               ("size", "A64ShiftSize({immh})"), ("shift", NARROW_SHIFT)] + DN, "shift = (2 * esize) - UInt(immh:immb);")
for name, narrow, scalar in (("XTN", "TRUNCATE", 0), ("SQXTN", "SIGNED", 1), ("UQXTN", "UNSIGNED", 1),
                             ("SQXTUN", "SIGNED_TO_UNSIGNED", 1)):
    for group, is_scalar, text, Q in (("asimdmisc_N", 0, "<Vd>.<Tb>, <Vn>.<Ta>", "{Q}"), ("asisdmisc_N", 1, "<Vb><d>, <Va><n>", "0U")):
        if is_scalar and not scalar:
            continue
        entry("%s_%s" % (name, group), "%s%s %s" % (name, "" if is_scalar else "{2}", text), "a64_pseudo_simd_narrow", "simd_narrow",
              [("narrow", "A64Narrow_" + narrow), ("rounding", "FALSE"), ("scalar", flag(is_scalar)), ("Q", Q),
               ("size", "{size}"), ("shift", "0U")] + DN)
for name, subtract, rnd in (("ADDHN", 0, 0), ("SUBHN", 1, 0), ("RADDHN", 0, 1), ("RSUBHN", 1, 1)):
    entry("%s_asimddiff_N" % name, "%s{2} <Vd>.<Tb>, <Vn>.<Ta>, <Vm>.<Ta>" % name, "a64_pseudo_simd_high_narrow",
          "simd_high_narrow", [("subtract", flag(subtract)), ("rounding", flag(rnd)), ("Q", "{Q}"), ("size", "{size}")] + DNM)

# Lengthening: (name, operation, unsigned, sizes, by element too, scalar too)
for name, op, unsigned, sizes, element, scalar in (
        ("SADDL", "ADDL", 0, NOT_D, 0, 0), ("UADDL", "ADDL", 1, NOT_D, 0, 0), ("SSUBL", "SUBL", 0, NOT_D, 0, 0),
        ("USUBL", "SUBL", 1, NOT_D, 0, 0), ("SABAL", "ABAL", 0, NOT_D, 0, 0), ("UABAL", "ABAL", 1, NOT_D, 0, 0),
        ("SABDL", "ABDL", 0, NOT_D, 0, 0), ("UABDL", "ABDL", 1, NOT_D, 0, 0), ("SMLAL", "MLAL", 0, NOT_D, 1, 0),
        ("UMLAL", "MLAL", 1, NOT_D, 1, 0), ("SMLSL", "MLSL", 0, NOT_D, 1, 0), ("UMLSL", "MLSL", 1, NOT_D, 1, 0),
        ("SMULL", "MULL", 0, NOT_D, 1, 0), ("UMULL", "MULL", 1, NOT_D, 1, 0), ("PMULL", "PMULL", 0, 0x1, 0, 0),
        ("SQDMLAL", "QDMLAL", 0, HS, 1, 1), ("SQDMLSL", "QDMLSL", 0, HS, 1, 1), ("SQDMULL", "QDMULL", 0, HS, 1, 1)):
    ids = [("asimddiff_L", 0, 0)]
    if element:
        ids.append(("asimdelem_L", 0, 1))
    if scalar:
        ids += [("asisddiff_only", 1, 0), ("asisdelem_L", 1, 1)]
    for group, is_scalar, by_element in ids:
        text = "<Va><d>, <Vb><n>, " if is_scalar else "<Vd>.<Ta>, <Vn>.<Tb>, "
        text += "<Vm>.<Ts>[<index>]" if by_element else ("<Vb><m>" if is_scalar else "<Vm>.<Tb>")
        entry("%s_%s" % (name, group), "%s%s %s" % (name, "" if is_scalar else "{2}", text), "a64_pseudo_simd_long", "simd_long",
              [("op", "A64LongOp_" + op), ("is_unsigned", flag(unsigned)), ("scalar", flag(is_scalar)),
               ("by_element", flag(by_element)), ("index", "A64ElementIndex({size}, {H}, {L}, {M})" if by_element else "0U"),
               ("sizes", "0x%XU" % (HS if by_element else sizes)), ("Q", "0U" if is_scalar else "{Q}"), ("size", "{size}")] + DN
              + [("m", "A64ElementRegister({size}, {M}, {Rm})" if by_element else "{Rm}")])
for name, subtract, unsigned in (("SADDW", 0, 0), ("UADDW", 0, 1), ("SSUBW", 1, 0), ("USUBW", 1, 1)):
    entry("%s_asimddiff_W" % name, "%s{2} <Vd>.<Ta>, <Vn>.<Ta>, <Vm>.<Tb>" % name, "a64_pseudo_simd_wide", "simd_wide",
          [("subtract", flag(subtract)), ("is_unsigned", flag(unsigned)), ("Q", "{Q}"), ("size", "{size}")] + DNM)
for name, unsigned in (("SSHLL", 0), ("USHLL", 1)):
    entry("%s_asimdshf_L" % name, "%s{2} <Vd>.<Ta>, <Vn>.<Tb>, #<shift>" % name, "a64_pseudo_simd_shift_long", "simd_shift_long",
          [("is_unsigned", flag(unsigned)), ("Q", "{Q}"), ("size", "A64ShiftSize({immh})"),
           ("shift", IMMEDIATE + " - (8U << A64ShiftSize({immh}))")] + DN, "shift = UInt(immh:immb) - esize;")
entry("SHLL_asimdmisc_S", "SHLL{2} <Vd>.<Ta>, <Vn>.<Tb>, #<shift>", "a64_pseudo_simd_shift_long", "simd_shift_long",
      [("is_unsigned", "TRUE"), ("Q", "{Q}"), ("size", "{size}"), ("shift", "8U << {size}")] + DN, "shift = esize;")
for name, unsigned, accumulate in (("SADDLP", 0, 0), ("UADDLP", 1, 0), ("SADALP", 0, 1), ("UADALP", 1, 1)):
    entry("%s_asimdmisc_P" % name, "%s <Vd>.<Ta>, <Vn>.<Tb>" % name, "a64_pseudo_simd_pair_long", "simd_pair_long",
          [("is_unsigned", flag(unsigned)), ("accumulate", flag(accumulate)), ("Q", "{Q}"), ("size", "{size}")] + DN)
for name, op, unsigned, is_long in (("ADDV", "ADD", 0, 0), ("SADDLV", "ADD", 0, 1), ("UADDLV", "ADD", 1, 1), ("SMAXV", "MAX", 0, 0),
                                    ("SMINV", "MIN", 0, 0), ("UMAXV", "MAX", 1, 0), ("UMINV", "MIN", 1, 0)):
    entry("%s_asimdall_only" % name, "%s <V><d>, <Vn>.<T>" % name, "a64_pseudo_simd_across", "simd_across",
          [("op", "A64IntegerOp_" + op), ("is_unsigned", flag(unsigned)), ("is_long", flag(is_long)), ("Q", "{Q}"),
           ("size", "{size}")] + DN)
entry("ADDP_asisdpair_only", "ADDP D<d>, <Vn>.2D", "a64_pseudo_simd_addp_scalar", "simd_register", DN)

# ---------------------------------------------------------------------------
# SIMD floating point (size = sz + 2)
# ---------------------------------------------------------------------------

SZ = "2U + {sz}"


def vector_fp(id, syntax, op, scalar, pairwise, element):
    entry(id, syntax, "a64_pseudo_simd_fp", "simd_fp",
          [("op", "A64FPOp_" + op), ("scalar", flag(scalar)), ("pairwise", flag(pairwise)), ("by_element", flag(element)),
           ("index", "A64ElementIndex(2U + {sz}, {H}, {L}, {M})" if element else "0U"),
           ("reserved", "({sz} & {L}) != 0U" if element else "FALSE"), ("Q", "0U" if scalar else "{Q}"), ("size", SZ)] + DN
          + [("m", "({M} << 4U) | {Rm}" if element else "{Rm}")])


for name, op, scalar in (("FMAXNM", "MAXNM", 0), ("FMLA", "MLA", 0), ("FADD", "ADD", 0), ("FMULX", "MULX", 1), ("FCMEQ", "CMEQ", 1),
                         ("FMAX", "MAX", 0), ("FRECPS", "RECPS", 1), ("FMINNM", "MINNM", 0), ("FMLS", "MLS", 0), ("FSUB", "SUB", 0),
                         ("FMIN", "MIN", 0), ("FRSQRTS", "RSQRTS", 1), ("FMUL", "MUL", 0), ("FCMGE", "CMGE", 1),
                         ("FACGE", "ACGE", 1), ("FDIV", "DIV", 0), ("FABD", "ABD", 1), ("FCMGT", "CMGT", 1), ("FACGT", "ACGT", 1)):
    vector_fp(name + "_asimdsame_only", "%s %s, <Vm>.<T>" % (name, VD), op, 0, 0, 0)
    if scalar:
        vector_fp(name + "_asisdsame_only", "%s %s, <V><m>" % (name, SD), op, 1, 0, 0)
for name, op in (("FMAXNMP", "MAXNM"), ("FADDP", "ADD"), ("FMAXP", "MAX"), ("FMINNMP", "MINNM"), ("FMINP", "MIN")):
    vector_fp(name + "_asimdsame_only", "%s %s, <Vm>.<T>" % (name, VD), op, 0, 1, 0)
    entry(name + "_asisdpair_only_SD", "%s <V><d>, <Vn>.<T>" % name, "a64_pseudo_simd_fp_reduce", "simd_fp_reduce",
          [("op", "A64FPOp_" + op), ("size", SZ), ("elements", "2U")] + DN)
for name, op in (("FMAXNMV", "MAXNM"), ("FMAXV", "MAX"), ("FMINNMV", "MINNM"), ("FMINV", "MIN")):
    entry(name + "_asimdall_only_SD", "%s S<d>, <Vn>.4S" % name, "a64_pseudo_simd_fp_reduce", "simd_fp_reduce",
          [("op", "A64FPOp_" + op), ("size", "2U"), ("elements", "4U")] + DN)
for name, op in (("FMLA", "MLA"), ("FMLS", "MLS"), ("FMUL", "MUL"), ("FMULX", "MULX")):
    vector_fp(name + "_asimdelem_R_SD", "%s %s, <Vm>.<Ts>[<index>]" % (name, VD), op, 0, 0, 1)
    vector_fp(name + "_asisdelem_R_SD", "%s %s, <Vm>.<Ts>[<index>]" % (name, SD), op, 1, 0, 1)

for group, scalar, text, Q in (("asimdmisc", 0, VD, "{Q}"), ("asisdmisc", 1, SD, "0U")):
    shape = [("scalar", flag(scalar)), ("Q", Q), ("size", SZ)] + DN
    for name, op, swap in (("FCMGT", "CMGT", 0), ("FCMEQ", "CMEQ", 0), ("FCMLT", "CMGT", 1), ("FCMGE", "CMGE", 0), ("FCMLE", "CMGE", 1)):
        entry("%s_%s_FZ" % (name, group), "%s %s, #0.0" % (name, text), "a64_pseudo_simd_fp_compare_zero", "simd_fp_compare_zero",
              [("op", "A64FPOp_" + op), ("zero_first", flag(swap))] + shape)
    unary = [("FRECPE", "RECPE", "X"), ("FRSQRTE", "RSQRTE", "X")]
    if scalar:
        unary += [("FRECPX", "RECPX", "X")]
    else:
        unary += [("FABS", "ABS", "X"), ("FNEG", "NEG", "X"), ("FSQRT", "SQRT", "X"), ("URECPE", "URECPE", "X"),
                  ("URSQRTE", "URSQRTE", "X")]
        unary += [("FRINT" + m, "RINTX" if m == "X" else "RINT", m) for m in "NPMZAXI"]
    for name, op, mode in unary:
        entry("%s_%s_R" % (name, group), "%s %s" % (name, text), "a64_pseudo_simd_fp_unary", "simd_fp_unary",
              [("op", "A64FPUnaryOp_" + op), ("rounding", rounding(mode))] + shape)
    for sign in "SU":
        for name, to_fp, mode in [("FCVT%s%s" % (m, sign), 0, m) for m in "NPMZA"] + [(sign + "CVTF", 1, "X")]:
            entry("%s_%s_R" % (name, group), "%s %s" % (name, text), "a64_pseudo_simd_fp_integer", "simd_fp_integer",
                  [("to_fp", flag(to_fp)), ("is_unsigned", flag(sign == "U")), ("rounding", rounding(mode)),
                   ("fraction_bits", "0U")] + shape)
        shift_group = group.replace("misc", "shf")
        for name, to_fp, mode in (("FCVTZ" + sign, 0, "Z"), (sign + "CVTF", 1, "X")):
            entry("%s_%s_C" % (name, shift_group), "%s %s, #<fbits>" % (name, text), "a64_pseudo_simd_fp_integer", "simd_fp_integer",
                  [("to_fp", flag(to_fp)), ("is_unsigned", flag(sign == "U")), ("rounding", rounding(mode)),
                   ("fraction_bits", NARROW_SHIFT), ("scalar", flag(scalar)), ("Q", Q), ("size", "A64ShiftSize({immh})")] + DN,
                  "fracbits = (esize * 2) - UInt(immh:immb);")
for name, id, size, scalar, odd in (("FCVTN{2}", "FCVTN_asimdmisc_N", "1U + {sz}", 0, 0), ("FCVTXN{2}", "FCVTXN_asimdmisc_N", "2U", 0, 1),
                                    ("FCVTXN", "FCVTXN_asisdmisc_N", "2U", 1, 1)):
    entry(id, "%s %s" % (name, "<Vb><d>, <Va><n>" if scalar else "<Vd>.<Tb>, <Vn>.<Ta>"), "a64_pseudo_simd_fcvtn", "simd_fp_precision",
          [("Q", "0U" if scalar else "{Q}"), ("size", size), ("scalar", flag(scalar)), ("round_to_odd", flag(odd))] + DN)
entry("FCVTL_asimdmisc_L", "FCVTL{2} <Vd>.<Ta>, <Vn>.<Tb>", "a64_pseudo_simd_fcvtl", "simd_fp_precision",
      [("Q", "{Q}"), ("size", "1U + {sz}"), ("scalar", "FALSE"), ("round_to_odd", "FALSE")] + DN)

# ---------------------------------------------------------------------------
# SIMD moves and permutations
# ---------------------------------------------------------------------------

for id, text, scalar, general, Q in (("DUP_asisdone_only", "<V><d>, <Vn>.<T>[<index>]", 1, 0, "0U"),
                                     ("DUP_asimdins_DV_v", "<Vd>.<T>, <Vn>.<Ts>[<index>]", 0, 0, "{Q}"),
                                     ("DUP_asimdins_DR_r", "<Vd>.<T>, <R><n>", 0, 1, "{Q}")):
    entry(id, "DUP " + text, "a64_pseudo_simd_dup", "simd_dup",
          [("scalar", flag(scalar)), ("from_general", flag(general)), ("Q", Q), ("imm5", "{imm5}")] + DN)
entry("INS_asimdins_IR_r", "INS <Vd>.<Ts>[<index>], <R><n>", "a64_pseudo_simd_ins", "simd_ins",
      [("from_general", "TRUE"), ("imm5", "{imm5}"), ("imm4", "0U")] + DN)
entry("INS_asimdins_IV_v", "INS <Vd>.<Ts>[<index1>], <Vn>.<Ts>[<index2>]", "a64_pseudo_simd_ins", "simd_ins",
      [("from_general", "FALSE"), ("imm5", "{imm5}"), ("imm4", "{imm4}")] + DN)
for name, signed, w_sizes, x_sizes in (("SMOV", 1, 0x3, 0x7), ("UMOV", 0, 0x7, 0x8)):
    for size, letter, sizes in ((32, "W", w_sizes), (64, "X", x_sizes)):
        entry("%s_asimdins_%s_%s" % (name, letter, letter.lower()), "%s <%sd>, <Vn>.<Ts>[<index>]" % (name, letter),
              "a64_pseudo_simd_to_general", "simd_to_general",
              [("is_signed", flag(signed)), ("regsize", u(size)), ("sizes", "0x%XU" % sizes), ("imm5", "{imm5}")] + DN)
for op in ("UZP", "TRN", "ZIP"):
    for part in (1, 2):
        entry("%s%d_asimdperm_only" % (op, part), "%s%d %s, <Vm>.<T>" % (op, part, VD), "a64_pseudo_simd_permute", "simd_permute",
              [("op", "A64Permutation_" + op), ("part", u(part - 1)), ("Q", "{Q}"), ("size", "{size}")] + DNM)
entry("EXT_asimdext_only", "EXT %s, <Vm>.<T>, #<index>" % VD, "a64_pseudo_simd_ext", "simd_extract",
      [("Q", "{Q}"), ("position", "{imm4}")] + DNM)
for registers in (1, 2, 3, 4):
    for name, extension in (("TBL", 0), ("TBX", 1)):
        entry("%s_asimdtbl_L%d_%d" % (name, registers, registers), "%s <Vd>.<Ta>, { <Vn>.16B ... }, <Vm>.<Ta>" % name,
              "a64_pseudo_simd_table", "simd_table",
              [("extension", flag(extension)), ("registers", u(registers)), ("Q", "{Q}")] + DNM)
IMM8 = "({a} << 7U) | ({b} << 6U) | ({c} << 5U) | ({d} << 4U) | ({e} << 3U) | ({f} << 2U) | ({g} << 1U) | {h}"
for id, operation, Q, op, cmode in (
        ("MOVI_asimdimm_L_sl", "MOVI", "{Q}", 0, "{cmode}"), ("MOVI_asimdimm_L_hl", "MOVI", "{Q}", 0, "{cmode}"),
        ("MOVI_asimdimm_M_sm", "MOVI", "{Q}", 0, "{cmode}"), ("MOVI_asimdimm_N_b", "MOVI", "{Q}", 0, "14U"),
        ("MOVI_asimdimm_D_ds", "MOVI", "0U", 1, "14U"), ("MOVI_asimdimm_D2_d", "MOVI", "1U", 1, "14U"),
        ("FMOV_asimdimm_S_s", "MOVI", "{Q}", 0, "15U"), ("FMOV_asimdimm_D2_d", "MOVI", "1U", 1, "15U"),
        ("MVNI_asimdimm_L_sl", "MVNI", "{Q}", 1, "{cmode}"), ("MVNI_asimdimm_L_hl", "MVNI", "{Q}", 1, "{cmode}"),
        ("MVNI_asimdimm_M_sm", "MVNI", "{Q}", 1, "{cmode}"), ("ORR_asimdimm_L_sl", "ORR", "{Q}", 0, "{cmode}"),
        ("ORR_asimdimm_L_hl", "ORR", "{Q}", 0, "{cmode}"), ("BIC_asimdimm_L_sl", "BIC", "{Q}", 1, "{cmode}"),
        ("BIC_asimdimm_L_hl", "BIC", "{Q}", 1, "{cmode}")):
    entry(id, "%s <Vd>.<T>, #<imm>" % id.split("_")[0], "a64_pseudo_simd_imm", "simd_imm",
          [("operation", "A64ImmediateOp_" + operation), ("Q", Q), ("op", u(op)), ("cmode", cmode), ("imm8", IMM8), ("d", "{Rd}")])

# ---------------------------------------------------------------------------
# Loads and stores of the SIMD&FP registers
# ---------------------------------------------------------------------------

BITS = {"B": 8, "H": 16, "S": 32, "D": 64, "Q": 128}
TN = [("t", "{Rt}"), ("n", "{Rn}")]
SIMM9 = "A64SignExtend({imm9}, 9U, 64U)"
for scale, t in enumerate("BHSDQ"):
    for name, load in (("STR", 0), ("LDR", 1)):
        head = [("load", flag(load)), ("datasize", u(BITS[t]))] + TN
        for mnemonic, group, address, offset, index in (
                (name, "ldst_pos", "[<Xn|SP>{, #<pimm>}]", "(uint64){imm12} << %dU" % scale, "OFFSET"),
                (name, "ldst_immpre", "[<Xn|SP>, #<simm>]!", SIMM9, "PRE"),
                (name, "ldst_immpost", "[<Xn|SP>], #<simm>", SIMM9, "POST"),
                (name[:2] + "U" + name[2:], "ldst_unscaled", "[<Xn|SP>{, #<simm>}]", SIMM9, "OFFSET")):
            entry("%s_%s_%s" % (mnemonic, t, group), "%s <%st>, %s" % (mnemonic, t, address), "a64_pseudo_simd_ls_imm", "simd_ls_imm",
                  head + [("offset", offset), ("index", "A64Index_" + index)])
        entry("%s_%s_ldst_regoff" % (name, t), "%s <%st>, [<Xn|SP>, (<Wm>|<Xm>){, <extend> {<amount>}}]" % (name, t),
              "a64_pseudo_simd_ls_reg", "simd_ls_reg",
              head + [("m", "{Rm}"), ("extend_type", "(A64ExtendType){option}"), ("shift", "{S} * %dU" % scale if scale else "0U")])
        if t == "B":
            entry("%s_BL_ldst_regoff" % name, "%s <Bt>, [<Xn|SP>, <Xm>{, LSL <amount>}]" % name,
                  "a64_pseudo_simd_ls_reg", "simd_ls_reg",
                  head + [("m", "{Rm}"), ("extend_type", "A64ExtendType_UXTX"), ("shift", "0U")])
for scale, t in ((2, "S"), (3, "D"), (4, "Q")):
    entry("LDR_%s_loadlit" % t, "LDR <%st>, <label>" % t, "a64_pseudo_simd_ldr_lit", "simd_ls_lit",
          [("datasize", u(BITS[t])), ("t", "{Rt}"), ("offset", IMM19)])
    for name, load in (("STP", 0), ("LDP", 1)):
        for mnemonic, group, address, index in ((name, "ldstpair_off", "[<Xn|SP>{, #<imm>}]", "OFFSET"),
                                                (name, "ldstpair_pre", "[<Xn|SP>, #<imm>]!", "PRE"),
                                                (name, "ldstpair_post", "[<Xn|SP>], #<imm>", "POST"),
                                                (name[:2] + "N" + name[2:], "ldstnapair_offs", "[<Xn|SP>{, #<imm>}]", "OFFSET")):
            entry("%s_%s_%s" % (mnemonic, t, group), "%s <%st1>, <%st2>, %s" % (mnemonic, t, t, address),
                  "a64_pseudo_simd_ls_pair", "simd_ls_pair",
                  [("load", flag(load)), ("datasize", u(BITS[t]))] + [("t", "{Rt}"), ("t2", "{Rt2}"), ("n", "{Rn}"),
                   ("offset", "A64SignExtend({imm7}, 7U, 64U) << %dU" % scale), ("index", "A64Index_" + index)])

# Structures. Without write-back; then by the bytes transferred (Rm is 31); then by a register.
BACK = ("[<Xn|SP>]", "[<Xn|SP>], <imm>", "[<Xn|SP>], <Xm>")
for op, load in (("ST", 0), ("LD", 1)):
    for registers in (1, 2, 3, 4):
        kinds = [(1, registers, 1, ("%dv" % registers, "i%d" % registers, "r%d" % registers))]
        if registers > 1:
            kinds.append((registers, 1, registers, (None, "i", "r")))
        for n, repeat, selem, suffixes in kinds:
            for back, suffix in enumerate(suffixes):
                id = "%s%d_asisdlse%s_%s%d" % (op, n, "p" if back else "", "I" if back == 1 else "R", registers)
                entry(id + ("_" + suffix if suffix else ""), "%s%d { <Vt>.<T> ... }, %s" % (op, n, BACK[back]),
                      "a64_pseudo_simd_ls_multiple", "simd_ls_multiple",
                      [("load", flag(load)), ("repeat", u(repeat)), ("selem", u(selem)), ("wback", flag(back)), ("Q", "{Q}"),
                       ("size", "{size}")] + TN + [("m", "{Rm}" if back == 2 else "A64_REG_ZR")])
        for size, t, index, reserved in ((0, "B", "({Q} << 3U) | ({S} << 2U) | {size}", "FALSE"),
                                         (1, "H", "({Q} << 2U) | ({S} << 1U) | ({size} >> 1U)", "({size} & 1U) != 0U"),
                                         (2, "S", "({Q} << 1U) | {S}", "FALSE"), (3, "D", "{Q}", "FALSE")):
            for back, suffix in enumerate(("%d%s", "i%d%s", "r%d%s")):
                id = "%s%d_asisdlso%s_%s%s%d_%s" % (op, registers, "p" if back else "", t, "X" if back == 2 else "", registers,
                                                   suffix % (registers, t.lower()))
                entry(id, "%s%d { <Vt>.%s ... }[<index>], %s" % (op, registers, t, BACK[back]),
                      "a64_pseudo_simd_ls_single", "simd_ls_single",
                      [("load", flag(load)), ("selem", u(registers)), ("wback", flag(back)), ("reserved", reserved), ("size", u(size)),
                       ("index", index)] + TN + [("m", "{Rm}" if back == 2 else "A64_REG_ZR")])
for registers in (1, 2, 3, 4):
    for back, id in enumerate(("LD%dR_asisdlso_R%d", "LD%dR_asisdlsop_R%d_i", "LD%dR_asisdlsop_RX%d_r")):
        entry(id % (registers, registers), "LD%dR { <Vt>.<T> ... }, %s" % (registers, BACK[back]),
              "a64_pseudo_simd_ls_replicate", "simd_ls_replicate",
              [("selem", u(registers)), ("wback", flag(back)), ("Q", "{Q}"), ("size", "{size}")] + TN
              + [("m", "{Rm}" if back == 2 else "A64_REG_ZR")])
