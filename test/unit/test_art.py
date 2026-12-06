"""tools/art.py: Neo's flat images (FLAT_ART + sort_bars) and geometry primitives."""
import functools
import math
import os
import pathlib
import re
import struct
import sys
import zlib

import pytest

sys.path.insert(0, str(pathlib.Path(__file__).parents[2]/'tools'))
import art


@functools.cache
def neo():
    """All Neo images drawn once a session (conftest's uncached clears it per mutant)."""
    return art.images()


@pytest.fixture(autouse=True)
def afresh():
    if os.environ.get('MUTANT_UNDER_TEST') == 'stats':
        for f in [neo, *(f for f in vars(art).values() if hasattr(f, 'cache_clear'))]:
            f.cache_clear()


def pixels(data):
    w, h = struct.unpack('>II', data[16:24])
    idat = data.index(b'IDAT')
    raw = zlib.decompress(data[idat + 4:idat + 4 + struct.unpack('>I', data[idat - 4:idat])[0]])
    return w, h, lambda x, y: tuple(raw[y * (4 * w + 1) + 1 + 4 * x + i] for i in range(4))


# Stock's quick settings images, every drop_ name its demo sets (strings demo | grep '^drop_').
QS_LIT = {'wifiopen', 'btopen', 'keylockopen', 'highgain', 'lo', 'usbaudio', 'usbdac'}
QS_NAMES = ('wifi', 'wifiopen', 'bt', 'btopen', 'keylock', 'keylockopen', 'lowgain', 'lowgaindisable', 'highgain',
            'highgaindisable', 'lo', 'po', 'sa', 'usbstorage', 'usbaudio', 'usbdac', 'playset', 'sysset')


def test_quick_settings_lit_names_are_the_on_buttons():
    assert art.qs_lit() == ''.join(f'drop_{n}\\0' for n in art.FLAT_LIT) and set(art.FLAT_LIT) == QS_LIT and set(art.FLAT_BUTTONS) == set(QS_NAMES)


def test_sort_is_three_white_bars():
    w, h, at = pixels(neo()['sort_bars'])
    assert (w, h) == (16, 12)
    for y in range(h):
        ink = [x for x in range(w) if at(x, y) == (255, 255, 255, 255)]
        assert ink == list(range({0: 16, 1: 16, 5: 11, 6: 11, 10: 6, 11: 6}.get(y, 0))), y
        assert all(at(x, y)[3] == 0 for x in range(w) if x not in ink), y


def test_path_reads_arcs_and_further_subpaths():
    polys = art.path('M0 0H10V10H0ZM20 0H30V10H20Z')
    assert len(polys) == 2 and polys[1][0] == (20, 0)
    arc = art.path('M0 0A5 5 0 1 1 10 0Z')[0]
    assert min(y for _, y in arc) >= -5.01 and max(abs(x - 5) for x, _ in arc) <= 5.01 and len(arc) > 40
    assert art.coverage([[(0, 0), (2, 0), (2, 2), (0, 2)]], (0, 0, 3, 1)) == [1.0, 1.0, 0.0]
    # a span inside another adds nothing: the union, not a sum
    assert art.coverage([[(0, 0), (3, 0), (3, 1), (0, 1)], [(1, 0), (1.5, 0), (1.5, 1), (1, 1)]], (0, 0, 3, 1)) == [1.0, 1.0, 1.0]


def test_coverage_counts_the_sub_rows_each_polygon_crosses():
    rect = lambda x0, y0, x1, y1: [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    ring = [*rect(1, 2, 7, 3), (1, 2), *rect(3, 2.25, 5, 2.75), (3, 2.25)]  # one polygon: its hole joined by a seam walked twice
    polys = [rect(.5, .0625, 5.25, .5625), rect(-1, 1, 4, 2), rect(2.25, 1, 2.75, 2), rect(4.25, 1, 4.75, 2), ring, rect(0, 5, 8, 6)]
    assert art.coverage(polys, (0, 0, 8, 3)) == [
        .25, .5, .5, .5, .5, .125, 0, 0,  # half the sub-rows, from the one at the shape's top (y 1/16); the ends in part
        1, 1, 1, 1, .5, 0, 0, 0,  # cut at the box; a span inside the union adds nothing, one within a pixel after it does
        0, 1, 1, .5, .5, 1, 1, 0]  # even-odd: the hole clear in its half of the sub-rows; the shape off the box, nothing


@pytest.mark.parametrize('rx, ry, sweep', [(1, 1, 1), (1, 2, 1), (2, 1, 0)])
def test_path_arc_too_small_for_its_chord_grows_to_fit(rx, ry, sweep):
    arc, = art.path(f'M0 0A{rx} {ry} 0 0 {sweep} 10 0')
    rx, ry = 5, 5 * ry / rx  # the chord is 10 along x
    assert math.dist(arc[-1], (10, 0)) < 1e-9
    assert all(abs(((x - 5) / rx)**2 + (y / ry)**2 - 1) < 1e-9 for x, y in arc)
    assert all(y * (1 if sweep else -1) < 1e-9 for _, y in arc) and abs(max(abs(y) for _, y in arc) - ry) < 1e-9


def test_every_literal_corner_radius_is_in_the_table():
    source = ''.join(p.read_text() for p in sorted((pathlib.Path(__file__).parents[2] / 'patch').glob('*.c')))
    def literal(names):
        return {int(r) for r in re.findall(rf'(?:{names})\([^;]*?,\s*(\d+)(?:,[^;]*?)?\);', source)}
    radii = literal('round_row|round_fill|round_ring')
    assert radii and radii <= set(art.CORNERS)
    assert {r - 1 for r in literal('round_ring')} <= set(art.CORNERS)


def test_the_round_corners_cover_their_arcs():
    for r in art.CORNERS:
        cover = art.corner_cover(r)
        assert len(cover) == r * r and cover == bytes(cover[x * r + y] for y in range(r) for x in range(r))
        assert cover[0] == {2: 81, 3: 6}.get(r, 0) and cover[-1] == 255
        cov = art.coverage(art.path(art.rounded_path(0, 0, 2 * r, 2 * r, r)), (0, 0, r, r))
        for y, x, drawn in ((y, x, v) for y in range(r) for x, v in enumerate(cov[y * r:(y + 1) * r])):
            assert abs(cover[y * r + x] - drawn * 255) <= 16, (r, x, y)
    assert all(f'[{r}] = ' in art.corner_table() for r in art.CORNERS)
