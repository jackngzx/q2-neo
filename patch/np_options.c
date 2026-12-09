/* Unified Now Playing Options page (np_options_page, Neo theme):
 * Opened identically by tapping the three-dots (⋯) button or holding Play/Pause / Select on Now
 * Playing, replacing the redundant floating queue dialog and stock playermore_page under Neo.
 *
 * Sections:
 *   Top      : Up Next, Go to Artist, Go to Album, Go to Folder (contextual to current track)
 *   PLAYBACK : Shuffle, Repeat, Playback Speed (1x/1.25x/1.5x/2x), Add to Playlist, Download
 *   SETTINGS : EQ, Brightness, Cover Colors, Dark Theme, Night Mode */
#include "navigation.h"

#define NPO_ROW_H 36
#define NPO_BAND_H 26

enum {
    NPO_UP_NEXT = 1,
    NPO_ARTIST,
    NPO_ALBUM,
    NPO_FOLDER,
    NPO_SHUFFLE,
    NPO_REPEAT,
    NPO_SPEED,
    NPO_PLAYLIST,
    NPO_DOWNLOAD,
    NPO_EQ,
    NPO_BRIGHTNESS,
    NPO_COVER_COLORS,
    NPO_DARK_THEME,
    NPO_NIGHT_MODE,
    NPO_COUNT
};

static struct {
    widget_t *page, *view;
    widget_t *lbl[NPO_COUNT];
} npo __attribute__((section(".scratch")));

static void *npo_track(void) {
    unsigned at, n;
    return queue_now(&at, &n);
}

static int npo_local_queue(void) {
    unsigned type = (unsigned)MCL(MCL_TYPE);
    return (type == 1 || (type & 0xf000) == 0xf000) && airplayGetFlag() != 2;
}

static int npo_hidden_path(const char *path) {
    if (!path || !tk_str_start_with(path, "/mnt/mmc/.")) return 0;
    const char *p = path + 10;
    if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) {
        while (*p && *p != '/') ++p;
        return *p == '/';
    }
    return 0;
}

static int npo_shuffle_on(void) {
    return playback_option(0) != 0 || (!playback_listable() && MCL(MCL_MODE) == 2);
}

/* 0 Off, 1 All, 2 One. */
static int npo_repeat_mode(void) {
    if (playback_listable()) {
        int r = playback_option(1);
        return r == 3 ? 2 : r >= 4 ? 1 : 0;
    }
    int m = MCL(MCL_MODE);
    return m == 1 ? 2 : (m == 3 || m == 2) ? 1 : 0;
}

static void npo_apply_modes(int shuf, int rep) {
    int rval = rep == 2 ? 3 : rep == 1 ? 5 : 2;
    if (!playback_set(0, shuf ? 1 : 0) && shuf) {
        MCL(MCL_MODE) = 2;
    } else {
        playback_set(1, rval);
        MCL(MCL_MODE) = shuf ? 2 : rep == 2 ? 1 : rep == 1 ? 3 : 0;
    }
    st.np_seen = 0;
}

static const char *npo_eq_value(void) {
    eq_state s;
    if (eq_load(&s)) {
        if (s.mode == EQ_PEQ) return tr("PEQ");
        if (s.mode == EQ_3) return tr("3-Band");
    }
    return config_value("PLAYSET", "EQFLAG", 2, 0) ? tr("On") : tr("Off");
}

static void npo_refresh(void) {
    static const char *const rep_names[3] = { N_("Off"), N_("All"), N_("One") };
    static const char *const speed_names[4] = { "1x", "1.25x", "1.5x", "2x" };
    static const char *const dark_names[3] = { N_("On"), N_("Off"), N_("Auto") };
    static const char *const night_names[3] = { N_("Off"), N_("On"), N_("Auto") };
    char buf[64];

    if (npo.lbl[NPO_SHUFFLE])
        list_value(npo.lbl[NPO_SHUFFLE], tr("Shuffle"), npo_shuffle_on() ? tr("On") : tr("Off"));
    if (npo.lbl[NPO_REPEAT])
        list_value(npo.lbl[NPO_REPEAT], tr("Repeat"), tr(rep_names[npo_repeat_mode()]));
    if (npo.lbl[NPO_SPEED])
        list_value(npo.lbl[NPO_SPEED], tr("Playback Speed"),
                   speed_names[(unsigned)g_playspeed_mode & 3u]);
    if (npo.lbl[NPO_EQ]) list_value(npo.lbl[NPO_EQ], tr("EQ"), npo_eq_value());
    if (npo.lbl[NPO_BRIGHTNESS]) {
        int pct = config_value("SYSSET", "LIGHTNESS", 101, 50);
        tk_snprintf(buf, sizeof buf, "%d%%", pct);
        list_value(npo.lbl[NPO_BRIGHTNESS], tr("Brightness"), buf);
    }
    if (npo.lbl[NPO_COVER_COLORS]) {
        int cc = cover_colors_mode();
        const neo_opt_t *k = &neo_opts[OWN_COVER_COLORS];
        const char *v = cc >= 0 && cc < k->n ? tr(k->names[cc]) : tr("Off");
        list_value(npo.lbl[NPO_COVER_COLORS], tr("Cover Colors"), v);
    }
    if (npo.lbl[NPO_DARK_THEME]) {
        accent();
        list_value(npo.lbl[NPO_DARK_THEME], tr("Dark Theme"),
                   tr(dark_names[(unsigned)st.light % 3u]));
    }
    if (npo.lbl[NPO_NIGHT_MODE]) {
        int nm = night_on();
        list_value(npo.lbl[NPO_NIGHT_MODE], tr("Night Mode"), tr(night_names[(unsigned)nm % 3u]));
    }
}

