#include "rt.h"
#include <stdlib.h>

/* <data>/dxmon.pat (tools/mkdxpat.py): the monsters of Monster Rancher 2 DX the
   US disc has no files for.

   The game finds a monster's files by the place of its (main, sub) pair in the
   lists at 0x800113B8, and a new pair moves the ones after it.  So the patch
   carries new lists, which go in memory the game leaves alone, the new values
   of their pointers, and the areas of the disc the new places reach: what one
   of the game's twelve functions that load a monster asks of them is moved to
   sectors past the end of the disc, where the patch says what is: one of the
   disc's sectors or one of its own.  (The file table itself stays as it is:
   the game takes the length of a file from the entry after it.)

   The species names are another matter: the game takes them from tables of 13
   bytes a name (each overlay its own copy) by the place of the pair in the old
   lists, so f_8003229C and its inverse keep answering from the old lists and a
   new pair gets the index that lands on its name, kept here in memory. */

typedef struct { u32 v, n, src, kind; } Ext;
typedef struct { u32 addr, old, val; } Poke;
typedef struct { u32 m0, m1, at, n, to; } Area;

int g_dxpat;
static Ext *s_ext;
static int s_next;
static Poke *s_poke;
static int s_npoke;
static Area s_area[8];
static int s_narea;
static u32 s_loading = 0xFF;     /* the main breed the last loader was called for */
static u8 *s_lists;
static u32 s_lists_len, s_lists_at;
static u8 s_names[16][16];
static int s_nnames;
static u8 *s_blob;
static u32 s_nblob;

#define OLD_LISTS 0x1145Cu       /* the pairs as the exe has them, FF at the end */
#define NAMES_AT  0x4800u        /* 13 copies, 129 bytes apart: one fits any table's step of 13 */

void dxpat_load(void)
{
    char p[400];
    u32 hd[9];
    snprintf(p, sizeof p, "%s/dxmon.pat", host_data_dir());
    FILE *f = fopen(p, "rb");
    if (!f) return;
    if (fread(hd, 4, 9, f) != 9 || memcmp(hd, "MR2X", 4) || hd[1] != 2 || hd[2] > 4096 || hd[3] > 8192 || hd[4] > 256
        || hd[5] > 4096 || (hd[5] & 3) || hd[7] > 16 || hd[8] > 8) { fclose(f); rt_log("[dxmon] dxmon.pat is not a patch\n"); return; }
    s_ext = malloc((hd[2] + 1) * sizeof *s_ext);
    s_poke = malloc((hd[4] + 1) * sizeof *s_poke);
    s_lists = malloc(hd[5] + 4);
    s_blob = malloc((size_t)hd[3] * 2048 + 4);
    if (!s_ext || !s_poke || !s_lists || !s_blob
        || fread(s_ext, sizeof *s_ext, hd[2], f) != hd[2] || fread(s_poke, sizeof *s_poke, hd[4], f) != hd[4] || fread(s_area, sizeof *s_area, hd[8], f) != hd[8]
        || fread(s_lists, 1, hd[5], f) != hd[5] || fread(s_names, 16, hd[7], f) != hd[7]
        || fread(s_blob, 2048, hd[3], f) != hd[3]) {
        fclose(f);
        rt_log("[dxmon] dxmon.pat is cut short or does not fit in memory\n");
        return;
    }
    fclose(f);
    s_next = (int)hd[2];
    s_nblob = hd[3];
    s_npoke = (int)hd[4];
    s_lists_len = hd[5];
    s_lists_at = hd[6] & 0x1FFFFFu;
    s_nnames = (int)hd[7];
    s_narea = (int)hd[8];
    g_dxpat = 1;
    rt_log("[dxmon] patch: %d monsters, %u sectors\n", s_nnames, (unsigned)s_nblob);
}

/* the sector of the disc that is at <lba>, or the 2048 bytes that are */
int dxpat_map(int lba, const u8 **data)
{
    static const u8 zero[2048];
    int lo = 0, hi = s_next - 1;
    *data = NULL;
    if (s_next == 0 || (u32)lba < s_ext[0].v) return lba;
    while (lo < hi) {
        int m = (lo + hi + 1) >> 1;
        if (s_ext[m].v <= (u32)lba) lo = m; else hi = m - 1;
    }
    const Ext *e = &s_ext[lo];
    u32 d = (u32)lba - e->v;
    if (d >= e->n) return lba;
    if (e->kind == 0) return (int)(e->src + d);
    *data = e->kind == 1 && e->src + d < s_nblob ? s_blob + (size_t)(e->src + d) * 2048 : zero;
    return lba;
}

