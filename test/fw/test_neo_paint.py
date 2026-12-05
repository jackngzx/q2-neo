"""Neo rendering and display optimizations:
- round_fill() solid middle-band fast path vs Classic per-scanline output (patch/navigation.c)
- step_selection() partial two-row dirty-rect invalidation and fallback guards (patch/navigation.c)
- Night Shift temperature warming, dirty-rect clipping, idempotency, Auto clock transitions, and
  config persistence (patch/nightshift.c)"""
import ctypes as C
import struct

import pytest

from conftest import O, rgba
from test_nav_painters import CLASSIC, MINIMAL, MODERN, Canvas, Confirm, Settings, Ui, classic, i32, library, theme


class Rect(C.Structure):
    _fields_ = [('x', C.c_int), ('y', C.c_int), ('w', C.c_int), ('h', C.c_int)]


def rect_of(x, y, w, h):
    return Rect(x, y, w, h)


# --------------------------------------------------------------------------------------------------
# round_fill() fast path
# --------------------------------------------------------------------------------------------------

@pytest.mark.parametrize('which', [MODERN, MINIMAL])
def test_round_fill_merges_middle_band_outside_classic(fw, which):
    """Outside Classic, round_fill draws the solid middle band in one canvas_fill_rect and produces
    the exact same pixels as Classic's per-scanline path."""
    theme(fw, which)
    canvas = Canvas(fw)
    r = rect_of(10, 20, 200, 48)
    rgb, radius = 0x336699, 10
    fw.fn('round_fill', None, C.c_void_p, C.POINTER(Rect), C.c_uint, C.c_int)(canvas.addr, C.byref(r), rgb, radius)
    # Exactly one tall middle rect (height = h - 2*R = 28) instead of 28 per-scanline 1px rects.
    tall = [box for box, _ in canvas.rects if box[3] > 1]
    assert tall == [(10, 30, 200, 28)]
    want = rgba(rgb)
    for y in range(30, 58):
        assert canvas.row(y, 10, 210) == [want] * 200


def test_round_fill_matches_classic_pixel_for_pixel(fw, st):
    """Neo's merged middle band must produce identical pixels to Classic's per-scanline output."""
    r = rect_of(12, 16, 120, 44)
    rgb, radius = 0x2a6ad8, 8
    round_fill = fw.fn('round_fill', None, C.c_void_p, C.POINTER(Rect), C.c_uint, C.c_int)

    theme(fw, MODERN)
    neo_canvas = Canvas(fw)
    round_fill(neo_canvas.addr, C.byref(r), rgb, radius)

    st('settings_read').value = 0
    classic(fw, st)
    classic_canvas = Canvas(fw)
    round_fill(classic_canvas.addr, C.byref(r), rgb, radius)

    assert all(box[3] == 1 for box, _ in classic_canvas.rects)  # Classic keeps 1px scanlines
    assert neo_canvas.px == classic_canvas.px


def test_round_fill_edge_cases_radius_zero_short_box_and_empty_width(fw):
    theme(fw, MODERN)
    round_fill = fw.fn('round_fill', None, C.c_void_p, C.POINTER(Rect), C.c_uint, C.c_int)

    # R = 0 -> entire rectangle in a single canvas_fill_rect
    c0 = Canvas(fw)
    r0 = rect_of(5, 10, 100, 30)
    round_fill(c0.addr, C.byref(r0), 0x112233, 0)
    assert [box for box, _ in c0.rects] == [(5, 10, 100, 30)]

    # h <= 2*R -> falls back cleanly to per-row drawing with no negative height rect
    c1 = Canvas(fw)
    r1 = rect_of(5, 10, 100, 16)
    round_fill(c1.addr, C.byref(r1), 0x445566, 10)
    assert c1.rects and all(box[3] == 1 for box, _ in c1.rects)

    # w <= 0 -> middle-band fast-path fill is skipped (no tall middle rect)
    c2 = Canvas(fw)
    r2 = rect_of(5, 10, 0, 40)
    round_fill(c2.addr, C.byref(r2), 0x778899, 6)
    assert not any(box[3] > 1 for box, _ in c2.rects)

    # h <= 0 -> zero fill calls
    c3 = Canvas(fw)
    r3 = rect_of(5, 10, 100, 0)
    round_fill(c3.addr, C.byref(r3), 0x778899, 6)
    assert c3.rects == []


