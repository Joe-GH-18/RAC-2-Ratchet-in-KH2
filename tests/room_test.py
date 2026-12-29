"""Compare KH2 polygons with live OpenRAC collision and movement.

    python3 tests/room_test.py ROOM [--rays 2000] [--strict]

Half the default probes start above the room, including the original 400 seed-1
rays. The second half starts just over individual floors so that ceilings
do not mask lower storeys.
"""
import argparse
import csv
import itertools
import json
import random
import sys

from rc2 import ROOT, RC2

sys.path.insert(0, str(ROOT / "tools/collision"))
import kh2_to_rc2 as conv


def room_triangles(room, info):
    scale, offset = info["scale"], info["offset"]
    walking, rays = [], []
    for corners, normal in conv.room_polys(room):
        points = [(x/scale + offset[0], -z/scale + offset[1], y/scale + offset[2])
                  for x, y, z in corners]
        for i in range(1, len(points)-1):
            a, b, c = points[0], points[i], points[i+1]
            n = conv.cross(conv.sub(b, a), conv.sub(c, a))
            if abs(n[2]) < 1e-8:
                continue
            if normal[1] > .05:
                walking.append((a, b, c))
            # Match OpenRAC control.cpp::floor_height on the original geometry.
            # 'ground' is two-sided and skips slopes steeper than ~53 degrees.
            if n[2]**2 >= .36 * conv.dot(n, n):
                rays.append((a, b, c))
    return walking, rays


def heights(x, y, triangles):
    for a, b, c in triangles:
        d = (b[0]-a[0])*(c[1]-a[1]) - (c[0]-a[0])*(b[1]-a[1])
        u = ((x-a[0])*(c[1]-a[1]) - (c[0]-a[0])*(y-a[1])) / d
        v = ((b[0]-a[0])*(y-a[1]) - (x-a[0])*(b[1]-a[1])) / d
        if min(u, v, 1-u-v) >= -1e-4:
            yield a[2] + u*(b[2]-a[2]) + v*(c[2]-a[2])


