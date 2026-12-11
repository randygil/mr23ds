/* PSX GPU primitives on the 3DS GPU (PICA200) through citro3d. See hw3ds.h.

   - The frame buffers of the game live in one 512x512 render texture that
     mirrors VRAM (0..511, 0..511): primitives are drawn at their VRAM
     coordinates, clipped by the draw area with the scissor, and the display
     area is shown by drawing a piece of that texture on the top screen.
   - Textures are read from g_vram: a 256x256 RGBA5551 texture per texture
     page, CLUT and texture window, filled in 32x32 blocks as primitives ask
     for them and thrown away when that part of VRAM is written.
   - Texel 0 is transparent. Semi-transparency is per texel
     (bit 15): such primitives are drawn twice, with a texture that only has
     the opaque texels and with one that only has the others, blended.
   - State changes are what costs, so there is nearly one state: the three
     atlases are bound to the three texture units and their texels are added
     (a vertex reads a blank cell in the units it does not use, a white one
     for a plain colour), and the vertex alpha is how much of the background
     is kept (colours come already scaled), which covers every blend mode but
     the subtraction.
   - Everything runs on the thread that draws (the GPU worker, or the game
     thread when there is none). Nothing is sent to the GPU until the image
     ends, so textures and vertices used by pending commands are left alone
     until then (see hw_sync). */
#ifdef __3DS__
#include "hw3ds.h"
#include <3ds.h>
#include <citro3d.h>
#include <string.h>

extern const u8 psx_shbin[];
extern const u32 psx_shbin_size;

int g_gpu_hw, g_gpu_hw_req;

#define FB_W 512
#define FB_H 512
#define MAXV 21000
/* textures: cells of the texture page, by size */
#define N32 1024        /* a 1024x1024 atlas */
#define N64 256         /* another */
#define N128 64         /* another */
#define N256 10         /* whole pages: textures of their own, they can repeat */
#define NTEX_MAX (N32 + N64 + N128 + N256)
#define NCLASS 4
#ifndef HW_C0
#define HW_C0 0
#endif
#define HASH_N 1024

typedef struct { s16 x, y; u32 rgba; s16 u, v; u32 sel; } HV;      /* sel: a byte per texture unit, 1 in the one it reads */

#define BLANK_U 4       /* a texel of the blank cell every atlas starts with */
#define BLANK_V 4
#define WHITE_U 36      /* and of the white cell that follows in the first */
#define WHITE_V 4

typedef struct {
    C3D_Tex *tex;           /* in the first unit */
    u8 sub;                 /* background minus colour */
    s16 sl, st, sr, sb;     /* scissor, sl < 0: none */
} State;

typedef struct {
    u64 key;                /* 0: free */
    u64 valid, any;         /* blocks (an 8x8 grid) converted / with something visible */
    u32 used;               /* image that last drew with it */
    u32 seen;               /* when it was last asked for: the oldest goes first */
    C3D_Tex *tex;
    s16 ax, ay, mul;        /* where it is in the texture, and texels to texture units */
    s16 tpx, tpy, depth, variant;
    s16 size, ou, ov;       /* the cell of the page it holds */
    u32 sel;                /* the unit its texture is bound to, as in a vertex */
    u8 fixed;               /* not for the page cells: blank or white */
    s16 bsh;                /* log2 of the side of a block */
    u32 tw;
    s16 cx, cy, cn;         /* CLUT */
    s16 sx0, sx1;           /* VRAM words it comes from */
    s16 hnext;              /* hash chain, -1 ends */
} TexEnt;

typedef struct { s16 x0, y0, x1, y1; } Rect;

static int s_init;          /* 0 not yet, 1 ok, -1 failed */
static C3D_RenderTarget *s_top, *s_fbt;
static C3D_Tex s_fbtex, s_scr[2], s_atlas[NCLASS - 1], s_big[N256];
static DVLB_s *s_dvlb;
static shaderProgram_s s_prog;
static int u_proj;
static HV *s_vb;
static int s_nv, s_batch0;
static int s_in_frame, s_dirty;
static u32 s_frame = 1, s_clock;
static State s_cur;
static TexEnt s_tex[NTEX_MAX], *s_cur_ent;
static int s_ntex;
static int s_pool0[NCLASS + 1], s_pooln[NCLASS];      /* first entry and count of each size */
static s16 s_hash[HASH_N];
static Rect s_scr_rect[2][24];          /* what this image already put in each upload texture */
static int s_scr_n[2];
static u8 s_morton[64];

static u32 st_new[NCLASS], st_evict[NCLASS], st_inval, st_retire;
static u32 st_frames, st_batches, st_verts, st_blocks, st_syncs, st_uploads, st_cmd_max, st_writes;
static u64 st_end_us, st_begin_us, st_draw_us, st_conv_us;
static u32 st_end_n;
static int s_want_main;

static void fail(const char *what)
{
    rt_log("[hw] %s: drawing in software%c", what, 10);
    s_init = -1;
    g_gpu_hw = g_gpu_hw_req = 0;
}

