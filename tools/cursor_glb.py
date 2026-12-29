"""RC2's own target cursor (rac2-decomp DrawTargetReticle, 00272CB0) as three meshes the guest draws on the foe Ratchet
aims at (guest/src/foes.cpp cursor()): effect textures 0x33 to 0x35 of the player's own disc data, each a quarter of a ring
drawn four times, a quarter turn apart. Made as the guest starts, beside its other local files; never in the package.
"""
import json
import struct
import sys
import zlib

from quiet_pack import EXTRACTOR, SECTOR

RINGS = (0x33, 0x34, 0x35)
SIZE = 64


def section(data, number):
    from formats import wad
    offset, size = struct.unpack_from("<ii", data, 8 * number)
    if offset <= 0 or size <= 0 or offset + size > len(data):
        raise ValueError("unexpected level data")
    raw = data[offset:offset + size]
    return wad(raw) if raw[:3] == b"WAD" else raw


def rings(data, level=1):
    """Each ring's quarter: 64 rows of 64 (r, g, b, a), a 0 to 128."""
    if str(EXTRACTOR) not in sys.path:
        sys.path.insert(0, str(EXTRACTOR))
    with (data / f"iso_data/rac2/G/LEVEL{level}.WAD").open("rb") as stream:
        header = stream.read(0x60)
        start, count = struct.unpack_from("<ii", header, 0x10)
        stream.seek(SECTOR * start)
        raw = stream.read(SECTOR * count)
    index, core = section(raw, 1), section(raw, 9)  # core_index and core_data (extractor wads.py DATA_SECTIONS)
    if struct.unpack_from("<I", index, 0x8C)[0] != len(core):
        raise ValueError("core data and index differ")
    textures, table = struct.unpack_from("<2I", index, 0x58)
    bank, = struct.unpack_from("<I", index, 0x68)
    out = []
    for ring in RINGS:
        if ring >= textures:
            raise ValueError("no cursor textures")
        palette, pixels, width, height = struct.unpack_from("<4i", index, table + 16 * ring)
        if (width, height) != (SIZE, SIZE):
            raise ValueError("unexpected cursor texture")
        colours = core[bank + palette:bank + palette + 1024]
        # The PS2 keeps a palette in rows of 8 with the 2nd and 3rd of each four swapped (CSM1).
        order = [(i & ~0x18) | (i & 8) << 1 | (i & 16) >> 1 for i in range(256)]
        entry = [tuple(colours[4 * order[i]:4 * order[i] + 4]) for i in range(256)]
        shown = core[bank + pixels:bank + pixels + SIZE * SIZE]
        out.append([[entry[shown[y * SIZE + x]] for x in range(SIZE)] for y in range(SIZE)])
    return out


def whole(quarter):
    """The ring: the quarter up left of the middle, then turned by quarters. (r, g, b, a), a 0 to 255."""
    n = 2 * SIZE
    picture = [[(0, 0, 0, 0)] * n for _ in range(n)]
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b, a = quarter[y][x]
            colour = (r, g, b, min(255, a * 2))
            px, py = x, y
            for _ in range(4):
                picture[py][px] = colour
                px, py = n - 1 - py, px
    return picture


def png(picture):
    raw = b"".join(b"\0" + b"".join(bytes(p) for p in row) for row in picture)
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", len(picture[0]), len(picture), 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def glb(uri):
    """A square from -1 to 1 in x and y, the top of the picture `uri` beside it at +y, seen from both sides."""
    points = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]
    parts = [b"".join(struct.pack("<3f", *p) for p in points), struct.pack("<3f", 0, 0, 1) * 4,
             struct.pack("<8f", 0, 1, 1, 1, 1, 0, 0, 0), struct.pack("<6H", 0, 1, 2, 0, 2, 3)]
    data, views = b"", []
    for part in parts:
        views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(part)))
        data += part + b"\0" * (-len(part) % 4)
    gltf = dict(
        asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], nodes=[dict(mesh=0)],
        meshes=[dict(primitives=[dict(attributes=dict(POSITION=0, NORMAL=1, TEXCOORD_0=2), indices=3, material=0)])],
        materials=[dict(alphaMode="BLEND", pbrMetallicRoughness=dict(baseColorTexture=dict(index=0), metallicFactor=0, roughnessFactor=1), doubleSided=True)],
        textures=[dict(source=0)], images=[dict(uri=uri)],
        accessors=[dict(bufferView=0, componentType=5126, count=4, type="VEC3", min=[-1, -1, 0], max=[1, 1, 0]),
                   dict(bufferView=1, componentType=5126, count=4, type="VEC3"),
                   dict(bufferView=2, componentType=5126, count=4, type="VEC2"),
                   dict(bufferView=3, componentType=5123, count=6, type="SCALAR")],
        bufferViews=views, buffers=[dict(byteLength=len(data))])
    js = json.dumps(gltf).encode()
    js += b" " * (-len(js) % 4)
    return (struct.pack("<4sIII4s", b"glTF", 2, 28 + len(js) + len(data), len(js), b"JSON") + js
            + struct.pack("<I4s", len(data), b"BIN\0") + data)


def stage_cursor(data, mod):
    """cursor-0 to cursor-2 (a mesh and its picture) into the running mod's folder. False, and no cursor, when the disc differs."""
    try:
        for i, quarter in enumerate(rings(data)):
            (mod / f"cursor-{i}.png").write_bytes(png(whole(quarter)))
            (mod / f"cursor-{i}.glb").write_bytes(glb(f"cursor-{i}.png"))
        return True
    except (OSError, ImportError, ValueError, struct.error, IndexError) as error:
        print(f"No target cursor ({error})", file=sys.stderr)
        return False
