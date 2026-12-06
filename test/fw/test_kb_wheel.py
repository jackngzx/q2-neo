"""Wheel navigation on the 4-row QWERTY keyboard (patch/kb_wheel.c):
- Pure continuous wrap-around stepping (kbw_step_index).
- Touch-idle start, CW->first / CCW->last activation, continuous 4-row traversal, and wrap.
- Immediate Centre click dispatch with KEY_LOCKOUT clear and page-switch re-sync.
- Touch dismissal of wheel highlight; << / >> left untouched for playback controls.
- Neo focused keycap painting (letter accent fill & Done contrast ring)."""
import ctypes as C

import pytest

from conftest import O, rgba
from test_nav_painters import MODERN, Canvas, Ui, theme

KEY_PREV = O['KEY_PREV']
KEY_NEXT = O['KEY_NEXT']
KEY_CENTER = O['KEY_CENTER']
KEY_BACK_BTN = O['KEY_BACK_BTN']
KEY_FWD_BTN = O['KEY_FWD_BTN']
EVT_CLICK = O['EVT_CLICK']


def make_qwerty(fw, ui):
    """Build a minimal 4-row kb_default_t9 tree (lower + upper pages) and open kb_wheel on it."""
    win = ui.window('kb_default_t9')
    panel = ui.add('pages', win, (0, 0, 375, 220), 'panel')
    panel.props['active'] = 0

    lower = ui.add('clip_view', panel, (0, 0, 375, 220), 'lower')
    r1 = ui.add('view', lower, (0, 4, 375, 50), 'r1')
    r2 = ui.add('view', lower, (0, 58, 375, 50), 'r2')
    r3 = ui.add('view', lower, (0, 112, 375, 50), 'r3')
    r4 = ui.add('view', lower, (55, 166, 266, 50), 'r4')

    keys = []
    for ch in 'qwe':
        b = ui.add('button', r1, (0, 0, 36, 50), ch)
        ui.set_text(b, ch)
        keys.append(b)
    for ch in 'as':
        b = ui.add('button', r2, (0, 0, 36, 50), ch)
        ui.set_text(b, ch)
        keys.append(b)
    b_shift = ui.add('button', r3, (0, 0, 36, 50), 'page:upper')
    b_del = ui.add('button', r3, (0, 0, 36, 50), 'key:backspace')
    keys.extend([b_shift, b_del])
    b_done = ui.add('button', r4, (0, 0, 62, 50), 'action')
    keys.append(b_done)

    upper = ui.add('clip_view', panel, (0, 0, 375, 220), 'upper')
    ur1 = ui.add('view', upper, (0, 4, 375, 50), 'ur1')
    u_keys = [ui.add('button', ur1, (0, 0, 36, 50), 'Q'), ui.add('button', ur1, (0, 0, 36, 50), 'W')]

    fw.fn('kb_wheel_open', None, C.c_void_p)(win.addr)
    return win, panel, keys, u_keys


@pytest.mark.parametrize('cur, n, dir_, want', [
    (0, 31, 1, 1),
    (30, 31, 1, 0),
    (0, 31, -1, 30),
    (15, 31, -1, 14),
    (0, 0, 1, 0),
])
def test_kbw_step_index_wraps_continuously(fw, cur, n, dir_, want):
    step = fw.fn('kbw_step_index', C.c_int, C.c_int, C.c_int, C.c_int)
    assert step(cur, n, dir_) == want


