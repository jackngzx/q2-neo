"""RockWheel-inspired controls, settings buckets/descriptions, and album Year · Artist subtext."""
import ctypes as C
import struct

import pytest

from conftest import O, Config, Deques, pod_value
from test_nav_display_library import KEYS, Display, Settings, Ui, button_of, titles, writes

EVENT_KEY = O['EVENT_KEY']
KEY_PLAY, KEY_CENTER, KEY_RETURN = O['KEY_PLAY'], O['KEY_CENTER'], O['KEY_RETURN']
INPUT_KEYS, INPUT_KEY_SIZE, INPUT_KEY_TIME = O['INPUT_KEYS'], O['INPUT_KEY_SIZE'], O['INPUT_KEY_TIME']
ROW_INDEX, REC_YEAR, CLASS_ALBUMS = O['ROW_INDEX'], O['REC_CUE_END'], O['CLASS_ALBUMS']
CANVAS_LCD, LCD_FILL_COLOR, LCD_TEXT_COLOR = O['CANVAS_LCD'], O['LCD_FILL_COLOR'], O['LCD_TEXT_COLOR']
STOP = 11


def key_event(key):
    buf = C.create_string_buffer(0x40)
    struct.pack_into('<i', buf, EVENT_KEY, key)
    return buf


def input_status(key, ts):
    buf = C.create_string_buffer(0x400)
    struct.pack_into('<i', buf, INPUT_KEYS, key)
    struct.pack_into('<Q', buf, INPUT_KEYS + INPUT_KEY_TIME, ts)
    return buf


def set_lit(fw, lit=1):
    fw.var('g_backlight_status', C.c_ubyte).value = lit
    fw.var('g_testmode_flag', C.c_ubyte).value = 0
    fw.var('g_guideflag', C.c_ubyte).value = 0
    fw.var('g_poweroff_state', C.c_ubyte).value = 0


def test_rockwheel_defaults_out_of_the_box(fw):
    Config(fw)
    assert pod_value(fw, 'POD_ARTIST_CF') == 1
    assert pod_value(fw, 'POD_YEAR_OLD') == 1
    assert pod_value(fw, 'POD_HOLD_HOME') == 1
    assert pod_value(fw, 'POD_HOLD_PLAY') == 1
    assert pod_value(fw, 'POD_NP_HOLD_CENTER') == 1
    assert pod_value(fw, 'POD_NP_HOLD_PLAY') == 1
    assert pod_value(fw, 'POD_SETTINGS_GUIDE') == 1


def test_np_hold_center_opens_options_and_swallows_release(fw):
    ui = Ui(fw)
    Config(fw, NPHOLDCENTER=b'1')
    set_lit(fw, 1)
    win = ui.window('playing_page')
    ids = input_status(KEY_CENTER, 123456)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    opened = []
    fw.mock('window_create', lambda p, x, y, w, h, *_: opened.append(ui.window('')) or opened[-1].addr)
    stock_called = []
    fw.mock('stock_keylong_trampoline', lambda *_: stock_called.append(1) or 0)
    ev = key_event(KEY_CENTER)
    keylong = fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)
    # First hold opens Now Playing Options; repeated 1s long-press for same timestamp is suppressed
    assert keylong(None, C.addressof(ev)) == STOP
    assert keylong(None, C.addressof(ev)) == STOP
    assert len(opened) == 1 and opened[0].name == 'np_options_page' and not stock_called
    # Releasing that held Centre key is swallowed before stock or list handlers run
    keyup = fw.fn('ringnav', C.c_int, C.c_void_p, C.c_void_p)
    assert keyup(None, C.addressof(ev)) == STOP
    # Subsequent fresh Centre release is NOT swallowed by the cleared latch
    assert fw.fn('hold_center_released', C.c_int)() == 0
    assert win.addr


def test_np_hold_center_non_np_still_shutdown(fw):
    ui = Ui(fw)
    Config(fw, NPHOLDCENTER=b'1')
    set_lit(fw, 1)
    # On home_page (not Now Playing), Hold Centre still runs stock Shut Down
    ui.window('home_page')
    stock_called = []
    fw.mock('stock_keylong_trampoline', lambda *_: stock_called.append(1) or 0)
    ev = key_event(KEY_CENTER)
    assert fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)(None, C.addressof(ev)) == 0
    assert stock_called == [1]


def test_np_hold_center_explicit_shutdown_setting(fw):
    ui = Ui(fw)
    Config(fw, NPHOLDCENTER=b'0')
    set_lit(fw, 1)
    ui.window('playing_page')
    stock_called = []
    fw.mock('stock_keylong_trampoline', lambda *_: stock_called.append(1) or 0)
    ev = key_event(KEY_CENTER)
    assert fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)(None, C.addressof(ev)) == 0
    assert stock_called == [1]


def test_np_hold_center_uses_fast_700ms_threshold_only_when_remapped(fw):
    ui = Ui(fw)
    Config(fw, NPHOLDCENTER=b'1')
    set_lit(fw, 1)
    ui.window('playing_page')
    timers = []
    fw.mock('timer_add', lambda fn, ctx, ms, *_: timers.append(ms) or 1)
    hold_timer = fw.fn('ringnav_hold_timer', C.c_uint, C.c_void_p, C.c_void_p, C.c_uint, C.c_int)
    hold_timer(0, 0, 1000, KEY_CENTER)
    assert timers == [700]
    info_ptr = fw.fn('ringnav_hold_info', C.c_void_p, C.c_void_p, C.c_int)(0, KEY_CENTER)
    assert C.c_int.from_address(info_ptr + 4).value == 700
    # Outside Now Playing, Centre keeps stock 1000 ms
    ui.window('home_page')
    hold_timer(0, 0, 1000, KEY_CENTER)
    assert timers[-1] == 1000


def test_np_hold_play_locks_screen_by_default(fw):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    ui.window('playing_page')
    ids = input_status(KEY_PLAY, 98765)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    keyups = []
    fw.mock('on_wm_keyup_fun', lambda ctx, ev, *_: keyups.append(C.c_int.from_address(ev + EVENT_KEY).value) or 0)
    ev = key_event(KEY_PLAY)
    assert fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)(None, C.addressof(ev)) == STOP
    assert keyups == [KEY_CENTER]  # screen_off() replays KEY_CENTER release to stock


def test_universal_hold_play_opens_now_playing_outside_np(fw):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    ui.window('home_page')
    ids = input_status(KEY_PLAY, 55555)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    # Mock queue loaded by giving mcl_pdeqplaylist a 1-element deque
    deqs = Deques(fw)
    rec = C.create_string_buffer(0x60)
    q = deqs.new([C.addressof(rec)])
    fw.var('fw_ctx_mcl_pdeqplaylist', C.c_void_p).value = q
    switched = []
    fw.mock('navigator_switch_to_with_context', lambda page, ctx, *_: switched.append(C.string_at(page).decode()) or 0)
    ev = key_event(KEY_PLAY)
    assert fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)(None, C.addressof(ev)) == STOP
    assert switched == ['playing_page']


def test_universal_hold_play_toasts_when_nothing_playing(fw):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    ui.window('home_page')
    ids = input_status(KEY_PLAY, 66666)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    toasts = []
    fw.mock('navigator_to_with_context', lambda page, info, *_: toasts.append(C.string_at(info + 8).decode()) or 0)
    ev = key_event(KEY_PLAY)
    assert fw.fn('ringnav_keylong', C.c_int, C.c_void_p, C.c_void_p)(None, C.addressof(ev)) == STOP
    assert toasts == ['Nothing playing']


