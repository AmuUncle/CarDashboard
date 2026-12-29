#!/usr/bin/env python3
"""One-key figOS app-icon generator (PNG form).

Every app's launcher artwork is a full-bleed disc PNG. Drop the PNGs in res/icons/ named after their app
(res/icons/navigate.png → apps/navigate/navigate_icon.c, symbol NAVIGATE_ICON) and run this to (re)build them all:

  uv run --with Pillow python tools/gen-res-icons.py            # every res/icons/<app>.png
  uv run --with Pillow python tools/gen-res-icons.py --only navigate

It emits the same colour-form fig_app_icon_t as tools/gen-app-icons.py's colour_generate(): one shared palette
(index 0 is the disc's colour) and, per disc size (128/92/66/48/36), the art's palette indices cropped to its bounding
box. The OS draws the analytic antialiased disc, then resamples these indices bilinearly, so an icon scales smoothly.

Rules of the road:
- Apps whose icons tools/gen-app-icons.py owns (the reference set below, built from design/round-shell/icons/*.svg
  with resvg, flat + hd forms) are skipped: overwriting their *_icon.c detaches it from its SVG and fails
  `make test`'s --check. Only apps outside that list are generated from res/icons.
- The disc colour defaults to the modal colour of the ring just inside the PNG's disc edge (a full-bleed icon leaves
  that ring to the disc itself; the whole-image mode would pick a big artwork blob instead). Override per app with
  res/icons/_disc.txt: lines of `name 0xRRGGBB`.

The outputs are committed (a build needs no Pillow); each records its PNG's hash.
"""
import argparse, hashlib, os, sys

try:
    from PIL import Image
except ImportError:
    sys.exit('needs Pillow: run `uv run --with Pillow python tools/gen-res-icons.py`')

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICONS = os.path.join(ROOT, 'res', 'icons')
APPS = os.path.join(ROOT, 'apps')
SIZES = (128, 92, 66, 48, 36)
# owned by tools/gen-app-icons.py (SVG + resvg, flat/hd): never overwritten from res/icons
SVG_OWNED = {'timer', 'pomodoro', 'tiles', 'level', 'weather', 'controller', 'lamp', 'notes', 'orbit', 'playground', 'tiltmaze'}


def read_disc_overrides():
    out = {}
    p = os.path.join(ICONS, '_disc.txt')
    if os.path.exists(p):
        for line in open(p, encoding='utf-8'):
            line = line.split('#', 1)[0].strip()
            if not line: continue
            parts = line.split()
            if len(parts) == 2:
                out[parts[0]] = int(parts[1], 16)
    return out


def disc_of(im, forced):
    """The disc's colour: an explicit override, else the modal colour of the ring just inside the disc's edge (the
    OS leaves that ring to the disc; a whole-image mode would instead pick the art), else the most common opaque colour."""
    if forced is not None: return forced
    w, h = im.size
    ccx, ccy, rr = (w - 1) / 2.0, (h - 1) / 2.0, min(w, h) / 2.0
    px = im.load()
    counts = {}
    for y in range(h):
        for x in range(w):
            d = ((x - ccx) ** 2 + (y - ccy) ** 2) ** 0.5
            if not (0.86 * rr <= d <= 0.98 * rr): continue
            c = px[x, y]
            if len(c) == 4 and c[3] == 255:
                k = (c[0], c[1], c[2]); counts[k] = counts.get(k, 0) + 1
    if not counts:                                   # no ring pixels opaque: fall back to the whole-image mode
        for n, c in (im.getcolors(w * h + 1) or []):
            if len(c) == 4 and c[3] == 255: counts[c[:3]] = n
    if not counts: return 0x2b2930
    r, g, b = max(counts, key=counts.get)
    return r << 16 | g << 8 | b


def one_size(im, s, dc):
    """One disc size: (RGB bytes of the art flattened over the disc, a changed-mask, its bounding box)."""
    dr, dg, db = dc >> 16 & 255, dc >> 8 & 255, dc & 255
    small = im.resize((s, s), Image.LANCZOS)
    bg = Image.new('RGBA', (s, s), (dr, dg, db, 255))
    flat = Image.alpha_composite(bg, small).convert('RGB')
    sa = small.getchannel('A')
    fb, ab = flat.load(), sa.load()
    c0 = s / 2.0
    r_in = c0 - 1.25 * 192.0 / s            # the art stops a hair inside the disc: its edge stays the OS's
    mask = Image.new('L', (s, s), 0)
    mb = mask.load()
    for y in range(s):
        for x in range(s):
            dx, dy = x + 0.5 - c0, y + 0.5 - c0
            if dx * dx + dy * dy > r_in * r_in: continue          # outside the disc: leave the OS's circle
            a = ab[x, y]
            if a <= 5: continue
            r, g, b = fb[x, y]
            if max(abs(r - dr), abs(g - dg), abs(b - db)) > 2:
                mb[x, y] = 255
    box = mask.getbbox()
    if not box: return None
    x0, y0, x1, y1 = box
    x0, y0 = max(x0 - 1, 0), max(y0 - 1, 0)
    x1, y1 = min(x1 + 1, s), min(y1 + 1, s)
    return (flat.crop((x0, y0, x1, y1)), mask.crop((x0, y0, x1, y1)), (s, x0, y0, x1 - x0, y1 - y0))


