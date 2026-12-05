"""patch/neo.c: Neo's HSL->RGB converter, section inference, frame-frozen palette cache,
Tinted Background surfaces, dark-surface colour mapping, and procedural painters (selection pill,
section band, status bar + staleness, chevron, scrollbar, Home divider, battery capsule, and
QWERTY keycaps)."""
import ctypes as C

import pytest

from conftest import O, rgba
from test_nav_painters import CLASSIC, MODERN, Canvas, Ui, theme


class Rect(C.Structure):
    _fields_ = [('x', C.c_int), ('y', C.c_int), ('w', C.c_int), ('h', C.c_int)]


# --------------------------------------------------------------------------------------------------
# HSL -> RGB math
# --------------------------------------------------------------------------------------------------

@pytest.mark.parametrize('h,s,l,want', [
    (0, 1000, 500, 0xff0000),      # pure red
    (120, 1000, 500, 0x00ff00),    # pure green
    (240, 1000, 500, 0x0000ff),    # pure blue
    (60, 1000, 500, 0xffff00),     # yellow
    (180, 1000, 500, 0x00ffff),    # cyan
    (300, 1000, 500, 0xff00ff),    # magenta
    (360, 1000, 500, 0xff0000),    # wrap >= 360
    (-120, 1000, 500, 0x0000ff),   # negative hue wraps to 240
    (180, 0, 500, 0x7f7f7f),       # zero saturation -> neutral grey
    (45, 800, 0, 0x000000),        # L=0 -> black
    (45, 800, 1000, 0xffffff),     # L=1000 -> white
    (200, -50, 500, 0x7f7f7f),     # negative S clamped to 0
    (0, 1500, 500, 0xff0000),      # S > 1000 clamped to 1000
])
def test_neo_hsl_rgb_primaries_wraps_and_clamps(fw, h, s, l, want):
    assert fw.fn('neo_hsl_rgb', C.c_uint, C.c_int, C.c_int, C.c_int)(h, s, l) == want


# --------------------------------------------------------------------------------------------------
# Section inference & active page resolution
# --------------------------------------------------------------------------------------------------

@pytest.mark.parametrize('page,want_sec', [
    ('home_page', 3),          # NEO_SEC_SYSTEM
    ('sysset_page', 3),        # NEO_SEC_SYSTEM
    ('display_page', 3),       # NEO_SEC_SYSTEM
    ('localmusic_page', 0),    # NEO_SEC_MUSIC
    ('album_page', 0),         # NEO_SEC_MUSIC
    ('allmusic_page', 0),      # NEO_SEC_MUSIC
    ('coverflow_page', 0),     # NEO_SEC_MUSIC
    ('albumdetail_page', 0),   # NEO_SEC_MUSIC
    ('upnext_page', 0),        # NEO_SEC_MUSIC
])
def test_neo_section_infers_music_vs_system_pages(fw, page, want_sec):
    theme(fw, MODERN)
    ui = Ui(fw)
    ui.window(page)
    assert fw.fn('neo_section', C.c_int)() == want_sec


