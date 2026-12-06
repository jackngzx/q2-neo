/* Neo's flat UI shared painters and pages: colours, flat bars, confirm prompts, hold/flip cards,
 * keyboard hook, status bar repaint, search init hook, slider pages, and message screens. */
#include "navigation.h"

/* Final colours, [0] dark, [1] light: a control at rest, the ink, a quiet line */
const unsigned flat_rest[2] = { 0x2c2c2e, 0xe9e9ec }, flat_ink[2] = { 0xffffff, 0x1c1c1e },
               flat_quiet[2] = { 0x98989d, 0x6e6e73 };

/* Active page ground (0xRRGGBB). */
unsigned flat_page(void) { return neo_ground_rgb(); }

/* Active lit control fill (0xRRGGBB). */
unsigned flat_on(void) { return neo_accent_rgb(); }

/* Flat headings and labels face. */
const char *flat_face(void) { return "classic-light"; }

/* A round box in a final colour: stock's, one call. Light Mode's ink is held off it. */
void flat_box(canvas_t *canvas, rect_t *r, unsigned rgba, unsigned radius) {
    unsigned raw = ui_ink_raw(1);
    fill_box(canvas, r, rgba, radius);
    ui_ink_raw(raw);
}

/* A 36 px bar, flat: r at rest, its first part px in flat_on() (none at 0, never less than its own
 * round end), and optional marks in its ends (BAR_SUNS, BAR_SPEAKERS, or BAR_PLAIN). */
void flat_bar(widget_t *w, canvas_t *canvas, const rect_t *r, int part, unsigned rest, int marks) {
    static const struct {
        const char *near, *far;
        signed char nx, ny, fx, fy;
    } mark[] = { [BAR_SUNS] = { "drop_dim", "drop_bright", 6, 6, 33, 3 },
                 [BAR_SPEAKERS] = { "spk_quiet", "spk_loud", 12, 11, 34, 11 } };
    unsigned on = flat_on();
    const char *dark = bright_tone(on) ? "_l" : "";
    rect_t f = { r->x, r->y, part < r->h ? r->h : part, r->h };
    char name[32];
    round_fill(canvas, r, rest, 18);
    if (part > 0) round_fill(canvas, &f, on, 18);
    if (marks != BAR_SUNS && marks != BAR_SPEAKERS) return;
    int reached = part > r->w - r->h / 2;
    tk_snprintf(name, sizeof name, FLAT_ART "%s%s", mark[marks].near, dark);
    paint_art(w, canvas, name, r->x + mark[marks].nx, r->y + mark[marks].ny);
    tk_snprintf(name, sizeof name, FLAT_ART "%s%s", mark[marks].far,
                reached        ? dark
                : ipod_light() ? "_ql"
                               : "_qd");
    paint_art(w, canvas, name, r->x + r->w - mark[marks].fx, r->y + mark[marks].fy);
}

/* A page's label on the half's paper: slider_label's box and face, its ink the dark half's
 * 0xRRGGBB, no longer final, so Light Mode's style hook turns it with the page. */
void page_label(widget_t *w, int x, int y, int ww, int h, int px, const char *face, unsigned rgb) {
    slider_label(w, x, y, ww, h, px, face);
    widget_set_prop_int(w, "_final_n", 0);
    widget_set_prop_int(w, "style:normal:text_color", (int)(0xff000000u | (RGBA(rgb) & 0xffffffu)));
}

/* The status bar itself, in the paint of a window w that covers it (full-screen dialog or page). */
void paint_bar(widget_t *w, canvas_t *canvas) {
    widget_t *bar = *(void *const *)system_bar;
    if (bar) widget_paint(bar, canvas);
    st.paint_w = w; /* the bar's last child otherwise */
}

