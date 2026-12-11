#include "rt.h"
#include <stdlib.h>

/* guest address -> recompiled function. The boot executable is always mapped;
   overlay units are mapped while their bytes are verifiably in RAM. Anything
   else runs in the interpreter and is reported so it can be recompiled. */
#define MAP_BITS 15
#define MAP_SIZE (1u << MAP_BITS)

static u32 s_keys[MAP_SIZE];
static FuncPtr s_vals[MAP_SIZE];
static u8 s_active[64];
static u32 s_checked[64];       /* frame at which the unit's signature was last verified */

static inline u32 hash(u32 a) { return ((a >> 2) * 2654435761u) >> (32 - MAP_BITS); }

static void map_put(u32 addr, FuncPtr fn)
{
    u32 h = hash(addr);
    for (;;) {
        if (s_keys[h] == addr || s_keys[h] == 0) { s_keys[h] = addr; s_vals[h] = fn; return; }
        h = (h + 1) & (MAP_SIZE - 1);
    }
}

static inline FuncPtr map_get(u32 addr)
{
    u32 h = hash(addr);
    for (;;) {
        u32 k = s_keys[h];
        if (k == addr) return s_vals[h];
        if (k == 0) return NULL;
        h = (h + 1) & (MAP_SIZE - 1);
    }
}

static void rebuild(void)
{
    memset(s_keys, 0, sizeof s_keys);
    memset(s_vals, 0, sizeof s_vals);
    for (int u = 0; u < g_unit_count; u++) {
        if (!s_active[u]) continue;
        const CodeUnit *cu = &g_units[u];
        for (int i = 0; i < cu->count; i++) if (cu->funcs[i].fn) map_put(cu->funcs[i].addr, cu->funcs[i].fn);
    }
}

/* the unit is in RAM when most of its code samples are (a few may sit on
   data the recompiler mistook for code) */
static int unit_present(const CodeUnit *cu)
{
    int ok = 0;
    if (cu->probe_n < 2) return 0;
    for (int k = 0; k < cu->probe_n; k++) {
        u32 o = (cu->base + cu->probes[k * 2]) & RAM_MASK, h = 2166136261u;
        if (o + 32 > RAM_SIZE) continue;
        for (u32 i = 0; i < 32; i++) { h ^= g_ram[o + i]; h *= 16777619u; }
        ok += h == cu->probes[k * 2 + 1];
    }
    return ok * 4 >= cu->probe_n * 3;
}

/* test aid: RT_NOUNIT=name,name keeps those units interpreted */
static int unit_off(const CodeUnit *cu)
{
#ifndef __3DS__
    static const char *off;
    if (!off) { off = getenv("RT_NOUNIT"); if (!off) off = ""; }
    const char *p = strstr(off, cu->name);
    if (p) { char e = p[strlen(cu->name)]; return e == 0 || e == ','; }
#else
    (void)cu;
#endif
    return 0;
}

#ifdef RT_BISECT
unsigned g_bis_lo, g_bis_n;
#endif

void dispatch_init(void)
{
#ifdef RT_BISECT
    if (getenv("RT_IRANGE")) {
        unsigned hi = 0;
        sscanf(getenv("RT_IRANGE"), "%x-%x", &g_bis_lo, &hi);
        g_bis_n = hi - g_bis_lo;
        rt_log("[dispatch] interpreting %08X-%08X\n", g_bis_lo, hi);
    }
#endif
    memset(s_active, 0, sizeof s_active);
    s_active[0] = 1;
    rebuild();
}

/* overlays come and go: check that what is mapped at addr is still in RAM, and
   look for a unit that matches what is there now */
static FuncPtr slow_find(u32 addr)
{
    int changed = 0;
    for (int u = 1; u < g_unit_count && u < 64; u++) {
        const CodeUnit *cu = &g_units[u];
        if (addr - cu->base >= cu->size) continue;
        if (s_checked[u] == g_frame_count + 1) continue;
        s_checked[u] = g_frame_count + 1;
        if (s_active[u]) {
            if (!unit_present(cu)) { s_active[u] = 0; changed = 1; rt_log("[dispatch] overlay %s gone\n", cu->name); }
        } else if (!unit_off(cu) && unit_present(cu)) {
            /* whatever else claimed this range is no longer there */
            for (int o = 1; o < g_unit_count && o < 64; o++) {
                const CodeUnit *x = &g_units[o];
                if (o != u && s_active[o] && x->base < cu->base + cu->size && cu->base < x->base + x->size) s_active[o] = 0;
            }
            s_active[u] = 1;
            changed = 1;
            rt_log("[dispatch] overlay %s active\n", cu->name);
        }
    }
    if (changed) rebuild();
    return map_get(addr);
}

/* addresses that had to be interpreted, for tools/recomp.py --seeds */
#define MISS_N 4096
static u32 s_miss[MISS_N];
static s8 s_miss_owner[MISS_N];     /* unit that was mapped there at the time, -1 if none */
static int s_miss_n, s_miss_dirty, s_miss_dumps;

