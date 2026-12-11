#include "rt.h"
#include <stdlib.h>
#ifdef __3DS__
#include <3ds.h>
#include "hw3ds.h"
/* software <-> 3DS GPU: between two images, on the thread that draws */
static void hw_switch(void)
{
    if (g_gpu_hw == g_gpu_hw_req) return;
    g_gpu_hw = g_gpu_hw_req;
    hw_mode_changed();
    rt_log("[gpu] drawing with %s%c", g_gpu_hw ? "the 3DS GPU" : "the software rasterizer", 10);
}
#else
#define hw_switch() ((void)0)
#endif

/* GPU front end. With a second CPU core the game thread runs a state-only
   "shadow" copy of the GPU (gpu_shadow.c) so status/display reads stay
   synchronous, and queues every GP0/GP1 word for the worker copy
   (gpu_worker.c), which does all the drawing on the second core and presents
   the finished frames. The game does not wait for it: when the worker falls
   behind, whole frames are left undrawn (see gpu_backlog). VRAM reads drain
   the queue. Without the thread the shadow copy does everything. */

enum { Q_GP0, Q_GP1, Q_PRESENT, Q_SKIP, Q_LOAD, Q_LIST, Q_PACKET };

u16 g_vram[VRAM_W * VRAM_H] __attribute__((aligned(64)));

void gpus_init(void);
int gpus_is_pal(void);
void gpus_get_display(GpuDisplay *d);
u32 gpus_read_stat(void);
u32 gpus_read_data(void);
void gpus_write_gp0(u32 w);
void gpus_write_gp1(u32 w);
void gpus_write_gp0_packet(const u32 *p, u32 n);
void gpus_list(int on);
void gpuw_list(int on);
void gpuw_write_gp0_packet(const u32 *p, u32 n);
void gpuw_init(void);
void gpuw_write_gp0(u32 w);
void gpuw_write_gp1(u32 w);
void gpus_set_role(int xfer, int no_draw);
void gpuw_set_role(int xfer, int no_draw);
void gpus_set_skip(int s);
u32 gpus_load_block(const u32 *src, u32 n);
u32 gpuw_load_block(const u32 *src, u32 n);
void gpuw_set_skip(int s);

#define QN (1u << 19)
#define QM (QN - 1u)

static u32 *q_data;
static u8 *q_kind;
static volatile u32 q_w, q_r;
static volatile u32 s_presents_queued, s_presents_done;
static GpuDisplay s_disp_ring[4];
static int s_threaded;
static volatile int s_worker_run;
static volatile int s_worker_cpu = -1;

static inline void barrier(void) { __sync_synchronize(); }

#ifdef __3DS__
void host_audio_pump(void);     /* the worker's core also mixes the sound, see host_3ds.c */
#define AUDIO_PUMP() host_audio_pump()
#else
#define AUDIO_PUMP() ((void)0)
#endif

static void worker(void *arg)
{
    (void)arg;
#ifdef __3DS__
    s_worker_cpu = svcGetProcessorID();
    /* sharing the game's core only adds overhead (happens in emulators that
       keep homebrew threads on core 0) */
    if (s_worker_cpu != 1) return;
#else
    s_worker_cpu = 1;
#endif
    while (s_worker_run) {
        u32 w = q_w;
        barrier();
        if (q_r == w) { WPROF(0); AUDIO_PUMP(); host_yield(); continue; }
        u64 t0 = host_ticks_us();
        while (q_r != w) {
            u32 i = q_r & QM;
            u32 d = q_data[i];
            WPROF(1);
            switch (q_kind[i]) {
            case Q_GP0: gpuw_write_gp0(d); break;
            case Q_GP1: gpuw_write_gp1(d); break;
            case Q_LIST: gpuw_list((int)d); AUDIO_PUMP(); break;
            case Q_SKIP: gpuw_set_skip((int)d); break;
            case Q_PACKET: {
                /* d words of whole commands follow in the queue */
                u32 left = d, at = q_r + 1;
                while (left) {
                    u32 i0 = at & QM, c = QN - i0;
                    if (c > left) c = left;
                    gpuw_write_gp0_packet(q_data + i0, c);
                    at += c;
                    left -= c;
                }
                q_r += d;
                break;
            }
            case Q_LOAD: {
                /* d words of image data follow in the queue */
                u32 left = d, at = q_r + 1;
                while (left) {
                    u32 i0 = at & QM, c = QN - i0;
                    if (c > left) c = left;
                    const u32 *p = q_data + i0;
                    u32 m = c;
                    while (m) { u32 k = gpuw_load_block(p, m); if (!k) break; p += k; m -= k; }
                    at += c;
                    left -= c;
                }
                q_r += d;
                break;
            }
            case Q_PRESENT: {
                u64 tp = host_ticks_us();
                WPROF(14);
                hw_switch();
                host_present(&s_disp_ring[d & 3]);
                g_prof[PROF_PRESENT] += host_ticks_us() - tp;
            }
                barrier();
                s_presents_done++;
                AUDIO_PUMP();
                break;
            }
            barrier();
            q_r++;
        }
        g_prof[PROF_WORKER] += host_ticks_us() - t0;
    }
}

