#!/usr/bin/env python3
"""A KH2 room's collision as RC2 level collision.   kh2_to_rc2.py ROOM OUT.bin [--scale 100]

RC2's tree (z, y, x) of 4-unit cells; a leaf: u16 faces, u8 vertices, u8 quads, packed vertices (x, y 1/16,
z 1/64 of a unit from the cell's centre), faces (v0 v1 v2 type). The cell word is offset << 8 | size in 16 bytes.
A face is solid from the side (v2-v0) x (v1-v0) points to (read: rac2-decomp, CollSphere; run: turned the other way
Ratchet falls through. The extractor's collision.glb has the opposite winding, do not measure it there).
kh2data turns KH2 Y up, RC2 is Z up: (x, y, z) -> (x, -z, y) / scale + offset. From KH2's live
coordinates (Y down) that is (x, z, -y) / scale + offset, see to_rc2 and to_kh2.
"""
import argparse, json, math, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "kh2"))
import kh2data

MAPPING = 3      # raise when coordinates or the info change, so old files in build/rooms are rebuilt (1 was mirrored, 2 had no groups)
CELL, REACH, LEAF_MAX = 4.0, 31.0, 4080
FLOOR, WALL = 0x1F, 0x1F          # "no special surface"; KH2's attribute bits are not interpreted yet


def to_rc2(p, info):
    """A live KH2 position (actor, spawn point) in the converted room."""
    s, o = info["scale"], info["offset"]
    return p[0]/s + o[0], p[2]/s + o[1], -p[1]/s + o[2]


def to_kh2(p, info):
    s, o = info["scale"], info["offset"]
    return (p[0]-o[0])*s, -(p[2]-o[2])*s, (p[1]-o[1])*s


def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def cross(a, b): return (a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0])
def dot(a, b): return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]


def clip(poly, lo, hi):
    """Sutherland-Hodgman against the box lo..hi."""
    for k in range(3):
        for s, lim in ((1, lo[k]), (-1, -hi[k])):
            out = []
            for i, b in enumerate(poly):
                a = poly[i - 1]
                da, db = s * a[k] - lim, s * b[k] - lim
                if (da < 0) != (db < 0):
                    t = da / (da - db)
                    out.append(tuple(a[j] + (b[j] - a[j]) * t for j in range(3)))
                if db >= 0:
                    out.append(b)
            poly = out
            if len(poly) < 3:
                return []
    return poly


