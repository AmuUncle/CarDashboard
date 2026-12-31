"""Solve realistic parking trajectories for PLAN-042 (L1+L2).
Scale 21 px/m: car 4.6m x 1.8m = 96 x 38 px; wheelbase 2.7m = 57 px;
rear axle 27 px behind body centre; full-lock radius 78 px; half-lock 150 px.
Vertical bay 2.5m x 5.14m = 53 x 108; parallel bay 6.0m x 2.5m = 126 x 53;
angled bay 5.3m x 2.5m = 111 x 53; 0.5m gap = 10.5 px; 1.5m offset = 31.5 px.
"""
import math

D2R = math.pi / 180.0
CAR_L, CAR_W, HALF_WB = 96.0, 38.0, 27.0
R_FULL, R_HALF = 78.0, 150.0


def apply_rear(p, s, f=1.0):
    x, y, deg = p
    th0 = deg * D2R
    if s[0] == 'F':
        d = s[1] * f
        return (x + d * math.cos(th0), y + d * math.sin(th0), deg)
    if s[0] == 'S':
        d = s[1] * f
        return (x - d * math.cos(th0), y - d * math.sin(th0), deg)
    R, side, sweep = s[1], s[2], s[3]
    sd = 1.0 if side == 'R' else -1.0
    length = R * abs(sweep) * D2R * f
    th = th0 - sd * length / R
    cx = x + R * math.cos(th0 + sd * math.pi / 2)
    cy = y + R * math.sin(th0 + sd * math.pi / 2)
    return (cx + R * math.cos(th - sd * math.pi / 2),
            cy + R * math.sin(th - sd * math.pi / 2), th / D2R)


def centre(rear):
    r = rear[2] * D2R
    return (rear[0] + HALF_WB * math.cos(r), rear[1] + HALF_WB * math.sin(r), rear[2])


def seg_len(s):
    return s[1] if s[0] in ('F', 'S') else s[1] * abs(s[3]) * D2R


def compile_segs(start, segs):
    p, out, d = start, [], 0.0
    for s in segs:
        L = seg_len(s)
        en = apply_rear(p, s, 1.0)
        out.append(dict(s=s, st=p, en=en, L=L, t0=d, t1=d + L))
        p, d = en, d + L
    return (d, out)


def pose(comp, dist):
    total, recs = comp
    d = max(0.0, min(total, dist))
    i = next((k for k, r in enumerate(recs) if d <= r['t1'] + 1e-7), len(recs) - 1)
    r = recs[i]
    rear = apply_rear(r['st'], r['s'], (d - r['t0']) / r['L'] if r['L'] > 0 else 0.0)
    return centre(rear), rear, r['s'], i


def rect_poly(cx, cy, deg, w, h, pad=0.0):
    r = deg * D2R
    co, si = math.cos(r), math.sin(r)
    a, b = w / 2 + pad, h / 2 + pad
    return [(cx + u * co - v * si, cy + u * si + v * co)
            for u, v in [(a, b), (-a, b), (-a, -b), (a, -b)]]


def corners(c, pad=0.0):
    return rect_poly(c[0], c[1], c[2], CAR_L, CAR_W, pad)


def sat(poly_a, poly_b):
    for poly in (poly_a, poly_b):
        for i in range(len(poly)):
            x0, y0 = poly[i]
            x1, y1 = poly[(i + 1) % len(poly)]
            nx, ny = -(y1 - y0), (x1 - x0)
            pa = [x * nx + y * ny for x, y in poly_a]
            pb = [x * nx + y * ny for x, y in poly_b]
            if max(pa) <= min(pb) or max(pb) <= min(pa):
                return False
    return True


