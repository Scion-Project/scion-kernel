#!/usr/bin/env python3
"""gate img.py: perceptual checks of a screen picture against a reference (stdlib only).

Pictures are read small (W x H = 135 x 300 by default): on macOS through `sips` (PNG/JPEG -> BMP),
and binary PPM (P6) directly (the host tests use PPM, Linux CI has no sips).

Per region (the screen cut into named horizontal bands, see REGIONS) it measures:
  mean R, G, B (0-255), mean saturation (HSV S, 0-1), clip = share of pixels with a channel >= 250,
  black = share of pixels with luma < 10;
and over the whole picture the mean SSIM of the luma (8x8 windows, step 4).

  img.py metrics PIC                 -> JSON metrics
  img.py compare PIC REF THRESH.json -> JSON {ok, fails[], metrics, ref}; exit 0 ok / 1 fail
  img.py diff A B                    -> mean absolute difference 0-255 (the old imgdiff.py)
  img.py layout A B                  -> correlation (-1..1) of the two pictures' luma edge maps: the same icons,
                                        text and widgets in the same places, whatever the (dynamic) wallpaper does
  img.py screen PIC --home REF.. --lock REF..
                                     -> "home|lock|other home=X lock=Y": which screen PIC is (lib/common.sh screenok,
                                        the gesture guard): its best layout against each set of references
"""
import json, os, struct, subprocess, sys, tempfile

W, H = 135, 300
# name: (top, bottom) as a share of the height. The lock screen's clock and the poster's upper part are in "top".
REGIONS = {'status': (0.00, 0.05), 'top': (0.05, 0.45), 'mid': (0.45, 0.75), 'low': (0.75, 0.92), 'dock': (0.92, 1.00)}


def _ppm(path):
    b = open(path, 'rb').read()
    if not b.startswith(b'P6'):
        raise ValueError('not P6')
    parts, i = [], 2
    while len(parts) < 3:
        while b[i:i + 1].isspace():
            i += 1
        if b[i:i + 1] == b'#':
            while b[i:i + 1] != b'\n':
                i += 1
            continue
        j = i
        while not b[j:j + 1].isspace():
            j += 1
        parts.append(int(b[i:j])); i = j
    w, h, mx = parts; i += 1
    px = b[i:i + w * h * 3]
    return w, h, [tuple(px[k:k + 3]) for k in range(0, w * h * 3, 3)]


