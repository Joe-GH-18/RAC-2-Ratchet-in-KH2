"""Small synthetic cases for the room checker. No game files required."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import room_test as check


class ProbeTest(unittest.TestCase):
    def setUp(self):
        # KH2 Y up. Two storeys, an underside and a steep ramp.
        triangle = lambda y: [(0, y, 0), (1, y, 0), (0, y, -1)]
        polys = [(triangle(0), (0, 1, 0)), (triangle(3), (0, 1, 0)),
                 (triangle(6), (0, -1, 0)),
                 ([(0, 7, 0), (1, 9, 0), (0, 7, -1)], (-2, 1, 0))]
        self.info = dict(scale=1, offset=(0, 0, 0), low=(0, 0, 0), high=(1, 1, 9), coarsened=0)
        with patch.object(check.conv, "room_polys", return_value=polys):
            self.walk, self.rays = check.room_triangles("test", self.info)

    def test_two_sided_slope_filter_and_stacked_floors(self):
        self.assertEqual(list(check.heights(.25, .25, self.walk)), [0, 3, 7.5])
        self.assertEqual(list(check.heights(.25, .25, self.rays)), [0, 3, 6])
        self.assertEqual(check.below(.25, .25, 3.25, self.rays), 3)
        self.assertIsNone(check.below(.25, .25, -.1, self.rays))

    def test_layer_samples(self):
        points = list(check.probes(self.info, self.rays, 101))
        self.assertEqual(len(points), 101)
        self.assertEqual(points, list(check.probes(self.info, self.rays, 101)))
        self.assertEqual({check.below(x, y, top, self.rays) for x, y, top in points[51:]}, {0, 3, 6})

    def test_edge_miss_still_fails(self):
        game = Mock()
        game.cmd.return_value = {"ok": True, "found": False}
        with tempfile.TemporaryDirectory() as work, patch.object(check, "probes", return_value=[(.99, .005, 4)]):
            game.work = Path(work)
            self.assertEqual(check.check_rays(game, "test", self.info, self.rays, 1), 1)
            report = json.loads((game.work / "test_rays.json").read_text())
            self.assertEqual(report[0]["kh2"], 3)
            self.assertIsNone(report[0]["nearby"]["kh2"])

    def test_running_off_ledge_is_airborne(self):
        with tempfile.TemporaryDirectory() as work:
            trace = Path(work) / "walk.csv"
            trace.write_text("tick,room_loaded,state,flags,x,y,z\n"
                             "17,1,2,0,.25,.25,0\n"
                             "18,1,2,16,2,2,1\n"
                             "19,1,2,0,2,2,0\n")
            self.assertEqual(check.check_walk("test", self.walk, [17, 18, 19], trace), 1)
            with self.assertRaisesRegex(RuntimeError, "tick 20"):
                check.check_walk("test", self.walk, [17, 20], trace)

    def test_control_error_is_not_a_gap(self):
        game = Mock()
        game.cmd.return_value = {"ok": False, "error": "too many triangles"}
        with self.assertRaisesRegex(RuntimeError, "too many triangles"):
            check.check_rays(game, "test", self.info, self.rays, 1)


if __name__ == "__main__":
    unittest.main()
