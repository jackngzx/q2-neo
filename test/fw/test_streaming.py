"""patch/tidal.c and radio.c: shared helpers, Tidal's cached names, and Internet Radio's lists and fetch."""
import ctypes as C
import random

import pytest

from conftest import Dirent, block, card_fread, text
from fuzz import hostile
from test_radio import fx

RADIO_MAX = 200
FETCH_MAX = 256 << 10


class Td(C.Structure):
    _fields_ = [('lock', C.c_uint * 16), ('busy', C.c_int), ('job', C.c_int), ('gen', C.c_uint), ('want', C.c_uint), ('job_gen', C.c_uint),
                ('cleared', C.c_uint), ('thread', C.c_ulong), ('id', C.c_char * 48), ('url', C.c_char * 2048), ('path', C.c_char * 296),
                ('tags', (C.c_char * 200) * 3), ('cover', C.c_char * 128),
                # Download All: its songs, the one reached, those saved, its idle seconds, tidal_poll's clock, its count to tell
                ('all', C.c_void_p), ('at', C.c_uint), ('saved', C.c_uint), ('idle', C.c_uint), ('polled', C.c_uint), ('told', C.c_uint),
                ('of', C.c_uint), ('job_all', C.c_int), ('tried', C.c_ubyte), ('misses', C.c_ubyte), ('fav', C.c_ubyte),
                ('starting', C.c_ubyte), ('dropped', C.c_ubyte), ('asked', C.c_char * 48),
                ('since', C.c_uint), ('full', C.c_ubyte)]


def test_hex_digits(fw):
    hex_ = fw.fn('hex', C.c_int, C.c_char)
    for c in range(256):
        byte = bytes([c])
        expected = int(byte, 16) if byte in b'0123456789abcdefABCDEF' and byte else -1
        assert hex_(byte) == expected, c



def field(fw, raw, key, n=64):
    out = block(fw, size=n)
    fw.fn('field', None, C.c_void_p, C.c_char_p, C.c_void_p, C.c_uint)(block(fw, raw), key, out, n)
    return C.string_at(out)


RAW = '\nstate=playing\ntrack=abc\ntitle=Café\nempty=\nposition=61000\nend=x'.encode()


@pytest.mark.parametrize('key,value', [
    (b'state', b'playing'), (b'title', 'Café'.encode()), (b'end', b'x'), (b'empty', b''), (b'nothing', b''),
    (b'tate', b''), (b'x', b''),   # keys are whole, and start a line
])
def test_a_key_in_the_state_file(fw, key, value):
    assert field(fw, RAW, key) == value


def test_the_first_of_a_repeated_key_counts(fw):
    assert field(fw, b'\na=1\na=2\n', b'a') == b'1'


def test_a_key_needs_its_own_line(fw):
    assert field(fw, b'a=1 b=2\n', b'b') == b''


def test_a_value_is_cut_to_its_buffer_at_a_whole_character(fw):
    assert field(fw, '\nv=abcdef'.encode(), b'v', 4) == b'abc'
    assert field(fw, '\nv=abé'.encode(), b'v', 5) == 'abé'.encode()
    assert field(fw, '\nv=abé'.encode(), b'v', 4) == b'ab'
    assert field(fw, '\nv=a€'.encode(), b'v', 4) == b'a'
    assert field(fw, '\nv=é'.encode(), b'v', 2) == b''
    assert field(fw, b'\nv=a', b'v', 1) == b''


def number(fw, raw, key):
    return fw.fn('number', C.c_ulonglong, C.c_char_p, C.c_char_p)(raw, key)


@pytest.mark.parametrize('raw,value', [
    (b'\nn=61000\n', 61000), (b'\nn=0\n', 0), (b'\nn=\n', 0), (b'\nm=1\n', 0), (b'\nn=12x34\n', 12), (b'\nn=-5\n', 0),
    (b'\nn=18446744073709551615\n', 2**64 - 1),
])
def test_a_number(fw, raw, value):
    assert number(fw, raw, b'n') == value


def test_a_number_too_long_for_its_field_keeps_its_first_digits(fw):
    assert number(fw, b'\nn=' + b'1' * 40 + b'\n', b'n') == int('1' * 23) % 2**64


