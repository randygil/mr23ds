import re
#!/usr/bin/env python3
"""MIPS R3000A -> C static recompiler for the mr23ds runtime.

usage:
  recomp.py --exe SLUS_009.17 --out build/gen [--seeds seeds.txt]
            [--overlay name:base:file[:fileoffset[:size]] ...] [--comments]

The output is plain C (one function per guest function) plus address tables.
Code that is not found here still runs, through the runtime's interpreter; the
runtime logs those addresses so they can be fed back with --seeds.
"""
import argparse
import os
import struct
import sys

# ---------------------------------------------------------------- decoding

def s16(v):
    return v - 0x10000 if v & 0x8000 else v


class Ins:
    __slots__ = ("pc", "w", "op", "rs", "rt", "rd", "sa", "fn", "imm", "immu")

    def __init__(self, pc, w):
        self.pc = pc
        self.w = w
        self.op = w >> 26
        self.rs = (w >> 21) & 31
        self.rt = (w >> 16) & 31
        self.rd = (w >> 11) & 31
        self.sa = (w >> 6) & 31
        self.fn = w & 63
        self.immu = w & 0xFFFF
        self.imm = s16(w & 0xFFFF)

    @property
    def btarget(self):
        return (self.pc + 4 + (self.imm << 2)) & 0xFFFFFFFF

    @property
    def jtarget(self):
        return ((self.pc + 4) & 0xF0000000) | ((self.w & 0x03FFFFFF) << 2)

    # classification
    def is_cond_branch(self):
        if self.op in (4, 5, 6, 7):
            return not (self.op == 4 and self.rs == self.rt)
        if self.op == 1:
            return self.rt in (0, 1)
        return False

    def is_branch_always(self):
        return self.op == 4 and self.rs == self.rt

    def is_branch_link(self):
        return self.op == 1 and self.rt in (0x10, 0x11)

    def is_j(self):
        return self.op == 2

    def is_jal(self):
        return self.op == 3

    def is_jr(self):
        return self.op == 0 and self.fn == 8

    def is_jalr(self):
        return self.op == 0 and self.fn == 9

    def has_delay(self):
        return (self.op in (2, 3, 4, 5, 6, 7) or (self.op == 1 and self.rt in (0, 1, 0x10, 0x11))
                or (self.op == 0 and self.fn in (8, 9)))

    def falls_through(self):
        """after the instruction (and its delay slot) execution can continue"""
        return not (self.is_j() or self.is_jr() or self.is_branch_always())


SPECIAL_OK = {0, 2, 3, 4, 6, 7, 8, 9, 12, 13, 16, 17, 18, 19, 24, 25, 26, 27,
              32, 33, 34, 35, 36, 37, 38, 39, 42, 43}
OPS_OK = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
          32, 33, 34, 35, 36, 37, 38, 40, 41, 42, 43, 46, 50, 58}


def valid(i):
    if i.op == 0:
        return i.fn in SPECIAL_OK
    if i.op == 1:
        return i.rt in (0, 1, 0x10, 0x11)
    if i.op == 16:
        return i.rs in (0, 4) or (i.rs == 16 and i.fn == 16)
    if i.op == 18:
        return True
    return i.op in OPS_OK


def dest_reg(i):
    """GPR written by a non-control instruction, or -1"""
    if i.op == 0:
        if i.fn in (8, 12, 13, 17, 19, 24, 25, 26, 27):
            return -1
        return i.rd
    if i.op in (8, 9, 10, 11, 12, 13, 14, 15, 32, 33, 34, 35, 36, 37, 38):
        return i.rt
    if i.op in (16, 18):
        return i.rt if i.rs in (0, 2) else -1
    return -1


# ---------------------------------------------------------------- image

class Unit:
    """a block of code at a fixed address: the boot executable or an overlay"""

    def __init__(self, name, base, data, prefix):
        self.name = name
        self.base = base
        self.data = data
        self.end = base + (len(data) & ~3)
        self.prefix = prefix
        self.starts = set()
        self.funcs = {}       # start -> Func
        self.cache = {}

    def has(self, a):
        return self.base <= a < self.end and not (a & 3)

    def word(self, a):
        o = a - self.base
        if o < 0 or o + 4 > len(self.data):
            return 0            # a delay slot past the end of the unit
        return struct.unpack_from("<I", self.data, o)[0]

    def ins(self, a):
        i = self.cache.get(a)
        if i is None:
            i = self.cache[a] = Ins(a, self.word(a))
        return i

    def cname(self, a):
        return "%s%08X" % (self.prefix, a)


class Func:
    def __init__(self, start):
        self.start = start
        self.body = set()
        self.calls = set()
        self.tables = {}      # jr pc -> [targets]
        self.bad = 0
        self.labels = set()


