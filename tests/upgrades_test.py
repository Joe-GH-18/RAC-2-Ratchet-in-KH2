"""Ratchet at his strongest (guest/src/upgrades.cpp), in RC2 without KH2: every owned weapon at its last version and all
his Nanotech. RC2's own memory is read through the guest's test channel (KH2_TEST_CHANNEL dump).

    python3 tests/upgrades_test.py
"""
import mmap, os, re, struct, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
from picture_test import files
from rc2 import RC2

ITEM_ROW, ITEM_OWNED, EXPERIENCE, BOOSTS = 0x139568, 0x1A7AF8, 0x1A7A0C, 0x1A7A28
MOST_HEALTH = 0x18C2F0
LANCER, MINIROCKET = 18, 26  # (rc2 item ids, homing_test.py)


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    bridge, picture = files(Path(os.environ["RC2_WORK"]))
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with picture.open("r+b") as b:
        data = mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        struct.pack_into("<2iII", data, 2000, 60, 60, 0, 0)  # Sora's HP, full (bridge/picture.h)
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        channel = Path(tempfile.mkdtemp(prefix="kh2-upgrades-"))
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="upgrades.log", env=env) as game:
            game.play(60)
            game.step(240)

            def ram():
                (channel / "dump").write_text("")
                while (channel / "dump").exists():
                    game.step(1)
                return (channel / "ram.bin").read_bytes()

            m = ram()
            owned = [i for i in range(56) if m[ITEM_OWNED + i]]
            log = Path(game.log.name).read_text()
            raised = {int(a): (int(b), int(c)) for a, b, c in re.findall(r"item (\d+) raised from row (\d+) to (\d+)", log)}
            print(f"owned {owned}\nraised {raised}")
            check(f"weapons were raised ({len(raised)} of {len(owned)} owned items)", len(raised) >= 10)
            check("the Lancer among them", LANCER in raised)
            check("each to its row now", all(m[ITEM_ROW + i] == to for i, (_, to) in raised.items()))
            check("Nanotech experience all", struct.unpack_from("<i", m, EXPERIENCE)[0] >= 0x40000000)
            check("and all ten boosts", all(m[BOOSTS + i] for i in range(10)))
            most = struct.unpack_from("<i", m, MOST_HEALTH)[0]
            hero = game.step(1)["hero"]
            print(f"most health {most}, health {hero['health']}")
            check(f"his most health is far above a fresh game's ({most})", most >= 40)
            check("and his health shows Sora's full HP as full", hero["health"] == most)
            # Stepping again does not move a weapon on: they are at their last rows.
            game.step(130)
            m2 = ram()
            check("a second round changes nothing", all(m2[ITEM_ROW + i] == m[ITEM_ROW + i] for i in range(56)))
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
