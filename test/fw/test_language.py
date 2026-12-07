"""language.c: bundled /release/lang/*.tsv tables, English fallbacks, picker, fonts and keyboard."""
import ctypes as C
import importlib
import struct

import pytest

from conftest import O, Config, Files

langpack = importlib.import_module('tools.langpack')

COPY = '/release/lang/de.tsv'


TABLES = [('cmap', 12), ('head', 54), ('hhea', 36), ('hmtx', 4), ('loca', 4), ('glyf', 4), ('maxp', 32)]


def sfnt(version=b'\0\1\0\0', tables=TABLES, n=None, count=1):
    """A font the check takes, as small as it goes: a directory of (tag, length) tables laid one after the other,
    or (tag, offset, length) where given; the first cmap says count records; n pads or cuts the bytes."""
    at = 12 + 16 * len(tables)
    recs = []
    for t in tables:
        if len(t) == 2:
            t = (t[0], at, t[1])
            at += t[2]
        recs.append(t)
    d = bytearray(version + struct.pack('>H', len(recs)) + b'\0' * 6)
    for tag, off, ln in recs:
        d += tag.encode().ljust(4) + b'\0' * 4 + struct.pack('>II', off, ln)
    end = max([o + ln for _, o, ln in recs] + [0])
    d += b'\0' * ((end if n is None else min(end, n)) - len(d))  # never past n: a table can claim 4 GB
    for tag, off, ln in recs:
        if tag == 'cmap' and off + 4 <= len(d):
            d[off + 2:off + 4] = struct.pack('>H', count)
            break
    return bytes(d) if n is None else bytes(d[:n]) + b'\0' * max(0, n - len(d))


def lines(*rows, name='Deutsch'):
    return ('# ' + name + '\n' + ''.join('\t'.join(r) + '\n' for r in rows)).encode()


@pytest.fixture
def lang(fw):
    """Bundled /release/lang tables as files; stock's table as en (key -> English, the key itself when absent)."""
    class Lang:
        files = {}
        en = {}
        dirs = {}
        written = []

        def tr(self, s):
            return C.string_at(fw.fn('tr', C.c_void_p, C.c_char_p)(s.encode())).decode()

        def stock(self, key):
            return C.string_at(fw.fn('ringnav_locale_tr', C.c_void_p, C.c_void_p, C.c_char_p)(0, key.encode())).decode()

        def bundle(self, tables=None):
            entries = self.dirs.setdefault('/release/lang', [])
            for code, data in (tables or {}).items():
                self.files[f'/release/lang/{code}.tsv'] = data
                entries.append(f'{code}.tsv')
    s = Lang()
    s.files, s.en, s.dirs, s.written = {}, {}, {}, []
    Files(fw, s.files)
    keep, open_dirs = [], {}
    strings = {}

    def stock(info, key, *_):
        k = C.string_at(key).decode()
        if k not in s.en:
            return key
        return C.addressof(strings.setdefault(k, C.create_string_buffer(s.en[k].encode())))

    def opendir(path, *_):
        names = s.dirs.get(C.string_at(path).decode())
        if names is None:
            return 0
        handle = 0x500 + len(open_dirs)
        open_dirs[handle] = list(names)
        return handle

    def readdir(d, *_):
        if not open_dirs.get(d):
            return 0
        ent = C.create_string_buffer(268)
        name = open_dirs[d].pop(0).encode()
        C.memmove(C.addressof(ent) + 11, name, len(name))
        keep.append(ent)
        return C.addressof(ent)
    fw.mock('stock_locale_tr_trampoline', stock)
    fw.mock('fw_opendir', opendir)
    fw.mock('fw_readdir', readdir)
    fw.mock('fw_access', lambda path, *_: 0 if C.string_at(path).decode() in s.files else -1)
    fw.mock('toolsWriteConfig', lambda p, sec, key, v, *_: s.written.append(
        (C.string_at(key).decode(), C.string_at(v).decode())))
    return s


def test_english_without_a_table(fw, lang):
    Config(fw)
    p = fw.fn('tr', C.c_void_p, C.c_void_p)
    s = C.create_string_buffer(b'Shuffle Songs')
    assert p(C.addressof(s)) == C.addressof(s)  # the same pointer: English draws as before
    lang.en['local_genre'] = 'Genres'
    assert lang.stock('local_genre') == 'Genres'


