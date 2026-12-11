/* Nintendo 3DS host (old 3DS compatible): libctru, software framebuffer, NDSP audio */
#include "rt.h"
#include "hw3ds.h"
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>

int rt_main(const char *cue_path);

/* framebuffers, audio buffers and what the GPU reads (textures, vertices, commands)
   live in linear memory; the rest is left to the regular heap */
u32 __ctru_linear_heap_size = 16 * 1024 * 1024;
/* Left to itself the heap takes every page that remains, and then the system
   has none for what a new thread needs: the audio and disc threads were
   refused. The program uses about 10 MB of heap (8 are the game's stack). */
u32 __ctru_heap_size = 24 * 1024 * 1024;

#define DATA_DIR "sdmc:/3ds/mr2"
#define CUE_NAME "Monster Rancher 2.cue"

static LightLock s_spu_lock;
static volatile int s_audio_run;
static Thread s_audio_thread;
static int s_show_fps = 0;
static u64 s_fps_t0;
#ifdef RT_HWPROF
static void hwprof_report(void);
#endif
static int s_fps_frames, s_fps, s_game_fps;
static PrintConsole s_con;
static volatile u32 s_pump_fills, s_thread_fills;

const char *host_data_dir(void) { return DATA_DIR; }

u64 host_ticks_us(void) { return svcGetSystemTick() / CPU_TICKS_PER_USEC; }
/* bench mode (<data>/bench.txt exists): no frameskip and no 60 Hz pacing, so the
   fps counter shows raw throughput */
static int s_bench;
void host_sleep_us(u32 us) { if (!s_bench) svcSleepThread((s64)us * 1000); }
int host_running(void)
{
    aptHandleSleep();
    /* fast-forward never waits, and the system's thread that hears the HOME
       button has a lower priority than the game's: let it in now and then */
    if (g_fast_forward) { static u32 n; if ((++n & 7) == 0) svcSleepThread(200000); }
    if (aptShouldJumpToHome()) {
        /* the HOME menu lives on the second core: finish the pending drawing
           and give the core back while the game is suspended */
        gpu_front_sync();
        hw_idle();      /* no image half sent to the GPU while suspended */
        APT_SetAppCpuTimeLimit(5);
        aptJumpToHomeMenu();
        if (!aptShouldClose()) APT_SetAppCpuTimeLimit(80);
    }
    return !aptShouldClose();
}
void spu_lock(void)
{
    if (LightLock_TryLock(&s_spu_lock) == 0) return;
    u64 t = host_ticks_us();
    __sync_fetch_and_add(&g_spu_waiters, 1);
    LightLock_Lock(&s_spu_lock);
    __sync_fetch_and_sub(&g_spu_waiters, 1);
    g_prof[PROF_SPU_WAIT] += host_ticks_us() - t;
}
void spu_unlock(void) { LightLock_Unlock(&s_spu_lock); }

static u32 host_calib(void);
extern u32 g_gate_log[4];

/* ---------------- video ---------------- */
#include "present_fast.inc"

int host_thread_start(void (*fn)(void *), void *arg, int core)
{
    Thread t = threadCreate(fn, arg, 64 * 1024, 0x28, core, true);
    rt_log("[host] thread on core %d: %s\n", core, t ? "ok" : "failed");
    if (!t && core != 0) t = threadCreate(fn, arg, 64 * 1024, 0x31, 0, true);
    return t != NULL;
}

void host_yield(void) { svcSleepThread(100000); }

int host_test_flag(const char *name)
{
    char p[128];
    snprintf(p, sizeof p, DATA_DIR "/%s.txt", name);
    FILE *f = fopen(p, "r");
    if (f) fclose(f);
    return f != NULL;
}

void *host_mutex_new(void) { LightLock *l = malloc(sizeof *l); LightLock_Init(l); return l; }
void host_mutex_lock(void *m) { LightLock_Lock(m); }
void host_mutex_unlock(void *m) { LightLock_Unlock(m); }
void *host_event_new(void) { LightEvent *e = malloc(sizeof *e); LightEvent_Init(e, RESET_ONESHOT); return e; }
void host_event_signal(void *e) { LightEvent_Signal(e); }
void host_event_wait(void *e) { LightEvent_Wait(e); }

int host_io_thread_start(void (*fn)(void *), void *arg)
{
    /* above the game thread (0x30): it only runs when an SD read completes */
    return threadCreate(fn, arg, 32 * 1024, 0x2C, 0, true) != NULL;
}

