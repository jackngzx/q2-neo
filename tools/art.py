"""Original raster art for Q2 Neo, drawn at build time: flat vector shapes, antialiased
over sub-rows, written as 8-bit RGBA PNGs."""
import functools
import math
import re
import struct
import zlib
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from build import need
from ipod import CLASSIC_LIGHT_FONT_SRC

SUB = 8  # sub-rows per pixel; columns are exact within a sub-row


def _arc(p0, rx, ry, phi, large, sweep, p1, steps=48):
    """SVG's endpoint arc as points after p0."""
    c, s = math.cos(math.radians(phi)), math.sin(math.radians(phi))
    dx, dy = (p0[0] - p1[0]) / 2, (p0[1] - p1[1]) / 2
    x1, y1 = c * dx + s * dy, -s * dx + c * dy
    k = x1**2 / rx**2 + y1**2 / ry**2
    if k > 1:
        rx, ry = rx * math.sqrt(k), ry * math.sqrt(k)
    num = max(0, rx**2 * ry**2 - rx**2 * y1**2 - ry**2 * x1**2)
    f = math.sqrt(num / (rx**2 * y1**2 + ry**2 * x1**2)) * (1 if large != sweep else -1)
    cx1, cy1 = f * rx * y1 / ry, -f * ry * x1 / rx
    cx, cy = c * cx1 - s * cy1 + (p0[0] + p1[0]) / 2, s * cx1 + c * cy1 + (p0[1] + p1[1]) / 2
    a0 = math.atan2((y1 - cy1) / ry, (x1 - cx1) / rx)
    a1 = math.atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx)
    d = a1 - a0
    if sweep and d < 0:
        d += 2 * math.pi
    elif not sweep and d > 0:
        d -= 2 * math.pi
    out = []
    for i in range(1, steps + 1):
        a = a0 + d * i / steps
        x, y = rx * math.cos(a), ry * math.sin(a)
        out.append((c * x - s * y + cx, s * x + c * y + cy))
    return out


def path(d):
    """An SVG path's d (M L H V C Q A Z, absolute or relative, an M's further pairs lines) as closed polylines."""
    tokens = re.findall(r'[MLHVCQAZmlhvcqaz]|-?[0-9]*\.?[0-9]+', d)
    polys, pts, i, cmd = [], [], 0, None
    cur = (0.0, 0.0)

    def num():
        nonlocal i
        i += 1
        return float(tokens[i - 1])

    def at(rel):  # the next pair, from the current point in a lower-case command
        x, y = num(), num()
        return (cur[0] + x, cur[1] + y) if rel else (x, y)
    while i < len(tokens):
        if tokens[i].isalpha():
            cmd = tokens[i]
            i += 1
        cmd = need(cmd, 'SVG path data before its first command')
        rel, op = cmd.islower(), cmd.upper()
        if op == 'Z':
            polys.append(pts)
            cur, pts = pts[0], []
            continue
        if op == 'M':
            cur = at(rel)
            pts = [cur]
            cmd = 'l' if rel else 'L'
        elif op == 'L':
            cur = at(rel)
            pts.append(cur)
        elif op == 'H':
            cur = (num() + (cur[0] if rel else 0), cur[1])
            pts.append(cur)
        elif op == 'V':
            cur = (cur[0], num() + (cur[1] if rel else 0))
            pts.append(cur)
        elif op in 'CQ':
            ctrl = [cur, *(at(rel) for _ in range(3 if op == 'C' else 2))]
            n = len(ctrl) - 1
            for k in range(1, 25):
                t = k / 24
                weights = [math.comb(n, m) * (1 - t)**(n - m) * t**m for m in range(n + 1)]
                pts.append(tuple(sum(w * p[a] for w, p in zip(weights, ctrl)) for a in (0, 1)))
            cur = pts[-1]
        elif op == 'A':
            rx, ry, phi, large, sweep = num(), num(), num(), num(), num()
            end = at(rel)
            pts += _arc(cur, rx, ry, phi, large, sweep, end)
            cur = pts[-1]
    return polys + ([pts] if pts else [])


def stroke(polys, width, closed=True):
    """Polylines' stroke, round joined and capped, as polygons a union fills."""
    r, out = width / 2, []
    circle_pts = lambda x, y: [(x + r * math.cos(a * math.pi / 8), y + r * math.sin(a * math.pi / 8)) for a in range(16)]
    for poly in polys:
        if not closed:
            out.append(circle_pts(*poly[0]))
        for (x0, y0), (x1, y1) in zip(poly, poly[1:] + (poly[:1] if closed else [])):
            n = math.hypot(x1 - x0, y1 - y0)
            if n:
                nx, ny = (y1 - y0) / n * r, (x0 - x1) / n * r
                out.append([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)])
            out.append(circle_pts(x1, y1))
    return out