# --------------------------------------------------------------------------------------------------
# step_selection() partial dirty-rect invalidation
# --------------------------------------------------------------------------------------------------

def setup_step(fw, which=MODERN, page='playlist_page', rows=4, pitch=48):
    theme(fw, which)
    ui = Ui(fw)
    view, items = library(fw, ui, rows=rows, pitch=pitch, name=page)
    view.int_at(O['VIEW_CONTENT_H']).value = rows * pitch
    dirty: list = []

    def invalidate(w, rect_ptr, *_):
        if rect_ptr:
            dirty.append((w, struct.unpack('<4i', C.string_at(rect_ptr, 16))))
        else:
            dirty.append((w, None))
        return 0

    fw.mock('widget_invalidate_force', invalidate)
    fw.mock('scroll_view_set_offset', lambda w, x, y, *_: view.int_at(O['SCROLL_Y']).__setattr__('value', i32(y)) or 0)
    g_menu = fw.var('g_menu', C.c_char)
    assert fw.fn('load_rows', C.c_int, C.c_void_p, C.c_void_p)(C.addressof(g_menu), view.addr) == 1
    return ui, view, items, dirty


def step(fw, top, w, cur, nxt, owned=1):
    return fw.fn('navigation__step_selection', C.c_int, C.c_void_p, C.c_void_p, C.c_int, C.c_int, C.c_int)(
        top.addr, w.addr, cur, nxt, owned
    )


def test_neo_step_selection_invalidates_only_old_and_new_rows(fw):
    """Under Neo when stepping within the visible viewport, step_selection returns 1 and invalidates
    only the two affected rows (with 2px vertical pad, clamped to [0, wh])."""
    ui, view, _, dirty = setup_step(fw, MODERN, rows=4, pitch=48)
    assert step(fw, ui.top, view, 0, 1) == 1
    assert view.props['_ringnav_index'] == 1
    assert dirty == [
        (view.addr, (0, 0, 375, 50)),    # row 0: y=0..48 padded by 2, clamped to y0=0
        (view.addr, (0, 46, 375, 52)),   # row 1: y=48..96 padded by 2 -> 46..98 (h=52)
    ]


def test_neo_step_selection_clamps_bottom_dirty_rect_to_viewport(fw):
    ui, view, _, dirty = setup_step(fw, MODERN, rows=6, pitch=49)
    # 6 * 49 = 294 == viewport height: row 5 spans y=245..294 -> y1+2=296 clamped to 294
    assert step(fw, ui.top, view, 4, 5) == 1
    assert dirty[-1] == (view.addr, (0, 243, 375, 51))


@pytest.mark.parametrize('which', [CLASSIC, MINIMAL])
def test_step_selection_returns_zero_for_non_neo_themes(fw, which):
    ui, view, _, dirty = setup_step(fw, which)
    assert step(fw, ui.top, view, 0, 1) == 0
    assert dirty == []


def test_neo_step_selection_falls_back_when_viewport_scrolls(fw):
    """When revealing the next row scrolls the list (view_top changes), partial row invalidation
    cannot be used and step_selection returns 0."""
    ui, view, _, dirty = setup_step(fw, MODERN, rows=10, pitch=48)
    assert step(fw, ui.top, view, 0, 8) == 0
    assert view.int_at(O['SCROLL_Y']).value > 0
    assert dirty == []


