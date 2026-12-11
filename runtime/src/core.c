#include "rt.h"
#include <stdarg.h>
#include <stdlib.h>

/* Scheduler, interrupt controller, root counters, frame pacing and DMA.
   Time is counted in CPU cycles (33.8688 MHz): the recompiled code charges
   them through CYC/CYCK and rt_tick runs whatever became due. */

Cpu g_cpu;
u16 g_pad_state = 0xFFFF;
u32 g_frame_count;
u64 g_prof[PROF_N];

/* ---------------- scheduler ---------------- */
#define NEVER (~(u64)0)
#define MAX_SLICE 200000

static u64 s_base;          /* cycle count at the start of the current slice */
static s32 s_slice;         /* length of the current slice */
static u64 s_ev[EV_N];

u64 rt_now(void) { return s_base + (u64)(s64)(s_slice - g_cpu.cyc); }

static void reslice(void)
{
    u64 t = rt_now(), next = t + MAX_SLICE;
    for (int i = 0; i < EV_N; i++) if (s_ev[i] < next) next = s_ev[i];
    s_base = t;
    s_slice = next > t ? (s32)(next - t) : 0;
    g_cpu.cyc = s_slice;
}

void ev_schedule(int ev, u32 delay)
{
    s_ev[ev] = rt_now() + delay;
    reslice();
}

void ev_cancel(int ev) { s_ev[ev] = NEVER; }
int ev_pending(int ev) { return s_ev[ev] != NEVER; }

/* make the next CYCK call rt_tick */
void rt_kick(void)
{
    s_base = rt_now();
    s_slice = 0;
    g_cpu.cyc = 0;
}

/* ---------------- interrupt controller ---------------- */
static u32 s_istat, s_imask;

void irq_raise(int n)
{
    s_istat |= 1u << n;
    if (s_istat & s_imask) rt_kick();
}

u32 irq_read_stat(void) { return s_istat; }
u32 irq_read_mask(void) { return s_imask; }
void irq_write_stat(u32 v) { s_istat &= v; }
void irq_write_mask(u32 v) { s_imask = v & 0x7FF; if (s_istat & s_imask) rt_kick(); }

static void timer_event(int t);
static void vblank(void);

static void run_events(void)
{
    for (;;) {
        u64 t = rt_now();
        int fired = 0;
        for (int i = 0; i < EV_N; i++) {
            if (s_ev[i] > t) continue;
            s_ev[i] = NEVER;
            fired = 1;
            switch (i) {
            case EV_VBLANK: vblank(); break;
            case EV_TIMER0: case EV_TIMER1: case EV_TIMER2: timer_event(i - EV_TIMER0); break;
            case EV_CDROM: cdrom_event(0); break;
            case EV_CDREAD: cdrom_event(1); break;
            case EV_SIO: sio_event(); break;
            }
        }
        if (!fired) break;
    }
    reslice();
}


void rt_tick(Cpu *restrict c)
{
    static int depth;
    u64 t0 = depth++ ? 0 : host_ticks_us();
#ifdef RT_HWPROF
    u32 prof_was = g_hwprof_rt; g_hwprof_rt = 2;
#endif
    run_events();
    if ((s_istat & s_imask) && (c->sr & 0x401u) == 0x401u) {
        u64 t1 = host_ticks_us();
#ifdef RT_HWPROF
        g_hwprof_rt = 4;
#endif
        bios_interrupt(c);
        g_prof[PROF_INTR] += host_ticks_us() - t1;
    }
    if (!--depth) g_prof[PROF_TICK] += host_ticks_us() - t0;
#ifdef RT_HWPROF
    g_hwprof_rt = prof_was;
#endif
}
#ifdef RT_HWPROF
volatile u32 g_hwprof_pc, g_hwprof_rt;
#endif

