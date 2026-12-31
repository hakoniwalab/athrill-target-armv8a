"""Instructions of the Cortex-A76 that need a feature check at execution."""

from glue_table import entry, register


for suffix, datasize, size in (("B", 8, 32), ("H", 16, 32), ("", 32, 32), ("", 64, 64)):
    entry("LDAPR%s_%dL_memop" % (suffix, size), "LDAPR%s <%st>, [<Xn|SP>{, #0}]" % (suffix, register(size)),
          "a64_pseudo_ldr_imm", "ls_imm",
          [("datasize", "%dU" % datasize), ("regsize", "%dU" % size), ("is_signed", "FALSE"), ("t", "{Rt}"),
           ("n", "{Rn}"), ("offset", "0U"), ("index", "A64Index_OFFSET"), ("access", "A64AccessType_ORDERED")],
          feature="LRCPC")


def atomic(name, encoding, bits, op, pair=False):
    r = register(max(32, bits))
    syntax = "%s <%ss>, <%st>, [<Xn|SP>]" % (name, r, r)
    if pair:
        syntax = "%s <%ss>, <%ss+1>, <%st>, <%st+1>, [<Xn|SP>]" % (name, r, r, r, r)
    entry(name + encoding, syntax, "a64_pseudo_atomic", "atomic",
          [("datasize", "%dU" % bits), ("op", "A64MemAtomic_" + op), ("pair", "TRUE" if pair else "FALSE"),
           ("s", "{Rs}"), ("t", "{Rt}"), ("n", "{Rn}")], feature="LSE")


for order in ("", "L", "A", "AL"):
    for suffix, bits in (("B", 8), ("H", 16), ("", 32), ("", 64)):
        size = max(32, bits)
        atomic("CAS" + order + suffix, "_C%d_comswap" % size, bits, "CAS")
        for op in ("ADD", "CLR", "EOR", "SET", "SMAX", "SMIN", "UMAX", "UMIN", "SWP"):
            name = op if op == "SWP" else "LD" + op
            atomic(name + order + suffix, "_%d_memop" % size, bits, op)
    for bits in (32, 64):
        atomic("CASP" + order, "_CP%d_comswappr" % bits, bits, "CAS", pair=True)
