/* RockWheel / iPod Classic style live Rotary Search screen (rotarysearch_page):
 * - Top query pill with live cursor + right-hand quick-switch button to QWERTY Search.
 * - Horizontal 39-slot circular character ribbon (A-Z, 0-9, ↓ Results, ␣ Space, ⌫ Backspace)
 *   driven by the scroll wheel, with Centre typing immediately and << acting as quick-backspace.
 * - Live debounced SQLite search underneath, grouped into Artists, Albums, and Songs (or Recent
 *   searches from /mnt/data/musichistory when empty).
 * - >> or the ↓ ribbon slot (or tapping a result) switches focus into the results list; Return or
 *   << returns focus to the rotary ribbon; Return on the ribbon closes Search. */
#include "navigation.h"

#define RS_HDR_H 92
#define RS_SLOT_COUNT 39
#define RS_SLOT_DONE 36  /* ↓ enter results list */
#define RS_SLOT_SPACE 37 /* ␣ insert space */
#define RS_SLOT_DEL 38   /* ⌫ delete last character */
#define RS_QUERY_CAP 64
#define RS_DEBOUNCE_MS 120
#define RS_MAX_ARTISTS 12
#define RS_MAX_ALBUMS 16
#define RS_MAX_SONGS 32
#define RS_MAX_HIST 10
#define RS_MAX_ROWS 64
#define RS_HISTORY_FILE PEQ_ROOT "/mnt/data/musichistory"
#define RS_BAND_PROP "_q2_rs_band"
#define RS_HDR_PROP "_q2_rs_hdr"
#define RS_HINT_PROP "_q2_rs_hint"
#define RS_TOGGLE_PROP "_q2_rs_toggle"
#define RSQ_POLL_MS 150

enum { RS_MODE_TYPING = 0, RS_MODE_RESULTS = 1 };
enum { RS_ROW_ARTIST = 1, RS_ROW_ALBUM = 2, RS_ROW_SONG = 3, RS_ROW_HIST = 4 };

typedef struct {
    unsigned char kind;
    unsigned short idx;
} rs_row_t;

static struct {
    widget_t *page, *hdr, *list, *view;
    void *artists, *albums, *songs; /* owned stSongInfo deques */
    int mode;                       /* RS_MODE_TYPING or RS_MODE_RESULTS */
    int slot;                       /* 0..RS_SLOT_COUNT-1 */
    unsigned query_timer;
    int clickable; /* count of selectable rows currently in rs.view */
    char query[RS_QUERY_CAP];
    char hist[RS_MAX_HIST][256];
    int hist_n;
    rs_row_t rows[RS_MAX_ROWS];
} rs __attribute__((section(".scratch")));

/* Pending query handoff when switching Rotary -> QWERTY Search. */
static char rs_pending_qwerty[RS_QUERY_CAP] __attribute__((section(".scratch")));

/* Live 1-line top-match preview strip & Neo status bar state on QWERTY search_dialog. */
static struct {
    widget_t *win, *kb, *edit;
    unsigned poll_timer;
    int kind;       /* 0 none, RS_ROW_ARTIST / RS_ROW_ALBUM / RS_ROW_SONG */
    void *rec_list; /* owned 1-element stSongInfo deque for top match */
    char last_q[RS_QUERY_CAP];
    char title[160];
    char sub[128];
} rsq __attribute__((section(".scratch")));

/* Step circularly across the 39 rotary slots. */
int rs_step_slot(int cur, int dir) {
    int next = (cur + (dir >= 0 ? 1 : -1)) % RS_SLOT_COUNT;
    return next < 0 ? next + RS_SLOT_COUNT : next;
}

/* Character for a printable rotary slot (0..25 -> 'A'..'Z', 26..35 -> '0'..'9', else 0). */
char rs_slot_char(int slot) {
    if (slot >= 0 && slot < 26) return (char)('A' + slot);
    if (slot >= 26 && slot < 36) return (char)('0' + (slot - 26));
    return 0;
}

/* Escape SQLite LIKE pattern characters (\, ', %, _) into out for LIKE '%...%' ESCAPE '\'.
 * Returns written length (excluding NUL). */
unsigned rs_escape_like(char *out, unsigned cap, const char *in) {
    if (!out || cap == 0) return 0;
    unsigned n = 0;
    if (!in) {
        out[0] = 0;
        return 0;
    }
    for (const char *p = in; *p; ++p) {
        char c = *p;
        if (c == '\'') {
            if (n + 2 >= cap) break;
            out[n++] = '\'';
            out[n++] = '\'';
        } else if (c == '\\' || c == '%' || c == '_') {
            if (n + 2 >= cap) break;
            out[n++] = '\\';
            out[n++] = c;
        } else {
            if (n + 1 >= cap) break;
            out[n++] = c;
        }
    }
    out[n] = 0;
    return n;
}

/* Pop one UTF-8 character from the end of buf. Returns 1 if a character was removed. */
int rs_pop_char(char *buf) {
    if (!buf || !*buf) return 0;
    unsigned len = strlen(buf);
    while (len > 0) {
        --len;
        unsigned char b = (unsigned char)buf[len];
        buf[len] = 0;
        if ((b & 0xc0u) != 0x80u) break; /* stop at UTF-8 lead or ASCII byte */
    }
    return 1;
}

/* Load stock's 10 x 256-byte search history table from /mnt/data/musichistory. */
static void rs_history_load(void) {
    char raw[RS_MAX_HIST][256];
    rs.hist_n = 0;
    memset(rs.hist, 0, sizeof rs.hist);
    if (!BLOB_IO(RS_HISTORY_FILE, raw, 0)) return;
    for (int i = 0; i < RS_MAX_HIST; ++i) {
        raw[i][255] = 0;
        if (!raw[i][0]) continue;
        tk_snprintf(rs.hist[rs.hist_n++], sizeof rs.hist[0], "%s", raw[i]);
    }
}

/* Save q at the head of /mnt/data/musichistory (deduplicated, newest first). */
void rs_history_save(const char *q) {
    if (!q || !*q) return;
    char raw[RS_MAX_HIST][256];
    char out[RS_MAX_HIST][256];
    memset(raw, 0, sizeof raw);
    memset(out, 0, sizeof out);
    int had = BLOB_IO(RS_HISTORY_FILE, raw, 0);
    tk_snprintf(out[0], sizeof out[0], "%s", q);
    int k = 1;
    for (int i = 0; had && i < RS_MAX_HIST && k < RS_MAX_HIST; ++i) {
        raw[i][255] = 0;
        if (!raw[i][0] || !strcasecmp(raw[i], q)) continue;
        tk_snprintf(out[k++], sizeof out[0], "%s", raw[i]);
    }
    BLOB_IO(RS_HISTORY_FILE, out, 1);
}

static void rs_free_lists(void) {
    if (rs.artists) deque_destroy(rs.artists);
    if (rs.albums) deque_destroy(rs.albums);
    if (rs.songs) deque_destroy(rs.songs);
    rs.artists = rs.albums = rs.songs = (void *)0;
}

static int rs_sql_rows(void *sql) {
    return !sql || era_sql((const char *)sql, db_song_row_callback, 0) ? 0 : -1;
}

static void rs_run_query(void);
static void rs_schedule_query(void);

static int rs_add_band(widget_t *view, int y, const char *title) {
    int bh = 26;
    widget_t *hdr = list_item_create(view, 0, y, 375, bh);
    if (!hdr) return 0;
    widget_use_style(hdr, "s_listitem_black");
    widget_set_prop_int(hdr, "style:normal:border_color", 0);
    widget_set_prop_int(hdr, "style:disable:border_color", 0);
    widget_set_enable(hdr, 0);
    prop(hdr, RS_BAND_PROP, 1);
    widget_t *lbl = label_create(hdr, 16, 0, 343, bh);
    if (lbl) {
        widget_set_text_utf8(lbl, title);
        widget_set_visible(lbl, 0, 0);
    }
    return bh;
}

