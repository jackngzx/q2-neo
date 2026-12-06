/* Now Playing's bar: track info sync, status bar title/clock switching, and Neo's capsule
 * scrubber. */
#include "navigation.h"

static int bar_bold __attribute__((section(".scratch"))); /* the bar's title set bold (bar_title) */

/* Now Playing's "3 of 12", album, and total time. Labels are written only when their source
 * changes; 1 when the total time changed. */
int np_sync(widget_t *top) {
    if (!top || top != st.np_win) return 0;
    st.np_bold = theme_font(st.np_title, ROLE_NP, st.np_bold); /* the title, as it changes */
    unsigned at, n;
    void *r = queue_now(&at, &n);
    const char *album = now_tag(r, REC_ALBUM);
    char s[48] = "";
    unsigned pos[2] = { at, n };
    unsigned h = hash_bytes(fnv(FNV_SEED, (const unsigned char *)album), (const unsigned char *)pos,
                            sizeof pos);
    if (h != st.np_hash) {
        st.np_hash = h;
        if (r) tk_snprintf(s, sizeof s, tr("%d of %d"), at + 1, n);
        widget_set_text_utf8(st.np_pos, s);
        widget_set_text_utf8(st.np_album, album ? album : "");
        st.np_off = 0;
        stop_timer(&st.np_marquee); /* the next paint restarts it if the album overflows */
    }
    int max = widget_get_prop_int(st.np_slider, "max", 0);
    int total = max > 0 ? max : 0;
    if (total == st.np_left) return 0;
    st.np_left = total;
    clock_text(st.np_remain, 0, total);
    return 1;
}

/* The page in front: top, or under a pop-up the window it is over, read from the window manager's
 * stack. The scan's dialog counts: it names the bar it covers. */
static widget_t *page_of(widget_t *top) {
    widget_t *wm = window_manager();
    unsigned i = widget_count_children(wm);
    while (top && top != st.msg_win && tk_strcmp(widget_get_type(top), "window"))
        top = i ? widget_get_child(wm, --i) : (void *)0;
    return top;
}

/* Time in Title off: the bar's centre names the page in front (or hides the clock while
 * st.bar_title carries the title). USB mode, Set Date/Time, and Update Library hide the clock so
 * their titles take its room. Runs in a paint, so bar_repaint follows. */
void bar_title(widget_t *bar, widget_t *top) {
    static const unsigned none = 0;
    unsigned named[48];
    widget_t *page = page_of(top);
    static int bare;
    if (page) {
        const char *name = widget_get_prop_str(page, "name", "");
        bare = !tk_strcmp(name, "usbmode_page") || time_form(page) || page == st.msg_win;
    }
    if (st.bar_title) {
        const unsigned *own = widget_get_text(st.bar_title);
        static int home;
        if (page) home = home_menu(page);
        int titled = bare || (!st.time_title && (home || (own && *own)));
        widget_t *clock =
            titled != st.bar_titled ? widget_lookup(bar, "label_clock", 1) : (void *)0;
        if (!clock) return;
        st.bar_titled = titled;
        st.clock_key = 0;
        if (titled)
            widget_set_text(clock, &none);
        else
            rearm(&st.clock_timer, clock_due, 0);
        if (!st.bar_timer) st.bar_timer = timer_add(bar_repaint, (void *)0, 0);
        return;
    }
    if (st.time_title && !st.bar_titled && !bare) return;
    if (!top || tk_strcmp(widget_get_type(top), "window")) return;
    widget_t *label = widget_lookup(bar, "label_clock", 1);
    if (!label) return;
    const unsigned *title = bare ? &none : (void *)0;
    if (!st.time_title && !bare) {
        widget_t *nav = widget_lookup(top, "view_navbar", 0), *t = (void *)0;
        if (nav && !widget_get_visible(nav)) {
            t = widget_lookup(nav, "scrlabel_title", 0);
            if (!t && widget_count_children(nav)) t = widget_get_child(nav, 0);
            if (t && tk_strcmp(widget_get_type(t), "hscroll_label")) t = (void *)0;
        }
        const char *word = top == st.np_win ? tr("Now Playing")
                           : !tk_strcmp(widget_get_prop_str(top, "name", ""), "coverflow_page")
                               ? tr("Cover Flow")
                               : (const char *)0;
        if (word) wide_text(named, 48, word);
        title = word ? named : t ? widget_get_text(t) : (void *)0;
        if (title && !*title) title = (void *)0;
        static const unsigned null_name[] = { '(', 'n', 'u', 'l', 'l', ')', 0 };
        const unsigned *a = title, *b = null_name;
        while (a && *a && *a == *b) ++a, ++b;
        if (a && !*a && !*b) title = (void *)0;
        if (home_menu(top)) {
            wide_text(named, 48, coverflow_home_title());
            title = named;
        }
    }
    if (!title) {
        if (!st.bar_titled) return;
        st.bar_titled = 0;
        st.clock_key = 0;
        if (bar_bold) face_states(label, "default", 0);
        font_weight_mark(label, 0);
        bar_bold = 0;
        rearm(&st.clock_timer, clock_due, 0);
        return;
    }
    const unsigned *had = widget_get_text(label), *want = title;
    while (had && *had && *had == *want) ++had, ++want;
    int changed = !st.bar_titled || (had ? *had : 0u) != *want;
    if (changed) widget_set_text(label, title);
    st.bar_titled = 1;
    int bold = theme_font(label, ROLE_NP, bar_bold);
    if ((changed || bold != bar_bold) && !st.bar_timer)
        st.bar_timer = timer_add(bar_repaint, (void *)0, 0);
    bar_bold = bold;
}

