/* Settings UI:
 * - Built-in non-selectable section header rows ("buckets") inserted into settings lists and
 *   skipped by collect() via widget_set_enable(item, 0). Always visible.
 * - Linger-triggered description overlay (1.5 s) explaining the currently selected option in up to
 *   three wrapped lines, placed at the bottom (clear of the Q2's rounded corners) or flipped to
 *   the top when the selected row overlaps the bottom band. Hidden on simple pickers.
 * - Controlled by Appearance -> Settings Guide (POD_SETTINGS_GUIDE, on by default). */
#include "navigation.h"

#define BUCKET_NAME "_q2_bucket"
#define PICKER_PROP "_q2_picker"
#define BUCKET_H 26
#define DESC_H 66
#define DESC_PAD_X 20
#define DESC_TOP_PAD 7
#define DESC_LINE_H 18
#define DESC_PX 15
#define DESC_LINES 3
#define DESC_LINGER_MS 1500
#define SET_ORIG_H "_q2_set_h"

static struct {
    widget_t *last_win;
    widget_t *last_row;
    unsigned timer;
    int shown;
    int top_place;
    /* Cached description & wrapped line spans while the linger overlay is visible. */
    widget_t *wrap_win, *wrap_row;
    const char *wrap_face;
    int wrap_ww, wrap_py, wrap_win_y, wrap_px, wrap_lines;
    unsigned wrap_ws[256];
    unsigned short wrap_pos[DESC_LINES], wrap_len[DESC_LINES];
    short wrap_pad[DESC_LINES];
} sg __attribute__((section(".scratch")));

int settings_guide_on(void) { return pod_value(POD_SETTINGS_GUIDE) != 0; }

void settings_picker_mark(widget_t *view) {
    if (view) prop(view, PICKER_PROP, 1);
}

/* Settings menu windows that can show the linger description overlay (excludes simple pickers). */
int settings_guide_page(widget_t *win) {
    if (!win) return 0;
    const char *n = widget_get_prop_str(win, "name", "");
    static const char *const pages[] = {
        "sysset_page",       "systemset_page",  "playset_page",     "display_page",
        "powermanager_page", "netservice_page", "bluetooth_page",   "wifiset_page",
        "screensaver_page",  "reset_page",      "fwupdate_page",    "datetime_page",
        "audiosetting_page", "synclink_page",   "updatemusic_page", "np_options_page",
    };
    int match = 0;
    for (unsigned i = 0; i < sizeof pages / sizeof *pages; ++i)
        if (!tk_strcmp(n, pages[i])) {
            match = 1;
            break;
        }
    if (!match) return 0;
    widget_t *s = surface_under(win, (void *)0, (void *)0, 0);
    if (s && widget_get_prop_int(s, PICKER_PROP, 0)) return 0;
    return 1;
}

/* Settings lists always keep their full height; the linger description draws as an overlay. */
int settings_list_height(widget_t *list, int y) {
    (void)y;
    if (!list) return 0;
    int orig = widget_get_prop_int(list, SET_ORIG_H, 0);
    if (!orig) {
        orig = I(list, W_H);
        if (orig > 0) prop(list, SET_ORIG_H, orig);
    }
    return orig > 0 ? orig : I(list, W_H);
}

/* Insert built-in non-selectable section header rows at each group's target row index (sorted
 * ascending). Iterates in reverse so each target index stays accurate as headers are restacked. */
void settings_buckets(widget_t *view, const settings_bucket_t *groups, unsigned n) {
    if (!view || !groups || !n) return;
    int tx = geom_val(V_TEXT_X);
    if (!tx) tx = 18;
    for (unsigned i = n; i-- > 0;) {
        unsigned at = groups[i].before;
        unsigned count = widget_count_children(view);
        if (at > count) continue;
        widget_t *item = list_item_create(view, 0, 0, 375, BUCKET_H);
        if (!item) continue;
        widget_set_name(item, BUCKET_NAME);
        widget_set_prop_int(item, "style:normal:border_color", 0);
        widget_set_prop_int(item, "style:disable:border_color", 0);
        widget_set_enable(item, 0);
        widget_set_visible(item, 1, 0);
        widget_t *lbl = label_create(item, tx, 0, 375 - 2 * tx, BUCKET_H);
        if (lbl) {
            widget_set_text_utf8(lbl, tr(groups[i].title));
            widget_set_visible(lbl, 0, 0);
        }
        widget_restack(item, at);
    }
}

