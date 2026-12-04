/* RockWheel-inspired Now Playing metadata & visual badges:
 * - Codec/bit-depth/sample-rate/bitrate probe (cached per track path: e.g. [FLAC] 24/96  1.6 Mbps)
 * - Inline 5-star rating row (Always / Only Rated / Never)
 * - Angled Cover toggle (reusing coverflow_slant() over Neo's ground) */
#include "navigation.h"

static struct {
    unsigned hash;
    char codec[12];
    char detail[48];
} npm __attribute__((section(".scratch")));

/* Upper-case codec name from file extension, or empty string. */
static void ext_codec(const char *path, char *out, unsigned cap) {
    out[0] = 0;
    if (!path) return;
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    if (!dot || !dot[1]) return;
    ++dot;
    unsigned i = 0;
    for (; dot[i] && dot[i] != '?' && dot[i] != '#' && dot[i] != '/' && i + 1 < cap; ++i) {
        char c = dot[i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    }
    out[i] = 0;
    if (!strcmp(out, "M4A") || !strcmp(out, "M4B")) tk_snprintf(out, cap, "AAC");
    if (!strcmp(out, "DSF") || !strcmp(out, "DFF")) tk_snprintf(out, cap, "DSD");
}

/* Lightweight header read for exact FLAC or WAV bit depth & sample rate (avoids full decode). */
static void probe_header(const char *path, int *bits, int *rate) {
    unsigned char b[44];
    int fd = open(path, 0);
    if (fd < 0) return;
    int n = (int)read(fd, b, sizeof b);
    close(fd);
    if (n >= 42 && !memcmp(b, "fLaC", 4) && (b[4] & 0x7f) == 0) {
        /* STREAMINFO at offset 8: sample rate 20 bits @18, channels 3 bits, bps-1 5 bits */
        unsigned v = ((unsigned)b[18] << 24) | ((unsigned)b[19] << 16) | ((unsigned)b[20] << 8) |
                     (unsigned)b[21];
        *rate = (int)(v >> 12);
        *bits = (int)(((v >> 4) & 31) + 1);
    } else if (n >= 36 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4) &&
               !memcmp(b + 12, "fmt ", 4)) {
        *rate = (int)((unsigned)b[24] | ((unsigned)b[25] << 8) | ((unsigned)b[26] << 16) |
                      ((unsigned)b[27] << 24));
        *bits = (int)((unsigned)b[34] | ((unsigned)b[35] << 8));
    }
}

/* Format sample rate + bit depth + bitrate string (e.g. "24/96  1.6 Mbps" or "320 kbps"). */
int np_format_build(char *detail, unsigned cap, int bits, int rate, int kbps) {
    if (!detail || cap < 8) return 0;
    detail[0] = 0;
    char sr[24] = "", br[24] = "";
    if (rate > 0) {
        int khz = rate / 1000, tenth = (rate % 1000 + 50) / 100;
        if (tenth == 10) ++khz, tenth = 0;
        if (bits > 0) {
            if (tenth)
                tk_snprintf(sr, sizeof sr, "%d/%d.%d", bits, khz, tenth);
            else
                tk_snprintf(sr, sizeof sr, "%d/%d", bits, khz);
        } else if (tenth) {
            tk_snprintf(sr, sizeof sr, "%d.%d kHz", khz, tenth);
        } else {
            tk_snprintf(sr, sizeof sr, "%d kHz", khz);
        }
    }
    if (kbps >= 1000) {
        int m = kbps / 1000, t = (kbps % 1000 + 50) / 100;
        if (t == 10) ++m, t = 0;
        tk_snprintf(br, sizeof br, "%d.%d Mbps", m, t);
    } else if (kbps > 0) {
        tk_snprintf(br, sizeof br, "%d kbps", kbps);
    }
    if (sr[0] && br[0])
        tk_snprintf(detail, cap, "%s  %s", sr, br);
    else if (sr[0])
        tk_snprintf(detail, cap, "%s", sr);
    else if (br[0])
        tk_snprintf(detail, cap, "%s", br);
    return detail[0] != 0;
}

