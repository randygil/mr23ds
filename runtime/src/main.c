#include "rt.h"
#include <stdlib.h>

int rt_main(const char *cue_path)
{
    rt_log("[rt] mr23ds runtime\n");
    mem_init();
    core_init();
    gpu_init();
    spu_init();
    xa_reset();
    mdec_init();
    cdrom_init();
    bios_init();
    dispatch_init();

    if (!disc_open(cue_path)) rt_fatal("could not open disc image:\n%s", cue_path);

    char path[300];
    snprintf(path, sizeof path, "%s/carda.sav", host_data_dir());
    mc_load(&g_card[0], path);
    g_card[1].enabled = 0;

    rt_log("[rt] card loaded\n");
    host_audio_init();
    rt_log("[rt] audio ready\n");

    u32 size;
    u8 *exe = iso_read_file(g_boot_exe, &size);
    if (!exe) rt_fatal("boot file not found on the disc: %s", g_boot_exe);
    u32 n = g_boot_size;
    if (0x800 + n > size) n = size - 0x800;
    mem_write_block(g_boot_dest, exe + 0x800, n);
    free(exe);

    Cpu *c = &g_cpu;
    memset(c->r, 0, sizeof c->r);
    c->sr = 0x401;          /* interrupts enabled, as the shell leaves them */
    c->r[28] = g_boot_gp;
    c->r[29] = g_boot_sp;
    c->r[30] = g_boot_sp;
    c->r[4] = 1;
#ifdef __3DS__
    {
        /* measurement: what a recompiled instruction costs when everything it
           touches is in the caches. The game's own copy routine (17 instructions
           a turn, 12 of them memory accesses) over 4.8 KB, 500 times. */
        void f_80016EAC(Cpu *restrict c);
        static u8 zero[0x3000];
        u8 hd[0x14] = { 0 };
        hd[8] = 0x00; hd[9] = 0x10; hd[10] = 0x18; hd[11] = 0x80;      /* from 0x80181000 */
        hd[12] = 0x00; hd[13] = 0x30; hd[14] = 0x18; hd[15] = 0x80;    /* to 0x80183000 */
        hd[16] = 0x20; hd[17] = 0x03;                                   /* 800 words of six bytes */
        mem_write_block(0x80180000u, hd, sizeof hd);
        const s32 cyc = c->cyc;
        u64 t0 = host_ticks_us();
        for (int k = 0; k < 500; k++) { c->cyc = 0x40000000; c->r[4] = 0x80180000u; f_80016EAC(c); }
        u64 t1 = host_ticks_us();
        c->cyc = cyc;
        memset(c->r, 0, sizeof c->r);
        c->r[28] = g_boot_gp; c->r[29] = g_boot_sp; c->r[30] = g_boot_sp; c->r[4] = 1;
        mem_write_block(0x80180000u, zero, 0x14);
        mem_write_block(0x80183000u, zero, sizeof zero);
        rt_log("[cal] recompiled code, all in cache: %u ns an instruction\n", (unsigned)((t1 - t0) * 1000u / (500u * 400u * 17u)));
    }
#endif
    rt_log("[rt] boot %s pc=0x%08X size=%u/%u\n", g_boot_exe, g_boot_pc, n, size);
    dispatch_call(c, g_boot_pc);
    rt_log("[rt] game returned\n");
    return 0;
}
