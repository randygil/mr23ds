/* PC host (SDL2) used to debug the runtime quickly; not part of the 3DS build.
   RT_HEADLESS=1          no window, frames dumped to <data>/frames/NNNNN.bmp every RT_DUMP frames
   RT_FRAMES=n            quit after n frames
   RT_INPUT=f:mask,...    scripted pad (mask = PSX buttons active-high, hex) from frame f
   RT_VCLOCK=1            clock advances exactly one frame per vsync (deterministic runs,
                          profiling numbers become meaningless)
   RT_PCM=path            headless: mix 735 stereo samples per frame into a raw s16 file
   RT_CHEAT_ONEHIT=1      enemies die in one hit (to script past bosses in tests)
*/
#include "rt.h"
#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdlib.h>
#include <windows.h>

int rt_main(const char *cue_path);

static SDL_Window *s_win;
static SDL_Renderer *s_ren;
static SDL_Texture *s_tex;
static SDL_mutex *s_spu_mutex;
static int s_vclock;
static int s_headless, s_dump_every, s_max_frames, s_running = 1;
static u32 s_frame;
static u32 s_pixels[640 * 480];
static char s_data_dir[260] = ".";

typedef struct { u32 frame; u16 mask; } InputEv;
static InputEv s_script[8192];
static int s_script_n;

const char *host_data_dir(void) { return s_data_dir; }
u64 host_ticks_us(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (s_vclock) return rt_now() * 10 / 338;   /* guest time */
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (u64)(c.QuadPart * 1000000 / f.QuadPart);
}

void host_sleep_us(u32 us)
{
    if (s_headless) return;
    if (us > 1500) SDL_Delay((us - 1000) / 1000);
}

int host_running(void) { return s_running; }
void spu_lock(void) { if (s_spu_mutex) SDL_LockMutex(s_spu_mutex); }
void spu_unlock(void) { if (s_spu_mutex) SDL_UnlockMutex(s_spu_mutex); }

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    spu_mix((s16 *)stream, len / 4);
}

void host_audio_init(void)
{
    s_spu_mutex = SDL_CreateMutex();
    if (s_headless) return;
    SDL_AudioSpec want = { 0 }, have;
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_cb;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (dev) SDL_PauseAudioDevice(dev, 0);
}

static void convert_display(const GpuDisplay *dp, int *ow, int *oh)
{
    GpuDisplay d = *dp;
    int w = d.w, h = d.h;
    if (w <= 0 || h <= 0) { w = 320; h = 240; }
    if (w > 640) w = 640;
    if (h > 480) h = 480;
    for (int y = 0; y < h; y++) {
        const u16 *row = g_vram + ((d.y + y) & (VRAM_H - 1)) * VRAM_W;
        u32 *dst = s_pixels + y * w;
        if (!d.enabled) { memset(dst, 0, w * 4); continue; }
        if (d.rgb24) {
            const u8 *b = (const u8 *)row;
            for (int x = 0; x < w; x++) {
                int o = d.x * 2 + x * 3;
                dst[x] = 0xFF000000u | ((u32)b[(o) & 2047] << 16) | ((u32)b[(o + 1) & 2047] << 8) | b[(o + 2) & 2047];
            }
        } else {
            for (int x = 0; x < w; x++) {
                u16 p = row[(d.x + x) & (VRAM_W - 1)];
                u32 r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
                dst[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }
    *ow = w;
    *oh = h;
}

static void dump_bmp(const char *path, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    u32 rowb = (u32)w * 3, pad = (4 - rowb % 4) % 4, size = 54 + (rowb + pad) * h;
    u8 hdr[54] = { 'B', 'M' };
    memcpy(hdr + 2, &size, 4);
    u32 off = 54, ih = 40, planes_bpp = 1 | (24 << 16);
    memcpy(hdr + 10, &off, 4);
    memcpy(hdr + 14, &ih, 4);
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    memcpy(hdr + 26, &planes_bpp, 4);
    fwrite(hdr, 1, 54, f);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            u32 p = s_pixels[y * w + x];
            u8 px[3] = { (u8)p, (u8)(p >> 8), (u8)(p >> 16) };
            fwrite(px, 1, 3, f);
        }
        u8 z[3] = { 0 };
        fwrite(z, 1, pad, f);
    }
    fclose(f);
}

static void dump_vram(const char *path)
{
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 1024; x++) {
            u16 p = g_vram[y * 1024 + x];
            (void)p;
        }
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(g_vram, 2, 1024 * 512, f);
    fclose(f);
}