static int hw_init(void)
{
    if (s_init) return s_init > 0;
    if (!C3D_Init(0x100000)) { fail("C3D_Init failed"); return 0; }
    s_top = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, -1);
    if (!s_top) { fail("no screen target"); return 0; }
    C3D_RenderTargetSetOutput(s_top, GFX_TOP, GFX_LEFT,
        GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |
        GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    if (!C3D_TexInitVRAM(&s_fbtex, FB_W, FB_H, GPU_RGBA8)) { fail("no frame buffer texture"); return 0; }
    s_fbt = C3D_RenderTargetCreateFromTex(&s_fbtex, GPU_TEXFACE_2D, 0, -1);
    if (!s_fbt) { fail("no frame buffer target"); return 0; }
    C3D_RenderTargetClear(s_fbt, C3D_CLEAR_COLOR, 0, 0);
    C3D_TexSetFilter(&s_fbtex, GPU_NEAREST, GPU_NEAREST);

    s_dvlb = DVLB_ParseFile((u32 *)psx_shbin, psx_shbin_size);
    if (!s_dvlb) { fail("shader"); return 0; }
    shaderProgramInit(&s_prog);
    shaderProgramSetVsh(&s_prog, &s_dvlb->DVLE[0]);
    C3D_BindProgram(&s_prog);
    u_proj = shaderInstanceGetUniformLocation(s_prog.vertexShader, "proj");

    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_SHORT, 2);
    AttrInfo_AddLoader(ai, 1, GPU_UNSIGNED_BYTE, 4);
    AttrInfo_AddLoader(ai, 2, GPU_SHORT, 2);
    AttrInfo_AddLoader(ai, 3, GPU_UNSIGNED_BYTE, 4);
    s_vb = linearAlloc(MAXV * sizeof(HV));
    if (!s_vb) { fail("no vertex memory"); return 0; }
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, s_vb, sizeof(HV), 4, 0x3210);

    for (int i = 0; i < 2; i++) {
        if (!C3D_TexInit(&s_scr[i], 512, 256, GPU_RGBA5551)) { fail("no upload texture"); return 0; }
        C3D_TexSetFilter(&s_scr[i], GPU_NEAREST, GPU_NEAREST);
    }
    static const int want[NCLASS] = { N32, N64, N128, N256 };
    for (int c = 0; c < NCLASS - 1; c++) {
        if (!C3D_TexInit(&s_atlas[c], 1024, 1024, GPU_RGBA5551)) { fail("no texture memory"); return 0; }
        C3D_TexSetFilter(&s_atlas[c], GPU_NEAREST, GPU_NEAREST);
        memset(s_atlas[c].data, 0, 1024 * 1024 * 2);
    }
    {
        /* the white cell: texels 32..63 of the top rows, which are the last tile rows */
        u16 *d = (u16 *)s_atlas[0].data;
        for (int ty = 124; ty < 128; ty++) memset(d + ((ty * 128 + 4) << 6), 0xFF, 4 * 64 * 2);
    }
    for (int c = 0; c < NCLASS - 1; c++) svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)s_atlas[c].data, 1024 * 1024 * 2);
    for (int c = 0; c < NCLASS; c++) {
        s_pool0[c] = s_ntex;
        for (int i = 0; i < want[c]; i++) {
            TexEnt *e = &s_tex[s_ntex];
            e->size = (s16)(32 << c);
            e->bsh = (s16)(c < 2 ? 3 : c + 2);      /* blocks of 8, 8, 16 and 32 texels */
            if (c < NCLASS - 1) {
                const int per = 1024 / e->size;
                e->tex = &s_atlas[c];
                e->ax = (s16)((i % per) * e->size); e->ay = (s16)((i / per) * e->size);
                e->mul = 1;
                e->sel = 1u << (8 * c);
                e->fixed = (u8)(e->ay == 0 && e->ax < 64);     /* what the blank and the white texels are in */
            } else {
                if (linearSpaceFree() < 400 * 1024 || !C3D_TexInit(&s_big[i], 256, 256, GPU_RGBA5551)) break;
                C3D_TexSetFilter(&s_big[i], GPU_NEAREST, GPU_NEAREST);
                C3D_TexSetWrap(&s_big[i], GPU_REPEAT, GPU_REPEAT);
                e->tex = &s_big[i];
                e->mul = 4;
                e->sel = 1;
            }
            e->hnext = -1;
            s_ntex++;
        }
        s_pooln[c] = s_ntex - s_pool0[c];
        if (s_pooln[c] < 4) { fail("no texture memory"); return 0; }
    }
    for (int i = 0; i < HASH_N; i++) s_hash[i] = -1;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            s_morton[y * 8 + x] = (u8)((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3));
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_CullFace(GPU_CULL_NONE);
    s_init = 1;
    rt_log("[hw] ready: %d+%d+%d+%d textures, linear free %u%c", s_pooln[0], s_pooln[1], s_pooln[2], s_pooln[3], (unsigned)linearSpaceFree(), 10);
    return 1;
}

/* what the GPU was last told: only the differences are sent, most changes are just the texture */
static State s_app;
static int s_app_ok;

/* The wide picture (g_wide): the game's 320 columns are drawn 400 wide in the
   frame buffer texture, so polygons are rasterized at the screen's own
   resolution and nothing is stretched when it is shown. s_wide is what the
   image being drawn uses; it follows g_wide while the picture shown is narrow
   enough to fit the texture that way. */
static int s_wide, s_shown_w = 320;
#define WX(x) (s_wide ? ((x) * 5) >> 2 : (x))
/* Wide, the vertices carry x in quarters of a pixel of the screen (the game's
   x times 5). What is 3D lands wherever it falls; a sprite, a line or a fill
   has its sides moved to whole pixels (GXS): left between two of them, a
   pixel's centre falls right on a side and takes the texel beyond it, which
   showed as vertical lines in the date and uneven letters. */
#define GX(x) (s_wide ? (x) * 5 : (x))
#define GXS(x) (s_wide ? (s_nosnap ? (x) * 5 : (((x) * 5 + 2) >> 2) << 2) : (x))
static int s_nosnap;    /* test aid, <data>/nosnap.txt: the sides stay where they fall */
static int s_snap;      /* emit_poly: the primitive is a sprite or a line */

static void set_proj(int screen)
{
    if (screen) {
        /* top screen: 400x240 seen through the sideways 240x400 buffer */
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 0, 0.0f, -1.0f / 120.0f, 0.0f, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 1, -1.0f / 200.0f, 0.0f, 0.0f, 1.0f);
    } else {
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 0, (s_wide ? 0.5f : 2.0f) / FB_W, 0.0f, 0.0f, -1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 1, 0.0f, 2.0f / FB_H, 0.0f, -1.0f);
    }
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 2, 0.0f, 0.0f, 1.0f, 0.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 3, 0.0f, 0.0f, 0.0f, 1.0f);
}

/* what never changes while the game's primitives are drawn */
static void fixed_state(void)
{
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_ADD);
    env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_TEXTURE2, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_ADD);
    /* texel x colour / 128, and the alpha of the vertex where there is a texel.
       Where there is none both are 0: nothing is added and all of the
       background is kept, so a transparent texel needs no test */
    env = C3D_GetTexEnv(2);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_TexBind(1, &s_atlas[1]);
    C3D_TexBind(2, &s_atlas[2]);
}