/* nothing to do until something happens: jump to the next event */
void rt_idle(Cpu *restrict c)
{
#ifndef __3DS__
    static int off = -1;        /* test aid: RT_NOIDLE=1 lets wait loops spin */
    if (off < 0) off = getenv("RT_NOIDLE") != NULL;
    if (off) return;
#endif
    u64 t = rt_now(), next = NEVER;
    for (int i = 0; i < EV_N; i++) if (s_ev[i] < next) next = s_ev[i];
    if (next != NEVER && next > t) { s_base = next; s_slice = 0; c->cyc = 0; }
    rt_tick(c);
}

/* a loop that polls up to r[reg] times, cost instructions a turn: take the
   turns that would run before the next event in one step */
void rt_poll(Cpu *restrict c, int reg, int cost)
{
    s32 left = (s32)c->r[reg] - 1, per = cost * CYC_BIAS;
    if (left <= 0 || c->cyc < per) return;
    s32 n = c->cyc / per;
    if (n > left) n = left;
    c->r[reg] -= (u32)n;
    c->cyc -= n * per;
}

void rt_set_sr(Cpu *restrict c, u32 v)
{
    c->sr = v;
    if ((v & 0x401u) == 0x401u && (s_istat & s_imask)) rt_kick();
}

void rt_div(Cpu *restrict c, u32 a, u32 b)
{
    if (b == 0) { c->lo = (s32)a < 0 ? 1u : 0xFFFFFFFFu; c->hi = a; return; }
    if (a == 0x80000000u && b == 0xFFFFFFFFu) { c->lo = 0x80000000u; c->hi = 0; return; }
    c->lo = (u32)((s32)a / (s32)b);
    c->hi = (u32)((s32)a % (s32)b);
}

void rt_divu(Cpu *restrict c, u32 a, u32 b)
{
    if (b == 0) { c->lo = 0xFFFFFFFFu; c->hi = a; return; }
    c->lo = a / b;
    c->hi = a % b;
}

void rt_break(Cpu *restrict c, u32 pc)
{
    static int n;
    if (n++ < 8) rt_log("[cpu] break at 0x%08X (ra=0x%08X)\n", pc, c->r[31]);
}

void rt_badop(Cpu *restrict c, u32 pc)
{
    rt_fatal("invalid instruction %08X at 0x%08X (ra=0x%08X)", RD32(pc), pc, c->r[31]);
}

/* ---------------- root counters ---------------- */
typedef struct {
    u16 mode, target;
    u64 start;          /* cycle at which the counter was zero */
    u32 period;         /* cycles per count */
    int fired;          /* one-shot interrupt already raised */
} Timer;
static Timer s_tm[3];
/* CPU cycles in a frame: 263 lines of 3413 video clocks (NTSC, 59.82 Hz) or
   314 of 3406 (PAL). Not a round 60 Hz on purpose: games run timers at
   multiples of 60 Hz, and with a round frame their interrupts would stay in
   one phase with vblank for ever (libpad then never sees a vblank that
   always arrives inside another handler) */
#define FRAME_CYCLES_NTSC 566204u
#define FRAME_CYCLES_PAL  680823u
static u32 s_frame_cycles = FRAME_CYCLES_NTSC;

static u32 timer_period(int t)
{
    u16 m = s_tm[t].mode;
    switch (t) {
    case 0: return (m & 0x100u) ? 5 : 1;                        /* dot clock, about */
    case 1: return (m & 0x100u) ? s_frame_cycles / (gpu_is_pal() ? 314 : 263) : 1;   /* hblank */
    default: return (m & 0x200u) ? 8 : 1;
    }
}

static u32 timer_wrap(int t)
{
    Timer *m = &s_tm[t];
    return ((m->mode & 8u) && m->target) ? (u32)m->target + 1u : 0x10000u;
}

static u32 timer_count(int t)
{
    Timer *m = &s_tm[t];
    u64 ticks = (rt_now() - m->start) / m->period;
    return (u32)(ticks % timer_wrap(t));
}

