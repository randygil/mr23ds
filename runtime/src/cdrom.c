#include "rt.h"
#include <stdlib.h>

/* CD-ROM controller at the register level. Responses and sectors arrive after
   a delay in CPU cycles, so the game's own libcd runs unmodified. */

#define SECTOR_CYCLES (33868800u / 75u)     /* one sector at single speed */
#define ACK_DELAY 24000u
#define NEXT_DELAY 6000u

enum { ST_IDLE, ST_READ, ST_PLAY };

static u8 s_index;
static u8 s_param[16];
static int s_param_n;
static u8 s_resp[16];
static int s_resp_r, s_resp_n;
static u8 s_irq_flags, s_irq_enable = 0x1F;
static int s_busy;

typedef struct { u8 type, n, b[8]; u32 delay; u8 sector; } Pend;
#define PQ 8
static Pend s_pq[PQ];
static int s_pq_r, s_pq_n;

static int s_state, s_seeking;
static int s_setloc, s_cur, s_setloc_pending;
static u8 s_mode, s_filter_file, s_filter_chan;
static int s_motor = 1, s_muted;
static u8 s_latch[2352];        /* last sector read by the drive */
static int s_latch_valid;
static u8 s_data[2352];         /* data FIFO as loaded by the request register */
static int s_data_pos, s_data_len;
static u8 s_vol[4] = { 0x80, 0, 0x80, 0 }, s_vol_new[4] = { 0x80, 0, 0x80, 0 };   /* LL LR RR RL */
static u8 s_hdr[8];             /* header + subheader of the last data sector (GetlocL) */
int g_cd_turbo = 1;             /* data sectors are delivered this many times faster */
static char s_region = 'A';

/* A guest disc: the Shrine makes a monster from any CD by its table of
   contents. The game stops the drive (the only place it does), waits for the
   player to change the disc and then reads the leadout, the second track and
   the last one. A guest is those six bytes as the drive reports them (BCD
   minutes and seconds); while it is in, sectors cannot be read, as on a
   music CD. */
static int s_guest;
static u8 s_guest_sig[6];

void cdrom_guest_disc(const u8 *sig)
{
    s_guest = sig != NULL;
    if (sig) memcpy(s_guest_sig, sig, 6);
}

int cdrom_guest_present(void) { return s_guest; }

static int guest_tracks(void)
{
    const u8 *g = s_guest_sig;
    return (!g[2] && !g[3]) ? 1 : (g[2] == g[4] && g[3] == g[5]) ? 2 : 3;
}

static u8 stat(void)
{
    u8 s = s_motor ? 0x02 : 0;
    if (s_seeking) s |= 0x40;
    else if (s_state == ST_READ) s |= 0x20;
    else if (s_state == ST_PLAY) s |= 0x80;
    return s;
}

static int bcd2int(u8 b) { return (b >> 4) * 10 + (b & 0xF); }
static u8 int2bcd(int n) { return (u8)(((n / 10) << 4) | (n % 10)); }

static void lba_to_msf(int lba, u8 *mm, u8 *ss, u8 *ff)
{
    if (lba < 0) lba = 0;
    *ff = int2bcd(lba % 75);
    *ss = int2bcd(lba / 75 % 60);
    *mm = int2bcd(lba / 75 / 60);
}

static void deliver_next(void)
{
    if (s_irq_flags || !s_pq_n) return;
    Pend *p = &s_pq[s_pq_r];
    s_pq_r = (s_pq_r + 1) % PQ;
    s_pq_n--;
    memcpy(s_resp, p->b, p->n);
    s_resp_n = p->n;
    s_resp_r = 0;
    s_irq_flags = p->type;
    s_busy = 0;
    if (s_irq_enable & s_irq_flags) irq_raise(2);
    if (s_pq_n) ev_schedule(EV_CDROM, s_pq[s_pq_r].delay);
}

static void push(u8 type, const u8 *b, int n, u32 delay)
{
    if (s_pq_n >= PQ) return;
    Pend *p = &s_pq[(s_pq_r + s_pq_n) % PQ];
    p->type = type;
    p->n = (u8)n;
    memcpy(p->b, b, n);
    p->delay = delay;
    p->sector = 0;
    if (!s_pq_n++ && !ev_pending(EV_CDROM)) ev_schedule(EV_CDROM, delay);
}

#define P1(t, a, d) do { u8 _b[1] = { (a) }; push((t), _b, 1, (d)); } while (0)

static void drop_pending(void)
{
    s_pq_n = 0;
    ev_cancel(EV_CDROM);
}

