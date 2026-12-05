/* RockWheel Neo theme engine: section-aware Multicolor + 13 single tones, integer HSL->RGB
 * Tinted Background, dynamic scheme_t override, inset rounded-pill selection, hairline status bar,
 * accent chevrons on every navigable row, and slim capsule scrollbar. */
#include "navigation.h"

/* Section indices for Neo Multicolor (matches RockWheel ui_section). */
enum { NEO_SEC_MUSIC, NEO_SEC_PODCASTS, NEO_SEC_AUDIOBOOKS, NEO_SEC_SYSTEM };

typedef struct {
    unsigned short hue;    /* 0..359 */
    unsigned short sat[2]; /* 0..1000: [0] light, [1] dark */
    short lshift[2];       /* lightness shift: [0] light, [1] dark */
    unsigned accent[2];    /* primary accent 0xRRGGBB: [0] light, [1] dark */
} neo_tone_t;

/* RockWheel's 4 Multicolor section tones: Music (pink-red), Podcasts (purple),
 * Audiobooks (orange), System/Home/Settings (blue). */
static const neo_tone_t neo_sections[4] = {
    { 352, { 500, 450 }, { 0, 0 }, { 0xe03a52, 0xe8566c } },
    { 263, { 500, 450 }, { 0, 0 }, { 0x732dde, 0x8f56ec } },
    { 35, { 500, 450 }, { 0, 0 }, { 0xd98218, 0xe89c38 } },
    { 211, { 500, 450 }, { 0, 0 }, { 0x3982d6, 0x5296e6 } },
};

/* RockWheel's 13 single tones (indices 1..13 of NEO_COLOR; 0 is Multicolor). */
static const neo_tone_t neo_palettes[13] = {
    { 0, { 500, 450 }, { 0, 0 }, { 0xd63839, 0xd65152 } },       /* Red */
    { 55, { 500, 450 }, { 0, 0 }, { 0xc9a816, 0xd9bd29 } },      /* Yellow */
    { 140, { 500, 450 }, { 0, 0 }, { 0x39ae63, 0x42c36b } },     /* Green */
    { 178, { 500, 450 }, { 0, 0 }, { 0x31a6a5, 0x31bebd } },     /* Teal */
    { 212, { 500, 450 }, { 0, 0 }, { 0x428ad6, 0x5a96de } },     /* Blue */
    { 275, { 500, 450 }, { 0, 0 }, { 0x9c59ce, 0xad71d6 } },     /* Purple */
    { 325, { 500, 450 }, { 0, 0 }, { 0xd64a8a, 0xe2659d } },     /* Pink */
    { 22, { 600, 620 }, { -10, 5 }, { 0xd96826, 0xe67e3e } },    /* Orange */
    { 34, { 240, 300 }, { -30, -25 }, { 0xb08b57, 0xc4a06e } },  /* Desert */
    { 80, { 240, 260 }, { -30, -25 }, { 0x768f3f, 0x8ea854 } },  /* Olive */
    { 205, { 200, 200 }, { -10, 20 }, { 0x5b8fa8, 0x76a8c0 } },  /* Glacier */
    { 232, { 300, 550 }, { -30, 10 }, { 0x3e54a3, 0x5c72c4 } },  /* Deep Blue */
    { 345, { 260, 520 }, { -30, -10 }, { 0x9e324b, 0xb84862 } }, /* Burgundy */
};

/* Cached resolved Neo palette + synthetic scheme_t row so hot paint calls do zero math. */
static struct {
    unsigned key;      /* packed (color, section, light, tint) + 1 */
    unsigned cc_stamp; /* cover_colors_stamp() last applied */
    unsigned ground, pane, hairline, band, track, accent, muted, ink;
    unsigned bar_ground;
    int bar_painted;
    unsigned tones[5];
    scheme_t row;
    int frozen; /* >0 during a single paint frame: neo_refresh() is O(1) */
} neo __attribute__((section(".scratch")));

