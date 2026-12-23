#!/usr/bin/env python3
"""A PNG → figOS app-icon (.c) generator, pure stdlib (no Pillow, no resvg).

It emits the same colour-form fig_app_icon_t that tools/gen-app-icons.py's colour_generate() writes: one shared
palette (index 0 is the disc's colour), and per disc size (128/92/66/48/36) the art's palette indices cropped to its
bounding box. The OS draws the analytic disc and resamples these indices bilinearly, so an icon scales smoothly.

Unlike gen-app-icons.py (which renders an SVG through resvg), this reads a full-bleed disc PNG directly — the "local
PNG quantizer" the reference apps' *_icon.c headers mention. A product app points it at its own artwork:

  python tools/png2icon.py IN.png OUT.c SYMBOL [--disc 0xRRGGBB]

The disc colour defaults to the PNG's most common opaque colour (a flat icon's background); override it when the
artwork has no single flat disc.
"""
import argparse, hashlib, os, struct, sys, zlib

SIZES = (128, 92, 66, 48, 36)


def decode_png(path):
    """A non-interlaced, 8-bit PNG as (w, h, bytearray RGBA). Handles greyscale/RGB/RGBA/palette."""
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n': sys.exit(f'{path}: not a PNG')
    i, idat, w = 8, b'', None
    plte = trns = None
    while i < len(d):
        ln = struct.unpack('>I', d[i:i + 4])[0]; typ = d[i + 4:i + 8]
        body = d[i + 8:i + 8 + ln]
        if typ == b'IHDR':
            width, height, depth, ctype, _c, _f, inter = struct.unpack('>IIBBBBB', body[:13])
            if depth != 8 or inter != 0: sys.exit(f'{path}: only 8-bit non-interlaced PNG is supported')
            w, h, ct = width, height, ctype
        elif typ == b'PLTE': plte = body
        elif typ == b'tRNS': trns = body
        elif typ == b'IDAT': idat += body
        elif typ == b'IEND': break
        i += 12 + ln
    raw = zlib.decompress(idat)
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    stride = w * ch
    pos = 0
    prev = bytearray(stride)
    out = bytearray(w * h * 4)
    for y in range(h):
        ft = raw[pos]; pos += 1
        line = bytearray(raw[pos:pos + stride]); pos += stride
        if ft == 1:
            for x in range(ch, stride): line[x] = (line[x] + line[x - ch]) & 255
        elif ft == 2:
            for x in range(stride): line[x] = (line[x] + prev[x]) & 255
        elif ft == 3:
            for x in range(stride):
                a = line[x - ch] if x >= ch else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 255
        elif ft == 4:
            for x in range(stride):
                a = line[x - ch] if x >= ch else 0
                b = prev[x]; c = prev[x - ch] if x >= ch else 0
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 255
        for x in range(w):
            if ct == 6: r, g, b, a = line[x * 4:x * 4 + 4]
            elif ct == 2: r, g, b = line[x * 3:x * 3 + 3]; a = 255
            elif ct == 0: r = g = b = line[x]; a = 255
            elif ct == 4: r = g = b = line[x * 2]; a = line[x * 2 + 1]
            else:  # palette
                idx = line[x]; r, g, b = plte[idx * 3:idx * 3 + 3]
                a = trns[idx] if trns and idx < len(trns) else 255
            o = (y * w + x) * 4
            out[o:o + 4] = bytes((r, g, b, a))
        prev = line
    return w, h, out


def downsample(w, h, src, s, disc):
    """Box-average to s×s, composited over the disc colour: a list of (r, g, b) and a parallel changed[] flag."""
    flat, changed = [], []
    for ty in range(s):
        y0, y1 = ty * h // s, max(ty * h // s + 1, (ty + 1) * h // s)
        for tx in range(s):
            x0, x1 = tx * w // s, max(tx * w // s + 1, (tx + 1) * w // s)
            rs = gs = bs = asum = 0
            for yy in range(y0, y1):
                row = yy * w
                for xx in range(x0, x1):
                    o = (row + xx) * 4
                    a = src[o + 3]
                    rs += src[o] * a; gs += src[o + 1] * a; bs += src[o + 2] * a; asum += a
            if asum == 0:
                flat.append(disc); changed.append(False); continue
            r = rs // asum; g = gs // asum; b = bs // asum
            al = asum / ((y1 - y0) * (x1 - x0) * 255.0)
            cr = round(r * al + disc[0] * (1 - al))
            cg = round(g * al + disc[1] * (1 - al))
            cb = round(b * al + disc[2] * (1 - al))
            flat.append((cr, cg, cb))
            changed.append(al > 0.02 and max(abs(cr - disc[0]), abs(cg - disc[1]), abs(cb - disc[2])) > 2)
    return flat, changed


def bbox(changed, s):
    xs, ys = [], []
    for y in range(s):
        for x in range(s):
            if changed[y * s + x]: xs.append(x); ys.append(y)
    if not xs: return None
    x0, x1 = max(min(xs) - 1, 0), min(max(xs) + 2, s)
    y0, y1 = max(min(ys) - 1, 0), min(max(ys) + 2, s)
    return x0, y0, x1 - x0, y1 - y0


