#include "rt.h"

/* MIPS interpreter for code that was not recompiled: overlays that are not
   known yet, functions the recompiler missed, and continuations reached by
   address (HookEntryInt). It runs one guest function: calls go back through
   the dispatcher and "jr ra" returns to the C caller, exactly as recompiled
   functions behave. */

#define R(n) (c->r[n])

static inline u32 fetch(u32 pc) { return *(const u32 *)(g_ram + (pc & RAM_MASK & ~3u)); }

/* executes one non-control instruction */
static void step(Cpu *restrict c, u32 w, u32 pc)
{
    u32 op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd = (w >> 11) & 31, sa = (w >> 6) & 31;
    s32 imm = (s16)w;
    u32 immu = w & 0xFFFFu, a = R(rs) + (u32)imm, v;
    switch (op) {
    case 0:
        switch (w & 63) {
        case 0: v = R(rt) << sa; break;
        case 2: v = R(rt) >> sa; break;
        case 3: v = (u32)((s32)R(rt) >> sa); break;
        case 4: v = R(rt) << (R(rs) & 31); break;
        case 6: v = R(rt) >> (R(rs) & 31); break;
        case 7: v = (u32)((s32)R(rt) >> (R(rs) & 31)); break;
        case 12: rt_syscall(c, pc); return;
        case 13: rt_break(c, pc); return;
        case 16: v = c->hi; break;
        case 17: c->hi = R(rs); return;
        case 18: v = c->lo; break;
        case 19: c->lo = R(rs); return;
        case 24: { s64 r = (s64)(s32)R(rs) * (s32)R(rt); c->lo = (u32)r; c->hi = (u32)((u64)r >> 32); return; }
        case 25: { u64 r = (u64)R(rs) * R(rt); c->lo = (u32)r; c->hi = (u32)(r >> 32); return; }
        case 26: rt_div(c, R(rs), R(rt)); return;
        case 27: rt_divu(c, R(rs), R(rt)); return;
        case 32: case 33: v = R(rs) + R(rt); break;
        case 34: case 35: v = R(rs) - R(rt); break;
        case 36: v = R(rs) & R(rt); break;
        case 37: v = R(rs) | R(rt); break;
        case 38: v = R(rs) ^ R(rt); break;
        case 39: v = ~(R(rs) | R(rt)); break;
        case 42: v = (s32)R(rs) < (s32)R(rt); break;
        case 43: v = R(rs) < R(rt); break;
        default: rt_badop(c, pc); return;
        }
        if (rd) R(rd) = v;
        return;
    case 8: case 9: v = a; break;
    case 10: v = (s32)R(rs) < imm; break;
    case 11: v = R(rs) < (u32)imm; break;
    case 12: v = R(rs) & immu; break;
    case 13: v = R(rs) | immu; break;
    case 14: v = R(rs) ^ immu; break;
    case 15: v = immu << 16; break;
    case 16:
        if (rs == 0) {
            switch (rd) {
            case 8: v = c->badvaddr; break;
            case 12: v = c->sr; break;
            case 13: v = c->cause; break;
            case 14: v = c->epc; break;
            case 15: v = 2; break;
            default: v = 0; break;
            }
            break;
        }
        if (rs == 4) {
            if (rd == 12) rt_set_sr(c, R(rt));
            else if (rd == 13) c->cause = (c->cause & ~0x300u) | (R(rt) & 0x300u);
            else if (rd == 14) c->epc = R(rt);
        } else if (rs == 16 && (w & 63) == 16) rt_set_sr(c, (c->sr & ~0xFu) | ((c->sr >> 2) & 0xFu));
        return;
    case 18:
        if ((w >> 25) & 1) { gte_execute(w); return; }
        if (rs == 0) { v = gte_read((int)rd); break; }
        if (rs == 2) { v = gte_read_ctrl((int)rd); break; }
        if (rs == 4) gte_write((int)rd, R(rt));
        else if (rs == 6) gte_write_ctrl((int)rd, R(rt));
        return;
    case 32: v = (u32)(s32)(s8)RD8(a); break;
    case 33: v = (u32)(s32)(s16)RD16(a); break;
    case 34: v = mem_lwl(R(rt), a); break;
    case 35: v = RD32(a); break;
    case 36: v = RD8(a); break;
    case 37: v = RD16(a); break;
    case 38: v = mem_lwr(R(rt), a); break;
    case 40: WR8(a, R(rt)); return;
    case 41: WR16(a, R(rt)); return;
    case 42: mem_swl(a, R(rt)); return;
    case 43: WR32(a, R(rt)); return;
    case 46: mem_swr(a, R(rt)); return;
    case 50: gte_write((int)rt, RD32(a)); return;
    case 58: WR32(a, gte_read((int)rt)); return;
    default: rt_badop(c, pc); return;
    }
    if (rt) R(rt) = v;
}

