#!/usr/bin/env python3
"""Generate src/gui/hd/VfdLedSvgData.h from the replacement VFD/LED SVGs.

Source of truth: assets/ui/vfd-character-replace.svg and assets/ui/led-digit-replace.svg.
Edit those SVGs, then run this script and rebuild.

The core segment paths (g193 for VFD, g62 for LED) are flattened to polygons. Glow is
approximated at render time; geometry is preserved from the SVG paths.
"""
import math, os, re, xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NS = {'svg': 'http://www.w3.org/2000/svg'}
SVGNS = 'http://www.w3.org/2000/svg'


def parse_path(d):
    toks = re.findall(r'[MmCcLlHhVvZzSsQqTtAa]|[-+]?\d*\.?\d+(?:[eE][-+]?\d+)?', d)
    cmds = []
    i = 0
    while i < len(toks):
        t = toks[i]
        if re.match(r'[A-Za-z]', t):
            cmd = t; i += 1; nums = []
            while i < len(toks) and not re.match(r'[A-Za-z]', toks[i]):
                nums.append(float(toks[i])); i += 1
            cmds.append((cmd, nums))
        else:
            i += 1
    return cmds


def cubic(p0, p1, p2, p3, t):
    mt = 1 - t
    x = mt*mt*mt*p0[0] + 3*mt*mt*t*p1[0] + 3*mt*t*t*p2[0] + t*t*t*p3[0]
    y = mt*mt*mt*p0[1] + 3*mt*mt*t*p1[1] + 3*mt*t*t*p2[1] + t*t*t*p3[1]
    return (x, y)


def flatten_cmds(cmds, steps=24):
    pts = []; cur = (0.0, 0.0); start = (0.0, 0.0)
    prev_c2 = None; prev_q1 = None
    def add(p):
        if not pts or abs(pts[-1][0]-p[0]) > 1e-5 or abs(pts[-1][1]-p[1]) > 1e-5:
            pts.append(p)
    for cmd, nums in cmds:
        rel = cmd.islower(); C = cmd.upper()
        if C == 'M':
            for j in range(0, len(nums), 2):
                x, y = nums[j], nums[j+1]
                if rel: x += cur[0]; y += cur[1]
                cur = (x, y)
                if j == 0: start = cur; add(cur)
                else: add(cur)
            prev_c2 = prev_q1 = None
        elif C == 'C':
            for j in range(0, len(nums), 6):
                p1 = (nums[j] + (cur[0] if rel else 0), nums[j+1] + (cur[1] if rel else 0))
                p2 = (nums[j+2] + (cur[0] if rel else 0), nums[j+3] + (cur[1] if rel else 0))
                p3 = (nums[j+4] + (cur[0] if rel else 0), nums[j+5] + (cur[1] if rel else 0))
                for s in range(1, steps+1): add(cubic(cur, p1, p2, p3, s/steps))
                cur = p3; prev_c2 = p2; prev_q1 = None
        elif C == 'S':
            for j in range(0, len(nums), 4):
                if prev_c2 is not None:
                    p1 = (2*cur[0]-prev_c2[0], 2*cur[1]-prev_c2[1])
                else:
                    p1 = cur
                p2 = (nums[j] + (cur[0] if rel else 0), nums[j+1] + (cur[1] if rel else 0))
                p3 = (nums[j+2] + (cur[0] if rel else 0), nums[j+3] + (cur[1] if rel else 0))
                for s in range(1, steps+1): add(cubic(cur, p1, p2, p3, s/steps))
                cur = p3; prev_c2 = p2; prev_q1 = None
        elif C == 'L':
            for j in range(0, len(nums), 2):
                x, y = nums[j], nums[j+1]
                if rel: x += cur[0]; y += cur[1]
                cur = (x, y); add(cur)
            prev_c2 = prev_q1 = None
        elif C == 'H':
            for v in nums:
                x = v + (cur[0] if rel else 0); cur = (x, cur[1]); add(cur)
            prev_c2 = prev_q1 = None
        elif C == 'V':
            for v in nums:
                y = v + (cur[1] if rel else 0); cur = (cur[0], y); add(cur)
            prev_c2 = prev_q1 = None
        elif C == 'Z':
            if pts and (abs(pts[-1][0]-start[0]) > 1e-5 or abs(pts[-1][1]-start[1]) > 1e-5):
                add(start)
            cur = start; prev_c2 = prev_q1 = None
        else:
            raise ValueError('unsupported path command: ' + cmd)
    if len(pts) > 1 and abs(pts[0][0]-pts[-1][0]) < 1e-5 and abs(pts[0][1]-pts[-1][1]) < 1e-5:
        pts.pop()
    return pts


