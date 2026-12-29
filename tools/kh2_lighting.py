"""Read the two local RC2 light tables for the KH2 guest. No game assets in the package."""
import struct
import sys

from quiet_pack import EXTRACTOR, SECTOR


def lights(data, level, count):
    if str(EXTRACTOR) not in sys.path:
        sys.path.insert(0, str(EXTRACTOR))
    from formats import wad
    with (data / f"iso_data/rac2/G/LEVEL{level}.WAD").open("rb") as stream:
        header = stream.read(0x60)
        if struct.unpack_from("<I", header, 8)[0] != level:
            raise ValueError("unexpected level")
        start, size = struct.unpack_from("<II", header, 0x20)
        stream.seek(SECTOR * start)
        raw = stream.read(SECTOR * size)
    gameplay = wad(raw) if raw[:3] == b"WAD" else raw
    offset = struct.unpack_from("<I", gameplay, 4)[0]
    end = offset + 16 + 64 * count
    if end > len(gameplay) or struct.unpack_from("<I", gameplay, offset)[0] != count:
        raise ValueError("unexpected light table")
    return gameplay[offset + 16:end]


def stage_lighting(data, mod):
    try:
        expected = lights(data, 1, 3)
        rig = list(struct.unpack_from("<16f", lights(data, 3, 2)))
        # Endako's two lights point the same way. Turn the softer one around
        # the vertical axis to light Ratchet from both sides of the KH2 camera.
        rig[12], rig[13] = -rig[12], -rig[13]
        path = mod / "lighting.bin"
        path.write_bytes(expected + struct.pack("<16f", *rig))
        return str(path.resolve())
    except (OSError, ImportError, ValueError, struct.error, IndexError) as error:
        print(f"Keeping Oozla lighting ({error})", file=sys.stderr)
        return ""