/* Keep built-in bucket header rows visible and BUCKET_H tall on every list layout pass. */
void settings_buckets_sync(widget_t *view) {
    if (!view) return;
    for (unsigned i = 0, n = widget_count_children(view); i < n; ++i) {
        widget_t *item = widget_get_child(view, i);
        if (!tk_strcmp(widget_get_prop_str(item, "name", ""), BUCKET_NAME)) {
            if (!widget_get_visible(item)) widget_set_visible(item, 1, 0);
            if (I(item, W_H) != BUCKET_H) widget_resize(item, I(item, W_W), BUCKET_H);
        }
    }
}

/* Draw a section header band in ringnav_paint_bg. Returns 1 when w is a bucket row. */
int settings_bucket_paint(widget_t *w, canvas_t *canvas) {
    if (!w || I(w, W_H) != BUCKET_H || tk_strcmp(widget_get_prop_str(w, "name", ""), BUCKET_NAME))
        return 0;
    if (!canvas || !P(canvas, CANVAS_LCD)) return 1;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned text = (unsigned)I(lcd, LCD_TEXT_COLOR);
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
        int tx = geom_val(V_TEXT_X);
        if (!tx) tx = 18;
        int raw = st.raw_ink;
        st.raw_ink = 1;
        canvas_set_font(canvas, face, (unsigned)px);
        stock_canvas_set_text_color(canvas, ink);
        canvas_draw_text(canvas, ws, len, tx, (rh - px) / 2);
        st.raw_ink = raw;
    }
    stock_canvas_set_fill_color(canvas, fill);
    stock_canvas_set_text_color(canvas, text);
    return 1;
}

static void invalidate_overlay(widget_t *win, int top_place) {
    if (!win) return;
    int wh = I(win, W_H), ww = I(win, W_W);
    if (wh > DESC_H && ww > 0) {
        rect_t r = { 0, top_place ? 0 : wh - DESC_H, ww, DESC_H };
        widget_invalidate_force(win, &r);
    }
}

/* Find the selected row widget on a settings window's scroll surface using a local menu_t so
 * global g_menu and paint-pass rows_cache_w are never clobbered. */
static widget_t *selected_row(widget_t *win) {
    widget_t *s = surface_under(win, (void *)0, (void *)0, 0);
    menu_t m;
    if (!s || !load_rows(&m, s) || !m.n) return (void *)0;
    int sel = widget_get_prop_int(s, SEL, -1);
    for (int i = 0; i < m.n; ++i)
        if (m.id[i] == sel) return m.at[i];
    return m.at[0];
}

/* Bottom edge of row in win's local coordinates, accounting for surface scroll offset. */
static int row_window_bottom(widget_t *win, widget_t *surface, widget_t *row) {
    if (!win || !row) return 0;
    int y = 0, d = 0;
    for (widget_t *p = row; p && p != win && d < 16; ++d, p = P(p, W_PARENT)) {
        y += I(p, W_Y);
        if (p == surface) y -= I(surface, SCROLL_Y);
    }
    return y + I(row, W_H);
}

/* Cancel any pending linger timer and hide any visible overlay immediately. */
void settings_guide_cancel(void) {
    stop_timer(&sg.timer);
    if (sg.shown) {
        widget_t *top = window_manager_get_top_window(window_manager());
        if (top && top == sg.last_win) invalidate_overlay(top, sg.top_place);
        sg.shown = 0;
    }
    sg.last_win = (void *)0;
    sg.last_row = (void *)0;
    sg.wrap_win = (void *)0;
}

static int linger_due(const void *info) {
    (void)info;
    sg.timer = 0;
    if (!g_backlight_status || pointer_down() || !settings_guide_on()) return 0;
    widget_t *top = window_manager_get_top_window(window_manager());
    if (!top || top != sg.last_win || !settings_guide_page(top)) return 0;
    int wh = I(top, W_H);
    widget_t *s = surface_under(top, (void *)0, (void *)0, 0);
    widget_t *row = selected_row(top);
    sg.last_row = row;
    sg.wrap_win = (void *)0;
    sg.top_place = row && wh > DESC_H && row_window_bottom(top, s, row) > wh - DESC_H ? 1 : 0;
    sg.shown = 1;
    invalidate_overlay(top, sg.top_place);
    return 0;
}