/* Integer fixed-point HSL -> 0xRRGGBB (h: 0..359, s: 0..1000, l: 0..1000). */
unsigned neo_hsl_rgb(int h, int s, int l) {
    if (h < 0) h = ((h % 360) + 360) % 360;
    if (h >= 360) h %= 360;
    if (s < 0) s = 0;
    if (s > 1000) s = 1000;
    if (l < 0) l = 0;
    if (l > 1000) l = 1000;
    int t = 2 * l - 1000;
    if (t < 0) t = -t;
    int c = (1000 - t) * s / 1000; /* chroma 0..1000 */
    int h2 = h % 120 - 60;
    if (h2 < 0) h2 = -h2;
    int x = c * (60 - h2) / 60;
    int m = l - c / 2;
    int r = 0, g = 0, b = 0;
    if (h < 60)
        r = c, g = x;
    else if (h < 120)
        r = x, g = c;
    else if (h < 180)
        g = c, b = x;
    else if (h < 240)
        g = x, b = c;
    else if (h < 300)
        r = x, b = c;
    else
        r = c, b = x;
    int rv = (r + m) * 255 / 1000;
    int gv = (g + m) * 255 / 1000;
    int bv = (b + m) * 255 / 1000;
    rv = rv < 0 ? 0 : rv > 255 ? 255 : rv;
    gv = gv < 0 ? 0 : gv > 255 ? 255 : gv;
    bv = bv < 0 ? 0 : bv > 255 ? 255 : bv;
    return ((unsigned)rv << 16) | ((unsigned)gv << 8) | (unsigned)bv;
}

/* Case-insensitive substring check for Podcasts / Audiobooks folder paths. */
static int path_has_dir(const char *path, const char *dir) {
    if (!path || !*path) return 0;
    unsigned n = strlen(dir);
    for (const char *p = path; *p; ++p) {
        if (*p == '/' && !strncasecmp(p + 1, dir, n) && (p[1 + n] == '/' || p[1 + n] == '\0'))
            return 1;
    }
    return 0;
}

/* Active full-screen page for Neo colors: top window, or under transparent overlays
 * (volume_dialog, toasts, hold menu) the underlying window; stops at full-screen statusbar_dialog.
 */
widget_t *neo_active_page(void) {
    widget_t *wm = window_manager();
    widget_t *top = wm ? window_manager_get_top_window(wm) : (void *)0;
    if (!top) return (void *)0;
    const char *type = widget_get_type(top);
    if (!tk_strcmp(type, "window") ||
        !tk_strcmp(widget_get_prop_str(top, "name", ""), "statusbar_dialog"))
        return top;
    unsigned i = widget_count_children(wm);
    while (i) {
        widget_t *c = widget_get_child(wm, --i);
        if (!c || c == top) continue;
        if (!tk_strcmp(widget_get_type(c), "window") ||
            !tk_strcmp(widget_get_prop_str(c, "name", ""), "statusbar_dialog"))
            return c;
    }
    return top;
}

/* Active UI section for Neo Multicolor, inferred from active page, media_root, and playing track.
 */
static int neo_section_of(widget_t *top) {
    const char *name = top ? widget_get_prop_str(top, "name", "") : "";
    if (!tk_strcmp(name, "playing_page") || !tk_strcmp(name, "playing_page_stock") ||
        !tk_strcmp(name, "bigcover_page") || !tk_strcmp(name, "np_options_page")) {
        unsigned at, n;
        void *r = queue_now(&at, &n);
        const char *path = r ? P(r, REC_PATH) : (const char *)0;
        if (path_has_dir(path, "Podcasts")) return NEO_SEC_PODCASTS;
        if (path_has_dir(path, "Audiobooks")) return NEO_SEC_AUDIOBOOKS;
        return NEO_SEC_MUSIC;
    }
    if (!tk_strcmp(name, "folder_page")) {
        if (path_has_dir((const char *)g_folder_path, "Podcasts")) return NEO_SEC_PODCASTS;
        if (path_has_dir((const char *)g_folder_path, "Audiobooks")) return NEO_SEC_AUDIOBOOKS;
        return NEO_SEC_MUSIC;
    }
    if (!tk_strcmp(name, "localmusic_page") || !tk_strcmp(name, "album_page") ||
        !tk_strcmp(name, "localclass_page") || !tk_strcmp(name, "allmusic_page") ||
        !tk_strcmp(name, "artistinfo_page") || !tk_strcmp(name, "playlist_page") ||
        !tk_strcmp(name, "coverflow_page") || !tk_strcmp(name, "search_dialog") ||
        !tk_strcmp(name, "upnext_page") || !tk_strcmp(name, "albumdetail_page") ||
        !tk_strcmp(name, "mostplayed_page") || !tk_strcmp(name, "era_page") ||
        !tk_strcmp(name, "era_albums_page") || !tk_strcmp(name, "longsongs_page") ||
        !tk_strcmp(name, "shuffle_page") || !tk_strcmp(name, "chapters_page"))
        return NEO_SEC_MUSIC;
    return NEO_SEC_SYSTEM;
}
int neo_section(void) { return neo_section_of(neo_active_page()); }