static int npo_download_cb(void *ctx, event_t *event) {
    (void)ctx;
    (void)event;
    if (npo.page && window_manager_get_top_window(window_manager()) == npo.page)
        stock_online_match_trampoline(npo.page);
    return 0;
}

static int npo_click(void *ctx, event_t *event) {
    (void)event;
    int id = (int)(long)ctx;
    void *r = npo_track();
    if (id == NPO_UP_NEXT) {
        up_next();
    } else if (id == NPO_ARTIST && r) {
        qm_goto_track(r, 0xf001, 0);
    } else if (id == NPO_ALBUM && r) {
        qm_goto_track(r, 0xf001, 1);
    } else if (id == NPO_FOLDER && r) {
        st.go_layer = song_folder(r, st.go_folder);
        if (st.go_layer)
            navigator_to("folder_page");
        else
            toast(tr("Folder not found"));
        st.go_layer = 0;
    } else if (id == NPO_SHUFFLE) {
        npo_apply_modes(!npo_shuffle_on(), npo_repeat_mode());
        npo_refresh();
    } else if (id == NPO_REPEAT) {
        npo_apply_modes(npo_shuffle_on(), (npo_repeat_mode() + 1) % 3);
        npo_refresh();
    } else if (id == NPO_SPEED) {
        ringnav_speed(((int)g_playspeed_mode + 1) & 3);
        npo_refresh();
    } else if (id == NPO_PLAYLIST && r) {
        qm_add_playing_playlist(r);
    } else if (id == NPO_DOWNLOAD) {
        if (need_link(npo_download_cb, (void *)0) && npo.page)
            stock_online_match_trampoline(npo.page);
    } else if (id == NPO_EQ) {
        navigator_to("playset/equalizer_page");
    } else if (id == NPO_BRIGHTNESS) {
        navigator_to("systemset/backlight_page");
    } else if (id == NPO_COVER_COLORS) {
        settings_pick_open(PICK_COVER_COLORS);
    } else if (id == NPO_DARK_THEME) {
        accent();
        st.light = (st.light + 1) % 3;
        write_int_config(st.light, "IPOD", "LIGHT");
        int buf[11];
        st.light_day = light_day(clock_now(buf));
        np_fill(0);
        image_manager_unload_all(image_manager());
        npo_refresh();
        widget_invalidate_force(window_manager(), (void *)0);
        if (*(void *const *)system_bar)
            widget_invalidate_force(*(void *const *)system_bar, (void *)0);
    } else if (id == NPO_NIGHT_MODE) {
        int next = (night_on() + 1) % 3;
        night_set(next, night_kelvin());
        night_save();
        npo_refresh();
        widget_invalidate_force(window_manager(), (void *)0);
    }
    return 0;
}

static int npo_foreground(void *ctx, event_t *event) {
    (void)event;
    if (ctx == npo.page) npo_refresh();
    return 0;
}

static int npo_closed(void *ctx, event_t *event) {
    (void)event;
    if (ctx != npo.page) return 0;
    memset(&npo, 0, sizeof npo);
    return 0;
}

static int add_band(widget_t *view, int y, const char *title) {
    widget_t *item = list_item_create(view, 0, y, 375, NPO_BAND_H);
    if (!item) return 0;
    widget_set_name(item, "_q2_bucket");
    widget_set_prop_int(item, "style:normal:border_color", 0);
    widget_set_prop_int(item, "style:disable:border_color", 0);
    widget_set_enable(item, 0);
    widget_t *lbl = label_create(item, 18, 0, 339, NPO_BAND_H);
    if (lbl) {
        widget_set_text_utf8(lbl, title);
        widget_set_visible(lbl, 0, 0);
    }
    return NPO_BAND_H;
}

static int add_row(widget_t *view, int y, int id, const char *title, int into) {
    widget_t *item = list_item_create(view, 0, y, 375, NPO_ROW_H);
    if (!item) return 0;
    widget_use_style(item, "s_listitem_black");
    widget_on(item, EVT_CLICK, npo_click, (void *)(long)id);
    widget_t *lbl = hscroll_label_create(item, 18, 0, into ? 316 : 338, NPO_ROW_H);
    if (lbl) {
        widget_use_style(lbl, "s_scrlabel_white24l");
        set_hscroll_label_attribute(lbl);
        widget_set_text_utf8(lbl, title);
        theme_font(lbl, ROLE_TITLE, FONT_ROW);
    }
    if (into) {
        widget_t *img = image_create(item, 302, 0, 50, NPO_ROW_H);
        if (img) image_base_set_image(img, "list_into");
    }
    if (id > 0 && id < NPO_COUNT) npo.lbl[id] = lbl;
    return NPO_ROW_H;
}