static void rs_add_hint(widget_t *view) {
    int h = 192;
    widget_t *item = list_item_create(view, 0, 0, 375, h);
    if (!item) return;
    widget_use_style(item, "s_listitem_black");
    widget_set_prop_int(item, "style:normal:border_color", 0);
    widget_set_prop_int(item, "style:disable:border_color", 0);
    widget_set_enable(item, 0);
    prop(item, RS_HINT_PROP, 1);
    widget_set_prop_int(view, "virtual_h", h);
}

static void rs_add_message(widget_t *view, const char *msg) {
    int h = 72;
    widget_t *item = list_item_create(view, 0, 12, 375, h);
    if (!item) return;
    widget_use_style(item, "s_listitem_black");
    widget_set_prop_int(item, "style:normal:border_color", 0);
    widget_set_prop_int(item, "style:disable:border_color", 0);
    widget_set_enable(item, 0);
    const scheme_t *S = scheme();
    widget_t *lbl = label_create(item, 20, 0, 335, h);
    if (lbl) {
        widget_set_prop_int(lbl, "style:normal:font_size", 15);
        widget_set_prop_int(lbl, "style:disable:font_size", 15);
        widget_set_prop_int(lbl, "style:normal:text_color",
                            (int)RGBA(S->muted ? S->muted : 0x888888u));
        widget_set_prop_int(lbl, "style:disable:text_color",
                            (int)RGBA(S->muted ? S->muted : 0x888888u));
        widget_set_text_utf8(lbl, msg);
        theme_font(lbl, ROLE_INFO, FONT_ROW);
    }
    widget_set_prop_int(view, "virtual_h", h + 12);
}

static void rs_enter_results(int sel) {
    if (!rs.view || rs.clickable <= 0) return;
    rs.mode = RS_MODE_RESULTS;
    if (sel < 0 || sel >= rs.clickable) sel = 0;
    ringnav_select(rs.view, sel, rs.clickable);
    if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
    widget_invalidate_force(rs.view, (void *)0);
}

static void rs_enter_typing(void) {
    rs.mode = RS_MODE_TYPING;
    if (rs.view) {
        prop(rs.view, SEL, -1);
        widget_invalidate_force(rs.view, (void *)0);
    }
    if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
}

static int rs_row_click(void *ctx, event_t *event) {
    (void)event;
    int ridx = (int)(long)ctx;
    if (ridx < 0 || ridx >= rs.clickable) return 0;
    rs_row_t row = rs.rows[ridx];
    if (row.kind == RS_ROW_HIST) {
        if (row.idx < (unsigned)rs.hist_n) {
            tk_snprintf(rs.query, sizeof rs.query, "%s", rs.hist[row.idx]);
            rs_run_query();
            if (rs.clickable > 0) rs_enter_results(0);
        }
        return 0;
    }
    if (rs.query[0]) rs_history_save(rs.query);
    if (row.kind == RS_ROW_ARTIST) {
        if (rs.artists && row.idx < deque_size(rs.artists))
            qm_goto_track(deque_at(rs.artists, row.idx), 0xf001, 0);
    } else if (row.kind == RS_ROW_ALBUM) {
        if (rs.albums && row.idx < deque_size(rs.albums))
            qm_goto_track(deque_at(rs.albums, row.idx), CLASS_ALBUMS, 1);
    } else if (row.kind == RS_ROW_SONG) {
        if (rs.songs && row.idx < deque_size(rs.songs)) {
            void *t = deque_at(rs.songs, row.idx);
            unsigned at, qn;
            void *now = queue_now(&at, &qn);
            if (t && now && mclGetPlayStatus() != 1) {
                const char *a = P(t, REC_PATH), *b = P(now, REC_PATH);
                if (a && b && !strcmp(a, b) && I(t, REC_CUE_START) == I(now, REC_CUE_START) &&
                    I(t, REC_CUE_END) == I(now, REC_CUE_END)) {
                    static const int context[4] = { 0, 0, 0xff, 2 };
                    st.np_origin = rs.page;
                    navigator_switch_to_with_context("playing_page", context, 0);
                    return 0;
                }
            }
            play_folder(rs.songs, row.idx, 0xf001);
        }
    }
    return 0;
}

static int rs_add_row(widget_t *view, int y, int rh, const char *title, const char *sub, int kind,
                      int idx) {
    if (rs.clickable >= RS_MAX_ROWS) return 0;
    int ridx = rs.clickable++;
    rs.rows[ridx] = (rs_row_t){ (unsigned char)kind, (unsigned short)idx };
    widget_t *item = list_item_create(view, 0, y, 375, rh);
    if (!item) return 0;
    widget_use_style(item, "s_listitem_black");
    const scheme_t *S = scheme();
    int tx = 16, tw = 330;
    if (sub && *sub) {
        widget_t *lt = hscroll_label_create(item, tx, 4, tw, 22);
        if (lt) {
            widget_use_style(lt, "s_scrlabel_white20l");
            widget_set_prop_int(lt, "style:normal:font_size", 17);
            widget_set_text_utf8(lt, title ? title : "");
            theme_font(lt, ROLE_TITLE, FONT_ROW);
        }
        widget_t *ls = hscroll_label_create(item, tx, 26, tw, 16);
        if (ls) {
            widget_use_style(ls, "s_scrlabel_white20l");
            widget_set_prop_int(ls, "style:normal:font_size", 13);
            widget_set_prop_int(ls, "style:normal:text_color",
                                (int)RGBA(S->muted ? S->muted : 0x888888u));
            widget_set_text_utf8(ls, sub);
            theme_font(ls, ROLE_META, FONT_ROW);
        }
    } else {
        widget_t *lt = hscroll_label_create(item, tx, 0, tw, rh);
        if (lt) {
            widget_use_style(lt, "s_scrlabel_white20l");
            widget_set_prop_int(lt, "style:normal:font_size", 18);
            widget_set_text_utf8(lt, title ? title : "");
            theme_font(lt, ROLE_TITLE, FONT_ROW);
        }
    }
    widget_on(item, EVT_CLICK, rs_row_click, (void *)(long)ridx);
    return rh;
}

