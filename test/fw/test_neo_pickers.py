"""patch/settings_pick.c: Neo's checkmark and Colour swatch pickers.
- Visual pickers (Colour, Accent) apply live, refresh their active marker, and stay open.
- Functional pickers (Cover Colors, Standby Shutdown, Idle Mode, Cover Flow Sort) persist and
  auto-return via navigator_back().
- settings_pick_paint draws the 4-quadrant multicolor swatch, solid colour swatches, and light-mode
  halo ring, and stays silent for non-Colour pickers or non-Neo themes.
- EVT_DESTROY clears pk.view and theme_view so no stale pointer outlives the picker."""
import ctypes as C

from conftest import Card, O, rgba
from test_nav_painters import CLASSIC, MODERN, Canvas, Ui, theme

PICK_COLOUR = 1
PICK_ACCENT = 2
PICK_COVER_COLORS = 3
PICK_STANDBY = 4
PICK_CF_SORT = 5
PICK_IDLE_MODE = 6

EVT_CLICK = O['EVT_CLICK']
EVT_DESTROY = O['EVT_DESTROY']


def open_picker(fw, picker_id, which=MODERN, **cfg):
    """Open picker_id and populate a display_page scroll_view via settings_pick_rows."""
    settings = theme(fw, which, **cfg)
    ui = Ui(fw)
    nav_to: list = []
    nav_back: list = []
    fw.mock('navigator_to', lambda path, *_: nav_to.append(C.string_at(path).decode()) or 0)
    fw.mock('navigator_back', lambda *_: nav_back.append(1) or 0)
    win = ui.window('display_page')
    navbar = ui.add('view', win, (0, 0, 375, 40), 'view_navbar')
    title = ui.add('label', navbar, (0, 0, 375, 40), 'title')
    view = ui.add('scroll_view', win, (0, 40, 375, 280), 'scroll_view_display')
    view.byte_at(O['VIEW_VERTICAL']).value = 1

    fw.fn('settings_pick_open', C.c_int, C.c_int)(picker_id)
    fw.fn('settings_pick_rows', None, C.c_void_p, C.c_void_p)(win.addr, view.addr)
    return settings, ui, win, view, title, nav_to, nav_back


def row_button(item):
    return item.children[0]


def row_icon(item):
    btn = row_button(item)
    return next((c.props.get('image') for c in btn.children if c.kind == 'image'), None)


def row_label(ui, item):
    btn = row_button(item)
    lbl = next(c for c in btn.children if c.kind == 'hscroll_label')
    return ui.text(lbl)


def test_colour_picker_populates_swatches_applies_live_and_stays_open(fw):
    settings, ui, _, view, title, nav_to, nav_back = open_picker(fw, PICK_COLOUR, NEO_COLOR=b'0')
    assert nav_to == ['systemset/display_page']
    assert ui.text(title) == 'Colour'
    assert view.props.get('_q2_picker') == 1
    assert fw.var('navigation__theme_view', C.c_void_p).value == view.addr

    # 14 Neo colours (Multicolor..Burgundy), no select/unselect icon, _pick_col = value + 1
    assert len(view.children) == 14
    assert row_label(ui, view.children[0]) == 'Multicolor'
    assert all(row_icon(item) is None for item in view.children)
    assert [item.props['_pick_col'] for item in view.children] == list(range(1, 15))
    assert view.children[0].props.get('_pick_active') == 1
    assert all(not item.props.get('_pick_active') for item in view.children[1:])

    # Clicking Blue (index 5) writes IPOD/NEO_COLOR=5, updates _pick_active, and stays open
    ui.fire(row_button(view.children[5]), EVT_CLICK)
    assert ('NEO_COLOR', 5) in settings.written
    assert nav_back == []
    assert view.children[0].props.get('_pick_active') == 0
    assert view.children[5].props.get('_pick_active') == 1


def test_colour_picker_swatch_paint_multicolor_solid_and_light_halo(fw):
    _, _, _, view, _, _, _ = open_picker(fw, PICK_COLOUR, LIGHT=b'0', NEO_COLOR=b'0')
    paint = fw.fn('settings_pick_paint', None, C.c_void_p, C.c_void_p)
    swatch_rgb = fw.fn('neo_swatch_rgb', C.c_uint, C.c_int, C.c_int)

    # Row 0 (Multicolor): white ring (radius 11) + 4 quadrant fills (radius 9) = 5 boxes
    item0 = view.children[0]
    item0.move(0, 0, 375, 58)
    c0 = Canvas(fw)
    paint(item0.addr, c0.addr)
    assert [rad for _, _, rad in c0.boxes] == [11, 9, 9, 9, 9]
    assert c0.boxes[0][1] == rgba(0xffffff)
    assert [ink for _, ink, _ in c0.boxes[1:]] == [rgba(swatch_rgb(0, q)) for q in range(4)]

    # Row 3 (Green): white ring (radius 11) + single solid dot (radius 9) = 2 boxes
    item3 = view.children[3]
    item3.move(0, 58, 375, 58)
    c3 = Canvas(fw)
    paint(item3.addr, c3.addr)
    assert [rad for _, _, rad in c3.boxes] == [11, 9]
    assert c3.boxes[1][1] == rgba(swatch_rgb(3, 0))


