#ifndef Q2_THEME_H
#define Q2_THEME_H
#include "stock_types.h"
/* Neo's compile-time geometry, typography, Cover Flow style, and dynamic colour scheme. */

enum {
    FONT_DEFAULT,
    FONT_BOLD,
    FONT_CLASSIC_LIGHT,
    FONT_INTER_MED
}; /* stock's, bold.ttf, classic-light.ttf, inter-med.ttf */

/* Role index for theme_font(): list title, list second line, bar title, Now Playing title, a
 * two-line row's title, Home rows, small text (QR pages, Now Playing info, page notes). */
enum { ROLE_TITLE, ROLE_META, ROLE_BAR, ROLE_NP, ROLE_TALL, ROLE_HOME, ROLE_INFO, ROLE_N };

/* Active Neo colour scheme (resolved dynamically in neo.c for Dark/Light, section/tone, tint, and
 * Cover Colors). */
typedef struct {
    const unsigned *tones; /* [5]: accent, dark, light, red, highlight */
    unsigned fill, chevron, muted, bar_light, sel_text, paper, ink;
} scheme_t;

/* Neo's own [IPOD] options, read into st.own[] in table order. */
enum {
    OWN_SHOWQ2POD,
    OWN_NEO_COLOR,
    OWN_NEO_TINT,
    OWN_COVER_COLORS,
    OWN_ANGLED_COVER,
    OWN_NP_FORMAT,
    OWN_HOMELIB,
    OWN_ROWPREVIEW,
    OWN_N
};
typedef struct {
    const char *key;
    const char *label;
    const char *const *names;
    unsigned char n, def;
} neo_opt_t;
extern const neo_opt_t neo_opts[OWN_N];

/* Role font faces and sizes (px) for Neo (defined in theme_engine.c). */
extern const unsigned char neo_role_font[ROLE_N];
extern const unsigned char neo_role_px[ROLE_N];

/* Neo list, Home, pane, page, and Now Playing compile-time layout constants. */
#define NEO_ART_X 18
#define NEO_ART_TEXT_X 72
#define NEO_ART_TEXT_END 335
#define NEO_ART_PLACEHOLDER 36
#define NEO_ART_RADIUS 6
#define NEO_ROW_TEXT_END 345
#define NEO_CHEVRON_X 348
#define NEO_HOME_CHEVRON_X 166
#define NEO_SB_W 3
#define NEO_SB_RIGHT 3
#define NEO_SB_TOP 59
#define NEO_SB_BOTTOM 261
#define NEO_SB_MIN 16
#define NEO_HOME_TOP 0
#define NEO_HOME_TEXT_X 18
#define NEO_HOME_FULL_ROW 375
#define NEO_HOME_LABEL_END_SPLIT 24
#define NEO_HOME_LABEL_END_FULL 33
#define NEO_PANE_ICON_X 43
#define NEO_PANE_ICON_Y 67
#define NEO_PANE_NOTE_X 40
#define NEO_PANE_NOTE_Y 57
#define NEO_PANE_COUNT_Y 185
#define NEO_PANE_COUNT_W 182
#define NEO_PANE_COUNT_PX 22
#define NEO_PANE_SVC_X 46
#define NEO_PANE_SVC_Y 62
#define NEO_PANE_SVC_PX 96
#define NEO_PAGE_ROW 36
#define NEO_PAGE_DETAIL 56
#define NEO_PAGE_X 18
#define NEO_PAGE_CAP_Y 2
#define NEO_PAGE_CAP_H 28
#define NEO_PAGE_DET_Y 31
#define NEO_PAGE_DET_H 20
#define NEO_QS_GROUND 0xefeff7u
#define NEO_DATE_GAP 6
#define NEO_NP_BAR 4
#define NEO_NP_SCRUB 8
#define NEO_NP_INFO_DARK 0xa5a2a5u
#define NEO_NP_INFO_LIGHT 0x5a5c62u

typedef struct {
    /* Cover Flow shelf geometry & thumb follower parameters (px, brightness of 256, degrees, %). */
    short top, x1, xs, z1, zs, eye, bright1, bright2, reflect, reflect_top, stride, radius;
    short tilt, horizon, third, swing, lift, view_h, eye_turn, art_persp;
    short thumb, ticks_turn, ticks_album, fast_at, fast_full, top_speed, track, snap, spin;
    short far_left, detent, hold_ms, stop_ms, stop_left, rate_up, rate_down, back, dead;
    short contact_ms, aim_snap, lead_from, lead_full, lead_ms, row_shift, row_from, row_full;
    short row_shrink, row_flat, row_out, row_edge, row_width, row_key;
    short jump_ms, jump_ticks, jump_at, jump_pace, big_jump_at, big_jump_ms, enter_albums, slide_ms;
    short fold_near;
    short arch_at, arch_full, arch_span, arch_in, arch_out, arch_tau;
    short name_px, artist_px, text_y, artist_y;
} cf_style_t;

#define SETTING_N_LIGHT 3
#define SETTING_N_CORNERS 2
#define SETTING_N_HOME 3
#define SETTING_N_BATTERY 4
#define SETTING_N_SHORTCUT 13

#define FLAT_ART "flat_"             /* flat art image prefix (tools/art.py FLAT_ART) */
extern const unsigned flat_quiet[2]; /* flat.c: quiet ink, final, [0] dark, [1] light */
unsigned neo_pane_rgb(void);         /* neo.c */
void neo_home_divider(canvas_t *canvas, int x, int h); /* neo.c */
const scheme_t *scheme(void); /* active Neo scheme (theme_engine.c -> neo.c) */
/* 0xRRGGBB to an opaque color_t, whose bytes are r, g, b, a. */
static inline unsigned RGBA(unsigned c) {
    return 0xff000000u | (c & 255) << 16 | (c & 0xff00) | c >> 16;
}
#endif