def generate(png, out, symbol, forced_disc):
    im = Image.open(png).convert('RGBA')
    dc = disc_of(im, forced_disc)
    if max(dc >> 16 & 255, dc >> 8 & 255, dc & 255) < 0x24:
        sys.exit(f'{png}: the disc #{dc:06x} is near-black; it vanishes on the launcher (set res/icons/_disc.txt)')
    built = []
    for s in SIZES:
        r = one_size(im, s, dc)
        if not r: sys.exit(f'{png}: nothing drawn at {s} px (all equals the disc)')
        built.append(r)
    # one palette for every size: all the crops in one sheet, quantised together (no dither — bilinear smooths)
    H = sum(f.height for f, _m, _b in built); W = max(f.width for f, _m, _b in built)
    sheet = Image.new('RGB', (W, H), (dc >> 16 & 255, dc >> 8 & 255, dc & 255))
    yy = 0
    for f, _m, _b in built: sheet.paste(f, (0, yy)); yy += f.height
    q = sheet.quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    qp = q.getpalette()[:3 * 255]
    pal = [dc] + [qp[3 * i] << 16 | qp[3 * i + 1] << 8 | qp[3 * i + 2] for i in range(len(qp) // 3)]
    used = sorted(set(q.tobytes()))
    remap = {old: i + 1 for i, old in enumerate(used)}
    pal = [dc] + [pal[1 + old] for old in used]

    lines = [f'// generated from res/icons/{os.path.basename(png)} (sha256 {hashlib.sha256(open(png, "rb").read()).hexdigest()[:16]})'
             f' by tools/gen-res-icons.py; do not edit; run the tool again', '#include "figos.h"', '']
    lines.append(f'static const uint32_t PAL[{len(pal)}] = {{')
    for i in range(0, len(pal), 8):
        lines.append('    ' + ','.join(f'0x{v:06x}' for v in pal[i:i + 8]) + ',')
    lines.append('};')
    total, entries, yy = len(pal) * 4, [], 0
    for (f, m, (s, x, y, w, h)) in built:
        idx = q.crop((0, yy, w, yy + h)).tobytes(); yy += h
        a = m.tobytes()
        px = bytes(0 if a[i] == 0 else remap[idx[i]] for i in range(w * h))   # untouched by the art: the disc itself
        total += len(px)
        sym = f'C{s}'
        lines.append(f'static const uint8_t {sym}[{len(px)}] = {{   // {w} x {h} at ({x}, {y})')
        for i in range(0, len(px), 24):
            lines.append('    ' + ','.join(f'0x{v:02x}' for v in px[i:i + 24]) + ',')
        lines.append('};')
        entries.append(f'{{ {s}, {{ {x}, {y}, {w}, {h}, {sym} }} }}')
    lines += ['', f'const fig_app_icon_t {symbol} = {{ .n = 0, .disc = 0x{dc:06x}, '
              f'.pal = PAL, .npal = {len(pal)}, .nc = {len(SIZES)},',
              '    .img = { ' + ',\n             '.join(entries) + ' } };', '']
    with open(out, 'w', newline='\n') as f: f.write('\n'.join(lines))
    return len(pal), total / 1024.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', help='just this app name (a res/icons/<name>.png)')
    ap.add_argument('--as', dest='alias', help='emit into apps/<alias>/<alias>_icon.c as <ALIAS>_ICON instead of the PNG name')
    ap.add_argument('--force', action='store_true', help='also regenerate icons of SVG-owned apps (breaks gen-app-icons --check)')
    ap.add_argument('--icons', default=ICONS)
    ap.add_argument('--apps', default=APPS)
    a = ap.parse_args()
    if not os.path.isdir(a.icons): sys.exit(f'no icons dir: {a.icons}')
    overrides = read_disc_overrides()
    pngs = sorted(f for f in os.listdir(a.icons) if f.lower().endswith('.png') and not f.startswith('_'))
    if not pngs: sys.exit(f'no PNGs in {a.icons}')
    made = 0
    for fn in pngs:
        name = os.path.splitext(fn)[0]
        if a.only and name != a.only: continue
        if not a.force and name in SVG_OWNED:
            print(f'skip {name}: owned by tools/gen-app-icons.py (SVG)'); continue
        out_name = a.alias if a.alias else name
        app_dir = os.path.join(a.apps, out_name)
        if not os.path.isdir(app_dir):
            print(f'skip {out_name}: no apps/{out_name} folder'); continue
        out = os.path.join(app_dir, f'{out_name}_icon.c')
        symbol = out_name.upper() + '_ICON'
        ncol, kb = generate(os.path.join(a.icons, fn), out, symbol, overrides.get(out_name))
        print(f'{name} -> {out_name}: apps/{out_name}/{out_name}_icon.c  {symbol}  {ncol} colours, {kb:.1f} KB')
        made += 1
    if not made: sys.exit('nothing generated (check --only / the res/icons names)')


if __name__ == '__main__':
    main()
