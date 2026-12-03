/*
 * d3d8_hle.c - Direct3D 8 for the lifted hod3pc.exe off Windows (Android), on PCRecomp's win32hle shim ABI.
 *
 * Every interface the game uses (IDirect3D8, IDirect3DDevice8, IDirect3DTexture8, IDirect3DSurface8,
 * IDirect3DVertexBuffer8, IDirect3DIndexBuffer8) is a COM object in guest memory whose vtable slots are shims.
 * Resources keep their bytes in guest memory (hle_alloc) because the game writes into what Lock returns.
 *
 * Drawing goes to a backend (d3d8_backend.h). This file's own backend only counts: the first ARM64 milestone runs
 * the game headless and compares its draw counts with the Windows reference build. Each method's first call is
 * logged (HOTD3_D3D_LOG=1: every call), so what the game really uses on the device is on record.
 *
 * Capabilities answer what the reference build read from a real driver: HAL, vertex shader 1.1, pixel shader 1.4,
 * 4096 x 4096 textures, X8R8G8B8 display, D24S8 depth.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "win32hle.h"
#include "d3d8_backend.h"

#define D3D_OK 0u
#define D3DERR_INVALIDCALL 0x8876086Cu
#define D3DERR_NOTAVAILABLE 0x8876086Au
#define E_NOINTERFACE 0x80004002u

static int g_log = -1;
static int logging(void) { if (g_log < 0) g_log = getenv("HOTD3_D3D_LOG") != NULL; return g_log; }

/* First call of each method, by name (the shim table's names), always; every call with HOTD3_D3D_LOG */
#define FIRST(name) do { static int seen; if (!seen || logging()) { seen = 1; fprintf(stderr, "[d3d8] %s\n", name); } } while (0)

/* the profile's tables (HOTD3_D3D_PROFILE, below) */
typedef struct { uint32_t key, count; } prof_t;
static prof_t g_prof_fvf[64], g_prof_rs[1024], g_prof_tss[1024], g_prof_fmt[64], g_prof_prim[64], g_prof_light[16];
static void prof_add(prof_t* t, int cap, uint32_t key);
static void set_default_states(void);

static uint32_t g_vt_d3d, g_vt_dev, g_vt_tex, g_vt_surf, g_vt_vb, g_vt_ib;
static uint32_t g_device, g_backbuffer, g_depth;
d3d8_stats_t d3d8_stats;

/* --- objects -------------------------------------------------------------------------------------------------- */
/* Every object: [0] vtable [4] refcount, then its own fields (offsets below, guest memory). */
enum { O_REF = 4, O_KIND = 8, O_W = 12, O_H = 16, O_LEVELS = 20, O_FMT = 24, O_POOL = 28, O_USAGE = 32,
       O_SIZE = 36, O_DATA = 40, O_PITCH = 44, O_PARENT = 48, O_LEVEL = 52, O_FVF = 56, O_BACKEND = 60,
       O_LEVELDATA = 64 /* textures: 16 levels x (data, pitch, w, h) */ , O_END = 64 + 16 * 16 };
enum { K_TEXTURE = 1, K_SURFACE, K_VB, K_IB };

static uint32_t obj_new(uint32_t vt, uint32_t kind)
{
    uint32_t o = hle_com_new(vt, O_END);
    MEM32(o + O_REF) = 1;
    MEM32(o + O_KIND) = kind;
    return o;
}

static int is_dxt(uint32_t f) { return f == 0x31545844u || f == 0x32545844u || f == 0x33545844u || f == 0x34545844u || f == 0x35545844u; }
static uint32_t bytes_per_pixel(uint32_t f)
{
    switch (f) {
    case 20: return 3;                              /* R8G8B8 */
    case 21: case 22: case 75: case 77: case 71: return 4;   /* A8R8G8B8 X8R8G8B8 D24S8 D24X8 D32 */
    case 23: case 24: case 25: case 26: case 80: case 70: return 2;   /* 565 X1555 A1555 A4444 D16 D16_LOCKABLE */
    case 28: case 50: case 41: return 1;            /* A8 L8 P8 */
    case 51: return 2;                              /* A8L8 */
    default: return 4;
    }
}
/* bytes of one row of 4x4 blocks (DXT) or of pixels, and the number of such rows */
static void level_layout(uint32_t f, uint32_t w, uint32_t h, uint32_t* pitch, uint32_t* rows)
{
    if (is_dxt(f)) {
        uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        *pitch = bw * (f == 0x31545844u ? 8u : 16u);
        *rows = bh;
    } else {
        *pitch = w * bytes_per_pixel(f);
        *rows = h;
    }
}

static uint32_t rect_offset(uint32_t rect, uint32_t format, uint32_t pitch)
{
    if (!rect) return 0;
    uint32_t x = MEM32(rect), y = MEM32(rect + 4);
    if (is_dxt(format)) return (y / 4) * pitch + (x / 4) * (format == 0x31545844u ? 8 : 16);
    return y * pitch + x * bytes_per_pixel(format);
}

static void com_AddRef(void) { uint32_t o = A32(0); RET(++MEM32(o + O_REF), 1); }
/* The last Release frees a resource: its bytes, then the object. The game makes a texture per movie frame (hundreds
 * a second during the intro on Windows), so keeping them filled the guest's 2 GB in seconds on the phone. A surface
 * that points into a texture's level (GetSurfaceLevel) owns no bytes; the device's back buffer and depth stay. */
static void com_Release(void)
{
    uint32_t o = A32(0), n = MEM32(o + O_REF) ? --MEM32(o + O_REF) : 0;
    if (!n && o != g_backbuffer && o != g_depth && o != g_device) {
        uint32_t kind = MEM32(o + O_KIND);
        if (kind == K_TEXTURE) {
            d3d8_backend_texture_free(MEM32(o + O_BACKEND));
            for (uint32_t l = 0; l < MEM32(o + O_LEVELS) && l < 16; l++)
                if (MEM32(o + O_LEVELDATA + l * 16)) hle_free(hle_ptr(MEM32(o + O_LEVELDATA + l * 16)));
            hle_com_free(o);
        } else if (kind == K_VB || kind == K_IB) {
            if (MEM32(o + O_DATA)) hle_free(hle_ptr(MEM32(o + O_DATA)));
            hle_com_free(o);
        } else if (kind == K_SURFACE) {
            uint32_t parent = MEM32(o + O_PARENT);
            if (!parent && MEM32(o + O_DATA)) hle_free(hle_ptr(MEM32(o + O_DATA)));
            hle_com_free(o);
        }
    }
    RET(n, 1);
}
static void com_QueryInterface(void) { uint32_t o = A32(0), out = A32(2); if (out) MEM32(out) = o; MEM32(o + O_REF)++; RET(D3D_OK, 3); }

/* Generic answers: D3D_OK and pop the stack, named in the log on first use */
#define OK_METHOD(fn, label, argc) static void fn(void) { FIRST(label); RET(D3D_OK, argc); }

/* --- IDirect3D8 ----------------------------------------------------------------------------------------------- */
static void d3_GetAdapterCount(void) { FIRST("IDirect3D8::GetAdapterCount"); RET(1, 1); }
static void d3_GetAdapterIdentifier(void)
{
    FIRST("IDirect3D8::GetAdapterIdentifier");
    unsigned char* id = APTR(3);
    if (id) {
        memset(id, 0, 1068);
        strcpy((char*)id, "hotd3_vulkan");
        strcpy((char*)id + 512, "HOTD3 Android Evolved (Direct3D 8 on the phone's GPU)");
    }
    RET(D3D_OK, 4);
}
/* Each size in both formats a desktop driver lists, 16-bit R5G6B5 (23) and 32-bit X8R8G8B8 (22): the game picks
 * its mode by size AND format (its settings' ColorMode), and finds no device without the one it wants. */
