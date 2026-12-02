"""Diff-based (incremental) and single-pass library scanner: real C against real SQLite."""
import ctypes as C
import sqlite3
import struct

from conftest import O, Files, claim
from test_coverflow import SONGTABLE
from test_playlist_art import real_sqlite

MANIFEST = '/mnt/data/q2-scan-manifest'


class ScanHarness:
    """Fake SD card tree + real SQLite songtable + stock scanner mocks for fast_scan.c."""

    def __init__(self, fw, tmp_path):
        self.fw = fw
        claim(O['SCAN_DEQUE'])
        claim(O['SCAN_MUSIC_NUM'])
        self.db_path = tmp_path / 'database.db'
        self.db = sqlite3.connect(self.db_path)
        self.db.execute(SONGTABLE)
        self.db.commit()
        real_sqlite(fw, self.db_path)

        self.files = Files(fw, {})
        self.tree = {}       # dir_path -> [(name, is_dir), ...]
        self.stats = {}      # file_path -> (size, mtime, ns)
        self.tags = {}       # file_path -> dict(title, artist, album, year, track, disc, bitdepth, samprate)
        self.cue_rows = {}   # dir_path -> [(name, path, cue_start, cue_end, title, album), ...]
        self.inserted = []
        self.folder_lists = []
        self.tag_reads = []
        self.stop_flag = 0
        self.deques = {}
        self.next_dq = 1
        self._keep = []
        self.created_ts = 1700000000

        # Wire opendir / readdir / closedir over self.tree.
        open_dirs = {}
        next_dir = [100]

        def opendir(path, *_):
            p = C.string_at(path).decode()
            if p not in self.tree:
                return 0
            h = next_dir[0]
            next_dir[0] += 1
            open_dirs[h] = list(self.tree[p])
            return h

        def readdir(h, *_):
            entries = open_dirs.get(h)
            if not entries:
                return 0
            name, is_dir = entries.pop(0)
            ent = C.create_string_buffer(280)
            ent[10] = bytes([4 if is_dir else 8])
            raw = name.encode()
            C.memmove(C.addressof(ent) + 11, raw, len(raw))
            self._keep.append(ent)
            return C.addressof(ent)

        def closedir(h, *_):
            open_dirs.pop(h, None)
            return 0

        fw.mock('fw_opendir', opendir)
        fw.mock('fw_readdir', readdir)
        fw.mock('fw_closedir', closedir)

        # Wire ringnav_statx over self.stats and self.tree.
        def statx(dirfd, path, flags, mask, buf, *_):
            p = C.string_at(path).decode()
            sx = (C.c_uint * 64).from_address(buf)
            if p in self.tree:
                sx[7] = 0o040755
                return 0
            st = self.stats.get(p)
            if not st:
                return -1
            sx[7] = 0o100644
            sx[10], sx[28], sx[30] = st
            return 0

        fw.mock('ringnav_statx', statx)
        fw.mock('toolsGetUserStop', lambda *_: self.stop_flag)
        fw.mock('toolsClearDbCount', lambda *_: self._set_music_num(0))
        fw.mock('toolsSetScanFolderPath', lambda *_: 0)
        fw.mock('toolsGetFileCreateTime', lambda *_: self.created_ts)
        fw.mock('toolsDatabaseCommit', lambda *_: 0)
        fw.mock('toolsTrimLeft', lambda *_: 0)
        fw.mock('toolsTrimRight', lambda *_: 0)
        fw.mock('toolsHanziToPinyin', lambda src, dst, *_: C.memmove(dst, src, len(C.string_at(src)) + 1) and 0)
        fw.mock('taglib_file_new', lambda p, *_: 1 if C.string_at(p).decode() in self.stats else 0)
        fw.mock('taglib_file_tag', lambda f, *_: 1 if f else 0)
        fw.mock('taglib_file_free', lambda *_: 0)

        def init_db(db_path, table, drop, flag, *_):
            if drop:
                self.db.execute('drop table if exists songtable')
                self.db.execute(SONGTABLE)
                self.db.commit()
            return 1

        fw.mock('toolsInitDatabase', init_db)

        def get_music_info(audio_props, out, path, *_):
            p = C.string_at(path).decode()
            self.tag_reads.append((audio_props, p))
            meta = self.tags.get(p, {})
            buf = (C.c_char * 0x698).from_address(out)
            C.memset(out, 0, 0x698)
            for off, k in ((0, 'album'), (0x100, 'artist'), (0x200, 'genre'),
                           (0x280, 'title'), (0x480, 'composer'), (0x580, 'albumartist')):
                v = meta.get(k, '').encode()
                if v:
                    C.memmove(out + off, v, min(len(v), 0x7f))
            C.c_int.from_address(out + 0x680).value = meta.get('year', 2024)
            C.c_int.from_address(out + 0x684).value = meta.get('disc', 1)
            C.c_int.from_address(out + 0x688).value = meta.get('track', 1)
            C.c_int.from_address(out + 0x68c).value = meta.get('bitdepth', 16)
            C.c_int.from_address(out + 0x690).value = meta.get('samprate', 44100)
            return 1

        fw.mock('toolsGetMusicInfo', get_music_info)

        def deque_size(dq, *_):
            return len(self.deques.get(dq, []))

        def deque_at(dq, idx, *_):
            return self.deques[dq][idx]

        fw.mock('deque_size', deque_size)
        fw.mock('deque_at', deque_at)

        def scan_folder_list(dir_ptr, *_):
            d = C.string_at(dir_ptr).decode()
            self.folder_lists.append(d)
            rows = []
            if d in self.cue_rows:
                for name, path, cs, ce, title, album in self.cue_rows[d]:
                    rows.append(self._make_rec(name, path, cs, ce, title, album))
            else:
                for name, is_dir in self.tree.get(d, []):
                    if is_dir or name.startswith('.') or not name.lower().endswith(('.flac', '.mp3', '.m4b')):
                        continue
                    rows.append(self._make_rec(name, f'{d}/{name}'))
            dq = self.next_dq
            self.next_dq += 1
            self.deques[dq] = rows
            C.c_void_p.from_address(O['SCAN_DEQUE']).value = dq
            return 1

        fw.mock('tools_scan_folder_list', scan_folder_list)

        def insert_song(rec, table, *_):
            path = C.string_at(struct.unpack_from('<Q', C.string_at(rec, 0x60), O['REC_PATH'])[0]).decode()
            name = path.rsplit('/', 1)[-1]
            cs = C.c_int.from_address(rec + O['REC_CUE_START']).value
            ce = C.c_int.from_address(rec + O['REC_CUE_END']).value
            tcreate = C.c_int.from_address(rec + 0x50).value or self.created_ts
            meta = self.tags.get(path, {})
            title = meta.get('title', name)
            album = meta.get('album', 'Album')
            artist = meta.get('artist', 'Artist')
            self.inserted.append((path, cs, ce))
            self.db.execute(
                'insert into songtable(filename, fileurl, album, songer, style, name, composer, albumsonger, '
                'year, track, cd_num, time, time_end, time_create, Initial, bitdepth, samprate) '
                'values(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)',
                (name, path, album, artist, '', title, '', artist,
                 meta.get('year', 2024), meta.get('track', 1), meta.get('disc', 1),
                 cs, ce, tcreate, ord('A'), meta.get('bitdepth', 16), meta.get('samprate', 44100)))
            self.db.commit()
            self._set_music_num(self.music_num() + 1)
            return 1

        fw.mock('tools_insert_song_to_db', insert_song)

        def update_db(db_path, sql, *_):
            self.db.executescript(C.string_at(sql).decode())
            self.db.commit()
            return 1

        fw.mock('toolsUpdateDbTable', update_db)

    def _make_rec(self, name, path, cs=0, ce=0, title='', album=''):
        rec = C.create_string_buffer(0x60)
        pb = C.create_string_buffer(path.encode())
        self._keep.extend((rec, pb))
        struct.pack_into('<Q', rec, O['REC_PATH'], C.addressof(pb))
        C.c_int.from_address(C.addressof(rec) + O['REC_TYPE']).value = 8
        C.c_int.from_address(C.addressof(rec) + O['REC_CUE_START']).value = cs
        C.c_int.from_address(C.addressof(rec) + O['REC_CUE_END']).value = ce
        C.c_int.from_address(C.addressof(rec) + 0x50).value = self.created_ts
        return C.addressof(rec)

    def _set_music_num(self, val):
        C.c_int.from_address(O['SCAN_MUSIC_NUM']).value = val

    def music_num(self):
        return C.c_int.from_address(O['SCAN_MUSIC_NUM']).value

    def set_card(self, dirs, files):
        self.tree = {k: list(v) for k, v in dirs.items()}
        self.stats = dict(files)

    def scan(self):
        self.inserted.clear()
        self.folder_lists.clear()
        self.tag_reads.clear()
        root = C.create_string_buffer(b'/mnt/mmc')
        return self.fw.fn('coverflow_scan_all', C.c_int, C.c_void_p, C.c_void_p)(C.addressof(root), 1)

    def rows(self):
        return self.db.execute(
            'select id, fileurl, name, year, bitdepth, samprate, time_create, time, time_end '
            'from songtable order by fileurl, time').fetchall()


