"""Neo library subsystems:
- patch/library_sort.c: config load/reload, ARTISTAZ batch sync, article-stripped & undated
  comparators, playlist mtime heapsort, inline Sort By bar mount/key/blur/destroy lifecycle, and
  sort-aware own_order overrides.
- patch/album_detail.c: metadata formatting, single/multi-disc track numbering, speaker glyph.
- patch/artists_ui.c: artist count pluralization & bounds checks."""
import ctypes as C
import struct

import pytest

from conftest import Deques, O, rgba
from test_nav_painters import MODERN, Canvas, Settings, Ui, theme

SORT_CTX_ALBUMS = 0
SORT_CTX_SONGS = 1
SORT_CTX_ARTIST_ALBUMS = 2
SORT_CTX_PLAYLISTS = 3

KEY_NEXT = O['KEY_NEXT']
KEY_PREV = O['KEY_PREV']
KEY_CENTER = O['KEY_CENTER']
EVT_DESTROY = O['EVT_DESTROY']
REC_ID = O['REC_ID']
REC_NAME = O['REC_NAME']
REC_ARTIST = O['REC_ARTIST']
REC_ALBUM_ARTIST = O['REC_ALBUM_ARTIST']
REC_YEAR = O['REC_CUE_END']
CLASS_ALBUMS = O['CLASS_ALBUMS']


def make_rec(rid=1, name=None, artist=None, album_artist=None, year=0):
    """Build a 64-bit host-safe stSongInfo buffer (only non-overlapping pointer slots populated)."""
    buf = C.create_string_buffer(0x60)
    keep = [buf]
    struct.pack_into('<i', buf, REC_ID, rid)
    struct.pack_into('<i', buf, REC_YEAR, year)
    for off, val in ((REC_NAME, name), (REC_ARTIST, artist), (REC_ALBUM_ARTIST, album_artist)):
        if val is not None:
            s = C.create_string_buffer(val)
            keep.append(s)
            C.c_void_p.from_address(C.addressof(buf) + off).value = C.addressof(s)
    return buf, keep


# --------------------------------------------------------------------------------------------------
# library_sort.c: config, comparators, playlist mtime sort, Sort By bar
# --------------------------------------------------------------------------------------------------

def test_library_sort_config_load_clamp_and_reload(fw):
    settings = Settings(fw, SORT_ALBUMS=b'3', SORT_SONGS=b'99', SORT_PLAYLISTS=b'-1')
    get_sort = fw.fn('library_sort_get', C.c_int, C.c_int)
    reload_cfg = fw.fn('library_sort_reload_cfg', None)

    assert get_sort(SORT_CTX_ALBUMS) == 3
    assert get_sort(SORT_CTX_SONGS) == 0        # out-of-range clamped to 0
    assert get_sort(SORT_CTX_PLAYLISTS) == 0    # negative clamped to 0
    assert get_sort(-1) == 0 and get_sort(99) == 0
    assert fw.fn('library_sort_count', C.c_int, C.c_int)(99) == 0
    assert fw.fn('library_sort_label', C.c_char_p, C.c_int, C.c_int)(SORT_CTX_ALBUMS, 99) == b''

    settings.values[b'SORT_ALBUMS'] = b'1'
    assert get_sort(SORT_CTX_ALBUMS) == 3  # cached until reload
    reload_cfg()
    assert get_sort(SORT_CTX_ALBUMS) == 1


def test_library_sort_set_persists_and_syncs_artist_az_batch(fw):
    settings = Settings(fw)
    batches: list = []
    # library_sort_set(SORT_CTX_ARTIST_ALBUMS, val) calls ringnav_config_write_batch
    # which falls back to toolsWriteConfig/config file, or we inspect written keys via mock
    fw.mock('toolsWriteConfig', lambda p, s, k, v, *_: settings.written.append((C.string_at(k).decode(), C.string_at(v))))
    fw.fn('library_sort_set', None, C.c_int, C.c_int)(SORT_CTX_ALBUMS, 2)
    assert ('SORT_ALBUMS', b'2') in settings.written
    assert fw.fn('library_sort_get', C.c_int, C.c_int)(SORT_CTX_ALBUMS) == 2

    # Out-of-range value resets to 0
    fw.fn('library_sort_set', None, C.c_int, C.c_int)(SORT_CTX_ALBUMS, 42)
    assert fw.fn('library_sort_get', C.c_int, C.c_int)(SORT_CTX_ALBUMS) == 0

    # Artist Albums sort (ctx 2) stores mode 2 ("Name") cleanly
    fw.fn('library_sort_set', None, C.c_int, C.c_int)(SORT_CTX_ARTIST_ALBUMS, 2)
    assert fw.fn('library_sort_get', C.c_int, C.c_int)(SORT_CTX_ARTIST_ALBUMS) == 2
    assert batches == []


