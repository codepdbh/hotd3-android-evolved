/*
 * Desktop reference host: the lifted hod3pc.exe (recomp/generated) on real Windows through PCRecomp's native32.
 * Only a diagnostic build: it shows whether the lift runs the game before Direct3D 8 / DirectInput 8 /
 * DirectSound 8 are written for Android. 32-bit MSVC only (native32's bridge is inline asm).
 *
 *   hotd3_ref.exe <game folder> [--visible]
 *
 * By default it runs on a desktop of its own that is never shown (native32_headless): nothing opens on the
 * user's screen. Settings go to a registry sandbox (HKCU\Software\pcrecomp\sandbox\hotd3), never to the game's
 * real key. The game reads "..\media", "..\fs2" relative to its exe\ folder, so that is the working directory.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "native32.h"

#define HOTD3_BASE 0x00400000u
#define HOTD3_ENTRY_RVA 0x0013471Eu   /* the MSVC CRT start (analysis/pe/hod3pc.json) */

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

/* Shims (native32's ABI: on entry g_esp points at [ret][arg0][arg1]..., the shim pops ret + its stdcall args).
 * MessageBoxA: logged and answered IDOK, never shown (the run is unattended). ExitProcess: logged with its caller,
 * then the real one. */
static void shim_MessageBoxA(void)
{
    uint32_t ret = MEM32(g_esp), text = MEM32(g_esp + 8), caption = MEM32(g_esp + 12);
    fprintf(stderr, "hotd3_ref: MessageBoxA from 0x%08X: [%s] %s\n", ret, caption ? (const char*)(uintptr_t)caption : "",
            text ? (const char*)(uintptr_t)text : "");
    fflush(stderr);
    g_eax = 1;   /* IDOK */
    g_esp += 4 + 16;
}

static void shim_ExitProcess(void)
{
    uint32_t ret = MEM32(g_esp), code = MEM32(g_esp + 4);
    fprintf(stderr, "hotd3_ref: ExitProcess(%u) from 0x%08X\n", code, ret);
    fflush(stderr);
    ExitProcess(code);
}

/* Traced pass-throughs (HOTD3_TRACE=1): the real call, its result logged when it failed (files) or always. */
static int trace_on(void) { static int t = -1; if (t < 0) t = GetEnvironmentVariableA("HOTD3_TRACE", NULL, 0) > 0; return t; }

static void shim_CreateFileA(void)
{
    uint32_t ret = MEM32(g_esp);
    const char* name = (const char*)(uintptr_t)MEM32(g_esp + 4);
    HANDLE h = CreateFileA(name, MEM32(g_esp + 8), MEM32(g_esp + 12), (LPSECURITY_ATTRIBUTES)(uintptr_t)MEM32(g_esp + 16),
                           MEM32(g_esp + 20), MEM32(g_esp + 24), (HANDLE)(uintptr_t)MEM32(g_esp + 28));
    DWORD err = GetLastError();
    if (h == INVALID_HANDLE_VALUE || trace_on())
        fprintf(stderr, "hotd3_ref: CreateFileA(\"%s\") from 0x%08X -> %s (error %lu)\n", name ? name : "(null)", ret,
                h == INVALID_HANDLE_VALUE ? "FAILED" : "ok", h == INVALID_HANDLE_VALUE ? err : 0);
    SetLastError(err);
    g_eax = (uint32_t)(uintptr_t)h;
    g_esp += 4 + 28;
}

static void shim_CreateWindowExA(void)
{
    uint32_t a[12];
    for (int i = 0; i < 12; ++i) a[i] = MEM32(g_esp + 4 + 4 * i);
    HWND w = CreateWindowExA(a[0], (LPCSTR)(uintptr_t)a[1], (LPCSTR)(uintptr_t)a[2], a[3], (int)a[4], (int)a[5],
                             (int)a[6], (int)a[7], (HWND)(uintptr_t)a[8], (HMENU)(uintptr_t)a[9],
                             (HINSTANCE)(uintptr_t)a[10], (LPVOID)(uintptr_t)a[11]);
    fprintf(stderr, "hotd3_ref: CreateWindowExA(\"%s\", style 0x%08X, %dx%d) -> %p\n",
            a[2] ? (const char*)(uintptr_t)a[2] : "", a[3], (int)a[6], (int)a[7], (void*)w);
    fflush(stderr);
    g_eax = (uint32_t)(uintptr_t)w;
    g_esp += 4 + 48;
}

/* IDirect3D8 traced: the game's object gets a copy of the real vtable whose 16 slots log their call and result
 * (the list of what an Android Direct3D 8 must answer), and CreateDevice is forced windowed (Windowed = TRUE,
 * FullScreen_RefreshRateInHz = 0, no exclusive mode: never the user's whole screen). */
