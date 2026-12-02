/* Two-tab page header strip (used by Library -> Era's Decades / Years tabs): draws Minimal's
 * dotted names or Classic/Neo's flat two-part segmented switch, handles taps and Previous/Next
 * keys, and includes the shared text_at helper. */
#include "navigation.h"

/* w's text isn't s. AWTK keeps a widget's text as UTF-32, which widget_get_prop_str(w, "text")
 * never returns, so a compare through it always differs and every set repaints. */
int text_differs(widget_t *w, const char *s) {
    char cur[512] = ""; /* stock writes nothing when it doesn't fit */
    return widget_get_text_utf8(w, cur, sizeof cur) || strcmp(cur, s);
}

#define STRIP_H 44 /* strip height when the theme puts the title in the status bar */
#define SEG_X 14   /* segmented switch horizontal inset */
#define SEG_H 30
#define RIM 0x717171
#define TAB2_X 120
#define NAME_GAP 34

static widget_t *tabs_page __attribute__((section(".scratch")));
static const char *const *tab_names __attribute__((section(".scratch")));
static void (*tab_pick)(int) __attribute__((section(".scratch")));
static unsigned tab_timer __attribute__((section(".scratch")));
static int tab_want __attribute__((section(".scratch")));
static int second_x __attribute__((section(".scratch")));

static int strip_h(void) { return theme()->page_title_h ? theme()->page_title_h : STRIP_H; }

static unsigned face_px(unsigned px) {
    return theme()->font[ROLE_TITLE] == FONT_CLASSIC_LIGHT ? (px * 27 + 10) / 20 : px;
}

/* s (UTF-8, first 40 characters) in the theme's face at px, h rows from y: from x, centred on it
 * or ending at it. A theme with capitals on Home (Minimal) takes them here too, SUDO_TRACK apart.
 */
int text_at(canvas_t *canvas, const char *s, int x, int y, int h, unsigned px, unsigned color,
            int align) {
    unsigned wide[41], n = wide_text(wide, 41, s);
    int cw[40], w = 0, caps = theme()->caps_home, fpx = (int)px;
    for (unsigned k = 0; caps && k < n; ++k)
        if (wide[k] >= 'a' && wide[k] <= 'z') wide[k] -= 32;
    if (!n) return 0;
    unsigned step = caps ? 1 : n;
    int track = caps ? SUDO_TRACK : 0;
    canvas_set_font(canvas, theme_face(wide, (int)n, &fpx), (unsigned)fpx);
    for (unsigned k = 0; k < n; k += step)
        w += cw[k] = (int)(canvas_measure_text(canvas, &wide[k], step) + 0.5f) + track;
    w -= track;
    x -= w * align / 2;
    for (unsigned k = 0; k < n; x += cw[k], k += step) {
        int r[4] = { x - 1, y, cw[k] - track + 2, h };
        draw_centred(canvas, &wide[k], step, r, px, color);
    }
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
    tab_want =
        xy[0] >=
        (theme()->painter[PAINT_SELECTION] == SEL_CARD ? (second_x ? second_x : TAB2_X) - 20 : 188);
    rearm(&tab_timer, tab_go, 0);
    return 0;
}

