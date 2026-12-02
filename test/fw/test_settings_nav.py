"""Unified Settings hub, split subpages, 4+ choice checkmark pickers, and Settings Guide linger."""
import ctypes as C

import pytest

from conftest import O, Config, Files, pod_value
from test_nav_display_library import (
    CLASSIC,
    MINIMAL,
    Display,
    Settings,
    Ui,
    button_of,
    picks,
    readings,
    rows,
    titles,
    writes,
)

NEO = 2
DISPLAY_APPEARANCE = 1
DISPLAY_COVERFLOW = 2
DISPLAY_CONTROLS = 3
DISPLAY_THEMES = 4
DISPLAY_NOWPLAYING = 5
DISPLAY_HOMEBAR = 6
DISPLAY_SYSTEM = 7
DISPLAY_SHORTCUT = 8
DISPLAY_PICKER = 9


def open_display_sub(fw, ui, sub, **config):
    Config(fw, **config)
    page = Display(fw, ui)
    fw.var('navigation__display_sub', C.c_int).value = sub
    page.open('systemset/display_page')
    fw.var('navigation__display_sub', C.c_int).value = 0
    return page


@pytest.mark.parametrize('theme_idx', [MINIMAL, CLASSIC, NEO])
def test_unified_settings_hub_is_consistent_across_all_themes(fw, theme_idx):
    ui = Ui(fw)
    Config(fw, THEME=str(theme_idx).encode())
    page = Settings(fw, ui)
    assert page.win.find('view_navbar').children[0].text == 'Settings'
    visible = [
        item.name or item.labels()[0].text
        for item in page.view.children
        if item.name != '_q2_bucket' and item.visible
    ]
    assert visible == [
        'Playback', 'Audio & Output', 'Library', 'Cover Flow',
        'Appearance', 'stock_3', 'Controls',
        'Wi-Fi', 'Bluetooth', 'stock_2', 'SyncLink',
        'stock_4', 'System',
    ]
    buckets = [item.children[0].text for item in page.view.children if item.name == '_q2_bucket']
    assert buckets == ['Music', 'Interface', 'Connections', 'Device']
    assert all(item.visible for item in page.view.children if item.name == '_q2_bucket')


def test_neo_appearance_splits_theme_now_playing_and_home_bar(fw):
    ui = Ui(fw)
    page = open_display_sub(fw, ui, DISPLAY_APPEARANCE, THEME=b'2')
    assert page.title() == 'Appearance'
    assert titles(page.view()) == [
        'Theme', 'Dark Theme', 'Rounded Corners', 'Colour', 'Tinted Background',
        'Now Playing', 'Home & Status Bar', 'Settings Guide',
    ]
    buckets = [item.children[0].text for item in page.view().children if item.name == '_q2_bucket']
    assert buckets == ['Theme & Look', 'Screens & Layout']
    # Now Playing subpage
    ui.click(button_of(page.view(), 'Now Playing'))
    assert page.title() == 'Now Playing'
    assert titles(page.view()) == [
        'Cover Colors', 'Angled Cover', 'Format & Bitrate', 'playset_covermode',
    ]
    # Home & Status Bar subpage (including inline Hide switches)
    page2 = open_display_sub(fw, ui, DISPLAY_HOMEBAR, THEME=b'2')
    assert page2.title() == 'Home & Status Bar'
    assert titles(page2.view()) == [
        'Home', 'Shortcut', 'Library on Home', 'Row Preview',
        'Time in Title', 'Show Wordmark', 'Battery',
        'Hide Streaming', 'Hide Folder', 'Hide Hi-Res',
    ]
    hb_buckets = [item.children[0].text for item in page2.view().children if item.name == '_q2_bucket']
    assert hb_buckets == ['Home', 'Status Bar', 'Hide from Menus']