static int begin(void)
{
    if (s_init <= 0 && !hw_init()) return 0;
    if (s_in_frame) return 1;
    u64 t0 = host_ticks_us();
    C3D_FrameBegin(0);      /* waits until the GPU is done with the previous image */
    st_begin_us += host_ticks_us() - t0;
    s_in_frame = 1;
    s_frame++;
    s_nv = s_batch0 = 0;
    s_scr_n[0] = s_scr_n[1] = 0;
    C3D_FrameDrawOn(s_fbt);
    /* On the console the picture drawn 400 wide shows seams between the tiles
       of the game's panels and uneven letters (a line every 8 of the game's
       pixels in the date box), which Azahar does not: until that is found the
       wide picture is drawn as the narrow one and stretched when shown, with
       the GPU's filter. <data>/widesharp.txt brings the 400-wide drawing back. */
    static int sharp = -1;
    if (sharp < 0) { sharp = host_test_flag("widesharp"); s_nosnap = host_test_flag("nosnap"); }
    s_wide = sharp && g_wide && s_shown_w * 5 / 4 <= 400;
    set_proj(0);
    fixed_state();
    s_dirty = 1;
    s_app_ok = 0;
    return 1;
}

static void apply(void)
{
    const int all = !s_app_ok;
    if (all || s_app.tex != s_cur.tex) C3D_TexBind(0, s_cur.tex);
    if (all || s_app.sub != s_cur.sub)
        C3D_AlphaBlend(s_cur.sub ? GPU_BLEND_REVERSE_SUBTRACT : GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
    if (all || s_app.sl != s_cur.sl || (s_cur.sl >= 0 && (s_app.st != s_cur.st || s_app.sr != s_cur.sr || s_app.sb != s_cur.sb))) {
        if (s_cur.sl < 0) C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
        else {
            int l = WX(s_cur.sl), r = s_wide ? (s_cur.sr * 5 + 3) >> 2 : s_cur.sr;
            if (r > FB_W) r = FB_W;
            if (l > r) l = r;
            C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)l, (u32)s_cur.st, (u32)r, (u32)s_cur.sb);
        }
    }
    s_app = s_cur;
    s_app_ok = 1;
    s_dirty = 0;
}

static void flush(void)
{
    if (s_nv == s_batch0) return;
    u64 t0 = host_ticks_us();
    if (s_dirty) apply();
    C3D_DrawArrays(GPU_TRIANGLES, s_batch0, s_nv - s_batch0);
    st_draw_us += host_ticks_us() - t0;
    st_batches++;
    st_verts += (u32)(s_nv - s_batch0);
    s_batch0 = s_nv;
}

static void end_frame(void)
{
    if (s_nv) svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)s_vb, (u32)s_nv * sizeof(HV));
    u64 t0 = host_ticks_us();
    C3D_FrameEnd(0);
    st_end_us += host_ticks_us() - t0;
    st_end_n++;
    s_in_frame = 0;
}

/* hand what is pending to the GPU and wait for it: after this, textures and
   the vertex buffer can be written again */
static void hw_sync(void)
{
    flush();
    end_frame();
    st_syncs++;
    begin();
    if (s_cur_ent) s_cur_ent->used = s_frame;
}

static void set_state(C3D_Tex *tex, int subtract, const s16 *sc)
{
    if (s_cur.tex == tex && s_cur.sub == subtract && s_cur.sl == sc[0] &&
        (sc[0] < 0 || (s_cur.st == sc[1] && s_cur.sr == sc[2] && s_cur.sb == sc[3]))) return;
    flush();
    {
        /* the command buffer of the image is finite */
        u32 *cb, csize, coff;
        GPUCMD_GetBuffer(&cb, &csize, &coff);
        if (coff > st_cmd_max) st_cmd_max = coff;
        if (csize - coff < 3072) hw_sync();
    }
    s_cur.tex = tex; s_cur.sub = (u8)subtract;
    s_cur.sl = sc[0]; s_cur.st = sc[1]; s_cur.sr = sc[2]; s_cur.sb = sc[3];
    if (tex != &s_atlas[0]) s_cur_ent = NULL;
    s_dirty = 1;
}

static inline HV *alloc_v(int n)
{
    if (s_nv + n > MAXV) hw_sync();
    HV *p = s_vb + s_nv;
    s_nv += n;
    return p;
}

static inline void put(HV *p, int x, int y, u32 rgba, int u, int v, u32 sel)
{
    p->x = (s16)x; p->y = (s16)y;
    p->rgba = rgba;
    p->u = (s16)u; p->v = (s16)v;
    p->sel = sel;
}

/* the blend modes: what to shift the colour by, and the alpha (255 minus the
   share of the background kept, in 255ths); 3 also needs the subtraction */
static const u8 s_bshift[5] = { 0, 1, 0, 0, 2 }, s_balpha[5] = { 255, 127, 0, 0, 0 };

/* a colour as the vertex carries it; plain: no texture, the white cell is read
   and the doubling that textures get is taken off first */
static inline u32 colour(int r, int g, int b, int blend, int plain)
{
    const int sh = s_bshift[blend] + plain;
    return (u32)(r >> sh) | ((u32)(g >> sh) << 8) | ((u32)(b >> sh) << 16) | ((u32)s_balpha[blend] << 24);
}

static void quad(int x0, int y0, int x1, int y1, int u0, int v0, int u1, int v1, u32 rgba)
{
    HV *p = alloc_v(6);
    put(p + 0, x0, y0, rgba, u0, v0, 1);
    put(p + 1, x1, y0, rgba, u1, v0, 1);
    put(p + 2, x0, y1, rgba, u0, v1, 1);
    put(p + 3, x1, y0, rgba, u1, v0, 1);
    put(p + 4, x0, y1, rgba, u0, v1, 1);
    put(p + 5, x1, y1, rgba, u1, v1, 1);
}

/* ---- textures ---- */

static inline u16 cv(u32 p, int variant)
{
    /* what is not drawn is 0 in every channel: see fixed_state */
    u32 a = variant == 0 ? p != 0 : variant == 1 ? (p != 0 && !(p & 0x8000)) : (p >> 15);
    return a ? (u16)(((p & 0x1F) << 11) | ((p & 0x3E0) << 1) | ((p >> 9) & 0x3E) | 1) : 0;
}

/* Texel rows go in bottom first: row y of a texture is row height - 1 - y of
   its data, which is what the texture coordinate y / height then reads.
   The data is in 8x8 tiles, the pixels of a tile in Z order. */
