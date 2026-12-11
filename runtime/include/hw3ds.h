/* PSX GPU primitives drawn by the 3DS GPU (runtime/host/hw3ds.c).
   The command processor (gpu_core.inc) keeps doing everything that touches
   VRAM as memory - uploads, copies, fills - so textures are read from g_vram;
   what it would rasterize goes here instead, into a texture that stands for
   the part of VRAM the game uses as frame buffers. */
#ifndef HW3DS_H
#define HW3DS_H
#include "rt.h"

extern int g_gpu_hw;        /* in use */
extern int g_gpu_hw_req;    /* wanted: taken at the next image (see gpu.c) */

typedef struct { int x, y, r, g, b, u, v; } HwVtx;   /* same as Vtx in gpu_core.inc */

typedef struct {
    int tpx, tpy, tdepth, blend;
    u32 tw;                 /* texture window: uand | uor << 8 | vand << 16 | vor << 24 */
    int dl, dt, dr, db;     /* draw area, inclusive */
} HwState;

enum { HW_TEX = 1, HW_GOURAUD = 2, HW_SEMI = 4, HW_RAW = 8,      /* same as F_* */
       HW_RECT = 16 };    /* a sprite: four corners, the far ones one past the last texel */

void hw_poly(const HwVtx *v, int n, int flags, int clut, const HwState *s);
void hw_line(int x0, int y0, int r0, int g0, int b0, int x1, int y1, int r1, int g1, int b1, int semi, const HwState *s);
void hw_fill(int x, int y, int w, int h, int r, int g, int b);
/* VRAM changed as memory; picture: it is (also) an image for the frame buffer */
void hw_written(int x, int y, int w, int h, int picture);
int hw_present(const GpuDisplay *d);   /* 0: not available, show VRAM in software */
void hw_idle(void);                    /* the image is being shown in software */
void hw_mode_changed(void);
int hw_wants_main_thread(void);

#endif
