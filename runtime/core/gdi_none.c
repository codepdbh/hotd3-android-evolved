/*
 * gdi_none.c - what win32hle's SDL2 parts (gdidc.c, screen.c) give the rest of the layer, answered for a game that
 * draws only through Direct3D 8: no GDI drawing surfaces, no window surface, no desktop (the "headless" answers
 * those functions already have). hod3pc.exe's GDI is GetStockObject and GetDeviceCaps (gdi32.c).
 */
#include <stdint.h>

uint32_t hle_gdi_surface_dc(uint8_t* px, int w, int h, int pitch, int bpp) { (void)px, (void)w, (void)h, (void)pitch, (void)bpp; return 0; }
uint32_t hle_gdi_window_dc(void) { return 0; }
uint32_t hle_gdi_make_dib(int w, int h, int bpp, uint8_t* bits, int topdown, const uint32_t* ctab, int ncolors, int is555)
{
    (void)w, (void)h, (void)bpp, (void)bits, (void)topdown, (void)ctab, (void)ncolors, (void)is555;
    return 0;
}
void hle_gdi_release_dc(uint32_t hdc) { (void)hdc; }
int hle_screen_desktop(int* w, int* h) { if (w) *w = 0; if (h) *h = 0; return 0; }