def test_colour_picker_swatch_paint_adds_outer_halo_in_light_mode(fw):
    _, _, _, view, _, _, _ = open_picker(fw, PICK_COLOUR, LIGHT=b'1', NEO_COLOR=b'0')
    item2 = view.children[2]
    item2.move(0, 0, 375, 58)
    canvas = Canvas(fw)
    fw.fn('settings_pick_paint', None, C.c_void_p, C.c_void_p)(item2.addr, canvas.addr)
    assert [rad for _, _, rad in canvas.boxes] == [12, 11, 9]


def test_colour_picker_swatch_paint_noop_under_classic_or_other_picker(fw):
    _, _, _, view, _, _, _ = open_picker(fw, PICK_COLOUR, which=CLASSIC)
    item0 = view.children[0]
    item0.move(0, 0, 375, 58)
    canvas = Canvas(fw)
    fw.fn('settings_pick_paint', None, C.c_void_p, C.c_void_p)(item0.addr, canvas.addr)
    assert canvas.boxes == []


def test_cover_colors_picker_saves_and_auto_returns(fw):
    settings, ui, _, view, title, _, nav_back = open_picker(fw, PICK_COVER_COLORS, COVER_COLORS=b'2')
    assert ui.text(title) == 'Cover Colors'
    assert len(view.children) == 4
    assert [row_icon(item) for item in view.children] == ['unselect', 'unselect', 'select', 'unselect']

    ui.fire(row_button(view.children[1]), EVT_CLICK)
    assert ('COVER_COLORS', 1) in settings.written
    assert nav_back == [1]


def test_accent_picker_updates_checkmarks_without_closing(fw):
    settings, ui, _, view, title, _, nav_back = open_picker(fw, PICK_ACCENT, NEO_ACCENT=b'4')
    assert ui.text(title) == 'Accent'
    assert len(view.children) >= 8
    selected = [i for i, item in enumerate(view.children) if row_icon(item) == 'select']
    assert len(selected) == 1

    target = 0 if selected[0] != 0 else 1
    ui.fire(row_button(view.children[target]), EVT_CLICK)
    assert any(k == 'NEO_ACCENT' for k, _ in settings.written)
    assert nav_back == []
    assert row_icon(view.children[target]) == 'select'
    assert row_icon(view.children[selected[0]]) == 'unselect'


def test_standby_picker_saves_and_auto_returns(fw):
    settings, ui, _, view, title, _, nav_back = open_picker(fw, PICK_STANDBY)
    assert ui.text(title) == 'Standby Shutdown'
    assert len(view.children) == 4
    assert row_label(ui, view.children[0]) == 'Off'
    ui.fire(row_button(view.children[2]), EVT_CLICK)
    assert ('STANDBYLIMIT', 2) in settings.written
    assert nav_back == [1]


def test_cf_sort_picker_persists_sort_and_auto_returns(fw):
    Card(fw)
    _, ui, _, view, title, _, nav_back = open_picker(fw, PICK_CF_SORT)
    assert ui.text(title) == 'Sort'
    assert len(view.children) >= 2
    want = fw.fn('coverflow_sort_at', C.c_int, C.c_uint)(1)
    ui.fire(row_button(view.children[1]), EVT_CLICK)
    assert nav_back == [1]
    assert fw.fn('coverflow_sort_current', C.c_int)() == want


def test_idle_mode_picker_returns_only_when_power_idle_set_succeeds(fw):
    _, ui, _, view, title, _, nav_back = open_picker(fw, PICK_IDLE_MODE)
    assert ui.text(title) == 'Idle Mode'
    assert [row_label(ui, item) for item in view.children] == ['Off', 'Auto-Shutdown', 'Auto-Standby']

    # Selecting Auto-Standby (2) invokes confirm_over; unmocked dialog declines -> stays on picker
    ui.fire(row_button(view.children[2]), EVT_CLICK)
    assert nav_back == []

    # Accepting the confirmation lets power_idle_set(2) succeed and auto-return
    fw.mock('navigator_to_with_context', lambda *_: 10)
    ui.fire(row_button(view.children[2]), EVT_CLICK)
    assert nav_back == [1]

    # Selecting Off (0) succeeds without prompting -> calls navigator_back()
    ui.fire(row_button(view.children[0]), EVT_CLICK)
    assert nav_back == [1, 1]


def test_picker_destroy_clears_view_and_theme_view(fw):
    _, ui, _, view, _, _, _ = open_picker(fw, PICK_COLOUR)
    assert fw.var('navigation__theme_view', C.c_void_p).value == view.addr
    ui.fire(view, EVT_DESTROY)
    assert not fw.var('navigation__theme_view', C.c_void_p).value
    # After destroy, settings_pick_paint must be a no-op (pk.view is NULL)
    item0 = view.children[0]
    item0.move(0, 0, 375, 58)
    canvas = Canvas(fw)
    fw.fn('settings_pick_paint', None, C.c_void_p, C.c_void_p)(item0.addr, canvas.addr)
    assert canvas.boxes == []
