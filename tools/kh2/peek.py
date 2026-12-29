"""Read memory of a running KH2 through our plugin (plugin/probe.c, peek): for finding things, not for playing.

    python3 tools/kh2/peek.py r 2a105d0 8        8 bytes at an address relative to the image
    python3 tools/kh2/peek.py a 7ff612340000 40  an absolute one

As a module: Peek(game_folder).read([('r', rva, n), ...]) returns the parts' bytes (None where unreadable).
"""
import argparse
import os
from pathlib import Path
import struct
import time

ROOT = Path(__file__).resolve().parents[2]
IMAGE = 0x140000000  # where KH2's image lies; the plugin reads 'r' addresses from its real base


class Peek:
    def __init__(self, game=None):
        self.game = Path(game or Path(os.environ.get('KH2_HOST', ROOT / 'build/host-dev')) / 'game')

    def read(self, parts, timeout=5):
        out = self.game / 'ratchet.peek.out'
        out.unlink(missing_ok=True)
        request = self.game / 'ratchet.peek.tmp'
        request.write_text(''.join(f'{k} {a:x} {n:x}\n' for k, a, n in parts))
        request.replace(self.game / 'ratchet.peek')
        end = time.monotonic() + timeout
        while not out.exists():
            if time.monotonic() > end:
                raise TimeoutError('KH2 did not answer: is it running with our plugin, and not in a film?')
            time.sleep(.05)
        data, found, at = out.read_bytes(), [], 0
        while at < len(data):
            _, n, ok = struct.unpack_from('<3Q', data, at)
            found.append(data[at + 24:at + 24 + n] if ok else None)
            at += 24 + n
        return found

    def one(self, kind, address, n):
        return self.read([(kind, address, n)])[0]

    def u64(self, kind, address):
        b = self.one(kind, address, 8)
        return struct.unpack('<Q', b)[0] if b else None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('kind', choices='ra')
    parser.add_argument('address', type=lambda v: int(v, 16))
    parser.add_argument('length', type=lambda v: int(v, 16))
    args = parser.parse_args()
    b = Peek().one(args.kind, args.address, args.length)
    if b is None:
        raise SystemExit('unreadable')
    for i in range(0, len(b), 16):
        row = b[i:i + 16]
        print(f'{i:6x}  {row.hex(" ")}')


if __name__ == '__main__':
    main()