def test_controls_page_cycles_holds_and_opens_np_hold_pickers(fw):
    ui = Ui(fw)
    Config(fw)
    settings = Settings(fw, ui, keytone=0)
    page = Display(fw, ui)
    ui.click(button_of(settings.view, 'Controls'))
    view = page.view()
    bucket_items = [item for item in view.children if item.name == '_q2_bucket']
    assert [item.children[0].text for item in bucket_items] == [
        'Wheel & Feedback', 'Button Holds', 'Now Playing', 'Lock & Wake',
    ]
    # Bucket rows are disabled via widget_set_enable(item, 0) so wheel navigation skips them,
    # and their child labels are hidden so AWTK does not draw a duplicate title over settings_bucket_paint.
    disabled = {args[0] for _, args in fw.calls('widget_set_enable') if args[1] == 0}
    assert all(item.addr in disabled for item in bucket_items)
    assert all(not item.children[0].visible for item in bucket_items)
    # All five hold rows cycle cleanly inline as 2-option toggles
    hold_btns = [item.children[0] for item in view.children if item.name != '_q2_bucket'
                 and any(l.text in ('Hold Return', 'Hold Play', 'Hold Centre') for l in item.labels())]
    assert len(hold_btns) == 5
    for btn in hold_btns:
        ui.click(btn)
    written = dict(writes(fw))
    assert written['HOLDRETURN'] == 0
    assert written['HOLDPLAY'] == 0
    assert written['HOLDCENTER'] == 0
    assert written['NPHOLDCENTER'] == 0
    assert written['NPHOLDPLAY'] == 0


def make_clickable(w):
    w._emitter, w._item = C.create_string_buffer(0x10), C.create_string_buffer(0x30)
    struct.pack_into('<i', w._item, O['EMIT_TYPE'], O['EVT_CLICK'])
    struct.pack_into('<Q', w._emitter, 0, C.addressof(w._item))
    struct.pack_into('<Q', w.block, O['W_EMITTER'], C.addressof(w._emitter))
    return w


def test_settings_guide_linger_smart_placement_and_picker_suppression(fw):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    fw.mock('widget_get_prop_bool', lambda w, name, default, *_: default)
    win = ui.window('sysset_page')
    win.box = (0, 0, 375, 294)
    lst = ui.add('list_view', win, (0, 0, 375, 294), 'list_sysset')
    sv = ui.add('scroll_view', lst, (0, 0, 375, 294), 'scroll_view_sysset')
    sv.block[O['VIEW_VERTICAL']] = 1
    top_item = ui.add('list_item', sv, (0, 0, 375, 36), 'row_top')
    top_btn = make_clickable(ui.add('button', top_item, (0, 0, 375, 36)))
    top_lbl = ui.add('label', top_btn, (20, 0, 200, 36))
    top_lbl.text = 'Playback'
    bot_item = ui.add('list_item', sv, (0, 250, 375, 36), 'row_bot')
    bot_btn = make_clickable(ui.add('button', bot_item, (0, 0, 375, 36)))
    bot_lbl = ui.add('label', bot_btn, (20, 0, 200, 36))
    bot_lbl.text = 'System'
    # Full list height is always preserved (overlay does not shrink the list)
    assert fw.fn('settings_list_height', C.c_int, C.c_void_p, C.c_int)(lst.addr, 0) == 294
    # Description lookup matches new hub entries and strips ": value" / " (info)" suffixes
    desc_fn = fw.fn('settings_desc_for', C.c_char_p, C.c_char_p)
    assert b'Home' in desc_fn(b'Hold Return: Home')
    assert b'Options' in desc_fn(b'Hold Centre: Options')
    assert b'80%' in desc_fn(b'Charge Limit (80%)')
    assert b'1.5 seconds' in desc_fn(b'Settings Guide')
    assert b'Play Mode' in desc_fn(b'Playback')
    assert b'Gain' in desc_fn(b'Audio & Output')
    # Linger timer (1500 ms): nothing paints before the timer fires
    timers = []
    fw.mock('timer_add', lambda fn, ctx, ms, *_: timers.append((fn, ms)) or len(timers))
    fw.mock('timer_remove', lambda *_: 0)
    drawn = []
    lcd = C.create_string_buffer(0x100)
    canvas = C.create_string_buffer(0x100)
    C.c_void_p.from_address(C.addressof(canvas) + CANVAS_LCD).value = C.addressof(lcd)
    fw.mock('canvas_measure_text', lambda c, s, n, *_: float(n * 8))
    fw.mock('canvas_draw_text', lambda c, s, n, x, y, *_: drawn.append((y, ''.join(chr(C.c_uint.from_address(s + 4 * k).value) for k in range(n)))) or 0)
    select_fn = fw.fn('settings_guide_select', None, C.c_void_p, C.c_void_p)
    paint_fn = fw.fn('settings_guide_paint', None, C.c_void_p, C.c_void_p)
    cancel_fn = fw.fn('settings_guide_cancel', None)
    sv.props['_ringnav_index'] = 0
    select_fn(sv.addr, top_btn.addr)
    assert timers[-1][1] == 1500
    paint_fn(win.addr, C.addressof(canvas))
    assert not drawn
    # Firing the 1.5 s timer on a top row shows the overlay at the bottom (y >= 294 - 66)
    C.CFUNCTYPE(C.c_int, C.c_void_p)(timers[-1][0])(None)
    paint_fn(win.addr, C.addressof(canvas))
    assert drawn and all(y >= 294 - 66 for y, _ in drawn)
    # Smart placement: lingering on a row overlapping the bottom 66 px band flips the overlay to top (y < 66)
    drawn.clear()
    sv.props['_ringnav_index'] = 1
    select_fn(sv.addr, bot_btn.addr)
    C.CFUNCTYPE(C.c_int, C.c_void_p)(timers[-1][0])(None)
    paint_fn(win.addr, C.addressof(canvas))
    assert drawn and all(y < 66 for y, _ in drawn)
    # Cancelling (touch / navigation) immediately hides the overlay
    drawn.clear()
    cancel_fn()
    paint_fn(win.addr, C.addressof(canvas))
    assert not drawn
    # Simple pickers (marked via settings_picker_mark or stock CHOICE pages) suppress the footer
    assert fw.fn('settings_guide_page', C.c_int, C.c_void_p)(win.addr) == 1
    fw.fn('settings_picker_mark', None, C.c_void_p)(sv.addr)
    assert fw.fn('settings_guide_page', C.c_int, C.c_void_p)(win.addr) == 0
    keylock = ui.window('keylock_page')
    assert fw.fn('settings_guide_page', C.c_int, C.c_void_p)(keylock.addr) == 0


def test_settings_guide_off_keeps_builtin_buckets_and_suppresses_linger(fw):
    ui = Ui(fw)
    Config(fw, SETTINGSGUIDE=b'0')
    win = ui.window('sysset_page')
    win.box = (0, 0, 375, 290)
    lst = ui.add('list_view', win, (0, 30, 375, 260), 'list_sysset')
    assert fw.fn('settings_list_height', C.c_int, C.c_void_p, C.c_int)(lst.addr, 30) == 260
    page = Settings(fw, ui)
    buckets = [item for item in page.view.children if item.name == '_q2_bucket']
    assert buckets and all(b.visible for b in buckets)
    timers = []
    fw.mock('timer_add', lambda fn, ctx, ms, *_: timers.append(ms) or 1)
    fw.fn('settings_guide_select', None, C.c_void_p, C.c_void_p)(page.view.addr, page.view.children[1].addr)
    assert not timers


