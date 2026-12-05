/* The theme engine: Light Mode's flip, the themes table, the settings it reads, accent(), theme(),
 * scheme() and the accent's tones. */
#include "navigation.h"

/* A setting under section in the stock config.ini, a decimal 0 to n - 1 (write_int_config writes
 * them so), else def (a missing key too): toolsReadConfig(path, section, key, out, default) copies
 * the value, or the default. */
int config_value(const char *section, const char *key, int n, int def) {
    char s[256] = "", d[12];
    tk_snprintf(d, sizeof d, "%d", def);
    toolsReadConfig("/mnt/data/config.ini", section, key, s, d);
    int v = 0, i = 0;
    for (; i < 3 && s[i] >= '0' && s[i] <= '9'; ++i) v = v * 10 + s[i] - '0';
    return i && !s[i] && v < n ? v : def;
}

/* Single-pass buffered INI reader for boot setting sweeps (settings_read, pod_settings) and
 * no-op write checks (system.c). Falls back to config_value() when path cannot be opened. */
#define INI_BUF_MAX 32768u
void ini_buf_open(ini_buf_t *ini, const char *path) {
    ini->buf = 0;
    ini->len = 0;
    void *f = fopen(path, "rb");
    if (!f) return;
    unsigned cap = 4096, len = 0;
    char *p = calloc(1, cap + 1);
    while (p) {
        unsigned n = (unsigned)fread(p + len, 1, cap - len, f);
        len += n;
        if (len < cap) {
            if (ferror(f)) {
                free(p);
                p = 0;
            }
            break;
        }
        if (cap >= INI_BUF_MAX) {
            free(p);
            p = 0;
            break;
        }
        unsigned next = cap * 2;
        if (next > INI_BUF_MAX) next = INI_BUF_MAX;
        char *q = realloc(p, next + 1);
        if (!q) {
            free(p);
            p = 0;
            break;
        }
        p = q;
        cap = next;
    }
    fclose(f);
    if (p) {
        p[len] = 0;
        ini->buf = p;
        ini->len = len;
    }
}

void ini_buf_close(ini_buf_t *ini) {
    free(ini->buf);
    ini->buf = 0;
    ini->len = 0;
}