static inline void push(u8 kind, u32 d)
{
    while (q_w - q_r >= QN - 1) host_yield();
    u32 i = q_w & QM;
    q_data[i] = d;
    q_kind[i] = kind;
    barrier();
    q_w++;
}

/* whole commands: published together */
static void push_words(const u32 *p, u32 n)
{
    while (n) {
        u32 c = n < 4096 ? n : 4096;
        while (q_w - q_r + c + 1 >= QN - 1) host_yield();
        u32 at = q_w;
        q_data[at & QM] = c;
        q_kind[at & QM] = Q_PACKET;
        for (u32 i = 0; i < c; i++) q_data[(at + 1 + i) & QM] = p[i];
        barrier();
        q_w = at + c + 1;
        p += c;
        n -= c;
    }
}

/* image data: a count and the words */
static void push_load(const u32 *p, u32 n)
{
    while (q_w - q_r + n + 1 >= QN - 1) host_yield();
    u32 at = q_w;
    q_data[at & QM] = n;
    q_kind[at & QM] = Q_LOAD;
    for (u32 i = 0; i < n; i++) q_data[(at + 1 + i) & QM] = p[i];
    barrier();
    q_w = at + n + 1;
}

void gpu_front_sync(void)
{
    if (!s_threaded) return;
    while (q_r != q_w) host_yield();
    barrier();
}

void gpu_init(void)
{
    memset(g_vram, 0, sizeof g_vram);
    gpus_init();
    gpuw_init();
    if (!q_data && !getenv("RT_NO_GPU_THREAD")) {
        q_data = malloc(QN * sizeof(u32));
        q_kind = malloc(QN);
        if (q_data && q_kind) {
            s_worker_run = 1;
            if (host_thread_start(worker, NULL, 1)) {
                u64 t0 = host_ticks_us();
                while (s_worker_cpu < 0 && host_ticks_us() - t0 < 500000) host_yield();
                /* on emulators (Azahar) the "core 1" thread shares core 0 and its
                   spin-waits would starve the game, so it only runs on a real core 1 */
                s_threaded = s_worker_cpu == 1;
                rt_log("[gpu] worker cpu %d\n", s_worker_cpu);
            }
            if (s_threaded) { gpus_set_role(0, 1); gpuw_set_role(1, 0); }
            else s_worker_run = 0;
        }
        rt_log("[gpu] worker thread: %s\n", s_threaded ? "yes" : "no");
    }
#ifndef __3DS__
    if (getenv("RT_GPUBENCH")) {
        if (getenv("RT_GPU_HALF")) g_gpu_half = atoi(getenv("RT_GPU_HALF")) > 1 ? 2 : 1;
        char p[300];
        gpu_bench(getenv("RT_GPUBENCH"), 3);
        snprintf(p, sizeof p, "%s/bench_vram.bin", host_data_dir());
        FILE *f = fopen(p, "wb");
        if (f) { fwrite(g_vram, 1, sizeof g_vram, f); fclose(f); }
        exit(0);
    }
#endif
}

