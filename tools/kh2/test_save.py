"""Copy the system entry and slot 1 of a KH2FM PC save into an empty test container.

The local account header is preserved. See KingdomSaveEditor
KHSave.Archives/PcSaveArchive.cs and KHSave.Lib2/SaveKh2.cs for file layout.
Read in KH2 1.0.0.10:
- The account hash is MD5(SteamID64 + "1"). It and the first 0xf0 index bytes are
  stored XORed with a key that depends on the account (0x1400ff3a2, 0x140100923).
- Name lookup stops at the first unnamed entry (0x140100e50), so entries must not
  have gaps. The slot list also needs BISLPM-66675FM-SYS at 0x400 bytes (0x1402eca40).
"""
import argparse
import time
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[2]
HOST = ROOT / 'build/host'
CHUNK = 0x60
END = CHUNK + 6991872
ENTRY = 0x158
STRIDE = 0x10fc0
TABLE = 0x70
BLOCKS = TABLE + 100*ENTRY
INDEX = TABLE + ENTRY
DATA = BLOCKS + STRIDE
HIDDEN = 0xf0  # index bytes stored XORed; the last 16 are zero and so expose the key
SYS_NAME = b'BISLPM-66675FM-SYS'
SYS_SIZE = 0x400


def check(data):
    if (len(data) != 0x6bed08 or data[:8] != b'\x89PNG\r\n\x1a\n'
            or data[0x58:0x60] != struct.pack('>I4s', END-CHUNK, b'sqEX')
            or zlib.crc32(data[CHUNK-4:END]) != struct.unpack_from('>I', data, END)[0]):
        raise ValueError('Invalid KH2FM PC container or chunk checksum')


def checksum(slot):
    table = []
    for value in range(256):
        c = value << 24
        for _ in range(255):
            c = ((c << 1) ^ (0x04c11db7 if c >> 31 else 0)) & 0xffffffff
        table.append(c)
    c = 0xffffffff
    for byte in slot[:8] + slot[12:]:
        c = ((c << 8) & 0xffffffff) ^ table[(c >> 24) ^ byte]
    return c ^ 0xffffffff


def mask(data):
    """Apply or remove the account XOR on the start of the index."""
    key = data[TABLE+HIDDEN-16:TABLE+HIDDEN]
    return bytes(b ^ key[i % 16] for i, b in enumerate(data[TABLE:TABLE+HIDDEN]))


def lookup(data, name):
    """Find an entry the way the game does, or return None."""
    index = mask(data) + data[TABLE+HIDDEN:BLOCKS]
    for i in range(100):
        entry = index[i*ENTRY:(i+1)*ENTRY]
        found = entry[:64].split(b'\0')[0]
        if not found or name in found:
            return i if struct.unpack_from('<I', entry, 0x50)[0] else None
    return None


def transfer(empty, source):
    check(empty)
    check(source)
    if any(mask(empty)) or any(empty[TABLE+HIDDEN:END]):
        raise ValueError('Refusing to overwrite an occupied test container')
    system = mask(source) + source[TABLE+HIDDEN:TABLE+ENTRY]
    if (system[:64].rstrip(b'\0') != SYS_NAME or
            struct.unpack_from('<I', system, 0x50)[0] != SYS_SIZE or
            source[BLOCKS:BLOCKS+4] != b'KH2S'):
        raise ValueError('Invalid or missing KH2FM system entry')
    entry = source[INDEX:INDEX+ENTRY]
    slot = source[DATA:DATA+STRIDE]
    if (entry[:64].rstrip(b'\0') != b'BISLPM-66675FM-00' or
            struct.unpack_from('<I', entry, 0x50)[0] != STRIDE or
            slot[:8] != b'KH2J:\0\0\0' or checksum(slot) != struct.unpack_from('<I', slot, 8)[0]):
        raise ValueError('Invalid or missing first KH2FM slot')
    out = bytearray(empty)
    key = empty[TABLE+HIDDEN-16:TABLE+HIDDEN]
    out[TABLE:TABLE+ENTRY] = bytes(b ^ key[i % 16] if i < HIDDEN else b
                                   for i, b in enumerate(system))
    out[BLOCKS:BLOCKS+SYS_SIZE] = source[BLOCKS:BLOCKS+SYS_SIZE]
    out[INDEX:INDEX+ENTRY] = entry
    out[DATA:DATA+STRIDE] = slot
    struct.pack_into('>I', out, END, zlib.crc32(out[CHUNK-4:END]))
    check(out)
    if lookup(out, SYS_NAME) != 0 or lookup(out, b'BISLPM-66675FM-00') != 1:
        raise ValueError('The game would not find the imported entries')
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--replace', action='store_true',
                        help='rebuild from the .original container and back up the current file')
    args = parser.parse_args()
    base = HOST / 'compat/pfx/drive_c/users/steamuser/Documents/My Games'
    files = list(base.glob('KINGDOM HEARTS HD 1.5+2.5 ReMIX/Steam/*/KHIIFM_WW.png'))
    if len(files) != 1 or not files[0].resolve().is_relative_to(HOST.resolve()):
        raise RuntimeError('Expected one private KH2 test profile. Run the staged KH2 first.')
    target = files[0]
    old = target.read_bytes()
    backup = target.with_suffix('.png.original')
    empty = backup.read_bytes() if args.replace else old
    new = transfer(empty, args.source.read_bytes())
    if args.replace:
        backup = target.with_suffix(time.strftime('.png.before-%Y%m%d-%H%M%S'))
    with backup.open('xb') as f:
        f.write(old)
    tmp = target.with_suffix('.tmp')
    with tmp.open('xb') as f:
        f.write(new)
    tmp.replace(target)
    print(f'Imported test slot 1 at world {new[DATA+12]}, room {new[DATA+13]}.')


if __name__ == '__main__':
    main()
