"""tools/kanji_table.py: Q2KJ binary Kanji reading table format, folding, and shipped assets/lang/kanji.bin."""
import pathlib
import sys

import pytest

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT/'tools'))
import kanji_table  # noqa: E402


@pytest.mark.parametrize('raw, folded', [
    ('Tokyo', 'tokyo'),
    ('Toukyou', 'tokyo'),
    ('Oosaka', 'osaka'),
    ('Shi-Chi-Tsu-Fu-Ji', 'sitituhuzi'),
    ('Sha Shu Sho Cha Chu Cho Ja Ju Jo', 'syasyusyotyatyutyozyazyuzyo'),
    ('Kocchi', 'kocti'),  # Note: C romanize_fold also folds cch->t+ch; kanji readings never contain cch
    ('Yoru ni Kakeru', 'yorunikakeru'),
])
def test_romaji_fold(raw, folded):
    assert kanji_table.romaji_fold(raw) == folded


def test_pack_and_unpack_roundtrip():
    src = {0x4e00: ['iti', 'hito'], 0x6771: ['to', 'higasi'], 0x97f3: ['oto', 'on']}
    blob = kanji_table.pack(src)
    assert blob[:4] == b'Q2KJ'
    assert kanji_table.unpack(blob) == src


@pytest.mark.parametrize('bad', [
    b'',
    b'BAD!',
    b'Q2KJ\x01\x00\x00\x00',
    b'Q2KJ\x01\x00\x01\x00\x00\x4e\x00\x00a\x00',
    b'Q2KJ\x02\x00\x00\x00\x01\x4e\x00\x00\x01\x4e\x00\x00a\x00',  # non-ascending cp
    b'Q2KJ\x01\x00\x00\x00\x00\x4e\x05\x00a\x00',                  # offset past pool
    b'Q2KJ\x01\x00\x00\x00\x00\x4e\x00\x00A1\x00',                 # non-lowercase/alpha reading
    b'Q2KJ\x01\x00\x00\x00\x00\x4e\x00\x00\x00',                   # empty reading
])
def test_unpack_rejects_corrupt_data(bad):
    with pytest.raises(ValueError):
        kanji_table.unpack(bad)


def test_main_verify_and_usage(capsys):
    path = ROOT/'assets/lang/kanji.bin'
    assert kanji_table.main(['verify', str(path)]) == 0
    assert 'Verified' in capsys.readouterr().out
    assert kanji_table.main(['bad']) == 2
    assert 'usage:' in capsys.readouterr().err


def test_shipped_kanji_table_integrity_and_music_readings():
    path = ROOT/'assets/lang/kanji.bin'
    assert path.is_file()
    table = kanji_table.unpack(path.read_bytes())
    assert len(table) >= 3900
    for ch, want in [('宇', 'u'), ('多', 'ta'), ('田', 'da'), ('米', 'yone'), ('津', 'zu'),
                     ('玄', 'ken'), ('師', 'si'), ('夜', 'yoru'), ('音', 'on'), ('楽', 'gaku'),
                     ('東', 'to'), ('京', 'kyo'), ('桜', 'sakura'), ('藤', 'huzi'), ('風', 'kaze')]:
        assert want in table[ord(ch)], (ch, want, table.get(ord(ch)))
