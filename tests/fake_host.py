"""A stand-in for KH2 and the plugin: runs bridge/guest.py in dc05 and checks where the stick leads.

    python3 tests/fake_host.py [--video x11]

Needs the RC2 data, the built guest and KH2's files, but not KH2 itself.
"""
import argparse
import math
import mmap
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "bridge"))
import guest

START = (-574.85, 0.0, -1204.38)


class FakeHost(threading.Thread):
    """The same order of reads and writes as plugin/probe.c, 60 times a second."""

    def __init__(self, data):
        super().__init__(daemon=True)
        self.d, self.ch = data, None
        self.sora, self.yaw, self.area, self.pause = list(START), 0.0, (12, 5), 0
        self.left, self.buttons, self.heading = (0.0, 0.0), 0, 0.0
        self.quit, self.held, self.track, self.last_tick = False, None, [], 0
        struct.pack_into("<4I", data, 0, 0, guest.VERSION, guest.SIZE, 1)
        struct.pack_into("<I", data, 0, guest.MAGIC)
        self.ch = guest.Channel(data)

    def add(self, offset, n=1):
        guest.store32(self.ch.addr + offset, self.ch.word(offset) + n, 3)

    def run(self):
        while not self.quit:
            began = time.monotonic()
            self.frame()
            time.sleep(max(0, 1/60 - (time.monotonic() - began)))

    def frame(self):
        self.add(16)
        frame, d = self.ch.word(16), self.d
        here = (frame, *self.area, 0, self.pause, self.buttons, 1, *self.sora)
        self.add(192)
        guest.LIVE.pack_into(d, 196, *here)
        self.add(192)
        seq = self.ch.word(32)
        if seq != self.ch.word(64):
            self.add(24)
        else:
            if seq:
                tick, x, y, z, yaw, *_, flags, world, room = guest.POSE.unpack_from(d, 68)
                if tick > self.last_tick:
                    self.last_tick = tick
                    self.add(20)
                    self.held = (x, y, z), yaw, flags, (world, room)
                else:
                    self.add(28)
            guest.REQUEST.pack_into(d, 36, *here)
            f = (math.sin(self.heading), math.cos(self.heading))
            eye = (self.sora[0] - 400*f[0], self.sora[1] - 200, self.sora[2] - 400*f[1])
            target = (self.sora[0], self.sora[1] - 120, self.sora[2])
            guest.EXTRA.pack_into(d, 128, *self.left, 0, 0, *eye, *target, self.yaw, 1)
            guest.store32(self.ch.addr + 32, seq + 1, 3)
        if self.held and self.held[2] & guest.DRIVE and not self.pause and self.held[3] == self.area:
            self.sora, self.yaw = list(self.held[0]), self.held[1]
        self.track.append(tuple(self.sora))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--video", default="offscreen")
    args = parser.parse_args()
    failed = []

    def check(name, ok, detail=""):
        print(("ok    " if ok else "FAIL  ") + name, detail, flush=True)
        if not ok:
            failed.append(name)

    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "ratchet.bridge"
        path.write_bytes(bytes(guest.SIZE))
        with path.open("r+b") as f:
            data = mmap.mmap(f.fileno(), 0)
        host = FakeHost(data)
        host.start()
        run = subprocess.Popen([sys.executable, ROOT / "bridge/guest.py", "--bridge", path, "--video", args.video])
        try:
            end = time.monotonic() + 60
            while not (host.held and host.held[2]) and run.poll() is None and time.monotonic() < end:
                time.sleep(.1)
            if not (host.held and host.held[2]):
                raise SystemExit("The guest never took over")
            time.sleep(1)
            check("starts where Sora stood", math.dist(host.sora, START) < 30, [round(v) for v in host.sora])
            for heading in (0, 41, 90, 200):
                host.heading = math.radians(heading)
                time.sleep(.4)
                f = (math.sin(host.heading), math.cos(host.heading))
                # On screen, KH2's right-handed axes with Y down put (z, -x) of the view to the right.
                for name, left, want in (("up", (0, -1), f), ("right", (1, 0), (f[1], -f[0])),
                                         ("down", (0, 1), (-f[0], -f[1])), ("left", (-1, 0), (-f[1], f[0]))):
                    a = host.sora
                    host.left = left
                    time.sleep(1)  # RC2 itself sometimes turns on the spot first, in its own levels too
                    b, yaw = host.sora, host.yaw
                    host.left = (0, 0)
                    time.sleep(.5)
                    move = (b[0]-a[0], b[2]-a[2])
                    length = math.hypot(*move)
                    along = (move[0]*want[0] + move[1]*want[1]) / length if length > 1 else 0
                    facing = math.sin(yaw)*want[0] + math.cos(yaw)*want[1]
                    check(f"camera {heading}, stick {name}", along > .9 and facing > .9 and length > 60,
                          f"{length:.0f} units, along {along:.2f}, facing {facing:.2f}")
            floor = host.sora[1]
            host.track.clear()
            host.buttons = guest.PAD["cross"]
            time.sleep(.25)
            host.buttons = 0
            time.sleep(1.2)
            top = floor - min(p[1] for p in host.track)
            check("jump goes up and lands", top > 80 and abs(host.sora[1] - floor) < 5, f"{top:.0f} units")
            host.pause, still = 1, list(host.sora)
            host.left = (0, -1)
            time.sleep(.5)
            check("pause holds", host.sora == still)
            host.left, host.sora = (0, 0), [800.0, 0.0, 900.0]
            time.sleep(.2)
            host.pause = 0
            time.sleep(.7)
            check("goes on where KH2 put Sora", math.dist(host.sora, (800, 0, 900)) < 30, [round(v) for v in host.sora])
            host.area = (5, 0)
            host.sora, host.held = [0.0, 0.0, 0.0], None
            end = time.monotonic() + 40
            while not (host.held and host.held[2] and host.held[3] == (5, 0)) and time.monotonic() < end:
                time.sleep(.1)
            check("next room", bool(host.held and host.held[3] == (5, 0)))
            print(f"{host.ch.word(20)} answers taken, {host.ch.word(28)} invalid")
            check("no invalid answers", host.ch.word(28) == 0)
        finally:
            if run.poll() is None:
                run.send_signal(2)
                try:
                    run.wait(15)
                except subprocess.TimeoutExpired:
                    run.kill()
            host.quit = True
            host.join()
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