static int npo_build(widget_t *host) {
    widget_t *old = npo.page;
    widget_t *page = host ? host : page_open("np_options_page", npo_closed, page_keyup);
    if (!page) return 0;
    if (old && old != page) {
        npo_closed(old, (void *)0);
        window_manager_close_window_force(window_manager(), old);
    }
    if (host) {
        widget_destroy_children(host);
        widget_set_name(host, "np_options_page");
        widget_set_prop_int(host, "style:normal:bg_color", (int)0xff000000u);
        widget_on(host, EVT_DESTROY, npo_closed, host);
        widget_on(host, EVT_KEY_UP, page_keyup, (void *)0);
    }
    memset(&npo, 0, sizeof npo);
    npo.page = page;
    widget_on(page, EVT_WINDOW_FOREGROUND, npo_foreground, page);

    widget_t *ptitle = label_create(page, 0, 0, 0, 0);
    if (ptitle) {
        widget_set_name(ptitle, PAGE_TITLE);
        widget_set_text_utf8(ptitle, tr("Options"));
        widget_set_visible(ptitle, 0, 0);
        bar_title_sync(page);
    }

    int ch = widget_get_prop_int(page, "h", client_h());
    if (ch <= 0) ch = client_h();
    /* No item_height: stock's list_view layout (0x601434) would force every child to item_height,
     * stretching 26 px "_q2_bucket" section headers to NPO_ROW_H (36 px) so settings_bucket_paint()
     * (which guards on W_H == BUCKET_H) skips them. Each row/band sets its own explicit height. */
    widget_t *lv = list_view_create(page, 0, 0, 375, ch);
    widget_t *view = (void *)0;
    if (lv) {
        widget_set_prop_int(lv, "style:normal:bg_color", (int)0xff000000u);
        widget_set_prop_int(lv, "style:normal:border_color", 0);
        view = npo.view = scroll_view_create(lv, 0, 0, 375, ch);
    }
    if (!view) {
        memset(&npo, 0, sizeof npo);
        if (!host) window_manager_close_window_force(window_manager(), page);
        return 0;
    }
    widget_set_prop_int(view, "yslidable", 1);
    widget_set_prop_int(view, "xslidable", 0);

    void *r = npo_track();
    int local = r && npo_local_queue();
    const char *path = local ? P(r, REC_PATH) : (void *)0;
    const char *artist = local ? track_artist(r) : (void *)0;
    const char *album = local ? P(r, REC_ALBUM) : (void *)0;
    int hidden = npo_hidden_path(path);
    char folder_tmp[1024];

    int y = 0;
    /* Top track navigation rows */
    if (r) y += add_row(view, y, NPO_UP_NEXT, tr("Up Next"), 1);
    if (local && artist && *artist && !hidden && !navigator_window_is_exist("artistinfo_page"))
        y += add_row(view, y, NPO_ARTIST, tr("Go to Artist"), 1);
    if (local && album && *album && !hidden && !navigator_window_is_exist("playerjumpinfo_page"))
        y += add_row(view, y, NPO_ALBUM, tr("Go to Album"), 1);
    if (local && !navigator_window_is_exist("folder_page") && song_folder(r, folder_tmp))
        y += add_row(view, y, NPO_FOLDER, tr("Go to Folder"), 1);

    /* PLAYBACK section */
    y += add_band(view, y, tr("PLAYBACK"));
    y += add_row(view, y, NPO_SHUFFLE, tr("Shuffle"), 0);
    y += add_row(view, y, NPO_REPEAT, tr("Repeat"), 0);
    y += add_row(view, y, NPO_SPEED, tr("Playback Speed"), 0);
    if (local) y += add_row(view, y, NPO_PLAYLIST, tr("Add to Playlist"), 1);
    if (local) y += add_row(view, y, NPO_DOWNLOAD, tr("Download"), 1);

    /* SETTINGS section */
    y += add_band(view, y, tr("SETTINGS"));
    y += add_row(view, y, NPO_EQ, tr("EQ"), 1);
    y += add_row(view, y, NPO_BRIGHTNESS, tr("Brightness"), 1);
    y += add_row(view, y, NPO_COVER_COLORS, tr("Cover Colors"), 1);
    y += add_row(view, y, NPO_DARK_THEME, tr("Dark Theme"), 0);
    y += add_row(view, y, NPO_NIGHT_MODE, tr("Night Mode"), 0);

    widget_set_prop_int(view, "virtual_h", y);
    npo_refresh();
    ringnav_select(view, r ? 0 : 1, (int)widget_count_children(view));
    return 1;
}

int np_options_open(void) { return npo_build((void *)0); }

int np_options_take(widget_t *host) { return host ? npo_build(host) : 0; }
