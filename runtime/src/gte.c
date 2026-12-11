#include <stdlib.h>
#include "rt.h"

/* port of RecompOne.Runtime.Gte */

Gte g_gte;
#define V g_gte.v
#define RGBC_R g_gte.rgbc_r
#define RGBC_G g_gte.rgbc_g
#define RGBC_B g_gte.rgbc_b
#define RGBC_CODE g_gte.rgbc_code
#define OTZ g_gte.otz
#define IR0 g_gte.ir0
#define IR1 g_gte.ir1
#define IR2 g_gte.ir2
#define IR3 g_gte.ir3
#define SX g_gte.sx
#define SY g_gte.sy
#define SZ g_gte.sz
#define RGB g_gte.rgb
#define RES1 g_gte.res1
#define MAC0 g_gte.mac0
#define MAC1 g_gte.mac1
#define MAC2 g_gte.mac2
#define MAC3 g_gte.mac3
#define LZCS g_gte.lzcs
#define LZCR g_gte.lzcr
#define RT g_gte.rt
#define LLM g_gte.llm
#define LCM g_gte.lcm
#define TR g_gte.tr
#define BK g_gte.bk
#define FC g_gte.fc
#define OFX g_gte.ofx
#define OFY g_gte.ofy
#define H g_gte.h
#define DQA g_gte.dqa
#define DQB g_gte.dqb
#define ZSF3 g_gte.zsf3
#define ZSF4 g_gte.zsf4
#define FLAG g_gte.flag

#define GTE_AI static inline __attribute__((always_inline))

static u8 s_unr[0x101];
static int s_unr_ready;

static void build_unr(void)
{
    for (int i = 0; i < 0x101; i++) {
        int v = (0x40000 / (i + 0x100) + 1) / 2 - 0x101;
        s_unr[i] = (u8)(v < 0 ? 0 : v > 0xFF ? 0xFF : v);
    }
    s_unr_ready = 1;
}

#define FL(b) (FLAG |= 1u << (b))

static inline s32 sat_ir(int n, s32 v, int lm)
{
    s32 mn = lm ? 0 : -0x8000;
    if (v < mn) { v = mn; FL(25 - n); }
    else if (v > 0x7FFF) { v = 0x7FFF; FL(25 - n); }
    return v;
}

static inline s32 sat_ir0(s32 v)
{
    if (v < 0) { FL(12); return 0; }
    if (v > 0x1000) { FL(12); return 0x1000; }
    return v;
}

static inline s32 sat_color(int n, s32 v)
{
    if (v < 0) { FL(21 - n); return 0; }
    if (v > 0xFF) { FL(21 - n); return 0xFF; }
    return v;
}

static inline s32 sat_sz(s32 v)
{
    if (v < 0) { FL(18); return 0; }
    if (v > 0xFFFF) { FL(18); return 0xFFFF; }
    return v;
}

/* wide screen: the picture is shown 5/4 as wide, so what is projected is drawn
   at 4/5 of its distance from the centre and keeps its shape (205/256) */
int g_wide;
#define WIDE_X(v) (UNLIKELY(g_wide) ? ((v) * 205) >> 8 : (v))

static inline s32 sat_x(s32 v)
{
    if (v < -0x400) { FL(14); return -0x400; }
    if (v > 0x3FF) { FL(14); return 0x3FF; }
    return v;
}

static inline s32 sat_y(s32 v)
{
    if (v < -0x400) { FL(13); return -0x400; }
    if (v > 0x3FF) { FL(13); return 0x3FF; }
    return v;
}

static inline s64 check_mac0(s64 v)
{
    if (v > 0x7FFFFFFFLL) FL(16);
    else if (v < -0x80000000LL) FL(15);
    return v;
}

static inline void check_mac(int n, s64 v)
{
    s32 hi = (s32)(v >> 32);
    if (UNLIKELY((u32)(hi + 0x800) >= 0x1000u)) FL(hi < 0 ? 28 - n : 31 - n);
}