static int s_present_strips = 0;   /* 1: strips of 16 rows; on the console rows in pairs already miss once per line, and cost half the instructions (the bench times both) */

/* test aid: <data>/shots.txt saves the top screen every 300 frames (see tools/shot3ds.py) */
static void take_shot(const u16 *fb)
{
    static int shots = -1;
    static u32 shot_n;
    if (shots < 0) shots = host_test_flag("shots");
    if (shots && (++shot_n % 150) == 0 && shot_n / 150 <= 48) {
        char sp[300];
        snprintf(sp, sizeof sp, DATA_DIR "/shot%02u.raw", (unsigned)(shot_n / 150));
        FILE *sf = fopen(sp, "wb");
        if (sf) { fwrite(fb, 1, 400 * 240 * 2, sf); fclose(sf); }
    }
}

void host_present(const struct GpuDisplay *dp)
{
    GpuDisplay d = *dp;
    u16 *fb = (u16 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    int w = d.w, h = d.h;
    if (g_gpu_hw) {
        /* drawn by the GPU; films (24-bit display) are still shown from VRAM */
        if (!d.rgb24) {
            take_shot(fb);      /* the buffer about to be replaced: two images old */
            if (hw_present(&d)) goto shown;
        }
        hw_idle();
    }
    if (w <= 0 || h <= 0 || !d.enabled) {
        memset(fb, 0, 400 * 240 * 2);
    } else {
        int ystep = 1;
        if (h > 240) { ystep = 2; h /= 2; }
        if (h > 240) h = 240;
        int outw = g_wide ? 400 : w <= 400 ? w : 400;
        int x0 = (400 - outw) / 2, y0 = (240 - h) / 2;
        /* source x for each output column (16.16) */
        u32 sx_step = (u32)(((u64)w << 16) / outw);
        static int last_w = -1, last_h = -1;
        static int clear_frames;
        if (last_w != outw || last_h != h) { clear_frames = 2; last_w = outw; last_h = h; }
        if (clear_frames > 0) { memset(fb, 0, 400 * 240 * 2); clear_frames--; }   /* both buffers */
        static u16 sxtab[400];
        static int sx_w = -1, sx_outw = -1;
        if (sx_w != w || sx_outw != outw) {
            for (int ox = 0; ox < outw; ox++) sxtab[ox] = (u16)((ox * sx_step) >> 16);
            sx_w = w;
            sx_outw = outw;
        }
        int oy = 0;
        /* fastest path: strips of 16 rows (see present_strip16) */
        if (s_present_strips && !d.rgb24 && ystep == 1 && outw == w && d.x + w <= VRAM_W && !((d.x | w) & 1) && !(y0 & 1) && !((uintptr_t)fb & 3)) {
            for (; oy + 16 <= h; oy += 16)
                present_strip16(fb + x0 * 240 + (239 - y0 - oy - 15), g_vram, d.x, d.y + oy, w);
        }
        /* fast path: pairs of rows, when the pair lands 32-bit aligned */
        if (!d.rgb24 && d.x + w <= VRAM_W && !(y0 & 1)) {
            const u16 *sxt = outw == w ? NULL : sxtab;
            for (; oy + 1 < h; oy += 2) {
                int sy0 = (d.y + oy * ystep) & (VRAM_H - 1), sy1 = (d.y + (oy + 1) * ystep) & (VRAM_H - 1);
                u32 *dst = (u32 *)(fb + x0 * 240 + (239 - y0 - oy - 1));
                present_rows2(dst, g_vram + sy0 * VRAM_W + d.x, g_vram + sy1 * VRAM_W + d.x, outw, sxt);
            }
        }
        for (; oy < h; oy++) {
            /* framebuffer is column major: pixel (x, y) at x * 240 + 239 - y */
            u16 *col = fb + x0 * 240 + (239 - y0 - oy);
            int sy = (d.y + oy * ystep) & (VRAM_H - 1);
            if (d.rgb24) {
                const u8 *row = (const u8 *)(g_vram + sy * VRAM_W);
                for (int ox = 0; ox < outw; ox++) {
                    int o = d.x * 2 + sxtab[ox] * 3;
                    u8 r = row[o & 2047], g = row[(o + 1) & 2047], b = row[(o + 2) & 2047];
                    col[ox * 240] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                }
            } else if (d.x + w <= VRAM_W) {
                const u16 *row = g_vram + sy * VRAM_W + d.x;
                if (outw == w)
                    for (int ox = 0; ox < outw; ox++) col[ox * 240] = conv1(row[ox]);
                else
                    for (int ox = 0; ox < outw; ox++) col[ox * 240] = conv1(row[sxtab[ox]]);
            } else {
                const u16 *row = g_vram + sy * VRAM_W;
                for (int ox = 0; ox < outw; ox++) col[ox * 240] = conv1(row[(d.x + sxtab[ox]) & (VRAM_W - 1)]);
            }
        }
    }
    take_shot(fb);
    /* the flush as a system call on this core: gfxFlushBuffers asks the GSP
       service, and from the second core that request waits for the system's
       share of the time slice (some 20 ms per image) */
    {
        u64 tf = host_ticks_us();
        if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)fb, 400 * 240 * 2))) gfxFlushBuffers();
        g_prof[PROF_SYNC] += host_ticks_us() - tf;
    }
    gfxSwapBuffers();