def coverage(polys, box):
    """Each pixel's covered fraction of box (x, y, w, h), the polygons' union, each polygon even-odd."""
    x0, y0, w, h = box
    cov = [0.0] * (w * h)
    edged = [(min(y for _, y in poly), max(y for _, y in poly), list(zip(poly, poly[1:] + poly[:1]))) for poly in polys]
    for sub in range(h * SUB):
        y = y0 + (sub + 0.5) / SUB
        spans = []
        for top, foot, edges in edged:
            if top <= y < foot:
                xs = sorted(ax + (y - ay) * (bx - ax) / (by - ay) for (ax, ay), (bx, by) in edges if (ay <= y) != (by <= y))
                spans += zip(xs[::2], xs[1::2])
        spans.sort()
        row, end = sub // SUB * w, None
        for a, b in spans:
            if end is not None and a < end:
                a = end
            if end is None or b > end:
                end = b
            a, b = max(a - x0, 0), min(b - x0, w)
            if a >= b:
                continue
            first, last = int(a), math.ceil(b) - 1
            cov[row + first] += (min(b, first + 1) - a) / SUB
            if last > first:
                cov[row + last] += (b - last) / SUB
                cov[row + first + 1:row + last] = [c + 1 / SUB for c in cov[row + first + 1:row + last]]
    return cov


def laid(w, h, layers):
    """RGBA bytes: layers (coverage per pixel, paint(x, y) -> (0xRRGGBB, alpha 0 to 1)) source-over, straight alpha."""
    px = [(0.0, 0.0, 0.0, 0.0)] * (w * h)
    for cov, paint in layers:
        for i, c in enumerate(cov):
            if c:
                rgb, a = paint(i % w + 0.5, i // w + 0.5)
                a *= min(c, 1)
                r, g, b, d = px[i]
                out = a + d * (1 - a)
                px[i] = (*((v * d * (1 - a) + (rgb >> s & 255) * a) / out for v, s in ((r, 16), (g, 8), (b, 0))), out)
    return b''.join(bytes((round(r), round(g), round(b), round(a * 255))) for r, g, b, a in px)


def compose(box, layers):
    """box's RGBA bytes: layers (polygons, paint(x, y) -> (0xRRGGBB, alpha 0 to 1)) source-over, straight alpha."""
    x0, y0, w, h = box
    return laid(w, h, [(coverage(polys, box), lambda x, y, p=paint: p(x0 + x, y0 + y)) for polys, paint in layers])


def png(w, h, rgba):
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))
    rows = b''.join(b'\0' + rgba[y * 4 * w:(y + 1) * 4 * w] for y in range(h))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')


SORT = 'M0 0H16V2H0ZM0 5H11V7H0ZM0 10H6V12H0Z'
SORT_BOX = (0, 0, 16, 12)  # Songs' Sort, white as stock's glyphs: Light Mode flips it to the ink

# Home's pane (coverflow.c): original drawings in the note's coordinates. Each but the note is fitted into a 92 px box
# centred on PANE_CENTRE.
PANE_ICONS = {
    'note': 'M254 82.5 317 71.5V156A16 12.5 -12 1 1 308.5 145.5V101L262 109.5V165A17 12.5 -12 1 1 254 153.5Z',
    'folder': 'M230 92q0-6 6-6h24l8 9h43q6 0 6 6v60q0 6-6 6h-75q-6 0-6-6Z',
    'stack': 'M246 94h60v60h-60ZM228 104l14-4v48l-14-4ZM324 104l-14-4v48l14-4Z',
    'game': 'M251 96h44c16 0 25 15 27 35 2 17-3 28-11 28-7 0-11-6-16-13-3-4-6-6-11-6h-22c-5 0-8 2-11 6-5 7-9 13-16 13-8 0-13-11-11-28 2-20 11-35 27-35Z'
            'M243 109v9h-9v8h9v9h8v-9h9v-8h-9v-9ZM296 108a6 6 0 1 0 .01 0ZM284 120a6 6 0 1 0 .01 0Z',
    'wave': 'M273 113a11 11 0 1 0 .01 0ZM293.1 105.9A27 27 0 0 1 293.1 142.1L287.9 137.4A20 20 0 0 0 287.9 110.6Z'
            'M304.2 95.9A42 42 0 0 1 304.2 152.1L299.0 147.4A35 35 0 0 0 299.0 100.6ZM252.9 142.1A27 27 0 0 1 252.9 105.9L258.1 110.6A20 20 0 0 0 258.1 137.4Z'
            'M241.8 152.1A42 42 0 0 1 241.8 95.9L247.0 100.6A35 35 0 0 0 247.0 147.4Z',
    'gear': 'M313.7 140.8L309.6 148.4L296.3 147.3L291.3 151.4L289.8 164.7L281.6 167.2L273.0 157.0L266.6 156.4L256.2 164.7L248.6 160.6L249.7 147.3'
            'L245.6 142.3L232.3 140.8L229.8 132.6L240.0 124.0L240.6 117.6L232.3 107.2L236.4 99.6L249.7 100.7L254.7 96.6L256.2 83.3L264.4 80.8L273.0 91.0'
            'L279.4 91.6L289.8 83.3L297.4 87.4L296.3 100.7L300.4 105.7L313.7 107.2L316.2 115.4L306.0 124.0L305.4 130.4ZM273 108a16 16 0 1 0 .01 0Z'}