def test_kb_wheel_continuous_navigation_wrap_and_touch_reset(fw):
    ui = Ui(fw)
    win, _panel, keys, _u_keys = make_qwerty(fw, ui)
    is_foc = fw.fn('kb_wheel_is_focused', C.c_int, C.c_void_p)
    kb_key = fw.fn('kb_wheel_key', C.c_int, C.c_void_p, C.c_uint, C.c_int)
    kb_touch = fw.fn('kb_wheel_touch', None)

    # Starts in touch-idle: no key focused, Centre untouched so double-Centre screen-off stays intact.
    assert not any(is_foc(k.addr) for k in keys)
    assert kb_key(win.addr, KEY_CENTER, 0) == 0

    # First CW turn activates focus on key 0 ('q'), then flows across rows to the end and wraps.
    assert kb_key(win.addr, KEY_NEXT, 1) == 1
    assert is_foc(keys[0].addr) == 1
    assert len(fw.calls('buzzeer_switch')) == 1

    for idx in range(1, len(keys)):
        assert kb_key(win.addr, KEY_NEXT, 1) == 1
        assert is_foc(keys[idx].addr) == 1

    # Wrapping past 'Done' returns smoothly to 'q', and CCW wraps back to 'Done'.
    assert kb_key(win.addr, KEY_NEXT, 0) == 1
    assert is_foc(keys[0].addr) == 1
    assert kb_key(win.addr, KEY_PREV, 0) == 1
    assert is_foc(keys[-1].addr) == 1

    # Side track buttons << / >> are never swallowed by kb_wheel_key.
    assert kb_key(win.addr, KEY_BACK_BTN, 0) == 0
    assert kb_key(win.addr, KEY_FWD_BTN, 0) == 0

    # Any touch press clears wheel focus cleanly; CCW from idle jumps straight to 'Done'.
    kb_touch()
    assert not any(is_foc(k.addr) for k in keys)
    assert kb_key(win.addr, KEY_PREV, 0) == 1
    assert is_foc(keys[-1].addr) == 1


def test_kb_wheel_center_dispatches_click_clears_lockout_and_resyncs_page_switch(fw):
    ui = Ui(fw)
    win, panel, keys, u_keys = make_qwerty(fw, ui)
    is_foc = fw.fn('kb_wheel_is_focused', C.c_int, C.c_void_p)
    kb_key = fw.fn('kb_wheel_key', C.c_int, C.c_void_p, C.c_uint, C.c_int)

    clicks: list[tuple[int, int]] = []

    def on_dispatch(target, ev, *_):
        et = C.c_int.from_address(ev + O['EVENT_TYPE']).value
        clicks.append((target, et))
        # Simulate AWTK switching to the 'upper' page when Shift is clicked.
        if target == keys[5].addr:
            panel.props['active'] = 1
        return 0

    fw.mock('stock_dispatch_trampoline', on_dispatch)
    # Activate key 0 ('q'), press Centre -> immediate EVT_CLICK + KEY_LOCKOUT cleared.
    assert kb_key(win.addr, KEY_NEXT, 0) == 1
    C.c_ubyte.from_address(O['KEY_LOCKOUT']).value = 8
    assert kb_key(win.addr, KEY_CENTER, 0) == 1
    assert clicks == [(keys[0].addr, EVT_CLICK)]
    assert C.c_ubyte.from_address(O['KEY_LOCKOUT']).value == 0

    # Step to 'page:upper' (index 5) and press Centre -> page switches to 2-key upper, focus clamps.
    for _ in range(5):
        assert kb_key(win.addr, KEY_NEXT, 0) == 1
    assert is_foc(keys[5].addr) == 1
    assert kb_key(win.addr, KEY_CENTER, 0) == 1
    assert is_foc(u_keys[-1].addr) == 1


def test_neo_paint_kb_key_highlights_focused_letter_and_done_key(fw):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    ui = Ui(fw)
    fw.mock('tk_str_start_with', lambda s, p, *_: C.string_at(s).startswith(C.string_at(p)))
    win, _panel, keys, _u_keys = make_qwerty(fw, ui)
    kb_key = fw.fn('kb_wheel_key', C.c_int, C.c_void_p, C.c_uint, C.c_int)
    paint_key = fw.fn('neo_paint_kb_key', None, C.c_void_p, C.c_void_p)
    acc = rgba(fw.fn('neo_accent_rgb', C.c_uint)())

    # Focus key 0 ('q') -> painted with accent fill instead of pane fill.
    assert kb_key(win.addr, KEY_NEXT, 0) == 1
    c_let = Canvas(fw)
    paint_key(keys[0].addr, c_let.addr)
    assert c_let.boxes == [((0, 1, 36, 48), acc, 6)]

    # Focus 'Done' (last key) -> painted with accent fill plus contrast focus ring rects.
    assert kb_key(win.addr, KEY_PREV, 0) == 1
    c_done = Canvas(fw)
    paint_key(keys[-1].addr, c_done.addr)
    assert c_done.boxes == [((0, 1, 62, 48), acc, 6)]
    assert len(c_done.rects) > 0