static void rs_rebuild_rows(void) {
    if (!rs.view) return;
    widget_destroy_children(rs.view);
    scroll_view_set_offset(rs.view, 0, 0);
    rs.clickable = 0;

    if (!rs.query[0]) {
        rs_history_load();
        if (rs.hist_n > 0) {
            int y = 0;
            y += rs_add_band(rs.view, y, tr("Recent"));
            for (int i = 0; i < rs.hist_n && rs.clickable < RS_MAX_ROWS; ++i)
                y += rs_add_row(rs.view, y, 42, rs.hist[i], (void *)0, RS_ROW_HIST, i);
            widget_set_prop_int(rs.view, "virtual_h", y);
        } else {
            rs_add_hint(rs.view);
        }
        if (rs.mode == RS_MODE_TYPING) prop(rs.view, SEL, -1);
        widget_invalidate_force(rs.page, (void *)0);
        return;
    }

    int y = 0;
    int atype = I(artist_type, 0) == 1;
    unsigned na = rs.artists ? deque_size(rs.artists) : 0;
    unsigned nb = rs.albums ? deque_size(rs.albums) : 0;
    unsigned ns = rs.songs ? deque_size(rs.songs) : 0;

    if (na > 0) {
        y += rs_add_band(rs.view, y, tr("Artists"));
        for (unsigned i = 0; i < na && rs.clickable < RS_MAX_ROWS; ++i) {
            void *r = deque_at(rs.artists, i);
            const char *who = atype ? P(r, REC_ALBUM_ARTIST) : P(r, REC_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            y += rs_add_row(rs.view, y, 42, who ? who : "", (void *)0, RS_ROW_ARTIST, (int)i);
        }
    }
    if (nb > 0) {
        y += rs_add_band(rs.view, y, tr("Albums"));
        for (unsigned i = 0; i < nb && rs.clickable < RS_MAX_ROWS; ++i) {
            void *r = deque_at(rs.albums, i);
            const char *alb = P(r, REC_ALBUM);
            const char *who = P(r, REC_ALBUM_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            y += rs_add_row(rs.view, y, 46, alb ? alb : "", who ? who : "", RS_ROW_ALBUM, (int)i);
        }
    }
    if (ns > 0) {
        y += rs_add_band(rs.view, y, tr("Songs"));
        char tbuf[512];
        for (unsigned i = 0; i < ns && rs.clickable < RS_MAX_ROWS; ++i) {
            void *r = deque_at(rs.songs, i);
            const char *who = P(r, REC_ARTIST);
            y += rs_add_row(rs.view, y, 46, track_name(tbuf, sizeof tbuf, r), who ? who : "",
                            RS_ROW_SONG, (int)i);
        }
    }

    if (rs.clickable == 0) {
        rs_add_message(rs.view, tr("No results"));
        rs.mode = RS_MODE_TYPING;
    } else {
        widget_set_prop_int(rs.view, "virtual_h", y);
    }
    if (rs.mode == RS_MODE_TYPING) prop(rs.view, SEL, -1);
    widget_invalidate_force(rs.page, (void *)0);
}

typedef struct {
    const char *sql;
    const char *col1;
    const char *col2;
    const char *query;
    int c1, c2;
    unsigned found, limit;
    int min_rank;
} rs_rom_ctx_t;

static int rs_rom_cb(void *vctx, int ncol, char **vals, char **cols) {
    rs_rom_ctx_t *c = vctx;
    if (c->found >= c->limit) return 0;
    if (c->c1 < 0) {
        for (int i = 0; i < ncol; ++i) {
            if (cols[i] && c->col1 && !strcmp(cols[i], c->col1)) c->c1 = i;
            if (cols[i] && c->col2 && !strcmp(cols[i], c->col2)) c->c2 = i;
        }
        if (c->c1 < 0) c->c1 = 9999;
    }
    int m = 0;
    if (c->c1 < ncol && vals[c->c1]) m = romanize_match(vals[c->c1], c->query);
    if (m < c->min_rank && c->c2 >= 0 && c->c2 < ncol && vals[c->c2]) {
        int m2 = romanize_match(vals[c->c2], c->query);
        if (m2 > m) m = m2;
    }
    if (m >= c->min_rank) {
        db_song_row_callback((void *)0, ncol, vals, cols);
        c->found++;
    }
    return 0;
}

static int rs_rom_sql(void *vctx) {
    rs_rom_ctx_t *c = vctx;
    return !c->sql || era_sql(c->sql, rs_rom_cb, c) ? 0 : -1;
}

static int rs_has_dup(void *dst, void *row, int kind) {
    unsigned n = deque_size(dst);
    int atype = I(artist_type, 0) == 1;
    for (unsigned i = 0; i < n; ++i) {
        void *e = deque_at(dst, i);
        if (kind == RS_ROW_ARTIST) {
            const char *a = atype ? P(row, REC_ALBUM_ARTIST) : P(row, REC_ARTIST);
            const char *b = atype ? P(e, REC_ALBUM_ARTIST) : P(e, REC_ARTIST);
            if (a && b && !strcasecmp(a, b)) return 1;
        } else if (kind == RS_ROW_ALBUM) {
            const char *a1 = P(row, REC_ALBUM), *b1 = P(e, REC_ALBUM);
            const char *a2 = P(row, REC_ALBUM_ARTIST), *b2 = P(e, REC_ALBUM_ARTIST);
            if (a1 && b1 && !strcasecmp(a1, b1) && !strcasecmp(a2 ? a2 : "", b2 ? b2 : ""))
                return 1;
        } else {
            const char *a = P(row, REC_PATH), *b = P(e, REC_PATH);
            if (a && b && !strcmp(a, b) && I(row, REC_CUE_START) == I(e, REC_CUE_START)) return 1;
        }
    }
    return 0;
}

/* Append romanized matches (Japanese Kana/Kanji + Korean Hangul) from a non-ASCII SQLite scan. */
static void rs_rom_append(void *dst, const char *sql, const char *col1, const char *col2,
                          const char *query, unsigned limit, int kind, int min_rank) {
    if (!dst || !romanize_ascii_query(query)) return;
    if (deque_size(dst) >= limit) return;
    void *extra = song_list();
    if (!extra) return;
    rs_rom_ctx_t ctx = { sql, col1, col2, query, -1, -1, 0, limit, min_rank };
    staged_into(extra, rs_rom_sql, &ctx);
    for (unsigned i = 0, n = deque_size(extra); i < n && deque_size(dst) < limit; ++i) {
        void *r = deque_at(extra, i);
        if (!rs_has_dup(dst, r, kind)) _deque_push_back(dst, r);
    }
    deque_destroy(extra);
}

static void rs_run_query(void) {
    stop_timer(&rs.query_timer);
    rs_free_lists();
    if (!rs.query[0]) {
        rs_rebuild_rows();
        return;
    }
    char esc[140];
    rs_escape_like(esc, sizeof esc, rs.query);
    if (!esc[0]) {
        rs_rebuild_rows();
        return;
    }
    const char *acol = I(artist_type, 0) == 1 ? "albumsonger" : "songer";
    int rom = romanize_ascii_query(rs.query);
    char sql[1024];

    rs.artists = song_list();
    if (rs.artists) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s"
                    " and ifnull(%s,'')<>'' and %s like '%%%s%%' escape '\\' "
                    "group by %s collate nocase order by %s collate nocase limit %d",
                    MUSIC_WHERE, acol, acol, esc, acol, acol, RS_MAX_ARTISTS);
        staged_into(rs.artists, rs_sql_rows, sql);
        if (rom && deque_size(rs.artists) < RS_MAX_ARTISTS) {
            tk_snprintf(sql, sizeof sql,
                        "select * from songtable where %s"
                        " and ifnull(%s,'')<>'' and %s glob '*[^ -~]*' "
                        "group by %s collate nocase order by %s collate nocase",
                        MUSIC_WHERE, acol, acol, acol, acol);
            rs_rom_append(rs.artists, sql, acol, (void *)0, rs.query, RS_MAX_ARTISTS, RS_ROW_ARTIST,
                          1);
        }
    }

    rs.albums = song_list();
    if (rs.albums) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s"
                    " and ifnull(album,'')<>'' and album like '%%%s%%' escape '\\' "
                    "group by album collate nocase, ifnull(albumsonger,'') collate nocase "
                    "order by album collate nocase limit %d",
                    MUSIC_WHERE, esc, RS_MAX_ALBUMS);
        staged_into(rs.albums, rs_sql_rows, sql);
        if (rom && deque_size(rs.albums) < RS_MAX_ALBUMS) {
            tk_snprintf(sql, sizeof sql,
                        "select * from songtable where %s"
                        " and ifnull(album,'')<>'' and album glob '*[^ -~]*' "
                        "group by album collate nocase, ifnull(albumsonger,'') collate nocase "
                        "order by album collate nocase",
                        MUSIC_WHERE);
            rs_rom_append(rs.albums, sql, "album", (void *)0, rs.query, RS_MAX_ALBUMS, RS_ROW_ALBUM,
                          1);
        }
    }

    rs.songs = song_list();
    if (rs.songs) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s"
                    " and (name like '%%%s%%' escape '\\' or filename like '%%%s%%' escape '\\') "
                    "order by name collate nocase limit %d",
                    MUSIC_WHERE, esc, esc, RS_MAX_SONGS);
        staged_into(rs.songs, rs_sql_rows, sql);
        if (rom && deque_size(rs.songs) < RS_MAX_SONGS) {
            tk_snprintf(sql, sizeof sql,
                        "select * from songtable where %s"
                        " and (name glob '*[^ -~]*' or filename glob '*[^ -~]*') "
                        "order by name collate nocase",
                        MUSIC_WHERE);
            rs_rom_append(rs.songs, sql, "name", "filename", rs.query, RS_MAX_SONGS, RS_ROW_SONG,
                          1);
        }
    }

    rs_rebuild_rows();
}

