"""Regression tests for the KH2 save import. No game files needed."""
import struct
import sys
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/kh2"))
import test_save as save


def container(key, entries=()):
    d = bytearray(0x6bed08)
    d[:8] = b"\x89PNG\r\n\x1a\n"
    d[0x58:0x60] = struct.pack(">I4s", save.END-save.CHUNK, b"sqEX")
    for i, (name, data) in enumerate(entries):
        e = save.TABLE + i*save.ENTRY
        d[e:e+len(name)] = name
        struct.pack_into("<I", d, e+0x50, len(data))
        b = save.BLOCKS + i*save.STRIDE
        d[b:b+len(data)] = data
    for i in range(save.HIDDEN):
        d[save.TABLE+i] ^= key[i % 16]
    struct.pack_into(">I", d, save.END, zlib.crc32(d[save.CHUNK-4:save.END]))
    return bytes(d)


def slot():
    d = bytearray(save.STRIDE)
    d[:8] = b"KH2J:\0\0\0"
    struct.pack_into("<I", d, 8, save.checksum(bytes(d)))
    return bytes(d)


SYSTEM = (save.SYS_NAME, b"KH2S" + bytes(save.SYS_SIZE-4))
SLOT = (b"BISLPM-66675FM-00", slot())
HERE, THERE = bytes(range(1, 17)), bytes(range(101, 117))


class SaveImportTest(unittest.TestCase):
    def test_import_is_found_under_the_local_account_key(self):
        out = save.transfer(container(HERE), container(THERE, [SYSTEM, SLOT]))
        self.assertEqual(out, container(HERE, [SYSTEM, SLOT]))

    def test_lookup_stops_at_unnamed_first_entry(self):
        broken = container(HERE, [(b"", b""), SLOT])
        self.assertIsNone(save.lookup(broken, SLOT[0]))

    def test_rejects_occupied_target_and_missing_system_entry(self):
        good = container(THERE, [SYSTEM, SLOT])
        with self.assertRaisesRegex(ValueError, "occupied"):
            save.transfer(container(HERE, [SYSTEM]), good)
        with self.assertRaisesRegex(ValueError, "system entry"):
            save.transfer(container(HERE), container(THERE, [(b"", b""), SLOT]))


if __name__ == "__main__":
    unittest.main()
