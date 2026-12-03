/*
 * d3d8_backend_null.c - the backend that draws nothing and counts: the headless ARM64 run's evidence (the same
 * counters the Windows reference build prints, every 150 frames, to stderr).
 */
#include <stdio.h>
#include "d3d8_backend.h"

void d3d8_backend_init(uint32_t w, uint32_t h) { fprintf(stderr, "[d3d8] null backend %ux%u (counts only)\n", w, h); }
uint32_t d3d8_backend_texture_new(uint32_t t, uint32_t w, uint32_t h, uint32_t l, uint32_t f) { (void)t, (void)w, (void)h, (void)l, (void)f; return 0; }
void d3d8_backend_texture_upload(uint32_t handle, uint32_t t, uint32_t level, uint32_t w, uint32_t h, uint32_t f, const void* d,
                                 uint32_t p) { (void)handle, (void)t, (void)level, (void)w, (void)h, (void)f, (void)d, (void)p; }
void d3d8_backend_texture_free(uint32_t handle) { (void)handle; }
void d3d8_backend_clear(uint32_t f, uint32_t c, uint32_t z, uint32_t s, const uint32_t* v, uint32_t n, const int32_t* r)
{ (void)f, (void)c, (void)z, (void)s, (void)v, (void)n, (void)r; }
void d3d8_backend_draw(const d3d8_state_t* s, uint32_t type, uint32_t count, const void* v, uint32_t stride, uint32_t base,
                       const void* idx, uint32_t isz, uint32_t first) { (void)s, (void)type, (void)count, (void)v, (void)stride, (void)base, (void)idx, (void)isz, (void)first; }

void d3d8_backend_present(void)
{
    static d3d8_stats_t last;
    if (d3d8_stats.frames % 150 == 0) {
        fprintf(stderr, "frames %llu: textures %llu, Clear %llu, DP %llu, DIP %llu, DPUP %llu, DIPUP %llu\n",
                (unsigned long long)d3d8_stats.frames, (unsigned long long)(d3d8_stats.textures - last.textures),
                (unsigned long long)(d3d8_stats.clears - last.clears), (unsigned long long)(d3d8_stats.dp - last.dp),
                (unsigned long long)(d3d8_stats.dip - last.dip), (unsigned long long)(d3d8_stats.dpup - last.dpup),
                (unsigned long long)(d3d8_stats.dipup - last.dipup));
        last = d3d8_stats;
    }
}