def test_neo_section_folder_page_detects_podcasts_and_audiobooks(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    ui.window('folder_page')
    folder = fw.var('fw_ctx_g_folder_path', C.c_char * 1024)
    sec = fw.fn('neo_section', C.c_int)

    folder.value = b'/mnt/mmc/Podcasts/Episode 1'
    assert sec() == 1  # NEO_SEC_PODCASTS
    folder.value = b'/mnt/mmc/audiobooks/Dune'
    assert sec() == 2  # NEO_SEC_AUDIOBOOKS
    folder.value = b'/mnt/mmc/Music/Jazz'
    assert sec() == 0  # NEO_SEC_MUSIC


# --------------------------------------------------------------------------------------------------
# Palette surfaces, frame freeze, swatches, dark-surface map, and band colours
# --------------------------------------------------------------------------------------------------

def test_neo_frame_freeze_pins_palette_until_frame_end(fw):
    theme(fw, MODERN, LIGHT=b'0', NEO_COLOR=b'0', NEO_TINT=b'0')
    ui = Ui(fw)
    ui.window('album_page')  # Music section -> 0xe8566c in Dark Mode
    accent = fw.fn('neo_accent_rgb', C.c_uint)
    begin = fw.fn('neo_frame_begin', None)
    end = fw.fn('neo_frame_end', None)

    assert accent() == 0xe8566c
    begin()
    ui.window('sysset_page')  # System section (0x5296e6), but frame is frozen
    assert accent() == 0xe8566c
    # Nested freeze requires matching end calls
    begin()
    end()
    assert accent() == 0xe8566c
    end()
    assert accent() == 0x5296e6


def test_neo_tinted_background_changes_surfaces_and_dark_map(fw):
    theme(fw, MODERN, LIGHT=b'0', NEO_COLOR=b'5', NEO_TINT=b'1')  # Blue + Tint On
    ui = Ui(fw)
    ui.window('sysset_page')
    ground = fw.fn('neo_ground_rgb', C.c_uint)()
    pane = fw.fn('neo_pane_rgb', C.c_uint)()
    hairline = fw.fn('neo_hairline_rgb', C.c_uint)()
    track = fw.fn('neo_track_rgb', C.c_uint)()

    # Tinted dark ground is no longer neutral 0x191819, and blue channel dominates red
    assert ground != 0x191819
    assert (ground & 0xff) > (ground >> 16 & 0xff)

    dark_map = fw.fn('neo_dark_map', C.c_uint, C.c_uint)
    assert dark_map(0xff000000) == rgba(ground)
    assert dark_map(0xff2b2b2b) == rgba(pane)
    assert dark_map(0xff1a1a1a) == rgba(pane)
    assert dark_map(0xff262626) == rgba(hairline)
    assert dark_map(0xff333333) == rgba(track)
    assert dark_map(0xff4a4a4a) == rgba(track)
    # Unmapped accent/colour and transparent alpha=0 pass through unchanged
    assert dark_map(0xff123456) == 0xff123456
    assert dark_map(0x00000000) == 0x00000000


def test_neo_dark_map_is_noop_in_light_mode_or_classic(fw, st):
    theme(fw, MODERN, LIGHT=b'1')
    dark_map = fw.fn('neo_dark_map', C.c_uint, C.c_uint)
    assert dark_map(0xff000000) == 0xff000000
    assert dark_map(0xff2b2b2b) == 0xff2b2b2b

    st('settings_read').value = 0
    theme(fw, CLASSIC, LIGHT=b'0')
    assert dark_map(0xff000000) == 0xff000000


def test_neo_swatch_rgb_multicolor_quadrants_and_single_tones(fw):
    theme(fw, MODERN, LIGHT=b'0')
    swatch = fw.fn('neo_swatch_rgb', C.c_uint, C.c_int, C.c_int)
    # col=0 (Multicolor) returns 4 distinct section accents for quadrants 0..3
    quads = [swatch(0, q) for q in range(4)]
    assert len(set(quads)) == 4
    # Single tone (col=1..13) ignores quadrant and returns distinct accents across tones
    assert swatch(5, 0) == swatch(5, 3)
    assert len({swatch(c, 0) for c in range(1, 14)}) == 13


def test_neo_band_colors_and_paint_band_rounded_vs_square(fw, st):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    bg, line, ink = C.c_uint(), C.c_uint(), C.c_uint()
    assert fw.fn('neo_band_colors', C.c_int, C.POINTER(C.c_uint), C.POINTER(C.c_uint), C.POINTER(C.c_uint))(
        C.byref(bg), C.byref(line), C.byref(ink)
    ) == 1
    assert bg.value and line.value and ink.value

    c_rnd = Canvas(fw)
    fw.fn('neo_paint_band', None, C.c_void_p, C.c_int, C.c_int)(c_rnd.addr, 375, 28)
    # Rounded band fills ground rect + inset rounded pill (x=8, y=2, w=359, h=24, radius=6)
    assert c_rnd.rects == [((0, 0, 375, 28), rgba(fw.fn('neo_ground_rgb', C.c_uint)()))]
    assert c_rnd.boxes == [((8, 2, 359, 24), bg.value, 6)]

    # Square corners: single full-width band fill, no rounded box
    st('settings_read').value = 0
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'0')
    c_sq = Canvas(fw)
    fw.fn('neo_paint_band', None, C.c_void_p, C.c_int, C.c_int)(c_sq.addr, 375, 28)
    assert c_sq.rects == [((0, 0, 375, 28), bg.value)]
    assert c_sq.boxes == []