#ifdef RT_GPU_STATS
extern u32 g_gst[8];
#endif
static int thread_tramp(void *p)
{
    void **a = p;
    ((void (*)(void *))a[0])(a[1]);
    return 0;
}

int host_thread_start(void (*fn)(void *), void *arg, int core)
{
    (void)core;
    static void *args[2];
    args[0] = (void *)fn;
    args[1] = arg;
    return SDL_CreateThread(thread_tramp, "gpu", args) != NULL;
}

void host_yield(void) { SDL_Delay(0); }

int host_test_flag(const char *name)
{
    char v[64] = "RT_";
    for (int i = 0; name[i] && i < 56; i++) { v[3 + i] = (char)(name[i] & ~0x20); v[4 + i] = 0; }
    return getenv(v) != NULL;
}

void *host_mutex_new(void) { return SDL_CreateMutex(); }
void host_mutex_lock(void *m) { SDL_LockMutex(m); }
void host_mutex_unlock(void *m) { SDL_UnlockMutex(m); }
void *host_event_new(void) { return SDL_CreateSemaphore(0); }
void host_event_signal(void *e) { SDL_SemPost(e); }
void host_event_wait(void *e) { SDL_SemWait(e); }

static int io_tramp(void *p)
{
    void **a = p;
    ((void (*)(void *))a[0])(a[1]);
    return 0;
}

int host_io_thread_start(void (*fn)(void *), void *arg)
{
    static void *args[2];
    args[0] = (void *)fn;
    args[1] = arg;
    return SDL_CreateThread(io_tramp, "io", args) != NULL;
}

static FILE *s_pcm;

static GpuDisplay s_dp_last;

