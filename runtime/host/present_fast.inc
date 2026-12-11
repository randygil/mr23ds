/* bgr555 -> rgb565 by arithmetic, two pixels per 32-bit word: a table of every
   colour is 128 KB and the old 3DS has 16 KB of data cache, so indexing one per
   pixel cost several times the conversion itself */
static inline u32 conv2(u32 x)
{
    return ((x & 0x001F001Fu) << 11) | ((x & 0x03E003E0u) << 1) | ((x >> 4) & 0x00200020u) | ((x >> 10) & 0x001F001Fu);
}
static inline u16 conv1(u32 p) { return (u16)conv2(p & 0xFFFFu); }

/* two source rows into the column-major framebuffer: pixels (x, y) and (x, y + 1)
   are adjacent (y + 1 first), so each pair is one aligned 32-bit store */
static void present_rows2(u32 *dst, const u16 *r0, const u16 *r1, int n, const u16 *sxt)
{
    if (!sxt && !(((uintptr_t)r0 | (uintptr_t)r1) & 3)) {
        /* 2x2 blocks: one 32-bit load per row feeds two output columns */
        const u32 *a = (const u32 *)r0, *b = (const u32 *)r1;
        int i = 0;
        for (; i + 1 < n; i += 2, dst += 240) {
            u32 x = conv2(*a++), y = conv2(*b++);
            dst[0] = (y & 0xFFFFu) | (x << 16);
            dst[120] = (y >> 16) | (x & 0xFFFF0000u);
        }
        if (i < n) *dst = conv1(r1[i]) | ((u32)conv1(r0[i]) << 16);
    } else if (!sxt)
        for (int i = 0; i < n; i++, dst += 120) *dst = conv2(r1[i] | ((u32)r0[i] << 16));
    else
        for (int i = 0; i < n; i++, dst += 120) *dst = conv2(r1[sxt[i]] | ((u32)r0[sxt[i]] << 16));
}

/* Sixteen source rows at once. The framebuffer is column major, so a row of the
   image is one pixel in each of 320 cache lines: written row by row, every
   store misses the 16 KB data cache. Here the rows are first converted into a
   small buffer that stays in the cache, then each column gets its sixteen
   pixels in one go: 32 bytes, exactly one cache line (columns are 480 bytes
   apart), so each line of the framebuffer is brought in once.
   dst: pixel (0, y + 15) of the strip; x and w even, w <= 400. */
static __attribute__((noinline)) void present_strip16(u16 *dst, const u16 *vram, int x, int y, int w)
{
    static u16 buf[16 * 400] __attribute__((aligned(32)));
    for (int r = 0; r < 16; r++) {
        const u32 *s = (const u32 *)(vram + ((y + r) & (VRAM_H - 1)) * VRAM_W + x);
        u32 *b = (u32 *)(buf + r * w);
        for (int i = w >> 1; i > 0; i--) *b++ = conv2(*s++);
    }
    const u16 *top = buf + 15 * w;      /* row 15 lands first in memory */
    const int back = -w;
    for (int c = 0; c < w; c++, dst += 240) {
        const u16 *p = top + c;
        u32 *d = (u32 *)dst;
        for (int j = 0; j < 8; j++, p += 2 * back) d[j] = p[0] | ((u32)p[back] << 16);
    }
}

