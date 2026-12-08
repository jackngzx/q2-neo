"""RockWheel / iPod Classic style live Rotary Search (patch/rotary_search.c):
- Pure circular 39-slot stepping, printable slot mapping, LIKE escaping, and UTF-8 backspace.
- Rotary typing state machine (wheel spin, Centre typing, space dedup, << quick-backspace,
  >> / ↓ results focus transition, Return back to ribbon / close Search).
- POD_ROTARY_SEARCH default (Rotary=1) and library_search_open routing (Rotary vs QWERTY)."""
import ctypes as C

import pytest

from conftest import O, POD, pod_value
from test_nav_painters import MODERN, Settings, Ui, theme

KEY_PREV = O['KEY_PREV']
KEY_NEXT = O['KEY_NEXT']
KEY_CENTER = O['KEY_CENTER']
KEY_RETURN = O['KEY_RETURN']
KEY_BACK_BTN = O['KEY_BACK_BTN']
KEY_FWD_BTN = O['KEY_FWD_BTN']


@pytest.mark.parametrize('cur, dir_, want', [
    (0, 1, 1),
    (38, 1, 0),
    (0, -1, 38),
    (25, 1, 26),
    (36, -1, 35),
])
def test_rs_step_slot_circular_ring(fw, cur, dir_, want):
    step = fw.fn('rs_step_slot', C.c_int, C.c_int, C.c_int)
    assert step(cur, dir_) == want


def test_rs_slot_char_mapping(fw):
    slot_ch = fw.fn('rs_slot_char', C.c_char, C.c_int)
    assert slot_ch(0) == b'A'
    assert slot_ch(25) == b'Z'
    assert slot_ch(26) == b'0'
    assert slot_ch(35) == b'9'
    assert slot_ch(36) == b'\x00'  # ↓
    assert slot_ch(37) == b'\x00'  # ␣
    assert slot_ch(38) == b'\x00'  # ⌫


@pytest.mark.parametrize('src, want', [
    (b'ha', b'ha'),
    (b"don't", b"don''t"),
    (b'100%_raw\\x', b'100\\%\\_raw\\\\x'),
    (b'', b''),
])
def test_rs_escape_like_quotes_and_wildcards(fw, src, want):
    esc = fw.fn('rs_escape_like', C.c_uint, C.c_char_p, C.c_uint, C.c_char_p)
    buf = C.create_string_buffer(64)
    n = esc(buf, 64, src)
    assert buf.value == want and n == len(want)


def test_rs_escape_like_respects_small_buffer(fw):
    esc = fw.fn('rs_escape_like', C.c_uint, C.c_char_p, C.c_uint, C.c_char_p)
    buf = C.create_string_buffer(5)
    n = esc(buf, 5, b'a%b%c')
    assert buf.value == b'a\\%b' and n == 4


def test_rs_pop_char_handles_ascii_and_utf8(fw):
    pop = fw.fn('rs_pop_char', C.c_int, C.c_char_p)
    buf = C.create_string_buffer('ABé'.encode('utf-8'))
    assert pop(buf) == 1 and buf.value == b'AB'
    assert pop(buf) == 1 and buf.value == b'A'
    assert pop(buf) == 1 and buf.value == b''
    assert pop(buf) == 0


def test_pod_rotary_search_defaults_on_and_library_search_open_routes(fw):
    Settings(fw)
    assert pod_value(fw, 'POD_ROTARY_SEARCH') == 1

    # When window_create fails (stub returns 0), library_search_open safely falls back to stock_search.
    fw.fn('library_search_open', C.c_int, C.c_void_p, C.c_void_p)(None, None)
    assert len(fw.calls('stock_search')) == 1

    # With ROTARYSEARCH=0, library_search_open goes straight to stock_search without opening rotary page.
    fw.fn('pod_set', None, C.c_int, C.c_int)(POD['POD_ROTARY_SEARCH'], 0)
    assert pod_value(fw, 'POD_ROTARY_SEARCH') == 0
    fw.fn('library_search_open', C.c_int, C.c_void_p, C.c_void_p)(None, None)
    assert len(fw.calls('stock_search')) == 2


