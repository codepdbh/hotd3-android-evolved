/*
 * cursor_hle.c - the cursor the game aims with. In mouse mode hod3pc.exe reads the system cursor (GetCursorPos,
 * then ScreenToClient into its 640 x 480 window): on the phone that is where the finger is, mapped into the game's
 * picture by the platform (hotd3_platform_cursor). The window's client area is the screen here, so ScreenToClient
 * leaves the point as it is.
 */
#include <stdio.h>
#include "win32hle.h"

/* the platform's cursor in game pixels; the adb test build has none: the centre */
__attribute__((weak)) void hotd3_platform_cursor(int* x, int* y) { *x = 320, *y = 240; }

static void GetCursorPos(void)
{
    uint32_t p = A32(0);
    if (!p) RET(0, 1);
    int x, y;
    hotd3_platform_cursor(&x, &y);
    { static int said; if (!said) { said = 1; fprintf(stderr, "[cursor] first GetCursorPos: %d, %d\n", x, y); } }
    MEM32(p) = (uint32_t)x, MEM32(p + 4) = (uint32_t)y;
    RET(1, 1);
}
static void ScreenToClient(void) { RET(1, 2); }
static void ClientToScreen(void) { RET(1, 2); }
static void SetCursorPos(void) { RET(1, 2); }   /* the finger decides where the cursor is */

void hotd3_cursor_register(void)
{
    static const win32hle_shim mod[] = {{"GetCursorPos", GetCursorPos}, {"ScreenToClient", ScreenToClient},
                                        {"ClientToScreen", ClientToScreen}, {"SetCursorPos", SetCursorPos}, {0, 0}};
    win32hle_register(mod);
}
