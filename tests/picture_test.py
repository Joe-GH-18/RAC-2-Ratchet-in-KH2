"""Ratchet's picture from KH2 cameras placed around him, without KH2. Writes build/<work>/picture_*.png.

    python3 tests/picture_test.py [ROOM]
"""
import mmap, os, struct, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision")]
import guest
from PIL import Image, ImageChops
from rc2 import RC2, ROOT

HEAD, SLOTS, SLOT = 4096, guest.PICTURE_SLOTS, guest.PICTURE_SLOT_BYTES
(W, H), (FW, FH) = guest.PICTURE_WORLD, guest.PICTURE_FLAT


def files(work):
    bridge, picture = work / "test.bridge", work / "test.picture"
    bridge.write_bytes(struct.pack("<4I", guest.MAGIC, guest.VERSION, guest.SIZE, 1).ljust(guest.SIZE, b"\0"))
    with picture.open("wb") as f:
        f.write(struct.pack("<4I", guest.PICTURE_MAGIC, guest.PICTURE_VERSION, guest.PICTURE_BYTES, guest.PICTURE_SIZE))
        f.truncate(guest.PICTURE_BYTES)
    return bridge, picture


def layer(data, start, width, height, box, mode="RGBA"):
    """The box of a layer in an otherwise empty picture, first row on top."""
    left, bottom, right, top = box
    out = Image.new(mode, (width, height))
    if right:
        whole = Image.frombuffer(mode, (width, height), data[start:start + width * height * 4], "raw", mode, 0, 1)
        out.paste(whole.crop((left, bottom, right, top)), (left, bottom))
    return out.transpose(Image.FLIP_TOP_BOTTOM)


def newest(data):
    n = struct.unpack_from("<I", data, 16)[0]
    number, tick, request, *f = struct.unpack_from("<3I15f8H", data, 64 + 128 * (n % SLOTS))
    assert n and number == n, (n, number)
    start = HEAD + (n % SLOTS) * SLOT
    return dict(number=n, tick=tick, centre=f[:3], right=f[3:6], up=f[6:9], eye=f[9:12], distance=f[12], depth=f[13:15],
                world=f[15:19], flat=f[19:23], colour=layer(data, start, W, H, f[15:19]), z=layer(data, start + W * H * 4, W, H, f[15:19], "F"),
                menu=layer(data, start + W * H * 8, FW, FH, f[19:23]))


def ahead(p, x, y):
    """How far ahead of the camera a pixel is, None for light and nothing."""
    z = p["z"].getpixel((x, y))
    return p["depth"][0] / (z + p["depth"][1]) if z > 0 else None


def camera(link, eye, at, zoom=(.805, 1.431)):
    struct.pack_into("<11fI2f", link, 128, 0, 0, 0, 0, *eye, *at, 0, 1, *zoom)


def show(p, path):
    """Both layers over grey, as the plugin lays them over KH2."""
    out = Image.new("RGB", (W, H), (90, 90, 110))
    menu = p["menu"].resize((H * 4 // 3, H))
    for image, at in ((p["colour"], (0, 0)), (menu, ((W - menu.width) // 2, 0))):
        part = out.crop((*at, at[0] + image.width, at[1] + image.height))
        empty = image.getchannel("A").point(lambda a: 255 - a)
        out.paste(ImageChops.add(ImageChops.multiply(part, Image.merge("RGB", [empty] * 3)), image.convert("RGB")), at)
    out.save(path)


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    with bridge.open("r+b") as a, picture.open("r+b") as b:
        link, data = mmap.mmap(a.fileno(), 0), mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        spawn = (*middle[:2], info["high"][2])
        with RC2(room=name, spawn=spawn, log="picture.log",
                 env=dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture))) as game:
            game.play(60)
            hero = game.step(1)["hero"]
            at = guest.conv.to_kh2(hero["position"], info)
            print("Ratchet in KH2", [round(v) for v in at], "yaw", hero["yaw"])
            for i, d in enumerate([(0, -120, 450), (450, -120, 0), (0, -120, -450), (-450, -300, 200)]):
                eye = [x + y for x, y in zip(at, d)]
                camera(link, eye, at)
                game.step(2)
                p = newest(data)
                print(d, "picture", p["number"], "world", p["world"], "menu", p["flat"], "distance", round(p["distance"]),
                      "depth at his middle", ahead(p, W // 2, H // 2 - 40))
                show(p, work / f"picture_{i}.png")
            camera(link, [x + y for x, y in zip(at, (0, -250, 500))], [at[0], at[1] - 100, at[2]])
            for _ in range(5):  # the level's first messages take the button
                if game.step(24, buttons=["triangle"])["phase"] == "menu":
                    break
                game.step(60)
            show(newest(data), work / "picture_menu.png")
            print("menu box", newest(data)["flat"], game.step(60, buttons=["triangle"], left=(0, 128))["phase"])
            print(game.step(60))
            for name, buttons, ticks in (("wrench", ["square"], 8), ("shot", ["circle"], 8)):
                for i in range(3):
                    game.step(ticks, buttons=buttons)
                    show(newest(data), work / f"picture_{name}{i}.png")
                game.step(30)
            start, first = time.perf_counter(), struct.unpack_from("<I", data, 16)[0]
            game.step(1)
            for _ in range(600):
                game.step(1)
            s = time.perf_counter() - start
            print(f"{s / 601 * 1000:.2f} ms a tick, {struct.unpack_from('<I', data, 16)[0] - first} pictures in 601 ticks")
        del link, data


if __name__ == "__main__":
    main(*sys.argv[1:])