void host_present(const struct GpuDisplay *dp)
{
    s_frame++;
    s_dp_last = *dp;
    {
        /* test aid: RT_POKE="frame:address:value,..." writes 16-bit values into
           the game's memory when that frame is shown (hex address and value) */
        static const char *poke;
        static int poke_init;
        if (!poke_init) { poke = getenv("RT_POKE"); poke_init = 1; }
        for (const char *p = poke; p && *p; ) {
            unsigned fr, ad, va;
            if (sscanf(p, "%u:%x:%x", &fr, &ad, &va) != 3) break;
            if (fr == (unsigned)s_frame) { u16 v = (u16)va; memcpy(g_ram + (ad & RAM_MASK), &v, 2); }
            p = strchr(p, ',');
            if (p) p++;
        }
    }
    if (s_headless) {
        /* no audio device: the SPU still has to run (games wait for sounds to
           end), one frame of samples per frame keeps runs deterministic */
        static s16 buf[735 * 2];
        int nf = g_spu_half ? 367 + (s_frame & 1) : 735;
        spu_mix(buf, nf);
        if (s_pcm) fwrite(buf, 4, nf, s_pcm);
    }
    if (s_frame % 300 == 0) {
        u32 peak, fast, dropped, starved;
        if (xa_report(&peak, &fast, &dropped, &starved))
            rt_log("[xa] up to %u ms waiting, %u samples played fast, %u dropped, %u missing\n", (unsigned)peak, (unsigned)fast, (unsigned)dropped, (unsigned)starved);
    }
#ifdef RT_GPU_STATS
    if (s_frame % 300 == 0) {
        rt_log("[gpu] frame %u: tris %u (px %u, slow %u) rects %u (px %u, slow %u)\n", s_frame,
               g_gst[0], g_gst[1], g_gst[7], g_gst[2], g_gst[3], g_gst[4]);
    }
    {
        extern u32 g_tri_kind[64];
        if (s_frame % 300 == 0)
            for (int k = 0; k < 64; k++)
                if (g_tri_kind[k]) rt_log("   kind tex%d gour%d semi%d raw%d depth%d: %u px\n", k & 1, (k >> 1) & 1, (k >> 2) & 1, (k >> 3) & 1, k >> 4, g_tri_kind[k]);
        if (s_frame % 300 == 0) memset(g_tri_kind, 0, sizeof g_tri_kind);
        extern u32 g_path_px[8];
        if (s_frame % 300 == 0)
            rt_log("   paths: untex %u gour %u/%u(semi) row %u/%u affine %u/%u\n", g_path_px[0], g_path_px[1], g_path_px[2],
                   g_path_px[3], g_path_px[4], g_path_px[5], g_path_px[6]);
        if (s_frame % 300 == 0) memset(g_path_px, 0, sizeof g_path_px);
        if (s_frame % 300 == 0) {
            rt_log("   time/300f: tri %llu us rect %llu us fill %llu us\n", g_prof[PROF_G_TRI], g_prof[PROF_G_RECT], g_prof[PROF_G_FILL]);
            g_prof[PROF_G_TRI] = g_prof[PROF_G_RECT] = g_prof[PROF_G_FILL] = 0;
        }
    }
    {
        /* per-frame cost trace: frame, tris, tri px, rects, rect px, quads as rects, game us */
        static FILE *csv;
        static LARGE_INTEGER last, fq;
        extern u32 g_quad_rect[2];
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!fq.QuadPart) QueryPerformanceFrequency(&fq);
        if (!csv) { char p[300]; snprintf(p, sizeof p, "%s/gpu_frames.csv", s_data_dir); csv = fopen(p, "w"); }
        if (csv) fprintf(csv, "%u,%u,%u,%u,%u,%u,%lld\n", g_frame_count, g_gst[0], g_gst[1], g_gst[2], g_gst[3], g_quad_rect[0],
                         last.QuadPart ? (long long)((now.QuadPart - last.QuadPart) * 1000000 / fq.QuadPart) : 0);
        last = now;
        g_quad_rect[0] = g_quad_rect[1] = 0;
    }
    memset(g_gst, 0, sizeof g_gst);
#endif
    int w, h;
    if (s_headless) {
        if (s_dump_every && g_frame_count % s_dump_every == 0) {
            convert_display(dp, &w, &h);
            char p[300];
            snprintf(p, sizeof p, "%s/frames/%05u.bmp", s_data_dir, g_frame_count);
            dump_bmp(p, w, h);
        }
        if (s_max_frames && (int)g_frame_count >= s_max_frames) {
            char p[300];
            snprintf(p, sizeof p, "%s/frames/vram.bin", s_data_dir);
            dump_vram(p);
            rt_log("[host] frame limit reached\n");
            dispatch_report();
            {
                char rp[300];
                snprintf(rp, sizeof rp, "%s/ram.bin", s_data_dir);
                FILE *rf = fopen(rp, "wb");
                if (rf) { fwrite(g_ram, 1, RAM_SIZE, rf); fclose(rf); }
            }
            exit(0);
        }
        return;
    }
    convert_display(dp, &w, &h);
    SDL_UpdateTexture(s_tex, NULL, s_pixels, w * 4);
    SDL_Rect src = { 0, 0, w, h };
    SDL_RenderClear(s_ren);
    SDL_RenderCopy(s_ren, s_tex, &src, NULL);
    SDL_RenderPresent(s_ren);
}

/* RT_SCRIPT: a reactive input script for headless tests, tokens separated by
   spaces and run in order (pixels are display coordinates, colours RRGGBB):
     wN                      wait N frames
     pMASK[:HOLD]            press the buttons (hex, PSX active-high) for HOLD frames (6)
     uX,Y,RRGGBB[,TOL]       wait until the pixel has that colour (tolerance 24 a channel)
     nX,Y,RRGGBB[,TOL]       wait until it does not
     rMASK:EVERY:X,Y,RRGGBB[,TOL]   press every EVERY frames until the pixel has that colour
     xMASK:EVERY:COUNT       press COUNT times
     RMASK+MASK:EVERY:X,Y,RRGGBB[,TOL]   alternate two presses until the pixel has that colour
     lTEXT                   log where the script is */
