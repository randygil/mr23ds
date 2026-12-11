/* GTE state and register access. The recompiled code names the register with a
   constant, so the inline switches fold to one or two loads or stores. */
#ifndef RT_GTE_H
#define RT_GTE_H

typedef struct {
    s16 v[9];
    u8 rgbc_r, rgbc_g, rgbc_b, rgbc_code;
    u16 otz;
    s32 ir0, ir1, ir2, ir3;
    s16 sx[3], sy[3];
    u16 sz[4];
    u32 rgb[3];
    u32 res1;
    s32 mac0, mac1, mac2, mac3;
    u32 lzcs, lzcr;

    s16 rt[9], llm[9], lcm[9];
    s32 tr[3], bk[3], fc[3];
    s32 ofx, ofy;
    u16 h;
    s16 dqa;
    s32 dqb;
    s16 zsf3, zsf4;
    u32 flag;
    u32 rtp_epoch;      /* + 2 at each write to what a projection depends on (see rtp_fast) */
    u32 light_epoch;    /* the same for the light and colour matrices and the background colour */
} Gte;

extern Gte g_gte;

void gte_execute_fn(u32 cmd);
#ifdef RT_PROF
void gte_count(int kind, u32 cmd);
#define GTE_COUNT(k, cmd) gte_count(k, cmd)
#else
#define GTE_COUNT(k, cmd) (void)0
#endif

#define GTE_INLINE static inline __attribute__((always_inline))

GTE_INLINE u32 gte_pack(s16 a, s16 b) { return (u32)(u16)a | ((u32)(u16)b << 16); }

GTE_INLINE u32 gte_read(int reg)
{
    Gte *const g = &g_gte;
    GTE_COUNT(1, 0);
    switch (reg) {
    case 0: return gte_pack(g->v[0], g->v[1]);
    case 1: return (u32)(s32)g->v[2];
    case 2: return gte_pack(g->v[3], g->v[4]);
    case 3: return (u32)(s32)g->v[5];
    case 4: return gte_pack(g->v[6], g->v[7]);
    case 5: return (u32)(s32)g->v[8];
    case 6: return g->rgbc_r | (g->rgbc_g << 8) | (g->rgbc_b << 16) | ((u32)g->rgbc_code << 24);
    case 7: return g->otz;
    case 8: return (u32)g->ir0;
    case 9: return (u32)g->ir1;
    case 10: return (u32)g->ir2;
    case 11: return (u32)g->ir3;
    case 12: return gte_pack(g->sx[0], g->sy[0]);
    case 13: return gte_pack(g->sx[1], g->sy[1]);
    case 14: case 15: return gte_pack(g->sx[2], g->sy[2]);
    case 16: return g->sz[0];
    case 17: return g->sz[1];
    case 18: return g->sz[2];
    case 19: return g->sz[3];
    case 20: return g->rgb[0];
    case 21: return g->rgb[1];
    case 22: return g->rgb[2];
    case 23: return g->res1;
    case 24: return (u32)g->mac0;
    case 25: return (u32)g->mac1;
    case 26: return (u32)g->mac2;
    case 27: return (u32)g->mac3;
    case 28: case 29: {
        s32 r = g->ir1 >> 7, gg = g->ir2 >> 7, b = g->ir3 >> 7;
        r = r < 0 ? 0 : r > 0x1F ? 0x1F : r;
        gg = gg < 0 ? 0 : gg > 0x1F ? 0x1F : gg;
        b = b < 0 ? 0 : b > 0x1F ? 0x1F : b;
        return (u32)(r | (gg << 5) | (b << 10));
    }
    case 30: return g->lzcs;
    case 31: return g->lzcr;
    }
    return 0;
}

