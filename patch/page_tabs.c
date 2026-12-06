/* Two-tab page header strip (used by Library -> Era's Decades / Years tabs): draws Neo's flat
 * two-part segmented switch, handles taps and Previous/Next keys, and provides text_at. */
#include "navigation.h"

/* w's text isn't s. AWTK keeps a widget's text as UTF-32, which widget_get_prop_str(w, "text")
 * never returns, so a compare through it always differs and every set repaints. */
int text_differs(widget_t *w, const char *s) {
    char cur[512] = ""; /* stock writes nothing when it doesn't fit */
    return widget_get_text_utf8(w, cur, sizeof cur) || strcmp(cur, s);
}

#define STRIP_H 44 /* strip height under the status bar */
#define SEG_X 14   /* segmented switch horizontal inset */
#define SEG_H 30

static widget_t *tabs_page __attribute__((section(".scratch")));
static const char *const *tab_names __attribute__((section(".scratch")));
static void (*tab_pick)(int) __attribute__((section(".scratch")));
static unsigned tab_timer __attribute__((section(".scratch")));
static int tab_want __attribute__((section(".scratch")));

static unsigned face_px(unsigned px) { return (px * 27 + 10) / 20; }

/* s (UTF-8, first 40 characters) in Neo's face at px, h rows from y: from x, centred on it, or
 * ending at it. Returns its width. */
int text_at(canvas_t *canvas, const char *s, int x, int y, int h, unsigned px, unsigned color,
            int align) {
    unsigned wide[41], n = wide_text(wide, 41, s);
    int fpx = (int)px;
    if (!n) return 0;
    canvas_set_font(canvas, theme_face(wide, (int)n, &fpx), (unsigned)fpx);
    int w = (int)(canvas_measure_text(canvas, wide, n) + 0.5f);
    x -= w * align / 2;
    int r[4] = { x - 1, y, w + 2, h };
    draw_centred(canvas, wide, n, r, px, color);
    return w;
}

static int tab_go(const void *unused) {
    tab_timer = 0;
    if (tab_pick) tab_pick(tab_want);
    return 0;
}

static int tab_touch(void *ctx, event_t *event) {
    int xy[2] = { I(event, EVENT_X), I(event, EVENT_Y) };
    widget_to_local(ctx, xy);
    tab_want = xy[0] >= 188;
    rearm(&tab_timer, tab_go, 0);
    return 0;
}

widget_t *store_tabs(widget_t *page, widget_t *view, const char *const *names, void (*pick)(int)) {
    tabs_page = page, tab_names = names, tab_pick = pick;
    if (!page) return 0;
    widget_t *list = P(view, W_PARENT);
    int y = I(list, W_Y) + STRIP_H, room = widget_get_prop_int(page, "h", client_h()) - y,
        rows = I(list, W_H) < room ? I(list, W_H) : room;
    widget_move_resize(list, 0, y, 375, rows);
    widget_move_resize(view, 0, 0, 375, rows);
    widget_t *strip =
        widget_factory_create_widget(widget_factory(), "view", page, 0, 0, 375, STRIP_H);
    widget_set_prop_int(strip, "_tab", 0);
    widget_on(strip, EVT_POINTER_DOWN, tab_touch, strip);
    return strip;
}

int store_tabs_key(widget_t *top, unsigned key) {
    if (!tabs_page || top != tabs_page || (key != KEY_BACK_BTN && key != KEY_FWD_BTN)) return 0;
    tab_pick(key == KEY_FWD_BTN);
    return 1;
}

void store_tabs_set(widget_t *strip, int tab, const int *updates) {
    (void)updates;
    if (!strip) return;
    widget_set_prop_int(strip, "_tab", tab);
    widget_invalidate_force(strip, 0);
}

static void paint_strip(widget_t *w, canvas_t *canvas) {
    int h = I(w, W_H), tab = widget_get_prop_int(w, "_tab", 0);
    int y = (h - SEG_H) / 2, half = (375 - 2 * SEG_X) / 2;
    unsigned band = neo_accent_rgb(), ink = 0xffffff;
    rect_t box = { SEG_X, y, 375 - 2 * SEG_X, SEG_H },
           in = { SEG_X + 1, y + 1, box.w - 2, SEG_H - 2 },
           open = { tab ? SEG_X + half : SEG_X + 1, y + 1, half - 1 + tab * (box.w - 2 * half),
                    SEG_H - 2 };
    canvas_set_fill_color(canvas, rgba(0, 255));
    canvas_fill_rect(canvas, 0, 0, 375, h);
    ui_ink_raw(1);
    fill_box(canvas, &box, rgba(band, 255), 7);
    ui_ink_raw(0);
    fill_box(canvas, &in, rgba(0, 255), 6);
    ui_ink_raw(1);
    fill_box(canvas, &open, rgba(band, 255), 6);
    canvas_set_fill_color(canvas, rgba(band, 255));
    canvas_fill_rect(canvas, tab ? open.x : open.x + open.w - 8, open.y, 8, open.h);
    ui_ink_raw(0);
    for (int i = 0; i < 2; ++i) {
        int cx = SEG_X + half * i + half / 2;
        unsigned c = i == tab ? ink : band;
        ui_ink_raw(1);
        rect_t r = { cx - half / 2, y, half, SEG_H };
        caption(canvas, tr(tab_names[i]), r.x, r.y, r.w, r.h, face_px(16), rgba(c, 255));
        ui_ink_raw(0);
    }
}

void store_paint(widget_t *w, canvas_t *canvas) {
    if (!tabs_page || !P(canvas, CANVAS_LCD)) return;
    if (I(w, W_H) != STRIP_H) return;
    unsigned fill = (unsigned)I(P(canvas, CANVAS_LCD), LCD_FILL_COLOR);
    if (widget_get_prop_int(w, "_tab", -1) >= 0) paint_strip(w, canvas);
    stock_canvas_set_fill_color(canvas, fill);
}
