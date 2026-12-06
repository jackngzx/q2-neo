/* Neo settings, INI reader, Light Mode flip, scheme(), and accent color mapping. */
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

/* Light Mode: a neutral colour, its channels within LIGHT_SPREAD, flipped per channel from black
 * to the light half's paper and white to its ink, each channel to the paper's own; any other hue,
 * and the alpha byte, as they are. flip takes a color_t, flip_rgb a 0xRRGGBB. */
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
 * the style and image hooks: flipped in Light Mode, or mapped to Neo's dark surface palette. A
 * clear colour stays 0: stock tests for it. */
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

/* Neo typography roles (classic-light.ttf bold headers/rows, inter-med.ttf metadata/info). */
const unsigned char neo_role_font[ROLE_N] = {
    [ROLE_TITLE] = FONT_CLASSIC_LIGHT, [ROLE_META] = FONT_INTER_MED,
    [ROLE_BAR] = FONT_CLASSIC_LIGHT,   [ROLE_NP] = FONT_CLASSIC_LIGHT,
    [ROLE_TALL] = FONT_CLASSIC_LIGHT,  [ROLE_HOME] = FONT_CLASSIC_LIGHT,
    [ROLE_INFO] = FONT_INTER_MED,
};
const unsigned char neo_role_px[ROLE_N] = {
    [ROLE_TITLE] = 25, [ROLE_META] = 17, [ROLE_BAR] = 20,  [ROLE_NP] = 25,
    [ROLE_TALL] = 26,  [ROLE_HOME] = 25, [ROLE_INFO] = 17,
};

/* Neo's own [IPOD] options, read into st.own[] in table order. */
static const char *const opt_off_on[] = { N_("Off"), N_("On") };
static const char *const opt_colors[] = { N_("Multicolor"), N_("Red"),     N_("Yellow"),
                                          N_("Green"),      N_("Teal"),    N_("Blue"),
                                          N_("Purple"),     N_("Pink"),    N_("Orange"),
                                          N_("Desert"),     N_("Olive"),   N_("Glacier"),
                                          N_("Deep Blue"),  N_("Burgundy") };
static const char *const opt_cover_colors[] = { N_("Off"), N_("Accent Only"), N_("Whole Screen"),
                                                N_("Fill") };
const neo_opt_t neo_opts[OWN_N] = {
    [OWN_SHOWQ2POD] = { "SHOWQ2POD", N_("Show Wordmark"), opt_off_on, 2, 1 },
    [OWN_NEO_COLOR] = { "NEO_COLOR", N_("Colour"), opt_colors, 14, 0 },
    [OWN_NEO_TINT] = { "NEO_TINT", N_("Tinted Background"), opt_off_on, 2, 0 },
    [OWN_COVER_COLORS] = { "COVER_COLORS", N_("Cover Colors"), opt_cover_colors, 4, 2 },
    [OWN_ANGLED_COVER] = { "ANGLED_COVER", N_("Angled Cover"), opt_off_on, 2, 0 },
    [OWN_NP_FORMAT] = { "NP_FORMAT", N_("Format & Bitrate"), opt_off_on, 2, 1 },
    [OWN_HOMELIB] = { "HOMELIB", N_("Library on Home"), opt_off_on, 2, 1 },
    [OWN_ROWPREVIEW] = { "ROWPREVIEW", N_("Row Preview"), opt_off_on, 2, 1 },
};

_Static_assert(sizeof st.setting_label / sizeof *st.setting_label == SETTING_OWN + OWN_N,
               "one label per Display row");
_Static_assert(DRIFT_TEXELS >= 4 * (375 - HOME_SPLIT_W) * CLIENT_H_MAX,
               "Home drift frame fits Neo client area");

int client_h(void) { return 320 - V_BAR; }

/* The [IPOD] payload settings indexed by SETTING_*: 0 Home, 1 Battery, 2 Shortcut, 3 Corners,
 * 4 Light Mode, 5 Smart Awake, 6 Click With Headphones, 7 Single Press Scrub, 8 Time in Title;
 * SETTING_OWN + k for neo_opts[k]. */
const char *const setting_keys[SETTING_OWN] = { "HOME",      "BATTERY",     "SHORTCUT",
                                                "ROUNDED",   "LIGHT",       "KEEPLIT",
                                                "KEYTONEHP", "SCRUBSINGLE", "TIMETITLE" };
const int setting_counts[SETTING_OWN] = { SETTING_N_HOME,
                                          SETTING_N_BATTERY,
                                          SETTING_N_SHORTCUT,
                                          SETTING_N_CORNERS,
                                          SETTING_N_LIGHT,
                                          2,
                                          2,
                                          2,
                                          2 };
int *const setting_values[SETTING_OWN] = { &st.home,       &st.battery,      &st.shortcut,
                                           &st.rounded,    &st.light,        &st.keep_lit,
                                           &st.keytone_hp, &st.scrub_single, &st.time_title };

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

