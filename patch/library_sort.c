/* RockWheel-inspired Library Sorting:
 * - Persistent [Q2POD] config keys: SORT_ALBUMS, SORT_SONGS, SORT_ARTIST_ALBUMS, SORT_PLAYLISTS
 * - In-place REC_SIZE byte-swap heapsort (zero string reallocations, O(n log n) worst case)
 * - Inline instant-cycling "Sort By" top row on Albums, Songs, and Playlists
 * - Context-aware "Sort By..." quick picker hooked into queue_menu.c */
#include "navigation.h"

#define SORT_CTX_N 4

static const char *const sort_keys[SORT_CTX_N] = {
    "SORT_ALBUMS",
    "SORT_SONGS",
    "SORT_ARTIST_ALBUMS",
    "SORT_PLAYLISTS",
};

static const unsigned char sort_counts[SORT_CTX_N] = { 5, 4, 3, 2 };

static const char *const sort_names[SORT_CTX_N][5] = {
    { N_("Name"), N_("Artist"), N_("Year Ascending"), N_("Year Descending"), N_("Recently Added") },
    { N_("Title"), N_("Artist"), N_("Album"), N_("Recently Added"), 0 },
    { N_("Year Descending"), N_("Year Ascending"), N_("Name"), 0, 0 },
    { N_("Name"), N_("Modified"), 0, 0, 0 },
};

static struct {
    int loaded;
    int val[SORT_CTX_N];
    widget_t *win, *bar;
    int ctx, focused;
} ls __attribute__((section(".scratch")));

static void sort_load(void) {
    if (ls.loaded) return;
    ls.loaded = 1;
    char buf[16];
    for (int i = 0; i < SORT_CTX_N; ++i) {
        buf[0] = 0;
        toolsReadConfig("/mnt/data/config.ini", "Q2POD", sort_keys[i], buf, "0");
        int v = atoi(buf);
        if (v < 0 || v >= sort_counts[i]) v = 0;
        ls.val[i] = v;
    }
}

void library_sort_reload_cfg(void) { ls.loaded = 0; }

int library_sort_get(int ctx) {
    if (ctx < 0 || ctx >= SORT_CTX_N) return 0;
    sort_load();
    return ls.val[ctx];
}

int library_sort_count(int ctx) { return ctx >= 0 && ctx < SORT_CTX_N ? sort_counts[ctx] : 0; }

const char *library_sort_label(int ctx, int val) {
    if (ctx < 0 || ctx >= SORT_CTX_N || val < 0 || val >= sort_counts[ctx]) return "";
    return tr(sort_names[ctx][val]);
}

void library_sort_set(int ctx, int val) {
    if (ctx < 0 || ctx >= SORT_CTX_N) return;
    sort_load();
    if (val < 0 || val >= sort_counts[ctx]) val = 0;
    ls.val[ctx] = val;
    char buf[8];
    tk_snprintf(buf, sizeof buf, "%d", val);
    if (ctx == SORT_CTX_ARTIST_ALBUMS) {
        /* Keep existing Artist album order setting (POD_ARTIST_AZ) in sync in one UBIFS save. */
        const config_kv_t kvs[2] = { { "Q2POD", sort_keys[ctx], buf },
                                     { "Q2POD", "ARTISTAZ", val == 2 ? "1" : "0" } };
        ringnav_config_write_batch("/mnt/data/config.ini", kvs, 2);
    } else {
        toolsWriteConfig("/mnt/data/config.ini", "Q2POD", sort_keys[ctx], buf);
    }
    albums_made(0, 0);
}

/* Strip leading English articles ("The ", "A ", "An ") case-insensitively for natural A-Z sort. */
static const char *skip_article(const char *s) {
    if (!s) return "";
    if (!strncasecmp(s, "the ", 4) && s[4]) return s + 4;
    if (!strncasecmp(s, "an ", 3) && s[3]) return s + 3;
    if (!strncasecmp(s, "a ", 2) && s[2]) return s + 2;
    return s;
}

static int cmp_str(const char *a, const char *b) {
    int ea = !a || !*a, eb = !b || !*b;
    if (ea != eb) return ea - eb; /* empty / unknown always last */
    if (ea) return 0;
    int c = strcasecmp(skip_article(a), skip_article(b));
    return c ? c : strcasecmp(a, b);
}