int ini_buf_get(const ini_buf_t *ini, const char *section, const char *key, const char **val,
                unsigned *vlen) {
    if (!ini || !ini->buf) return 0;
    unsigned slen = strlen(section), klen = strlen(key);
    int in_sec = 0;
    const char *p = ini->buf, *end = ini->buf + ini->len;
    while (p < end) {
        const char *nl = p;
        int nul = 0;
        while (nl < end && *nl != '\n') {
            if (!*nl) nul = 1;
            ++nl;
        }
        if (!nul) {
            const char *a = p, *b = nl;
            while (a < b && (*a == ' ' || *a == '\t')) ++a;
            while (b > a && (b[-1] == '\r' || b[-1] == ' ' || b[-1] == '\t')) --b;
            if (a < b && *a == '[') {
                const char *rb = a + 1;
                while (rb < b && *rb != ']') ++rb;
                in_sec =
                    rb < b && (unsigned)(rb - (a + 1)) == slen && !memcmp(a + 1, section, slen);
            } else if (in_sec && a < b && *a != '#' && *a != ';') {
                const char *eq = a;
                while (eq < b && *eq != '=') ++eq;
                if (eq < b) {
                    const char *ke = eq;
                    while (ke > a && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
                    if ((unsigned)(ke - a) == klen && !memcmp(a, key, klen)) {
                        const char *va = eq + 1;
                        while (va < b && (*va == ' ' || *va == '\t')) ++va;
                        *val = va;
                        *vlen = (unsigned)(b - va);
                        return 1;
                    }
                }
            }
        }
        p = nl < end ? nl + 1 : end;
    }
    return 0;
}

int ini_buf_value(const ini_buf_t *ini, const char *section, const char *key, int n, int def) {
    if (!ini || !ini->buf) return config_value(section, key, n, def);
    const char *va = 0;
    unsigned vlen = 0;
    if (!ini_buf_get(ini, section, key, &va, &vlen)) return def;
    int v = 0;
    unsigned i = 0;
    for (; i < 3 && i < vlen && va[i] >= '0' && va[i] <= '9'; ++i) v = v * 10 + va[i] - '0';
    return i && i == vlen && v < n ? v : def;
}

/* Light Mode (docs/ipod.md#light-mode): a neutral colour, its channels within LIGHT_SPREAD, flipped
 * per channel from black to the light half's paper and white to its ink (LIGHT_PAPER and LIGHT_INK
 * unless the scheme sets them), each channel to the paper's own; any other hue, and the alpha byte,
 * as they are. flip takes a color_t, flip_rgb a 0xRRGGBB. */
int neutral(unsigned c) {
    unsigned hi = 0, lo = 255;
    for (int s = 0; s < 24; s += 8) {
        unsigned v = c >> s & 255;
        hi = v > hi ? v : hi;
        lo = v < lo ? v : lo;
    }
    return hi - lo <= LIGHT_SPREAD;
}
/* v from paper (0) to ink (255), either lighter: Q2 Theme Studio's flip, truncated as it is */
unsigned flip_v(unsigned v, unsigned paper, unsigned ink) {
    return (unsigned)((int)paper + (int)v * ((int)ink - (int)paper) / 255);
}
static const scheme_t *light_row(void);
/* c's channels each against the paper's own: rgb, c is a 0xRRGGBB, else a color_t (red low).
 * Inlined into both: -Oz would call it, and ui_ink flips every colour a light page draws. */
static inline __attribute__((always_inline)) unsigned flip_in(unsigned c, int rgb) {
    if (!neutral(c)) return c;
    const scheme_t *S = light_row();
    unsigned ink = S->ink & 255, out = c & 0xff000000u;
    for (int s = 0; s < 24; s += 8)
        out |= flip_v(c >> s & 255, S->paper >> (rgb ? s : 16 - s) & 255, ink) << s;
    return out;
}
unsigned flip(unsigned c) { return flip_in(c, 0); }
unsigned flip_rgb(unsigned c) { return flip_in(c, 1); }
unsigned flip_if(int on, unsigned c) { return on ? flip_rgb(c) : c; }
/* The grey whose flip is v, by the paper's mean channel and the ink; v itself unflipped. */
unsigned unflip(unsigned v) {
    if (!ipod_paper()) return v;
    const scheme_t *S = light_row();
    int p = (int)((S->paper >> 16) + (S->paper >> 8 & 255) + (S->paper & 255)) / 3;
    int d = (int)(S->ink & 255) - p;
    if (!d) return v;
    int u = ((int)v - p) * 255 / d;
    return (unsigned)(u < 0 ? 0 : u > 255 ? 255 : u);
}

/* Every colour the payload draws passes here (peq.h wraps the canvas setters), as stock's pass
 * the style and image hooks: flipped in Light Mode. A clear colour stays 0: stock tests for it
 * (Now Playing's slider draws no dragger under a #00000000 border). */
unsigned ui_ink(unsigned c) {
    if (st.raw_ink || !(c >> 24)) return c;
    if (ipod_paper()) return flip(c);
    return neo_dark_map(c);
}
/* Sets whether ui_ink leaves colours alone (final colours follow); the last setting, to restore. */
unsigned ui_ink_raw(unsigned raw) {
    unsigned old = st.raw_ink;
    st.raw_ink = raw;
    return old;
}

/* The 0xRRGGBB j/n of the way from one color to another, per channel. Shared with visualizer.c. */
unsigned mix(unsigned from, unsigned to, int j, int n) {
    unsigned c = 0;
    for (int s = 0; s < 24; s += 8)
        c |= (unsigned)(((int)(from >> s & 255) * (n - j) + (int)(to >> s & 255) * j) / n) << s;
    return c;
}

/* The Accent, Home, Battery and Theme settings; each theme keeps its own accent
 * (docs/ipod.md#display-settings). */
static const unsigned accents[][5] = { ACCENTS };
_Static_assert(sizeof accents / sizeof *accents == ACCENT_N, "one accent per ACCENTS row");
const char *const accent_names[] = { N_("Accent: Graphite"), N_("Accent: Crimson"),
                                     N_("Accent: Tidal"),    N_("Accent: Champagne"),
                                     N_("Accent: Cobalt"),   N_("Accent: Tangerine"),
                                     N_("Accent: Plum"),     N_("Accent: Ivory"),
                                     N_("Accent: Green") };
_Static_assert(sizeof accent_names / sizeof *accent_names == ACCENT_N, "one name per ACCENTS row");
_Static_assert(sizeof st.setting_label / sizeof *st.setting_label == SETTING_OWN + THEME_KEYS,
               "one label per Display row");
#include "themes.inc" /* tools/theme.py, from assets/themes/<id>/theme.xml */
_Static_assert(DRIFT_TEXELS >= 4 * (375 - HOME_SPLIT_W) * CLIENT_H_MAX,
               "Home drift frame fits every set");
#if __SIZEOF_POINTER__ == 4 /* the Q2's layout; test/fw's 64-bit build has its own */
_Static_assert(__builtin_offsetof(theme_t, geom) == THEME_GEOM_OFF, "test/patch.py's set_geom");
_Static_assert(__builtin_offsetof(theme_t, motion) == THEME_MOTION_OFF && sizeof(motion_t) == 8 &&
                   __builtin_offsetof(theme_t, recall_ms) == THEME_MOTION_OFF + MOTION_N * 8 &&
                   __builtin_offsetof(theme_t, bump_px) == THEME_MOTION_OFF + MOTION_N * 8 + 2,
               "test/patch.py's set_motion, set_recall and set_bump");
_Static_assert(__builtin_offsetof(scheme_t, mode) == SCHEME_MODE_OFF, "test/patch.py patches it");
#endif
/* A value of the set theme_boot wrote (st.geom), never the live theme's: V_BAR, ... */
int geom_val(int v) { return geom_vals[st.geom][v]; }
int client_h(void) { return 320 - geom_val(V_BAR); }
/* The Display rows' settings, by ringnav_display's index: 0 Accent, 1 Home (0 Split, 1 Full,
 * 2 Carousel), 2 Battery, 3 Theme, 4 Shortcut, 5 Corners, 6 Light Mode, 7 Smart Awake, 8 Centred
 * Now Playing, 9 Click With Headphones (Controls, under Key Tone), 10 Single Press Scrub, 11 Time
 * in Title; 12 on: a theme's own options, SETTING_OWN + k for theme_keys[k]. */
static const char *const setting_keys[] = { "ACCENT",    "HOME",      "BATTERY",     "THEME",
                                            "SHORTCUT",  "ROUNDED",   "LIGHT",       "KEEPLIT",
                                            "NPCENTRED", "KEYTONEHP", "SCRUBSINGLE", "TIMETITLE" };
const int setting_counts[] = { SETTING_N_ACCENT,
                               SETTING_N_HOME,
                               SETTING_N_BATTERY,
                               THEME_N,
                               SETTING_N_SHORTCUT,
                               SETTING_N_CORNERS,
                               SETTING_N_LIGHT,
                               2,
                               SETTING_N_NP_LAYOUT,
                               2,
                               2,
                               2 };
int *const setting_values[] = { &st.accent,     &st.home,       &st.battery,      &st.theme,
                                &st.shortcut,   &st.rounded,    &st.light,        &st.keep_lit,
                                &st.np_centred, &st.keytone_hp, &st.scrub_single, &st.time_title };
/* An option's value and config key: the accent's are the theme's own, an own option's st.own[] and
 * theme_keys[], the rest setting_values'. */
int *option_slot(const theme_t *T, int setting) {
    return setting == SETTING_ACCENT ? T->accent_slot
           : setting >= SETTING_OWN  ? &st.own[setting - SETTING_OWN]
                                     : setting_values[setting];
}
const char *option_key(const theme_t *T, int setting) {
    return setting == SETTING_ACCENT ? T->accent_key
           : setting >= SETTING_OWN  ? theme_keys[setting - SETTING_OWN].key
                                     : setting_keys[setting];
}
/* The option bound to setting, or NULL. */
const option_t *option_of(const theme_t *T, int setting) {
    for (int k = 0; k < T->n_opts; ++k)
        if (T->opts[k].setting == setting) return &T->opts[k];
    return (void *)0;
}
/* The local time now into buf (struct tm: tm_sec @0, tm_min @4, tm_hour @8), or 0 when the clock
 * cannot be read. */
const int *clock_now(int *buf) {
    long long wall = wall_time();
    long now = clock_back(wall);
    return wall == -1 ? (void *)0 : localtime_r(&now, buf);
}
/* Light Mode's Auto (LIGHT=2) is light from 7:00 to 19:00 by the clock. clock_show applies it each
 * minute: when Auto crosses either time it drops the cached images (ringnav_image_add bakes the
 * mode into them) and repaints, as setting_click does. */
#define LIGHT_FROM 7
#define LIGHT_UNTIL 19
int light_day(const int *tm) { return tm && tm[2] >= LIGHT_FROM && tm[2] < LIGHT_UNTIL; }
/* Night Shift's Auto (nightshift.c) is on while Light Mode's would be dark, 19:00 to 7:00, and
 * off while the clock cannot be read. */
int clock_night(void) {
    int buf[11];
    const int *tm = clock_now(buf);
    return tm && !light_day(tm);
}
void light_apply(const int *tm) {
    if (st.light != 2 || light_day(tm) == st.light_day) return;
    st.light_day = !st.light_day;
    np_fill(0);
    text_inks(window_manager());
    image_manager_unload_all(image_manager());
    widget_invalidate_force(window_manager(), (void *)0);
}
/* accent()'s first call: the [IPOD] keys. Its own function, so accent()'s every later call (each
 * colour Light Mode flips asks twice: ipod_light(), scheme()) skips this frame. */
__attribute__((noinline)) static void settings_read(void) {
    ini_buf_t ini;
    ini_buf_open(&ini, "/mnt/data/config.ini");
    /* Shortcut has no key, its default is none (see shortcut()); Rounded's is Round under Minimal;
     * Light's is dark, 2 Auto; Time in Title's is the clock; the rest are off unless chosen. */
    for (int i = 0; i < SETTING_OWN; ++i)
        *setting_values[i] = ini_buf_value(&ini, "IPOD", setting_keys[i], setting_counts[i],
                                           i == 3   ? 2
                                           : i == 4 ? SETTING_N_SHORTCUT
                                           : i == 5 ? !st.theme
                                                    : i == 11);
    st.minimal_accent =
        ini_buf_value(&ini, "IPOD", "MINIMAL_ACCENT", ACCENT_N, 0); /* Graphite, its preset */
    /* the themes' own keys, after the thirteen, in table order */
    for (int k = 0; k < THEME_KEYS; ++k)
        st.own[k] =
            ini_buf_value(&ini, "IPOD", theme_keys[k].key, theme_keys[k].n, theme_keys[k].def);
    ini_buf_close(&ini);
    /* A stored value outside an option's values reads as its default (Classic's Ivory: Classic
     * Blue), the key untouched. A payload key is every theme's: only the live theme's reading
     * counts. */
    for (int t = 0; t < THEME_N; ++t)
        for (int k = 0; k < themes[t].n_opts; ++k) {
            const option_t *o = &themes[t].opts[k];
            int *v = option_slot(&themes[t], o->setting);
            if (o->values && o->def >= 0 && !(o->values >> *v & 1) &&
                (t == st.theme || o->setting == SETTING_ACCENT))
                /* NOLINTNEXTLINE(bugprone-signed-char-misuse): def >= 0 is tested */
                *v = o->def;
        }
    int buf[11];
    st.light_day = light_day(clock_now(buf));
    st.settings_read = 1;
}
int accent(void) {
    if (!st.settings_read) settings_read();
    return *themes[st.theme].accent_slot;
}
const theme_t *theme(void) {
    accent();
    return &themes[st.theme];
}
/* 1 for scheme v's light half: its mode, else Light Mode (Auto: light_day), which reads 0 where
 * the theme does not declare it (setting()'s rule). The dark row's mode: both carry it. */
static int light_on(const theme_t *T, int v) {
    int m = T->schemes[v].mode;
    return m == SCHEME_LIGHT || (m == SCHEME_DERIVE && !(T->undeclared >> SETTING_LIGHT & 1) &&
                                 (st.light == 2 ? st.light_day : st.light));
}
/* The half Light Mode picks; Minimal's two halves are one row. */
const scheme_t *scheme(void) {
    int v = accent();
    const theme_t *T = &themes[st.theme];
    const scheme_t *s = &(light_on(T, v) ? T->light : T->schemes)[v];
    if (T->painter[PAINT_SELECTION] == SEL_NEO) s = neo_scheme_row(s);
    return s;
}
/* scheme() for code that runs only where the flip is on (flip, red_map's light term), so after
 * ipod_light()'s accent(): the light row without a second accent() and light_on() on these
 * per-colour paths (a Classic folder paint sets ~470 colours). */
static const scheme_t *light_row(void) {
    const theme_t *T = &themes[st.theme];
    const scheme_t *s = &T->light[*T->accent_slot];
    if (T->painter[PAINT_SELECTION] == SEL_NEO) s = neo_scheme_row(s);
    return s;
}
/* An option the theme does not declare reads 0, its stored key untouched (ponytail: 0 is every
 * hidden option's value today; a theme hiding Home or Battery needs a value per bit). */
int setting(int i) {
    accent();
    return themes[st.theme].undeclared >> i & 1 ? 0 : *setting_values[i];
}
/* A theme's own choice (OWN_*): its stored value while the theme offers it, else 0.
 * Bitmask cached per theme so hot paint paths skip the 16-entry option_of() scan. */
static struct {
    int theme_p1;
    unsigned mask;
} own_cache __attribute__((section(".scratch")));
static int theme_own(int k) {
    const theme_t *T = theme();
    if (own_cache.theme_p1 != st.theme + 1) {
        unsigned m = 0;
        for (int i = 0; i < T->n_opts; ++i)
            if (T->opts[i].setting >= SETTING_OWN && T->opts[i].setting - SETTING_OWN < 32)
                m |= 1u << (T->opts[i].setting - SETTING_OWN);
        own_cache.mask = m;
        own_cache.theme_p1 = st.theme + 1;
    }
    return (unsigned)k < 32 && (own_cache.mask >> k & 1u) ? st.own[k] : 0;
}
/* Classic's Home in Split (coverflow.c): Library on Home and Row Preview */
int home_lib_on(void) { return theme_own(OWN_HOMELIB); }
int row_preview_on(void) { return theme_own(OWN_ROWPREVIEW); }
/* Show Wordmark: Home's title in Classic's bar, on unless chosen (coverflow_home_title) */
int show_q2pod(void) { return theme_own(OWN_SHOWQ2POD); }
/* RockWheel Neo options (assets/themes/neo/theme.xml) */
int neo_color(void) { return theme_own(OWN_NEO_COLOR); }
int neo_tint(void) { return theme_own(OWN_NEO_TINT); }
int cover_colors_mode(void) { return theme_own(OWN_COVER_COLORS); }
int angled_cover_on(void) { return theme_own(OWN_ANGLED_COVER); }
int np_format_on(void) { return theme_own(OWN_NP_FORMAT); }
const char *const np_pages[] = { "playing_page", "playing_page_stock" }; /* [NP_*] */
_Static_assert(sizeof np_pages / sizeof *np_pages == NP_N, "one page per NP_* layout");
/* The Now Playing page: the theme's layout, which Centred Now Playing forces to NP_CENTRED. */
int np_layout(void) { return setting(SETTING_NPCENTRED) ? NP_CENTRED : theme()->np_layout; }
/* Shortcut with no key (or a value this build does not know, such as an old build's reading of a
 * newer one, or a stripped target) is Favourites. SHORTCUT_NONE is read as it is: the picker and
 * Home's row ask for it (ipod_home_shown); the carousel's card, which cannot leave, takes the
 * default (shortcut_target). */
int shortcut(void) {
    accent();
    int s = st.shortcut;
    return s > 0 && s < SETTING_N_SHORTCUT && s != 4 && s != 6 && s != 10 &&
                   s != SHORTCUT_RATED_ARTISTS
               ? s
               : 3;
}
/* The picker's choice: v, saved. */
void shortcut_set(int v) {
    accent();
    write_int_config(st.shortcut = v, "IPOD", "SHORTCUT");
}
/* What the Shortcut opens and names: None's card, in Carousel, is the default's.
 * ponytail: Carousel keeps the card (home_card clones in stock's slide_menu, which lays out hidden
 * cards too); a card left out would need re-adding with the setting. */
static int shortcut_target(void) {
    int s = shortcut();
    return s == SHORTCUT_NONE ? 3 : s;
}
int ipod_home(void) {
    accent();
    return st.home;
}
int ipod_light(void) {
    int v = accent();
    return light_on(&themes[st.theme], v);
}
/* The Theme picker's rows, by stored THEME: Minimal, Classic, Neo. */
const unsigned char theme_rows[] = { 0, 1, 2 };
_Static_assert(sizeof theme_rows == THEME_N, "a row per theme");
/* Status Bar's look is locked to the active theme. */
const theme_t *bar_theme(void) { return theme(); }
/* Its row for the active theme's stored accent, in the active Light/Dark half. */
const scheme_t *bar_scheme(void) { return scheme(); }
int bar_geom_val(int v) { return geom_val(v); }
int ipod_battery(void) {
    accent();
    return st.battery;
} /* lockscreen.c's Large clock */
/* 1 when Home shows its Shortcut row (coverflow_home_layout): any target but None. */
int ipod_home_shown(void) { return shortcut() != SHORTCUT_NONE; }
/* The Shortcut's values' names, in English. */
const char *const shortcut_names[SETTING_N_SHORTCUT] = {
    [1] = N_("Artists"), N_("Albums"),     N_("Favourites"),
    N_("Rated Albums"),  N_("Shuffle"),    [7] = N_("Playlists"),
    N_("Podcasts"),      N_("Audiobooks"), [SHORTCUT_NONE] = N_("None"),
    N_("Rated Artists")
};
_Static_assert(SHORTCUT_RATED_ARTISTS + 1 == SETTING_N_SHORTCUT, "Rated Artists is the last");
/* The Shortcut's name: coverflow.c's pane compares it, and tr() shows it. */
const char *ipod_home_shortcut(void) { return shortcut_names[shortcut_target()]; }
/* Podcasts and Audiobooks (docs/internals.md#podcasts-and-audiobooks): the card's top-level
 * folders of these names, case aside, browsed in folder_page from there.
 * The Library's rows (home.c) show them translated. */
const char *const MEDIA[MEDIA_N] = { N_("Podcasts"), N_("Audiobooks") };
int home_shortcut_open(void *ctx, event_t *event) {
    int s = shortcut_target();
    if (s == 5) return shuffle_menu(ctx, event);
    if (s == 8 || s == 9) return media_click((void *)(long)(s == 8 ? PODCASTS : AUDIOBOOKS), event);
    if (s == 7)
        return navigator_to_with_context("localmusic/playlist_page",
                                         (void *)0); /* as stock's Home */
    if (s == 2) {
        struct {
            int cls;
            void *record;
        } album = { 0xf003, 0 };
        return navigator_to_with_context("localmusic/album_page", &album);
    }
    return navigator_to_with_context(s == 1 ? "localmusic/localclass_page"
                                            : "localmusic/allmusic_page",
                                     (void *)(long)(s == 1 ? 0xf004 : 0xf00a));
}
/* Light Mode keeps a coloured accent's tones; a neutral one (Graphite, Ivory) takes its silver red
 * tone for both, which flips dark. Before flip. */
unsigned tone_of(const unsigned *a, int tone) {
    return ipod_light() && neutral(a[0]) ? a[TONE_RED] : a[tone];
}
unsigned accent_tone(int tone) {
    const scheme_t *S = scheme();
    return tone == TONE_LIGHT && S->flags & SCHEME_CARD ? S->fill : tone_of(S->tones, tone);
}

/* A color_t (bytes r, g, b, a) that is stock red blended with a neutral, t * red + k * white per
 * channel within RED_TOLERANCE, becomes the same blend of one of the preset's tones (TONE_RED for
 * text and images, TONE_LIGHT for every other color): flat reds,
 * pressed tints and anti-aliased edges follow the accent, alpha is kept, and greys and other hues
 * are unchanged. t comes from least squares against red with the mean removed, in 1/4096. The white
 * part (k) becomes that share of glyph: white keeps a blend's light part as it is. With another
 * glyph, neutral pixels (the glyph itself) map too, so pass it only for an image that holds red.
 * Crimson is the identity. Light Mode (light) puts the red share over paper instead: a tint over
 * black becomes the same tint of tone over the light half's paper, its grey part flipped. */
unsigned red_map(unsigned c, unsigned tone, unsigned glyph, int light) {
    const scheme_t *lr = light ? light_row() : (void *)0;
    unsigned paper = lr ? lr->paper : 0;
    int ink = lr ? (int)(lr->ink & 255) : 0;
    static const int red[3] = { STOCK_RED >> 16, STOCK_RED >> 8 & 255, STOCK_RED & 255 };
    enum {
        RED_SUM = (STOCK_RED >> 16) + (STOCK_RED >> 8 & 255) + (STOCK_RED & 255),
        RED_D0 = 3 * (STOCK_RED >> 16) - RED_SUM,
        RED_D1 = 3 * (STOCK_RED >> 8 & 255) - RED_SUM,
        RED_D2 = 3 * (STOCK_RED & 255) - RED_SUM,
        RED_DD = RED_D0 * RED_D0 + RED_D1 * RED_D1 + RED_D2 * RED_D2
    };
    int ch[3] = { c & 255, c >> 8 & 255, c >> 16 & 255 }, s = ch[0] + ch[1] + ch[2];
    int d = (3 * ch[0] - s) * RED_D0 + (3 * ch[1] - s) * RED_D1 + (3 * ch[2] - s) * RED_D2;
    int t = d * 4096 / RED_DD;
    if (t < 256 && glyph != 0xffffff) t = 0; /* a neutral glyph pixel takes the glyph colour too */
    int k = (s * 4096 - t * RED_SUM) / (3 * 4096);
    if ((t && t < 256) || t > 4096 + 256 || k < -RED_TOLERANCE) return c;
    unsigned out = c & 0xff000000u;
    for (int i = 0; i < 3; ++i) {
        int miss = ch[i] - (t * red[i] / 4096 + k);
        if (miss > RED_TOLERANCE || miss < -RED_TOLERANCE) return c;
        int p = (int)(paper >> (16 - 8 * i) & 255),
            v = t * (int)(tone >> (16 - 8 * i) & 255) / 4096 +
                (light ? (t < 4096 ? 4096 - t : 0) * p / 4096 - k * (p - ink) / 255
                       : k * (int)(glyph >> (16 - 8 * i) & 255) / 255);
        out |= (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v) << 8 * i;
    }
    return out;
}
unsigned accent_map(unsigned c, int preset, int tone) {
    const theme_t *T = theme(); /* once: this runs per colour */
    const scheme_t *S = T->painter[PAINT_SELECTION] == SEL_NEO ? neo_scheme_row(&T->schemes[preset])
                                                               : &T->schemes[preset];
    const unsigned *a = S->tones;
    int light = ipod_paper();
    if (light && (!(c >> 24) || neutral(c))) return ui_ink(c);
    if (!light && T->painter[PAINT_SELECTION] == SEL_NEO && (c >> 24)) {
        unsigned mapped = neo_dark_map(c);
        if (mapped != c) return mapped;
    }
    unsigned to = light ? flip_rgb(tone_of(a, tone)) : a[tone];
    /* Crimson's reds; a card accent's own tone, itself a blend of stock red, stays */
    if ((!light && S->flags & SCHEME_RAW_RED) ||
        (a != T->schemes[preset].tones && !((c ^ RGBA(to)) & 0xffffff)))
        return c;
    return red_map(c, to, 0xffffff, light);
}