def test_album_meta_formats_year_and_artist_on_list_rows(fw):
    ui = Ui(fw)
    Config(fw)
    fmt = fw.fn('album_meta_format', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_char_p)
    buf = C.create_string_buffer(128)
    assert fmt(buf, 128, 2016, b'Various Artists') == 1
    assert buf.value.decode() == '2016 · Various Artists'
    assert fmt(buf, 128, 2023, b'') == 1
    assert buf.value.decode() == '2023'
    assert fmt(buf, 128, 0, b'Various Artists') == 0

    # End-to-end album_meta_tag + album_meta_sync on a table_row
    fw.var('fw_ctx_album_modetype', C.c_int).value = 0
    fw.var('fw_ctx_g_class_type', C.c_int).value = CLASS_ALBUMS
    rec = C.create_string_buffer(0x60)
    struct.pack_into('<i', rec, REC_YEAR, 2018)
    deqs = Deques(fw)
    show = deqs.new([C.addressof(rec)])
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = show
    win = ui.window('album_page')
    row = ui.add('table_row', win)
    struct.pack_into('<i', row.block, ROW_INDEX, 0)
    btn = ui.add('button', row)
    lbl = ui.add('hscroll_label', btn)
    lbl.text = 'Various Artists'
    fw.fn('album_meta_tag', None, C.c_void_p)(lbl.addr)
    sync = fw.fn('album_meta_sync', None, C.c_void_p)
    sync(lbl.addr)
    assert lbl.text == '2018 · Various Artists'
    # Idempotent on subsequent paints
    sync(lbl.addr)
    assert lbl.text == '2018 · Various Artists'
    # Grid mode leaves labels untouched
    fw.var('fw_ctx_album_modetype', C.c_int).value = 1
    lbl2 = ui.add('hscroll_label', btn)
    lbl2.text = 'Grid Title'
    fw.fn('album_meta_tag', None, C.c_void_p)(lbl2.addr)
    sync(lbl2.addr)
    assert lbl2.text == 'Grid Title'


def test_album_view_boot_defaults_to_list_overriding_legacy_stock_grid(fw):
    mode = fw.var('fw_ctx_album_modetype', C.c_int)
    fw.mock('config_playmode', lambda m, n, *_: 0)
    # Without Q2POD ALBUMGRID, boot resets a legacy stock PLAYSET ALBUMTYPE=1 to vertical List (0)
    Config(fw, ALBUMTYPE=b'1')
    mode.value = 1
    fw.fn('ringnav_bootmode', C.c_int, C.c_int, C.c_int)(0, 0)
    assert mode.value == 0
    # Boot always keeps Albums in vertical List (0), ignoring stale PLAYSET ALBUMTYPE or Q2POD ALBUMGRID
    Config(fw, ALBUMGRID=b'1')
    mode.value = 1
    fw.fn('ringnav_bootmode', C.c_int, C.c_int, C.c_int)(0, 0)
    assert mode.value == 0


def test_neo_default_theme_hsl_multicolor_and_tint(fw, st):
    ui = Ui(fw)
    Config(fw, LIGHT=b'0')
    assert fw.fn('accent', C.c_int)() >= 0
    # Integer HSL->RGB sanity: red (0 deg), green (120 deg), blue (240 deg), white, black
    hsl = fw.fn('neo_hsl_rgb', C.c_uint, C.c_int, C.c_int, C.c_int)
    assert hsl(0, 1000, 500) == 0xff0000
    assert hsl(120, 1000, 500) == 0x00ff00
    assert hsl(240, 1000, 500) == 0x0000ff
    assert hsl(0, 0, 1000) == 0xffffff and hsl(0, 0, 0) == 0x000000
    # Multicolor changes accent by section: System (home_page) = blue, Music (album_page) = pink-red
    ui.window('home_page')
    sys_acc = fw.fn('neo_accent_rgb', C.c_uint)()
    ui.window('album_page')
    mus_acc = fw.fn('neo_accent_rgb', C.c_uint)()
    assert sys_acc != mus_acc and (mus_acc >> 16) > (mus_acc & 0xff) and (sys_acc & 0xff) > (sys_acc >> 16)
    # Default dark ground (Tinted Background Off) is #191819; Tinted On shifts ground off neutral
    assert fw.fn('neo_ground_rgb', C.c_uint)() == 0x191819
    st('own', i=KEYS.index('NEO_TINT')).value = 1
    assert fw.fn('neo_ground_rgb', C.c_uint)() != 0x191819


def test_cover_colors_extract_wcag_clamp_and_grey_fallback(fw):
    extract = fw.fn('cover_colors_extract', C.c_int, C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
                    C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(C.c_uint))
    clamp = fw.fn('cover_colors_clamp', C.c_uint, C.c_uint, C.c_uint, C.c_uint)
    contrast = fw.fn('cover_colors_contrast', C.c_uint, C.c_uint, C.c_uint)
    h, s, l, rgb = C.c_int(), C.c_int(), C.c_int(), C.c_uint()
    # Solid vibrant blue 16x16 RGBA bitmap -> extracted hue near 240 deg
    blue_px = bytes([30, 90, 230, 255]) * (16 * 16)
    assert extract(blue_px, 16, 16, 16 * 4, 1, C.byref(h), C.byref(s), C.byref(l), C.byref(rgb)) == 1
    assert 200 <= h.value <= 250 and s.value > 500
    # Monochrome grey cover -> returns 0 so theme falls back to default color
    grey_px = bytes([128, 128, 128, 255]) * (16 * 16)
    assert extract(grey_px, 16, 16, 16 * 4, 1, C.byref(h), C.byref(s), C.byref(l), C.byref(rgb)) == 0
    # RGB565 vibrant orange cover -> extracted hue near red/orange
    p565 = struct.pack('<H', (31 << 11) | (24 << 5) | 2) * (16 * 16)
    assert extract(p565, 16, 16, 16 * 2, 5, C.byref(h), C.byref(s), C.byref(l), C.byref(rgb)) == 1
    assert h.value < 50
    # WCAG contrast clamping raises dark text on dark ground to >= 4.5:1
    clamped = clamp(0x303030, 0x191819, 450)
    assert contrast(clamped, 0x191819) >= 450


def test_np_format_build_and_mode_cycle(fw, st):
    fmt = fw.fn('np_format_build', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)
    buf = C.create_string_buffer(64)
    assert fmt(buf, 64, 24, 96000, 1600) == 1 and buf.value == b'24/96  1.6 Mbps'
    assert fmt(buf, 64, 16, 44100, 980) == 1 and buf.value == b'16/44.1  980 kbps'
    assert fmt(buf, 64, 0, 0, 320) == 1 and buf.value == b'320 kbps'
    # Mode cycling on music track (no lyrics): NORMAL -> SCRUB -> RATING -> BIGCOVER -> NORMAL
    ui = Ui(fw)
    Config(fw)
    win = ui.window('playing_page')
    st('np_win').value = win.addr
    mode_cur = fw.fn('np_mode_current', C.c_int)
    mode_next = fw.fn('np_mode_next', None)
    mode_key = fw.fn('np_mode_key', C.c_int, C.c_void_p, C.c_uint)
    fw.fn('np_mode_reset', None)()
    assert mode_cur() == 0  # NP_MODE_NORMAL
    mode_next()
    assert mode_cur() == 1  # NP_MODE_SCRUB
    mode_next()
    assert mode_cur() == 2  # NP_MODE_SPEED (shows visual nudge for music)
    mode_next()
    assert mode_cur() == 3  # NP_MODE_BIGCOVER
    assert mode_key(win.addr, KEY_RETURN) == STOP and mode_cur() == 0
    # Spoken track also enters SPEED (2)
    st('rs_spoken').value = 1
    mode_next()
    assert mode_cur() == 1
    mode_next()
    assert mode_cur() == 2  # NP_MODE_SPEED
    fw.fn('np_mode_reset', None)()