static void tex_convert(TexEnt *e, u64 missing)
{
    static u16 pal[256];
    const int depth = e->depth, variant = e->variant, tpx = e->tpx, size = e->size;
    const int bs = 1 << e->bsh, tw_ = e->tex->width, th_ = e->tex->height, tiles = tw_ >> 3;
    const u32 uand = e->tw & 0xFF, uor = (e->tw >> 8) & 0xFF, vand = (e->tw >> 16) & 0xFF, vor = e->tw >> 24;
    if (depth < 2) {
        const u16 *c = g_vram + e->cy * VRAM_W;
        for (int i = 0; i < e->cn; i++) pal[i] = cv(c[(e->cx + i) & (VRAM_W - 1)], variant);
    }
    u16 *data = (u16 *)e->tex->data;
    const u64 t0 = host_ticks_us();
    for (int b = 0; b < 64; b++) {
        if (!((missing >> b) & 1)) continue;
        const int bx = b & 7, by = b >> 3;
        u32 any = 0;
        for (int ry = 0; ry < bs; ry++) {
            const int vr = by * bs + ry, drow = th_ - 1 - (e->ay + vr);
            const u32 v = ((u32)(e->ov + vr) & vand) | vor;
            const u16 *row = g_vram + ((e->tpy + (int)v) & (VRAM_H - 1)) * VRAM_W;
            const u8 *mo = s_morton + (drow & 7) * 8;
            u16 *trow = data + ((((drow >> 3) * tiles) + ((e->ax + bx * bs) >> 3)) << 6);
            for (int tx = 0; tx < (bs >> 3); tx++, trow += 64) {
                const u32 ub = (u32)(e->ou + bx * bs + tx * 8);
                if (depth == 0) {
                    for (u32 px = 0; px < 8; px++) {
                        const u32 u = ((ub + px) & uand) | uor;
                        const u16 t = pal[(row[(tpx + (int)(u >> 2)) & (VRAM_W - 1)] >> ((u & 3) * 4)) & 15];
                        trow[mo[px]] = t; any |= t;
                    }
                } else if (depth == 1) {
                    for (u32 px = 0; px < 8; px++) {
                        const u32 u = ((ub + px) & uand) | uor;
                        const u16 t = pal[(row[(tpx + (int)(u >> 1)) & (VRAM_W - 1)] >> ((u & 1) * 8)) & 255];
                        trow[mo[px]] = t; any |= t;
                    }
                } else {
                    for (u32 px = 0; px < 8; px++) {
                        const u32 u = ((ub + px) & uand) | uor;
                        const u16 t = cv(row[(tpx + (int)u) & (VRAM_W - 1)], variant);
                        trow[mo[px]] = t; any |= t;
                    }
                }
            }
        }
        if (any & 1) e->any |= 1ull << b; else e->any &= ~(1ull << b);
        st_blocks++;
    }
    e->valid |= missing;
    /* the tiles written, one run per tile row of each block row */
    for (int by = 0; by < 8; by++) {
        const u32 rb = (u32)(missing >> (by * 8)) & 0xFF;
        if (!rb) continue;
        int bx0 = 0, bx1 = 7;
        while (!((rb >> bx0) & 1)) bx0++;
        while (!((rb >> bx1) & 1)) bx1--;
        for (int ty = 0; ty < (bs >> 3); ty++) {
            const int drow = th_ - 1 - (e->ay + by * bs + ty * 8);
            u16 *tl = data + ((((drow >> 3) * tiles) + ((e->ax + bx0 * bs) >> 3)) << 6);
            svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)tl, (u32)(((bx1 - bx0 + 1) * bs >> 3) * 128));
        }
    }
    st_conv_us += host_ticks_us() - t0;
}

static inline u32 hash_of(u64 key) { return (u32)((key ^ (key >> 17) ^ (key >> 31) ^ (key >> 47)) * 0x9E3779B1u) >> 22; }

static void tex_unlink(TexEnt *e)
{
    if (!e->key) return;
    s16 *at = &s_hash[hash_of(e->key)];
    const s16 me = (s16)(e - s_tex);
    while (*at >= 0 && *at != me) at = &s_tex[*at].hnext;
    if (*at == me) *at = e->hnext;
    e->key = 0;
    e->hnext = -1;
    if (e == s_cur_ent) s_cur_ent = NULL;
}

/* the texture with the cell of the page that holds [u0, u1] x [v0, v1] */
static TexEnt *tex_get(const HwState *s, int clut, int variant, int u0, int v0, int u1, int v1)
{
    const int depth = s->tdepth > 2 ? 2 : s->tdepth;
    /* the smallest cell that holds it */
    int c = NCLASS - 1, ou = 0, ov = 0;
    if (s->tw == 0x00FF00FFu && u0 >= 0 && v0 >= 0 && u1 <= 255 && v1 <= 255) {
        for (c = HW_C0; c < NCLASS - 1; c++) {
            /* aligned to its size when that holds it, so neighbours share the cell;
               half a cell further (not the smallest) for what straddles two */
            const int size = 32 << c, half = c ? size >> 1 : size;
            ou = u0 & ~(size - 1); ov = v0 & ~(size - 1);
            if (u1 >= ou + size) ou = u0 & ~(half - 1);
            if (v1 >= ov + size) ov = v0 & ~(half - 1);
            if (ou > 256 - size) ou = 256 - size;
            if (ov > 256 - size) ov = 256 - size;
            if (u1 < ou + size && v1 < ov + size) break;
        }
        if (c == NCLASS - 1) ou = ov = 0;
    }
    const int size = 32 << c;
    const u32 page = (u32)(s->tpx >> 6) | ((u32)(s->tpy >> 8) << 4);
    const u64 key = (u64)page | ((u64)depth << 5) | ((u64)variant << 7) | ((u64)(depth < 2 ? clut & 0x7FFF : 0) << 9) |
                    ((u64)c << 24) | ((u64)(ou >> 5) << 26) | ((u64)(ov >> 5) << 29) | ((u64)s->tw << 32);
    if (s_cur_ent && s_cur_ent->key == key) return s_cur_ent;
    const u32 h = hash_of(key);
    for (int i = s_hash[h]; i >= 0; i = s_tex[i].hnext) if (s_tex[i].key == key) return &s_tex[i];
    TexEnt *best = NULL;
    for (int pass = 0; pass < 2 && !best; pass++) {
        for (int i = s_pool0[c]; i < s_pool0[c] + s_pooln[c]; i++) {
            TexEnt *e = &s_tex[i];
            if (e->used == s_frame || e->fixed) continue;      /* pending commands use it */
            if (!e->key) { best = e; break; }
            if (!best || e->seen < best->seen) best = e;
        }
        if (!best) hw_sync();                      /* every one is in use in this image */
    }
    if (!best) best = &s_tex[s_pool0[c] + 2];
    st_new[c]++;
    if (best->key) st_evict[c]++;
    tex_unlink(best);
    best->key = key;
    best->hnext = s_hash[h];
    s_hash[h] = (s16)(best - s_tex);
    best->valid = best->any = 0;
    best->tpx = (s16)s->tpx; best->tpy = (s16)s->tpy;
    best->depth = (s16)depth; best->variant = (s16)variant;
    best->ou = (s16)ou; best->ov = (s16)ov;
    best->tw = s->tw;
    best->cx = (s16)((clut & 0x3F) * 16); best->cy = (s16)((clut >> 6) & 0x1FF);
    best->cn = depth == 0 ? 16 : depth == 1 ? 256 : 0;
    const int sh = depth == 0 ? 2 : depth == 1 ? 1 : 0;
    best->sx0 = (s16)(s->tpx + (ou >> sh));
    best->sx1 = (s16)(s->tpx + ((ou + size + (1 << sh) - 1) >> sh));
    return best;
}