# ---------------------------------------------------------------- jump tables

def find_jump_table(u, pc):
    """jr at pc: recover a compiler switch table. Returns list of targets or None."""
    jr = u.ins(pc)
    lo = max(u.base, pc - 4 * 24)
    regs = {}                 # reg -> ('c', value) | ('i', base) | ('t', table)
    bound = None
    a = lo
    while a < pc:
        i = u.ins(a)
        a += 4
        if i.op == 15:                                   # lui
            regs[i.rt] = ('c', (i.immu << 16) & 0xFFFFFFFF)
            continue
        if i.op in (8, 9):                               # addi(u)
            s = regs.get(i.rs)
            if s and s[0] == 'c':
                regs[i.rt] = ('c', (s[1] + i.imm) & 0xFFFFFFFF)
            elif s and s[0] == 'i':
                regs[i.rt] = ('i', (s[1] + i.imm) & 0xFFFFFFFF)
            else:
                regs.pop(i.rt, None)
            continue
        if i.op == 13:                                   # ori
            s = regs.get(i.rs)
            if s and s[0] == 'c':
                regs[i.rt] = ('c', s[1] | i.immu)
            else:
                regs.pop(i.rt, None)
            continue
        if i.op == 0 and i.fn in (32, 33):               # add(u)
            s, t = regs.get(i.rs), regs.get(i.rt)
            if s and s[0] == 'c' and not (t and t[0] == 'c'):
                regs[i.rd] = ('i', s[1])
            elif t and t[0] == 'c' and not (s and s[0] == 'c'):
                regs[i.rd] = ('i', t[1])
            else:
                regs.pop(i.rd, None)
            continue
        if i.op == 35:                                   # lw
            s = regs.get(i.rs)
            if s and s[0] == 'i':
                regs[i.rt] = ('t', (s[1] + i.imm) & 0xFFFFFFFF)
            else:
                regs.pop(i.rt, None)
            continue
        if i.op == 11:                                   # sltiu: the bound check
            bound = i.immu
            regs.pop(i.rt, None)
            continue
        d = dest_reg(i)
        if d >= 0:
            regs.pop(d, None)
    # the delay slot cannot redefine the target, the register is read first
    s = regs.get(jr.rs)
    if not s or s[0] != 't':
        return None
    table = s[1]
    if not u.has(table):
        return None
    n = bound if bound and bound <= 1024 else 1024
    out = []
    for k in range(n):
        ta = table + 4 * k
        if not u.has(ta):
            break
        t = u.word(ta)
        if not u.has(t):
            break
        # an unbounded table ends where the entries stop looking like nearby code
        if bound is None and abs(t - pc) > 0x8000:
            break
        out.append(t)
    return out or None


# ---------------------------------------------------------------- exploration

def explore(u, start, all_starts):
    """walk the code reachable from start without crossing calls"""
    f = Func(start)
    work = [start]
    body = f.body
    while work:
        pc = work.pop()
        while True:
            if pc in body:
                break
            if pc != start and pc in all_starts:
                break                          # another function: tail call at emission
            if not u.has(pc):
                f.bad += 1
                break
            i = u.ins(pc)
            if not valid(i):
                f.bad += 1
                break
            body.add(pc)
            if not i.has_delay():
                pc += 4
                continue
            ds = pc + 4
            if not u.has(ds) or u.ins(ds).has_delay() or not valid(u.ins(ds)):
                f.bad += 1
                break
            body.add(ds)
            if i.is_cond_branch() or i.is_branch_always() or i.is_branch_link():
                t = i.btarget
                if i.is_branch_link():
                    f.calls.add(t)
                elif t == start or t not in all_starts:
                    work.append(t)
                if i.is_branch_always():
                    break
            elif i.is_j():
                t = i.jtarget
                if t == start or t not in all_starts:
                    if u.has(t):
                        work.append(t)
                break
            elif i.is_jal():
                f.calls.add(i.jtarget)
            elif i.is_jr():
                if i.rs != 31:
                    tbl = find_jump_table(u, pc)
                    if tbl:
                        f.tables[pc] = tbl
                        for t in tbl:
                            if t == start or t not in all_starts:
                                work.append(t)
                break
            pc += 8
    return f