static int guide_win_gone(void *ctx, event_t *event) {
    (void)event;
    if (ctx && ctx == sg.last_win) settings_guide_cancel();
    return 0;
}

/* Called when selection changes on a list surface: hide any current overlay and arm the 1.5 s
 * linger timer when on a non-picker settings page with Settings Guide enabled. */
void settings_guide_select(widget_t *surface, widget_t *row) {
    if (!surface) return;
    widget_t *win = window_of(surface);
    if (!settings_guide_page(win) || !settings_guide_on()) {
        settings_guide_cancel();
        return;
    }
    if (sg.last_win == win && sg.last_row == row && (sg.timer || sg.shown)) return;
    if (sg.shown) {
        widget_t *top = window_manager_get_top_window(window_manager());
        if (top && top == sg.last_win) invalidate_overlay(top, sg.top_place);
        sg.shown = 0;
    }
    if (win && win != sg.last_win && !widget_get_prop_int(win, "_q2_sg_hook", 0)) {
        prop(win, "_q2_sg_hook", 1);
        widget_on(win, EVT_DESTROY, guide_win_gone, win);
    }
    sg.last_win = win;
    sg.last_row = row;
    sg.wrap_win = (void *)0;
    rearm(&sg.timer, linger_due, DESC_LINGER_MS);
}

/* Setting descriptions keyed by display title or stock translation key (prefix before ':' or ' (').
 */