/* blocks of the entry's 8x8 grid that hold [u0, u1] x [v0, v1] (page coordinates) */
static u64 need_mask(const TexEnt *e, int u0, int v0, int u1, int v1)
{
    if (u0 < 0 || v0 < 0 || u1 > 255 || v1 > 255) return ~0ull;
    const int sh = e->bsh;
    const int bx0 = (u0 - e->ou) >> sh, bx1 = (u1 - e->ou) >> sh, by0 = (v0 - e->ov) >> sh, by1 = (v1 - e->ov) >> sh;
    const u64 rowbits = (u64)(((1u << (bx1 - bx0 + 1)) - 1) << bx0);
    u64 m = 0;
    for (int by = by0; by <= by1; by++) m |= rowbits << (by * 8);
    return m;
}

static const s16 s_noclip[4] = { -1, 0, 0, 0 };

/* an image written to VRAM where the frame buffers are: it goes through a
   texture that mirrors that half of the frame buffer texture, so the strips
   of a picture or of a film frame need no hand-over to the GPU in between */
static void upload(int x, int y, int w, int h)
{
    const int k = y >> 8, y0 = y & 255;
    Rect *r = s_scr_rect[k];
    /* An image over one already waiting needs no hand-over either: the texels
       it shares with the older one are drawn again by its own quad, after
       everything that came in between, so the older quad showing the new
       texels there changes nothing that stays. (The game's pause writes its
       box every frame; in fast-forward, where one image of the GPU spans
       several of the game's, each of those was a hand-over.) An older one
       wholly under the new gives its place in the list. */
    for (int i = 0; i < s_scr_n[k]; i++)
        if (r[i].x0 >= x && r[i].x1 <= x + w && r[i].y0 >= y0 && r[i].y1 <= y0 + h) r[i--] = r[--s_scr_n[k]];
    if (s_scr_n[k] == 24) hw_sync();
    Rect *n = &s_scr_rect[k][s_scr_n[k]++];
    n->x0 = (s16)x; n->x1 = (s16)(x + w); n->y0 = (s16)y0; n->y1 = (s16)(y0 + h);
    u16 *data = (u16 *)s_scr[k].data;
    for (int yy = 0; yy < h; yy++) {
        const u16 *src = g_vram + (y + yy) * VRAM_W + x;
        const int drow = 255 - (y0 + yy);
        const u8 *mo = s_morton + (drow & 7) * 8;
        u16 *trow = data + (((drow >> 3) * 64) << 6);
        for (int xx = x; xx < x + w; xx++) trow[((xx >> 3) << 6) + mo[xx & 7]] = (u16)(cv(*src++, 0) | 1);
    }
    {
        const int d0 = (255 - (y0 + h - 1)) >> 3, d1 = (255 - y0) >> 3;     /* tile rows */
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(data + ((d0 * 64) << 6)), (u32)((d1 - d0 + 1) * 64 * 64 * 2));
    }
    set_state(&s_scr[k], 0, s_noclip);
    quad(GXS(x), y, GXS(x + w), y + h, x * 2, y0 * 4, (x + w) * 2, (y0 + h) * 4, 0xFF808080u);     /* 512x256 in units of 1/1024 */
    st_uploads++;
}

/* Pictures written while the image is one that will not be drawn (frames
   left out, as most are in fast-forward): only where they are is kept, and
   they go to the GPU from VRAM as it is when something is drawn again. The
   game's pause writes its box every frame; sent each time, an image of the
   GPU carried those of dozens of the game's frames. */
static Rect s_pend[16];
static int s_pend_n;

static void pend_add(int x, int y, int w, int h)
{
    Rect n = { (s16)x, (s16)y, (s16)(x + w), (s16)(y + h) };
    for (int i = 0; i < s_pend_n; i++) {
        Rect *r = &s_pend[i];
        if (r->x0 <= n.x0 && r->x1 >= n.x1 && r->y0 <= n.y0 && r->y1 >= n.y1) return;
        if (r->x0 >= n.x0 && r->x1 <= n.x1 && r->y0 >= n.y0 && r->y1 <= n.y1) { *r = s_pend[--s_pend_n]; i--; }
    }
    if (s_pend_n == 16) {
        /* too many: one that holds them all */
        for (int i = 1; i < 16; i++) {
            if (s_pend[i].x0 < s_pend[0].x0) s_pend[0].x0 = s_pend[i].x0;
            if (s_pend[i].x1 > s_pend[0].x1) s_pend[0].x1 = s_pend[i].x1;
            if (s_pend[i].y0 < s_pend[0].y0) s_pend[0].y0 = s_pend[i].y0;
            if (s_pend[i].y1 > s_pend[0].y1) s_pend[0].y1 = s_pend[i].y1;
        }
        s_pend_n = 1;
        pend_add(x, y, w, h);
        return;
    }
    s_pend[s_pend_n++] = n;
}