static void note_miss(u32 addr)
{
    u32 h = hash(addr) & (MISS_N - 1);
    for (int k = 0; k < 16; k++) {
        int i = (int)((h + k) & (MISS_N - 1));
        if (s_miss[i] == addr) return;
        if (s_miss[i]) continue;
        s_miss[i] = addr;
        s_miss_owner[i] = -1;
        for (int u = 0; u < g_unit_count && u < 64; u++)
            if (s_active[u] && addr - g_units[u].base < g_units[u].size) s_miss_owner[i] = (s8)u;
        s_miss_n++;
        s_miss_dirty = 1;
#ifndef __3DS__
        /* unknown code: keep what RAM looked like, to find the module on the disc (tools/whereis.py) */
        if (s_miss_owner[i] < 0 && s_miss_dumps < 8) {
            char p[300];
            snprintf(p, sizeof p, "%s/miss_%08X.bin", host_data_dir(), addr);
            FILE *f = fopen(p, "wb");
            if (f) { fwrite(g_ram, 1, RAM_SIZE, f); fclose(f); }
            s_miss_dumps++;
        }
#endif
        return;
    }
}

void prof_report(void);

void dispatch_report(void)
{
    prof_report();
    if (!s_miss_dirty) return;
    s_miss_dirty = 0;
    char p[300];
    snprintf(p, sizeof p, "%s/interp_calls.txt", host_data_dir());
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < MISS_N; i++) {
        if (!s_miss[i]) continue;
        const char *owner = s_miss_owner[i] < 0 ? "?" : g_units[s_miss_owner[i]].name;
        fprintf(f, "0x%08X %s\n", s_miss[i], owner);
    }
    fclose(f);
}

static int s_dyn_check;     /* some unit other than the boot executable exists or code was missed */

static int s_interp_all = -1;   /* test aid: interpret everything */

FuncPtr dispatch_find(u32 addr)
{
    if (s_interp_all < 0) s_interp_all = host_test_flag("interp");
    if (s_interp_all) return NULL;
    FuncPtr fn = map_get(addr);
    if (g_unit_count > 1 && addr >= g_units[0].base + g_units[0].size) {
        /* overlay space: the mapping is only trusted for the current frame */
        for (int u = 1; u < g_unit_count && u < 64; u++) {
            const CodeUnit *cu = &g_units[u];
            if (addr - cu->base < cu->size && s_checked[u] != g_frame_count + 1) return slow_find(addr);
        }
    }
    (void)s_dyn_check;
    return fn;
}

void dispatch_call(Cpu *restrict c, u32 addr)
{
    FuncPtr fn = dispatch_find(addr);
    if (LIKELY(fn != NULL)) { fn(c); return; }
    if (addr == 0xA0u || addr == 0xB0u || addr == 0xC0u) { bios_call(c, addr); return; }
    u32 k0 = (addr & 0x1FFFFFFFu) | 0x80000000u;
    if (k0 != addr && (fn = dispatch_find(k0)) != NULL) { fn(c); return; }
    if ((addr & 0x1FFFFFFFu) >= RAM_SIZE * 4 || (addr & 3) || (addr & 0x1FFFFFFFu) < 0x10000u)
        rt_fatal("call to 0x%08X (ra=0x%08X)", addr, c->r[31]);
    note_miss(k0);
    interp_run(c, addr);
}

void dispatch_jump(Cpu *restrict c, u32 addr) { dispatch_call(c, addr); }

#ifdef RT_PROF
static ProfSite *s_sites;
static int s_prof_from = -1, s_prof_to;

void prof_add(ProfSite *s, int n)
{
    if (s_prof_from < 0) {
        s_prof_from = getenv("RT_PROF_FROM") ? atoi(getenv("RT_PROF_FROM")) : 0;
        s_prof_to = getenv("RT_PROF_TO") ? atoi(getenv("RT_PROF_TO")) : 0x7FFFFFFF;
    }
    if ((int)g_frame_count < s_prof_from || (int)g_frame_count >= s_prof_to) return;
    if (!s->cyc && !s->next) { s->next = s_sites ? s_sites : s; s_sites = s; }
    s->cyc += (unsigned)n;
}

void prof_report(void)
{
    /* merge the sites of each function, then print the heaviest */
    typedef struct { const char *fn; unsigned long long cyc; } Row;
    static Row rows[32768];
    int n = 0;
    unsigned long long total = 0;
    for (ProfSite *s = s_sites; s; s = s->next == s ? NULL : s->next) {
        int k;
        for (k = 0; k < n; k++) if (rows[k].fn == s->fn || !strcmp(rows[k].fn, s->fn)) break;
        if (k == n) { if (n == 32768) break; rows[n].fn = s->fn; rows[n].cyc = 0; n++; }
        rows[k].cyc += s->cyc;
        total += s->cyc;
    }
    char p[300];
    snprintf(p, sizeof p, "%s/prof.txt", host_data_dir());
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "total %llu instructions in the window\n", total);
    {
        extern unsigned g_gte_n[4], g_gte_op[64];
        fprintf(f, "gte: %u ops, %u reads, %u writes, %u control writes\n", g_gte_n[0], g_gte_n[1], g_gte_n[2], g_gte_n[3]);
        for (int k = 0; k < 64; k++) if (g_gte_op[k]) fprintf(f, "  gte op %02X: %u\n", k, g_gte_op[k]);
    }
    for (int r = 0; r < 60 && r < n; r++) {
        int best = r;
        for (int k = r + 1; k < n; k++) if (rows[k].cyc > rows[best].cyc) best = k;
        Row t = rows[r]; rows[r] = rows[best]; rows[best] = t;
        fprintf(f, "%6.2f%% %12llu %s\n", 100.0 * (double)rows[r].cyc / (double)(total ? total : 1), rows[r].cyc, rows[r].fn);
    }
    fclose(f);
}
#else
void prof_report(void) {}
#endif