int gpu_is_pal(void) { return gpus_is_pal(); }
void gpu_get_display(GpuDisplay *d) { gpus_get_display(d); }
u32 gpu_read_stat(void) { return gpus_read_stat(); }
u32 gpu_read_data(void) { return gpus_read_data(); }

/* ---- frame capture and replay (rasterizer benchmark) ----
   RT_GPUCAP=<frame> on the PC host writes <data>/gpucap.bin: VRAM and the GPU
   words of one game frame, starting at the first buffer flip after that
   frame. gpu_bench() replays such a file in a loop and times it. */
#include <stdio.h>
static FILE *s_cap;
static int s_cap_state = -1;    /* -1 unknown, 0 off, 1 armed, 2 recording */
static u32 s_cap_at, s_cap_env[8];
int g_gpu_knob;
/* textured and shaded triangles sample one texel and one shade per pixel pair:
   polygon edges stay exact, sprites and text are not affected */
int g_gpu_half;

static void cap_word(u32 kind, u32 w)
{
    if (s_cap_state < 0) {
        const char *e = getenv("RT_GPUCAP");
        s_cap_state = e ? 1 : 0;
        if (e) s_cap_at = (u32)atoi(e);
    }
    if (!s_cap_state) return;
    if (kind == 0 && (w >> 24) >= 0xE1u && (w >> 24) <= 0xE6u && s_cap_state == 1) s_cap_env[(w >> 24) - 0xE1u] = w;
    if (s_cap_state == 2) { u32 r[2] = { kind, w }; fwrite(r, 4, 2, s_cap); }
}

static void cap_flip(void)
{
    if (s_cap_state == 1 && g_frame_count >= s_cap_at) {
        char p[300];
        snprintf(p, sizeof p, "%s/gpucap.bin", host_data_dir());
        s_cap = fopen(p, "wb");
        if (!s_cap) { s_cap_state = 0; return; }
        gpu_front_sync();
        fwrite(g_vram, 1, sizeof g_vram, s_cap);
        s_cap_state = 2;
        for (int i = 0; i < 6; i++) if (s_cap_env[i]) cap_word(0, s_cap_env[i]);
        rt_log("[gpu] capturing a frame at %u%c", g_frame_count, 10);
    } else if (s_cap_state == 2) {
        fclose(s_cap);
        s_cap_state = 0;
        rt_log("[gpu] capture done%c", 10);
    }
}

void gpu_write_gp0(u32 w);
int gpu_bench(const char *path, int reps)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    static u16 vram0[VRAM_W * VRAM_H];
    if (fread(vram0, 1, sizeof vram0, f) != sizeof vram0) { fclose(f); return 0; }
    u32 cap = 1 << 16, n = 0, r[2];
    u32 *w = malloc(cap * 4);
    while (w && fread(r, 4, 2, f) == 2) {
        if (r[0] != 0) continue;
        if (n == cap) { cap *= 2; w = realloc(w, cap * 4); if (!w) break; }
        w[n++] = r[1];
    }
    fclose(f);
    if (!w) return 0;
    /* knob: 1 no pixel loops, 2 no triangles, 3 no primitives, 4 nor fills,
       10.. one kind of span left out (see fast_tri) */
    static const struct { const char *name; int knob, half; } run[] = {
        { "all", 0, -1 }, { "textures at half width only", 0, 1 }, { "textures in full", 0, 0 },
        { "no pixel loops", 1, -1 }, { "no triangles", 2, -1 }, { "no rects", 16, -1 }, { "no lines", 15, -1 },
        { "in order: all", 30, -1 },
    };
#ifdef RT_OVERDRAW
    {
        extern int g_od_on;
        void gpus_od_report(void);
        memcpy(g_vram, vram0, sizeof vram0);
        g_od_on = 1;
        gpu_write_gp0_packet(w, n);
        g_od_on = 0;
        gpus_od_report();
    }