@pytest.mark.parametrize('reason', ['letter_timer', 'home', 'settings_guide', 'dialog'])
def test_neo_step_selection_falls_back_for_special_surfaces(fw, st, reason):
    if reason == 'dialog':
        theme(fw, MODERN)
        ui = Ui(fw)
        win = Confirm(fw, ui).win
        dirty: list = []
        fw.mock('widget_invalidate_force', lambda w, r, *_: dirty.append((w, r)) or 0)
        g_menu = fw.var('g_menu', C.c_char)
        assert fw.fn('load_rows', C.c_int, C.c_void_p, C.c_void_p)(C.addressof(g_menu), win.addr) == 1
        assert step(fw, win, win, 0, 1) == 0
        assert dirty == []
        return

    page = {'home': 'home_page', 'settings_guide': 'display_page', 'letter_timer': 'playlist_page'}[reason]
    ui, view, _, dirty = setup_step(fw, MODERN, page=page)
    if reason == 'letter_timer':
        st('letter_timer').value = 1
    assert step(fw, ui.top, view, 0, 1) == 0
    assert dirty == []


# --------------------------------------------------------------------------------------------------
# Night Shift (patch/nightshift.c)
# --------------------------------------------------------------------------------------------------

NS_DONE = 0xf7


def make_lcd(fw, w=8, h=4, dirty=(0, 0, 8, 4), mode=None, fmt=None):
    """A Canvas whose lcd_mem carries an offline BGRA8888 framebuffer and stock end_frame hook."""
    canvas = Canvas(fw)
    fb = (C.c_uint * (w * h))(*([0xff80a0c0] * (w * h)))
    end_calls: list = []
    stock_end = C.CFUNCTYPE(C.c_int, C.c_void_p)(lambda lcd: (end_calls.append(lcd), 42)[1])
    fw.keep.append(stock_end)
    stock_end_addr = C.cast(stock_end, C.c_void_p).value

    struct.pack_into('<Q', canvas.lcd, O['LCD_END_FRAME'], stock_end_addr)
    struct.pack_into('<ii', canvas.lcd, O['LCD_W'], w, h)
    struct.pack_into('<i', canvas.lcd, O['LCD_DRAW_MODE'], O['LCD_DRAW_NORMAL'] if mode is None else mode)
    struct.pack_into('<4i', canvas.lcd, O['LCD_DIRTY'], *dirty)
    struct.pack_into('<Q', canvas.lcd, O['LCD_OFFLINE_FB'], C.addressof(fb))
    struct.pack_into('<ii', canvas.lcd, O['LCD_LINE_LENGTH'], 4 * w, O['LCD_BGRA8888'] if fmt is None else fmt)
    return canvas, fb, stock_end_addr, end_calls


def call_end_frame(canvas):
    fn_addr = struct.unpack_from('<Q', canvas.lcd, O['LCD_END_FRAME'])[0]
    return C.CFUNCTYPE(C.c_int, C.c_void_p)(fn_addr)(C.addressof(canvas.lcd))


def test_nightshift_reads_config_and_rejects_invalid_kelvin(fw):
    Settings(fw, NIGHTSHIFT=b'1', NIGHTK=b'3450')  # not a multiple of NS_STEP (100)
    assert fw.fn('night_on', C.c_int)() == 1
    assert fw.fn('night_kelvin', C.c_int)() == 3400  # NS_DEFAULT