typedef uint32_t u32;
static void** g_d3d_real;   /* the real IDirect3D8 vtable */
#define D3D_REAL(i, ...) ((u32(WINAPI*)(__VA_ARGS__))g_d3d_real[i])
#define D3D_LOG(name, hr, fmt, ...) \
    (fprintf(stderr, "hotd3_ref: d3d8 %s(" fmt ") -> 0x%08X\n", name, __VA_ARGS__, hr), fflush(stderr), hr)
static u32 WINAPI d3_QueryInterface(void* t, u32 a, u32 b) { return D3D_LOG("QueryInterface", D3D_REAL(0, void*, u32, u32)(t, a, b), "%s", ""); }
static u32 WINAPI d3_AddRef(void* t) { return D3D_REAL(1, void*)(t); }
static u32 WINAPI d3_Release(void* t) { return D3D_REAL(2, void*)(t); }
static u32 WINAPI d3_RegisterSoftwareDevice(void* t, u32 a) { return D3D_LOG("RegisterSoftwareDevice", D3D_REAL(3, void*, u32)(t, a), "%s", ""); }
static u32 WINAPI d3_GetAdapterCount(void* t) { return D3D_LOG("GetAdapterCount", D3D_REAL(4, void*)(t), "%s", ""); }
static u32 WINAPI d3_GetAdapterIdentifier(void* t, u32 a, u32 f, u32 p) { return D3D_LOG("GetAdapterIdentifier", D3D_REAL(5, void*, u32, u32, u32)(t, a, f, p), "%u, 0x%X", a, f); }
static u32 WINAPI d3_GetAdapterModeCount(void* t, u32 a) { return D3D_LOG("GetAdapterModeCount", D3D_REAL(6, void*, u32)(t, a), "%u", a); }
static u32 WINAPI d3_EnumAdapterModes(void* t, u32 a, u32 m, u32 p) { u32 hr = D3D_REAL(7, void*, u32, u32, u32)(t, a, m, p); if (hr || m < 3) D3D_LOG("EnumAdapterModes", hr, "%u, %u", a, m); return hr; }
static u32 WINAPI d3_GetAdapterDisplayMode(void* t, u32 a, u32 p) { u32 hr = D3D_REAL(8, void*, u32, u32)(t, a, p); const u32* m = (const u32*)(uintptr_t)p; return D3D_LOG("GetAdapterDisplayMode", hr, "%u -> %ux%u fmt %u", a, m[0], m[1], m[3]); }
static u32 WINAPI d3_CheckDeviceType(void* t, u32 a, u32 d, u32 f, u32 b, u32 w) { return D3D_LOG("CheckDeviceType", D3D_REAL(9, void*, u32, u32, u32, u32, u32)(t, a, d, f, b, w), "%u, type %u, fmt %u, back %u, windowed %u", a, d, f, b, w); }
static u32 WINAPI d3_CheckDeviceFormat(void* t, u32 a, u32 d, u32 f, u32 u, u32 r, u32 c) { return D3D_LOG("CheckDeviceFormat", D3D_REAL(10, void*, u32, u32, u32, u32, u32, u32)(t, a, d, f, u, r, c), "type %u, fmt %u, usage 0x%X, rtype %u, check %u", d, f, u, r, c); }
static u32 WINAPI d3_CheckDeviceMultiSampleType(void* t, u32 a, u32 d, u32 f, u32 w, u32 m) { return D3D_LOG("CheckDeviceMultiSampleType", D3D_REAL(11, void*, u32, u32, u32, u32, u32)(t, a, d, f, w, m), "type %u, fmt %u, windowed %u, samples %u", d, f, w, m); }
static u32 WINAPI d3_CheckDepthStencilMatch(void* t, u32 a, u32 d, u32 f, u32 r, u32 z) { return D3D_LOG("CheckDepthStencilMatch", D3D_REAL(12, void*, u32, u32, u32, u32, u32)(t, a, d, f, r, z), "type %u, fmt %u, rt %u, ds %u", d, f, r, z); }
static u32 WINAPI d3_GetDeviceCaps(void* t, u32 a, u32 d, u32 p) { u32 hr = D3D_REAL(13, void*, u32, u32, u32)(t, a, d, p); const u32* c = (const u32*)(uintptr_t)p; return D3D_LOG("GetDeviceCaps", hr, "%u, type %u -> vs 0x%X ps 0x%X maxtex %ux%u", a, d, c[49], c[51], c[22], c[23]); }
static u32 WINAPI d3_GetAdapterMonitor(void* t, u32 a) { return D3D_REAL(14, void*, u32)(t, a); }
/* IDirect3DDevice8::Present, counted: the game loop's heartbeat (1st, then every 300th logged with the time) */
static u32(WINAPI* g_dev_present)(void*, u32, u32, u32, u32);
static volatile LONG g_presents;
/* Draw-call counters (device slots 20 CreateTexture, 36 Clear, 70 DrawPrimitive, 71 DrawIndexedPrimitive,
 * 72 DrawPrimitiveUP, 73 DrawIndexedPrimitiveUP, 31 SetRenderTarget), logged with each 150-frame window. */
