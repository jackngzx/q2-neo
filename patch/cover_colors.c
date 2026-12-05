/* RockWheel-inspired dynamic Cover Colors for Now Playing:
 * Extracts the dominant chromatic hue/RGB from the playing cover bitmap (8x8 grid sample, cached
 * per cover key), clamps contrast to WCAG thresholds (4.5:1 text, 3.0:1 accents), and
 * provides overrides to neo.c for Accent Only (1), Whole Screen (2), and Fill (3) modes. */
#include "navigation.h"

enum { CC_OFF, CC_ACCENT_ONLY, CC_WHOLE_SCREEN, CC_FILL };

static struct {
    unsigned key; /* np_art_key() last sampled */
    int valid;    /* 1 when a chromatic dominant color was extracted */
    int hue, sat, lit;
    unsigned rgb;
} cc __attribute__((section(".scratch")));

/* Integer relative luminance approximation in 0..10000. */
unsigned cover_colors_luminance(unsigned rgb) {
    static const unsigned short wt[3] = { 2126, 7152, 722 };
    unsigned lum = 0;
    for (int k = 0; k < 3; ++k) {
        unsigned v = rgb >> (16 - 8 * k) & 255;
        lum += wt[k] * (v * v * (1020 + v) / 1275);
    }
    return lum / (255u * 255u);
}

/* WCAG contrast ratio x 100 (e.g. 450 == 4.5:1, 300 == 3.0:1). */
unsigned cover_colors_contrast(unsigned a, unsigned b) {
    unsigned la = cover_colors_luminance(a), lb = cover_colors_luminance(b);
    if (la < lb) {
        unsigned t = la;
        la = lb, lb = t;
    }
    return (la + 500) * 100 / (lb + 500);
}

/* Step fg toward white (if bg is dark) or black (if bg is light) until WCAG contrast >= min_x100.
 */
unsigned cover_colors_clamp(unsigned fg, unsigned bg, unsigned min_x100) {
    unsigned lb = cover_colors_luminance(bg);
    unsigned target = lb < 5000 ? 0xffffffu : 0x000000u;
    for (int step = 0; step < 32; ++step) {
        unsigned la = cover_colors_luminance(fg);
        unsigned hi = la >= lb ? la : lb, lo = la >= lb ? lb : la;
        if ((hi + 500) * 100 / (lo + 500) >= min_x100) return fg;
        fg = mix(fg, target, 1, 12);
    }
    return target;
}

/* Convert 0xRRGGBB to integer HSL (h: 0..359, s: 0..1000, l: 0..1000). */
static void rgb_to_hsl(unsigned rgb, int *oh, int *os, int *ol) {
    int r = (int)(rgb >> 16 & 255), g = (int)(rgb >> 8 & 255), b = (int)(rgb & 255);
    int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int d = hi - lo, l = (hi + lo) * 1000 / 510;
    int s = 0, h = 0;
    if (d > 0) {
        int denom = hi + lo > 255 ? 510 - hi - lo : hi + lo;
        s = denom > 0 ? d * 1000 / denom : 0;
        if (hi == r)
            h = (g - b) * 60 / d + (g < b ? 360 : 0);
        else if (hi == g)
            h = (b - r) * 60 / d + 120;
        else
            h = (r - g) * 60 / d + 240;
    }
    *oh = h < 0 ? h + 360 : h >= 360 ? h - 360 : h;
    *os = s < 0 ? 0 : s > 1000 ? 1000 : s;
    *ol = l < 0 ? 0 : l > 1000 ? 1000 : l;
}

/* Sample decoded bitmap pixel buffer on an 8x8 grid into 12 weighted hue buckets.
 * Supports AWTK 32-bit formats (1 RGBA, 2 ABGR, 3 BGRA, 4 ARGB) and 16-bit RGB565 (5).
 * Returns 1 if a chromatic dominant color is found, 0 for monochrome/grey covers. */