def test_nightshift_warms_dirty_rect_once_and_preserves_outside_pixels(fw):
    """Hooking LCD_END_FRAME warms only the dirty rect (including unrolled 4px chunks + tail),
    stamps alpha NS_DONE (0xf7) so a second end_frame does not double-warm, and leaves outside
    pixels untouched."""
    Settings(fw, NIGHTSHIFT=b'1', NIGHTK=b'2000')
    # 10x4 buffer, dirty rect x=1..8 (width 7 = 4 unrolled + 3 tail), y=1..3 (2 rows)
    canvas, fb, stock_end_addr, end_calls = make_lcd(fw, w=10, h=4, dirty=(1, 1, 7, 2))
    orig = 0xffc8a080  # A=0xff, R=0xc8, G=0xa0, B=0x80
    for i in range(len(fb)):
        fb[i] = orig

    fw.fn('night_on', C.c_int)()
    fw.fn('night_paint', None, C.c_void_p)(canvas.addr)
    hooked = struct.unpack_from('<Q', canvas.lcd, O['LCD_END_FRAME'])[0]
    assert hooked != stock_end_addr

    assert call_end_frame(canvas) == 42
    assert end_calls == [C.addressof(canvas.lcd)]

    # At 2000K: ns_green[0] = 137, ns_blue[0] = 14; R stays 0xc8
    want_g = (0xa0 * 137 + 127) // 255
    want_b = (0x80 * 14 + 127) // 255
    warmed = (NS_DONE << 24) | (0xc8 << 16) | (want_g << 8) | want_b

    for y in range(4):
        for x in range(10):
            px = fb[y * 10 + x]
            if 1 <= x < 8 and 1 <= y < 3:
                assert px == warmed, f'pixel ({x},{y}) expected {warmed:#x}, got {px:#x}'
            else:
                assert px == orig, f'outside pixel ({x},{y}) was modified: {px:#x}'

    # Calling end_frame again without redrawing must NOT warm already-stamped pixels a second time.
    assert call_end_frame(canvas) == 42
    for y in range(1, 3):
        for x in range(1, 8):
            assert fb[y * 10 + x] == warmed


def test_nightshift_ignores_non_normal_or_non_bgra_lcd(fw):
    Settings(fw, NIGHTSHIFT=b'1', NIGHTK=b'2500')
    fw.fn('night_on', C.c_int)()
    night_paint = fw.fn('night_paint', None, C.c_void_p)

    # Animation / offline draw mode (1) must not be hooked
    c_anim, _, orig_anim, _ = make_lcd(fw, mode=1)
    night_paint(c_anim.addr)
    assert struct.unpack_from('<Q', c_anim.lcd, O['LCD_END_FRAME'])[0] == orig_anim

    # Non-BGRA8888 format must not be hooked
    c_fmt, _, orig_fmt, _ = make_lcd(fw, fmt=1)
    night_paint(c_fmt.addr)
    assert struct.unpack_from('<Q', c_fmt.lcd, O['LCD_END_FRAME'])[0] == orig_fmt


def test_nightshift_set_off_restores_stock_hook_and_auto_clock_toggles(fw):
    settings = Settings(fw, NIGHTSHIFT=b'2', NIGHTK=b'3000')
    ui = Ui(fw)
    invalidated: list = []
    fw.mock('widget_invalidate_force', lambda w, r, *_: invalidated.append((w, r)) or 0)
    canvas, _, stock_end_addr, _ = make_lcd(fw)

    # Auto starts in daytime (clock_night -> 0 without mocked time): not hooked yet
    assert fw.fn('night_on', C.c_int)() == 2
    fw.fn('night_paint', None, C.c_void_p)(canvas.addr)
    assert struct.unpack_from('<Q', canvas.lcd, O['LCD_END_FRAME'])[0] == stock_end_addr

    # Crossing into dark hours (night_clock(1)) invalidates screen and enables hook on next paint
    fw.fn('night_clock', None, C.c_int)(1)
    assert invalidated == [(ui.wm.addr, 0)]
    fw.fn('night_paint', None, C.c_void_p)(canvas.addr)
    assert struct.unpack_from('<Q', canvas.lcd, O['LCD_END_FRAME'])[0] != stock_end_addr

    # Redundant night_clock(1) is a no-op
    fw.fn('night_clock', None, C.c_int)(1)
    assert len(invalidated) == 1

    # Crossing back to day restores stock end_frame immediately
    fw.fn('night_clock', None, C.c_int)(0)
    assert struct.unpack_from('<Q', canvas.lcd, O['LCD_END_FRAME'])[0] == stock_end_addr
    assert len(invalidated) == 2

    # night_set + night_save persists only keys that actually changed
    fw.fn('night_set', None, C.c_int, C.c_int)(1, 2700)
    fw.fn('night_save', None)()
    assert settings.written == [('NIGHTSHIFT', 1), ('NIGHTK', 2700)]
    settings.written.clear()
    fw.fn('night_save', None)()
    assert settings.written == []