static const struct {
    const char *key;
    const char *desc;
} descs[] = {
    /* Unified Settings hub */
    { "Playback", N_("Configure Play Mode, EQ, Gapless, Crossfade, Memory and Resume Songs.") },
    { "Audio & Output",
      N_("Adjust Gain, ReplayGain, Volume limits, channel balance, DAC filters and USB Audio.") },
    { "Library",
      N_("Update Library, configure Artists tag mode, Scan Song Durations and Folders.") },
    { "Look & Feel",
      N_("Customize colours, Dark Theme, Now Playing, Home layout and Settings Guide.") },
    { "Display & Lock",
      N_("Adjust brightness, backlight timeout, Smart Awake, Night Shift and Lock Screen.") },
    { "Controls",
      N_("Customize wheel sensitivity, button hold shortcuts, Key Tone and lock wake.") },
    { "Wi-Fi", N_("Connect Wi-Fi networks and manage saved wireless connections.") },
    { "Bluetooth", N_("Pair Bluetooth headphones, speakers and manage audio options.") },
    { "Network", N_("Configure AirPlay, DLNA and Wi-Fi File Transfer.") },
    { "SyncLink",
      N_("Control playback remotely from the Eddict Player app over Bluetooth or Wi-Fi.") },
    { "Power", N_("Manage auto-standby, sleep timer, charge limit and Smart Wi-Fi.") },
    { "System", N_("Set Date & Time, Language, Firmware Update, Reset and About device info.") },
    /* System & stock keys */
    { "Wireless", N_("Connect Wi-Fi networks and pair Bluetooth headphones or speakers.") },
    { "system_wifi", N_("Connect Wi-Fi networks and manage saved wireless connections.") },
    { "system_bluetooth", N_("Pair Bluetooth headphones, speakers and manage audio options.") },
    { "Display", N_("Adjust brightness, backlight timeout, Night Shift and Lock Screen.") },
    { "Date and time", N_("Set the clock, date, time zone and 12/24-hour time format.") },
    { "Date & Time", N_("Set the clock, date, time zone and 12/24-hour time format.") },
    { "system_time", N_("Set the clock, date, time zone and 12/24-hour time format.") },
    { "Language", N_("Choose the interface language.") },
    { "system_language", N_("Choose the interface language.") },
    { "Update", N_("Check for and install Q2 Neo updates over Wi-Fi or from the SD card.") },
    { "system_update", N_("Check for and install Q2 Neo updates over Wi-Fi or from the SD card.") },
    { "Update Notifications",
      N_("Check once a day over Wi-Fi and notify when a newer Q2 Neo release is available.") },
    { "Reset", N_("Restore firmware settings or clear cached library data.") },
    { "system_reset", N_("Restore firmware settings or clear cached library data.") },
    { "About", N_("View stock firmware version, Q2 Neo version, storage and device info.") },
    { "system_about", N_("View stock firmware version, Q2 Neo version, storage and device info.") },
    /* Controls */
    { "Wheel Sensitivity", N_("Adjust how far you spin the touch wheel to move one step.") },
    { "Hold Return", N_("Action when holding Return: go to Home or jump to Now Playing.") },
    { "Hold Play",
      N_("Action when holding Play/Pause: Now Playing or Queue Menu on lists; Lock Screen or "
         "Options on Now Playing.") },
    { "Hold Centre",
      N_("Action when holding Centre: Queue Menu or Shut Down on lists; Options or Shut Down on "
         "Now Playing.") },
    { "Key Tone",
      N_("Play a soft click through the internal speaker as you scroll or press buttons.") },
    { "system_keytone",
      N_("Play a soft click through the internal speaker as you scroll or press buttons.") },
    { "Click With Headphones",
      N_("Keep the speaker click active even while headphones, Bluetooth or USB DAC are "
         "connected.") },
    { "Search",
      N_("Choose Rotary (wheel-driven live search) or QWERTY (4-row keyboard with wheel and "
         "touch).") },
    { "Buttons Lock",
      N_("Choose which hardware buttons stay active while the screen is turned off.") },
    { "system_keylock",
      N_("Choose which hardware buttons stay active while the screen is turned off.") },
    { "Wake", N_("Require a single or double press of Centre to wake the screen while locked.") },
    { "Volume Guard",
      N_("Require extra wheel travel before changing volume while the screen is off.") },
    /* Display & Appearance */
    { "Brightness", N_("Adjust screen backlight brightness level.") },
    { "Backlight Time", N_("How long the screen stays lit before turning off automatically.") },
    { "Smart Awake", N_("Keep the screen awake longer while music is actively playing.") },
    { "Night Shift", N_("Warm the display colour temperature in the evening to reduce glare.") },
    { "Lock Screen",
      N_("Choose lock screen wallpaper, background style, slider and unlock gestures.") },
    { "Now Playing", N_("Customize Cover Colors, Angled Cover, Enlarged Art and Format badge.") },
    { "Home & Status Bar",
      N_("Configure Home layout, Shortcut, Status Bar indicators and hidden menu items.") },
    { "Colour",
      N_("Multicolor gives Music, Podcasts, Audiobooks and System their own accent, or pick one of "
         "13 single colours.") },
    { "Tinted Background",
      N_("Tint surfaces, bands, hairlines and muted text with the active Neo colour.") },
    { "Cover Colors",
      N_("Derive Now Playing accent, surfaces or full background fill from the playing album "
         "cover.") },
    { "Angled Cover",
      N_("Show the Now Playing album cover angled in perspective above its reflection.") },
    { "Format & Bitrate",
      N_("Show the audio codec badge, sample rate, bit depth and bitrate on Now Playing.") },
    { "Cover Flow",
      N_("Configure Cover Flow sorting, Fast Navigation, Position Bar and duplicate hiding.") },
    { "Dark Theme", N_("Switch between Dark, Light or automatic sunrise/sunset schedule.") },
    { "Rounded Corners",
      N_("Round selection highlights and cards to match the Q2 screen corners.") },
    { "Home", N_("Choose Split (menu + cover art), Full list or Carousel Home layout.") },
    { "Shortcut", N_("Pick the quick-access item shown on the Home menu.") },
    { "Library on Home", N_("Slide Library directly into Home's left pane in Split layout.") },
    { "Row Preview", N_("Update Home's right pane to preview the highlighted menu row.") },
    { "Show Wordmark", N_("Display Q2 Neo in the status bar title area on the Home screen.") },
    { "Settings Guide",
      N_("Show this description overlay after lingering 1.5 seconds on a settings option.") },
    { "Battery", N_("Choose how battery charge is shown in the status bar.") },
    { "Time in Title", N_("Show the current clock time in the status bar title area.") },
    { "Hide", N_("Hide unused sections such as Streaming or Folder.") },
    /* Cover Flow */
    { "Artist View",
      N_("Choose Grid, Cover Flow or List layout when viewing an artist's albums.") },
    { "Playlist View", N_("Browse playlists as a classic list or Cover Flow.") },
    { "Sort", N_("Choose the album sort order used in Cover Flow.") },
    { "Refresh Cover Flow", N_("Rebuild cached Cover Flow album artwork on the next open.") },
    { "Fast Navigation", N_("Show jump letters and speed up scrolling across large libraries.") },
    { "Scan Song Durations",
      N_("Measure track lengths in the background for track lists and cues.") },
    { "Update Library",
      N_("Configure Automatic Update, Quick Library Scan, Scan Folders and Full Library Scan.") },
    { "Automatic Update",
      N_("Run Quick Library Scan automatically on USB Storage disconnect or SD card insert.") },
    { "Auto Scan",
      N_("Run Quick Library Scan automatically on USB Storage disconnect or SD card insert.") },
    { "Quick Library Scan",
      N_("Fast diff scan: only checks added, removed or edited files and keeps existing tags.") },
    { "Scan specified folders", N_("Scan and refresh tags inside selected folders only.") },
    { "Full Library Scan",
      N_("Wipes and rebuilds the entire library database from scratch. Slower; use if out of "
         "sync.") },
    { "Position Bar", N_("Display a position indicator bar along the bottom of Cover Flow.") },
    { "Hide Duplicate Albums", N_("Hide duplicate album entries with matching title and artist.") },
    { "Hide Duplicate Songs",
      N_("Hide duplicate song entries inside Cover Flow album track lists.") },
    { "Log Failed Artwork",
      N_("Write artwork decode failures to the SD card for troubleshooting.") },
    /* Playback Settings */
    { "Play Mode", N_("Switch between sequential, repeat one, repeat all and shuffle modes.") },
    { "EQ", N_("Open Simple 3-band EQ or 30-band Parametric EQ with AutoEQ presets.") },
    { "Gapless", N_("Play consecutive tracks seamlessly with zero silence between them.") },
    { "Crossfade", N_("Smoothly fade between tracks for up to 15 seconds.") },
    { "Memory", N_("Restore your last queue and playback position after restarting.") },
    { "Resume Songs",
      N_("Remember playback position inside long tracks, podcasts and audiobooks.") },
    { "Require Output",
      N_("Pause or block playback when no headphones or audio output are connected.") },
    { "Gain", N_("Switch headphone amplifier output gain between Low and High.") },
    { "ReplayGain", N_("Normalize loudness automatically across tracks or albums using tags.") },
    { "Max Volume", N_("Set an upper volume cap to protect your ears and sensitive IEMs.") },
    { "playset_maxvol", N_("Set an upper volume cap to protect your ears and sensitive IEMs.") },
    { "Default Vol", N_("Set the volume level applied automatically at power-on.") },
    { "playset_bootvol", N_("Set the volume level applied automatically at power-on.") },
    { "Balance", N_("Shift left/right stereo channel balance.") },
    { "Mono Audio", N_("Mix left and right audio channels together into mono output.") },
    { "Swap L/R", N_("Swap left and right stereo channels.") },
    { "Enlarged Album Art",
      N_("Show full-screen album artwork after 10 seconds idle on Now Playing.") },
    { "playset_covermode",
      N_("Show full-screen album artwork after 10 seconds idle on Now Playing.") },
    { "Filters", N_("Select the DAC digital reconstruction filter characteristic.") },
    { "DSD Output", N_("Choose how DSD audio streams are decoded and output.") },
    { "USB Audio", N_("Configure USB DAC audio output and hardware volume behavior.") },
    { "Library & Folders",
      N_("Configure artist tags, album list/grid view, sorting and Folder Root.") },
    /* Library & Folders */
    { "Artists", N_("Group Artists by Track Artist or Album Artist tag.") },
    { "Album View",
      N_("Switch Library -> Albums between List (with Year · Artist) and Cover Grid.") },
    { "Artist Album Order",
      N_("Sort an artist's albums chronologically by Year or alphabetically A-Z.") },
    { "Year Order", N_("Order albums by Year newest first or oldest first.") },
    { "Albums Sort",
      N_("Default sort order for Library -> Albums: Name, Artist, Year or Recently Added.") },
    { "Songs Sort", N_("Default sort order for Library -> Songs: Title, Artist, Album or Year.") },
    { "Artist Albums Sort", N_("Default sort order for an artist's albums: Year or Name.") },
    { "Playlists Sort", N_("Default sort order for Playlists: Name or Modified.") },
    { "Folder Root",
      N_("Start Folder browsing directly inside a chosen top-level SD card folder.") },
    { "Folder", N_("Automatically continue playback into the next folder when one finishes.") },
    { "Folder Album Cover", N_("Display embedded or folder artwork while browsing folders.") },
    { "playset_foldercover", N_("Display embedded or folder artwork while browsing folders.") },
    /* Power */
    { "Idle Mode", N_("Choose Off, Auto-Shutdown or Auto-Standby (5 min) when playback is idle.") },
    { "Shutdown Timer",
      N_("Power the Q2 completely off after this idle duration (10 min to 2 hours).") },
    { "Auto-Standby", N_("Put the Q2 into low-power standby after idle playback stops.") },
    { "Auto-Shutdown", N_("Power the Q2 completely off after an idle period.") },
    { "Sleep Timer", N_("Automatically pause playback and power down after a countdown.") },
    { "Standby Shutdown",
      N_("Power off completely if the Q2 stays asleep in Standby past this hour limit.") },
    { "Standby Limit", N_("Power off completely if the Q2 stays asleep past this hour limit.") },
    { "Charge Limit", N_("Stop battery charging at 80%, preserving long-term battery health.") },
    { "USB Charging", N_("Enable or limit battery charging while connected over USB.") },
    { "Smart Wi-Fi",
      N_("Power down the Wi-Fi radio when idle and wake it automatically on demand.") },
    { "In-Vehicle Mode", N_("Start and stop playback automatically with USB power in a car.") },
    { "system_carmode", N_("Start and stop playback automatically with USB power in a car.") },
    { "Battery History", N_("Inspect battery discharge history and runtime statistics.") },
    /* Bluetooth & Lock Screen */
    { "Resume on Connect",
      N_("Automatically resume playback when a Bluetooth audio device connects.") },
    { "Control Device Volume",
      N_("Sync the Q2's volume directly with connected Bluetooth headphones.") },
    { "Receive Audio", N_("Use the Q2 as a Bluetooth DAC receiver for your phone or computer.") },
    { "Background", N_("Choose Cover Colour, Plain or Blurred Cover for the lock screen.") },
    { "Classic Slider", N_("Use the classic glossy unlock slider on the lock screen.") },
    { "Return Unlocks", N_("Allow pressing Return to dismiss the lock screen.") },
    { "Wheel Unlocks", N_("Spin the wheel to slide the lock knob instead of adjusting volume.") },
    { "Hide Streaming", N_("Hide the Streaming entry from the Home menu.") },
    { "Hide Folder", N_("Hide the Folder entry from the Home menu.") },
    /* Now Playing Options */
    { "Up Next", N_("View and reorder tracks coming up in the playback queue.") },
    { "Go to Artist", N_("Open the current track's artist page.") },
    { "Go to Album", N_("Open the current track's album page.") },
    { "Go to Folder", N_("Open the folder containing the current track.") },
    { "Shuffle", N_("Toggle shuffled playback order for the current queue.") },
    { "Repeat", N_("Cycle repeat mode between Off, Repeat All and Repeat One.") },
    { "Playback Speed",
      N_("Adjust playback speed (1x, 1.25x, 1.5x, 2x). Only affects audio files below 48 kHz.") },
    { "Add to Playlist", N_("Add the current track to a playlist.") },
    { "Download", N_("Search and download cover art and lyrics for this track.") },
    { "EQ", N_("Open the Equalizer to configure PEQ, 3-Band or preset curves.") },
    { "Night Mode", N_("Warm screen colours at night (Off, On or Auto 19:00-7:00).") },
};

