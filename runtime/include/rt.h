/* internal runtime interfaces */
#ifndef RT_H
#define RT_H

#include "recomp.h"
#include <stdio.h>
#include <string.h>

extern Cpu g_cpu;

void rt_log(const char *fmt, ...);
void rt_fatal(const char *fmt, ...) __attribute__((noreturn));

/* ---- host layer (host_3ds.c / host_pc.c) ---- */
void host_init(void);
int host_running(void);
struct GpuDisplay;
void host_present(const struct GpuDisplay *d);   /* show a display area (may run on the GPU thread) */
int host_thread_start(void (*fn)(void *), void *arg, int core);
void host_yield(void);
void host_poll_input(void);
u64 host_ticks_us(void);
void host_sleep_us(u32 us);
const char *host_data_dir(void);    /* where disc + saves live */
void host_audio_init(void);
void host_shutdown(void);
int host_test_flag(const char *name);   /* 3DS: <data>/<name>.txt exists; PC: RT_<NAME> set */
/* minimal sync for the disc I/O thread; events are auto-reset */
void *host_mutex_new(void);
void host_mutex_lock(void *m);
void host_mutex_unlock(void *m);
void *host_event_new(void);
void host_event_signal(void *e);
void host_event_wait(void *e);
int host_io_thread_start(void (*fn)(void *), void *arg);   /* same core as the game, higher priority */

/* dxmon.pat (dxpat.c) */
extern int g_dxpat;
void dxpat_load(void);
int dxpat_map(int lba, const u8 **data);
void dxpat_tick(void);
int dxpat_has(int main, int sub);
int dxpat_can(int main, int sub);

/* PSX pad state, active low like the hardware */
extern u16 g_pad_state;

/* ---- GPU ---- */
#define VRAM_W 1024
#define VRAM_H 512
extern u16 g_vram[VRAM_W * VRAM_H];

typedef struct GpuDisplay {
    int x, y, w, h;
    int rgb24, enabled, pal, interlace;
} GpuDisplay;

void gpu_init(void);
void gpu_write_gp0(u32 w);
void gpu_write_gp0_block(const u32 *src, u32 n);
void gpu_write_gp1(u32 w);
u32 gpu_read_data(void);
u32 gpu_read_stat(void);
void gpu_get_display(GpuDisplay *d);
int gpu_is_pal(void);
void gpu_present(void);
void gpu_write_gp0_packet(const u32 *p, u32 n);   /* whole commands */
void gpu_list(int on);                            /* around the words of a linked list */
void rt_display_flip(void);
int gpu_bench(const char *path, int reps);   /* replays a captured frame (RT_GPUCAP), logs ms per frame */
extern int g_gpu_half;
extern int g_gpu_knob;                      /* bench: 1 skips the pixel loops, 2 skips triangles */
extern volatile int g_spu_waiters;   /* threads blocked in spu_lock (hosts that mix on another thread) */
extern int g_present_dups;
void gpu_set_skip(int skip);
int gpu_skipping(void);
int gpu_backlog(void);
int gpu_threaded(void);
/* profile builds: what the drawing thread is doing, sampled from the other core */
#ifdef RT_HWPROF
extern volatile u32 g_wprof;
#define WPROF(n) (g_wprof = (n))
#else
#define WPROF(n) ((void)0)
#endif
void gpu_front_sync(void);
extern int g_frameskip_max;
extern int g_test_vclock, g_test_force_skip;
extern int g_present_lag;
extern u32 g_worst_frame_us, g_late_frames;   /* frames between drawing and display (see rt_present_frame) */   /* force_skip=n: skip n of n+1 frames */

/* ---- SPU / XA ---- */
void spu_init(void);
u16 spu_read16(u32 phys);
void spu_write16(u32 phys, u16 v);
void spu_dma_write(const u8 *data, u32 len);
void spu_dma_read(u8 *data, u32 len);
void spu_set_cd_mix(int ll, int lr, int rr, int rl);
void spu_mix(s16 *dst, int frames);   /* stereo interleaved, 44100 Hz (22050 with g_spu_half) */
extern int g_spu_half;                /* set before the first spu_mix */
void spu_lock(void);
void spu_unlock(void);

void xa_reset(void);
void xa_decode_sector(const u8 *sec, int off, u8 coding);
int xa_buffered(void);
int xa_report(u32 *peak_ms, u32 *fast, u32 *dropped, u32 *starved);
int xa_next(s16 *l, s16 *r);

/* ---- touch-screen panel and the Shrine's discs (ui.c) ---- */
void cdrom_guest_disc(const u8 *sig);     /* six TOC bytes of a foreign disc, NULL: the game's disc again */
int cdrom_guest_present(void);
#define TEXTROM_BASE 0x00800000u    /* physical; the game sees it at 0x80800000 */
#define TEXTSLOT_BASE 0x81000000u     /* entries of text tables that load anywhere: see mem.c */
#define TEXTSLOT_PHYS 0x01000000u
#define TEXTSLOT_SIZE 0x00400000u
extern u8 *g_textrom;
extern u32 g_textrom_len;
extern int g_wide;
extern int g_ff_music;          /* fast-forward leaves the music at its own pace (core.c) */             /* the 3D picture made for a 5:3 screen (gte.c) */
void ui_cd_stopped(void);                 /* the game stopped the drive: the Shrine wants a disc */
void ui_cd_busy(void);                    /* the drive is working again */
#define UI_W 320
#define UI_H 240
extern u16 g_ui_fb[UI_W * UI_H];          /* RGB565, row by row */
void ui_touch(int touching, int x, int y);    /* once per input poll */
u16 ui_pad(u16 phys);                     /* PSX buttons (active high) the panel presses; phys: the player's */
int ui_render(void);                      /* redraws g_ui_fb when it has to; 1: it changed */
u32 ui_actions(void);                     /* what the panel asks of the host, once */
#define UI_ACT_DRAW 1                     /* swap GPU and software drawing */
#define UI_ACT_FPS 2                      /* fps counter on or off */
void ui_host_state(int gpu_hw, int show_fps, int fps, int game_fps);   /* gpu_hw < 0: no choice of renderer */

