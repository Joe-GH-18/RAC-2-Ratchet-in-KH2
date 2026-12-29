"""Every weapon of Ratchet's against three KH2 foes, without KH2 (guest/src/bodies.cpp, foes.cpp): each foe has an enemy's
body in RC2, so RC2's own weapons must find and strike it, and do what makes them what they are: the Bouncer's ball
bursts into small ones, the Plasma Coil's lightning jumps to the foes around, rockets turn, turrets and drones shoot,
the Sheepinator leaves a sheep, the Zodiac takes them all.

Foe 1 stands ahead of him, foe 2 a little to his left, foe 3 behind it to his right.

    python3 tests/weapons_test.py [ITEM ...]      a part of them; parts run side by side with a folder each (RC2_WORK)
"""
import math, mmap, os, struct, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from foes_test import hits, list_foes
from picture_test import camera, files
from rc2 import RC2

FOE = 0x84000001
HELD, RING, AMMO, KINDS = 0x1A7398, 0x1A73B8, 0x139688, 2704  # the last in the head (picture.h hit_kind)
ROXAS = 3168
# item: name, how far foe 1 stands, ticks fire is held, ticks watched, the foes that must be struck, what a round must do
# to foe 1 in shares of what it is worth (ROXAS / half the rounds), low and high; None: no rounds.
WEAPONS = {
    10: ("wrench", 2, 6, 60, {1}, None),
    12: ("Bomb Glove", 7, 6, 180, {1, 2}, (.4, 2.5)),
    14: ("Visibomb", 7, 6, 160, {1}, (.5, 1.5)),
    16: ("Sheepinator", 5, 90, 160, {1}, None),
    18: ("Tesla Claw", 7, 60, 100, {1, 3}, (.3, 2)),
    22: ("Chopper", 7, 20, 120, {1}, (.3, 2)),
    23: ("Pulse Rifle", 7, 50, 120, {1}, (.5, 1.5)),
    24: ("Seeker Gun", 7, 6, 140, {1}, (.5, 2)),
    25: ("Hoverbomb Gun", 7, 30, 180, {1}, (.3, 2)),
    26: ("Blitz Gun", 7, 6, 60, {1}, (.5, 2)),
    27: ("Minirocket Tube", 7, 4, 100, {1}, (.5, 1.5)),
    28: ("Plasma Coil", 7, 50, 180, {1, 2, 3}, (.4, 2.5)),
    29: ("Lava Gun", 7, 60, 100, {1}, (.3, 2)),
    30: ("Lancer", 7, 20, 60, {1}, (.3, 2)),
    31: ("Synthenoids", 5, 6, 400, {1}, None),
    32: ("Spiderbot", 2.5, 6, 260, {1}, (.3, 2)),
    37: ("Bouncer", 7, 4, 140, {1}, (.5, 2.5)),
    41: ("Miniturret Glove", 7, 6, 400, {1}, (.2, 2)),
    42: ("Gravity Bomb", 7, 6, 200, {1}, (.3, 2.5)),
    43: ("Zodiac", 7, 10, 200, {1, 2, 3}, None),
    44: ("RYNO II", 7, 20, 100, {1}, (.3, 2.5)),
    45: ("Shield Charger", 2, 6, 300, {1}, None),
    53: ("Walloper", 2, 6, 80, {1}, None),
}
SUMMONED = {31, 45}  # used as they are picked; the weapon in hand before stays
SMALL_BALLS, SHEEP = 3790, 3760