static void timer_plan(int t)
{
    Timer *m = &s_tm[t];
    ev_cancel(EV_TIMER0 + t);
    if (!(m->mode & 0x30u)) return;
    if (!(m->mode & 0x40u) && m->fired) return;
    u32 wrap = timer_wrap(t), cur = timer_count(t), hit;
    /* next count at which an interrupt condition holds */
    if ((m->mode & 0x10u) && m->target < wrap && cur < m->target) hit = m->target;
    else if ((m->mode & 0x10u) && !(m->mode & 0x20u) && m->target < wrap) hit = wrap + m->target;
    else hit = wrap;
    u64 phase = (rt_now() - m->start) % m->period;
    u64 delay = (u64)(hit - cur) * m->period - phase;
    if (delay < 1) delay = 1;
    if (delay > 0x7FFFFFFFu) delay = 0x7FFFFFFFu;
    ev_schedule(EV_TIMER0 + t, (u32)delay);
}

static void timer_event(int t)
{
    Timer *m = &s_tm[t];
    u32 cur = timer_count(t);
    if (cur == (u32)m->target % timer_wrap(t) || ((m->mode & 8u) && cur == 0)) m->mode |= 0x800u;
    if (cur == 0 && !(m->mode & 8u)) m->mode |= 0x1000u;
    m->fired = 1;
    irq_raise(4 + t);
    timer_plan(t);
}

int timers_read(u32 p, u32 *out)
{
    if (p < 0x1F801100u || p >= 0x1F801130u) return 0;
    int t = (int)((p - 0x1F801100u) >> 4);
    switch (p & 0xCu) {
    case 0x0: *out = timer_count(t); break;
    case 0x4: *out = s_tm[t].mode | 0x400u; s_tm[t].mode &= (u16)~0x1800u; break;
    case 0x8: *out = s_tm[t].target; break;
    default: *out = 0; break;
    }
    return 1;
}

int timers_write(u32 p, u32 v)
{
    if (p < 0x1F801100u || p >= 0x1F801130u) return 0;
    int t = (int)((p - 0x1F801100u) >> 4);
    Timer *m = &s_tm[t];
    switch (p & 0xCu) {
    case 0x0:
        m->start = rt_now() - (u64)(v & 0xFFFFu) * m->period;
        break;
    case 0x4:
        m->mode = (u16)(v & 0x3FFu);
        m->period = timer_period(t);
        m->start = rt_now();
        m->fired = 0;
        break;
    case 0x8: m->target = (u16)v; break;
    }
    timer_plan(t);
    return 1;
}

/* ---------------- frame pacing / VSync ---------------- */
static u64 s_next_frame_us;

int g_frameskip_max = 2;   /* 0 disables automatic frameskip */
int g_fast_forward;        /* host toggle: run unthrottled, drawing 1 frame in g_ff_draw_every */
int g_ff_draw_every = 4;
int g_test_vclock, g_test_force_skip;
int g_present_lag = 1;
static int s_skipped;
u32 g_worst_frame_us, g_late_frames;   /* per log window, reset by the host */

/* frames as the game makes them: it switched to another display buffer, so
   the frame it was drawing is complete and the next one starts. Skipping is
   decided here, for whole frames: a game at 30 fps takes two VSyncs to draw
   one, and a skip that starts at a VSync would cut frames in half */
static int s_since_flip = 100, s_flip_new, s_buf_ok = 1;
static u32 s_late_us;
static u64 s_draw_cost;      /* us spent rasterizing the last frame shown */
int g_present_dups = 1;     /* present at every VSync even when the image has not changed */

/* A skipped frame wins back what drawing it would have cost. Skipping as soon as
   the game is a little late throws most of that away (the rest of the frame is
   spent waiting), so the lateness is left to build up to most of a frame's
   drawing time first, at most one VSync: more frames get shown for the same
   work, and the game is never further behind than that. */
static int want_skip(void)
{
    /* the worker draws on its own core: when it has two images pending, the
       next one is not drawn (the game keeps its pace, the picture loses a frame) */
    if (gpu_threaded()) {
        /* skipping saves the game thread nothing there, so being late is no
           reason to drop a picture: only the worker's backlog is */
        return g_frameskip_max && gpu_backlog() >= 2 && s_skipped < 4;
    }
    u64 limit = s_draw_cost * 3 / 4;
    if (limit < 4000) limit = 4000;
    if (limit > 16000) limit = 16000;
    return s_late_us > limit && s_draw_cost > 2000 && s_skipped < g_frameskip_max;
}