def probes(info, triangles, count):
    rng = random.Random(1)
    lo, hi = info["low"], info["high"]
    for _ in range((count+1)//2):
        yield rng.uniform(lo[0], hi[0]), rng.uniform(lo[1], hi[1]), hi[2]+1
    for _ in range(count//2):
        a, b, c = rng.choice(triangles)
        u, v = rng.random(), rng.random()
        if u + v > 1:
            u, v = 1-u, 1-v
        x, y, z = (p*(1-u-v) + q*u + r*v for p, q, r in zip(a, b, c))
        yield x, y, z+.25


def describe(errors):
    if not errors:
        return "no hits"
    values = sorted(errors)
    return (f"{len(values)} hits, median {values[len(values)//2]:.4f}, "
            f"99% {values[int(len(values)*.99)]:.4f}, worst {values[-1]:.4f}")


def below(x, y, top, triangles):
    return max((z for z in heights(x, y, triangles) if z <= top), default=None)


def nearby_match(x, y, top, actual, triangles):
    # A vertex can round sideways by 1/32 in either axis at normal precision.
    # Record a witness for an edge-sensitive result, never turn it into a pass.
    for dx, dy in itertools.product((0, -1/32, 1/32), repeat=2):
        if dx == dy == 0:
            continue
        z = below(x+dx, y+dy, top, triangles)
        if z == actual or (z is not None and actual is not None and abs(z-actual) <= .075):
            return dict(dx=dx, dy=dy, kh2=z)
    return None


def check_rays(game, room, info, triangles, count):
    errors, holes, extra, large = [], 0, 0, 0
    details = []
    for x, y, top in probes(info, triangles, count):
        expected = below(x, y, top, triangles)
        r = game.cmd("ground", position=[x, y, top], above=0, depth=top-info["low"][2]+2)
        if not r["ok"]:
            raise RuntimeError(r)
        actual = r["position"][2] if r["found"] else None
        if expected is None and actual is None:
            continue
        if actual is None:
            holes += 1
        elif expected is None:
            extra += 1
        else:
            errors.append(abs(expected-actual))
            if errors[-1] <= .075:  # ~1/16 XY cell precision projected onto a slope
                continue
            large += 1
        details.append(dict(x=x, y=y, top=top, kh2=expected, rc2=actual,
                            nearby=nearby_match(x, y, top, actual, triangles)))
    nearby = sum(d["nearby"] is not None for d in details)
    report = game.work / f"{room}_rays.json"
    report.write_text(json.dumps(details, indent=2) + "\n")
    print(f"{room}: {count} rays, {describe(errors)}; {holes} missing, {extra} extra, "
          f"{large} over 0.075 units; {info['coarsened']} coarse cells. "
          f"{nearby}/{len(details)} outliers match nearby KH2 geometry. See {report}")
    return len(details)


def walk(game):
    ticks = []
    for leg in range(16):
        stick = [(128, 0), (255, 128), (128, 255), (0, 128), (230, 30), (30, 230)][leg % 6]
        for t in range(45):
            buttons = ["cross"] if leg % 3 == 2 and t < 12 else []
            ticks.append(game.step(1, buttons=buttons, left=stick)["tick"])
    return ticks


def check_walk(room, triangles, ticks, trace):
    # The guest stream is buffered until OpenRAC exits. Match the exact ticks
    # because loading and screenshots also advance the game.
    with trace.open() as stream:
        poses = {int(row["tick"]): row for row in csv.DictReader(stream)}
    errors, airborne, missing, states = [], 0, 0, set()
    for tick in ticks:
        hero = poses.get(tick)
        if not hero or hero["room_loaded"] != "1":
            raise RuntimeError(f"{room}: no guest pose on converted collision at tick {tick}")
        state = int(hero["state"])
        states.add(state)
        if state not in (0, 2):
            continue
        # RC2 can stay in run state while falling off a ledge (he00, X=501).
        if int(hero["flags"]) & 0x10:  # OPENRAC_POSE_AIRBORNE
            airborne += 1
            continue
        x, y, z = (float(hero[k]) for k in ("x", "y", "z"))
        nearest = min(heights(x, y, triangles), key=lambda h: abs(z-h), default=None)
        if nearest is None:
            missing += 1
            continue
        errors.append(abs(z-nearest))
    print(f"{room}: grounded idle/run feet {describe(errors)}, {missing} over no surface; "
          f"{airborne} airborne idle/run ticks; states {sorted(states)}")
    if not errors:
        raise RuntimeError(f"{room}: no idle or run samples over KH2 ground")
    return missing


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("room")
    parser.add_argument("--rays", type=int, default=2000)
    parser.add_argument("--strict", action="store_true", help="fail on any ray outlier or unsupported idle/run sample")
    args = parser.parse_args()
    if args.rays < 1:
        parser.error("--rays must be positive")
    room = args.room
    info = json.loads((ROOT / f"build/rooms/{room}.json").read_text())
    walking, rays = room_triangles(room, info)
    flat = [t for t in walking if max(p[2] for p in t) - min(p[2] for p in t) < .01]
    def area(t):
        return abs(conv.cross(conv.sub(t[1], t[0]), conv.sub(t[2], t[0]))[2])
    best = max(flat or walking, key=area)
    start = [sum(p[k] for p in best)/3 + (.3 if k == 2 else 0) for k in range(3)]
    trace = ROOT / f"build/rac2/{room}_walk.csv"
    trace.unlink(missing_ok=True)
    with RC2(1, room=room, spawn=start, trace=trace, log="room.log") as game:
        game.play()
        if "KH2 room in place" not in (game.work / "room.log").read_text():
            raise RuntimeError(f"{room}: guest did not confirm collision replacement, see {game.log.name}")
        problems = check_rays(game, room, info, rays, args.rays)
        game.step(60)
        game.cmd("shot", path=str(game.work / f"{room}_a.png"))
        game.step(2)
        ticks = walk(game)
        game.cmd("shot", path=str(game.work / f"{room}_b.png"))
        game.step(3)
    problems += check_walk(room, walking, ticks, trace)
    return int(args.strict and problems != 0)


if __name__ == "__main__":
    sys.exit(main())
