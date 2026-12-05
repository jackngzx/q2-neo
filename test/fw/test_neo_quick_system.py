"""Quick Settings & System Power/Signal subsystems:
- patch/quick_settings.c: wheel mode toggle (Brightness / Volume), key-lock tile cycling,
  flat volume bar rendering, slider vs swipe-up touch disambiguation, and stuck pull-down recovery.
- patch/system.c: Power Idle Mode state machine (Off / Auto-Shutdown / Auto-Standby), Charge Limit
  & Standby confirmation prompts, remembered shutdown timer slot, row visibility & destroy cleanup,
  and cached /proc Wi-Fi signal parsing."""
import ctypes as C
import struct

from conftest import O
from test_nav_painters import MODERN, Canvas, Settings, Ui, g, theme

STOP = 11  # RET_STOP
EVT_CLICK = O['EVT_CLICK']
EVT_DESTROY = O['EVT_DESTROY']
EVT_POINTER_DOWN = O['EVT_POINTER_DOWN']
EVT_POINTER_MOVE_BEFORE = O['EVT_POINTER_MOVE_BEFORE']
EVT_POINTER_UP_BEFORE = O['EVT_POINTER_UP_BEFORE']
EVENT_TYPE = O['EVENT_TYPE']
EVENT_TARGET = O['EVENT_TARGET']
EVENT_X = O['EVENT_X']
EVENT_Y = O['EVENT_Y']


def ptr_event(ev_type, target=0, x=0, y=0):
    buf = C.create_string_buffer(0x30)
    struct.pack_into('<i', buf, EVENT_TYPE, ev_type)
    struct.pack_into('<Q', buf, EVENT_TARGET, target)
    struct.pack_into('<ii', buf, EVENT_X, x, y)
    return buf


def mock_pointer_event_init(fw):
    def init(buf, ev_type, target, x, y, *_):
        C.c_int.from_address(buf + EVENT_TYPE).value = ev_type
        C.c_void_p.from_address(buf + EVENT_TARGET).value = target
        C.c_int.from_address(buf + EVENT_X).value = x
        C.c_int.from_address(buf + EVENT_Y).value = y
        return buf
    fw.mock('pointer_event_init', init)


# --------------------------------------------------------------------------------------------------
# quick_settings.c
# --------------------------------------------------------------------------------------------------

def test_quick_wheel_toggle_persists_and_guards_top_window(fw):
    settings = theme(fw, MODERN)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)

    toggle = fw.fn('quick_wheel_toggle', C.c_char_p, C.c_void_p)
    qvol = fw.fn('quick_volume', C.c_int)

    # Non-Quick-Settings window returns NULL
    other = ui.window('home_page')
    assert toggle(other.addr) is None
    assert qvol() == 0  # default: Brightness

    # On statusbar_dialog: toggles 0 -> 1 -> 0 and writes QSVOLUME each time
    qs = ui.window('statusbar_dialog')
    assert toggle(qs.addr) == b'Wheel: Volume'
    assert qvol() == 1 and ('QSVOLUME', 1) in settings.written
    assert toggle(qs.addr) == b'Wheel: Brightness'
    assert qvol() == 0 and ('QSVOLUME', 0) in settings.written

    # Backlight off -> unusable -> returns NULL
    g(fw, 'g_backlight_status', 0)
    assert toggle(qs.addr) is None