/* Flat confirm prompts: Form A's paper, or Form B's dark tray, then each cell at rest. */
#define CONFIRM_TRAY_REST 0x48484a
void confirm_track_flat(widget_t *w, canvas_t *canvas, int form) {
    void *lcd = P(canvas, CANVAS_LCD);
    widget_t *cell[2] = { widget_lookup(w, "img_cancel", 0), widget_lookup(w, "img_enter", 0) };
    if (!lcd || !cell[0] || !cell[1]) return;
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    int light = ipod_light();
    unsigned grey = form == FORM_TRAY ? CONFIRM_TRAY_REST : flat_rest[light];
    if (form == FORM_TRAY) {
        rect_t tray = { 38, 248, 299, 56 };
        flat_box(canvas, &tray, TOAST_RGBA, 12);
    } else {
        bar_rect(canvas, RGBA(flat_page()), 0, BAR_ROWS, 375, 320 - BAR_ROWS);
        paint_bar(w, canvas); /* over Quick Settings nothing else draws it */
    }
    for (int k = 0; k < 2; ++k) {
        rect_t r = { I(cell[k], W_X), I(cell[k], W_Y), I(cell[k], W_W), I(cell[k], W_H) };
        round_fill(canvas, &r, grey, 18);
    }
    stock_canvas_set_fill_color(canvas, fill);
}

void confirm_lit(canvas_t *canvas, const rect_t *c) {
    unsigned on = flat_on();
    round_fill(canvas, c, on, 18);
}

void confirm_labels_flat(widget_t *w, canvas_t *canvas, int form) {
    widget_t *cell[2] = { widget_lookup(w, "img_cancel", 0), widget_lookup(w, "img_enter", 0) };
    int light = ipod_light(), lit = st.sel_w == w ? st.sel_row : -1;
    if (!cell[0] || !cell[1]) return;
    unsigned over = bright_tone(flat_on()) ? flat_ink[1] : 0xffffff,
             plain = form == FORM_TRAY ? 0xffffff : flat_ink[light];
    unsigned raw = ui_ink_raw(1);
    for (int k = 0; k < 2; ++k) {
        const unsigned *s = widget_get_text(cell[k]);
        rect_t r = { I(cell[k], W_X), I(cell[k], W_Y), I(cell[k], W_W), I(cell[k], W_H) };
        draw_centred(canvas, s, wide_len(s), &r, CONFIRM_FLAT_PX, RGBA(k == lit ? over : plain));
    }
    ui_ink_raw(raw);
}

/* Hold menu card, flat: its header and rows on the half's paper, then HOLD_FOOT of paper. */
void hold_card_flat(canvas_t *canvas, const rect_t *card, int head, int over) {
    unsigned line = ipod_light() ? 0xd1d1d6 : 0x38383a, paper = flat_page();
    if (over) {
        rect_t ring = { card->x - 1, card->y - 1, card->w + 2, card->h + 2 };
        round_ring(canvas, &ring, 11, 0xff000000u | line);
        return;
    }
    round_fill(canvas, card, paper, 10);
    bar_rect(canvas, RGBA(line), card->x, card->y + head - 1, card->w, 1);
}

/* Neo Cover Flow's flipped track card: neutral dark/light card over Cover Flow's ground. */
void neo_card_flat(canvas_t *canvas, const rect_t *card, int head, int over) {
    int light = ipod_light(), rnd = setting(SETTING_ROUNDED);
    unsigned line = light ? 0xd1d1d6u : 0x3a393au, paper = light ? 0xffffffu : 0x191819u;
    unsigned raw = ui_ink_raw(1);
    if (over) {
        rect_t ring = { card->x - 1, card->y - 1, card->w + 2, card->h + 2 };
        if (rnd)
            round_ring(canvas, &ring, 11, 0xff000000u | line);
        else {
            bar_rect(canvas, RGBA(line), ring.x, ring.y, ring.w, 1);
            bar_rect(canvas, RGBA(line), ring.x, ring.y + ring.h - 1, ring.w, 1);
            bar_rect(canvas, RGBA(line), ring.x, ring.y, 1, ring.h);
            bar_rect(canvas, RGBA(line), ring.x + ring.w - 1, ring.y, 1, ring.h);
        }
    } else {
        if (rnd)
            round_fill(canvas, card, paper, 10);
        else
            bar_rect(canvas, RGBA(paper), card->x, card->y, card->w, card->h);
        bar_rect(canvas, RGBA(line), card->x, card->y + head - 1, card->w, 1);
    }
    ui_ink_raw(raw);
}

