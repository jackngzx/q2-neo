/* RockWheel Now Playing Centre-button mode cycling & inline overlays:
 * Single-press Centre cycles: NORMAL (Volume) -> SCRUB -> SPEED (podcasts/audiobooks)
 *   -> BIGCOVER -> LYRICS (if .lrc exists) -> NORMAL.
 * Double-press Centre turns screen off (screen_off()).
 * 5-second inactivity timeout commits SCRUB / SPEED and returns to NORMAL.
 * Return exits any sub-mode back to NORMAL before leaving Now Playing. */
#include "navigation.h"

#define NP_MODE_TIMEOUT_MS 5000

static struct {
    int mode;         /* NP_MODE_* */
    int speed_val;    /* 0..3 (1.0x, 1.25x, 1.5x, 2.0x) while in NP_MODE_SPEED */
    unsigned timer;   /* 5s inactivity timeout */
    unsigned press_t; /* pending single-press timer */
    unsigned press_at;
} nm __attribute__((section(".scratch")));

static const char *const speed_labels[4] = { "1.0x", "1.25x", "1.5x", "2.0x" };

int np_mode_current(void) { return nm.mode; }

/* True when current track is a podcast or audiobook (eligible for Speed mode). */
static int np_is_spoken(void) {
    if (st.rs_spoken) return 1;
    int sec = neo_section();
    return sec == 1 || sec == 2; /* NEO_SEC_PODCASTS or NEO_SEC_AUDIOBOOKS */
}

/* True when mode m is available for the current playing track. */
int np_mode_available(int m) {
    if (m == NP_MODE_NORMAL || m == NP_MODE_SCRUB || m == NP_MODE_SPEED || m == NP_MODE_BIGCOVER)
        return 1;
    if (m == NP_MODE_LYRICS) return np_lyrics_available();
    return 0;
}

static void mode_leave(int old) {
    stop_timer(&nm.timer);
    if (old == NP_MODE_SCRUB) {
        np_scrub_exit();
    } else if (old == NP_MODE_LYRICS && st.np_full) {
        np_full(0);
    } else if (old == NP_MODE_BIGCOVER) {
        widget_t *wm = window_manager();
        widget_t *top = wm ? window_manager_get_top_window(wm) : (void *)0;
        if (top && !tk_strcmp(widget_get_prop_str(top, "name", ""), "bigcover_page"))
            window_close(top);
    }
}

static int mode_timeout(const void *info) {
    nm.timer = 0;
    if (nm.mode == NP_MODE_SCRUB || nm.mode == NP_MODE_SPEED) np_mode_set(NP_MODE_NORMAL);
    return 0;
}

/* Called by scrub_end() / np_full(0) when a sub-mode ends externally (timer expiry, tap/swipe). */
void np_mode_sync_leave(int mode) {
    if (nm.mode == mode) {
        nm.mode = NP_MODE_NORMAL;
        stop_timer(&nm.timer);
    }
}

void np_mode_set(int next) {
    if (next == nm.mode) return;
    int old = nm.mode;
    nm.mode = next;
    mode_leave(old);
    if (next == NP_MODE_SCRUB) {
        np_scrub_enter();
        rearm(&nm.timer, mode_timeout, SCRUB_MS);
    } else if (next == NP_MODE_SPEED) {
        nm.speed_val = (int)g_playspeed_mode & 3;
        rearm(&nm.timer, mode_timeout, np_is_spoken() ? NP_MODE_TIMEOUT_MS : 2500);
    } else if (next == NP_MODE_BIGCOVER) {
        navigator_to("bigcover_page");
    } else if (next == NP_MODE_LYRICS) {
        if (st.np_slide) widget_set_prop_int(st.np_slide, "value", 1);
        np_full(1);
    }
    if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
}

void np_mode_next(void) {
    int m = nm.mode;
    for (int k = 0; k < NP_MODE_N; ++k) {
        m = (m + 1) % NP_MODE_N;
        if (np_mode_available(m)) {
            np_mode_set(m);
            return;
        }
    }
    np_mode_set(NP_MODE_NORMAL);
}

void np_mode_reset(void) {
    stop_timer(&nm.press_t);
    if (nm.mode != NP_MODE_NORMAL) {
        int old = nm.mode;
        nm.mode = NP_MODE_NORMAL;
        mode_leave(old);
    }
    stop_timer(&nm.timer);
}

static int np_mode_single_cb(const void *info) {
    nm.press_t = 0;
    widget_t *wm = window_manager();
    widget_t *top = wm ? window_manager_get_top_window(wm) : (void *)0;
    if (!g_backlight_status || !usable() || pointer_down() || !top ||
        window_manager_is_animating(wm))
        return 0;
    int is_bc = !tk_strcmp(widget_get_prop_str(top, "name", ""), "bigcover_page");
    if (!hold_is_np(top) && !(is_bc && nm.mode == NP_MODE_BIGCOVER)) return 0;
    np_mode_next();
    return 0;
}

/* Handle Centre / Wheel / Return on Now Playing (or bigcover_page in BIGCOVER mode).
 * Returns STOP when handled, 0 to let existing navigation.c / stock handle it. */