static int rs_query_due(const void *info) {
    (void)info;
    rs.query_timer = 0;
    if (rs.page) rs_run_query();
    return 0;
}

static void rs_schedule_query(void) {
    stop_timer(&rs.query_timer);
    if (!rs.query[0]) {
        rs_run_query();
        return;
    }
    rs.query_timer = timer_add(rs_query_due, (void *)0, RS_DEBOUNCE_MS);
    if (!rs.query_timer) rs_run_query();
}

static void rs_activate_slot(int slot) {
    if (slot == RS_SLOT_DONE) {
        if (rs.query_timer) rs_run_query();
        if (rs.clickable > 0)
            rs_enter_results(0);
        else
            toast(tr("No results"));
        return;
    }
    if (slot == RS_SLOT_DEL) {
        if (rs_pop_char(rs.query)) {
            rs_schedule_query();
            if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
        }
        return;
    }
    unsigned len = strlen(rs.query);
    if (slot == RS_SLOT_SPACE) {
        if (len > 0 && len + 1 < sizeof rs.query && rs.query[len - 1] != ' ') {
            rs.query[len] = ' ';
            rs.query[len + 1] = 0;
            rs_schedule_query();
            if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
        }
        return;
    }
    char ch = rs_slot_char(slot);
    if (ch && len + 1 < sizeof rs.query) {
        rs.query[len] = ch;
        rs.query[len + 1] = 0;
        rs_schedule_query();
        if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
    }
}

static int rs_closed(void *ctx, event_t *event) {
    (void)event;
    if (ctx != rs.page) return 0;
    stop_timer(&rs.query_timer);
    rs_free_lists();
    memset(&rs, 0, sizeof rs);
    return 0;
}

static int rs_keyup(void *ctx, event_t *event) {
    (void)ctx;
    unsigned key = event ? (unsigned)I(event, EVENT_KEY) : 0;
    if (key != KEY_RETURN) return 0;
    if (rs.mode == RS_MODE_RESULTS) {
        rs_enter_typing();
        return STOP;
    }
    navigator_back();
    return STOP;
}

void rotary_search_switch_qwerty(void) {
    tk_snprintf(rs_pending_qwerty, sizeof rs_pending_qwerty, "%s", rs.query);
    widget_t *old = rs.page;
    if (old) {
        rs_closed(old, (void *)0);
        window_manager_close_window_force(window_manager(), old);
    }
    stock_search((void *)0, (void *)0);
}

void rotary_search_from_qwerty(widget_t *search_win) {
    char q[RS_QUERY_CAP] = "";
    if (search_win) {
        widget_t *edit = widget_lookup(search_win, "search_edit", 1);
        if (edit) widget_get_text_utf8(edit, q, sizeof q);
    }
    input_method_t *im = input_method();
    if (im) input_method_request(im, (void *)0);
    if (search_win) window_manager_close_window_force(window_manager(), search_win);
    rotary_search_open(q);
}

const char *rotary_search_take_pending(void) {
    if (!rs_pending_qwerty[0]) return (void *)0;
    static char out[RS_QUERY_CAP] __attribute__((section(".scratch")));
    tk_snprintf(out, sizeof out, "%s", rs_pending_qwerty);
    rs_pending_qwerty[0] = 0;
    return out;
}

int rotary_search_open(const char *initial) {
    if (rs.page) {
        if (initial && *initial) {
            tk_snprintf(rs.query, sizeof rs.query, "%s", initial);
            rs_run_query();
        }
        return 1;
    }
    widget_t *page = page_open("rotarysearch_page", rs_closed, rs_keyup);
    if (!page) return 0;
    memset(&rs, 0, sizeof rs);
    rs.page = page;
    rs.mode = RS_MODE_TYPING;
    rs.slot = 0;
    if (initial && *initial) tk_snprintf(rs.query, sizeof rs.query, "%s", initial);

    widget_t *ptitle = label_create(page, 0, 0, 0, 0);
    if (ptitle) {
        widget_set_name(ptitle, PAGE_TITLE);
        widget_set_text_utf8(ptitle, tr("Search"));
        widget_set_visible(ptitle, 0, 0);
        bar_title_sync(page);
    }

    rs.hdr = widget_factory_create_widget(widget_factory(), "view", page, 0, 0, 375, RS_HDR_H);
    if (!rs.hdr) {
        rs_closed(page, (void *)0);
        window_manager_close_window_force(window_manager(), page);
        return 0;
    }
    prop(rs.hdr, RS_HDR_PROP, 1);

    int ph = widget_get_prop_int(page, "h", client_h());
    int lh = ph > RS_HDR_H ? ph - RS_HDR_H : client_h() - RS_HDR_H;
    rs.list = list_view_create(page, 0, RS_HDR_H, 375, lh);
    if (rs.list) {
        widget_set_prop_int(rs.list, "item_height", 46);
        widget_set_prop_int(rs.list, "style:normal:bg_color", (int)0xff000000u);
        widget_set_prop_int(rs.list, "style:normal:border_color", 0);
        rs.view = scroll_view_create(rs.list, 0, 0, 375, lh);
    }
    if (!rs.view) {
        rs_closed(page, (void *)0);
        window_manager_close_window_force(window_manager(), page);
        return 0;
    }
    widget_set_prop_int(rs.view, "yslidable", 1);
    widget_set_prop_int(rs.view, "xslidable", 0);
    rs_run_query();
    return 1;
}

/* Unified Library Search entry point: Rotary Search when POD_ROTARY_SEARCH is on, else QWERTY. */
int library_search_open(void *ctx, event_t *event) {
    if (pod_value(POD_ROTARY_SEARCH) && rotary_search_open("")) return 0;
    return stock_search(ctx, event);
}

int rotary_search_active(void) {
    widget_t *wm = window_manager();
    return rs.page && wm && window_manager_get_top_window(wm) == rs.page;
}

int rotary_search_typing(void) { return rotary_search_active() && rs.mode == RS_MODE_TYPING; }

int rotary_search_keydown(widget_t *top, unsigned key) {
    if (!rs.page || top != rs.page) return 0;
    if (rs.mode == RS_MODE_TYPING && (key == KEY_PREV || key == KEY_NEXT)) return 1;
    if (key == KEY_BACK_BTN || key == KEY_FWD_BTN) return 1;
    return 0;
}

int rotary_search_key(widget_t *top, unsigned key, int owned) {
    if (!rs.page || top != rs.page) return 0;
    if (rs.mode == RS_MODE_RESULTS) {
        if (key == KEY_RETURN || key == KEY_BACK_BTN) {
            rs_enter_typing();
            if (owned) buzzeer_switch(1);
            return 1;
        }
        return 0; /* wheel & Centre fall through to ringnav's native list navigation */
    }
    /* RS_MODE_TYPING */
    if (key == KEY_PREV || key == KEY_NEXT) {
        rs.slot = rs_step_slot(rs.slot, key == KEY_NEXT ? 1 : -1);
        if (rs.hdr) widget_invalidate_force(rs.hdr, (void *)0);
        if (owned) buzzeer_switch(1);
        return 1;
    }
    if (key == KEY_CENTER) {
        *(volatile unsigned char *)KEY_LOCKOUT = 0;
        rs_activate_slot(rs.slot);
        return 1;
    }
    if (key == KEY_FWD_BTN) {
        rs_activate_slot(RS_SLOT_DONE);
        return 1;
    }
    if (key == KEY_BACK_BTN) {
        rs_activate_slot(RS_SLOT_DEL);
        return 1;
    }
    if (key == KEY_RETURN) {
        navigator_back();
        return 1;
    }
    return 0;
}

