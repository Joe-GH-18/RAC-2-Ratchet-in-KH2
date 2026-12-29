"""Reads files and room collision out of the player's own KH2 install (read only)."""
import hashlib, os, struct, zlib
from pathlib import Path
import egs_extract as egs   # OpenKH's package format in Python; see the LICENSE files beside it

GAME = Path(os.environ.get("KH2_DIR", Path.home() / ".local/share/Steam/steamapps/common/KINGDOM HEARTS -HD 1.5+2.5 ReMIX-"))
PARTS = "first second third fourth fifth sixth".split()
_index = {}


def read(name):
    """One original (not remastered) file by its path inside the packages, e.g. map/tt02.map."""
    key = hashlib.md5(name.encode()).digest()
    for part in PARTS:
        base = GAME / f"Image/dt/kh2_{part}"
        if part not in _index:
            with open(f"{base}.hed", "rb") as f:
                _index[part] = egs.read_index(f)
        if key in _index[part]:
            with open(f"{base}.pkg", "rb") as f:
                f.seek(_index[part][key][0])
                seed = f.read(16)
                size, count, mode, _ = struct.unpack("<4i", seed)
                f.seek(count * egs.HD.size, 1)
                data = f.read(size if mode < 0 else mode)
            if mode > -2:
                data = egs.decrypt_prefix(data, egs.egs_mask(seed))
            return zlib.decompressobj(-15).decompress(data[2:]) if mode >= 0 else data
    raise FileNotFoundError(name)


def bar(b):
    """The entries of a BAR archive: [(type, name, bytes)]."""
    assert b[:4] == b"BAR\1", b[:4]
    out = []
    for i in range(struct.unpack_from("<I", b, 4)[0]):
        t, _, nm, off, size = struct.unpack_from("<HH4sii", b, 16 + 16 * i)
        out.append((t, nm.rstrip(b"\0").decode("latin1"), b[off:off + size]))
    return out


def upright(v):
    """KH2's live coordinates (right-handed, Y down, as in COCT files and actors) with Y up.

    Turn, do not mirror: negating all three axes swaps left and right. Checked with
    spawn points against floors, and with dc05's objects on a screenshot.
    """
    return v[0], -v[1], -v[2]


def coct(b):
    """COCT collision as [(corners, attributes, ground, group)]; corners are KH2 world units, Y up."""
    assert b[:4] == b"COCT"
    e = [struct.unpack_from("<ii", b, 16 + 8 * i) for i in range(8)]
    rows = lambda k, fmt: list(struct.iter_unpack(fmt, b[e[k][0]:e[k][0] + e[k][1] // struct.calcsize(fmt) * struct.calcsize(fmt)]))
    meshes, polys, verts, attrs = rows(2, "<6hHHBBh"), rows(3, "<BB7h"), rows(4, "<4f"), rows(7, "<I")
    out = []
    for m in meshes:
        for p in polys[m[6]:m[7]]:
            c = [upright(verts[i]) for i in p[2:6] if i >= 0]
            out.append((c, attrs[p[8]][0], p[0], m[9]))
    return out


def room(name):
    """Every collision layer of a room: {(bar type, entry name): polygons}."""
    return {(t, n): coct(d) for t, n, d in bar(read(f"map/{name}.map")) if d[:4] == b"COCT"}


def coct_normals(b):
    """Each polygon's outward normal, in coct()'s order (planes turned like the corners)."""
    e = [struct.unpack_from("<ii", b, 16 + 8 * i) for i in range(8)]
    rows = lambda k, fmt: list(struct.iter_unpack(fmt, b[e[k][0]:e[k][0] + e[k][1] // struct.calcsize(fmt) * struct.calcsize(fmt)]))
    meshes, polys, planes = rows(2, "<6hHHBBh"), rows(3, "<BB7h"), rows(5, "<4f")
    return [upright(planes[p[6]]) for m in meshes for p in polys[m[6]:m[7]]]