def parse_transform(t):
    m = re.search(r'translate\(([-0-9.eE]+)(?:[ ,]+([-0-9.eE]+))?\)', t or '')
    if not m: return 0.0, 0.0
    return float(m.group(1)), float(m.group(2) or 0)


def apply_translate(pts, tx, ty):
    return [(x + tx, y + ty) for x, y in pts]


def _collect_shapes(parent, tx=0.0, ty=0.0):
    out = []
    for k in list(parent):
        tag = k.tag.split('}')[-1]
        ktx, kty = parse_transform(k.attrib.get('transform'))
        dx, dy = tx + ktx, ty + kty
        if tag == 'g':
            out.extend(_collect_shapes(k, dx, dy))
        elif tag == 'path':
            pts = flatten_cmds(parse_path(k.attrib.get('d', '')))
            pts = apply_translate(pts, dx, dy)
            if pts: out.append({'id': k.attrib.get('id', ''), 'pts': pts})
        elif tag == 'circle':
            cx = float(k.attrib['cx']) + dx; cy = float(k.attrib['cy']) + dy; r = float(k.attrib['r'])
            pts = [(cx + r*math.cos(a), cy + r*math.sin(a)) for a in [i*math.pi*2/48 for i in range(48)]]
            out.append({'id': k.attrib.get('id', ''), 'pts': pts})
    return out


def _centroid(pts):
    xs = [x for x, y in pts]; ys = [y for x, y in pts]
    return sum(xs) / len(xs), sum(ys) / len(ys)


def _order_vfd(polys):
    # Canonical g193 order: 0 dp,1 g1,2 g2,3 d1+d2,4 e,5 f,6 c,7 b,8 a1+a2,9 l,10 i,11 j,12 k,13 h,14 m,15 underline
    if len(polys) != 16:
        return polys
    # Identify by geometric role.
    info = []
    for p in polys:
        xs = [x for x, y in p['pts']]; ys = [y for x, y in p['pts']]
        cx, cy = sum(xs) / len(xs), sum(ys) / len(ys)
        info.append({'p': p, 'cx': cx, 'cy': cy, 'w': max(xs)-min(xs), 'h': max(ys)-min(ys)})
    remaining = info[:]
    def pick(pred):
        for i, it in enumerate(remaining):
            if pred(it):
                return remaining.pop(i)
        return None
    out = [None] * 16
    out[15] = pick(lambda it: it['cy'] > 13)  # underline
    out[0] = pick(lambda it: it['cy'] > 10 and it['cx'] > 9 and it['w'] < 2.5)  # dp
    out[3] = pick(lambda it: it['cy'] > 10 and it['w'] > 2.5)  # bottom d1+d2
    out[8] = pick(lambda it: it['cy'] < 3.0 and it['w'] > 2.5)  # top a1+a2
    # middle bar: g1,g2 small, wide-ish not required
    mid = [it for it in remaining if 5.5 < it['cy'] < 7.5 and it['h'] < 2.0 and it['w'] < 2.5]
    mid.sort(key=lambda it: it['cx'])
    if len(mid) >= 2:
        for m in mid[:2]: remaining.remove(m)
        out[1], out[2] = mid[0], mid[1]  # g1 left, g2 right
    # verticals: e,f,c,b
    verts = [it for it in remaining if it['h'] > 2.0 and it['w'] < 2.5]
    for v in verts: remaining.remove(v)
    upper = sorted([v for v in verts if v['cy'] < 7.0], key=lambda it: it['cx'])
    lower = sorted([v for v in verts if v['cy'] >= 7.0], key=lambda it: it['cx'])
    if len(upper) == 2: out[5], out[7] = upper[0], upper[1]  # f, b
    if len(lower) == 2: out[4], out[6] = lower[0], lower[1]  # e, c
    # inner six: h,i,j,k,l,m by position
    inner = remaining[:]
    remaining.clear()
    upper_in = sorted([v for v in inner if v['cy'] < 7.0], key=lambda it: it['cx'])
    lower_in = sorted([v for v in inner if v['cy'] >= 7.0], key=lambda it: it['cx'])
    if len(upper_in) == 3: out[10], out[11], out[12] = upper_in[1], upper_in[0], upper_in[2]  # h? wait
    # Better: explicit by name using expected positions
    return [it['p'] if it else polys[0] for it in out]


