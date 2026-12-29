"""Check actual RC2 mix against the player's vocal samples (SDL disk driver, no speakers).
Run with python3 tests/voice_test.py after building the guest. Requires NumPy.
"""
import mmap
import os
from pathlib import Path
import struct
import tempfile
import time
import wave

import numpy as np

from shield_test import HURT, HURTS_MADE, SORA, RC2, files, guest
import quiet_pack


def score_of(samples, path):
    """Normalized correlation at the best alignment, and its loudness. Other game sounds can overlap."""
    with wave.open(str(path), "rb") as wav:
        pcm = np.frombuffer(wav.readframes(wav.getnframes()), dtype="<i2") / 32768
        clip = np.interp(np.arange(0, len(pcm), wav.getframerate() / 48000), np.arange(len(pcm)), pcm)
    n = 1 << (len(samples) + len(clip)).bit_length()
    corr = np.fft.irfft(np.fft.rfft(samples, n) * np.fft.rfft(clip, n).conj())
    start = np.argmax(corr[:len(samples) - len(clip) + 1])
    heard = samples[start:start + len(clip)]
    score = corr[start] / max(1e-10, np.linalg.norm(heard) * np.linalg.norm(clip))
    rms = np.sqrt(np.mean(heard ** 2))
    print(f"{path.name}: match {score:.3f}, RMS {rms:.4f}")
    return score, rms


def match(samples, path):
    score, rms = score_of(samples, path)
    assert score > .4 and rms > .025, path.name


def no_voice(samples, clips):
    """The jump itself is heard, none of Ratchet's voice clips is."""
    assert np.sqrt(np.mean(samples ** 2)) > .005, "jump effects missing"
    for path in clips:
        assert score_of(samples, path)[0] < .3, f"{path.name} heard on a jump"


def jump_clips(out):
    """The effort (46) and cheer (50) clips, decoded here only to check that jumps do not play them."""
    audio = quiet_pack.extractor()
    data = (Path(os.environ["RC2_WORK"]) / "data/iso_data/rac2/G/LEVEL1.WAD").read_bytes()
    bank = next(quiet_pack.raw_banks(data))
    paths = []
    for i in (46, 50):
        for j, t in enumerate(g for g in bank.sounds[i].grains if g.is_tone):
            paths.append(out / f"{i}-{j}.wav")
            audio.write_effect(audio.sample_bytes(bank.samples, t.sample_offset),
                               round(audio.tone_rate(*t.center)), str(paths[-1]))
    assert len(paths) == 5
    return paths


def run(raw):
    name, info = guest.prepare((guest.WORLDS.index("dc"), 5))
    work = Path(os.environ["RC2_WORK"])
    bridge, picture = files(work)
    voices = work / "plugins/kh2-guest/voices"
    # A cold audio pack build puts OpenRAC's own lighting.py first on sys.path.
    # Exercise that startup order even when the pack is already cached.
    quiet_pack.extractor()
    mods = quiet_pack.ready(work / "data", work / "quiet")
    env = dict(KH2_BRIDGE=str(bridge), KH2_PICTURE=str(picture), SDL_AUDIO_DISK_OUTPUT_FILE=str(raw),
               SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0x0000,0x0000")
    middle = [(l + h) / 2 for l, h in zip(info["low"], info["high"])]
    with picture.open("r+b") as f, mmap.mmap(f.fileno(), 0) as data:
        struct.pack_into("<4f", data, 20, info["scale"], *info["offset"])
        struct.pack_into("<2iII", data, SORA, 60, 60, 0, 0)
        with RC2(room=name, spawn=(*middle[:2], info["high"][2]), log="voices.log", env=env, audio="disk",
                 args=["--mods", str(mods), "--unlock-all-gadgets"]) as game:
            game.play(60)
            game.step(150)
            if os.environ.get("KH2_LIGHTING") != "oozla":
                assert "Endako lighting in place" in (work / "voices.log").read_text(errors="replace")

            def capture(*steps):
                start = raw.stat().st_size
                for ticks, *buttons in steps:
                    for _ in range(ticks):
                        game.step(1, buttons=buttons)
                        time.sleep(1 / 60)
                return np.fromfile(raw, dtype="<i2", offset=start).reshape(-1, 2).mean(axis=1) / 32768

            capture((90,))
            assert len(list(voices.glob("*.wav"))) == 4
            unwanted = jump_clips(raw.parent) + sorted(voices.glob("*.wav"))
            no_voice(capture((14, "cross"), (106,)), unwanted)
            jump = capture((14, "cross"), (6,), (14, "cross"), (110,))
            no_voice(jump, unwanted)
            high = capture((12, "r1"), (14, "r1", "cross"), (105, "cross"), (72,))
            no_voice(high, unwanted)
            capture((60,))
            for i in range(2):
                struct.pack_into("<2fiI", data, HURT + 16 * i, 1, 0, 6, 0)
                struct.pack_into("<I", data, HURTS_MADE, i + 1)
                match(capture((120,)), voices / f"34-{i}.wav")
            idle = capture((60,))
            assert np.sqrt(np.mean(idle ** 2)) < .003, "not quiet at rest"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp) / "voices.raw")
    print("all passed")