class Files:
    """fopen, fread, fseek, ftell and fclose over a dict of bytes."""
    def __init__(self, fw, files):
        self.files, self.at, self.names = files, {}, {}
        def fopen(path, mode, *_):
            name = C.string_at(path)
            if name not in self.files:
                return 0
            f = len(self.names) + 1
            self.names[f], self.at[f] = name, 0
            return f
        fread = lambda *a: card_fread(self, *a)
        def fseek(f, at, whence, *_):
            self.at[f] = len(self.files[self.names[f]]) if whence == 2 else at
        fw.mock('fw_fopen', fopen)
        fw.mock('fw_fread', fread)
        fw.mock('fw_fseek', fseek)
        fw.mock('fw_ftell', lambda f, *_: self.at[f])


def state_read(fw, data, size=32, path=b'/tmp/x'):
    Files(fw, {} if data is None else {path: data})
    raw = block(fw, size=size)
    n = fw.fn('state_read', C.c_uint, C.c_char_p, C.c_void_p, C.c_uint)(path, raw, size)
    return n, C.string_at(raw)


def test_a_state_file_reads_behind_a_newline(fw):
    assert state_read(fw, b'a=1\nb=2') == (7, b'\na=1\nb=2')


def test_no_file_reads_as_nothing(fw):
    assert state_read(fw, None) == (0, b'\n')
    assert state_read(fw, b'') == (0, b'\n')


def test_a_state_file_stops_at_its_buffer(fw):
    assert state_read(fw, b'x' * 100, 16) == (14, b'\n' + b'x' * 14)



def test_a_datagram_opens_its_socket_once(fw):
    fw.mock('fw_socket', lambda *_: 9)
    sent = []
    def sendto(fd, data, n, flags, to, size):
        sent.append((fd, C.string_at(data, n), flags, C.cast(to, C.POINTER(C.c_ushort))[0], C.string_at(to + 2)))
    fw.mock('fw_sendto', sendto)
    send = fw.fn('dgram_send', None, C.POINTER(C.c_int), C.c_char_p, C.c_char_p, C.c_uint)
    sock = C.c_int(0)
    send(C.byref(sock), b'/tmp/s', b'pq', 2)
    send(C.byref(sock), b'/tmp/s', b'r', 1)
    assert sock.value == 9 and len(fw.calls('fw_socket')) == 1
    assert sent == [(9, b'pq', 0x40, 1, b'/tmp/s'), (9, b'r', 0x40, 1, b'/tmp/s')]



def tidal_ext(fw, url, n=8):
    out = block(fw, size=n)
    return fw.fn('tidal_ext', C.c_char_p, C.c_void_p, C.c_void_p, C.c_uint)(block(fw, url), out, n)


@pytest.mark.parametrize('url,ext', [
    (b'https://x/a.flac', b'.flac'), (b'https://x/a.flac?t=1.2', b'.flac'), (b'https://x/0.b.mp4?x', b'.mp4'),
    (b'a.b', b'.b'), (b'', None), (b'.', None), (b'a', None), (b'/', None), (b'?', None), (b'https://x/a', None),
    (b'https://x/a.?q', None), (b'https://x.y/a', None), (b'https://x/a?b.c', None),
])
def test_tidal_ext(fw, url, ext):
    assert tidal_ext(fw, url) == ext


def test_tidal_ext_fits_to_the_byte(fw):
    assert tidal_ext(fw, b'x/a.flac', 6) == b'.flac' and tidal_ext(fw, b'x/a.flac', 5) is None


def tidal_name(fw, n, artist, title, key=b'42-3', ext=b'.flac'):
    out = block(fw, size=n)
    return fw.fn('tidal_name', C.c_char_p, C.c_void_p, C.c_uint, C.c_char_p, C.c_char_p, C.c_char_p, C.c_char_p)(out, n, key, artist, title, ext)


def test_a_cached_name(fw):
    assert tidal_name(fw, 64, b'Artist', b'Song') == b'42-3 Artist - Song.flac'


def test_every_reserved_and_control_character_becomes_an_underscore(fw):
    for c in [*b'/\\:*?"<>|', *range(1, 32)]:
        assert tidal_name(fw, 64, None, b'a' + bytes([c]) + b'b') == b'42-3 a_b.flac', c