/* Match a row's visible label text (stripping ": value" or " (info)") to its description.
 * Checks both the canonical English/stock key and its active translation so the Settings Guide
 * continues to work in non-English languages. */
const char *settings_desc_for(const char *title) {
    if (!title || !*title) return (void *)0;
    char base[96];
    unsigned n = 0;
    while (title[n] && n < sizeof base - 1 && title[n] != ':' &&
           !(title[n] == ' ' && title[n + 1] == '(')) {
        base[n] = title[n];
        ++n;
    }
    while (n > 0 && base[n - 1] == ' ') --n;
    base[n] = 0;
    if (!n) return (void *)0;
    for (unsigned i = 0; i < sizeof descs / sizeof *descs; ++i)
        if (!strcmp(base, descs[i].key)) return tr(descs[i].desc);
    for (unsigned i = 0; i < sizeof descs / sizeof *descs; ++i) {
        const char *t = tr(descs[i].key);
        if (t != descs[i].key && !strcmp(base, t)) return tr(descs[i].desc);
    }
    return (void *)0;
}

/* First non-empty tr_text property found inside a row widget (label or hscroll_label). */
static int row_tr_key(widget_t *w, char *out, unsigned cap, int depth) {
    if (!w || depth > 4) return 0;
    const char *type = widget_get_type(w);
    if (!tk_strcmp(type, "hscroll_label") || !tk_strcmp(type, "label")) {
        const char *tr_k = widget_get_prop_str(w, "tr_text", "");
        if (tr_k && *tr_k) {
            tk_snprintf(out, cap, "%s", tr_k);
            return 1;
        }
    }
    for (unsigned i = 0, n = widget_count_children(w); i < n; ++i)
        if (row_tr_key(widget_get_child(w, i), out, cap, depth + 1)) return 1;
    return 0;
}

