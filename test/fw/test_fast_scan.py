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
        self.stat_errors = {}  # file_path -> errno (e.g. 5 for EIO)
        self.fail_dirs = set()  # dir_path whose opendir fails transiently
        self.fail_tag_paths = set()  # file_path where toolsGetMusicInfo fails
        self.on_dir_closed = None  # optional hook(path) called on closedir
        self.tags = {}       # file_path -> dict(title, artist, album, year, track, disc, bitdepth, samprate)
        self.cue_rows = {}   # dir_path -> [(name, path, cue_start, cue_end, title, album), ...]
        self.inserted = []
        self.folder_lists = []
        self.tag_reads = []
        self.indexes_at_insert = []
        self.stop_flag = 0
        self.deques = {}
        self.next_dq = 1
        self._keep = []
        self.created_ts = 1700000000

        # Wire opendir / readdir / closedir over self.tree.
        open_dirs = {}
        open_paths = {}
        next_dir = [100]

        def opendir(path, *_):
            p = C.string_at(path).decode()
            if p in self.fail_dirs or p not in self.tree:
                return 0
            h = next_dir[0]
            next_dir[0] += 1
            open_dirs[h] = list(self.tree[p])
            open_paths[h] = p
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
            p = open_paths.pop(h, None)
            if self.on_dir_closed and p is not None:
                self.on_dir_closed(p)
            return 0

        fw.mock('fw_opendir', opendir)
        fw.mock('fw_readdir', readdir)
        fw.mock('fw_closedir', closedir)

        # Wire open / read / close for card_alive() (/mnt/mmc dirfd + /proc/self/fd/<dfd>/...).
        open_fds: dict[int, tuple[str, str]] = {}
        next_fd = [500]

        def fd_open(path, flags, *_):
            p = C.string_at(path).decode()
            if p in self.tree and p not in self.fail_dirs:
                fd = next_fd[0]
                next_fd[0] += 1
                open_fds[fd] = ('dir', p)
                return fd
            if p.startswith('/proc/self/fd/'):
                rest = p[len('/proc/self/fd/'):]
                if '/' in rest:
                    dfd_s, rel = rest.split('/', 1)
                    if dfd_s.isdigit():
                        base = open_fds.get(int(dfd_s))
                        if base and base[0] == 'dir':
                            full = f'{base[1]}/{rel}'
                            st = self.stats.get(full)
                            if st and st[0] > 0:
                                fd = next_fd[0]
                                next_fd[0] += 1
                                open_fds[fd] = ('file', full)
                                return fd
            return -1

        def fd_read(fd, buf, count, *_):
            ent = open_fds.get(fd)
            if ent and ent[0] == 'file':
                st = self.stats.get(ent[1])
                if st and st[0] > 0:
                    return min(count, st[0])
            return -1

        def fd_close(fd, *_):
            open_fds.pop(fd, None)
            return 0

        fw.mock('fw_open', fd_open)
        fw.mock('fw_read', fd_read)
        fw.mock('fw_close', fd_close)

        # Wire ringnav_statx over self.stats and self.tree (MIPS returns positive errno, 2 = ENOENT).
        def statx(dirfd, path, flags, mask, buf, *_):
            p = C.string_at(path).decode()
            if p in self.stat_errors:
                return self.stat_errors[p]
            sx = (C.c_uint * 64).from_address(buf)
            if p in self.tree:
                sx[7] = 0o040755
                return 0
            st = self.stats.get(p)
            if not st:
                return 2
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
            if p in self.fail_tag_paths:
                return 0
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

        fw.mock('fw_deque_size', deque_size)
        fw.mock('fw_deque_at', deque_at)

        def scan_folder_list(dir_ptr, *_):
            d = C.string_at(dir_ptr).decode()
            self.folder_lists.append(d)
            rows = []
            if d in self.cue_rows:
                for name, path, cs, ce, title, album in self.cue_rows[d]:
                    rows.append(self._make_rec(name, path, cs, ce, title, album))
            else:
                for name, is_dir in self.tree.get(d, []):
                    if is_dir or name.startswith('.') or not name.lower().endswith(('.flac', '.mp3', '.m4b', '.dff')):
                        continue
                    rows.append(self._make_rec(name, f'{d}/{name}'))
            dq = self.next_dq
            self.next_dq += 1
            self.deques[dq] = rows
            C.c_void_p.from_address(O['SCAN_DEQUE']).value = dq
            return 1

        fw.mock('tools_scan_folder_list', scan_folder_list)

        def insert_song(rec, table, *_):
            if not self.inserted:
                self.indexes_at_insert.append(self.indexes())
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
        self.indexes_at_insert.clear()
        root = C.create_string_buffer(b'/mnt/mmc')
        return self.fw.fn('coverflow_scan_all', C.c_int, C.c_void_p, C.c_void_p)(C.addressof(root), 1)

    def indexes(self):
        return sorted(
            r[0] for r in self.db.execute(
                "select name from sqlite_master where type='index' and tbl_name='songtable'"
            ).fetchall()
        )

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