static void* g_real[97];
static volatile LONG g_n_tex, g_n_clear, g_n_dp, g_n_dip, g_n_dpup, g_n_dipup, g_n_rt;
static volatile u32 g_clear_color;
#define REAL(i, ...) ((u32(WINAPI*)(__VA_ARGS__))g_real[i])
static u32 WINAPI dv_CreateTexture(void* t, u32 w, u32 h, u32 l, u32 u, u32 f, u32 p, u32 o) { InterlockedIncrement(&g_n_tex); return REAL(20, void*, u32, u32, u32, u32, u32, u32, u32)(t, w, h, l, u, f, p, o); }
static u32 WINAPI dv_Clear(void* t, u32 n, u32 r, u32 fl, u32 c, u32 z, u32 s) { InterlockedIncrement(&g_n_clear); g_clear_color = c; return REAL(36, void*, u32, u32, u32, u32, u32, u32)(t, n, r, fl, c, z, s); }
static u32 WINAPI dv_SetRenderTarget(void* t, u32 a, u32 b) { InterlockedIncrement(&g_n_rt); return REAL(31, void*, u32, u32)(t, a, b); }
static u32 WINAPI dv_DP(void* t, u32 a, u32 b, u32 c) { InterlockedIncrement(&g_n_dp); return REAL(70, void*, u32, u32, u32)(t, a, b, c); }
static u32 WINAPI dv_DIP(void* t, u32 a, u32 b, u32 c, u32 d, u32 e) { InterlockedIncrement(&g_n_dip); return REAL(71, void*, u32, u32, u32, u32, u32)(t, a, b, c, d, e); }
static u32 WINAPI dv_DPUP(void* t, u32 a, u32 b, u32 c, u32 d)
{
    static LONG logged_at;
    static int in_frame;
    LONG n = InterlockedIncrement(&g_n_dpup);
    (void)n;
    if ((g_presents == 400 || g_presents == 1000) && logged_at != g_presents) in_frame = 0, logged_at = g_presents;
    if ((g_presents == 400 || g_presents == 1000) && in_frame < 3 && c) {
        const float* v = (const float*)(uintptr_t)c;
        const u32* w = (const u32*)(uintptr_t)c;
        fprintf(stderr, "hotd3_ref: frame %ld DPUP type %u count %u stride %u: v0 %g %g %g %g | %08X %08X | v1 %g %g %g %g\n",
                g_presents, a, b, d, v[0], v[1], v[2], v[3], w[4], w[5], v[d / 4], v[d / 4 + 1], v[d / 4 + 2], v[d / 4 + 3]);
        fflush(stderr);
        in_frame++;
    }
    return REAL(72, void*, u32, u32, u32, u32)(t, a, b, c, d);
}
static u32 WINAPI dv_DIPUP(void* t, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { InterlockedIncrement(&g_n_dipup); return REAL(73, void*, u32, u32, u32, u32, u32, u32, u32, u32)(t, a, b, c, d, e, f, g, h); }
/* SetTexture (slot 61): at frames 400 and 1000, the first bound texture's level 0 described (format, size) and its
 * bytes' range (IDirect3DTexture8: 14 GetLevelDesc, 16 LockRect, 17 UnlockRect) */
static u32 WINAPI dv_SetTexture(void* t, u32 stage, u32 tex)
{
    static LONG done_at;
    if (tex && (g_presents == 400 || g_presents == 1000) && done_at != g_presents) {
        done_at = g_presents;
        void** tv = *(void***)(uintptr_t)tex;
        u32 desc[8] = {0};
        ((u32(WINAPI*)(u32, u32, void*))tv[14])(tex, 0, desc);
        struct { int pitch; const unsigned char* bits; } lr = {0, NULL};
        u32 hr = ((u32(WINAPI*)(u32, u32, void*, const RECT*, u32))tv[16])(tex, 0, &lr, NULL, 0x10);
        unsigned lo = 255, hi = 0;
        if (!hr && lr.bits) {
            for (u32 y = 0; y < desc[7] && y < 512; ++y)
                for (int x = 0; x < lr.pitch && x < 2048; ++x) {
                    unsigned b = lr.bits[(size_t)y * lr.pitch + x];
                    if (b < lo) lo = b;
                    if (b > hi) hi = b;
                }
            ((u32(WINAPI*)(u32, u32))tv[17])(tex, 0);
        }
        fprintf(stderr, "hotd3_ref: frame %ld SetTexture(%u): fmt %u pool %u %ux%u, lock 0x%08X, bytes %u..%u\n",
                g_presents, stage, desc[0], desc[3], desc[6], desc[7], hr, lo, hi);
        fflush(stderr);
    }
    return REAL(61, void*, u32, u32)(t, stage, tex);
}

static void hook_slot(void** vt, int i, void* fn)
{
    DWORD old;
    if (VirtualProtect(&vt[i], sizeof(void*), PAGE_READWRITE, &old)) {
        g_real[i] = vt[i];
        vt[i] = fn;
        VirtualProtect(&vt[i], sizeof(void*), old, &old);
    }
}

/* The back buffer as the game drew it (HOTD3_SHOTS): every 150th frame, GetBackBuffer (device slot 16) ->
 * LockRect (surface slot 9, read only) -> frame_NNNNN.bmp. X8R8G8B8 (the format the game asks for). */
static void save_backbuffer(void* dev, LONG n)
{
    static char dir[MAX_PATH];
    if (!dir[0] && !GetEnvironmentVariableA("HOTD3_SHOTS", dir, sizeof dir)) return;
    void** vt = *(void***)dev;
    void* surf = NULL;
    if (((u32(WINAPI*)(void*, u32, u32, void**))vt[16])(dev, 0, 0, &surf) || !surf) return;
    void** sv = *(void***)surf;
    u32 desc[8] = {0};   /* D3DSURFACE_DESC (D3D8): Format, Type, Usage, Pool, Size, MultiSampleType, Width, Height */
    ((u32(WINAPI*)(void*, void*))sv[8])(surf, desc);
    struct { int pitch; void* bits; } lr = {0, NULL};
    if (desc[0] == 22 /* X8R8G8B8 */ && !((u32(WINAPI*)(void*, void*, const RECT*, u32))sv[9])(surf, &lr, NULL, 0x10 /* READONLY */)) {
        int w = (int)desc[6], h = (int)desc[7];
        char path[MAX_PATH];
        snprintf(path, sizeof path, "%s\\frame_%05ld.bmp", dir, n);
        FILE* f = fopen(path, "wb");
        if (f) {
            BITMAPINFOHEADER bh = {sizeof bh, w, -h, 1, 32, BI_RGB};
            BITMAPFILEHEADER fh = {0x4D42, (DWORD)(sizeof fh + sizeof bh + w * h * 4), 0, 0, (DWORD)(sizeof fh + sizeof bh)};
            fwrite(&fh, sizeof fh, 1, f);
            fwrite(&bh, sizeof bh, 1, f);
            for (int y = 0; y < h; ++y) fwrite((const char*)lr.bits + (size_t)y * lr.pitch, (size_t)w * 4, 1, f);
            fclose(f);
        }
        ((u32(WINAPI*)(void*))sv[10])(surf);
    }
    ((u32(WINAPI*)(void*))sv[2])(surf);
}

static u32 WINAPI dev_Present(void* t, u32 a, u32 b, u32 c, u32 d)
{
    LONG n = InterlockedIncrement(&g_presents);
    if (n % 150 == 0) {
        if (n == 300) {   /* the capture's own check: a red 64x64 square at (16,16) must show in frame_00300 */
            RECT r = {16, 16, 80, 80};
            g_real[36] ? REAL(36, void*, u32, u32, u32, u32, u32, u32)(t, 1, (u32)(uintptr_t)&r, 1, 0xFFFF0000u, 0, 0) : 0;
        }
        save_backbuffer(t, n);
        fprintf(stderr, "hotd3_ref: frames %ld: textures %ld, Clear %ld (0x%08X), SetRenderTarget %ld, DP %ld, DIP %ld, DPUP %ld, DIPUP %ld\n",
                n, InterlockedExchange(&g_n_tex, 0), InterlockedExchange(&g_n_clear, 0), g_clear_color,
                InterlockedExchange(&g_n_rt, 0), InterlockedExchange(&g_n_dp, 0), InterlockedExchange(&g_n_dip, 0),
                InterlockedExchange(&g_n_dpup, 0), InterlockedExchange(&g_n_dipup, 0));
        fflush(stderr);
    }
    if (n == 1 || n % 300 == 0) {
        fprintf(stderr, "hotd3_ref: Present #%ld at %lu ms\n", n, GetTickCount());
        fflush(stderr);
    }
    return g_dev_present(t, a, b, c, d);
}

static u32 WINAPI d3_CreateDevice(void* t, u32 a, u32 d, u32 w, u32 f, u32 pp, u32 out)
{
    u32* p = (u32*)(uintptr_t)pp;   /* D3DPRESENT_PARAMETERS (D3D8): [0] w [1] h [2] fmt [3] count [4] ms [5] swap
                                     * [6] hwnd [7] windowed [8] autodepth [9] dsfmt [10] flags [11] refresh [12] interval */
    fprintf(stderr, "hotd3_ref: d3d8 CreateDevice asked %ux%u fmt %u windowed %u depth %u/%u swap %u interval 0x%X flags 0x%X\n",
            p[0], p[1], p[2], p[7], p[8], p[9], p[5], p[12], f);
    fprintf(stderr, "hotd3_ref: d3d8   multisample %u present flags 0x%X\n", p[4], p[10]);
    if (!p[7]) { p[7] = 1; p[11] = 0; p[12] = 0; p[2] = 0; }   /* windowed: back buffer format = the desktop's (UNKNOWN) */
    u32 hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, f, pp, out);
    if (hr && p[4]) {   /* multisampling refused with these flags: without it */
        p[4] = 0;
        hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, f, pp, out);
        D3D_LOG("CreateDevice (again, no multisample)", hr, "type %u", d);
    }
    if (hr && (p[10] & 1)) {   /* D3DPRESENTFLAG_LOCKABLE_BACKBUFFER */
        p[10] &= ~1u;
        hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, f, pp, out);
        D3D_LOG("CreateDevice (again, back buffer not lockable)", hr, "type %u", d);
    }
    if (hr && d == 1) {   /* HAL still refused: which part it rejects (each change kept if it helps) */
        u32 save[13];
        memcpy(save, p, sizeof save);
        p[2] = 22;   /* X8R8G8B8 instead of UNKNOWN (what HAL wanted: UNKNOWN was this host's forced-window change) */
        p[10] |= save[10] & 1u ? 0 : 1u;   /* lockable again (valid without multisample): the frame captures read it */
        hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, f, pp, out);
        D3D_LOG("CreateDevice (HAL, back buffer X8R8G8B8)", hr, "hwnd 0x%X dev window 0x%X", w, p[6]);
        if (hr) {
            hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, (f & ~0x40u) | 0x20u, pp, out);
            D3D_LOG("CreateDevice (HAL, software vertex processing)", hr, "flags 0x%X", (f & ~0x40u) | 0x20u);
        }
        if (hr) {
            p[8] = 0;
            hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, f, pp, out);
            D3D_LOG("CreateDevice (HAL, no auto depth)", hr, "%s", "");
        }
        if (hr) {
            hr = D3D_REAL(15, void*, u32, u32, u32, u32, u32, u32)(t, a, d, w, (f & ~0x44u) | 0x20u, pp, out);
            D3D_LOG("CreateDevice (HAL, software VP, single-threaded, no depth)", hr, "%s", "");
        }
        if (hr) memcpy(p, save, sizeof save);
    }
    D3D_LOG("CreateDevice", hr, "type %u", d);
    if (!hr && out && !g_dev_present) {
        /* the device: Present counted (slot 15 of IDirect3DDevice8). Patched IN PLACE in the runtime's vtable: a
         * copy made at CreateDevice had null slots the runtime fills later (LightEnable, slot 46, was null). */
        void** vt = **(void****)(uintptr_t)out;
        DWORD old;
        if (VirtualProtect(&vt[15], sizeof(void*), PAGE_READWRITE, &old)) {
            g_dev_present = (u32(WINAPI*)(void*, u32, u32, u32, u32))vt[15];
            vt[15] = (void*)dev_Present;
            VirtualProtect(&vt[15], sizeof(void*), old, &old);
            fprintf(stderr, "hotd3_ref: Present hooked (vtable %p, real %p)\n", (void*)vt, (void*)g_dev_present);
            hook_slot(vt, 20, (void*)dv_CreateTexture);
            hook_slot(vt, 31, (void*)dv_SetRenderTarget);
            hook_slot(vt, 36, (void*)dv_Clear);
            hook_slot(vt, 61, (void*)dv_SetTexture);
            hook_slot(vt, 70, (void*)dv_DP);
            hook_slot(vt, 71, (void*)dv_DIP);
            hook_slot(vt, 72, (void*)dv_DPUP);
            hook_slot(vt, 73, (void*)dv_DIPUP);
        } else {
            fprintf(stderr, "hotd3_ref: Present not hooked (VirtualProtect error %lu)\n", GetLastError());
        }
        fflush(stderr);
    }
    return hr;
}
static void* g_d3d_proxy[16] = {
    d3_QueryInterface, d3_AddRef, d3_Release, d3_RegisterSoftwareDevice, d3_GetAdapterCount, d3_GetAdapterIdentifier,
    d3_GetAdapterModeCount, d3_EnumAdapterModes, d3_GetAdapterDisplayMode, d3_CheckDeviceType, d3_CheckDeviceFormat,
    d3_CheckDeviceMultiSampleType, d3_CheckDepthStencilMatch, d3_GetDeviceCaps, d3_GetAdapterMonitor, d3_CreateDevice};