widget_t *store_tabs(widget_t *page, widget_t *view, const char *const *names, void (*pick)(int)) {
    tabs_page = page, tab_names = names, tab_pick = pick;
    if (!page) return 0;
    int h = strip_h();
    if (theme()->page_title_h) {
        widget_set_visible(widget_get_child(page, 0), 0, 0);
    } else {
        widget_t *list = P(view, W_PARENT);
        int y = I(list, W_Y) + h, room = widget_get_prop_int(page, "h", client_h()) - y,
            rows = I(list, W_H) < room ? I(list, W_H) : room;
        widget_move_resize(list, 0, y, 375, rows);
        widget_move_resize(view, 0, 0, 375, rows);
    }
    widget_t *strip = widget_factory_create_widget(widget_factory(), "view", page, 0, 0, 375, h);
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

static unsigned row_look(unsigned *ink, int *raw) {
    const scheme_t *S = scheme();
    int stops = theme()->painter[PAINT_SELECTION] == SEL_STOPS, card = S->flags & SCHEME_CARD;
    *raw = stops || (!neutral(S->tones[0]) && !card);
    *ink = *raw ? S->sel_text ? S->sel_text : 0xffffff : card ? 0x171717 : 0xffffff;
    return stops ? S->sel.rgb[S->sel.n / 2] : card ? S->fill : S->tones[0];
}

static void paint_strip(widget_t *w, canvas_t *canvas) {
    const theme_t *T = theme();
    int h = I(w, W_H), tab = widget_get_prop_int(w, "_tab", 0);
    canvas_set_fill_color(canvas, rgba(0, 255));
    canvas_fill_rect(canvas, 0, 0, 375, h);
    if (T->painter[PAINT_SELECTION] == SEL_CARD) {
        int x = 36;
        for (int i = 0; i < 2; ++i) {
            if (i == tab) {
                rect_t dot = { x - 14, h / 2 - 2, 5, 5 };
                fill_box(canvas, &dot, rgba(0xffffff, 255), 3);
            }
            int tw = text_at(canvas, tr(tab_names[i]), x, 0, h, 17,
                             rgba(i == tab ? 0xffffff : 0x5c5c5c, 255), LEFT);
            if (!i) x = second_x = x + tw + NAME_GAP > TAB2_X ? x + tw + NAME_GAP : TAB2_X;
        }
        return;
    }
    int classic = T->painter[PAINT_SELECTION] == SEL_STOPS, y = (h - SEG_H) / 2,
        half = (375 - 2 * SEG_X) / 2, raw;
    unsigned ink, band = row_look(&ink, &raw);
    rect_t box = { SEG_X, y, 375 - 2 * SEG_X, SEG_H },
           in = { SEG_X + 1, y + 1, box.w - 2, SEG_H - 2 },
           open = { tab ? SEG_X + half : SEG_X + 1, y + 1, half - 1 + tab * (box.w - 2 * half),
                    SEG_H - 2 };
    if (classic) {
        canvas_set_fill_color(canvas, rgba(0x2f2f2f, 255));
        canvas_fill_rect(canvas, 0, h - 1, 375, 1);
    }
    ui_ink_raw(!classic && raw);
    fill_box(canvas, &box, rgba(classic ? RIM : band, 255), 7);
    ui_ink_raw(0);
    fill_box(canvas, &in, rgba(0, 255), 6);
    ui_ink_raw(raw);
    fill_box(canvas, &open, rgba(band, 255), 6);
    canvas_set_fill_color(canvas, rgba(band, 255));
    canvas_fill_rect(canvas, tab ? open.x : open.x + open.w - 8, open.y, 8, open.h);
    ui_ink_raw(0);
    for (int i = 0; i < 2; ++i) {
        int cx = SEG_X + half * i + half / 2;
        unsigned c = i == tab ? ink : classic ? 0xffffff : band;
        ui_ink_raw((i == tab || !classic) && raw);
        rect_t r = { cx - half / 2, y, half, SEG_H };
        caption(canvas, tr(tab_names[i]), r.x, r.y, r.w, r.h, face_px(classic ? 17 : 16),
                rgba(c, 255));
        ui_ink_raw(0);
    }
}

void store_paint(widget_t *w, canvas_t *canvas) {
    if (!tabs_page || !P(canvas, CANVAS_LCD)) return;
    if (I(w, W_H) != strip_h()) return;
    unsigned fill = (unsigned)I(P(canvas, CANVAS_LCD), LCD_FILL_COLOR);
    if (widget_get_prop_int(w, "_tab", -1) >= 0) paint_strip(w, canvas);
    stock_canvas_set_fill_color(canvas, fill);
}