PANE_CENTRE, PANE_FIT = (278, 124), 92
ICON_BOX = (230, 76, 96, 96)
NOTE_BOX = (222, 66, 100, 115)


def icon(d, rgb):
    """A flat pane icon's RGBA bytes, fitted into PANE_FIT about PANE_CENTRE in rgb."""
    polys = path(d)
    xs, ys = [p[0] for poly in polys for p in poly], [p[1] for poly in polys for p in poly]
    k = min(PANE_FIT / (max(xs) - min(xs)), PANE_FIT / (max(ys) - min(ys)))
    cx, cy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    placed = [[(PANE_CENTRE[0] + k * (p[0] - cx), PANE_CENTRE[1] + k * (p[1] - cy)) for p in poly] for poly in polys]
    whole = [q for poly in placed for q in (*poly, poly[0], placed[0][0])]
    return compose(ICON_BOX, [([whole], lambda x, y: (rgb, 1))])


SPEAKER = 'M0 4.5h3.5L9 .5v13L3.5 9.5H0Z'
SPEAKER_ARCS = ('M12 4.5a3.5 3.5 0 0 1 0 5', 'M14.5 2.5a7 7 0 0 1 0 9', 'M17 .8a10 10 0 0 1 0 12.4')


def speaker(loud, rgb):
    """The speaker, with its three arcs when loud."""
    w = 22 if loud else 12
    arcs = [q for d in SPEAKER_ARCS for q in stroke(path(d), 1.5, closed=False)] if loud else []
    return png(w, 14, compose((0, 0, w, 14), [(path(SPEAKER) + arcs, lambda x, y: (rgb, 1))]))


@functools.cache
def classic_light_font():
    """The bold face's source (TeX Gyre Heros Bold), opened once a build."""
    return TTFont(CLASSIC_LIGHT_FONT_SRC, lazy=True)


def circle(cx, cy, r):
    return f'M{cx - r} {cy}A{r} {r} 0 1 1 {cx + r} {cy}A{r} {r} 0 1 1 {cx - r} {cy}Z'


def rounded_path(x, y, w, h, r):
    return (f'M{x + r} {y}H{x + w - r}A{r} {r} 0 0 1 {x + w} {y + r}V{y + h - r}A{r} {r} 0 0 1 {x + w - r} {y + h}'
            f'H{x + r}A{r} {r} 0 0 1 {x} {y + h - r}V{y + r}A{r} {r} 0 0 1 {x + r} {y}Z')


def faded(size, layers, opacity):
    """layers composed on a size px square, a PNG on clear, at opacity."""
    mark = bytearray(compose((0, 0, size, size), layers))
    mark[3::4] = bytes(round(a * opacity) for a in mark[3::4])
    return png(size, size, bytes(mark))


# Stock Quick Settings image names that represent an active/on state (QS_LIT in stock.h).
FLAT_LIT = ('wifiopen', 'btopen', 'keylockopen', 'highgain', 'lo', 'usbaudio', 'usbdac')


def qs_lit():
    """QS_LIT: the names whose button is on, NUL-separated, for quick_settings.c."""
    return ''.join(f'drop_{n}\\0' for n in FLAT_LIT)


