"""Homing shots turn to KH2's foes, without KH2: RC2's own homing finds their bodies (guest/src/bodies.cpp). The test puts the Minirocket Tube (item 27, rocket class 1498) and
the Seeker Gun (item 24, seeker class 3329) in Quick Select's right slot: the ring is 8 ints at 0x1A73B8 (up first,
clockwise), written through the guest's test channel (KH2_TEST_CHANNEL).

    python3 tests/homing_test.py
    python3 tests/homing_test.py dc07   RYNO II against a fast target in Lingering Will’s arena
"""
import math, mmap, os, struct, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from foes_test import FOES, hits, list_foes
from picture_test import files
from rc2 import RC2

SIDE = 0x84600020
RING = 0x1A73B8
WEAPONS = ((27, 1498, "Minirocket Tube"), (24, 3329, "Seeker Gun"))

RUN = .12  # how fast it runs aside, units a tick: it is a body's width off the shot's line after 8


def main(room="dc05"):
    boss = room == "dc07"
    weapons = ((44, 3799, "RYNO II"),) if boss else WEAPONS
    distance, run = (17, .35) if boss else (6, RUN)
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    bridge, picture = files(Path(os.environ["RC2_WORK"]))
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with bridge.open("r+b") as a, picture.open("r+b") as b:
        link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        channel = Path(tempfile.mkdtemp(prefix="kh2-homing-"))
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="homing.log", env=env) as game:
            game.play(60)
            game.step(150)
            h = game.step(1)["hero"]
            x, y, z = h["position"]
            # To his right (the left has a pillar in a rocket's way): 40 degrees off when he fires, then 75, where a straight
            # shot passes 5 units wide.
            facing = math.radians(h["yaw"])
            start = (x + distance * math.cos(facing - math.radians(40)), y + distance * math.sin(facing - math.radians(40)), z)
            moved = (x + distance * math.cos(facing - math.radians(75)), y + distance * math.sin(facing - math.radians(75)), z)
            foe = (SIDE, conv.to_kh2(start, info))
            frame = [0]

            def step(ticks, buttons=(), **sticks):
                out = None
                for _ in range(ticks):
                    frame[0] += 1
                    list_foes(data, [foe], frame[0])
                    if boss:
                        struct.pack_into("<ii", data, FOES + 32, 3400, 3400)
                    struct.pack_into("<I", link, 44, guest.PAD["circle"] if "circle" in buttons else 0)
                    out = game.step(1, buttons=buttons, **sticks)
                return out

            for item, oclass, weapon in weapons:
                for _ in range(4):  # the first pick after the start may not take
                    (channel / "poke").write_text(f"{RING + 8:x} {struct.pack('<i', item).hex()}\n")  # the right slot
                    while (channel / "poke").exists():
                        step(1)
                    for _ in range(5):
                        if step(24, ["triangle"])["phase"] == "menu":
                            break
                        step(60)
                    step(100, ["triangle"], left=(255, 128))
                    step(60)
                    (channel / "dump").write_text("")
                    while not (channel / "ram.bin").exists():
                        step(1)
                        time.sleep(.01)
                    held = struct.unpack_from("<i", (channel / "ram.bin").read_bytes(), 0x1A7398)[0]
                    (channel / "ram.bin").unlink()
                    if held == item:
                        break
                check(f"the {weapon} is in hand", held == item)
                _, made = hits(data)
                missed = 0
                for _ in range(3):  # he fires, and it runs aside
                    foe = (SIDE, conv.to_kh2(start, info))
                    step(20)
                    step(8, ["circle"])
                    before, path = hits(data)[1], []
                    for tick in range(90):
                        way = min(1, tick * run / math.dist(start, moved))
                        at = tuple(a + (b - a) * way for a, b in zip(start, moved))
                        foe = (SIDE, conv.to_kh2(at, info))
                        step(1)
                        for m in game.cmd("mobys")["mobys"]:
                            if m["class"] == oclass and not m["dead"]:
                                path.append((tick, round(math.dist(m["position"][:2], at[:2]), 1)))
                    if hits(data)[1] == before:
                        missed += 1
                        print("    missed; the shot's distance from it:", path[::4][:12])
                if boss:
                    check("all three RYNO II volleys hit the moving boss", missed == 0)
                got, _ = hits(data, made)
                check(f"its shots turned to the foe that moved away ({len(got)} hits)", len(got) > 0 and all(h[0] == SIDE and h[1] > 0 for h in got))
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