def _order_vfd_by_position(polys):
    # Canonical g193 order: 0 dp,1 g1,2 g2,3 d1+d2,4 e,5 f,6 c,7 b,8 a1+a2,9 l,10 i,11 j,12 k,13 h,14 m,15 underline
    if len(polys) != 16:
        return polys
    items = []
    for p in polys:
        xs = [x for x, y in p['pts']]; ys = [y for x, y in p['pts']]
        cx, cy = sum(xs) / len(xs), sum(ys) / len(ys)
        items.append({'p': p, 'cx': cx, 'cy': cy, 'w': max(xs)-min(xs), 'h': max(ys)-min(ys)})
    used = set()

    def take(pred):
        for i, it in enumerate(items):
            if i in used: continue
            if pred(it):
                used.add(i)
                return it['p']
        return polys[0]

    underline = take(lambda it: it['cy'] > 13)
    dp = take(lambda it: it['cy'] > 10 and it['cx'] > 8.5 and it['w'] < 2.5 and it['h'] < 2.5)
    bottom = take(lambda it: it['cy'] > 10 and it['w'] > 2.5)
    top = take(lambda it: it['cy'] < 3.2 and it['w'] > 2.5)

    rem = [items[i] for i in range(16) if i not in used]
    # g1,g2: middle band, small
    mids = sorted([r for r in rem if 5.0 < r['cy'] < 7.8 and r['h'] < 2.5 and r['w'] < 2.8], key=lambda r: r['cx'])
    for r in mids[:2]:
        for i, it in enumerate(items):
            if it is r: used.add(i)
    g1 = mids[0]['p'] if len(mids) > 0 else polys[0]
    g2 = mids[1]['p'] if len(mids) > 1 else polys[0]

    rem = [items[i] for i in range(16) if i not in used]
    # outer verticals: tall, at far left/right
    verts = sorted([r for r in rem if r['h'] > 2.0 and r['w'] < 2.8 and (r['cx'] < 3.8 or r['cx'] > 7.8)], key=lambda r: (r['cy'], r['cx']))
    for r in verts:
        for i, it in enumerate(items):
            if it is r: used.add(i)
    upper_v = sorted([r for r in verts if r['cy'] < 6.5], key=lambda r: r['cx'])
    lower_v = sorted([r for r in verts if r['cy'] >= 6.5], key=lambda r: r['cx'])
    f = upper_v[0]['p'] if len(upper_v) > 0 else polys[0]
    b = upper_v[1]['p'] if len(upper_v) > 1 else polys[0]
    e = lower_v[0]['p'] if len(lower_v) > 0 else polys[0]
    c_seg = lower_v[1]['p'] if len(lower_v) > 1 else polys[0]

    rem = [items[i] for i in range(16) if i not in used]
    upper_i = sorted([r for r in rem if r['cy'] < 7.0], key=lambda r: r['cx'])
    lower_i = sorted([r for r in rem if r['cy'] >= 7.0], key=lambda r: r['cx'])
    h = upper_i[0]['p'] if len(upper_i) > 0 else polys[0]
    i_seg = upper_i[1]['p'] if len(upper_i) > 1 else polys[0]
    j = upper_i[2]['p'] if len(upper_i) > 2 else polys[0]
    k_seg = lower_i[0]['p'] if len(lower_i) > 0 else polys[0]
    l = lower_i[1]['p'] if len(lower_i) > 1 else polys[0]
    m = lower_i[2]['p'] if len(lower_i) > 2 else polys[0]

    # canonical g193 order: 0 dp,1 g1,2 g2,3 d1+d2,4 e,5 f,6 c,7 b,8 a1+a2,9 l,10 i,11 j,12 k,13 h,14 m,15 underline
    return [dp, g1, g2, bottom, e, f, c_seg, b, top, l, i_seg, j, k_seg, h, m, underline]