/* ---- MDEC ---- */
void mdec_init(void);
u32 mdec_read_data(void);
u32 mdec_read_status(void);
void mdec_write0(u32 v);
void mdec_write_ctrl(u32 v);
int mdec_read_block(u32 *dst, int n);
int mdec_write_block(const u32 *src, int n);

/* ---- timers ---- */
int timers_read(u32 phys, u32 *out);
int timers_write(u32 phys, u32 v);

/* ---- DMA ---- */
u32 dma_read_dicr(void);
void dma_write_dicr(u32 v);
void dma_run(int ch, u32 madr, u32 bcr, u32 chcr);

/* ---- disc ---- */
int disc_open(const char *cue_path);
int disc_read(int lba, int size, u8 *out);   /* returns bytes read, zero-fills */
int disc_data_sectors(void);
int disc_first_track(void);
int disc_last_track(void);
int disc_has_tracks(void);
int disc_track_start(int track, int *lba);
int disc_leadout(void);

int iso_locate(const char *path, int *lba, u32 *size);   /* full path or basename search */
int iso_find_file(const char *name, char *out_path, int out_len);
u8 *iso_read_file(const char *path, u32 *size);             /* malloc'd */

/* ---- scheduler / interrupts (core.c) ---- */
enum { EV_VBLANK, EV_TIMER0, EV_TIMER1, EV_TIMER2, EV_CDROM, EV_CDREAD, EV_SIO, EV_N };
void core_init(void);
u64 rt_now(void);                       /* CPU cycles since boot */
void ev_schedule(int ev, u32 delay);    /* fire ev after delay cycles */
void ev_cancel(int ev);
int ev_pending(int ev);
void rt_kick(void);
void rt_idle(Cpu *restrict c);
void irq_raise(int n);
u32 irq_read_stat(void);
u32 irq_read_mask(void);
void irq_write_stat(u32 v);
void irq_write_mask(u32 v);
extern int g_fast_forward, g_ff_draw_every;

/* ---- CD controller ---- */
void cdrom_init(void);
u8 cdrom_read(u32 phys);
void cdrom_write(u32 phys, u8 v);
void cdrom_dma_read(u32 addr, u32 bytes);
void cdrom_event(int which);
extern int g_cd_turbo;
const u8 *disc_raw(int lba);

/* ---- SIO0 ---- */
u32 sio_read(u32 phys);
void sio_write(u32 phys, u32 v);
void sio_event(void);

/* ---- BIOS ---- */
void bios_init(void);
void bios_call(Cpu *restrict c, u32 vec);
void bios_interrupt(Cpu *restrict c);
void bios_refresh_pad(void);
void bios_deliver_event(u32 cls, u32 spec);

/* ---- coroutines (coro.c) ---- */
typedef struct Coro Coro;
Coro *coro_main(void);
Coro *coro_create(void (*fn)(void *), void *arg, u32 stack);
void coro_switch(Coro *to);
void coro_free(Coro *co);

/* ---- dispatcher / interpreter ---- */
void dispatch_init(void);
FuncPtr dispatch_find(u32 addr);        /* recompiled function starting at addr, if any */
void dispatch_report(void);
void interp_run(Cpu *restrict c, u32 pc);

/* ---- memory card ---- */
typedef struct MemCard {
    u8 d[0x20000];
    char path[256];
    int enabled;
} MemCard;
extern MemCard g_card[2];
void mc_load(MemCard *mc, const char *path);
void mc_flush(MemCard *mc);
void mc_format(MemCard *mc);
int mc_find(MemCard *mc, const char *name);
int mc_chain(MemCard *mc, int first, int *out, int max);
int mc_create(MemCard *mc, const char *name, int blocks);
int mc_file_size(MemCard *mc, int b);
void mc_delete(MemCard *mc, const char *name);
void mc_frame_read(MemCard *mc, int frame, u8 *dst);
void mc_frame_write(MemCard *mc, int frame, const u8 *src);
u8 mc_read_byte(MemCard *mc, const int *chain, int n, int pos);
void mc_write_byte(MemCard *mc, const int *chain, int n, int pos, u8 v);
int mc_match(MemCard *mc, const char *pattern, char names[][21], int *sizes, int max);

/* ---- frame ---- */
extern u32 g_frame_count;
enum { PROF_GPU, PROF_PRESENT, PROF_IDLE, PROF_SPU_WAIT, PROF_CD, PROF_MDEC, PROF_SPU_MIX, PROF_WORKER, PROF_SYNC, PROF_G_TRI, PROF_G_RECT, PROF_G_FILL, PROF_G_SETUP, PROF_TICK, PROF_INTR, PROF_N };
extern u32 g_tri_calls, g_tri_spans;
extern u64 g_prof[PROF_N];

#endif
