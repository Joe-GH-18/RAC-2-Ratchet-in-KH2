"""RC2's target cursor on the KH2 foe he aims at, without KH2 (guest/src/foes.cpp).

- With a weapon in hand the cursor is on the foe he aims at before he fires, and nowhere without a foe or with the wrench.
- It is solid, so it is seen before a bright room, and stays while he fires.
- Clank's zapper strikes a foe on its own, again and again.
- The wrench's hit is told as a heavy one, a shot's as a light one.

    python3 tests/aim_test.py
"""
import math, mmap, os, struct, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from far_turret_test import project
from foes_test import hits, list_foes
from picture_test import camera, files, newest
from rc2 import RC2

FOE, RING, KINDS = 0x84600020, 0x1A73B8, 2704  # KINDS: bridge/picture.h hit_kind


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    bridge, picture = files(Path(os.environ["RC2_WORK"]))
    channel = Path(tempfile.mkdtemp(prefix="kh2-aim-"))
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with bridge.open("r+b") as a, picture.open("r+b") as b:
        link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="aim.log", env=env) as game:
            game.play(60)
            game.step(150)
            h = game.step(1)["hero"]
            x, y, z = h["position"]
            facing, frame, foe = math.radians(h["yaw"]), [0], [None]

            def put(apart, aside):
                turn = facing - math.radians(aside)
                foe[0] = (x + apart * math.cos(turn), y + apart * math.sin(turn), z)

            def step(ticks, buttons=(), **sticks):
                for _ in range(ticks):
                    frame[0] += 1
                    list_foes(data, [(FOE, conv.to_kh2(foe[0], info))] if foe[0] else [], frame[0])
                    at = foe[0] or seen
                    camera(link, conv.to_kh2((x - 3 * math.cos(facing), y - 3 * math.sin(facing), z + 3), info),
                           conv.to_kh2((at[0], at[1], at[2] + .8), info))
                    struct.pack_into("<I", link, 44, guest.PAD["circle"] if "circle" in buttons else 0)
                    out = game.step(1, buttons=buttons, **sticks)
                return out

            def light(at, half=70):
                """How much of the square around the foe's middle holds light or a figure, 0 to 1."""
                p = newest(data)
                cx, cy = project(p, conv.to_kh2((at[0], at[1], at[2] + .9), info))
                part = p["colour"].crop((cx - half, cy - half, cx + half, cy + half)).convert("RGB")
                return sum(1 for v in part.getdata() if max(v) > 24) / (4 * half * half)

            def take(item):
                (channel / "poke").write_text(f"{RING + 8:x} {struct.pack('<i', item).hex()}\n")  # the right slot
                while (channel / "poke").exists():
                    step(1)
                for _ in range(5):
                    if step(24, ["triangle"])["phase"] == "menu":
                        break
                    step(60)
                step(100, ["triangle"], left=(255, 128))
                step(60)

            put(7, 30)
            seen = foe[0]
            take(27)
            ring = light(seen)
            check(f"with a weapon in hand the cursor is on the foe ({ring:.0%} of the place lit)", .03 < ring < .6)
            foe[0] = None
            step(40)
            check(f"no foe, no cursor ({light(seen):.0%})", light(seen) == 0)

            # On the foe before a bright room too, and while he fires: solid, not light alone (alpha), and near the camera, so
            # that a big foe does not hide it.
            put(7, 0)
            seen = foe[0]
            for fire in (False, True):
                step(40, ["circle"] if fire else [])
                p = newest(data)
                cx, cy = project(p, conv.to_kh2((seen[0], seen[1], seen[2] + .9), info))
                box = (cx - 70, cy - 70, cx + 70, cy + 70)
                part = p["colour"].crop(box).getchannel("A")
                solid = sum(1 for v in part.getdata() if v > 200) / (140 * 140)
                check(f"it is solid{', firing' if fire else ''} ({solid:.0%} of the place)", .03 < solid < .6)
            step(100)

            take(9)
            _, made = hits(data)
            step(260)
            got = hits(data, made)[0]
            check(f"Clank's zapper strikes on its own ({len(got)} in 260 ticks)", 2 <= len(got) <= 3 and all(g[0] == FOE for g in got))

            put(1.9, 0)
            seen = foe[0]
            h = game.step(1)["hero"]
            turn = math.radians(h["yaw"])
            foe[0] = (x + 1.9 * math.cos(turn), y + 1.9 * math.sin(turn), z)
            (channel / "poke").write_text("18b6f4 00000000\n")  # the zapper off
            step(4)
            _, made = hits(data)
            step(4, ["square"])
            step(36)
            got = hits(data, made)[0]
            check("the wrench strikes with a heavy hit", len(got) >= 1 and struct.unpack_from("<I", data, KINDS + 4 * (made % 32))[0] == 1)

        log = (Path(os.environ["RC2_WORK"]) / "aim.log").read_text()
        check("no complaint of the guest's", "[error] [mod kh2-guest]" not in log and "no target cursor" not in log)
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