# Coverage table per radius of the round boxes round_fill / round_ring draw a row at a time.
CORNERS = (2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 18, 26, 27)


def corner_cover(r):
    """A radius r corner's coverage out of 255, r rows of r pixels, the outermost first."""
    n = 16
    inside = lambda x, y: sum(math.hypot(r - x - (i + .5) / n, r - y - (j + .5) / n) <= r for i in range(n) for j in range(n))
    return bytes(round(inside(x, y) * 255 / n ** 2) for y in range(r) for x in range(r))


def corner_table():
    """The tables as a C initialiser, by radius."""
    rows = (f'[{r}] = (const unsigned char[]){{ {",".join(map(str, corner_cover(r)))} }}' for r in CORNERS)
    return '{ ' + ', '.join(rows) + ' }'


RATE_HEART = 'M16 28C6 20 2 15 2 9.6 2 2 12 0 16 7.2 20 0 30 2 30 9.6 30 15 26 20 16 28Z'


def ink(rgb, alpha):
    return lambda x, y: (rgb, alpha / 255)


def numeral(text, size, cx, cy):
    """text's outlines in the bold face as one even-odd polygon each glyph, centred on cx, baseline 3.3 / 9.5 of size under cy."""
    font = classic_light_font()
    glyphs, cmap, s = font.getGlyphSet(), font.getBestCmap(), size / font['head'].unitsPerEm
    x = cx - sum(glyphs[cmap[ord(c)]].width for c in text) * s / 2
    out = []
    for c in text:
        glyph = glyphs[cmap[ord(c)]]
        pen = SVGPathPen(glyphs, ntos=lambda v: f'{v:.3f}')
        glyph.draw(TransformPen(pen, (s, 0, 0, -s, x, cy + size * 3.3 / 9.5)))
        contours = path(pen.getCommands())
        out.append([q for one in contours for q in (*one, one[0], contours[0][0])])
        x += glyph.width * s
    return out


# Flat look images (FLAT_ART): solid shapes and round-ended strokes, final colours.
FLAT_ART = 'flat_'


def holed(d):
    """d's subpaths as one even-odd polygon: each joined from the first's start and back, those seams crossed twice."""
    subs = path(d)
    return [q for poly in subs for q in (*poly, poly[0], subs[0][0])]


def pane_glyph(name, size):
    """One of Home's pane icons, the same drawing, its larger side size px, about 0, 0."""
    polys = path(PANE_ICONS[name])
    xs, ys = [x for poly in polys for x, _ in poly], [y for poly in polys for _, y in poly]
    cx, cy, k = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, size / max(max(xs) - min(xs), max(ys) - min(ys))
    return ''.join('M' + 'L'.join(f'{(x - cx) * k:.2f} {(y - cy) * k:.2f}' for x, y in poly) + 'Z' for poly in polys)


FLAT_WEIGHT, FLAT_DIM, FLAT_BOX = 2.6, .45, 54


def sine(a):
    """Two waves of a sine a high either side of 0, x -13 to 13, as a path."""
    return 'M' + 'L'.join(f'{x / 4:.2f} {-a * math.sin(x / 4 * 2 * math.pi / 13):.2f}' for x in range(-52, 53))