void rt_display_flip(void)
{
    static u32 n;
    s_buf_ok = !gpu_skipping();
    s_flip_new = 1;
    s_since_flip = 0;
    if (g_fast_forward) {
        /* drawing is what costs: show a few images per second of real time
           (10, 5 or 2.5 for the three speeds) and spend the rest on the game */
        static u64 last;
        u64 now = host_ticks_us();
        int draw = g_ff_draw_every < 2 || now - last >= (u64)g_ff_draw_every * 50000u;
        if (draw) last = now;
        gpu_set_skip(!draw);
        s_skipped = 0;
    } else if (g_test_force_skip ? (n++ % (u32)(g_test_force_skip + 1)) != 0 : want_skip()) {
        s_skipped++;
        gpu_set_skip(1);
    } else {
        s_skipped = 0;
        gpu_set_skip(0);
    }
}

/* paces the game to the display rate; returns how far behind schedule we are (us) */
static u32 throttle(void)
{
    const u64 frame_us = gpu_is_pal() ? 20000 : 16683;
    u64 now = host_ticks_us();
    if (!s_next_frame_us) s_next_frame_us = now;
    s_next_frame_us += frame_us;
    if (now > s_next_frame_us + 100000 || now + 100000 < s_next_frame_us - frame_us) {
        s_next_frame_us = now;
        return 0;
    }
    if (s_next_frame_us > now) {
        host_sleep_us((u32)(s_next_frame_us - now));
        return 0;
    }
    return (u32)(now - s_next_frame_us);
}

static void rt_present_frame(void)
{
    if (!host_running()) rt_fatal("quit");
    {
        static u64 last;
        u64 now = host_ticks_us();
        if (last) {
            u32 d = (u32)(now - last);
            if (d > g_worst_frame_us) g_worst_frame_us = d;
            if (d > 20000) g_late_frames++;
        }
        last = now;
    }
    static u64 s_draw_mark;
    /* Games double buffer: what the GPU draws during one frame is displayed at
       the next VSync, so the image shown now was drawn during the previous
       frame. Present only if that frame was rasterized. */
    static int s_skip_prev;
    int flips = s_since_flip < 6;       /* the game flips buffers: frames are counted by flips */
    if (s_since_flip < 100) s_since_flip++;
    int skip_now = gpu_skipping();
    int show = g_present_lag ? !s_skip_prev : !skip_now;
    s_skip_prev = skip_now;
    if (flips) {
        /* a game at 30 or 20 fps shows each image for several VSyncs */
        show = s_buf_ok && (s_flip_new || g_present_dups);
        s_flip_new = 0;
    }
    u64 t0 = host_ticks_us();
    if (show) {
        gpu_present();
        u64 m = g_prof[PROF_GPU] + g_prof[PROF_SYNC];
        s_draw_cost = m - s_draw_mark;
    }
    s_draw_mark = g_prof[PROF_GPU] + g_prof[PROF_SYNC];
    u64 t1 = host_ticks_us();
    host_poll_input();
    if (g_fast_forward) {
        /* no pacing; rasterize only the frames that will be shown */
        s_next_frame_us = 0;
        s_late_us = 0;
        if (!flips) {
            int draw = g_ff_draw_every < 2 || (g_frame_count % (u32)g_ff_draw_every) == 0;
            gpu_set_skip(!draw);
            s_skipped = 0;
        }
    } else {
        u32 late = throttle();
        if (g_test_force_skip) late = (g_frame_count % (u32)(g_test_force_skip + 1)) ? 0xFFFFFFu : 0, s_draw_cost = 0xFFFFFF;
        s_late_us = late;
        if (flips) ;                    /* decided at the flip, see rt_display_flip */
        else if (want_skip()) { s_skipped++; gpu_set_skip(1); }
        else { s_skipped = 0; gpu_set_skip(0); }
    }
    u64 t2 = host_ticks_us();
    g_prof[PROF_PRESENT] += t1 - t0;
    g_prof[PROF_IDLE] += t2 - t1;
    g_frame_count++;
}