static int rsq_is_chinese(widget_t *kb) {
    if (!kb) return 0;
    widget_t *panel = widget_lookup(kb, "panel", 1);
    if (!panel) return 0;
    unsigned pc = widget_count_children(panel);
    int act = widget_get_prop_int(panel, "active", 0);
    if (act < 0 || (unsigned)act >= pc) return 0;
    widget_t *page = widget_get_child(panel, (unsigned)act);
    return page && !tk_strcmp(widget_get_prop_str(page, "name", ""), "chinese");
}

static void rsq_clear_match(void) {
    if (rsq.rec_list) deque_destroy(rsq.rec_list);
    rsq.rec_list = (void *)0;
    rsq.kind = 0;
    rsq.title[0] = 0;
    rsq.sub[0] = 0;
}

static void rsq_query_top(const char *q) {
    rsq_clear_match();
    if (!q || !*q) return;
    char esc[140];
    rs_escape_like(esc, sizeof esc, q);
    if (!esc[0]) return;
    const char *acol = I(artist_type, 0) == 1 ? "albumsonger" : "songer";
    char sql[1024];

    /* 1. Top matching Artist (prefix matches prioritized over substring matches). */
    void *dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s and ifnull(%s,'')<>'' "
                    "and %s like '%%%s%%' escape '\\' group by %s collate nocase "
                    "order by case when %s like '%s%%' escape '\\' then 0 else 1 end, "
                    "%s collate nocase limit 1",
                    MUSIC_WHERE, acol, acol, esc, acol, acol, esc, acol);
        staged_into(dq, rs_sql_rows, sql);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            const char *who = I(artist_type, 0) == 1 ? P(r, REC_ALBUM_ARTIST) : P(r, REC_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_ARTIST;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }

    /* 2. Top matching Album. */
    dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s and ifnull(album,'')<>'' "
                    "and album like '%%%s%%' escape '\\' "
                    "group by album collate nocase, ifnull(albumsonger,'') collate nocase "
                    "order by case when album like '%s%%' escape '\\' then 0 else 1 end, "
                    "album collate nocase limit 1",
                    MUSIC_WHERE, esc, esc);
        staged_into(dq, rs_sql_rows, sql);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            const char *alb = P(r, REC_ALBUM);
            const char *who = P(r, REC_ALBUM_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_ALBUM;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", alb ? alb : "");
            tk_snprintf(rsq.sub, sizeof rsq.sub, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }

    /* 3. Top matching Song. */
    dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s "
                    "and (name like '%%%s%%' escape '\\' or filename like '%%%s%%' escape '\\') "
                    "order by case when name like '%s%%' escape '\\' then 0 else 1 end, "
                    "name collate nocase limit 1",
                    MUSIC_WHERE, esc, esc, esc);
        staged_into(dq, rs_sql_rows, sql);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            char tbuf[512];
            const char *who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_SONG;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", track_name(tbuf, sizeof tbuf, r));
            tk_snprintf(rsq.sub, sizeof rsq.sub, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }

    /* 4. Romaji / Hangul romanized fallback (Artist -> Album -> Song). */
    if (!romanize_ascii_query(q)) return;
    dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s and ifnull(%s,'')<>'' "
                    "and %s glob '*[^ -~]*' group by %s collate nocase order by %s collate nocase",
                    MUSIC_WHERE, acol, acol, acol, acol);
        rs_rom_append(dq, sql, acol, (void *)0, q, 1, RS_ROW_ARTIST, 2);
        if (!deque_size(dq)) rs_rom_append(dq, sql, acol, (void *)0, q, 1, RS_ROW_ARTIST, 1);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            const char *who = I(artist_type, 0) == 1 ? P(r, REC_ALBUM_ARTIST) : P(r, REC_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_ARTIST;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }
    dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s and ifnull(album,'')<>'' "
                    "and album glob '*[^ -~]*' "
                    "group by album collate nocase, ifnull(albumsonger,'') collate nocase "
                    "order by album collate nocase",
                    MUSIC_WHERE);
        rs_rom_append(dq, sql, "album", (void *)0, q, 1, RS_ROW_ALBUM, 2);
        if (!deque_size(dq)) rs_rom_append(dq, sql, "album", (void *)0, q, 1, RS_ROW_ALBUM, 1);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            const char *alb = P(r, REC_ALBUM);
            const char *who = P(r, REC_ALBUM_ARTIST);
            if (!who || !*who) who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_ALBUM;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", alb ? alb : "");
            tk_snprintf(rsq.sub, sizeof rsq.sub, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }
    dq = song_list();
    if (dq) {
        tk_snprintf(sql, sizeof sql,
                    "select * from songtable where %s "
                    "and (name glob '*[^ -~]*' or filename glob '*[^ -~]*') "
                    "order by name collate nocase",
                    MUSIC_WHERE);
        rs_rom_append(dq, sql, "name", "filename", q, 1, RS_ROW_SONG, 2);
        if (!deque_size(dq)) rs_rom_append(dq, sql, "name", "filename", q, 1, RS_ROW_SONG, 1);
        if (deque_size(dq) > 0) {
            void *r = deque_at(dq, 0);
            char tbuf[512];
            const char *who = P(r, REC_ARTIST);
            rsq.rec_list = dq;
            rsq.kind = RS_ROW_SONG;
            tk_snprintf(rsq.title, sizeof rsq.title, "%s", track_name(tbuf, sizeof tbuf, r));
            tk_snprintf(rsq.sub, sizeof rsq.sub, "%s", who ? who : "");
            return;
        }
        deque_destroy(dq);
    }
}

static void rsq_invalidate_strip(void) {
    if (!rsq.kb) return;
    rect_t dirty = { 0, 0, 375, 40 };
    widget_invalidate_force(rsq.kb, &dirty);
}

static int rsq_poll(const void *info) {
    (void)info;
    if (!rsq.kb || !rsq.edit) {
        rsq.poll_timer = 0;
        return 0;
    }
    if (!rsq_is_chinese(rsq.kb)) {
        char q[RS_QUERY_CAP] = "";
        widget_get_text_utf8(rsq.edit, q, sizeof q);
        if (strcmp(q, rsq.last_q)) {
            tk_snprintf(rsq.last_q, sizeof rsq.last_q, "%s", q);
            rsq_query_top(q);
            rsq_invalidate_strip();
        }
    }
    return 8; /* RET_REPEAT */
}

static int rsq_kb_gone(void *win, event_t *event) {
    (void)event;
    if (win != rsq.kb) return 0;
    stop_timer(&rsq.poll_timer);
    rsq_clear_match();
    rsq.kb = (void *)0;
    rsq.edit = (void *)0;
    rsq.last_q[0] = 0;
    return 0;
}

static int rsq_win_gone(void *win, event_t *event) {
    (void)event;
    if (win == rsq.win) rsq.win = (void *)0;
    return 0;
}

