#include <stdint.h>
/* fast paths of the software rasterizer, included by gpu.c.
   Used whenever mask checking (and dithering, unless RT_FAST_NO_DITHER) is off,
   which is the common case; everything else goes through the reference code.

   The span/sprite loops are templated on texture depth, colour handling (MOD),
   texture window (TW) and blend mode (BL: 0 = opaque, 1..4 = semi-transparency
   mode 0..3), and copy the GPU state they need into locals: the build uses
   -fno-strict-aliasing, so otherwise every VRAM store would force the globals
   to be reloaded for the next pixel.

   MOD: 0 raw texels, 1 texels modulated per pixel through a ModLut,
        2 palette entries modulated up front into a Pal32 (4/8 bit textures). */

/* constants that aren't ARM immediates: hide them from GCC so it loads them
   into a register instead of expanding each mask into a chain of bic/shifts */
static inline u32 kreg(u32 k)
{
#ifdef __arm__
    __asm__("" : "+r"(k));
#endif
    return k;
}

/* f never has bit 15 set (callers pass a 15-bit colour) */
static inline u16 pk_blend0(u16 b, u16 f)
{
    u32 a = (u32)b & ~0x8000u, c = f;
    return (u16)((a + c - (((u32)b ^ c) & kreg(0x0421u))) >> 1);
}
static inline u16 pk_blend1(u16 b, u16 f)
{
    u32 a = (u32)b & ~0x8000u, c = f, sum = a + c;
    u32 carry = (sum - (((u32)b ^ c) & kreg(0x0421u))) & kreg(0x8420u);
    return (u16)((sum - carry) | (carry - (carry >> 5)));
}
static inline u16 pk_blend2(u16 b, u16 f)
{
    int r = (b & 31) - (f & 31), g = ((b >> 5) & 31) - ((f >> 5) & 31), bl = ((b >> 10) & 31) - ((f >> 10) & 31);
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (bl < 0) bl = 0;
    return (u16)(r | (g << 5) | (bl << 10));
}
static inline u16 pk_blend3(u16 b, u16 f) { return pk_blend1(b, (u16)((f >> 2) & 0x1CE7)); }

/* BL is a compile-time constant in every caller, so this folds to one blend */
#define PK_BLEND(BL, b, f) ((BL) == 1 ? pk_blend0(b, f) : (BL) == 2 ? pk_blend1(b, f) : (BL) == 3 ? pk_blend2(b, f) : pk_blend3(b, f))

/* flat colour modulation tables: texel channel (5 bit) -> modulated, pre-shifted */
typedef struct { u16 r[32], g[32], b[32]; } ModLut;

static void build_mod(ModLut *m, int cr, int cg, int cb)
{
    for (int i = 0; i < 32; i++) {
        int r = (i * cr) >> 7, g = (i * cg) >> 7, b = (i * cb) >> 7;
        m->r[i] = (u16)(r > 31 ? 31 : r);
        m->g[i] = (u16)((g > 31 ? 31 : g) << 5);
        m->b[i] = (u16)((b > 31 ? 31 : b) << 10);
    }
}

#define MODULATE(m, t) ((m)->r[(t) & 31] | (m)->g[((t) >> 5) & 31] | (m)->b[((t) >> 10) & 31])

/* palette already modulated; bit 16 marks the transparent (all zero) texel */
#define PAL_SKIP 0x10000u
static void build_pal(u32 *pal, const u16 *clut, int n, const ModLut *m)
{
    for (int i = 0; i < n; i++) {
        u32 t = clut[i];
        pal[i] = t ? (u32)MODULATE(m, t) | (t & 0x8000) : PAL_SKIP;
    }
}

/* texture page origin; tex_fast_ok() guarantees no texel address can wrap
   around VRAM, so the fast paths index from here without masking */
#define FAST_LOCALS                                                                         \
    const u16 *l_tex = g_vram + tpy * VRAM_W + tpx;                                         \
    const u32 l_ua = tw_uand, l_uo = tw_uor, l_va = tw_vand, l_vo = tw_vor;                 \
    (void)l_tex; (void)l_ua; (void)l_uo; (void)l_va; (void)l_vo;

/* v <= 255 and tpy is 0 or 256, so rows never wrap; columns only can for
   8 bit pages at x 960 and 16 bit pages past x 768 (left to the reference code) */
static inline int tex_fast_ok(void)
{
    return tdepth == 0 || (tdepth == 1 && tpx + 128 <= VRAM_W) || (tdepth == 2 && tpx + 256 <= VRAM_W);
}

/* palette index (4/8 bit) or the texel itself (16 bit) at texture column u of row */
#define FETCH(DEPTH, row, u)                                                                \
    ((DEPTH) == 0 ? ((u32)((const u8 *)(row))[(u) >> 1] >> (((u) & 1) << 2)) & 0xF :         \
     (DEPTH) == 1 ? (u32)((const u8 *)(row))[u] :                                           \
                    (u32)(row)[u])

/* fetched value -> entry: final colour plus bit 15, or PAL_SKIP */
#define ENTRY(DEPTH, MOD, x, pal, m)                                                        \
    ({                                                                                      \
        u32 _e;                                                                             \
        if ((MOD) == 2) _e = ((const u32 *)(pal))[x];                                       \
        else {                                                                              \
            u32 _t = (DEPTH) < 2 ? ((const u16 *)(pal))[x] : (x);                           \
            _e = !_t ? PAL_SKIP : (MOD) ? (u32)MODULATE(m, _t) | (_t & 0x8000) : _t;        \
        }                                                                                   \
        _e;                                                                                 \
    })

/* one textured output pixel: blend, store */
#define PUT(BL, d, e, mor)                                                                  \
    do {                                                                                    \
        if (!((e) & PAL_SKIP)) {                                                            \
            if (!(BL)) *(d) = (u16)(e) | (mor);   /* (e & 0x7FFF) | (e & 0x8000) == e */    \
            else {                                                                          \
                u16 _o = (u16)((e) & 0x7FFF);                                               \
                if ((e) & 0x8000) _o = PK_BLEND(BL, *(d), _o);                              \
                *(d) = _o | (u16)((e) & 0x8000) | (mor);                                    \
            }                                                                               \
        }                                                                                   \
    } while (0)

/* the same entry on two neighbouring pixels (half horizontal texture resolution) */
#define PUT2(BL, d, e, mor)                                                                 \
    do {                                                                                    \
        if (!((e) & PAL_SKIP)) {                                                            \
            if (!(BL)) { u16 _o = (u16)(e) | (mor); (d)[0] = _o; (d)[1] = _o; }             \
            else {                                                                          \
                u16 _f = (u16)((e) & 0x7FFF), _o0 = _f, _o1 = _f;                           \
                if ((e) & 0x8000) { _o0 = PK_BLEND(BL, (d)[0], _f); _o1 = PK_BLEND(BL, (d)[1], _f); } \
                (d)[0] = _o0 | (u16)((e) & 0x8000) | (mor);                                 \
                (d)[1] = _o1 | (u16)((e) & 0x8000) | (mor);                                 \
            }                                                                               \
        }                                                                                   \
    } while (0)

#define TROW(TW, v) (l_tex + ((int)((TW) ? (((v) & l_va) | l_vo) : (v)) << 10))

/* one sprite row of a 4/8 bit texture without texture window: an unaligned
   head, then one texture word per 4 (or 2) texels, then the tail.
   Always inlined with constant DEPTH/MOD/BL so it specializes fully. */
static inline __attribute__((always_inline)) void
frect_row_pal(const int DEPTH, const int MOD, const int BL, u16 *dst, const u16 *row, int px, int x1, u32 u,
              const void *pal, const ModLut *m, u16 mor)
{
    const u32 per = DEPTH == 0 ? 4 : 2, bits = DEPTH == 0 ? 4 : 8, msk = DEPTH == 0 ? 0xF : 0xFF;
    u16 *d = dst + px;
    for (; px < x1 && (u & (per - 1)); px++, d++, u = (u + 1) & 0xFF) {
        u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, u), pal, m);
        PUT(BL, d, e, mor);
    }
    for (; x1 - px >= (int)per; px += per, d += per, u = (u + per) & 0xFF) {
        u32 w = row[u / per];
        u32 e0 = ENTRY(DEPTH, MOD, w & msk, pal, m);
        u32 e1 = ENTRY(DEPTH, MOD, (w >> bits) & msk, pal, m);
        PUT(BL, d, e0, mor);
        PUT(BL, d + 1, e1, mor);
        if (DEPTH == 0) {
            u32 e2 = ENTRY(DEPTH, MOD, (w >> 8) & msk, pal, m);
            u32 e3 = ENTRY(DEPTH, MOD, (w >> 12) & msk, pal, m);
            PUT(BL, d + 2, e2, mor);
            PUT(BL, d + 3, e3, mor);
        }
    }
    for (; px < x1; px++, d++, u = (u + 1) & 0xFF) {
        u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, u), pal, m);
        PUT(BL, d, e, mor);
    }
}