static void vblank(void)
{
    s_frame_cycles = gpu_is_pal() ? FRAME_CYCLES_PAL : FRAME_CYCLES_NTSC;
    ev_schedule(EV_VBLANK, s_frame_cycles);
    rt_present_frame();
    irq_raise(0);
}

void core_init(void)
{
    for (int i = 0; i < EV_N; i++) s_ev[i] = NEVER;
    s_base = 0;
    s_slice = 0;
    g_cpu.cyc = 0;
    s_istat = s_imask = 0;
    for (int t = 0; t < 3; t++) { memset(&s_tm[t], 0, sizeof s_tm[t]); s_tm[t].period = 1; }
    ev_schedule(EV_VBLANK, s_frame_cycles);
}

/* ---------------- DMA ---------------- */
static u32 s_dicr;

u32 dma_read_dicr(void) { return s_dicr; }

void dma_write_dicr(u32 v)
{
    u32 flags = (s_dicr >> 24) & 0x7Fu;
    flags &= ~((v >> 24) & 0x7Fu);
    s_dicr = (v & 0x00FFFFFFu) | (flags << 24);
    if ((s_dicr & 0x8000u) || (((s_dicr >> 23) & 1u) && flags)) s_dicr |= 0x80000000u;
}

static u32 word_count(u32 bcr)
{
    u32 size = bcr & 0xFFFFu, blocks = (bcr >> 16) & 0xFFFFu;
    u32 total = blocks == 0 ? size : size * blocks;
    return total == 0 ? 0x10000u : total;
}

static void gpu_linked_list(u32 addr)
{
    addr &= RAM_MASK & ~3u;
    gpu_list(1);
    for (int guard = 0; guard < 0x100000; guard++) {
        u32 header = *(u32 *)(g_ram + addr);
        u32 count = header >> 24;
        if (count && addr + 4u + count * 4u <= RAM_SIZE) gpu_write_gp0_packet((const u32 *)(g_ram + addr + 4u), count);
        else for (u32 i = 0; i < count; i++) gpu_write_gp0(*(u32 *)(g_ram + ((addr + 4u + i * 4u) & RAM_MASK)));
        u32 next = header & 0xFFFFFFu;
        if (next == 0xFFFFFFu || (next & 0x800000u)) break;
        addr = next & RAM_MASK & ~3u;
    }
    gpu_list(0);
}