/* Probe and cache format badge & detail for path (no-op when cached). */
int np_format_probe(const char *path, const char **codec, const char **detail) {
    if (!path || !*path) return 0;
    unsigned h = fnv(FNV_SEED, (const unsigned char *)path);
    if (h != npm.hash) {
        npm.hash = h;
        npm.codec[0] = npm.detail[0] = 0;
        ext_codec(path, npm.codec, sizeof npm.codec);
        int bits = 0, rate = 0, kbps = 0;
        if (path[0] == '/') {
            probe_header(path, &bits, &rate);
            if (!ogg_tags(path, 0)) {
                void *f = taglib_file_new(path, 1);
                void *p = f ? taglib_file_audioproperties(f) : (void *)0;
                if (p) {
                    void **vt = *(void ***)p;
                    /* TagLib 2.0.1 AudioProperties vtable (verified in libtag_c.so.2.0.1):
                     * vt[5]=bitrate, vt[6]=sampleRate, vt[8]=bitsPerSample. */
                    kbps = ((int (*)(void *))vt[5])(p);
                    if (kbps < 0 || kbps > 50000) kbps = 0;
                    if (!rate) rate = ((int (*)(void *))vt[6])(p);
                    if (!bits) bits = ((int (*)(void *))vt[8])(p);
                }
                if (f) taglib_file_free(f);
            }
        }
        if (bits < 0 || bits > 64) bits = 0;
        if (rate < 8000 || rate > 12000000) rate = 0;
        np_format_build(npm.detail, sizeof npm.detail, bits, rate, kbps);
    }
    if (codec) *codec = npm.codec;
    if (detail) *detail = npm.detail;
    return npm.codec[0] != 0;
}

static struct {
    char codec[12];
    unsigned ws[16];
    unsigned clen;
    int cw;
} np_meta_cache __attribute__((section(".scratch")));

/* Paint Neo Now Playing format/bitrate badge under the album name. */
void np_meta_paint(widget_t *w, canvas_t *canvas) {
    if (!w || w != st.np_win || !canvas || !P(canvas, CANVAS_LCD) || !neo_theme()) return;
    if (st.np_full) return; /* full-screen lyrics active */
    if (st.np_slide && widget_get_prop_int(st.np_slide, "value", 0) != 0) return;
    if (!np_format_on()) return;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    const scheme_t *S = scheme();
    unsigned muted = S->muted ? S->muted : 0x8c8c8cu;
    int tx = 194, base_y = 148, max_x = I(w, W_W) - 16;
    if (st.np_album) {
        int ax = 0, ay = 0;
        for (widget_t *p = st.np_album; p && p != w; p = P(p, W_PARENT)) {
            ax += I(p, W_X);
            ay += I(p, W_Y);
        }
        tx = ax;
        base_y = ay + I(st.np_album, W_H) + 6;
        max_x = ax + I(st.np_album, W_W);
    }

    /* Format & Bitrate badge directly under Album: [FLAC] 16/44.1 850 kbps */
    unsigned at, n;
    void *r = queue_now(&at, &n);
    const char *codec = "", *detail = "";
    if (r && np_format_probe(P(r, REC_PATH), &codec, &detail) && *codec) {
        unsigned ws[32];
        canvas_set_font(canvas, "classic-light", 15);
        if (strcmp(codec, np_meta_cache.codec)) {
            tk_snprintf(np_meta_cache.codec, sizeof np_meta_cache.codec, "%s", codec);
            np_meta_cache.clen = wide_text(np_meta_cache.ws, 16, codec);
            np_meta_cache.cw =
                (int)canvas_measure_text(canvas, np_meta_cache.ws, np_meta_cache.clen);
        }
        rect_t pill = { tx, base_y, np_meta_cache.cw + 8, 16 };
        fill_box(canvas, &pill, RGBA(muted), 3);
        stock_canvas_set_text_color(canvas, RGBA(S->paper));
        canvas_draw_text(canvas, np_meta_cache.ws, np_meta_cache.clen, tx + 4, base_y);
        if (*detail) {
            int dx = tx + pill.w + 5, room = max_x - dx;
            if (room > 8) {
                int old[4], clip[4];
                unsigned dlen = wide_text(ws, 32, detail);
                canvas_set_font(canvas, "inter-med", 13);
                stock_canvas_set_text_color(canvas, RGBA(muted));
                if (clip_within(canvas, old, clip, I(canvas, CANVAS_X) + dx,
                                I(canvas, CANVAS_Y) + base_y, room, 16)) {
                    canvas_set_clip_rect(canvas, clip);
                    canvas_draw_text(canvas, ws, dlen, dx, base_y + 1);
                    canvas_set_clip_rect(canvas, old);
                }
            }
        }
    }

    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, fill);
    stock_canvas_set_text_color(canvas, text);
}
