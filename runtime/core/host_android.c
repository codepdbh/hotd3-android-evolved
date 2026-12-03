/*
 * host_android.c - the lifted hod3pc.exe on PCRecomp's win32hle, on Android (ARM64): no Windows, no Wine, no
 * emulator. A test executable run over adb (hotd3_main below, from main) and, in the APK, from SDL's main.
 *
 *   hotd3 <game folder> <writable folder>
 *
 * Drives: D: is the game folder (the registry's Path is "D:", the game then works in "D:\exe\" and reads "..\fs",
 * "..\media"...), C: is the writable folder (its saves go to "C:\Documents and Settings\User\Application Data\SEGA\
 * THE HOUSE OF THE DEAD3\"). The settings the original launcher leaves in HKLM\Software\SEGA\hod3\Settings are set
 * in the in-memory registry (see native/desktop/host_native32.c for what each one means).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "win32hle.h"
#include "pe_loader.h"

void hle_set_drive(char letter, const char* host_root);
void hotd3_d3d8_register(void);
void hotd3_dinput8_register(void);
void hotd3_dsound8_register(void);
void hotd3_diag_register(void);
void hotd3_gdi_register(void);
void hotd3_kernel_extra_register(void);
void hotd3_cursor_register(void);

#define HKLM 0x80000002u
/* the game's text language (the original launcher's order: 0 English, 1 French, 2 Italian, 3 Spanish); the APK's
 * launcher sets it before hotd3_main */
int hotd3_language = 0;
/* the original launcher's FrameRate (its list: 10, 15, 20, 30, 60 fps); -1 keeps the default (0) */
int hotd3_framerate = -1;
static const char* const SETTINGS = "Software\\SEGA\\hod3\\Settings";

static void seed_registry(void)
{
    hle_reg_set_dword(HKLM, SETTINGS, "Played", 1);
    hle_reg_set_string(HKLM, SETTINGS, "Path", "D:");
    hle_reg_set_dword(HKLM, SETTINGS, "Language", (uint32_t)(hotd3_language >= 0 && hotd3_language < 4 ? hotd3_language : 0));
    /* The game's settings reader uses type 1 for MouseShoot/MouseReload and type 0 for keyboard bindings. */
    hle_reg_set_dword(HKLM, SETTINGS, "CtrlType1p", 1);
    hle_reg_set_dword(HKLM, SETTINGS, "CtrlType2p", 0);
    hle_reg_set_dword(HKLM, SETTINGS, "MouseShoot", 0);
    hle_reg_set_dword(HKLM, SETTINGS, "MouseReload", 1);
    static const char* const keys[] = {"Shoot", "Reload", "Up", "Down", "Left", "Right", "Start", "Center"};
    static const uint32_t k1[] = {0x2C, 0x2D, 0xC8, 0xD0, 0xCB, 0xCD, 0x02, 0x39};
    static const uint32_t k2[] = {0x10, 0x11, 0x13, 0x21, 0x20, 0x22, 0x03, 0x1E};
    char name[32];
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "Keyboard1p%s", keys[i]), hle_reg_set_dword(HKLM, SETTINGS, name, k1[i]);
        snprintf(name, sizeof name, "Keyboard2p%s", keys[i]), hle_reg_set_dword(HKLM, SETTINGS, name, k2[i]);
    }
    for (int p = 1; p <= 2; p++) {
        for (int b = 1; b <= 4; b++) snprintf(name, sizeof name, "GamePad%dp%d", p, b), hle_reg_set_dword(HKLM, SETTINGS, name, (uint32_t)b - 1);
        snprintf(name, sizeof name, "GamePad%dpVb", p), hle_reg_set_dword(HKLM, SETTINGS, name, 1);
    }
    hle_reg_set_dword(HKLM, SETTINGS, "GraphicResolution", 0);
    hle_reg_set_dword(HKLM, SETTINGS, "ScreenMode", 1);
    hle_reg_set_dword(HKLM, SETTINGS, "FrameRate", hotd3_framerate >= 0 ? (uint32_t)hotd3_framerate : 0);
    hle_reg_set_dword(HKLM, SETTINGS, "Anti", 0);
    hle_reg_set_dword(HKLM, SETTINGS, "Texture", 0);
    hle_reg_set_dword(HKLM, SETTINGS, "ColorMode", 1);
    hle_reg_set_dword(HKLM, SETTINGS, "Model", 0);
}

static void register_modules(void)
{
    hotd3_diag_register();   /* first: its names win over win32hle's */
    hotd3_gdi_register();
    hotd3_kernel_extra_register();
    hotd3_cursor_register();
    /* win32hle's own (recomp_host_init's list without the SDL2-based gdidc, dsound, bink and mss) */
    win32hle_register(win32hle_kernel32);
    win32hle_register(win32hle_kernel32_ext);
    win32hle_register(win32hle_kernel32_crt);
    win32hle_register(win32hle_module);
    win32hle_register(win32hle_gdi32);
    win32hle_register(win32hle_user32);
    win32hle_register(win32hle_winmm);
    win32hle_register(win32hle_lz32);
    win32hle_register(win32hle_ole32);
    win32hle_register(win32hle_storage);
    win32hle_register(win32hle_advapi32);
    /* this port's: Direct3D 8, DirectInput 8, DirectSound 8 */
    hotd3_d3d8_register();
    hotd3_dinput8_register();
    hotd3_dsound8_register();
}

int hotd3_main(const char* game, const char* writable)
{
    char path[1024], cdrive[1024];
    snprintf(cdrive, sizeof cdrive, "%s/c", writable);
    mkdir(writable, 0700);
    mkdir(cdrive, 0700);
    hle_set_drive('D', game);
    hle_set_drive('C', cdrive);
    /* the guest's "anywhere" memory up to 0xF0000000, as a 32-bit program gets on a 64-bit Windows: its textures,
     * vertex and sound buffers live here too (in Windows they are the driver's, outside the process) */
    extern uint32_t hle_vm_any_hi;
    hle_vm_any_hi = 0xF0000000u;
    if (getenv("HOTD3_TRACE_IMPORTS")) win32hle_trace = 1;   /* every Windows call the game makes, by name */
    register_modules();
    seed_registry();
    snprintf(path, sizeof path, "%s/exe/hod3pc.exe", game);
    static pe_image img;
    if (recomp_pe_map(path, &img) != 0) {
        fprintf(stderr, "[hotd3] cannot map %s\n", path);
        return 2;
    }
    hle_module_add("D:\\exe\\hod3pc.exe", img.base, img.resource_rva, img.resource_size, 1);
    int unresolved = recomp_pe_bind(&img, hle_resolve_or_stub);
    fprintf(stderr, "[hotd3] hod3pc.exe mapped at 0x%08X, entry 0x%08X, %d imports without an answer (stubs that name "
            "themselves when called)\n", img.base, img.entry, unresolved);
    uint32_t args[1];
    return (int)hle_call_guest(img.entry, 0, args);
}

#ifndef HOTD3_NO_MAIN
int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <game folder> <writable folder>\n", argv[0]);
        return 64;
    }
    setvbuf(stderr, NULL, _IOLBF, 0);
    return hotd3_main(argv[1], argv[2]);
}
#endif
