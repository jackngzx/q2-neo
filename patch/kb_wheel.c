/* Wheel navigation for the 4-row QWERTY keyboard (kb_default_t9):
 * - Works on every text input across Neo, Classic Light, and Minimal themes.
 * - Starts in touch-idle mode (preserving double-Centre screen-off and clean touch visuals).
 * - Turning the wheel activates focus (CW -> first key 'q', CCW -> last key 'Done') and steps
 *   continuously across all 4 rows with seamless wrap-around.
 * - Centre clicks the focused key immediately (zero double-click delay, clearing KEY_LOCKOUT).
 * - << (KEY_BACK_BTN) clicks Backspace and >> (KEY_FWD_BTN) clicks Done/Search while open.
 * - Any touch press dismisses the wheel focus highlight cleanly. */
#include "navigation.h"

#define KBW_MAX_KEYS 64

static struct {
    widget_t *win;     /* open kb_default_t9 window, 0 when closed */
    widget_t *page;    /* active panel page at last step */
    int active;        /* 1 while wheel focus ring is active */
    int idx;           /* flat key index within the active page */
    widget_t *focused; /* cached focused key button */
} kbw __attribute__((section(".scratch")));

/* Pure continuous wrap-around step across n keys. */
int kbw_step_index(int cur, int n, int dir) {
    if (n <= 0) return 0;
    int next = cur + (dir >= 0 ? 1 : -1);
    if (next < 0) return n - 1;
    if (next >= n) return 0;
    return next;
}

static void kbw_walk(widget_t *w, widget_t **out, int *n, int cap, int depth) {
    if (!w || depth > 5 || *n >= cap) return;
    if (!widget_get_visible(w) || !widget_get_prop_bool(w, "enable", 1)) return;
    if (!tk_strcmp(widget_get_type(w), "button")) {
        out[(*n)++] = w;
        return;
    }
    unsigned count = widget_count_children(w);
    for (unsigned i = 0; i < count && *n < cap; ++i)
        kbw_walk(widget_get_child(w, i), out, n, cap, depth + 1);
}

static int kbw_collect(widget_t **out, int cap, widget_t **out_page) {
    if (out_page) *out_page = (void *)0;
    if (!kbw.win || cap <= 0) return 0;
    widget_t *panel = widget_lookup(kbw.win, "panel", 1);
    if (!panel) return 0;
    unsigned pc = widget_count_children(panel);
    if (!pc) return 0;
    int act = widget_get_prop_int(panel, "active", 0);
    if (act < 0 || (unsigned)act >= pc) act = 0;
    widget_t *page = widget_get_child(panel, (unsigned)act);
    if (!page) return 0;
    if (out_page) *out_page = page;
    int n = 0;
    /* Include visible pinyin candidate buttons when the Chinese page is active. */
    if (!tk_strcmp(widget_get_prop_str(page, "name", ""), "chinese")) {
        widget_t *cand = widget_lookup(kbw.win, "candidates", 1);
        if (cand && widget_get_visible(cand)) kbw_walk(cand, out, &n, cap, 0);
    }
    kbw_walk(page, out, &n, cap, 0);
    return n;
}

static int kbw_gone(void *win, event_t *event) {
    if (win != kbw.win) return 0;
    kbw.win = (void *)0;
    kbw.page = (void *)0;
    kbw.active = 0;
    kbw.idx = 0;
    kbw.focused = (void *)0;
    return 0;
}

void kb_wheel_open(widget_t *win) {
    if (!win || tk_strcmp(widget_get_prop_str(win, "name", ""), "kb_default_t9")) return;
    kbw.win = win;
    kbw.page = (void *)0;
    kbw.active = 0;
    kbw.idx = 0;
    kbw.focused = (void *)0;
    widget_on(win, EVT_DESTROY, kbw_gone, win);
}

int kb_wheel_is_focused(widget_t *w) { return kbw.active && kbw.win && w && w == kbw.focused; }

void kb_wheel_touch(void) {
    if (!kbw.active) return;
    widget_t *old = kbw.focused;
    kbw.active = 0;
    kbw.focused = (void *)0;
    if (old) widget_invalidate_force(old, (void *)0);
}

static widget_t *kbw_find_key(widget_t **keys, int n, const char *name) {
    for (int i = 0; i < n; ++i)
        if (!tk_strcmp(widget_get_prop_str(keys[i], "name", ""), name)) return keys[i];
    return (void *)0;
}