static void upload_rows(int x, int y, int w, int h)
{
    if ((y >> 8) != ((y + h - 1) >> 8)) {
        const int h0 = 256 - y;
        upload(x, y, w, h0);
        upload(x, 256, w, h - h0);
    } else upload(x, y, w, h);
}

static void pend_flush(void)
{
    if (!s_pend_n) return;
    Rect p[16];
    const int n = s_pend_n;
    memcpy(p, s_pend, sizeof p);
    s_pend_n = 0;
    if (!begin()) return;
    for (int i = 0; i < n; i++) upload_rows(p[i].x0, p[i].y0, p[i].x1 - p[i].x0, p[i].y1 - p[i].y0);
}

void hw_written(int x, int y, int w, int h, int picture)
{
    if (s_init <= 0) return;
    st_writes++;
    for (int i = 0; i < s_ntex; i++) {
        TexEnt *e = &s_tex[i];
        if (!e->key) continue;
        u64 mask = 0;
        if (e->cn && e->cy >= y && e->cy < y + h && x < e->cx + e->cn && x + w > e->cx) mask = ~0ull;
        else if (e->tw != 0x00FF00FFu) {
            if (x < e->tpx + 256 && x + w > e->tpx && y < e->tpy + 256 && y + h > e->tpy) mask = ~0ull;
        } else {
            /* only the blocks that come from the rows and columns written: frame
               buffers and textures share pages */
            const int ty = e->tpy + e->ov, size = e->size;
            if (x < e->sx1 && x + w > e->sx0 && y < ty + size && y + h > ty) {
                const int sh = e->depth == 0 ? 2 : e->depth == 1 ? 1 : 0, bsh = e->bsh;
                int u0 = ((x - e->tpx) << sh) - e->ou, u1 = ((x + w - e->tpx) << sh) - 1 - e->ou;
                int v0 = y - ty, v1 = y + h - 1 - ty;
                if (u0 < 0) u0 = 0;
                if (v0 < 0) v0 = 0;
                if (u1 > size - 1) u1 = size - 1;
                if (v1 > size - 1) v1 = size - 1;
                if (u0 <= u1 && v0 <= v1) {
                    const u64 rowbits = (u64)(((1u << ((u1 >> bsh) - (u0 >> bsh) + 1)) - 1) << (u0 >> bsh));
                    for (int by = v0 >> bsh; by <= (v1 >> bsh); by++) mask |= rowbits << (by * 8);
                }
            }
        }
        if (!(e->valid & mask)) continue;
        if (e->used == s_frame && s_in_frame) { st_retire++; tex_unlink(e); }    /* pending commands keep the old texels */
        else { st_inval++; e->valid &= ~mask; e->any &= ~mask; }
    }
    if (!picture || x >= FB_W || y >= FB_H || x < 0 || y < 0) return;
    if (x + w > FB_W) w = FB_W - x;
    if (y + h > FB_H) h = FB_H - y;
    if (w <= 0 || h <= 0) return;
    if (picture == 2) { pend_add(x, y, w, h); return; }
    pend_flush();
    if (!begin()) return;
    upload_rows(x, y, w, h);
}

/* ---- primitives ---- */

static int scissor_of(const HwState *s, s16 *sc)
{
    int l = s->dl < 0 ? 0 : s->dl, t = s->dt < 0 ? 0 : s->dt;
    int r = s->dr + 1 > FB_W ? FB_W : s->dr + 1, b = s->db + 1 > FB_H ? FB_H : s->db + 1;
    if (l >= r || t >= b) return 0;
    sc[0] = (s16)l; sc[1] = (s16)t; sc[2] = (s16)r; sc[3] = (s16)b;
    return 1;
}

/* texture coordinates: u * mul + ou; plain: the white texel */
static void emit_poly(const HwVtx *v, int n, int raw, int blend, int plain, u32 sel, int mul, int ou, int ov)
{
    const u32 flat = colour(128, 128, 128, blend, 0);
    for (int k = 0; k + 2 < n; k++) {
        const HwVtx *a = v + k, *b = v + k + 1, *c = v + k + 2;
        int x0 = a->x < b->x ? a->x : b->x, x1 = a->x < b->x ? b->x : a->x;
        int y0 = a->y < b->y ? a->y : b->y, y1 = a->y < b->y ? b->y : a->y;
        if (c->x < x0) x0 = c->x;
        if (c->x > x1) x1 = c->x;
        if (c->y < y0) y0 = c->y;
        if (c->y > y1) y1 = c->y;
        if (x1 - x0 > 1023 || y1 - y0 > 511) continue;      /* the PSX GPU drops these */
        HV *p = alloc_v(3);
        const int ax = s_snap ? GXS(a->x) : GX(a->x), bx = s_snap ? GXS(b->x) : GX(b->x), cx = s_snap ? GXS(c->x) : GX(c->x);
        if (plain) {
            put(p + 0, ax, a->y, colour(a->r, a->g, a->b, blend, 1), WHITE_U, WHITE_V, 1);
            put(p + 1, bx, b->y, colour(b->r, b->g, b->b, blend, 1), WHITE_U, WHITE_V, 1);
            put(p + 2, cx, c->y, colour(c->r, c->g, c->b, blend, 1), WHITE_U, WHITE_V, 1);
        } else if (raw) {
            put(p + 0, ax, a->y, flat, a->u * mul + ou, a->v * mul + ov, sel);
            put(p + 1, bx, b->y, flat, b->u * mul + ou, b->v * mul + ov, sel);
            put(p + 2, cx, c->y, flat, c->u * mul + ou, c->v * mul + ov, sel);
        } else {
            put(p + 0, ax, a->y, colour(a->r, a->g, a->b, blend, 0), a->u * mul + ou, a->v * mul + ov, sel);
            put(p + 1, bx, b->y, colour(b->r, b->g, b->b, blend, 0), b->u * mul + ou, b->v * mul + ov, sel);
            put(p + 2, cx, c->y, colour(c->r, c->g, c->b, blend, 0), c->u * mul + ou, c->v * mul + ov, sel);
        }
    }
}