static const uint32_t k_modes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 960}, {1920, 1080}};
#define N_SIZES (sizeof k_modes / sizeof k_modes[0])
static void d3_GetAdapterModeCount(void) { FIRST("IDirect3D8::GetAdapterModeCount"); RET(N_SIZES * 2, 2); }
static void d3_EnumAdapterModes(void)
{
    FIRST("IDirect3D8::EnumAdapterModes");
    uint32_t i = A32(2), m = A32(3);
    if (i >= N_SIZES * 2 || !m) RET(D3DERR_INVALIDCALL, 4);
    MEM32(m) = k_modes[i / 2][0], MEM32(m + 4) = k_modes[i / 2][1], MEM32(m + 8) = 60, MEM32(m + 12) = i & 1 ? 22 : 23;
    RET(D3D_OK, 4);
}
static void d3_GetAdapterDisplayMode(void)
{
    FIRST("IDirect3D8::GetAdapterDisplayMode");
    uint32_t m = A32(2);
    if (m) MEM32(m) = 640, MEM32(m + 4) = 480, MEM32(m + 8) = 60, MEM32(m + 12) = 22;
    RET(D3D_OK, 3);
}
OK_METHOD(d3_CheckDeviceType, "IDirect3D8::CheckDeviceType", 6)
static void d3_CheckDeviceFormat(void)
{
    FIRST("IDirect3D8::CheckDeviceFormat");
    uint32_t f = A32(6);
    /* what the reference driver refused: 'YUY2'-style video formats; DXT1..5 and the usual RGB / depth formats pass */
    RET(f == 0x32595559u || f == 0x59565955u ? D3DERR_NOTAVAILABLE : D3D_OK, 7);
}
static void d3_CheckDeviceMultiSampleType(void) { FIRST("IDirect3D8::CheckDeviceMultiSampleType"); RET(A32(5) <= 1 ? D3D_OK : D3DERR_NOTAVAILABLE, 6); }
OK_METHOD(d3_CheckDepthStencilMatch, "IDirect3D8::CheckDepthStencilMatch", 6)
static void fill_caps(uint32_t c, uint32_t type)
{
    memset(hle_ptr(c), 0, 212);
    MEM32(c) = type;
    /* Caps (offset 8) and Caps2 (offset 0xC): CANRENDERWINDOWED (0x80000) is what the game's device selection needs in
     * window mode (sub 0x4B3430 at 0x4B38EC; without it, 0x82000004 and WinMain returns 1), FULLSCREENGAMMA 0x20000 */
    MEM32(c + 3 * 4) = 0x000A0000;
    MEM32(c + 5 * 4) = 0x8000000F;                  /* PresentationIntervals: immediate + 1..4 */
    MEM32(c + 7 * 4) = 0x001BFEF0;                  /* DevCaps: HW T&L, draw primitives 2, tl vertex in vid mem ... */
    MEM32(c + 8 * 4) = 0x00000EF2;                  /* PrimitiveMiscCaps: mask Z, cull none / CW / CCW, colour write
                                                     * enable, clip TL vertices, TSS arg temp, blend op (no
                                                     * NULLREFERENCE) */
    MEM32(c + 9 * 4) = 0x00736191;                  /* RasterCaps: dither, Z test, vertex / table / range / W / Z fog,
                                                     * LOD bias, Z bias, anisotropy, colour perspective (not
                                                     * Z-bufferless HSR, W buffer or edge antialiasing) */
    MEM32(c + 10 * 4) = 0xFF;                       /* ZCmpCaps */
    MEM32(c + 11 * 4) = 0x1FFF, MEM32(c + 12 * 4) = 0x1FFF;   /* Src / Dest blend */
    MEM32(c + 13 * 4) = 0xFF;                       /* AlphaCmpCaps */
    MEM32(c + 14 * 4) = 0x0001FFFF;                 /* ShadeCaps */
    MEM32(c + 15 * 4) = 0x0001EC07;                 /* TextureCaps: perspective, POW2, alpha, projected, cube, volume,
                                                     * mipmaps. Never SQUAREONLY (0x20): with it the game tiles its 2D
                                                     * pictures in squares and leaves gaps (title logo, menus) */
    MEM32(c + 16 * 4) = 0x07030700, MEM32(c + 17 * 4) = 0x07030700, MEM32(c + 18 * 4) = 0x07030700;
    MEM32(c + 19 * 4) = 0x3F, MEM32(c + 20 * 4) = 0x3F, MEM32(c + 21 * 4) = 0xFF;
    MEM32(c + 22 * 4) = 4096, MEM32(c + 23 * 4) = 4096, MEM32(c + 24 * 4) = 512;
    MEM32(c + 25 * 4) = 8192, MEM32(c + 26 * 4) = 4096, MEM32(c + 27 * 4) = 16;
    float f = 1e10f; memcpy(hle_ptr(c + 28 * 4), &f, 4);
    MEM32(c + 34 * 4) = 0x1FF, MEM32(c + 35 * 4) = 0x00080008;   /* Stencil, FVF caps (8 texcoords) */
    MEM32(c + 36 * 4) = 0x03FFFFFF;                 /* TextureOpCaps */
    MEM32(c + 37 * 4) = 8, MEM32(c + 38 * 4) = 8;   /* MaxTextureBlendStages, MaxSimultaneousTextures */
    MEM32(c + 39 * 4) = 0x3B, MEM32(c + 40 * 4) = 8, MEM32(c + 41 * 4) = 6;
    MEM32(c + 42 * 4) = 4, MEM32(c + 43 * 4) = 0;
    f = 64.0f; memcpy(hle_ptr(c + 44 * 4), &f, 4);
    MEM32(c + 45 * 4) = 0xFFFFF, MEM32(c + 46 * 4) = 0xFFFFF, MEM32(c + 47 * 4) = 16, MEM32(c + 48 * 4) = 255;
    MEM32(c + 49 * 4) = 0xFFFE0101, MEM32(c + 50 * 4) = 96;   /* vertex shader 1.1, 96 constants */
    MEM32(c + 51 * 4) = 0xFFFF0104;                 /* pixel shader 1.4 */
    f = 8.0f; memcpy(hle_ptr(c + 52 * 4), &f, 4);
}
static void d3_GetDeviceCaps(void) { FIRST("IDirect3D8::GetDeviceCaps"); if (A32(3)) fill_caps(A32(3), A32(2)); RET(D3D_OK, 4); }
static void d3_GetAdapterMonitor(void) { FIRST("IDirect3D8::GetAdapterMonitor"); RET(0x4D4F4E31u, 2); }
OK_METHOD(d3_RegisterSoftwareDevice, "IDirect3D8::RegisterSoftwareDevice", 2)

static uint32_t new_surface(uint32_t w, uint32_t h, uint32_t fmt, uint32_t usage, uint32_t pool, uint32_t data, uint32_t pitch,
                            uint32_t parent, uint32_t level);
static void d3_CreateDevice(void)
{
    FIRST("IDirect3D8::CreateDevice");
    uint32_t pp = A32(5), out = A32(6);
    if (!pp || !out) RET(D3DERR_INVALIDCALL, 7);
    uint32_t w = MEM32(pp), h = MEM32(pp + 4);
    if (!w) w = 640;
    if (!h) h = 480;
    fprintf(stderr, "[d3d8] CreateDevice %ux%u fmt %u windowed %u depth %u/%u (type %u, flags 0x%X)\n", w, h, MEM32(pp + 8),
            MEM32(pp + 28), MEM32(pp + 32), MEM32(pp + 36), A32(2), A32(4));
    if (!g_device) {
        g_device = hle_com_new(g_vt_dev, 64);
        MEM32(g_device + O_REF) = 1;
        uint32_t pitch = w * 4, data = hle_va(hle_alloc(pitch * h));
        g_backbuffer = new_surface(w, h, 22, 1 /* RENDERTARGET */, 0, data, pitch, 0, 0);
        g_depth = new_surface(w, h, MEM32(pp + 36) ? MEM32(pp + 36) : 75, 2 /* DEPTHSTENCIL */, 0, 0, 0, 0, 0);
        set_default_states();
        d3d8_backend_init(w, h);
    }
    MEM32(out) = g_device;
    RET(D3D_OK, 7);
}

