/* The screen's flush (docs/internals.md#drawing): the UI is drawn landscape, the panel is portrait,
 * and each changed rectangle is turned into the framebuffer on its way to the screen. */
#include "navigation.h"

extern int stock_rotate_trampoline(void *fb, void *img, const int *r, int o);

/* rotate_bgra8888_image(fb, img, r, o), which every flush of this 32-bit screen goes through (its
 * one caller, soft_rotate_image, sends it only BGRA8888 pairs). Stock's worker (0x6e0f30) copies a
 * pixel at a time by a 4-byte memcpy call, about 45 instructions a pixel, down the framebuffer's
 * columns. For the Q2's turn, 270, the same pixels go to the same places a word at a time, along
 * the framebuffer's rows: image pixel (x, y) is framebuffer pixel (image height - 1 - y, x). Any
 * other turn, an empty rectangle or buffers that aren't whole words are stock's own body. */
/* ponytail: rows where stock goes down the columns, which leaves stock's page while page and canvas
 * are two buffers, as a flush's are. Like stock, it checks no bounds. A lock that fails goes to
 * stock's body too, both bitmaps unlocked first, which stock skips: its graphic buffer's unlock
 * (0x69da60) does nothing. */
int ringnav_rotate(void *fb, void *img, const int *r, int o) {
    if (o != 270 || r[2] <= 0 || r[3] <= 0) return stock_rotate_trampoline(fb, img, r, o);
    unsigned fl = bitmap_get_physical_line_length(fb), il = bitmap_get_physical_line_length(img);
    int x = r[0], y = r[1], w = r[2], h = r[3], ih = (int)bitmap_get_physical_height(img);
    unsigned char *d0 = bitmap_lock_buffer_for_write(fb);
    const unsigned char *s0 = bitmap_lock_buffer_for_read(img);
    int words = d0 && s0 && !((fl | il | (unsigned)d0 | (unsigned)s0) & 3);
    /* Strip-mine 8 image columns at a time so each source load reads 8 contiguous words (one
     * 32-byte L1 cache line) and writes 8 sequential framebuffer rows without column-stride L1D
     * thrashing. Remaining columns fall through to the scalar loop. */
    if (words) {
        const unsigned char *s_bot = s0 + (unsigned)(y + h - 1) * il;
        unsigned dst_col = (unsigned)(ih - y - h);
        int k = 0;
        for (; k + 8 <= w; k += 8) {
            const unsigned *s = (const unsigned *)s_bot + x + k;
            unsigned char *db = d0 + (unsigned)(x + k) * fl + dst_col * 4u;
            unsigned *d_0 = (unsigned *)db;
            unsigned *d_1 = (unsigned *)(db + fl);
            unsigned *d_2 = (unsigned *)(db + 2u * fl);
            unsigned *d_3 = (unsigned *)(db + 3u * fl);
            unsigned *d_4 = (unsigned *)(db + 4u * fl);
            unsigned *d_5 = (unsigned *)(db + 5u * fl);
            unsigned *d_6 = (unsigned *)(db + 6u * fl);
            unsigned *d_7 = (unsigned *)(db + 7u * fl);
            for (int i = 0; i < h; ++i, s = (const unsigned *)((const unsigned char *)s - il)) {
                unsigned p0 = s[0], p1 = s[1], p2 = s[2], p3 = s[3];
                unsigned p4 = s[4], p5 = s[5], p6 = s[6], p7 = s[7];
                d_0[i] = p0, d_1[i] = p1, d_2[i] = p2, d_3[i] = p3;
                d_4[i] = p4, d_5[i] = p5, d_6[i] = p6, d_7[i] = p7;
            }
        }
        for (; k < w; ++k) {
            const unsigned *s = (const unsigned *)s_bot + x + k;
            unsigned *d = (unsigned *)(d0 + (unsigned)(x + k) * fl) + dst_col;
            for (int i = h; i > 0; --i, s = (const unsigned *)((const unsigned char *)s - il))
                *d++ = *s;
        }
    }
    bitmap_unlock_buffer(fb), bitmap_unlock_buffer(img);
    return words ? 0 : stock_rotate_trampoline(fb, img, r, o);
}