def test_neo_colour_picker_stays_open_for_live_preview_and_marks_picker_view(fw):
    ui = Ui(fw)
    page = open_display_sub(fw, ui, DISPLAY_APPEARANCE, THEME=b'2', NEO_COLOR=b'0')
    back = []
    fw.mock('navigator_back', lambda *_: back.append(1) or 0)
    ui.click(button_of(page.view(), 'Colour'))
    assert page.title() == 'Colour'
    pview = page.view()
    assert pview.props.get('_q2_picker') == 1
    assert fw.fn('settings_guide_page', C.c_int, C.c_void_p)(page.pages[-1].addr) == 0
    assert len(pview.children) == 14
    # Colour picker omits checkmark icons and tracks active row via _pick_active + right-aligned color swatch.
    assert pview.children[0].props.get('_pick_active') == 1
    assert all(len(item.children[0].children) == 1 for item in pview.children)
    (teal,) = [item for item in pview.children if item.labels()[0].text == 'Teal']
    ui.click(teal.children[0])
    assert writes(fw) == [('NEO_COLOR', 4)] and not back
    assert teal.props.get('_pick_active') == 1 and pview.children[0].props.get('_pick_active') == 0
    assert readings(page.pages[0].find('scroll_view_display'))['Colour'] == 'Teal'


def test_cover_colors_picker_saves_and_auto_returns(fw):
    ui = Ui(fw)
    page = open_display_sub(fw, ui, DISPLAY_NOWPLAYING, THEME=b'2', COVER_COLORS=b'2')
    back = []
    fw.mock('navigator_back', lambda *_: back.append(1) or 0)
    ui.click(button_of(page.view(), 'Cover Colors'))
    assert page.title() == 'Cover Colors'
    assert picks(page.view()) == [
        ('Off', 'unselect'), ('Accent Only', 'unselect'),
        ('Whole Screen', 'select'), ('Fill', 'unselect'),
    ]
    (fill,) = [item for item in page.view().children if item.labels()[0].text == 'Fill']
    ui.click(fill.children[0])
    assert writes(fw) == [('COVER_COLORS', 3)] and back == [1]
    assert readings(page.pages[0].find('scroll_view_display'))['Cover Colors'] == 'Fill'


def test_standby_limit_picker_saves_and_auto_returns(fw):
    ui = Ui(fw)
    Config(fw, STANDBYLIMIT=b'1')
    page = Display(fw, ui)
    back = []
    fw.mock('navigator_back', lambda *_: back.append(1) or 0)
    fw.fn('settings_pick_open', C.c_int, C.c_int)(4)  # PICK_STANDBY
    assert page.title() == 'Standby Limit'
    h1, h2, h3 = O['STANDBY_LIMIT_1'], O['STANDBY_LIMIT_2'], O['STANDBY_LIMIT_3']
    assert picks(page.view()) == [
        ('Off', 'unselect'), (f'{h1} h', 'select'), (f'{h2} h', 'unselect'), (f'{h3} h', 'unselect'),
    ]
    (third,) = [item for item in page.view().children if item.labels()[0].text == f'{h3} h']
    ui.click(third.children[0])
    assert writes(fw) == [('STANDBYLIMIT', 3)] and back == [1]
    assert pod_value(fw, 'POD_STANDBY') == 3


def test_cover_flow_sort_picker_lists_all_six_sorts_and_auto_returns(fw):
    ui = Ui(fw)
    Files(fw)
    page = open_display_sub(fw, ui, DISPLAY_COVERFLOW, THEME=b'2')
    back = []
    fw.mock('navigator_back', lambda *_: back.append(1) or 0)
    ui.click(button_of(page.view(), 'Sort'))
    assert page.title() == 'Sort'
    labels = [name for name, _ in picks(page.view())]
    assert labels == ['Album', 'Artist', 'Year', 'Recently Added', 'Most Played', 'Random']
    (year,) = [item for item in page.view().children if item.labels()[0].text == 'Year']
    ui.click(year.children[0])
    assert back == [1]
    assert fw.fn('coverflow_sort_current', C.c_int)() == 6  # SORT_YEAR