int cover_colors_extract(const unsigned char *px, int w, int h, int stride, int fmt, int *out_hue,
                         int *out_sat, int *out_lit, unsigned *out_rgb) {
    static const unsigned char ch_off[5][3] = {
        { 0, 1, 2 }, /* unused */
        { 0, 1, 2 }, /* 1: RGBA */
        { 3, 2, 1 }, /* 2: ABGR */
        { 2, 1, 0 }, /* 3: BGRA */
        { 1, 2, 3 }, /* 4: ARGB */
    };
    if (!px || w <= 0 || h <= 0 || w > 4096 || h > 4096 || fmt < 1 || fmt > 5) return 0;
    int bpp = fmt == 5 ? 2 : 4;
    if (stride < w * bpp) return 0;
    unsigned bw[12] = { 0 }, br[12] = { 0 }, bg[12] = { 0 }, bb[12] = { 0 };
    int chromatic = 0;
    for (int gy = 0; gy < 8; ++gy) {
        int y = (gy * 2 + 1) * h / 16;
        if (y < 0 || y >= h) continue;
        const unsigned char *row = px + y * stride;
        for (int gx = 0; gx < 8; ++gx) {
            int x = (gx * 2 + 1) * w / 16;
            if (x < 0 || x >= w) continue;
            int r, g, b;
            if (fmt == 5) {
                unsigned p16 = (unsigned)row[x * 2] | ((unsigned)row[x * 2 + 1] << 8);
                r = (int)((p16 >> 11 & 31) * 255 / 31);
                g = (int)((p16 >> 5 & 63) * 255 / 63);
                b = (int)((p16 & 31) * 255 / 31);
            } else {
                const unsigned char *p = row + x * 4;
                r = p[ch_off[fmt][0]];
                g = p[ch_off[fmt][1]];
                b = p[ch_off[fmt][2]];
            }
            int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
            int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
            int chroma = hi - lo, lum = (hi + lo) / 2;
            if (chroma < 28 || lum < 24 || lum > 232) continue;
            int hh, ss, ll;
            rgb_to_hsl(((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b, &hh, &ss, &ll);
            int bucket = (hh / 30) % 12;
            int mid = lum > 128 ? 255 - lum : lum;
            unsigned wt = (unsigned)(chroma * (mid + 32));
            bw[bucket] += wt;
            br[bucket] += wt * (unsigned)r;
            bg[bucket] += wt * (unsigned)g;
            bb[bucket] += wt * (unsigned)b;
            ++chromatic;
        }
    }
    if (chromatic < 3) return 0;
    int best = 0;
    for (int i = 1; i < 12; ++i)
        if (bw[i] > bw[best]) best = i;
    if (!bw[best]) return 0;
    unsigned r = br[best] / bw[best], g = bg[best] / bw[best], b = bb[best] / bw[best];
    unsigned rgb = (r << 16) | (g << 8) | b;
    int hh, ss, ll;
    rgb_to_hsl(rgb, &hh, &ss, &ll);
    if (out_hue) *out_hue = hh;
    if (out_sat) *out_sat = ss;
    if (out_lit) *out_lit = ll;
    if (out_rgb) *out_rgb = rgb;
    return 1;
}

/* Lightweight cache key for neo.c: 0 when Cover Colors are inactive or off Now Playing. Keyed by
 * extracted rgb + mode (not track key) so same-album track skips do not trigger palette repaints.
 */
unsigned cover_colors_stamp_of(widget_t *page) {
    int mode = cover_colors_mode();
    if (!mode || !cc.valid) return 0;
    if (!hold_is_np(page)) return 0;
    return 0x80000000u | ((cc.rgb & 0xffffffu) << 3) | (unsigned)(mode & 7);
}
unsigned cover_colors_stamp(void) {
    if (!cover_colors_mode() || !cc.valid) return 0;
    return cover_colors_stamp_of(neo_active_page());
}

/* Refresh cached cover colors when Now Playing's cover changes (called from np_art_poll). */
void cover_colors_poll(unsigned key) {
    if (!st.np_cover || !cover_colors_mode()) return;
    if (!key) {
        /* key == 0 while a track is playing means player_parsecover_thd is still parsing the new
         * track's cover; keep the previous colors until it finishes instead of flashing back to
         * the default Tinted Background mid-skip. Clear only when playback stops. */
        unsigned at, n;
        if (queue_now(&at, &n)) return;
        if (cc.valid || cc.key) {
            cc.key = 0;
            cc.valid = 0;
            if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
            if (*(void *const *)system_bar)
                widget_invalidate_force(*(void *const *)system_bar, (void *)0);
        }
        return;
    }
    if (key == cc.key) return;
    int prev_valid = cc.valid, prev_hue = cc.hue, prev_sat = cc.sat, prev_lit = cc.lit;
    unsigned prev_rgb = cc.rgb;
    const char *img = widget_get_prop_str(st.np_cover, "image", "");
    if (!img || !*img || !tk_strcmp(img, "play_defaultcover")) {
        cc.key = key;
        cc.valid = 0;
        if (prev_valid) {
            if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
            if (*(void *const *)system_bar)
                widget_invalidate_force(*(void *const *)system_bar, (void *)0);
        }
        return;
    }
    unsigned bitmap[64] = { 0 };
    int sampled = 0;
    if (!widget_load_image(st.np_cover, img, bitmap)) {
        int w = (int)bitmap[0], h = (int)bitmap[1];
        int fmt = (int)(*(unsigned short *)((char *)bitmap + 0xe));
        int stride = bitmap_get_line_length(bitmap);
        const unsigned char *px = bitmap_lock_buffer_for_read(bitmap);
        if (px) {
            cc.valid =
                cover_colors_extract(px, w, h, stride, fmt, &cc.hue, &cc.sat, &cc.lit, &cc.rgb);
            bitmap_unlock_buffer(bitmap);
            sampled = 1;
        }
    }
    if (!sampled) {
        /* Remember failed key so an unreadable/corrupt cover does not retry widget_load_image()
         * synchronously on every main-loop pass. */
        cc.key = key;
        cc.valid = 0;
        if (prev_valid) {
            if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
            if (*(void *const *)system_bar)
                widget_invalidate_force(*(void *const *)system_bar, (void *)0);
        }
        return;
    }
    cc.key = key;
    if (cc.valid != prev_valid || (cc.valid && (cc.hue != prev_hue || cc.sat != prev_sat ||
                                                cc.lit != prev_lit || cc.rgb != prev_rgb))) {
        if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
        if (*(void *const *)system_bar)
            widget_invalidate_force(*(void *const *)system_bar, (void *)0);
    }
}

/* Apply Cover Colors overrides on Now Playing. Returns a non-zero stamp when active. */
unsigned cover_colors_apply_of(widget_t *page, int light, unsigned *ground, unsigned *hairline,
                               unsigned *track, unsigned *accent, unsigned *muted, unsigned *ink) {
    int mode = cover_colors_mode();
    if (!mode || !cc.valid) return 0;
    if (!hold_is_np(page)) return 0;
    int sat = cc.sat > 550 ? 550 : cc.sat < 220 ? 220 : cc.sat;
    if (mode == CC_ACCENT_ONLY) {
        unsigned raw = neo_hsl_rgb(cc.hue, sat + 120 > 850 ? 850 : sat + 120, light ? 440 : 620);
        *accent = cover_colors_clamp(raw, *ground, 320);
        return (cc.key ^ 0x101u) | 1u;
    }
    if (mode == CC_WHOLE_SCREEN) {
        *ground = neo_hsl_rgb(cc.hue, sat, light ? 915 : 130);
        *hairline = neo_hsl_rgb(cc.hue, sat, light ? 840 : 210);
        *track = neo_hsl_rgb(cc.hue, sat, light ? 780 : 280);
        *muted =
            cover_colors_clamp(neo_hsl_rgb(cc.hue, sat / 2 + 80, light ? 360 : 720), *ground, 450);
        *ink = light ? 0x22201eu : 0xf2efecu;
        *accent = cover_colors_clamp(
            neo_hsl_rgb(cc.hue, sat + 150 > 850 ? 850 : sat + 150, light ? 420 : 640), *ground,
            320);
        return (cc.key ^ 0x202u) | 1u;
    }
    /* CC_FILL: rich flat cover background with high-contrast ink. */
    *ground = neo_hsl_rgb(cc.hue, sat + 80 > 750 ? 750 : sat + 80, light ? 840 : 210);
    *hairline = neo_hsl_rgb(cc.hue, sat, light ? 750 : 300);
    *track = neo_hsl_rgb(cc.hue, sat, light ? 710 : 340);
    *ink = cover_colors_luminance(*ground) < 4200 ? 0xffffffu : 0x171717u;
    *muted = cover_colors_clamp(mix(*ink, *ground, 1, 3), *ground, 350);
    *accent = cover_colors_clamp(neo_hsl_rgb(cc.hue, 780, light ? 340 : 740), *ground, 320);
    return (cc.key ^ 0x303u) | 1u;
}
unsigned cover_colors_apply(int light, unsigned *ground, unsigned *hairline, unsigned *track,
                            unsigned *accent, unsigned *muted, unsigned *ink) {
    return cover_colors_apply_of(neo_active_page(), light, ground, hairline, track, accent, muted,
                                 ink);
}
