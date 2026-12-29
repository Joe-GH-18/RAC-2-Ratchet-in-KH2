"""The Python and C views of the bridge, and the axes. No game files needed."""
import math
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision")]
import guest
import kh2_to_rc2 as conv


class BridgeTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "needs a C compiler")
    def test_layout_matches_header(self):
        fields = ("accepted", "missed", "invalid", "request", "sent_frame", "reply", "tick", "place", "place_at", "view",
                  "left", "zoom", "room_number", "room_applied", "generation", "live_frame", "groups_on")
        body = "".join(f'printf("%zu ", offsetof(Bridge, {f}));' for f in fields)
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "t.c").write_text(f'#include <stdio.h>\n#include "{ROOT}/bridge/protocol.h"\n'
                                         f'int main(void) {{ {body} printf("%zu %u", sizeof(Bridge), RK_VERSION); }}')
            subprocess.run(["cc", "-std=c11", "t.c", "-o", "t"], cwd=d, check=True)
            got = subprocess.run([f"{d}/t"], capture_output=True, text=True, check=True).stdout
        self.assertEqual([int(v) for v in got.split()],
                         [20, 24, 28, 32, 36, 64, 68, 104, 108, 120, 128, 176, guest.ROOM_NUMBER, guest.ROOM_APPLIED, 192, 196, 224,
                          guest.SIZE, guest.VERSION])
        self.assertLessEqual(224 + guest.GROUPS.size, guest.SIZE)
        self.assertEqual(36 + guest.REQUEST.size, 64)
        self.assertEqual(68 + guest.POSE.size, 102)
        self.assertEqual(128 + guest.EXTRA.size, 176)
        self.assertEqual(196 + guest.LIVE.size, 224)

    @unittest.skipUnless(shutil.which("cc"), "needs a C compiler")
    def test_picture_layout_matches_header(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "t.c").write_text(f'#include <stdio.h>\n#include "{ROOT}/bridge/picture.h"\n'
                                         'int main(void) { printf("%u %u %u %u %u %zu %zu %zu", RP_MAGIC, RP_VERSION, RP_BYTES, RP_WIDTH << 16 | RP_HEIGHT, '
                                         'RP_SLOTS, offsetof(PictureHead, latest), offsetof(PictureHead, scale), offsetof(PictureHead, pid)); '
                                         'printf(" %zu %zu", offsetof(PictureHead, hurts_made), offsetof(PictureHead, hurt)); }')
            subprocess.run(["cc", "-std=c11", "t.c", "-o", "t"], cwd=d, check=True)
            got = subprocess.run([f"{d}/t"], capture_output=True, text=True, check=True).stdout
        self.assertEqual([int(v) for v in got.split()], [guest.PICTURE_MAGIC, guest.PICTURE_VERSION, guest.PICTURE_BYTES,
                                                         guest.PICTURE_SIZE, guest.PICTURE_SLOTS, 16, 20, 36, 2008, 2016])

    def test_picture_of_another_game_is_refused(self):
        info = dict(scale=100, offset=(512, 518, 582))
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "p"
            with path.open("wb") as f:
                f.write(guest.PICTURE_HEAD.pack(guest.PICTURE_MAGIC, guest.PICTURE_VERSION, guest.PICTURE_BYTES, guest.PICTURE_SIZE, 0, 0, 0, 0, 0, 7))
                f.truncate(guest.PICTURE_BYTES)
            self.assertIsNone(guest.picture(8, info, [path]))
            self.assertIsNone(guest.picture(7, info, [Path(d) / "none"]))
            self.assertEqual(guest.picture(7, info, [path]), path)
            self.assertEqual(guest.PLACEMENT.unpack_from(path.read_bytes(), 20), (100, 512, 518, 582))

    def test_select_opens_ratchets_menu_and_start_stays_kh2s(self):
        pad = guest.PAD
        self.assertEqual(guest.rc2_buttons(pad['select']), pad['start'])
        self.assertEqual(guest.rc2_buttons(pad['start']), 0)
        self.assertEqual(guest.rc2_buttons(pad['select'] | pad['cross']), pad['start'] | pad['cross'])
        self.assertEqual(guest.rc2_buttons(pad['l1'] | pad['r3']), pad['l1'])

    def test_waits_through_films_but_not_without_kh2(self):
        data = bytearray(guest.SIZE)
        guest.HEADER.pack_into(data, 0, guest.MAGIC, guest.VERSION, guest.SIZE, 1)
        channel, runs = guest.Channel(data), guest.kh2_runs
        answers = iter((True, False))
        guest.kh2_runs = lambda: next(answers)
        try:
            with self.assertRaises(TimeoutError):
                channel.wait(16, 0, timeout=.01, patient=True)
            self.assertIsNone(next(answers, None))  # went on waiting once
        finally:
            guest.kh2_runs = runs

    def test_room_map_turns_without_mirroring(self):
        info = dict(scale=100, offset=(512, 518, 582))
        p = (-574.85, -20.0, -1204.38)
        for a, b in zip(conv.to_kh2(conv.to_rc2(p, info), info), p):
            self.assertAlmostEqual(a, b, places=6)
        o = conv.to_rc2((0, 0, 0), info)
        x, y, z = ([100 * (a - b) / 100 for a, b in zip(conv.to_rc2(v, info), o)]
                   for v in ((100, 0, 0), (0, 100, 0), (0, 0, 100)))
        self.assertAlmostEqual(conv.dot(conv.cross(x, y), z), 1)
        self.assertGreater(o[2], conv.to_rc2((0, 100, 0), info)[2])  # KH2 counts down

    def test_yaw_points_the_same_way(self):
        info = dict(scale=1, offset=(0, 0, 0))
        for degrees in (-170, -30, 0, 45, 90, 200):
            a = math.radians(degrees)
            x, _, z = conv.to_kh2((math.cos(a), math.sin(a), 0), info)
            b = guest.kh2_yaw(degrees)
            self.assertAlmostEqual(math.sin(b), x)
            self.assertAlmostEqual(math.cos(b), z)

    def test_stick_turns_with_the_camera(self):
        eye = (0, 0, 0)
        same = guest.turned((.3, -.8), eye, (100, 0, 0), (1, 0))
        self.assertAlmostEqual(same[0], .3)
        self.assertAlmostEqual(same[1], -.8)
        # KH2 looks along +z, RC2's +y, which is to the left of RC2's view along +x.
        x, y = guest.turned((0, -1), eye, (0, 0, 100), (1, 0))
        self.assertAlmostEqual(x, -1)
        self.assertAlmostEqual(y, 0)

    def test_script(self):
        steps = list(guest.script())
        self.assertEqual(len(steps), 998)
        self.assertEqual(steps[0], ("run_stop_turn", 0, (128, 0)))

    def test_stick_survives_the_dead_zone(self):
        def rc2(byte):  # pad_decode_reading
            d = abs(byte - 127)
            return math.copysign(min(1, (d - 48) / 76), byte - 127) if d >= 48 else 0
        for v in ((0, -1), (1, 0), (.2, -.95), (-.7, .7), (.1, .3), (0, 0)):
            for a, b in zip(v, guest.stick(v)):
                self.assertAlmostEqual(rc2(b), a, delta=.01)
        self.assertEqual(guest.stick((.05, 0)), (128, 128))
        self.assertTrue(all(0 <= b <= 255 for b in guest.stick((5, -5))))


if __name__ == "__main__":
    unittest.main()
