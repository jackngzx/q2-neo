"""navigation.c's rows_cache_w / load_rows_cached: a list's painters walk its rows once per paint,
no row list outlives the paint it was walked for, virtual-table row rebinds invalidate it, and
stack-local load_rows(&local_menu, ...) callers (like settings_ui.c) never clobber it."""
import ctypes as C
import struct

import pytest

from conftest import Deques, O
from test_nav_painters import CLASSIC, MINIMAL, MODERN, Canvas, Confirm, Ui, classic, library, theme

SIG = (C.c_int, C.c_void_p, C.c_void_p)


class Menu(C.Structure):
    _fields_ = [
        ('w', C.c_void_p),
        ('at', C.c_void_p * 512),
        ('id', C.c_int * 512),
        *((k, C.c_int) for k in 'n kind rows row height ctx cols'.split()),
        ('scope', C.c_uint),
    ]


def begin(fw, w, canvas):
    """Stock's widget_paint up to a widget's own border: its background, then its children whole."""
    fw.fn('ringnav_paint_bg', *SIG)(w.addr, canvas.addr)
    for c in list(w.children):
        if c.visible:
            begin(fw, c, canvas)
            end(fw, c, canvas)


def end(fw, w, canvas):
    fw.fn('ringnav_paint', *SIG)(w.addr, canvas.addr)


def frame(fw, *lists):
    canvas = Canvas(fw)
    canvas.art['list_into'] = canvas.art['classic_light_chevron'] = (12, 16)
    for w in lists:
        begin(fw, w, canvas)
        end(fw, w, canvas)
    return canvas


def marks(canvas):
    """The y-centres of the chevrons drawn, one per row of a Minimal drill list."""
    return [y for _, _, y in canvas.icons]