/* First settings read: all [IPOD] payload keys and Neo's own options in a single INI pass. */
__attribute__((noinline)) static void settings_read(void) {
    static const unsigned char defs[SETTING_OWN] = {
        [SETTING_HOME] = 0,      [SETTING_BATTERY] = 3,     [SETTING_SHORTCUT] = SETTING_N_SHORTCUT,
        [SETTING_ROUNDED] = 1,   [SETTING_LIGHT] = 0,       [SETTING_KEEPLIT] = 0,
        [SETTING_KEYTONEHP] = 0, [SETTING_SCRUBSINGLE] = 0, [SETTING_TIMETITLE] = 1,
    };
    ini_buf_t ini;
    ini_buf_open(&ini, "/mnt/data/config.ini");
    for (int i = 0; i < SETTING_OWN; ++i)
        *setting_values[i] =
            ini_buf_value(&ini, "IPOD", setting_keys[i], setting_counts[i], defs[i]);
    if (st.battery == 2) st.battery = 3; /* Neo offers Icon (0), Percent (1), Percent Inside (3) */
    for (int k = 0; k < OWN_N; ++k)
        st.own[k] = ini_buf_value(&ini, "IPOD", neo_opts[k].key, neo_opts[k].n, neo_opts[k].def);
    ini_buf_close(&ini);
    int buf[11];
    st.light_day = light_day(clock_now(buf));
    st.settings_read = 1;
}
int accent(void) {
    if (!st.settings_read) settings_read();
    return st.own[OWN_NEO_COLOR];
}
const scheme_t *scheme(void) {
    accent();
    return neo_scheme_row();
}
/* scheme() for Light Mode's flip and red_map's light term; falls back to Neo's default light
 * paper/ink if called while Dark Mode is active. */
static const scheme_t *light_row(void) {
    static const scheme_t fallback = { .paper = 0xffffffu, .ink = 0x141414u };
    return ipod_light() ? neo_scheme_row() : &fallback;
}
int setting(int i) {
    accent();
    return *setting_values[i];
}
static int neo_own(int k) {
    accent();
    return st.own[k];
}
int home_lib_on(void) { return neo_own(OWN_HOMELIB); }
int row_preview_on(void) { return neo_own(OWN_ROWPREVIEW); }
int show_q2pod(void) { return neo_own(OWN_SHOWQ2POD); }
int neo_color(void) { return neo_own(OWN_NEO_COLOR); }
int neo_tint(void) { return neo_own(OWN_NEO_TINT); }
int cover_colors_mode(void) { return neo_own(OWN_COVER_COLORS); }
int angled_cover_on(void) { return neo_own(OWN_ANGLED_COVER); }
int np_format_on(void) { return neo_own(OWN_NP_FORMAT); }

/* Shortcut with no key (or an unknown/stripped target) defaults to Favourites (3). SHORTCUT_NONE
 * is returned as-is for ipod_home_shown(); shortcut_target() maps None to 3 for Carousel. */
int shortcut(void) {
    accent();
    int s = st.shortcut;
    return s > 0 && s < SETTING_N_SHORTCUT && s != 4 && s != 6 && s != 10 &&
                   s != SHORTCUT_RATED_ARTISTS
               ? s
               : 3;
}
void shortcut_set(int v) {
    accent();
    write_int_config(st.shortcut = v, "IPOD", "SHORTCUT");
}
static int shortcut_target(void) {
    int s = shortcut();
    return s == SHORTCUT_NONE ? 3 : s;
}
int ipod_home(void) {
    accent();
    return st.home;
}
int ipod_light(void) {
    accent();
    return st.light == 2 ? st.light_day : st.light;
}
int ipod_battery(void) {
    accent();
    return st.battery;
}
int ipod_home_shown(void) { return shortcut() != SHORTCUT_NONE; }
const char *const shortcut_names[SETTING_N_SHORTCUT] = {
    [1] = N_("Artists"), N_("Albums"),     N_("Favourites"),
    N_("Rated Albums"),  N_("Shuffle"),    [7] = N_("Playlists"),
    N_("Podcasts"),      N_("Audiobooks"), [SHORTCUT_NONE] = N_("None"),
    N_("Rated Artists")
};
_Static_assert(SHORTCUT_RATED_ARTISTS + 1 == SETTING_N_SHORTCUT, "Rated Artists is the last");
const char *ipod_home_shortcut(void) { return shortcut_names[shortcut_target()]; }
const char *const MEDIA[MEDIA_N] = { N_("Podcasts"), N_("Audiobooks") };
int home_shortcut_open(void *ctx, event_t *event) {
    int s = shortcut_target();
    if (s == 5) return shuffle_menu(ctx, event);
    if (s == 8 || s == 9) return media_click((void *)(long)(s == 8 ? PODCASTS : AUDIOBOOKS), event);
    if (s == 7) return navigator_to_with_context("localmusic/playlist_page", (void *)0);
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
unsigned tone_of(const unsigned *a, int tone) {
    return ipod_light() && neutral(a[0]) ? a[TONE_RED] : a[tone];
}
unsigned accent_tone(int tone) { return tone_of(scheme()->tones, tone); }

/* A color_t (bytes r, g, b, a) that is stock red blended with a neutral, t * red + k * white per
 * channel within RED_TOLERANCE, becomes the same blend of tone. Light Mode puts the red share over
 * paper instead, its grey part flipped. */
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
unsigned accent_map(unsigned c, int tone) {
    const scheme_t *S = scheme();
    const unsigned *a = S->tones;
    int light = ipod_paper();
    if (light && (!(c >> 24) || neutral(c))) return ui_ink(c);
    if (!light && (c >> 24)) {
        unsigned mapped = neo_dark_map(c);
        if (mapped != c) return mapped;
    }
    unsigned to = light ? flip_rgb(tone_of(a, tone)) : a[tone];
    return red_map(c, to, 0xffffff, light);
}
