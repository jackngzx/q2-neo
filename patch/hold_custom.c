/* Customizable button hold behaviors (RockWheel-inspired controls):
 * - Hold Return (Universal): Home (default) or Now Playing (POD_HOLD_HOME in compact_now_playing).
 * - Hold Play (outside Now Playing): Now Playing (default) or Queue Menu (POD_HOLD_PLAY).
 * - Hold Centre (outside Now Playing): Queue Menu on list rows (default) or Shut Down
 *   (POD_HOLD_CENTER). Shut Down remains active on Home, Settings and any non-list screen.
 * - Now Playing -> Hold Centre: Options (default) or Shut Down (POD_NP_HOLD_CENTER).
 * - Now Playing -> Hold Play: Lock Screen (default) or Options (POD_NP_HOLD_PLAY). */
#include "navigation.h"

static struct {
    unsigned long long center_press; /* AWTK INPUT_KEY_TIME of the handled Centre hold */
    int center_latched;              /* fallback latch when key state entry is absent */
} hc __attribute__((section(".scratch")));

/* Clear stale long-press metadata (emitted/+0x04, abort/+0x10) left in empty (key == 0) AWTK
 * input_device_status slots. Stock's input_device_status_on_key_long_press (0x6b3acc) writes
 * emitted=1 to the triggering slot after widget_dispatch returns; when a Centre hold opens the
 * modal Shut Down? prompt and Centre is released inside that modal loop, slot 0 is zeroed and then
 * stamped emitted=1 with key==0. Stock's key-down reuses that slot without clearing +0x04, causing
 * the next Play/Pause or Return hold to be skipped. */
void hold_sanitize_keys(void) {
    char *s = window_manager_get_input_device_status(window_manager());
    for (int i = 0; s && i < INPUT_KEY_COUNT; ++i) {
        char *slot = s + INPUT_KEYS + i * INPUT_KEY_SIZE;
        if (!I(slot, 0) && (I(slot, 4) || slot[0x10])) memset(slot, 0, INPUT_KEY_SIZE);
    }
}

/* Key entry in AWTK's input_device_status key table, or 0 when not held. */
static char *held_key(int code) {
    char *s = window_manager_get_input_device_status(window_manager());
    for (int i = 0; s && i < INPUT_KEY_COUNT; ++i)
        if (I(s, INPUT_KEYS + i * INPUT_KEY_SIZE) == code)
            return s + INPUT_KEYS + i * INPUT_KEY_SIZE;
    return (char *)0;
}

/* True when top is the Now Playing page. */
int hold_is_np(widget_t *top) {
    return top &&
           (top == st.np_win || !tk_strcmp(widget_get_prop_str(top, "name", ""), "playing_page"));
}

/* True when a Centre hold uses the snappy KEY_HOLD_MS threshold (remapped to Options or Queue
 * Menu).
 */
int hold_center_fast(void) {
    if (!usable()) return 0;
    widget_t *top = window_manager_get_top_window(window_manager());
    if (hold_is_np(top)) return pod_value(POD_NP_HOLD_CENTER) != 0;
    return pod_value(POD_HOLD_CENTER) != 0 && qm_can_open(top);
}

/* True when top is a modal prompt dialog that a hold shortcut must not navigate under. */
static int modal_prompt(widget_t *top) {
    const char *name = top ? widget_get_prop_str(top, "name", "") : "";
    return !tk_strcmp(name, "confirminfo_dialog") || !tk_strcmp(name, "autoshutdown_dialog") ||
           !tk_strcmp(name, "tidal_confirminfo_dialog");
}

/* Open Now Playing from a non-NP screen, matching compact_now_playing's transition. */
static void open_now_playing(widget_t *top) {
    if (queue_loaded()) {
        static const int context[4] = { 0, 0, 0xff, 2 };
        st.np_origin = top;
        navigator_switch_to_with_context("playing_page", context, 0);
    } else {
        toast(tr("Nothing playing"));
    }
}

/* ringnav_keylong: Centre held on Now Playing (Options) or on a list row (Queue Menu). Returns 1
 * when handled (caller returns STOP), or 0 to fall through to stock Shut Down. Suppresses stock's
 * 1-second repeat long-press events for the same held press so the destination opens once. */
int hold_center_np(void) {
    widget_t *wm = window_manager();
    widget_t *top = wm ? window_manager_get_top_window(wm) : (void *)0;
    if (!usable() || !top || window_manager_is_animating(wm) || pointer_down()) return 0;
    int is_np = hold_is_np(top);
    if (is_np ? !pod_value(POD_NP_HOLD_CENTER) : !pod_value(POD_HOLD_CENTER)) return 0;
    char *k = held_key(KEY_CENTER);
    unsigned long long ts = k ? *(const unsigned long long *)(k + INPUT_KEY_TIME) : 0;
    if ((ts && hc.center_press == ts) || (!ts && hc.center_latched)) return 1;
    if (is_np) {
        int opened = neo_theme() ? np_options_open() : qm_open_top(top);
        if (!opened) return 0;
        hc.center_press = ts;
        hc.center_latched = !ts;
        drop_input();
        np_cancel();
        return 1;
    }
    if (!qm_open_top(top)) return 0;
    hc.center_press = ts;
    hc.center_latched = !ts;
    drop_input();
    return 1;
}

/* ringnav_keyup: swallows the Centre release that ends a handled hold_center_np(). */
int hold_center_released(void) {
    char *k = held_key(KEY_CENTER);
    unsigned long long ts = k ? *(const unsigned long long *)(k + INPUT_KEY_TIME) : 0;
    int hit = (ts && hc.center_press == ts) || hc.center_latched;
    hc.center_press = 0;
    hc.center_latched = 0;
    return hit;
}

/* ringnav_keylong: Play/Pause held on Now Playing (Lock Screen / Options) or outside Now Playing
 * (Now Playing / Queue Menu). Returns 1 when handled (caller returns STOP), or 0 to fall through to
 * qm_hold(). */
int hold_play_custom(widget_t *top) {
    widget_t *wm = window_manager();
    if (!usable() || !top || window_manager_is_animating(wm) || pointer_down()) return 0;
    if (hold_is_np(top)) {
        if (!pod_value(POD_NP_HOLD_PLAY)) return 0; /* Options: qm_hold -> np_options_open */
        hold_taken(play_key());
        np_cancel();
        screen_off();
        return 1;
    }
    if (!pod_value(POD_HOLD_PLAY)) return 0; /* Queue Menu: qm_hold */
    if (modal_prompt(top)) return 0;
    const char *wtype = widget_get_type(top);
    if (wtype && *wtype && tk_strcmp(wtype, "window")) return 0;
    const char *name = widget_get_prop_str(top, "name", "");
    if (!tk_strcmp(name, "statusbar_dialog")) return 0; /* keep Quick Settings' wheel toggle */
    hold_taken(play_key());
    fx_cancel();
    open_now_playing(top);
    return 1;
}