void hw_poly(const HwVtx *v, int n, int flags, int clut, const HwState *s)
{
    s16 sc[4];
    pend_flush();
    if (!scissor_of(s, sc) || !begin()) return;
    const int blend = (flags & HW_SEMI) ? 1 + s->blend : 0;
    s_snap = (flags & HW_RECT) != 0;
    if (!(flags & HW_TEX)) {
        set_state(&s_atlas[0], blend == 3, sc);
        emit_poly(v, n, 0, blend, 1, 1, 0, 0, 0);
        return;
    }
    int u0 = v[0].u, u1 = v[0].u, v0 = v[0].v, v1 = v[0].v;
    for (int i = 1; i < n; i++) {
        if (v[i].u < u0) u0 = v[i].u;
        if (v[i].u > u1) u1 = v[i].u;
        if (v[i].v < v0) v0 = v[i].v;
        if (v[i].v > v1) v1 = v[i].v;
    }
    if (flags & HW_RECT) { u1--; v1--; }     /* the far corner of a sprite is past its last texel */
    /* opaque texels (all of them when the primitive is not semi-transparent), then the blended ones */
    for (int pass = 0; pass < ((flags & HW_SEMI) ? 2 : 1); pass++) {
        TexEnt *e = tex_get(s, clut, (flags & HW_SEMI) ? 1 + pass : 0, u0, v0, u1, v1);
        e->seen = ++s_clock;    /* also when nothing of it shows (a variant with no texels) */
        const u64 need = need_mask(e, u0, v0, u1, v1);
        if (need & ~e->valid) tex_convert(e, need & ~e->valid);
        if (!(e->any & need)) continue;
        const int bl = pass ? blend : 0;
        set_state(e->mul == 1 ? &s_atlas[0] : e->tex, bl == 3, sc);
        s_cur_ent = e;
        e->used = s_frame;
        emit_poly(v, n, flags & HW_RAW, bl, 0, e->sel, e->mul, e->ax - e->ou * e->mul, e->ay - e->ov * e->mul);
    }
}

void hw_line(int x0, int y0, int r0, int g0, int b0, int x1, int y1, int r1, int g1, int b1, int semi, const HwState *s)
{
    s16 sc[4];
    pend_flush();
    if (!scissor_of(s, sc) || !begin()) return;
    const int adx = x1 > x0 ? x1 - x0 : x0 - x1, ady = y1 > y0 ? y1 - y0 : y0 - y1;
    if (adx > 1023 || ady > 511) return;
    const int blend = semi ? 1 + s->blend : 0;
    set_state(&s_atlas[0], blend == 3, sc);
    HwVtx q[4];
    memset(q, 0, sizeof q);
    if ((adx >= ady) ? x0 > x1 : y0 > y1) {
        int t;
        t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t;
        t = r0; r0 = r1; r1 = t; t = g0; g0 = g1; g1 = t; t = b0; b0 = b1; b1 = t;
    }
    if (adx >= ady) {
        q[0].x = x0; q[0].y = y0; q[1].x = x1 + 1; q[1].y = y1;
        q[2].x = x0; q[2].y = y0 + 1; q[3].x = x1 + 1; q[3].y = y1 + 1;
        q[0].r = q[2].r = r0; q[0].g = q[2].g = g0; q[0].b = q[2].b = b0;
        q[1].r = q[3].r = r1; q[1].g = q[3].g = g1; q[1].b = q[3].b = b1;
    } else {
        q[0].x = x0; q[0].y = y0; q[1].x = x0 + 1; q[1].y = y0;
        q[2].x = x1; q[2].y = y1 + 1; q[3].x = x1 + 1; q[3].y = y1 + 1;
        q[0].r = q[1].r = r0; q[0].g = q[1].g = g0; q[0].b = q[1].b = b0;
        q[2].r = q[3].r = r1; q[2].g = q[3].g = g1; q[2].b = q[3].b = b1;
    }
    s_snap = 1;
    emit_poly(q, 4, 0, blend, 1, 1, 0, 0, 0);
}

void hw_fill(int x, int y, int w, int h, int r, int g, int b)
{
    if (x >= FB_W || y >= FB_H) return;
    if (x + w > FB_W) w = FB_W - x;
    if (y + h > FB_H) h = FB_H - y;
    pend_flush();
    if (w <= 0 || h <= 0 || !begin()) return;
    /* inside the scissor in use it needs no state of its own */
    const s16 *sc = s_noclip;
    if (s_cur.sl >= 0 && x >= s_cur.sl && y >= s_cur.st && x + w <= s_cur.sr && y + h <= s_cur.sb) sc = &s_cur.sl;
    set_state(&s_atlas[0], 0, sc);
    quad(GXS(x), y, GXS(x + w), y + h, WHITE_U, WHITE_V, WHITE_U, WHITE_V, colour(r, g, b, 0, 1));
}

/* ---- images ---- */

/* The wide picture, stretched from 320 columns to 400: straight through the
   GPU's filter every column of the screen is a mix of two of the game's, and
   all of it looks soft. Doubled first (each column twice, no filter) and then
   brought down to 400 with the filter, a column of the game is a whole pixel
   of the screen and a quarter shared with the next: even letters, sharp inside. */
static C3D_Tex s_x2tex;
static C3D_RenderTarget *s_x2t;
static int s_x2_state;      /* 0 not tried, 1 there, -1 no memory for it */
#define X2_W 1024
#define X2_H 256

static int x2_ready(void)
{
    if (!s_x2_state) {
        s_x2_state = -1;
        if (C3D_TexInitVRAM(&s_x2tex, X2_W, X2_H, GPU_RGBA8)) {
            s_x2t = C3D_RenderTargetCreateFromTex(&s_x2tex, GPU_TEXFACE_2D, 0, -1);
            if (s_x2t) {
                C3D_TexSetFilter(&s_x2tex, GPU_LINEAR, GPU_LINEAR);
                s_x2_state = 1;
            } else C3D_TexDelete(&s_x2tex);
        }
        rt_log("[hw] wide picture: %s%c", s_x2_state > 0 ? "doubled, then filtered" : "filtered only (no memory to double it)", 10);
    }
    return s_x2_state > 0;
}

