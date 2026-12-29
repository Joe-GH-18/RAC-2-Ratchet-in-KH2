"""Generate a small RC2 collision fixture around the original Oozla landing pad."""
import json
import sys

from rc2 import ROOT

sys.path.insert(0, str(ROOT / "tools/collision"))
import kh2_to_rc2 as conv


def geometry():
    # Coordinates local to (294,412,115), expressed here with RC2 Z up.
    polygons = []

    def face(points, normal):
        def kh(p):
            x, y, z = p
            return x, z, -y
        polygons.append(([kh(p) for p in points], kh(normal)))

    def floor(x0, x1, y0, y1, low, high=None):
        high = low if high is None else high
        face([(x0, y0, low), (x1, y0, low), (x1, y1, high), (x0, y1, high)],
             (0, low-high, y1-y0))

    def wall(y, low, high):
        face([(4, y, low), (10, y, low), (10, y, high), (4, y, high)], (0, -1, 0))

    floor(-15, 15, -15, 15, 0)
    floor(-10, -4, 15, 23, 0, 3)
    for i in range(4):
        y = 15 + i
        wall(y, i/4, (i+1)/4)
        floor(4, 10, y, y+1, (i+1)/4)
    floor(4, 10, 19, 23, 1)
    wall(23, 1, 5)
    floor(-3, 3, 18, 23, 0)  # 3-unit gap
    return polygons


def build():
    path = ROOT / "build/rooms/controller.bin"
    path.parent.mkdir(parents=True, exist_ok=True)
    polys = geometry()
    # The converter centres the bounding box. Keep the pad at the original
    # height and XY so even single-precision motion can be compared exactly.
    blob, info = conv.convert(polys, scale=1, centre=(294, 416, 117.5))
    if info["offset"] != [294, 412, 115] or info["coarsened"]:
        raise ValueError(f"unexpected test course placement or precision: {info}")
    path.write_bytes(blob)
    path.with_suffix(".json").write_text(json.dumps(info, indent=2) + "\n")
    conv.glb(polys, info, path.with_suffix(".glb"))


def check(game):
    for x, y, z in [(0, 0, 0), (-7, 19, 1.5), (7, 15.5, .25), (7, 18.5, 1),
                    (7, 21, 1), (0, 16, None), (0, 20, 0)]:
        hit = game.cmd("ground", position=[294+x, 412+y, 121], above=0, depth=10)
        actual = hit["position"][2] - 115 if hit["found"] else None
        if actual != z and (actual is None or z is None or abs(actual-z) > .001):
            raise RuntimeError(f"course at ({x}, {y}): expected {z}, found {actual}")


if __name__ == "__main__":
    build()