void dma_run(int ch, u32 madr, u32 bcr, u32 chcr)
{
    switch (ch) {
    case 0: {
        u32 n = word_count(bcr), o = madr & RAM_MASK;
        int fast = IS_RAM(madr) && !(o & 3) && o + n * 4 <= RAM_SIZE;
        for (u32 i = 0; i < n;) {
            int k = fast ? mdec_write_block((const u32 *)(g_ram + o + i * 4u), (int)(n - i)) : 0;
            if (k) { i += (u32)k; continue; }
            mdec_write0(RD32(madr + i * 4u));
            i++;
        }
        break;
    }
    case 1: {
        u32 n = word_count(bcr), o = madr & RAM_MASK;
        if (IS_RAM(madr) && !(o & 3) && o + n * 4 <= RAM_SIZE &&
            mdec_read_block((u32 *)(g_ram + o), (int)n)) break;
        for (u32 i = 0; i < n; i++) WR32(madr + i * 4u, mdec_read_data());
        break;
    }
    case 2: {
        u32 sync = (chcr >> 9) & 3u;
        if (sync == 2) { u64 t = host_ticks_us(); gpu_linked_list(madr); g_prof[PROF_GPU] += host_ticks_us() - t; }
        else if (chcr & 1u) {
            u32 n = word_count(bcr), o = madr & RAM_MASK;
            if (IS_RAM(madr) && !(o & 3) && o + n * 4 <= RAM_SIZE) gpu_write_gp0_block((const u32 *)(g_ram + o), n);
            else for (u32 i = 0; i < n; i++) gpu_write_gp0(RD32(madr + i * 4u));
        }
        else { u32 n = word_count(bcr); for (u32 i = 0; i < n; i++) WR32(madr + i * 4u, gpu_read_data()); }
        break;
    }
    case 3: cdrom_dma_read(madr, word_count(bcr) * 4u); break;
    case 4: {
        u32 bytes = word_count(bcr) * 4u;
        u8 *buf = malloc(bytes);
        if (!buf) break;
        if (chcr & 1u) {
            mem_read_block(madr, buf, bytes);
            spu_dma_write(buf, bytes);
        } else {
            spu_dma_read(buf, bytes);
            mem_write_block(madr, buf, bytes);
        }
        free(buf);
        break;
    }
    case 6: {
        u32 count = bcr & 0xFFFFu;
        if (!count) count = 0x10000u;
        u32 a = madr;
        for (u32 i = 0; i < count - 1; i++) { WR32(a, (a - 4u) & 0x00FFFFFFu); a -= 4u; }
        WR32(a, 0x00FFFFFFu);
        break;
    }
    default: return;
    }
    int master = (s_dicr & (1u << 23)) != 0;
    int enabled = (s_dicr & (1u << (16 + ch))) != 0;
    if (!master || !enabled) return;
    s_dicr |= (1u << (24 + ch)) | 0x80000000u;
    irq_raise(3);
}

/* ---------------- logging ---------------- */
static FILE *s_logf;

void rt_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
#ifndef __3DS__
    fputs(buf, stdout);   /* on 3DS the bottom-screen console is too slow to scroll */
    fflush(stdout);
#endif
    if (!s_logf) {
        char p[300];
#ifdef RT_GPUBENCH
        snprintf(p, sizeof p, "%s/benchlog.txt", host_data_dir());   /* the game's log stays; bench.txt is a test flag */
#else
        snprintf(p, sizeof p, "%s/log.txt", host_data_dir());
#endif
        s_logf = fopen(p, "w");
    }
    if (s_logf) { fputs(buf, s_logf); fflush(s_logf); }
}

#ifdef RT_CALLTRACE
u32 g_watchw_lo, g_watchw_len;
u32 g_watch_lo, g_watch_len;      /* RT_WATCH=address:length (hex): who reads those bytes */
__attribute__((constructor)) static void watch_init(void) { const char *w = getenv("RT_WATCH"); if (w) { g_watch_lo = strtoul(w, NULL, 16) & 0x1FFFFFFFu; g_watch_len = strtoul(strchr(w, ':') + 1, NULL, 16); }  w = getenv("RT_WATCHW"); if (w) { g_watchw_lo = strtoul(w, NULL, 16) & 0x1FFFFFFFu; g_watchw_len = strtoul(strchr(w, ':') + 1, NULL, 16); } }
static struct { u32 a, sp; } s_ct[256];
static int s_ct_n;
void calltrace_enter(u32 a, u32 sp)
{
    while (s_ct_n > 0 && s_ct[s_ct_n - 1].sp <= sp) s_ct_n--;
    if (s_ct_n < 256) { s_ct[s_ct_n].a = a; s_ct[s_ct_n].sp = sp; s_ct_n++; }
}
void calltrace_dump(const char *what, u32 v)
{
    static u32 seen[512];
    static int nseen;
    static long from = -1;      /* RT_WATCH_FROM=frame: nothing before it */
    if (from < 0) { const char *e = getenv("RT_WATCH_FROM"); from = e ? atol(e) : 0; }
    if ((long)g_frame_count < from) return;
    if (getenv("RT_WATCH_ONLY") && what[0] != 'w' && what[0] != 'r') return;
    u32 h = 0;
    for (int i = 0; i < s_ct_n; i++) h = h * 31 + s_ct[i].a;
    { static int by_addr = -1; if (by_addr < 0) by_addr = getenv("RT_WATCH_ADDR") != NULL; if (by_addr) h = h * 31 + v; }
    for (int i = 0; i < nseen; i++) if (seen[i] == h) return;
    if (nseen < 512) seen[nseen++] = h; else return;
    rt_log("[calltrace] %s %04lX at frame %lu:", what, (unsigned long)v, (unsigned long)g_frame_count);
    for (int i = 0; i < s_ct_n; i++) rt_log(" %08lX", (unsigned long)s_ct[i].a);
    rt_log("%c", 10);
}
#endif