static inline void set_mac(int n, s64 v, int sf, int lm)
{
    check_mac(n, v);
    s32 m = (s32)(v >> sf);
    if (n == 1) { MAC1 = m; IR1 = sat_ir(1, m, lm); }
    else if (n == 2) { MAC2 = m; IR2 = sat_ir(2, m, lm); }
    else { MAC3 = m; IR3 = sat_ir(3, m, lm); }
}

GTE_AI void mat_vec_i(const s16 *mx, s32 t0, s32 t1, s32 t2, s32 vx, s32 vy, s32 vz, int sf, int lm)
{
    set_mac(1, ((s64)t0 << 12) + (s64)mx[0] * vx + (s64)mx[1] * vy + (s64)mx[2] * vz, sf, lm);
    set_mac(2, ((s64)t1 << 12) + (s64)mx[3] * vx + (s64)mx[4] * vy + (s64)mx[5] * vz, sf, lm);
    set_mac(3, ((s64)t2 << 12) + (s64)mx[6] * vx + (s64)mx[7] * vy + (s64)mx[8] * vz, sf, lm);
}

GTE_AI void push_color(void)
{
    s32 r = sat_color(0, MAC1 >> 4), g = sat_color(1, MAC2 >> 4), b = sat_color(2, MAC3 >> 4);
    RGB[0] = RGB[1];
    RGB[1] = RGB[2];
    RGB[2] = (u32)r | ((u32)g << 8) | ((u32)b << 16) | ((u32)RGBC_CODE << 24);
}

GTE_AI void interp_i(s64 in1, s64 in2, s64 in3, int sf, int lm)
{
    IR1 = sat_ir(1, (s32)((((s64)FC[0] << 12) - in1) >> sf), 0);
    IR2 = sat_ir(2, (s32)((((s64)FC[1] << 12) - in2) >> sf), 0);
    IR3 = sat_ir(3, (s32)((((s64)FC[2] << 12) - in3) >> sf), 0);
    set_mac(1, (s64)IR1 * IR0 + in1, sf, lm);
    set_mac(2, (s64)IR2 * IR0 + in2, sf, lm);
    set_mac(3, (s64)IR3 * IR0 + in3, sf, lm);
    push_color();
}

GTE_AI void modulate_i(int sf, int lm)
{
    set_mac(1, ((s64)RGBC_R * IR1) << 4, sf, lm);
    set_mac(2, ((s64)RGBC_G * IR2) << 4, sf, lm);
    set_mac(3, ((s64)RGBC_B * IR3) << 4, sf, lm);
    push_color();
}

/* UNR division. Past the overflow check sz3 >= 1 and h < 2 * sz3, so after
   normalizing d is in [0x8000, 0xFFFF] and n < 2^17: everything but the final
   product fits in 32 bits (same results as the 64-bit reference). */
static u32 divide(u32 h, u32 sz3)
{
    if (h >= sz3 * 2) { FL(17); return 0x1FFFF; }
    int z = __builtin_clz(sz3) - 16;
    u32 n = h << z;
    u32 d = sz3 << z;
    u32 idx = (d - 0x7FC0) >> 7;
    u32 u = (u32)s_unr[idx] + 0x101;
    d = (0x2000080u - d * u) >> 8;
    d = (0x0000080u + d * u) >> 8;
    u64 res = ((u64)n * d + 0x8000) >> 16;
    return res > 0x1FFFF ? 0x1FFFFu : (u32)res;
}