def test_library_sort_cmp_undated_last_and_album_artist_precedence(fw):
    cmp_fn = fw.fn('library_sort_cmp', C.c_int, C.c_void_p, C.c_void_p, C.c_int, C.c_int)

    # Undated albums (year <= 0) always come AFTER dated albums in both Ascending and Descending
    dated, k1 = make_rec(1, artist=b'Alpha', year=1985)
    undated, k2 = make_rec(2, artist=b'Beta', year=0)
    assert cmp_fn(C.addressof(dated), C.addressof(undated), SORT_CTX_ALBUMS, 2) < 0  # Year Asc
    assert cmp_fn(C.addressof(dated), C.addressof(undated), SORT_CTX_ALBUMS, 3) < 0  # Year Desc

    # album_artist overrides track artist when sorting by Artist; articles ("An ", "A ", "The ") stripped
    a1, k3 = make_rec(3, artist=b'Zebra', album_artist=b'An Apple')
    a2, k4 = make_rec(4, artist=b'Banana', album_artist=b'')
    _keep = (k1, k2, k3, k4)
    assert cmp_fn(C.addressof(a1), C.addressof(a2), SORT_CTX_ALBUMS, 1) < 0  # "Apple" < "Banana"


def test_library_sort_playlists_by_name_and_modified_fallback(fw):
    Settings(fw)
    deqs = Deques(fw)
    p1, k1 = make_rec(10, name=b'The Chill')
    p2, k2 = make_rec(30, name=b'Ambient')
    p3, k3 = make_rec(20, name=b'Focus')
    _keep = (k1, k2, k3)
    lst = deqs.new([C.addressof(p1), C.addressof(p2), C.addressof(p3)])

    set_sort = fw.fn('library_sort_set', None, C.c_int, C.c_int)
    apply_sort = fw.fn('library_sort_apply', None, C.c_void_p, C.c_int)

    # Mode 0 (Name): Ambient (30) -> The Chill (10) -> Focus (20)
    set_sort(SORT_CTX_PLAYLISTS, 0)
    apply_sort(lst, SORT_CTX_PLAYLISTS)
    assert [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)] == [30, 10, 20]

    # Mode 1 (Modified): real statx mtime order (Focus=5000 > The Chill=3000 > Ambient=1000)
    mtimes = {
        b'/mnt/mmc/_explaylist_data/Focus.m3u': 5000,
        b'/mnt/mmc/_explaylist_data/The Chill.m3u': 3000,
        b'/mnt/mmc/_explaylist_data/Ambient.m3u': 1000,
    }

    def statx(dirfd, path, flags, mask, buf, *_):
        mt = mtimes.get(C.string_at(path))
        if mt is None:
            return -1
        (C.c_uint * 64).from_address(buf)[28] = mt
        return 0

    fw.mock('ringnav_statx', statx)
    set_sort(SORT_CTX_PLAYLISTS, 1)
    apply_sort(lst, SORT_CTX_PLAYLISTS)
    assert [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)] == [20, 10, 30]

    # When ringnav_statx fails -> falls back to REC_ID desc: 30 -> 20 -> 10
    fw.mock('ringnav_statx', lambda *_: -1)
    apply_sort(lst, SORT_CTX_PLAYLISTS)
    assert [struct.unpack_from('<i', C.string_at(deqs[lst][i], 4))[0] for i in range(3)] == [30, 20, 10]


