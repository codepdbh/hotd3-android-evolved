/*
 * diag.c - diagnostics registered ahead of win32hle's own shims (the first registration of a name wins).
 * ExitProcess: before exiting, the return addresses into the game's code still on the guest stack (the chain of
 * calls that decided to quit), so an early exit names where it came from.
 */
#include <stdio.h>
#include <stdlib.h>
#include "win32hle.h"

static void diag_ExitProcess(void)
{
    uint32_t code = A32(0);
    fprintf(stderr, "[hotd3] ExitProcess(%u); guest stack return addresses (newest first):", code);
    int shown = 0;
    for (uint32_t a = g_esp; a < g_esp + 0x2000 && shown < 24; a += 4) {
        uint32_t v = MEM32(a);
        if (v >= 0x00401000u && v < 0x00549000u && MEM8(v - 5) == 0xE8) {   /* after a `call rel32` */
            fprintf(stderr, " %08X", v);
            shown++;
        }
    }
    fprintf(stderr, "\n");
    fflush(stderr);
    exit((int)code);
}

/* win32hle's own shim of that name (its kernel32 table), to forward to after logging */
#include <string.h>
static recomp_func_t original(const char* name)
{
    for (const win32hle_shim* s = win32hle_kernel32; s->name; s++)
        if (!strcmp(s->name, name)) return s->fn;
    return NULL;
}

/* VirtualAlloc(addr, size, type, protect) / VirtualFree(addr, size, type), logged with HOTD3_TRACE_VM */
static int trace_vm(void) { static int t = -1; if (t < 0) t = getenv("HOTD3_TRACE_VM") != NULL; return t; }
static void diag_VirtualAlloc(void)
{
    static recomp_func_t real;
    if (!real) real = original("VirtualAlloc");
    uint32_t addr = A32(0), size = A32(1), type = A32(2), prot = A32(3), ret = MEM32(g_esp);
    real();
    if (trace_vm() || !g_eax)
        fprintf(stderr, "[vm] VirtualAlloc(0x%08X, %u KB, type 0x%X, prot 0x%X) from 0x%08X -> 0x%08X\n", addr, size >> 10,
                type, prot, ret, g_eax);
}
static void diag_VirtualFree(void)
{
    static recomp_func_t real;
    if (!real) real = original("VirtualFree");
    if (trace_vm()) fprintf(stderr, "[vm] VirtualFree(0x%08X, %u KB, type 0x%X)\n", A32(0), A32(1) >> 10, A32(2));
    real();
}

void hotd3_diag_register(void)
{
    static const win32hle_shim mod[] = {{"ExitProcess", diag_ExitProcess}, {"VirtualAlloc", diag_VirtualAlloc},
                                        {"VirtualFree", diag_VirtualFree}, {0, 0}};
    win32hle_register(mod);
}