/* --- resources ------------------------------------------------------------------------------------------------ */
static uint32_t new_surface(uint32_t w, uint32_t h, uint32_t fmt, uint32_t usage, uint32_t pool, uint32_t data, uint32_t pitch,
                            uint32_t parent, uint32_t level)
{
    uint32_t s = obj_new(g_vt_surf, K_SURFACE);
    MEM32(s + O_W) = w, MEM32(s + O_H) = h, MEM32(s + O_FMT) = fmt, MEM32(s + O_USAGE) = usage, MEM32(s + O_POOL) = pool;
    if (!data && !parent) {
        uint32_t rows;
        level_layout(fmt, w, h, &pitch, &rows);
        data = hle_va(hle_alloc(pitch * rows ? pitch * rows : 4));
    }
    MEM32(s + O_DATA) = data, MEM32(s + O_PITCH) = pitch, MEM32(s + O_PARENT) = parent, MEM32(s + O_LEVEL) = level;
    return s;
}

static void dv_CreateTexture(void)
{
    FIRST("IDirect3DDevice8::CreateTexture");
    uint32_t w = A32(1), h = A32(2), levels = A32(3), usage = A32(4), fmt = A32(5), pool = A32(6), out = A32(7);
    if (!out || !w || !h) RET(D3DERR_INVALIDCALL, 8);
    if (!levels) { levels = 1; for (uint32_t m = w > h ? w : h; m > 1; m >>= 1) levels++; }
    if (levels > 16) levels = 16;
    uint32_t t = obj_new(g_vt_tex, K_TEXTURE);
    MEM32(t + O_W) = w, MEM32(t + O_H) = h, MEM32(t + O_LEVELS) = levels, MEM32(t + O_FMT) = fmt;
    MEM32(t + O_POOL) = pool, MEM32(t + O_USAGE) = usage;
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1, pitch, rows;
        level_layout(fmt, lw, lh, &pitch, &rows);
        uint32_t e = t + O_LEVELDATA + l * 16;
        MEM32(e) = hle_va(hle_alloc(pitch * rows)), MEM32(e + 4) = pitch, MEM32(e + 8) = lw, MEM32(e + 12) = lh;
    }
    MEM32(t + O_BACKEND) = d3d8_backend_texture_new(t, w, h, levels, fmt);
    prof_add(g_prof_fmt, 64, fmt);
    d3d8_stats.textures++;
    MEM32(out) = t;
    RET(D3D_OK, 8);
}

static void dv_CreateBuffer(int index, uint32_t argc)
{
    uint32_t len = A32(1), usage = A32(2), fvf_or_fmt = A32(3), pool = A32(4), out = A32(5);
    if (!out) RET(D3DERR_INVALIDCALL, argc);
    uint32_t b = obj_new(index ? g_vt_ib : g_vt_vb, index ? K_IB : K_VB);
    MEM32(b + O_SIZE) = len, MEM32(b + O_USAGE) = usage, MEM32(b + O_POOL) = pool;
    MEM32(b + (index ? O_FMT : O_FVF)) = fvf_or_fmt;
    MEM32(b + O_DATA) = hle_va(hle_alloc(len ? len : 4));
    MEM32(out) = b;
    RET(D3D_OK, argc);
}
static void dv_CreateVertexBuffer(void) { FIRST("IDirect3DDevice8::CreateVertexBuffer"); dv_CreateBuffer(0, 6); }
static void dv_CreateIndexBuffer(void) { FIRST("IDirect3DDevice8::CreateIndexBuffer"); dv_CreateBuffer(1, 6); }

static void dv_CreateSurfaceGeneric(uint32_t w, uint32_t h, uint32_t fmt, uint32_t usage, uint32_t out, uint32_t argc)
{
    if (!out) RET(D3DERR_INVALIDCALL, argc);
    MEM32(out) = new_surface(w, h, fmt, usage, 0, 0, 0, 0, 0);
    RET(D3D_OK, argc);
}
static void dv_CreateRenderTarget(void) { FIRST("IDirect3DDevice8::CreateRenderTarget"); dv_CreateSurfaceGeneric(A32(1), A32(2), A32(3), 1, A32(6), 7); }
static void dv_CreateDepthStencilSurface(void) { FIRST("IDirect3DDevice8::CreateDepthStencilSurface"); dv_CreateSurfaceGeneric(A32(1), A32(2), A32(3), 2, A32(5), 6); }
static void dv_CreateImageSurface(void) { FIRST("IDirect3DDevice8::CreateImageSurface"); dv_CreateSurfaceGeneric(A32(1), A32(2), A32(3), 0, A32(4), 5); }

/* textures */
static void tx_GetLevelCount(void) { RET(MEM32(A32(0) + O_LEVELS), 1); }
static void tx_GetLevelDesc(void)
{
    uint32_t t = A32(0), l = A32(1), d = A32(2);
    if (l >= MEM32(t + O_LEVELS) || !d) RET(D3DERR_INVALIDCALL, 3);
    uint32_t e = t + O_LEVELDATA + l * 16, pitch, rows;
    level_layout(MEM32(t + O_FMT), MEM32(e + 8), MEM32(e + 12), &pitch, &rows);
    MEM32(d) = MEM32(t + O_FMT), MEM32(d + 4) = 1 /* SURFACE */, MEM32(d + 8) = MEM32(t + O_USAGE), MEM32(d + 12) = MEM32(t + O_POOL);
    MEM32(d + 16) = pitch * rows, MEM32(d + 20) = 0, MEM32(d + 24) = MEM32(e + 8), MEM32(d + 28) = MEM32(e + 12);
    RET(D3D_OK, 3);
}
static void tx_LockRect(void)
{
    FIRST("IDirect3DTexture8::LockRect");
    uint32_t t = A32(0), l = A32(1), lr = A32(2), r = A32(3);
    if (l >= MEM32(t + O_LEVELS) || !lr) RET(D3DERR_INVALIDCALL, 5);
    uint32_t e = t + O_LEVELDATA + l * 16, pitch = MEM32(e + 4), data = MEM32(e);
    data += rect_offset(r, MEM32(t + O_FMT), pitch);
    MEM32(lr) = pitch, MEM32(lr + 4) = data;
    RET(D3D_OK, 5);
}
static void tx_UnlockRect(void)
{
    uint32_t t = A32(0), l = A32(1);
    if (l < MEM32(t + O_LEVELS)) {
        uint32_t e = t + O_LEVELDATA + l * 16;
        d3d8_backend_texture_upload(MEM32(t + O_BACKEND), t, l, MEM32(e + 8), MEM32(e + 12), MEM32(t + O_FMT),
                                    hle_ptr(MEM32(e)), MEM32(e + 4));
    }
    RET(D3D_OK, 2);
}
static void tx_GetSurfaceLevel(void)
{
    FIRST("IDirect3DTexture8::GetSurfaceLevel");
    uint32_t t = A32(0), l = A32(1), out = A32(2);
    if (l >= MEM32(t + O_LEVELS) || !out) RET(D3DERR_INVALIDCALL, 3);
    uint32_t e = t + O_LEVELDATA + l * 16;
    MEM32(out) = new_surface(MEM32(e + 8), MEM32(e + 12), MEM32(t + O_FMT), MEM32(t + O_USAGE), MEM32(t + O_POOL),
                             MEM32(e), MEM32(e + 4), t, l);
    RET(D3D_OK, 3);
}
static void res_GetType(void) { uint32_t k = MEM32(A32(0) + O_KIND); RET(k == K_TEXTURE ? 3 : k == K_SURFACE ? 1 : k == K_VB ? 6 : 7, 1); }
static void res_GetDevice(void) { if (A32(1)) MEM32(A32(1)) = g_device; RET(D3D_OK, 2); }
static void res_GetPriority(void) { RET(0, 1); }
static void res_SetPriority(void) { RET(0, 2); }
static void res_PreLoad(void) { RET(0, 1); }
static void tx_SetLOD(void) { RET(0, 2); }
static void tx_GetLOD(void) { RET(0, 1); }
OK_METHOD(res_SetPrivateData, "IDirect3DResource8::SetPrivateData", 5)
static void res_GetPrivateData(void) { RET(0x88760866u /* NOTFOUND */, 4); }
OK_METHOD(res_FreePrivateData, "IDirect3DResource8::FreePrivateData", 2)
OK_METHOD(tx_AddDirtyRect, "IDirect3DTexture8::AddDirtyRect", 2)