# --------------------------------------------------------------------------------------------------
# Procedural painters: selection, bar + stale, chevron, scrollbar, divider, battery, keyboard
# --------------------------------------------------------------------------------------------------

def test_neo_paint_selection_pill_vs_square_and_tile(fw, st):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    acc = rgba(fw.fn('neo_accent_rgb', C.c_uint)())
    paint_sel = fw.fn('neo_paint_selection', None, C.c_void_p, Rect, C.c_int)

    # Rounded list row -> inset by 8px horizontally, TILE_INSET vertically, radius 8
    c_list = Canvas(fw)
    paint_sel(c_list.addr, Rect(0, 48, 375, 58), 0)
    assert len(c_list.boxes) == 1
    box, ink, rad = c_list.boxes[0]
    assert box[0] == 8 and box[2] == 359 and ink == acc and rad == 8

    # Rounded tile -> radius 6
    c_tile = Canvas(fw)
    paint_sel(c_tile.addr, Rect(10, 10, 110, 110), 1)
    assert len(c_tile.boxes) == 1 and c_tile.boxes[0][2] == 6

    # Square list row -> full width, radius 0
    st('settings_read').value = 0
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'0')
    c_sq = Canvas(fw)
    paint_sel(c_sq.addr, Rect(0, 48, 375, 58), 0)
    assert c_sq.boxes == [((0, 48, 375, 58), acc, 0)]


def test_neo_paint_bar_and_staleness_detection(fw):
    theme(fw, MODERN, LIGHT=b'0', NEO_COLOR=b'0', NEO_TINT=b'1')
    ui = Ui(fw)
    ui.window('sysset_page')
    bar = ui.add('window', ui.wm, (0, 0, 375, 26), 'system_bar')
    canvas = Canvas(fw)

    assert fw.fn('neo_bar_stale', C.c_int)() == 0  # never painted yet
    fw.fn('neo_paint_bar', None, C.c_void_p, C.c_void_p)(bar.addr, canvas.addr)
    assert [box for box, _ in canvas.rects] == [(0, 0, 375, 25), (0, 25, 375, 1)]
    assert fw.fn('neo_bar_stale', C.c_int)() == 0

    # Navigating to a different tinted section flips ground -> neo_bar_stale() reports 1
    ui.window('album_page')
    assert fw.fn('neo_bar_stale', C.c_int)() == 1