/* every frame: the game's tables as the patch wants them (the file table comes
   from the disc when the game starts; the rest is in the exe) */
void dxpat_tick(void)
{
    if (!g_dxpat) return;
    u8 *ram = g_ram;
    if (memcmp(ram + s_lists_at, s_lists, s_lists_len)) memcpy(ram + s_lists_at, s_lists, s_lists_len);
    if (ram[NAMES_AT] != s_names[0][2] || ram[NAMES_AT + 12 * 129] != s_names[0][2])
        for (int r = 0; r < 13; r++)
            for (int k = 0; k < s_nnames; k++) memcpy(ram + NAMES_AT + 129 * r + 13 * k, s_names[k] + 2, 13);
    for (int i = 0; i < s_npoke; i++) {
        u32 at = s_poke[i].addr & 0x1FFFFFu, v;
        memcpy(&v, ram + at, 4);
        if (v == s_poke[i].old) memcpy(ram + at, &s_poke[i].val, 4);
    }
}

int dxpat_has(int main, int sub)
{
    for (int k = 0; k < s_nnames; k++)
        if (s_names[k][0] == main && s_names[k][1] == sub) return 1;
    return 0;
}

/* the game has files for this pair: its own, or the patch's */
int dxpat_can(int main, int sub)
{
    const u8 *t = g_ram + OLD_LISTS;
    if (t[2] != 0 || t[3] != 1) return 1;        /* the exe is not in memory yet */
    for (int i = 0; t[2 * i] != 0xFF; i++)
        if (t[2 * i] == main && t[2 * i + 1] == sub) return 1;
    return g_dxpat && dxpat_has(main, sub);
}

/* the index that makes <table> + 13 * index the name of the new monster <k> */
static u32 name_index(u32 table, int k)
{
    for (u32 r = 0; r < 13; r++) {
        u32 a = 0x80000000u + NAMES_AT + 129 * r + 13 * (u32)k;
        s32 d = (s32)(a - table);
        if (d % 13 == 0) return (u32)(d / 13);
    }
    return 0;
}

/* f_8003229C (pair -> its place) and f_80032354 (place -> pair), on the lists
   the game came with; the twelve loaders (their first argument is the main
   breed) and f_8003445C, which they call with the sector to read.  Returns 0 to
   let the game's own run. */
int dx_hook(Cpu *c, u32 fn)
{
    if (!g_dxpat) return 0;
    if (fn == 0x8003445Cu) {
        for (int i = 0; i < s_narea; i++) {
            const Area *a = &s_area[i];
            if (s_loading >= a->m0 && s_loading <= a->m1 && c->r[4] - a->at < a->n) { c->r[4] = a->to + (c->r[4] - a->at); break; }
        }
        return 0;
    }
    if (fn != 0x8003229Cu && fn != 0x80032354u) { s_loading = c->r[4]; return 0; }
    const u8 *t = g_ram + OLD_LISTS;
    if (fn == 0x8003229Cu) {
        u32 m = c->r[4], s = c->r[5];
        int k, i, first = -1;
        for (k = 0; k < s_nnames; k++)
            if (s_names[k][0] == m && s_names[k][1] == s) break;
        c->r[2] = 0xFFFFFFFFu;
        for (i = 0; t[2 * i] != 0xFF; i++) {
            if (t[2 * i] != m) continue;
            if (first < 0) first = i;
            if (t[2 * i + 1] == s) { c->r[2] = (u32)i; return 1; }
        }
        if (k == s_nnames) return 1;
        u32 table = 0;
        switch (c->r[31]) {
        case 0x800CD2F8u: table = 0x800D3384u; break;
        case 0x800D0274u: case 0x800D2850u: case 0x800D28D8u:
        case 0x800E6514u: case 0x800E65ACu: case 0x800E65F4u: table = 0x800EBBE8u; break;
        case 0x800D26CCu: table = c->r[23]; break;
        case 0x800E79D0u: table = 0x800F1228u; break;
        case 0x801869F4u: table = 0x8018840Cu; break;
        }
        /* a caller that is not known to index names: the place of one of its breed */
        c->r[2] = table ? name_index(table, k) : (u32)(first < 0 ? 0 : first);
        return 1;
    }
    if (fn == 0x80032354u) {
        u32 n = c->r[4], i;
        for (i = 0; i < n && t[2 * i] != 0xFF; i++) ;
        u32 a = t[2 * i], b = a == 0xFF ? 0xFF : t[2 * i + 1];
        WR32(c->r[5], a);
        WR32(c->r[6], b);
        c->r[2] = b;
        return 1;
    }
    return 0;
}
