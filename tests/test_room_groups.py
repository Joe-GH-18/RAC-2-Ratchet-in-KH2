"""A room converted with only some of its collision groups lies where the whole room lies. No game files needed."""
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools/collision")]
import kh2_to_rc2 as conv


def square(x, y, size, group):
    corners = [(x, y, 0), (x + size, y, 0), (x + size, y, size), (x, y, size)]  # KH2 units, Y up
    return corners, group


class RoomGroupsTest(unittest.TestCase):
    def setUp(self):
        floor = ([(-500, 0, -500), (500, 0, -500), (500, 0, 500), (-500, 0, 500)], (0, 1, 0))
        barrier = ([(400, 0, 0), (400, 0, 900), (400, 300, 900), (400, 300, 0)], (-1, 0, 0))  # sticks out of the floor
        self.whole = [floor, barrier]
        self.groups = [0, 62]

    def polys(self, name, groups=None):
        return [p for p, g in zip(self.whole, self.groups) if groups is None or g == 0 or groups >> g & 1]

    def test_part_keeps_the_whole_rooms_place(self):
        _, info = conv.convert(self.whole)
        blob, part = conv.convert(self.polys("x", 1), offset=info["offset"])
        self.assertEqual(part["offset"], info["offset"])
        self.assertGreater(part["low"][1], info["low"][1])  # the barrier reached further
        with patch.object(conv, "room_polys", self.polys):
            self.assertEqual(conv.room_state("x", dict(info, scale=100.0), 1), blob)
            self.assertNotEqual(conv.room_state("x", dict(info, scale=100.0), 1 | 1 << 62), blob)


if __name__ == "__main__":
    unittest.main()