NP_HEADS = ('M8.5 -10.2 13.5 -6 8.5 -1.8Z', 'M8.5 1.8 13.5 6 8.5 10.2Z')
NP_LOOP = ('M-11 -1V-2.5A3.5 3.5 0 0 1 -7.5 -6H9', 'M11 1V2.5A3.5 3.5 0 0 1 7.5 6H-9')
NP_TURNS = ('M8.5 -10.2 13.5 -6 8.5 -1.8Z', 'M-8.5 1.8 -13.5 6 -8.5 10.2Z')
FLAT_GLYPHS: dict[str, dict] = {
    'wifi': dict(line=('M-11.6 -4.3a18 18 0 0 1 23.2 0', 'M-6.4 1.4a10 10 0 0 1 12.8 0'), dots=((0, 8.4, 2.5),), w=2.9),
    'bt': dict(line=('M-5.6 -5.8 5.6 5.8 0 11.4V-11.4L5.6 -5.8-5.6 5.8',), w=2.3),
    'lock': dict(fill=(rounded_path(-8.5, -1.5, 17, 13, 3.4),), line=('M-5 -2v-4.2a5 5 0 0 1 10 0v4.2',)),
    'stick': dict(fill=(rounded_path(-6.5, -4.5, 13, 16.5, 3.2), rounded_path(-4, -12, 8, 6, 1.4))),
    'usbc': dict(fill=(rounded_path(-12, -5.5, 24, 11, 5.5) + rounded_path(-6.5, -1.4, 13, 2.8, 1.4),)),
    'usb': dict(fill=('M0 -13.6 -3.9 -7.6H3.9Z', rounded_path(4.3, -10.4, 4.6, 4.6, .8)),
                line=('M0 10V-8.4', 'M0 6 -6.6 1.2V-3.2', 'M0 2.4 6.6 -2.4V-6'), dots=((-6.6, -4.4, 2.5), (0, 10.4, 3)), w=2.3),
    'sl': dict(line=('M-8 -11V11', 'M0 -11V11', 'M8 -11V11'), dots=((-8, 4, 3.5), (0, -4.5, 3.5), (8, 5.5, 3.5)), w=2.3),
    'gear': dict(fill=(pane_glyph('gear', 27),)),
    'gain': dict(line=(sine(8),), w=2.3), 'gain_low': dict(line=(sine(3),), w=2.3),
    'phones': dict(fill=(rounded_path(-11.2, 1.5, 5.4, 9.5, 2.2), rounded_path(5.8, 1.5, 5.4, 9.5, 2.2)), line=('M-9 3.5v-3a9 9 0 0 1 18 0v3',), w=2.4),
    'sun': dict(dots=((0, 0, 4.2),), w=2,
                line=tuple(f'M{7.2 * math.cos(a * math.pi / 4):.2f} {7.2 * math.sin(a * math.pi / 4):.2f}L{10 * math.cos(a * math.pi / 4):.2f} {10 * math.sin(a * math.pi / 4):.2f}' for a in range(8))),
    'note': dict(fill=(pane_glyph('note', 28),)),
    'more': dict(dots=((-9, 0, 2.6), (0, 0, 2.6), (9, 0, 2.6))),
    'order': dict(line=('M-12 -6H9', 'M-12 6H9'), fill=NP_HEADS, w=2.3),
    'shuffle': dict(line=('M-12 -6H-7L5 6H9', 'M-12 6H-7L5 -6H9'), fill=NP_HEADS, w=2.3),
    'repeat': dict(line=NP_LOOP, fill=NP_TURNS, w=2.3),
    'repeat1': dict(line=NP_LOOP, fill=(*NP_TURNS, 'M-0.3 -3.4H1.5V3.4H-0.5V-1.3L-2 -0.7V-2.4Z'), w=2.3),
}
FLAT_INK = {'': 0xffffff, '_l': 0x1c1c1e}
FLAT_BUTTONS = {
    'wifi': ('wifi', 1), 'wifiopen': ('wifi', 1), 'bt': ('bt', 1), 'btopen': ('bt', 1), 'keylock': ('lock', 1), 'keylockopen': ('lock', 1),
    'lowgain': ('gain_low', 1), 'lowgaindisable': ('gain_low', FLAT_DIM), 'highgain': ('gain', 1), 'highgaindisable': ('gain', FLAT_DIM),
    'lo': ('phones', 1), 'po': ('phones', 1), 'sa': ('phones', 1),
    'usbstorage': ('stick', 1), 'usbaudio': ('usb', 1), 'usbdac': ('usbc', 1), 'playset': ('sl', 1), 'sysset': ('gear', 1),
}
FLAT_SUNS = {'dim': (24, .62), 'bright': (30, .95)}
FLAT_QUIET = {'_ql': 0x6e6e73, '_qd': 0x98989d}
MSG_BOX, MSG_SCALE = 84, 2.8
MSG_INK = {'l': 0x1c1c1e, 'd': 0xffffff}
CLOCK_PX = 110
CLOCK_FACE = {'l': (0xe9e9ec, 0x6e6e73), 'd': (0x2c2c2e, 0x98989d)}
NP_BOX, NP_MARKS, NP_HEART = 32, ('more', 'order', 'shuffle', 'repeat', 'repeat1'), .8
NP_QUIET = {'l': 0x6e6e73, 'd': 0x98989d}


def flat_glyph(glyph, rgb, size=FLAT_BOX, k=1):
    """A glyph's layers for compose on a size px square, its 0, 0 the centre, k times its drawing, in rgb."""
    g = FLAT_GLYPHS[glyph]
    at = lambda poly: [(size / 2 + x * k, size / 2 + y * k) for x, y in poly]
    lines = lambda ds: stroke([at(poly) for d in ds for poly in path(d)], g.get('w', FLAT_WEIGHT) * k, closed=False)
    polys = [at(holed(d)) for d in g.get('fill', ())] + lines(g.get('line', ()))
    polys += [at(poly) for x, y, r in g.get('dots', ()) for poly in path(circle(x, y, r))]
    return [(polys, lambda x, y: (rgb, 1))]