GTE_INLINE void gte_write(int reg, u32 v)
{
    Gte *const g = &g_gte;
    GTE_COUNT(2, 0);
    switch (reg) {
    case 0: g->v[0] = (s16)v; g->v[1] = (s16)(v >> 16); break;
    case 1: g->v[2] = (s16)v; break;
    case 2: g->v[3] = (s16)v; g->v[4] = (s16)(v >> 16); break;
    case 3: g->v[5] = (s16)v; break;
    case 4: g->v[6] = (s16)v; g->v[7] = (s16)(v >> 16); break;
    case 5: g->v[8] = (s16)v; break;
    case 6: g->rgbc_r = (u8)v; g->rgbc_g = (u8)(v >> 8); g->rgbc_b = (u8)(v >> 16); g->rgbc_code = (u8)(v >> 24); break;
    case 7: g->otz = (u16)v; break;
    case 8: g->ir0 = (s16)v; break;
    case 9: g->ir1 = (s16)v; break;
    case 10: g->ir2 = (s16)v; break;
    case 11: g->ir3 = (s16)v; break;
    case 12: g->sx[0] = (s16)v; g->sy[0] = (s16)(v >> 16); break;
    case 13: g->sx[1] = (s16)v; g->sy[1] = (s16)(v >> 16); break;
    case 14: g->sx[2] = (s16)v; g->sy[2] = (s16)(v >> 16); break;
    case 15:
        g->sx[0] = g->sx[1]; g->sy[0] = g->sy[1]; g->sx[1] = g->sx[2]; g->sy[1] = g->sy[2];
        g->sx[2] = (s16)v; g->sy[2] = (s16)(v >> 16);
        break;
    case 16: g->sz[0] = (u16)v; break;
    case 17: g->sz[1] = (u16)v; break;
    case 18: g->sz[2] = (u16)v; break;
    case 19: g->sz[3] = (u16)v; break;
    case 20: g->rgb[0] = v; break;
    case 21: g->rgb[1] = v; break;
    case 22: g->rgb[2] = v; break;
    case 23: g->res1 = v; break;
    case 24: g->mac0 = (s32)v; break;
    case 25: g->mac1 = (s32)v; break;
    case 26: g->mac2 = (s32)v; break;
    case 27: g->mac3 = (s32)v; break;
    case 28:
        g->ir1 = (s32)((v & 0x1F) << 7);
        g->ir2 = (s32)(((v >> 5) & 0x1F) << 7);
        g->ir3 = (s32)(((v >> 10) & 0x1F) << 7);
        break;
    case 30: {
        g->lzcs = v;
        u32 t = (v & 0x80000000u) ? ~v : v;
        g->lzcr = t == 0 ? 32 : (u32)__builtin_clz(t);
        break;
    }
    default: break;
    }
}

GTE_INLINE u32 gte_read_ctrl(int reg)
{
    const Gte *const g = &g_gte;
    switch (reg) {
    case 0: return gte_pack(g->rt[0], g->rt[1]);
    case 1: return gte_pack(g->rt[2], g->rt[3]);
    case 2: return gte_pack(g->rt[4], g->rt[5]);
    case 3: return gte_pack(g->rt[6], g->rt[7]);
    case 4: return (u32)(s32)g->rt[8];
    case 5: return (u32)g->tr[0];
    case 6: return (u32)g->tr[1];
    case 7: return (u32)g->tr[2];
    case 8: return gte_pack(g->llm[0], g->llm[1]);
    case 9: return gte_pack(g->llm[2], g->llm[3]);
    case 10: return gte_pack(g->llm[4], g->llm[5]);
    case 11: return gte_pack(g->llm[6], g->llm[7]);
    case 12: return (u32)(s32)g->llm[8];
    case 13: return (u32)g->bk[0];
    case 14: return (u32)g->bk[1];
    case 15: return (u32)g->bk[2];
    case 16: return gte_pack(g->lcm[0], g->lcm[1]);
    case 17: return gte_pack(g->lcm[2], g->lcm[3]);
    case 18: return gte_pack(g->lcm[4], g->lcm[5]);
    case 19: return gte_pack(g->lcm[6], g->lcm[7]);
    case 20: return (u32)(s32)g->lcm[8];
    case 21: return (u32)g->fc[0];
    case 22: return (u32)g->fc[1];
    case 23: return (u32)g->fc[2];
    case 24: return (u32)g->ofx;
    case 25: return (u32)g->ofy;
    case 26: return (u32)(s32)(s16)g->h;
    case 27: return (u32)(s32)g->dqa;
    case 28: return (u32)g->dqb;
    case 29: return (u32)(s32)g->zsf3;
    case 30: return (u32)(s32)g->zsf4;
    case 31: return g->flag;
    }
    return 0;
}