static int clamp_l(int v) { return v < 40 ? 40 : v > 960 ? 960 : v; }

/* Recompute cached Neo surfaces and synthetic scheme_t when inputs change. */
static void neo_refresh(const scheme_t *base) {
    if (neo.frozen && neo.row.tones == neo.tones) return;
    int col = neo_color();
    int cc_on = cover_colors_mode();
    widget_t *page = (!col || cc_on) ? neo_active_page() : (void *)0;
    int sec = col ? 0 : neo_section_of(page);
    int light = ipod_light();
    int tint = neo_tint();
    unsigned cc_stamp = cc_on ? cover_colors_stamp_of(page) : 0;
    unsigned key = 1u | ((unsigned)(col & 0x1f) << 1) | ((unsigned)(sec & 3) << 6) |
                   ((unsigned)(light & 1) << 8) | ((unsigned)(tint & 1) << 9);
    if (neo.key == key && neo.cc_stamp == cc_stamp && neo.row.tones == neo.tones) return;
    neo.key = key;
    neo.cc_stamp = cc_stamp;
    const neo_tone_t *T = col > 0 && col <= 13 ? &neo_palettes[col - 1] : &neo_sections[sec & 3];
    int d = !light;
    unsigned acc = T->accent[d];
    neo.accent = acc;
    if (!tint) {
        neo.ground = light ? 0xffffffu : 0x191819u;
        neo.pane = light ? 0xefeff7u : 0x292829u;
        neo.hairline = light ? 0xe6e7efu : 0x3a393au;
        neo.band = light ? 0xe6e7efu : 0x3a393au;
        neo.track = light ? 0xceced6u : 0x4a494au;
        neo.muted = light ? 0x5a5c62u : 0xa5a2a5u;
        neo.ink = light ? 0x141414u : 0xf5f5f5u;
    } else {
        int h = T->hue, s = T->sat[d], ls = T->lshift[d];
        neo.ground = neo_hsl_rgb(h, s, clamp_l((light ? 900 : 135) + ls / 2));
        neo.pane = neo_hsl_rgb(h, s, clamp_l((light ? 860 : 190) + ls / 2));
        neo.hairline = neo_hsl_rgb(h, s, clamp_l((light ? 845 : 195) + ls / 2));
        neo.band = neo_hsl_rgb(h, s, clamp_l((light ? 830 : 190) + ls / 2));
        neo.track = neo_hsl_rgb(h, s, clamp_l((light ? 780 : 260) + ls / 2));
        neo.muted = neo_hsl_rgb(h, s / 2 + 100, light ? 360 : 720);
        neo.ink = light ? 0x141414u : 0xf5f5f5u;
    }
    if (cc_stamp) {
        cover_colors_apply_of(page, light, &neo.ground, &neo.hairline, &neo.track, &neo.accent,
                              &neo.muted, &neo.ink);
        acc = neo.accent;
    }
    neo.tones[0] = acc;
    neo.tones[1] = mix(acc, 0x000000u, 1, 8);
    neo.tones[2] = acc;
    neo.tones[3] = acc;
    neo.tones[4] = mix(acc, 0xffffffu, 1, 5);
    if (base) neo.row = *base;
    neo.row.flags = 0;
    neo.row.mode = SCHEME_DERIVE;
    neo.row.tones = neo.tones;
    neo.row.fill = acc;
    neo.row.chevron = acc;
    neo.row.muted = neo.muted;
    neo.row.bar_light = neo.ground;
    neo.row.sel_text = 0xffffffu;
    neo.row.paper = neo.ground;
    neo.row.ink = neo.ink;
}

/* Pin the resolved Neo palette for the duration of one window_manager_paint pass so the
 * hundreds of style_get_color() and widget paint hooks in that frame do not re-walk the window
 * tree or re-scan options. */
void neo_frame_begin(void) {
    if (!neo.frozen && neo_theme()) scheme();
    ++neo.frozen;
}
void neo_frame_end(void) {
    if (neo.frozen > 0) --neo.frozen;
}

const scheme_t *neo_scheme_row(const scheme_t *base) {
    if (!neo_theme()) return base;
    neo_refresh(base);
    return &neo.row;
}

