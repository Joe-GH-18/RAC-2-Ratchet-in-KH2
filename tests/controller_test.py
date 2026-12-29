"""Replay a fixed pad script on Oozla and on the synthetic course. Run from the project root.

    python3 tests/controller_test.py
    RC2_VIDEO=x11 python3 tests/controller_test.py

Each step is [ticks, optional space-separated buttons, optional left stick direction].
Every step continues from the last. The guest observes the original level on pass 1
and substitutes the course on pass 2. No pose corrections or teleports on either pass.
"""
import argparse
import csv
import math
import itertools
import json

import course
from rc2 import ROOT, RC2

DIRECTIONS = {"up": (128, 0), "down": (128, 255), "left": (0, 128), "right": (255, 128)}
RESULTS = ROOT / "build/reference"


def advance(game, ticks, buttons="", direction=None):
    stick = DIRECTIONS[direction] if direction else (128, 128)
    return game.step(ticks, buttons.split(), left=stick)


def read_trace(path, first, last, replaced):
    with path.open() as stream:
        samples = [r for r in csv.DictReader(stream) if first <= int(r["tick"]) <= last]
    if [int(s["tick"]) for s in samples] != list(range(first, last+1)):
        raise RuntimeError(f"{path}: missing or duplicate samples in ticks {first}..{last}")
    if any(int(s["room_loaded"]) != replaced for s in samples):
        raise RuntimeError(f"{path}: incorrect collision loaded")
    return samples


def transitions(samples, key):
    return [int(value) for value, _ in itertools.groupby(r[key] for r in samples)]


def validate(case, samples):
    name = case["name"]
    states = transitions(samples, "state")
    if states != case["states"]:
        raise RuntimeError(f"{name}: expected states {case['states']}, got {states}")
    if "sequences" in case and transitions(samples, "seq") != case["sequences"]:
        raise RuntimeError(f"{name}: incomplete animation sequence {transitions(samples, 'seq')}")
    if name == "fire_moving":
        ammo = [int(s["ammo"]) for s in samples if s["state"] == "2" and s["item"] == "30"]
        if not ammo or ammo[-1] >= ammo[0]:
            raise RuntimeError(f"{name}: no ammo spent while running, got {ammo}")


def record(script, room):
    name = room or "oozla"
    path = RESULTS / f"{name}.csv"
    path.unlink(missing_ok=True)
    windows = []
    with RC2(room=room, trace=path, args=["--unlock-all-gadgets"], log=f"{name}.log") as game:
        previous = game.play()["tick"]
        if room:
            course.check(game)
        for case in script:
            first = previous + 1
            for step in case["steps"]:
                answer = advance(game, *step)
                previous += step[0]
                if answer["tick"] != previous or answer["phase"] != "playing":
                    raise RuntimeError(f"{case['name']}: unexpected step result {answer}")
            windows.append((first, previous))
    samples = read_trace(path, windows[0][0], previous, bool(room))
    for case, (first, last) in zip(script, windows):
        validate(case, samples[first-windows[0][0]:last-windows[0][0]+1])
    print(f"{name}: {len(samples)} ticks, {len(script)} move checks passed ({path})", flush=True)
    return samples


def compare(original, converted):
    # Compare exact pose and animation samples, including the fractional blend.
    # Absolute tick counters include startup time. The room bit is checked above.
    skip = {"tick", "game_frame", "room_loaded"}
    differences = []
    for i, (a, b) in enumerate(zip(original, converted, strict=True), 1):
        changed = {key: [a[key], b[key]] for key in a if key not in skip and a[key] != b[key]}
        if changed:
            differences.append(dict(step=i, original=a["tick"], converted=b["tick"], fields=changed))
    return differences


def verify_stock(script, reference):
    """The control protocol rounds XYZ and yaw to four decimals and omits animation."""
    i = 0
    with RC2(args=["--unlock-all-gadgets"], log="stock.log") as game:
        game.play()
        for case in script:
            for ticks, *pad in case["steps"]:
                for _ in range(ticks):
                    hero = advance(game, 1, *pad)["hero"]
                    pose = reference[i]
                    i += 1
                    xyz = [float(pose[k]) for k in ("x", "y", "z")]
                    yaw = math.degrees(float(pose["yaw"]))
                    if (any(abs(a-b) > .00011 for a, b in zip(xyz, hero["position"], strict=True))
                            or abs(yaw-hero["yaw"]) > .00015
                            or int(pose["health"]) != hero["health"]
                            or int(pose["state"]) != hero["state"]):
                        raise RuntimeError(f"stock replay differs on {case['name']} tick {i}: {hero} vs {pose}")
    print(f"Stock replay: {i} ticks agree at control protocol precision.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-stock", action="store_true", help="also replay with --no-mods, one tick at a time")
    args = parser.parse_args()
    script = json.loads((ROOT / "tests/inputs/controller.json").read_text())
    course.build()
    RESULTS.mkdir(parents=True, exist_ok=True)
    report = RESULTS / "differences.json"
    report.unlink(missing_ok=True)
    reference = record(script, None)
    if args.verify_stock:
        verify_stock(script, reference)
    converted = record(script, "controller")
    differences = compare(reference, converted)
    report.write_text(json.dumps(differences, indent=2) + "\n")
    if differences:
        raise SystemExit(f"{len(differences)} of {len(reference)} ticks differ. First: {differences[0]}. See {report}")
    print(f"{len(reference)} ticks match exactly.")


if __name__ == "__main__":
    main()