int np_mode_key(widget_t *top, unsigned key) {
    if (!top || !neo_theme()) return 0;
    int is_bc = !tk_strcmp(widget_get_prop_str(top, "name", ""), "bigcover_page");
    if (!hold_is_np(top) && !(is_bc && nm.mode == NP_MODE_BIGCOVER)) return 0;

    if (key == KEY_RETURN) {
        stop_timer(&nm.press_t);
        if (nm.mode != NP_MODE_NORMAL) {
            np_mode_set(NP_MODE_NORMAL);
            return STOP;
        }
        return 0;
    }

    if (key == KEY_CENTER) {
        /* Single press cycles mode after DOUBLE_CLICK_MS; double press turns screen off. */
        int press = center_press(&nm.press_t, &nm.press_at, np_mode_single_cb, 0);
        if (press == 2) {
            np_mode_reset();
            screen_off();
            return STOP;
        }
        return press ? STOP : 0;
    }

    if (key == KEY_NEXT || key == KEY_PREV) {
        int dir = key == KEY_NEXT ? 1 : -1;
        if (nm.mode == NP_MODE_SPEED) {
            if (!np_is_spoken()) return STOP;
            int nv = nm.speed_val + dir;
            if (nv < 0) nv = 0;
            if (nv > 3) nv = 3;
            if (nv != nm.speed_val) {
                nm.speed_val = nv;
                ringnav_speed(nv);
                if (st.np_win) widget_invalidate_force(st.np_win, (void *)0);
            }
            rearm(&nm.timer, mode_timeout, NP_MODE_TIMEOUT_MS);
            return STOP;
        }
        if (nm.mode == NP_MODE_SCRUB) {
            rearm(&nm.timer, mode_timeout, SCRUB_MS);
            return 0; /* np_key's scrub ramp handles wheel seek */
        }
    }
    return 0;
}

/* Paint inline Speed bar over the Now Playing progress-bar area when active. */
void np_modes_paint(widget_t *w, canvas_t *canvas) {
    if (!w || w != st.np_win || !canvas || !P(canvas, CANVAS_LCD)) return;
    if (nm.mode != NP_MODE_SPEED) return;
    if (!st.np_slider) return;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    const scheme_t *S = scheme();
    unsigned ground = neo_theme() ? neo_ground_rgb() : (ipod_light() ? S->paper : 0x000000u);
    unsigned acc = S->tones[0];

    int sy = I(st.np_slider, W_Y), sh = I(st.np_slider, W_H);
    int ey = st.np_elapsed ? I(st.np_elapsed, W_Y) + I(st.np_elapsed, W_H) : sy + sh + 18;
    int ww = I(w, W_W), area_h = ey - sy + 4;
    if (area_h < 34) area_h = 34;
    stock_canvas_set_fill_color(canvas, RGBA(ground));
    canvas_fill_rect(canvas, 0, sy - 2, ww, area_h);

    if (!np_is_spoken()) {
        unsigned ws[64];
        unsigned len = wide_text(ws, 64, tr("Playback Speed: Podcasts & Audiobooks only"));
        canvas_set_font(canvas, neo_theme() ? "classic-light" : "bold", neo_theme() ? 16 : 14);
        int tw = (int)canvas_measure_text(canvas, ws, len);
        int pw = tw + 24;
        if (pw > ww - 16) pw = ww - 16;
        rect_t pill = { (ww - pw) / 2, sy + (area_h - 26) / 2, pw, 26 };
        fill_box(canvas, &pill, RGBA(neo_theme() ? neo_track_rgb() : 0x333333u), 13);
        stock_canvas_set_text_color(canvas, RGBA(S->ink));
        canvas_draw_text(canvas, ws, len, pill.x + (pill.w - tw) / 2, pill.y + 5);
    } else {
        int pw = 64, gap = 10, total = 4 * pw + 3 * gap;
        int sx = (ww - total) / 2, py = sy + (area_h - 26) / 2;
        static int cached_neo __attribute__((section(".scratch")));
        static short cached_tw[4] __attribute__((section(".scratch")));
        int is_neo = neo_theme();
        canvas_set_font(canvas, is_neo ? "classic-light" : "bold", is_neo ? 18 : 15);
        if (cached_neo != is_neo + 1) {
            for (int j = 0; j < 4; ++j) {
                unsigned wj[12];
                unsigned lj = wide_text(wj, 12, speed_labels[j]);
                cached_tw[j] = (short)canvas_measure_text(canvas, wj, lj);
            }
            cached_neo = is_neo + 1;
        }
        for (int i = 0; i < 4; ++i) {
            rect_t pill = { sx + i * (pw + gap), py, pw, 26 };
            int on = i == nm.speed_val;
            fill_box(canvas, &pill, RGBA(on ? acc : (is_neo ? neo_track_rgb() : 0x333333u)), 13);
            unsigned ws[12];
            unsigned len = wide_text(ws, 12, speed_labels[i]);
            int tw = cached_tw[i];
            stock_canvas_set_text_color(canvas, RGBA(on ? 0xffffffu : S->ink));
            canvas_draw_text(canvas, ws, len, pill.x + (pill.w - tw) / 2, pill.y + 5);
        }
    }

    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, fill);
    stock_canvas_set_text_color(canvas, text);
}