GTE_AI void rtp_i(s32 vx, s32 vy, s32 vz, int sf, int lm, int last)
{
    s64 m1 = ((s64)TR[0] << 12) + (s64)RT[0] * vx + (s64)RT[1] * vy + (s64)RT[2] * vz;
    s64 m2 = ((s64)TR[1] << 12) + (s64)RT[3] * vx + (s64)RT[4] * vy + (s64)RT[5] * vz;
    s64 m3 = ((s64)TR[2] << 12) + (s64)RT[6] * vx + (s64)RT[7] * vy + (s64)RT[8] * vz;
    check_mac(1, m1); check_mac(2, m2); check_mac(3, m3);
    MAC1 = (s32)(m1 >> sf); MAC2 = (s32)(m2 >> sf); MAC3 = (s32)(m3 >> sf);
    IR1 = sat_ir(1, MAC1, lm);
    IR2 = sat_ir(2, MAC2, lm);
    s32 ir3f = (s32)(m3 >> 12);
    if (ir3f < -0x8000 || ir3f > 0x7FFF) FL(22);
    s32 mn = lm ? 0 : -0x8000;
    IR3 = MAC3 < mn ? mn : MAC3 > 0x7FFF ? 0x7FFF : MAC3;

    s32 sz = sat_sz((s32)(m3 >> 12));
    SZ[0] = SZ[1]; SZ[1] = SZ[2]; SZ[2] = SZ[3]; SZ[3] = (u16)sz;

    u32 dv = divide(H, SZ[3]);
    s64 sx = check_mac0(WIDE_X((s64)dv * IR1) + OFX); MAC0 = (s32)sx;
    s64 sy = check_mac0((s64)dv * IR2 + OFY); MAC0 = (s32)sy;
    s32 nx = sat_x((s32)(sx >> 16));
    s32 ny = sat_y((s32)(sy >> 16));
    SX[0] = SX[1]; SX[1] = SX[2]; SX[2] = (s16)nx;
    SY[0] = SY[1]; SY[1] = SY[2]; SY[2] = (s16)ny;

    if (last) {
        s64 dp = check_mac0((s64)dv * DQA + DQB);
        MAC0 = (s32)dp;
        IR0 = sat_ir0((s32)(dp >> 12));
    }
}

/* The cores above are expanded once per shift in the out-of-line copies below
   and every command calls those: the whole coprocessor has to stay small, the
   old 3DS has a 16 KB instruction cache and the game's own code needs it too. */
#define GTE_HOT static __attribute__((noinline))
#define GTE_COLD static __attribute__((noinline, cold, optimize("Os")))
#define GTE_COPIES(attr, sfx, sf) \
attr void mat_vec_##sfx(const s16 *mx, const s32 *t, s32 vx, s32 vy, s32 vz, int lm) { mat_vec_i(mx, t[0], t[1], t[2], vx, vy, vz, sf, lm); } \
attr void interp_##sfx(s32 a, s32 b, s32 c, int sh, int lm) { interp_i((s64)a << sh, (s64)b << sh, (s64)c << sh, sf, lm); } \
attr void modulate_##sfx(int lm) { modulate_i(sf, lm); } \
attr void rtp_##sfx(const s16 *v, int lm, int last) { rtp_i(v[0], v[1], v[2], sf, lm, last); } \
attr void light_##sfx(int vec, int lm) { \
    mat_vec_i(LLM, 0, 0, 0, V[vec * 3], V[vec * 3 + 1], V[vec * 3 + 2], sf, lm); \
    mat_vec_i(LCM, BK[0], BK[1], BK[2], IR1, IR2, IR3, sf, lm); }
GTE_COPIES(GTE_HOT, 12, 12)
GTE_COPIES(GTE_COLD, 0, 0)
static const s32 s_zero3[3];
#define mat_vec(mx, t, vx, vy, vz, sf, lm) ((sf) ? mat_vec_12(mx, t, vx, vy, vz, lm) : mat_vec_0(mx, t, vx, vy, vz, lm))
/* the three inputs shifted left by sh */
#define interp(a, b, c, sh, sf, lm) ((sf) ? interp_12(a, b, c, sh, lm) : interp_0(a, b, c, sh, lm))
#define modulate(sf, lm) ((sf) ? modulate_12(lm) : modulate_0(lm))
#define rtp(v, sf, lm, last) ((sf) ? rtp_12(v, lm, last) : rtp_0(v, lm, last))
#define light(vec, sf, lm) ((sf) ? light_12(vec, lm) : light_0(vec, lm))
#define interp_rgbc(sf, lm) interp(RGBC_R * IR1, RGBC_G * IR2, RGBC_B * IR3, 4, sf, lm)