def median_cut(points, counts, k):
    """k palette colours by splitting the box with the widest channel range at its weighted median."""
    boxes = [list(range(len(points)))]
    while len(boxes) < k:
        best, best_range, best_ch = None, -1, 0
        for bx in boxes:
            if len(bx) < 2: continue
            for ch in range(3):
                lo = min(points[i][ch] for i in bx); hi = max(points[i][ch] for i in bx)
                if hi - lo > best_range: best_range, best, best_ch = hi - lo, bx, ch
        if best is None: break
        best.sort(key=lambda i: points[i][best_ch])
        half = sum(counts[i] for i in best) // 2
        run = 0; cut = 0
        for n, i in enumerate(best):
            run += counts[i]
            if run >= half: cut = n + 1; break
        cut = max(1, min(cut, len(best) - 1))
        boxes.remove(best); boxes.append(best[:cut]); boxes.append(best[cut:])
    pal = []
    for bx in boxes:
        rw = gw = bw = tw = 0
        for i in bx:
            tw += counts[i]; rw += points[i][0] * counts[i]; gw += points[i][1] * counts[i]; bw += points[i][2] * counts[i]
        pal.append((rw // tw, gw // tw, bw // tw) if tw else (0, 0, 0))
    return pal


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('png'); ap.add_argument('out'); ap.add_argument('symbol')
    ap.add_argument('--disc')
    a = ap.parse_args()
    w, h, src = decode_png(a.png)

    # the disc colour: an explicit --disc, else the most common fully-opaque colour (a flat icon's background).
    if a.disc:
        dv = int(a.disc, 16); disc = (dv >> 16 & 255, dv >> 8 & 255, dv & 255)
    else:
        seen = {}
        for p in range(0, len(src), 4):
            if src[p + 3] == 255:
                c = (src[p], src[p + 1], src[p + 2]); seen[c] = seen.get(c, 0) + 1
        disc = max(seen, key=seen.get) if seen else (0x2b, 0x29, 0x30)
    if max(disc) < 0x24: sys.exit(f'{a.png}: the disc is near-black (#{disc[0]:02x}{disc[1]:02x}{disc[2]:02x}); pass --disc')

    per = [(s, *bbox(*reversed(down := downsample(w, h, src, s, disc)))[:1], down) for s in SIZES]  # placeholder
    per = []
    for s in SIZES:
        flat, changed = downsample(w, h, src, s, disc)
        bb = bbox(changed, s)
        if not bb: sys.exit(f'{a.png}: nothing drawn at {s} px (all equals the disc)')
        per.append((s, flat, changed, bb))

    pts, cnts, owner = [], {}, [], []      # one shared palette over every size's changed pixels
    for si, (s, flat, changed, (x0, y0, bw, bh)) in enumerate(per):
        for yy in range(bh):
            for xx in range(bw):
                if changed[(y0 + yy) * s + (x0 + xx)]:
                    c = flat[(y0 + yy) * s + (x0 + xx)]
                    if c not in cnts: cnts[c] = 0; pts.append(c)
                    cnts[c] += 1
    pal = median_cut(pts, [cnts[p] for p in pts], min(254, len(pts)))
    # index 0 is reserved for the disc; the palette holds the rest.
    used = sorted(set(tuple(p) for p in pal))
    remap = {}
    final_pal = [disc]
    for c in used:
        remap[c] = len(final_pal); final_pal.append(c)
    # nearest palette entry per distinct colour (index 0 = disc handled separately).
    def nearest(c):
        best, bd = 0, 1 << 30
        for n, p in enumerate(final_pal):
            if n == 0: continue
            dd = (p[0] - c[0]) ** 2 + (p[1] - c[1]) ** 2 + (p[2] - c[2]) ** 2
            if dd < bd: bd, best = dd, n
        return best
    lookup = {c: nearest(c) for c in used}

    lines = [f'// generated from {os.path.basename(a.png)} (sha256 {hashlib.sha256(open(a.png, "rb").read()).hexdigest()[:16]})'
             f' by tools/png2icon.py; do not edit', '#include "figos.h"', '']
    lines.append(f'static const uint32_t PAL[{len(final_pal)}] = {{')
    for i in range(0, len(final_pal), 8):
        lines.append('    ' + ','.join(f'0x{v:06x}' for v in final_pal[i:i + 8]) + ',')
    lines.append('};')
    entries = []
    for s, flat, changed, (x0, y0, bw, bh) in per:
        px = []
        for yy in range(bh):
            for xx in range(bw):
                idx = (y0 + yy) * s + (x0 + xx)
                px.append(0 if not changed[idx] else lookup[tuple(flat[idx])])
        sym = f'C{s}'
        lines.append(f'static const uint8_t {sym}[{len(px)}] = {{   // {bw} x {bh} at ({x0}, {y0})')
        for i in range(0, len(px), 24):
            lines.append('    ' + ','.join(f'0x{v:02x}' for v in px[i:i + 24]) + ',')
        lines.append('};')
        entries.append(f'{{ {s}, {{ {x0}, {y0}, {bw}, {bh}, {sym} }} }}')
    dc = disc[0] << 16 | disc[1] << 8 | disc[2]
    lines += ['', f'const fig_app_icon_t {a.symbol} = {{ .n = 0, .disc = 0x{dc:06x}, '
              f'.pal = PAL, .npal = {len(final_pal)}, .nc = {len(SIZES)},',
              '    .img = { ' + ',\n             '.join(entries) + ' } };', '']
    open(a.out, 'w', newline='\n').write('\n'.join(lines))
    print(f'{a.symbol}: {a.out}  disc #{dc:06x}  {len(final_pal)} colours')


if __name__ == '__main__':
    main()
