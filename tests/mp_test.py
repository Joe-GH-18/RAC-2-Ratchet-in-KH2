"""KH2's MP orbs refill Ratchet's weapons, and his own save comes back with a KH2 slot, without KH2 (guest/src/foes.cpp mp_ammo): the plugin counts the MP Sora takes
into the picture head (picture.h mp_gained, sora_max_mp); the guest gives each owned weapon the same share of its rounds.

The Minirocket Tube is put in Quick Select's right slot and fired; then MP is told as the plugin tells it.

    python3 tests/mp_test.py [ROOM]
"""
import mmap, os, struct, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests")]
import guest
from picture_test import files
from rc2 import RC2

HELD = 0x1A7398  # the item in his hand
RING = 0x1A73B8  # Quick Select's slots (homing_test.py)
ROCKETS = 27     # the Minirocket Tube
MP_GAINED, MAX_MP = 2144, 2148  # picture.h
AMMO = 0x139688  # i32 per item (guest/src/foes.cpp kAmmo)
KEPT_MADE, RESTORE_MADE, RESTORE_DONE, SAVE_SLOT, KEPT, RESTORE = 2160, 2164, 2168, 2172, 2176, 2440  # picture.h


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    channel = Path(tempfile.mkdtemp(prefix="kh2-mp-"))
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with picture.open("r+b") as b:
        data = mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        struct.pack_into("<Ii", data, MP_GAINED, 0, 0)
        struct.pack_into("<4I", data, KEPT_MADE, 0, 0, 0, 0xFFFFFFFF)
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), KH2_TEST_CHANNEL=str(channel))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="mp.log", env=env) as game:
            game.play(60)
            game.step(150)
            def rounds(where=AMMO + 4 * ROCKETS):
                (channel / "dump").write_text("")
                for _ in range(200):
                    game.step(1)
                    if (channel / "ram.bin").exists():
                        break
                    time.sleep(0.02)
                time.sleep(0.05)
                memory = (channel / "ram.bin").read_bytes()
                (channel / "ram.bin").unlink()
                return struct.unpack_from("<i", memory, where)[0]

            for _ in range(4):  # the first pick after the start may not take
                (channel / "poke").write_text(f"{RING + 8:x} {struct.pack('<i', ROCKETS).hex()}\n")
                while (channel / "poke").exists():
                    game.step(1)
                for _ in range(5):
                    if game.step(24, buttons=["triangle"])["phase"] == "menu":
                        break
                    game.step(60)
                game.step(100, buttons=["triangle"], left=(255, 128))
                game.step(60)
                if rounds(HELD) == ROCKETS:
                    break

            full = {"ammo": rounds()}
            for _ in range(6):
                game.step(4, buttons=["circle"])
                game.step(30)
            spent = rounds()
            check(f"the Minirocket Tube fires and spends rounds ({full['ammo']} -> {spent})", spent < full["ammo"])

            def tell(mp, most=200):
                gained = struct.unpack_from("<I", data, MP_GAINED)[0]
                struct.pack_into("<Ii", data, MP_GAINED, gained + mp, most)
                game.step(3)
                return rounds()

            game.step(2)  # the guest learns where the count starts
            same = tell(0)
            check(f"no MP, no rounds ({same})", same == spent)
            share = tell(20)  # a tenth of Sora's most
            want = min(full["ammo"], spent + -(-full["ammo"] * 20 // 200))
            check(f"a tenth of Sora's MP gives a tenth of the rounds ({spent} -> {share}, {want} wanted)", share == want)
            whole = tell(200)
            check(f"a whole bar fills it, no more ({whole} of {full['ammo']})", whole == full["ammo"])
            again = tell(200)
            check(f"a full weapon stays full ({again})", again == full["ammo"])
            check("the guest says so", "MP orbs:" in Path(game.log.name).read_text(errors="replace"))

            # Ratchet's own save (plugin/saves.c): the guest tells his state; a restore puts it back.
            made = struct.unpack_from("<I", data, KEPT_MADE)[0]
            game.step(40)
            magic, size = struct.unpack_from("<II", data, KEPT)
            ammo = struct.unpack_from("<56i", data, KEPT + 8)
            ring = struct.unpack_from("<8i", data, KEPT + 8 + 224)
            check(f"the guest tells his state (told {made} -> {struct.unpack_from('<I', data, KEPT_MADE)[0]} times)",
                  struct.unpack_from("<I", data, KEPT_MADE)[0] > made and magic == 0x5450454B and size == 264)
            check(f"with his rounds and ring ({ammo[ROCKETS]} rounds, ring {ring})", ammo[ROCKETS] == full["ammo"] and ROCKETS in ring)
            restored = list(ammo)
            restored[ROCKETS] = 7
            ring2 = list(ring)
            ring2[ring.index(ROCKETS)], ring2[(ring.index(ROCKETS) + 1) % 8] = ring[(ring.index(ROCKETS) + 1) % 8], ROCKETS
            struct.pack_into("<II56i8i", data, RESTORE, 0x5450454B, 264, *restored, *ring2)
            struct.pack_into("<i", data, SAVE_SLOT, 2)
            count = struct.unpack_from("<I", data, RESTORE_MADE)[0] + 1
            struct.pack_into("<I", data, RESTORE_MADE, count)
            back = tell(0)
            check(f"a loaded slot's state comes back: rounds ({back}, 7 wanted)", back == 7)
            game.step(40)
            check("and the ring, told again", list(struct.unpack_from("<8i", data, KEPT + 8 + 224)) == ring2
                  and struct.unpack_from("<56i", data, KEPT + 8)[ROCKETS] == 7)
            check("the guest marks it done", struct.unpack_from("<I", data, RESTORE_DONE)[0] == count)
            check("and says so", "saves: slot 3 loaded" in Path(game.log.name).read_text(errors="replace"))
            again = tell(0)
            check(f"once only ({again})", again == 7)
        del data
    print("FAILED: " + "; ".join(failed) if failed else "all passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