int hw_present(const GpuDisplay *d)
{
    pend_flush();
    if (!begin()) return 0;
    if (s_nv + 18 > MAXV) hw_sync();
    flush();
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    {
        /* one texture, times the colour */
        C3D_TexEnv *env = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env);
        C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
        C3D_TexEnvSrc(env, C3D_Alpha, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
        C3D_TexEnvInit(C3D_GetTexEnv(1));
        C3D_TexEnvInit(C3D_GetTexEnv(2));
    }
    int w = d->w, h = d->h;
    const int shown = d->enabled && w > 0 && h > 0;
    int oh = h > 240 ? h / 2 : h;
    if (oh > 240) oh = 240;
    const int ow = g_wide ? 400 : w <= 400 ? w : 400;
    const int x0 = (400 - ow) / 2, y0 = (240 - oh) / 2;
    const int sharp = s_wide && ow == w * 5 / 4;        /* drawn at that width already */
    const int lin = !sharp && (ow != w || oh != h);
    /* stretched sideways only, and twice its width fits the texture: doubled first */
    const int twice = shown && lin && !s_wide && ow > w && oh == h && w * 2 <= X2_W && h <= X2_H && x2_ready();
    if (twice) {
        C3D_FrameDrawOn(s_x2t);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 0, 2.0f / X2_W, 0.0f, 0.0f, -1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 1, 0.0f, 2.0f / X2_H, 0.0f, -1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 2, 0.0f, 0.0f, 1.0f, 0.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_proj + 3, 0.0f, 0.0f, 0.0f, 1.0f);
        C3D_TexSetFilter(&s_fbtex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexBind(0, &s_fbtex);
        C3D_TexBind(1, &s_fbtex);
        C3D_TexBind(2, &s_fbtex);
        quad(0, 0, w * 2, h, d->x * 2, d->y * 2, (d->x + w) * 2, (d->y + h) * 2, 0xFF808080u);
        C3D_DrawArrays(GPU_TRIANGLES, s_nv - 6, 6);
    }
    C3D_FrameDrawOn(s_top);
    set_proj(1);
    C3D_TexBind(0, &s_atlas[0]);
    C3D_TexBind(1, &s_atlas[1]);
    C3D_TexBind(2, &s_atlas[2]);
    quad(0, 0, 400, 240, WHITE_U, WHITE_V, WHITE_U, WHITE_V, 0xFF000000u);
    C3D_DrawArrays(GPU_TRIANGLES, s_nv - 6, 6);
    if (shown) {
        s_shown_w = w;
        if (twice) {
            C3D_TexBind(0, &s_x2tex);
            C3D_TexBind(1, &s_x2tex);
            C3D_TexBind(2, &s_x2tex);
            quad(x0, y0, x0 + ow, y0 + oh, 0, 0, w * 2, h * 4, 0xFF808080u);     /* 1024x256 in units of 1/1024 */
        } else {
            C3D_TexSetFilter(&s_fbtex, lin ? GPU_LINEAR : GPU_NEAREST, lin ? GPU_LINEAR : GPU_NEAREST);
            /* in the three units, though only the first is read: Azahar's software
               renderer stops when this texture shares a draw with the atlases */
            C3D_TexBind(0, &s_fbtex);
            C3D_TexBind(1, &s_fbtex);
            C3D_TexBind(2, &s_fbtex);
            if (s_wide) quad(x0, y0, x0 + ow, y0 + oh, d->x * 5 / 2, d->y * 2, (d->x + w) * 5 / 2, (d->y + h) * 2, 0xFF808080u);
            else quad(x0, y0, x0 + ow, y0 + oh, d->x * 2, d->y * 2, (d->x + w) * 2, (d->y + h) * 2, 0xFF808080u);    /* 512x512 in units of 1/1024 */
        }
        C3D_DrawArrays(GPU_TRIANGLES, s_nv - 6, 6);
    }
    s_batch0 = s_nv;
    end_frame();
    s_dirty = 1;
    s_cur_ent = NULL;
    memset(&s_cur, 0, sizeof s_cur);
    s_cur.sl = -2;          /* matches nothing */

    if (++st_frames % 300 == 0) {
        int live = 0;
        for (int i = 0; i < s_ntex; i++) live += s_tex[i].key != 0;
        rt_log("[hw] per image: %u batches, %u vertices, %u texture blocks, end %u us, begin %u us, draw calls %u us, textures %u us; %u syncs, %u uploads, %u VRAM writes, %d textures, commands up to %u words%c",
               st_batches / 300, st_verts / 300, st_blocks / 300, (u32)(st_end_us / (st_end_n ? st_end_n : 1)), (u32)(st_begin_us / (st_end_n ? st_end_n : 1)),
               (u32)(st_draw_us / 300), (u32)(st_conv_us / 300), st_syncs, st_uploads, st_writes, live, st_cmd_max, 10);
        rt_log("[hw] in 300 images: new %u %u %u %u, evicted %u %u %u %u, invalidated %u, retired %u%c", st_new[0], st_new[1], st_new[2], st_new[3], st_evict[0], st_evict[1], st_evict[2], st_evict[3], st_inval, st_retire, 10);
        memset(st_new, 0, sizeof st_new); memset(st_evict, 0, sizeof st_evict); st_inval = st_retire = 0;
        /* handing the commands over from the second core can wait for the
           system's share of that core: then the game thread does the drawing */
        if (st_frames == 300 && gpu_threaded() && st_end_us / (st_end_n ? st_end_n : 1) > 4000) s_want_main = 1;
        st_batches = st_verts = st_blocks = st_syncs = st_uploads = st_cmd_max = st_writes = 0;
        st_end_us = st_begin_us = st_draw_us = st_conv_us = 0;
        st_end_n = 0;
    }
    return 1;
}

int hw_wants_main_thread(void)
{
    int w = s_want_main;
    s_want_main = 0;
    return w;
}

void hw_idle(void)
{
    if (s_init > 0 && s_in_frame) { flush(); end_frame(); }
}

void hw_mode_changed(void)
{
    for (int i = 0; i < s_ntex; i++) {
        TexEnt *e = &s_tex[i];
        if (e->used == s_frame && s_in_frame) tex_unlink(e);
        else e->valid = e->any = 0;
    }
    s_cur_ent = NULL;
}
#endif