def extract_group(svg_path, group_id):
    tree = ET.parse(svg_path)
    root = tree.getroot()
    for g in root.iter('{' + SVGNS + '}g'):
        if g.attrib.get('id') != group_id: continue
        tx, ty = parse_transform(g.attrib.get('transform'))
        out = []
        for k in list(g):
            tag = k.tag.split('}')[-1]
            if tag == 'path':
                pts = flatten_cmds(parse_path(k.attrib.get('d', '')))
                pts = apply_translate(pts, tx, ty)
                if pts: out.append({'id': k.attrib.get('id', ''), 'pts': pts})
            elif tag == 'circle':
                cx = float(k.attrib['cx']) + tx; cy = float(k.attrib['cy']) + ty; r = float(k.attrib['r'])
                pts = [(cx + r*math.cos(a), cy + r*math.sin(a)) for a in [i*math.pi*2/48 for i in range(48)]]
                out.append({'id': k.attrib.get('id', ''), 'pts': pts})
        if group_id == 'g193': return _order_vfd_by_position(out)
        return out
    # Fallback: no group found (user may have flattened the SVG). Collect all shapes.
    shapes = _collect_shapes(root)
    if group_id == 'g193' and len(shapes) == 16:
        return _order_vfd_by_position(shapes)
    if group_id == 'g62' and len(shapes) == 7:
        return shapes  # LED order is element order; keep as-is
    raise RuntimeError('group not found: ' + group_id + ' (and no fallback match)')


def c_name(prefix, i):
    return f'k{prefix}{i}'


def write_header(vfd, led, out_path):
    lines = []
    w = lines.append
    w('// Generated from assets/ui/vfd-character-replace.svg and assets/ui/led-digit-replace.svg')
    w('// by tools/gen_vfd_led_svg.py. Do not edit by hand; edit the SVGs and regenerate.')
    w('#pragma once')
    w('#include <array>')
    w('#include <utility>')
    w('namespace sq8l::gui::hd {')
    w('struct VfdLedPoly { const std::pair<float,float>* pts; int n; const char* id; };')
    def emit(name, polys):
        for i,p in enumerate(polys):
            arr = c_name(name, i)
            pts = p['pts']
            w(f'inline constexpr std::array<std::pair<float,float>, {len(pts)}> {arr} = {{{{')
            # write in chunks
            for j in range(0,len(pts),4):
                chunk = pts[j:j+4]
                w('    ' + ', '.join(f'{{{x:.4f}f,{y:.4f}f}}' for x,y in chunk) + (',' if j+4 < len(pts) else ''))
            w('}};')
        w(f'inline constexpr std::array<VfdLedPoly, {len(polys)}> {name} = {{{{')
        for i,p in enumerate(polys):
            arr = c_name(name, i)
            w(f'    {{ {arr}.data(), int({arr}.size()), "{p["id"]}" }},')
        w('}};')
    emit('kVfdReplaceSegs', vfd)
    emit('kLedReplaceSegs', led)
    w('}  // namespace sq8l::gui::hd')
    with open(out_path, 'w') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    vfd = extract_group(os.path.join(ROOT, 'assets/ui/vfd-character-replace.svg'), 'g193')
    led = extract_group(os.path.join(ROOT, 'assets/ui/led-digit-replace.svg'), 'g62')
    out = os.path.join(ROOT, 'src/gui/hd/VfdLedSvgData.h')
    write_header(vfd, led, out)
    print('vfd segs', len(vfd), 'pts', [len(p['pts']) for p in vfd])
    print('led segs', len(led), 'pts', [len(p['pts']) for p in led])
    print('wrote', out)

if __name__ == '__main__':
    main()