def discover(u, seeds, quiet=False):
    starts = set(a for a, owner in seeds if u.has(a) and owner in (None, u.name))
    explored = {}
    covered = set()

    def closure():
        todo = [a for a in starts if a not in explored]
        while todo:
            a = todo.pop()
            if a in explored:
                continue
            f = explore(u, a, starts)
            explored[a] = f
            covered.update(f.body)
            for t in f.calls:
                if u.has(t) and t not in starts:
                    starts.add(t)
                    todo.append(t)

    closure()
    n_calls = len(starts)

    def after_terminator(a):
        """is a the first instruction after a function end (skipping padding)?"""
        p = a - 4
        while p >= u.base and u.word(p) == 0 and p > a - 4 * 8:
            p -= 4
        # p is the delay slot of the terminator, or padding ended right at one
        for q in (p - 4, p):
            if q >= u.base:
                i = u.ins(q)
                if i.is_jr() or i.is_j() or i.is_branch_always():
                    if q + 4 < a or q + 4 == p:
                        return True
        return False

    def plausible(a):
        f = explore(u, a, starts)
        if f.bad or len(f.body) < 2:
            return None
        # every path must end in real code: reject bodies made of zero words
        if all(u.word(x) == 0 for x in f.body):
            return None
        return f

    # stack-frame prologues in the gaps that are still unexplored
    n_gap = 0
    a = u.base
    while a < u.end:
        if a not in covered and a not in starts:
            w = u.word(a)
            if (w >> 16) == 0x27BD and (w & 0x8000) and after_terminator(a) and plausible(a):
                starts.add(a)
                n_gap += 1
                closure()
        a += 4

    # function pointers stored in data (callbacks, tables)
    weak = set()
    for off in range(0, len(u.data) & ~3, 4):
        v = struct.unpack_from("<I", u.data, off)[0]
        if (v >> 24) != (u.base >> 24) or not u.has(v) or v in starts or v in covered:
            continue
        if u.base + off in covered:
            continue
        if not after_terminator(v):
            continue
        if plausible(v):
            starts.add(v)
            weak.add(v)
    closure()
    # switch cases look like function pointers too: give them back to their function
    while True:
        targets = set()
        for a in starts:
            f = explore(u, a, starts)
            for tbl in f.tables.values():
                targets.update(tbl)
        demote = weak & targets
        if not demote:
            break
        starts -= demote
        weak -= demote
    n_ptr = len(weak)

    # final pass with the complete set of starts
    u.starts = starts
    u.funcs = {}
    for a in sorted(starts):
        f = explore(u, a, starts)
        if a not in f.body:
            continue
        u.funcs[a] = f
    if not quiet:
        ins = set()
        for f in u.funcs.values():
            ins.update(f.body)
        print("[recomp] %s: %d functions (%d by calls, %d by pointers, %d by prologue), %d instructions"
              % (u.name, len(u.funcs), n_calls, n_ptr, n_gap, len(ins)))


# ---------------------------------------------------------------- emission

def R(r):
    return "0u" if r == 0 else "c->r[%d]" % r


def addr(i):
    if i.rs == 0:
        return "0x%08Xu" % (i.imm & 0xFFFFFFFF)
    if i.imm == 0:
        return R(i.rs)
    if i.imm > 0:
        return "(%s + 0x%Xu)" % (R(i.rs), i.imm)
    return "(%s - 0x%Xu)" % (R(i.rs), -i.imm)


COP0 = {8: "c->badvaddr", 12: "c->sr", 13: "c->cause", 14: "c->epc", 15: "0x00000002u"}


