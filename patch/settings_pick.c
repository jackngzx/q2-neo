/* Checkmark pickers for 4+ choice settings (hosted on display_page via DISPLAY_PICKER).
 * - Visual pickers (Colour, Accent) apply live and stay open for preview until Return.
 * - Functional pickers (Cover Colors, Standby Limit, NP Hold Select, NP Hold Play, Cover Flow
 *   Sort) save, refresh their parent row, and auto-return via navigator_back(). */
#include "navigation.h"

#define PICK_MAX 20

static struct {
    int id;
    int count;
    int values[PICK_MAX];
    widget_t *view;
} pk __attribute__((section(".scratch")));

static const char *after_colon(const char *s) {
    const char *p = s;
    while (*p && !(p[0] == ':' && p[1] == ' ')) ++p;
    return *p ? p + 2 : s;
}

static void refresh_checks(int active) {
    if (!pk.view) return;
    unsigned n = widget_count_children(pk.view);
    for (int i = 0; i < pk.count && (unsigned)i < n; ++i) {
        widget_t *item = widget_get_child(pk.view, (unsigned)i);
        if (pk.id == PICK_COLOUR) {
            if (item) prop(item, "_pick_active", pk.values[i] == active ? 1 : 0);
            continue;
        }
        widget_t *btn = item && widget_count_children(item) ? widget_get_child(item, 0) : (void *)0;
        widget_t *img = btn && widget_count_children(btn) ? widget_get_child(btn, 0) : (void *)0;
        if (img) image_base_set_image(img, pk.values[i] == active ? "select" : "unselect");
    }
}

static void repaint_theme(int bar) {
    np_fill(0);
    image_manager_unload_all(image_manager());
    widget_invalidate_force(window_manager(), (void *)0);
    if (bar && *(void *const *)system_bar)
        widget_invalidate_force(*(void *const *)system_bar, (void *)0);
}

static int pick_click(void *ctx, event_t *event) {
    (void)event;
    int v = (int)(long)ctx;
    int id = pk.id;
    const theme_t *T = theme();
    if (id == PICK_COLOUR) {
        st.own[OWN_NEO_COLOR] = v;
        write_int_config(v, "IPOD", theme_keys[OWN_NEO_COLOR].key);
        repaint_theme(1);
        setting_text(SETTING_OWN + OWN_NEO_COLOR);
        refresh_checks(v);
        return 0;
    }
    if (id == PICK_ACCENT) {
        *option_slot(T, SETTING_ACCENT) = v;
        write_int_config(v, "IPOD", option_key(T, SETTING_ACCENT));
        repaint_theme(0);
        setting_text(SETTING_ACCENT);
        refresh_checks(v);
        return 0;
    }
    if (id == PICK_COVER_COLORS) {
        st.own[OWN_COVER_COLORS] = v;
        write_int_config(v, "IPOD", theme_keys[OWN_COVER_COLORS].key);
        repaint_theme(1);
        setting_text(SETTING_OWN + OWN_COVER_COLORS);
        navigator_back();
        return 0;
    }
    if (id == PICK_STANDBY) {
        pod_set(POD_STANDBY, v);
        pod_text(POD_STANDBY);
        navigator_back();
        return 0;
    }
    if (id == PICK_NP_HOLD_CENTER) {
        pod_set(POD_NP_HOLD_CENTER, v);
        pod_text(POD_NP_HOLD_CENTER);
        navigator_back();
        return 0;
    }
    if (id == PICK_NP_HOLD_PLAY) {
        pod_set(POD_NP_HOLD_PLAY, v);
        pod_text(POD_NP_HOLD_PLAY);
        navigator_back();
        return 0;
    }
    if (id == PICK_CF_SORT) {
        coverflow_sort_set(v);
        pod_text(POD_CF_SORT);
        navigator_back();
        return 0;
    }
    return 0;
}

static int pick_view_gone(void *ctx, event_t *event) {
    (void)event;
    if (pk.view == ctx) pk.view = (void *)0;
    return 0;
}

static void add_pick_row(widget_t *view, int value, int active, const char *label) {
    if (pk.count >= PICK_MAX) return;
    pk.values[pk.count++] = value;
    const char *icon = pk.id == PICK_COLOUR ? (const char *)0
                       : value == active    ? "select"
                                            : "unselect";
    widget_t *lbl = list_row(view, icon, pick_click, (void *)(long)value);
    widget_set_text_utf8(lbl, label);
    if (pk.id == PICK_COLOUR && lbl) {
        widget_t *item = P(P(lbl, W_PARENT), W_PARENT);
        if (item) {
            prop(item, "_pick_col", value + 1);
            if (value == active) prop(item, "_pick_active", 1);
        }
    }
}