def test_first_scan_builds_manifest_and_second_noop_skips_everything(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    h.set_card(
        {'/mnt/mmc': [('Music', True), ('.coverflow', True), ('System Volume Information', True)],
         '/mnt/mmc/Music': [('01.flac', False), ('02.flac', False), ('._01.flac', False), ('cover.jpg', False)]},
        {'/mnt/mmc/Music/01.flac': (1000, 500, 0), '/mnt/mmc/Music/02.flac': (2000, 501, 0),
         '/mnt/mmc/Music/._01.flac': (4096, 500, 0)})
    assert h.scan() == 1
    assert [r[1] for r in h.rows()] == ['/mnt/mmc/Music/01.flac', '/mnt/mmc/Music/02.flac']
    assert MANIFEST in h.files.files and h.music_num() == 2

    # Second scan with nothing changed: zero inserts, zero folder_lists, zero tag reads.
    assert h.scan() == 1
    assert h.inserted == [] and h.folder_lists == [] and h.tag_reads == []
    assert h.music_num() == 2


def test_diff_scan_adds_deletes_and_updates_in_place_preserving_ids(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    h.tags['/mnt/mmc/Music/01.flac'] = {'title': 'One', 'year': 2020, 'bitdepth': 16, 'samprate': 44100}
    h.tags['/mnt/mmc/Music/02.flac'] = {'title': 'Two', 'year': 2021, 'bitdepth': 16, 'samprate': 44100}
    h.set_card(
        {'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False), ('02.flac', False)]},
        {'/mnt/mmc/Music/01.flac': (1000, 500, 0), '/mnt/mmc/Music/02.flac': (2000, 501, 0)})
    h.scan()
    orig = {r[1]: (r[0], r[6]) for r in h.rows()}  # fileurl -> (id, time_create)

    # Retag 01.flac (mtime changed), delete 02.flac, add 03.flac.
    h.tags['/mnt/mmc/Music/01.flac'] = {'title': 'One Remastered', 'year': 2025, 'bitdepth': 24, 'samprate': 96000}
    h.tags['/mnt/mmc/Music/03.flac'] = {'title': 'Three', 'year': 2026}
    h.set_card(
        {'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False), ('03.flac', False)]},
        {'/mnt/mmc/Music/01.flac': (1000, 999, 0), '/mnt/mmc/Music/03.flac': (3000, 888, 0)})
    h.scan()

    rows = h.rows()
    assert [r[1] for r in rows] == ['/mnt/mmc/Music/01.flac', '/mnt/mmc/Music/03.flac']
    # 01.flac kept its id and time_create while updating title, year, bitdepth and samprate.
    assert (rows[0][0], rows[0][6]) == orig['/mnt/mmc/Music/01.flac']
    assert (rows[0][2], rows[0][3], rows[0][4], rows[0][5]) == ('One Remastered', 2025, 24, 96000)
    # Only 03.flac was inserted and only 01.flac was re-read by toolsGetMusicInfo.
    assert h.inserted == [('/mnt/mmc/Music/03.flac', 0, 0)]
    assert h.tag_reads == [(1, '/mnt/mmc/Music/01.flac')]
    assert h.music_num() == 2


def test_cue_folder_change_rescans_only_that_folder(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    h.cue_rows['/mnt/mmc/CueAlb'] = [
        ('img.flac', '/mnt/mmc/CueAlb/img.flac', 0, 180, 'T1', 'CueAlb'),
        ('img.flac', '/mnt/mmc/CueAlb/img.flac', 180, 360, 'T2', 'CueAlb'),
    ]
    h.set_card(
        {'/mnt/mmc': [('Plain', True), ('CueAlb', True)],
         '/mnt/mmc/Plain': [('a.flac', False)],
         '/mnt/mmc/CueAlb': [('album.cue', False), ('img.flac', False)]},
        {'/mnt/mmc/Plain/a.flac': (100, 10, 0),
         '/mnt/mmc/CueAlb/album.cue': (500, 20, 0),
         '/mnt/mmc/CueAlb/img.flac': (9000, 20, 0)})
    h.scan()
    assert len(h.rows()) == 3

    # Unchanged diff scan skips both Plain and CueAlb.
    h.scan()
    assert h.folder_lists == [] and h.inserted == [] and h.music_num() == 3

    # Edit album.cue (size changes): only CueAlb is rescanned, Plain is untouched.
    h.cue_rows['/mnt/mmc/CueAlb'].append(('img.flac', '/mnt/mmc/CueAlb/img.flac', 360, 500, 'T3', 'CueAlb'))
    h.stats['/mnt/mmc/CueAlb/album.cue'] = (550, 30, 0)
    h.scan()
    assert h.folder_lists == ['/mnt/mmc/CueAlb']
    assert len(h.rows()) == 4 and h.music_num() == 4


def test_cancel_keeps_previous_manifest_and_force_full_rebuilds(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    h.set_card({'/mnt/mmc': [('a.flac', False)]}, {'/mnt/mmc/a.flac': (100, 10, 0)})
    h.scan()
    old_manifest = h.files.files[MANIFEST]

    # Add b.flac, cancel scan: manifest must stay unchanged.
    h.set_card({'/mnt/mmc': [('a.flac', False), ('b.flac', False)]},
               {'/mnt/mmc/a.flac': (100, 10, 0), '/mnt/mmc/b.flac': (200, 20, 0)})
    h.stop_flag = 1
    h.scan()
    assert h.files.files[MANIFEST] == old_manifest

    # Uncancel + force full rescan: rebuilds from scratch and clears force_full.
    h.stop_flag = 0
    fw.fn('fast_scan_force_full', None, C.c_int)(1)
    h.scan()
    assert [r[1] for r in h.rows()] == ['/mnt/mmc/a.flac', '/mnt/mmc/b.flac']
    assert h.folder_lists == ['/mnt/mmc']

    # Next scan is back to incremental (no-op).
    h.scan()
    assert h.folder_lists == [] and h.inserted == []


def test_updatemusic_page_relabels_quick_scan_and_adds_full_scan_row(fw):
    dispatched = []
    texts = []
    tr_texts = []
    clicks = {}

    def lookup(parent, name, rec, *_):
        n = C.string_at(name)
        return {b'scroll_view': 0x100, b'button_1': 0x200}.get(n, 0)

    def lookup_type(parent, typ, rec, *_):
        return 0x210 if parent == 0x200 and C.string_at(typ) == b'hscroll_label' else 0

    fw.mock('stock_updatemusic_init_trampoline', lambda w, c, *_: 0)
    fw.mock('widget_lookup', lookup)
    fw.mock('widget_lookup_by_type', lookup_type)
    fw.mock('list_item_create', lambda *_: 0x400)
    fw.mock('button_create', lambda *_: 0x500)
    fw.mock('hscroll_label_create', lambda *_: 0x600)
    fw.mock('image_create', lambda *_: 0x700)
    fw.mock('widget_use_style', lambda *_: 0)
    fw.mock('set_hscroll_label_attribute', lambda *_: 0)
    fw.mock('image_base_set_image', lambda *_: 0)
    fw.mock('widget_move_resize', lambda *_: 0)
    fw.mock('widget_set_tr_text', lambda w, t, *_: tr_texts.append((w, C.string_at(t))) or 0)
    fw.mock('widget_set_text_utf8', lambda w, t, *_: texts.append((w, C.string_at(t))))
    fw.mock('widget_on', lambda w, ev, cb, ctx, *_: clicks.setdefault(w, (cb, ctx)) and 0)
    fw.mock('navigator_window_is_exist', lambda *_: 1)
    fw.mock('widget_dispatch_simple_event', lambda w, ev, *_: dispatched.append((w, ev, fw.var('fast_scan__force_full_flag', C.c_int).value)) or 0)

    assert fw.fn('ringnav_updatemusic_page', C.c_int, C.c_void_p, C.c_void_p)(0x10, 0) == 0
    assert (0x210, b'') in tr_texts and (0x210, b'Quick Library Scan') in texts
    assert (0x600, b'Full Library Scan') in texts and 0x500 in clicks
    cb, ctx = clicks[0x500]
    C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p)(cb)(ctx, 0)
    assert dispatched == [(0x200, O['EVT_CLICK'], 1)]
    fw.fn('fast_scan_force_full', None, C.c_int)(0)
