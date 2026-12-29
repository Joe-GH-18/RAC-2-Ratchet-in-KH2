#!/usr/bin/env python3
"""RC2's sounds that do not belong in KH2, silenced: a sound pack of the port's (audio/<key>.wav, see OpenRAC's
extractor/AUDIO_MODDING.md) made of silence, stacked into the folder the port's --mods reads.

The guest plays Oozla (level 1) as an empty stage. What it would play besides Ratchet is silenced: its music, the
help and vendor speech, the PA announcements, the ship's landing and flight, and the level's own effects (creatures,
machines).
Ratchet's own sounds stay: the shared bank (MISC.WAD, 135 sounds: his steps, jumps, wrench), the weapons' banks, and
the streams that are effects (sfx_weapon_upgrade, the Thermanator's).

The keys are worked out from the player's own extracted disc data (the port's extractor/audio.py functions). The
pack holds only silence, no game data.

    python3 tools/quiet_pack.py [--data build/rac2/data] [--out build/rac2/quiet]
"""
import argparse
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXTRACTOR = Path("/usr/lib/OpenRAC Launcher/openrac/extractor")
SECTOR = 2048
KEEP = ("sfx_", "therm_", "trans_silence")  # streams that are effects, or silence already
SHIP_LANDING = 0x1388EF  # the stream the level's start plays (shipland_r), outside the audio files
COMMON_SOUNDS = 135      # the shared bank's sounds: a level's first bank starts with the same ones
# Shared sounds that belong to what is silenced (run, OPENRAC_SOUND_LOG): 18 the level's start as the ship lands,
# 0 the chime before each help voice line.
LEVEL_START = (18, 0)
PACK_VERSION = "2"  # preserve shared effects also used in the level banks


def extractor():
    if str(EXTRACTOR) not in sys.path:
        sys.path.insert(0, str(EXTRACTOR))
    import audio
    return audio


def raw_banks(data):
    """The 989snd banks stored uncompressed in a file, in order."""
    audio = extractor()
    at = data.find(b"SBlk")
    while at >= 0:
        start = at - 0x18
        if start >= 0 and struct.unpack_from("<II", data, start) == (3, 2):
            _, _, samples_at, samples_size = struct.unpack_from("<IIII", data, start + 8)
            try:
                yield audio.parse_bank(data[start:start + samples_at + samples_size])
            except Exception:
                pass  # a block inside compressed data, not a bank
        at = data.find(b"SBlk", at + 4)


def banks(data):
    audio = extractor()
    return [[audio.sound_key(bank, s) for s in bank.sounds] for bank in raw_banks(data)]


def stage_voices(data, mod):
    """Decode Ratchet's own reactions from the local disc into the runtime plugin only.
    Keep them outside the quiet pack and guest package. RC2 still plays the originals
    where it would normally do so, including its randomized wrench grunts.
    """
    audio = extractor()
    bank = next(raw_banks((data / "iso_data/rac2/G/LEVEL1.WAD").read_bytes()), None)
    # NTSC-U 1.01 shared bank. Check the keys as well as indices before playing a voice.
    groups = [(34, "275bde4c06dabeeb")]  # hurt
    if not bank or any(i >= len(bank.sounds) or audio.sound_key(bank, bank.sounds[i]) != key for i, key in groups):
        print("Unrecognized Ratchet voice bank, keeping native sounds only", file=sys.stderr)
        return False
    out = mod / "voices"
    out.mkdir(exist_ok=True)
    for i, _ in groups:
        tones = (g for g in bank.sounds[i].grains if g.is_tone)
        for j, t in enumerate(tones):
            sample = audio.sample_bytes(bank.samples, t.sample_offset)
            audio.write_effect(sample, round(audio.tone_rate(*t.center)), str(out / f"{i}-{j}.wav"))
    return True


def flight_banks(data, most=6):
    """The keys of the banks in SPACE.WAD's compressed segments (the ship's flight: its engine loops, which go on
    into the level when the flight is skipped). The same five banks come in each segment: the first one is enough."""
    sys.path.insert(0, str(EXTRACTOR))
    import formats
    at = data.find(b"WAD")
    while at >= 0:
        try:
            found = banks(formats.wad(data[at:]))
        except Exception:
            found = []
        if found:
            return [key for bank in found[:most] for key in bank]
        at = data.find(b"WAD", at + 1)
    return []


