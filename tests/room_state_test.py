"""KH2 switches a group of a room's collision while Ratchet plays it: the guest mod puts the new state in place.
In hb25 a barrier (group 31, surface 0x972) stands in a passage. Ratchet runs at it while it is on, then it goes off.

    python3 tests/room_state_test.py
"""
import math, mmap, os, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
import kh2_to_rc2 as conv
from picture_test import files
from rc2 import RC2

EYE, CAMERA_VALID = 144, 172
BARRIER_X = -2361  # KH2 x of group 31's wall, which faces -x; it spans z -40 to 898 in KH2's live coordinates


def main():
    name, info = guest.prepare((guest.WORLDS.index("hb"), 25))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    live = ROOT / "build/rooms/hb25.test.bin"
    every = info["groups"]
    live.write_bytes(conv.room_state(name, info, every & ~(1 << 30)))  # its door's wall open, the barrier up
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    start = (BARRIER_X - 250, -40, 430)  # KH2 live: y down, a little above the floor
    with bridge.open("r+b") as a:
        link = mmap.mmap(a.fileno(), 0)
        eye, target = (start[0] - 600, start[1] - 150, start[2]), start  # looking along +x
        struct.pack_into("<7fI", link, EYE, *eye, *target, 0, 1)
        with RC2(room=name, spawn=conv.to_rc2(start, info), log="room_state.log",
                 env=dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_ROOM=str(live))) as game:
            game.play(60)
            game.step(60)
            kh2_x = lambda h: conv.to_kh2(h["position"], info)[0]
            before = kh2_x(game.step(1)["hero"])
            after = kh2_x(game.step(90, left=(128, 0))["hero"])
            check(f"the barrier stops him (KH2 x {before:.0f} -> {after:.0f}, barrier at {BARRIER_X})", before < after < BARRIER_X)
            live.write_bytes(conv.room_state(name, info, every & ~(1 << 30 | 1 << 31)))
            struct.pack_into("<I", link, guest.ROOM_NUMBER, 1)
            game.step(2)
            beyond = kh2_x(game.step(90, left=(128, 0))["hero"])
            check(f"gone, he runs on through ({after:.0f} -> {beyond:.0f})", beyond > BARRIER_X + 100)
            log = Path(game.log.name).read_text()
            check("the guest mod says so", "KH2 room changed" in log)
    live.unlink(missing_ok=True)
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