def middles(view, rows):
    top = view.int_at(O['SCROLL_Y']).value
    return [r.parent.box[1] - top + r.box[1] + r.box[3] // 2 for r in rows]


@pytest.fixture
def walks(fw):
    """walks(list, paint): how often a paint walked the list's rows. Each walk asks the first row
    once whether it is enabled, and nothing else in a paint asks a row that."""
    def count(w, paint):
        seen: list = []
        fw.mock('widget_get_prop_bool', lambda at, name, default, *_: (seen.append(at), default)[1])
        paint()
        return seen.count(w.children[0].addr)
    return count


def drill(fw, rows=4):
    theme(fw, MINIMAL)
    ui = Ui(fw)
    fw.mock('timer_add', lambda *_: 1)
    return ui, *library(fw, ui, rows, name='playlist_page')


def table(fw, st, page='allmusic_page', cells=1):
    """A virtual table of four rows taller than the pitch, the first selected; cells tap targets a row."""
    ui = classic(fw, st)
    fw.mock('timer_add', lambda *_: 1)
    client = ui.add('table_client', ui.window(page), (0, 26, 375, 294))
    h = 160 if cells > 1 else 68
    client.int_at(O['ROW_HEIGHT']).value, client.int_at(O['TABLE_ROWS']).value = h, 4
    for i in range(4):
        row = ui.add('table_row', client, (0, i * h, 375, h))
        row.int_at(O['ROW_INDEX']).value = i
        for j in range(cells):
            cell = ui.add('button', row, (j * 115, 0, 110 if cells > 1 else 375, h)).clickable()
            ui.set_text(ui.add('label', cell, (0, 0, 100, 20)), f'Song {i}')
    return client


def spin(st, w):
    st('letter_timer').value, st('wheel_run').value = 1, 100000
    st('wheel_surface', C.c_void_p).value = w.addr


@pytest.mark.parametrize('kind', ['menu', 'neo', 'plain', 'drill', 'table', 'grid', 'prompt'])
@pytest.mark.parametrize('spun', [0, 1])  # the fast-scroll letter box shows
def test_a_paint_walks_a_lists_rows_once(fw, st, walks, kind, spun):
    if kind == 'menu':
        classic(fw, st)
        fw.mock('timer_add', lambda *_: 1)
        w, _ = library(fw, Ui(fw))
    elif kind == 'neo':
        theme(fw, MODERN)
        fw.mock('timer_add', lambda *_: 1)
        w, _ = library(fw, Ui(fw), name='playlist_page')
    elif kind == 'plain':  # no chevrons, no separators
        theme(fw, MINIMAL)
        fw.mock('timer_add', lambda *_: 1)
        w, _ = library(fw, Ui(fw))
    elif kind == 'drill':
        _, w, _ = drill(fw)
    elif kind == 'prompt':
        w = Confirm(fw, classic(fw, st)).win
        fw.mock('timer_add', lambda *_: 1)
    else:
        if kind == 'grid':
            fw.var('fw_ctx_album_modetype', C.c_int).value = 1
            fw.var('fw_ctx_p_deque_showlist', C.c_void_p).value = Deques(fw).new([1] * 12)
        w = table(fw, st, 'album_page' if kind == 'grid' else 'allmusic_page', 3 if kind == 'grid' else 1)
    frame(fw, w)  # a first paint may settle the selection, with a walk of its own
    if spun:
        spin(st, w)
    assert walks(w, lambda: frame(fw, w)) == 1


def test_every_paint_walks_again(fw, walks):
    _, view, _ = drill(fw)
    assert walks(view, lambda: [frame(fw, view) for _ in range(3)]) == 3


@pytest.mark.parametrize('change', ['add', 'remove', 'hide', 'disable', 'scroll', 'move'])
def test_a_row_changed_between_two_paints_is_painted_as_it_is(fw, change):
    ui, view, rows = drill(fw)
    off: set = set()
    fw.mock('widget_get_prop_bool', lambda at, name, default, *_: 0 if at in off else default)
    assert marks(frame(fw, view)) == middles(view, rows)
    if change == 'add':
        item = ui.add('list_item', view, (0, 192, 375, 48))
        rows.append(ui.add('button', item, (20, 0, 335, 48)).clickable())
    elif change == 'remove':
        ui.destroy(rows.pop(1).parent.addr)
    elif change == 'hide':
        rows.pop(1).parent.visible = 0
    elif change == 'disable':
        off.add(rows.pop(1).addr)
    elif change == 'scroll':
        view.int_at(O['SCROLL_Y']).value = 20
    else:
        rows[1].parent.move(0, 250, 375, 48)
    assert marks(frame(fw, view)) == middles(view, rows)


def test_a_paint_cut_short_keeps_nothing_for_the_next(fw):
    """A background whose border never came: the next paint, or the next frame's border alone, walks again."""
    ui, view, rows = drill(fw)
    begin(fw, view, Canvas(fw))
    ui.destroy(rows.pop(0).parent.addr)
    assert marks(frame(fw, view)) == middles(view, rows)
    begin(fw, view, Canvas(fw))
    ui.destroy(rows.pop(0).parent.addr)
    fw.fn('ringnav_wm_paint', C.c_int, C.c_void_p)(None)
    canvas = Canvas(fw)
    canvas.art['list_into'] = (12, 16)
    end(fw, view, canvas)
    assert marks(canvas) == middles(view, rows)


def test_a_load_for_another_list_between_the_two_hooks_drops_the_rows(fw):
    """g_menu is shared: any g_menu load in between drops the cache so the border walks its own again."""
    ui, view, rows = drill(fw)
    other, _ = library(fw, ui, 2, name='playlist_page')
    ui.top = view.parent
    g_menu = fw.var('g_menu', C.c_char)
    load = fw.fn('load_rows', C.c_int, C.c_void_p, C.c_void_p)
    for between in (lambda: load(C.addressof(g_menu), other.addr), lambda: begin(fw, other, Canvas(fw))):
        begin(fw, view, Canvas(fw))
        between()
        canvas = Canvas(fw)
        canvas.art['list_into'] = (12, 16)
        end(fw, view, canvas)
        assert marks(canvas) == middles(view, rows)


def test_non_g_menu_load_rows_preserves_paint_cache(fw, walks):
    """A stack-local load_rows(&m, other) (as in settings_ui.c) must not clobber g_menu or rows_cache_w."""
    ui, view, rows = drill(fw)
    other, _ = library(fw, ui, 2, pitch=60, name='playlist_page')
    ui.top = view.parent
    frame(fw, view)
    begin(fw, view, Canvas(fw))
    assert fw.var('navigation__rows_cache_w', C.c_void_p).value == view.addr
    local = Menu()
    assert fw.fn('load_rows', C.c_int, C.POINTER(Menu), C.c_void_p)(C.byref(local), other.addr) == 1
    assert local.n == 2
    assert fw.var('navigation__rows_cache_w', C.c_void_p).value == view.addr
    canvas = Canvas(fw)
    canvas.art['list_into'] = (12, 16)
    assert walks(view, lambda: end(fw, view, canvas)) == 0
    assert marks(canvas) == middles(view, rows)


def test_table_row_rebind_invalidates_rows_cache(fw, st, walks):
    """ringnav_table_load rebinds a pooled virtual-table row and must invalidate rows_cache_w."""
    w = table(fw, st)
    rebound: list = []
    cb = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint, C.c_void_p)(
        lambda ctx, idx, row: (rebound.append((idx, row)), 0)[1]
    )
    struct.pack_into('<Q', w.block, O['TABLE_LOAD_DATA'], C.cast(cb, C.c_void_p).value)
    frame(fw, w)
    begin(fw, w, Canvas(fw))
    assert fw.var('navigation__rows_cache_w', C.c_void_p).value == w.addr
    row0 = w.children[0]
    assert fw.fn('ringnav_table_load', C.c_int, C.c_void_p, C.c_uint, C.c_void_p)(None, 2, row0.addr) == 0
    assert rebound == [(2, row0.addr)]
    assert not fw.var('navigation__rows_cache_w', C.c_void_p).value
    assert walks(w, lambda: end(fw, w, Canvas(fw))) == 1


