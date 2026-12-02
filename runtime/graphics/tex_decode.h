#ifndef HOTD3_TEX_DECODE_H
#define HOTD3_TEX_DECODE_H
#include <stdint.h>
/* A Direct3D 8 format's level (src, its pitch: bytes per row, or per row of 4x4 blocks for DXT) to RGBA8 bytes in
 * dst (w * h * 4). 0 if the format is not one it knows. */
int tex_decode_rgba8(uint32_t format, const void* src, uint32_t pitch, uint32_t w, uint32_t h, uint8_t* dst);
#endif
