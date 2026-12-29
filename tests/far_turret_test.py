"""A turret stays drawn when Ratchet walks away from it, without KH2 (guest/src/picture.cpp: the level's baked camera
visibility is off). Live, a turret a few steps behind him was no longer drawn (user, 2026-12-19).

RC2 draws only what is in its own camera's view, so the guest puts RC2's follow camera on KH2's eye. A Miniturret is
made beside him through the test channel's "spawn"; KH2's camera stays on the turret while he walks
off in several directions. Each time the turret's place in the picture must hold colour. Pictures go to
build/rac2-dev/far-turret-*.png.

    python3 tests/far_turret_test.py [ROOM]
"""
import math, mmap, os, struct, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from picture_test import files, newest, camera, show, W, H
from rc2 import RC2

TURRET, TURRET_ITEM = 4966, 41
WALKS = [("north", (128, 0)), ("south", (128, 255)), ("east", (255, 128)), ("west", (0, 128))]


def project(p, point):
    """The pixel (x, y from the top) of a KH2 point in picture `p`, None behind the eye or off the picture."""
    eye, centre = p["eye"], p["centre"]
    f = [c - e for c, e in zip(centre, eye)]
    length = math.sqrt(sum(v * v for v in f))
    f = [v / length for v in f]
    v = [a - e for a, e in zip(point, eye)]
    d = sum(a * b for a, b in zip(v, f))
    if d <= 0:
        return None
    q = [e + a * p["distance"] / d - c for e, a, c in zip(eye, v, centre)]
    right, up = p["right"], p["up"]
    px = sum(a * b for a, b in zip(q, right)) / sum(a * a for a in right)
    py = sum(a * b for a, b in zip(q, up)) / sum(a * a for a in up)
    x, y = (px + 1) / 2 * W, (1 - py) / 2 * H
    return (round(x), round(y)) if 0 <= x < W and 0 <= y < H else None


def coloured(p, at, half=24):
    """Pixels with colour in a square around `at`."""
    x0, y0 = at
    alpha = p["colour"].getchannel("A")
    return sum(1 for x in range(max(0, x0 - half), min(W, x0 + half)) for y in range(max(0, y0 - half), min(H, y0 + half))
               if alpha.getpixel((x, y)) > 0)


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    channel = Path(tempfile.mkdtemp())
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with bridge.open("r+b") as a, picture.open("r+b") as b:
        link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        struct.pack_into("<2iII", data, 2000, 60, 60, 0, 0)
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="far-turret.log", env=env) as game:
            game.play(60)
            start = game.step(60)["hero"]["position"]
            (channel / "spawn").write_text(f"{TURRET} {TURRET_ITEM} 3 0 0.5 0 0 0 -1 0\n")
            game.step(30)
            turret = [m for m in game.cmd("mobys")["mobys"] if m["class"] == TURRET and not m["dead"]]
            check(f"a turret stands ({len(turret)})", bool(turret))
            if not turret:
                return 1
            spot = turret[0].get("position") or (start[0] + 3, start[1], start[2])
            kh2 = conv.to_kh2((spot[0], spot[1], spot[2] + 0.5), info)
            camera(link, [kh2[0], kh2[1] - 500, kh2[2] + 900], kh2)  # behind and above the turret, looking at it
            game.step(4)
            p = newest(data)
            at = project(p, kh2)
            near = coloured(p, at) if at else 0
            show(p, work / "far-turret-near.png")
            check(f"the turret is drawn beside him ({near} pixels at {at})", near > 20)
            for where, stick in WALKS:
                for _ in range(4):  # up to 4 s of walking, stopping when far enough
                    hero = game.step(60, left=stick)["hero"]
                    if math.dist(hero["position"][:2], spot[:2]) > 12:
                        break
                game.step(10)
                hero = game.step(1)["hero"]
                away = math.dist(hero["position"][:2], spot[:2])
                p = newest(data)
                at = project(p, kh2)
                seen = coloured(p, at) if at else 0
                show(p, work / f"far-turret-{where}.png")
                check(f"walked {where}, {away:.1f} units off: the turret is drawn ({seen} pixels)", seen > 20)
            # A wide shot: KH2's camera 40 units off, on him; RC2's camera goes there too, and he must stay drawn.
            hero = game.step(1)["hero"]
            me = conv.to_kh2((hero["position"][0], hero["position"][1], hero["position"][2] + 0.9), info)
            camera(link, [me[0] - 2400, me[1] - 1600, me[2] + 2800], me)
            game.step(30)
            p = newest(data)
            at = project(p, me)
            seen = coloured(p, at, 8) if at else 0
            show(p, work / "far-turret-wide.png")
            check(f"in a wide shot 40 units off he is drawn ({seen} pixels at {at})", seen > 10)
            lines = (work / "far-turret.log").read_text(errors="replace")
            check("the guest turned the level's visibility off", "level visibility off" in lines)
        del link, data
    print("FAILED: " + "; ".join(failed) if failed else "all passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