static const char *rec_album_artist(const void *r) {
    const char *aa = P(r, REC_ALBUM_ARTIST);
    if (aa && *aa) return aa;
    const char *a = P(r, REC_ARTIST);
    return a ? a : "";
}

static int cmp_year(int ya, int yb, int oldest_first) {
    int ua = ya <= 0, ub = yb <= 0;
    if (ua != ub) return ua - ub; /* undated always last */
    if (ya == yb) return 0;
    return oldest_first ? (ya - yb) : (yb - ya);
}

static unsigned playlist_mtime(const void *r) {
    const char *name = P(r, REC_NAME);
    if (!name || !*name) name = P(r, REC_TITLE);
    if (!name || !*name) return 0;
    char path[320];
    tk_snprintf(path, sizeof path, "/mnt/mmc/_explaylist_data/%s.m3u", name);
    unsigned sx[64]; /* struct statx: stx_mtime.tv_sec at byte 112 (word 28) */
    if (!ringnav_statx(-100, path, 0, 0x40, sx)) return sx[28];
    return (unsigned)I(r, REC_ID);
}

/* Compare two stSongInfo records a and b under (ctx, mode). Returns < 0 if a comes before b. */
int library_sort_cmp(const void *a, const void *b, int ctx, int mode) {
    if (!a || !b) return 0;
    int ida = I(a, REC_ID), idb = I(b, REC_ID);
    if (ctx == SORT_CTX_ALBUMS) {
        if ((ida == -1) != (idb == -1)) return (ida == -1) - (idb == -1);
        int c = 0;
        if (mode == 1) /* Artist */
            c = cmp_str(rec_album_artist(a), rec_album_artist(b));
        else if (mode == 2) /* Year Ascending (oldest first) */
            c = cmp_year(I(a, REC_YEAR), I(b, REC_YEAR), 1);
        else if (mode == 3) /* Year Descending (newest first) */
            c = cmp_year(I(a, REC_YEAR), I(b, REC_YEAR), 0);
        else if (mode == 4) /* Recently Added */
            c = idb - ida;
        return c ? c : cmp_str(P(a, REC_ALBUM), P(b, REC_ALBUM));
    }
    if (ctx == SORT_CTX_SONGS) {
        int c = 0;
        if (mode == 1) { /* Artist -> Album -> Title */
            c = cmp_str(P(a, REC_ARTIST), P(b, REC_ARTIST));
            if (!c) c = cmp_str(P(a, REC_ALBUM), P(b, REC_ALBUM));
        } else if (mode == 2) { /* Album -> Title */
            c = cmp_str(P(a, REC_ALBUM), P(b, REC_ALBUM));
        } else if (mode == 3) { /* Recently Added -> Title */
            c = idb - ida;
        }
        return c ? c : cmp_str(P(a, REC_TITLE), P(b, REC_TITLE));
    }
    if (ctx == SORT_CTX_ARTIST_ALBUMS) {
        if ((ida == -1) != (idb == -1)) return (ida == -1) - (idb == -1);
        int c = mode == 0   ? cmp_year(I(a, REC_YEAR), I(b, REC_YEAR), 0)
                : mode == 1 ? cmp_year(I(a, REC_YEAR), I(b, REC_YEAR), 1)
                            : 0;
        return c ? c : cmp_str(P(a, REC_ALBUM), P(b, REC_ALBUM));
    }
    if (ctx == SORT_CTX_PLAYLISTS) {
        if (mode == 1) { /* Recently Modified */
            unsigned ma = playlist_mtime(a), mb = playlist_mtime(b);
            if (ma != mb) return ma > mb ? -1 : 1;
        }
        const char *na = P(a, REC_NAME);
        const char *nb = P(b, REC_NAME);
        if (!na || !*na) na = P(a, REC_TITLE);
        if (!nb || !*nb) nb = P(b, REC_TITLE);
        return cmp_str(na, nb);
    }
    return 0;
}

static int cmp_idx(void *list, unsigned i, unsigned j, int ctx, int mode, const unsigned *mt) {
    if (mt) {
        if (mt[i] != mt[j]) return mt[i] > mt[j] ? -1 : 1;
        return library_sort_cmp(deque_at(list, i), deque_at(list, j), ctx, 0);
    }
    return library_sort_cmp(deque_at(list, i), deque_at(list, j), ctx, mode);
}