/* surfaces */
static void sf_GetDesc(void)
{
    uint32_t s = A32(0), d = A32(1);
    if (!d) RET(D3DERR_INVALIDCALL, 2);
    MEM32(d) = MEM32(s + O_FMT), MEM32(d + 4) = 1, MEM32(d + 8) = MEM32(s + O_USAGE), MEM32(d + 12) = MEM32(s + O_POOL);
    MEM32(d + 16) = MEM32(s + O_PITCH) * MEM32(s + O_H), MEM32(d + 20) = 0, MEM32(d + 24) = MEM32(s + O_W), MEM32(d + 28) = MEM32(s + O_H);
    RET(D3D_OK, 2);
}
static void sf_LockRect(void)
{
    FIRST("IDirect3DSurface8::LockRect");
    uint32_t s = A32(0), lr = A32(1), r = A32(2), data = MEM32(s + O_DATA), pitch = MEM32(s + O_PITCH);
    if (!lr || !data) RET(D3DERR_INVALIDCALL, 4);
    data += rect_offset(r, MEM32(s + O_FMT), pitch);
    MEM32(lr) = pitch, MEM32(lr + 4) = data;
    RET(D3D_OK, 4);
}
static void sf_UnlockRect(void)
{
    uint32_t s = A32(0), t = MEM32(s + O_PARENT);
    if (t && MEM32(t + O_KIND) == K_TEXTURE)
        d3d8_backend_texture_upload(MEM32(t + O_BACKEND), t, MEM32(s + O_LEVEL), MEM32(s + O_W), MEM32(s + O_H),
                                    MEM32(s + O_FMT), hle_ptr(MEM32(s + O_DATA)), MEM32(s + O_PITCH));
    RET(D3D_OK, 1);
}
static void sf_GetContainer(void)
{
    uint32_t s = A32(0), out = A32(2);
    if (!out) RET(D3DERR_INVALIDCALL, 3);
    MEM32(out) = MEM32(s + O_PARENT) ? MEM32(s + O_PARENT) : g_device;
    RET(D3D_OK, 3);
}

/* vertex and index buffers: Lock(this, offset, size, &data, flags) */
static void buf_Lock(void)
{
    uint32_t b = A32(0), off = A32(1), out = A32(3);
    if (!out) RET(D3DERR_INVALIDCALL, 5);
    MEM32(out) = MEM32(b + O_DATA) + off;
    RET(D3D_OK, 5);
}
static void buf_Unlock(void) { RET(D3D_OK, 1); }
static void vb_GetDesc(void)
{
    uint32_t b = A32(0), d = A32(1);
    if (d) MEM32(d) = 100 /* VERTEXDATA */, MEM32(d + 4) = 6, MEM32(d + 8) = MEM32(b + O_USAGE), MEM32(d + 12) = MEM32(b + O_POOL),
                 MEM32(d + 16) = MEM32(b + O_SIZE), MEM32(d + 20) = MEM32(b + O_FVF);
    RET(D3D_OK, 2);
}
static void ib_GetDesc(void)
{
    uint32_t b = A32(0), d = A32(1);
    if (d) MEM32(d) = MEM32(b + O_FMT), MEM32(d + 4) = 7, MEM32(d + 8) = MEM32(b + O_USAGE), MEM32(d + 12) = MEM32(b + O_POOL),
                 MEM32(d + 16) = MEM32(b + O_SIZE);
    RET(D3D_OK, 2);
}

/* --- profile (HOTD3_D3D_PROFILE=<frames>): every distinct value the game uses, printed at that frame ------------ */
static void prof_add(prof_t* t, int cap, uint32_t key)
{
    for (int i = 0; i < cap; i++) {
        if (t[i].count && t[i].key == key) { t[i].count++; return; }
        if (!t[i].count) { t[i].key = key, t[i].count = 1; return; }
    }
}
static void prof_dump(const char* name, const prof_t* t, int cap, int split)
{
    fprintf(stderr, "[d3d8 profile] %s:", name);
    for (int i = 0; i < cap && t[i].count; i++)
        if (split) fprintf(stderr, " %u=%u(%u)", t[i].key >> 16, t[i].key & 0xFFFF, t[i].count);
        else fprintf(stderr, " 0x%X(%u)", t[i].key, t[i].count);
    fprintf(stderr, "\n");
}
static int g_prof_at = -1;
static void prof_frame(void)
{
    if (g_prof_at < 0) { const char* e = getenv("HOTD3_D3D_PROFILE"); g_prof_at = e ? atoi(e) : 0; }
    if (g_prof_at && d3d8_stats.frames == (uint64_t)g_prof_at) {
        prof_dump("FVF", g_prof_fvf, 64, 0);
        prof_dump("primitive type", g_prof_prim, 64, 0);
        prof_dump("texture format", g_prof_fmt, 64, 0);
        prof_dump("light type", g_prof_light, 16, 0);
        prof_dump("render state=value", g_prof_rs, 1024, 1);
        prof_dump("stage*32+state=value", g_prof_tss, 1024, 1);
    }
}

/* --- IDirect3DDevice8: state ---------------------------------------------------------------------------------- */
static uint32_t g_rs[256], g_tss[8][32], g_tex[8], g_vs, g_ps, g_stream_vb[16], g_stream_stride[16], g_ib, g_ib_base;
static float g_xf[512][16];
static float g_lights[8][26], g_material[17];
static uint32_t g_light_on[8];
static uint32_t g_viewport[6];

/* Direct3D 8's defaults (the SDK's tables): the game sets only what it changes */
static void set_default_states(void)
{
    memset(g_rs, 0, sizeof g_rs);
    g_rs[7] = 1;                /* ZENABLE (an auto depth buffer) */
    g_rs[8] = 3;                /* FILLMODE solid */
    g_rs[9] = 2;                /* SHADEMODE gouraud */
    g_rs[14] = 1;               /* ZWRITEENABLE */
    g_rs[16] = 1;               /* LASTPIXEL */
    g_rs[19] = 2, g_rs[20] = 1; /* SRCBLEND one, DESTBLEND zero */
    g_rs[22] = 3;               /* CULLMODE ccw */
    g_rs[23] = 4;               /* ZFUNC lessequal */
    g_rs[25] = 8;               /* ALPHAFUNC always */
    g_rs[53] = g_rs[54] = g_rs[55] = 1;   /* STENCIL ops keep */
    g_rs[56] = 8;               /* STENCILFUNC always */
    g_rs[58] = g_rs[59] = 0xFFFFFFFFu;    /* STENCILMASK, STENCILWRITEMASK */
    g_rs[60] = 0xFFFFFFFFu;     /* TEXTUREFACTOR */
    g_rs[136] = 1;              /* CLIPPING */
    g_rs[137] = 1;              /* LIGHTING */
    g_rs[141] = 1;              /* COLORVERTEX */
    g_rs[143] = 0;              /* NORMALIZENORMALS */
    g_rs[145] = 1, g_rs[146] = 2, g_rs[147] = 0, g_rs[148] = 0;   /* material sources: color1, color2, material, material */
    g_rs[168] = 0xF;            /* COLORWRITEENABLE */
    float one = 1.0f;
    memcpy(&g_rs[37], &one, 4); /* FOGEND 1.0 */
    memcpy(&g_rs[38], &one, 4); /* FOGDENSITY 1.0 */
    memset(g_tss, 0, sizeof g_tss);
    for (int i = 0; i < 8; i++) {
        g_tss[i][1] = i ? 1 : 4;            /* COLOROP: modulate on stage 0, disable after */
        g_tss[i][2] = 2, g_tss[i][3] = 1;   /* COLORARG1 texture, COLORARG2 current */
        g_tss[i][4] = i ? 1 : 2;            /* ALPHAOP: selectarg1 on stage 0 */
        g_tss[i][5] = 2, g_tss[i][6] = 1;
        g_tss[i][11] = (uint32_t)i;         /* TEXCOORDINDEX */
        g_tss[i][13] = g_tss[i][14] = g_tss[i][25] = 1;   /* ADDRESSU/V/W wrap */
        g_tss[i][16] = g_tss[i][17] = 1;    /* MAG/MINFILTER point */
    }
    for (int i = 0; i < 512; i++)   /* every transform: identity */
        for (int k = 0; k < 16; k++) g_xf[i][k] = (k % 5) == 0 ? 1.0f : 0.0f;
}