/* ---- fast paths for the shift by 12 ----
   The cores above keep 64-bit accumulators and test them for overflow as the
   hardware does. With every entry of a matrix in [-0x4000, 0x3FFF] and its
   translation below 2^30 in size (any rotation, light or colour matrix a game
   really sets), a row times a 16-bit vector fits in 32 bits and the 44-bit
   accumulator cannot overflow, so the reference result is exactly
   T + (row . v >> 12) computed in 32 bits. What is left of the flags is the
   saturation of the results, which is cheap. Anything else falls back. */
static inline int small_mx(const s16 *m)
{
#ifdef GTE_NO_FAST
    return 0;       /* test aid: everything through the reference cores */
#endif
    u32 a = 0;
    for (int i = 0; i < 9; i++) a |= (u32)(m[i] + 0x4000);
    return !(a & 0xFFFF8000u);
}

static inline int small_t(const s32 *t)
{
    return !((((u32)t[0] + 0x40000000u) | ((u32)t[1] + 0x40000000u) | ((u32)t[2] + 0x40000000u)) & 0x80000000u);
}

#ifdef GTE_FASTSTAT
unsigned g_gte_fast[3];     /* test aid: commands the fast paths took */
#define FASTHIT(k) (g_gte_fast[k]++)
#else
#define FASTHIT(k) ((void)0)
#endif

/* v saturated as IR n is, the flag added to fl */
#define SAT_IR(v, n, mn) do { if ((v) < (mn)) { (v) = (mn); fl |= 1u << (25 - (n)); } else if ((v) > 0x7FFF) { (v) = 0x7FFF; fl |= 1u << (25 - (n)); } } while (0)

/* RTPS (n 1) and RTPT (n 3).
   A model gives each vertex once for every polygon that uses it, so what a
   vertex projects to is kept and found again while the matrix, the translation
   and the screen values stay the same (g_gte.rtp_epoch counts their writes).
   What is kept is everything the vertex contributes: the same registers and
   flags come out as when it is computed. */
typedef struct {
    u32 k0;             /* vx | vy << 16 */
    s16 vz;
    u16 sz;
    u32 epoch;
    s32 m1, m2, m3;
    u32 dv;
    s16 nx, ny;
    u16 fl;             /* the flags, >> 12 */
    u16 pad;
} RtpMemo;
#define RTP_MEMO 256
static RtpMemo s_rtp[RTP_MEMO];
#ifdef GTE_FASTSTAT
unsigned g_gte_memo[4];     /* test aid: vertices looked up, found; normals looked up, found */
#define MEMOSTAT(k) (g_gte_memo[k]++)
#include <stdio.h>
#include <stdlib.h>
static void memo_report(void) { fprintf(stderr, "[gte] vertices %u, found again %u\n", g_gte_memo[0], g_gte_memo[1]); }
__attribute__((constructor)) static void memo_init(void) { atexit(memo_report); }
#else
#define MEMOSTAT(k) ((void)0)
#endif