def test_failed_tag_refresh_keeps_old_tags_and_retries_next_scan(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    p1 = '/mnt/mmc/Music/01.flac'
    p2 = '/mnt/mmc/Music/02.flac'
    h.tags[p1] = {'title': 'Old Title', 'year': 2020}
    h.tags[p2] = {'title': 'Untouched', 'year': 2021}
    h.set_card(
        {'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False), ('02.flac', False)]},
        {p1: (1000, 500, 0), p2: (2000, 501, 0)})
    h.scan()

    # Modify 01.flac, but simulate a failed tag read on this scan.
    h.tags[p1] = {'title': 'New Title', 'year': 2026}
    h.stats[p1] = (1000, 999, 0)
    h.fail_tag_paths.add(p1)
    h.scan()

    rows = {r[1]: r for r in h.rows()}
    assert rows[p1][2] == 'Old Title' and rows[p1][3] == 2020
    assert h.tag_reads == [(1, p1)]

    # Next scan with no further mtime change must retry 01.flac (stamp was not advanced) and skip 02.flac.
    h.fail_tag_paths.clear()
    h.scan()
    rows = {r[1]: r for r in h.rows()}
    assert rows[p1][2] == 'New Title' and rows[p1][3] == 2026
    assert h.tag_reads == [(1, p1)]


def test_opendir_failure_preserves_unseen_rows_and_manifest(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    pa = '/mnt/mmc/AlbA/01.flac'
    pb = '/mnt/mmc/AlbB/02.flac'
    pc = '/mnt/mmc/AlbB/03.flac'
    h.set_card(
        {'/mnt/mmc': [('AlbA', True), ('AlbB', True)],
         '/mnt/mmc/AlbA': [('01.flac', False)],
         '/mnt/mmc/AlbB': [('02.flac', False), ('03.flac', False)]},
        {pa: (1000, 10, 0), pb: (2000, 20, 0), pc: (3000, 30, 0)})
    h.scan()
    old_manifest = h.files.files[MANIFEST]

    # AlbB fails opendir (02.flac still exists on disk, 03.flac returns EIO), while 01.flac is untouched.
    h.fail_dirs.add('/mnt/mmc/AlbB')
    h.stat_errors[pc] = 5  # EIO
    h.scan()

    assert [r[1] for r in h.rows()] == [pa, pb, pc]
    assert h.files.files[MANIFEST] == old_manifest


def test_card_pulled_mid_scan_or_empty_mount_aborts_deletes(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    p1 = '/mnt/mmc/Music/01.flac'
    p2 = '/mnt/mmc/Music/02.flac'
    h.set_card(
        {'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False), ('02.flac', False)]},
        {p1: (1000, 10, 0), p2: (2000, 20, 0)})
    h.scan()
    old_manifest = h.files.files[MANIFEST]

    # Case 1: unmounted card looks like an empty /mnt/mmc directory — must delete nothing.
    h.set_card({'/mnt/mmc': []}, {})
    h.scan()
    assert [r[1] for r in h.rows()] == [p1, p2]
    assert h.files.files[MANIFEST] == old_manifest

    # Case 2: card pulled right after Music is read (02.flac vanished, probe file disappears before card_alive).
    h.set_card({'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False)]}, {p1: (1000, 10, 0)})

    def pull_card(path):
        if path == '/mnt/mmc/Music':
            h.stats.pop(p1, None)

    h.on_dir_closed = pull_card
    h.scan()
    h.on_dir_closed = None
    assert [r[1] for r in h.rows()] == [p1, p2]
    assert h.files.files[MANIFEST] == old_manifest


def test_bulk_change_drops_indexes_before_writes_and_rebuilds(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    initial_files = [(f'{i:04d}.flac', False) for i in range(520)]
    initial_stats = {f'/mnt/mmc/M/{i:04d}.flac': (1000 + i, 100, 0) for i in range(520)}
    h.set_card({'/mnt/mmc': [('M', True)], '/mnt/mmc/M': initial_files}, initial_stats)
    h.scan()
    expected_idx = ['songtable_album', 'songtable_filename', 'songtable_fileurl', 'songtable_time_create']
    assert h.indexes() == expected_idx

    # Replace 515 tracks (> 500 + 520 // 64 = 508): bulk path drops all indexes before inserts,
    # then library_scan() rebuilds all four indexes once at the end.
    new_files = [(f'{i:04d}.flac', False) for i in range(5)] + [(f'n{i:04d}.flac', False) for i in range(515)]
    new_stats = {f'/mnt/mmc/M/{i:04d}.flac': (1000 + i, 100, 0) for i in range(5)}
    new_stats.update({f'/mnt/mmc/M/n{i:04d}.flac': (2000 + i, 200, 0) for i in range(515)})
    h.set_card({'/mnt/mmc': [('M', True)], '/mnt/mmc/M': new_files}, new_stats)
    h.scan()

    assert h.indexes_at_insert == [[]]
    assert h.indexes() == expected_idx
    assert len(h.rows()) == 520 and h.music_num() == 520


def test_interrupted_full_scan_unlinks_stale_manifest(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    h.set_card({'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False)]},
               {'/mnt/mmc/Music/01.flac': (1000, 10, 0)})
    h.scan()
    assert MANIFEST in h.files.files

    # Force a full scan and stop mid-walk: stale manifest must be unlinked before table drop.
    def stop_on_music(path):
        if path == '/mnt/mmc':
            h.stop_flag = 1

    h.on_dir_closed = stop_on_music
    fw.fn('fast_scan_force_full', None, C.c_int)(1)
    h.scan()
    h.on_dir_closed = None
    h.stop_flag = 0
    assert MANIFEST not in h.files.files


def test_missing_indexes_recreate_fileurl_or_force_full_on_stock_db(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    p1 = '/mnt/mmc/Music/01.flac'
    h.tags[p1] = {'title': 'One', 'year': 2020}
    h.set_card({'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False)]}, {p1: (1000, 10, 0)})
    h.scan()

    # Missing only songtable_fileurl (e.g. interrupted bulk scan): still runs diff and recreates index.
    h.db.execute('drop index songtable_fileurl')
    h.db.commit()
    h.tags[p1] = {'title': 'One Updated', 'year': 2025}
    h.stats[p1] = (1000, 20, 0)
    h.scan()
    assert h.folder_lists == []
    assert h.rows()[0][2] == 'One Updated'
    assert 'songtable_fileurl' in h.indexes()

    # Missing songtable_album (e.g. stock firmware rebuilt DB): forces a full scan.
    h.db.execute('drop index songtable_album')
    h.db.commit()
    h.scan()
    assert h.folder_lists == ['/mnt/mmc/Music']
    assert 'songtable_album' in h.indexes()


def test_non_taglib_dff_refreshes_without_taglib(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    p = '/mnt/mmc/DSD/01.dff'
    h.tags[p] = {'title': 'DSD One', 'year': 2023}
    h.set_card({'/mnt/mmc': [('DSD', True)], '/mnt/mmc/DSD': [('01.dff', False)]}, {p: (4096, 100, 0)})
    h.scan()

    # TagLib cannot open .dff, but toolsGetMusicInfo succeeds; quick scan must refresh and cache it.
    fw.mock('taglib_file_new', lambda *_: 0)
    h.tags[p] = {'title': 'DSD Remaster', 'year': 2026}
    h.stats[p] = (4096, 200, 0)
    h.scan()
    assert h.rows()[0][2] == 'DSD Remaster' and h.rows()[0][3] == 2026

    # Next scan with unchanged mtime must skip it cleanly (not stuck in SCAN_REC_SKIP).
    h.scan()
    assert h.tag_reads == []


def test_snapshot_error_aborts_without_dropping_songtable(fw, tmp_path):
    h = ScanHarness(fw, tmp_path)
    p1 = '/mnt/mmc/Music/01.flac'
    h.set_card({'/mnt/mmc': [('Music', True)], '/mnt/mmc/Music': [('01.flac', False)]}, {p1: (1000, 10, 0)})
    h.scan()
    assert len(h.rows()) == 1

    # Simulate sqlite3_open failure during load_db_snapshot: must abort without dropping songtable.
    fw.mock('sqlite3_open', lambda *_: 5)  # SQLITE_BUSY
    h.scan()
    assert [r[1] for r in h.rows()] == [p1]