def test_library_sort_comparators_and_context(fw):
    Config(fw)
    deqs = Deques(fw)
    def make_rec(rid, artist, year):
        r = C.create_string_buffer(0x60)
        ar_b = C.create_string_buffer(artist)
        struct.pack_into('<i', r, 0, rid)
        struct.pack_into('<i', r, REC_YEAR, year)
        C.c_void_p.from_address(C.addressof(r) + 0x18).value = C.addressof(ar_b)
        return r, ar_b
    r1, keep1 = make_rec(10, b'Coldplay', 2000)
    r2, keep2 = make_rec(25, b'The Beatles', 1969)
    r3, keep3 = make_rec(18, b'Radiohead', 2007)
    _keep = (r1, r2, r3, keep1, keep2, keep3)
    lst = deqs.new([C.addressof(r1), C.addressof(r2), C.addressof(r3)])
    set_sort = fw.fn('library_sort_set', None, C.c_int, C.c_int)
    apply_sort = fw.fn('library_sort_apply', None, C.c_void_p, C.c_int)
    # Sort Albums by Artist (mode 1): "The Beatles" (article stripped) -> "Coldplay" -> "Radiohead"
    set_sort(0, 1)
    apply_sort(lst, 0)
    ids = [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)]
    assert ids == [25, 10, 18]
    # Sort Albums by Year Ascending (mode 2): 1969 -> 2000 -> 2007
    set_sort(0, 2)
    apply_sort(lst, 0)
    ids = [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)]
    assert ids == [25, 10, 18]
    # Sort Albums by Year Descending (mode 3): 2007 -> 2000 -> 1969
    set_sort(0, 3)
    apply_sort(lst, 0)
    ids = [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)]
    assert ids == [18, 10, 25]
    # Sort Albums by Recently Added (mode 4): id desc 25 -> 18 -> 10
    set_sort(0, 4)
    apply_sort(lst, 0)
    ids = [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)]
    assert ids == [25, 18, 10]
    # Songs has 4 modes (Title, Artist, Album, Recently Added — no Year)
    sort_count = fw.fn('library_sort_count', C.c_int, C.c_int)
    sort_label = fw.fn('library_sort_label', C.c_char_p, C.c_int, C.c_int)
    assert sort_count(1) == 4 and sort_label(1, 3) == b'Recently Added'
    set_sort(1, 3)
    apply_sort(lst, 1)
    ids = [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)]
    assert ids == [25, 18, 10]
    ctx_for = fw.fn('library_sort_ctx_for', C.c_int, C.c_int, C.c_uint)
    assert (ctx_for(2, CLASS_ALBUMS), ctx_for(1, 0xf001), ctx_for(8, 0xf001), ctx_for(7, 0)) == (0, 1, 3, -1)


def test_album_detail_meta_trackno_and_artists_meta(fw):
    meta = fw.fn('album_detail_meta', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)
    tno = fw.fn('album_detail_trackno', None, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int, C.c_int)
    ameta = fw.fn('artists_meta_format', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int)
    buf = C.create_string_buffer(128)
    assert meta(buf, 128, 2016, 11, 42 * 60) == 1 and buf.value.decode() == '2016 · 11 songs · 42 min'
    assert meta(buf, 128, 0, 1, 0) == 1 and buf.value.decode() == '1 song'
    tno(buf, 128, 1, 5, 5, 0)
    assert buf.value == b'5'
    tno(buf, 128, 2, 3, 15, 1)
    assert buf.value == b'2-3'
    assert ameta(buf, 128, 1, 1) == 1 and buf.value.decode() == '1 album · 1 song'
    assert ameta(buf, 128, 3, 27) == 1 and buf.value.decode() == '3 albums · 27 songs'


def test_neo_active_page_preserves_overlays_and_stops_at_quick_settings(fw, st):
    ui = Ui(fw)
    Config(fw, LIGHT=b'0')
    assert fw.fn('accent', C.c_int)() >= 0
    np_win = ui.window('playing_page')
    st('np_win').value = np_win.addr
    active = fw.fn('neo_active_page', C.c_void_p)
    assert active() == np_win.addr
    # Transparent volume dialog over Now Playing keeps playing_page active
    ui.add('dialog', ui.wm, (0, 0, 375, 320), 'volume_dialog')
    assert active() == np_win.addr
    # Full-screen Quick Settings (statusbar_dialog) stops overlay walk
    qs = ui.add('dialog', ui.wm, (0, 0, 375, 320), 'statusbar_dialog')
    assert active() == qs.addr


def test_settings_guide_insets_bottom_lines_for_rounded_corners(fw):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    fw.mock('widget_get_prop_bool', lambda w, name, default, *_: default)
    win = ui.window('display_page')
    win.box = (0, 0, 375, 294)
    lst = ui.add('list_view', win, (0, 0, 375, 294), 'list_display')
    sv = ui.add('scroll_view', lst, (0, 0, 375, 294), 'scroll_view_display')
    sv.block[O['VIEW_VERTICAL']] = 1
    row = ui.add('list_item', sv, (0, 0, 375, 36), 'row_color')
    btn = make_clickable(ui.add('button', row, (0, 0, 375, 36)))
    lbl = ui.add('label', btn, (20, 0, 200, 36), 'lbl')
    lbl.text = 'Colour: Olive'
    timers = []
    fw.mock('timer_add', lambda fn, ctx, ms, *_: timers.append(fn) or len(timers))
    fw.mock('timer_remove', lambda *_: 0)
    sv.props['_ringnav_index'] = 0
    fw.fn('settings_guide_select', None, C.c_void_p, C.c_void_p)(sv.addr, btn.addr)
    C.CFUNCTYPE(C.c_int, C.c_void_p)(timers[-1])(None)
    xs = []
    lcd = C.create_string_buffer(0x100)
    canvas = C.create_string_buffer(0x100)
    C.c_void_p.from_address(C.addressof(canvas) + CANVAS_LCD).value = C.addressof(lcd)
    fw.mock('canvas_measure_text', lambda c, s, n, *_: float(n * 8))
    fw.mock('canvas_draw_text', lambda c, s, n, x, y, *_: xs.append(x) or 0)
    fw.fn('settings_guide_paint', None, C.c_void_p, C.c_void_p)(win.addr, C.addressof(canvas))
    assert len(xs) == 3 and xs[0] == 20 and xs[1] > xs[0] and xs[2] >= 48