def single(i):
    """C for one non-control instruction ('' for a no-op)"""
    op, fn, rs, rt, rd, sa = i.op, i.fn, i.rs, i.rt, i.rd, i.sa
    RS, RT, RD = R(rs), R(rt), R(rd)
    if op == 0:
        if fn == 0:
            return "" if rd == 0 else ("%s = %s;" % (RD, RT) if sa == 0 else "%s = %s << %d;" % (RD, RT, sa))
        if fn == 2:
            return "" if rd == 0 else "%s = %s >> %d;" % (RD, RT, sa)
        if fn == 3:
            return "" if rd == 0 else "%s = (u32)((s32)%s >> %d);" % (RD, RT, sa)
        if fn == 4:
            return "" if rd == 0 else "%s = %s << (%s & 31u);" % (RD, RT, RS)
        if fn == 6:
            return "" if rd == 0 else "%s = %s >> (%s & 31u);" % (RD, RT, RS)
        if fn == 7:
            return "" if rd == 0 else "%s = (u32)((s32)%s >> (%s & 31u));" % (RD, RT, RS)
        if fn == 12:
            return "rt_syscall(c, 0x%08Xu);" % i.pc
        if fn == 13:
            return "rt_break(c, 0x%08Xu);" % i.pc
        if fn == 16:
            return "" if rd == 0 else "%s = c->hi;" % RD
        if fn == 17:
            return "c->hi = %s;" % RS
        if fn == 18:
            return "" if rd == 0 else "%s = c->lo;" % RD
        if fn == 19:
            return "c->lo = %s;" % RS
        if fn == 24:
            return "{ s64 _r = (s64)(s32)%s * (s32)%s; c->lo = (u32)_r; c->hi = (u32)((u64)_r >> 32); }" % (RS, RT)
        if fn == 25:
            return "{ u64 _r = (u64)%s * %s; c->lo = (u32)_r; c->hi = (u32)(_r >> 32); }" % (RS, RT)
        if fn == 26:
            return "rt_div(c, %s, %s);" % (RS, RT)
        if fn == 27:
            return "rt_divu(c, %s, %s);" % (RS, RT)
        if fn in (32, 33):
            if rd == 0:
                return ""
            if rt == 0:
                return "%s = %s;" % (RD, RS)
            if rs == 0:
                return "%s = %s;" % (RD, RT)
            return "%s = %s + %s;" % (RD, RS, RT)
        if fn in (34, 35):
            return "" if rd == 0 else "%s = %s - %s;" % (RD, RS, RT)
        if fn == 36:
            return "" if rd == 0 else "%s = %s & %s;" % (RD, RS, RT)
        if fn == 37:
            if rd == 0:
                return ""
            if rs == 0:
                return "%s = %s;" % (RD, RT)
            if rt == 0:
                return "%s = %s;" % (RD, RS)
            return "%s = %s | %s;" % (RD, RS, RT)
        if fn == 38:
            return "" if rd == 0 else "%s = %s ^ %s;" % (RD, RS, RT)
        if fn == 39:
            return "" if rd == 0 else "%s = ~(%s | %s);" % (RD, RS, RT)
        if fn == 42:
            return "" if rd == 0 else "%s = (s32)%s < (s32)%s;" % (RD, RS, RT)
        if fn == 43:
            return "" if rd == 0 else "%s = %s < %s;" % (RD, RS, RT)
        return "rt_badop(c, 0x%08Xu);" % i.pc
    if op == 16:
        if rs == 0:
            return "" if rt == 0 else "%s = %s;" % (RT, COP0.get(rd, "0u"))
        if rs == 4:
            if rd == 12:
                return "rt_set_sr(c, %s);" % RT
            if rd == 13:
                return "c->cause = (c->cause & ~0x300u) | (%s & 0x300u);" % RT
            if rd == 14:
                return "c->epc = %s;" % RT
            return ""
        if rs == 16 and fn == 16:
            return "rt_set_sr(c, (c->sr & ~0xFu) | ((c->sr >> 2) & 0xFu));"
        return ""
    if op == 18:
        if (i.w >> 25) & 1:
            return "gte_execute(0x%08Xu);" % i.w
        if rs == 0:
            return "" if rt == 0 else "%s = gte_read(%d);" % (RT, rd)
        if rs == 2:
            return "" if rt == 0 else "%s = gte_read_ctrl(%d);" % (RT, rd)
        if rs == 4:
            return "gte_write(%d, %s);" % (rd, RT)
        if rs == 6:
            return "gte_write_ctrl(%d, %s);" % (rd, RT)
        return ""
    A = addr(i)
    if op in (8, 9):
        if rt == 0:
            return ""
        if rs == 0:
            return "%s = 0x%08Xu;" % (RT, i.imm & 0xFFFFFFFF)
        if i.imm == 0:
            return "%s = %s;" % (RT, RS)
        return "%s = %s;" % (RT, A)
    if op == 10:
        return "" if rt == 0 else "%s = (s32)%s < %d;" % (RT, RS, i.imm)
    if op == 11:
        return "" if rt == 0 else "%s = %s < 0x%08Xu;" % (RT, RS, i.imm & 0xFFFFFFFF)
    if op == 12:
        return "" if rt == 0 else "%s = %s & 0x%04Xu;" % (RT, RS, i.immu)
    if op == 13:
        if rt == 0:
            return ""
        if rs == 0:
            return "%s = 0x%04Xu;" % (RT, i.immu)
        return "%s = %s | 0x%04Xu;" % (RT, RS, i.immu) if i.immu else "%s = %s;" % (RT, RS)
    if op == 14:
        return "" if rt == 0 else "%s = %s ^ 0x%04Xu;" % (RT, RS, i.immu)
    if op == 15:
        return "" if rt == 0 else "%s = 0x%08Xu;" % (RT, i.immu << 16)
    # loads are performed even when the destination is r0: they can touch hardware
    if op == 32:
        return ("%s = (u32)(s32)(s8)RD8(%s);" % (RT, A)) if rt else "(void)RD8(%s);" % A
    if op == 33:
        return ("%s = (u32)(s32)(s16)RD16(%s);" % (RT, A)) if rt else "(void)RD16(%s);" % A
    if op == 34:
        return "" if rt == 0 else "%s = mem_lwl(%s, %s);" % (RT, RT, A)
    if op == 35:
        return ("%s = RD32(%s);" % (RT, A)) if rt else "(void)RD32(%s);" % A
    if op == 36:
        return ("%s = RD8(%s);" % (RT, A)) if rt else "(void)RD8(%s);" % A
    if op == 37:
        return ("%s = RD16(%s);" % (RT, A)) if rt else "(void)RD16(%s);" % A
    if op == 38:
        return "" if rt == 0 else "%s = mem_lwr(%s, %s);" % (RT, RT, A)
    if op == 40:
        return "WR8(%s, %s);" % (A, RT)
    if op == 41:
        return "WR16(%s, %s);" % (A, RT)
    if op == 42:
        return "mem_swl(%s, %s);" % (A, RT)
    if op == 43:
        return "WR32(%s, %s);" % (A, RT)
    if op == 46:
        return "mem_swr(%s, %s);" % (A, RT)
    if op == 50:
        return "gte_write(%d, RD32(%s));" % (rt, A)
    if op == 58:
        return "WR32(%s, gte_read(%d));" % (A, rt)
    return "rt_badop(c, 0x%08Xu);" % i.pc