static void shim_Direct3DCreate8(void)
{
    typedef void* (WINAPI * create_t)(UINT);
    static create_t real;
    if (!real) real = (create_t)GetProcAddress(LoadLibraryA("d3d8.dll"), "Direct3DCreate8");
    uint32_t sdk = MEM32(g_esp + 4);
    void* d3d = real ? real(sdk) : NULL;
    if (d3d) {   /* the traced vtable (the game calls through the object's vtable pointer) */
        g_d3d_real = *(void***)d3d;
        *(void***)d3d = g_d3d_proxy;
    }
    fprintf(stderr, "hotd3_ref: Direct3DCreate8(%u) -> %p\n", sdk, d3d);
    fflush(stderr);
    g_eax = (uint32_t)(uintptr_t)d3d;
    g_esp += 4 + 4;
}

/* First-chance native exceptions (HOTD3_TRACE_EXC=1): code, address and the module it is in, and the guest's last
 * lifted function; native32's own callback faults (executing guest code) are left out. Logged, then passed on. */
#include <psapi.h>
static LONG WINAPI log_exceptions(EXCEPTION_POINTERS* e)
{
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    uintptr_t at = (uintptr_t)r->ExceptionAddress;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && at >= HOTD3_BASE && at < HOTD3_BASE + 0x6FD000)
        return EXCEPTION_CONTINUE_SEARCH;   /* a callback into guest code: native32's trampoline */
    if (r->ExceptionCode == 0x406D1388 || r->ExceptionCode == DBG_PRINTEXCEPTION_C)
        return EXCEPTION_CONTINUE_SEARCH;   /* thread naming, OutputDebugString */
    char mod[MAX_PATH] = "?";
    HMODULE h = NULL;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)at, &h))
        GetModuleFileNameA(h, mod, sizeof mod);
    fprintf(stderr, "hotd3_ref: exception 0x%08lX at %p (%s +0x%lX), info %p %p, guest eip-ish 0x%08X esp 0x%08X\n",
            r->ExceptionCode, (void*)at, strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod,
            (unsigned long)(h ? at - (uintptr_t)h : 0),
            r->NumberParameters > 0 ? (void*)r->ExceptionInformation[0] : NULL,
            r->NumberParameters > 1 ? (void*)r->ExceptionInformation[1] : NULL, MEM32(g_esp), g_esp);
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* The game's own setjmp / longjmp (its CRT is linked in; native32's eh32.c answers msvcrt's imported pair only).
 * _setjmp3 at 0x535018 is native32's setjmp shim (it keeps the GUEST's registers and esp); longjmp at 0x534F9C is
 * native32's longjmp with one difference: the setjmp call it resumes after is a direct `call 0x535018` (the lifter
 * gave those sites a resume point: patches/pcrecomp-static-setjmp.patch). 4 setjmp and 6 longjmp sites, between
 * 0x4D6000 and 0x4F0000. */
