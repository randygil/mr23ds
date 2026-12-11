#include "rt.h"
#include <stdlib.h>

/* Coroutines for the BIOS threads (OpenTh/ChangeTh): recompiled code keeps its
   call chain on the host stack, so every guest thread needs a host stack. */

#ifdef _WIN32
#include <windows.h>

struct Coro { void *fiber; void (*fn)(void *); void *arg; };
static Coro s_main;
static Coro *s_cur;

static void CALLBACK fiber_entry(void *p)
{
    Coro *co = p;
    co->fn(co->arg);
    rt_fatal("coroutine returned");
}

Coro *coro_main(void)
{
    if (!s_main.fiber) { s_main.fiber = ConvertThreadToFiber(NULL); s_cur = &s_main; }
    return &s_main;
}

Coro *coro_create(void (*fn)(void *), void *arg, u32 stack)
{
    coro_main();
    Coro *co = calloc(1, sizeof *co);
    co->fn = fn;
    co->arg = arg;
    co->fiber = CreateFiber(stack, fiber_entry, co);
    if (!co->fiber) rt_fatal("CreateFiber failed");
    return co;
}

void coro_switch(Coro *to)
{
    if (to == s_cur) return;
    s_cur = to;
    SwitchToFiber(to->fiber);
}

void coro_free(Coro *co)
{
    if (!co || co == &s_main || co == s_cur) return;
    DeleteFiber(co->fiber);
    free(co);
}

#elif defined(__arm__)

struct Coro { void *sp; void *stack; void (*fn)(void *); void *arg; };
static Coro s_main;
static Coro *s_cur;

void coro_swap_asm(void **save_sp, void *new_sp);
void coro_boot_asm(void);

__asm__(
    ".text\n.arm\n.fpu vfp\n.align 2\n"
    ".global coro_swap_asm\n.type coro_swap_asm, %function\n"
    "coro_swap_asm:\n"
    "    push {r4-r11, lr}\n"
    "    vpush {d8-d15}\n"
    "    str sp, [r0]\n"
    "    mov sp, r1\n"
    "    vpop {d8-d15}\n"
    "    pop {r4-r11, pc}\n"
    ".global coro_boot_asm\n.type coro_boot_asm, %function\n"
    "coro_boot_asm:\n"
    "    mov r0, r4\n"
    "    blx r5\n"
    "    b .\n");

static void coro_start(void *p)
{
    Coro *co = p;
    co->fn(co->arg);
    rt_fatal("coroutine returned");
}

Coro *coro_main(void)
{
    if (!s_cur) s_cur = &s_main;
    return &s_main;
}

Coro *coro_create(void (*fn)(void *), void *arg, u32 stack)
{
    coro_main();
    Coro *co = calloc(1, sizeof *co);
    co->stack = malloc(stack);
    if (!co->stack) rt_fatal("no memory for a thread stack");
    co->fn = fn;
    co->arg = arg;
    u32 *top = (u32 *)(((uintptr_t)co->stack + stack) & ~7u);
    u32 *sp = top - 25;                 /* d8-d15 (16 words), r4-r11, pc */
    memset(sp, 0, 25 * 4);
    sp[16] = (u32)(uintptr_t)co;        /* r4 */
    sp[17] = (u32)(uintptr_t)coro_start;/* r5 */
    sp[24] = (u32)(uintptr_t)coro_boot_asm;
    co->sp = sp;
    return co;
}

void coro_switch(Coro *to)
{
    if (to == s_cur) return;
    Coro *from = s_cur;
    s_cur = to;
    coro_swap_asm(&from->sp, to->sp);
}

void coro_free(Coro *co)
{
    if (!co || co == &s_main || co == s_cur) return;
    free(co->stack);
    free(co);
}

#elif defined(__linux__)
/* Linux test host (cache simulation under valgrind) */
#include <ucontext.h>

struct Coro { ucontext_t ctx; void *stack; void (*fn)(void *); void *arg; };
static Coro s_main;
static Coro *s_cur;

static void coro_start(unsigned lo, unsigned hi)
{
    Coro *co = (Coro *)(((uintptr_t)hi << 32) | lo);
    co->fn(co->arg);
    rt_fatal("coroutine returned");
}

Coro *coro_main(void)
{
    if (!s_cur) s_cur = &s_main;
    return &s_main;
}

Coro *coro_create(void (*fn)(void *), void *arg, u32 stack)
{
    coro_main();
    Coro *co = calloc(1, sizeof *co);
    co->stack = malloc(stack);
    if (!co->stack) rt_fatal("no memory for a thread stack");
    co->fn = fn;
    co->arg = arg;
    getcontext(&co->ctx);
    co->ctx.uc_stack.ss_sp = co->stack;
    co->ctx.uc_stack.ss_size = stack;
    co->ctx.uc_link = NULL;
    makecontext(&co->ctx, (void (*)(void))coro_start, 2, (unsigned)(uintptr_t)co, (unsigned)((uintptr_t)co >> 32));
    return co;
}

void coro_switch(Coro *to)
{
    if (to == s_cur) return;
    Coro *from = s_cur;
    s_cur = to;
    swapcontext(&from->ctx, &to->ctx);
}

void coro_free(Coro *co)
{
    if (!co || co == &s_main || co == s_cur) return;
    free(co->stack);
    free(co);
}

#else
#error "coroutines are not implemented for this host"
#endif
