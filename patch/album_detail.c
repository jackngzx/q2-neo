/* RockWheel-inspired Album Detail Header screen (albumdetail_page):
 * Row 0: non-selectable 104 px scrollable header with 84x84 cover, Album Title (up to 2 lines),
 *        Artist (accent in Neo), "YYYY · N songs · M min" metadata line, and 1 px bottom hairline.
 * Rows 1..N: muted track number ("1" or "1-1" for multi-disc), track title, right-aligned duration
 *        (from durations.c) or accent speaker glyph on the currently playing track.
 * Falls back transparently to stock album_page for > 500 tracks or empty albums. */
#include "navigation.h"

#define AD_HDR_H 104
#define AD_MAX_TRACKS 500
#define AD_HDR_PROP "_q2_ad_hdr"
#define AD_PLAY_PROP "_q2_ad_play"

static struct {
    widget_t *page, *view, *hdr, *playing_row;
    void *tracks; /* owned stSongInfo deque */
    int cls;
    int is_collage;
    unsigned collage_keys[4];
    int collage_n;
    char cover_url[1040]; /* file:// URL bound to header image, unloaded on close */
} ad __attribute__((section(".scratch")));

/* Format "YYYY · N songs · M min" (omitting year if <= 0, minutes if < 60s). */
int album_detail_meta(char *out, unsigned cap, int year, int tracks, int total_sec) {
    if (!out || cap < 16 || tracks <= 0) return 0;
    char ypart[16] = "", tpart[32] = "", mpart[24] = "";
    if (year > 0 && year < 10000) tk_snprintf(ypart, sizeof ypart, "%d", year);
    tk_snprintf(tpart, sizeof tpart, tracks == 1 ? tr("%d song") : tr("%d songs"), tracks);
    int mins = (total_sec + 30) / 60;
    if (mins > 0) tk_snprintf(mpart, sizeof mpart, tr("%d min"), mins);
    if (ypart[0] && mpart[0])
        tk_snprintf(out, cap, "%s \xc2\xb7 %s \xc2\xb7 %s", ypart, tpart, mpart);
    else if (ypart[0])
        tk_snprintf(out, cap, "%s \xc2\xb7 %s", ypart, tpart);
    else if (mpart[0])
        tk_snprintf(out, cap, "%s \xc2\xb7 %s", tpart, mpart);
    else
        tk_snprintf(out, cap, "%s", tpart);
    return 1;
}

/* Format track number column ("1" or "1-1" when album has multiple discs). */
void album_detail_trackno(char *out, unsigned cap, int disc, int track, int seq, int multidisc) {
    int t = track > 0 ? track : seq;
    if (multidisc && disc > 0)
        tk_snprintf(out, cap, "%d-%d", disc, t);
    else
        tk_snprintf(out, cap, "%d", t);
}

/* Try a .coverflow/<key>.jpg entry; writes "file://<path>" into buf and returns 1 on hit. */
static int try_cf_cover(char *buf, unsigned cap, unsigned k) {
    char path[256];
    tk_snprintf(path, sizeof path, PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg", k);
    if (file_size(path) <= 0) return 0;
    tk_snprintf(buf, cap, "file://%s", path);
    return 1;
}

/* Try stock's /mnt/mmc/.sldp/<md5_16(key)><suffix>.jpg cache (middle 8 MD5 bytes, matching
 * toolsMd5String(key, out, 16) used by the Albums list). */
static int try_sldp_cover(char *buf, unsigned cap, const char *key, char suffix) {
    if (!key || !*key) return 0;
    unsigned ctx[32] = { 0 };
    unsigned char d[16] = { 0 };
    char hex[17], path[256];
    MD5_Init(ctx);
    MD5_Update(ctx, key, strlen(key));
    MD5_Final(d, ctx);
    for (int i = 0; i < 8; ++i) tk_snprintf(hex + 2 * i, 3, "%02x", d[4 + i]);
    tk_snprintf(path, sizeof path, PEQ_ROOT "/mnt/mmc/.sldp/%s%c.jpg", hex, suffix);
    if (file_size(path) <= 0) return 0;
    tk_snprintf(buf, cap, "file://%s", path);
    return 1;
}

/* Try an external folder cover image inside dir[0..dlen-1], bounded to an OOM-safe size. */
static int try_dir_cover(char *buf, unsigned cap, const char *dir, unsigned dlen) {
    static const char *const names[] = { "cover.jpg",  "folder.jpg", "Cover.jpg",
                                         "Folder.jpg", "cover.png",  "folder.png" };
    if (!dir || !dlen || dlen > 960) return 0;
    char path[1024];
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
        if ((unsigned)tk_snprintf(path, sizeof path, "%.*s/%s", (int)dlen, dir, names[i]) >=
            sizeof path)
            continue;
        long sz = file_size(path);
        int pw = 0, ph = 0;
        if (sz > 0 && sz <= 512 * 1024 && picture_size(path, &pw, &ph) && pw > 0 && ph > 0 &&
            pw <= 1024 && ph <= 1024) {
            tk_snprintf(buf, cap, "file://%s", path);
            return 1;
        }
    }
    return 0;
}

