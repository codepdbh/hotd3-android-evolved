/*
 * eh_hle.c - the lifted code's exception frames and the game's own setjmp / longjmp, for the win32hle host
 * (native32 has these in eh32.c; win32hle has none).
 *
 * Frames (recomp_types.h RECOMP_EH_FRAME): every lifted body with a landing pad pushes one on this thread's list
 * and pops it on the way out. A guest longjmp finds the newest frame entered above the stack address setjmp saved
 * (its caller's frame), drops the newer ones, and jumps into it at the instruction after the setjmp call.
 *
 * hod3pc.exe links its CRT: _setjmp3 is at 0x535018 and longjmp at 0x534F9C. scripts/generate_recomp.py renames
 * their lifted bodies, so these two are the ones every direct call reaches; the lifter gave each setjmp call site
 * a resume point (patches/pcrecomp-hotd3.patch). Used by the game's task switcher and its decoders.
 */
#include <stdio.h>
#include <stdlib.h>
#include "recomp_types.h"

static __thread recomp_ehframe_t* t_top;

void recomp_eh_push(recomp_ehframe_t* f)
{
    f->prev = t_top;
    t_top = f;
}

void recomp_eh_pop(recomp_ehframe_t* f)
{
    if (t_top == f) {
        t_top = f->prev;
        return;
    }
    for (recomp_ehframe_t* p = t_top; p; p = p->prev)   /* (left by a longjmp past it: unlink it here) */
        if (p->prev == f) { p->prev = f->prev; return; }
}

recomp_ehframe_t* recomp_eh_owner(uint32_t esp)
{
    for (recomp_ehframe_t* f = t_top; f; f = f->prev)
        if (f->entry_esp > esp) return f;
    return NULL;
}

void recomp_eh_resume(recomp_ehframe_t* f, uint32_t resume)
{
    t_top = f;   /* the frames above it are gone with the jump */
    f->resume = resume;
    longjmp(f->jb, 1);
}

/* The game's _setjmp3(jmp_buf, count, ...) (cdecl): the guest's callee-saved registers and its esp after the
 * return; the lifted function it came from, for reports */
void sub_00535018(void)
{
    uint32_t jb = MEM32(g_esp + 4);
    MEM32(jb) = g_ebp, MEM32(jb + 4) = g_ebx, MEM32(jb + 8) = g_edi, MEM32(jb + 12) = g_esi;
    MEM32(jb + 16) = g_esp + 4;
    MEM32(jb + 20) = g_cur_func;
    g_eax = 0;
    g_esp += 4;
}

#define HOTD3_SETJMP3 0x00535018u
static int setjmp_site(uint32_t va) { return MEM8(va - 5) == 0xE8 && va + MEM32(va - 4) == HOTD3_SETJMP3; }

/* longjmp(jmp_buf, value) (cdecl, never returns) */
void sub_00534F9C(void)
{
    uint32_t jb = MEM32(g_esp + 4), val = MEM32(g_esp + 8), esp = MEM32(jb + 16), func = MEM32(jb + 20);
    recomp_ehframe_t* f = recomp_eh_owner(esp);
    uint32_t resume = 0;
    for (const uint32_t* r = f ? f->resume_at : NULL; r && *r && !resume; r++)
        if (setjmp_site(*r)) resume = *r;
    if (!resume) {
        fprintf(stderr, "[eh] longjmp buffer 0x%08X (esp 0x%08X, sub_%08X): no lifted setjmp site to resume\n", jb, esp, func);
        abort();
    }
    g_ebp = MEM32(jb), g_ebx = MEM32(jb + 4), g_edi = MEM32(jb + 8), g_esi = MEM32(jb + 12);
    g_esp = esp;
    g_eax = val ? val : 1;
    recomp_eh_resume(f, resume);
}
