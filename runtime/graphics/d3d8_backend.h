/*
 * d3d8_backend.h - what d3d8_hle.c hands to the code that really draws (Vulkan / OpenGL ES on the phone).
 * Pointers are host pointers into guest memory; the backend must copy what it keeps past the call.
 */
#ifndef HOTD3_D3D8_BACKEND_H
#define HOTD3_D3D8_BACKEND_H
#include <stdint.h>

typedef struct {
    const uint32_t* render_state;   /* [256] D3DRENDERSTATETYPE -> value */
    const uint32_t* stage_state;    /* [8][32] texture stage states */
    const uint32_t* textures;       /* [8] guest texture objects (0 = none) */
    const float* transforms;        /* [512][16] D3DTRANSFORMSTATETYPE -> matrix (WORLD = 256, VIEW = 2, PROJECTION = 3) */
    const uint32_t* viewport;       /* X, Y, Width, Height, MinZ (float), MaxZ (float) */
    uint32_t fvf;                   /* the FVF (SetVertexShader with an FVF) or a shader handle */
    const float* lights;            /* [8][26] D3DLIGHT8 as floats (Type at [0] is an integer) */
    const uint32_t* light_on;       /* [8] LightEnable */
    const float* material;          /* D3DMATERIAL8: diffuse, ambient, specular, emissive (rgba each), power */
    uint32_t pixel_shader;
} d3d8_state_t;

typedef struct {
    uint64_t frames, clears, dp, dip, dpup, dipup, textures, render_targets;
} d3d8_stats_t;
extern d3d8_stats_t d3d8_stats;

void d3d8_backend_init(uint32_t width, uint32_t height);
uint32_t d3d8_backend_texture_new(uint32_t guest_texture, uint32_t w, uint32_t h, uint32_t levels, uint32_t format);
void d3d8_backend_texture_free(uint32_t handle);   /* the game released it (its last reference) */
void d3d8_backend_texture_upload(uint32_t handle, uint32_t guest_texture, uint32_t level, uint32_t w, uint32_t h,
                                 uint32_t format, const void* data, uint32_t pitch);
/* Clear(Count, pRects, Flags, Color, Z, Stencil): limited to the viewport (X, Y, Width, Height) and, with rects
 * (left, top, right, bottom each), to them, as Direct3D does */
void d3d8_backend_clear(uint32_t flags, uint32_t color, uint32_t z_bits, uint32_t stencil, const uint32_t* viewport,
                        uint32_t rect_count, const int32_t* rects);
/* primitive type (D3DPRIMITIVETYPE), primitive count, vertices + stride, first vertex; indices (NULL: none), index
 * size 2 or 4, first index */
void d3d8_backend_draw(const d3d8_state_t* s, uint32_t type, uint32_t count, const void* vertices, uint32_t stride,
                       uint32_t base_vertex, const void* indices, uint32_t index_size, uint32_t first_index);
void d3d8_backend_present(void);
/* the bytes behind a guest texture object's level, for a backend that keeps its own copies (see d3d8_hle.c) */

#endif