/* Resolve cover URL for album record r (and its first track), falling back to "default_album_big":
 *  1. .coverflow/<key>.jpg by canonical REC_ARTIST (album_key), REC_ALBUM_ARTIST, or first track.
 *  2. Stock's big .sldp cache (1.jpg) by twin key then plain album name.
 *  3. Small external folder cover (cover.jpg/folder.jpg/...) in track dir or parent album dir.
 *  4. Stock's small .sldp cache (0.jpg) by twin key then plain album name.
 *  5. Built-in "default_album_big" placeholder. */
static const char *resolve_cover(char *buf, unsigned cap, void *r, void *first) {
    const char *album = P(r, REC_ALBUM);
    const char *artist = P(r, REC_ARTIST);
    const char *aa = P(r, REC_ALBUM_ARTIST);
    const char *fartist = first ? P(first, REC_ARTIST) : (void *)0;
    const char *path = first && P(first, REC_PATH) ? P(first, REC_PATH) : P(r, REC_PATH);

    unsigned k0 = tags_key(artist, album);
    if (try_cf_cover(buf, cap, k0)) return buf;
    if (aa && *aa) {
        unsigned k1 = tags_key(aa, album);
        if (k1 != k0 && try_cf_cover(buf, cap, k1)) return buf;
    }
    if (fartist && *fartist) {
        unsigned k2 = tags_key(fartist, album);
        if (k2 != k0 && try_cf_cover(buf, cap, k2)) return buf;
    }

    char twin[256] = "";
    if (album && *album) {
        if (aa && *aa)
            tk_snprintf(twin, sizeof twin, "%s\x1f%s", album, aa);
        else if (path && *path)
            tk_snprintf(twin, sizeof twin, "%s\x1f%.*s", album, (int)album_dir(path, 1), path);
        if (twin[0] && try_sldp_cover(buf, cap, twin, '1')) return buf;
        if (try_sldp_cover(buf, cap, album, '1')) return buf;
    }

    if (path && *path) {
        const char *slash = strrchr(path, '/');
        unsigned dlen = slash && slash > path ? (unsigned)(slash - path) : 0;
        if (dlen && try_dir_cover(buf, cap, path, dlen)) return buf;
        unsigned alen = album_dir(path, 1);
        if (alen && alen != dlen && try_dir_cover(buf, cap, path, alen)) return buf;
    }

    if (album && *album) {
        if (twin[0] && try_sldp_cover(buf, cap, twin, '0')) return buf;
        if (try_sldp_cover(buf, cap, album, '0')) return buf;
    }

    return "default_album_big";
}

static void ad_unload_art(void) {
    void *im = image_manager();
    if (!im) return;
    if (ad.cover_url[0]) image_manager_unload_bitmap_by_name(im, ad.cover_url);
    if (ad.is_collage) {
        char url[264];
        for (int i = 0; i < ad.collage_n && i < 4; ++i) {
            if (!ad.collage_keys[i]) continue;
            tk_snprintf(url, sizeof url, "file://" PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg",
                        ad.collage_keys[i]);
            image_manager_unload_bitmap_by_name(im, url);
        }
    }
}

static int ad_closed(void *ctx, event_t *event) {
    if (ctx != ad.page) return 0;
    ad_unload_art();
    if (ad.tracks) deque_destroy(ad.tracks);
    memset(&ad, 0, sizeof ad);
    return 0;
}

void *album_detail_tracks(widget_t *page) {
    return page && page == ad.page ? ad.tracks : (void *)0;
}

static int ad_play(void *ctx, event_t *event) {
    int idx = (int)(long)ctx;
    if (!ad.tracks || idx < 0 || (unsigned)idx >= deque_size(ad.tracks)) return 0;
    void *t = deque_at(ad.tracks, (unsigned)idx);
    unsigned at, qn;
    void *now = queue_now(&at, &qn);
    if (t && now && mclGetPlayStatus() != 1) {
        const char *a = P(t, REC_PATH), *b = P(now, REC_PATH);
        if (a && b && !strcmp(a, b) && I(t, REC_CUE_START) == I(now, REC_CUE_START) &&
            I(t, REC_CUE_END) == I(now, REC_CUE_END)) {
            static const int context[4] = { 0, 0, 0xff, 2 };
            st.np_origin = ad.page;
            navigator_switch_to_with_context("playing_page", context, 0);
            return 0;
        }
    }
    play_folder(ad.tracks, idx, 0xf001);
    return 0;
}

