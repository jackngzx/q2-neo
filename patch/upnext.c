/* Up Next (docs/internals.md#queue-menu):
 * - Under Classic/Minimal/Modern: View Queue's list while a shuffle is on, the tracks after the
 *   playing one in play order.
 * - Under Neo: always-accessible Structured Up Next (whether Shuffle is On or Off), showing
 *   Currently Playing (cover + speaker glyph) -> Next in Queue -> Next From List, with album
 *   covers and Play/Pause hold to Move to Next. */
#include "navigation.h"

/* Up Next's snapshot cap. ponytail: ringnav navigates at most MAX_ENTRIES (512) rows; a
 * table_client page for more */
#define UP_NEXT_ROWS 500
#define UN_HDR_PROP "_q2_un_hdr"
#define UN_NOW_PROP "_q2_un_now"

enum { UN_ROW_TRACK = 0, UN_ROW_NOW };

static struct {
    widget_t *page;             /* Up Next's page, one at a time */
    unsigned idx[UP_NEXT_ROWS]; /* enabled rows' queue indices (matches navigation.c SEL) */
    unsigned char kind[UP_NEXT_ROWS];
    widget_t *view;        /* its list */
    int has_now;           /* 1 when row 0 is Currently Playing */
    unsigned n, hash, row; /* clickable rows, the queue_hash they were taken from, a hold's */
} un __attribute__((section(".scratch")));

static int un_play(void *ctx, event_t *event) {
    unsigned row = (unsigned)(long)ctx;
    if (row >= un.n || row >= UP_NEXT_ROWS) return 0;
    if (un.kind[row] == UN_ROW_NOW) {
        navigator_back();
        return 0;
    }
    void *q = P(mcl_pdeqplaylist, 0);
    unsigned at = un.idx[row];
    int keeps = q && playback_keeps(q, (int)at);
    if (!keeps && q && at < deque_size(q) && !check_forbid_play_no_headset(0))
        press_stamp(), player_start_queue((int)at);
    navigator_back();
    if (keeps) playback_np();
    return 0;
}

/* Collect upcoming queue indices when shuffle is off (sequential + optional Repeat All wrap). */
static unsigned sequential_upcoming(void *q, unsigned *out, unsigned max) {
    unsigned qn = q ? deque_size(q) : 0;
    int pos = MCL(MCL_POS);
    if (!qn || pos < 0 || (unsigned)pos >= qn) return 0;
    unsigned k = 0;
    for (unsigned i = (unsigned)pos + 1; i < qn && k < max; ++i) out[k++] = i;
    if (MCL(MCL_MODE) == 3) { /* Repeat All wraps to 0..pos-1 */
        for (unsigned i = 0; i < (unsigned)pos && k < max; ++i) out[k++] = i;
    }
    return k;
}

/* Add a non-selectable Neo section header band ("Next in Queue" / "Next From List"). */
static int add_band(widget_t *view, int y, const char *title) {
    int bh = 26;
    widget_t *hdr = list_item_create(view, 0, y, 375, bh);
    widget_use_style(hdr, "s_listitem_black");
    widget_set_prop_int(hdr, "style:normal:border_color", 0);
    widget_set_prop_int(hdr, "style:disable:border_color", 0);
    widget_set_enable(hdr, 0);
    prop(hdr, UN_HDR_PROP, 1);
    widget_t *lbl = hscroll_label_create(hdr, 18, 0, 339, bh);
    widget_set_text_utf8(lbl, title);
    widget_set_visible(lbl, 0, 0);
    return bh;
}