# Guest registers in local variables. In the plain form every register is a
# field of *c, and as a store to guest RAM might change it, the compiler stores
# each one as it is written and loads it again after every store to RAM. A
# function that seldom calls another gets its registers as locals instead:
# loaded on entry, stored (those it writes) before each call and return and
# loaded again after a call. LOCAL_MIN is how many instructions a function must
# have for each call it makes; 0 turns this off.
LOCAL_MIN = 30
CALL_RE = re.compile(r"\b(?!rt_div\(|rt_divu\()([A-Za-z_]\w*)\(c(?:, [^;]*)?\);( return;)?")


def localize(text, ninstr, loops):
    if not LOCAL_MIN:
        return text
    head, sep, rest = text.partition("\n{\n")
    head += "\n{"
    used =sorted(set(int(n) for n in re.findall(r"c->r\[(\d+)\]", rest)))
    if not used:
        return text
    ncalls = sum(1 for m in CALL_RE.finditer(rest) if not m.group(2))
    # loading and storing them costs more than it saves in short straight code
    if ninstr < LOCAL_MIN * ncalls or not (loops or ninstr >= 80):
        return text
    written = sorted(set(int(n) for n in re.findall(r"c->r\[(\d+)\] = ", rest)))
    rest = re.sub(r"c->r\[(\d+)\]", r"rg\1", rest)

    def call(m):
        if m.group(2):
            return "{ RSAVE; %s return_; }" % m.group(0)[:-len(m.group(2))]
        return "{ RSAVE; %s RLOAD; }" % m.group(0)
    rest = CALL_RE.sub(call, rest)
    rest = re.sub(r"\breturn;", "{ RSAVE; return; }", rest).replace("return_;", "return;")
    rest = rest.replace("    CYCK(", "    CYCKL(")
    # the entry macro comes first: it may hand the function to the interpreter
    first, sep2, body = rest.partition("\n")
    decl = "    u32 %s;" % ", ".join("rg%d = c->r[%d]" % (n, n) for n in used)
    if first.strip().startswith("FENTRY("):
        body = first + "\n" + decl + "\n" + body
    else:
        body = decl + "\n" + first + "\n" + body
    # the closing brace ends the function without a return
    k = body.rindex("}")
    body = body[:k] + "    RSAVE;\n}" + body[k + 1:]
    save = " ".join("c->r[%d] = rg%d;" % (n, n) for n in written)
    load = " ".join("rg%d = c->r[%d];" % (n, n) for n in used)
    return ("#define RSAVE do { %s } while (0)\n#define RLOAD do { %s } while (0)\n" % (save, load)
            + head + "\n" + body.rstrip("\n") + "\n#undef RSAVE\n#undef RLOAD\n")