/* Build the albumdetail_page UI from an already-loaded tracks deque. When host is non-NULL
 * (intercepted localmusic_albuminfo_page_init), reuse that window directly instead of opening a
 * second window on top of it and closing the first mid-transition. */
static int ad_build(widget_t *host, int cls, const char *title, const char *subtitle, int year,
                    const char *cover, void *tracks, int is_collage, const unsigned ckeys[4],
                    int cn) {
    unsigned n = tracks ? deque_size(tracks) : 0;
    if (!n || n > AD_MAX_TRACKS) return 0;
    widget_t *old = ad.page;
    widget_t *page = host ? host : page_open("albumdetail_page", ad_closed, page_keyup);
    if (!page) return 0;
    if (old && old != page) {
        ad_closed(old, (void *)0);
        window_manager_close_window_force(window_manager(), old);
    } else if (old == page) {
        ad_unload_art();
        if (ad.tracks) deque_destroy(ad.tracks);
        memset(&ad, 0, sizeof ad);
    }
    if (host) {
        widget_destroy_children(host);
        widget_set_name(host, "albumdetail_page");
        widget_set_prop_int(host, "style:normal:bg_color", (int)0xff000000u);
        widget_on(host, EVT_DESTROY, ad_closed, host);
        widget_on(host, EVT_KEY_UP, page_keyup, (void *)0);
    }
    ad.page = page;
    ad.cls = cls;
    ad.is_collage = is_collage;
    ad.collage_n = cn > 4 ? 4 : (cn < 0 ? 0 : cn);
    for (int i = 0; i < ad.collage_n; ++i) ad.collage_keys[i] = ckeys[i];
    ad.cover_url[0] = 0;

    int total_sec = 0, multidisc = 0, first_disc = 0;
    for (unsigned i = 0; i < n; ++i) {
        void *t = deque_at(tracks, i);
        int s = duration_seconds(t);
        if (s > 0) total_sec += s;
        int d = I(t, REC_DISC);
        if (d > 0) {
            if (!first_disc)
                first_disc = d;
            else if (d != first_disc)
                multidisc = 1;
        }
    }

    /* Hidden status-bar title only (the 104 px header below shows the full album title). */
    widget_t *ptitle = label_create(ad.page, 0, 0, 0, 0);
    if (ptitle) {
        widget_set_name(ptitle, PAGE_TITLE);
        widget_set_text_utf8(ptitle, title && *title ? title : tr("Album"));
        widget_set_visible(ptitle, 0, 0);
        bar_title_sync(ad.page);
    }

    /* Fixed 104 px Album Header above the track list_view (never squished by list item_height). */
    widget_t *hdr =
        widget_factory_create_widget(widget_factory(), "view", ad.page, 0, 0, 375, AD_HDR_H);
    if (!hdr) {
        memset(&ad, 0, sizeof ad);
        if (!host) window_manager_close_window_force(window_manager(), page);
        return 0;
    }
    ad.hdr = hdr;
    prop(hdr, AD_HDR_PROP, 1);
    if (!is_collage) {
        widget_t *img = image_create(hdr, 14, 10, 84, 84);
        if (img) {
            const char *src = cover ? cover : "default_album_big";
            if (tk_str_start_with(src, "file://"))
                tk_snprintf(ad.cover_url, sizeof ad.cover_url, "%s", src);
            image_set_draw_type(img, 4); /* scale_auto */
            image_base_set_image(img, src);
        }
    }

    const scheme_t *S = scheme();
    int tx = 110, tw = 375 - tx - 14;
    widget_t *l_title = hscroll_label_create(hdr, tx, 12, tw, 30);
    if (l_title) {
        widget_use_style(l_title, "s_scrlabel_white20l");
        widget_set_prop_int(l_title, "style:normal:font_size", 19);
        widget_set_text_utf8(l_title, title && *title ? title : tr("Unknown Album"));
        theme_font(l_title, ROLE_TITLE, FONT_ROW);
    }

    widget_t *l_sub = hscroll_label_create(hdr, tx, 46, tw, 22);
    if (l_sub) {
        widget_use_style(l_sub, "s_scrlabel_white20l");
        widget_set_prop_int(l_sub, "style:normal:font_size", 15);
        widget_set_prop_int(
            l_sub, "style:normal:text_color",
            (int)RGBA(neo_theme() ? S->tones[0] : (S->muted ? S->muted : 0xaaaaaau)));
        widget_set_text_utf8(l_sub, subtitle && *subtitle ? subtitle : "");
        theme_font(l_sub, ROLE_META, FONT_ROW);
    }

    char meta[96] = "";
    album_detail_meta(meta, sizeof meta, year, (int)n, total_sec);
    widget_t *l_meta = hscroll_label_create(hdr, tx, 72, tw, 20);
    if (l_meta) {
        widget_use_style(l_meta, "s_scrlabel_white20l");
        widget_set_prop_int(l_meta, "style:normal:font_size", 13);
        widget_set_prop_int(l_meta, "style:normal:text_color",
                            (int)RGBA(S->muted ? S->muted : 0xaaaaaau));
        widget_set_text_utf8(l_meta, meta);
        theme_font(l_meta, ROLE_INFO, FONT_ROW);
    }

    int rh = neo_theme() ? 36 : page_h(48);
    int page_h_px = widget_get_prop_int(ad.page, "h", client_h());
    int avail = page_h_px > AD_HDR_H ? page_h_px - AD_HDR_H : client_h() - AD_HDR_H;
    int list_h = (int)n * rh < avail ? (int)n * rh : avail;
    widget_t *lv = list_view_create(ad.page, 0, AD_HDR_H, 375, list_h);
    widget_t *view = (void *)0;
    if (lv) {
        widget_set_prop_int(lv, "item_height", rh);
        widget_set_prop_int(lv, "style:normal:bg_color", (int)0xff000000u);
        widget_set_prop_int(lv, "style:normal:border_color", 0);
        view = ad.view = scroll_view_create(lv, 0, 0, 375, list_h);
    }
    if (!view) {
        ad_unload_art();
        memset(&ad, 0, sizeof ad);
        if (!host) window_manager_close_window_force(window_manager(), page);
        return 0;
    }
    ad.tracks = tracks;
    widget_set_prop_int(view, "yslidable", 1);
    widget_set_prop_int(view, "xslidable", 0);

    /* Currently playing track path hash for speaker glyph highlighting. */
    unsigned at, qn;
    void *now = queue_now(&at, &qn);
    unsigned now_key = now ? listen_key(now) : 0;

    char name[512], num[16], dur[16];
    int y = 0;
    for (unsigned i = 0; i < n; ++i, y += rh) {
        void *t = deque_at(tracks, i);
        widget_t *item = list_item_create(view, 0, y, 375, rh);
        widget_use_style(item, "s_listitem_black");
        int playing = now_key && listen_key(t) == now_key;
        if (playing) {
            ad.playing_row = item;
            prop(item, AD_PLAY_PROP, 1);
        }

        album_detail_trackno(num, sizeof num, I(t, REC_DISC), I(t, REC_TRACK), (int)i + 1,
                             multidisc);
        widget_t *l_no = hscroll_label_create(item, 12, 0, 34, rh);
        widget_use_style(l_no, "s_scrlabel_white20l");
        widget_set_prop_int(l_no, "style:normal:font_size", 14);
        widget_set_prop_int(l_no, "style:normal:text_color",
                            (int)RGBA(S->muted ? S->muted : 0xaaaaaau));
        widget_set_text_utf8(l_no, num);
        theme_font(l_no, ROLE_INFO, FONT_ROW);

        widget_t *l_name = hscroll_label_create(item, 48, 0, 260, rh);
        widget_use_style(l_name, "s_scrlabel_white20l");
        widget_set_prop_int(l_name, "style:normal:font_size", 17);
        widget_set_text_utf8(l_name, track_name(name, sizeof name, t));
        theme_font(l_name, ROLE_TITLE, FONT_ROW);

        const char *ds = duration_text(dur, sizeof dur, t);
        if (ds && *ds && !playing) {
            widget_t *l_dur = hscroll_label_create(item, 310, 0, 50, rh);
            widget_use_style(l_dur, "s_scrlabel_white20r");
            widget_set_prop_int(l_dur, "style:normal:font_size", 13);
            widget_set_prop_int(l_dur, "style:normal:text_color",
                                (int)RGBA(S->muted ? S->muted : 0xaaaaaau));
            widget_set_text_utf8(l_dur, ds);
            theme_font(l_dur, ROLE_INFO, FONT_ROW);
        }
        widget_on(item, EVT_CLICK, ad_play, (void *)(long)i);
    }

    widget_set_prop_int(view, "virtual_h", y);
    ringnav_select(view, 0, (int)n);
    widget_invalidate_force(ad.page, (void *)0);
    return 1;
}