static void dv_TestCooperativeLevel(void) { RET(D3D_OK, 1); }
static void dv_GetAvailableTextureMem(void) { RET(512u << 20, 1); }
static void dv_GetDirect3D(void) { extern uint32_t g_hotd3_d3d; if (A32(1)) MEM32(A32(1)) = g_hotd3_d3d, MEM32(g_hotd3_d3d + O_REF)++; RET(D3D_OK, 2); }
static void dv_GetDeviceCaps(void) { FIRST("IDirect3DDevice8::GetDeviceCaps"); if (A32(1)) fill_caps(A32(1), 1); RET(D3D_OK, 2); }
static void dv_GetDisplayMode(void) { uint32_t m = A32(1); if (m) MEM32(m) = 640, MEM32(m + 4) = 480, MEM32(m + 8) = 60, MEM32(m + 12) = 22; RET(D3D_OK, 2); }
static void dv_Present(void)
{
    d3d8_stats.frames++;
    prof_frame();
    d3d8_backend_present();
    RET(D3D_OK, 5);
}
static void dv_GetBackBuffer(void) { FIRST("IDirect3DDevice8::GetBackBuffer"); if (A32(3)) MEM32(A32(3)) = g_backbuffer, MEM32(g_backbuffer + O_REF)++; RET(D3D_OK, 4); }
static void dv_GetRenderTarget(void) { if (A32(1)) MEM32(A32(1)) = g_backbuffer, MEM32(g_backbuffer + O_REF)++; RET(D3D_OK, 2); }
static void dv_GetDepthStencilSurface(void) { if (A32(1)) MEM32(A32(1)) = g_depth, MEM32(g_depth + O_REF)++; RET(D3D_OK, 2); }
static void dv_SetRenderTarget(void) { FIRST("IDirect3DDevice8::SetRenderTarget"); d3d8_stats.render_targets++; RET(D3D_OK, 3); }
static void dv_BeginScene(void) { RET(D3D_OK, 1); }
static void dv_EndScene(void) { RET(D3D_OK, 1); }
static void dv_Clear(void)
{
    d3d8_stats.clears++;
    uint32_t count = A32(1), rects = A32(2);
    d3d8_backend_clear(A32(3), A32(4), hle_a32(5), A32(6), g_viewport, rects ? count : 0,
                       rects && count ? (const int32_t*)hle_ptr(rects) : NULL);
    RET(D3D_OK, 7);
}
static void dv_SetTransform(void) { uint32_t s = A32(1), m = A32(2); if (s < 512 && m) memcpy(g_xf[s], hle_ptr(m), 64); RET(D3D_OK, 3); }
static void dv_GetTransform(void) { uint32_t s = A32(1), m = A32(2); if (s < 512 && m) memcpy(hle_ptr(m), g_xf[s], 64); RET(D3D_OK, 3); }
OK_METHOD(dv_MultiplyTransform, "IDirect3DDevice8::MultiplyTransform", 3)
static void dv_SetViewport(void) { if (A32(1)) memcpy(g_viewport, hle_ptr(A32(1)), 24); RET(D3D_OK, 2); }
static void dv_GetViewport(void) { if (A32(1)) memcpy(hle_ptr(A32(1)), g_viewport, 24); RET(D3D_OK, 2); }
static void dv_SetMaterial(void) { FIRST("IDirect3DDevice8::SetMaterial"); if (A32(1)) memcpy(g_material, hle_ptr(A32(1)), 68); RET(D3D_OK, 2); }
OK_METHOD(dv_GetMaterial, "IDirect3DDevice8::GetMaterial", 2)
static void dv_SetLight(void) { FIRST("IDirect3DDevice8::SetLight"); uint32_t i = A32(1); if (A32(2)) { prof_add(g_prof_light, 16, MEM32(A32(2))); if (i < 8) memcpy(g_lights[i], hle_ptr(A32(2)), 104); } RET(D3D_OK, 3); }
OK_METHOD(dv_GetLight, "IDirect3DDevice8::GetLight", 3)
static void dv_LightEnable(void) { FIRST("IDirect3DDevice8::LightEnable"); if (A32(1) < 8) g_light_on[A32(1)] = A32(2); RET(D3D_OK, 3); }
OK_METHOD(dv_GetLightEnable, "IDirect3DDevice8::GetLightEnable", 3)
OK_METHOD(dv_SetClipPlane, "IDirect3DDevice8::SetClipPlane", 3)
OK_METHOD(dv_GetClipPlane, "IDirect3DDevice8::GetClipPlane", 3)
static void dv_SetRenderState(void) { uint32_t s = A32(1); if (s < 256) g_rs[s] = A32(2); prof_add(g_prof_rs, 1024, s << 16 | (A32(2) & 0xFFFFu)); RET(D3D_OK, 3); }
static void dv_GetRenderState(void) { uint32_t s = A32(1); if (A32(2)) MEM32(A32(2)) = s < 256 ? g_rs[s] : 0; RET(D3D_OK, 3); }
OK_METHOD(dv_BeginStateBlock, "IDirect3DDevice8::BeginStateBlock", 1)
static void dv_EndStateBlock(void) { FIRST("IDirect3DDevice8::EndStateBlock"); if (A32(1)) MEM32(A32(1)) = 1; RET(D3D_OK, 2); }
OK_METHOD(dv_ApplyStateBlock, "IDirect3DDevice8::ApplyStateBlock", 2)
OK_METHOD(dv_CaptureStateBlock, "IDirect3DDevice8::CaptureStateBlock", 2)
OK_METHOD(dv_DeleteStateBlock, "IDirect3DDevice8::DeleteStateBlock", 2)
static void dv_CreateStateBlock(void) { FIRST("IDirect3DDevice8::CreateStateBlock"); if (A32(2)) MEM32(A32(2)) = 1; RET(D3D_OK, 3); }
OK_METHOD(dv_SetClipStatus, "IDirect3DDevice8::SetClipStatus", 2)
OK_METHOD(dv_GetClipStatus, "IDirect3DDevice8::GetClipStatus", 2)
static void dv_GetTexture(void) { uint32_t s = A32(1); if (A32(2)) MEM32(A32(2)) = s < 8 ? g_tex[s] : 0; RET(D3D_OK, 3); }
static void dv_SetTexture(void) { uint32_t s = A32(1); if (s < 8) g_tex[s] = A32(2); RET(D3D_OK, 3); }
static void dv_GetTextureStageState(void) { uint32_t s = A32(1), t = A32(2); if (A32(3)) MEM32(A32(3)) = s < 8 && t < 32 ? g_tss[s][t] : 0; RET(D3D_OK, 4); }
static void dv_SetTextureStageState(void) { uint32_t s = A32(1), t = A32(2); if (s < 8 && t < 32) g_tss[s][t] = A32(3); prof_add(g_prof_tss, 1024, (s * 32 + t) << 16 | (A32(3) & 0xFFFFu)); RET(D3D_OK, 4); }
static void dv_ValidateDevice(void) { if (A32(1)) MEM32(A32(1)) = 1; RET(D3D_OK, 2); }
OK_METHOD(dv_GetInfo, "IDirect3DDevice8::GetInfo", 4)
OK_METHOD(dv_SetPaletteEntries, "IDirect3DDevice8::SetPaletteEntries", 3)
OK_METHOD(dv_GetPaletteEntries, "IDirect3DDevice8::GetPaletteEntries", 3)
OK_METHOD(dv_SetCurrentTexturePalette, "IDirect3DDevice8::SetCurrentTexturePalette", 2)
OK_METHOD(dv_GetCurrentTexturePalette, "IDirect3DDevice8::GetCurrentTexturePalette", 2)