shown:
    s_fps_frames++;
    u64 now = host_ticks_us();
    if (now - s_fps_t0 >= 1000000) {
        s_fps = s_fps_frames;
        s_fps_frames = 0;
        s_fps_t0 = now;
        static u32 last_fc;
        s_game_fps = (int)(g_frame_count - last_fc);
        last_fc = g_frame_count;
        gfxFlushBuffers();   /* once a second, for the text on the bottom screen */
        static int sec;
        if (++sec % 5 == 0) {
#ifdef RT_HWPROF
            hwprof_report();
#endif
#ifndef RT_RELEASE
            /* measurements for the log: the build to play (make EXTRA=-DRT_RELEASE)
               leaves them out, the plain loop alone stops the game 10 ms */
            rt_log("[cal] plain loop in the game: %u us\n", (unsigned)host_calib());
            rt_log("[music] ticks at normal speed %u; in fast-forward run %u, left out %u; one every %u us; fast-forward %d, music held %d\n", (unsigned)g_gate_log[0], (unsigned)g_gate_log[1], (unsigned)g_gate_log[2], (unsigned)g_gate_log[3], g_fast_forward, g_ff_music);
            g_gate_log[0] = g_gate_log[1] = g_gate_log[2] = 0;
            rt_log("[frame] worst %u.%u ms, %u frames over 20 ms\n", g_worst_frame_us / 1000, g_worst_frame_us / 100 % 10, g_late_frames);
            g_worst_frame_us = g_late_frames = 0;
            {
                u32 peak, fast, dropped, starved;
                if (xa_report(&peak, &fast, &dropped, &starved))
                    rt_log("[xa] up to %u ms waiting, %u samples played fast, %u dropped, %u missing\n", (unsigned)peak, (unsigned)fast, (unsigned)dropped, (unsigned)starved);
            }
            rt_log("[fps] %d game %d  gpu %llu present %llu idle %llu spuwait %llu cd %llu mdec %llu spumix %llu worker %llu sync %llu tick %llu intr %llu (ms/s)\n", s_fps, s_game_fps,
                   g_prof[PROF_GPU] / 5000, g_prof[PROF_PRESENT] / 5000, g_prof[PROF_IDLE] / 5000,
                   g_prof[PROF_SPU_WAIT] / 5000, g_prof[PROF_CD] / 5000, g_prof[PROF_MDEC] / 5000, g_prof[PROF_SPU_MIX] / 5000, g_prof[PROF_WORKER] / 5000, g_prof[PROF_SYNC] / 5000, g_prof[PROF_TICK] / 5000, g_prof[PROF_INTR] / 5000);
#ifdef RT_GPU_PROF
            rt_log("      gpu detail: tri %llu (setup %llu) rect %llu fill %llu (ms/s) tris/s %u spans/s %u\n", g_prof[PROF_G_TRI] / 5000,
                   g_prof[PROF_G_SETUP] / 5000, g_prof[PROF_G_RECT] / 5000, g_prof[PROF_G_FILL] / 5000, g_tri_calls / 5, g_tri_spans / 5);
            g_tri_calls = g_tri_spans = 0;
#endif
            if (s_pump_fills) rt_log("[audio] buffers mixed by the worker %u, by the audio thread %u%c", (unsigned)s_pump_fills, (unsigned)s_thread_fills, 10);
            s_pump_fills = s_thread_fills = 0;
#endif
            memset(g_prof, 0, sizeof g_prof);
        }
    }
}

/* ---------------- input ---------------- */
/* measurement: a loop of 400 000 turns that touches no memory. It takes the
   same wherever it runs unless the thread is not given the processor. */