def test_other_characters_stay(fw):
    assert tidal_name(fw, 64, b"O'Neil & co.", 'Café (Live) [x]'.encode()) == "42-3 O'Neil & co. - Café (Live) [x].flac".encode()


def test_the_label_is_left_out_without_a_title(fw):
    assert tidal_name(fw, 64, b'Artist', b'') == b'42-3.flac'
    assert tidal_name(fw, 64, b'Artist', None) == b'42-3.flac'


def test_no_artist_names_the_title_alone(fw):
    assert tidal_name(fw, 64, b'', b'Song') == b'42-3 Song.flac'


def test_room_for_the_key_and_extension_or_nothing(fw):
    assert tidal_name(fw, 9, b'A', b'T') is None
    assert tidal_name(fw, 10, b'A', b'T') == b'42-3.flac'
    assert tidal_name(fw, 11, b'A', b'T') == b'42-3 .flac'


def test_it_is_cut_at_a_whole_character_at_every_size(fw):
    title = 'é€😀ab'.encode()
    whole = b'42-3 ' + title + b'.flac'
    for n in range(10, len(whole) + 3):
        name = tidal_name(fw, n, None, title)
        assert len(name) < n and name.endswith(b'.flac')
        name.decode()  # valid UTF-8 at every cut


def test_hostile_names(fw):
    for s in hostile(7, ['Ærøskøbing / 好'.encode(), b'a:b*c'], 1000, b'\xc3\xa9\xe2/:', 120):
        s = s.split(b'\0')[0]
        for n in (10, 30, 256):
            name = tidal_name(fw, n, s, s)
            assert name.startswith(b'42-3') and name.endswith(b'.flac') and len(name) < n
            assert not set(name) & set(b'/\\:*?"<>|')


def directory(fw, names):
    entries = [Dirent(d_name=n) for n in names]
    left = list(entries)
    fw.mock('fw_opendir', lambda *_: 1)
    fw.mock('fw_readdir', lambda *_: C.addressof(left.pop(0)) if left else 0)
    return entries


def cached(fw, names, key=b'12-5', ext=b'.flac', n=296):
    directory(fw, names)
    path = block(fw, size=n)
    found = fw.fn('tidal__cached', C.c_int, C.c_char_p, C.c_char_p, C.c_void_p, C.c_uint)(key, ext, path, n)
    return C.string_at(path) if found else None


@pytest.mark.parametrize('names,found', [
    ([b'12-5.flac'], b'/mnt/mmc/.tidal/12-5.flac'),
    ([b'12-5 A - T.flac'], b'/mnt/mmc/.tidal/12-5 A - T.flac'),
    ([b'x.flac', b'12-5 B.flac', b'12-5.flac'], b'/mnt/mmc/.tidal/12-5 B.flac'),
    ([b'12-50.flac', b'12-5.m4a', b'12-5.flac.tmp', b'112-5.flac', b'12-5 x.m4a'], None),
    ([], None),
])
def test_finding_a_cached_track(fw, names, found):
    assert cached(fw, names) == found


@pytest.mark.parametrize('names,found', [
    ([b'12-5.flac'], b'/mnt/mmc/.tidal/12-5.flac'),
    ([b'12-5 A - T.m4a'], b'/mnt/mmc/.tidal/12-5 A - T.m4a'),
    ([b'12-5.flac.tmp', b'12-5 A - T.flac.tmp', b'12-50.flac', b'112-5.flac', b'12-5x.flac'], None),
    ([b'12-5 A - T.flac.tmp', b'12-5 A - T.flac'], b'/mnt/mmc/.tidal/12-5 A - T.flac'),
    ([], None),
])
def test_finding_a_cached_track_of_either_kind(fw, names, found):
    """No extension asked for (tidal_poll, before Tidal has said which the song is): a finished copy of either
    kind, never one still downloading."""
    assert cached(fw, names, ext=b'') == found


def test_a_name_too_long_for_the_path_is_not_found(fw):
    assert cached(fw, [b'12-5.flac'], n=len(b'/mnt/mmc/.tidal/12-5.flac')) is None
    assert cached(fw, [b'12-5.flac'], n=len(b'/mnt/mmc/.tidal/12-5.flac') + 1) == b'/mnt/mmc/.tidal/12-5.flac'