#define HOTD3_SETJMP3 0x00535018u
#define HOTD3_LONGJMP 0x00534F9Cu
void native32_shim_setjmp(void);
static int static_setjmp_site(uint32_t va)
{
    return MEM8(va - 5) == 0xE8 && va + MEM32(va - 4) == HOTD3_SETJMP3;
}
static void game_longjmp(void)
{
    uint32_t jb = MEM32(g_esp + 4), val = MEM32(g_esp + 8), esp = MEM32(jb + 16), func = MEM32(jb + 20);
    recomp_ehframe_t* f = recomp_eh_owner(esp);
    uint32_t resume = 0;
    for (const uint32_t* r = f ? f->resume_at : NULL; r && *r && !resume; r++)
        if (static_setjmp_site(*r)) resume = *r;
    if (!resume) {
        fprintf(stderr, "hotd3_ref: longjmp buffer 0x%08X (esp 0x%08X, sub_%08X): no lifted setjmp site to resume\n",
                jb, esp, func);
        fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    if (trace_on())
        fprintf(stderr, "hotd3_ref: longjmp to 0x%08X (value %u)\n", resume, val);
    g_ebp = MEM32(jb), g_ebx = MEM32(jb + 4), g_edi = MEM32(jb + 8), g_esi = MEM32(jb + 12);
    g_esp = esp;
    g_eax = val ? val : 1;
    recomp_eh_resume(f, resume);
}

/* The names the lifted code calls (scripts/generate_recomp.py renames the lifted bodies to *_lifted) */
void sub_00535018(void) { native32_shim_setjmp(); }
void sub_00534F9C(void) { game_longjmp(); }

/* ChangeDisplaySettingsA: never changes the user's display; answered DISP_CHANGE_SUCCESSFUL (the game then runs in a
 * window at the desktop's mode, as CreateDevice is forced windowed). */
static void shim_ChangeDisplaySettingsA(void)
{
    const uint32_t* dm = (const uint32_t*)(uintptr_t)MEM32(g_esp + 4);
    if (dm)   /* DEVMODEA: dmPelsWidth at byte 108, dmPelsHeight at 112 */
        fprintf(stderr, "hotd3_ref: ChangeDisplaySettingsA(%ux%u) refused (the display is left alone)\n",
                dm[108 / 4], dm[112 / 4]);
    g_eax = 0;   /* DISP_CHANGE_SUCCESSFUL */
    g_esp += 4 + 8;
}

static native32_shim_t g_shims[] = {
    {"ChangeDisplaySettingsA", shim_ChangeDisplaySettingsA, 0},
    {"MessageBoxA", shim_MessageBoxA, 0},
    {"ExitProcess", shim_ExitProcess, 0},
    {"CreateFileA", shim_CreateFileA, 0},
    {"CreateWindowExA", shim_CreateWindowExA, 0},
    {"Direct3DCreate8", shim_Direct3DCreate8, 0},
};

/* Pictures of the game's window on the hidden desktop: every 3 s, the process's visible top-level window drawn
 * with PrintWindow into shot_NN.bmp (HOTD3_SHOTS=<folder>). Also logs the window's title and size once. */
static BOOL CALLBACK find_own_window(HWND w, LPARAM out)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w)) {
        *(HWND*)out = w;
        return FALSE;
    }
    return TRUE;
}