static void rec_swap(void *list, unsigned i, unsigned j, unsigned *tmp, unsigned *mt) {
    if (i == j) return;
    void *a = deque_at(list, i), *b = deque_at(list, j);
    memcpy(tmp, a, REC_SIZE);
    memcpy(a, b, REC_SIZE);
    memcpy(b, tmp, REC_SIZE);
    if (mt) {
        unsigned t = mt[i];
        mt[i] = mt[j];
        mt[j] = t;
    }
}

/* In-place heapsort over a libcstl stSongInfo deque (O(n log n); precomputes playlist mtimes once).
 */
void library_sort_apply(void *list, int ctx) {
    if (!list) return;
    int mode = library_sort_get(ctx);
    /* Default Name/Title orders already match stock's query order. */
    if (mode == 0 && (ctx == SORT_CTX_ALBUMS || ctx == SORT_CTX_SONGS)) return;
    unsigned n = deque_size(list);
    if (n < 2) return;
    unsigned *mt = (void *)0;
    if (ctx == SORT_CTX_PLAYLISTS && mode == 1) {
        mt = calloc(n, sizeof(unsigned));
        if (mt)
            for (unsigned i = 0; i < n; ++i) mt[i] = playlist_mtime(deque_at(list, i));
    }
    unsigned tmp[REC_SIZE / 4];
    for (unsigned p = n / 2; p-- > 0;) {
        unsigned i = p;
        for (unsigned l = 2 * i + 1; l < n; l = 2 * i + 1) {
            unsigned c = l + 1 < n && cmp_idx(list, l, l + 1, ctx, mode, mt) < 0 ? l + 1 : l;
            if (cmp_idx(list, i, c, ctx, mode, mt) >= 0) break;
            rec_swap(list, i, c, tmp, mt);
            i = c;
        }
    }
    for (unsigned end = n; end > 1; --end) {
        rec_swap(list, 0, end - 1, tmp, mt);
        unsigned i = 0, m = end - 1;
        for (unsigned l = 2 * i + 1; l < m; l = 2 * i + 1) {
            unsigned c = l + 1 < m && cmp_idx(list, l, l + 1, ctx, mode, mt) < 0 ? l + 1 : l;
            if (cmp_idx(list, i, c, ctx, mode, mt) >= 0) break;
            rec_swap(list, i, c, tmp, mt);
            i = c;
        }
    }
    free(mt);
}

/* Context mapping for queue_menu.c's "Sort By..." item (-1 when not a sortable list). */
int library_sort_ctx_for(int qm_kind, unsigned cls) {
    if (qm_kind == 8 /* QM_PLAYLIST */) return SORT_CTX_PLAYLISTS;
    if (qm_kind == 2 /* QM_ALBUM */ && cls == CLASS_ALBUMS) return SORT_CTX_ALBUMS;
    if (qm_kind == 1 /* QM_SONG */ && cls == 0xf001) return SORT_CTX_SONGS;
    return -1;
}

/* Re-apply sort immediately and reload visible list rows. */
static void sort_reload_page(widget_t *page, int ctx, int show_toast) {
    if (ctx == SORT_CTX_PLAYLISTS) {
        library_sort_apply(P(p_deque_playlist, 0), SORT_CTX_PLAYLISTS);
        if (page) ringnav_playlist(page);
    } else if (ctx == SORT_CTX_ARTIST_ALBUMS) {
        ringnav_artist_list(1);
    } else if (ctx == SORT_CTX_ALBUMS) {
        ringnav_localclass(CLASS_ALBUMS);
        void *list = P(p_deque_showlist, 0);
        if (list) {
            ringnav_albumcovers(list);
            if (get_albumcover_listsize() > 0) local_albumsmallcover_task(0, 9);
        }
        widget_t *tc = page ? widget_lookup(page, "table_client", 1) : (void *)0;
        if (tc) {
            table_client_set_yoffset(tc, 0);
            table_client_reload(tc);
        }
    } else if (ctx == SORT_CTX_SONGS) {
        ringnav_localclass(0xf001);
        widget_t *tc = page ? widget_lookup(page, "music_table_client", 1) : (void *)0;
        if (tc) {
            table_client_set_yoffset(tc, 0);
            table_client_reload(tc);
        }
    }
    if (page) widget_invalidate_force(page, (void *)0);
    if (show_toast) {
        char msg[64];
        tk_snprintf(msg, sizeof msg, "%s: %s", tr("Sort"),
                    library_sort_label(ctx, library_sort_get(ctx)));
        toast(msg);
    }
}