static u32 sector_period(void)
{
    u32 p = SECTOR_CYCLES;
    if (s_mode & 0x80) p /= 2;
    return p;
}

static void start_read(void)
{
    if (s_setloc_pending) { s_cur = s_setloc; s_setloc_pending = 0; }
    s_state = ST_READ;
    xa_reset();
    /* a short seek, then the first sector */
    ev_schedule(EV_CDREAD, sector_period() * (g_cd_turbo > 1 ? 1 : 3));
}

static void stop_drive(void)
{
    s_state = ST_IDLE;
    ev_cancel(EV_CDREAD);
}

static void read_sector(void)
{
    if (s_state != ST_READ) return;
    const u8 *raw = disc_raw(s_cur);
    static int trace = -1;
    if (trace < 0) trace = host_test_flag("cdtrace");
    if (trace) rt_log("[cd] sector %d sub=%02X f=%u t=%llu pq=%d irq=%02X\n", s_cur, raw[18], g_frame_count, (unsigned long long)rt_now(), s_pq_n, s_irq_flags);
    int is_xa = 0;
    u8 submode = raw[18];
    if ((s_mode & 0x40) && (submode & 0x04) && raw[15] == 2) {
        /* real-time audio sector: goes to the SPU, never to the CPU */
        is_xa = 1;
        if (!(s_mode & 0x08) || (raw[16] == s_filter_file && raw[17] == s_filter_chan)) {
            if (!s_muted) xa_decode_sector(raw, 24, raw[19]);
        }
    } else if ((s_mode & 0x08) && (submode & 0x04) && raw[15] == 2) {
        is_xa = 1;      /* filtered out */
    }
    if (!is_xa) {
        memcpy(s_latch, raw, 2352);
        memcpy(s_hdr, raw + 12, 8);
        s_latch_valid = 1;
        /* a sector that was never fetched is overwritten, as on the drive */
        int queued = 0;
        for (int i = 0; i < s_pq_n; i++) if (s_pq[(s_pq_r + i) % PQ].sector) queued = 1;
        if (!queued) {
            u8 b[1] = { stat() };
            int at = (s_pq_r + s_pq_n) % PQ;
            push(1, b, 1, 400);
            s_pq[at].sector = 1;
            if (!s_irq_flags && s_pq_n == 1) { ev_cancel(EV_CDROM); deliver_next(); }
        }
    }
    s_cur++;
    u32 period = sector_period();
    if (!is_xa && !(s_mode & 0x40) && g_cd_turbo > 1) period /= (u32)g_cd_turbo;
    ev_schedule(EV_CDREAD, period);
}

void cdrom_event(int which)
{
    if (which == 1) { read_sector(); return; }
    if (s_irq_flags) return;        /* delivered when the pending one is acknowledged */
    deliver_next();
}