def test_neo_paint_chevron_scrollbar_and_home_divider(fw):
    theme(fw, MODERN, LIGHT=b'0')
    acc = rgba(fw.fn('neo_accent_rgb', C.c_uint)())
    hair = rgba(fw.fn('neo_hairline_rgb', C.c_uint)())

    # Chevron draws 11 2x1 steps in accent (unselected) or white (selected) and restores fill color
    c_ch = Canvas(fw)
    fw.fn('neo_paint_chevron', None, C.c_void_p, C.c_int, C.c_int, C.c_int)(c_ch.addr, 350, 29, 0)
    assert len(c_ch.rects) == 11 and all(col == acc for _, col in c_ch.rects)
    assert c_ch.restored()

    c_ch_sel = Canvas(fw)
    fw.fn('neo_paint_chevron', None, C.c_void_p, C.c_int, C.c_int, C.c_int)(c_ch_sel.addr, 350, 29, 1)
    assert len(c_ch_sel.rects) == 11 and all(col == rgba(0xffffff) for _, col in c_ch_sel.rects)
    assert c_ch_sel.restored()

    # Scrollbar draws 1 capsule box with radius w // 2
    c_sb = Canvas(fw)
    fw.fn('neo_paint_scrollbar', None, C.c_void_p, Rect)(c_sb.addr, Rect(370, 40, 3, 60))
    assert c_sb.boxes == [((370, 40, 3, 60), acc, 1)]

    # Home divider draws 1px vertical hairline and restores fill color
    c_div = Canvas(fw)
    fw.fn('neo_home_divider', None, C.c_void_p, C.c_int, C.c_int)(c_div.addr, 187, 294)
    assert c_div.rects == [((187, 0, 1, 294), hair)]
    assert c_div.restored()


def test_neo_paint_battery_at_full_charging_low_and_knockout_digits(fw):
    theme(fw, MODERN, LIGHT=b'0')
    paint_bat = fw.fn(
        'neo_paint_battery_at', None,
        C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
        C.c_uint, C.c_uint, C.c_uint, C.POINTER(C.c_uint), C.c_uint,
    )
    # Charging at 80% with digits "80"
    digits = (C.c_uint * 2)(ord('8'), ord('0'))
    c_chg = Canvas(fw)
    paint_bat(c_chg.addr, 10, 5, 28, 16, (80 << 3) | 2, 0x191819, 0xf5f5f5, digits, 2)
    assert any(t[0] == '80' for t in c_chg.texts)
    assert len(c_chg.rects) > 4  # shell + clipped fill + 2-rect terminal nub

    # Low battery (10%, low bit=1), no digits (icon-only capsule)
    c_low = Canvas(fw)
    paint_bat(c_low.addr, 10, 5, 28, 16, (10 << 3) | 1, 0x191819, 0xf5f5f5, None, 0)
    assert c_low.texts == []
    assert len(c_low.rects) > 2


def test_neo_paint_kb_key_distinguishes_action_function_and_letter_keys(fw):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    ui = Ui(fw)
    fw.mock('tk_str_start_with', lambda s, p, *_: C.string_at(s).startswith(C.string_at(p)))
    win = ui.window('kb_default_t9')
    acc = rgba(fw.fn('neo_accent_rgb', C.c_uint)())
    pane = rgba(fw.fn('neo_pane_rgb', C.c_uint)())
    hair = rgba(fw.fn('neo_hairline_rgb', C.c_uint)())
    paint_key = fw.fn('neo_paint_kb_key', None, C.c_void_p, C.c_void_p)

    # Action (Done) -> accent fill
    k_act = ui.add('button', win, (0, 0, 70, 40), 'action')
    c_act = Canvas(fw)
    paint_key(k_act.addr, c_act.addr)
    assert c_act.boxes == [((0, 1, 70, 38), acc, 6)]

    # Page switch function key -> hairline fill
    k_fn = ui.add('button', win, (0, 0, 50, 40), 'page:num')
    c_fn = Canvas(fw)
    paint_key(k_fn.addr, c_fn.addr)
    assert c_fn.boxes == [((0, 1, 50, 38), hair, 6)]

    # Regular letter key -> pane fill
    k_let = ui.add('button', win, (0, 0, 36, 40), 'key:a')
    ui.set_text(k_let, 'a')
    c_let = Canvas(fw)
    paint_key(k_let.addr, c_let.addr)
    assert c_let.boxes == [((0, 1, 36, 38), pane, 6)]

    # Backspace -> hairline fill + procedural backspace glyph rects
    k_del = ui.add('button', win, (0, 0, 50, 40), 'key:backspace')
    c_del = Canvas(fw)
    paint_key(k_del.addr, c_del.addr)
    assert c_del.boxes == [((0, 1, 50, 38), hair, 6)]
    assert len(c_del.rects) > 0