def test_lines_and_their_fallbacks(fw, lang):
    Config(fw, LANG='de')
    lang.en |= {'local_genre': 'Genres', 'playset_noplay': 'Require Output (Beta)', 'album': 'Album'}
    lang.files[COPY] = lines(
        ('Shuffle Songs', 'Shuffle Songs', 'Titel mischen'),
        ('local_genre', 'Genres', 'Genres DE'),
        ('playset_noplay', 'Headphones Required', 'Kopfhörer nötig'),  # written for an English since relabelled
        ('%d songs', '%d songs', '%s Titel'),  # another conversion: a crash
        ('Empty', 'Empty', ''),
        ('Two\\nlines', 'Two\\nlines', 'Zwei\\nZeilen\\tTab \\\\ \\x'),
        ('album', 'Album', 'Album DE'),
        ('Albums of %s (%d%%)', 'Albums of %s (%d%%)', 'Alben von %s (%d%%)'),
        ('short',),
    )
    assert lang.tr('Shuffle Songs') == 'Titel mischen'
    assert lang.stock('local_genre') == 'Genres DE'
    assert lang.stock('playset_noplay') == 'Require Output (Beta)'
    assert lang.tr('%d songs') == '%d songs'
    assert lang.tr('Empty') == 'Empty'
    assert lang.tr('Two\nlines') == 'Zwei\nZeilen\tTab \\ \\x'
    assert lang.stock('album') == 'Album DE'
    assert lang.tr('Albums of %s (%d%%)') == 'Alben von %s (%d%%)'
    assert lang.tr('Not in the pack') == 'Not in the pack'
    assert lang.stock('no_such_key') == 'no_such_key'  # an asset's English tr_text, untranslated
    assert lang.tr('# Deutsch') == '# Deutsch'


def test_a_duplicate_key_takes_the_line_for_stocks_english(fw, lang):
    Config(fw, LANG='de')
    lang.en['msg_delfile'] = 'Delete File?'
    lang.files[COPY] = lines(('msg_delfile', 'Are you sure you want to delete this file?', 'Wirklich löschen?'),
                             ('msg_delfile', 'Delete File?', 'Datei löschen?'))
    assert lang.stock('msg_delfile') == 'Datei löschen?'


def test_settings_guide_matches_translated_titles_and_stock_keys(fw, lang):
    """settings_ui.c settings_desc_for: matches canonical keys, stock tr_text keys, and translated row labels."""
    Config(fw, LANG='de')
    lang.files[COPY] = lines(
        ('Playback', 'Playback', 'Wiedergabe'),
        ('Configure Play Mode, EQ, Gapless, Crossfade, Memory and Resume Songs.',
         'Configure Play Mode, EQ, Gapless, Crossfade, Memory and Resume Songs.',
         'Wiedergabemodus, EQ, Gapless, Crossfade und Fortsetzen einstellen.'),
        ('Choose the interface language.',
         'Choose the interface language.',
         'Sprache der Oberfläche wählen.'),
    )
    desc_for = fw.fn('settings_desc_for', C.c_void_p, C.c_char_p)
    assert C.string_at(desc_for(b'Wiedergabe')).decode() == 'Wiedergabemodus, EQ, Gapless, Crossfade und Fortsetzen einstellen.'
    assert C.string_at(desc_for(b'Wiedergabe: Aus')).decode() == 'Wiedergabemodus, EQ, Gapless, Crossfade und Fortsetzen einstellen.'
    assert C.string_at(desc_for(b'system_language')).decode() == 'Sprache der Oberfläche wählen.'


