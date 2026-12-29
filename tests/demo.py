"""Watch the guest on KH2's bb00 collision. Run 'python3 tests/demo.py --check' for the offscreen weapon test."""
import argparse
import os
import time

from controller_test import RESULTS, read_trace
from rc2 import RC2


def select_weapon(move):
    # Oozla's opening help messages consume Triangle. Release it and let the
    # message fade before retrying. Never push the stick until a menu opens.
    for _ in range(5):
        opened = move(24, "triangle")
        if opened["phase"] == "menu":
            break
        if opened["phase"] != "playing":
            raise RuntimeError(f"unexpected phase during Quick Select: {opened}")
        move(60)
    else:
        raise RuntimeError("Triangle did not open Quick Select")
    selected = move(100, "triangle", (0, 128))
    equipped = move(60)
    fired = move(36, "circle")
    return [s["tick"] for s in (opened, selected, equipped, fired)]


def check_weapon(samples, ticks):
    begin, end, equipped, fired = ticks
    rows = {int(s["tick"]): s for s in samples}
    paused = [rows[t] for t in range(begin, end+1)]
    if any(s["phase"] != "5" for s in paused):
        raise RuntimeError("Quick Select closed before Triangle was released")
    for field in ("game_frame", "x", "y", "z"):
        if len({s[field] for s in paused}) != 1:
            raise RuntimeError(f"{field} changed during Quick Select")
    before, after, shot = (rows[t] for t in (begin, equipped, fired))
    if after["phase"] != "3" or before["item"] != "30" or after["item"] != "18":
        raise RuntimeError(f"unexpected equip result: {before} -> {after}")
    if shot["item"] != after["item"] or not 0 <= int(shot["ammo"]) < int(after["ammo"]):
        raise RuntimeError(f"expected a shot from item 18: {after} -> {shot}")
    print(f"Quick Select: held for {end-begin} ticks with the game clock paused. "
          f"Item 30 -> 18, ammo {after['ammo']} -> {shot['ammo']}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="only run the offscreen Quick Select test")
    parser.add_argument("--loops", type=int, default=2, help="movement repetitions in the window")
    args = parser.parse_args()
    if args.loops < 1:
        parser.error("--loops must be positive")
    video = "offscreen" if args.check else os.environ.get("RC2_VIDEO", "x11" if os.environ.get("DISPLAY") else "wayland")
    trace = RESULTS / "bb00.csv"
    trace.unlink(missing_ok=True)
    with RC2(room="bb00", spawn=(502.67, 509, 589.3), args=["--unlock-all-gadgets"],
             trace=trace, log="demo.log", video=video) as game:
        start = game.play()["tick"]

        def move(ticks, buttons="", left=(128, 128)):
            if args.check:
                return game.step(ticks, buttons.split(), left=left)
            # Even with vsync disabled the demonstration never runs faster than 60 Hz.
            began = time.monotonic()
            for i in range(0, ticks, 3):
                result = game.step(min(3, ticks-i), buttons.split(), left=left)
                time.sleep(max(0, began + min(i+3, ticks)/60 - time.monotonic()))
            return result

        move(30)
        ticks = select_weapon(move)
        if not args.check:
            for _ in range(args.loops):
                move(42, "", (128, 0))
                move(14, "cross", (128, 0))
                move(7)
                move(20, "cross")
                move(70)
                move(12, "r1")
                move(14, "r1 cross")
                move(125, "cross")
                move(72)
                for delay in (14, 17, 65):
                    move(6, "square")
                    move(delay)
                move(14, "cross")
                move(10, "square")
                move(60)
                move(55, "", (128, 255))
                move(22)
                move(14, "l2", (255, 128))
                move(14, "l2 cross", (255, 128))
                move(65, "l2")
                move(20)
                move(35, "circle")
                move(30)
    check_weapon(read_trace(trace, start, ticks[-1], True), ticks)


if __name__ == "__main__":
    main()