def test_neo_coverflow_and_split_pane_follow_tint(fw, st):
    ui = Ui(fw)
    Config(fw, LIGHT=b'0', NEO_COLOR=b'10', NEO_TINT=b'1')
    assert fw.fn('accent', C.c_int)() >= 0
    dark_map = fw.fn('neo_dark_map', C.c_uint, C.c_uint)
    pane_rgb = fw.fn('neo_pane_rgb', C.c_uint)
    ground_rgb = fw.fn('neo_ground_rgb', C.c_uint)
    flat_page = fw.fn('flat_page', C.c_uint)
    # Dark pages and Cover Flow both map seamlessly to Neo's tinted ground; Split pane tints away from #292829
    ui.window('home_page')
    assert dark_map(0xff000000) != 0xff000000
    assert pane_rgb() != 0x292829
    ui.window('coverflow_page')
    g = ground_rgb()
    want = 0xff000000 | ((g & 0xff) << 16) | (g & 0xff00) | ((g >> 16) & 0xff)
    assert dark_map(0xff000000) == want and flat_page() == g
    # EQ 3-band surfaces (#1A1A1A pane, #333333 track) follow Neo's tinted dark palette
    p = pane_rgb()
    want_pane = 0xff000000 | ((p & 0xff) << 16) | (p & 0xff00) | ((p >> 16) & 0xff)
    t = fw.fn('neo_track_rgb', C.c_uint)()
    want_track = 0xff000000 | ((t & 0xff) << 16) | (t & 0xff00) | ((t >> 16) & 0xff)
    assert dark_map(0xff1a1a1a) == want_pane and dark_map(0xff333333) == want_track


def test_neo_bar_stale_detects_section_ground_change(fw):
    ui = Ui(fw)
    Config(fw, LIGHT=b'0', NEO_COLOR=b'0', NEO_TINT=b'1')
    assert fw.fn('accent', C.c_int)() >= 0
    bar_stale = fw.fn('neo_bar_stale', C.c_int)
    paint_bar = fw.fn('neo_paint_bar', None, C.c_void_p, C.c_void_p)
    bar = ui.add('view', ui.wm, (0, 0, 375, 30), 'system_bar')
    canvas = C.create_string_buffer(0x100)
    # Paint bar while on Music page (pink-red ground), then switch to usbmode_page (System blue ground)
    ui.window('album_page')
    paint_bar(bar.addr, C.addressof(canvas))
    assert bar_stale() == 0
    ui.window('usbmode_page')
    assert bar_stale() == 1
    paint_bar(bar.addr, C.addressof(canvas))
    assert bar_stale() == 0


def test_non_adjacent_twin_albums_keep_distinct_art_keys_under_year_sort(fw):
    deqs = Deques(fw)
    def make_album(rid, album, artist, year, path):
        r = C.create_string_buffer(0x60)
        ab, aa, pb = C.create_string_buffer(album), C.create_string_buffer(artist), C.create_string_buffer(path)
        struct.pack_into('<i', r, 0, rid)
        struct.pack_into('<i', r, REC_YEAR, year)
        C.c_void_p.from_address(C.addressof(r) + O['REC_ALBUM']).value = C.addressof(ab)
        C.c_void_p.from_address(C.addressof(r) + O['REC_ALBUM_ARTIST']).value = C.addressof(aa)
        C.c_void_p.from_address(C.addressof(r) + O['REC_PATH']).value = C.addressof(pb)
        return r, (ab, aa, pb)
    r0, k0 = make_album(1, b'Tapestry', b'Don McLean', 1970, b'/mnt/mmc/Don/1.flac')
    r1, k1 = make_album(2, b'Bridge Over Troubled Water', b'Simon & Garfunkel', 1970, b'/mnt/mmc/SG/1.flac')
    r2, k2 = make_album(3, b'Tapestry', b'Carole King', 1971, b'/mnt/mmc/Carole/1.flac')
    _keep = (r0, r1, r2, k0, k1, k2)
    show = deqs.new([C.addressof(r0), C.addressof(r1), C.addressof(r2)])
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = show
    art_name = fw.fn('ringnav_art_name', C.c_int, C.c_char_p, C.c_uint, C.c_uint, C.c_char_p)
    b0, b1, b2 = C.create_string_buffer(256), C.create_string_buffer(256), C.create_string_buffer(256)
    art_name(b0, 256, 0, b'Tapestry')
    art_name(b1, 256, 1, b'Bridge Over Troubled Water')
    art_name(b2, 256, 2, b'Tapestry')
    assert b0.value == b'Tapestry\x1fDon McLean'
    assert b1.value == b'Bridge Over Troubled Water'
    assert b2.value == b'Tapestry\x1fCarole King'


def test_hold_sanitize_keys_clears_stale_emitted_after_shutdown_cancel(fw):
    """After cancelling Shut Down?, stock AWTK leaves emitted=1 on empty slot 0 (key==0);
    ringnav_input must clear dead slots before stock_input_trampoline allocates KEY_PLAY."""
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    ui.window('playing_page')
    ids = C.create_string_buffer(0x400)
    # Slot 0: emptied by Centre release during modal Shut Down?, then stamped emitted=1 at 0x6b7a7c
    struct.pack_into('<iiQ', ids, INPUT_KEYS, 0, 1, 0)
    # Slot 1: empty with stale abort byte (+0x10)
    struct.pack_into('<iiQ', ids, INPUT_KEYS + INPUT_KEY_SIZE, 0, 0, 0)
    ids[INPUT_KEYS + INPUT_KEY_SIZE + 0x10] = b'\x01'
    # Slot 2: genuinely held key must remain untouched
    struct.pack_into('<iiQ', ids, INPUT_KEYS + 2 * INPUT_KEY_SIZE, KEY_RETURN, 1, 9999)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    seen = []

    def stock_input(wm, ev, *_):
        s0_emitted = struct.unpack_from('<i', ids, INPUT_KEYS + 4)[0]
        s1_abort = ids[INPUT_KEYS + INPUT_KEY_SIZE + 0x10][0]
        s2_key, s2_emitted = struct.unpack_from('<ii', ids, INPUT_KEYS + 2 * INPUT_KEY_SIZE)
        seen.append((s0_emitted, s1_abort, s2_key, s2_emitted))
        return 0

    fw.mock('stock_input_trampoline', stock_input)
    ev = C.create_string_buffer(0x40)
    struct.pack_into('<i', ev, O['EVENT_TYPE'], O['EVT_KEY_DOWN'])
    struct.pack_into('<i', ev, EVENT_KEY, KEY_PLAY)
    fw.fn('ringnav_input', C.c_int, C.c_void_p, C.c_void_p)(ui.wm.addr, C.addressof(ev))
    assert seen == [(0, 0, KEY_RETURN, 1)]


def test_neo_battery_icon_mode_paints_rounded_capsule_without_digits(fw):
    """Neo Battery: Icon (n=0) draws the rounded capsule + detached D-nub without digits, while
    Percent Inside (n>0) also renders centered knockout digits."""
    ui = Ui(fw)
    Config(fw, LIGHT=b'0', BATTERY=b'0')
    assert fw.fn('accent', C.c_int)() >= 0
    ui.window('home_page')
    lcd = C.create_string_buffer(0x80)
    canvas = C.create_string_buffer(0x100)
    C.c_void_p.from_address(C.addressof(canvas) + CANVAS_LCD).value = C.addressof(lcd)
    rects, texts = [], []
    fw.mock('canvas_fill_rect', lambda c, x, y, w, h, *_: rects.append((x, y, w, h)) or 0)
    fw.mock('canvas_draw_text_in_rect', lambda c, s, n, r, *_: texts.append(n) or 0)
    paint_at = fw.fn('neo_paint_battery_at', None, C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
                     C.c_uint, C.c_uint, C.c_uint, C.c_void_p, C.c_uint)
    # Icon-only (BATT_NEO_BODY_W x BATT_NEO_BODY_H, no digits): draws pill + detached 2-px D-nub, no text
    paint_at(C.addressof(canvas), 0, 6, O['BATT_NEO_BODY_W'], O['BATT_NEO_BODY_H'],
             65 << 3, 0x191819, 0xf5f5f5, None, 0)
    assert not texts
    assert (O['BATT_NEO_BODY_W'], 10, 1, O['BATT_NUB_H']) in rects
    assert (O['BATT_NEO_BODY_W'] + 1, 11, 1, O['BATT_NUB_H'] - 2) in rects
    # Percent Inside at arbitrary x/y (Lock Screen): draws digits centered inside pill
    s = (C.c_uint * 2)(ord('6'), ord('5'))
    paint_at(C.addressof(canvas), 309, 46, O['BATT_INSIDE_W'], O['BATT_INSIDE_H'],
             65 << 3, 0x201010, 0xffffff, C.addressof(s), 2)
    assert texts == [2]