def test_ringnav_quick_lock_cycles_four_states_and_updates_tile(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    win = ui.window('statusbar_dialog')
    lbl = ui.add('label', win, (0, 0, 100, 20), 'label_lock')
    img = ui.add('image', win, (0, 0, 40, 40), 'img_lock')

    quick_lock = fw.fn('ringnav_quick_lock', C.c_int, C.c_void_p, C.c_void_p)
    seen_texts = []
    for _ in range(4):
        assert quick_lock(win.addr, None) == 0
        seen_texts.append(ui.text(lbl))
        assert img.props.get('image') in ('drop_keylock', 'drop_keylockopen')
    # All 4 lock choices cycled cleanly
    assert len(set(seen_texts)) == 4


def test_quick_vol_flat_renders_card_and_handles_zero_max(fw):
    theme(fw, MODERN, LIGHT=b'0')
    ui = Ui(fw)
    win = ui.window('volume_dialog')
    vol_flat = fw.fn('quick_vol_flat', None, C.c_void_p, C.c_void_p, C.c_int, C.c_int, C.c_int)

    c_mid = Canvas(fw)
    vol_flat(win.addr, c_mid.addr, 0, 50, 100)
    assert len(c_mid.rects) > 0

    # Zero max must not divide by zero
    c_zero = Canvas(fw)
    vol_flat(win.addr, c_zero.addr, 10, 0, 0)
    assert len(c_zero.rects) > 0


def test_quick_dispatch_slider_disambiguation_and_aborted_hold_click(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    mock_pointer_event_init(fw)
    dispatched: list = []
    fw.mock('stock_dispatch_trampoline', lambda w, ev, *_: dispatched.append((w, C.c_int.from_address(ev + EVENT_TYPE).value)) or 0)

    qs = ui.window('statusbar_dialog')
    slider = ui.add('slider', qs, (18, 226, 339, 62), 'slider_backlight')
    fw.var('fw_ctx_g_dropdown_menu_state', C.c_int).value = 3  # open

    dispatch = fw.fn('quick_dispatch', C.c_int, C.c_void_p, C.c_void_p)

    # 1. Negative _quick_hold swallows EVT_CLICK (returns STOP)
    tile = ui.add('button', qs, (20, 40, 80, 80), 'btn_wifi')
    tile.props['_quick_hold'] = -1
    assert dispatch(tile.addr, C.addressof(ptr_event(EVT_CLICK, tile.addr))) == STOP

    # 2. Vertical drag on brightness slider is withheld (allows swipe-up to close Quick Settings)
    assert dispatch(slider.addr, C.addressof(ptr_event(EVT_POINTER_DOWN - 1, slider.addr, 100, 250))) == 0
    assert dispatched == []
    assert dispatch(slider.addr, C.addressof(ptr_event(EVT_POINTER_MOVE_BEFORE - 1, slider.addr, 102, 230))) == 0
    assert dispatched == []
    assert dispatch(slider.addr, C.addressof(ptr_event(EVT_POINTER_UP_BEFORE - 1, slider.addr, 102, 220))) == 0
    assert dispatched == []

    # 3. Horizontal drag >= SLIDE_PX (10px) forwards press to slider and hands control through (-1)
    assert dispatch(slider.addr, C.addressof(ptr_event(EVT_POINTER_DOWN - 1, slider.addr, 100, 250))) == 0
    assert dispatch(slider.addr, C.addressof(ptr_event(EVT_POINTER_MOVE_BEFORE - 1, slider.addr, 120, 252))) == -1
    assert dispatched == [(slider.addr, EVT_POINTER_DOWN - 1)]


def test_quick_poll_recovers_stuck_dropdown(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    mock_pointer_event_init(fw)
    g(fw, 'g_backlight_status', 1)
    qs = ui.window('statusbar_dialog')
    qs.props['timer_idex'] = -1
    fw.var('fw_ctx_g_dropdown_menu_state', C.c_int).value = 1  # stuck mid-open with no touch down
    ui.pressed = 0

    dispatched: list = []
    fw.mock('stock_dispatch_trampoline', lambda w, ev, *_: dispatched.append((w, C.c_int.from_address(ev + EVENT_TYPE).value)) or 0)
    fw.fn('quick_poll', None)()
    assert dispatched == [(qs.addr, EVT_POINTER_UP_BEFORE - 1)]


# --------------------------------------------------------------------------------------------------
# system.c: Power Idle Mode & Wi-Fi signal
# --------------------------------------------------------------------------------------------------

def test_power_idle_set_state_machine_prompts_and_remembers_timer(fw):
    Settings(fw, CHARGELIMIT=b'1')
    ui = Ui(fw)
    ui.window('powermanager_page')
    g(fw, 'g_standbyflag', 0)
    g(fw, 'g_savepower_mode', 0)

    mode = fw.fn('power_idle_mode', C.c_int)
    set_mode = fw.fn('power_idle_set', C.c_int, C.c_int)

    # Invalid modes rejected; idempotent current mode returns 1 without prompting
    assert mode() == 0
    assert set_mode(-1) == 0 and set_mode(3) == 0
    assert set_mode(0) == 1

    # Enabling Auto-Shutdown while Charge Limit is On prompts; unmocked confirm declines -> stays Off
    assert set_mode(1) == 0
    assert mode() == 0

    # Accepting confirmation enables Auto-Shutdown (slot 1)
    fw.mock('navigator_to_with_context', lambda *_: 10)
    assert set_mode(1) == 1
    assert mode() == 1 and g(fw, 'g_savepower_mode') == 1 and g(fw, 'g_standbyflag') == 0

    # Change shutdown timer to slot 3, switch to Auto-Standby (2), then back to Auto-Shutdown (1):
    # slot 3 is remembered and restored!
    g(fw, 'g_savepower_mode', 3)
    assert set_mode(2) == 1
    assert mode() == 2 and g(fw, 'g_standbyflag') == 1 and g(fw, 'g_savepower_mode') == 0
    assert set_mode(1) == 1
    assert mode() == 1 and g(fw, 'g_savepower_mode') == 3

    # Switching back to Off clears both flags
    assert set_mode(0) == 1
    assert mode() == 0 and g(fw, 'g_standbyflag') == 0 and g(fw, 'g_savepower_mode') == 0


def test_power_idle_rows_visibility_cycling_and_destroy_cleanup(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    win = ui.window('powermanager_page')
    view = ui.add('scroll_view', win, (0, 26, 375, 294), 'scroll_view_powermanager')
    g(fw, 'g_standbyflag', 0)
    g(fw, 'g_savepower_mode', 0)

    fw.fn('power_idle_rows', None, C.c_void_p, C.c_void_p, C.c_char_p)(win.addr, view.addr, b'power')
    # Add a mock standby row (list_item -> button -> label) and bind it
    st_item = ui.add('list_item', view, (0, 140, 375, 70))
    st_btn = ui.add('button', st_item, (20, 0, 335, 70))
    st_lbl = ui.add('hscroll_label', st_btn, (72, 0, 260, 70))
    fw.fn('power_idle_bind_standby', None, C.c_void_p)(st_lbl.addr)

    timer_item = view.children[1]
    timer_btn = timer_item.children[0]

    # Off: both shutdown timer and standby limit hidden
    assert timer_item.visible == 0 and st_item.visible == 0

    # Auto-Shutdown: timer row visible, standby row hidden; clicking timer cycles 1->2->3->4->1
    assert fw.fn('power_idle_set', C.c_int, C.c_int)(1) == 1
    assert timer_item.visible == 1 and st_item.visible == 0
    assert g(fw, 'g_savepower_mode') == 1
    for want in (2, 3, 4, 1):
        ui.fire(timer_btn, EVT_CLICK)
        assert g(fw, 'g_savepower_mode') == want

    # Auto-Standby: timer row hidden, standby row visible
    fw.mock('navigator_to_with_context', lambda *_: 10)
    assert fw.fn('power_idle_set', C.c_int, C.c_int)(2) == 1
    assert timer_item.visible == 0 and st_item.visible == 1

    # Destroying view clears idle_ui pointers cleanly so subsequent mode changes do not crash
    ui.fire(view, EVT_DESTROY)
    assert fw.fn('power_idle_set', C.c_int, C.c_int)(0) == 1


def test_ringnav_wifi_signal_parses_proc_caches_and_handles_missing(fw):
    now = [1000]
    payload: list[bytes | None] = [b'iface: wlan0\nsignal_strength:75\nnoise:0\n']
    opens: list = []

    def fake_open(path, flags, *_):
        opens.append(C.string_at(path))
        return 7 if payload[0] is not None else -1

    def fake_read(fd, dst, n, *_):
        data = (payload[0] or b'')[:n]
        C.memmove(dst, data, len(data))
        return len(data)

    fw.mock('time_now_ms', lambda *_: now[0])
    fw.mock('fw_open', fake_open)
    fw.mock('fw_read', fake_read)
    fw.mock('fw_close', lambda *_: 0)

    sig = fw.fn('ringnav_wifi_signal', C.c_int)
    assert sig() == -25  # 75 - 100
    assert len(opens) == 1

    # Within WIFI_SIGNAL_MS cache window: returns cached value without reopening /proc
    now[0] = 1100
    assert sig() == -25 and len(opens) == 1

    # After cache expires and /proc becomes unreadable -> returns 0
    now[0] = 50000
    payload[0] = None
    assert sig() == 0 and len(opens) == 2