def streams(data):
    """(name, key) of each VAG stream in an audio file (one per 2048-byte sector it starts on)."""
    audio = extractor()
    return [(audio.vag_name(data[a:a + 64]), audio.stream_key(data[a:a + (1 << 20)]))
            for a in range(0, len(data), SECTOR) if data[a:a + 4] == b"VAGp"]


def silenced_keys(disc):
    """The keys to silence, from the extracted disc folder (iso_data/rac2)."""
    g = disc / "G"
    keys = set()
    level = banks((g / "LEVEL1.WAD").read_bytes())
    if not level or len(level[0]) <= COMMON_SOUNDS:
        raise SystemExit("LEVEL1.WAD: no level sound bank found")
    keys.update(level[0][COMMON_SOUNDS:])  # Oozla's own sounds after the shared ones
    for bank in level[1:]:
        keys.update(bank)
    flight = flight_banks((g / "SPACE.WAD").read_bytes())
    if not flight:
        print("SPACE.WAD: no flight sounds found; the ship's engine may be heard", flush=True)
    keys.update(flight)
    for name in ("AUDIO1.WAD", "AUDIO.WAD"):
        keys.update(key for vag, key in streams((g / name).read_bytes()) if not vag.lower().startswith(KEEP))
    with (disc / "disc.iso").open("rb") as iso:
        iso.seek(SHIP_LANDING * SECTOR)
        start = iso.read(1 << 20)
        if start[:4] == b"VAGp":
            keys.add(extractor().stream_key(start))
    # Keys identify the sample, not the bank slot. Several of Oozla's effects
    # are aliases of shared sounds. The shared bank takes precedence.
    keys.difference_update(level[0][:COMMON_SOUNDS])
    keys.update(level[0][n] for n in LEVEL_START)
    return keys


def silence():
    pcm = b"\0\0" * 4800  # 0.1 s at 48 kHz, mono; a loop loops over it
    return (b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 48000, 96000, 2, 16)
            + b"data" + struct.pack("<I", len(pcm)) + pcm)


def build(data, out):
    """Writes out/mods (for --mods) and returns how many sounds it silences."""
    keys = silenced_keys(data / "iso_data/rac2")
    shutil.rmtree(out, ignore_errors=True)
    pack = out / "pack"
    (pack / "audio").mkdir(parents=True)
    wav = silence()
    for key in keys:
        (pack / "audio" / f"{key}.wav").write_bytes(wav)
    (pack / "openrac-mod.json").write_text(json.dumps(
        {"format": 1, "game": "rac2", "version": "ntsc", "name": "Ratchet in KH2: quiet stage",
         "description": "Silences Oozla's music, speech and level sounds, so only Ratchet is heard in KH2"}))
    tool = EXTRACTOR / "overrides.py"
    subprocess.run([sys.executable, str(tool), "add", str(pack), "--into", str(out / "overrides")], check=True,
                   capture_output=True)
    subprocess.run([sys.executable, str(tool), "stack", "--into", str(out / "overrides"), "--out", str(out / "mods"),
                    "--levels", str(data / "port/ntsc")], check=True, capture_output=True)
    (out / "keys.json").write_text(json.dumps(sorted(keys)))
    (out / "version").write_text(PACK_VERSION)
    return len(keys)


def ready(data, out):
    """out/mods, built when missing."""
    version = out / "version"
    if (not (out / "mods/.openrac-stack").is_file() or not (out / "keys.json").is_file()
            or not version.is_file() or version.read_text() != PACK_VERSION):
        print(f"Silencing RC2's level sounds: {build(data, out)} sounds", flush=True)
    return out / "mods"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--data", type=Path, default=ROOT / "build/rac2/data")
    parser.add_argument("--out", type=Path, default=ROOT / "build/rac2/quiet")
    args = parser.parse_args()
    print(f"{build(args.data, args.out)} sounds silenced into {args.out / 'mods'}")


if __name__ == "__main__":
    main()