/* Keyboard (kb_default_t9): tracks the open keyboard window so neo_paint_kb_key() paints its keys.
 */
int kb_key(widget_t *w) {
    if (!st.kb_win || !w) return 0;
    for (int i = 0; i < 4 && w; ++i) w = P(w, W_PARENT);
    return w == st.kb_win;
}
static int kb_gone(void *win, event_t *event) {
    if (win == st.kb_win) st.kb_win = (void *)0;
    return 0;
}
void kb_open(widget_t *win) {
    static const char *const state[] = { "normal", "disable", "focused" };
    char key[STYLE_KEY];
    widget_t *cand = widget_lookup(win, "candidates", 1);
    for (unsigned i = 0; cand && i < sizeof state / sizeof *state; ++i)
        widget_set_prop_int(cand, style_key(key, state[i], "bg_color"), 0);
    st.kb_win = win;
    widget_on(win, EVT_DESTROY, kb_gone, win);
}

/* Stock search_dialog init hook: attaches the Rotary Search toggle and Neo header layout. */
extern int stock_search_init_trampoline(widget_t *win, void *ctx);
int ringnav_search_init(widget_t *win, void *ctx) {
    int result = stock_search_init_trampoline(win, ctx);
    rotary_search_attach_qwerty(win);
    return result;
}

/* Flat slider pages (Backlight, Max Volume, Balance, Boot/Default Volume, Crossfade, Night Shift).
 */
static void slider_switch_flat(canvas_t *canvas, widget_t *sw) {
    unsigned off[32], on[32];
    wide_text(off, 32, tr("Off"));
    wide_text(on, 32, tr("On"));
    int light = ipod_light();
    unsigned lit = flat_on(), ink = 0xff000000u | flat_ink[light];
    unsigned over = bright_tone(lit) ? 0xff000000u | flat_ink[1] : 0xffffffffu;
    rect_t track = { 128, 32, 120, 36 }, left = { 128, 32, 60, 36 }, right = { 188, 32, 60, 36 };
    const char *image = widget_get_prop_str(sw, "image", "");
    /* stock's two names, switch_on and switch_off, first differ at [8] */
    int held = image[0] && image[8] == 'n';
    round_fill(canvas, &track, flat_rest[light], 18);
    round_fill(canvas, held ? &right : &left, lit, 18);
    final_text(canvas, flat_face(), off, &left, 19, held ? ink : over);
    final_text(canvas, flat_face(), on, &right, 19, held ? over : ink);
}

void slider_paint(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    widget_t *sw = st.slider_sw;
    if (!lcd) return;
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    int px;
    widget_t *number = widget_lookup(w, "label_balance", 1);
    if (number && number_face(number, &px) != st.number_face) slider_number(number);
    if (!sw && st.slider_kind == SLIDER_BOOT)
        sw = st.slider_sw = widget_lookup(w, "img_bootswitch", 1);
    bar_rect(canvas, RGBA(flat_page()), 0, 0, 375, 294);
    if (sw && widget_get_visible(sw)) slider_switch_flat(canvas, sw);
    stock_canvas_set_fill_color(canvas, fill);
}

void slider_scrub(widget_t *w, canvas_t *canvas) {
    if (!w || w != st.slider_w || !P(canvas, CANVAS_LCD)) return;
    unsigned fill = (unsigned)I(P(canvas, CANVAS_LCD), LCD_FILL_COLOR);
    int kind = st.slider_kind, ww = I(w, W_W);
    int marks = kind == SLIDER_LIGHT ? BAR_SUNS
                : kind == SLIDER_MAX || (kind == SLIDER_BOOT && !xfade_page(st.slider_win))
                    ? BAR_SPEAKERS
                    : BAR_PLAIN;
    rect_t r = { 0, 17, ww, 36 };
    flat_bar(w, canvas, &r, 36 + slider_part(w, ww - 36), flat_rest[ipod_light()], marks);
    stock_canvas_set_fill_color(canvas, fill);
}

