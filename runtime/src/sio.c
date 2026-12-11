#include "rt.h"

/* SIO0: controllers and memory cards, one byte at a time */

static u16 s_stat = 0x05, s_mode, s_ctrl, s_baud;
static u8 s_rx;
static int s_rx_ready;

enum { DEV_NONE, DEV_PAD, DEV_CARD };
static int s_dev, s_step;
static int s_card_cmd, s_card_addr;
static u8 s_card_chk, s_card_prev, s_card_buf[128];
static u8 s_card_flag[2] = { 0x08, 0x08 };

static int slot(void) { return (s_ctrl >> 13) & 1; }

static int trace_on(void)
{
    static int t = -1;
    if (t < 0) t = host_test_flag("siotrace");
    return t;
}
#define TR(...) do { if (UNLIKELY(trace_on())) rt_log(__VA_ARGS__); } while (0)

/* returns the byte sent back; *ackp says whether the device asks for more */
static u8 pad_byte(u8 v, int *ackp)
{
    u16 b = g_pad_state;
    switch (s_step++) {
    case 0: *ackp = 1; return 0xFF;
    case 1:
        if (v != 0x42) { s_dev = DEV_NONE; *ackp = 0; return 0xFF; }
        *ackp = 1;
        return 0x41;
    case 2: *ackp = 1; return 0x5A;
    case 3: *ackp = 1; return (u8)b;
    default: *ackp = 0; s_dev = DEV_NONE; return (u8)(b >> 8);
    }
}

static u8 card_byte(u8 v, int *ackp)
{
    MemCard *mc = &g_card[slot()];
    int st = s_step++;
    *ackp = 1;
    if (st == 0) return 0xFF;
    if (st == 1) {
        s_card_cmd = v;
        if (v != 0x52 && v != 0x57 && v != 0x53) { s_dev = DEV_NONE; *ackp = 0; }
        return s_card_flag[slot()];
    }
    if (st == 2) return 0x5A;
    if (st == 3) return 0x5D;
    if (s_card_cmd == 0x53) {
        static const u8 id[] = { 0x5C, 0x5D, 0x04, 0x00, 0x00, 0x80 };
        if (st - 4 >= 5) { *ackp = 0; s_dev = DEV_NONE; }
        return id[st - 4 < 6 ? st - 4 : 5];
    }
    if (st == 4) { s_card_addr = v << 8; s_card_prev = v; return 0x00; }
    if (st == 5) { s_card_addr |= v; u8 r = s_card_prev; s_card_chk = (u8)((s_card_addr >> 8) ^ s_card_addr); s_card_prev = v; return r; }
    if (s_card_cmd == 0x52) {
        if (st == 6) return 0x5C;
        if (st == 7) return 0x5D;
        if (st == 8) return (u8)(s_card_addr >> 8);
        if (st == 9) {
            mc_frame_read(mc, s_card_addr & 0x3FF, s_card_buf);
            return (u8)s_card_addr;
        }
        if (st < 10 + 128) { u8 d = s_card_buf[st - 10]; s_card_chk ^= d; return d; }
        if (st == 138) return s_card_chk;
        *ackp = 0;
        s_dev = DEV_NONE;
        return 0x47;
    }
    /* write */
    if (st < 6 + 128) { u8 r = s_card_prev; s_card_buf[st - 6] = v; s_card_chk ^= v; s_card_prev = v; return r; }
    if (st == 134) { u8 r = s_card_prev; s_card_prev = (u8)(v == s_card_chk ? 0x47 : 0x4E); return r; }
    if (st == 135) return 0x5C;
    if (st == 136) return 0x5D;
    *ackp = 0;
    s_dev = DEV_NONE;
    if (s_card_prev == 0x47) {
        mc_frame_write(mc, s_card_addr & 0x3FF, s_card_buf);
        s_card_flag[slot()] = 0;
    }
    return s_card_prev;
}

static void exchange(u8 v)
{
    int ack = 0;
    u8 r = 0xFF;
    if (!(s_ctrl & 2)) { s_dev = DEV_NONE; }
    else if (s_dev == DEV_NONE) {
        s_step = 0;
        if (v == 0x01 && slot() == 0) { s_dev = DEV_PAD; r = pad_byte(v, &ack); }
        else if (v == 0x81 && g_card[slot()].enabled) { s_dev = DEV_CARD; r = card_byte(v, &ack); }
    }
    else if (s_dev == DEV_PAD) r = pad_byte(v, &ack);
    else r = card_byte(v, &ack);
    s_rx = r;
    s_rx_ready = 1;
    if (ack) ev_schedule(EV_SIO, 700);
}

void sio_event(void)
{
    s_stat |= 0x200;
    TR("[sio] f%u ack irq ctrl=%04X\n", (unsigned)g_frame_count, s_ctrl);
    if (s_ctrl & 0x1000) irq_raise(7);
}

u32 sio_read(u32 phys)
{
    switch (phys & 0x1F) {
    case 0x00: { u8 r = s_rx_ready ? s_rx : 0xFF; s_rx_ready = 0; return r; }
    case 0x04: return (u32)(s_stat | (s_rx_ready ? 2 : 0));
    case 0x08: return s_mode;
    case 0x0A: return s_ctrl;
    case 0x0E: return s_baud;
    }
    return 0;
}

void sio_write(u32 phys, u32 v)
{
    switch (phys & 0x1F) {
    case 0x00: exchange((u8)v); TR("[sio] f%u tx %02X rx %02X dev %d step %d\n", (unsigned)g_frame_count, v & 0xFF, s_rx, s_dev, s_step); break;
    case 0x08: s_mode = (u16)v; break;
    case 0x0A:
        TR("[sio] f%u ctrl %04X ra=%08X sr=%08X imask=%03X\n", (unsigned)g_frame_count, v & 0xFFFF, g_cpu.r[31], g_cpu.sr, irq_read_mask());
        s_ctrl = (u16)v;
        if (v & 0x10) s_stat &= (u16)~0x200;
        if (v & 0x40) { s_ctrl = 0; s_stat = 0x05; s_dev = DEV_NONE; s_rx_ready = 0; ev_cancel(EV_SIO); }
        if (!(s_ctrl & 2)) s_dev = DEV_NONE;
        break;
    case 0x0E: s_baud = (u16)v; break;
    }
}