static char *s_rs_tok[2048];
static int s_rs_n, s_rs_i;

static int pix_match(unsigned x, unsigned y, unsigned rgb, unsigned tol)
{
    const GpuDisplay *d = &s_dp_last;
    if (!d->enabled || d->rgb24 || (int)x >= d->w || (int)y >= d->h) return 0;
    u16 p = g_vram[((d->y + y) & (VRAM_H - 1)) * VRAM_W + ((d->x + x) & (VRAM_W - 1))];
    int r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
    int dr = r - (int)(rgb >> 16 & 255), dg = g - (int)(rgb >> 8 & 255), db = b - (int)(rgb & 255);
    int t = (int)tol;
    return dr >= -t && dr <= t && dg >= -t && dg <= t && db >= -t && db <= t;
}

static u16 script_step(void)
{
    static int wait, hold, rep;
    static u16 hmask;
    if (hold > 0) { hold--; return hmask; }
    if (wait > 0) { wait--; return 0; }
    while (s_rs_i < s_rs_n) {
        const char *t = s_rs_tok[s_rs_i];
        unsigned a = 0, b = 0, x = 0, y = 0, rgb = 0, tol = 24;
        switch (t[0]) {
        case 'w':
            wait = atoi(t + 1);
            s_rs_i++;
            if (wait > 0) { wait--; return 0; }
            break;
        case 'p':
            b = 6;
            sscanf(t + 1, "%x:%u", &a, &b);
            hmask = (u16)a; hold = (int)b - 1; wait = 4;
            s_rs_i++;
            return hmask;
        case 'u': case 'n':
            sscanf(t + 1, "%u,%u,%x,%u", &x, &y, &rgb, &tol);
            if (pix_match(x, y, rgb, tol) != (t[0] == 'u')) return 0;
            s_rs_i++;
            break;
        case 'r':
            b = 30;
            sscanf(t + 1, "%x:%u:%u,%u,%x,%u", &a, &b, &x, &y, &rgb, &tol);
            if (pix_match(x, y, rgb, tol)) { s_rs_i++; rep = 0; break; }
            if (rep++ % (int)(b ? b : 1) == 0) { hmask = (u16)a; hold = 5; return hmask; }
            return 0;
        case 'x':                   /* xMASK:EVERY:COUNT  press COUNT times */
            b = 60; x = 1;
            sscanf(t + 1, "%x:%u:%u", &a, &b, &x);
            if (rep >= (int)x) { s_rs_i++; rep = 0; break; }
            rep++;
            hmask = (u16)a; hold = 5; wait = (int)b > 6 ? (int)b - 6 : 1;
            return hmask;
        case 'R': {                 /* RMASK+MASK:EVERY:X,Y,RRGGBB[,TOL]  alternate two presses until the pixel matches */
            unsigned a2 = 0;
            b = 30;
            sscanf(t + 1, "%x+%x:%u:%u,%u,%x,%u", &a, &a2, &b, &x, &y, &rgb, &tol);
            if (pix_match(x, y, rgb, tol)) { s_rs_i++; rep = 0; break; }
            if (rep++ % (int)(b ? b : 1) == 0) { hmask = (u16)(((rep - 1) / (int)(b ? b : 1)) & 1 ? a2 : a); hold = 5; return hmask; }
            return 0;
        }
        case 'l':
            rt_log("[script] %s at frame %u\n", t + 1, (unsigned)g_frame_count);
            s_rs_i++;
            break;
        default: s_rs_i++; break;
        }
    }
    return 0;
}

