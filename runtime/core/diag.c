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

void hotd3_diag_register(void)
{
    static const win32hle_shim mod[] = {{"ExitProcess", diag_ExitProcess}, {0, 0}};
    win32hle_register(mod);
}