/* Activate live 1-line top-match preview when kb_default_t9 opens for search_dialog. */
void rotary_search_kb_open(widget_t *kb) {
    if (!kb || tk_strcmp(widget_get_prop_str(kb, "name", ""), "kb_default_t9")) return;
    input_method_t *im = input_method();
    widget_t *edit = im ? P(im, IM_WIDGET) : (void *)0;
    if (!edit || tk_strcmp(widget_get_prop_str(edit, "name", ""), "search_edit")) return;
    widget_t *owner = window_of(edit);
    if (!owner || tk_strcmp(widget_get_prop_str(owner, "name", ""), "search_dialog")) return;
    stop_timer(&rsq.poll_timer);
    rsq_clear_match();
    rsq.kb = kb;
    rsq.edit = edit;
    rsq.last_q[0] = 0;
    widget_on(kb, EVT_DESTROY, rsq_kb_gone, kb);
    rsq_poll((void *)0);
    rsq.poll_timer = timer_add(rsq_poll, (void *)0, RSQ_POLL_MS);
}

static int rsq_touch(event_t *event) {
    widget_t *wm = window_manager();
    if (!rsq.kb || !wm || window_manager_get_top_window(wm) != rsq.kb || !rsq.kind ||
        !rsq.rec_list || !deque_size(rsq.rec_list) || rsq_is_chinese(rsq.kb))
        return 0;
    int xy[2] = { I(event, EVENT_X), I(event, EVENT_Y) };
    widget_to_local(rsq.kb, xy);
    if (xy[0] < 14 || xy[0] >= 361 || xy[1] < 4 || xy[1] >= 36) return 0;
    int kind = rsq.kind;
    if (rsq.last_q[0]) rs_history_save(rsq.last_q);
    void *tmp = song_list();
    if (!tmp) return 1;
    _deque_push_back(tmp, deque_at(rsq.rec_list, 0));
    input_method_t *im = input_method();
    if (im) input_method_request(im, (void *)0);
    void *r = deque_at(tmp, 0);
    if (kind == RS_ROW_ARTIST)
        qm_goto_track(r, 0xf001, 0);
    else if (kind == RS_ROW_ALBUM)
        qm_goto_track(r, CLASS_ALBUMS, 1);
    else if (kind == RS_ROW_SONG)
        play_folder(tmp, 0, 0xf001);
    deque_destroy(tmp);
    return 1;
}

/* Handle direct taps on the Rotary Search header or QWERTY's 1-line live top-match strip. */
int rotary_search_touch(event_t *event) {
    if (!event || I(event, EVENT_TYPE) != EVT_POINTER_DOWN) return 0;
    if (rsq_touch(event)) return 1;
    if (!rotary_search_active() || !rs.hdr) return 0;
    int xy[2] = { I(event, EVENT_X), I(event, EVENT_Y) };
    widget_to_local(rs.hdr, xy);
    if (xy[0] < 0 || xy[0] >= I(rs.hdr, W_W) || xy[1] < 0 || xy[1] >= I(rs.hdr, W_H)) return 0;
    if (xy[1] < 44) {
        if (xy[0] >= 290) {
            rotary_search_switch_qwerty();
        } else if (rs.mode != RS_MODE_TYPING) {
            rs_enter_typing();
        }
        return 1;
    }
    /* Ribbon tap: map x to offset -5..+5 around center (187, pitch 34 px). */
    int dx = xy[0] - 187;
    int off = dx >= 0 ? (dx + 17) / 34 : -((-dx + 17) / 34);
    if (off < -5) off = -5;
    if (off > 5) off = 5;
    int target = (rs.slot + off) % RS_SLOT_COUNT;
    if (target < 0) target += RS_SLOT_COUNT;
    rs.slot = target;
    rs.mode = RS_MODE_TYPING;
    rs_activate_slot(target);
    return 1;
}

/* Draw crisp procedural glyphs for the ribbon and quick-switch buttons. */
static void draw_del_glyph(canvas_t *canvas, int cx, int cy, unsigned col) {
    stock_canvas_set_fill_color(canvas, col);
    canvas_fill_rect(canvas, cx - 7, cy, 2, 1);
    for (int i = 1; i < 6; ++i) {
        canvas_fill_rect(canvas, cx - 7 + i, cy - i, 2, 1);
        canvas_fill_rect(canvas, cx - 7 + i, cy + i, 2, 1);
    }
    canvas_fill_rect(canvas, cx - 2, cy - 6, 10, 2);
    canvas_fill_rect(canvas, cx - 2, cy + 5, 10, 2);
    canvas_fill_rect(canvas, cx + 6, cy - 6, 2, 13);
    canvas_fill_rect(canvas, cx + 2, cy, 2, 1);
    for (int i = 1; i <= 2; ++i) {
        canvas_fill_rect(canvas, cx + 2 - i, cy - i, 2, 1);
        canvas_fill_rect(canvas, cx + 2 + i, cy + i, 2, 1);
        canvas_fill_rect(canvas, cx + 2 - i, cy + i, 2, 1);
        canvas_fill_rect(canvas, cx + 2 + i, cy - i, 2, 1);
    }
}

static void draw_space_glyph(canvas_t *canvas, int cx, int cy, unsigned col) {
    stock_canvas_set_fill_color(canvas, col);
    canvas_fill_rect(canvas, cx - 8, cy + 2, 16, 2);
    canvas_fill_rect(canvas, cx - 8, cy - 2, 2, 6);
    canvas_fill_rect(canvas, cx + 6, cy - 2, 2, 6);
}

static void draw_down_glyph(canvas_t *canvas, int cx, int cy, unsigned col) {
    stock_canvas_set_fill_color(canvas, col);
    canvas_fill_rect(canvas, cx - 1, cy - 6, 3, 8);
    for (int i = 0; i < 5; ++i) canvas_fill_rect(canvas, cx - 4 + i, cy + 2 + i, 9 - 2 * i, 1);
}

static void draw_kbd_glyph(canvas_t *canvas, int cx, int cy, unsigned col) {
    stock_canvas_set_fill_color(canvas, col);
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 4; ++c) canvas_fill_rect(canvas, cx - 9 + c * 5, cy - 6 + r * 5, 3, 3);
    canvas_fill_rect(canvas, cx - 6, cy + 4, 12, 3);
}

static void draw_wheel_glyph(canvas_t *canvas, int cx, int cy, unsigned col) {
    rect_t outer = { cx - 8, cy - 8, 16, 16 };
    rect_t outer2 = { cx - 7, cy - 7, 14, 14 };
    rect_t dot = { cx - 3, cy - 3, 6, 6 };
    round_ring(canvas, &outer, 8, col);
    round_ring(canvas, &outer2, 7, col);
    fill_box(canvas, &dot, col, 3);
}