void host_poll_input(void)
{
    if (s_headless) {
        u16 mask = 0;
        for (int i = 0; i < s_script_n; i++) if (s_script[i].frame <= g_frame_count) mask = s_script[i].mask;
        mask |= script_step();
        {
            /* RT_TOUCH=frame:x:y:frames,...: taps on the panel; RT_DUMP_UI: the panel's images in <data>/ui */
            static struct { u32 f; int x, y, n; } tap[64];
            static int ntap = -1;
            if (ntap < 0) {
                ntap = 0;
                const char *e = getenv("RT_TOUCH");
                g_wide = getenv("RT_WIDE") != NULL;      /* tests: the wide picture */
                unsigned f, x, y, n;
                while (e && ntap < 64 && sscanf(e, "%u:%u:%u:%u", &f, &x, &y, &n) == 4) {
                    tap[ntap].f = f; tap[ntap].x = (int)x; tap[ntap].y = (int)y; tap[ntap].n = (int)n; ntap++;
                    e = strchr(e, ',');
                    if (e) e++;
                }
            }
            int touching = 0, tx = 0, ty = 0;
            for (int i = 0; i < ntap; i++) if (g_frame_count >= tap[i].f && g_frame_count < tap[i].f + (u32)tap[i].n) { touching = 1; tx = tap[i].x; ty = tap[i].y; }
            ui_touch(touching, tx, ty);
            mask |= ui_pad(mask);
            ui_host_state(-1, 0, 0, 0);
            if (ui_render() && getenv("RT_DUMP_UI")) {
                char p[400];
                snprintf(p, sizeof p, "%s/ui/%05u.raw", host_data_dir(), (unsigned)g_frame_count);
                FILE *uf = fopen(p, "wb");
                if (uf) { fwrite(g_ui_fb, 2, UI_W * UI_H, uf); fclose(uf); }
            }
        }
        {
            /* RT_INPUT_LOG=path: the presses as "frame:mask," pairs, to replay elsewhere (autoinput.txt on the 3DS) */
            static FILE *lf;
            static u16 last;
            static int tried;
            if (!tried) { tried = 1; if (getenv("RT_INPUT_LOG")) lf = fopen(getenv("RT_INPUT_LOG"), "w"); }
            if (lf && mask != last) { fprintf(lf, "%u:%x,", (unsigned)g_frame_count, mask); fflush(lf); last = mask; }
        }
        {
            /* RT_FF=frame: fast-forward from that frame on */
            static int from = -1;
            if (from < 0) from = getenv("RT_FF") ? atoi(getenv("RT_FF")) : 0;
            if (from && getenv("RT_FF_TO") && (int)g_frame_count >= atoi(getenv("RT_FF_TO"))) g_fast_forward = 0;
            else if (from && (int)g_frame_count >= from) {
                static u64 t0; static u32 f0;
                if (!g_fast_forward) { g_fast_forward = 1; g_ff_draw_every = getenv("RT_FF_EVERY") ? atoi(getenv("RT_FF_EVERY")) : 1; g_ff_music = !getenv("RT_FF_MUSIC"); t0 = host_ticks_us(); f0 = g_frame_count; }
#ifdef RT_GATESTAT
                extern unsigned g_gatestat[2];
                if (g_frame_count == (u32)s_max_frames - 2)
                    rt_log("[ff] %u frames in %u ms; music ticks run %u, left out %u\n", (unsigned)(g_frame_count - f0), (unsigned)((host_ticks_us() - t0) / 1000), g_gatestat[0], g_gatestat[1]);
#endif
            }
        }
#ifdef RT_GATESTAT
        { extern unsigned g_keyons; static unsigned k0; if (g_frame_count == 2900) k0 = g_keyons; if (g_frame_count == (u32)s_max_frames - 2) rt_log("[keys] %u notes started since frame 2900%c", g_keyons - k0, 10); }
#endif
        g_pad_state = (u16)~mask;
        return;
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) if (e.type == SDL_QUIT) s_running = 0;
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    u16 m = 0;
    if (k[SDL_SCANCODE_BACKSPACE]) m |= 1 << 0;
    if (k[SDL_SCANCODE_RETURN]) m |= 1 << 3;
    if (k[SDL_SCANCODE_UP]) m |= 1 << 4;
    if (k[SDL_SCANCODE_RIGHT]) m |= 1 << 5;
    if (k[SDL_SCANCODE_DOWN]) m |= 1 << 6;
    if (k[SDL_SCANCODE_LEFT]) m |= 1 << 7;
    if (k[SDL_SCANCODE_Q]) m |= 1 << 8;
    if (k[SDL_SCANCODE_E]) m |= 1 << 9;
    if (k[SDL_SCANCODE_A]) m |= 1 << 10;
    if (k[SDL_SCANCODE_D]) m |= 1 << 11;
    if (k[SDL_SCANCODE_W]) m |= 1 << 12;   /* triangle */
    if (k[SDL_SCANCODE_X]) m |= 1 << 13;   /* circle */
    if (k[SDL_SCANCODE_Z]) m |= 1 << 14;   /* cross */
    if (k[SDL_SCANCODE_S]) m |= 1 << 15;   /* square */
    g_fast_forward = k[SDL_SCANCODE_TAB] != 0;
    g_pad_state = (u16)~m;
}