def _scale(w, h, px):
    """nearest-neighbour to W x H (PPM inputs of any size)."""
    if (w, h) == (W, H):
        return px
    return [px[(y * h // H) * w + (x * w // W)] for y in range(H) for x in range(W)]


def load(path):
    if path.endswith('.ppm') or open(path, 'rb').read(2) == b'P6':   # the host tests' pictures, whatever their name
        return _scale(*_ppm(path))
    t = tempfile.mktemp(suffix='.bmp')
    subprocess.run(['sips', '-s', 'format', 'bmp', '-z', str(H), str(W), path, '--out', t], capture_output=True, check=True)
    b = open(t, 'rb').read(); os.unlink(t)
    off = struct.unpack_from('<I', b, 10)[0]; w, h = struct.unpack_from('<ii', b, 18); bpp = struct.unpack_from('<H', b, 28)[0] // 8
    row = (w * bpp + 3) & ~3; out = []
    for yy in range(abs(h)):
        y = (abs(h) - 1 - yy) if h > 0 else yy          # BMP rows are bottom-up unless h < 0
        for x in range(w):
            p = off + y * row + x * bpp
            out.append((b[p + 2], b[p + 1], b[p]))      # BGR -> RGB
    return _scale(w, abs(h), out)


def luma(p):
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]


def metrics(px):
    out = {}
    for name, (a, b) in REGIONS.items():
        rows = range(int(a * H), int(b * H)); n = 0; s = [0, 0, 0]; sat = 0.0; clip = 0; blk = 0
        for y in rows:
            for x in range(W):
                p = px[y * W + x]; n += 1
                for c in range(3):
                    s[c] += p[c]
                mx, mn = max(p), min(p)
                sat += (mx - mn) / mx if mx else 0.0
                clip += mx >= 250
                blk += luma(p) < 10
        out[name] = dict(r=s[0] / n, g=s[1] / n, b=s[2] / n, sat=sat / n, clip=clip / n, black=blk / n)
    return out


def ssim(a, b, win=8, step=4):
    la = [luma(p) for p in a]; lb = [luma(p) for p in b]
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2; tot = 0.0; k = 0
    for y0 in range(0, H - win + 1, step):
        for x0 in range(0, W - win + 1, step):
            xa = [la[(y0 + y) * W + x0 + x] for y in range(win) for x in range(win)]
            xb = [lb[(y0 + y) * W + x0 + x] for y in range(win) for x in range(win)]
            n = len(xa); ma = sum(xa) / n; mb = sum(xb) / n
            va = sum((v - ma) ** 2 for v in xa) / n; vb = sum((v - mb) ** 2 for v in xb) / n
            cv = sum((p - ma) * (q - mb) for p, q in zip(xa, xb)) / n
            tot += ((2 * ma * mb + c1) * (2 * cv + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2)); k += 1
    return tot / k


def edges(px):
    """|dx| + |dy| of the luma; a smooth wallpaper (and a change in its brightness) gives ~0."""
    l = [luma(p) for p in px]; out = []
    for y in range(H - 1):
        for x in range(W - 1):
            i = y * W + x
            out.append(abs(l[i + 1] - l[i]) + abs(l[i + W] - l[i]))
    return out


def layout(a, b):
    ea, eb = edges(a), edges(b); n = len(ea); ma = sum(ea) / n; mb = sum(eb) / n
    cv = sum((p - ma) * (q - mb) for p, q in zip(ea, eb))
    va = sum((p - ma) ** 2 for p in ea); vb = sum((q - mb) ** 2 for q in eb)
    return cv / (va * vb) ** 0.5 if va and vb else 0.0


# screen(): Home is Home at layout >= HOME_MIN (fps.sh's limit: Home vs Home 0.83-0.99, Today/page 2/apps <= 0.31). The
# lock screen is lock at layout >= LOCK_MIN against a lock reference when it matches no Home better. Only "home" lets a
# gesture through (lib/common.sh): "other" (an app, a sheet, an unrecognised lock screen) is never taken as unlocked.
HOME_MIN, LOCK_MIN = 0.6, 0.45


def screen(pic, homes, locks):
    a = load(pic)
    h = max([layout(a, load(r)) for r in homes] or [0.0]); k = max([layout(a, load(r)) for r in locks] or [0.0])
    st = 'lock' if k >= LOCK_MIN and k >= h else 'home' if h >= HOME_MIN else 'other'
    return st, h, k


def compare(pic, ref, th):
    """th: {"ssim_min": x, "regions": {"top": {"mean_delta": d, "sat_delta": s, "clip_delta": c, "black_delta": k,
            "clip_max": abs, "mean_max": abs}, "*": {...}}} ; a region not named takes "*"."""
    a, b = load(pic), load(ref); ma, mb = metrics(a), metrics(b); fails = []
    sv = ssim(a, b)
    if sv < th.get('ssim_min', 0):
        fails.append('ssim %.3f < %.3f' % (sv, th['ssim_min']))
    for name in REGIONS:
        t = dict(th.get('regions', {}).get('*', {}), **th.get('regions', {}).get(name, {}))
        x, r = ma[name], mb[name]
        for c in 'rgb':
            if 'mean_delta' in t and abs(x[c] - r[c]) > t['mean_delta']:
                fails.append('%s mean %s %.0f vs ref %.0f (> %s)' % (name, c, x[c], r[c], t['mean_delta']))
        mean = (x['r'] + x['g'] + x['b']) / 3
        for k, key in (('sat', 'sat_delta'), ('clip', 'clip_delta'), ('black', 'black_delta')):
            if key in t and abs(x[k] - r[k]) > t[key]:
                fails.append('%s %s %.3f vs ref %.3f (> %s)' % (name, k, x[k], r[k], t[key]))
        if 'clip_max' in t and x['clip'] > t['clip_max']:
            fails.append('%s clip %.3f > absolute %.3f (blown-out highlights)' % (name, x['clip'], t['clip_max']))
        if 'mean_max' in t and mean > t['mean_max']:
            fails.append('%s mean %.0f > absolute %.0f (washed out)' % (name, mean, t['mean_max']))
        if 'black_max' in t and x['black'] > t['black_max']:
            fails.append('%s black %.3f > absolute %.3f (black widgets/areas)' % (name, x['black'], t['black_max']))
    return dict(ok=not fails, fails=fails, ssim=sv, metrics=ma, ref=mb)


if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'metrics':
        print(json.dumps(metrics(load(sys.argv[2])), indent=1))
    elif cmd == 'diff':
        a, b = load(sys.argv[2]), load(sys.argv[3])
        print('%.1f' % (sum(abs(p[c] - q[c]) for p, q in zip(a, b) for c in range(3)) / (3 * len(a))))
    elif cmd == 'layout':
        print('%.3f' % layout(load(sys.argv[2]), load(sys.argv[3])))
    elif cmd == 'screen':
        refs = {'--home': [], '--lock': []}; cur = None
        for v in sys.argv[3:]:
            if v in refs:
                cur = v
            elif cur and os.path.exists(v):
                refs[cur].append(v)
        st, h, k = screen(sys.argv[2], refs['--home'], refs['--lock'])
        print('%s home=%.3f lock=%.3f homerefs=%d lockrefs=%d' % (st, h, k, len(refs['--home']), len(refs['--lock'])))
    elif cmd == 'compare':
        th = json.load(open(sys.argv[4]))
        r = compare(sys.argv[2], sys.argv[3], th)
        print(json.dumps(r, indent=1)); sys.exit(0 if r['ok'] else 1)
    else:
        sys.exit(__doc__)