/* First non-empty text found inside a row widget (label or hscroll_label). */
static int row_label_text(widget_t *w, char *out, unsigned cap, int depth) {
    if (!w || depth > 4) return 0;
    const char *type = widget_get_type(w);
    if (!tk_strcmp(type, "hscroll_label") || !tk_strcmp(type, "label")) {
        out[0] = 0;
        widget_get_text_utf8(w, out, cap);
        if (out[0]) return 1;
        const char *tr_k = widget_get_prop_str(w, "tr_text", "");
        if (tr_k && *tr_k) {
            tk_snprintf(out, cap, "%s", tr_k);
            return 1;
        }
    }
    for (unsigned i = 0, n = widget_count_children(w); i < n; ++i)
        if (row_label_text(widget_get_child(w, i), out, cap, depth + 1)) return 1;
    return 0;
}

/* Horizontal inset clearing the Q2's rounded bottom glass (GLASS_R, GLASS_SLACK) at screen_y..+h.
 */
static int glass_inset(int screen_y, int h) {
    int d = screen_y + h - (320 - GLASS_R);
    if (d <= 0) return DESC_PAD_X;
    if (d > GLASS_R) d = GLASS_R;
    int rem = GLASS_R * GLASS_R - d * d, s = 0;
    while ((s + 1) * (s + 1) <= rem) ++s;
    int inset = GLASS_R - s + GLASS_SLACK;
    return inset > DESC_PAD_X ? inset : DESC_PAD_X;
}

