"""RC2's health and ammunition stay on the screen and are solid over KH2, without KH2.

    python3 tests/hud_test.py [ROOM]
"""
import mmap, os, struct, sys
from pathlib import Path

from picture_test import files, newest, camera, guest
from rc2 import RC2

FAILED = 0


def check(what, ok, seen=""):
    global FAILED
    FAILED += not ok
    print("ok   " if ok else "FAIL ", what, seen)


def panel(menu, box):
    """Coloured pixels in a part of the layer, and the least opaque of those of a panel's colour or brighter."""
    used = [p for p in menu.crop(box).getdata() if max(p[:3]) >= 32]
    return len(used), min((p[3] for p in used), default=0)


name, info = guest.prepare((guest.WORLDS.index("dc"), 5) if len(sys.argv) < 2 else (guest.WORLDS.index(sys.argv[1][:2]), int(sys.argv[1][2:])))
bridge, picture = files(Path(os.environ["RC2_WORK"]))
with bridge.open("r+b") as a, picture.open("r+b") as b:
    link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
    struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
    middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
    with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="hud.log",
             env=dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture))) as game:
        game.play(60)
        feet = guest.conv.to_kh2(game.step(1)["hero"]["position"], info)
        camera(link, (feet[0] - 300, feet[1] - 200, feet[2]), (feet[0], feet[1] - 60, feet[2]))
        game.step(300)
        for when, ticks in ("soon", 1), ("after 12 quiet seconds", 720):
            phase, layer = game.step(ticks)["phase"], newest(data)["menu"]
            for what, box in ("ammunition", (20, 15, 320, 112)), ("health", (330, 15, 700, 112)):
                count, least = panel(layer, box)
                check(f"{what} on the screen, {when}", phase == "playing" and count > 8000, (phase, count))
                check(f"{what} solid", least == 255, least)
        corner = layer.crop((300, 300, 700, 600))
        check("nothing over the middle of the screen", corner.getextrema()[3][1] == 0)
        layer.save(Path(os.environ["RC2_WORK"]) / "hud.png")
sys.exit(FAILED > 0)