/* ---- textured sprites (and triangle spans that map 1:1 onto a texture row) ---- */
#define DEF_FRECT(NAME, DEPTH, MOD, BL, TW)                                                 \
    static void NAME(int x0, int x1, int y0, int y1, int ubase, int vbase, const void *pal, \
                     const ModLut *m, u16 mor)                                              \
    {                                                                                       \
        FAST_LOCALS                                                                         \
        for (int py = y0; py < y1; py++) {                                                  \
            u16 *dst = g_vram + py * VRAM_W;                                                \
            const u16 *row = TROW(TW, (u32)(vbase + py) & 0xFF);                            \
            int px = x0;                                                                    \
            if ((DEPTH) < 2 && !(TW)) {                                                     \
                frect_row_pal(DEPTH, MOD, BL, dst, row, px, x1, (u32)(ubase + px) & 0xFF, pal, m, mor); \
                continue;                                                                   \
            }                                                                               \
            for (; px < x1; px++) {                                                         \
                u32 u = (u32)(ubase + px) & 0xFF;                                           \
                if (TW) u = (u & l_ua) | l_uo;                                              \
                u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, u), pal, m);                    \
                PUT(BL, dst + px, e, mor);                                                  \
            }                                                                               \
        }                                                                                   \
    }

/* expands X(suffix, MOD, BL, TW) for every variant of one depth */
#define VARIANTS(X)                                                                         \
    X(r0, 0, 0, 0) X(r1, 0, 1, 0) X(r2, 0, 2, 0) X(r3, 0, 3, 0) X(r4, 0, 4, 0)              \
    X(m0, 1, 0, 0) X(m1, 1, 1, 0) X(m2, 1, 2, 0) X(m3, 1, 3, 0) X(m4, 1, 4, 0)              \
    X(p0, 2, 0, 0) X(p1, 2, 1, 0) X(p2, 2, 2, 0) X(p3, 2, 3, 0) X(p4, 2, 4, 0)              \
    X(r0w, 0, 0, 1) X(r1w, 0, 1, 1) X(r2w, 0, 2, 1) X(r3w, 0, 3, 1) X(r4w, 0, 4, 1)         \
    X(m0w, 1, 0, 1) X(m1w, 1, 1, 1) X(m2w, 1, 2, 1) X(m3w, 1, 3, 1) X(m4w, 1, 4, 1)         \
    X(p0w, 2, 0, 1) X(p1w, 2, 1, 1) X(p2w, 2, 2, 1) X(p3w, 2, 3, 1) X(p4w, 2, 4, 1)
/* 16 bit textures have no palette: their MOD 2 slot is never selected */
#define VARIANTS16(X)                                                                       \
    X(r0, 0, 0, 0) X(r1, 0, 1, 0) X(r2, 0, 2, 0) X(r3, 0, 3, 0) X(r4, 0, 4, 0)              \
    X(m0, 1, 0, 0) X(m1, 1, 1, 0) X(m2, 1, 2, 0) X(m3, 1, 3, 0) X(m4, 1, 4, 0)              \
    X(r0w, 0, 0, 1) X(r1w, 0, 1, 1) X(r2w, 0, 2, 1) X(r3w, 0, 3, 1) X(r4w, 0, 4, 1)         \
    X(m0w, 1, 0, 1) X(m1w, 1, 1, 1) X(m2w, 1, 2, 1) X(m3w, 1, 3, 1) X(m4w, 1, 4, 1)