def test_save_counts_bytes_for_curl(fw):
    fw.mock('fw_fwrite', lambda data, size, n, f, *_: n)
    assert fw.fn('curl_save', C.c_uint, C.c_char_p, C.c_uint, C.c_uint, C.c_void_p)(b'abcdef', 2, 3, None) == 6


class Stream:
    """tidal_progress's clock and the player's status."""
    def __init__(self, fw):
        self.ms, self.status, self.at = 1000, 2, (C.c_uint * 2)()  # when it stopped; 1 for Download All's
        def clock(which, ts, *_):
            t = C.cast(ts, C.POINTER(C.c_long))  # struct { long s, ns; }
            t[0], t[1] = self.ms // 1000, self.ms % 1000 * 1000000
        fw.mock('fw_clock_gettime', clock)
        fw.mock('mclGetPlayStatus', lambda *_: self.status)
        self.fn = fw.fn('tidal__progress', C.c_int, C.POINTER(C.c_uint), C.c_longlong, C.c_longlong, C.c_longlong, C.c_longlong)
        self.td = fw.var('tidal__td', Td)

    def poll(self, ms=0):
        self.ms += ms
        return self.fn(self.at, 0, 0, 0, 0)


def test_a_playing_transfer_goes_on(fw):
    s = Stream(fw)
    assert s.poll() == 0 and s.at[0] == 0


def test_another_track_stops_the_transfer(fw):
    s = Stream(fw)
    s.td.gen = 1
    assert s.poll() == 1


def test_a_stop_ends_it_after_three_seconds_only(fw):
    s = Stream(fw)
    s.status = 1
    assert s.poll() == 0
    assert s.at[0] & 1  # 0 means not stopped
    assert s.poll(2998) == 0
    assert s.poll(10) == 1


def test_playing_again_forgets_the_stop(fw):
    s = Stream(fw)
    s.status = 1
    s.poll()
    s.status = 2
    assert s.poll(1000) == 0 and s.at[0] == 0
    s.status = 1
    assert s.poll(4000) == 0


def test_download_all_s_transfer_goes_on_through_a_skip_and_a_stop_until_it_ends(fw):
    s = Stream(fw)
    s.at[1], s.td.all, s.td.gen, s.status = 1, 0x1000, 5, 1
    assert s.poll() == 0 and s.poll(60000) == 0 and s.at[0] == 0
    s.td.all = None
    assert s.poll() == 1


def test_the_clock_wrapping_32_bits_still_measures_the_stop(fw):
    s = Stream(fw)
    s.ms, s.status = 2**32 - 1000, 1
    assert s.poll() == 0
    assert s.poll(2000) == 0
    assert s.poll(1500) == 1


def test_clear_all_removes_all_but_dot_files_and_stops_the_download(fw):
    td = fw.var('tidal__td', Td)
    td.job = 1
    directory(fw, [b'.cache-size', b'a.flac', b'b.flac.tmp'])
    gone = []
    fw.mock('fw_unlink', lambda p, *_: gone.append(C.string_at(p)))
    fw.fn('tidal_clear', None)()
    assert gone == [b'/mnt/mmc/.tidal/a.flac', b'/mnt/mmc/.tidal/b.flac.tmp']
    assert td.cleared == 1 and td.job == 0 and td.gen == 1


class Play:
    """tidal_play's world: nothing cached, a card with room, no queue."""
    def __init__(self, fw):
        self.td, self.played = fw.var('tidal__td', Td), []
        fw.mock('stock_tidal_trampoline', lambda url, *_: self.played.append(C.string_at(url) if url else None))
        fw.mock('fw_statfs', self.statfs)
        directory(fw, [])
        self.fn = fw.fn('tidal_play', C.c_int, C.c_char_p, C.c_char_p)

    @staticmethod
    def statfs(path, buf, *_):
        words = C.cast(buf, C.POINTER(C.c_uint))
        words[1], words[7] = 4096, 1 << 24


URL = b'https://cdn/a/0.flac?token=1'