def test_two_lists_on_one_screen_each_paint_their_own_rows(fw):
    ui, view, rows = drill(fw)
    second, more = library(fw, ui, 2, pitch=60, name='other')
    view.parent.children.append(second)  # beside it, in its window
    C.c_void_p.from_address(second.addr + O['W_PARENT']).value = view.parent.addr
    ui.top = view.parent
    assert marks(frame(fw, view, second, view)) == middles(view, rows) + middles(second, more) + middles(view, rows)


def test_a_list_painted_between_another_s_hooks_paints_its_own_rows(fw):
    """Its border hook alone, while the outer list's rows are kept: they belong to the outer list only."""
    ui, view, rows = drill(fw)
    other, more = library(fw, ui, 2, pitch=60, name='playlist_page')
    ui.top = view.parent
    frame(fw, view)
    begin(fw, view, Canvas(fw))
    assert fw.var('navigation__rows_cache_w', C.c_void_p).value == view.addr
    canvas = Canvas(fw)
    canvas.art['list_into'] = (12, 16)
    end(fw, other, canvas)
    assert marks(canvas) == middles(other, more)
    end(fw, view, canvas)
    assert marks(canvas) == middles(other, more) + middles(view, rows)


def test_a_theme_changed_between_two_paints_is_painted_as_it_is(fw, st, walks):
    _, view, rows = drill(fw)
    for which in (MINIMAL, MODERN, CLASSIC, MINIMAL):
        st('settings_read').value = 0
        theme(fw, which)
        assert walks(view, lambda: frame(fw, view)) == 1
    assert marks(frame(fw, view)) == middles(view, rows)


@pytest.mark.parametrize('whole', [1, 0])  # its last paint ended, or was cut short
def test_a_freed_lists_address_taken_by_another_paints_the_new_ones_rows(fw, whole):
    ui, view, _ = drill(fw)
    frame(fw, view) if whole else begin(fw, view, Canvas(fw))
    for c in list(view.children):  # the same address: another list's rows
        ui.destroy(c.addr)
    rows = []
    for i in range(2):
        item = ui.add('list_item', view, (0, 70 * i, 375, 70))
        rows.append(ui.add('button', item, (20, 0, 335, 70)).clickable())
    assert marks(frame(fw, view)) == middles(view, rows)


def test_the_border_hook_ends_the_rows_life(fw):
    ui, view, rows = drill(fw)
    frame(fw, view)
    ui.destroy(rows.pop(0).parent.addr)
    canvas = Canvas(fw)
    canvas.art['list_into'] = (12, 16)
    end(fw, view, canvas)
    assert marks(canvas) == middles(view, rows)


def test_a_list_that_is_not_the_wheels_starts_its_paint_with_no_rows(fw):
    """Under another page the selection's painter loads nothing, so the chevrons' walk is the paint's first."""
    ui, view, rows = drill(fw)
    begin(fw, view, Canvas(fw))  # cut short
    ui.window('other_page')
    ui.destroy(rows.pop(0).parent.addr)
    assert marks(frame(fw, view)) == middles(view, rows)
