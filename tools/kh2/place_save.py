"""Move slot 1 of a private KH2 test profile to another room: world, room and entrance (spawn), slot +0x0C to +0x0E
(KingdomSaveEditor SaveKh2.FinalMix.cs). Recomputes the slot's checksum and the container's CRC, and backs the file up.

    python3 tools/kh2/place_save.py bb 0 0                    the test copy in build/host-dev
    KH2_HOST=build/host python3 tools/kh2/place_save.py ...   another one

KH2 must be closed or at its title, so it reads the file again.
"""
import argparse
import os
from pathlib import Path
import struct
import time
import zlib

import test_save as t

WORLDS = 'zz es tt di hb bb he al mu po lk lm dc wi nm wm ca tr eh'.split()


def place(data, world, room, spawn):
    t.check(data)
    if t.lookup(data, b'BISLPM-66675FM-00') != 1:
        raise ValueError('No slot 1 in this profile')
    out = bytearray(data)
    slot = bytearray(out[t.DATA:t.DATA + t.STRIDE])
    if slot[:4] != b'KH2J':
        raise ValueError('Slot 1 is not a KH2FM save')
    slot[12:15] = bytes((world, room, spawn))
    struct.pack_into('<I', slot, 8, t.checksum(slot))
    out[t.DATA:t.DATA + t.STRIDE] = slot
    struct.pack_into('>I', out, t.END, zlib.crc32(out[t.CHUNK - 4:t.END]))
    t.check(out)
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('world', help='two letters, as in bb00')
    parser.add_argument('room', type=int)
    parser.add_argument('spawn', type=int, nargs='?', default=0)
    args = parser.parse_args()
    host = Path(os.environ.get('KH2_HOST', t.ROOT / 'build/host-dev'))
    base = host / 'compat/pfx/drive_c/users/steamuser/Documents/My Games'
    files = list(base.glob('KINGDOM HEARTS HD 1.5+2.5 ReMIX/Steam/*/KHIIFM_WW.png'))
    if len(files) != 1 or not files[0].resolve().is_relative_to(host.resolve()):
        raise RuntimeError(f'Expected one private KH2 test profile in {host}')
    target = files[0]
    old = target.read_bytes()
    new = place(old, WORLDS.index(args.world), args.room, args.spawn)
    target.with_suffix(time.strftime('.png.before-%Y%m%d-%H%M%S')).write_bytes(old)
    tmp = target.with_suffix('.tmp')
    tmp.write_bytes(new)
    tmp.replace(target)
    print(f'Slot 1 of {target} is now in {args.world}{args.room:02d}, entrance {args.spawn}.')


if __name__ == '__main__':
    main()