static u32 host_calib(void)
{
    volatile u32 seed = 12345;
    u32 x = seed;
    u64 t0 = host_ticks_us();
    for (u32 i = 0; i < 400000u; i++) x = x * 1664525u + 1013904223u + (x >> 7);
    u64 t1 = host_ticks_us();
    seed = x;
    return (u32)(t1 - t0);
}

/* optional test script: <data>/autoinput.txt with "frame:hexmask" pairs (PSX buttons, active high) */
typedef struct { u32 frame; u16 mask; } AutoEv;
static AutoEv s_auto[8192];
static u32 s_auto_ff;      /* test aid: an event with bit 16 set turns fast-forward on from that frame */
static int s_auto_n = -1;
static u32 s_input_frame;

static void load_auto(void)
{
    s_auto_n = 0;
    FILE *b = fopen(DATA_DIR "/bench.txt", "r");
    if (b) { fclose(b); s_bench = 1; g_frameskip_max = 0; rt_log("[host] bench mode\n"); }
    /* test aids for scripted runs (see rt.h) */
    if ((b = fopen(DATA_DIR "/wide.txt", "r"))) { fclose(b); g_wide = 1; }      /* left by the panel (ui.c) */
    if ((b = fopen(DATA_DIR "/vclock.txt", "r"))) { fclose(b); g_test_vclock = 1; rt_log("[host] frame-paced streaming\n"); }
    FILE *f = fopen(DATA_DIR "/autoinput.txt", "r");
    if (!f) return;
    unsigned fr, m;
    while (s_auto_n < 8192 && fscanf(f, " %u:%x ,", &fr, &m) == 2) { s_auto[s_auto_n].frame = fr; s_auto[s_auto_n].mask = (u16)m; if (m & 0x10000u) s_auto_ff = fr; s_auto_n++; }
    fclose(f);
    rt_log("[input] autoinput: %d events\n", s_auto_n);
}

/* the panel to the bottom screen, which is 320 columns of 240 */
static void show_panel(void)
{
    u16 *fb = (u16 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    for (int y = 0; y < UI_H; y++) {
        const u16 *src = g_ui_fb + y * UI_W;
        u16 *dst = fb + (UI_H - 1 - y);
        for (int x = 0; x < UI_W; x++) dst[x * UI_H] = src[x];
    }
    if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)fb, UI_W * UI_H * 2))) gfxFlushBuffers();
    /* test aid: with <data>/shots.txt the bottom screen as it was written goes to panel.raw */
    static int shots = -1;
    if (shots < 0) shots = host_test_flag("shots");
    if (shots) {
        FILE *f = fopen(DATA_DIR "/panel.raw", "wb");
        if (f) { fwrite(fb, 2, UI_W * UI_H, f); fclose(f); }
    }
}

void host_poll_input(void)
{
    if (s_auto_n < 0) load_auto();
    s_input_frame++;
    hidScanInput();
    u32 k = hidKeysHeld();
    u16 m = 0;
    if (k & KEY_SELECT) m |= 1 << 0;
    if (k & KEY_START) m |= 1 << 3;
    if (k & KEY_UP) m |= 1 << 4;
    if (k & KEY_RIGHT) m |= 1 << 5;
    if (k & KEY_DOWN) m |= 1 << 6;
    if (k & KEY_LEFT) m |= 1 << 7;
    if (k & KEY_L) m |= 1 << 10;      /* L1 */
    if (k & KEY_R) m |= 1 << 11;      /* R1 */
    if (k & KEY_X) m |= 1 << 12;      /* triangle */
    if (k & KEY_A) m |= 1 << 13;      /* circle */
    if (k & KEY_B) m |= 1 << 14;      /* cross */
    if (k & KEY_Y) m |= 1 << 15;      /* square */
    if (k & KEY_ZL) m |= 1 << 8;
    if (k & KEY_ZR) m |= 1 << 9;
    for (int i = 0; i < s_auto_n; i++) if (s_auto[i].frame <= g_frame_count) { if (i + 1 == s_auto_n || s_auto[i + 1].frame > g_frame_count) m |= s_auto[i].mask; }
    u32 down = hidKeysDown();
    if ((k & KEY_SELECT) && (down & KEY_START)) s_show_fps = !s_show_fps;
    if ((k & KEY_SELECT) && (down & KEY_X)) g_gpu_hw_req = !g_gpu_hw_req;
    if ((k & KEY_SELECT) && (down & KEY_Y)) g_gpu_half = g_gpu_half == 2 ? 1 : g_gpu_half == 1 ? 0 : 2;
    /* fast-forward: its button on the panel or SELECT+R; SELECT+L changes the speed */
    if (s_auto_ff && g_frame_count >= s_auto_ff) { s_auto_ff = 0; g_fast_forward = 1; }
    if ((k & KEY_SELECT) && (down & KEY_R)) { g_fast_forward = !g_fast_forward; g_ff_music = 0; }
    if ((k & KEY_SELECT) && (down & KEY_L)) { g_ff_draw_every = g_ff_draw_every >= 8 ? 2 : g_ff_draw_every * 2; g_fast_forward = 1; }
    if (k & KEY_SELECT) m &= (u16)~((1 << 10) | (1 << 11) | (1 << 3) | (1 << 15) | (1 << 12));   /* combos are not game input */

    /* the touch-screen panel */
    {
        touchPosition tp;
        hidTouchRead(&tp);
        ui_touch((k & KEY_TOUCH) != 0, tp.px, tp.py);
        m |= ui_pad(m);
        u32 act = ui_actions();
        if (act & UI_ACT_DRAW) g_gpu_hw_req = !g_gpu_hw_req;
        if (act & UI_ACT_FPS) s_show_fps = !s_show_fps;
        ui_host_state(g_gpu_hw_req, s_show_fps, s_fps, s_game_fps);
        if (ui_render()) show_panel();
    }
    g_pad_state = (u16)~m;
}