static void rs_paint_hdr(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);

    const scheme_t *S = scheme();
    int light = ipod_light();
    unsigned ground = neo_ground_rgb();
    unsigned pane = neo_pane_rgb();
    unsigned line = neo_hairline_rgb();
    unsigned accent = neo_accent_rgb();
    unsigned ink = light ? 0x111111u : 0xffffffu;
    unsigned muted = S->muted ? S->muted : light ? 0x6b7280u : 0x9a9fa8u;
    int rad = setting(SETTING_ROUNDED) ? 8 : 0;

    bar_rect(canvas, RGBA(ground), 0, 0, I(w, W_W), I(w, W_H));

    /* Query pill */
    rect_t box = { 16, 5, 270, 34 };
    fill_box(canvas, &box, RGBA(pane), rad);
    round_ring(canvas, &box, rad, RGBA(line));

    int tx = 26, max_tw = 248;
    int cursor_x = tx;
    if (rs.query[0]) {
        unsigned ws[RS_QUERY_CAP];
        wide_text(ws, RS_QUERY_CAP, rs.query);
        unsigned wlen = wide_len(ws);
        int px = 19, fpx = px;
        const char *face = theme_face(ws, (int)wlen, &fpx);
        canvas_set_font(canvas, face, (unsigned)fpx);
        int tw = (int)canvas_measure_text(canvas, ws, wlen);
        int old[4], clip[4];
        if (clip_within(canvas, old, clip, I(canvas, CANVAS_X) + tx - 2, I(canvas, CANVAS_Y) + 8,
                        max_tw + 8, 30)) {
            canvas_set_clip_rect(canvas, clip);
            int draw_x = tw > max_tw - 6 ? tx + (max_tw - 6) - tw : tx;
            stock_canvas_set_text_color(canvas, RGBA(ink));
            canvas_draw_text(canvas, ws, wlen, draw_x, 6 + (34 - fpx) / 2);
            canvas_set_clip_rect(canvas, old);
            cursor_x = draw_x + tw + 2;
        }
    } else {
        unsigned ws[64];
        wide_text(ws, 64, tr("Search library..."));
        unsigned wlen = wide_len(ws);
        int px = 15, fpx = px;
        const char *face = theme_face(ws, (int)wlen, &fpx);
        canvas_set_font(canvas, face, (unsigned)fpx);
        stock_canvas_set_text_color(canvas, RGBA(muted));
        canvas_draw_text(canvas, ws, wlen, tx + 4, 6 + (34 - fpx) / 2);
    }
    /* Crisp vertical cursor bar */
    bar_rect(canvas, RGBA(rs.mode == RS_MODE_TYPING ? accent : muted), cursor_x, 12, 2, 22);

    /* QWERTY quick-switch button (generous 62x36 target, 19 px clear of right glass curve) */
    rect_t kbtn = { 294, 4, 62, 36 };
    fill_box(canvas, &kbtn, RGBA(pane), rad);
    round_ring(canvas, &kbtn, rad, RGBA(line));
    draw_kbd_glyph(canvas, 325, 22, RGBA(ink));

    /* Horizontal 11-slot circular character ribbon */
    static const unsigned char fade[6] = { 0, 26, 46, 60, 72, 82 };
    int rrad = setting(SETTING_ROUNDED) ? 6 : 0;
    for (int off = -5; off <= 5; ++off) {
        int slot = (rs.slot + off) % RS_SLOT_COUNT;
        if (slot < 0) slot += RS_SLOT_COUNT;
        int cx = 187 + off * 34;
        int dist = off < 0 ? -off : off;
        unsigned col;
        if (off == 0) {
            rect_t pill = { cx - 17, 47, 34, 38 };
            if (rs.mode == RS_MODE_TYPING) {
                fill_box(canvas, &pill, RGBA(accent), rrad);
                col = 0xffffffffu;
            } else {
                fill_box(canvas, &pill, RGBA(pane), rrad);
                round_ring(canvas, &pill, rrad, RGBA(line));
                col = RGBA(muted);
            }
        } else {
            unsigned base = (slot == RS_SLOT_DONE && rs.clickable == 0) ? muted : ink;
            col = RGBA(mix(base, ground, fade[dist], 100));
        }
        if (slot == RS_SLOT_DEL) {
            draw_del_glyph(canvas, cx, 66, col);
        } else if (slot == RS_SLOT_SPACE) {
            draw_space_glyph(canvas, cx, 66, col);
        } else if (slot == RS_SLOT_DONE) {
            draw_down_glyph(canvas, cx, 66, col);
        } else {
            char ch[2] = { rs_slot_char(slot), 0 };
            unsigned ws[4];
            wide_text(ws, 4, ch);
            int px = off == 0 ? 21 : 19, fpx = px;
            const char *face = theme_face(ws, 1, &fpx);
            rect_t cr = { cx - 17, 47, 34, 38 };
            final_text(canvas, face, ws, &cr, (unsigned)fpx, col);
        }
    }

    /* Bottom 1 px hairline divider */
    bar_rect(canvas, RGBA(line), 0, I(w, W_H) - 1, I(w, W_W), 1);

    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}

static void rs_paint_band(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    int rw = I(w, W_W), rh = I(w, W_H);
    unsigned bg = 0, line = 0, ink = 0;
    neo_band_colors(&bg, &line, &ink);
    neo_paint_band(canvas, rw, rh);
    widget_t *lbl = widget_count_children(w) ? widget_get_child(w, 0) : (void *)0;
    const unsigned *ws = lbl ? widget_get_text(lbl) : (void *)0;
    unsigned len = ws ? wide_len(ws) : 0;
    if (len) {
        int px = 17;
        const char *face = theme_face(ws, (int)len, &px);
        canvas_set_font(canvas, face, (unsigned)px);
        stock_canvas_set_text_color(canvas, ink);
        canvas_draw_text(canvas, ws, len, 16, (rh - px) / 2);
    }
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}

static void rs_paint_toggle(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned raw = ui_ink_raw(1);
    int kw = I(w, W_W), kh = I(w, W_H);
    int light = ipod_light();
    unsigned pane = neo_pane_rgb();
    unsigned line = neo_hairline_rgb();
    unsigned ink = light ? 0x111111u : 0xffffffu;
    int rad = setting(SETTING_ROUNDED) ? 8 : 0;
    rect_t r = { 0, 0, kw, kh };
    fill_box(canvas, &r, RGBA(pane), rad);
    round_ring(canvas, &r, rad, RGBA(line));
    draw_wheel_glyph(canvas, kw / 2, kh / 2, RGBA(ink));
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
}

static void rs_paint_hint(widget_t *w, canvas_t *canvas) {
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    const scheme_t *S = scheme();
    int light = ipod_light();
    unsigned ground = neo_ground_rgb();
    unsigned muted = S->muted ? S->muted : light ? 0x6b7280u : 0x9a9fa8u;
    bar_rect(canvas, RGBA(ground), 0, 0, I(w, W_W), I(w, W_H));
    static const char *const lines[3] = {
        N_("Turn wheel to spell"),
        N_(">> to result"),
        N_("<< as Backspace"),
    };
    int y0 = 56, step = 28;
    for (int i = 0; i < 3; ++i) {
        unsigned ws[64];
        wide_text(ws, 64, tr(lines[i]));
        unsigned wlen = wide_len(ws);
        int px = 16, fpx = px;
        const char *face = theme_face(ws, (int)wlen, &fpx);
        rect_t r = { 16, y0 + i * step, I(w, W_W) - 32, 24 };
        final_text(canvas, face, ws, &r, (unsigned)fpx, RGBA(muted));
    }
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}