static void save_bmp(HWND w, const char* path)
{
    RECT r;
    GetClientRect(w, &r);
    int cw = r.right - r.left, ch = r.bottom - r.top;
    if (cw <= 0 || ch <= 0) return;
    HDC wdc = GetDC(w), mdc = CreateCompatibleDC(wdc);
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = cw;
    bi.bmiHeader.biHeight = ch;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    void* bits = NULL;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    if (!PrintWindow(w, mdc, 1 | 2))   /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */
        BitBlt(mdc, 0, 0, cw, ch, wdc, 0, 0, SRCCOPY);
    GdiFlush();
    int stride = (cw * 3 + 3) & ~3;
    BITMAPFILEHEADER fh = {0x4D42, (DWORD)(sizeof fh + sizeof bi.bmiHeader + stride * ch), 0, 0,
                           (DWORD)(sizeof fh + sizeof bi.bmiHeader)};
    FILE* f = fopen(path, "wb");
    if (f) {
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f);
        fwrite(bits, (size_t)stride * ch, 1, f);
        fclose(f);
    }
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(w, wdc);
}

static DWORD WINAPI shots_thread(LPVOID dir)
{
    int n = 0, said = 0;
    for (;;) {
        Sleep(3000);
        HWND w = NULL;
        EnumWindows(find_own_window, (LPARAM)&w);
        if (!w) continue;
        if (!said) {
            char title[128] = "";
            RECT r;
            GetWindowTextA(w, title, sizeof title);
            GetClientRect(w, &r);
            fprintf(stderr, "hotd3_ref: window \"%s\" %ldx%ld\n", title, r.right, r.bottom);
            fflush(stderr);
            said = 1;
        }
        char path[MAX_PATH];
        snprintf(path, sizeof path, "%s\\shot_%02d.bmp", (const char*)dir, n++);
        save_bmp(w, path);
    }
}