def main(*wanted):
    items = [int(i) for i in wanted] or list(WEAPONS)
    name, info = guest.prepare((guest.WORLDS.index("dc"), 5))
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    bridge, picture = files(Path(os.environ["RC2_WORK"]))
    channel = Path(tempfile.mkdtemp(prefix="kh2-weapons-"))
    env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
    middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
    with bridge.open("r+b") as fa, picture.open("r+b") as fb:
        link, data = mmap.mmap(fa.fileno(), 0), mmap.mmap(fb.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        struct.pack_into("<2iII", data, 2000, 60, 60, 0, 0)
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="weapons.log", env=env) as game:
            game.play(60)
            h = game.step(150)["hero"]
            home, facing = h["position"], math.radians(h["yaw"])
            foes, frame = {}, [0]

            def at(ahead, side):
                return (home[0] + ahead * math.cos(facing) - side * math.sin(facing),
                        home[1] + ahead * math.sin(facing) + side * math.cos(facing), home[2])

            def step(ticks, buttons=(), **sticks):
                out = None
                for _ in range(ticks):
                    frame[0] += 1
                    list_foes(data, [(FOE + i - 1, conv.to_kh2(p, info)) for i, p in foes.items()], frame[0])
                    camera(link, conv.to_kh2((*at(-4, 0)[:2], home[2] + 3), info), conv.to_kh2((*at(5, 0)[:2], home[2] + .8), info))
                    struct.pack_into("<I", link, 44, guest.PAD["circle"] if "circle" in buttons else 0)
                    out = game.step(1, buttons=buttons, **sticks)
                return out

            def memory():
                (channel / "dump").write_text("")
                for _ in range(300):
                    step(1)
                    if (channel / "ram.bin").exists():
                        break
                    time.sleep(.01)
                ram = (channel / "ram.bin").read_bytes()
                (channel / "ram.bin").unlink()
                return struct.unpack_from("<i", ram, HELD)[0], struct.unpack_from("<56i", ram, AMMO)

            def take(item):
                for _ in range(5):  # the first after the start may not take (the same with the guest before)
                    (channel / "poke").write_text(f"{RING + 8:x} {struct.pack('<i', item).hex()}\n")
                    while (channel / "poke").exists():
                        step(1)
                    for _ in range(5):
                        if step(24, ["triangle"])["phase"] == "menu":
                            break
                        step(60)
                    step(100, ["triangle"], left=(255, 128))
                    step(60)
                    held, ammo = memory()
                    if held == item or item in SUMMONED:
                        return held, ammo
                return held, ammo

            for item in items:
                name, ahead, press, watch, must, share = WEAPONS[item]
                foes.clear()
                if item in SUMMONED:
                    foes.update({1: at(ahead, 0)})
                held, before = take(item) if item != 10 else memory()
                check(f"{name}: in hand", held == item or item == 10 or item in SUMMONED)
                foes.update({1: at(ahead, 0), 2: at(ahead + .5, 3), 3: at(ahead + 3, -2.5)})
                step(30)
                _, since = hits(data)
                got, balls, sheep, heavy = [], 0, 0, set()
                used = None
                for tick in range(watch):
                    fire = tick < press and item not in SUMMONED or item == 32 and 100 <= tick < 106  # again: it goes off
                    step(1, ["square" if item == 10 else "circle"] if fire else [])
                    if tick == press + 1:
                        after = memory()[1]
                        used = before[item] - after[item]
                    new, made = hits(data, since)
                    for i in range(since, made):
                        heavy.add(struct.unpack_from("<I", data, KINDS + 4 * (i % 32))[0])
                    since = made
                    got += new
                    if tick % 4 == 0 and item in (16, 37):
                        now = [m["class"] for m in game.cmd("mobys")["mobys"] if not m["dead"]]
                        balls, sheep = max(balls, now.count(SMALL_BALLS)), max(sheep, now.count(SHEEP))
                used = max(used or 0, before[item] - memory()[1][item])
                struck = {q[0] - FOE + 1 for q in got}
                total = sum(q[1] for q in got if q[0] == FOE)
                check(f"{name}: strikes foes {sorted(struck)}, {len(got)} hits, {total:.0f} HP of the one ahead", must <= struck)
                if share:
                    # One deduction per report at most, shared across partial rounds.
                    reports = sum(q[0] == FOE for q in got)
                    rounds = max(1, used)
                    worth = ROXAS / (before[item] / 2) * rounds - 8 * min(rounds, reports)
                    check(f"{name}: {used} rounds of {before[item]} do {total / worth:.2f} of their worth to it",
                          share[0] <= total / worth <= share[1])
                if item in (10, 53):
                    check(f"{name}: one heavy hit a swing", heavy == {1} and sum(q[0] == FOE for q in got) == 1)
                elif item != 45:
                    check(f"{name}: light hits", 1 not in heavy)
                if item == 41:
                    check("turret bullets keep their share of a round", any(q[1] >= 5.9 for q in got))
                if item in (16, 43):
                    check("finisher covers the full 124 HP", any(q[1] >= 124 for q in got))
                if item == 37:
                    check(f"{name}: its ball bursts into small ones ({balls})", balls >= 5)
                if item == 16:
                    check(f"{name}: a sheep stands there", sheep >= 1)
                foes.clear()
                step(60 if item != 31 else 10)
        log = (Path(os.environ["RC2_WORK"]) / "weapons.log").read_text(errors="replace")
        check("no complaint of the guest's", "[error] [mod kh2-guest]" not in log and "of no weapon known" not in log)
        for line in log.splitlines():
            if "of no weapon known" in line or "[error] [mod kh2-guest]" in line:
                print("   ", line)
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