def test_neo_on_off_rows_use_switches_and_value_rows_right_align(fw):
    ui = Ui(fw)
    # Appearance in Neo: Rounded Corners, Tinted Background, Settings Guide use _setting_switch;
    # Theme, Light Mode, Colour use right-aligned _setting_value.
    page = open_display_sub(fw, ui, DISPLAY_APPEARANCE, THEME=b'2')
    for title in ('Rounded Corners', 'Tinted Background', 'Settings Guide'):
        btn = button_of(page.view(), title)
        assert btn.find('_setting_switch') is not None and btn.find('_setting_value') is None, title
    for title in ('Theme', 'Dark Theme', 'Colour'):
        btn = button_of(page.view(), title)
        assert btn.find('_setting_value') is not None and btn.find('_setting_switch') is None, title
    # Home & Status Bar: Library on Home, Row Preview, Time in Title, Show Wordmark, Hide toggles all use switches
    hb_page = open_display_sub(fw, ui, DISPLAY_HOMEBAR, THEME=b'2')
    for title in ('Library on Home', 'Row Preview', 'Time in Title', 'Show Wordmark',
                  'Hide Streaming', 'Hide Folder', 'Hide Hi-Res'):
        btn = button_of(hb_page.view(), title)
        assert btn.find('_setting_switch') is not None and btn.find('_setting_value') is None, title
    # Controls: Hold Return, Hold Play, Hold Centre, Wake right-align their value,
    # and Wheel Sensitivity clears the list_into chevron; Key Tone / Volume Guard use switches.
    ctrl_page = open_display_sub(fw, ui, DISPLAY_CONTROLS, THEME=b'2')
    for title in ('Hold Return', 'Hold Play', 'Hold Centre', 'Wake', 'Wheel Sensitivity'):
        btn = button_of(ctrl_page.view(), title)
        val = btn.find('_setting_value')
        assert val is not None and btn.find('_setting_switch') is None and ': ' not in btn.labels()[0].text, title
    ws_val = button_of(ctrl_page.view(), 'Wheel Sensitivity').find('_setting_value')
    wake_val = button_of(ctrl_page.view(), 'Wake').find('_setting_value')
    assert ws_val.x < wake_val.x  # chevron row sits left of non-chevron value column
    for title in ('Key Tone', 'Volume Guard'):
        btn = button_of(ctrl_page.view(), title)
        assert btn.find('_setting_switch') is not None, title


def test_neo_colour_picker_paints_white_ringed_color_swatches(fw):
    ui = Ui(fw)
    page = open_display_sub(fw, ui, DISPLAY_APPEARANCE, THEME=b'2', LIGHT=b'0', NEO_COLOR=b'0')
    ui.click(button_of(page.view(), 'Colour'))
    pview = page.view()
    canvas = (C.c_ubyte * 0x100)()
    lcd = (C.c_ubyte * 0x200)()
    C.c_void_p.from_address(C.addressof(canvas) + O['CANVAS_LCD']).value = C.addressof(lcd)
    boxes = []
    fw.mock('canvas_get_clip_rect', lambda c, r, *_: C.memmove(r, (C.c_int * 4)(0, 0, 375, 320), 16) and 0)
    fw.mock('canvas_set_clip_rect', lambda *_: 0)
    fw.mock('canvas_fill_rounded_rect', lambda c, r, g, col, rad, *_: boxes.append(
        (tuple((C.c_int * 4).from_address(r)), C.c_uint.from_address(col).value, rad)) and 0)
    paint = fw.fn('settings_pick_paint', None, C.c_void_p, C.c_void_p)
    # Row 0 (Multicolor): white ring (radius 11) + 4 colored quadrant draws (radius 9)
    multi = pview.children[0]
    multi.w, multi.h = 375, 36
    C.c_int.from_address(multi.addr + O['W_W']).value = 375
    C.c_int.from_address(multi.addr + O['W_H']).value = 36
    paint(multi.addr, C.addressof(canvas))
    assert len(boxes) == 5 and boxes[0][1] == 0xffffffff and boxes[0][2] == 11
    assert all(rad == 9 for _, _, rad in boxes[1:]) and len({c for _, c, _ in boxes[1:]}) == 4
    # Row 1 (Red): white ring (radius 11) + Red dot (radius 9)
    boxes.clear()
    red = pview.children[1]
    C.c_int.from_address(red.addr + O['W_W']).value = 375
    C.c_int.from_address(red.addr + O['W_H']).value = 36
    paint(red.addr, C.addressof(canvas))
    assert len(boxes) == 2 and boxes[0][1] == 0xffffffff and boxes[0][2] == 11 and boxes[1][2] == 9