/* ---------------- audio ---------------- */
#define AUD_FRAMES 512    /* 23 ms at 22050 Hz */
#define AUD_BUFS 4
static ndspWaveBuf s_wb[AUD_BUFS];
static s16 *s_abuf;

static LightLock s_mix_lock;
static volatile int s_audio_cpu = -1;

/* mixes into the buffers the DSP has finished with, when at least min_free of
   them are waiting; returns how many it filled */
static int audio_fill(int min_free)
{
    int nfree = 0, filled = 0;
    for (int i = 0; i < AUD_BUFS; i++) nfree += s_wb[i].status == NDSP_WBUF_DONE || s_wb[i].status == NDSP_WBUF_FREE;
    if (nfree < min_free || LightLock_TryLock(&s_mix_lock)) return 0;
    for (int i = 0; i < AUD_BUFS; i++) {
        if (s_wb[i].status == NDSP_WBUF_DONE || s_wb[i].status == NDSP_WBUF_FREE) {
            u64 t0 = host_ticks_us();
            spu_mix(s_wb[i].data_pcm16, AUD_FRAMES);
            g_prof[PROF_SPU_MIX] += host_ticks_us() - t0;
            /* as a system call: asking the DSP service from the second core
               would wait for the system's share of it */
            if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)s_wb[i].data_pcm16, AUD_FRAMES * 4)))
                DSP_FlushDataCache(s_wb[i].data_pcm16, AUD_FRAMES * 4);
            ndspChnWaveBufAdd(0, &s_wb[i]);
            filled++;
        }
    }
    LightLock_Unlock(&s_mix_lock);
    return filled;
}

/* called by the GPU worker between pieces of work: when the audio thread could
   not be put on the second core, the worker (which is there) does the mixing */
void host_audio_pump(void)
{
    if (s_audio_run && s_audio_cpu == 0) s_pump_fills += (u32)audio_fill(1);
}

static void audio_thread(void *arg)
{
    (void)arg;
    s_audio_cpu = svcGetProcessorID() == 1;
    rt_log("[host] audio thread running on cpu %d\n", (int)s_audio_cpu);
    while (s_audio_run) {
        /* on the game's core it only steps in when the worker falls behind
           (three of the four buffers waiting), or when there is no worker */
        int filled = audio_fill(s_audio_cpu == 0 && gpu_threaded() ? 3 : 1);
        s_thread_fills += (u32)filled;
        if (!filled) svcSleepThread(2000000);
    }
}