def test_np_options_reopens_when_buried_under_another_page(fw):
    ui = Ui(fw)
    Config(fw)
    ui.window('playing_page')
    opened, closed = [], []
    fw.mock('window_create', lambda p, x, y, w, h, *_: opened.append(ui.window('')) or opened[-1].addr)
    fw.mock('window_manager_close_window_force', lambda wm, w, *_: closed.append(w) or 0)
    open_fn = fw.fn('np_options_open', C.c_int)
    assert open_fn() == 1 and len(opened) == 1
    first = opened[0].addr
    # Bury np_options_page under a sub-page and re-open: must close stale instance and open a new one.
    ui.window('playing_page')
    assert open_fn() == 1 and len(opened) == 2 and closed == [first]
    # Section header bands must keep 26 px height (BUCKET_H) so settings_bucket_paint() draws them:
    # list_view must NOT set item_height (which forces every child to 36 px in stock layout).
    lv = next(c for c in opened[1].children if c.kind == 'list_view')
    assert 'item_height' not in lv.props
    view = next(c for c in lv.children if c.kind == 'scroll_view')
    bands = [c for c in view.children if c.name == '_q2_bucket']
    assert len(bands) == 2 and all(b.box[3] == 26 for b in bands)


def test_np_mode_single_cb_guards_offscreen_and_reconciles_scrub_expiry(fw, st):
    ui = Ui(fw)
    Config(fw)
    set_lit(fw, 1)
    assert fw.fn('accent', C.c_int)() >= 0
    np_win = ui.window('playing_page')
    timers = []
    removed = []
    fw.mock('time_now_ms', lambda *_: 1000)
    fw.mock('timer_add', lambda fn, ctx, ms, *_: timers.append((fn, ms)) or len(timers))
    fw.mock('timer_remove', lambda tid, *_: removed.append(tid) or 0)
    mode_key = fw.fn('np_mode_key', C.c_int, C.c_void_p, C.c_uint)
    mode_cur = fw.fn('np_mode_current', C.c_int)

    # Single-press Centre arms single-press timer; Return cancels it even in NORMAL mode.
    assert mode_key(np_win.addr, KEY_CENTER) == STOP
    assert len(timers) == 1
    assert mode_key(np_win.addr, KEY_RETURN) == 0
    assert 1 in removed

    # If timer fires after navigating away to home_page, it must NOT cycle modes off-screen.
    ui.window('home_page')
    C.CFUNCTYPE(C.c_int, C.c_void_p)(timers[0][0])(None)
    assert mode_cur() == 0

    # When scrub_end() fires externally (e.g. 3s scrub timeout), nm.mode syncs back to NORMAL.
    fw.var('np_modes__nm', C.c_int * 5)[0] = 1  # NP_MODE_SCRUB
    st('scrub').value = 1
    fw.fn('scrub_end', None)()
    assert mode_cur() == 0


def test_cover_colors_extract_rejects_bad_stride_and_oversized_dims(fw):
    extract = fw.fn('cover_colors_extract', C.c_int, C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
                    C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p)
    buf = (C.c_ubyte * 64)(*([255, 0, 0, 255] * 16))
    assert extract(buf, 4, 4, 8, 1, None, None, None, None) == 0  # stride < w * 4
    assert extract(buf, 4097, 4, 4097 * 4, 1, None, None, None, None) == 0  # w > 4096
    assert extract(buf, 4, 4097, 16, 1, None, None, None, None) == 0  # h > 4096


def test_np_format_probe_skips_urls_and_dotted_folders(fw):
    probe = fw.fn('np_format_probe', C.c_int, C.c_char_p, C.POINTER(C.c_char_p), C.POINTER(C.c_char_p))
    opens = []
    fw.mock('fw_open', lambda p, *_: opens.append(C.string_at(p)) or -1)
    codec, detail = C.c_char_p(), C.c_char_p()
    assert probe(b'http://stream.example.com/live', C.byref(codec), C.byref(detail)) == 0
    assert codec.value == b'' and opens == []
    assert probe(b'/mnt/mmc/Dr. Dre/track', C.byref(codec), C.byref(detail)) == 0
    assert codec.value == b''