/* The settings the original launcher (hod3launch.exe) leaves in HKLM\Software\SEGA\hod3\Settings, as a .reg file
 * native32_registry serves instead of the real registry (the game opens no other key: its only RegOpenKeyExA names
 * this one). hod3pc.exe refuses to start without "Played" ("You can only start this game from the launcher."),
 * cds into Path + "\exe\", and reads every other value as a DWORD (sub 0x4B1CC0). ScreenMode 1 = a window (the
 * game then checks the desktop's colour depth), GraphicResolution 0 = 640 x 480, CtrlType 0 = the mouse; keys are
 * DirectInput codes. Written once; edit the file to change them. */
static int write_default_registry(const char* path, const char* game, const char* save)
{
    FILE* f = fopen(path, "r");
    if (f) { fclose(f); return 1; }
    f = fopen(path, "w");
    if (!f) return 0;
    char esc_game[MAX_PATH * 2], esc_save[MAX_PATH * 2];
    const char* src[2] = {game, save};
    char* dst[2] = {esc_game, esc_save};
    for (int k = 0; k < 2; ++k) {
        char* o = dst[k];
        for (const char* p = src[k]; *p && o < dst[k] + MAX_PATH * 2 - 2; ++p) {
            if (*p == '\\') *o++ = '\\';
            *o++ = *p;
        }
        *o = 0;
    }
    fprintf(f, "REGEDIT4\n\n[HKEY_LOCAL_MACHINE\\Software\\SEGA\\hod3\\Settings]\n");
    fprintf(f, "\"Played\"=dword:00000001\n\"Path\"=\"%s\"\n\"Language\"=dword:00000000\n", esc_game);
    fprintf(f, "\"CtrlType1p\"=dword:00000000\n\"CtrlType2p\"=dword:00000001\n");
    fprintf(f, "\"MouseShoot\"=dword:00000000\n\"MouseReload\"=dword:00000001\n");
    static const char* const keys[] = {"Shoot", "Reload", "Up", "Down", "Left", "Right", "Start", "Center"};
    static const unsigned k1[] = {0x2C, 0x2D, 0xC8, 0xD0, 0xCB, 0xCD, 0x02, 0x39};   /* Z X arrows 1 Space */
    static const unsigned k2[] = {0x10, 0x11, 0x13, 0x21, 0x20, 0x22, 0x03, 0x1E};   /* Q W R F D G 2 A */
    for (int i = 0; i < 8; ++i)
        fprintf(f, "\"Keyboard1p%s\"=dword:%08x\n\"Keyboard2p%s\"=dword:%08x\n", keys[i], k1[i], keys[i], k2[i]);
    for (int p = 1; p <= 2; ++p) {
        for (int b = 1; b <= 4; ++b) fprintf(f, "\"GamePad%dp%d\"=dword:%08x\n", p, b, b - 1);
        fprintf(f, "\"GamePad%dpVb\"=dword:00000001\n", p);
    }
    fprintf(f, "\"GraphicResolution\"=dword:00000000\n\"ScreenMode\"=dword:00000001\n\"FrameRate\"=dword:00000000\n");
    fprintf(f, "\"Anti\"=dword:00000000\n\"Texture\"=dword:00000000\n\"ColorMode\"=dword:00000001\n\"Model\"=dword:00000000\n");
    fprintf(f, "\n[HKEY_LOCAL_MACHINE\\Software\\SEGA\\hod3\\Settings2]\n\"SavePath\"=\"%s\"\n\"WindowedMode\"=dword:00000001\n",
            esc_save);
    fclose(f);
    return 1;
}

