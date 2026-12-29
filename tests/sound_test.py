"""Ratchet's sounds without KH2 (bridge/guest.py --audio): RC2 plays into SDL's disk driver; standing still is quiet
(no music, speech or sounds of the level: tools/quiet_pack.py silences them), his jumps and wrench are heard.

    python3 tests/sound_test.py [ROOM]
"""
import array, math, mmap, os, struct, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path[:0] = [str(ROOT / "bridge"), str(ROOT / "tools/collision"), str(ROOT / "tests"), str(ROOT / "tools")]
import guest
import quiet_pack
from picture_test import files
from rc2 import RC2


def background(raw, window=12000):
    """The median loudness of quarter seconds: what plays all the time, not a single chime."""
    parts = [loudness(raw[i:i + window * 4]) for i in range(0, len(raw) - window * 4, window * 4)]
    return sorted(parts)[len(parts) // 2] if parts else 0.0


def loudness(raw):
    """RMS of a stretch of the output, read as signed 16-bit samples (what the port asks SDL for), 0 to 1."""
    samples = array.array("h", raw[: len(raw) // 2 * 2])
    finite = [v / 32768 for v in samples]
    return math.sqrt(sum(v * v for v in finite) / len(finite)) if finite else 0.0


def main(room="dc05"):
    name, info = guest.prepare((guest.WORLDS.index(room[:2]), int(room[2:])))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    out = Path(tempfile.mkdtemp()) / "sound.raw"
    failed = []

    def check(what, ok):
        print(("ok     " if ok else "FAILED ") + what, flush=True)
        if not ok:
            failed.append(what)

    with picture.open("r+b") as b:
        data = mmap.mmap(b.fileno(), 0)
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
        env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), SDL_AUDIO_DISK_OUTPUT_FILE=str(out),
                   SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0x0000,0x0000")
        mods = os.environ.get("QUIET_MODS") or str(quiet_pack.ready(ROOT / "build/rac2/data", work / "quiet"))
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="sound.log", env=dict(env, OPENRAC_SOUND_LOG="1"), audio="disk",
                 args=["--mods", mods] if mods else []) as game:
            game.play(60)

            def stretch(seconds, buttons=(), every=0):
                """The output while he stands (or presses `buttons` every `every` ticks) for about `seconds`."""
                start, begin = out.stat().st_size, time.monotonic()
                tick = 0
                while time.monotonic() - begin < seconds:
                    press = buttons if every and tick % every < 6 else []
                    game.step(1, buttons=press)
                    tick += 1
                    time.sleep(1 / 60)
                with out.open("rb") as f:
                    f.seek(start)
                    return f.read()

            stretch(5.0)  # the level's start, and his landing from the room's top (shared sound 5, his own)
            standing = stretch(3.0)
            quiet, steady = loudness(standing), background(standing)
            jumps = loudness(stretch(3.0, ["cross"], 45))
            swings = loudness(stretch(3.0, ["square"], 30))
            print(f"loudness: standing {quiet:.5f} (all the time {steady:.5f}), jumping {jumps:.5f}, wrench {swings:.5f}")
            check(f"sound is written ({out.stat().st_size} bytes)", out.stat().st_size > 100000)
            log = (work / "sound.log").read_text(errors="replace")
            check(f"standing, nothing plays all the time: no music, ambience or level loops ({steady:.5f})", steady < 0.003)
            check(f"his jumps are heard ({jumps:.5f})", jumps > max(0.01, steady * 4))
            check(f"his wrench is heard ({swings:.5f})", swings > max(0.01, steady * 4))
            check("Ratchet's voice clips loaded", "Ratchet: 4 voice clips ready" in log)
            check("the quiet pack is read", "audio mods: " in log and " sounds replaced" in log)
        del data
    if os.environ.get("SOUND_KEEP"):
        out.replace(work / "sound.raw")
    out.unlink(missing_ok=True)
    print("FAILED: " + "; ".join(failed) if failed else "all passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