/* Flat message screens (Update Library progress dialog and USB Storage connected page). */
static struct {
    widget_t *msg_src, *msg_line, *msg_btn;
    int msg_total;
    volatile int msg_counting;
    short msg_part;
    unsigned msg_timer;
    char msg_seen[128];
} msg_st __attribute__((section(".scratch")));

#define MSG_FLAT_X 88
#define MSG_FLAT_Y 222
#define MSG_FLAT_W 200
#define MSG_FLAT_H 4
#define MSG_HEAD_H 32
#define MSG_FLAT_HEAD_PX 27
#define MSG_FLAT_LINE_PX 17
#define MSG_FLAT_LINE_H 22
#define MSG_FLAT_BTN_PX 21

static int msg_gone(void *win, event_t *event) {
    if (win == st.usb_win) st.usb_win = (void *)0;
    if (win == st.msg_win) {
        stop_timer(&msg_st.msg_timer);
        st.msg_win = (void *)0;
    }
    return 0;
}

static int msg_sync(void) {
    char now[sizeof msg_st.msg_seen], line[64];
    *now = 0;
    int answer = msg_st.msg_counting;
    if (answer > 1) msg_st.msg_total = answer - 3, msg_st.msg_counting = 0, msg_st.msg_seen[0] = 0;
    if (!msg_st.msg_seen[0]) {
        widget_get_text_utf8(msg_st.msg_btn, now, sizeof now);
        const char *cancel = tr("Cancel");
        if (tk_strcmp(now, cancel)) widget_set_text_utf8(msg_st.msg_btn, cancel);
        *now = 0;
    }
    widget_get_text_utf8(msg_st.msg_src, now, sizeof now);
    if (!tk_strcmp(now, msg_st.msg_seen)) return 0;
    tk_snprintf(msg_st.msg_seen, sizeof msg_st.msg_seen, "%s", now);
    const char *p = now;
    while (*p && (*p < '0' || *p > '9')) ++p;
    int count = atoi(p), total = msg_st.msg_total;
    msg_st.msg_part = -1;
    if (*p && total && count <= total && *(volatile char *)SCAN_WHOLE == 1) {
        msg_st.msg_part = (short)(MSG_FLAT_W * count / total);
        if (msg_st.msg_part > MSG_FLAT_W * 99 / 100)
            msg_st.msg_part = (short)(MSG_FLAT_W * 99 / 100);
        tk_snprintf(line, sizeof line, tr("%d of %d songs"), count, total);
        widget_set_text_utf8(msg_st.msg_line, line);
    } else
        widget_set_text_utf8(msg_st.msg_line, now);
    return 1;
}

static int msg_poll(const void *info) {
    if (msg_sync()) widget_invalidate_force(st.msg_win, &(rect_t){ 16, 180, 343, 46 });
    return 8; /* RET_REPEAT */
}

static void *msg_count(void *unused) {
    msg_st.msg_counting = 3 + library_count("select count(*) from songtable");
    return 0;
}

int msg_counting(void) { return msg_st.msg_counting == 1; }