/* --- drawing -------------------------------------------------------------------------------------------------- */
static d3d8_state_t draw_state(void)
{
    prof_add(g_prof_fvf, 64, g_vs);
    d3d8_state_t s;
    s.render_state = g_rs;
    s.stage_state = &g_tss[0][0];
    s.textures = g_tex;
    s.transforms = &g_xf[0][0];
    s.viewport = g_viewport;
    s.fvf = g_vs;
    s.pixel_shader = g_ps;
    s.lights = &g_lights[0][0];
    s.light_on = g_light_on;
    s.material = g_material;
    return s;
}
static void dv_DrawPrimitive(void)
{
    FIRST("IDirect3DDevice8::DrawPrimitive");
    d3d8_stats.dp++; prof_add(g_prof_prim, 64, A32(1));
    uint32_t vb = g_stream_vb[0];
    d3d8_state_t s = draw_state();
    if (vb) d3d8_backend_draw(&s, A32(1), A32(3), hle_ptr(MEM32(vb + O_DATA)), g_stream_stride[0], A32(2), NULL, 0, 0);
    RET(D3D_OK, 4);
}
static void dv_DrawIndexedPrimitive(void)
{
    FIRST("IDirect3DDevice8::DrawIndexedPrimitive");
    d3d8_stats.dip++; prof_add(g_prof_prim, 64, A32(1));
    uint32_t vb = g_stream_vb[0], ib = g_ib;
    d3d8_state_t s = draw_state();
    if (vb && ib)
        d3d8_backend_draw(&s, A32(1), A32(5), hle_ptr(MEM32(vb + O_DATA)), g_stream_stride[0], g_ib_base,
                          hle_ptr(MEM32(ib + O_DATA)), MEM32(ib + O_FMT) == 102 ? 4 : 2, A32(4));
    RET(D3D_OK, 6);
}
static void dv_DrawPrimitiveUP(void)
{
    FIRST("IDirect3DDevice8::DrawPrimitiveUP");
    d3d8_stats.dpup++; prof_add(g_prof_prim, 64, A32(1));
    d3d8_state_t s = draw_state();
    d3d8_backend_draw(&s, A32(1), A32(2), APTR(3), A32(4), 0, NULL, 0, 0);
    RET(D3D_OK, 5);
}
static void dv_DrawIndexedPrimitiveUP(void)
{
    FIRST("IDirect3DDevice8::DrawIndexedPrimitiveUP");
    d3d8_stats.dipup++; prof_add(g_prof_prim, 64, A32(1));
    d3d8_state_t s = draw_state();
    d3d8_backend_draw(&s, A32(1), A32(4), APTR(7), A32(8), 0, APTR(5), A32(6) == 102 ? 4 : 2, 0);
    RET(D3D_OK, 9);
}
OK_METHOD(dv_ProcessVertices, "IDirect3DDevice8::ProcessVertices", 6)
static uint32_t g_next_shader = 0x10000;
static void dv_CreateVertexShader(void) { FIRST("IDirect3DDevice8::CreateVertexShader"); if (A32(3)) MEM32(A32(3)) = g_next_shader += 2; RET(D3D_OK, 5); }
static void dv_SetVertexShader(void) { g_vs = A32(1); RET(D3D_OK, 2); }
static void dv_GetVertexShader(void) { if (A32(1)) MEM32(A32(1)) = g_vs; RET(D3D_OK, 2); }
OK_METHOD(dv_DeleteVertexShader, "IDirect3DDevice8::DeleteVertexShader", 2)
OK_METHOD(dv_SetVertexShaderConstant, "IDirect3DDevice8::SetVertexShaderConstant", 4)
OK_METHOD(dv_GetVertexShaderConstant, "IDirect3DDevice8::GetVertexShaderConstant", 4)
OK_METHOD(dv_GetVertexShaderDeclaration, "IDirect3DDevice8::GetVertexShaderDeclaration", 4)
OK_METHOD(dv_GetVertexShaderFunction, "IDirect3DDevice8::GetVertexShaderFunction", 4)
static void dv_SetStreamSource(void) { uint32_t n = A32(1); if (n < 16) g_stream_vb[n] = A32(2), g_stream_stride[n] = A32(3); RET(D3D_OK, 4); }
static void dv_GetStreamSource(void) { uint32_t n = A32(1); if (n < 16) { if (A32(2)) MEM32(A32(2)) = g_stream_vb[n]; if (A32(3)) MEM32(A32(3)) = g_stream_stride[n]; } RET(D3D_OK, 4); }
static void dv_SetIndices(void) { g_ib = A32(1), g_ib_base = A32(2); RET(D3D_OK, 3); }
static void dv_GetIndices(void) { if (A32(1)) MEM32(A32(1)) = g_ib; if (A32(2)) MEM32(A32(2)) = g_ib_base; RET(D3D_OK, 3); }
static void dv_CreatePixelShader(void) { FIRST("IDirect3DDevice8::CreatePixelShader"); if (A32(2)) MEM32(A32(2)) = g_next_shader += 2; RET(D3D_OK, 3); }
static void dv_SetPixelShader(void) { g_ps = A32(1); RET(D3D_OK, 2); }
static void dv_GetPixelShader(void) { if (A32(1)) MEM32(A32(1)) = g_ps; RET(D3D_OK, 2); }
OK_METHOD(dv_DeletePixelShader, "IDirect3DDevice8::DeletePixelShader", 2)
OK_METHOD(dv_SetPixelShaderConstant, "IDirect3DDevice8::SetPixelShaderConstant", 4)
OK_METHOD(dv_GetPixelShaderConstant, "IDirect3DDevice8::GetPixelShaderConstant", 4)
OK_METHOD(dv_GetPixelShaderFunction, "IDirect3DDevice8::GetPixelShaderFunction", 4)
OK_METHOD(dv_DrawRectPatch, "IDirect3DDevice8::DrawRectPatch", 4)
OK_METHOD(dv_DrawTriPatch, "IDirect3DDevice8::DrawTriPatch", 4)
OK_METHOD(dv_DeletePatch, "IDirect3DDevice8::DeletePatch", 2)
OK_METHOD(dv_ResourceManagerDiscardBytes, "IDirect3DDevice8::ResourceManagerDiscardBytes", 2)
static void dv_GetCreationParameters(void) { uint32_t p = A32(1); if (p) MEM32(p) = 0, MEM32(p + 4) = 1, MEM32(p + 8) = 0, MEM32(p + 12) = 0x44; RET(D3D_OK, 2); }
OK_METHOD(dv_SetCursorProperties, "IDirect3DDevice8::SetCursorProperties", 4)
static void dv_SetCursorPosition(void) { RET(0, 4); }
static void dv_ShowCursor(void) { RET(0, 2); }
OK_METHOD(dv_CreateAdditionalSwapChain, "IDirect3DDevice8::CreateAdditionalSwapChain", 3)
OK_METHOD(dv_Reset, "IDirect3DDevice8::Reset", 2)
static void dv_GetRasterStatus(void) { uint32_t p = A32(1); if (p) MEM32(p) = 0, MEM32(p + 4) = 0; RET(D3D_OK, 2); }
static void dv_SetGammaRamp(void) { RET(0, 3); }
static void dv_GetGammaRamp(void) { RET(0, 2); }
OK_METHOD(dv_CreateVolumeTexture, "IDirect3DDevice8::CreateVolumeTexture (not supported)", 9)
OK_METHOD(dv_CreateCubeTexture, "IDirect3DDevice8::CreateCubeTexture (not supported)", 7)
OK_METHOD(dv_CopyRects, "IDirect3DDevice8::CopyRects", 6)
OK_METHOD(dv_UpdateTexture, "IDirect3DDevice8::UpdateTexture", 3)
OK_METHOD(dv_GetFrontBuffer, "IDirect3DDevice8::GetFrontBuffer", 2)

