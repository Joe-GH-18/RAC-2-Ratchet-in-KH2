"""Regression tests for the trace checker and fixture. No game files needed."""
import tempfile
import unittest
from pathlib import Path

import controller_test as ctrl
import course
import demo


class ControllerTest(unittest.TestCase):
    def test_trace_checks_ticks_and_room_installation(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "trace.csv"
            path.write_text("tick,room_loaded\n1,0\n2,1\n3,1\n")
            self.assertEqual(len(ctrl.read_trace(path, 2, 3, True)), 2)
            with self.assertRaisesRegex(RuntimeError, "incorrect collision"):
                ctrl.read_trace(path, 1, 3, True)
            with self.assertRaisesRegex(RuntimeError, "missing or duplicate"):
                ctrl.read_trace(path, 2, 4, True)

    def test_report_includes_subframe_change(self):
        a = dict(tick="22", game_frame="11", room_loaded="0", anim_time="0.5")
        b = dict(a, tick="24", game_frame="13", room_loaded="1")
        self.assertEqual(ctrl.compare([a], [b]), [])
        b["anim_time"] = "0.625"
        self.assertEqual(ctrl.compare([a], [b])[0]["fields"], {"anim_time": ["0.5", "0.625"]})

    def test_quick_select_requires_paused_clock_and_shot(self):
        base = dict(phase="5", x="0", y="0", z="0", game_frame="37", item="30")
        samples = [dict(base, tick=t) for t in range(1, 5)]
        samples[2].update(phase="3", item="18", ammo="300")
        samples[3].update(phase="3", item="18", ammo="299")
        demo.check_weapon(samples, (1, 2, 3, 4))
        samples[3]["ammo"] = "300"
        with self.assertRaisesRegex(RuntimeError, "expected a shot"):
            demo.check_weapon(samples, (1, 2, 3, 4))
        samples[1]["game_frame"] = "38"
        with self.assertRaisesRegex(RuntimeError, "game_frame"):
            demo.check_weapon(samples, (1, 2, 3, 4))

    def test_dense_layers_split_at_half_cell(self):
        # Two grids of 144 vertices each share one leaf until the shift.
        polys = [([(-2, -3, 2), (-2, -3, 1), (-1, -3, 2)], (0, 1, 0))]
        for height in (1, 3):
            for i in range(11):
                for j in range(11):
                    x, z = (i+5)/8, -(j+5)/8
                    polys.append(([(x, height, z), (x+.125, height, z),
                                   (x+.125, height, z-.125), (x, height, z-.125)], (0, 1, 0)))
        self.assertEqual(course.conv.convert(polys, 1)[1]["coarsened"], 1)
        _, info = course.conv.convert_room(polys, 1)
        self.assertEqual(info["coarsened"], 0)
        self.assertEqual(info["offset"], [512, 512, 602])

    def test_ordinary_rooms_keep_their_placement(self):
        polys = course.geometry()
        self.assertEqual(course.conv.convert_room(polys, 1), course.conv.convert(polys, 1))


if __name__ == "__main__":
    unittest.main()