CONVERSIONS = [
    ('%d of %d', '%d von %d'), ('%s', '%d'), ('%d', ''), ('', '%d'), ('%5.1f dB', '%5.1f dB'), ('%5.1f dB', '%.1f dB'),
    ('100%%', '100 %%'), ('%lu', '%lu'), ('%', '%'), ('%s %d', '%d %s'), ('音量 50%（最大）', '50%'), ('%02x', '%02x'),
    ('%lld', '%ld'), ('%hhd', '%hhd'), ('%.f', ''), ('%*d', '%*d'), ('%d%%', '%d %%'), ('%%%d', '%d'), ('%q', ''),
    ('%d%%', '%d% Stufe'), ('%d', '%d %1$s'), ('', "%'d"), ('%1$s', '%1$s'), ('%d', '%Id'), ('%.d', '%.d'),
    ('%d', '%Zd'), ('%s', '%S'), ('%m', '%m'), ('%m', ''), ('%5%%d', '%d'), ('%5%%d', '%5%%d'), ('%*1$d', '%*d'),
    ('%d', '%٣d %d'), ('%d', '%1٣$d %d'), ('%d', '%.３d %d'), ('%*音', '%*香'), ('%1$音', '%1$香'), ('%*ä', '%*å'),
    ('50%', '%50'), ('50', '50%'), ('', '%5'), ('%d', '%d%'), ('音量 50%（最大）', '50%'), ('', '%99999999999d')]


@pytest.mark.parametrize('a, b', CONVERSIONS)
def test_conversions_as_langpack_counts_them(fw, a, b):
    """The Q2 skips exactly the lines langpack.py's check refuses for their conversions."""
    f = fw.fn('language__same_conversions', C.c_int, C.c_char_p, C.c_char_p)

    assert bool(f(a.encode(), b.encode())) == (langpack.conversions(a) == langpack.conversions(b))


def test_conversions(fw):
    f = fw.fn('language__same_conversions', C.c_int, C.c_char_p, C.c_char_p)
    assert f(b'%d of %d', b'%d von %d') and not f(b'%s', b'%d') and not f('音量 50%（最大）'.encode(), b'50%')
    assert f('音量 50%（最大）'.encode(), '50%（最大）'.encode()) and f(b'50%', b'%50') and not f(b'50', b'50%')
    assert not f(b'Wheel Sensitivity: %d%%', b'Rad: %d% Stufe') and not f(b'%d', b'%d %1$s') and not f(b'', b"%'d")


def test_conversions_as_glibc_counts_them(fw):
    """Whenever the Q2 says two formats hold the same conversions, glibc's parse_printf_format reads the
    same arguments from both, and langpack.py answers as the Q2 does. The alphabet holds only what glibc 2.28
    reads as the host's newer one does (the host's own additions, as %b and the w lengths, are left out).
    ponytail: strings of up to nine pieces, positions and widths of one digit."""
    import random
    libc = C.CDLL(None)
    if not hasattr(libc, 'parse_printf_format'):
        pytest.skip('this libc has no parse_printf_format')
    f = fw.fn('language__same_conversions', C.c_int, C.c_char_p, C.c_char_p)

    def args(fmt):
        t = (C.c_int * 32)()
        n = libc.parse_printf_format(fmt, len(fmt), t)
        return list(t[:min(n, 32)])
    rnd = random.Random(2828)
    parts = list('%%%%  -+#0\'I123$**..hhllLqjzZt') + list('diouxXeEfFgGaAcspnCSm%') + ['ab', '音', 'k ']
    parts += list('٣３香ä')  # non-ASCII digits and letters are no digits or letters to glibc
    texts = [''.join(rnd.choice(parts) for _ in range(rnd.randint(0, 9))).encode() for _ in range(3000)]
    texts += [b'%d', b'%d%%', b'%s', b'%1$s %2$d', b'%*d', b'%.d', b'%d %S', b'%m', b'%5%%d', b'%d%% %d']
    pairs = [(rnd.choice(texts), rnd.choice(texts)) for _ in range(9000)] + [(t, t + b' %d') for t in texts[:500]]
    same = 0
    for a, b in pairs:
        c = f(a, b)
        assert bool(c) == (langpack.conversions(a.decode()) == langpack.conversions(b.decode())), (a, b)
        if c:
            same += 1
            if b'' not in langpack.conversions(a.decode()):  # glibc fails a cut-short spec's whole call
                assert args(a) == args(b), (a, b)
    assert same > 200


def test_a_long_run_of_digits_is_read_at_once():
    import time
    t = time.time()
    for text in ('%' + '1' * 60000 + 'x', '%' + '0' * 60000 + 'd', '%1' + '0' * 60000, '%.' + '9' * 60000 + '$'):
        langpack.conversions(text)
    assert time.time() - t < 1


def picks(fw):
    """How many tables the last scan found: lg's int after loaded, n and two pointers."""
    return struct.unpack_from('<i', bytes(fw.var('language__lg', C.c_char * 28)), 24)[0]


