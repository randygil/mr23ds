/* interface between the recompiled game code and the runtime */
#ifndef RECOMP_H
#define RECOMP_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

typedef struct Cpu {
    u32 r[32];
    u32 hi, lo;
    s32 cyc;            /* cycles left until the next scheduled event (see rt_tick) */
    u32 sr, cause, epc, badvaddr;
} Cpu;

typedef void (*FuncPtr)(Cpu *restrict c);

typedef struct FuncEntry {
    u32 addr;
    FuncPtr fn;
} FuncEntry;

/* a block of recompiled code that lives at a fixed address: the boot
   executable (always present) or an overlay the game loads at run time */
typedef struct CodeUnit {
    const char *name;
    u32 base;
    u32 size;
    const FuncEntry *funcs;
    int count;
    const u32 *probes;  /* (offset, FNV-1a) of 32-byte samples of its code */
    int probe_n;
} CodeUnit;

/* generated tables */
extern const CodeUnit g_units[];
extern const int g_unit_count;
extern const char g_boot_exe[];
extern const u32 g_boot_dest, g_boot_size, g_boot_pc, g_boot_gp, g_boot_sp;

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

/* ---- memory ---- */
#define RAM_SIZE 0x200000u
#define RAM_MASK (RAM_SIZE - 1u)

extern u8 g_ram[RAM_SIZE];

u32 mem_rd8_slow(u32 a);
u32 mem_rd16_slow(u32 a);
u32 mem_rd32_slow(u32 a);
void mem_wr8_slow(u32 a, u32 v);
void mem_wr16_slow(u32 a, u32 v);
void mem_wr32_slow(u32 a, u32 v);

/* any address whose physical form is below 8MB is main RAM (mirrored) */
#define IS_RAM(a) (((a) & 0x1F800000u) == 0)
/* the 1KB scratchpad at 0x1F800000 (KUSEG) / 0x9F800000 (KSEG0) */
extern u8 g_scratch[0x400];
#define IS_SCRATCH(a) (((a) & 0x7FFFFC00u) == 0x1F800000u)
#define MEM_INLINE static inline __attribute__((always_inline))

/* the inline part is kept minimal: it is expanded at every load/store of ~14k
   recompiled functions, and code size is what limits the old 3DS (64MB) */
/* g_ram as an opaque register: GCC may otherwise drop the mask for addresses it
   can bound and fold "g_ram - 0x80000000" into a literal, which a 3dsx
   relocation can't represent (top nibble set). The asm is pure, so it is CSE'd. */
MEM_INLINE u8 *ram_base(void)
{
    u8 *p = g_ram;
#ifdef __arm__
    __asm__("" : "+r"(p));
#endif
    return p;
}
#define g_ram (ram_base())

/* guest RAM words get a 32-bit type other than the one the guest registers
   have (u32 is unsigned long here): with -fstrict-aliasing a store to RAM then
   doesn't make the compiler reload every register it holds */
#ifdef RT_TBAA
typedef unsigned int ram32;
#else
typedef u32 ram32;
#endif
#ifdef RT_CALLTRACE
extern u32 g_watch_lo, g_watch_len, g_watchw_lo, g_watchw_len;   /* RT_WATCHW: the same for writes */
void calltrace_dump(const char *what, u32 v);
#endif
MEM_INLINE u32 RD8(u32 a) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) - g_watch_lo < g_watch_len)) calltrace_dump("read", a);
#endif
    if (LIKELY(IS_RAM(a))) return g_ram[a & RAM_MASK];
    return mem_rd8_slow(a);
}
MEM_INLINE u32 RD16(u32 a) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) + 3u - g_watch_lo < g_watch_len)) calltrace_dump("read", a);
#endif
    if (LIKELY(IS_RAM(a))) return *(const u16 *)(g_ram + (a & RAM_MASK));
    return mem_rd16_slow(a);
}
MEM_INLINE u32 RD32(u32 a) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) + 3u - g_watch_lo < g_watch_len)) calltrace_dump("read", a);
#endif
    if (LIKELY(IS_RAM(a))) return *(const ram32 *)(g_ram + (a & RAM_MASK));
    return mem_rd32_slow(a);
}
/* overlay loads are recognized lazily by the dispatcher (see dispatch.c);
   g_watch_lo is only consulted by the bulk helpers */
extern u32 g_watch_lo;

MEM_INLINE void WR8(u32 a, u32 v) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) + 3u - g_watchw_lo < g_watchw_len)) calltrace_dump("write", a);
#endif
    if (LIKELY(IS_RAM(a))) g_ram[a & RAM_MASK] = (u8)v;
    else mem_wr8_slow(a, v);
}
MEM_INLINE void WR16(u32 a, u32 v) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) + 3u - g_watchw_lo < g_watchw_len)) calltrace_dump("write", a);
#endif
    if (LIKELY(IS_RAM(a))) *(u16 *)(g_ram + (a & RAM_MASK)) = (u16)v;
    else mem_wr16_slow(a, v);
}
MEM_INLINE void WR32(u32 a, u32 v) {
#ifdef RT_CALLTRACE
    if (UNLIKELY((a & 0x1FFFFFFFu) + 3u - g_watchw_lo < g_watchw_len)) calltrace_dump("write", a);
#endif
    if (LIKELY(IS_RAM(a))) *(ram32 *)(g_ram + (a & RAM_MASK)) = v;
    else mem_wr32_slow(a, v);
}