def convert(polys, scale=100.0, centre=(512.0, 512.0, 600.0), offset=None):
    """polys: [(corners, outward normal)] in KH2 units. Returns (blob, info).
    offset: the placement of another conversion of the same room (a part of its groups), else it is centred."""
    tr = lambda p: (p[0] / scale, -p[2] / scale, p[1] / scale)
    faces = [([tr(c) for c in cs], tr(n)) for cs, n in polys]
    v = [c for cs, _ in faces for c in cs]
    lo = [min(p[k] for p in v) for k in range(3)]; hi = [max(p[k] for p in v) for k in range(3)]
    off = list(offset) if offset else [centre[k] - (lo[k] + hi[k]) / 2 for k in range(3)]
    if any(lo[k] + off[k] < 4 or hi[k] + off[k] > 1020 for k in range(3)):
        raise ValueError(f"room too large at scale {scale}: {[round(hi[k]-lo[k]) for k in range(3)]} units")
    cells, skipped = {}, 0
    for cs, n in faces:
        cs = [tuple(c[k] + off[k] for k in range(3)) for c in cs]
        for i in range(1, len(cs) - 1):
            t = [cs[0], cs[i], cs[i + 1]]
            g = cross(sub(t[2], t[0]), sub(t[1], t[0]))
            if dot(g, g) < 1e-12:
                skipped += 1; continue
            if dot(g, n) < 0:
                t[1], t[2] = t[2], t[1]
            a = [int((min(p[k] for p in t) - .05) // CELL) for k in range(3)]
            b = [int((max(p[k] for p in t) + .05) // CELL) for k in range(3)]
            for z in range(a[2], b[2] + 1):
                for y in range(a[1], b[1] + 1):
                    for x in range(a[0], b[0] + 1):
                        c = (x * CELL + 2, y * CELL + 2, z * CELL + 2)
                        if not clip(t, [q - 2.05 for q in c], [q + 2.05 for q in c]):
                            continue
                        # Whole when its corners can be stored from this cell; else the part around it, cut
                        # well outside the cell so no seam shows inside.
                        big = any(abs(p[k] - c[k]) > REACH for p in t for k in range(3))
                        p = clip(t, [q - 6 for q in c], [q + 6 for q in c]) if big else t
                        cells.setdefault((z, y, x), []).append(tuple(tuple(q[k] - c[k] for k in range(3)) for q in p))
    coarse = 0
    for key, polys_ in list(cells.items()):
        # A leaf holds 255 vertices and 4080 bytes: a denser cell is rounded coarser until it fits.
        for step in (1, 2, 4, 8, 16):
            vs, fs = {}, {}
            for p in polys_:
                idx = [vs.setdefault((round(q[0]*16/step)*step & 0x3FF) | (round(q[1]*16/step)*step & 0x3FF) << 10
                                     | (round(q[2]*64/step)*step & 0xFFF) << 20, len(vs)) for q in p]
                for j in range(1, len(idx) - 1):
                    f = (idx[0], idx[j], idx[j + 1])
                    if len(set(f)) == 3:
                        fs[f] = 1
            if len(vs) <= 255 and 4 + 4 * len(vs) + 4 * len(fs) <= LEAF_MAX:
                break
        else:
            raise ValueError(f"cell {key} holds too much ({len(vs)} vertices, {len(fs)} faces)")
        coarse += step > 1
        cells[key] = (vs, list(fs))
    cells = {k: l for k, l in cells.items() if l[1]}
    blob = bytearray()
    zs = sorted({k[0] for k in cells}); z0, zn = zs[0], zs[-1] - zs[0] + 1
    blob += struct.pack("<HH", z0, zn) + bytes(2 * zn)
    pad = lambda n: blob.extend(bytes(-len(blob) % n))
    rows = {}
    for z in zs:
        pad(4); struct.pack_into("<H", blob, 4 + 2 * (z - z0), len(blob) // 4)
        ys = sorted({k[1] for k in cells if k[0] == z}); yn = ys[-1] - ys[0] + 1
        at = len(blob); blob += struct.pack("<HH", ys[0], yn) + bytes(4 * yn)
        for y in ys: rows[z, y] = at + 4 + 4 * (y - ys[0])
    xs_of = {}
    for z, y, x in cells: xs_of.setdefault((z, y), []).append(x)
    slots = {}
    for zy, at in rows.items():
        xs = xs_of[zy]; x0, xn = min(xs), max(xs) - min(xs) + 1
        struct.pack_into("<I", blob, at, len(blob))
        for x in xs: slots[zy[0], zy[1], x] = len(blob) + 4 + 4 * (x - x0)
        blob += struct.pack("<HH", x0, xn) + bytes(4 * xn)
    for k, (vs, fs) in cells.items():
        pad(16); at = len(blob)
        blob += struct.pack("<HBB", len(fs), len(vs), 0) + b"".join(struct.pack("<I", w) for w in vs)
        blob += b"".join(bytes((*f, FLOOR)) for f in fs); pad(16)
        struct.pack_into("<I", blob, slots[k], at << 8 | (len(blob) - at) // 16)
    return bytes(blob), dict(mapping=MAPPING, scale=scale, offset=off, cells=len(cells), bytes=len(blob), degenerate=skipped, coarsened=coarse,
                             low=[lo[k] + off[k] for k in range(3)], high=[hi[k] + off[k] for k in range(3)])


def glb(polys, info, path):
    """The same polygons as a visible mesh: floors light, slopes amber, walls blue, undersides dark."""
    s, o = info["scale"], info["offset"]
    groups = {}
    for cs, n in polys:
        ln = math.sqrt(dot(n, n)) or 1
        g = 0 if n[1] / ln > .95 else 1 if n[1] / ln > .5 else 3 if n[1] / ln < -.5 else 2
        c = [(p[0]/s + o[0], -p[2]/s + o[1], p[1]/s + o[2]) for p in cs]
        for i in range(1, len(c) - 1):
            groups.setdefault(g, []).append(((c[0], c[i], c[i + 1]), (n[0]/ln, -n[2]/ln, n[1]/ln)))
    col = [(.75, .78, .72), (.85, .6, .25), (.25, .4, .7), (.15, .15, .2)]
    data, views, acc, prims, mats = bytearray(), [], [], [], []
    for g, tris in sorted(groups.items()):
        pos = [p for t, _ in tris for p in t]
        for k, arr in enumerate((pos, [n for _, n in tris for _ in range(3)])):
            views.append(dict(buffer=0, byteOffset=len(data), byteLength=12 * len(arr)))
            a = dict(bufferView=len(views) - 1, componentType=5126, count=len(arr), type="VEC3")
            if k == 0: a.update(min=[min(p[i] for p in arr) for i in range(3)], max=[max(p[i] for p in arr) for i in range(3)])
            acc.append(a); data += b"".join(struct.pack("<3f", *p) for p in arr)
        prims.append(dict(attributes=dict(POSITION=len(acc) - 2, NORMAL=len(acc) - 1), material=len(mats)))
        mats.append(dict(pbrMetallicRoughness=dict(baseColorFactor=[*col[g], 1], metallicFactor=0), doubleSided=True))
    js = json.dumps(dict(asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], nodes=[dict(mesh=0)], meshes=[dict(primitives=prims)],
                         materials=mats, accessors=acc, bufferViews=views, buffers=[dict(byteLength=len(data))])).encode()
    js += b" " * (-len(js) % 4)
    Path(path).write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(js) + len(data), len(js), b"JSON") + js
                           + struct.pack("<I4s", len(data), b"BIN\0") + data)


def room_polys(name, groups=None):
    """The room's walking collision (BAR type 6) with outward normals from the stored planes.

    Its meshes belong to groups (byte 0x11 of a mesh), which KH2 switches on and off while the room is played:
    barriers in fights (often 62, surfaces 0x972), doors, and other states of the room. groups: a mask of those on
    (bit n for group n, as the plugin reads them from KH2), None for all. Group 0 is always there."""
    import kh2data as k
    out = []
    for t, n, d in k.bar(k.read(f"map/{name}.map")):
        if t == 6 and d[:4] == b"COCT":
            out += [(p[0], nrm) for p, nrm in zip(k.coct(d), k.coct_normals(d))
                    if groups is None or p[3] == 0 or groups >> p[3] & 1]
    return out


def room_groups(name):
    """The groups the room's collision has, as a mask."""
    import kh2data as k
    mask = 0
    for t, n, d in k.bar(k.read(f"map/{name}.map")):
        if t == 6 and d[:4] == b"COCT":
            for p in k.coct(d):
                mask |= 1 << p[3]
    return mask


def convert_room(polys, scale=100.0):
    """Keep full precision when a half-cell shift can split a dense layer.

    Only levels that would otherwise drop precision need a second conversion.
    Keep the original result if the alternate placement is invalid or ties it.
    Spawn points and debug geometry must both use the returned offset.
    """
    base = convert(polys, scale)
    if base[1]["coarsened"]:
        try:
            shifted = convert(polys, scale, centre=(512, 512, 600 + CELL/2))
        except (ValueError, struct.error):
            return base
        if shifted[1]["coarsened"] < base[1]["coarsened"]:
            return shifted
    return base


def write_room(room, out, scale=100.0):
    polys = room_polys(room)
    blob, info = convert_room(polys, scale)
    info["groups"] = room_groups(room)
    glb(polys, info, Path(out).with_suffix(".glb"))
    Path(out).write_bytes(blob)
    Path(out).with_suffix(".json").write_text(json.dumps(info, indent=1))
    return info


def room_state(room, info, groups):
    """The room with only the groups KH2 has on, placed as the whole room (info, from write_room). Returns its blob."""
    return convert(room_polys(room, groups), info["scale"], offset=info["offset"])[0]


if __name__ == "__main__":
    a = argparse.ArgumentParser(); a.add_argument("room"); a.add_argument("out"); a.add_argument("--scale", type=float, default=100)
    a = a.parse_args()
    print(a.room, write_room(a.room, a.out, a.scale))