def newton(fn, x0, tol=1e-6, maxit=80, h=1e-4):
    x = list(x0)
    n = len(x)
    for _ in range(maxit):
        f = fn(*x)
        if max(abs(v) for v in f) < tol:
            return x
        J = []
        for j in range(n):
            xp = list(x); xp[j] += h
            fp = fn(*xp)
            J.append([(fp[i] - f[i]) / h for i in range(n)])
        # solve J^T dx = -f  (rows of J are d f / d x_j)
        A = [[J[j][i] for j in range(n)] + [-f[i]] for i in range(n)]
        for k in range(n):
            piv = max(range(k, n), key=lambda r: abs(A[r][k]))
            A[k], A[piv] = A[piv], A[k]
            if abs(A[k][k]) < 1e-12:
                raise ValueError('singular')
            for r in range(k + 1, n):
                fac = A[r][k] / A[k][k]
                for c in range(k, n + 1):
                    A[r][c] -= fac * A[k][c]
        dx = [0.0] * n
        for k in range(n - 1, -1, -1):
            dx[k] = (A[k][n] - sum(A[k][c] * dx[c] for c in range(k + 1, n))) / A[k][k]
        for j in range(n):
            x[j] -= max(-30.0, min(30.0, dx[j]))
    raise ValueError('no convergence: %r' % (f,))


def check(name, start, segs, obs, limits=None):
    comp = compile_segs(start, segs)
    total, recs = comp
    print('\n==', name, 'total=%.2f' % total)
    for r in recs:
        s = r['s']
        txt = ('%s(%.1f)' % (s[0], s[1])) if s[0] in ('F', 'S') else \
              ('%s(R=%.1f,%s,%.1fdeg)' % (s[0], s[1], s[2], s[3]))
        ce = centre(r['en'])
        print('   %-27s start_rear=(%6.1f,%6.1f,%5.1f) end_centre=(%6.1f,%6.1f,%5.1f) L=%6.2f'
              % (txt, r['st'][0], r['st'][1], r['st'][2], ce[0], ce[1], ce[2], r['L']))
    hits = []
    for i in range(801):
        d = total * i / 800
        c, rear, s, k = pose(comp, d)
        car = corners(c, pad=1.0)
        for label, (cx, cy, deg, w, h) in obs.items():
            if sat(car, rect_poly(cx, cy, deg, w, h, pad=1.0)):
                if not hits or hits[-1][0] != label:
                    hits.append((label, round(d, 1), round(c[0], 1), round(c[1], 1), round(c[2], 1)))
        if limits:
            xs = [p[0] for p in car]; ys = [p[1] for p in car]
            if limits[0] is not None and min(ys) < limits[0]:
                hits.append(('top', round(d, 1), round(min(ys), 1)))
            if limits[1] is not None and max(ys) > limits[1]:
                hits.append(('bottom', round(d, 1), round(max(ys), 1)))
    print('   collisions:', len(hits), hits[:8])
    return comp


def bisect(fn, lo, hi, iters=90):
    flo = fn(lo)
    for _ in range(iters):
        mid = (lo + hi) / 2
        fm = fn(mid)
        if (fm > 0) == (flo > 0):
            lo, flo = mid, fm
        else:
            hi = mid
    return (lo + hi) / 2


def vertical(sign, d1, R1=R_FULL, R2=R_HALF):
    """sign=-1 target above; +1 target below. d1 = first full-lock sweep (deg)."""
    ty = 190.0 if sign < 0 else 276.0
    mouth_y = 244.0 if sign < 0 else 222.0
    start_y = mouth_y + 31.5 + CAR_W / 2 if sign < 0 else mouth_y - 31.5 - CAR_W / 2
    side = 'L' if sign < 0 else 'R'
    F = 60.0

    probe = [('F', F), ('A', R1, side, d1), ('A', R2, side, 90.0 - d1)]
    c0 = pose(compile_segs((0.0 - F, start_y, 0.0), probe),
              sum(seg_len(x) for x in probe))[0]
    x_rev = 233.0 - c0[0]
    Ls = (c0[1] - ty) if sign < 0 else (ty - c0[1])
    start = (x_rev - F, start_y, 0.0)
    segs = [('F', F), ('A', R1, side, d1), ('A', R2, side, 90.0 - d1), ('S', Ls)]
    obs = {'left': (180, ty, 0, 38, 96), 'right': (286, ty, 0, 38, 96)}
    lim = (136.0, None) if sign < 0 else (None, 330.0)
    return start, segs, obs, lim, (mouth_y, start_y, d1, Ls, x_rev, R1, R2)


