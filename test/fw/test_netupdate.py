"""patch/netupdate.c: GitHub's redirects and release JSON, sources.list, unzip's listing, and installing,
removing and checking apps, with the card and the network stubbed; then System Update's online row and the App
Store's jobs end to end, a press to the toast, on a card whose busybox runs on its files."""
import ctypes as C
import fnmatch
import io
import pathlib
import random
import re
import shlex
import zipfile

import pytest

import host
from conftest import Config, Dirent, O, block, card_fread

# stock.h's Q2POD_TAG: tools/build.py's VERSION (host.py builds as a release, not --dev)
TAG = host.tools_build.VERSION.encode()
# the next single-digit tag (1.6.9 -> 1.7.0), as netupdate's strcmp orders them
_n = int(TAG.replace(b'.', b'')) + 1
NEWER = b'%d.%d.%d' % (_n // 100, _n // 10 % 10, _n % 10)
OLDER = b'0.0.9'

NU_IDLE, NU_RUNNING, NU_DONE, NU_LATEST, NU_NET, NU_MISSING, NU_CARD, NU_CANCELLED, NU_BUSY, NU_SPACE, NU_BAD = range(11)
SH_OK, SH_SPACE, SH_CARD = 0, 1, 2
RELEASE = pathlib.Path(__file__).resolve().parents[1]/'fixtures/q2-pod-release.json'


class Nu(C.Structure):
    _fields_ = [('thread', C.c_ulong), ('state', C.c_int), ('cancel', C.c_int), ('percent', C.c_int), ('stage', C.c_int),
                ('base', C.c_int), ('need', C.c_uint), ('label', C.c_void_p)]


def hostile(seed, samples, count=2000, alphabet=b'"\\:/ \n{}[],\x00.'):
    """Random bytes, truncations of the samples, and mutations of them."""
    r = random.Random(seed)
    for _ in range(count):
        yield r.randbytes(r.randrange(200))
    for s in samples:
        for k in sorted(r.sample(range(len(s)), min(len(s), 400))):
            yield s[:k]
    for _ in range(count):
        b = bytearray(r.choice(samples))
        for _ in range(r.randrange(1, 6)):
            b[r.randrange(len(b))] = r.choice(alphabet)
        yield bytes(b)


@pytest.mark.parametrize('location,tag', [
    (b'https://github.com/o/r/releases/tag/1.3.4', b'1.3.4'),
    (b'/releases/tag/x', b'x'),
    (b'https://github.com/o/r/releases/tag/v1/rc', b'rc'),      # what follows the last '/'
    (b'https://github.com/o/r/releases/tag/', None),
    (b'https://github.com/o/r/releases', None), (b'', None), (b'tag', None), (b'/', None),
    (b'https://github.com/o/r/releases/latest', None),
])
def test_the_tag_in_a_redirect(fw, location, tag):
    assert fw.fn('netupdate_tag', C.c_char_p, C.c_char_p)(location) == tag


def test_no_redirect_no_tag(fw):
    assert fw.fn('netupdate_tag', C.c_char_p, C.c_char_p)(None) is None


@pytest.mark.parametrize('name,yes', [(b'rockbox', 1), (b'themes', 1), (b'spotify', 1), (b'q2-rockbox', 0), (b'rock', 0), (b'', 0), (b'deezer', 0)])

def json_at(fw, s, key):
    buf = block(fw, s)
    at = fw.fn('netupdate__json_at', C.c_void_p, C.c_void_p, C.c_char_p)(buf, key)
    return C.string_at(at) if at else None


@pytest.mark.parametrize('s,value', [
    (b'{"k":1}', b'1}'), (b'{"k" : "v"}', b'"v"}'), (b'{"k"   :::  2', b'2'), (b'"k"', b''), (b'{}', None), (b'', None),
])
def test_the_value_after_a_key(fw, s, value):
    assert json_at(fw, s, b'"k"') == value


def test_no_json_no_value(fw):
    assert fw.fn('netupdate__json_at', C.c_char_p, C.c_char_p, C.c_char_p)(None, b'"k"') is None


def json_string(fw, s, n=16):
    out = block(fw, size=n)
    ok = fw.fn('netupdate__json_string', C.c_int, C.c_void_p, C.c_void_p, C.c_uint)(block(fw, s), out, n)
    return C.string_at(out) if ok else None


@pytest.mark.parametrize('s,value', [
    (b'"abc"', b'abc'), (b'"abc",x', b'abc'), (b'""', None), (b'"', None), (b'abc', None), (b'', None), (b'"abc', None),
    (b'"a\\"b"', None),      # GitHub's have no escapes; any is refused
])
def test_a_json_string(fw, s, value):
    assert json_string(fw, s) == value


def test_a_json_string_fits_to_the_byte(fw):
    assert json_string(fw, b'"abcd"', 5) == b'abcd' and json_string(fw, b'"abcd"', 4) is None
    assert fw.fn('netupdate__json_string', C.c_int, C.c_void_p, C.c_void_p, C.c_uint)(None, None, 0) == 0


def release(fw, json, tn=32, un=256):
    tag, url, size = block(fw, size=tn), block(fw, size=un), C.c_uint(0)
    fn = fw.fn('shelf_release', C.c_int, C.c_void_p, C.c_void_p, C.c_uint, C.c_void_p, C.c_uint, C.POINTER(C.c_uint))

def github(tag='1.0', *assets):
    """GitHub's release JSON, trimmed: each asset (name, size[, digest]), the digest as its JSON value."""
    rows = ','.join('{"url":"u","id":1,"name":"%s","label":"","uploader":{"login":"x","id":2},"content_type":"z","size":%s,%s'
                    '"browser_download_url":"https://h/%s"}' % (n, s, ''.join('"digest":%s,' % d for d in digest), n)
                    for n, s, *digest in assets)
    return ('{"url":"x","assets_url":"y","tag_name":"%s","name":"Release","assets":[%s],"body":"notes"}' % (tag, rows)).encode()


sha = host.tools_build.sha


def digest(data):
    return '"sha256:%s"' % sha(data)


def asset(fw, json, name=b'update.tar'):
    size, out = C.c_uint(0), block(fw, size=65)
    fn = fw.fn('netupdate_asset', C.c_int, C.c_void_p, C.c_char_p, C.POINTER(C.c_uint), C.c_void_p)
    return (size.value, C.string_at(out).decode()) if fn(block(fw, json), name, C.byref(size), out) else None


def test_the_tar_s_size_and_digest_by_its_name(fw):
    json = github('1.0', ('Q2-Pod-User-Guide.pdf', 9, digest(b'guide')), ('update.tar', 5, digest(b'tar')), ('z', 7, digest(b'z')))
    assert asset(fw, json) == (5, sha(b'tar'))
    assert asset(fw, json, b'z') == (7, sha(b'z')) and asset(fw, json, b'update') is None


def test_github_s_own_json_for_a_release(fw):
    assert asset(fw, RELEASE.read_bytes()) == (53964800, 'a58ac483393a733aa3070d5959d888f3eec918dc2daa8571c57585a066d82ac3')


@pytest.mark.parametrize('value', [
    'null', '""', '"sha256:"', '"sha512:%s"' % ('a' * 64), '"sha256:%s"' % ('a' * 63), '"sha256:%s"' % ('a' * 65),
    '"sha256:%s"' % ('A' * 64), '"sha256:%sg"' % ('a' * 63), '"SHA256:%s"' % ('a' * 64), '"%s"' % ('a' * 71), '7',
])
def test_a_digest_that_is_not_64_hex_of_sha256_is_none(fw, value):
    assert asset(fw, github('1.0', ('update.tar', 5, value))) is None


def test_an_asset_without_its_own_digest_or_size_never_takes_the_next_one_s(fw):
    """The first asset's keys end at its browser_download_url: what follows is another file's."""
    other = ('other.bin', 9, digest(b'other'))
    assert asset(fw, github('1.0', ('update.tar', 5), other)) is None
    assert asset(fw, github('1.0', ('update.tar', 5, 'null'), other)) is None
    assert asset(fw, github('1.0', ('update.tar', 5, digest(b'tar')), other).replace(b'"size":5,', b'')) is None


@pytest.mark.parametrize('json', [
    b'', b'{}', b'{"assets":[]}', github('1.0'), github('1.0', ('update.tar', 0, digest(b''))),
    github('1.0', ('update.tar', 'x', digest(b''))), github('1.0', ('Update.tar', 5, digest(b''))),
    github('1.0', ('update.tar.sig', 5, digest(b''))), b'{"name":"update.tar","size":5,"digest":%s}' % digest(b'').encode(),
    b'{"assets":[{"name":"update.tar","size":5,"digest":%s}]}' % digest(b'').encode(),  # cut before its last key
])
def test_a_release_without_the_tar_whole_is_none(fw, json):
    assert asset(fw, json) is None


def test_a_cut_or_hostile_release_is_none_or_the_same_answer(fw):
    whole = RELEASE.read_bytes()
    right = asset(fw, whole)
    for k in range(0, len(whole), 7):
        assert asset(fw, whole[:k]) in (None, right)
    for json in hostile(33, [whole[:3000], github('1.0', ('update.tar', 5, digest(b'tar')))], count=500):
        asset(fw, json.split(b'\0')[0])


SHA_CHUNK = 1 << 14


def sha256(fw, path=b'/mnt/mmc/x'):
    out, size = block(fw, size=65), C.c_uint(7)
    ok = fw.fn('netupdate_sha256', C.c_int, C.c_char_p, C.c_void_p, C.POINTER(C.c_uint))(path, out, C.byref(size))
    return ok, C.string_at(out).decode(), size.value


@pytest.mark.parametrize('n', [0, 1, 3, 55, 56, 57, 63, 64, 65, 119, 120, 128, SHA_CHUNK - 64, SHA_CHUNK - 9, SHA_CHUNK - 8, SHA_CHUNK - 1,
                               SHA_CHUNK, SHA_CHUNK + 1, 2 * SHA_CHUNK, 3 * SHA_CHUNK + 55, 100003])
def test_a_file_s_sha256_at_every_edge_of_its_padding(fw, n):
    data = random.Random(n).randbytes(n)
    Card(fw, {b'/mnt/mmc/x': data})
    assert sha256(fw) == (1, sha(data), n)


def test_the_known_answers(fw):
    Card(fw, {b'/mnt/mmc/x': b'abc', b'/mnt/mmc/y': b'abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq'})
    assert sha256(fw)[1] == 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'  # FIPS 180-4's examples
    assert sha256(fw, b'/mnt/mmc/y')[1] == '248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1'


def test_a_file_that_is_missing_or_fails_to_read_has_no_sha256(fw):
    Card(fw, {b'/mnt/mmc/x': b'abc'})
    assert sha256(fw, b'/mnt/mmc/none')[0] == 0
    fw.mock('fw_ferror', lambda *_: 1)
    assert sha256(fw)[0] == 0



class Card:
    """fopen, fread, fseek, ftell, fclose, __xstat, mkdir, rename, unlink, rmdir and system over a dict of files."""
    def __init__(self, fw, files=None, dirs=()):
        self.files, self.dirs, self.log, self.at, self.names = dict(files or {}), set(dirs), [], {}, {}
        self.written, self.system = {}, lambda cmd: 0
        def fopen(path, mode, *_):
            name, how = C.string_at(path), C.string_at(mode)
            if b'r' in how and name not in self.files:
                return 0
            f = len(self.names) + 1
            self.names[f], self.at[f] = name, 0
            if b'w' in how:
                self.written[name] = b''
            return f
        fread = lambda *a: card_fread(self, *a)
        def fseek(f, at, whence, *_):
            self.at[f] = len(self.files[self.names[f]]) if whence == 2 else at
        def fwrite(buf, size, n, f, *_):
            self.written[self.names[f]] += C.string_at(buf, size * n)
            return n
        def rename(a, b, *_):
            a, b = C.string_at(a), C.string_at(b)
            self.log.append(('rename', a, b))
            if a in self.written and a not in self.files:
                self.files[a] = self.written[a]
            self.files[b] = self.files.pop(a, b'')
        def unlink(p, *_):
            self.log.append(('unlink', C.string_at(p)))
            self.files.pop(C.string_at(p), None)
        def mkdir(p, mode, *_):
            self.log.append(('mkdir', C.string_at(p)))
        def rmdir(p, *_):
            name = C.string_at(p)
            self.log.append(('rmdir', name))
            if any(f.startswith(name + b'/') for f in self.files):
                return -1
            self.dirs.discard(name)
        def system(cmd, *_):
            self.log.append(('system', C.string_at(cmd)))
            return self.system(C.string_at(cmd))
        def stat(version, path, info, *_):
            name = C.string_at(path)
            if name not in self.files:
                return -1
            C.cast(info, C.POINTER(C.c_uint))[5] = 0o100644
        for stub, fn in (('fw_fopen', fopen), ('fw_fread', fread), ('fw_fseek', fseek), ('fw_fwrite', fwrite), ('fw_rename', rename),
                         ('fw_unlink', unlink), ('fw_mkdir', mkdir), ('fw_system', system), ('fw___xstat', stat)):
            fw.mock(stub, fn)
        fw.mock('fw_ftell', lambda f, *_: self.at[f])
        fw.mock('tk_str_start_with', lambda s, p, *_: C.string_at(s).startswith(C.string_at(p)))  # card_path's
        fw.mock('fw_access', lambda p, *_: 0 if C.string_at(p) in self.files else -1)

    def of(self, kind):
        return [e[1:] for e in self.log if e[0] == kind]



class Net:
    """libcurl: each transfer answered by the first of its URL's replies: (result, code, location[, body]), or a list
    of them, one a transfer and the last from then on. One carried on from a byte (RESUME_FROM) gets the body from
    there as a 206, unless the reply's fifth is 'whole': a server that ignores the range. A body goes
    through the transfer's own write callback in CHUNKS pieces, its progress callback told after each and during(k)
    run then, as a UI timer might: a short write ends it as curl's CURLE_WRITE_ERROR (23), a progress callback's
    non-zero as CURLE_ABORTED_BY_CALLBACK (42). only: the URLs' start whose transfers run during."""
    def __init__(self, fw, replies, during=None, only=b''):
        self.replies, self.urls, self.opts, self.during, self.only = replies, [], {}, during, only
        self.froms = []  # each transfer's RESUME_FROM, 0 without
        self.location = None
        def setopt(c, opt, value, *_):
            self.opts[opt] = value
        def perform(c, *_):
            url = C.string_at(self.opts[10002])
            self.urls.append(url)
            reply = next(v for k, v in self.replies.items() if url.startswith(k))
            if isinstance(reply, list):
                reply = reply.pop(0) if len(reply) > 1 else reply[0]
            self.result, self.code, location, *body = reply
            self.froms.append(self.opts.get(21, 0))
            if body and self.froms[-1] and body[1:] != ['whole']:
                body, self.code = [body[0][self.froms[-1]:]], 206 if self.code == 200 else self.code
            self.location = C.create_string_buffer(location) if location else None
            return self.transfer(body[0]) if body and 20011 in self.opts else self.result
        def info(c, what, out, *_):
            if what == 0x200002:
                C.cast(out, C.POINTER(C.c_long))[0] = self.code
            elif what == 0x10001f:
                C.cast(out, C.POINTER(C.c_void_p))[0] = C.addressof(self.location) if self.location else 0
        fw.mock('fw_curl_easy_init', lambda *_: self.opts.clear() or 1)
        fw.mock('fw_curl_easy_setopt', setopt)
        fw.mock('fw_curl_easy_perform', perform)
        fw.mock('fw_curl_easy_getinfo', info)

    def transfer(self, body):
        write = C.CFUNCTYPE(C.c_uint, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)(self.opts[20011])  # WRITEFUNCTION
        progress = C.CFUNCTYPE(C.c_int, C.c_void_p, *[C.c_longlong] * 4)(self.opts[20219]) if 20219 in self.opts else None
        step = max(1, -(-len(body) // CHUNKS))
        for k, at in enumerate(range(0, len(body), step)):
            piece = body[at:at + step]
            if write(C.create_string_buffer(piece, len(piece)), 1, len(piece), self.opts[10001]) != len(piece):
                return 23
            if progress and progress(self.opts[10057], len(body), at + len(piece), 0, 0):
                return 42
            if self.during and self.urls[-1].startswith(self.only):
                self.during(k)
        return self.result


CHUNKS = 4


LATEST = b'https://github.com/owner/repo/releases/latest'
API = b'https://api.github.com/repos/owner/repo/releases/tags/'
GET = b'https://github.com/owner/repo/releases/download/'
ASSET = GET + NEWER + b'/update.tar'
TAG_URL = b'https://github.com/owner/repo/releases/tag/'
TAR = b'/mnt/mmc/update.tar'
PART = TAR + b'.part'
NU_JSON = b'/tmp/q2-update.json'
BODY = bytes(range(256)) * 1024  # 256 KB: CHUNKS pieces of 64 KB, KB-exact so progress reads 25/50/75/100
RESERVE = 64 << 20


def tar_json(tar=BODY, tag=NEWER, size=None):
    """GitHub's record of a release: the guide, then update.tar with its size and digest."""
    return github(tag.decode(), ('Q2-Pod-User-Guide.pdf', 9, digest(b'guide')), ('update.tar', len(tar) if size is None else size, digest(tar)))


def replies(tar=BODY, tag=NEWER, latest=None, api=None, asset=None):
    """An update's three transfers: the redirect that names the tag, that tag's release and its update.tar."""
    return {GET + tag + b'/update.tar': asset or (0, 200, None, tar), API + tag: api or (0, 200, None, tar_json(tar, tag)),
            LATEST: latest or (0, 302, TAG_URL + tag)}


def slot(fw, files=None, free=1 << 30, mounted=True):
    """A Disk as the Q2's card slot: in (card_mounted reads /proc/mounts) unless not mounted, with free bytes on it."""
    card = Disk(fw, {**({b'/proc/mounts': b'/dev/mmcblk0p1 /mnt/mmc vfat rw 0 0\n'} if mounted else {}), **(files or {})})
    def statfs(path, buf, *_):
        words = C.cast(buf, C.POINTER(C.c_uint))
        words[1], words[7] = 4096, free // 4096
    fw.mock('fw_statfs', statfs)
    return card


def update(fw, card=None, during=None, only=GET, **kind):
    net = Net(fw, replies(**kind), during=during, only=only)
    card = card or slot(fw)
    nu = fw.var('netupdate__nu', Nu)
    fw.fn('netupdate__worker', C.c_void_p, C.c_void_p)(None)
    return nu.state, net, card


def test_a_newer_tag_is_checked_against_its_release_and_renamed_once_whole(fw):
    state, net, card = update(fw, card=slot(fw, {TAR: b'old'}))
    assert state == NU_DONE and net.urls == [LATEST, API + NEWER, ASSET]
    assert card.of('rename') == [(PART, TAR)] and card.files[TAR] == BODY and NU_JSON not in card.files


@pytest.mark.parametrize('tag', [TAG, OLDER])
def test_nothing_older_or_equal_is_ever_flashed(fw, tag):
    state, net, _ = update(fw, tag=tag)
    assert state == NU_LATEST and net.urls == [LATEST]


@pytest.mark.parametrize('code,location', [(200, None), (302, b'https://github.com/owner/repo/releases'), (302, b''), (404, None)])
def test_no_tag_is_no_network(fw, code, location):
    assert update(fw, latest=(0, code, location))[0] == NU_NET


def test_a_long_redirect_is_held_to_the_tag_buffer(fw):
    state, net, _ = update(fw, tag=b'9' * 63, latest=(0, 302, TAG_URL + b'9' * 201))
    assert state == NU_DONE and net.urls[1:] == [API + b'9' * 63, GET + b'9' * 63 + b'/update.tar']


@pytest.mark.refusal('update:hash')
def test_one_wrong_byte_is_never_named_update_tar(fw):
    """The tar as the card gives it back isn't the one the release's digest names: it goes, and the old one stays."""
    wrong = BODY[:1000] + b'\xff' + BODY[1001:]
    state, _, card = update(fw, card=slot(fw, {TAR: b'old'}), asset=(0, 200, None, wrong))
    assert state == NU_BAD and card.written[PART] == wrong
    assert card.files[TAR] == b'old' and PART not in card.files and not card.of('rename')


@pytest.mark.parametrize('size', [len(BODY) - 1, len(BODY) + 1])
@pytest.mark.refusal('update:changed')
def test_a_tar_of_another_size_than_the_release_says_is_bad(fw, size):
    state, _, card = update(fw, api=(0, 200, None, tar_json(size=size)))
    assert state == NU_BAD and TAR not in card.files and PART not in card.files


@pytest.mark.parametrize('json', [
    github(NEWER.decode()), github(NEWER.decode(), ('update.tar', len(BODY))), github(NEWER.decode(), ('update.tar', len(BODY), 'null')),
    github(NEWER.decode(), ('update.zip', len(BODY), digest(BODY))), b'{}',
])
def test_a_release_that_doesnt_say_what_its_tar_is_downloads_nothing(fw, json):
    state, net, card = update(fw, api=(0, 200, None, json))
    assert state == NU_MISSING and net.urls == [LATEST, API + NEWER] and PART not in card.written


@pytest.mark.parametrize('reply,state', [
    ((0, 403, None, b'{}'), NU_BUSY), ((0, 429, None, b'{}'), NU_BUSY), ((0, 404, None, b'{}'), NU_MISSING),
    ((0, 500, None, b'{}'), NU_NET), ((7, 0, None), NU_NET),
])
def test_githubs_refusals_of_the_release(fw, reply, state):
    got, net, card = update(fw, api=reply)
    assert got == state and net.urls == [LATEST, API + NEWER] and PART not in card.written
    assert card.of('unlink') == [(NU_JSON,)]  # its own temp file, not the App Store's


def test_no_card_downloads_nothing(fw):
    state, net, card = update(fw, card=slot(fw, mounted=False))
    assert state == NU_CARD and net.urls == [LATEST, API + NEWER] and PART not in card.written


def test_room_for_the_tar_and_its_unpacking_or_nothing_is_downloaded(fw):
    need = 2 * len(BODY) + RESERVE
    state, net, card = update(fw, card=slot(fw, free=need - 4096))
    assert state == NU_SPACE and fw.var('netupdate__nu', Nu).need == 1
    assert net.urls == [LATEST, API + NEWER] and PART not in card.written
    assert update(fw, card=slot(fw, free=need))[0] == NU_DONE


def test_a_resumed_press_needs_room_for_the_rest_only(fw):
    """The part's bytes are already out of the card's free room: asking 2 x size again refused a press on cards the first one fit."""
    have = 16 * 4096
    need = 2 * len(BODY) - have + RESERVE
    state, net, _ = update(fw, card=slot(fw, {PART: BODY[:have]}, free=need - 4096))
    assert state == NU_SPACE and fw.var('netupdate__nu', Nu).need == 1 and net.urls == [LATEST, API + NEWER]
    card = slot(fw, {PART: BODY[:have]}, free=need)
    assert update(fw, card=card)[0] == NU_DONE and card.files[TAR] == BODY
    # a part that isn't this release's (longer than the tar) counts for nothing
    assert update(fw, card=slot(fw, {PART: BODY + b'x'}, free=need))[0] == NU_SPACE


HALF = len(BODY) // 2


def test_a_part_left_on_the_card_is_carried_on_from(fw):
    """What a lost connection, a power cut or leaving the page left: only the rest is asked for."""
    card = slot(fw, {TAR: b'old', PART: BODY[:70000]})
    state, net, _ = update(fw, card=card)
    assert state == NU_DONE and net.urls == [LATEST, API + NEWER, ASSET] and net.froms == [0, 0, 70000]
    assert card.files[TAR] == BODY and PART not in card.files


def test_a_part_already_whole_is_only_read_back(fw):
    card = slot(fw, {PART: BODY})
    state, net, _ = update(fw, card=card)
    assert state == NU_DONE and net.urls == [LATEST, API + NEWER] and card.files[TAR] == BODY


def test_a_part_longer_than_the_release_is_started_again(fw):
    card = slot(fw, {PART: BODY + b'more'})
    state, net, _ = update(fw, card=card)
    assert state == NU_DONE and net.froms == [0, 0, 0] and card.files[TAR] == BODY


def test_a_part_of_another_release_is_found_damaged_and_the_next_press_starts_again(fw):
    card = slot(fw, {TAR: b'old', PART: b'x' * 70000})
    state, net, _ = update(fw, card=card)
    assert state == NU_BAD and net.froms[-1] == 70000 and card.files[TAR] == b'old' and PART not in card.files
    state, net, _ = update(fw, card=card)
    assert state == NU_DONE and net.froms[-1] == 0 and card.files[TAR] == BODY


def test_a_connection_lost_twice_is_carried_on_each_time(fw):
    slept = []
    fw.mock('fw_usleep', lambda us, *_: slept.append(us))
    asset = [(18, 200, None, BODY[:50000]), (28, 200, None, BODY[:120000]), (0, 200, None, BODY)]
    state, net, card = update(fw, asset=asset)
    assert state == NU_DONE and net.urls[2:] == [ASSET] * 3 and net.froms[2:] == [0, 50000, 120000]
    assert card.files[TAR] == BODY and sum(slept) == 2 * 5_000_000  # 5 s before each new try
    assert [e for e in card.log if e[0] == 'fsync'][:2] == [('fsync', PART)] * 2  # a part cut short is on the card too


def test_tries_that_add_nothing_end_the_press_and_keep_the_part(fw):
    card = slot(fw, {TAR: b'old'})
    state, net, _ = update(fw, card=card, asset=[(18, 200, None, BODY[:50000]), (7, 0, None)])
    assert state == NU_NET and net.urls[2:] == [ASSET] * 4  # the first added bytes, so three more
    assert card.files[PART] == BODY[:50000] and card.files[TAR] == b'old' and not card.of('rename')


def test_an_http_error_on_a_resumed_try_keeps_the_part(fw):
    """curl's 22 (FAILONERROR) writes no body: the part is carried on from after the pause."""
    asset = [(18, 200, None, BODY[:50000]), (22, 503, None), (0, 200, None, BODY)]
    state, net, card = update(fw, asset=asset)
    assert state == NU_DONE and net.froms[2:] == [0, 50000, 50000] and card.files[TAR] == BODY
    assert (PART,) not in card.of('unlink')


@pytest.mark.parametrize('ignored', [(33, 200, None), (0, 200, None, BODY, 'whole'), (0, 416, None, b'')])
def test_a_reply_that_isnt_the_range_asked_for_starts_the_part_again(fw, ignored):
    """curl's own refusal (CURLE_RANGE_ERROR), or a reply that came without it and isn't a 206."""
    state, net, card = update(fw, asset=[(18, 200, None, BODY[:50000]), ignored, (0, 200, None, BODY)])
    assert state == NU_DONE and net.froms[2:] == [0, 50000, 0] and card.files[TAR] == BODY
    assert (PART,) in card.of('unlink')


@pytest.mark.parametrize('cancel, kept', [(1, False), (2, True)])
def test_a_cancel_between_tries_ends_the_wait(fw, cancel, kept):
    """A press's cancel deletes the part; leaving the page keeps it."""
    nu = fw.var('netupdate__nu', Nu)
    slept = []
    fw.mock('fw_usleep', lambda us, *_: slept.append(us) or setattr(nu, 'cancel', cancel))
    state, net, card = update(fw, asset=(18, 200, None, BODY[:50000]))
    assert state == NU_CANCELLED and len(slept) == 1 and net.urls[2:] == [ASSET]
    assert (PART in card.files) == kept


def test_a_missing_asset_leaves_no_part(fw):
    state, _, card = update(fw, asset=(0, 404, None))
    assert state == NU_MISSING and card.of('unlink') == [(NU_JSON,), (PART,)] and not card.of('rename')


def test_a_failed_transfer_says_network_a_write_error_card(fw):
    assert update(fw, asset=(28, 0, None))[0] == NU_NET
    fw.mock('fw_ferror', lambda *_: 1)
    assert update(fw, asset=(23, 0, None))[0] == NU_CARD


def test_a_card_that_cant_open_the_part(fw):
    card = slot(fw)
    fw.mock('fw_fopen', lambda path, mode, *_: 0 if C.string_at(path) == PART else card.fopen(path, mode))
    state, net, _ = update(fw, card=card)
    assert state == NU_CARD and net.urls == [LATEST, API + NEWER]


def test_a_cancel_during_the_check_downloads_nothing(fw):
    fw.var('netupdate__nu', Nu).cancel = 1
    state, net, _ = update(fw)
    assert state == NU_CANCELLED and net.urls == [LATEST]


def test_a_cancel_while_the_release_is_read_downloads_nothing(fw):
    nu = fw.var('netupdate__nu', Nu)
    state, net, card = update(fw, during=lambda k: setattr(nu, 'cancel', 1), only=API)
    assert state == NU_CANCELLED and net.urls == [LATEST, API + NEWER] and PART not in card.written


def test_a_cancel_while_the_card_takes_the_last_bytes_is_a_cancel(fw):
    """The press lands during the fsync of the whole part, seconds on a slow card with the label at 100%: the part
    goes and the old tar stays, as for any cancel, and the word is Download cancelled."""
    card = slot(fw, {TAR: b'old'})
    nu = fw.var('netupdate__nu', Nu)
    fw.mock('fw_fsync', lambda fd, *_: setattr(nu, 'cancel', 1) or 0)
    state, _, card = update(fw, card=card)
    assert state == NU_CANCELLED and card.files[TAR] == b'old' and PART not in card.files and not card.of('rename')


def read_back(fw, card, then):
    """then() run as the part is opened to be read back (not to be sized, before a try); what it returned, each time."""
    seen, nu = [], fw.var('netupdate__nu', Nu)
    def fopen(path, mode, *_):
        if C.string_at(path) == PART and b'r' in C.string_at(mode) and nu.stage == 2:
            seen.append(then())
        return card.fopen(path, mode)
    fw.mock('fw_fopen', fopen)
    return seen


def test_a_cancel_while_the_part_is_read_back_is_a_cancel(fw):
    card = slot(fw, {TAR: b'old'})
    nu = fw.var('netupdate__nu', Nu)
    seen = read_back(fw, card, lambda: setattr(nu, 'cancel', 1) or nu.stage)
    state, _, card = update(fw, card=card)
    assert state == NU_CANCELLED and seen == [2]
    assert card.files[TAR] == b'old' and PART not in card.files and not card.of('rename')


def test_a_part_the_card_cant_give_back_is_a_card_error(fw):
    card = slot(fw, {TAR: b'old'})
    fw.mock('fw_fopen', lambda path, mode, *_: 0 if C.string_at(path) == PART and b'r' in C.string_at(mode) else card.fopen(path, mode))
    state, _, _ = update(fw, card=card)
    assert state == NU_CARD and card.files[TAR] == b'old' and PART not in card.files and not card.of('rename')


def fetch(fw, url=b'https://x', tag_size=64, file=None, start=0):
    tag, code = block(fw, size=tag_size), C.c_long(0)
    xfer = (C.c_int * 2)()
    fn = fw.fn('netupdate__fetch_on', C.c_int, C.c_void_p, C.c_char_p, C.c_void_p, C.c_void_p, C.c_uint, C.POINTER(C.c_long), C.c_void_p, C.c_long)
    err = fn(None, url, file, tag if not file else None, tag_size, C.byref(code), xfer, start)
    return err, C.string_at(tag), code.value


def test_a_header_fetch_sends_no_body_and_keeps_the_tag(fw):
    net = Net(fw, {b'https': (0, 302, b'https://g/releases/tag/1.2.3')})
    assert fetch(fw) == (0, b'1.2.3', 302)
    assert net.opts[44] == 1 and 52 not in net.opts  # NOBODY, no FOLLOWLOCATION
    assert (net.opts[78], net.opts[13]) == (15, 30)  # CONNECTTIMEOUT, TIMEOUT


def test_a_download_follows_redirects_to_its_file_and_verifies(fw):
    net = Net(fw, {b'https': (0, 200, None)})
    assert fetch(fw, file=7)[0] == 0
    assert net.opts[52] == 1 and net.opts[10001] == 7 and net.opts[64] == 1 and net.opts[81] == 2
    assert net.opts[78] == 15 and 13 not in net.opts  # no TIMEOUT: an update.tar takes as long as it takes


def test_a_download_carried_on_asks_from_its_byte_and_a_new_one_asks_for_no_range(fw):
    net = Net(fw, {b'https': (0, 206, None)})
    assert fetch(fw, file=7, start=70000) == (0, b'', 206) and net.opts[21] == 70000  # RESUME_FROM
    assert fetch(fw, file=7)[0] == 0 and 21 not in net.opts


def test_a_resumed_transfer_fails_on_an_http_error_and_a_new_one_does_not(fw):
    net = Net(fw, {b'https': (0, 206, None)})
    fetch(fw, file=7, start=70000)
    assert net.opts[45] == 1  # FAILONERROR: a 403/429/5xx is curl's 22, not an error page in the part
    fetch(fw, file=7)
    assert 45 not in net.opts  # a first try's 404 must stay "No update for this build"


def test_a_failed_transfer_is_curl_s_own_code(fw):
    Net(fw, {b'https': (33, 0, None)})
    assert fetch(fw, file=7, start=5)[0] == 33  # CURLE_RANGE_ERROR, which update() tells from a lost connection


def test_no_curl_handle_is_an_error(fw):
    assert fetch(fw)[0] == 1


def test_a_redirect_with_no_location_clears_the_tag(fw):
    Net(fw, {b'https': (0, 302, None)})
    assert fetch(fw)[:2] == (0, b'')


class Hung:
    """libcurl when no answer comes: a transfer whose URL starts with one of hang's takes its 30 s, its progress
    callback (when on) called once a second, as curl calls it whether connecting or waiting for the reply, until that
    answers non-zero (CURLE_ABORTED_BY_CALLBACK, 42) or the time is up (CURLE_OPERATION_TIMEDOUT, 28); any other URL
    fails at once (CURLE_COULDNT_CONNECT, 7). press(k) runs before second k, as a press on the UI thread lands then.
    calls: the seconds the callback was asked; urls: each transfer's."""
    def __init__(self, fw, hang=(b'https://',), press=None):
        self.opts, self.calls, self.urls, self.hang, self.press = {}, [], [], hang, press
        def setopt(c, opt, value, *_):
            self.opts[opt] = value
        def perform(c, *_):
            url = C.string_at(self.opts[10002])
            self.urls.append(url)
            if not url.startswith(self.hang):
                return 7
            on = self.opts.get(43, 1) == 0 and 20219 in self.opts  # NOPROGRESS off, XFERINFOFUNCTION
            progress = C.CFUNCTYPE(C.c_int, C.c_void_p, *[C.c_longlong] * 4)(self.opts[20219]) if on else None
            for k in range(30):
                if self.press:
                    self.press(k)
                if progress:
                    self.calls.append(k)
                    if progress(self.opts.get(10057), 0, 0, 0, 0):
                        return 42
            return 28
        fw.mock('fw_curl_easy_init', lambda *_: self.opts.clear() or 1)
        fw.mock('fw_curl_easy_setopt', setopt)
        fw.mock('fw_curl_easy_perform', perform)


def head(fw, xfer):
    fn = fw.fn('netupdate__fetch_on', C.c_int, C.c_void_p, C.c_char_p, C.c_void_p, C.c_void_p, C.c_uint, C.POINTER(C.c_long), C.c_void_p, C.c_long)
    return fn(None, b'https://x', None, block(fw, size=64), 64, C.byref(C.c_long(0)), xfer, 0)


def test_a_cancel_ends_a_header_request_that_hangs_at_once(fw):
    """A header-only request given a cancel to read (Network Update's first, a check's) reads it at curl's progress
    calls, as a download does: a press ends one that gets no answer at the next call, not at its 30 s timeout."""
    xfer = (C.c_int * 2)()
    hung = Hung(fw, press=lambda k: k == 2 and xfer.__setitem__(0, 1))
    assert head(fw, xfer) == 42  # CURLE_ABORTED_BY_CALLBACK
    assert hung.calls == [0, 1, 2] and hung.opts[44] == 1  # still headers only
    assert (hung.opts[78], hung.opts[13]) == (15, 30)  # and still its own timeouts


def test_a_header_request_with_no_cancel_to_read_has_no_progress_callback(fw):
    """Home's daily check (nc_worker) gives none, so curl is never handed a null for the callback to write to."""
    hung = Hung(fw)
    assert head(fw, None) == 28 and not hung.calls
    assert 20219 not in hung.opts and 10057 not in hung.opts


@pytest.mark.parametrize('cancel', [1, 2])  # the row pressed again; System Update left
def test_a_cancel_while_network_updates_first_request_hangs_ends_it_at_once(fw, cancel):
    """The cancel ends the request in flight and the press reads Download cancelled, not Can't reach GitHub; the
    part on the card stays, as after any cancel before the download, for the next press to carry on from."""
    nu = fw.var('netupdate__nu', Nu)
    card = slot(fw, {PART: BODY[:1000]})
    hung = Hung(fw, press=lambda k: k == 3 and setattr(nu, 'cancel', cancel))
    fw.fn('netupdate__worker', C.c_void_p, C.c_void_p)(None)
    assert nu.state == NU_CANCELLED and hung.calls == [0, 1, 2, 3] and hung.urls == [LATEST]
    assert card.files[PART] == BODY[:1000]



def room(fw, bytes_, blocks, size=4096, ok=0):
    def statfs(path, buf, *_):
        words = C.cast(buf, C.POINTER(C.c_uint))
        words[1], words[7] = size, blocks
        return ok
    fw.mock('fw_statfs', statfs)
    need = C.c_uint(0)
    return fw.fn('netupdate__room', C.c_int, C.c_ulonglong, C.POINTER(C.c_uint))(bytes_, C.byref(need)), need.value


def test_room_for_the_bytes_and_the_reserve(fw):
    assert room(fw, 4096, (RESERVE + 4096) // 4096)[0] == SH_OK


def test_one_block_short_says_how_many_mb(fw):
    assert room(fw, 8192, (RESERVE + 4096) // 4096) == (SH_SPACE, 1)
    assert room(fw, 100 << 20, 0) == (SH_SPACE, 164)


def test_a_huge_card_doesnt_overflow(fw):
    assert room(fw, 1 << 30, 1 << 31, 32768)[0] == SH_OK


def test_no_statfs_is_a_card_error(fw):
    assert room(fw, 1, 1 << 20, ok=-1)[0] == SH_CARD


def test_more_than_4gb_is_asked_for_whole(fw):
    assert room(fw, 5 << 30, (4 << 30) // 4096) == (SH_SPACE, 1024 + 64)


# End to end: a press to the toast, the card's files after.

EVT_CLICK, EVT_DESTROY = O['EVT_CLICK'], O['EVT_DESTROY']
RET_REPEAT = 8
SOURCES = b'/mnt/mmc/.q2/sources.list'
MOUNTS = b'/proc/mounts'


class Disk(Card):
    """Card, with what a whole job needs: a file written whole at its fclose, folders that open (the card's root, for
    its fsync) and list (addon.c's scan), each fsync logged by its file's name, and busybox's commands run on the
    files: unzip's listing and unpacking of the downloaded zip (fnmatch without FNM_PATHNAME, as busybox's), find
    and rm -rf. The rest (kill, sync) is only logged."""
    def __init__(self, fw, files=None):
        super().__init__(fw, files)
        self.writing, self.listing, self.unpack_fails = set(), {}, 0
        self.system = self.shell
        fw.mock('fw_fopen', self.fopen)
        fw.mock('fw_fclose', self.fclose)
        fw.mock('fw_fileno', lambda f, *_: f + 100)
        fw.mock('fw_fsync', lambda fd, *_: self.log.append(('fsync', self.names[fd - 100])))
        fw.mock('fw_opendir', self.opendir)
        fw.mock('fw_readdir', self.readdir)

    def folder(self, name):
        return any(f.startswith(name + b'/') for f in self.files)

    def fopen(self, path, mode, *_):
        name, how = C.string_at(path), C.string_at(mode)
        if b'r' in how and name not in self.files and not self.folder(name):
            return 0
        f = len(self.names) + 1
        self.names[f], self.at[f] = name, 0
        if b'w' in how or b'a' in how:
            self.written[name] = b'' if b'w' in how else self.files.get(name, b'')
            self.writing.add(f)
        return f

    def fclose(self, f, *_):
        if f in self.writing:
            self.writing.discard(f)
            self.files[self.names[f]] = self.written[self.names[f]]
        return 0

    def opendir(self, path, *_):
        base = C.string_at(path) + b'/'
        names = sorted({f[len(base):].split(b'/')[0] for f in self.files if f.startswith(base)})
        self.listing[len(self.listing) + 0x3000] = iter([(n, 4 if self.folder(base + n) else 8) for n in names])
        return len(self.listing) + 0x2fff

    def readdir(self, d, *_):
        for name, kind in self.listing[d]:
            self.entry = Dirent(0, 0, 0, kind, name)
            return C.addressof(self.entry)
        return 0

    def shell(self, cmd):
        line = cmd.decode()
        if line.startswith('busybox unzip '):
            return self.unzip(shlex.split(line[len('busybox unzip '):]))
        found = re.fullmatch(r'cd (\S+) && find (\S+) -type f > (\S+)', line)
        if found:
            top, folder, out = (g.encode() for g in found.groups())
            names = sorted(f[len(top) + 1:] for f in self.files if f.startswith(top + b'/' + folder + b'/'))
            self.files[out] = b''.join(n + b'\n' for n in names)
        elif line.startswith('rm -rf '):
            for path in shlex.split(line[len('rm -rf '):]):
                for f in [f for f in self.files if f == path.encode() or f.startswith(path.encode() + b'/')]:
                    del self.files[f]
        return 0

    def unzip(self, args):
        out = args[args.index('>') + 1].encode() if '>' in args else None
        args = args[:args.index('>')] if out else args
        part = next(a for a in args if a.endswith('.part'))
        patterns = args[args.index(part) + 1:]
        want, skip = patterns[:patterns.index('-x')], patterns[patterns.index('-x') + 1:]
        with zipfile.ZipFile(io.BytesIO(self.files[part.encode()])) as z:
            entries = [e for e in z.infolist() if any(fnmatch.fnmatchcase(e.filename, p) for p in want)
                       and not any(fnmatch.fnmatchcase(e.filename, p) for p in skip)]
            if '-l' in args:
                self.files[out] = b''.join(f'{e.file_size:9d}  01-01-2026 00:00   {e.filename}\n'.encode() for e in entries)
                return 0
            folder = args[args.index('-d') + 1]
            for e in entries:
                self.files[f'{folder}/{e.filename}'.encode()] = z.read(e)
        return self.unpack_fails

    def moves(self, into):
        return [e[2] for e in self.log if e[0] == 'rename' and e[2].startswith(into)]

    def commands(self):
        return [e[1] for e in self.log if e[0] == 'system']


class UpdateRow:
    """System Update's page as stock lays it out (stand-in handles), hooked by ringnav_fwupdate: its second row's button
    and label, what they show, the toasts, the wait timer, the worker and stock's card update."""
    VIEW, ROW, BUTTON, LABEL = 0x7100, 0x7200, 0x7300, 0x7400

    def __init__(self, fw, wifi=1, children=2, thread=0, win=0x7000, battery=80, cable=0):
        self.fw, self.wifi, self.flashed = fw, wifi, 0
        fw.var('fw_ctx_g_power_capacity', C.c_int).value, fw.var('g_usbdet_value', C.c_ubyte).value = battery, cable
        self.names, self.text, self.tr, self.handlers, self.toasts, self.timers, self.workers = {}, {}, {}, [], [], [], []
        tree = {(self.VIEW, 1): self.ROW, (self.ROW, 0): self.BUTTON, (self.BUTTON, 0): self.LABEL}
        fw.mock('stock_fwupdate_trampoline', lambda *_: 7)
        fw.mock('widget_lookup', lambda w, name, *_: self.VIEW if C.string_at(name) == b'scroll_view_fwupdate' else 0)
        fw.mock('widget_count_children', lambda w, *_: children if w == self.VIEW else 0)
        fw.mock('widget_get_child', lambda w, i, *_: tree.get((w, i), 0))
        fw.mock('widget_set_name', lambda w, s, *_: self.names.__setitem__(w, C.string_at(s)))
        fw.mock('widget_on', lambda w, evt, fn, ctx, *_: self.handlers.append((w, evt, fn, ctx)))
        fw.mock('widget_set_text_utf8', lambda w, s, *_: self.text.__setitem__(w, C.string_at(s).decode()))
        fw.mock('widget_set_tr_text', lambda w, s, *_: self.tr.__setitem__(w, C.string_at(s).decode()))
        fw.mock('navigator_to_with_context', lambda path, info, *_: self.toasts.append(C.string_at(info + 8).decode()))
        fw.mock('get_wifisignal', lambda *_: self.wifi)
        fw.mock('timer_add', lambda fn, ctx, ms, *_: self.timers.append(fn) or len(self.timers))
        fw.mock('fw_pthread_create', lambda t, a, fn, arg, *_: thread or self.workers.append(fn) or 0)
        fw.mock('fwupdate_tf', lambda *_: setattr(self, 'flashed', self.flashed + 1))
        self.nu = fw.var('netupdate__nu', Nu)
        self.result = fw.fn('ringnav_fwupdate', C.c_int, C.c_void_p, C.c_void_p)(win, 0x7001)

    def on(self, w, event):
        return [lambda f=fn, c=ctx: C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p)(f)(c, None)
                for ww, evt, fn, ctx in self.handlers if ww == w and evt == event]

    def press(self):
        click, = self.on(self.BUTTON, EVT_CLICK)
        assert click() == 0

    def leave(self):
        gone, = self.on(self.LABEL, EVT_DESTROY)
        gone()

    def wait(self):
        """wait_done, as its timer runs it."""
        return C.CFUNCTYPE(C.c_int, C.c_void_p)(self.timers[-1])(None)

    def run(self):
        assert C.CFUNCTYPE(C.c_void_p, C.c_void_p)(self.workers.pop())(None) is None

    def label(self):
        return self.text.get(self.LABEL)


def test_system_update_s_second_row_becomes_the_online_update(fw):
    row = UpdateRow(fw)
    assert row.result == 7 and row.names == {row.BUTTON: b'2'}  # a name stock's own click ignores
    assert len(row.on(row.BUTTON, EVT_CLICK)) == 1 and len(row.on(row.LABEL, EVT_DESTROY)) == 1 and row.nu.label == row.LABEL
    assert row.label() is None and not row.workers


@pytest.mark.parametrize('children, win', [(1, 0x7000), (3, 0x7000), (2, 0)])
def test_a_page_laid_out_otherwise_stays_stock_s(fw, children, win):
    row = UpdateRow(fw, children=children, win=win)
    assert row.result == 7 and row.names == {} and row.handlers == [] and not row.nu.label


def test_a_press_downloads_a_newer_release_and_hands_it_to_stock_s_card_update(fw):
    card = slot(fw, {TAR: b'old'})
    row = UpdateRow(fw)
    row.press()
    assert row.nu.state == NU_RUNNING and row.label() == 'Checking…' and row.wait() == RET_REPEAT
    seen = []
    Net(fw, replies(), during=lambda k: seen.append((row.wait(), row.label())), only=GET)
    checked = read_back(fw, card, lambda: (row.wait(), row.label()))
    row.run()
    assert seen == [(RET_REPEAT, f'Downloading {p}%') for p in (25, 50, 75, 100)]
    assert checked == [(RET_REPEAT, 'Verifying…')]
    assert {args[:3] for _, args in fw.calls('reset_poweroptions_timer')} == {(1, 1, 0)}  # standby held, not the screen
    assert card.files[TAR] == BODY and PART not in card.files
    # the part on the card before it replaces the old tar, then the tar and directory entry before stock flashes it
    assert [e for e in card.log if e[0] in ('rename', 'fsync')] == [('fsync', PART), ('rename', PART, TAR), ('fsync', TAR), ('fsync', b'/mnt/mmc')]
    assert row.wait() == 0 and row.flashed == 1 and row.toasts == [] and row.tr == {row.LABEL: 'update_online'}
    assert row.nu.state == NU_IDLE


def test_the_release_is_read_under_checking_not_a_percentage(fw):
    slot(fw)
    row = UpdateRow(fw)
    row.press()
    seen = []
    Net(fw, replies(api=(0, 200, None, tar_json() + b' ' * 4096)), during=lambda k: seen.append(row.wait() and row.label()), only=API)
    row.run()
    assert seen == ['Checking…'] * CHUNKS and row.nu.percent == 100  # the tar's, the release's own dropped


def test_a_second_press_cancels_mid_download_and_keeps_the_old_tar(fw):
    card = slot(fw, {TAR: b'old'})
    row = UpdateRow(fw)
    row.press()
    seen = []

    def during(k):
        if k == 1:
            row.press()
            seen.append((row.wait(), row.label()))  # the timer says so too, not the percentage
    Net(fw, replies(), during=during, only=GET)
    row.run()
    assert seen == [(RET_REPEAT, 'Cancelling…')] and len(card.written[PART]) < len(BODY)  # ended at the next progress call
    assert row.wait() == 0 and row.toasts == ['Download cancelled'] and not row.flashed
    assert card.files[TAR] == b'old' and PART not in card.files


def test_leaving_the_page_mid_download_cancels_it_and_keeps_the_part(fw):
    card = slot(fw, {TAR: b'old'})
    row = UpdateRow(fw)
    row.press()
    Net(fw, replies(), during=lambda k: k == 1 and row.leave(), only=GET)
    row.run()
    assert row.wait() == 0 and row.toasts == ['Download cancelled'] and row.tr == {} and not row.flashed
    assert card.files[TAR] == b'old' and card.files[PART] == BODY[:3 * len(BODY) // CHUNKS]  # ended at the next progress call


def test_a_press_carries_on_from_the_part_and_says_how_far_the_whole_is(fw):
    card = slot(fw, {TAR: b'old', PART: BODY[:HALF]})
    row = UpdateRow(fw)
    row.press()
    seen = []
    net = Net(fw, replies(), during=lambda k: seen.append(row.wait() and row.label()), only=GET)
    row.run()
    base = (HALF >> 10) * 100 // ((len(BODY) >> 10) + 1)  # the half it began with
    assert net.froms[-1] == HALF and seen == [f'Downloading {base + p * (100 - base) // 100}%' for p in (25, 50, 75, 100)]
    assert 48 <= base <= 50 and row.wait() == 0 and row.flashed == 1 and card.files[TAR] == BODY


def test_the_row_says_how_far_it_was_and_then_that_it_is_reconnecting(fw):
    card = slot(fw, {PART: BODY[:HALF]})
    row = UpdateRow(fw)
    row.press()
    seen = []
    fw.mock('fw_usleep', lambda us, *_: seen.append(row.wait() and row.label()))
    Net(fw, replies(asset=[(7, 0, None), (0, 200, None, BODY)]))
    row.run()
    assert set(seen) == {'Reconnecting…'} and len(seen) == 50 and card.files[TAR] == BODY


@pytest.mark.parametrize('how', ['press', 'leave'])
def test_a_cancel_after_the_last_byte_still_keeps_the_old_tar(fw, how):
    card = slot(fw, {TAR: b'old'})
    row = UpdateRow(fw)
    row.press()
    Net(fw, replies(), during=lambda k: k == CHUNKS - 1 and getattr(row, how)(), only=GET)
    row.run()
    assert card.written[PART] == BODY  # no progress call left to end it: the transfer itself came whole
    assert row.wait() == 0 and row.toasts == ['Download cancelled'] and not row.flashed
    assert card.files[TAR] == b'old' and not card.of('rename')
    assert card.files.get(PART) == (BODY if how == 'leave' else None)  # left: there for the next press


def test_a_part_the_card_can_t_sync_never_replaces_the_tar(fw):
    card = slot(fw, {TAR: b'old'})
    fw.mock('fw_fsync', lambda fd, *_: -1 if card.names[fd - 100] == PART else 0)
    row = UpdateRow(fw)
    row.press()
    Net(fw, replies())
    row.run()
    assert row.wait() == 0 and row.toasts == ["Can't write to the card"] and not row.flashed
    assert card.files[TAR] == b'old' and PART not in card.files and not card.of('rename')


def test_a_download_finished_off_the_page_waits_for_the_card_update(fw):
    card = slot(fw)
    row = UpdateRow(fw)
    row.press()
    Net(fw, replies())
    row.run()
    row.leave()
    assert row.wait() == 0 and row.toasts == ['Update downloaded: use TF card update'] and not row.flashed
    assert card.files[TAR] == BODY


@pytest.mark.parametrize('answers, said', [
    ({LATEST: (0, 302, TAG_URL + TAG)}, 'Latest firmware installed'),
    ({LATEST: (6, 0, None)}, "Can't reach GitHub"),  # CURLE_COULDNT_RESOLVE_HOST
    ({LATEST: (0, 200, None)}, "Can't reach GitHub"),  # no redirect
    (replies(api=(0, 403, None, b'{}')), 'GitHub is busy, try later'),  # its API's hourly limit
    (replies(api=(0, 200, None, github(NEWER.decode(), ('update.tar', len(BODY))))), 'No update for this build'),  # no digest
    (replies(asset=(0, 404, None, b'Not Found')), 'No update for this build'),
    (replies(asset=(28, 0, None)), "Can't reach GitHub"),  # timed out, each try
    (replies(asset=(0, 200, None, BODY[:-1] + b'!')), 'The download was damaged, try again'),
])
def test_each_ending_says_why_and_keeps_the_old_tar(fw, answers, said):
    card = slot(fw, {TAR: b'old'})
    row = UpdateRow(fw)
    row.press()
    Net(fw, answers)
    row.run()
    assert row.wait() == 0 and row.toasts == [said] and not row.flashed and row.tr == {row.LABEL: 'update_online'}
    assert card.files[TAR] == b'old' and not card.files.get(PART)


def test_a_card_without_the_room_says_how_much_more(fw):
    card = slot(fw, {TAR: b'old'}, free=RESERVE)
    row = UpdateRow(fw)
    row.press()
    net = Net(fw, replies())
    row.run()
    assert row.wait() == 0 and row.toasts == ['Needs 1 MB more space'] and ASSET not in net.urls  # 2 x 256 KB short
    assert card.files[TAR] == b'old' and PART not in card.written


def test_a_full_card_fails_the_write_and_says_so(fw):
    card = slot(fw, {TAR: b'old'})
    def fwrite(buf, size, n, f, *_):
        if card.names[f] == PART:
            return 0
        card.written[card.names[f]] += C.string_at(buf, size * n)
        return n
    fw.mock('fw_fwrite', fwrite)
    fw.mock('fw_ferror', lambda f, *_: card.names[f] == PART)
    row = UpdateRow(fw)
    row.press()
    net = Net(fw, replies())
    row.run()
    assert net.urls == [LATEST, API + NEWER, ASSET] and row.wait() == 0 and row.toasts == ["Can't write to the card"]
    assert card.files[TAR] == b'old' and PART not in card.files


@pytest.mark.parametrize('battery, cable, starts', [(15, 0, 0), (16, 0, 1), (0, 1, 1), (100, 0, 1)])
def test_a_battery_stock_s_updater_would_refuse_downloads_nothing(fw, battery, cable, starts):
    """Under 16% off a charger stock's own check ends the card update: said before the download, not after it."""
    row = UpdateRow(fw, battery=battery, cable=cable)
    row.press()
    assert len(row.workers) == starts and row.toasts == ([] if starts else ['Charge the battery first'])
    assert row.nu.state == (NU_RUNNING if starts else NU_IDLE)


def test_a_press_without_wifi_or_a_thread_starts_nothing(fw):
    row = UpdateRow(fw, wifi=0)
    row.press()
    assert row.toasts == ['Connect to Wi-Fi first'] and not row.workers and row.nu.state == NU_IDLE
    row = UpdateRow(fw, thread=11)
    row.press()
    assert row.toasts == ["Can't start the download"] and not row.timers and row.nu.state == NU_IDLE
    row.press()  # idle again: a press tries again
    assert row.toasts[-1] == "Can't start the download"


def test_presses_between_the_end_and_the_join_do_nothing(fw):
    Disk(fw)
    row = UpdateRow(fw)
    row.press()
    Net(fw, {LATEST: (0, 302, TAG_URL + TAG)})
    row.run()
    row.press()
    assert not row.workers and row.toasts == [] and row.nu.state == NU_LATEST and len(row.timers) == 1
    assert row.wait() == 0 and row.toasts == ['Latest firmware installed']


def test_system_update_opened_mid_download_says_so(fw):
    fw.var('netupdate__nu', Nu).state = NU_RUNNING
    row = UpdateRow(fw)
    assert row.label() == 'Downloading…'



class Nc(C.Structure):
    _fields_ = [('at', C.c_uint), ('polled', C.c_uint), ('busy', C.c_int), ('ok', C.c_int), ('read', C.c_int),
                ('tag', C.c_char * 16), ('told', C.c_char * 16)]


TOLD = b'/mnt/data/q2-update.told'
NOTICE = f'Q2 Neo {NEWER.decode()} is out: System Update → Network update'
HOUR, DAY = 60 * 60 * 1000, 24 * 60 * 60 * 1000
NU_POLL = 2000  # netupdate.c's NU_POLL_MS


class Poll:
    """power_poll's netupdate_poll at self.ms: the top window (by name, None for none), the screen, Wi-Fi, the
    check's thread (run by run()) and the toasts stubbed; the told tag on card."""
    def __init__(self, fw, card, top=b'home_page', lit=1, wifi=1):
        self.fw, self.card, self.wifi, self.ms, self.workers, self.toasts = fw, card, wifi, 1000, [], []
        self.top(top)
        self.lit = fw.var('g_backlight_status', C.c_ubyte)
        self.lit.value = lit
        fw.mock('time_now_ms', lambda *_: self.ms)
        fw.mock('window_manager_get_top_window', lambda *_: C.addressof(self.name) if self.name else 0)
        fw.mock('widget_get_prop_str', lambda w, key, default, *_: w if self.name and w == C.addressof(self.name) else default)  # the top window here is its name
        fw.mock('get_wifisignal', lambda *_: self.wifi)
        fw.mock('fw_pthread_create', lambda t, a, fn, arg, *_: self.workers.append(fn) or 0)
        fw.mock('fw_pthread_detach', lambda *_: 0)
        fw.mock('navigator_to_with_context', lambda path, info, *_: self.toasts.append(C.string_at(info + 8).decode()))
        self.nc = fw.var('netupdate__nc', Nc)

    def top(self, name):
        self.name = C.create_string_buffer(name) if name else None

    def poll(self, after=NU_POLL):
        self.ms += after
        self.fw.fn('netupdate_poll', None)()

    def run(self):
        assert C.CFUNCTYPE(C.c_void_p, C.c_void_p)(self.workers.pop())(None) is None



def test_a_newer_release_is_told_once_on_home(fw):
    card = slot(fw)
    p = Poll(fw, card)
    net = Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.poll()
    assert len(p.workers) == 1 and p.nc.busy and p.toasts == []
    p.poll()  # while it checks: nothing more
    assert len(p.workers) == 1
    p.run()
    assert net.urls == [LATEST] and net.opts[44] == 1 and 52 not in net.opts  # one header-only request, no API
    assert p.nc.tag == NEWER and p.nc.ok and not p.nc.busy
    p.poll()
    assert p.toasts == [NOTICE] and card.files[TOLD][:len(NEWER) + 1] == NEWER + b'\0'
    for _ in range(3):
        p.poll()
    assert p.toasts == [NOTICE] and not p.workers  # once, and no new check within the day


def remind_daily_off(fw):
    """[Q2POD] REMINDDAILY=0 in config.ini; every read of it counted."""
    reads = []
    def read(path, section, key, out, default, *_):
        reads.append(C.string_at(key))
        if C.string_at(key) == b'REMINDDAILY':
            C.memmove(out, b'0\0', 2)
    fw.mock('toolsReadConfig', read)
    return reads


def test_remind_daily_off_checks_nothing_tells_nothing_and_takes_back_the_tag(fw):
    reads = remind_daily_off(fw)
    card = slot(fw)
    p = Poll(fw, card)
    net = Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.nc.tag, p.nc.at = NEWER, 1  # found while it was On
    for _ in range(3):
        p.poll(DAY)
    assert p.workers == [] and net.urls == [] and p.toasts == [] and TOLD not in card.files
    assert p.nc.tag == b'' and not p.nc.busy and not p.nc.polled and not p.nc.at  # On again: checks at once
    assert reads.count(b'REMINDDAILY') == 1  # read once, not at every poll


def test_remind_daily_off_leaves_the_tag_to_a_check_thread_that_owns_it(fw):
    remind_daily_off(fw)
    p = Poll(fw, slot(fw))
    p.nc.tag, p.nc.busy = NEWER, 1
    p.poll()
    assert p.nc.tag == NEWER and p.workers == []
    p.nc.busy = 0
    p.poll()
    assert p.nc.tag == b''


def test_a_release_told_before_a_restart_isn_t_told_again(fw):
    card = slot(fw, {TOLD: NEWER.ljust(16, b'\0')})
    p = Poll(fw, card)
    Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.poll()
    p.run()
    p.poll()
    p.poll()
    assert p.toasts == [] and p.nc.tag == NEWER  # still the row's
    # the next release is told
    _n = int(NEWER.replace(b'.', b'')) + 1
    later = b'%d.%d.%d' % (_n // 100, _n // 10 % 10, _n % 10)
    Net(fw, {LATEST: (0, 302, TAG_URL + later)})
    p.poll(DAY)
    p.run()
    p.poll()
    assert p.toasts == [NOTICE.replace(NEWER.decode(), later.decode())] and card.files[TOLD][:len(later)] == later


@pytest.mark.parametrize('tag', [TAG, OLDER])
def test_this_build_s_release_or_an_older_one_is_no_notice(fw, tag):
    p = Poll(fw, slot(fw))
    Net(fw, {LATEST: (0, 302, TAG_URL + tag)})
    p.poll()
    p.run()
    p.poll()
    assert p.nc.tag == b'' and p.nc.ok and p.toasts == []


def test_it_waits_for_home_with_the_screen_on(fw):
    card = slot(fw)
    p = Poll(fw, card, top=b'playing_page')
    Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.poll()
    p.run()
    p.poll()
    p.top(None)
    p.poll()
    p.top(b'home_page')
    p.lit.value = 0
    p.poll()
    assert p.toasts == [] and TOLD not in card.files
    p.lit.value = 1
    p.poll()
    assert p.toasts == [NOTICE]


def test_no_check_without_wi_fi_or_while_a_press_downloads(fw):
    p = Poll(fw, slot(fw), wifi=-1)
    p.poll()
    assert not p.workers and p.nc.at == 0  # Smart Wi-Fi's radio isn't woken: checked once Wi-Fi is on
    p.wifi = 2
    nu = fw.var('netupdate__nu', Nu)
    nu.state = NU_RUNNING
    p.poll()
    assert not p.workers
    nu.state = NU_IDLE
    p.poll()
    assert len(p.workers) == 1


def test_polls_are_two_seconds_apart(fw):
    p = Poll(fw, slot(fw), wifi=-1)
    p.poll()
    calls = len(fw.calls('get_wifisignal'))
    p.poll(NU_POLL - 1)
    assert len(fw.calls('get_wifisignal')) == calls
    p.wifi = 1
    p.poll(1)
    assert len(fw.calls('get_wifisignal')) == calls + 1 and len(p.workers) == 1


@pytest.mark.parametrize('reply', [(6, 0, None), (0, 200, None), (0, 302, None), (0, 404, None)])
def test_a_check_that_fails_is_tried_an_hour_later_one_that_worked_a_day(fw, reply):
    p = Poll(fw, slot(fw), top=b'playing_page')
    net = Net(fw, {LATEST: reply})
    p.poll()
    p.run()
    assert not p.nc.ok and p.nc.tag == b''
    p.poll(HOUR - NU_POLL - 1)
    assert not p.workers
    p.poll(NU_POLL + 1)
    assert len(p.workers) == 1
    net.replies[LATEST] = (0, 302, TAG_URL + NEWER)
    p.run()
    assert p.nc.ok and p.nc.tag == NEWER
    p.poll(DAY - NU_POLL)  # a day from the check's start
    assert not p.workers
    p.poll(NU_POLL)
    assert len(p.workers) == 1


def test_a_failed_check_keeps_the_release_found_before(fw):
    p = Poll(fw, slot(fw), top=b'playing_page')
    net = Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.poll()
    p.run()
    net.replies[LATEST] = (6, 0, None)
    p.poll(DAY)
    p.run()
    assert not p.nc.ok and p.nc.tag == NEWER


def test_system_update_s_row_names_the_newer_release_until_a_press_finds_none(fw):
    p = Poll(fw, slot(fw), top=b'playing_page')
    Net(fw, {LATEST: (0, 302, TAG_URL + NEWER)})
    p.poll()
    p.run()
    row = UpdateRow(fw)
    assert row.label() == f'Update to {NEWER.decode()}'
    Net(fw, {LATEST: (0, 302, TAG_URL + TAG)})
    row.press()
    row.run()
    assert row.wait() == 0 and row.toasts == ['Latest firmware installed']
    assert p.nc.tag == b'' and row.tr[row.LABEL] == 'update_online'


def test_without_a_newer_release_the_row_keeps_its_name(fw):
    row = UpdateRow(fw)
    assert row.label() is None and row.tr == {}  # stock's own, untouched


def test_semver_comparison_orders_multi_digit_versions_numerically(fw):
    cmp_fn = fw.fn('netupdate_ver_cmp', C.c_int, C.c_char_p, C.c_char_p)
    assert cmp_fn(b'1.10.0', b'1.2.0') > 0
    assert cmp_fn(b'1.0.10', b'1.0.9') > 0
    assert cmp_fn(b'1.2.0', b'1.10.0') < 0
    assert cmp_fn(b'1.10.0', b'1.10.0') == 0
    assert cmp_fn(b'2.0.0', b'1.99.99') > 0


def test_netupdate_stop_cancels_and_joins_safely_for_usb(fw):
    slot(fw)
    row = UpdateRow(fw)
    joined = []
    fw.mock('fw_pthread_join', lambda tid, *_: joined.append(tid) or 0)
    row.press()
    assert row.nu.state == NU_RUNNING
    fw.fn('netupdate_stop', None)()
    assert row.nu.cancel == 2 and row.nu.state == NU_IDLE and len(joined) == 1
    assert row.wait() == 0 and len(joined) == 1  # timer exits without double-joining