/* Word-wrap wide string ws[0..len) into at most DESC_LINES lines into sg's cache, insetting each
 * line to clear the Q2's rounded bottom glass corners when drawn at the bottom. */
static void wrap_build(canvas_t *canvas, const char *desc, int ww, int y, int win_y) {
    unsigned len = wide_text(sg.wrap_ws, sizeof sg.wrap_ws / sizeof *sg.wrap_ws, desc);
    sg.wrap_lines = 0;
    if (!len) return;
    int px = DESC_PX;
    sg.wrap_face = theme_face(sg.wrap_ws, (int)len, &px);
    sg.wrap_px = px;
    canvas_set_font(canvas, sg.wrap_face, (unsigned)px);
    unsigned pos = 0;
    for (int line = 0; line < DESC_LINES && pos < len; ++line) {
        while (pos < len && sg.wrap_ws[pos] == ' ') ++pos;
        if (pos >= len) break;
        int ly = y + line * DESC_LINE_H;
        int pad = glass_inset(win_y + ly, DESC_PX);
        int max_w = ww - 2 * pad;
        if (max_w <= 0) break;
        unsigned rem = len - pos;
        unsigned lo = 1, hi = rem, fit_ok = 0;
        while (lo <= hi) {
            unsigned mid = lo + (hi - lo) / 2;
            if (canvas_measure_text(canvas, sg.wrap_ws + pos, mid) <= (float)max_w)
                fit_ok = mid, lo = mid + 1;
            else
                hi = mid - 1;
        }
        unsigned take;
        if (fit_ok == rem) {
            take = rem;
        } else if (line == DESC_LINES - 1) {
            take = fit_ok ? fit_ok : 1;
        } else {
            unsigned cut = 0;
            for (unsigned k = fit_ok; k > 0; --k)
                if (sg.wrap_ws[pos + k] == ' ') {
                    cut = k;
                    break;
                }
            take = cut ? cut : (fit_ok ? fit_ok : 1);
        }
        sg.wrap_pos[line] = (unsigned short)pos;
        sg.wrap_len[line] = (unsigned short)take;
        sg.wrap_pad[line] = (short)pad;
        sg.wrap_lines = line + 1;
        pos += take;
    }
}