typedef struct {
    unsigned cls;
    void *rec;
} ad_qctx_t;

static int ad_query_cb(void *ctx) {
    ad_qctx_t *q = ctx;
    return class_query(q->cls, q->rec);
}

/* Open the RockWheel Album Detail screen for album record r, reusing host when provided.
 * Returns 1 if opened, 0 to fall back to stock albuminfo_page. */
int album_detail_open_in(widget_t *host, int cls, void *r) {
    if (!neo_theme() || !r || I(r, REC_ID) < 0) return 0;
    void *tracks = song_list();
    if (!tracks) return 0;
    ad_qctx_t qctx = { (unsigned)cls, r };
    staged_into(tracks, ad_query_cb, &qctx);
    if (cls == CLASS_ALBUMS) album_only(tracks, r, 0);
    unsigned n = deque_size(tracks);
    if (!n || n > AD_MAX_TRACKS) {
        deque_destroy(tracks);
        return 0;
    }
    const char *album = P(r, REC_ALBUM);
    const char *artist = P(r, REC_ALBUM_ARTIST);
    if (!artist || !*artist) artist = P(r, REC_ARTIST);
    int year = I(r, REC_YEAR);
    if (year <= 0) year = I(deque_at(tracks, 0), REC_YEAR);
    char cbuf[1040];
    const char *cov = resolve_cover(cbuf, sizeof cbuf, r, deque_at(tracks, 0));
    if (!ad_build(host, cls, album, artist, year, cov, tracks, 0, (void *)0, 0)) {
        deque_destroy(tracks);
        return 0;
    }
    return 1;
}