#include <stdlib.h>
static u32 s_brk = 1;
static int s_brk_n;

/* test aid: RT_BREAK=<hex> dumps registers and RAM when the interpreter enters that address */
static void brk(Cpu *c, u32 pc)
{
    if (s_brk == 1) { const char *e = getenv("RT_BREAK"); s_brk = e ? (u32)strtoul(e, NULL, 16) : 0; }
    if (pc != s_brk || s_brk_n >= 4) return;
    char p[300];
    snprintf(p, sizeof p, "%s/break%d.bin", host_data_dir(), s_brk_n++);
    FILE *f = fopen(p, "wb");
    if (f) { fwrite(g_ram, 1, RAM_SIZE, f); fclose(f); }
    rt_log("[break] %08X frame %u:", pc, g_frame_count);
    for (int i = 1; i < 32; i++) rt_log(" %08X", c->r[i]);
    rt_log("\n");
}

void interp_run(Cpu *restrict c, u32 pc)
{
    brk(c, pc);
    for (;;) {
        if (UNLIKELY((pc & 0x1FFFFFFFu) >= RAM_SIZE * 4 || (pc & 3))) rt_fatal("interpreter jumped to 0x%08X", pc);
        u32 w = fetch(pc);
        u32 op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31;
        CYC(1);
        int taken;
        u32 target;
        switch (op) {
        case 0:
            if ((w & 63) == 8) {                        /* jr */
                target = R(rs);
                step(c, fetch(pc + 4), pc + 4);
                c->cyc -= CYC_BIAS;
                if (rs == 31) return;
                if (c->cyc < 0) rt_tick(c);
                {
                    FuncPtr fn = dispatch_find(target);
                    if (fn) { fn(c); return; }
                    if (target == 0xA0u || target == 0xB0u || target == 0xC0u) { bios_call(c, target); return; }
                }
                pc = target;
                continue;
            }
            if ((w & 63) == 9) {                        /* jalr */
                u32 rd = (w >> 11) & 31;
                target = R(rs);
                if (rd) R(rd) = pc + 8;
                step(c, fetch(pc + 4), pc + 4);
                c->cyc -= CYC_BIAS;
                dispatch_call(c, target);
                pc += 8;
                continue;
            }
            step(c, w, pc);
            pc += 4;
            continue;
        case 1:
            taken = (rt & 1) ? (s32)R(rs) >= 0 : (s32)R(rs) < 0;
            target = pc + 4 + ((u32)(s32)(s16)w << 2);
            if ((rt & 0x1E) == 0x10) {                  /* bltzal / bgezal */
                R(31) = pc + 8;
                step(c, fetch(pc + 4), pc + 4);
                c->cyc -= CYC_BIAS;
                if (taken) dispatch_call(c, target);
                pc += 8;
                continue;
            }
            break;
        case 2:                                         /* j */
            target = ((pc + 4) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2);
            step(c, fetch(pc + 4), pc + 4);
            c->cyc -= CYC_BIAS;
            if (c->cyc < 0) rt_tick(c);
            {
                FuncPtr fn = dispatch_find(target);
                if (fn) { fn(c); return; }
            }
            pc = target;
            continue;
        case 3:                                         /* jal */
            target = ((pc + 4) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2);
            R(31) = pc + 8;
            step(c, fetch(pc + 4), pc + 4);
            c->cyc -= CYC_BIAS;
            dispatch_call(c, target);
            pc += 8;
            continue;
        case 4: taken = R(rs) == R(rt); target = pc + 4 + ((u32)(s32)(s16)w << 2); break;
        case 5: taken = R(rs) != R(rt); target = pc + 4 + ((u32)(s32)(s16)w << 2); break;
        case 6: taken = (s32)R(rs) <= 0; target = pc + 4 + ((u32)(s32)(s16)w << 2); break;
        case 7: taken = (s32)R(rs) > 0; target = pc + 4 + ((u32)(s32)(s16)w << 2); break;
        default:
            step(c, w, pc);
            pc += 4;
            continue;
        }
        /* conditional branch: the delay slot runs either way */
        step(c, fetch(pc + 4), pc + 4);
        c->cyc -= CYC_BIAS;
        if (taken) {
            if (target <= pc && c->cyc < 0) rt_tick(c);
            pc = target;
        } else pc += 8;
    }
}