#endif
    int half0 = g_gpu_half;
    for (unsigned k = 0; k < sizeof run / sizeof run[0]; k++) {
#ifndef __3DS__
        if (k && getenv("RT_BENCH_ONE")) break;   /* cache simulation: only the real case */
#endif
        g_gpu_knob = run[k].knob;
        g_gpu_half = run[k].half < 0 ? half0 : run[k].half;
        memcpy(g_vram, vram0, sizeof vram0);
        u64 t0 = host_ticks_us();
        for (int i = 0; i < reps; i++) { gpu_list(1); gpu_write_gp0_packet(w, n); gpu_list(0); }
        gpu_front_sync();
        u64 us = (host_ticks_us() - t0) / (u32)reps;
        rt_log("[bench] %s: %u.%02u ms per frame%c", run[k].name, (u32)(us / 1000), (u32)(us % 1000 / 10), 10);
    }
    g_gpu_half = half0;
    g_gpu_knob = 0;
    memcpy(g_vram, vram0, sizeof vram0);
#ifdef RT_GPU_STATS
    {
        extern u32 g_path_px[8], g_gst[8], g_path_spans[8];
        memset(g_path_px, 0, 32); memset(g_gst, 0, 32); memset(g_path_spans, 0, 32);
    }
#endif
    /* as the game sends it: one list (RT_BENCH_PLAIN: word by word, drawn in order) */
    if (getenv("RT_BENCH_PLAIN")) for (u32 j = 0; j < n; j++) gpu_write_gp0(w[j]);
    else { gpu_list(1); gpu_write_gp0_packet(w, n); gpu_list(0); }
    gpu_front_sync();
#ifdef RT_GPU_STATS
    {
        extern u32 g_path_px[8], g_gst[8], g_path_spans[8];
        extern u32 g_mag_px[8];
        extern u32 g_gt_px[8];
        extern u32 g_var_px[32];
        rt_log("[bench] flat tex px: 4 bit raw %u lut %u pal %u; 8 bit raw %u lut %u pal %u%c", g_var_px[0], g_var_px[1], g_var_px[2], g_var_px[3], g_var_px[4], g_var_px[5], 10);
        for (int q = 0; q < 3; q++)
            rt_log("[bench] %s by span length <4, <8, <16, more: px %u %u %u %u, spans %u %u %u %u%c", q == 0 ? "flat tex" : q == 1 ? "gouraud tex" : "untextured",
                   g_var_px[8 + q * 4], g_var_px[9 + q * 4], g_var_px[10 + q * 4], g_var_px[11 + q * 4], g_var_px[20 + q * 4], g_var_px[21 + q * 4], g_var_px[22 + q * 4], g_var_px[23 + q * 4], 10);
        memset(g_var_px, 0, sizeof g_var_px);
        rt_log("[bench] gouraud textured px %u: shade change over the span <4 %u, <8 %u, <16 %u; grey %u; 4 bit %u, 8 bit %u%c",
               g_gt_px[0], g_gt_px[1], g_gt_px[2], g_gt_px[3], g_gt_px[4], g_gt_px[5], g_gt_px[6], 10);
        memset(g_gt_px, 0, 32);
        rt_log("[bench] textured px by texel step: <=1/4 %u, <=1/2 %u, <=1 %u, more %u; by span length: <8 %u, <16 %u, <48 %u, longer %u%c",
               g_mag_px[0], g_mag_px[1], g_mag_px[2], g_mag_px[3], g_mag_px[4], g_mag_px[5], g_mag_px[6], g_mag_px[7], 10);
        memset(g_mag_px, 0, 32);
        static const char *const nm[] = { "untextured", "tex gouraud", "tex gouraud semi", "tex row", "tex row semi", "tex affine", "tex affine semi", "tex gouraud flat-pal" };
        rt_log("[bench] %u triangles (%u not by the fast path, %u masked or 16 bit), %u rects (%u px, %u slow)\n", g_gst[0], g_gst[7], g_gst[6], g_gst[2], g_gst[3], g_gst[4]);
        for (int i = 0; i < 8; i++) if (g_path_spans[i]) rt_log("[bench]   %-20s %7u px in %5u spans\n", nm[i], g_path_px[i], g_path_spans[i]);
    }
#endif
    free(w);
    return 1;
}