GTE_HOT int rtp_fast(int n, int lm)
{
    static u32 ok_epoch = 1;        /* the epoch whose matrix was found small (epochs are even) */
    if (ok_epoch != g_gte.rtp_epoch) {
        if (!small_mx(RT) || !small_t(TR)) return 0;
        if (!g_gte.rtp_epoch) g_gte.rtp_epoch = 2;      /* 0 is what an empty entry has */
        ok_epoch = g_gte.rtp_epoch;
    }
    const s32 mn = lm ? 0 : -0x8000;
    const u32 ep = g_gte.rtp_epoch + (u32)lm + ((u32)(g_wide != 0) << 31);
    u32 fl = 0;
    const RtpMemo *e = NULL;
    const s16 *v = V;
    for (int k = 0; k < n; k++, v += 3) {
        const s32 vx = v[0], vy = v[1], vz = v[2];
        const u32 k0 = (u32)(u16)vx | ((u32)(u16)vy << 16);
        RtpMemo *m = &s_rtp[(k0 ^ (k0 >> 11) ^ ((u32)(u16)vz * 0x9E5u) ^ (k0 >> 19)) & (RTP_MEMO - 1)];
        MEMOSTAT(0);
        if (m->k0 != k0 || m->vz != (s16)vz || m->epoch != ep) {
            const s32 m1 = TR[0] + ((RT[0] * vx + RT[1] * vy + RT[2] * vz) >> 12);
            const s32 m2 = TR[1] + ((RT[3] * vx + RT[4] * vy + RT[5] * vz) >> 12);
            const s32 m3 = TR[2] + ((RT[6] * vx + RT[7] * vy + RT[8] * vz) >> 12);
            u32 f = 0;
            s32 i1 = m1, i2 = m2;
            if (i1 < mn) { i1 = mn; f |= 1u << 24; } else if (i1 > 0x7FFF) { i1 = 0x7FFF; f |= 1u << 24; }
            if (i2 < mn) { i2 = mn; f |= 1u << 23; } else if (i2 > 0x7FFF) { i2 = 0x7FFF; f |= 1u << 23; }
            if ((u32)(m3 + 0x8000) >= 0x10000u) f |= 1u << 22;
            s32 sz = m3;
            if (sz < 0) { sz = 0; f |= 1u << 18; }
            else if (sz > 0xFFFF) { sz = 0xFFFF; f |= 1u << 18; }
            const u32 h = H;
            u32 dv;
            if (h >= (u32)sz * 2) { dv = 0x1FFFF; f |= 1u << 17; }
            else dv = divide(h, (u32)sz);
            const s64 sx = WIDE_X((s64)(s32)dv * i1) + OFX, sy = (s64)(s32)dv * i2 + OFY;
            if (sx > 0x7FFFFFFFLL || sy > 0x7FFFFFFFLL) f |= 1u << 16;
            if (sx < -0x80000000LL || sy < -0x80000000LL) f |= 1u << 15;
            s32 nx = (s32)(sx >> 16), ny = (s32)(sy >> 16);
            if (nx < -0x400) { nx = -0x400; f |= 1u << 14; }
            else if (nx > 0x3FF) { nx = 0x3FF; f |= 1u << 14; }
            if (ny < -0x400) { ny = -0x400; f |= 1u << 13; }
            else if (ny > 0x3FF) { ny = 0x3FF; f |= 1u << 13; }
            m->k0 = k0; m->vz = (s16)vz; m->epoch = ep;
            m->m1 = m1; m->m2 = m2; m->m3 = m3; m->dv = dv;
            m->sz = (u16)sz; m->nx = (s16)nx; m->ny = (s16)ny; m->fl = (u16)(f >> 12);
        } else MEMOSTAT(1);
        e = m;
        fl |= (u32)m->fl << 12;
        SZ[0] = SZ[1]; SZ[1] = SZ[2]; SZ[2] = SZ[3]; SZ[3] = m->sz;
        SX[0] = SX[1]; SX[1] = SX[2]; SX[2] = m->nx;
        SY[0] = SY[1]; SY[1] = SY[2]; SY[2] = m->ny;
    }
    {
        const s32 m1 = e->m1, m2 = e->m2, m3 = e->m3;
        MAC1 = m1; MAC2 = m2; MAC3 = m3;
        IR1 = m1 < mn ? mn : m1 > 0x7FFF ? 0x7FFF : m1;
        IR2 = m2 < mn ? mn : m2 > 0x7FFF ? 0x7FFF : m2;
        IR3 = m3 < mn ? mn : m3 > 0x7FFF ? 0x7FFF : m3;
        const s64 dp = (s64)(s32)e->dv * DQA + DQB;
        if (dp > 0x7FFFFFFFLL) fl |= 1u << 16;
        else if (dp < -0x80000000LL) fl |= 1u << 15;
        MAC0 = (s32)dp;
        s32 d = (s32)(dp >> 12);
        if (d < 0) { d = 0; fl |= 1u << 12; }
        else if (d > 0x1000) { d = 0x1000; fl |= 1u << 12; }
        IR0 = d;
    }
    FLAG |= fl;
    FASTHIT(0);
    return 1;
}