class Emitter:
    def __init__(self, units, comments):
        self.units = units
        self.comments = comments
        self.known = {}            # address -> C name, for addresses with one owner
        seen = {}
        for u in units:
            for a in u.funcs:
                seen.setdefault(a, []).append(u)
        # an address is called directly only when a single unit can live there
        for a, us in seen.items():
            if len(us) == 1 and us[0].name == "main":
                self.known[a] = us[0].cname(a)

    def call(self, u, t, callees):
        # inside a unit its own functions are always the right target
        if t in u.funcs:
            n = u.cname(t)
        else:
            n = self.known.get(t)
        if n:
            callees.add(n)
            return "%s(c);" % n
        return "dispatch_call(c, 0x%08Xu);" % t

    def function(self, u, f, callees):
        body = sorted(f.body)
        bset = f.body
        labels = set()
        back = set()
        dslots = set()
        for a in body:
            i = u.ins(a)
            if not i.has_delay() or a in dslots:
                continue
            dslots.add(a + 4)
            t = None
            if i.is_cond_branch() or i.is_branch_always():
                t = i.btarget
            elif i.is_j():
                t = i.jtarget
            if t is not None and t in bset and (t == f.start or t not in u.starts):
                labels.add(t)
                if t <= a:
                    back.add(t)
            for t in f.tables.get(a, ()):
                if t in bset:
                    labels.add(t)
                    back.add(t)
        if body and body[0] != f.start:
            labels.add(f.start)
        # a delay slot that is also a branch target needs a copy of its own
        for a in sorted(dslots):
            if a in labels and u.ins(a - 4).falls_through():
                labels.add(a + 4)

        # cycle charging: one charge per straight run of code
        charge = {}
        run = None
        for a in body:
            if a == f.start or a in labels or run is None:
                run = a
                charge[run] = 0
            charge[run] += 1

        out = []
        w = out.append
        name = u.cname(f.start)
        w("void %s(Cpu *restrict c)\n{" % name)
        w("    FENTRY(0x%08Xu);%s" % (f.start, " RT_GATE(%s);" % GATES[(u.name, f.start)] if (u.name, f.start) in GATES else ""))
        if body and body[0] != f.start:
            w("    goto L%08X;" % f.start)

        def trail(i, s):
            if not self.comments:
                return s
            return "%-56s /* %08X: %08X */" % (s, i.pc, i.w)

        def goto(t):
            if t in bset and (t == f.start or t not in u.starts):
                return "goto L%08X;" % t
            return "{ %s return; }" % self.call(u, t, callees)

        def tail(nxt):
            if nxt in bset:
                return
            if nxt in u.funcs or nxt in self.known:
                w("    %s return;" % self.call(u, nxt, callees))
            else:
                w("    dispatch_call(c, 0x%08Xu); return;" % nxt)

        prev_end = None            # address expected next by straight-line flow
        for a in body:
            if a in dslots:
                continue        # emitted with its branch
            i = u.ins(a)
            if prev_end is not None and prev_end != a:
                tail(prev_end)
            if a in labels:
                w("L%08X: ;" % a)
            hint = HINTS.get((u.name, a))
            if hint:
                if a not in labels and a != f.start:
                    sys.exit("hint at %08X: not a loop header" % a)
                HINTS_USED.add((u.name, a))
                w("    %s" % hint)
            if a in charge and charge[a]:
                if a == f.start or a in back:
                    w("    CYCK(%d);" % charge[a])
                else:
                    w("    CYC(%d);" % charge[a])
            if a in dslots:
                # reached only by a jump straight into the delay slot
                s = single(i)
                if s:
                    w(trail(i, "    " + s))
                prev_end = a + 4
                continue
            if not i.has_delay():
                s = single(i)
                if s:
                    w(trail(i, "    " + s))
                prev_end = a + 4
                continue

            d = u.ins(a + 4)
            ds = single(d)
            dsp = (ds + " ") if ds else ""
            RS, RT = R(i.rs), R(i.rt)
            if i.is_cond_branch():
                if i.op == 4:
                    cond = "%s == %s" % (RS, RT)
                elif i.op == 5:
                    cond = "%s != %s" % (RS, RT)
                elif i.op == 6:
                    cond = "(s32)%s <= 0" % RS
                elif i.op == 7:
                    cond = "(s32)%s > 0" % RS
                elif i.rt == 0:
                    cond = "(s32)%s < 0" % RS
                else:
                    cond = "(s32)%s >= 0" % RS
                dr = dest_reg(d)
                if ds and dr > 0 and dr in (i.rs, i.rt):
                    w(trail(i, "    { int _t = %s; %sif (_t) %s }" % (cond, dsp, goto(i.btarget))))
                else:
                    w(trail(i, "    %sif (%s) %s" % (dsp, cond, goto(i.btarget))))
            elif i.is_branch_always():
                w(trail(i, "    %s%s" % (dsp, goto(i.btarget))))
            elif i.is_branch_link():
                cond = "(s32)%s < 0" % RS if i.rt == 0x10 else "(s32)%s >= 0" % RS
                w(trail(i, "    { int _t = %s; c->r[31] = 0x%08Xu; %sif (_t) %s }"
                        % (cond, a + 8, dsp, self.call(u, i.btarget, callees))))
            elif i.is_j():
                w(trail(i, "    %s%s" % (dsp, goto(i.jtarget))))
            elif i.is_jal():
                w(trail(i, "    c->r[31] = 0x%08Xu; %s%s" % (a + 8, dsp, self.call(u, i.jtarget, callees))))
            elif i.is_jr():
                if i.rs == 31:
                    w(trail(i, "    %sreturn;" % dsp))
                else:
                    tbl = f.tables.get(a)
                    if tbl:
                        w(trail(i, "    { u32 _j = %s; %sswitch (_j) {" % (RS, dsp)))
                        for t in sorted(set(tbl)):
                            if t in bset and (t == f.start or t not in u.starts):
                                w("        case 0x%08Xu: goto L%08X;" % (t, t))
                        w("        default: dispatch_jump(c, _j); return;")
                        w("    } }")
                    else:
                        w(trail(i, "    { u32 _j = %s; %sdispatch_jump(c, _j); return; }" % (RS, dsp)))
            elif i.is_jalr():
                link = "" if i.rd == 0 else "%s = 0x%08Xu; " % (R(i.rd), a + 8)
                w(trail(i, "    { u32 _j = %s; %s%sdispatch_call(c, _j); }" % (RS, link, dsp)))
            if i.falls_through():
                if (a + 4) in labels:
                    # standalone copy of the delay slot for jumps into it
                    w("    goto L%08X;" % (a + 8))
                    w("L%08X: ;" % (a + 4))
                    if charge.get(a + 4):
                        w("    CYC(%d);" % charge[a + 4])
                    if ds:
                        w("    " + ds)
                prev_end = a + 8
            else:
                if (a + 4) in labels:
                    w("L%08X: ;" % (a + 4))
                    if charge.get(a + 4):
                        w("    CYC(%d);" % charge[a + 4])
                    if ds:
                        w("    " + ds)
                    prev_end = a + 8
                else:
                    prev_end = None
        if prev_end is not None:
            tail(prev_end)
        w("}\n")
        return localize("\n".join(out), len(body), bool(back))