int album_detail_open(int cls, void *r) { return album_detail_open_in((void *)0, cls, r); }

/* Open the "All Songs" detail view for an artist with a 2x2 cover collage header. */
int album_detail_open_artist_all(const char *artist, void *tracks, const unsigned ckeys[4],
                                 int cn) {
    if (!tracks || !deque_size(tracks)) return 0;
    if (!ad_build((void *)0, 0xf001, tr("All Songs"), artist, 0, (void *)0, tracks, 1, ckeys, cn))
        return 0;
    return 1;
}

/* Draw a crisp 10x10 playing-speaker glyph at (x, y). */
void draw_speaker_glyph(canvas_t *canvas, int x, int y, unsigned color) {
    if (!canvas || !P(canvas, CANVAS_LCD)) return;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    stock_canvas_set_fill_color(canvas, RGBA(color));
    canvas_fill_rect(canvas, x, y + 3, 2, 4);
    canvas_fill_rect(canvas, x + 2, y + 2, 2, 6);
    canvas_fill_rect(canvas, x + 4, y + 1, 2, 8);
    canvas_fill_rect(canvas, x + 7, y + 3, 1, 4);
    canvas_fill_rect(canvas, x + 9, y + 1, 1, 8);
    stock_canvas_set_fill_color(canvas, fill);
}

/* Paint Album Detail header hairline, optional 2x2 collage, and playing-track speaker glyph. */
void album_detail_paint(widget_t *w, canvas_t *canvas) {
    if (!w || !ad.page || (w != ad.hdr && w != ad.playing_row) || !canvas || !P(canvas, CANVAS_LCD))
        return;
    if (w == ad.hdr) {
        unsigned raw = ui_ink_raw(1);
        void *lcd = P(canvas, CANVAS_LCD);
        unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
        if (ad.is_collage)
            artists_collage_paint(w, canvas, 14, 10, 84, ad.collage_keys, ad.collage_n);
        stock_canvas_set_fill_color(canvas, RGBA(neo_theme() ? neo_hairline_rgb() : 0x333333u));
        canvas_fill_rect(canvas, 14, I(w, W_H) - 1, I(w, W_W) - 28, 1);
        stock_canvas_set_fill_color(canvas, fill);
        ui_ink_raw(raw);
    } else if (w == ad.playing_row) {
        unsigned raw = ui_ink_raw(1);
        int selected =
            ad.view && widget_get_prop_int(ad.view, SEL, -1) >= 0 &&
            widget_get_child(ad.view, (unsigned)widget_get_prop_int(ad.view, SEL, 0)) == w;
        unsigned col = selected ? 0xffffffu : scheme()->tones[0];
        draw_speaker_glyph(canvas, I(w, W_W) - 28, (I(w, W_H) - 10) / 2, col);
        ui_ink_raw(raw);
    }
}