void library_sort_refresh(widget_t *page, int ctx) { sort_reload_page(page, ctx, 1); }

/* Determine whether top window win owns an inline Sort By top row (-1 if none). */
static int sort_bar_ctx(widget_t *win) {
    if (!win) return -1;
    const char *name = widget_get_prop_str(win, "name", "");
    if (!tk_strcmp(name, "album_page") && I(g_class_type, 0) == CLASS_ALBUMS)
        return SORT_CTX_ALBUMS;
    if (!tk_strcmp(name, "allmusic_page") && I(g_class_type, 0) == 0xf001) return SORT_CTX_SONGS;
    if (!tk_strcmp(name, "playlist_page") && !widget_get_prop_int(win, PL_MODE, 0))
        return SORT_CTX_PLAYLISTS;
    return -1;
}

int library_sort_bar_active(widget_t *win) { return sort_bar_ctx(win) >= 0; }
int library_sort_focused(widget_t *win) { return win && win == ls.win && ls.focused && ls.bar; }

void library_sort_blur(void) {
    if (!ls.focused) return;
    ls.focused = 0;
    if (ls.bar) widget_invalidate_force(ls.bar, (void *)0);
}

static int sort_bar_gone(void *win, event_t *event) {
    if (win == ls.win) {
        ls.win = ls.bar = (void *)0;
        ls.ctx = -1;
        ls.focused = 0;
    }
    return 0;
}

static void sort_bar_cycle(widget_t *win, int ctx) {
    if (ctx < 0 || ctx >= SORT_CTX_N) return;
    int next = (library_sort_get(ctx) + 1) % sort_counts[ctx];
    library_sort_set(ctx, next);
    sort_reload_page(win, ctx, 0);
    if (ls.bar) widget_invalidate_force(ls.bar, (void *)0);
}

static int sort_bar_click(void *ctx, event_t *event) {
    widget_t *win = ctx;
    int sctx = sort_bar_ctx(win);
    if (sctx < 0) return 0;
    sort_bar_cycle(win, sctx);
    return 0;
}

/* Mount and lay out the inline Sort By row at the top of Albums, Songs, and Playlists. */
void library_sort_bar_sync(widget_t *win) {
    int ctx = sort_bar_ctx(win);
    if (ctx < 0) {
        if (ls.win && ls.win != win) ls.focused = 0;
        return;
    }
    int h = geom_val(V_ACTION_ROW);
    if (h <= 0) h = 36;
    if (ls.win != win) {
        ls.win = win;
        ls.bar = widget_lookup(win, "q2_sort_bar", 0);
        ls.ctx = ctx;
        ls.focused = 0;
    } else {
        ls.ctx = ctx;
    }
    if (!ls.bar) {
        static const char *const states[] = { "normal", "pressed", "over", "focused", "disable" };
        char key[STYLE_KEY];
        ls.bar = button_create(win, 0, 0, 375, h);
        if (!ls.bar) return;
        widget_set_name(ls.bar, "q2_sort_bar");
        for (unsigned i = 0; i < 5; ++i) {
            widget_set_prop_int(ls.bar, style_key(key, states[i], "bg_color"), 0);
            widget_set_prop_int(ls.bar, style_key(key, states[i], "border_color"), 0);
        }
        widget_on(ls.bar, EVT_CLICK, sort_bar_click, win);
        widget_on(win, EVT_DESTROY, sort_bar_gone, win);
    }
    if (I(ls.bar, W_X) != 0 || I(ls.bar, W_Y) != 0 || I(ls.bar, W_W) != 375 || I(ls.bar, W_H) != h)
        widget_move_resize(ls.bar, 0, 0, 375, h);
    if (ctx == SORT_CTX_SONGS) {
        widget_t *ap = widget_lookup(win, "view_navbar_allplay", 0);
        if (ap && widget_get_visible(ap)) widget_set_visible(ap, 0, 0);
    }
    int body_h = client_h() - h;
    widget_t *body = widget_lookup(win, ctx == SORT_CTX_PLAYLISTS ? "list_view" : "table_view", 0);
    if (body && (I(body, W_Y) != h || I(body, W_H) != body_h))
        widget_move_resize(body, 0, h, 375, body_h);
}