PROBES = 24
HINTS = {}          # (unit, address) -> C statement emitted at that loop header
HINTS_USED = set()
GATES = {}          # (unit, address) -> name of the runtime's test for skipping that function
REGNAMES = "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split()


def read_hints(path):
    """per-game knowledge about wait loops, one per line:
         idle <unit> <addr>                 the loop only waits for an interrupt
         poll <unit> <addr> <reg> <cost>    it polls <reg> times (counting down), <cost> instructions a turn
         gate <unit> <addr> <name>          the function at <addr> does nothing when the runtime's
                                            rt_gate_<name>(c) says so
    """
    for line in open(path):
        t = line.split("#")[0].split()
        if not t:
            continue
        key = (t[1], int(t[2], 16))
        if t[0] == "idle":
            HINTS[key] = "rt_idle(c);"
        elif t[0] == "gate":
            GATES[key] = t[3]
        elif t[0] == "poll":
            HINTS[key] = "rt_poll(c, %d, %d);" % (REGNAMES.index(t[3]), int(t[4]))
        else:
            sys.exit("bad hint: " + line)


def fnv(data, n):
    h = 2166136261
    for k in range(n):
        h = ((h ^ data[k]) * 16777619) & 0xFFFFFFFF
    return h


def write_units(units, out_dir, comments, exe_info):
    os.makedirs(out_dir, exist_ok=True)
    for fn in os.listdir(out_dir):
        if fn.endswith(".c") or fn == "sources.mk":
            os.remove(os.path.join(out_dir, fn))
    em = Emitter(units, comments)
    sources = []
    total = 0
    CHUNK = 1500000
    for u in units:
        part = 0
        buf, size, callees, defined = [], 0, set(), []

        def flush():
            nonlocal part, buf, size, callees, defined, total
            if not buf:
                return
            fname = "%s_%02d.c" % (u.name, part)
            with open(os.path.join(out_dir, fname), "w", newline="\n") as fh:
                fh.write("/* generated by tools/recomp.py - do not edit */\n#include \"recomp.h\"\n\n")
                for n in sorted(callees | set(defined)):
                    fh.write("void %s(Cpu *restrict c);\n" % n)
                fh.write("\n")
                fh.write("\n".join(buf))
            sources.append(fname)
            total += size
            part += 1
            buf, size, callees, defined = [], 0, set(), []

        for a in sorted(u.funcs):
            src = em.function(u, u.funcs[a], callees)
            buf.append(src)
            defined.append(u.cname(a))
            size += len(src)
            if size > CHUNK:
                flush()
        flush()

    with open(os.path.join(out_dir, "tables.c"), "w", newline="\n") as fh:
        fh.write("/* generated by tools/recomp.py - do not edit */\n#include \"recomp.h\"\n\n")
        for u in units:
            for a in sorted(u.funcs):
                fh.write("void %s(Cpu *restrict c);\n" % u.cname(a))
        fh.write("\n")
        for u in units:
            fh.write("static const FuncEntry funcs_%s[] = {\n" % u.name)
            for a in sorted(u.funcs):
                fh.write("    { 0x%08Xu, %s },\n" % (a, u.cname(a)))
            if not u.funcs:
                fh.write("    { 0, 0 },\n")
            fh.write("};\n")
        # a unit is recognised in RAM by 32-byte probes taken from its code
        # (its data changes while it runs, so whole-file hashes are useless)
        sigs = {}
        for u in units:
            code = set()
            for f in u.funcs.values():
                code |= set(f.body)
            cand = [a for a in sorted(code) if not (a - u.base) & 31
                    and all((a + 4 * k) in code for k in range(8))
                    and any(u.data[a - u.base + k] for k in range(32))]
            step = max(1, len(cand) // PROBES)
            probes = [a - u.base for a in cand[::step][:PROBES]]
            sigs[u.name] = len(probes)
            fh.write("static const u32 probes_%s[] = { %s };\n"
                     % (u.name, ", ".join("0x%Xu, 0x%08Xu" % (o, fnv(u.data[o:o + 32], 32)) for o in probes) or "0"))
        fh.write("\nconst CodeUnit g_units[] = {\n")
        for u in units:
            fh.write("    { \"%s\", 0x%08Xu, 0x%Xu, funcs_%s, %d, probes_%s, %d },\n"
                     % (u.name, u.base, len(u.data), u.name, len(u.funcs), u.name, sigs[u.name]))
        fh.write("};\nconst int g_unit_count = %d;\n\n" % len(units))
        fh.write("const char g_boot_exe[] = \"%s\";\n" % exe_info["name"])
        for k in ("pc", "gp", "sp", "dest", "size"):
            fh.write("const u32 g_boot_%s = 0x%08Xu;\n" % (k, exe_info[k]))
    sources.append("tables.c")
    with open(os.path.join(out_dir, "sources.mk"), "w", newline="\n") as fh:
        fh.write("GEN_SOURCES := " + " ".join(sources) + "\n")
    print("[recomp] wrote %d files, %.1f MB of C" % (len(sources), total / 1048576.0))


def read_seeds(path):
    """one address per line, optionally followed by the unit it belongs to
    (as the runtime writes them in interp_calls.txt)"""
    out = set()
    if not path or not os.path.exists(path):
        return out
    with open(path) as fh:
        for line in fh:
            t = line.split("#")[0].replace(",", " ").split()
            if not t:
                continue
            try:
                out.add((int(t[0], 16), t[1] if len(t) > 1 else None))
            except ValueError:
                pass
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seeds", action="append", default=[])
    ap.add_argument("--overlay", action="append", default=[],
                    help="name:base:file[:offset[:size]]")
    ap.add_argument("--boot-name", default=None, help="name of the executable on the disc")
    ap.add_argument("--comments", action="store_true")
    ap.add_argument("--hints", action="append", default=[], help="wait-loop hints (see read_hints)")
    args = ap.parse_args()
    for h in args.hints:
        read_hints(h)

    with open(args.exe, "rb") as fh:
        exe = fh.read()
    if exe[:8] != b"PS-X EXE":
        sys.exit("not a PS-X EXE: " + args.exe)
    pc, gp, dest, tsize = struct.unpack_from("<IIII", exe, 0x10)
    sp_base, sp_off = struct.unpack_from("<II", exe, 0x30)
    code = exe[0x800:0x800 + tsize]
    seeds = set([(pc, None)])
    for s in args.seeds:
        seeds |= read_seeds(s)

    units = []
    main_u = Unit("main", dest, code, "f_")
    discover(main_u, seeds)
    units.append(main_u)
    for k, spec in enumerate(args.overlay):
        p = spec.split(":")
        # tolerate a Windows drive letter in the file part
        name, base = p[0], int(p[1], 16)
        rest = p[2:]
        if len(rest) >= 2 and len(rest[0]) == 1 and rest[1][:1] in "\\/":
            rest = [rest[0] + ":" + rest[1]] + rest[2:]
        with open(rest[0], "rb") as fh:
            data = fh.read()
        off = int(rest[1], 0) if len(rest) > 1 else 0
        size = int(rest[2], 0) if len(rest) > 2 else len(data) - off
        ou = Unit(name, base, data[off:off + size], "o%d_" % k)
        discover(ou, seeds)
        units.append(ou)

    info = {"name": args.boot_name or os.path.basename(args.exe), "pc": pc, "gp": gp,
            "sp": (sp_base + sp_off) or 0x801FFFF0, "dest": dest, "size": tsize}
    write_units(units, args.out, args.comments, info)
    for key in sorted(set(HINTS) - HINTS_USED):
        print("[recomp] warning: hint %s %08X was not used" % key)


if __name__ == "__main__":
    main()