/* The music's tick (see the gate hint): in fast-forward only as many of them
   run as real time has room for, so the music sounds as it does at normal
   speed. The sound chip is mixed in real time anyway; what fast-forward sped
   up was this sequencer. How often the game ticks (120 times a second in
   Monster Rancher 2) is counted against the vertical blanks at normal speed. */
#ifdef RT_GATESTAT
unsigned g_keyons;          /* test aid: notes started */
unsigned g_gatestat[2];     /* test aid: ticks run and ticks left out in fast-forward */
#define GATESTAT(k) (g_gatestat[k]++)
#else
#define GATESTAT(k) ((void)0)
#endif
int g_ff_music = 0;         /* 0: the music speeds up with the game, as fast-forward now always does; 1 holds it at its own pace */
u32 g_gate_log[4];        /* for the log: ticks at normal speed, run and left out in fast-forward, the period */
/* The dialogue's look-up of a string in a text file (800B6BA8: file, index,
   box): it takes 16 bits of the table's 32-bit offsets, where other readers
   take them whole. A language patch gives a translated entry the distance
   from the file to its string in the text ROM, and this does the function's
   work for those with the whole offset. Only this function reads the tables
   of the scene files, which have the string's address instead. */
int rt_gate_text(Cpu *c)
{
    if (!g_textrom_len) return 0;
    const u32 file = c->r[4], idx = c->r[5], box = c->r[6];
    const u32 e = RD32(file + ((idx & 0xFFFFu) << 2));
    if (!(e >> 16)) return 0;
    /* files that load at no fixed place have the ROM's address itself */
    const u32 str = (e & 0xFF800000u) == 0x80800000u ? e
                  : e - TEXTSLOT_BASE < 64u * TEXTSLOT_SIZE ? 0x80000000u + TEXTROM_BASE + (e - TEXTSLOT_BASE) % TEXTSLOT_SIZE
                  : file + e;
    {
        static u32 seen;
        if (seen != file) { seen = file; rt_log("[lang] text file at %08lX, entry %lu at %08lX\n", (unsigned long)file, (unsigned long)(idx & 0xFFFFu), (unsigned long)str); }
    }
    const u32 ra = c->r[31], s0 = c->r[16];
    WR32(box + 0x28u, file);
    WR16(box + 0x2Cu, idx);
    WR32(box + 0x2C4u, str);
    WR32(box + 0x2C0u, str);
    c->r[16] = box;
    c->r[4] = box;
    c->r[31] = 0x800B6BE4u;
    dispatch_call(c, 0x800B6C00u);
    WR8(box + 0x2C8u, 8);
    c->r[2] = 8;
    c->r[16] = s0;
    c->r[31] = ra;
    return 1;
}

int rt_gate_music(Cpu *c)
{
    static u64 next;
    static u32 period = 8342, n, f0;
    (void)c;
    if (!g_fast_forward || !g_ff_music) {
        next = 0;
        n++;
        g_gate_log[0]++; g_gate_log[3] = period;
        if (g_frame_count - f0 >= 120) {
            if (n >= 60) period = (u32)((u64)(g_frame_count - f0) * 16683u / n);
            f0 = g_frame_count; n = 0;
        }
        return 0;
    }
    n = 0; f0 = g_frame_count;
    const u64 now = host_ticks_us();
    if (now < next) { GATESTAT(1); g_gate_log[2]++; return 1; }
    GATESTAT(0);
    g_gate_log[1]++;
    next = next + 100000 < now ? now + period : next + period;
    return 0;
}
