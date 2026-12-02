/* Display → Appearance → Shortcut's picker (navigation.c ringnav_display, as Theme's): the fixed
 * music targets, the chosen one checked. A press saves it (shortcut_set), lays Home out again,
 * writes the Shortcut row's label and goes back. */
#include "navigation.h"

void coverflow_home_layout(void); /* coverflow.c */

static int shortcut_pick(void *ctx, event_t *event) {
    int c = (int)(long)ctx;
    shortcut_set(c);
    coverflow_home_layout();
    setting_text(SETTING_SHORTCUT);
    navigator_back();
    return 0;
}

static void pick_row(widget_t *view, int on, const char *name, int ctx) {
    widget_set_text_utf8(
        list_row(view, on ? "select" : "unselect", shortcut_pick, (void *)(long)ctx), name);
}

void shortcut_rows(widget_t *view) {
    /* Favourites, Shuffle, Playlists, Artists, Albums, Podcasts, Audiobooks, None */
    static const unsigned char fixed[] = { 3, 5, 7, 1, 2, 8, 9, SHORTCUT_NONE };
    int s = shortcut();
    for (unsigned k = 0; k < sizeof fixed; ++k)
        pick_row(view, s == fixed[k], tr(shortcut_names[fixed[k]]), fixed[k]);
}