void gpu_write_gp0(u32 w)
{
    cap_word(0, w);
#ifdef RT_HWPROF
    u32 prof_was = g_hwprof_rt; g_hwprof_rt = 3;
#endif
    if (s_threaded) push(Q_GP0, w);
    gpus_write_gp0(w);
#ifdef RT_HWPROF
    g_hwprof_rt = prof_was;
#endif
}

void gpu_write_gp0_packet(const u32 *p, u32 n)
{
    if (s_cap_state) { for (u32 i = 0; i < n; i++) gpu_write_gp0(p[i]); return; }
#ifdef RT_HWPROF
    u32 prof_was = g_hwprof_rt; g_hwprof_rt = 3;
#endif
    if (s_threaded) push_words(p, n);
    gpus_write_gp0_packet(p, n);
#ifdef RT_HWPROF
    g_hwprof_rt = prof_was;
#endif
}

/* an ordering table is about to be sent / has been sent: its primitives can be
   drawn together (see defer_flush in gpu_core.inc) */
void gpu_list(int on)
{
#ifndef __3DS__
    static int off = -1;   /* RT_NO_DEFER: draw in order, to compare */
    if (off < 0) off = getenv("RT_NO_DEFER") != NULL;
    if (off) return;
#endif
    if (s_threaded) push(Q_LIST, (u32)on);
    gpus_list(on);
}

/* DMA to GP0: image data goes straight to VRAM in row segments */
void gpu_write_gp0_block(const u32 *src, u32 n)
{
    while (n) {
        u32 k = s_cap_state ? 0 : gpus_load_block(src, n);
        if (k) {
            if (s_threaded) push_load(src, k);
            src += k;
            n -= k;
            continue;
        }
        gpu_write_gp0(*src++);
        n--;
    }
}

void gpu_write_gp1(u32 w)
{
    if ((w >> 24) == 0x05u) {
        /* display start: a different buffer means the game finished a frame */
        static u32 last = 0xFFFFFFFFu;
        if (w != last) { last = w; cap_flip(); rt_display_flip(); }
    }
    if (s_threaded) push(Q_GP1, w);
    gpus_write_gp1(w);
}

/* called on the game thread when a finished image is to be shown: with the
   worker it goes in the queue behind the commands that draw it */
void gpu_present(void)
{
#ifdef RT_HWSTAT
    { void gpus_hwstat_report(u32 frame); static u32 n; if (++n % 30 == 0) gpus_hwstat_report(g_frame_count); }
#endif
    GpuDisplay d;
    gpus_get_display(&d);
#ifdef __3DS__
    if (s_threaded && hw_wants_main_thread()) {
        /* see hw_present: the game thread takes over the drawing */
        gpu_front_sync();
        s_threaded = 0;
        gpuw_set_role(0, 1);
        gpus_set_role(1, 0);
        rt_log("[gpu] 3DS GPU driven from the game thread%c", 10);
    }
#endif
    if (s_threaded) {
        u64 t0 = host_ticks_us();
        while (s_presents_queued - s_presents_done >= 3) host_yield();
        g_prof[PROF_SYNC] += host_ticks_us() - t0;
        u32 n = s_presents_queued;
        s_disp_ring[n & 3] = d;
        s_presents_queued = n + 1;
        push(Q_PRESENT, n);
#ifndef __3DS__
        if (getenv("RT_PIPE_SYNC")) gpu_front_sync();   /* tests: same images as without the thread */
#endif
        return;
    }
    hw_switch();
    host_present(&d);
}

/* images the worker still has to finish */
#ifdef RT_HWPROF
volatile u32 g_wprof;
#endif
int gpu_threaded(void) { return s_threaded; }
int gpu_backlog(void) { return s_threaded ? (int)(s_presents_queued - s_presents_done) : 0; }

#ifdef RT_GPU_STATS
u32 g_gst[8];
u32 g_tri_kind[64];
u32 g_path_px[8], g_path_spans[8], g_mag_px[8], g_gt_px[8], g_var_px[32];
#endif

static int s_skip;

void gpu_set_skip(int skip)
{
    if (skip == s_skip) return;
    s_skip = skip;
    gpus_set_skip(skip);
    if (s_threaded) push(Q_SKIP, (u32)skip);
}

int gpu_skipping(void) { return s_skip; }