def test_library_sort_indicator_and_own_order(fw):
    ui = Ui(fw)
    Config(fw)
    deqs = Deques(fw)
    set_sort = fw.fn('library_sort_set', None, C.c_int, C.c_int)
    ind = fw.fn('library_sort_indicator', C.c_int, C.c_void_p, C.c_int, C.POINTER(C.c_uint), C.c_uint)
    own = fw.fn('library_sort_own_order', C.c_int, C.c_void_p, C.c_char_p)

    def make_rec(rid, artist=None, album_artist=None, album=None, year=0):
        # On 64-bit host, REC_ALBUM (0x14) and REC_ARTIST (0x18) are 4 bytes apart so 8-byte pointers overlap.
        assert not (artist is not None and album is not None)
        r = C.create_string_buffer(0x60)
        keep = []
        struct.pack_into('<i', r, 0, rid)
        struct.pack_into('<i', r, REC_YEAR, year)
        for key, val in (('REC_ARTIST', artist), ('REC_ALBUM_ARTIST', album_artist), ('REC_ALBUM', album)):
            if val is not None:
                buf = C.create_string_buffer(val)
                keep.append(buf)
                C.c_void_p.from_address(C.addressof(r) + O[key]).value = C.addressof(buf)
        return r, keep

    def query(win, sel):
        buf = (C.c_uint * 8)()
        n = ind(win.addr, sel, buf, 8)
        return ''.join(chr(buf[i]) for i in range(n)) if n > 0 else None

    recs_artist = [
        make_rec(1, artist=b'The Beatles', album_artist=b'The Clash', year=1975),
        make_rec(2, artist=b'Pink Floyd', album_artist=b'', year=1984),
        make_rec(3, artist='édith piaf'.encode('utf-8'), album_artist=b'', year=1999),
        make_rec(4, artist=b'', album_artist=b'', year=2007),
        make_rec(5, artist=b'Radiohead', album_artist=b'', year=2015),
        make_rec(6, artist=b'Billie Eilish', album_artist=b'', year=2024),
        make_rec(7, artist=b'Chopin', album_artist=b'', year=1895),
        make_rec(8, artist=b'Undated', album_artist=b'', year=0),
        make_rec(-1, artist=b'Unknown', album_artist=b'Unknown', year=1995),
    ]
    recs_album = [
        make_rec(1, album=b'A Moon Shaped Pool'),
        make_rec(2, album=b'  an apple'),
        make_rec(3, album=b''),
        make_rec(4, album=b'OK Computer'),
    ]
    show_artist = deqs.new([C.addressof(r) for r, _ in recs_artist])
    show_album = deqs.new([C.addressof(r) for r, _ in recs_album])
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = show_artist

    # Songs (allmusic_page, 0xf001)
    songs_win = ui.window('allmusic_page')
    fw.var('fw_ctx_g_class_type', C.c_int).value = 0xf001
    set_sort(1, 0)  # Title -> fallback to row title
    assert query(songs_win, 0) is None and own(songs_win.addr, b'allmusic_page') == 0
    set_sort(1, 1)  # Artist -> REC_ARTIST (article-stripped, UTF-8 uppercased, '#' if empty)
    assert [query(songs_win, i) for i in (0, 1, 2, 3)] == ['B', 'P', 'É', '#']
    assert own(songs_win.addr, b'allmusic_page') == -1
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = show_album
    set_sort(1, 2)  # Album -> REC_ALBUM (article-stripped, '#' if empty)
    assert [query(songs_win, i) for i in (0, 1, 2, 3)] == ['M', 'A', '#', 'O']
    assert own(songs_win.addr, b'allmusic_page') == -1
    set_sort(1, 3)  # Recently Added -> unchanged
    assert query(songs_win, 0) is None and own(songs_win.addr, b'allmusic_page') == 0

    # Albums (album_page, CLASS_ALBUMS)
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = show_artist
    alb_win = ui.window('album_page')
    fw.var('fw_ctx_g_class_type', C.c_int).value = CLASS_ALBUMS
    set_sort(0, 0)  # Name -> fallback
    assert query(alb_win, 0) is None
    set_sort(0, 1)  # Artist -> prefers REC_ALBUM_ARTIST, falls back to REC_ARTIST, REC_ID==-1 -> '#'
    assert [query(alb_win, i) for i in (0, 1, 3, 8)] == ['C', 'P', '#', '#']
    for mode in (2, 3):  # Year Ascending & Year Descending -> Option A decades + en-dash undated
        set_sort(0, mode)
        assert [query(alb_win, i) for i in range(9)] == [
            '70s', '80s', '90s', '2000s', '2010s', '2020s', '1890s', '\u2013', '\u2013',
        ]
    set_sort(0, 4)  # Recently Added -> unchanged
    assert query(alb_win, 0) is None

    # Stale showlist guard: once another window is pushed on top, alb_win must not read showlist
    set_sort(0, 2)
    ui.window('playing_page')
    assert query(alb_win, 0) is None

    # Playlists (playlist_page): Modified suppresses indicator; Add-to-Playlist mode (PL_MODE=1) does not
    pl_win = ui.window('playlist_page')
    set_sort(3, 0)
    assert own(pl_win.addr, b'playlist_page') == 0
    set_sort(3, 1)
    assert own(pl_win.addr, b'playlist_page') == 1
    pl_win.props['_pl_mode'] = 1
    assert own(pl_win.addr, b'playlist_page') == 0


def test_paint_letter_widens_box_for_decades_and_keeps_square_for_initials(fw, st):
    ui = Ui(fw)
    Config(fw)
    deqs = Deques(fw)
    fw.mock('widget_get_prop_bool', lambda w, name, default, *_: default)
    win = ui.window('album_page')
    win.box = (0, 0, 375, 294)
    sv = ui.add('scroll_view', win, (0, 0, 375, 294), 'sv_albums')
    sv.block[O['VIEW_VERTICAL']] = 1
    row = ui.add('list_item', sv, (0, 0, 375, 48), 'row0')
    btn = make_clickable(ui.add('button', row, (0, 0, 375, 48)))
    lbl = ui.add('label', btn, (20, 0, 200, 48))
    lbl.text = 'In Rainbows'

    rec = C.create_string_buffer(0x60)
    aa = C.create_string_buffer(b'The Beatles')
    struct.pack_into('<i', rec, 0, 1)
    struct.pack_into('<i', rec, REC_YEAR, 2007)
    C.c_void_p.from_address(C.addressof(rec) + O['REC_ALBUM_ARTIST']).value = C.addressof(aa)
    fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = deqs.new([C.addressof(rec)])
    fw.var('fw_ctx_g_class_type', C.c_int).value = CLASS_ALBUMS

    assert fw.fn('load', C.c_int, C.c_void_p, C.c_void_p, C.c_int)(
        C.addressof(fw.var('g_menu', C.c_ubyte * 4)), sv.addr, 0
    ) == 1
    sv.props['_ringnav_index'] = 0
    st('letter_timer').value = 1
    st('wheel_surface', C.c_void_p).value = sv.addr
    st('wheel_run').value = 1000
    st('touch_mode').value = 0

    lcd = C.create_string_buffer(0x200)
    struct.pack_into('<I', lcd, LCD_FILL_COLOR, 0xff123456)
    canvas = C.create_string_buffer(0x100)
    C.c_void_p.from_address(C.addressof(canvas) + CANVAS_LCD).value = C.addressof(lcd)

    drawn_boxes, drawn_texts, restored_fills = [], [], []

    def get_clip(c, r, *_):
        struct.pack_into('<4i', (C.c_char * 16).from_address(r), 0, 0, 0, 375, 320)
        return 0

    def fill_round(c, r, bg, fg, rad, *_):
        drawn_boxes.append(struct.unpack_from('<4i', C.string_at(r, 16), 0))
        return 0

    def draw_text(c, s, n, r, *_):
        text = ''.join(chr(C.c_uint.from_address(s + 4 * i).value) for i in range(n))
        drawn_texts.append((text, struct.unpack_from('<4i', C.string_at(r, 16), 0)))
        return 0

    fw.mock('canvas_get_clip_rect', get_clip)
    fw.mock('canvas_set_clip_rect', lambda *_: 0)
    fw.mock('canvas_measure_text', lambda c, s, n, *_: float(n * 30))
    fw.mock('canvas_fill_rounded_rect', fill_round)
    fw.mock('canvas_draw_text_in_rect', draw_text)
    fw.mock('canvas_set_fill_color', lambda c, col, *_: restored_fills.append(col & 0xffffffff) or 0)

    set_sort = fw.fn('library_sort_set', None, C.c_int, C.c_int)
    paint_letter = fw.fn('navigation__paint_letter', None, C.c_void_p, C.c_void_p)

    # Year Ascending -> "2000s" in a widened centered box (w = 5*30 + 20 = 170 > 80, h = 80)
    set_sort(0, 2)
    paint_letter(sv.addr, C.addressof(canvas))
    assert drawn_texts[-1][0] == '2000s'
    bx, by, bw, bh = drawn_boxes[-1]
    assert bw == 170 and bh == O['LETTER_BOX'] and bx == (375 - bw) // 2 and by == (294 - bh) // 2
    assert restored_fills[-1] == 0xff123456

    # Artist -> "B" ("The Beatles") in exact square LETTER_BOX x LETTER_BOX
    set_sort(0, 1)
    paint_letter(sv.addr, C.addressof(canvas))
    assert drawn_texts[-1][0] == 'B'
    bx, by, bw, bh = drawn_boxes[-1]
    assert bw == O['LETTER_BOX'] and bh == O['LETTER_BOX'] and bx == (375 - bw) // 2


