#include "rt.h"

/* ---------------- memory card ---------------- */
MemCard g_card[2];

#define MC_FR 0x80
#define MC_BLK 0x2000
#define MC_DIR 15

static void mc_fix(MemCard *mc, int o)
{
    u8 x = 0;
    for (int i = 0; i < 0x7F; i++) x ^= mc->d[o + i];
    mc->d[o + 0x7F] = x;
}

void mc_flush(MemCard *mc)
{
    FILE *f = fopen(mc->path, "wb");
    if (!f) { rt_log("[mc] cannot write %s\n", mc->path); return; }
    fwrite(mc->d, 1, sizeof mc->d, f);
    fclose(f);
}

void mc_format(MemCard *mc)
{
    memset(mc->d, 0, sizeof mc->d);
    mc->d[0] = 0x4D; mc->d[1] = 0x43; mc_fix(mc, 0);
    for (int i = 1; i <= MC_DIR; i++) { int o = i * MC_FR; mc->d[o] = 0xA0; mc->d[o + 8] = 0xFF; mc->d[o + 9] = 0xFF; mc_fix(mc, o); }
    for (int i = 16; i <= 35; i++) { int o = i * MC_FR; mc->d[o] = mc->d[o + 1] = mc->d[o + 2] = mc->d[o + 3] = 0xFF; mc->d[o + 8] = 0xFF; mc->d[o + 9] = 0xFF; mc_fix(mc, o); }
    mc_flush(mc);
}

void mc_load(MemCard *mc, const char *path)
{
    snprintf(mc->path, sizeof mc->path, "%s", path);
    mc->enabled = 1;
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t n = fread(mc->d, 1, sizeof mc->d, f);
        fclose(f);
        if (n == sizeof mc->d) return;
    }
    mc_format(mc);
}

static void mc_name(MemCard *mc, int b, char *out)
{
    int o = b * MC_FR + 0x0A, n = 0;
    while (n < 20 && mc->d[o + n]) { out[n] = (char)mc->d[o + n]; n++; }
    out[n] = 0;
}

int mc_file_size(MemCard *mc, int b) { int v; memcpy(&v, mc->d + b * MC_FR + 4, 4); return v; }

int mc_find(MemCard *mc, const char *name)
{
    char n[21];
    for (int b = 1; b <= MC_DIR; b++) {
        if (mc->d[b * MC_FR] != 0x51) continue;
        mc_name(mc, b, n);
        if (!strcmp(n, name)) return b;
    }
    return 0;
}

int mc_chain(MemCard *mc, int first, int *out, int max)
{
    int n = 0, b = first, guard = 0;
    while (b >= 1 && b <= MC_DIR && guard++ < MC_DIR && n < max) {
        out[n++] = b;
        int next = mc->d[b * MC_FR + 8] | (mc->d[b * MC_FR + 9] << 8);
        if (next == 0xFFFF) break;
        b = next + 1;
    }
    return n;
}

int mc_create(MemCard *mc, const char *name, int blocks)
{
    if (blocks < 1) blocks = 1;
    if (mc_find(mc, name)) return 0;
    int fr[MC_DIR], nf = 0;
    for (int b = 1; b <= MC_DIR && nf < blocks; b++) if (mc->d[b * MC_FR] == 0xA0) fr[nf++] = b;
    if (nf < blocks) return 0;
    for (int i = 0; i < blocks; i++) {
        int b = fr[i], o = b * MC_FR;
        memset(mc->d + o, 0, MC_FR);
        mc->d[o] = (u8)(i == 0 ? 0x51 : i == blocks - 1 ? 0x53 : 0x52);
        int next = i == blocks - 1 ? 0xFFFF : fr[i + 1] - 1;
        mc->d[o + 8] = (u8)next; mc->d[o + 9] = (u8)(next >> 8);
        if (i == 0) {
            int sz = blocks * MC_BLK;
            memcpy(mc->d + o + 4, &sz, 4);
            int len = (int)strlen(name);
            for (int k = 0; k < len && k < 20; k++) mc->d[o + 0x0A + k] = (u8)name[k];
        }
        mc_fix(mc, o);
        memset(mc->d + b * MC_BLK, 0, MC_BLK);
    }
    mc_flush(mc);
    return fr[0];
}

void mc_frame_read(MemCard *mc, int frame, u8 *dst)
{
    if ((unsigned)frame < sizeof mc->d / MC_FR) memcpy(dst, mc->d + frame * MC_FR, MC_FR);
}

void mc_frame_write(MemCard *mc, int frame, const u8 *src)
{
    if ((unsigned)frame >= sizeof mc->d / MC_FR) return;
    memcpy(mc->d + frame * MC_FR, src, MC_FR);
    mc_flush(mc);
}

u8 mc_read_byte(MemCard *mc, const int *chain, int n, int pos)
{
    int bi = pos / MC_BLK, off = pos % MC_BLK;
    return bi < n ? mc->d[chain[bi] * MC_BLK + off] : 0;
}

void mc_write_byte(MemCard *mc, const int *chain, int n, int pos, u8 v)
{
    int bi = pos / MC_BLK, off = pos % MC_BLK;
    if (bi < n) mc->d[chain[bi] * MC_BLK + off] = v;
}

void mc_delete(MemCard *mc, const char *name)
{
    int first = mc_find(mc, name);
    if (!first) return;
    int ch[MC_DIR];
    int n = mc_chain(mc, first, ch, MC_DIR);
    for (int i = 0; i < n; i++) { mc->d[ch[i] * MC_FR] = 0xA0; mc_fix(mc, ch[i] * MC_FR); }
    mc_flush(mc);
}

static int mc_glob(const char *pat, const char *name)
{
    if (!*pat) return 1;
    for (; *pat; pat++, name++) {
        if (*pat == '*') return 1;
        if (!*name) return 0;
        if (*pat != '?' && *pat != *name) return 0;
    }
    return *name == 0;
}

int mc_match(MemCard *mc, const char *pattern, char names[][21], int *sizes, int max)
{
    int n = 0;
    for (int b = 1; b <= MC_DIR && n < max; b++) {
        if (mc->d[b * MC_FR] != 0x51) continue;
        mc_name(mc, b, names[n]);
        if (!mc_glob(pattern, names[n])) continue;
        sizes[n] = mc_file_size(mc, b);
        n++;
    }
    return n;
}

/* ---------------- bug fixes from patches/qol/FunctionFixes.cs ---------------- */