void msg_open(widget_t *win) {
    static const char *const hide[] = { "img_animation", "label_msg", "label_scanfolder",
                                        "img_usbmode", "scrlabel_info" };
    const char *name = widget_get_prop_str(win, "name", "");
    char key[STYLE_KEY];
    int scan = !tk_strcmp(name, "updatemusic_dialog");
    widget_t *c, *src = widget_lookup(win, "label_msg", 1), *btn = widget_lookup(win, "btn_no", 1);
    if (scan ? !src || !btn : tk_strcmp(name, "usbmode_page") != 0) return;
    for (unsigned i = 0; i < sizeof hide / sizeof *hide; ++i)
        if ((c = widget_lookup(win, hide[i], 1))) widget_set_visible(c, 0, 0);
    widget_on(win, EVT_DESTROY, msg_gone, win);
    c = text(win, 16, 0, 343, 24);
    widget_set_name(c, "msg_heading");
    widget_set_text_utf8(c, scan ? tr("Updating Library") : tr("Connected"));
    slider_label(c, 16, 0, 343, MSG_HEAD_H, MSG_FLAT_HEAD_PX, flat_face());
    c = text(win, 16, 0, 343, MSG_FLAT_LINE_H);
    widget_set_name(c, "msg_line");
    slider_label(c, 16, 0, 343, MSG_FLAT_LINE_H, MSG_FLAT_LINE_PX, "default");
    if (!scan) {
        st.usb_win = win;
        if (g_usbmode != 1) widget_set_text_utf8(c, tr("Eject before disconnecting"));
        return;
    }
    st.msg_win = win, msg_st.msg_src = src, msg_st.msg_btn = btn, msg_st.msg_line = c;
    widget_move_resize(btn, 127, 248, 121, 36);
    for (unsigned i = 0; i < 5; ++i) {
        widget_set_prop_int(btn, style_key(key, ink_state[i], "bg_color"), 0);
        widget_set_prop_str(btn, style_key(key, ink_state[i], "font_name"), flat_face());
        widget_set_prop_int(btn, style_key(key, ink_state[i], "font_size"), MSG_FLAT_BTN_PX);
    }
    text_ink(btn, 0xffffffffu, INK_BUTTON);
    msg_st.msg_seen[0] = 0, msg_st.msg_part = -1, msg_st.msg_total = 0;
    if (msg_st.msg_counting != 1) {
        unsigned long thread;
        msg_st.msg_counting = 1;
        if (pthread_create(&thread, 0, msg_count, 0))
            msg_st.msg_counting = 0;
        else
            pthread_detach(thread);
    }
    msg_st.msg_timer = timer_add(msg_poll, (void *)0, 200);
}

static void msg_text(widget_t *w, unsigned rgb, int n) {
    unsigned color = 0xff000000u | rgb;
    if ((unsigned)widget_get_prop_int(w, "_final", 0) != color) text_ink(w, color, n);
}

void msg_paint(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    int scan = w == st.msg_win, dy = I(w, W_Y), top = scan ? 46 : 82, light = ipod_light();
    widget_t *heading = widget_lookup(w, "msg_heading", 1),
             *below = widget_lookup(w, "msg_line", 1);
    char name[32];
    if (scan) msg_sync();
    bar_place(heading, top + 100, MSG_HEAD_H);
    bar_place(below, top + 134, MSG_FLAT_LINE_H);
    msg_text(heading, flat_ink[light], INK_LABEL);
    msg_text(below, flat_quiet[light], INK_LABEL);
    bar_rect(canvas, RGBA(flat_page()), 0, 26 - dy, 375, 294);
    if (dy < 26) paint_bar(w, canvas);
    tk_snprintf(name, sizeof name, FLAT_ART "msg_%s_%s", scan ? "note" : "usb", light ? "l" : "d");
    paint_art(w, canvas, name, 145, top - dy);
    if (scan) {
        unsigned on = flat_on();
        rect_t cancel = { 127, 248, 121, 36 },
               bar = { MSG_FLAT_X, MSG_FLAT_Y, MSG_FLAT_W, MSG_FLAT_H };
        msg_text(msg_st.msg_btn, flat_ink[light], INK_BUTTON);
        if (msg_st.msg_part >= 0) {
            round_fill(canvas, &bar, flat_rest[light], 2);
            bar.w = msg_st.msg_part && msg_st.msg_part < MSG_FLAT_H ? MSG_FLAT_H : msg_st.msg_part;
            if (bar.w) round_fill(canvas, &bar, on, 2);
        }
        round_fill(canvas, &cancel, flat_rest[light], 18);
    }
    stock_canvas_set_fill_color(canvas, fill);
}
