/*
 * sample_profiler.c - where the CPU goes, from inside the app (no root, no perf events): a SIGPROF timer samples the
 * program counter of whichever thread is running. Every 10 s the hottest addresses go to the log, named by library
 * and symbol, libmain.so's as offsets for llvm-symbolizer on the unstripped library ("[prof] self ..."). Samples in
 * libc (or the vDSO) also count their first caller outside it, found through LR and the frame-pointer chain
 * ("[prof] libc-caller ..."): who calls mmap, memcpy or the futex.
 * Started only on request (--profile 1 in extra_args).
 */
#include <dlfcn.h>
#include <link.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>

#define SLOTS (1u << 16)
static int g_started;
static uintptr_t g_key[SLOTS], g_ckey[SLOTS];
static uint32_t g_count[SLOTS], g_ccount[SLOTS];
static volatile uint32_t g_total;
static uintptr_t g_libc_lo, g_libc_hi;

static void count(uintptr_t* keys, uint32_t* counts, uintptr_t a)
{
    uint32_t h = (uint32_t)((a >> 2) * 2654435761u) & (SLOTS - 1);
    for (uint32_t i = 0; i < 64; i++, h = (h + 1) & (SLOTS - 1)) {
        uintptr_t k = __atomic_load_n(&keys[h], __ATOMIC_RELAXED);
        if (k == a + 1 || (!k && __atomic_compare_exchange_n(&keys[h], &k, a + 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            || k == a + 1) {
            __atomic_add_fetch(&counts[h], 1, __ATOMIC_RELAXED);
            return;
        }
    }
}

/* libc, or the vDSO / kernel-side high addresses */
static int in_libc(uintptr_t a) { return (a >= g_libc_lo && a < g_libc_hi) || a >= 0x7f00000000ull; }

static void on_sample(int sig, siginfo_t* info, void* context)
{
    (void)sig, (void)info;
    ucontext_t* uc = (ucontext_t*)context;
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
    __atomic_add_fetch(&g_total, 1, __ATOMIC_RELAXED);
    count(g_key, g_count, pc);
    if (!in_libc(pc)) return;
    uintptr_t caller = (uintptr_t)uc->uc_mcontext.regs[30], sp = (uintptr_t)uc->uc_mcontext.sp;
    uintptr_t fp = (uintptr_t)uc->uc_mcontext.regs[29];
    for (int depth = 0; depth < 8 && in_libc(caller); depth++) {
        if ((fp & 7) || fp < sp || fp - sp > (1u << 20)) break;
        caller = ((uintptr_t*)fp)[1];
        fp = ((uintptr_t*)fp)[0];
    }
    count(g_ckey, g_ccount, caller);
}

static void name(const char* tag, uintptr_t pc, uint32_t n)
{
    Dl_info d;
    if (dladdr((void*)pc, &d) && d.dli_fname) {
        const char* lib = strrchr(d.dli_fname, '/');
        lib = lib ? lib + 1 : d.dli_fname;
        if (strstr(lib, "libmain.so"))
            fprintf(stderr, "[prof] %s libmain 0x%zx %u\n", tag, (size_t)(pc - (uintptr_t)d.dli_fbase), n);
        else
            fprintf(stderr, "[prof] %s %s %s+0x%zx %u\n", tag, lib, d.dli_sname ? d.dli_sname : "?",
                    (size_t)(pc - (uintptr_t)(d.dli_saddr ? d.dli_saddr : d.dli_fbase)), n);
    } else fprintf(stderr, "[prof] %s ? 0x%zx %u\n", tag, (size_t)pc, n);
}

static void top(const char* tag, uintptr_t* keys, uint32_t* counts, int n)
{
    for (; n > 0; n--) {
        uint32_t best = 0, at = 0;
        for (uint32_t i = 0; i < SLOTS; i++) if (counts[i] > best) best = counts[i], at = i;
        if (!best) break;
        name(tag, keys[at] - 1, best);
        counts[at] = 0;
    }
}

/* the hottest addresses, then cleared (called from the game's thread, at Present) */
void hotd3_profile_report(void)
{
    static time_t last;
    if (!g_started || time(NULL) - last < 10) return;
    last = time(NULL);
    fprintf(stderr, "[prof] %u samples\n", g_total);
    top("self", g_key, g_count, 40);
    top("libc-caller", g_ckey, g_ccount, 30);
    memset(g_count, 0, sizeof g_count), memset(g_key, 0, sizeof g_key);
    memset(g_ccount, 0, sizeof g_ccount), memset(g_ckey, 0, sizeof g_ckey);
    g_total = 0;
}

static int libc_range(struct dl_phdr_info* info, size_t size, void* data)
{
    (void)size, (void)data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, "/libc.so")) return 0;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr)* ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD) continue;
        uintptr_t lo = info->dlpi_addr + ph->p_vaddr, hi = lo + ph->p_memsz;
        if (!g_libc_lo || lo < g_libc_lo) g_libc_lo = lo;
        if (hi > g_libc_hi) g_libc_hi = hi;
    }
    return 1;
}

void hotd3_profile_start(void)
{
    dl_iterate_phdr(libc_range, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_sample;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, NULL);
    struct itimerval t = {{0, 1000}, {0, 1000}};   /* every millisecond of CPU time */
    setitimer(ITIMER_PROF, &t, NULL);
    g_started = 1;
    fprintf(stderr, "[prof] sampling every 1 ms of CPU time (libc %zx-%zx)\n", (size_t)g_libc_lo, (size_t)g_libc_hi);
}