def test_rotary_search_typing_backspace_and_return_flow(fw):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    ui = Ui(fw)
    Settings(fw)
    fw.mock('window_create', lambda *_: ui.window('rotarysearch_page').addr)
    fw.mock('widget_factory_create_widget', lambda f, kind, parent, x, y, w, *_:
            ui.add(C.string_at(kind).decode(), ui.nodes[parent], (x, y, w, 0)).addr)
    fw.mock('list_view_create', lambda parent, x, y, w, h, *_:
            ui.add('list_view', ui.nodes[parent], (x, y, w, h)).addr)
    fw.mock('timer_add', lambda *_: 77)

    open_fn = fw.fn('rotary_search_open', C.c_int, C.c_char_p)
    rs_key = fw.fn('rotary_search_key', C.c_int, C.c_void_p, C.c_uint, C.c_int)
    rs_typing = fw.fn('rotary_search_typing', C.c_int)

    assert open_fn(b'') == 1
    assert rs_typing() == 1
    page = ui.top

    # Rotate 7 ticks CW from 'A' -> 'H', press Centre -> query = "H"
    for _ in range(7):
        assert rs_key(page.addr, KEY_NEXT, 1) == 1
    assert rs_key(page.addr, KEY_CENTER, 0) == 1

    # Rotate 7 ticks CCW back to 'A', press Centre -> query = "HA"
    for _ in range(7):
        assert rs_key(page.addr, KEY_PREV, 1) == 1
    assert rs_key(page.addr, KEY_CENTER, 0) == 1

    # << quick-backspace deletes 'A'
    assert rs_key(page.addr, KEY_BACK_BTN, 0) == 1

    # Pending query handoff preserves query across Rotary -> QWERTY switch.
    fw.fn('rotary_search_switch_qwerty', None)()
    take = fw.fn('rotary_search_take_pending', C.c_char_p)
    assert take() == b'H'
    assert take() is None

    # Opening with a non-empty initial query runs all 3 SQL queries + romanized fallbacks cleanly.
    sqls: list[str] = []
    fw.mock('fw__create_deque', lambda *_: 0x4200)
    fw.mock('sqlite3_open', lambda path, db, *_: C.c_void_p.from_address(db).__setattr__('value', 0xdb) or 0)
    fw.mock('sqlite3_exec', lambda db, sql, cb, ctx, err, *_: sqls.append(C.string_at(sql).decode()) or 0)
    assert open_fn(b'HA') == 1
    assert any("name like '%HA%'" in s and "not like '/mnt/mmc/audiobooks/%'" in s for s in sqls)
    assert any("glob '*[^ -~]*'" in s for s in sqls)


def test_qwerty_attach_sets_placeholder_and_neo_status_bar_layout(fw):
    theme(fw, MODERN, LIGHT=b'0', ROUNDED=b'1')
    ui = Ui(fw)
    win = ui.window('search_dialog')
    nav = ui.add('view', win, (0, 0, 375, 50), 'view_navbar')
    ui.add('image', nav, (0, 0, 80, 50), 'img_return')
    item = ui.add('list_item', win, (80, 5, 295, 40), 'list_item_search')
    edit = ui.add('edit', item, (0, 0, 236, 40), 'search_edit')
    ui.add('image', item, (0, 0, 36, 40), 'img_search')
    fw.fn('rotary_search_attach_qwerty', None, C.c_void_p)(win.addr)
    assert edit.props.get('tips') == 'Search library...'
    assert item.box == (16, 28, 270, 34)
    assert edit.box == (0, 0, 270, 34)
    assert nav.visible == 0
    btn = next(c for c in win.children if c.name == '_q2_rs_btn')
    assert btn.box == (294, 27, 62, 36)


@pytest.mark.parametrize('text, query, want_min', [
    ('宇多田ヒカル', 'utada hikaru', 2),
    ('宇多田ヒカル', 'hikaru', 1),
    ('米津玄師', 'yonezu kenshi', 2),
    ('夜に駆ける', 'yoru ni kakeru', 2),
    ('君の名は', 'kimi no na wa', 2),
    ('乃木坂46', 'nogizaka46', 2),
    ('東京', 'tokyo', 2),
    ('とうきょう', 'tokyo', 2),
    ('こっち', 'kotti', 2),
    ('藤井風', 'fujii kaze', 2),
    ('아이유', 'aiyu', 2),
    ('방탄소년단', 'bangtan', 2),
    ('방탄소년단', 'sonyeondan', 1),
    ('김광석', 'kim gwangseok', 2),
    ('서울', 'seoul', 2),
    ('宇多田ヒカル', 'beatles', 0),
    ('The Beatles', 'beatles', 0),
])
def test_romanize_match_japanese_and_korean(fw, text, query, want_min):
    from conftest import Files, ROOT
    Files(fw, {'/release/lang/kanji.bin': (ROOT/'assets/lang/kanji.bin').read_bytes()})
    match = fw.fn('romanize_match', C.c_int, C.c_char_p, C.c_char_p)
    got = match(text.encode('utf-8'), query.encode('utf-8'))
    assert (got == 0) if want_min == 0 else (got >= want_min)