def parallel(sign, R1=70.0, R2=70.0, S1=4.0, F2=12.0):
    """0.5 m parallel-parking cue method: bay 148x53 (~7.05m x 2.5m), gap 0.5m.
       Start: mirror aligned with front car B-pillar; lock -> 45 deg -> straight
       until nose clears the front bumper line -> opposite lock -> straighten.
    """
    ty = 178.0 if sign < 0 else 288.0
    front = (351, ty, 0, 96, 38)
    back = (105, ty, 0, 96, 38)
    start_x = 313.0            # right mirror at +38 aligns B-pillar x=351
    start_y = ty + 48.5 if sign < 0 else ty - 48.5   # 0.5 m (10.5 px)车身净距
    side = 'L' if sign < 0 else 'R'
    anti = 'R' if sign < 0 else 'L'
    F = 60.0
    segs = [('F', F), ('A', R1, side, 45.0), ('S', S1), ('A', R2, anti, 45.0), ('F', F2)]
    start = (start_x - HALF_WB - F, start_y, 0.0)
    comp = compile_segs(start, segs)
    c1 = pose(comp, seg_len(segs[0]) + seg_len(segs[1]))[0]
    nose = c1[0] + CAR_L / 2 * math.cos(c1[2] * D2R)
    end = pose(comp, comp[0])[0]
    obs = {'front': front, 'back': back}
    return start, segs, obs, None, (start_x, start_y, nose, end)


def angled(tx=185.0, ty=215.0, y0=300.0):
    # target bay is the one closest to the lane; neighbours step along the bay-width normal (53 px)
    off = 53.0
    n1 = (tx + off * math.sin(D2R * 45), ty - off * math.cos(D2R * 45))
    n2 = (tx + 2 * off * math.sin(D2R * 45), ty - 2 * off * math.cos(D2R * 45))
    obs = {'far1': (n1[0], n1[1], 45, 96, 38), 'far2': (n2[0], n2[1], 45, 96, 38)}
    F = 60.0

    probe = [('F', F), ('A', R_FULL, 'L', 38.0), ('A', 140.0, 'L', 7.0)]
    c0 = pose(compile_segs((0.0 - F, y0, 0.0), probe), sum(seg_len(x) for x in probe))[0]
    # S runs at 45 deg: dx = dy = -S1/sqrt(2), so (x-y) is invariant in S.
    d_need = (tx - ty) - (c0[0] - c0[1])
    x_rev = d_need
    c1 = pose(compile_segs((x_rev - F, y0, 0.0), probe), sum(seg_len(x) for x in probe))[0]
    S1 = (c1[1] - ty) * math.sqrt(2.0)
    segs = [('F', F), ('A', R_FULL, 'L', 38.0), ('A', 140.0, 'L', 7.0), ('S', S1)]
    start = (x_rev - F, y0, 0.0)
    return start, segs, obs, None, (x_rev, y0, S1)


def hit_count(start, segs, obs):
    comp = compile_segs(start, segs)
    hits = 0
    for i in range(601):
        c = pose(comp, comp[0] * i / 600)[0]
        car = corners(c, pad=1.0)
        for label, (cx, cy, deg, w, h) in obs.items():
            if sat(car, rect_poly(cx, cy, deg, w, h, pad=1.0)):
                hits += 1
    return hits


if __name__ == '__main__':
    best = []
    for R1 in (78, 82, 85, 88, 90, 95, 100, 105):
        for R2 in (120, 150, 180, 220):
            for d1 in range(40, 76, 5):
                st, sg, ob, lm, info = vertical(-1, float(d1), float(R1), float(R2))
                if info[3] < 5.0 or info[4] > 420.0:
                    continue
                h = hit_count(st, sg, ob)
                if h == 0:
                    best.append((R1, R2, d1, info[3], info[4]))
    print('zero-collision vertical candidates:', len(best))
    for b in best[:20]:
        print('   R1=%d R2=%d d1=%d Ls=%.1f x_rev=%.1f' % b)
    pick = best[0] if best else (95, 150, 55, 5.0, 337.9)
    R1, R2, d1 = pick[0], pick[1], pick[2]
    check('左倒车入库', *vertical(-1, float(d1), float(R1), float(R2))[:4])
    check('右倒车入库', *vertical(+1, float(d1), float(R1), float(R2))[:4])
    check('左侧方位', *parallel(-1)[:4])
    print('   左侧方位 45deg nose x=%.1f (front bumper line 303), end=%s' %
          (parallel(-1)[4][2], tuple(round(v, 1) for v in parallel(-1)[4][3])))
    check('右侧方位', *parallel(+1)[:4])
    check('斜角倒车入库', *angled()[:4])