/* Paint the inline Sort By row ("Sort By" left, current sort mode right). */
void library_sort_bar_paint(widget_t *w, canvas_t *canvas) {
    if (!w || w != ls.bar || !P(canvas, CANVAS_LCD) || ls.ctx < 0) return;
    int ww = I(w, W_W), hh = I(w, W_H);
    if (ww <= 0 || hh <= 0) return;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    int foc = ls.focused && !st.touch_mode;
    const scheme_t *S = scheme();
    if (foc) {
        if (neo_theme()) {
            bar_rect(canvas, RGBA(neo_ground_rgb()), 0, 0, ww, hh);
            neo_paint_selection(canvas, (rect_t){ 0, 0, ww, hh }, 0);
        } else {
            bar_rect(canvas, RGBA(S->paper), 0, 0, ww, hh);
            fill_box(canvas, &(rect_t){ 6, 2, ww - 12, hh - 4 }, RGBA(S->fill), 6);
        }
    } else {
        unsigned bg = neo_theme() ? neo_ground_rgb() : S->paper;
        unsigned line = neo_theme() ? neo_hairline_rgb() : mix(S->paper, S->ink, 1, 8);
        bar_rect(canvas, RGBA(bg), 0, 0, ww, hh - 1);
        bar_rect(canvas, RGBA(line), 0, hh - 1, ww, 1);
    }
    int pad = geom_val(V_TEXT_X);
    if (pad <= 0) pad = 20;
    int px = theme()->font_px[ROLE_TITLE];
    if (px <= 0) px = 19;
    unsigned left_u[32], right_u[32];
    wide_text(left_u, 32, tr("Sort By"));
    wide_text(right_u, 32, library_sort_label(ls.ctx, library_sort_get(ls.ctx)));
    unsigned ln = wide_len(left_u), rn = wide_len(right_u);
    int lpx = px, rpx = px;
    const char *lface = theme_face(left_u, (int)ln, &lpx);
    const char *rface = theme_face(right_u, (int)rn, &rpx);
    unsigned lcol = foc ? 0xffffffffu : RGBA(S->ink);
    unsigned rcol = foc ? 0xffffffffu : RGBA(S->muted);
    canvas_set_font(canvas, lface, lpx);
    stock_canvas_set_text_color(canvas, lcol);
    int ty = (hh - lpx) / 2;
    if (ty < 0) ty = 0;
    canvas_draw_text(canvas, left_u, ln, pad, ty);
    canvas_set_font(canvas, rface, rpx);
    stock_canvas_set_text_color(canvas, rcol);
    int rw = (int)(canvas_measure_text(canvas, right_u, rn) + 0.5f);
    int rx = ww - pad - rw;
    if (rx < pad + 80) rx = pad + 80;
    int rty = (hh - rpx) / 2;
    if (rty < 0) rty = 0;
    canvas_draw_text(canvas, right_u, rn, rx, rty);
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}

/* Wheel and Centre integration for the inline Sort By row:
 * returns 0 (unhandled), 1 (consumed on Sort By), 2 (step down onto list row 0). */
int library_sort_key(widget_t *top, widget_t *surface, unsigned key, int cur_id, int has_rows) {
    if (!top || top != ls.win || !ls.bar || ls.ctx < 0) return 0;
    if (ls.focused) {
        if (key == KEY_CENTER) {
            st.touch_mode = 0;
            sort_bar_cycle(top, ls.ctx);
            return 1;
        }
        if (key == KEY_NEXT) {
            ls.focused = 0;
            widget_invalidate_force(ls.bar, (void *)0);
            return has_rows ? 2 : 1;
        }
        if (key == KEY_PREV) {
            widget_invalidate_force(ls.bar, (void *)0);
            return 1;
        }
        return 0;
    }
    if (key == KEY_PREV && (cur_id == 0 || !has_rows)) {
        ls.focused = 1;
        if (surface) {
            prop(surface, SEL, -1);
            list_stop_scroll(surface);
            widget_invalidate_force(surface, (void *)0);
        }
        widget_invalidate_force(ls.bar, (void *)0);
        return 1;
    }
    return 0;
}

/* Extract the display initial for an Artist/Album sort key: skip leading spaces and leading
 * English articles ("The ", "A ", "An "), decode one UTF-8 codepoint, and uppercase via
 * script_upper(). Returns '#' when empty or malformed. */
