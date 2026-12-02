/*
 * kernel_extra.c - the kernel32 calls hod3pc.exe makes that win32hle does not answer: scheduling hints that mean
 * nothing to Android's scheduler (the threads keep the priorities SetThreadPriority gives them in win32hle).
 */
#include "win32hle.h"

static void SetThreadPriorityBoost(void) { RET(1, 2); }                          /* (thread, disable) -> TRUE */
static void GetThreadPriorityBoost(void) { if (A32(1)) MEM32(A32(1)) = 0; RET(1, 2); }
static void SetProcessPriorityBoost(void) { RET(1, 2); }
static void GetProcessPriorityBoost(void) { if (A32(1)) MEM32(A32(1)) = 0; RET(1, 2); }
static void SetThreadIdealProcessor(void) { RET(0, 2); }                         /* the previous ideal processor */
/* affinity: every thread may run on any core (the previous mask: all of the first 8) */
static void SetThreadAffinityMask(void) { RET(0xFFu, 2); }
static void SetProcessAffinityMask(void) { RET(1, 2); }
static void GetProcessAffinityMask(void) { if (A32(1)) MEM32(A32(1)) = 0xFFu; if (A32(2)) MEM32(A32(2)) = 0xFFu; RET(1, 3); }

/* SuspendThread: the suspend count of win32hle's thread object (kernel32_crt.c's struct thread_arg, the same
 * layout), which ResumeThread counts down; the previous count back, as Windows answers. A thread not started yet
 * waits for it to reach 0 (win32hle's trampoline); one already running is NOT stopped (known limitation: CRI ADX
 * suspends its server threads around its own critical work, and win32hle runs one guest thread at a time anyway). */
struct thread_arg_view { uint32_t start, param, tid; volatile int suspend, done; uint32_t code; };
static void SuspendThread(void)
{
    struct thread_arg_view* a = (struct thread_arg_view*)hle_handle_obj(A32(0), HLE_H_THREAD);
    if (!a) RET(0xFFFFFFFFu, 1);
    int prev = a->suspend;
    a->suspend = prev + 1;
    RET((uint32_t)prev, 1);
}

void hotd3_kernel_extra_register(void)
{
    static const win32hle_shim mod[] = {
        {"SetThreadPriorityBoost", SetThreadPriorityBoost}, {"GetThreadPriorityBoost", GetThreadPriorityBoost},
        {"SetProcessPriorityBoost", SetProcessPriorityBoost}, {"GetProcessPriorityBoost", GetProcessPriorityBoost},
        {"SetThreadIdealProcessor", SetThreadIdealProcessor}, {"SetThreadAffinityMask", SetThreadAffinityMask},
        {"SetProcessAffinityMask", SetProcessAffinityMask}, {"GetProcessAffinityMask", GetProcessAffinityMask}, {0, 0}};
    win32hle_register(mod);
}