def test_a_reset_or_a_bad_lang_is_english(fw, lang):
    lang.files[COPY] = lines(('Saved', 'Saved', 'Gespeichert'))
    lang.files['/release/lang/..tsv'] = lines(('Saved', 'Saved', 'x'))
    Config(fw)  # config.ini replaced: no LANG
    assert lang.tr('Saved') == 'Saved'


@pytest.mark.parametrize('value', ['', '..', 'de/../x', 'd', 'abcdefghijkl', 'fr'])
def test_lang_names_only_a_bundled_code(fw, lang, value):
    lang.files[COPY] = lines(('Saved', 'Saved', 'Gespeichert'))
    lang.files['/release/lang/.tsv'] = lines(('Saved', 'Saved', 'x'))  # what LANG= would name
    Config(fw, LANG=value)
    assert lang.tr('Saved') == 'Saved'


def test_the_row_needs_a_bundled_table(fw, lang):
    offered = fw.fn('language_offered', C.c_int)
    Config(fw)
    assert offered() == 0
    lang.dirs['/release/lang'] = ['README.md', 'de.tsv.bak', 'x.tsv']
    assert offered() == 0
    lang.bundle({'de': lines(), 'zh_CN': lines(name='简体中文'), 'notes': b'# no\n'})
    assert offered() == 1 and picks(fw) == 3  # de, notes and zh_CN


