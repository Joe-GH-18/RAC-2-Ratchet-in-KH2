"""KH2's hits on Sora reach Ratchet in RC2, and the Shield Charger keeps them off, without KH2. The test plays the
plugin's part in the picture head: Sora's HP, and hits in the hurt ring (bridge/picture.h). The guest posts each to him
as RC2's own hit (guest/src/foes.cpp, hurt): without the shield he is thrown back (state 22) and keeps his health, which
follows Sora's; with the shield up it says so to the plugin (head->shield), and the shield takes the hits until it
breaks. RC2 never kills him.

The Shield Charger is not in Quick Select: it is picked in RC2's own menu (Start, Weapons, row 2 column 4), which
puts the shield up at once.

    python3 tests/shield_test.py
"""
import mmap, os, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
from picture_test import files
from rc2 import RC2

SORA, HURTS_MADE, SHIELD, HURT = 2000, 2008, 2012, 2016  # bridge/picture.h
SHIELD_CLASSES = (2652, 4498)  # first version, raised (guest/src/upgrades.cpp)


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
        struct.pack_into("<2iII", data, SORA, 60, 60, 0, 0)
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="shield.log", env=env) as game:
            game.play(60)
            game.step(150)
            made = [0]

            def hit(damage):
                struct.pack_into("<2fiI", data, HURT + 16 * (made[0] % 8), 1, 0, damage, 0)
                made[0] += 1
                struct.pack_into("<I", data, HURTS_MADE, made[0])

            def states(ticks):
                return [game.step(1)["hero"] for _ in range(ticks)]

            def shield_up():
                return any(m["class"] in SHIELD_CLASSES for m in game.cmd("mobys")["mobys"])

            def flag():
                return struct.unpack_from("<I", data, SHIELD)[0]

            full = game.step(1)["hero"]["health"]
            hit(6)
            seen = states(20)
            check(f"a hit on Sora makes him flinch (states {sorted({h['state'] for h in seen})})", any(h["state"] == 22 for h in seen))
            check("and his health stays Sora's", all(h["health"] == full for h in seen))
            check("no shield, no shield flag", flag() == 0)
            game.step(120)
            # Sora's HP falling with no hit in the ring (a hit the plugin did not see): he flinches all the same.
            struct.pack_into("<i", data, SORA, 50)
            seen = states(30)
            check(f"Sora's HP falling with no hit told makes him flinch (states {sorted({h['state'] for h in seen})})",
                  any(h["state"] == 22 for h in seen))
            game.step(120)  # the flinch is over
            struct.pack_into("<i", data, SORA, 60)
            seen = states(60)
            check(f"and rising does not (states {sorted({h['state'] for h in seen})})", all(h["state"] != 22 for h in seen))
            game.step(60)

            for press, ticks in (("start", 10), (None, 60), ("cross", 6), (None, 60), ("down", 4), (None, 12), ("right", 4),
                                 (None, 12), ("right", 4), (None, 12), ("right", 4), (None, 20), ("cross", 6), (None, 30),
                                 ("triangle", 6), (None, 30), ("triangle", 6), (None, 120)):
                game.step(ticks, buttons=[press] if press else [])
            check("the Shield Charger picked in RC2's menu puts the shield up", shield_up())
            check("the guest tells the plugin", flag() == 1)

            seen = []
            for _ in range(5):
                hit(6)
                seen += states(30)
            check(f"shielded, he does not flinch (states {sorted({h['state'] for h in seen})})", all(h["state"] != 22 for h in seen))
            check("the shield holds after 5 hits", shield_up())

            lowest, broke = full, None
            for n in range(60):
                hit(6)
                seen = states(20)
                lowest = min([lowest] + [h["health"] for h in seen])
                if not shield_up():
                    broke = n + 6
                    break
            check(f"hits wear the shield down (broke at hit {broke})", broke is not None)
            game.step(10)
            check("the flag is down with it", flag() == 0)
            check(f"RC2 never killed him (lowest health {lowest})", lowest >= 1 and all(h["state"] != 57 for h in seen))
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
