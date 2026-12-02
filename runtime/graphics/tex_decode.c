/*
 * tex_decode.c - Direct3D 8 texture formats to RGBA8 (byte order R, G, B, A), for a GPU that is only sure to take
 * RGBA8: the phone's OpenGL ES 3 has no S3TC (DXT) on most Mali / PowerVR, and none of the 16-bit D3D layouts.
 * What The House of the Dead III uses: DXT1, DXT3, A8R8G8B8, X8R8G8B8, R5G6B5, A1R5G5B5 (+ DXT2/4/5, X1R5G5B5,
 * A4R4G4B4, L8, A8 for completeness).
 */
#include <stdint.h>
#include <string.h>
#include "tex_decode.h"

#define FOURCC_DXT1 0x31545844u
#define FOURCC_DXT2 0x32545844u
#define FOURCC_DXT3 0x33545844u
#define FOURCC_DXT4 0x34545844u
#define FOURCC_DXT5 0x35545844u

static void rgb565(uint16_t c, uint8_t* o)
{
    uint32_t r = c >> 11 & 31, g = c >> 5 & 63, b = c & 31;
    o[0] = (uint8_t)(r << 3 | r >> 2), o[1] = (uint8_t)(g << 2 | g >> 4), o[2] = (uint8_t)(b << 3 | b >> 2);
}

/* one 4x4 block's colours: c0, c1 and the two derived ones (DXT1 with c0 <= c1: the third is the mean, the fourth
 * transparent black; the other DXTs always the four-colour form) */
static void dxt_colors(const uint8_t* b, int dxt1, uint8_t pal[4][4])
{
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    rgb565(c0, pal[0]), rgb565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (!dxt1 || c0 > c1) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k] + 1) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k] + 1) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2), pal[3][k] = 0;
        pal[2][3] = 255, pal[3][3] = 0;
    }
}

static void decode_dxt(uint32_t fmt, const uint8_t* src, uint32_t pitch, uint32_t w, uint32_t h, uint8_t* dst)
{
    int dxt1 = fmt == FOURCC_DXT1, block = dxt1 ? 8 : 16;
    for (uint32_t by = 0; by < (h + 3) / 4; by++) {
        const uint8_t* row = src + (size_t)by * pitch;
        for (uint32_t bx = 0; bx < (w + 3) / 4; bx++) {
            const uint8_t* b = row + (size_t)bx * block;
            const uint8_t* cb = dxt1 ? b : b + 8;
            uint8_t pal[4][4], alpha[16];
            dxt_colors(cb, dxt1, pal);
            if (fmt == FOURCC_DXT2 || fmt == FOURCC_DXT3) {          /* 4-bit explicit alpha */
                for (int i = 0; i < 16; i++) { uint32_t a = b[i / 2] >> (i & 1) * 4 & 15; alpha[i] = (uint8_t)(a << 4 | a); }
            } else if (fmt == FOURCC_DXT4 || fmt == FOURCC_DXT5) {   /* interpolated alpha */
                uint8_t a[8] = {b[0], b[1]};
                if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[i + 1] = (uint8_t)(((7 - i) * a[0] + i * a[1]) / 7);
                else { for (int i = 1; i < 5; i++) a[i + 1] = (uint8_t)(((5 - i) * a[0] + i * a[1]) / 5); a[6] = 0, a[7] = 255; }
                uint64_t bits = 0;
                for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
                for (int i = 0; i < 16; i++) alpha[i] = a[bits >> (3 * i) & 7];
            }
            uint32_t idx = (uint32_t)cb[4] | cb[5] << 8 | cb[6] << 16 | (uint32_t)cb[7] << 24;
            for (int i = 0; i < 16; i++) {
                uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x >= w || y >= h) continue;
                uint8_t* o = dst + ((size_t)y * w + x) * 4;
                const uint8_t* p = pal[idx >> (2 * i) & 3];
                o[0] = p[0], o[1] = p[1], o[2] = p[2];
                o[3] = dxt1 ? p[3] : alpha[i];
            }
        }
    }
}

int tex_decode_rgba8(uint32_t fmt, const void* srcv, uint32_t pitch, uint32_t w, uint32_t h, uint8_t* dst)
{
    const uint8_t* src = (const uint8_t*)srcv;
    if (fmt == FOURCC_DXT1 || fmt == FOURCC_DXT2 || fmt == FOURCC_DXT3 || fmt == FOURCC_DXT4 || fmt == FOURCC_DXT5) {
        decode_dxt(fmt, src, pitch, w, h, dst);
        return 1;
    }
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* s = src + (size_t)y * pitch;
        uint8_t* o = dst + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++, o += 4) {
            switch (fmt) {
            case 21:   /* A8R8G8B8: memory B, G, R, A */
            case 22: { /* X8R8G8B8 */
                const uint8_t* p = s + x * 4;
                o[0] = p[2], o[1] = p[1], o[2] = p[0], o[3] = fmt == 21 ? p[3] : 255;
                break;
            }
            case 20: { const uint8_t* p = s + x * 3; o[0] = p[2], o[1] = p[1], o[2] = p[0], o[3] = 255; break; }
            case 23: { uint16_t c = (uint16_t)(s[x * 2] | s[x * 2 + 1] << 8); rgb565(c, o); o[3] = 255; break; }
            case 24:   /* X1R5G5B5 */
            case 25: { /* A1R5G5B5 */
                uint16_t c = (uint16_t)(s[x * 2] | s[x * 2 + 1] << 8);
                uint32_t r = c >> 10 & 31, g = c >> 5 & 31, b = c & 31;
                o[0] = (uint8_t)(r << 3 | r >> 2), o[1] = (uint8_t)(g << 3 | g >> 2), o[2] = (uint8_t)(b << 3 | b >> 2);
                o[3] = fmt == 25 ? (c & 0x8000 ? 255 : 0) : 255;
                break;
            }
            case 26: { /* A4R4G4B4 */
                uint16_t c = (uint16_t)(s[x * 2] | s[x * 2 + 1] << 8);
                o[0] = (uint8_t)((c >> 8 & 15) * 17), o[1] = (uint8_t)((c >> 4 & 15) * 17), o[2] = (uint8_t)((c & 15) * 17);
                o[3] = (uint8_t)((c >> 12 & 15) * 17);
                break;
            }
            case 28: o[0] = o[1] = o[2] = 0, o[3] = s[x]; break;                 /* A8 */
            case 50: o[0] = o[1] = o[2] = s[x], o[3] = 255; break;               /* L8 */
            case 51: o[0] = o[1] = o[2] = s[x * 2], o[3] = s[x * 2 + 1]; break;  /* A8L8 */
            default: return 0;
            }
        }
    }
    return 1;
}
