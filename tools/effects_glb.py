"""The guest's effect meshes (guest/data/*.glb), drawn as props added to the picture (guest/src/foes.cpp): RC2's
particle call (particle_spawn_ex) refuses every effect in Going Commando's port (run: -1 for each kind, size, texture).

- arc.glb: a jagged bolt one unit long along +x, two crossed ribbons so it shows from any side; its jags are in game
  units across (y, z), so a pose that stretches it along x keeps them. The shield's shock, from its rim to a foe.
- thud.wav: the sound of a blow, for the wrench and for shots that RC2 lets fly through KH2's foes.
- spark.glb: fourteen thin spikes out of the middle, a unit across: the flash where a helper's shot strikes.

    python3 tools/effects_glb.py        # writes guest/data/arc.glb and guest/data/spark.glb
"""
import json, math, random, struct, wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WHITE = [0.85, 0.95, 1.0, 1.0]


def write(path, triangles, color=WHITE):
    """Triangles (three points each) as one double-sided mesh: its colour also emitted, as the rooms are dark."""
    points = [p for t in triangles for p in t]
    normals = []
    for a, b, c in triangles:
        u, v = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
        n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        length = math.sqrt(sum(x * x for x in n)) or 1
        normals += [[x / length for x in n]] * 3
    data = b"".join(struct.pack("<3f", *p) for p in points) + b"".join(struct.pack("<3f", *n) for n in normals)
    count = len(points)
    gltf = dict(
        asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], nodes=[dict(mesh=0)],
        meshes=[dict(primitives=[dict(attributes=dict(POSITION=0, NORMAL=1), material=0)])],
        materials=[dict(pbrMetallicRoughness=dict(baseColorFactor=color, metallicFactor=0, roughnessFactor=1),
                        emissiveFactor=color[:3], doubleSided=True)],
        accessors=[dict(bufferView=0, componentType=5126, count=count, type="VEC3",
                        min=[min(p[i] for p in points) for i in range(3)], max=[max(p[i] for p in points) for i in range(3)]),
                   dict(bufferView=1, componentType=5126, count=count, type="VEC3")],
        bufferViews=[dict(buffer=0, byteOffset=0, byteLength=12 * count), dict(buffer=0, byteOffset=12 * count, byteLength=12 * count)],
        buffers=[dict(byteLength=len(data))])
    js = json.dumps(gltf).encode()
    js += b" " * (-len(js) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(js) + len(data), len(js), b"JSON") + js
                     + struct.pack("<I4s", len(data), b"BIN\0") + data)


def quad(a, b, c, d):
    return [(a, b, c), (a, c, d)]


def ribbons(points, width):
    """Two crossed ribbons along a polyline: one wide across y, one across z."""
    out = []
    for p, q in zip(points, points[1:]):
        for axis in (1, 2):
            o = [0, 0, 0]
            o[axis] = width
            out += quad([p[i] - o[i] for i in range(3)], [q[i] - o[i] for i in range(3)],
                        [q[i] + o[i] for i in range(3)], [p[i] + o[i] for i in range(3)])
    return out


def arc():
    rng = random.Random(45)  # the Shield Charger's item: the same bolt each build
    steps = 12
    main = []
    for i in range(steps + 1):
        x = i / steps
        jag = 0.22 * math.sin(math.pi * x)
        main.append((x, rng.uniform(-jag, jag), rng.uniform(-jag, jag)))
    triangles = ribbons(main, 0.045)
    for start in (3, 7):  # two short forks
        p = main[start]
        fork = [p]
        for k in range(1, 4):
            fork.append((p[0] + 0.06 * k, p[1] + rng.uniform(-0.12, 0.12) * k, p[2] + rng.uniform(-0.12, 0.12) * k))
        triangles += ribbons(fork, 0.02)
    return triangles


def spark():
    """Thin spikes out of the middle, each two crossed triangles narrowing to its tip: a flash, no flat faces."""
    rng = random.Random(41)  # the glove's item
    triangles = []
    for i in range(14):
        z = rng.uniform(-1, 1)
        a = rng.uniform(0, 2 * math.pi)
        r = math.sqrt(1 - z * z)
        d = (r * math.cos(a), r * math.sin(a), z)
        tip = [x * rng.uniform(0.3, 0.5) for x in d]
        # two ways across the spike
        side = (-d[1], d[0], 0) if abs(d[2]) < 0.9 else (1, 0, 0)
        n = math.sqrt(sum(x * x for x in side))
        side = [x / n for x in side]
        other = [d[1] * side[2] - d[2] * side[1], d[2] * side[0] - d[0] * side[2], d[0] * side[1] - d[1] * side[0]]
        w = 0.03
        for o in (side, other):
            triangles.append(([-o[0] * w, -o[1] * w, -o[2] * w], [o[0] * w, o[1] * w, o[2] * w], tip))
    return triangles


def thud(path, rate=44100, seconds=0.22):
    """A blow, made here from nothing: a falling low tone under a short burst of noise."""
    rng, phase, low, out = random.Random(20), 0.0, 0.0, []
    for i in range(int(rate * seconds)):
        t = i / rate
        phase += 2 * math.pi * (55 + 130 * math.exp(-t * 28)) / rate
        low += (rng.uniform(-1, 1) - low) * 0.35
        out.append(0.75 * math.sin(phase) * math.exp(-t * 17) + 0.9 * low * math.exp(-t * 60))
    most = max(abs(v) for v in out)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1), w.setsampwidth(2), w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(v / most * 29000)) for v in out))


if __name__ == "__main__":
    thud(ROOT / "guest/data/thud.wav")
    out = ROOT / "guest/data"
    out.mkdir(exist_ok=True)
    write(out / "arc.glb", arc())
    write(out / "spark.glb", spark())
    print("wrote", out / "arc.glb", out / "spark.glb")