/* Remove stock's slider knob in all states on plain sliders. */
void slider_knobless(widget_t *slider) {
    static const char *const knob[] = { "style:normal:icon", "style:pressed:icon",
                                        "style:over:icon", "style:focused:icon",
                                        "style:disable:icon" };
    for (unsigned i = 0; i < sizeof knob / sizeof *knob; ++i)
        widget_set_prop_int(slider, knob[i], 0);
}

void slider_fill(widget_t *slider, unsigned color) {
    static const char *const fill[] = { "style:normal:fg_color", "style:pressed:fg_color",
                                        "style:over:fg_color", "style:focused:fg_color" };
    for (unsigned i = 0; i < sizeof fill / sizeof *fill; ++i)
        widget_set_prop_int(slider, fill[i], (int)color);
    slider_knobless(slider);
}

void np_fill(int scrub) {
    (void)scrub;
    if (!st.np_slider) return;
    slider_knobless(st.np_slider);
    widget_invalidate_force(st.np_slider, (void *)0);
}

/* Neo flat capsule progress bar with subtle resting dot or active scrub knob.
 * Clears only the bar/knob band so elapsed/total labels below the bar stay visible. */
static void neo_bar(canvas_t *canvas, int w, int h, int on, int scrub) {
    int bh = NEO_NP_BAR;
    int y = (h - bh) / 2;
    int kr = scrub ? 6 : 3;
    int bg_y = h / 2 - 8, bg_h = 16;
    if (bg_y < 0) bg_y = 0;
    if (bg_y + bg_h > h) bg_h = h - bg_y;
    unsigned raw = ui_ink_raw(1);
    const scheme_t *S = scheme();
    stock_canvas_set_fill_color(canvas, RGBA(neo_ground_rgb()));
    canvas_fill_rect(canvas, 0, bg_y, w, bg_h);
    rect_t track = { 0, y, w, bh };
    fill_box(canvas, &track, RGBA(neo_track_rgb()), bh / 2);
    if (on > 0) {
        rect_t fill = { 0, y, on < bh ? bh : on, bh };
        fill_box(canvas, &fill, RGBA(S->tones[0]), bh / 2);
    }
    int kx = on < kr ? kr : on > w - kr ? w - kr : on;
    rect_t knob = { kx - kr, h / 2 - kr, kr * 2, kr * 2 };
    fill_box(canvas, &knob, RGBA(S->tones[0]), kr);
    if (scrub) {
        rect_t inner = { kx - 3, h / 2 - 3, 6, 6 };
        fill_box(canvas, &inner, RGBA(0xffffffu), 3);
    }
    ui_ink_raw(raw);
}

void paint_scrubber(widget_t *w, canvas_t *canvas) {
    if (!w || w != st.np_slider || !P(canvas, CANVAS_LCD)) return;
    int bw = I(w, W_W), lo = widget_get_prop_int(w, "min", 0),
        n = widget_get_prop_int(w, "max", 100) - lo,
        v = clamp_step(0, n, widget_get_prop_int(w, "value", 0) - lo);
    int on = n > 0 ? bw * v / n : 0;
    neo_bar(canvas, bw, I(w, W_H), on, st.scrub);
}

void np_theme(void) {
    static const char *const radius[] = { "style:normal:round_radius", "style:pressed:round_radius",
                                          "style:over:round_radius", "style:disable:round_radius",
                                          "style:focused:round_radius" };
    widget_t *glyph = st.np_win ? widget_lookup(st.np_win, "img_playstate", 1) : (void *)0;
    for (unsigned i = 0; st.np_slider && i < sizeof radius / sizeof *radius; ++i)
        widget_set_prop_int(st.np_slider, radius[i], NEO_NP_BAR / 2);
    if (st.np_slider) widget_set_prop_int(st.np_slider, "bar_size", NEO_NP_BAR);
    if (glyph) widget_set_opacity(glyph, 0);
    if (st.np_album) widget_set_opacity(st.np_album, 255);
    np_marks_page(st.np_win);
}