unsigned neo_accent_rgb(void) {
    neo_refresh((void *)0);
    return neo.accent;
}

unsigned neo_ground_rgb(void) {
    neo_refresh((void *)0);
    return neo.ground;
}

unsigned neo_hairline_rgb(void) {
    neo_refresh((void *)0);
    return neo.hairline;
}

unsigned neo_track_rgb(void) {
    neo_refresh((void *)0);
    return neo.track;
}

unsigned neo_pane_rgb(void) {
    neo_refresh((void *)0);
    return neo.pane;
}

/* Map pure black and neutral dark-surface greys in Dark Mode to Neo's tinted dark palette
 * (page ground, search/EQ panes, EQ grid hairlines, and slider/focus tracks). */
unsigned neo_dark_map(unsigned c) {
    if (!neo_theme() || ipod_light() || st.raw_ink || !(c >> 24)) return c;
    unsigned rgb = c & 0xffffffu;
    if (rgb == 0) {
        neo_refresh((void *)0);
        return (c & 0xff000000u) | (RGBA(neo.ground) & 0xffffffu);
    }
    if (rgb == 0x2b2b2bu || rgb == 0x1a1a1au) {
        neo_refresh((void *)0);
        return (c & 0xff000000u) | (RGBA(neo.pane) & 0xffffffu);
    }
    if (rgb == 0x262626u) {
        neo_refresh((void *)0);
        return (c & 0xff000000u) | (RGBA(neo.hairline) & 0xffffffu);
    }
    if (rgb == 0x333333u || rgb == 0x4a4a4au) {
        neo_refresh((void *)0);
        return (c & 0xff000000u) | (RGBA(neo.track) & 0xffffffu);
    }
    return c;
}

/* Provide Neo's harmonized colors to settings_ui.c (bucket header bands & footer). */
int neo_band_colors(unsigned *bg, unsigned *line, unsigned *ink) {
    if (!neo_theme()) return 0;
    neo_refresh((void *)0);
    if (bg) *bg = RGBA(neo.band);
    if (line) *line = RGBA(neo.hairline);
    if (ink) *ink = RGBA(neo.muted);
    return 1;
}

/* Borderless Neo section header band: inset rounded pill when Rounded Corners is On, flush square
 * strip when Rounded Corners is Off (matching neo_paint_selection's horizontal inset). */
void neo_paint_band(canvas_t *canvas, int w, int h) {
    if (!neo_theme() || !canvas || w <= 0 || h <= 0) return;
    neo_refresh((void *)0);
    unsigned raw = ui_ink_raw(1);
    int rnd = setting(SETTING_ROUNDED);
    if (rnd) {
        stock_canvas_set_fill_color(canvas, RGBA(neo.ground));
        canvas_fill_rect(canvas, 0, 0, w, h);
        rect_t r = { 8, 2, w - 16, h - 4 };
        if (r.w > 4 && r.h > 4) fill_box(canvas, &r, RGBA(neo.band), 6);
    } else {
        stock_canvas_set_fill_color(canvas, RGBA(neo.band));
        canvas_fill_rect(canvas, 0, 0, w, h);
    }
    ui_ink_raw(raw);
}

/* Preview swatch 0xRRGGBB for Neo Colour picker (col 0: Multicolor quadrant 0..3; 1..13: single
 * tone). */
unsigned neo_swatch_rgb(int col, int quadrant) {
    int light = ipod_light() != 0;
    if (col > 0 && col <= 13) return neo_palettes[col - 1].accent[light ? 0 : 1];
    return neo_sections[quadrant & 3].accent[light ? 0 : 1];
}

/* Neo selection painter: inset rounded accent pill when Rounded Corners is On, flush square
 * accent bar when Rounded Corners is Off. */
void neo_paint_selection(canvas_t *canvas, rect_t r, int tile) {
    neo_refresh((void *)0);
    int rnd = setting(SETTING_ROUNDED);
    int ix = tile ? TILE_INSET : (rnd ? 8 : 0);
    int iy = tile || rnd ? TILE_INSET : 0;
    rect_t pill = { r.x + ix, r.y + iy, r.w - 2 * ix, r.h - 2 * iy };
    if (pill.w < 4 || pill.h < 4) return;
    int rad = rnd ? (tile ? 6 : 8) : 0;
    if (rad > pill.h / 2) rad = pill.h / 2;
    unsigned raw = ui_ink_raw(1);
    fill_box(canvas, &pill, RGBA(neo.accent), rad);
    ui_ink_raw(raw);
}