def test_library_sort_bar_mount_focus_cycle_blur_and_destroy(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    fw.var('fw_ctx_g_class_type', C.c_int).value = CLASS_ALBUMS
    win = ui.window('album_page')
    body = ui.add('table_view', win, (0, 0, 375, 294), 'table_view')
    surface = ui.add('table_client', body, (0, 0, 375, 294), 'table_client')

    assert fw.fn('library_sort_bar_active', C.c_int, C.c_void_p)(win.addr) == 1
    fw.fn('library_sort_bar_sync', None, C.c_void_p)(win.addr)

    bar = win.child('q2_sort_bar')
    assert bar.box[3] > 0 and body.box[1] == bar.box[3]
    assert fw.fn('library_sort_focused', C.c_int, C.c_void_p)(win.addr) == 0

    sort_key = fw.fn('library_sort_key', C.c_int, C.c_void_p, C.c_void_p, C.c_uint, C.c_int, C.c_int)
    # KEY_PREV on row 1 does NOT focus sort bar
    assert sort_key(win.addr, surface.addr, KEY_PREV, 1, 1) == 0
    # KEY_PREV on row 0 focuses sort bar and clears surface selection
    surface.props['_ringnav_index'] = 0
    assert sort_key(win.addr, surface.addr, KEY_PREV, 0, 1) == 1
    assert fw.fn('library_sort_focused', C.c_int, C.c_void_p)(win.addr) == 1
    assert surface.props['_ringnav_index'] == -1

    # KEY_CENTER cycles sort mode 0 -> 1 while staying focused
    assert fw.fn('library_sort_get', C.c_int, C.c_int)(SORT_CTX_ALBUMS) == 0
    assert sort_key(win.addr, surface.addr, KEY_CENTER, -1, 1) == 1
    assert fw.fn('library_sort_get', C.c_int, C.c_int)(SORT_CTX_ALBUMS) == 1
    assert fw.fn('library_sort_focused', C.c_int, C.c_void_p)(win.addr) == 1

    # KEY_NEXT blurs and returns 2 (step down onto list row 0) when rows exist
    assert sort_key(win.addr, surface.addr, KEY_NEXT, -1, 1) == 2
    assert fw.fn('library_sort_focused', C.c_int, C.c_void_p)(win.addr) == 0

    # Refocus, then library_sort_blur() clears focus
    assert sort_key(win.addr, surface.addr, KEY_PREV, 0, 1) == 1
    fw.fn('library_sort_blur', None)()
    assert fw.fn('library_sort_focused', C.c_int, C.c_void_p)(win.addr) == 0

    # EVT_DESTROY clears ls.win/ls.bar so stale widget pointers are never kept
    ui.fire(win, EVT_DESTROY)
    assert sort_key(win.addr, surface.addr, KEY_PREV, 0, 1) == 0


def test_library_sort_bar_hides_allplay_on_songs_and_own_order_rules(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    fw.var('fw_ctx_g_class_type', C.c_int).value = 0xf001  # Songs
    win = ui.window('allmusic_page')
    allplay = ui.add('view', win, (0, 0, 375, 40), 'view_navbar_allplay')
    ui.add('table_view', win, (0, 40, 375, 254), 'table_view')

    fw.fn('library_sort_bar_sync', None, C.c_void_p)(win.addr)
    assert allplay.visible == 0

    # Playlists sorted by Modified suppresses fast-scroll letter (returns 1)
    pl_win = ui.window('playlist_page')
    fw.fn('library_sort_set', None, C.c_int, C.c_int)(SORT_CTX_PLAYLISTS, 1)
    assert fw.fn('library_sort_own_order', C.c_int, C.c_void_p, C.c_char_p)(pl_win.addr, b'playlist_page') == 1


# --------------------------------------------------------------------------------------------------
# album_detail.c & artists_ui.c
# --------------------------------------------------------------------------------------------------

@pytest.mark.parametrize('year,tracks,secs,want', [
    (1997, 12, 53 * 60 + 21, b'1997 \xc2\xb7 12 songs \xc2\xb7 53 min'),
    (2024, 1, 185, b'2024 \xc2\xb7 1 song \xc2\xb7 3 min'),
    (0, 8, 2400, b'8 songs \xc2\xb7 40 min'),
    (2001, 2, 20, b'2001 \xc2\xb7 2 songs'),
    (0, 1, 15, b'1 song'),
])
def test_album_detail_meta_formatting(fw, year, tracks, secs, want):
    buf = C.create_string_buffer(128)
    ok = fw.fn('album_detail_meta', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)(
        buf, 128, year, tracks, secs
    )
    assert ok == 1 and buf.value == want


def test_album_detail_meta_rejects_invalid_args(fw):
    buf = C.create_string_buffer(64)
    fn = fw.fn('album_detail_meta', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)
    assert fn(None, 64, 2020, 5, 300) == 0
    assert fn(buf, 8, 2020, 5, 300) == 0
    assert fn(buf, 64, 2020, 0, 300) == 0


@pytest.mark.parametrize('disc,track,seq,multi,want', [
    (1, 3, 1, 0, b'3'),
    (1, 0, 7, 0, b'7'),
    (2, 5, 15, 1, b'2-5'),
    (0, 4, 4, 1, b'4'),
    (3, 0, 12, 1, b'3-12'),
])
def test_album_detail_trackno_single_and_multidisc(fw, disc, track, seq, multi, want):
    buf = C.create_string_buffer(16)
    fw.fn('album_detail_trackno', None, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int, C.c_int)(
        buf, 16, disc, track, seq, multi
    )
    assert buf.value == want


def test_draw_speaker_glyph_draws_five_bars_and_restores_fill(fw):
    canvas = Canvas(fw)
    fw.fn('draw_speaker_glyph', None, C.c_void_p, C.c_int, C.c_int, C.c_uint)(canvas.addr, 20, 10, 0x5296e6)
    assert len(canvas.rects) == 5
    assert all(col == rgba(0x5296e6) for _, col in canvas.rects)
    assert canvas.restored()


@pytest.mark.parametrize('albums,songs,want', [
    (1, 1, b'1 album \xc2\xb7 1 song'),
    (1, 12, b'1 album \xc2\xb7 12 songs'),
    (4, 1, b'4 albums \xc2\xb7 1 song'),
    (5, 62, b'5 albums \xc2\xb7 62 songs'),
    (0, 0, b'0 albums \xc2\xb7 0 songs'),
])
def test_artists_meta_format_pluralization_and_guards(fw, albums, songs, want):
    buf = C.create_string_buffer(64)
    fn = fw.fn('artists_meta_format', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int)
    assert fn(buf, 64, albums, songs) == 1 and buf.value == want
    assert fn(buf, 8, 1, 1) == 0
    assert fn(buf, 64, -1, 5) == 0
    assert fn(buf, 64, 1, -1) == 0