void host_audio_init(void)
{
    LightLock_Init(&s_spu_lock);
    LightLock_Init(&s_mix_lock);
    rt_log("[host] audio init\n");
    Result nr = ndspInit();
    rt_log("[host] ndspInit %08lX\n", (unsigned long)nr);
    if (R_FAILED(nr)) { printf("ndsp unavailable (dspfirm.cdc missing?), no sound\n"); return; }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    g_spu_half = 1;               /* the mixer is the biggest cost in battles */
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, 22050.0f);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12] = { 1.0f, 1.0f };
    ndspChnSetMix(0, mix);
    s_abuf = linearAlloc(AUD_FRAMES * 4 * AUD_BUFS);
    rt_log("[host] audio buffers %p, linear free %lu\n", (void *)s_abuf, (unsigned long)linearSpaceFree());
    if (!s_abuf) { printf("no memory for audio, no sound\n"); return; }
    memset(s_abuf, 0, AUD_FRAMES * 4 * AUD_BUFS);
    memset(s_wb, 0, sizeof s_wb);
    for (int i = 0; i < AUD_BUFS; i++) {
        s_wb[i].data_pcm16 = s_abuf + i * AUD_FRAMES * 2;
        s_wb[i].nsamples = AUD_FRAMES;
        s_wb[i].status = NDSP_WBUF_FREE;
    }
    s_audio_run = 1;
    /* on the second core when the system lets it (the mixer is a tenth of the
       game's core in a battle), above the GPU worker (0x28) so the sound never
       waits for a picture; the system has refused 0x18 there */
    static const u8 prio[] = { 0x18, 0x20, 0x27 };
    int got = -1;
    if (!host_test_flag("audio0"))
        for (int i = 0; i < 3 && !s_audio_thread; i++) {
            s_audio_thread = threadCreate(audio_thread, NULL, 32 * 1024, prio[i], 1, true);
            if (s_audio_thread) got = prio[i];
        }
    if (!s_audio_thread) s_audio_thread = threadCreate(audio_thread, NULL, 32 * 1024, 0x18, 0, true);
    if (got >= 0) rt_log("[host] audio thread created for the second core, priority 0x%x\n", got);
    else rt_log("[host] audio thread %s on the game's core\n", s_audio_thread ? "created" : "failed");
    if (!s_audio_thread) s_audio_cpu = 0;       /* host_audio_pump mixes everything then */
}

/* ---------------- misc ---------------- */
void host_init(void) {}
void host_shutdown(void) {}

void rt_fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    s_audio_run = 0;
    rt_log("[FATAL] %s\n", buf);
    consoleClear();     /* over the panel */
    printf("\n\x1b[31mERROR:\x1b[0m %s\n\nPress START to exit.\n", buf);
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
    ndspExit();
    gfxExit();
    exit(1);
}

static char s_cue[300];

#ifdef RT_HWPROF
#define HP_N 4096
static struct { u32 pc, n; } s_hp[HP_N];
static u32 s_hp_rt[8], s_hp_total, s_hp_w[16];
static volatile int s_hp_reset;

static void hwprof_thread(void *arg)
{
    (void)arg;
    for (;;) {
        svcSleepThread(1000000);
        if (s_hp_reset) { memset(s_hp, 0, sizeof s_hp); memset(s_hp_rt, 0, sizeof s_hp_rt); memset(s_hp_w, 0, sizeof s_hp_w); s_hp_total = 0; s_hp_reset = 0; }
        u32 rt = g_hwprof_rt, pc = g_hwprof_pc;
        s_hp_total++;
        s_hp_w[g_wprof & 15]++;
        if (rt) { s_hp_rt[rt & 7]++; continue; }
        u32 h = (pc >> 2) * 2654435761u >> 20;
        for (int k = 0; k < HP_N; k++, h = (h + 1) & (HP_N - 1)) {
            if (s_hp[h].pc == pc || !s_hp[h].n) { s_hp[h].pc = pc; s_hp[h].n++; break; }
        }
    }
}

static void hwprof_report(void)
{
    /* started late: the drawing and audio threads take their place on the
       second core first */
    static int started;
    if (!started) {
        started = 1;
        /* on the game's core, above it: the drawing core stays as it is in a normal run */
        Thread t = threadCreate(hwprof_thread, NULL, 8 * 1024, 0x18, 0, true);
        rt_log("[prof] sampler: %s\n", t ? "yes" : "no");
        return;
    }
    static char line[1200];
    int o = snprintf(line, sizeof line, "[prof] %lu samples: gte %lu tick %lu gpu %lu intr %lu |", (unsigned long)s_hp_total,
                     (unsigned long)s_hp_rt[1], (unsigned long)s_hp_rt[2], (unsigned long)s_hp_rt[3], (unsigned long)s_hp_rt[4]);
    for (int r = 0; r < 40; r++) {
        int best = -1;
        for (int k = 0; k < HP_N; k++) if (s_hp[k].n && (best < 0 || s_hp[k].n > s_hp[best].n)) best = k;
        if (best < 0 || s_hp[best].n < 5) break;
        o += snprintf(line + o, sizeof line - (size_t)o, " %08lX:%lu", (unsigned long)s_hp[best].pc, (unsigned long)s_hp[best].n);
        s_hp[best].n = 0;
    }
    rt_log("%s\n", line);
    rt_log("[wprof] idle %lu queue %lu classify %lu cover %lu covertri %lu dispatch %lu poly %lu trisetup %lu spans %lu rect %lu fill %lu copy %lu load %lu slowtri %lu present %lu\n",
           (unsigned long)s_hp_w[0], (unsigned long)s_hp_w[1], (unsigned long)s_hp_w[2], (unsigned long)s_hp_w[3], (unsigned long)s_hp_w[13], (unsigned long)s_hp_w[4],
           (unsigned long)s_hp_w[5], (unsigned long)s_hp_w[7], (unsigned long)s_hp_w[6], (unsigned long)s_hp_w[8], (unsigned long)s_hp_w[9], (unsigned long)s_hp_w[10],
           (unsigned long)s_hp_w[11], (unsigned long)s_hp_w[12], (unsigned long)s_hp_w[14]);
    s_hp_reset = 1;
}
#endif