/* Paint the linger-triggered description overlay at the bottom (or top if the selected row
 * overlaps the bottom band) of a settings window. */
void settings_guide_paint(widget_t *w, canvas_t *canvas) {
    if (!w || !canvas || !P(canvas, CANVAS_LCD) || !sg.shown || sg.last_win != w ||
        !settings_guide_page(w) || !settings_guide_on())
        return;
    int ww = I(w, W_W), wh = I(w, W_H);
    if (ww <= 2 * DESC_PAD_X || wh <= DESC_H) return;
    int py = sg.top_place ? 0 : wh - DESC_H, win_y = 320 - wh;
    void *lcd = P(canvas, CANVAS_LCD);
    unsigned fill = (unsigned)I(lcd, LCD_FILL_COLOR);
    unsigned text = (unsigned)I(lcd, LCD_TEXT_COLOR);
    int light = ipod_light();
    unsigned bg = light ? RGBA(0xf0f2f5) : RGBA(0x16181c);
    unsigned line = light ? RGBA(0xd0d4dc) : RGBA(0x2d3139);
    unsigned ink = light ? RGBA(0x4b525e) : RGBA(0xb0b6c0);
    neo_band_colors(&bg, &line, &ink);
    stock_canvas_set_fill_color(canvas, bg);
    canvas_fill_rect(canvas, 0, py, ww, DESC_H);
    stock_canvas_set_fill_color(canvas, line);
    canvas_fill_rect(canvas, 0, sg.top_place ? py + DESC_H - 1 : py, ww, 1);
    if (sg.wrap_win != w || sg.wrap_row != sg.last_row || sg.wrap_ww != ww || sg.wrap_py != py ||
        sg.wrap_win_y != win_y) {
        widget_t *row = sg.last_row ? sg.last_row : selected_row(w);
        char title[128] = "", tr_k[96] = "";
        if (row) {
            row_tr_key(row, tr_k, sizeof tr_k, 0);
            row_label_text(row, title, sizeof title, 0);
        }
        const char *desc = tr_k[0] ? settings_desc_for(tr_k) : (void *)0;
        if (!desc) desc = settings_desc_for(title);
        if (!desc) desc = title[0] ? title : tr("Select a setting to adjust.");
        wrap_build(canvas, desc, ww, py + DESC_TOP_PAD, win_y);
        sg.wrap_win = w, sg.wrap_row = sg.last_row;
        sg.wrap_ww = ww, sg.wrap_py = py, sg.wrap_win_y = win_y;
    }
    if (sg.wrap_lines) {
        int raw = st.raw_ink;
        st.raw_ink = 1;
        canvas_set_font(canvas, sg.wrap_face, (unsigned)sg.wrap_px);
        stock_canvas_set_text_color(canvas, ink);
        for (int i = 0; i < sg.wrap_lines; ++i)
            canvas_draw_text(canvas, sg.wrap_ws + sg.wrap_pos[i], sg.wrap_len[i], sg.wrap_pad[i],
                             py + DESC_TOP_PAD + i * DESC_LINE_H);
        st.raw_ink = raw;
    }
    stock_canvas_set_fill_color(canvas, fill);
    stock_canvas_set_text_color(canvas, text);
}