/* macOS-style rounded battery capsule for Neo & At a Glance lock screen: translucent shell showing
 * actual charge level via clipped left fill, 1 px gap, detached D-shaped terminal nub, and
 * optional knockout digits in ground when (s, n) are provided. */
void neo_paint_battery_at(canvas_t *canvas, int x, int y, int bw, int bh, unsigned key,
                          unsigned ground, unsigned ink, const unsigned *s, unsigned n) {
    unsigned level = key >> 3;
    int low = (key & 1) != 0, chg = (key & 2) != 0;
    unsigned base = chg ? BATT_CHARGE_RGB : low ? BATT_LOW_RGB : ink;
    unsigned shell_base = low ? ink : base;
    unsigned empty = mix(ground, shell_base, 46, 100);
    int body_w = bw - 1; /* pill + 1 px gap + 2 px nub = bw + BATT_NUB_W slot */
    int nh = BATT_NUB_H;
    int rad = bh >= 15 ? 5 : 4;
    int fill_w = (body_w * (int)level + 50) / 100;
    if (level > 0 && fill_w < 3) fill_w = 3;
    if (level >= 100) fill_w = body_w;

    unsigned raw = ui_ink_raw(1);
    rect_t body = { x, y, body_w, bh };
    round_fill(canvas, &body, empty, rad);
    if (fill_w > 0) {
        int old[4], clip[4];
        if (clip_within(canvas, old, clip, I(canvas, CANVAS_X) + x, I(canvas, CANVAS_Y) + y, fill_w,
                        bh)) {
            canvas_set_clip_rect(canvas, clip);
            round_fill(canvas, &body, base, rad);
            canvas_set_clip_rect(canvas, old);
        }
    }
    int ny = y + (bh - nh) / 2;
    stock_canvas_set_fill_color(canvas, RGBA(level >= 100 ? base : empty));
    canvas_fill_rect(canvas, x + body_w + 1, ny, 1, nh);
    canvas_fill_rect(canvas, x + body_w + 2, ny + 1, 1, nh - 2);
    if (s && n) {
        rect_t r = { x + 1, y - 1, body_w - 2, bh + 1 };
        draw_centred(canvas, s, n, &r, 16, RGBA(ground));
    }
    ui_ink_raw(raw);
}

void neo_paint_battery(canvas_t *canvas, int y, int bw, int bh, unsigned key, const unsigned *s,
                       unsigned n) {
    neo_refresh((void *)0);
    neo_paint_battery_at(canvas, 0, y, bw, bh, key, neo.ground, neo.ink, s, n);
}

/* Neo status bar painter: flat ground strip + crisp 1 px bottom hairline. */
void neo_paint_bar(widget_t *bar, canvas_t *canvas) {
    neo_refresh((void *)0);
    neo.bar_ground = neo.ground;
    neo.bar_painted = 1;
    int w = I(bar, W_W), h = I(bar, W_H);
    if (w <= 0 || h <= 1) return;
    stock_canvas_set_fill_color(canvas, RGBA(neo.ground));
    canvas_fill_rect(canvas, 0, 0, w, h - 1);
    stock_canvas_set_fill_color(canvas, RGBA(neo.hairline));
    canvas_fill_rect(canvas, 0, h - 1, w, 1);
}

/* True when the active page's Neo ground differs from what the status bar last painted. */
int neo_bar_stale(void) {
    if (!neo_theme() || !neo.bar_painted) return 0;
    neo_refresh((void *)0);
    return neo.bar_ground != neo.ground;
}

/* Procedural crisp 6x11 chevron (>) for Neo rows: accent when unselected, white when selected. */
void neo_paint_chevron(canvas_t *canvas, int x, int cy, int selected) {
    if (!canvas || !P(canvas, CANVAS_LCD)) return;
    neo_refresh((void *)0);
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned col = RGBA(selected ? 0xffffffu : neo.accent);
    stock_canvas_set_fill_color(canvas, col);
    for (int d = -5; d <= 5; ++d) {
        int a = d < 0 ? -d : d;
        canvas_fill_rect(canvas, x + 5 - a, cy + d, 2, 1);
    }
    stock_canvas_set_fill_color(canvas, fill);
}