def test_a_new_track_starts_its_download_and_plays_the_stream(fw):
    p = Play(fw)
    p.fn(URL, b'123')
    assert p.played == [URL] and len(fw.calls('fw_pthread_create')) == 1
    assert p.td.job == 1 and p.td.busy == 1 and p.td.url == URL and p.td.id == b'123'
    assert p.td.path == b'/mnt/mmc/.tidal/123-0.flac'


def test_a_cached_track_plays_from_the_card(fw):
    p = Play(fw)
    directory(fw, [b'123-0 A - T.flac'])
    p.fn(URL, b'123')
    assert p.played == [b'/mnt/mmc/.tidal/123-0 A - T.flac'] and not fw.calls('fw_pthread_create')


def test_an_mp4_is_kept_as_m4a(fw):
    p = Play(fw)
    p.fn(b'https://cdn/a/0.mp4', b'123')
    assert p.td.path == b'/mnt/mmc/.tidal/123-0.m4a'


@pytest.mark.parametrize('url,track_id', [
    (URL, None), (URL, b''), (URL, b'a/b'), (URL, b'x' * 41), (b'https://cdn/a', b'1'),
])
def test_what_cant_be_cached_just_plays(fw, url, track_id):
    p = Play(fw)
    p.fn(url, track_id)
    assert p.played == [url] and not fw.calls('fw_pthread_create')


@pytest.mark.parametrize('url', [None, b''])
def test_an_answer_with_no_url_starts_nothing_as_stock(fw, url):
    """The build has the stream thread call here even when Tidal gave no URL (TIDAL_NO_URL), where stock skipped
    the call: the player isn't started, no download counts as cancelled, and the thread ends as for any song."""
    p = Play(fw)
    gen = p.td.gen
    assert p.fn(url, b'1') == 0 and p.played == [] and p.td.gen == gen and not fw.calls('fw_pthread_create')


def test_the_longest_id_fits(fw):
    p = Play(fw)
    p.fn(URL, b'x' * 40)
    assert p.td.id == b'x' * 40


def test_a_url_too_long_for_the_job_is_not_downloaded(fw):
    p = Play(fw)
    p.fn(b'https://cdn/' + b'a' * 2048 + b'.flac', b'1')
    assert len(p.played) == 1 and not fw.calls('fw_pthread_create')