static void game_thread(void *arg)
{
    (void)arg;
    rt_main(s_cue);
}

int main(void)
{
    g_present_dups = 0;           /* the top screen keeps the last image */
    g_gpu_half = 2;               /* SELECT+Y steps through the texture detail levels */
    Result cpu_res = APT_SetAppCpuTimeLimit(80);   /* let the GPU worker and audio use the second core */
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    gfxSetDoubleBuffering(GFX_TOP, true);
    gfxSetDoubleBuffering(GFX_BOTTOM, false);    /* the text shows without swapping that screen */
    consoleInit(GFX_BOTTOM, &s_con);
#ifndef RT_GPUBENCH
    g_gpu_hw_req = !host_test_flag("sw");        /* <data>/sw.txt: start with the software rasterizer */
#endif
    mkdir("sdmc:/3ds", 0777);
    mkdir(DATA_DIR, 0777);
    printf("Monster Rancher 2 - 3DS\n\nLoading...\n");

    snprintf(s_cue, sizeof s_cue, "%s/%s", DATA_DIR, CUE_NAME);
    FILE *f = fopen(s_cue, "r");
    if (!f) rt_fatal("Disc not found. Copy the .cue and .bin to\n%s/\n(expected: %s)", DATA_DIR, CUE_NAME);
    fclose(f);

#ifdef RT_GPUBENCH
    {
        /* hardware benchmark: memory and CPU probes, then the captured frames
           replayed on one core and split over both, and leave */
        static const char *const cap[] = { "gpucap_ranch.bin", "gpucap_battle.bin", "gpucap_panel.bin" };
        static u8 small[8192];
        u8 *big = (u8 *)g_vram;                 /* 1 MB */
        u32 x = 12345, sum = 0;
        u64 t0 = host_ticks_us();
        for (u32 i = 0; i < 4000000; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; sum += x; }
        rt_log("[probe] 4M xorshift rounds: %u us (%08lX)\n", (u32)(host_ticks_us() - t0), (unsigned long)sum);
        t0 = host_ticks_us();
        for (int i = 0; i < 8; i++) memset(big, i, 1 << 20);
        rt_log("[probe] memset 8 MB: %u us\n", (u32)(host_ticks_us() - t0));
        static u8 dst[1 << 20];
        t0 = host_ticks_us();
        for (int i = 0; i < 8; i++) memcpy(dst, big, 1 << 20);
        rt_log("[probe] memcpy 8 MB: %u us\n", (u32)(host_ticks_us() - t0));
        t0 = host_ticks_us();
        for (int i = 0; i < 4; i++) for (u32 j = 0; j < (1 << 19); j++) sum += g_vram[j];
        rt_log("[probe] read 2M u16 in sequence over 1 MB: %u us\n", (u32)(host_ticks_us() - t0));
        t0 = host_ticks_us();
        for (u32 i = 0; i < 2000000; i++) { x = x * 1664525u + 1013904223u; sum += small[x >> 19]; }
        rt_log("[probe] read 2M bytes at random in 8 KB: %u us\n", (u32)(host_ticks_us() - t0));
        t0 = host_ticks_us();
        for (u32 i = 0; i < 2000000; i++) { x = x * 1664525u + 1013904223u; sum += big[(x >> 15) & 0x1FFFF]; }
        rt_log("[probe] read 2M bytes at random in 128 KB: %u us\n", (u32)(host_ticks_us() - t0));
        t0 = host_ticks_us();
        for (u32 i = 0; i < 2000000; i++) { x = x * 1664525u + 1013904223u; sum += big[x >> 12]; }
        rt_log("[probe] read 2M bytes at random in 1 MB: %u us\n", (u32)(host_ticks_us() - t0));
        t0 = host_ticks_us();
        for (u32 i = 0; i < 2000000; i++) { x = x * 1664525u + 1013904223u; big[x >> 12] = (u8)x; }
        rt_log("[probe] write 2M bytes at random in 1 MB: %u us (%08lX)\n", (u32)(host_ticks_us() - t0), (unsigned long)sum);
        {
            /* the top screen as the presenter writes it: columns of 240, 320 of them */
            u16 *fb = (u16 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
            t0 = host_ticks_us();
            for (int r = 0; r < 10; r++)
                for (int y = 0; y < 240; y++)
                    for (int c = 0; c < 320; c++) fb[(40 + c) * 240 + 239 - y] = g_vram[y * 1024 + c];
            rt_log("[probe] 10 screens row by row: %u us\n", (u32)(host_ticks_us() - t0));
            t0 = host_ticks_us();
            for (int r = 0; r < 10; r++)
                for (int c = 0; c < 320; c++)
                    for (int y = 0; y < 240; y++) fb[(40 + c) * 240 + 239 - y] = g_vram[y * 1024 + c];
            rt_log("[probe] 10 screens column by column: %u us\n", (u32)(host_ticks_us() - t0));
        }
        {
            /* the presenter itself, as the game uses it */
            GpuDisplay d = { 0 };
            d.w = 320; d.h = 240; d.enabled = 1;
            for (int v = 1; v >= 0; v--) {
                s_present_strips = v;
                t0 = host_ticks_us();
                for (int r = 0; r < 10; r++) host_present(&d);
                rt_log("[probe] 10 presents, %s: %u us%c", v ? "strips of 16 rows" : "rows in pairs", (u32)(host_ticks_us() - t0), 10);
            }
            s_present_strips = 0;
        }
        for (int mode = 0; mode < 3; mode += 2) {
            if (mode == 0) setenv("RT_NO_GPU_THREAD", "1", 1);
            else unsetenv("RT_NO_GPU_THREAD");
            if (mode) APT_SetAppCpuTimeLimit(mode == 1 ? 30 : 80);
            rt_log("[bench] mode: %s\n", mode == 0 ? "one core" : mode == 1 ? "two cores, limit 30" : "two cores, limit 80");
            gpu_init();   /* the second time it starts the worker */
            for (int i = 0; i < 3; i++) {
                char p[300];
                snprintf(p, sizeof p, DATA_DIR "/%s", cap[i]);
                rt_log("[bench] %s\n", cap[i]);
                if (gpu_bench(p, 8)) { GpuDisplay d = { 0 }; d.w = 320; d.h = 240; d.enabled = 1; host_present(&d); gfxSwapBuffers(); }
            }
        }
        rt_log("[bench] end\n");
        printf("\nbench done\n");
        svcSleepThread(2000000000LL);
        gfxExit();
        return 0;
    }
#endif
#if !defined(RT_HWPROF) && !defined(RT_GPUBENCH)
    {
        /* a New console: 804 MHz and its L2 cache. The package asks for them too
           (cia/app.rsf), but that alone left the console at 268 MHz; the test
           packages stay as an old console would be. */
        bool is_new = false;
        APT_CheckNew3DS(&is_new);
        if (is_new) {
            const u32 before = host_calib();
            Result r1 = ptmSysmInit(), r2 = -1;
            if (R_SUCCEEDED(r1)) { r2 = PTMSYSM_ConfigureNew3DSCPU(3); ptmSysmExit(); }
            rt_log("[host] New console: speed-up asked (%08lX %08lX), plain loop %u us before\n", (unsigned long)r1, (unsigned long)r2, (unsigned)before);
        }
    }
#endif
    rt_log("[cal] plain loop at start: %u us\n", (unsigned)host_calib());
    rt_log("[host] cpu time limit %08lX, heap %lu, linear free %lu, system free %lu\n", (unsigned long)cpu_res,
           (unsigned long)__ctru_heap_size, (unsigned long)linearSpaceFree(), (unsigned long)osGetMemRegionFree(MEMREGION_APPLICATION));
    s_fps_t0 = host_ticks_us();
    /* the recompiled code nests native calls deeply: give it a big stack */
    Thread t = threadCreate(game_thread, NULL, 8 * 1024 * 1024, 0x30, 0, false);
    if (!t) rt_fatal("could not create game thread");
    threadJoin(t, U64_MAX);
    threadFree(t);
    s_audio_run = 0;
    ndspExit();
    gfxExit();
    return 0;
}
