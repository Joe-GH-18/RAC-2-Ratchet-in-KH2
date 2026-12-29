"""Ratchet hits KH2's foes, without KH2: foes are listed in a fake picture head as the plugin lists them, and his wrench
and gun must write hits on the one in front of him into the head's ring, never on the one behind him.

    python3 tests/foes_test.py [ROOM]
"""
import math, mmap, os, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from demo import select_weapon
from picture_test import files
from rc2 import RC2

FOES, HITS = 448, 1488  # bridge/picture.h: foes_frame, foes, hits_made, spare, then the foes; the ring of hits
AHEAD, BEHIND, SIDE = 0x845e7c70, 0x845f7ac0, 0x84600010
BUTTONS, EYE, CAMERA_VALID = 44, 144, 172  # bridge/protocol.h: the request's buttons, KH2's camera eye then target


def list_foes(data, foes, frame):
    for i, (id, at) in enumerate(foes):
        struct.pack_into("<I3f2i2I", data, FOES + 16 + 32 * i, id, *at, 100, 124, 0, 0)
    struct.pack_into("<2I", data, FOES, frame, len(foes))


def hits(data, since=0):
    made = struct.unpack_from("<I", data, FOES + 8)[0]
    return [struct.unpack_from("<I3f", data, HITS + 16 * (i % 32)) for i in range(max(since, made - 32), made)], made


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with bridge.open("r+b") as a, picture.open("r+b") as b:
        link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        spawn = (*middle[:2], info["high"][2])
        with RC2(room=name, spawn=spawn, log="foes.log", env=dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture))) as game:
            game.play(60)
            game.step(150)  # he is put down above the floor
            full = game.step(1)["hero"]["health"]
            start = game.step(1)["hero"]["position"]
            game.step(12, left=(128, 0))  # he runs the way he faces
            game.step(30)
            x, y, z = game.step(1)["hero"]["position"]
            yaw = math.atan2(y - start[1], x - start[0])
            frame = [0]

            def step(ticks, buttons=(), ahead=1.5, **sticks):
                out = None
                for _ in range(ticks):
                    frame[0] += 1
                    foes = [(AHEAD, (x + ahead * math.cos(yaw), y + ahead * math.sin(yaw), z)),
                            (BEHIND, (x - 3 * math.cos(yaw), y - 3 * math.sin(yaw), z))]
                    list_foes(data, [(id, conv.to_kh2(at, info)) for id, at in foes], frame[0])
                    out = game.step(1, buttons=buttons, **sticks)
                return out

            step(10)
            for _ in range(3):
                step(20, ["square"])
                step(20)
            wrench, made = hits(data)
            check(f"the wrench hits the foe in front ({len(wrench)} hits)", len(wrench) > 0 and all(h[0] == AHEAD for h in wrench))
            # In KH2's HP (guest/src/foes.cpp round_hp): Roxas's 3168 in 40 swings.
            check(f"a wrench hit has the 8 HP reduction ({sorted({round(h[1], 2) for h in wrench})})",
                  bool(wrench) and all(abs(h[1] - (3168 / 40 - 8)) < 1e-3 for h in wrench))
            # The Tesla Claw (the right slot of a new game's ring), at one further away than the wrench took him.
            select_weapon(lambda ticks, button=None, left=None: step(ticks, [button] if button else [], 8,
                                                                     **({"left": left} if left else {})))
            for _ in range(6):
                step(10, ["circle"], 8)
                step(10, (), 8)
            shots, made = hits(data, made)
            check(f"the Tesla Claw hits it ({len(shots)} hits)", len(shots) > 0 and all(h[0] == AHEAD for h in shots))
            # Raised it has 400 rounds, half of them defeat Roxas; a strike is 20 of the 9 a round does (foes.cpp kWeapons).
            check(f"a strike takes its share of Roxas's HP ({shots[0][1] if shots else None} HP)",
                  bool(shots) and abs(shots[0][1] - (3168 / 200 * 20 / 9 - 8)) < 0.5)
            # Gone from the list: no more hits.
            struct.pack_into("<2I", data, FOES, frame[0] + 1, 0)
            for _ in range(4):
                game.step(10, buttons=["circle"])
                game.step(10)
            check("a foe gone from the list is not hit", hits(data, made)[0] == [])
            # Aim: held fire turns him to a foe off to his side, and his shots hit it, not the one behind him.
            h = game.step(1)["hero"]
            x, y, z = h["position"]
            facing = math.radians(h["yaw"])
            side = facing + math.radians(50)
            struct.pack_into("<I", link, BUTTONS, guest.PAD["circle"])
            for _ in range(60):
                frame[0] += 1
                list_foes(data, [(SIDE, conv.to_kh2((x + 7 * math.cos(side), y + 7 * math.sin(side), z), info)),
                                 (BEHIND, conv.to_kh2((x - 5 * math.cos(facing), y - 5 * math.sin(facing), z), info))], frame[0])
                h = game.step(1, buttons=["circle"])["hero"]
            struct.pack_into("<I", link, BUTTONS, 0)
            turned = math.degrees(math.remainder(math.radians(h["yaw"]) - side, 2 * math.pi))
            shots, made = hits(data, made)
            check(f"held fire turns him to the foe at his side ({turned:.1f} degrees off)", abs(turned) < 3)
            check(f"the Lancer hits the foe he aims at ({len(shots)} hits)", len(shots) > 0 and all(hh[0] == SIDE for hh in shots))
            # KH2's camera: he runs and strafes the way it looks.
            struct.pack_into("<I", data, FOES + 4, 0)
            for name, buttons in (("runs", []), ("strafes", ["l2"])):
                look = facing + math.radians(120)
                eye = conv.to_kh2((x, y, z + 2), info)
                target = conv.to_kh2((x + 10 * math.cos(look), y + 10 * math.sin(look), z + 2), info)
                struct.pack_into("<7fI", link, EYE, *eye, *target, 0, 1)
                struct.pack_into("<I", link, CAMERA_VALID, 1)
                game.step(2, buttons=buttons)
                a = game.step(1, buttons=buttons)["hero"]
                b = game.step(30, buttons=buttons, left=(128, 0))["hero"]
                way = math.atan2(b["position"][1] - a["position"][1], b["position"][0] - a["position"][0])
                off = math.degrees(math.remainder(way - look, 2 * math.pi))
                check(f"he {name} the way KH2's camera looks ({off:.1f} degrees off)", abs(off) < 10)
                if buttons:
                    off = math.degrees(math.remainder(math.radians(b["yaw"]) - look, 2 * math.pi))
                    check(f"strafing he faces where KH2's camera looks ({off:.1f} degrees off)", abs(off) < 3)
                game.step(30)
            struct.pack_into("<I", link, CAMERA_VALID, 0)
            # KH2's HP of Sora shows as his Nanotech, never 0 in RC2.
            for hp, most in ((30, 60), (60, 60), (0, 60)):
                struct.pack_into("<2i", data, 2000, hp, most)
                health = game.step(3)["hero"]["health"]
                check(f"Sora's HP {hp} of {most} is his health {health}", health == max(1, math.ceil(hp / most * full)))
            log = Path(game.log.name).read_text()
            print("\n".join(l for l in log.splitlines() if "[mod kh2-guest]" in l)[-1500:])
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