GTE_INLINE void gte_write_ctrl(int reg, u32 v)
{
    Gte *const g = &g_gte;
    GTE_COUNT(3, 0);
    switch (reg) {
    case 0: g->rt[0] = (s16)v; g->rt[1] = (s16)(v >> 16); break;
    case 1: g->rt[2] = (s16)v; g->rt[3] = (s16)(v >> 16); break;
    case 2: g->rt[4] = (s16)v; g->rt[5] = (s16)(v >> 16); break;
    case 3: g->rt[6] = (s16)v; g->rt[7] = (s16)(v >> 16); break;
    case 4: g->rt[8] = (s16)v; break;
    case 5: g->tr[0] = (s32)v; break;
    case 6: g->tr[1] = (s32)v; break;
    case 7: g->tr[2] = (s32)v; break;
    case 8: g->llm[0] = (s16)v; g->llm[1] = (s16)(v >> 16); break;
    case 9: g->llm[2] = (s16)v; g->llm[3] = (s16)(v >> 16); break;
    case 10: g->llm[4] = (s16)v; g->llm[5] = (s16)(v >> 16); break;
    case 11: g->llm[6] = (s16)v; g->llm[7] = (s16)(v >> 16); break;
    case 12: g->llm[8] = (s16)v; break;
    case 13: g->bk[0] = (s32)v; break;
    case 14: g->bk[1] = (s32)v; break;
    case 15: g->bk[2] = (s32)v; break;
    case 16: g->lcm[0] = (s16)v; g->lcm[1] = (s16)(v >> 16); break;
    case 17: g->lcm[2] = (s16)v; g->lcm[3] = (s16)(v >> 16); break;
    case 18: g->lcm[4] = (s16)v; g->lcm[5] = (s16)(v >> 16); break;
    case 19: g->lcm[6] = (s16)v; g->lcm[7] = (s16)(v >> 16); break;
    case 20: g->lcm[8] = (s16)v; break;
    case 21: g->fc[0] = (s32)v; break;
    case 22: g->fc[1] = (s32)v; break;
    case 23: g->fc[2] = (s32)v; break;
    case 24: g->ofx = (s32)v; break;
    case 25: g->ofy = (s32)v; break;
    case 26: g->h = (u16)v; break;
    case 27: g->dqa = (s16)v; break;
    case 28: g->dqb = (s32)v; break;
    case 29: g->zsf3 = (s16)v; break;
    case 30: g->zsf4 = (s16)v; break;
    case 31: g->flag = v & 0x7FFFF000u; if (g->flag & 0x7F87E000u) g->flag |= 0x80000000u; break;
    }
    if (reg < 8 || (reg >= 24 && reg <= 28)) g->rtp_epoch += 2;
    else if (reg < 21) g->light_epoch += 2;
}

/* the two commands called once or more per polygon are small enough to inline */
GTE_INLINE void gte_execute(u32 cmd)
{
    Gte *const g = &g_gte;
    GTE_COUNT(0, cmd);
#ifdef RT_GTE_NO_INLINE
    gte_execute_fn(cmd);
    return;
#endif
    switch (cmd & 0x3F) {
    case 0x06: {   /* NCLIP */
        s64 m = (s64)g->sx[0] * (g->sy[1] - g->sy[2]) + (s64)g->sx[1] * (g->sy[2] - g->sy[0]) + (s64)g->sx[2] * (g->sy[0] - g->sy[1]);
        g->flag = m > 0x7FFFFFFFLL ? 0x80010000u : m < -0x80000000LL ? 0x80008000u : 0;
        g->mac0 = (s32)m;
        break;
    }
    case 0x2D: {   /* AVSZ3 */
        s64 m = (s64)g->zsf3 * (s32)(g->sz[1] + g->sz[2] + g->sz[3]);
        u32 fl = m > 0x7FFFFFFFLL ? 1u << 16 : m < -0x80000000LL ? 1u << 15 : 0;
        s32 z = (s32)m >> 12;
        g->mac0 = (s32)m;
        if (z < 0) { z = 0; fl |= 1u << 18; }
        else if (z > 0xFFFF) { z = 0xFFFF; fl |= 1u << 18; }
        g->otz = (u16)z;
        g->flag = fl ? fl | 0x80000000u : 0;
        break;
    }
    default: gte_execute_fn(cmd); break;
    }
}

#endif