/* NCCS (n 1) and NCCT (n 3): light, colour, times the primary colour */
GTE_HOT int ncc_fast(int n, int lm)
{
    if (!small_mx(LLM) || !small_mx(LCM) || !small_t(BK)) return 0;
    const s32 mn = lm ? 0 : -0x8000;
    const s32 cr = RGBC_R, cg = RGBC_G, cb = RGBC_B;
    const u32 code = (u32)RGBC_CODE << 24;
    u32 fl = 0;
    s32 m1 = 0, m2 = 0, m3 = 0, i1 = 0, i2 = 0, i3 = 0;
    const s16 *v = V;
    for (int k = 0; k < n; k++, v += 3) {
        const s32 vx = v[0], vy = v[1], vz = v[2];
        s32 a1 = (LLM[0] * vx + LLM[1] * vy + LLM[2] * vz) >> 12;
        s32 a2 = (LLM[3] * vx + LLM[4] * vy + LLM[5] * vz) >> 12;
        s32 a3 = (LLM[6] * vx + LLM[7] * vy + LLM[8] * vz) >> 12;
        SAT_IR(a1, 1, mn); SAT_IR(a2, 2, mn); SAT_IR(a3, 3, mn);
        s32 b1 = BK[0] + ((LCM[0] * a1 + LCM[1] * a2 + LCM[2] * a3) >> 12);
        s32 b2 = BK[1] + ((LCM[3] * a1 + LCM[4] * a2 + LCM[5] * a3) >> 12);
        s32 b3 = BK[2] + ((LCM[6] * a1 + LCM[7] * a2 + LCM[8] * a3) >> 12);
        SAT_IR(b1, 1, mn); SAT_IR(b2, 2, mn); SAT_IR(b3, 3, mn);
        /* (colour * IR << 4) >> 12 */
        m1 = (cr * b1) >> 8; m2 = (cg * b2) >> 8; m3 = (cb * b3) >> 8;
        i1 = m1; i2 = m2; i3 = m3;
        SAT_IR(i1, 1, mn); SAT_IR(i2, 2, mn); SAT_IR(i3, 3, mn);
        s32 r = m1 >> 4, g = m2 >> 4, b = m3 >> 4;
        if (r < 0) { r = 0; fl |= 1u << 21; } else if (r > 0xFF) { r = 0xFF; fl |= 1u << 21; }
        if (g < 0) { g = 0; fl |= 1u << 20; } else if (g > 0xFF) { g = 0xFF; fl |= 1u << 20; }
        if (b < 0) { b = 0; fl |= 1u << 19; } else if (b > 0xFF) { b = 0xFF; fl |= 1u << 19; }
        RGB[0] = RGB[1];
        RGB[1] = RGB[2];
        RGB[2] = (u32)r | ((u32)g << 8) | ((u32)b << 16) | code;
    }
    MAC1 = m1; MAC2 = m2; MAC3 = m3;
    IR1 = i1; IR2 = i2; IR3 = i3;
    FLAG |= fl;
    FASTHIT(1);
    return 1;
}

/* a matrix times a 16-bit vector plus a translation (MVMVA) */
GTE_HOT int mat_vec_fast(const s16 *mx, const s32 *t, s32 vx, s32 vy, s32 vz, int lm)
{
    if (!small_mx(mx) || !small_t(t)) return 0;
    const s32 mn = lm ? 0 : -0x8000;
    u32 fl = 0;
    const s32 m1 = t[0] + ((mx[0] * vx + mx[1] * vy + mx[2] * vz) >> 12);
    const s32 m2 = t[1] + ((mx[3] * vx + mx[4] * vy + mx[5] * vz) >> 12);
    const s32 m3 = t[2] + ((mx[6] * vx + mx[7] * vy + mx[8] * vz) >> 12);
    s32 i1 = m1, i2 = m2, i3 = m3;
    SAT_IR(i1, 1, mn); SAT_IR(i2, 2, mn); SAT_IR(i3, 3, mn);
    MAC1 = m1; MAC2 = m2; MAC3 = m3;
    IR1 = i1; IR2 = i2; IR3 = i3;
    FLAG |= fl;
    FASTHIT(2);
    return 1;
}

