/* Library -> Albums list subtext: displays "Year · Artist" (e.g. "2016 · Various Artists")
 * on the second line of each album list row when the album has a valid year tag, falling back
 * to "Artist" for undated albums.
 *
 * coverflow.c's ALBUM_SQL populates REC_YEAR on each album record in p_deque_showlist.
 * ringnav_album_label tags the list row's artist label once at row creation; album_meta_sync
 * formats its displayed text before stock paints it, leaving REC_ARTIST untouched so Go to
 * Artist, art keys and album hashes keep the raw artist string. */
#include "navigation.h"

#define ALBUM_SUB_PROP "_q2_alb_sub"

/* Called from ringnav_album_label when stock creates an album row's label.
 * Only list mode's artist label is tagged; grid cells (album_modetype != 0) are untouched. */
void album_meta_tag(widget_t *label) {
    if (!label || I(album_modetype, 0)) return;
    prop(label, ALBUM_SUB_PROP, 1);
}

/* Format "YYYY · Artist" (or "YYYY" when artist is empty) into out; returns 1 if written. */
int album_meta_format(char *out, unsigned cap, int year, const char *artist) {
    if (!out || cap < 8 || year <= 0 || year >= 10000) return 0;
    if (artist && *artist)
        tk_snprintf(out, cap, "%d \xc2\xb7 %s", year, artist);
    else
        tk_snprintf(out, cap, "%d", year);
    return 1;
}

/* Called from ringnav_paint_bg before stock paints a widget. Prepends "Year · " to tagged
 * album list artist labels when the bound show-list entry has a valid year. */
void album_meta_sync(widget_t *w) {
    if (!w || !widget_get_prop_int(w, ALBUM_SUB_PROP, 0)) return;
    if (I(album_modetype, 0) || I(g_class_type, 0) != CLASS_ALBUMS) return;
    widget_t *row = P(w, W_PARENT);
    for (int depth = 0; row && depth < 4; ++depth, row = P(row, W_PARENT))
        if (!tk_strcmp(widget_get_type(row), "table_row")) break;
    if (!row || tk_strcmp(widget_get_type(row), "table_row")) return;
    unsigned idx = (unsigned)I(row, ROW_INDEX);
    void *list = P(p_deque_showlist, 0);
    if (!list || idx >= deque_size(list)) return;
    void *r = deque_at(list, idx);
    int year = r ? I(r, REC_YEAR) : 0;
    if (year <= 0 || year >= 10000) return;
    char prefix[16], cur[256], out[280];
    tk_snprintf(prefix, sizeof prefix, "%d \xc2\xb7 ", year);
    unsigned plen = strlen(prefix);
    cur[0] = 0;
    widget_get_text_utf8(w, cur, sizeof cur);
    if (!strncmp(cur, prefix, plen)) return;
    /* Already formatted as bare year when artist was empty. */
    char bare[16];
    tk_snprintf(bare, sizeof bare, "%d", year);
    if (!strcmp(cur, bare)) return;
    if (album_meta_format(out, sizeof out, year, cur)) widget_set_text_utf8(w, out);
}