int main(int argc, char** argv)
{
    int visible = argc > 2 && strcmp(argv[2], "--visible") == 0;
    if (!visible) {
        int child = native32_headless();
        if (child != -1) return child;   /* the parent: the hidden child ran the game */
    }
    if (argc < 2) {
        fprintf(stderr, "usage: hotd3_ref <game folder> [--visible]\n");
        return 2;
    }
    char exe[MAX_PATH], dir[MAX_PATH], game[MAX_PATH];
    GetFullPathNameA(argv[1], sizeof game, game, NULL);   /* (before the cd below) */
    snprintf(exe, sizeof exe, "%s\\hod3pc.exe", game);
    snprintf(dir, sizeof dir, "%s\\exe", game);
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "hotd3_ref: %s not found\n", exe);
        return 2;
    }
    if (!SetCurrentDirectoryA(dir)) {
        fprintf(stderr, "hotd3_ref: cannot enter %s\n", dir);
        return 2;
    }
    static char shots[MAX_PATH];
    if (GetEnvironmentVariableA("HOTD3_SHOTS", shots, sizeof shots))
        CreateThread(NULL, 0, shots_thread, shots, 0, NULL);
    if (GetEnvironmentVariableA("HOTD3_TRACE_EXC", NULL, 0))
        AddVectoredExceptionHandler(1, log_exceptions);
    /* profile\ beside this exe: the .reg the game's settings come from, and its saves */
    char self[MAX_PATH], profile[MAX_PATH], reg[MAX_PATH], save[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);
    *strrchr(self, '\\') = 0;
    snprintf(profile, sizeof profile, "%s\\profile", self);
    snprintf(save, sizeof save, "%s\\save", profile);
    snprintf(reg, sizeof reg, "%s\\hotd3.reg", profile);
    CreateDirectoryA(profile, NULL);
    CreateDirectoryA(save, NULL);
    if (!write_default_registry(reg, game, save)) {
        fprintf(stderr, "hotd3_ref: cannot write %s\n", reg);
        return 2;
    }
    native32_init();
    /* first: the .reg serves the game's key (the first redirect of a name wins); then the sandbox for the rest,
     * which also refuses SystemParametersInfo SETs and any other registry write */
    fprintf(stderr, "hotd3_ref: %d registry subtree(s) from %s\n", native32_registry(reg), reg);
    if (!native32_registry_sandbox("hotd3"))
        fprintf(stderr, "hotd3_ref: no registry sandbox (reads go to the real registry, writes refused)\n");
    uint32_t span = native32_map(exe, HOTD3_BASE);
    if (!span) {
        fprintf(stderr, "hotd3_ref: cannot map %s at 0x%08X\n", exe, HOTD3_BASE);
        return 3;
    }
    int unresolved = native32_bind(HOTD3_BASE, g_shims, (int)(sizeof g_shims / sizeof g_shims[0]));
    fprintf(stderr, "hotd3_ref: mapped 0x%08X bytes, %d unresolved imports; entering 0x%08X\n", span, unresolved,
            HOTD3_BASE + HOTD3_ENTRY_RVA);
    fflush(stderr);
    native32_call_guest(HOTD3_BASE + HOTD3_ENTRY_RVA, 0, NULL);
    return 0;
}