GTE_AI void ncs(int vec, int sf, int lm) { light(vec, sf, lm); push_color(); }
GTE_AI void ncds(int vec, int sf, int lm) { light(vec, sf, lm); interp_rgbc(sf, lm); }
GTE_AI void nccs(int vec, int sf, int lm) { light(vec, sf, lm); modulate(sf, lm); }

GTE_AI void mvmva(const int sf, int lm, int mx, int vn, int cv)
{
    const s16 *mat = mx == 0 ? RT : mx == 1 ? LLM : mx == 2 ? LCM : RT;
    s32 vx, vy, vz;
    if (vn < 3) { vx = V[vn * 3]; vy = V[vn * 3 + 1]; vz = V[vn * 3 + 2]; }
    else { vx = IR1; vy = IR2; vz = IR3; }
    if (cv == 2) {
        sat_ir(1, (s32)((((s64)FC[0] << 12) + (s64)mat[0] * vx) >> sf), lm);
        sat_ir(2, (s32)((((s64)FC[1] << 12) + (s64)mat[3] * vx) >> sf), lm);
        sat_ir(3, (s32)((((s64)FC[2] << 12) + (s64)mat[6] * vx) >> sf), lm);
        set_mac(1, (s64)mat[1] * vy + (s64)mat[2] * vz, sf, lm);
        set_mac(2, (s64)mat[4] * vy + (s64)mat[5] * vz, sf, lm);
        set_mac(3, (s64)mat[7] * vy + (s64)mat[8] * vz, sf, lm);
        return;
    }
    const s32 *t = cv == 0 ? TR : cv == 1 ? BK : s_zero3;
    if (sf == 12 && !(((u32)(vx + 0x8000) | (u32)(vy + 0x8000) | (u32)(vz + 0x8000)) & 0xFFFF0000u) &&
        mat_vec_fast(mat, t, vx, vy, vz, lm)) return;
    mat_vec(mat, t, vx, vy, vz, sf, lm);
}

#ifdef RT_PROF
unsigned g_gte_n[4], g_gte_op[64];
extern unsigned g_frame_count;
void gte_count(int kind, u32 cmd)
{
    static int a = -1, b;
    if (a < 0) { a = getenv("RT_PROF_FROM") ? atoi(getenv("RT_PROF_FROM")) : 0; b = getenv("RT_PROF_TO") ? atoi(getenv("RT_PROF_TO")) : 0x7FFFFFFF; }
    if ((int)g_frame_count < a || (int)g_frame_count >= b) return;
    g_gte_n[kind]++;
    if (!kind) g_gte_op[cmd & 0x3F]++;
}
#endif

/* one command with the shift and the limit mode as constants: the 64 bit
   shifts and the saturation bounds fold (see gte_execute_fn) */