static unsigned sort_initial(const char *s) {
    if (!s) return '#';
    while (*s == ' ') ++s;
    if (!*s) return '#';
    const char *after = skip_article(s);
    while (*after == ' ') ++after;
    if (*after) s = after;
    const unsigned char *p = (const unsigned char *)s;
    unsigned c = *p++;
    if (c >= 0xc2 && c <= 0xf4) {
        unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        c &= (1u << (6 - n)) - 1;
        for (unsigned j = 0; j < n; ++j) {
            if ((*p & 0xc0) != 0x80) return '#';
            c = (c << 6) | (*p++ & 63);
        }
    } else if (c >= 0x80) {
        return '#';
    }
    return script_upper(c);
}

/* Option A decade label: 1900-1999 -> "60s".."90s", 2000+ or < 1900 -> "2000s", "2010s", "2020s",
 * "1890s"; undated (<= 0 or >= 10000) -> en-dash (U+2013). */
static int format_decade(int year, unsigned *out, unsigned cap) {
    if (!out || cap < 1) return 0;
    if (year <= 0 || year >= 10000) {
        out[0] = 0x2013;
        return 1;
    }
    int dec = (year / 10) * 10;
    char buf[8];
    if (dec >= 1900 && dec < 2000)
        tk_snprintf(buf, sizeof buf, "%02ds", dec % 100);
    else
        tk_snprintf(buf, sizeof buf, "%ds", dec);
    unsigned n = 0;
    for (; buf[n] && n < cap; ++n) out[n] = (unsigned char)buf[n];
    return (int)n;
}

/* Sort-aware override for navigation.c's own_order():
 * returns 1 to suppress the fast-scroll indicator (Playlists sorted by Modified),
 * -1 to allow it even when stock g_sort_flag is Time added (Songs sorted by Artist/Album),
 * 0 to defer to stock own_order(). */
int library_sort_own_order(widget_t *top, const char *page) {
    if (!page) return 0;
    if (!tk_strcmp(page, "playlist_page") && top && !widget_get_prop_int(top, PL_MODE, 0) &&
        library_sort_get(SORT_CTX_PLAYLISTS) == 1)
        return 1;
    if (!tk_strcmp(page, "allmusic_page") && I(g_class_type, 0) == 0xf001) {
        int m = library_sort_get(SORT_CTX_SONGS);
        if (m == 1 || m == 2) return -1;
    }
    return 0;
}

/* Sort-aware fast-scroll indicator for navigation.c's paint_letter(): writes wide characters into
 * out[0..cap) and returns their count (> 0), or 0 to fall back to the default row-title initial. */
int library_sort_indicator(widget_t *win, int sel, unsigned *out, unsigned cap) {
    if (!win || !out || cap < 8 || sel < 0) return 0;
    widget_t *wm = window_manager();
    if (wm && window_manager_get_top_window(wm) != win) return 0;
    const char *name = widget_get_prop_str(win, "name", "");
    int cls = I(g_class_type, 0);
    if (!tk_strcmp(name, "album_page") && cls == CLASS_ALBUMS) {
        int mode = library_sort_get(SORT_CTX_ALBUMS);
        if (mode != 1 && mode != 2 && mode != 3) return 0;
        void *list = P(p_deque_showlist, 0);
        if (!list || (unsigned)sel >= deque_size(list)) return 0;
        void *r = deque_at(list, (unsigned)sel);
        if (!r) return 0;
        if (mode == 1) {
            out[0] = I(r, REC_ID) == -1 ? '#' : sort_initial(rec_album_artist(r));
            return 1;
        }
        return format_decade(I(r, REC_ID) == -1 ? 0 : I(r, REC_YEAR), out, cap);
    }
    if (!tk_strcmp(name, "allmusic_page") && cls == 0xf001) {
        int mode = library_sort_get(SORT_CTX_SONGS);
        if (mode != 1 && mode != 2) return 0;
        void *list = P(p_deque_showlist, 0);
        if (!list || (unsigned)sel >= deque_size(list)) return 0;
        void *r = deque_at(list, (unsigned)sel);
        if (!r) return 0;
        out[0] = sort_initial(mode == 1 ? P(r, REC_ARTIST) : P(r, REC_ALBUM));
        return 1;
    }
    return 0;
}