@functools.lru_cache(maxsize=None)
def flat_mark(glyph, opacity, rgb, size=FLAT_BOX, k=1):
    """One glyph, a PNG on clear, at opacity."""
    return faded(size, flat_glyph(glyph, rgb, size, k), opacity)


def clock_face(half):
    """Set Time's face without its hands, drawn on a -50..50 box: the disc, and 1 to 12 at r 39."""
    k = CLOCK_PX / 100
    fit = lambda polys: [[(CLOCK_PX / 2 + x * k, CLOCK_PX / 2 + y * k) for x, y in poly] for poly in polys]
    a = [i * math.pi / 6 for i in range(1, 13)]
    numerals = [q for i in range(12) for q in numeral(str(i + 1), 10, 39 * math.sin(a[i]), -39 * math.cos(a[i]))]
    rest, quiet = CLOCK_FACE[half]
    return png(CLOCK_PX, CLOCK_PX, compose((0, 0, CLOCK_PX, CLOCK_PX), [
        (fit(path('M-49.5 0A49.5 49.5 0 1 1 49.5 0A49.5 49.5 0 1 1 -49.5 0Z')), ink(rest, 255)),
        (fit(numerals), ink(quiet, 255))]))


def np_heart(on, rgb):
    """Now Playing's heart: NP_HEART of its size, in the middle of an NP_BOX square."""
    shape = [[(NP_BOX / 2 + (x - 16) * NP_HEART, NP_BOX / 2 + (y - 14.5) * NP_HEART) for x, y in poly] for poly in path(RATE_HEART)]
    return png(NP_BOX, NP_BOX, compose((0, 0, NP_BOX, NP_BOX), [((shape if on else []) + stroke(shape, 2.4 * NP_HEART), lambda x, y: (rgb, 1))]))


def flat_images():
    """The flat look's images, {name: PNG bytes}, under FLAT_ART."""
    out = {f'drop_{name}{k}': flat_mark(glyph, opacity, rgb) for name, (glyph, opacity) in FLAT_BUTTONS.items() for k, rgb in FLAT_INK.items()}
    for name, (px, k) in FLAT_SUNS.items():
        out |= {f'drop_{name}{q}': flat_mark('sun', 1, rgb, px, k) for q, rgb in (FLAT_INK if name == 'dim' else FLAT_INK | FLAT_QUIET).items()}
    out |= {f'msg_{name}_{half}': flat_mark(name, 1, rgb, MSG_BOX, MSG_SCALE) for name in ('usb', 'note') for half, rgb in MSG_INK.items()}
    out |= {f'clock_face_{half}': clock_face(half) for half in CLOCK_FACE}
    out |= {f'np_{name}_{half}': flat_mark(name, 1, rgb, NP_BOX) for name in NP_MARKS for half, rgb in MSG_INK.items()}
    out |= {f'np_more_q_{half}': flat_mark('more', 1, rgb, NP_BOX) for half, rgb in NP_QUIET.items()}
    out |= {f'np_heart_{state}_{half}': np_heart(state == 'on', rgb) for state in ('on', 'off') for half, rgb in MSG_INK.items()}
    out |= {f'pane_note{k}': png(*NOTE_BOX[2:], compose(NOTE_BOX, [(path(PANE_ICONS['note']), lambda x, y, c=rgb: (c, 1))]))
            for k, rgb in FLAT_INK.items()}
    out |= {f'spk_{loud}{q}': speaker(loud == 'loud', rgb) for loud in ('quiet', 'loud')
            for q, rgb in (FLAT_INK if loud == 'quiet' else FLAT_INK | FLAT_QUIET).items()}
    return {FLAT_ART + name: data for name, data in out.items()}


def images():
    """Q2 Neo's generated raster images, {name: PNG bytes}."""
    out = flat_images()
    out |= {f'{FLAT_ART}pane_icon_{name}{k}': png(*ICON_BOX[2:], icon(d, rgb))
            for name, d in PANE_ICONS.items() if name != 'note' for k, rgb in FLAT_INK.items()}
    out['sort_bars'] = png(*SORT_BOX[2:], compose(SORT_BOX, [(path(SORT), lambda x, y: (0xffffff, 1))]))
    return out