static void exec_cmd(u8 cmd)
{
    u8 p[16];
    int pn = s_param_n;
    memcpy(p, s_param, sizeof p);
    s_param_n = 0;
    s_busy = 1;
    /* a new command replaces responses that were still on their way */
    drop_pending();
    static int trace = -1;
    if (trace < 0) trace = host_test_flag("cdtrace");
    if (trace) rt_log("[cd] cmd %02X (%02X %02X %02X) f=%u\n", cmd, p[0], p[1], p[2], g_frame_count);
    if (cmd != 0x01 && cmd != 0x08) ui_cd_busy();
    switch (cmd) {
    case 0x01: P1(3, stat(), ACK_DELAY); break;
    case 0x02:
        if (pn >= 3) {
            s_setloc = (bcd2int(p[0]) * 60 + bcd2int(p[1])) * 75 + bcd2int(p[2]) - 150;
            s_setloc_pending = 1;
#ifdef RT_CALLTRACE
            { void calltrace_dump(const char *what, u32 v); if (getenv("RT_CDTRACE")) { rt_log("[cd] seek %d%c", s_setloc, 10); calltrace_dump("seek", (u32)s_setloc); } }
#endif
        }
        P1(3, stat(), ACK_DELAY);
        break;
    case 0x03: {
        int tl;
        stop_drive();
        if (pn >= 1 && p[0] && disc_track_start(bcd2int(p[0]), &tl)) { s_cur = tl; s_setloc_pending = 0; }
        else if (s_setloc_pending) { s_cur = s_setloc; s_setloc_pending = 0; }
        s_state = ST_PLAY;
        P1(3, stat(), ACK_DELAY);
        break;
    }
    case 0x04: case 0x05: P1(3, stat(), ACK_DELAY); break;
    case 0x06: case 0x1B:
        stop_drive();
        if (s_guest && s_setloc_pending && s_setloc != 16) {
            /* the game only looks at the volume descriptor of a disc it does not
               know: reading anything else, it takes its own disc to be in */
            rt_log("[cd] guest disc out: the game reads sector %d", s_setloc);
            rt_log("%c", 10);
            s_guest = 0;
        }
        if (s_guest) {
            /* no data track to read */
            u8 b[2] = { (u8)(stat() | 0x04), 0x04 };
            s_setloc_pending = 0;
            P1(3, stat(), ACK_DELAY);
            push(5, b, 2, 300000);
            break;
        }
        start_read();
        P1(3, stat(), ACK_DELAY);
        break;
    case 0x07: s_motor = 1; P1(3, stat(), ACK_DELAY); P1(2, stat(), 200000); break;
    case 0x08:
        ui_cd_stopped();
        P1(3, stat(), ACK_DELAY);
        stop_drive();
        s_motor = 0;
        P1(2, stat(), 300000);
        s_motor = 1;
        break;
    case 0x09:
        P1(3, stat(), ACK_DELAY);
        stop_drive();
        P1(2, stat(), s_state == ST_IDLE ? 60000 : 300000);
        break;
    case 0x0A:
        stop_drive();
        s_mode = 0x20;
        s_motor = 1;
        s_muted = 0;
        P1(3, stat(), ACK_DELAY);
        P1(2, stat(), 300000);
        break;
    case 0x0B: s_muted = 1; P1(3, stat(), ACK_DELAY); break;
    case 0x0C: s_muted = 0; P1(3, stat(), ACK_DELAY); break;
    case 0x0D:
        if (pn >= 2) { s_filter_file = p[0]; s_filter_chan = p[1]; }
        P1(3, stat(), ACK_DELAY);
        break;
    case 0x0E:
        if (pn >= 1) s_mode = p[0];
        P1(3, stat(), ACK_DELAY);
        break;
    case 0x0F: { u8 b[5] = { stat(), s_mode, 0, s_filter_file, s_filter_chan }; push(3, b, 5, ACK_DELAY); break; }
    case 0x10: push(3, s_hdr, 8, ACK_DELAY); break;
    case 0x11: {
        int abs = s_cur + 150, track = 1, rel = s_cur;
        u8 b[8];
        lba_to_msf(abs, &b[5], &b[6], &b[7]);
        for (int t = disc_first_track(); t <= disc_last_track(); t++) {
            int tl;
            if (disc_track_start(t, &tl) && s_cur >= tl) { track = t; rel = s_cur - tl; }
        }
        b[0] = int2bcd(track);
        b[1] = 1;
        lba_to_msf(rel, &b[2], &b[3], &b[4]);
        push(3, b, 8, ACK_DELAY);
        break;
    }
    case 0x12: P1(3, stat(), ACK_DELAY); P1(2, stat(), 200000); break;
    case 0x13:
        if (s_guest) { u8 b[3] = { stat(), 1, int2bcd(guest_tracks()) }; push(3, b, 3, ACK_DELAY); break; }
        { u8 b[3] = { stat(), int2bcd(disc_first_track()), int2bcd(disc_last_track()) }; push(3, b, 3, ACK_DELAY); break; }
    case 0x14: {
        int track = pn >= 1 ? bcd2int(p[0]) : 0, tl;
        if (s_guest) {
            const u8 *g = s_guest_sig;
            int n = guest_tracks();
            u8 b[3] = { stat(), 0x00, 0x02 };
            if (track == 0) { b[1] = g[0]; b[2] = g[1]; }
            else if (track >= n) { b[1] = g[4]; b[2] = g[5]; }
            else if (track == 2) { b[1] = g[2]; b[2] = g[3]; }
            push(3, b, 3, ACK_DELAY);
            break;
        }
        int lba = (track == 0 || !disc_track_start(track, &tl)) ? disc_leadout() : tl;
        u8 b[3], ff;
        b[0] = stat();
        lba_to_msf(lba + 150, &b[1], &b[2], &ff);
        push(3, b, 3, ACK_DELAY);
        break;
    }
    case 0x15: case 0x16:
        stop_drive();
        if (s_setloc_pending) { s_cur = s_setloc; s_setloc_pending = 0; }
        P1(3, stat(), ACK_DELAY);
        P1(2, stat(), g_cd_turbo > 1 ? 30000 : 400000);
        break;
    case 0x19:
        if (pn >= 1 && p[0] == 0x20) { u8 b[4] = { 0x94, 0x09, 0x19, 0xC0 }; push(3, b, 4, ACK_DELAY); }
        else P1(3, stat(), ACK_DELAY);
        break;
    case 0x1A: {
        P1(3, stat(), ACK_DELAY);
        u8 b[8] = { 0x02, 0x00, 0x20, 0x00, 'S', 'C', 'E', (u8)s_region };
        push(2, b, 8, 30000);
        break;
    }
    case 0x1E: P1(3, stat(), ACK_DELAY); P1(2, stat(), 300000); break;
    default: {
        u8 b[2] = { (u8)(stat() | 1), 0x40 };
        rt_log("[cd] unknown command 0x%02X\n", cmd);
        push(5, b, 2, ACK_DELAY);
        break;
    }
    }
}