GTE_AI void exec_cmd(u32 cmd, const int sf, const int lm)
{
    int mx = (int)((cmd >> 17) & 3), vn = (int)((cmd >> 15) & 3), cv = (int)((cmd >> 13) & 3);

    switch (cmd & 0x3F) {
    case 0x01:
        if (sf == 12 && rtp_fast(1, lm)) break;
        rtp(&V[0], sf, lm, 1);
        break;
    case 0x30:
        if (sf == 12 && rtp_fast(3, lm)) break;
        rtp(&V[0], sf, lm, 0);
        rtp(&V[3], sf, lm, 0);
        rtp(&V[6], sf, lm, 1);
        break;
    case 0x06:
        MAC0 = (s32)check_mac0((s64)SX[0] * (SY[1] - SY[2]) + (s64)SX[1] * (SY[2] - SY[0]) + (s64)SX[2] * (SY[0] - SY[1]));
        break;
    case 0x2D:
        MAC0 = (s32)check_mac0((s64)ZSF3 * (SZ[1] + SZ[2] + SZ[3]));
        OTZ = (u16)sat_sz(MAC0 >> 12);
        break;
    case 0x2E:
        MAC0 = (s32)check_mac0((s64)ZSF4 * (SZ[0] + SZ[1] + SZ[2] + SZ[3]));
        OTZ = (u16)sat_sz(MAC0 >> 12);
        break;
    case 0x12: mvmva(sf, lm, mx, vn, cv); break;
    case 0x28:
        set_mac(1, (s64)IR1 * IR1, sf, lm);
        set_mac(2, (s64)IR2 * IR2, sf, lm);
        set_mac(3, (s64)IR3 * IR3, sf, lm);
        break;
    case 0x0C: {
        s32 a = IR1, b = IR2, d = IR3;
        set_mac(1, (s64)RT[4] * d - (s64)RT[8] * b, sf, lm);
        set_mac(2, (s64)RT[8] * a - (s64)RT[0] * d, sf, lm);
        set_mac(3, (s64)RT[0] * b - (s64)RT[4] * a, sf, lm);
        break;
    }
    case 0x3D:
        set_mac(1, (s64)IR0 * IR1, sf, lm);
        set_mac(2, (s64)IR0 * IR2, sf, lm);
        set_mac(3, (s64)IR0 * IR3, sf, lm);
        push_color();
        break;
    case 0x3E:
        set_mac(1, ((s64)MAC1 << sf) + (s64)IR0 * IR1, sf, lm);
        set_mac(2, ((s64)MAC2 << sf) + (s64)IR0 * IR2, sf, lm);
        set_mac(3, ((s64)MAC3 << sf) + (s64)IR0 * IR3, sf, lm);
        push_color();
        break;
    case 0x10: interp(RGBC_R, RGBC_G, RGBC_B, 16, sf, lm); break;
    case 0x2A:
        for (int i = 0; i < 3; i++)
            interp((s32)(RGB[0] & 0xFF), (s32)((RGB[0] >> 8) & 0xFF), (s32)((RGB[0] >> 16) & 0xFF), 16, sf, lm);
        break;
    case 0x11: interp(IR1, IR2, IR3, 12, sf, lm); break;
    case 0x29: interp_rgbc(sf, lm); break;
    case 0x1E: ncs(0, sf, lm); break;
    case 0x20: ncs(0, sf, lm); ncs(1, sf, lm); ncs(2, sf, lm); break;
    case 0x13: ncds(0, sf, lm); break;
    case 0x16: ncds(0, sf, lm); ncds(1, sf, lm); ncds(2, sf, lm); break;
    case 0x1B:
        if (sf == 12 && ncc_fast(1, lm)) break;
        nccs(0, sf, lm);
        break;
    case 0x3F:
        if (sf == 12 && ncc_fast(3, lm)) break;
        nccs(0, sf, lm); nccs(1, sf, lm); nccs(2, sf, lm);
        break;
    case 0x1C:
        mat_vec(LCM, BK, IR1, IR2, IR3, sf, lm);
        modulate(sf, lm);
        break;
    case 0x14:
        mat_vec(LCM, BK, IR1, IR2, IR3, sf, lm);
        interp_rgbc(sf, lm);
        break;
    }
}

GTE_COLD void exec_sf0(u32 cmd) { exec_cmd(cmd, 0, (cmd & (1u << 10)) != 0); }

void gte_execute_fn(u32 cmd)
{

    if (UNLIKELY(!s_unr_ready)) build_unr();
#ifdef RT_HWPROF
    u32 prof_was = g_hwprof_rt; g_hwprof_rt = 1;
#endif
    FLAG = 0;
    if (LIKELY(cmd & (1u << 19))) exec_cmd(cmd, 12, (cmd & (1u << 10)) != 0);
    else exec_sf0(cmd);
    if (FLAG & 0x7F87E000u) FLAG |= 0x80000000u;
#ifdef RT_HWPROF
    g_hwprof_rt = prof_was;
#endif
}