/* table layout: [tw][mod][bl] */
#define VTABLE(P)                                                                           \
    { { { P##r0, P##r1, P##r2, P##r3, P##r4 }, { P##m0, P##m1, P##m2, P##m3, P##m4 },      \
        { P##p0, P##p1, P##p2, P##p3, P##p4 } },                                            \
      { { P##r0w, P##r1w, P##r2w, P##r3w, P##r4w }, { P##m0w, P##m1w, P##m2w, P##m3w, P##m4w }, \
        { P##p0w, P##p1w, P##p2w, P##p3w, P##p4w } } }
#define VTABLE16(P)                                                                         \
    { { { P##r0, P##r1, P##r2, P##r3, P##r4 }, { P##m0, P##m1, P##m2, P##m3, P##m4 } },    \
      { { P##r0w, P##r1w, P##r2w, P##r3w, P##r4w }, { P##m0w, P##m1w, P##m2w, P##m3w, P##m4w } } }

#define FR4(S, MOD, BL, TW) DEF_FRECT(frect4_##S, 0, MOD, BL, TW)
#define FR8(S, MOD, BL, TW) DEF_FRECT(frect8_##S, 1, MOD, BL, TW)
#define FR16(S, MOD, BL, TW) DEF_FRECT(frect16_##S, 2, MOD, BL, TW)
VARIANTS(FR4)
VARIANTS(FR8)
VARIANTS16(FR16)

typedef void (*FRectFn)(int, int, int, int, int, int, const void *, const ModLut *, u16);
static const FRectFn s_frect[3][2][3][5] = { VTABLE(frect4_), VTABLE(frect8_), VTABLE16(frect16_) };

/* blend selector for the tables: 0 opaque, else mode + 1 */
static inline int bl_index(int semi) { return semi ? blend + 1 : 0; }

/* two pixels at once: 15-bit fields summed per halfword never carry into the
   other halfword, so blend modes 0/1 work on packed pairs (checked bit-exact
   against pk_blend0/1 for random inputs) */
static inline u32 pk2_blend0(u32 b, u32 f)
{
    u32 a = b & kreg(0x7FFF7FFFu);
    return (a + f - ((b ^ f) & kreg(0x04210421u))) >> 1;
}
static inline u32 pk2_blend1(u32 b, u32 f)
{
    u32 a = b & kreg(0x7FFF7FFFu), sum = a + f;
    u32 carry = (sum - ((b ^ f) & kreg(0x04210421u))) & kreg(0x84208420u);
    return (sum - carry) | (carry - (carry >> 5));
}

#define FILL_PAIRS(EXPR1, EXPR2)                                                            \
    do {                                                                                    \
        int i = 0;                                                                          \
        if (n > 0 && ((uintptr_t)dst & 2)) { dst[0] = (u16)(EXPR1(dst[0])); i = 1; }       \
        u32 *d32 = (u32 *)(dst + i);                                                        \
        for (; i + 1 < n; i += 2, d32++) *d32 = EXPR2(*d32);                                \
        if (i < n) dst[i] = (u16)(EXPR1(dst[i]));                                           \
    } while (0)

static void fill_span(u16 *dst, int n, u16 c, int semi, u16 mor)
{
    u32 c2 = c | ((u32)c << 16), m2 = mor | ((u32)mor << 16);
    u16 c3 = (u16)((c >> 2) & 0x1CE7);
    u32 c32 = c3 | ((u32)c3 << 16);
#define OP0_1(x) (c | mor)
#define OP0_2(x) (c2 | m2)
#define OP1_1(x) (pk_blend0(x, c) | mor)
#define OP1_2(x) (pk2_blend0(x, c2) | m2)
#define OP2_1(x) (pk_blend1(x, c) | mor)
#define OP2_2(x) (pk2_blend1(x, c2) | m2)
#define OP4_1(x) (pk_blend1(x, c3) | mor)
#define OP4_2(x) (pk2_blend1(x, c32) | m2)
    switch (bl_index(semi)) {
    case 0: FILL_PAIRS(OP0_1, OP0_2); break;
    case 1: FILL_PAIRS(OP1_1, OP1_2); break;
    case 2: FILL_PAIRS(OP2_1, OP2_2); break;
    case 3: for (int i = 0; i < n; i++) dst[i] = PK_BLEND(3, dst[i], c) | mor; break;
    default: FILL_PAIRS(OP4_1, OP4_2); break;
    }
#undef OP0_1
#undef OP0_2
#undef OP1_1
#undef OP1_2
#undef OP2_1
#undef OP2_2
#undef OP4_1
#undef OP4_2
}


/* how the texels of a primitive get their colour; fills m / pal as needed.
   Returns the MOD index and the palette pointer to hand to the span code.

   Building these tables costs as much as drawing hundreds of pixels, and a 3D
   scene has a triangle per face with its own light level, so they are kept:
   the same colours and CLUTs come back within the frame and in the next one.
   Everything is per GPU copy (thread). */
#define MODC_BITS 6
static const ModLut *get_mod(int cr, int cg, int cb)
{
    static ModLut lut[1 << MODC_BITS];
    static u32 key[1 << MODC_BITS];     /* colour + 1, 0 = empty */
    u32 k = ((u32)cr | ((u32)cg << 8) | ((u32)cb << 16)) + 1u;
    u32 h = (k * 2654435761u) >> (32 - MODC_BITS);
    if (key[h] != k) { build_mod(&lut[h], cr, cg, cb); key[h] = k; }
    return &lut[h];
}

/* shaded palettes, checked against the CLUT's current contents */
typedef struct { u32 key; const u16 *cl; u16 src[16]; u32 pal[16]; } Pal16Slot;
typedef struct { u32 key; const u16 *cl; u16 src[256]; u32 pal[256]; } Pal256Slot;
#define PAL16C_BITS 5
#define PAL256C_BITS 3

static int setup_colour(int raw, int cr, int cg, int cb, int clut, int area, const ModLut **m, u32 *pal, const void **out)
{
    const u16 *cl = tdepth < 2 ? clut_ptr(clut) : NULL;
    if (!raw && cr == 0x80 && cg == 0x80 && cb == 0x80) raw = 1;   /* (t * 128) >> 7 == t */
    *out = cl;
    if (raw) return 0;
    (void)pal;
    u32 k = ((u32)cr | ((u32)cg << 8) | ((u32)cb << 16)) + 1u;
    if (tdepth == 0 && area >= 16) {
        static Pal16Slot slot[1 << PAL16C_BITS];
        Pal16Slot *s = &slot[((k ^ (u32)(uintptr_t)cl) * 2654435761u) >> (32 - PAL16C_BITS)];
        if (s->key != k || s->cl != cl || memcmp(s->src, cl, sizeof s->src)) {
            *m = get_mod(cr, cg, cb);
            build_pal(s->pal, cl, 16, *m);
            memcpy(s->src, cl, sizeof s->src);
            s->key = k;
            s->cl = cl;
        }
        *out = s->pal;
        return 2;
    }
    if (tdepth == 1) {
        static Pal256Slot slot[1 << PAL256C_BITS];
        Pal256Slot *s = &slot[((k ^ (u32)(uintptr_t)cl) * 2654435761u) >> (32 - PAL256C_BITS)];
        if (s->key == k && s->cl == cl && !memcmp(s->src, cl, sizeof s->src)) { *out = s->pal; return 2; }
        if (area >= 256) {
            *m = get_mod(cr, cg, cb);
            build_pal(s->pal, cl, 256, *m);
            memcpy(s->src, cl, sizeof s->src);
            s->key = k;
            s->cl = cl;
            *out = s->pal;
            return 2;
        }
    }
    *m = get_mod(cr, cg, cb);
    return 1;
}

/* ---- 4 bit opaque sprites through a pair table ----
   Background tiles are 4 bit, unblended and unmodulated. A table indexed by a
   texture byte gives both of its texels already looked up (low texel in the
   low halfword), so there is one lookup per two pixels, and when both are
   non-transparent and the destination is word aligned a single 32-bit store.
   Tables are cached by CLUT contents (a handful of CLUTs cover a room). */
#define PAIR_SLOTS 8
typedef struct { u16 clut[16]; u32 tab[256]; u32 used; } PairTab;

static const u32 *pair_table(const u16 *cl)
{
    static PairTab slots[PAIR_SLOTS];
    static u32 clock;
    int victim = 0;
    for (int i = 0; i < PAIR_SLOTS; i++) {
        if (slots[i].used && !memcmp(slots[i].clut, cl, 32)) { slots[i].used = ++clock; return slots[i].tab; }
        if (slots[i].used < slots[victim].used) victim = i;
    }
    PairTab *t = &slots[victim];
    memcpy(t->clut, cl, 32);
    for (int i = 0; i < 256; i++) t->tab[i] = cl[i & 15] | ((u32)cl[i >> 4] << 16);
    t->used = ++clock;
    return t->tab;
}

static inline void put_pair(u16 *d, u32 pr, int aligned)
{
    /* no zero halfword (exact "has zero element" test) -> both texels opaque */
    if (!((pr - kreg(0x00010001u)) & ~pr & kreg(0x80008000u))) {
        if (aligned) *(u32 *)d = pr;
        else { d[0] = (u16)pr; d[1] = (u16)(pr >> 16); }
    } else {
        if (pr & 0xFFFF) d[0] = (u16)pr;
        if (pr >> 16) d[1] = (u16)(pr >> 16);
    }
}

static void frect4_pairs(int x0, int x1, int y0, int y1, int ubase, int vbase, const u16 *cl, const u32 *tab)
{
    FAST_LOCALS
    for (int py = y0; py < y1; py++) {
        u16 *dst = g_vram + py * VRAM_W;
        const u16 *row = TROW(0, (u32)(vbase + py) & 0xFF);
        int px = x0;
        u32 u = (u32)(ubase + px) & 0xFF;
        /* head: up to a texture word boundary */
        for (; px < x1 && (u & 3); px++, u = (u + 1) & 0xFF) {
            u16 t = cl[(row[u >> 2] >> ((u & 3) << 2)) & 0xF];
            if (t) dst[px] = t;
        }
        u16 *d = dst + px;
        if (!((uintptr_t)d & 2)) {
            for (; x1 - px >= 4; px += 4, d += 4, u = (u + 4) & 0xFF) {
                u32 w = row[u >> 2];
                put_pair(d, tab[w & 0xFF], 1);
                put_pair(d + 2, tab[w >> 8], 1);
            }
        } else {
            for (; x1 - px >= 4; px += 4, d += 4, u = (u + 4) & 0xFF) {
                u32 w = row[u >> 2];
                put_pair(d, tab[w & 0xFF], 0);
                put_pair(d + 2, tab[w >> 8], 0);
            }
        }
        for (; px < x1; px++, u = (u + 1) & 0xFF) {
            u16 t = cl[(row[u >> 2] >> ((u & 3) << 2)) & 0xF];
            if (t) dst[px] = t;
        }
    }
}

/* returns 1 if handled */
static int fast_rect(int x0, int x1, int y0, int y1, int x, int y, int u0, int v0, int clut,
                     int cr, int cg, int cb, int tex, int semi, int raw)
{
    if (check_mask) return 0;
    if (!tex) {
        u16 c = (u16)((cr >> 3) | ((cg >> 3) << 5) | ((cb >> 3) << 10));
        u16 mor = set_mask ? 0x8000 : 0;
        for (int py = y0; py < y1; py++) fill_span(g_vram + py * VRAM_W + x0, x1 - x0, c, semi, mor);
        return 1;
    }
    if (tdepth == 3 || !tex_fast_ok()) return 0;
    const ModLut *m = NULL;
    u32 pal[256];
    const void *p;
    int mod = setup_colour(raw, cr, cg, cb, clut, (x1 - x0) * (y1 - y0), &m, pal, &p);
    int tw = tw_uand != 0xFF || tw_uor || tw_vand != 0xFF || tw_vor;
    if (tdepth == 0 && !tw && mod == 0 && !semi && !set_mask && (x1 - x0) >= 8) {
        frect4_pairs(x0, x1, y0, y1, u0 - x, v0 - y, (const u16 *)p, pair_table((const u16 *)p));
        return 1;
    }
    s_frect[tdepth][tw][mod][bl_index(semi)](x0, x1, y0, y1, u0 - x, v0 - y, p, m, set_mask ? 0x8000 : 0);
    return 1;
}

/* ---- triangles ---- */
typedef struct { s32 dudx, dvdx, drdx, dgdx, dbdx; } Steps;

#define DEF_FSPAN_T(NAME, DEPTH, MOD, BL, TW)                                               \
    static void NAME(u16 *dst, int n, s32 u, s32 v, const Steps *st, const void *pal,       \
                     const ModLut *m, u16 mor)                                              \
    {                                                                                       \
        FAST_LOCALS                                                                         \
        s32 du = st->dudx, dv = st->dvdx;                                                   \
        if (g_gpu_half && n >= 4) {                                                         \
            /* one texel per pixel pair, pairs on even screen columns */                    \
            if ((uintptr_t)dst & 2) {                                                       \
                u32 tu = (u32)(u >> 16) & 0xFF;                                             \
                if (TW) tu = (tu & l_ua) | l_uo;                                            \
                const u16 *row = TROW(TW, (u32)(v >> 16) & 0xFF);                           \
                u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, tu), pal, m);                   \
                PUT(BL, dst, e, mor);                                                       \
                dst++; n--; u += du; v += dv;                                               \
            }                                                                               \
            s32 du2 = du * 2, dv2 = dv * 2;                                                 \
            s32 uc = u + (du >> 1), vc = v + (dv >> 1);                                     \
            u16 *end = dst + (n & ~1);                                                      \
            for (; dst != end; dst += 2, uc += du2, vc += dv2) {                            \
                u32 tu = (u32)(uc >> 16) & 0xFF;                                            \
                if (TW) tu = (tu & l_ua) | l_uo;                                            \
                const u16 *row = TROW(TW, (u32)(vc >> 16) & 0xFF);                          \
                u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, tu), pal, m);                   \
                PUT2(BL, dst, e, mor);                                                      \
            }                                                                               \
            if (n & 1) {                                                                    \
                u += du * (n & ~1); v += dv * (n & ~1);                                     \
                u32 tu = (u32)(u >> 16) & 0xFF;                                             \
                if (TW) tu = (tu & l_ua) | l_uo;                                            \
                const u16 *row = TROW(TW, (u32)(v >> 16) & 0xFF);                           \
                u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, tu), pal, m);                   \
                PUT(BL, dst, e, mor);                                                       \
            }                                                                               \
            return;                                                                         \
        }                                                                                   \
        if (dv == 0) {                                                                      \
            const u16 *row = TROW(TW, (u32)(v >> 16) & 0xFF);                               \
            for (int i = 0; i < n; i++, u += du) {                                          \
                u32 tu = (u32)(u >> 16) & 0xFF;                                             \
                if (TW) tu = (tu & l_ua) | l_uo;                                            \
                u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, tu), pal, m);                   \
                PUT(BL, dst + i, e, mor);                                                   \
            }                                                                               \
            return;                                                                         \
        }                                                                                   \
        for (int i = 0; i < n; i++, u += du, v += dv) {                                     \
            u32 tu = (u32)(u >> 16) & 0xFF;                                                 \
            if (TW) tu = (tu & l_ua) | l_uo;                                                \
            const u16 *row = TROW(TW, (u32)(v >> 16) & 0xFF);                               \
            u32 e = ENTRY(DEPTH, MOD, FETCH(DEPTH, row, tu), pal, m);                       \
            PUT(BL, dst + i, e, mor);                                                       \
        }                                                                                   \
    }

#define FS4(S, MOD, BL, TW) DEF_FSPAN_T(fspan4_##S, 0, MOD, BL, TW)
#define FS8(S, MOD, BL, TW) DEF_FSPAN_T(fspan8_##S, 1, MOD, BL, TW)
#define FS16(S, MOD, BL, TW) DEF_FSPAN_T(fspan16_##S, 2, MOD, BL, TW)
VARIANTS(FS4)
VARIANTS(FS8)
VARIANTS16(FS16)

/* gouraud textured: per pixel modulation. Done in two passes over the span
   (texels into a buffer, then shade + blend) so that each loop's state fits in
   the ARM11 registers; the one-pass version spilled five steps per pixel. */
/* shade (5 bits, 16 = x1) times channel (5 bits), clamped */
static u8 s_shade5[32 * 32];
static void build_shade5(void)
{
    for (int sv = 0; sv < 32; sv++)
        for (int c = 0; c < 32; c++) {
            int o = (c * (sv * 8 + 4)) >> 7;
            s_shade5[sv * 32 + c] = (u8)(o > 31 ? 31 : o);
        }
}

/* one texel shaded through the table onto CNT (1 or 2) pixels */
#define TG_HALF_PIX(DEPTH, BL, TW, CNT, D, U, V, R, G, B)                                   \
    do {                                                                                    \
        u32 tu_ = (u32)((U) >> 16) & 0xFF;                                                  \
        if (TW) tu_ = (tu_ & l_ua) | l_uo;                                                  \
        const u16 *row_ = TROW(TW, (u32)((V) >> 16) & 0xFF);                                \
        u32 x_ = FETCH(DEPTH, row_, tu_);                                                   \
        u32 t_ = (DEPTH) < 2 ? clut[x_] : x_;                                               \
        if (t_) {                                                                           \
            u32 o_ = sh[(((u32)(R) >> 14) & 0x3E0) | (t_ & 31)] |                           \
                     ((u32)sh[(((u32)(G) >> 14) & 0x3E0) | ((t_ >> 5) & 31)] << 5) |        \
                     ((u32)sh[(((u32)(B) >> 14) & 0x3E0) | ((t_ >> 10) & 31)] << 10);       \
            u32 k_ = (t_ & 0x8000) | mor;                                                   \
            if ((BL) && (t_ & 0x8000)) {                                                    \
                if ((CNT) == 2) (D)[1] = PK_BLEND(BL, (D)[1], (u16)o_) | (u16)k_;           \
                (D)[0] = PK_BLEND(BL, (D)[0], (u16)o_) | (u16)k_;                           \
            } else {                                                                        \
                (D)[0] = (u16)(o_ | k_);                                                    \
                if ((CNT) == 2) (D)[1] = (u16)(o_ | k_);                                    \
            }                                                                               \
        }                                                                                   \
    } while (0)

#define TG_CHUNK 64
#define DEF_FSPAN_TG(NAME, DEPTH, BL, TW)                                                   \
    static void NAME(u16 *dst, int n, s32 u, s32 v, s32 r, s32 g, s32 b, const Steps *st,   \
                     const u16 *clut, u16 mor)                                              \
    {                                                                                       \
        FAST_LOCALS                                                                         \
        u16 tb[TG_CHUNK];                                                                   \
        if (g_gpu_half) {                                                                   \
            /* one texel and one shade per pixel pair, pairs on even screen columns;        \
               the shade goes through a table with 32 levels per channel */                 \
            s32 du = st->dudx, dv = st->dvdx, dr = st->drdx, dg = st->dgdx, db_ = st->dbdx; \
            const u8 *sh = s_shade5;                                                        \
            if (((uintptr_t)dst & 2) && n > 0) {                                            \
                TG_HALF_PIX(DEPTH, BL, TW, 1, dst, u, v, r, g, b);                          \
                dst++; n--; u += du; v += dv; r += dr; g += dg; b += db_;                   \
            }                                                                               \
            {                                                                               \
                s32 uc = u + (du >> 1), vc = v + (dv >> 1);                                 \
                s32 rc = r + (dr >> 1), gc = g + (dg >> 1), bc = b + (db_ >> 1);            \
                s32 du2 = du * 2, dv2 = dv * 2, dr2 = dr * 2, dg2 = dg * 2, db2 = db_ * 2;  \
                u16 *d = dst, *de = dst + (n & ~1);                                         \
                for (; d < de; d += 2, uc += du2, vc += dv2, rc += dr2, gc += dg2, bc += db2) \
                    TG_HALF_PIX(DEPTH, BL, TW, 2, d, uc, vc, rc, gc, bc);                   \
            }                                                                               \
            if (n & 1) {                                                                    \
                int k = n & ~1;                                                             \
                TG_HALF_PIX(DEPTH, BL, TW, 1, dst + k, u + du * k, v + dv * k, r + dr * k, g + dg * k, b + db_ * k);  \
            }                                                                               \
            return;                                                                         \
        }                                                                                   \
        while (n > 0) {                                                                     \
            int c = n < TG_CHUNK ? n : TG_CHUNK;                                            \
            {                                                                               \
                s32 du = st->dudx, dv = st->dvdx;                                           \
                for (int i = 0; i < c; i++, u += du, v += dv) {                             \
                    u32 tu = (u32)(u >> 16) & 0xFF;                                         \
                    if (TW) tu = (tu & l_ua) | l_uo;                                        \
                    const u16 *row = TROW(TW, (u32)(v >> 16) & 0xFF);                       \
                    u32 x = FETCH(DEPTH, row, tu);                                          \
                    tb[i] = (DEPTH) < 2 ? clut[x] : (u16)x;                                 \
                }                                                                           \
            }                                                                               \
            {                                                                               \
                s32 dr = st->drdx, dg = st->dgdx, db_ = st->dbdx;                           \
                for (int i = 0; i < c; i++, r += dr, g += dg, b += db_) {                   \
                    u32 t = tb[i];                                                          \
                    if (!t) continue;                                                       \
                    u32 fr = ((t & 31) * (u32)(r >> 16)) >> 7;                              \
                    u32 fg = (((t >> 5) & 31) * (u32)(g >> 16)) >> 7;                       \
                    u32 fb = (((t >> 10) & 31) * (u32)(b >> 16)) >> 7;                      \
                    if (fr > 31) fr = 31;                                                   \
                    if (fg > 31) fg = 31;                                                   \
                    if (fb > 31) fb = 31;                                                   \
                    u16 o = (u16)(fr | (fg << 5) | (fb << 10));                             \
                    if ((BL) && (t & 0x8000)) o = PK_BLEND(BL, dst[i], o);                  \
                    dst[i] = o | (u16)(t & 0x8000) | mor;                                   \
                }                                                                           \
            }                                                                               \
            dst += c;                                                                       \
            n -= c;                                                                         \
        }                                                                                   \
    }

/* gouraud variants only exist modulated; MOD is ignored */
#define FG4(S, MOD, BL, TW) DEF_FSPAN_TG(fspan4g_##S, 0, BL, TW)
#define FG8(S, MOD, BL, TW) DEF_FSPAN_TG(fspan8g_##S, 1, BL, TW)
#define FG16(S, MOD, BL, TW) DEF_FSPAN_TG(fspan16g_##S, 2, BL, TW)
#define GVARIANTS(X)                                                                        \
    X(0, 1, 0, 0) X(1, 1, 1, 0) X(2, 1, 2, 0) X(3, 1, 3, 0) X(4, 1, 4, 0)                   \
    X(0w, 1, 0, 1) X(1w, 1, 1, 1) X(2w, 1, 2, 1) X(3w, 1, 3, 1) X(4w, 1, 4, 1)
GVARIANTS(FG4)
GVARIANTS(FG8)
GVARIANTS(FG16)
#define GTABLE(P) { { P##0, P##1, P##2, P##3, P##4 }, { P##0w, P##1w, P##2w, P##3w, P##4w } }

typedef void (*FSpanT)(u16 *, int, s32, s32, const Steps *, const void *, const ModLut *, u16);
static const FSpanT s_fspan[3][2][3][5] = { VTABLE(fspan4_), VTABLE(fspan8_), VTABLE16(fspan16_) };
typedef void (*FSpanTG)(u16 *, int, s32, s32, s32, s32, s32, const Steps *, const u16 *, u16);
static const FSpanTG s_fspang[3][2][5] = { GTABLE(fspan4g_), GTABLE(fspan8g_), GTABLE(fspan16g_) };

/* untextured gouraud span */
#define DEF_GSPAN(NAME, BL)                                                                 \
    static void NAME(u16 *dst, int n, s32 r, s32 g, s32 b, const Steps *st, u16 mor)        \
    {                                                                                       \
        s32 dr = st->drdx, dg = st->dgdx, db_ = st->dbdx;                                   \
        if (!(BL) && g_gpu_half && n >= 4) {                                                \
            /* one colour per pixel pair, stored as one word */                             \
            if ((uintptr_t)dst & 2) {                                                       \
                *dst++ = (u16)(((r >> 19) & 31) | (((g >> 19) & 31) << 5) | (((b >> 19) & 31) << 10)) | mor; \
                n--; r += dr; g += dg; b += db_;                                            \
            }                                                                               \
            u32 *d32 = (u32 *)dst, m2 = mor | ((u32)mor << 16);                             \
            s32 rc = r + (dr >> 1), gc = g + (dg >> 1), bc = b + (db_ >> 1);                \
            s32 dr2 = dr * 2, dg2 = dg * 2, db2 = db_ * 2;                                  \
            for (int i = n >> 1; i > 0; i--, rc += dr2, gc += dg2, bc += db2) {             \
                u32 o = (u32)(((rc >> 19) & 31) | (((gc >> 19) & 31) << 5) | (((bc >> 19) & 31) << 10)); \
                *d32++ = o | (o << 16) | m2;                                                \
            }                                                                               \
            if (n & 1) {                                                                    \
                int k = n & ~1;                                                             \
                r += dr * k; g += dg * k; b += db_ * k;                                     \
                dst[k] = (u16)(((r >> 19) & 31) | (((g >> 19) & 31) << 5) | (((b >> 19) & 31) << 10)) | mor; \
            }                                                                               \
            return;                                                                         \
        }                                                                                   \
        for (int i = 0; i < n; i++, r += dr, g += dg, b += db_) {                           \
            u16 o = (u16)(((r >> 19) & 31) | (((g >> 19) & 31) << 5) | (((b >> 19) & 31) << 10)); \
            dst[i] = ((BL) ? PK_BLEND(BL, dst[i], o) : o) | mor;                            \
        }                                                                                   \
    }
DEF_GSPAN(gspan0, 0) DEF_GSPAN(gspan1, 1) DEF_GSPAN(gspan2, 2) DEF_GSPAN(gspan3, 3) DEF_GSPAN(gspan4, 4)
typedef void (*GSpanFn)(u16 *, int, s32, s32, s32, const Steps *, u16);
static const GSpanFn s_gspan[5] = { gspan0, gspan1, gspan2, gspan3, gspan4 };

/* 4 bit palette shaded by one colour, exactly as DEF_FSPAN_TG would shade it */
static void build_pal16_shaded(u32 *pal, const u16 *clut, u32 cr, u32 cg, u32 cb)
{
    for (int i = 0; i < 16; i++) {
        u32 t = clut[i];
        if (!t) { pal[i] = PAL_SKIP; continue; }
        u32 fr = ((t & 31) * cr) >> 7, fg = (((t >> 5) & 31) * cg) >> 7, fb = (((t >> 10) & 31) * cb) >> 7;
        if (fr > 31) fr = 31;
        if (fg > 31) fg = 31;
        if (fb > 31) fb = 31;
        pal[i] = fr | (fg << 5) | (fb << 10) | (t & 0x8000);
    }
}

/* returns 1 if handled */
/* gradients are rounded: truncation turns exact 1:1 mappings into 0xFFFF steps */
/* x step of an edge per line, 16.16: dx * 65536 / dy truncated, as the double
   division gives it (checked for every dx in +-1023 and dy up to 511), with a
   multiplication by 2^36 / dy rounded up instead of a division */
static u64 s_recip[512];
static inline s32 edge_step(int dx, int dy)
{
    if (UNLIKELY(!s_recip[1])) for (int d = 1; d < 512; d++) s_recip[d] = ((1ull << 36) + (u32)d - 1) / (u32)d;
    const u32 n = (u32)(dx < 0 ? -dx : dx) << 16;
    const s32 q = (s32)(((u64)n * s_recip[dy]) >> 36);
    return dx < 0 ? -q : q;
}

static inline s32 rnd16(double x) { return (s32)(x >= 0 ? x + 0.5 : x - 0.5); }

#if defined(RT_GPU_PROF) && GPU_MAIN
u32 g_tri_calls, g_tri_spans;
#endif
/* runs: NULL to walk the edges, or the spans to draw (see cover_tri), packed
   y << 21 | x0 << 11 | length, top to bottom */
static inline __attribute__((always_inline)) int fast_tri_body(const Vtx *a, const Vtx *b, const Vtx *c, int flags, int clut,
                                                               const u32 *runs, int nruns, const int use_runs)
{
#ifdef RT_GPUBENCH
    if (g_gpu_knob == 2 || g_gpu_knob == 32) return 1;
#endif
    if (use_runs && !nruns) return 1;
    WP(7);
#ifdef RT_GPU_PROF
    u64 _ts = host_ticks_us();
    g_tri_calls++;
#endif
    int tex = flags & F_TEX, gour = flags & F_GOURAUD;
    int semi = (flags & F_SEMI) != 0, raw = (flags & F_RAW) != 0;
    if (check_mask) return 0;
    if (tex && gour) {
        /* raw textures ignore the vertex colours; equal colours need no interpolation */
        if (raw) gour = 0;
        else if (a->r == b->r && a->r == c->r && a->g == b->g && a->g == c->g && a->b == b->b && a->b == c->b) {
            gour = 0;
            if (a->r == 0x80 && a->g == 0x80 && a->b == 0x80) raw = 1;
        }
    }
    if (!RT_FAST_NO_DITHER && dither_on && (tex ? !raw : gour)) return 0;
    if (tex && tdepth == 3) return 0;
    if (tex && !tex_fast_ok()) {
        /* a page at the right edge of VRAM: fine as long as this triangle's
           texels stop short of the edge (interpolated u never leaves the
           range of the vertices) */
        int umax = a->u > b->u ? (a->u > c->u ? a->u : c->u) : (b->u > c->u ? b->u : c->u);
        int lim = tdepth == 1 ? (VRAM_W - tpx) * 2 : VRAM_W - tpx;
        if (tw_uand != 0xFF || tw_uor || tw_vand != 0xFF || tw_vor || umax + 2 >= lim) return 0;
    }

    int minx = a->x < b->x ? (a->x < c->x ? a->x : c->x) : (b->x < c->x ? b->x : c->x);
    int maxx = a->x > b->x ? (a->x > c->x ? a->x : c->x) : (b->x > c->x ? b->x : c->x);
    int miny = a->y < b->y ? (a->y < c->y ? a->y : c->y) : (b->y < c->y ? b->y : c->y);
    int maxy = a->y > b->y ? (a->y > c->y ? a->y : c->y) : (b->y > c->y ? b->y : c->y);
    if (maxx - minx > 1023 || maxy - miny > 511) return 1;
    if (maxx < dl || minx > dr || maxy < dt || miny > db) return 1;

#ifdef RT_GPUBENCH
    if (g_gpu_knob == 21) return 1;
#endif
    s32 e1x = b->x - a->x, e1y = b->y - a->y, e2x = c->x - a->x, e2y = c->y - a->y;
    s32 den = e1x * e2y - e2x * e1y;
    if (den == 0) return 1;
    double inv = 65536.0 / (double)den;
#define GX(A) rnd16((double)((b->A - a->A) * e2y - (c->A - a->A) * e1y) * inv)
#define GY(A) rnd16((double)((c->A - a->A) * e1x - (b->A - a->A) * e2x) * inv)
    Steps st = { 0, 0, 0, 0, 0 };
    s32 dudy = 0, dvdy = 0, drdy = 0, dgdy = 0, dbdy = 0;
    if (tex) { st.dudx = GX(u); st.dvdx = GX(v); dudy = GY(u); dvdy = GY(v); }
    if (gour) { st.drdx = GX(r); st.dgdx = GX(g); st.dbdx = GX(b); drdy = GY(r); dgdy = GY(g); dbdy = GY(b); }
#undef GX
#undef GY
    s32 u0 = (a->u << 16) + 0x8000, v0 = (a->v << 16) + 0x8000;
    s32 r0 = (a->r << 16) + 0x8000, g0 = (a->g << 16) + 0x8000, b0 = (a->b << 16) + 0x8000;

#ifdef RT_GPUBENCH
    if (g_gpu_knob == 22) return 1;
#endif
    int bl = bl_index(semi);
    const ModLut *m = NULL;
    u32 pal[256];
    const void *p = NULL;
    const u16 *cl = NULL;
    FSpanT ft = NULL;
    FSpanTG ftg = NULL;
    FRectFn rowfn = NULL;
    /* 4 bit gouraud with a purely vertical colour gradient: each span has a single
       colour, so shade the palette once per colour and use the flat span code */
    int gflat = 0;
#ifdef RT_GPUBENCH
    int bench_mod = 0;
#endif
    u32 gkey = 0xFFFFFFFFu;
    if (tex) {
        int tw = tw_uand != 0xFF || tw_uor || tw_vand != 0xFF || tw_vor;
        if (gour) {
            cl = clut_ptr(clut);
            ftg = s_fspang[tdepth][tw][bl];
            if (!s_shade5[1023]) build_shade5();
            if (tdepth == 0 && st.drdx == 0 && st.dgdx == 0 && st.dbdx == 0) {
                gflat = 1;
                ft = s_fspan[0][tw][2][bl];
                if (st.dvdx == 0 && st.dudx == 0x10000) rowfn = s_frect[0][tw][2][bl];
                p = pal;
            }
        } else {
            int area = (den < 0 ? -den : den) / 2;
            int mod = setup_colour(raw, a->r, a->g, a->b, clut, area, &m, pal, &p);
#ifdef RT_GPUBENCH
            bench_mod = mod;
#endif
            ft = s_fspan[tdepth][tw][mod][bl];
            if (st.dvdx == 0 && st.dudx == 0x10000) rowfn = s_frect[tdepth][tw][mod][bl];
#ifdef RT_GPU_STATS
            else {
                static int dbg;
                if (dbg++ < 40)
                    rt_log("[tri] dudx %d dvdx %d dudy %d dvdy %d  (%d,%d)-(%d,%d)-(%d,%d) uv (%d,%d)(%d,%d)(%d,%d)\n",
                           st.dudx, st.dvdx, dudy, dvdy, a->x, a->y, b->x, b->y, c->x, c->y, a->u, a->v, b->u, b->v, c->u, c->v);
            }
#endif
        }
    }
    u16 mor = set_mask ? 0x8000 : 0;
    u16 flat = (u16)((a->r >> 3) | ((a->g >> 3) << 5) | ((a->b >> 3) << 10));

    const Vtx *p0 = a, *p1 = b, *p2 = c, *t;
    if (p1->y < p0->y) { t = p0; p0 = p1; p1 = t; }
    if (p2->y < p0->y) { t = p0; p0 = p2; p2 = t; }
    if (p2->y < p1->y) { t = p1; p1 = p2; p2 = t; }
    if (p0->y == p2->y) return 1;

    s32 dxl = edge_step(p2->x - p0->x, p2->y - p0->y);
    s32 dxa = p1->y != p0->y ? edge_step(p1->x - p0->x, p1->y - p0->y) : 0;
    s32 dxb = p2->y != p1->y ? edge_step(p2->x - p1->x, p2->y - p1->y) : 0;
    /* the clip rectangle is copied too: span stores could alias the globals */
    const int cdl = dl, cdr = dr;
    int ystart = p0->y < dt ? dt : p0->y;
    int yend = p2->y > db + 1 ? db + 1 : p2->y;

#ifdef RT_GPU_PROF
    g_prof[PROF_G_SETUP] += host_ticks_us() - _ts;
    g_tri_spans += yend > ystart ? yend - ystart : 0;
#endif
#ifdef RT_GPUBENCH
    if (g_gpu_knob == 20) return 1;
#endif
    /* edges and the interpolants at x = 0 step from line to line (the same
       values as multiplying out, modulo 2^32) */
    u32 exl = ((u32)p0->x << 16) + (u32)dxl * (u32)(ystart - p0->y), exs, dxs;
    if (ystart < p1->y) { exs = ((u32)p0->x << 16) + (u32)dxa * (u32)(ystart - p0->y); dxs = (u32)dxa; }
    else { exs = ((u32)p1->x << 16) + (u32)dxb * (u32)(ystart - p1->y); dxs = (u32)dxb; }
    const u32 dy0 = (u32)(ystart - a->y), ax = (u32)a->x;
    u32 ub = (u32)u0 + (u32)dudy * dy0 - (u32)st.dudx * ax, vb = (u32)v0 + (u32)dvdy * dy0 - (u32)st.dvdx * ax;
    u32 rb = (u32)r0 + (u32)drdy * dy0 - (u32)st.drdx * ax, gb = (u32)g0 + (u32)dgdy * dy0 - (u32)st.dgdx * ax;
    u32 bb0 = (u32)b0 + (u32)dbdy * dy0 - (u32)st.dbdx * ax;
    int ri = 0;
    /* fastest texture mode: an odd row repeats what this triangle drew on the
       even row above, wherever both have pixels; the ends that only the odd
       row has are drawn as usual, so the outline is unchanged */
    /* not for unscaled art (text, panels drawn as polygons): it would lose rows */
    const int vdup = g_gpu_half >= 2 && tex && !semi && !rowfn;
    int ey = -2, ex0 = 0, ex1 = 0;
    for (int y = ystart; ; y++) {
        int x0, x1;
        u32 ubase, vbase, rbase, gbase, bbase;
        if (use_runs) {
            if (ri >= nruns) break;
            const u32 e = runs[ri++];
            y = (int)(e >> 21);
            x0 = (int)((e >> 11) & 0x3FF);
            x1 = x0 + (int)(e & 0x7FF);
            const u32 k = (u32)(y - ystart);
            ubase = vbase = rbase = gbase = bbase = 0;
            if (tex) { ubase = ub + (u32)dudy * k; vbase = vb + (u32)dvdy * k; }
            if (gour) { rbase = rb + (u32)drdy * k; gbase = gb + (u32)dgdy * k; bbase = bb0 + (u32)dbdy * k; }
        } else {
            if (y >= yend) break;
            if (y == p1->y) { exs = (u32)p1->x << 16; dxs = (u32)dxb; }
            const s32 xl = (s32)exl, xs = (s32)exs;
            ubase = ub; vbase = vb; rbase = rb; gbase = gb; bbase = bb0;
            exl += (u32)dxl; exs += dxs;
            ub += (u32)dudy; vb += (u32)dvdy; rb += (u32)drdy; gb += (u32)dgdy; bb0 += (u32)dbdy;
            s32 lo = xl < xs ? xl : xs, hi = xl < xs ? xs : xl;
            x0 = (lo + 0xFFFF) >> 16; x1 = (hi + 0xFFFF) >> 16;
            if (x0 < cdl) x0 = cdl;
            if (x1 > cdr + 1) x1 = cdr + 1;
            if (x0 >= x1) continue;
        }
        u16 *dst = g_vram + y * VRAM_W + x0;
        int n = x1 - x0;
        WP(6);
#ifdef RT_GPUBENCH
        if (g_gpu_knob == 23) n = 0;
        if (g_gpu_knob == 1 || g_gpu_knob == 31) continue;
        if (g_gpu_knob >= 10) {
            int kind_ = !tex ? 12 : (gour && !gflat) ? 10 : 11;
            if (g_gpu_knob == kind_) continue;
            if (g_gpu_knob == 13 && tex && !gour && bench_mod == 1) continue;
            if (g_gpu_knob == 14 && tex && tdepth == 1) continue;
        }
#endif
#ifdef RT_GPU_STATS
        {
            extern u32 g_path_px[8];
            extern u32 g_path_spans[8];
            int k_ = !tex ? 0 : gour ? (gflat ? 7 : 1 + semi) : rowfn ? 3 + semi : 5 + semi;
            g_path_px[k_] += n;
            g_path_spans[k_]++;
            {
                extern u32 g_var_px[32];
                if (tex && !(gour && !gflat)) g_var_px[(tdepth & 1) * 3 + (gflat ? 2 : bench_mod)] += n;
                g_var_px[8 + (tex ? (gour && !gflat ? 4 : 0) : 8) + (n < 4 ? 0 : n < 8 ? 1 : n < 16 ? 2 : 3)] += n;
                g_var_px[20 + (tex ? (gour && !gflat ? 4 : 0) : 8) + (n < 4 ? 0 : n < 8 ? 1 : n < 16 ? 2 : 3)]++;
            }
            if (tex) {
                extern u32 g_mag_px[8];
                int a_ = (st.dudx < 0 ? -st.dudx : st.dudx) + (st.dvdx < 0 ? -st.dvdx : st.dvdx);
                g_mag_px[a_ <= 0x4000 ? 0 : a_ <= 0x8000 ? 1 : a_ <= 0x10000 ? 2 : 3] += n;
                g_mag_px[4 + (n < 8 ? 0 : n < 16 ? 1 : n < 48 ? 2 : 3)] += n;
            }
        }
#endif
        int px0 = 0, px1 = 0;   /* piece right of the repeated part, still to draw */
        if (vdup) {
            if (!(y & 1)) { ey = y; ex0 = x0; ex1 = x1; }
            else if (y == ey + 1) {
                const int c0 = x0 > ex0 ? x0 : ex0, c1 = x1 < ex1 ? x1 : ex1;
                if (c1 - c0 >= 4) {
                    memcpy(g_vram + y * VRAM_W + c0, g_vram + (y - 1) * VRAM_W + c0, (size_t)(c1 - c0) * 2);
                    if (x0 < c0) { px0 = c1; px1 = x1; x1 = c0; }
                    else if (c1 < x1) x0 = c1;
                    else continue;
                    dst = g_vram + y * VRAM_W + x0;
                    n = x1 - x0;
                }
            }
        }
        for (int go = 1; go; go = px1 > px0 ? (x0 = px0, x1 = px1, px1 = 0, dst = g_vram + y * VRAM_W + x0, n = x1 - x0, 1) : 0) {
        if (tex) {
            s32 u = (s32)(ubase + (u32)st.dudx * (u32)x0), v = (s32)(vbase + (u32)st.dvdx * (u32)x0);
            if (gour) {
                s32 r = (s32)(rbase + (u32)st.drdx * (u32)x0), g = (s32)(gbase + (u32)st.dgdx * (u32)x0), bb = (s32)(bbase + (u32)st.dbdx * (u32)x0);
                if (gflat) {
                    u32 cr = (u32)(r >> 16), cg = (u32)(g >> 16), cb = (u32)(bb >> 16);
                    if ((cr | cg | cb) <= 255) {   /* in range: the palette math is identical */
                        u32 key = cr | (cg << 8) | (cb << 16);
                        if (key != gkey) { gkey = key; build_pal16_shaded(pal, cl, cr, cg, cb); }
                        if (rowfn) rowfn(x0, x1, y, y + 1, (u >> 16) - x0, (v >> 16) - y, p, m, mor);
                        else ft(dst, n, u, v, &st, p, m, mor);
                        continue;
                    }
                }
#ifdef RT_GPU_STATS
                {
                    extern u32 g_gt_px[8];
                    s32 ar = st.drdx < 0 ? -st.drdx : st.drdx, ag = st.dgdx < 0 ? -st.dgdx : st.dgdx, ab = st.dbdx < 0 ? -st.dbdx : st.dbdx;
                    s32 mx = (ar > ag ? (ar > ab ? ar : ab) : (ag > ab ? ag : ab));
                    long long var = (long long)mx * n;
                    g_gt_px[0] += n;
                    if (var < (4 << 16)) g_gt_px[1] += n;
                    if (var < (8 << 16)) g_gt_px[2] += n;
                    if (var < (16 << 16)) g_gt_px[3] += n;
                    if (st.drdx == st.dgdx && st.dgdx == st.dbdx && (r >> 16) == (g >> 16) && (g >> 16) == (bb >> 16)) g_gt_px[4] += n;
                    g_gt_px[5 + tdepth] += n;
                }
#endif
                ftg(dst, n, u, v, r, g, bb, &st, cl, mor);
            } else if (rowfn) {
                /* affine-free span: v constant, u advancing one texel per pixel */
                rowfn(x0, x1, y, y + 1, (u >> 16) - x0, (v >> 16) - y, p, m, mor);
            } else
                ft(dst, n, u, v, &st, p, m, mor);
        } else if (gour) {
            s32 r = (s32)(rbase + (u32)st.drdx * (u32)x0), g = (s32)(gbase + (u32)st.dgdx * (u32)x0), bb = (s32)(bbase + (u32)st.dbdx * (u32)x0);
            s_gspan[bl](dst, n, r, g, bb, &st, mor);
        } else
            fill_span(dst, n, flat, semi, mor);
        }
    }
    return 1;
}

/* one copy of the code for each way of getting the spans */
static int fast_tri(const Vtx *a, const Vtx *b, const Vtx *c, int flags, int clut)
{
    return fast_tri_body(a, b, c, flags, clut, NULL, 0, 0);
}
static int fast_tri_r(const Vtx *a, const Vtx *b, const Vtx *c, int flags, int clut, const u32 *runs, int nruns)
{
    return fast_tri_body(a, b, c, flags, clut, runs, nruns, 1);
}

/* ---- coverage: which pixels later opaque primitives will write ----
   One bit per pixel of the lines being drawn. cover_span() takes the part of a
   span that is still free, records it as runs for the primitive and marks it. */
#define D_RUN_MAX 16384
static u32 d_cov[VRAM_H][VRAM_W / 32];
static u32 d_runs[D_RUN_MAX];
static int d_nruns, d_run_full;
static int d_mark;                      /* the primitive being covered is opaque */
static int d_clipped;                   /* part of it was already taken */
static int d_cov_px;                    /* pixels marked in all */
static int d_cx0, d_cx1, d_cy0, d_cy1;  /* box around everything marked (x1, y1 exclusive) */

/* a span with free and taken pixels, bit by bit */
static __attribute__((noinline)) void cover_span_slow(int y, int x0, int x1)
{
    u32 *m = d_cov[y];
    const int mark = d_mark;
    int x = x0, rs = -1, re = -1, got = 0;
    d_clipped = 1;
    while (x < x1) {
        const int wi = x >> 5, b = x & 31;
        int lim = 32 - b;
        if (x + lim > x1) lim = x1 - x;
        u32 fr = ~m[wi] >> b;
        if (lim < 32) fr &= (1u << lim) - 1u;
        if (!fr) { x += lim; continue; }
        const int st = __builtin_ctz(fr);
        const u32 t = ~(fr >> st);
        int len = t ? __builtin_ctz(t) : 32;
        if (len > lim - st) len = lim - st;
        const int xs = x + st;
        if (xs != re) {
            if (rs >= 0) {
                if (d_nruns == D_RUN_MAX) { d_run_full = 1; break; }
                d_runs[d_nruns++] = ((u32)y << 21) | ((u32)rs << 11) | (u32)(re - rs);
                got += re - rs;
            }
            rs = xs;
        }
        re = xs + len;
        if (mark) m[wi] |= (len == 32 ? 0xFFFFFFFFu : ((1u << len) - 1u)) << (b + st);
        x = re;
    }
    if (rs >= 0 && !d_run_full) {
        if (d_nruns == D_RUN_MAX) d_run_full = 1;
        else {
            d_runs[d_nruns++] = ((u32)y << 21) | ((u32)rs << 11) | (u32)(re - rs);
            got += re - rs;
        }
    }
    if (mark) d_cov_px += got;
}

/* most spans are all free or all taken: settled a word at a time */
static inline __attribute__((always_inline)) void cover_span(int y, int x0, int x1)
{
    u32 *m = d_cov[y];
    const int w0 = x0 >> 5, w1 = (x1 - 1) >> 5;
    const u32 first = 0xFFFFFFFFu << (x0 & 31), last = 0xFFFFFFFFu >> (31 - ((x1 - 1) & 31));
    u32 any, all;
    if (w0 == w1) {
        const u32 k = first & last, cv = m[w0] & k;
        if (!cv) {
            if (UNLIKELY(d_nruns == D_RUN_MAX)) { d_run_full = 1; return; }
            d_runs[d_nruns++] = ((u32)y << 21) | ((u32)x0 << 11) | (u32)(x1 - x0);
            if (d_mark) { m[w0] |= k; d_cov_px += x1 - x0; }
            return;
        }
        if (cv == k) { d_clipped = 1; return; }
        cover_span_slow(y, x0, x1);
        return;
    }
    any = (m[w0] & first) | (m[w1] & last);
    all = (m[w0] | ~first) & (m[w1] | ~last);
    for (int i = w0 + 1; i < w1; i++) { any |= m[i]; all &= m[i]; }
    if (all == 0xFFFFFFFFu) { d_clipped = 1; return; }
    if (any) { cover_span_slow(y, x0, x1); return; }
    if (UNLIKELY(d_nruns == D_RUN_MAX)) { d_run_full = 1; return; }
    d_runs[d_nruns++] = ((u32)y << 21) | ((u32)x0 << 11) | (u32)(x1 - x0);
    if (d_mark) {
        m[w0] |= first;
        m[w1] |= last;
        for (int i = w0 + 1; i < w1; i++) m[i] = 0xFFFFFFFFu;
        d_cov_px += x1 - x0;
    }
}

/* the box [x0,x1) x [y0,y1): 1 nothing in it is marked, 2 all of it is, 0 some */
static int cover_box(int x0, int x1, int y0, int y1)
{
    const int w0 = x0 >> 5, w1 = (x1 - 1) >> 5;
    const u32 first = 0xFFFFFFFFu << (x0 & 31), last = 0xFFFFFFFFu >> (31 - ((x1 - 1) & 31));
    u32 any = 0, all = 0xFFFFFFFFu;
    for (int y = y0; y < y1; y++) {
        const u32 *m = d_cov[y];
        if (w0 == w1) { const u32 k = first & last, cv = m[w0] & k; any |= cv; all &= cv | ~k; }
        else {
            any |= (m[w0] & first) | (m[w1] & last);
            all &= (m[w0] | ~first) & (m[w1] | ~last);
            for (int i = w0 + 1; i < w1; i++) { any |= m[i]; all &= m[i]; }
        }
        if (any && all != 0xFFFFFFFFu) return 0;
    }
    return !any ? 1 : 2;
}

/* the spans fast_tri draws for this triangle (same culling, edges and fill rule) */
static void cover_tri(const Vtx *a, const Vtx *b, const Vtx *c)
{
    WP(13);
    int minx = a->x < b->x ? (a->x < c->x ? a->x : c->x) : (b->x < c->x ? b->x : c->x);
    int maxx = a->x > b->x ? (a->x > c->x ? a->x : c->x) : (b->x > c->x ? b->x : c->x);
    int miny = a->y < b->y ? (a->y < c->y ? a->y : c->y) : (b->y < c->y ? b->y : c->y);
    int maxy = a->y > b->y ? (a->y > c->y ? a->y : c->y) : (b->y > c->y ? b->y : c->y);
    if (maxx - minx > 1023 || maxy - miny > 511) return;
    if (maxx < dl || minx > dr || maxy < dt || miny > db) return;
    s32 e1x = b->x - a->x, e1y = b->y - a->y, e2x = c->x - a->x, e2y = c->y - a->y;
    if (e1x * e2y - e2x * e1y == 0) return;
    const Vtx *p0 = a, *p1 = b, *p2 = c, *t;
    if (p1->y < p0->y) { t = p0; p0 = p1; p1 = t; }
    if (p2->y < p0->y) { t = p0; p0 = p2; p2 = t; }
    if (p2->y < p1->y) { t = p1; p1 = p2; p2 = t; }
    if (p0->y == p2->y) return;
    s32 dxl = edge_step(p2->x - p0->x, p2->y - p0->y);
    s32 dxa = p1->y != p0->y ? edge_step(p1->x - p0->x, p1->y - p0->y) : 0;
    s32 dxb = p2->y != p1->y ? edge_step(p2->x - p1->x, p2->y - p1->y) : 0;
    int ystart = p0->y < dt ? dt : p0->y;
    int yend = p2->y > db + 1 ? db + 1 : p2->y;
    if (ystart >= yend) return;
    u32 exl = ((u32)p0->x << 16) + (u32)dxl * (u32)(ystart - p0->y), exs, dxs;
    if (ystart < p1->y) { exs = ((u32)p0->x << 16) + (u32)dxa * (u32)(ystart - p0->y); dxs = (u32)dxa; }
    else { exs = ((u32)p1->x << 16) + (u32)dxb * (u32)(ystart - p1->y); dxs = (u32)dxb; }
    for (int y = ystart; y < yend; y++) {
        if (y == p1->y) { exs = (u32)p1->x << 16; dxs = (u32)dxb; }
        const s32 xl = (s32)exl, xs = (s32)exs;
        exl += (u32)dxl; exs += dxs;
        s32 lo = xl < xs ? xl : xs, hi = xl < xs ? xs : xl;
        int x0 = (lo + 0xFFFF) >> 16, x1 = (hi + 0xFFFF) >> 16;
        if (x0 < dl) x0 = dl;
        if (x1 > dr + 1) x1 = dr + 1;
        if (x0 < x1) cover_span(y, x0, x1);
        if (d_run_full) return;
    }
}
