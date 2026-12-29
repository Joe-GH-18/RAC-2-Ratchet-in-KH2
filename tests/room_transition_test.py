"""Use the real RC2 guest and session loop to equip and fire, cross a door and come back.

    python3 tests/room_transition_test.py
"""
import csv
import math
import mmap
import os
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("RC2_WORK", str(ROOT / "build/rac2-dev"))
os.environ.setdefault("RC2_GUEST", str(ROOT / "build/guest-dev"))
sys.path.insert(0, str(ROOT / "bridge"))
import guest
from demo import select_weapon
from picture_test import files, camera
from rc2 import RC2

# Two actual KH2 entrances. Each uses its own offset, collision and camera.
HB06 = (4, 6), (160, 100.4, 1650)
HB18 = (4, 18), (1025, -1139.3, -4050)


class Done(Exception):
    pass


def main():
    route = iter([HB06, HB18, HB06])
    checks = []
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        bridge, picture = files(folder)
        trace = folder / 'loadout.csv'
        args = SimpleNamespace(bridge=bridge, watch=False, video='offscreen', audio='dummy')
        with bridge.open('r+b') as f, mmap.mmap(f.fileno(), 0) as link:
            channel = guest.Channel(link)

            def next_room(channel):
                try:
                    area, at = next(route)
                except StopIteration:
                    raise Done
                guest.LIVE.pack_into(link, 196, 1, *area, 0, 0, 0, 1, *at)
                camera(link, (at[0], at[1]-300, at[2]-600), at)
                return area, at

            def visit(game, channel, area, info, flags, output, room):
                def move(n, button=None, left=None):
                    return game.step(n, [button] if button else [], left=left or (128, 128))

                at = channel.live()[2]
                if not checks:
                    move(80)
                    ticks = select_weapon(move)
                    checks.extend(ticks[-2:])
                else:
                    assert channel.word(guest.ROOM_NUMBER) == channel.word(guest.ROOM_APPLIED)
                    assert game.shadow is not None
                    assert math.dist(guest.PLACEMENT.unpack_from(game.shadow.head, 20), (info['scale'], *info['offset'])) < .001
                    state = move(5)
                    where = guest.conv.to_kh2(state['hero']['position'], info)
                    print(room.name, 'spawn', where, 'expected', at, flush=True)
                    assert math.dist(where, at) < 30, (where, at)
                    assert game.cmd('ground', position=state['hero']['position'], above=1, depth=2)['found']
                checks.append(move(40)['tick'])
                return []

            def make(**kwargs):
                # Only the scripted inputs, even when a physical pad is in use.
                assert kwargs['env']['SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT'] == '0x0000,0x0000'
                return RC2(trace=trace, **kwargs)

            # The test picture's owner is zero. Match it to the simulated host.
            struct.pack_into('<I', link, 12, 0)
            original = guest.picture
            with patch.object(guest, 'HOST', folder), patch.object(guest, 'next_room', next_room), \
                 patch.object(guest, 'play', visit), patch.object(guest, 'RC2', side_effect=make) as starts, \
                 patch.object(guest, 'picture', lambda pid, info: original(pid, info, [picture])):
                try:
                    guest.session(args, channel)
                except Done:
                    pass
                assert starts.call_count == 1, starts.call_count
        with trace.open() as f:
            rows = {int(row['tick']): row for row in csv.DictReader(f)}
        values = [(int(rows[t]['item']), int(rows[t]['ammo'])) for t in checks]
        print('Equipped, fired, hb06, hb18, hb06:', values)
        assert values[0][0] == 18 and values[1][1] < values[0][1]
        assert all(v == values[1] for v in values[2:])
        print('Weapon and remaining ammo preserved across both transitions.')


if __name__ == '__main__':
    main()