/* Neo slim 3 px capsule scrollbar thumb in active accent color. */
void neo_paint_scrollbar(canvas_t *canvas, rect_t r) {
    if (!canvas || !P(canvas, CANVAS_LCD) || r.w <= 0 || r.h <= 0) return;
    neo_refresh((void *)0);
    unsigned raw = ui_ink_raw(1);
    fill_box(canvas, &r, RGBA(neo.accent), r.w / 2);
    ui_ink_raw(raw);
}

/* Neo 1 px vertical hairline divider between Home Split list and right cover pane. */
void neo_home_divider(canvas_t *canvas, int x, int h) {
    if (!neo_theme() || !canvas || !P(canvas, CANVAS_LCD) || h <= 0) return;
    neo_refresh((void *)0);
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    stock_canvas_set_fill_color(canvas, RGBA(neo.hairline));
    canvas_fill_rect(canvas, x, 0, 1, h);
    stock_canvas_set_fill_color(canvas, fill);
}

/* Flat rounded QWERTY keycap for Neo: pane fill for letters/space, hairline fill for function
 * keys, accent fill for Done/Enter. Procedural shift/backspace icons stay crisp in Dark & Light. */
void neo_paint_kb_key(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    neo_refresh((void *)0);
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    const char *name = widget_get_prop_str(w, "name", "");
    const unsigned *label = widget_get_text(w);
    int action = !tk_strcmp(name, "action"), space = !tk_strcmp(name, "space"),
        del = !tk_strcmp(name, "key:backspace"),
        fn = tk_str_start_with(name, "page:") ||
             (tk_str_start_with(name, "key:") && !(label && *label));
    int kw = I(w, W_W), kh = I(w, W_H);
    rect_t r = { 0, 1, kw, kh - 2 };
    unsigned bg = action ? neo.accent : fn ? neo.hairline : neo.pane;
    fill_box(canvas, &r, RGBA(bg), setting(SETTING_ROUNDED) ? 6 : 0);
    unsigned own[32];
    if (action || space) wide_text(own, 32, action ? tr("Done") : tr("space"));
    const unsigned *s = action || space ? own : label;
    unsigned ink = action ? 0xffffffffu : space ? RGBA(neo.muted) : RGBA(neo.ink);
    if (s && *s) {
        unsigned n = wide_len(s);
        int px = action || space ? 16 : kw < 48 ? (fn ? 14 : 19) : 18, fpx = px;
        const char *face = theme_face(s, (int)n, &fpx);
        final_text(canvas, face, s, &r, (unsigned)fpx, ink);
    } else if (del) {
        /* Crisp procedural backspace glyph (<x]) centred in keycap (single fill-color set). */
        int cx = kw / 2, cy = kh / 2;
        stock_canvas_set_fill_color(canvas, ink);
        canvas_fill_rect(canvas, cx - 7, cy, 2, 1);
        for (int i = 1; i < 6; ++i) {
            canvas_fill_rect(canvas, cx - 7 + i, cy - i, 2, 1);
            canvas_fill_rect(canvas, cx - 7 + i, cy + i, 2, 1);
        }
        canvas_fill_rect(canvas, cx - 2, cy - 6, 10, 2);
        canvas_fill_rect(canvas, cx - 2, cy + 5, 10, 2);
        canvas_fill_rect(canvas, cx + 6, cy - 6, 2, 13);
        canvas_fill_rect(canvas, cx + 2, cy, 2, 1);
        for (int i = 1; i <= 2; ++i) {
            canvas_fill_rect(canvas, cx + 2 - i, cy - i, 2, 1);
            canvas_fill_rect(canvas, cx + 2 + i, cy + i, 2, 1);
            canvas_fill_rect(canvas, cx + 2 - i, cy + i, 2, 1);
            canvas_fill_rect(canvas, cx + 2 + i, cy - i, 2, 1);
        }
    } else {
        /* Crisp procedural shift up-arrow centred in keycap (accent when upper page active). */
        int cx = kw / 2, cy = kh / 2, upper = !tk_strcmp(name, "page:lower");
        unsigned col = upper ? RGBA(neo.accent) : ink;
        stock_canvas_set_fill_color(canvas, col);
        for (int i = 0; i < 6; ++i) canvas_fill_rect(canvas, cx - i, cy - 6 + i, 2 * i + 1, 1);
        canvas_fill_rect(canvas, cx - 2, cy, 5, 6);
    }
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}