#undef g_ram

u32 mem_lwl(u32 cur, u32 a);
u32 mem_lwr(u32 cur, u32 a);
void mem_swl(u32 a, u32 v);
void mem_swr(u32 a, u32 v);

/* bulk helpers used by the runtime (they notify the overlay dispatcher) */
void mem_write_block(u32 addr, const u8 *src, u32 len);
void mem_read_block(u32 addr, u8 *dst, u32 len);
void mem_zero(u32 addr, u32 len);
void mem_init(void);
u8 *mem_scratchpad(void);

/* ---- dispatcher ---- */
void dispatch_call(Cpu *restrict c, u32 addr);   /* call the function at addr and return */
void dispatch_jump(Cpu *restrict c, u32 addr);   /* continue at addr until the current function returns */

/* ---- timing and exceptions (core.c) ---- */
/* the generated code charges guest cycles per run of straight code; when the
   budget runs out the scheduler runs hardware events and delivers interrupts */
#define CYC_BIAS 2

/* a function the runtime may switch off (a "gate" hint of the recompiler) */
#define RT_GATE(name) do { int rt_gate_##name(Cpu *); if (UNLIKELY(rt_gate_##name(c))) return; } while (0)
void rt_tick(Cpu *restrict c);
void rt_idle(Cpu *restrict c);
void rt_poll(Cpu *restrict c, int reg, int cost);
#ifdef RT_PROF
/* PC profiling build: cycles charged per site, reported by function (RT_PROF_FROM/RT_PROF_TO frames) */
typedef struct ProfSite { const char *fn; unsigned long long cyc; struct ProfSite *next; } ProfSite;
void prof_add(ProfSite *s, int n);
#define CYC(n) do { static ProfSite _p = { __func__, 0, 0 }; prof_add(&_p, (n)); c->cyc -= (n) * CYC_BIAS; } while (0)
#define CYCK(n) do { static ProfSite _p = { __func__, 0, 0 }; prof_add(&_p, (n)); if (UNLIKELY((c->cyc -= (n) * CYC_BIAS) < 0)) rt_tick(c); } while (0)
#else
#define CYC(n) (c->cyc -= (n) * CYC_BIAS)
#define CYCK(n) do { if (UNLIKELY((c->cyc -= (n) * CYC_BIAS) < 0)) rt_tick(c); } while (0)
#endif
/* the same in a function that keeps the guest registers in locals (see recomp.py) */
#if 1
#define CYCKL(n) do { if (UNLIKELY((c->cyc -= (n) * CYC_BIAS) < 0)) { RSAVE; rt_tick(c); RLOAD; } } while (0)
#endif
/* bisecting build (-DRT_BISECT): RT_IRANGE=lo-hi interprets the functions that start in the range */
#ifdef RT_BISECT
extern unsigned g_bis_lo, g_bis_n;
void interp_run(Cpu *restrict c, u32 pc);
#define FENTRY(a) do { if (UNLIKELY((u32)((a) - g_bis_lo) < g_bis_n)) { interp_run(c, (a)); return; } } while (0)
#elif defined(RT_CALLTRACE)
/* PC test build: the chain of guest functions that leads to a place in the
   runtime (calltrace_dump), kept by stack pointer */
void calltrace_enter(u32 a, u32 sp);
void calltrace_dump(const char *what, u32 v);
#define FENTRY(a) calltrace_enter((a), c->r[29])
#elif defined(RT_HWPROF)
/* sampling profile on the console: each function leaves its address here and a
   thread on the other core reads it every millisecond (see host_3ds.c) */
extern volatile u32 g_hwprof_pc, g_hwprof_rt;
#define FENTRY(a) (g_hwprof_pc = (a))
#else
/* dxpat.c answers two of the game's functions itself and looks at the arguments of
   those that load a monster; for the rest the test folds away */
int dx_hook(Cpu *c, u32 fn);
#define DX_HOOKED(a) ((a) == 0x8003229Cu || (a) == 0x80032354u || (a) == 0x8003445Cu || (a) == 0x800325A8u || (a) == 0x80032854u     || (a) == 0x80032A50u || (a) == 0x80032BDCu || (a) == 0x80032E14u || (a) == 0x800330C0u || (a) == 0x80033298u     || (a) == 0x80033604u || (a) == 0x800337C0u || (a) == 0x8003394Cu || (a) == 0x80033B18u || (a) == 0x80033CE4u)
#define FENTRY(a) do { if (DX_HOOKED(a) && dx_hook(c, (a))) return; } while (0)
#endif
void rt_syscall(Cpu *restrict c, u32 pc);
void rt_break(Cpu *restrict c, u32 pc);
void rt_badop(Cpu *restrict c, u32 pc);
void rt_set_sr(Cpu *restrict c, u32 v);
void rt_div(Cpu *restrict c, u32 a, u32 b);
void rt_divu(Cpu *restrict c, u32 a, u32 b);

/* ---- GTE ---- */
#include "gte.h"
static inline int gte_condition(void) { return 0; }

#endif
