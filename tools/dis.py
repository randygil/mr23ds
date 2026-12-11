#!/usr/bin/env python3
"""tiny MIPS disassembler for PS-X EXEs: dis.py <exe> <start hex> [count]"""
import struct, sys
REG = "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split()
SP = {0: "sll", 2: "srl", 3: "sra", 4: "sllv", 6: "srlv", 7: "srav", 8: "jr", 9: "jalr", 12: "syscall", 13: "break",
      16: "mfhi", 17: "mthi", 18: "mflo", 19: "mtlo", 24: "mult", 25: "multu", 26: "div", 27: "divu", 32: "add",
      33: "addu", 34: "sub", 35: "subu", 36: "and", 37: "or", 38: "xor", 39: "nor", 42: "slt", 43: "sltu"}
OPS = {2: "j", 3: "jal", 4: "beq", 5: "bne", 6: "blez", 7: "bgtz", 8: "addi", 9: "addiu", 10: "slti", 11: "sltiu",
       12: "andi", 13: "ori", 14: "xori", 15: "lui", 32: "lb", 33: "lh", 34: "lwl", 35: "lw", 36: "lbu", 37: "lhu",
       38: "lwr", 40: "sb", 41: "sh", 42: "swl", 43: "sw", 46: "swr", 50: "lwc2", 58: "swc2"}


def dis(pc, w):
    op, rs, rt, rd, sa, fn = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
    imm = w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if w == 0:
        return "nop"
    if op == 0:
        n = SP.get(fn, "?%d" % fn)
        if fn in (0, 2, 3):
            return "%s %s, %s, %d" % (n, REG[rd], REG[rt], sa)
        if fn == 8:
            return "jr %s" % REG[rs]
        if fn == 9:
            return "jalr %s" % REG[rs]
        if fn in (12, 13):
            return n
        return "%s %s, %s, %s" % (n, REG[rd], REG[rs], REG[rt])
    if op == 1:
        return "%s %s, 0x%08X" % ({0: "bltz", 1: "bgez", 16: "bltzal", 17: "bgezal"}.get(rt, "?"), REG[rs], pc + 4 + simm * 4)
    if op in (2, 3):
        return "%s 0x%08X" % (OPS[op], ((pc + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2))
    if op in (4, 5):
        return "%s %s, %s, 0x%08X" % (OPS[op], REG[rs], REG[rt], pc + 4 + simm * 4)
    if op in (6, 7):
        return "%s %s, 0x%08X" % (OPS[op], REG[rs], pc + 4 + simm * 4)
    if op == 15:
        return "lui %s, 0x%04X" % (REG[rt], imm)
    if op in (8, 9, 10, 11):
        return "%s %s, %s, %d" % (OPS[op], REG[rt], REG[rs], simm)
    if op in (12, 13, 14):
        return "%s %s, %s, 0x%04X" % (OPS[op], REG[rt], REG[rs], imm)
    if op in OPS:
        return "%s %s, %d(%s)" % (OPS[op], REG[rt] if op < 50 else "c2r%d" % rt, simm, REG[rs])
    if op == 16:
        return "cop0 %08X" % w
    if op == 18:
        return "cop2 %08X" % w
    return ".word 0x%08X" % w


d = open(sys.argv[1], "rb").read()
base = struct.unpack_from("<I", d, 0x18)[0] if d[:8] == b"PS-X EXE" else int(sys.argv[4], 16)
off = 0x800 if d[:8] == b"PS-X EXE" else 0
a = int(sys.argv[2], 16)
for k in range(int(sys.argv[3]) if len(sys.argv) > 3 else 32):
    w = struct.unpack_from("<I", d, off + a - base)[0]
    print("%08X: %08X  %s" % (a, w, dis(a, w)))
    a += 4