void host_init(void) {}
void host_shutdown(void) {}

void rt_fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("[FATAL] %s\n", buf);
    if (s_headless) {
        char p[300];
        snprintf(p, sizeof p, "%s/frames/vram.bin", s_data_dir);
        dump_vram(p);
        snprintf(p, sizeof p, "%s/ram.bin", s_data_dir);
        FILE *f = fopen(p, "wb");
        if (f) { fwrite(g_ram, 1, RAM_SIZE, f); fclose(f); }
        dispatch_report();
    }
    exit(1);
}

int main(int argc, char **argv)
{
    const char *cue = argc > 1 ? argv[1] : "disc/game.cue";
    if (argc > 2) snprintf(s_data_dir, sizeof s_data_dir, "%s", argv[2]);
    s_headless = getenv("RT_HEADLESS") != NULL;
    g_spu_half = s_headless && getenv("RT_SPU_HALF") != NULL;   /* to test the 3DS mixer */
    s_vclock = getenv("RT_VCLOCK") != NULL;
    g_test_vclock = s_vclock;
    g_test_force_skip = getenv("RT_FORCE_SKIP") ? atoi(getenv("RT_FORCE_SKIP")) : 0;
    if (getenv("RT_PRESENT_LAG")) g_present_lag = atoi(getenv("RT_PRESENT_LAG"));
    if (getenv("RT_PCM") && s_headless) s_pcm = fopen(getenv("RT_PCM"), "wb");
    if (!s_headless) _putenv("RT_NO_GPU_THREAD=1");   /* the SDL renderer must stay on this thread */
    s_dump_every = getenv("RT_DUMP") ? atoi(getenv("RT_DUMP")) : 0;
    s_max_frames = getenv("RT_FRAMES") ? atoi(getenv("RT_FRAMES")) : 0;
    if (getenv("RT_INPUT")) {
        char *s = strdup(getenv("RT_INPUT"));
        for (char *t = strtok(s, ","); t && s_script_n < 8192; t = strtok(NULL, ",")) {
            unsigned f, m;
            if (sscanf(t, "%u:%x", &f, &m) == 2) { s_script[s_script_n].frame = f; s_script[s_script_n].mask = (u16)m; s_script_n++; }
        }
    }
    if (getenv("RT_SCRIPT")) {
        char *s = strdup(getenv("RT_SCRIPT"));
        for (char *t = strtok(s, " "); t && s_rs_n < 2048; t = strtok(NULL, " ")) s_rs_tok[s_rs_n++] = t;
    }
    char fr[300];
    snprintf(fr, sizeof fr, "%s/frames", s_data_dir);
    CreateDirectoryA(fr, NULL);
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    if (!s_headless) {
        s_win = SDL_CreateWindow("mr23ds (PC test host)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 720, SDL_WINDOW_RESIZABLE);
        s_ren = SDL_CreateRenderer(s_win, -1, SDL_RENDERER_PRESENTVSYNC);
        s_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 640, 480);
    }
    return rt_main(cue);
}