def test_library_menu_removes_era_longsongs_hires_and_hide_hires_setting(fw):
    ui = Ui(fw)
    Config(fw, HIDEHIRES=b'0')
    fw.mock('stock_localmusic_trampoline', lambda *_: 7)
    win = ui.window('localmusic_page')
    view = ui.add('scroll_view', win, (0, 0, 375, 294), 'scroll_view_localmusic')
    stock_names = [
        'Update Library', 'All Songs', 'Album', 'Artist', 'Genre',
        'Hi-Res', 'My Fav', 'Frequent', 'Recent', 'Recently Added', 'Playlist',
    ]
    for i, label in enumerate(stock_names):
        row = ui.add('list_item', view, (0, i * 40, 375, 40), f'row_{i}')
        btn = ui.add('button', row, (0, 0, 375, 40), str(i))
        lbl = ui.add('hscroll_label', btn, (20, 0, 200, 40))
        lbl.text = label
    assert fw.fn('ringnav_localmusic', C.c_int, C.c_void_p, C.c_void_p)(win.addr, None) == 7
    rows = [(r.labels()[0].text, bool(r.visible)) for r in view.children if r.labels()]
    visible_names = [name for name, vis in rows if vis]
    assert 'Era' not in [name for name, _ in rows]
    assert 'Long Songs' not in [name for name, _ in rows]
    assert ('Hi-Res', False) in rows
    assert 'Recently Added' in visible_names and 'My Fav' in visible_names

    # Settings guide drops Hide Hi-Res and removes Hi-Res / Long Songs mentions
    desc_fn = fw.fn('settings_desc_for', C.c_char_p, C.c_char_p)
    assert desc_fn(b'Hide Hi-Res') is None
    assert b'Hi-Res' not in desc_fn(b'Hide')
    assert b'Long Songs' not in desc_fn(b'Scan Song Durations')


def test_power_idle_mode_hides_inactive_rows_prompts_and_cycles_shutdown_timer(fw):
    ui = Ui(fw)
    Config(fw, CHARGELIMIT=b'1', STANDBYLIMIT=b'2')
    fw.mock('fw_access', lambda *_: -1)
    fw.mock('stock_power_trampoline', lambda *_: 0)
    resets = []
    fw.mock('reset_poweroptions_timer', lambda a, b, c, *_: resets.append((a, b, c)) or 0)
    saved = []
    fw.mock('stock_config_write_trampoline', lambda path, sec, key, val, *_: saved.append(
        (C.string_at(sec), C.string_at(key), C.string_at(val))
    ) or 0)

    standby_flag = fw.var('g_standbyflag', C.c_ubyte)
    save_mode = fw.var('g_savepower_mode', C.c_ubyte)
    standby_flag.value, save_mode.value = 0, 0

    win = ui.window('powermanager_page')
    view = ui.add('scroll_view', win, (0, 0, 375, 294), 'scroll_view_powermanager')
    # Stock's two rows: 0 Sleep Timer, 1 Standby (which ringnav_powermanager hides)
    for i, text in enumerate(('Sleep Timer', 'Standby')):
        row = ui.add('list_item', view, (0, i * 40, 375, 40), str(i))
        btn = ui.add('button', row, (0, 0, 375, 40), str(i))
        lbl = ui.add('hscroll_label', btn, (20, 0, 200, 40))
        lbl.text = text

    assert fw.fn('ringnav_powermanager', C.c_int, C.c_void_p, C.c_void_p)(win.addr, None) == 0

    def row_vis(prefix):
        for r in view.children:
            for l in r.labels():
                if l.text.startswith(prefix):
                    val = r.find('_setting_value')
                    text = f'{l.text}: {val.text}' if val and val.text else l.text
                    return r, l, bool(r.visible), text
        raise AssertionError(f'missing row {prefix}')

    # Stock's old Standby row is hidden; Off hides both Shutdown Timer and Standby Shutdown
    assert not view.children[2].visible  # index 2 because Sleep & Standby bucket header is at 0
    _, mode_lbl, mode_vis, mode_text = row_vis('Idle Mode')
    _, timer_lbl, timer_vis, _ = row_vis('Shutdown Timer')
    _, sb_lbl, sb_vis, _ = row_vis('Standby Shutdown')
    assert mode_vis and not timer_vis and not sb_vis
    assert mode_text == 'Idle Mode: Off'

    # Enabling Auto-Shutdown with Charge Limit ON prompts; Cancel keeps Off, Accept switches to Auto-Shutdown
    prompts = []
    answer = [4]  # Cancel first
    fw.mock('navigator_to_with_context', lambda page, info, *_: prompts.append(
        (C.string_at(info + 8), C.string_at(info + 0x208))
    ) or answer[0])
    set_idle = fw.fn('power_idle_set', C.c_int, C.c_int)
    assert set_idle(1) == 0 and save_mode.value == 0 and len(prompts) == 1
    assert b'Charge Limit' in prompts[-1][0]

    answer[0] = 10  # Accept
    assert set_idle(1) == 1 and save_mode.value == 1 and standby_flag.value == 0
    assert row_vis('Idle Mode')[3] == 'Idle Mode: Auto-Shutdown'
    assert row_vis('Shutdown Timer')[2] is True and row_vis('Standby Shutdown')[2] is False
    assert row_vis('Shutdown Timer')[3] == 'Shutdown Timer: 10 min'

    # Clicking Shutdown Timer rotates inline sequentially: 10 min -> 30 min -> 1 hour -> 2 hours -> 10 min
    timer_btn = ui.at[timer_lbl.parent.addr]
    for want_mode, want_text in (
        (2, 'Shutdown Timer: 30 min'),
        (3, 'Shutdown Timer: 1 hour'),
        (4, 'Shutdown Timer: 2 hours'),
        (1, 'Shutdown Timer: 10 min'),
        (3, None),
    ):
        if want_text is None:
            ui.click(timer_btn)
            ui.click(timer_btn)
            break
        ui.click(timer_btn)
        assert save_mode.value == want_mode and row_vis('Shutdown Timer')[3] == want_text
    assert save_mode.value == 3  # 1 hour

    # Switching to Auto-Standby always prompts; Cancel keeps Auto-Shutdown, Accept switches & swaps visible row
    answer[0] = 4
    assert set_idle(2) == 0 and standby_flag.value == 0 and save_mode.value == 3
    assert b'unresponsive' in prompts[-1][0]
    answer[0] = 10
    assert set_idle(2) == 1 and standby_flag.value == 1 and save_mode.value == 0
    assert row_vis('Idle Mode')[3] == 'Idle Mode: Auto-Standby'
    assert row_vis('Shutdown Timer')[2] is False and row_vis('Standby Shutdown')[2] is True

    # Switching back to Auto-Shutdown remembers the previous duration (1 hour)
    assert set_idle(1) == 1 and save_mode.value == 3 and standby_flag.value == 0
    assert row_vis('Shutdown Timer')[3] == 'Shutdown Timer: 1 hour'

    # Switching to Off requires no prompt and hides both timer rows
    before = len(prompts)
    assert set_idle(0) == 1 and len(prompts) == before and standby_flag.value == 0 and save_mode.value == 0
    assert row_vis('Shutdown Timer')[2] is False and row_vis('Standby Shutdown')[2] is False
    assert resets[-1] == (1, 1, 0)
    assert saved[-2:] == [(b'SYSSET', b'STANDBYMODE', b'0'), (b'SYSSET', b'SAVEPOWERMODE', b'0')]

    # Settings guide covers all three new/renamed Power labels
    desc_fn = fw.fn('settings_desc_for', C.c_char_p, C.c_char_p)
    assert desc_fn(b'Idle Mode: Auto-Shutdown') is not None
    assert desc_fn(b'Shutdown Timer: 30 min') is not None
    assert desc_fn(b'Standby Shutdown: 8 h') is not None