/* --- registration --------------------------------------------------------------------------------------------- */
uint32_t g_hotd3_d3d;

static void Direct3DCreate8(void)
{
    FIRST("Direct3DCreate8");
    static int ready;
    if (!ready) {
        ready = 1;
        static const win32hle_shim d3[] = {
            {"IDirect3D8::QueryInterface", com_QueryInterface}, {"IDirect3D8::AddRef", com_AddRef}, {"IDirect3D8::Release", com_Release},
            {"IDirect3D8::RegisterSoftwareDevice", d3_RegisterSoftwareDevice}, {"IDirect3D8::GetAdapterCount", d3_GetAdapterCount},
            {"IDirect3D8::GetAdapterIdentifier", d3_GetAdapterIdentifier}, {"IDirect3D8::GetAdapterModeCount", d3_GetAdapterModeCount},
            {"IDirect3D8::EnumAdapterModes", d3_EnumAdapterModes}, {"IDirect3D8::GetAdapterDisplayMode", d3_GetAdapterDisplayMode},
            {"IDirect3D8::CheckDeviceType", d3_CheckDeviceType}, {"IDirect3D8::CheckDeviceFormat", d3_CheckDeviceFormat},
            {"IDirect3D8::CheckDeviceMultiSampleType", d3_CheckDeviceMultiSampleType},
            {"IDirect3D8::CheckDepthStencilMatch", d3_CheckDepthStencilMatch}, {"IDirect3D8::GetDeviceCaps", d3_GetDeviceCaps},
            {"IDirect3D8::GetAdapterMonitor", d3_GetAdapterMonitor}, {"IDirect3D8::CreateDevice", d3_CreateDevice}, {0, 0}};
        static const win32hle_shim dv[] = {
            {"IDirect3DDevice8::QueryInterface", com_QueryInterface}, {"IDirect3DDevice8::AddRef", com_AddRef},
            {"IDirect3DDevice8::Release", com_Release}, {"IDirect3DDevice8::TestCooperativeLevel", dv_TestCooperativeLevel},
            {"IDirect3DDevice8::GetAvailableTextureMem", dv_GetAvailableTextureMem},
            {"IDirect3DDevice8::ResourceManagerDiscardBytes", dv_ResourceManagerDiscardBytes},
            {"IDirect3DDevice8::GetDirect3D", dv_GetDirect3D}, {"IDirect3DDevice8::GetDeviceCaps", dv_GetDeviceCaps},
            {"IDirect3DDevice8::GetDisplayMode", dv_GetDisplayMode}, {"IDirect3DDevice8::GetCreationParameters", dv_GetCreationParameters},
            {"IDirect3DDevice8::SetCursorProperties", dv_SetCursorProperties}, {"IDirect3DDevice8::SetCursorPosition", dv_SetCursorPosition},
            {"IDirect3DDevice8::ShowCursor", dv_ShowCursor}, {"IDirect3DDevice8::CreateAdditionalSwapChain", dv_CreateAdditionalSwapChain},
            {"IDirect3DDevice8::Reset", dv_Reset}, {"IDirect3DDevice8::Present", dv_Present},
            {"IDirect3DDevice8::GetBackBuffer", dv_GetBackBuffer}, {"IDirect3DDevice8::GetRasterStatus", dv_GetRasterStatus},
            {"IDirect3DDevice8::SetGammaRamp", dv_SetGammaRamp}, {"IDirect3DDevice8::GetGammaRamp", dv_GetGammaRamp},
            {"IDirect3DDevice8::CreateTexture", dv_CreateTexture}, {"IDirect3DDevice8::CreateVolumeTexture", dv_CreateVolumeTexture},
            {"IDirect3DDevice8::CreateCubeTexture", dv_CreateCubeTexture}, {"IDirect3DDevice8::CreateVertexBuffer", dv_CreateVertexBuffer},
            {"IDirect3DDevice8::CreateIndexBuffer", dv_CreateIndexBuffer}, {"IDirect3DDevice8::CreateRenderTarget", dv_CreateRenderTarget},
            {"IDirect3DDevice8::CreateDepthStencilSurface", dv_CreateDepthStencilSurface},
            {"IDirect3DDevice8::CreateImageSurface", dv_CreateImageSurface}, {"IDirect3DDevice8::CopyRects", dv_CopyRects},
            {"IDirect3DDevice8::UpdateTexture", dv_UpdateTexture}, {"IDirect3DDevice8::GetFrontBuffer", dv_GetFrontBuffer},
            {"IDirect3DDevice8::SetRenderTarget", dv_SetRenderTarget}, {"IDirect3DDevice8::GetRenderTarget", dv_GetRenderTarget},
            {"IDirect3DDevice8::GetDepthStencilSurface", dv_GetDepthStencilSurface}, {"IDirect3DDevice8::BeginScene", dv_BeginScene},
            {"IDirect3DDevice8::EndScene", dv_EndScene}, {"IDirect3DDevice8::Clear", dv_Clear},
            {"IDirect3DDevice8::SetTransform", dv_SetTransform}, {"IDirect3DDevice8::GetTransform", dv_GetTransform},
            {"IDirect3DDevice8::MultiplyTransform", dv_MultiplyTransform}, {"IDirect3DDevice8::SetViewport", dv_SetViewport},
            {"IDirect3DDevice8::GetViewport", dv_GetViewport}, {"IDirect3DDevice8::SetMaterial", dv_SetMaterial},
            {"IDirect3DDevice8::GetMaterial", dv_GetMaterial}, {"IDirect3DDevice8::SetLight", dv_SetLight},
            {"IDirect3DDevice8::GetLight", dv_GetLight}, {"IDirect3DDevice8::LightEnable", dv_LightEnable},
            {"IDirect3DDevice8::GetLightEnable", dv_GetLightEnable}, {"IDirect3DDevice8::SetClipPlane", dv_SetClipPlane},
            {"IDirect3DDevice8::GetClipPlane", dv_GetClipPlane}, {"IDirect3DDevice8::SetRenderState", dv_SetRenderState},
            {"IDirect3DDevice8::GetRenderState", dv_GetRenderState}, {"IDirect3DDevice8::BeginStateBlock", dv_BeginStateBlock},
            {"IDirect3DDevice8::EndStateBlock", dv_EndStateBlock}, {"IDirect3DDevice8::ApplyStateBlock", dv_ApplyStateBlock},
            {"IDirect3DDevice8::CaptureStateBlock", dv_CaptureStateBlock}, {"IDirect3DDevice8::DeleteStateBlock", dv_DeleteStateBlock},
            {"IDirect3DDevice8::CreateStateBlock", dv_CreateStateBlock}, {"IDirect3DDevice8::SetClipStatus", dv_SetClipStatus},
            {"IDirect3DDevice8::GetClipStatus", dv_GetClipStatus}, {"IDirect3DDevice8::GetTexture", dv_GetTexture},
            {"IDirect3DDevice8::SetTexture", dv_SetTexture}, {"IDirect3DDevice8::GetTextureStageState", dv_GetTextureStageState},
            {"IDirect3DDevice8::SetTextureStageState", dv_SetTextureStageState}, {"IDirect3DDevice8::ValidateDevice", dv_ValidateDevice},
            {"IDirect3DDevice8::GetInfo", dv_GetInfo}, {"IDirect3DDevice8::SetPaletteEntries", dv_SetPaletteEntries},
            {"IDirect3DDevice8::GetPaletteEntries", dv_GetPaletteEntries},
            {"IDirect3DDevice8::SetCurrentTexturePalette", dv_SetCurrentTexturePalette},
            {"IDirect3DDevice8::GetCurrentTexturePalette", dv_GetCurrentTexturePalette},
            {"IDirect3DDevice8::DrawPrimitive", dv_DrawPrimitive}, {"IDirect3DDevice8::DrawIndexedPrimitive", dv_DrawIndexedPrimitive},
            {"IDirect3DDevice8::DrawPrimitiveUP", dv_DrawPrimitiveUP},
            {"IDirect3DDevice8::DrawIndexedPrimitiveUP", dv_DrawIndexedPrimitiveUP},
            {"IDirect3DDevice8::ProcessVertices", dv_ProcessVertices}, {"IDirect3DDevice8::CreateVertexShader", dv_CreateVertexShader},
            {"IDirect3DDevice8::SetVertexShader", dv_SetVertexShader}, {"IDirect3DDevice8::GetVertexShader", dv_GetVertexShader},
            {"IDirect3DDevice8::DeleteVertexShader", dv_DeleteVertexShader},
            {"IDirect3DDevice8::SetVertexShaderConstant", dv_SetVertexShaderConstant},
            {"IDirect3DDevice8::GetVertexShaderConstant", dv_GetVertexShaderConstant},
            {"IDirect3DDevice8::GetVertexShaderDeclaration", dv_GetVertexShaderDeclaration},
            {"IDirect3DDevice8::GetVertexShaderFunction", dv_GetVertexShaderFunction},
            {"IDirect3DDevice8::SetStreamSource", dv_SetStreamSource}, {"IDirect3DDevice8::GetStreamSource", dv_GetStreamSource},
            {"IDirect3DDevice8::SetIndices", dv_SetIndices}, {"IDirect3DDevice8::GetIndices", dv_GetIndices},
            {"IDirect3DDevice8::CreatePixelShader", dv_CreatePixelShader}, {"IDirect3DDevice8::SetPixelShader", dv_SetPixelShader},
            {"IDirect3DDevice8::GetPixelShader", dv_GetPixelShader}, {"IDirect3DDevice8::DeletePixelShader", dv_DeletePixelShader},
            {"IDirect3DDevice8::SetPixelShaderConstant", dv_SetPixelShaderConstant},
            {"IDirect3DDevice8::GetPixelShaderConstant", dv_GetPixelShaderConstant},
            {"IDirect3DDevice8::GetPixelShaderFunction", dv_GetPixelShaderFunction},
            {"IDirect3DDevice8::DrawRectPatch", dv_DrawRectPatch}, {"IDirect3DDevice8::DrawTriPatch", dv_DrawTriPatch},
            {"IDirect3DDevice8::DeletePatch", dv_DeletePatch}, {0, 0}};
        static const win32hle_shim tx[] = {
            {"IDirect3DTexture8::QueryInterface", com_QueryInterface}, {"IDirect3DTexture8::AddRef", com_AddRef},
            {"IDirect3DTexture8::Release", com_Release}, {"IDirect3DTexture8::GetDevice", res_GetDevice},
            {"IDirect3DTexture8::SetPrivateData", res_SetPrivateData}, {"IDirect3DTexture8::GetPrivateData", res_GetPrivateData},
            {"IDirect3DTexture8::FreePrivateData", res_FreePrivateData}, {"IDirect3DTexture8::SetPriority", res_SetPriority},
            {"IDirect3DTexture8::GetPriority", res_GetPriority}, {"IDirect3DTexture8::PreLoad", res_PreLoad},
            {"IDirect3DTexture8::GetType", res_GetType}, {"IDirect3DTexture8::SetLOD", tx_SetLOD}, {"IDirect3DTexture8::GetLOD", tx_GetLOD},
            {"IDirect3DTexture8::GetLevelCount", tx_GetLevelCount}, {"IDirect3DTexture8::GetLevelDesc", tx_GetLevelDesc},
            {"IDirect3DTexture8::GetSurfaceLevel", tx_GetSurfaceLevel}, {"IDirect3DTexture8::LockRect", tx_LockRect},
            {"IDirect3DTexture8::UnlockRect", tx_UnlockRect}, {"IDirect3DTexture8::AddDirtyRect", tx_AddDirtyRect}, {0, 0}};
        static const win32hle_shim sf[] = {
            {"IDirect3DSurface8::QueryInterface", com_QueryInterface}, {"IDirect3DSurface8::AddRef", com_AddRef},
            {"IDirect3DSurface8::Release", com_Release}, {"IDirect3DSurface8::GetDevice", res_GetDevice},
            {"IDirect3DSurface8::SetPrivateData", res_SetPrivateData}, {"IDirect3DSurface8::GetPrivateData", res_GetPrivateData},
            {"IDirect3DSurface8::FreePrivateData", res_FreePrivateData}, {"IDirect3DSurface8::GetContainer", sf_GetContainer},
            {"IDirect3DSurface8::GetDesc", sf_GetDesc}, {"IDirect3DSurface8::LockRect", sf_LockRect},
            {"IDirect3DSurface8::UnlockRect", sf_UnlockRect}, {0, 0}};
        static const win32hle_shim vb[] = {
            {"IDirect3DVertexBuffer8::QueryInterface", com_QueryInterface}, {"IDirect3DVertexBuffer8::AddRef", com_AddRef},
            {"IDirect3DVertexBuffer8::Release", com_Release}, {"IDirect3DVertexBuffer8::GetDevice", res_GetDevice},
            {"IDirect3DVertexBuffer8::SetPrivateData", res_SetPrivateData}, {"IDirect3DVertexBuffer8::GetPrivateData", res_GetPrivateData},
            {"IDirect3DVertexBuffer8::FreePrivateData", res_FreePrivateData}, {"IDirect3DVertexBuffer8::SetPriority", res_SetPriority},
            {"IDirect3DVertexBuffer8::GetPriority", res_GetPriority}, {"IDirect3DVertexBuffer8::PreLoad", res_PreLoad},
            {"IDirect3DVertexBuffer8::GetType", res_GetType}, {"IDirect3DVertexBuffer8::Lock", buf_Lock},
            {"IDirect3DVertexBuffer8::Unlock", buf_Unlock}, {"IDirect3DVertexBuffer8::GetDesc", vb_GetDesc}, {0, 0}};
        static const win32hle_shim ib[] = {
            {"IDirect3DIndexBuffer8::QueryInterface", com_QueryInterface}, {"IDirect3DIndexBuffer8::AddRef", com_AddRef},
            {"IDirect3DIndexBuffer8::Release", com_Release}, {"IDirect3DIndexBuffer8::GetDevice", res_GetDevice},
            {"IDirect3DIndexBuffer8::SetPrivateData", res_SetPrivateData}, {"IDirect3DIndexBuffer8::GetPrivateData", res_GetPrivateData},
            {"IDirect3DIndexBuffer8::FreePrivateData", res_FreePrivateData}, {"IDirect3DIndexBuffer8::SetPriority", res_SetPriority},
            {"IDirect3DIndexBuffer8::GetPriority", res_GetPriority}, {"IDirect3DIndexBuffer8::PreLoad", res_PreLoad},
            {"IDirect3DIndexBuffer8::GetType", res_GetType}, {"IDirect3DIndexBuffer8::Lock", buf_Lock},
            {"IDirect3DIndexBuffer8::Unlock", buf_Unlock}, {"IDirect3DIndexBuffer8::GetDesc", ib_GetDesc}, {0, 0}};
        g_vt_d3d = hle_com_vtable(d3);
        g_vt_dev = hle_com_vtable(dv);
        g_vt_tex = hle_com_vtable(tx);
        g_vt_surf = hle_com_vtable(sf);
        g_vt_vb = hle_com_vtable(vb);
        g_vt_ib = hle_com_vtable(ib);
        g_hotd3_d3d = hle_com_new(g_vt_d3d, 16);
        MEM32(g_hotd3_d3d + O_REF) = 1;
    }
    RET(g_hotd3_d3d, 1);
}

void hotd3_d3d8_register(void)
{
    static const win32hle_shim mod[] = {{"Direct3DCreate8", Direct3DCreate8}, {0, 0}};
    win32hle_register(mod);
}