u8 cdrom_read(u32 phys)
{
    switch (phys & 3) {
    case 0:
        return (u8)(s_index | (s_param_n == 0 ? 0x08 : 0) | (s_param_n < 16 ? 0x10 : 0) |
                    (s_resp_r < s_resp_n ? 0x20 : 0) | (s_data_pos < s_data_len ? 0x40 : 0) | (s_busy ? 0x80 : 0));
    case 1: return s_resp_r < s_resp_n ? s_resp[s_resp_r++] : 0;
    case 2: return s_data_pos < s_data_len ? s_data[s_data_pos++] : 0;
    default: return (u8)(((s_index & 1) ? s_irq_flags : s_irq_enable) | 0xE0);
    }
}

void cdrom_write(u32 phys, u8 v)
{
    switch (phys & 3) {
    case 0: s_index = v & 3; break;
    case 1:
        if (s_index == 0) exec_cmd(v);
        else if (s_index == 3) s_vol_new[2] = v;        /* right -> right */
        break;
    case 2:
        if (s_index == 0) { if (s_param_n < 16) s_param[s_param_n++] = v; }
        else if (s_index == 1) {
            s_irq_enable = v & 0x1F;
            if (s_irq_enable & s_irq_flags) irq_raise(2);
        }
        else if (s_index == 2) s_vol_new[0] = v;        /* left -> left */
        else s_vol_new[3] = v;                          /* right -> left */
        break;
    case 3:
        if (s_index == 0) {
            if (v & 0x80) {
                if (s_data_pos >= s_data_len && s_latch_valid) {
                    if (s_mode & 0x20) { memcpy(s_data, s_latch + 12, 2340); s_data_len = 2340; }
                    else { memcpy(s_data, s_latch + 24, 2048); s_data_len = 2048; }
                    s_data_pos = 0;
                }
            } else {
                s_data_pos = s_data_len = 0;
            }
        } else if (s_index == 1) {
            s_irq_flags &= (u8)~(v & 0x1F);
            if (v & 0x40) s_param_n = 0;
            if (!s_irq_flags) {
                s_resp_r = s_resp_n = 0;
                if (s_pq_n && !ev_pending(EV_CDROM)) ev_schedule(EV_CDROM, NEXT_DELAY);
            }
        } else if (s_index == 2) s_vol_new[1] = v;      /* left -> right */
        else if (v & 0x20) {
            memcpy(s_vol, s_vol_new, 4);
            spu_set_cd_mix(s_vol[0], s_vol[1], s_vol[2], s_vol[3]);
        }
        break;
    }
}

void cdrom_dma_read(u32 addr, u32 bytes)
{
    u8 tmp[2352];
    u32 done = 0;
    while (done < bytes) {
        u32 n = bytes - done;
        if (n > sizeof tmp) n = sizeof tmp;
        for (u32 i = 0; i < n; i++) tmp[i] = s_data_pos < s_data_len ? s_data[s_data_pos++] : 0;
        mem_write_block(addr + done, tmp, n);
        done += n;
    }
}

void cdrom_init(void)
{
    s_index = 0;
    s_param_n = 0;
    s_resp_n = s_resp_r = 0;
    s_pq_r = s_pq_n = 0;
    s_irq_flags = 0;
    s_irq_enable = 0x1F;
    s_busy = 0;
    s_state = ST_IDLE;
    s_seeking = 0;
    s_setloc = s_cur = s_setloc_pending = 0;
    s_mode = s_filter_file = s_filter_chan = 0;
    s_data_pos = s_data_len = 0;
    s_latch_valid = 0;
    const char *n = g_boot_exe;
    s_region = (n[2] == 'E') ? 'E' : (n[2] == 'P') ? 'I' : 'A';
}