static void rsq_paint_strip(widget_t *kb, canvas_t *canvas) {
    if (!kb || kb != rsq.kb || !rsq.last_q[0] || rsq_is_chinese(kb)) return;
    void *lcd = P(canvas, CANVAS_LCD);
    if (!lcd) return;
    unsigned saved_fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned saved_text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    unsigned raw = ui_ink_raw(1);
    const scheme_t *S = scheme();
    int light = ipod_light();
    unsigned pane = neo_pane_rgb();
    unsigned line = neo_hairline_rgb();
    unsigned accent = neo_accent_rgb();
    unsigned ink = light ? 0x111111u : 0xffffffu;
    unsigned muted = S->muted ? S->muted : light ? 0x6b7280u : 0x9a9fa8u;
    int rad = setting(SETTING_ROUNDED) ? 8 : 0;

    rect_t box = { 14, 4, 347, 32 };
    fill_box(canvas, &box, RGBA(pane), rad);
    round_ring(canvas, &box, rad, RGBA(line));

    if (!rsq.kind) {
        unsigned ws[32];
        wide_text(ws, 32, tr("No results"));
        int px = 14, fpx = px;
        const char *face = theme_face(ws, (int)wide_len(ws), &fpx);
        final_text(canvas, face, ws, &box, (unsigned)fpx, RGBA(muted));
    } else {
        const char *tag = rsq.kind == RS_ROW_ARTIST  ? tr("Artist")
                          : rsq.kind == RS_ROW_ALBUM ? tr("Album")
                                                     : tr("Song");
        rect_t badge = { 21, 10, 52, 20 };
        fill_box(canvas, &badge, RGBA(accent), setting(SETTING_ROUNDED) ? 6 : 0);
        unsigned bws[24];
        wide_text(bws, 24, tag);
        int bpx = 12, bfpx = bpx;
        const char *bface = theme_face(bws, (int)wide_len(bws), &bfpx);
        final_text(canvas, bface, bws, &badge, (unsigned)bfpx, 0xffffffffu);

        char full[300];
        if (rsq.sub[0])
            tk_snprintf(full, sizeof full, "%s \xc2\xb7 %s", rsq.title, rsq.sub);
        else
            tk_snprintf(full, sizeof full, "%s", rsq.title);
        unsigned tws[160];
        wide_text(tws, 160, full);
        unsigned tlen = wide_len(tws);
        int tpx = 15, tfpx = tpx;
        const char *tface = theme_face(tws, (int)tlen, &tfpx);
        int tx = 81, max_w = 256;
        int old[4], clip[4];
        if (clip_within(canvas, old, clip, I(canvas, CANVAS_X) + tx, I(canvas, CANVAS_Y) + 6, max_w,
                        28)) {
            canvas_set_clip_rect(canvas, clip);
            canvas_set_font(canvas, tface, (unsigned)tfpx);
            stock_canvas_set_text_color(canvas, RGBA(ink));
            canvas_draw_text(canvas, tws, tlen, tx, 4 + (32 - tfpx) / 2);
            canvas_set_clip_rect(canvas, old);
        }
        /* Right chevron '>' */
        int cx = 344, cy = 20;
        stock_canvas_set_fill_color(canvas, RGBA(accent));
        for (int i = 0; i < 5; ++i) {
            canvas_fill_rect(canvas, cx + i, cy - 4 + i, 2, 1);
            canvas_fill_rect(canvas, cx + i, cy + 4 - i, 2, 1);
        }
    }
    ui_ink_raw(raw);
    stock_canvas_set_fill_color(canvas, saved_fill);
    stock_canvas_set_text_color(canvas, saved_text);
}

/* Paint Neo status bar on search_dialog (in ringnav_paint_bg). */
void rotary_search_paint_qwerty(widget_t *w, canvas_t *canvas) {
    if (!w || !canvas || !P(canvas, CANVAS_LCD)) return;
    if (w == rsq.win) {
        unsigned saved_fill = (unsigned)I(P(canvas, CANVAS_LCD), LCD_FILL_COLOR);
        paint_bar(w, canvas);
        stock_canvas_set_fill_color(canvas, saved_fill);
    }
}

/* Paint the 1-line live top-match strip over kb_default_t9's empty top band (in ringnav_paint,
 * after children so an opaque candidates child on Minimal can never cover it). */
void rotary_search_paint_strip(widget_t *w, canvas_t *canvas) {
    if (w && w == rsq.kb && canvas && P(canvas, CANVAS_LCD)) rsq_paint_strip(w, canvas);
}

/* Paint hook called from ringnav_paint_bg for header, section bands, 3-line hint, and QWERTY's
 * Rotary quick-switch button. Returns 1 when w's background was fully painted here. */
int rotary_search_paint(widget_t *w, canvas_t *canvas) {
    if (!w || !canvas || !P(canvas, CANVAS_LCD)) return 0;
    if (rs.page && w == rs.hdr) {
        rs_paint_hdr(w, canvas);
        return 1;
    }
    if (rs.page && widget_get_prop_int(w, RS_HINT_PROP, 0)) {
        rs_paint_hint(w, canvas);
        return 1;
    }
    if (rs.page && widget_get_prop_int(w, RS_BAND_PROP, 0)) {
        rs_paint_band(w, canvas);
        return 1;
    }
    if (widget_get_prop_int(w, RS_TOGGLE_PROP, 0)) {
        rs_paint_toggle(w, canvas);
        return 1;
    }
    return 0;
}

static int rsq_auto_open(void *ctx, event_t *event) {
    (void)event;
    widget_t *win = (widget_t *)ctx;
    if (!win || win != rsq.win) return 7;
    widget_t *edit = widget_lookup(win, "search_edit", 1);
    if (edit) {
        widget_set_prop_int(edit, "select_none_when_focused", 1);
        widget_set_focused(edit, 1);
        input_method_request(input_method(), edit);
    }
    return 7; /* RET_REMOVE: open keyboard once on initial Search entry */
}

static int rs_toggle_click(void *ctx, event_t *event) {
    (void)event;
    rotary_search_from_qwerty((widget_t *)ctx);
    return 0;
}

/* Attach the Rotary quick-switch button to stock search_dialog (called in ringnav_search_init),
 * set the clean "Search library..." placeholder, and under Neo place the bar below the 26 px
 * status bar so the status bar stays visible while typing. */
void rotary_search_attach_qwerty(widget_t *win) {
    if (!win) return;
    rsq.win = win;
    widget_on(win, EVT_DESTROY, rsq_win_gone, win);

    widget_t *edit = widget_lookup(win, "search_edit", 1);
    if (edit) widget_set_prop_str(edit, "tips", tr("Search library..."));

    int btn_y = 27;
    {
        widget_t *c;
        /* Remove '<' back button: hardware Return on the wheel already exits Search, freeing
         * width so the Rotary switch pill sits well clear of the right curved glass edge. */
        if ((c = widget_lookup(win, "view_navbar", 1))) {
            widget_set_visible(c, 0, 0);
            widget_set_enable(c, 0);
        }
        if ((c = widget_lookup(win, "list_item_search", 1))) {
            widget_move_resize(c, 16, 28, 270, 34);
            if (edit) widget_move_resize(edit, 0, 0, 270, 34);
            widget_t *gl = widget_lookup(c, "img_search", 1);
            if (gl) widget_move_resize(gl, 0, 0, 34, 34);
        }
        if ((c = widget_lookup(win, "view", 1))) {
            widget_move_resize(c, 0, 62, 375, 258);
            widget_t *lv = widget_lookup(c, "list_view", 1);
            if (lv) widget_resize(lv, 375, 208);
        }
        if ((c = widget_lookup(win, "tab_control", 1))) {
            widget_move_resize(c, 0, 62, 375, 258);
            widget_t *pg = widget_lookup(c, "pages", 1);
            if (pg) {
                widget_set_self_layout_params(pg, "0", "40", "375", "218");
                widget_move_resize(pg, 0, 40, 375, 218);
            }
        }
        if ((c = widget_lookup(win, "view_tip", 1))) widget_move_resize(c, 0, 62, 375, 258);
    }

    widget_t *btn = widget_lookup(win, "_q2_rs_btn", 0);
    if (!btn) {
        btn = button_create(win, 294, btn_y, 62, 36);
        if (btn) {
            widget_set_name(btn, "_q2_rs_btn");
            widget_set_prop_int(btn, "style:normal:bg_color", 0);
            widget_set_prop_int(btn, "style:pressed:bg_color", 0);
            widget_set_prop_int(btn, "style:over:bg_color", 0);
            widget_set_prop_int(btn, "style:focused:bg_color", 0);
            widget_set_prop_int(btn, "style:normal:border_color", 0);
            prop(btn, RS_TOGGLE_PROP, 1);
            widget_on(btn, EVT_CLICK, rs_toggle_click, win);
        }
    } else {
        widget_move_resize(btn, 294, btn_y, 62, 36);
    }
    const char *pending = rotary_search_take_pending();
    if (pending && *pending && edit) widget_set_text_utf8(edit, pending);
    widget_on(win, EVT_WINDOW_OPEN, rsq_auto_open, win);
}