/* Silence stock's keydown click on wheel turns and claim << / >> over a populated keyboard. */
int kb_wheel_keydown(widget_t *top, unsigned key) {
    if ((key != KEY_PREV && key != KEY_NEXT && key != KEY_BACK_BTN && key != KEY_FWD_BTN) ||
        !kbw.win || top != kbw.win)
        return 0;
    widget_t *keys[KBW_MAX_KEYS];
    return kbw_collect(keys, KBW_MAX_KEYS, (void *)0) > 0;
}

int kb_wheel_key(widget_t *top, unsigned key, int owned) {
    if (!kbw.win || top != kbw.win) return 0;
    if (key != KEY_PREV && key != KEY_NEXT && key != KEY_CENTER && key != KEY_BACK_BTN &&
        key != KEY_FWD_BTN)
        return 0;
    widget_t *keys[KBW_MAX_KEYS];
    widget_t *page = (void *)0;
    int n = kbw_collect(keys, KBW_MAX_KEYS, &page);
    if (n <= 0) return 0;

    if (key == KEY_BACK_BTN || key == KEY_FWD_BTN) {
        widget_t *btn = kbw_find_key(keys, n, key == KEY_BACK_BTN ? "key:backspace" : "action");
        if (!btn) return 0;
        *(volatile unsigned char *)KEY_LOCKOUT = 0;
        unsigned ev[12];
        stock_dispatch_trampoline(btn, pointer_event_init(ev, EVT_CLICK, btn, 0, 0));
        if (owned) buzzeer_switch(1);
        return 1;
    }

    if (key == KEY_PREV || key == KEY_NEXT) {
        int dir = key == KEY_NEXT ? 1 : -1;
        widget_t *old = kbw.active ? kbw.focused : (void *)0;
        if (!kbw.active) {
            kbw.active = 1;
            kbw.idx = dir > 0 ? 0 : n - 1;
        } else {
            if (page != kbw.page || kbw.idx < 0 || kbw.idx >= n) {
                if (kbw.idx < 0) kbw.idx = 0;
                if (kbw.idx >= n) kbw.idx = n - 1;
            }
            kbw.idx = kbw_step_index(kbw.idx, n, dir);
        }
        kbw.page = page;
        kbw.focused = keys[kbw.idx];
        if (old && old != kbw.focused) widget_invalidate_force(old, (void *)0);
        widget_invalidate_force(kbw.focused, (void *)0);
        if (owned) buzzeer_switch(1);
        return 1;
    }

    /* KEY_CENTER: only handle when wheel focus is active (touch-idle keeps double-Centre off). */
    if (!kbw.active) return 0;
    if (kbw.idx < 0) kbw.idx = 0;
    if (kbw.idx >= n) kbw.idx = n - 1;
    widget_t *btn = keys[kbw.idx];
    *(volatile unsigned char *)KEY_LOCKOUT = 0; /* no 800 ms wheel lockout after typing a key */
    unsigned ev[12];
    stock_dispatch_trampoline(btn, pointer_event_init(ev, EVT_CLICK, btn, 0, 0));
    /* If the keyboard stayed open (letter, backspace, space, or page switch), re-sync focus. */
    if (kbw.win) {
        widget_t *page2 = (void *)0;
        int n2 = kbw_collect(keys, KBW_MAX_KEYS, &page2);
        if (n2 > 0) {
            if (kbw.idx >= n2) kbw.idx = n2 - 1;
            kbw.page = page2;
            kbw.focused = keys[kbw.idx];
            if (page2 != page)
                widget_invalidate_force(kbw.win, (void *)0);
            else
                widget_invalidate_force(kbw.focused, (void *)0);
        } else {
            kbw.active = 0;
            kbw.focused = (void *)0;
        }
    }
    return 1;
}

/* Minimal-theme focus ring for stock-painted keyboard buttons (Neo and Classic draw their own). */
void kb_wheel_paint(widget_t *w, canvas_t *canvas) {
    if (!kb_wheel_is_focused(w) || kb_key(w) || !canvas || !P(canvas, CANVAS_LCD)) return;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    int kw = I(w, W_W), kh = I(w, W_H);
    if (kw > 4 && kh > 4) {
        unsigned col = RGBA(scheme()->tones[0]);
        int rad = setting(SETTING_ROUNDED) ? 6 : 0;
        rect_t r0 = { -1, -1, kw + 2, kh + 2 };
        rect_t r1 = { 0, 0, kw, kh };
        round_ring(canvas, &r0, rad ? 7 : 0, col);
        round_ring(canvas, &r1, rad, col);
    }
    stock_canvas_set_fill_color(canvas, saved_fill);
}