/* Add a 56 px Neo track row with 44x44 cover thumbnail, title, and artist. */
static widget_t *add_cover_row(widget_t *view, int y, int row_idx, void *t, int is_now) {
    int rh = 56;
    widget_t *item = list_item_create(view, 0, y, 375, rh);
    widget_use_style(item, "s_listitem_black");
    if (is_now) prop(item, UN_NOW_PROP, 1);

    char cpath[256], curl[264];
    const char *artist = P(t, REC_ARTIST), *album = P(t, REC_ALBUM);
    unsigned k = tags_key(artist, album);
    tk_snprintf(cpath, sizeof cpath, PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg", k);
    tk_snprintf(curl, sizeof curl, "file://%s", cpath);
    widget_t *img = image_create(item, 12, 6, 44, 44);
    image_set_draw_type(img, 4);
    image_base_set_image(img, file_size(cpath) > 0 ? curl : "default_album_small");

    const scheme_t *S = scheme();
    int tw = is_now ? 268 : 284;
    char name[512];
    widget_t *l_title = hscroll_label_create(item, 66, 7, tw, 24);
    widget_use_style(l_title, "s_scrlabel_white20l");
    widget_set_prop_int(l_title, "style:normal:font_size", 17);
    widget_set_text_utf8(l_title, track_name(name, sizeof name, t));
    theme_font(l_title, ROLE_TALL, FONT_ROW);

    widget_t *l_sub = hscroll_label_create(item, 66, 31, tw, 18);
    widget_use_style(l_sub, "s_scrlabel_white20l");
    widget_set_prop_int(l_sub, "style:normal:font_size", 13);
    widget_set_prop_int(l_sub, "style:normal:text_color",
                        (int)RGBA(S->muted ? S->muted : 0xaaaaaau));
    widget_set_text_utf8(l_sub, artist ? artist : "");
    theme_font(l_sub, ROLE_META, FONT_ROW);

    widget_on(item, EVT_CLICK, un_play, (void *)(long)row_idx);
    return item;
}

/* The rows, taken again; sel, if not -1, the row selected. */
static void un_fill(int sel) {
    void *q = P(mcl_pdeqplaylist, 0);
    un.hash = q ? queue_hash(q) : 0;

    if (!neo_theme()) {
        unsigned *idx = un.idx, n = un.n = playback_upcoming(idx, UP_NEXT_ROWS);
        widget_t *view = un.view =
            page_list_or(un.page, un.page, tr("View Queue"), tr("Nothing to play next"), n, 64);
        char name[512];
        for (unsigned i = 0; i < n; i++) { /* the title over the artist, if tagged */
            un.kind[i] = UN_ROW_TRACK;
            void *t = deque_at(q, idx[i]);
            const char *artist = P(t, REC_ARTIST);
            page_row_detail(view, (int)i, track_name(name, sizeof name, t), artist ? artist : "",
                            un_play);
        }
        if (sel >= 0 && n) ringnav_select(view, sel, (int)n);
        return;
    }

    /* Neo Structured Up Next: Currently Playing -> Next in Queue -> Next From List. */
    unsigned up[UP_NEXT_ROWS];
    unsigned npend = playback_pending_count();
    unsigned nup = playback_listable() ? playback_upcoming(up, UP_NEXT_ROWS - 4)
                                       : sequential_upcoming(q, up, UP_NEXT_ROWS - 4);
    if (npend > nup) npend = nup;
    unsigned qn = q ? deque_size(q) : 0;
    int pos = MCL(MCL_POS);
    int has_now = q && pos >= 0 && (unsigned)pos < qn;
    unsigned total = (unsigned)(has_now ? 1 : 0) + (npend ? 1 + npend : 0) +
                     (nup > npend ? 1 + (nup - npend) : 0);

    widget_t *view = un.view =
        page_list_or(un.page, un.page, tr("Up Next"), tr("Nothing to play next"), (int)total, 56);
    un.n = 0;
    un.has_now = 0;
    if (!total || !view) return;
    widget_destroy_children(view);

    int y = 0, first_sel = 0;
    if (has_now) {
        un.has_now = 1;
        un.kind[un.n] = UN_ROW_NOW;
        un.idx[un.n] = (unsigned)pos;
        add_cover_row(view, y, (int)un.n, deque_at(q, (unsigned)pos), 1);
        ++un.n;
        y += 56;
    }
    if (npend > 0 && un.n < UP_NEXT_ROWS) {
        /* Disabled header bands are skipped by navigation.c:collect(), so they take no un.idx
         * slot; un.n tracks strictly clickable rows 1:1 with SEL. */
        y += add_band(view, y, tr("Next in Queue"));
        for (unsigned i = 0; i < npend && un.n < UP_NEXT_ROWS; ++i) {
            un.kind[un.n] = UN_ROW_TRACK;
            un.idx[un.n] = up[i];
            add_cover_row(view, y, (int)un.n, deque_at(q, up[i]), 0);
            ++un.n;
            y += 56;
        }
    }
    if (nup > npend && un.n < UP_NEXT_ROWS) {
        y += add_band(view, y, tr("Next From List"));
        for (unsigned i = npend; i < nup && un.n < UP_NEXT_ROWS; ++i) {
            un.kind[un.n] = UN_ROW_TRACK;
            un.idx[un.n] = up[i];
            add_cover_row(view, y, (int)un.n, deque_at(q, up[i]), 0);
            ++un.n;
            y += 56;
        }
    }
    widget_set_prop_int(view, "virtual_h", y);
    if (sel >= 0 && (unsigned)sel < un.n) first_sel = sel;
    ringnav_select(view, first_sel, (int)un.n);
}

/* Paint Neo Structured Up Next section header bands and Currently Playing speaker glyph. */
void upnext_paint(widget_t *w, canvas_t *canvas) {
    if (!w || !un.page || !canvas || !P(canvas, CANVAS_LCD)) return;
    if (widget_get_prop_int(w, UN_HDR_PROP, 0)) {
        unsigned bg, line, ink;
        if (!neo_band_colors(&bg, &line, &ink)) return;
        void *lcd = P(canvas, CANVAS_LCD);
        unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
        unsigned text = (unsigned)I(lcd, LCD_TEXT_COLOR);
        int ww = I(w, W_W), wh = I(w, W_H);
        neo_paint_band(canvas, ww, wh);
        widget_t *lbl = widget_count_children(w) ? widget_get_child(w, 0) : (void *)0;
        const unsigned *ws = lbl ? widget_get_text(lbl) : (void *)0;
        unsigned len = ws ? wide_len(ws) : 0;
        if (len) {
            int px = 17;
            const char *face = theme_face(ws, (int)len, &px);
            unsigned raw = ui_ink_raw(1);
            canvas_set_font(canvas, face, (unsigned)px);
            stock_canvas_set_text_color(canvas, ink);
            canvas_draw_text(canvas, ws, len, 18, (wh - px) / 2);
            ui_ink_raw(raw);
        }
        stock_canvas_set_fill_color(canvas, fill);
        stock_canvas_set_text_color(canvas, text);
    } else if (widget_get_prop_int(w, UN_NOW_PROP, 0)) {
        unsigned raw = ui_ink_raw(1);
        int selected = un.view && widget_get_prop_int(un.view, SEL, -1) == 0;
        draw_speaker_glyph(canvas, I(w, W_W) - 26, (I(w, W_H) - 10) / 2,
                           selected ? 0xffffffu : scheme()->tones[0]);
        ui_ink_raw(raw);
    }
}

/* The page gone: the next View Queue opens a new one. */
static int un_closed(void *ctx, event_t *event) {
    un.page = 0;
    return 0;
}
void up_next(void) {
    if (un.page || !(un.page = page_open("upnext_page", un_closed, page_keyup))) return;
    un_fill(-1);
}
/* A Play/Pause hold on a row (un_hold, deferred out of its dispatch): the row's track plays next
 * (playback_move) and the rows are taken again with it at row 0 (or first queue row in Neo). */
static int un_move(const void *unused) {
    unsigned row = un.row, up[UP_NEXT_ROWS], n = playback_upcoming(up, UP_NEXT_ROWS), i = 0;
    void *q = P(mcl_pdeqplaylist, 0);
    if (!un.page || row >= un.n || !q || un.kind[row] != UN_ROW_TRACK) return 0;
    unsigned at = un.idx[row];
    while (i < n && up[i] != at) ++i;
    int stale = queue_hash(q) != un.hash || i == n || (i && playback_move(at) < 0);
    int next_sel = neo_theme() ? (un.has_now ? 1 : 0) : 0;
    un_fill(next_sel);
    if (stale) toast(tr("Queue changed"));
    return 0;
}
int un_hold(widget_t *top) {
    int row = top && top == un.page ? widget_get_prop_int(un.view, SEL, -1) : -1;
    if (row < 0 || (unsigned)row >= un.n || (unsigned)row >= UP_NEXT_ROWS ||
        un.kind[row] != UN_ROW_TRACK || !playback_listable() || !timer_add(un_move, (void *)0, 0))
        return 0;
    un.row = (unsigned)row;
    return 1;
}