def test_every_table_of_a_big_bundle_is_listed(fw, lang):
    Config(fw)
    lang.bundle({'l' + chr(97 + i // 26) + chr(97 + i % 26): lines() for i in range(40)})
    assert fw.fn('language_offered', C.c_int)() == 1 and picks(fw) == 40


def test_the_page_reads_and_sorts_names(fw, lang):
    Config(fw)
    lang.bundle({
        'zh_CN': lines(name='简体中文') + b'x' * 5000,
        'fr': b'# Fran\xc3\xa7ais\r\nk\te\tt\n',
        'de': lines(),
        'it': lines(name='Italiano'),
    })
    assert fw.fn('language_offered', C.c_int)() == 1 and picks(fw) == 4
    raw = bytes(fw.var('language__lg', C.c_char * 2912))
    codes = [raw[28 + i * 12:28 + (i + 1) * 12].split(b'\0', 1)[0].decode() for i in range(4)]
    assert codes == ['de', 'fr', 'it', 'zh_CN']  # sorted deterministically by code
    for name in ('Deutsch', '简体中文', 'Français', 'Italiano'):
        assert name.encode() + b'\0' in raw
    assert b'Fran\xc3\xa7ais\r' not in raw


@pytest.fixture
def picking(fw, lang):
    """The page's tables read (sorted: de=0, fr=1), the confirm answered yes."""
    lang.bundle({'fr': lines(name='Français'), 'de': lines(('Saved', 'Saved', 'Gespeichert'))})
    answer = [10]
    fw.mock('navigator_to_with_context', lambda *_: answer[0])
    lang.answer = answer
    return lang


def pick(fw, i):
    fw.fn('language_offered', C.c_int)()
    return fw.fn('language__lang_pick', C.c_int, C.c_long, C.c_void_p)(i, None)


def test_a_pick_writes_lang_and_restarts(fw, picking):
    Config(fw)
    pick(fw, 0)
    assert picking.written == [('LANG', 'de')]
    assert len(fw.calls('stock_reboot_trampoline')) == 1


def test_a_pick_switches_from_another_language(fw, picking):
    Config(fw, LANG='de')
    pick(fw, 1)
    assert picking.written == [('LANG', 'fr')]
    assert len(fw.calls('stock_reboot_trampoline')) == 1


def test_english_clears_lang_and_restarts(fw, picking):
    Config(fw, LANG='de')
    pick(fw, -1)
    assert picking.written == [('LANG', '')]
    assert len(fw.calls('stock_reboot_trampoline')) == 1


def test_the_language_in_use_or_a_no_is_no_change(fw, picking):
    Config(fw, LANG='de')
    pick(fw, 0)
    picking.answer[0] = 0
    pick(fw, 1)
    pick(fw, 5)  # past the tables
    assert picking.written == [] and not fw.calls('stock_reboot_trampoline')


GLYPH = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)


KEPT: list = []  # the callbacks the fake fonts point at, alive for the run


def font(got, tag):
    """A font_t named tag (its name heads it) whose get_glyph (+0x24) records (tag, character, size)."""
    f = C.create_string_buffer(tag.encode(), 0x40)
    KEPT.append(GLYPH(lambda _f, c, size, _g: got.append((tag, c, size)) or 0))
    C.c_void_p.from_buffer(f, 0x24).value = C.cast(KEPT[-1], C.c_void_p).value
    return f


@pytest.mark.parametrize('copied', [True, False])
def test_a_packs_font_draws_what_no_face_has(fw, lang, copied):
    """script.c ringnav_font_glyph: GLYPH_FALLBACK's characters from /mnt/data/q2-font.ttf, read once."""
    got, made = [], []
    stock, pack = font(got, 'stock'), font(got, 'pack')
    if copied:
        lang.files['/mnt/data/q2-font.ttf'] = sfnt()
    fw.mock('font_stb_create', lambda name, b, *_: made.append((C.string_at(name), C.string_at(b, 4))) or C.addressof(pack))
    glyph = fw.fn('ringnav_font_glyph', C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)
    g = C.create_string_buffer(32)
    assert glyph(C.addressof(stock), ord('A'), 20, g) == 0 and made == []  # Latin: the font's, nothing read
    for c, size in ((0x627, 20), (0xfefb, 18), (0x5d0, 20), (0x200f, 20)):
        assert glyph(C.addressof(stock), c, size, g) == 0
    to = 'pack' if copied else 'stock'
    assert got == [('stock', 65, 20), (to, 0x627, 20), (to, 0xfefb, 18), (to, 0x5d0, 20), (to, 0x200f, 20)]
    assert made == ([(b'q2-font', b'\0\1\0\0')] if copied else [])  # read at the first, once
    assert glyph(None, 65, 20, g) == glyph(C.addressof(stock), 65, 20, None) == 0x10  # stock's bad params


SHORT = b'\0\1\0\0\0\x05' + b'\0' * 6
BAD_FONTS = [
    b'', SHORT, sfnt()[:20], sfnt()[:14], sfnt(b'ttcf'), sfnt(b'abcd'),
    sfnt(tables=[('cmap', 0xfffffff0, 0x20)] + TABLES[1:], n=len(sfnt())),  # offset + length wraps to inside the file
    sfnt(tables=[('cmap', 0, 28), ('head', 0, 0)])[:43],  # only the directory's own bound refuses it
    sfnt(tables=[(t, 108, 0) for t, _ in TABLES[:6]], n=108),  # each at the end, empty
    sfnt(tables=[('cmap', 4)] + TABLES[1:], count=0xffff),
    sfnt(tables=[('cmap', 12)] + TABLES[1:], count=2),
    sfnt(b'OTTO', tables=TABLES + [('CFF ', 4)]), sfnt(tables=[t for t in TABLES if t[0] != 'glyf'] + [('CFF ', 4)]),
    sfnt(tables=[('glyf', 0, 4)] + [t for t in TABLES if t[0] != 'glyf'] + [('CFF ', 4)]),
    sfnt(tables=[('head', 53)] + TABLES[:1] + TABLES[2:]), sfnt(tables=TABLES[:2] + [('hhea', 35)] + TABLES[3:]),
    sfnt(tables=TABLES[:6] + [('maxp', 5)]), sfnt(tables=[('cmap', 3)] + TABLES[1:]),
] + [sfnt(tables=[t for t in TABLES if t[0] != tag]) for tag in ('cmap', 'head', 'hhea', 'hmtx', 'loca', 'glyf')]


@pytest.mark.parametrize('bad', BAD_FONTS, ids=range(len(BAD_FONTS)))
def test_a_flash_font_that_is_cut_short_never_reaches_the_loader_and_goes(fw, lang, bad):
    made = []
    lang.files['/mnt/data/q2-font.ttf'] = bad
    fw.mock('font_stb_create', lambda name, b, *_: made.append(name) or 0)
    stock = font([], 'stock')
    g = C.create_string_buffer(32)
    fw.fn('ringnav_font_glyph', C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)(C.addressof(stock), 0x5d0, 20, g)
    assert made == [] and '/mnt/data/q2-font.ttf' not in lang.files


def test_a_cut_face_takes_a_letter_it_lacks_from_stock_s(fw):
    """script.c ringnav_font_glyph: bold.ttf's and classic-light.ttf's missing characters come from
    default.ttf; what they have, and other faces, stay theirs."""
    got, asked = [], []
    bold, light, default, other = (font(got, n) for n in ('bold', 'classic-light', 'default', 'other'))
    fw.mock('font_manager', lambda *_: 0x1234)
    fw.mock('font_manager_get_font', lambda m, name, size, *_: asked.append((m, C.string_at(name), size))
            or C.addressof(default))
    glyph = fw.fn('ringnav_font_glyph', C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)
    g = C.create_string_buffer(32)
    for f, c, size in ((bold, 65, 20), (bold, 0x4e2d, 20), (light, 0x416, 24), (light, 65, 24), (other, 0x4e2d, 20)):
        assert glyph(C.addressof(f), c, size, g) == 0
    assert got == [('bold', 65, 20), ('default', 0x4e2d, 20), ('default', 0x416, 24), ('classic-light', 65, 24),
                   ('other', 0x4e2d, 20)]  # Zhe: bold has Cyrillic, classic-light none
    assert asked == [(0x1234, b'default', 20), (0x1234, b'default', 24)]


def test_a_combining_mark_sits_over_its_letter(fw):
    """script.c mark_place (#542): a Mac name's и + U+0306 draws the breve centred over the и, over И lifted
    size/16 clear of it, a second mark stacked over the first; a mark below is centred alone, and the pen's
    advance stays each glyph's own."""
    boxes = {0x438: (1, -11, 10, 11, 13), 0x418: (1, -14, 12, 14, 15), 0x63: (1, -11, 9, 11, 11),
             0x306: (-4, -15, 7, 4, 0), 0x308: (-4, -14, 6, 3, 0), 0x327: (-3, 0, 4, 4, 0)}
    KEPT.append(GLYPH(lambda _f, c, _s, g: struct.pack_into('<hhHHH', (C.c_char * 10).from_address(g), 0,
                                                            *boxes[c]) or 0))
    f = C.create_string_buffer(b'other', 0x40)
    C.c_void_p.from_buffer(f, 0x24).value = C.cast(KEPT[-1], C.c_void_p).value
    glyph = fw.fn('ringnav_font_glyph', C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p)
    g = C.create_string_buffer(32)

    def drawn(*chars):
        out = []
        for c in chars:
            assert glyph(C.addressof(f), c, 20, g) == 0
            out.append(struct.unpack_from('<hhHHH', g))
        return out[1:]
    assert drawn(0x438, 0x306) == [(-11, -15, 7, 4, 0)]  # й: centred, the face's own height
    assert drawn(0x418, 0x306, 0x308) == [(-12, -19, 7, 4, 0), (-11, -23, 6, 3, 0)]
    assert drawn(0x63, 0x327) == [(-8, 0, 4, 4, 0)]  # ç


def test_an_era_and_a_playlist_s_delete_button_say_the_language_s_words(fw, lang):
    """library_lists.c era_name's formats through tr(); playlists.c's tr_text a line of Q2 Pod's own."""
    lang.files[COPY] = lines(('%02ds', '%02ds', '%02der'), ('%ds', '%ds', '%der'),
                             ('Delete Playlist', 'Delete Playlist', 'Playlist löschen'))
    Config(fw, LANG='de')
    out = C.create_string_buffer(8)
    era = fw.fn('library_lists__era_name', C.c_char_p, C.c_void_p, C.c_uint, C.c_int)
    assert era(out, 8, 1960) == b'60er' and era(out, 8, 2010) == b'2010er'
    assert lang.stock('Delete Playlist') == 'Playlist löschen'


class Keyboard:
    """Stock's kb_default_t9 as language_keyboard looks it up (its panel, the capitals' page and its case key), and the
    input method's box, of input_type kind, in a window named window, marked to keep the letters or not."""
    W = {'kb': 0x10, 'panel': 0x11, 'upper': 0x12, 'page:lower': 0x13}
    WM = 0x99

    def __init__(self, fw, name=b'kb_default_t9', kind=0, window=b'search_dialog', letters=0):
        self.fw, self.renamed, self.text = fw, {}, {}
        self.win, self.box, self.im = (C.create_string_buffer(0x100) for _ in range(3))
        for child, parent in ((self.box, C.addressof(self.win)), (self.win, self.WM)):
            C.c_void_p.from_address(C.addressof(child) + O['W_PARENT']).value = parent
        C.c_void_p.from_address(C.addressof(self.im) + O['IM_WIDGET']).value = C.addressof(self.box)
        names = {self.W['kb']: C.create_string_buffer(name), C.addressof(self.win): C.create_string_buffer(window)}
        found = {(self.W['kb'], b'panel'): self.W['panel'], (self.W['kb'], b'upper'): self.W['upper'],
                 (self.W['upper'], b'page:lower'): self.W['page:lower']}
        fw.mock('widget_get_prop_str', lambda w, key, default, *_: C.addressof(names[w])
                if w in names and C.string_at(key) == b'name' else default)
        ints = {b'input_type': kind, b'_ringnav_letters': letters}
        fw.mock('widget_get_prop_int', lambda w, key, default, *_: ints.get(C.string_at(key), default)
                if w == C.addressof(self.box) else default)
        fw.mock('window_manager', lambda *_: self.WM)
        fw.mock('widget_lookup', lambda w, name, *_: found.get((w, C.string_at(name)), 0))
        fw.mock('widget_set_name', lambda w, s, *_: self.renamed.__setitem__(w, C.string_at(s).decode()))
        fw.mock('widget_set_text_utf8', lambda w, s, *_: self.text.__setitem__(w, C.string_at(s).decode()))
        fw.mock('input_method', lambda *_: C.addressof(self.im))

    def open(self):
        self.fw.fn('language_keyboard', None, C.c_void_p)(self.W['kb'])
        return ([(a[0], C.string_at(a[1]).decode()) for _, a in self.fw.calls('pages_set_active_by_name')],
                [(a[0], C.string_at(a[1]).decode()) for _, a in self.fw.calls('input_method_set_lang')])


def chinese(fw, lang, code='zh_CN'):
    lang.files[f'/release/lang/{code}.tsv'] = lines(('OK', 'OK', '确定'), name='中文')
    Config(fw, LANG=code)


@pytest.mark.parametrize('code', ['zh_CN', 'zh_TW'])
def test_a_chinese_packs_keyboard_starts_in_pinyin_and_its_case_key_leads_there(fw, lang, code):
    chinese(fw, lang, code)
    kb = Keyboard(fw)
    assert kb.open() == ([(kb.W['panel'], 'chinese')], [(C.addressof(kb.im), 'zh_cn')])  # stock's own key's two calls
    assert kb.renamed == {kb.W['page:lower']: 'page:chinese'} and kb.text == {kb.W['page:lower']: '中'}


@pytest.mark.parametrize('code, copy', [('', None), ('de', COPY), ('zh_CN', None)])
def test_any_other_keyboard_stays_letters(fw, lang, code, copy):
    """No pack, a German one, or a Chinese LANG whose table is missing (English): nothing called, nothing renamed."""
    if copy:
        lang.files[copy] = lines(('OK', 'OK', 'OK DE'))
    Config(fw, LANG=code)
    kb = Keyboard(fw)
    assert kb.open() == ([], []) and not kb.renamed and not kb.text


@pytest.mark.parametrize('kind, window', [(7, b'kbwifipass_dialog'), (7, b'searchbox_dialog'), (6, b'search_dialog'),
                                          (0, b'editwifi_dialog')])
def test_a_password_box_keeps_the_letters(fw, lang, kind, window):
    """Stock's password boxes that name kb_default_t9, an email box, and Wi-Fi's text box for a name or password."""
    chinese(fw, lang)
    kb = Keyboard(fw, kind=kind, window=window)
    assert kb.open() == ([], []) and not kb.renamed and not kb.text


def test_a_marked_field_keeps_the_letters(fw, lang):
    """A field marked _ringnav_letters keeps Latin input."""
    chinese(fw, lang)
    kb = Keyboard(fw, letters=1)
    assert kb.open() == ([], []) and not kb.renamed and not kb.text


def test_another_keyboard_is_not_touched(fw, lang):
    chinese(fw, lang)
    kb = Keyboard(fw, b'kb_ascii_t9')
    assert kb.open() == ([], []) and not kb.renamed and not kb.text