void settings_pick_paint(widget_t *w, canvas_t *canvas) {
    if (!w || !pk.view || pk.id != PICK_COLOUR || !neo_theme() || P(w, W_PARENT) != pk.view) return;
    int col = widget_get_prop_int(w, "_pick_col", 0) - 1;
    if (col < 0 || !canvas || !P(canvas, CANVAS_LCD)) return;
    int row_w = I(w, W_W), row_h = I(w, W_H);
    if (row_w < 100 || row_h < 24) return;
    int cx = row_w - 31, cy = row_h / 2;
    unsigned raw = ui_ink_raw(1);
    if (ipod_light()) {
        unsigned line = 0;
        if (neo_band_colors((void *)0, &line, (void *)0)) {
            rect_t hl = { cx - 12, cy - 12, 24, 24 };
            fill_box(canvas, &hl, line, 12);
        }
    }
    rect_t ring = { cx - 11, cy - 11, 22, 22 };
    fill_box(canvas, &ring, RGBA(0xffffffu), 11);
    rect_t dot = { cx - 9, cy - 9, 18, 18 };
    if (col == 0) {
        static const signed char qx[4] = { -9, 0, -9, 0 }, qy[4] = { -9, -9, 0, 0 };
        for (int q = 0; q < 4; ++q) {
            int old[4], clip[4];
            if (!clip_within(canvas, old, clip, I(canvas, CANVAS_X) + cx + qx[q],
                             I(canvas, CANVAS_Y) + cy + qy[q], 9, 9))
                continue;
            canvas_set_clip_rect(canvas, clip);
            fill_box(canvas, &dot, RGBA(neo_swatch_rgb(0, q)), 9);
            canvas_set_clip_rect(canvas, old);
        }
    } else {
        fill_box(canvas, &dot, RGBA(neo_swatch_rgb(col, 0)), 9);
    }
    ui_ink_raw(raw);
}

int settings_pick_open(int picker_id) {
    pk.id = picker_id;
    return display_open_sub(DISPLAY_PICKER);
}

void settings_pick_rows(widget_t *win, widget_t *view) {
    if (!view) return;
    pk.count = 0;
    pk.view = view;
    widget_on(view, EVT_DESTROY, pick_view_gone, view);
    const char *heading = "";
    const theme_t *T = theme();
    if (pk.id == PICK_COLOUR) {
        heading = tr("Colour");
        const theme_key_t *K = &theme_keys[OWN_NEO_COLOR];
        int cur = st.own[OWN_NEO_COLOR];
        for (int i = 0; i < K->n; ++i) add_pick_row(view, i, cur, tr(K->names[i]));
    } else if (pk.id == PICK_ACCENT) {
        heading = tr("Accent");
        int cur = accent();
        const option_t *o = option_of(T, SETTING_ACCENT);
        unsigned mask = o && o->values ? o->values : (1u << ACCENT_N) - 1;
        /* Theme-owned schemes first (e.g. Classic Blue), then built-ins in accent_next order. */
        for (int v = ACCENT_N; v < T->n_schemes; ++v)
            if (mask >> v & 1)
                add_pick_row(view, v, cur,
                             T->schemes[v].label ? tr(T->schemes[v].label)
                                                 : after_colon(tr(accent_names[v])));
        static const unsigned char order[] = { 0, 1, 2, 3, 4, 5, 6, 8, 7 };
        for (unsigned k = 0; k < sizeof order; ++k) {
            int v = order[k];
            if (v < T->n_schemes && (mask >> v & 1))
                add_pick_row(view, v, cur,
                             T->schemes[v].label ? tr(T->schemes[v].label)
                                                 : after_colon(tr(accent_names[v])));
        }
    } else if (pk.id == PICK_COVER_COLORS) {
        heading = tr("Cover Colors");
        const theme_key_t *K = &theme_keys[OWN_COVER_COLORS];
        int cur = st.own[OWN_COVER_COLORS];
        for (int i = 0; i < K->n; ++i) add_pick_row(view, i, cur, tr(K->names[i]));
    } else if (pk.id == PICK_STANDBY) {
        heading = tr("Standby Limit");
        int cur = pod_value(POD_STANDBY);
        add_pick_row(view, 0, cur, tr("Off"));
        for (int i = 1; i < 4; ++i) {
            char buf[32];
            tk_snprintf(buf, sizeof buf, tr("%u h"), standby_hours[i]);
            add_pick_row(view, i, cur, buf);
        }
    } else if (pk.id == PICK_NP_HOLD_CENTER) {
        static const char *const opts[4] = { N_("Shut Down"), N_("Playback"), N_("Equalizer"),
                                             N_("Options") };
        heading = tr("NP Hold Select");
        int cur = pod_value(POD_NP_HOLD_CENTER);
        for (int i = 0; i < 4; ++i) add_pick_row(view, i, cur, tr(opts[i]));
    } else if (pk.id == PICK_NP_HOLD_PLAY) {
        static const char *const opts[4] = { N_("Options"), N_("Lock Screen"), N_("Playback"),
                                             N_("Equalizer") };
        heading = tr("NP Hold Play");
        int cur = pod_value(POD_NP_HOLD_PLAY);
        for (int i = 0; i < 4; ++i) add_pick_row(view, i, cur, tr(opts[i]));
    } else if (pk.id == PICK_CF_SORT) {
        heading = tr("Sort");
        int cur = coverflow_sort_current();
        for (unsigned k = 0, n = coverflow_sort_count(); k < n; ++k) {
            int s = coverflow_sort_at(k);
            add_pick_row(view, s, cur, coverflow_sort_label(s));
        }
    }
    widget_t *nav = win ? widget_lookup(win, "view_navbar", 1) : (void *)0;
    widget_t *title = nav && widget_count_children(nav) ? widget_get_child(nav, 0) : (void *)0;
    if (title && *heading) widget_set_text_utf8(title, heading);
    settings_picker_mark(view);
    settings_set_theme_view(view);
}