def fetch_got(fw, data, size=1):
    return fw.fn('radio__fetch_got', C.c_uint, C.c_char_p, C.c_uint, C.c_uint, C.c_void_p)(data, size, len(data) // size, None)


def test_a_fetch_collects_its_reply(fw):
    f = fx(fw)
    f.body = block(fw, size=FETCH_MAX)
    assert fetch_got(fw, b'abc') == 3 and fetch_got(fw, b'defg', 2) == 4 and f.n == 7
    assert C.string_at(f.body) == b'abcdefg'


def test_a_fetch_keeps_room_for_its_nul(fw):
    f = fx(fw)
    f.body = block(fw, size=FETCH_MAX)
    f.n = FETCH_MAX - 2
    assert fetch_got(fw, b'ab') == 0 and f.n == FETCH_MAX - 2
    assert fetch_got(fw, b'a') == 1 and f.n == FETCH_MAX - 1


def test_a_cancel_stops_the_transfer(fw):
    f = fx(fw)
    f.body, f.cancel = block(fw, size=FETCH_MAX), 1
    assert fetch_got(fw, b'abc') == 0 and f.n == 0
    progress = fw.fn('radio__fetch_progress', C.c_int, C.c_void_p, C.c_longlong, C.c_longlong, C.c_longlong, C.c_longlong)
    assert progress(None, 0, 0, 0, 0) == 1
    f.cancel = 0
    assert progress(None, 0, 0, 0, 0) == 0


def stations(fw, raw, max=RADIO_MAX + 1):
    fn = fw.fn('playlist', C.c_int, C.c_void_p, C.c_void_p, C.c_void_p, C.c_int)
    buf, name, url = block(fw, raw), block(fw, size=max * 4), block(fw, size=max * 4)
    n = fn(buf, name, url, max)
    names, urls = C.cast(name, C.POINTER(C.c_uint)), C.cast(url, C.POINTER(C.c_uint))
    return [(C.string_at(buf + names[i]), C.string_at(buf + urls[i])) for i in range(n)]


def test_a_name_goes_with_the_next_url_only(fw):
    assert stations(fw, b'#EXTINF:-1,One\n#x\nhttp://a\nhttp://b\n') == [(b'One', b'http://a'), (b'http://b', b'http://b')]


def test_a_title_with_no_number_or_value_names_nothing(fw):
    assert stations(fw, b'File1=http://a\nTitle=x\nTitle1=\n') == [(b'http://a', b'http://a')]


def test_a_title_names_every_file_of_its_number(fw):
    assert stations(fw, b'File1=http://a\nFILE1=http://b\ntitle1=One\n') == [(b'One', b'http://a'), (b'One', b'http://b')]


def test_a_title_key_is_no_prefix_of_another(fw):
    assert stations(fw, b'File12=http://a\nTitle1=x\n') == [(b'http://a', b'http://a')]


def test_lines_with_only_spaces(fw):
    assert stations(fw, b'   \n\t\n  http://a  \n   ') == [(b'http://a  ', b'http://a  ')]


def test_a_list_past_its_max_is_held_to_it(fw):
    assert len(stations(fw, b'http://a\n' * 300)) == RADIO_MAX + 1
    assert len(stations(fw, b'http://a\n' * 3, 2)) == 2


def picks(fw, raw, coded, max=RADIO_MAX):
    fn = fw.fn('choices', C.c_int, C.c_void_p, C.c_void_p, C.c_void_p, C.c_int, C.c_int)
    buf, name, key = block(fw, raw), block(fw, size=max * 4), block(fw, size=max * 4)
    n = fn(buf, name, key, max, coded)
    names, keys = C.cast(name, C.POINTER(C.c_uint)), C.cast(key, C.POINTER(C.c_uint))
    return [(C.string_at(buf + names[i]), C.string_at(buf + keys[i])) for i in range(n)]


@pytest.mark.parametrize('raw,coded,rows', [
    (b'', 1, []), (b'header', 1, []), (b'h\n', 1, []),
    (b'h\nno commas\n', 1, []), (b'h\nName,3\n', 1, [(b'Name', b'Name')]),   # no code to take: the name
    (b'h\n"a,b",3\n', 0, [(b'a,b', b'a,b')]), (b'h\n,3\n', 0, []),
    (b'h\n"",UK,3\n', 1, []), (b'h\n"unclosed,UK,3\n', 1, [(b'"unclosed', b'UK')]),
])
def test_csv_edges(fw, raw, coded, rows):
    assert picks(fw, raw, coded) == rows


def test_the_csv_is_held_to_its_max(fw):
    assert len(picks(fw, b'h\n' + b'pop,1\n' * 300, 0)) == RADIO_MAX


def escaped(fw, s, n=128):
    out = block(fw, size=n)
    fw.fn('url_escape', None, C.c_char_p, C.c_void_p, C.c_uint)(s, out, n)
    return C.string_at(out)


def test_url_escape_stays_in_its_buffer_and_never_cuts_an_escape(fw):
    assert escaped(fw, b'abcd', 4) == b'a'
    assert escaped(fw, b'abcdef', 5) == b'ab' and escaped(fw, b'a b', 5) == b'a%20'
    assert escaped(fw, b'', 1) == b'' and escaped(fw, b'abc', 3) == b'' and escaped(fw, b'  ', 7) == b'%20%20'


RADIO = [b'#EXTM3U\n#EXTINF:-1,A, B\r\nhttp://a/1?x=1\r\n\r\n  https://b/2\n', b'[playlist]\nFile1=http://p/1\nTitle1=One\nfile2=x://y\n',
         b'name,iso_3166_1,stationcount\n"Taiwan, X",TW,214\r\nGermany,DE,6496\n,XX,1\nbad\n']


def test_hostile_radio_lists(fw):
    for raw in hostile(8, RADIO, 1500, b'#=,:/"\n\r \t', 120):
        raw = raw.split(b'\0')[0]
        for name, value in stations(fw, raw, 8) + picks(fw, raw, 1, 8) + picks(fw, raw, 0, 8):
            assert name is not None and value is not None
        escaped(fw, raw, 64)
