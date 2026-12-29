"""Play Ratchet in KH2: one native RC2 tick for each KH2 frame, with KH2's pad and camera.

    python3 bridge/guest.py            Ratchet follows your pad and takes Sora along. Ctrl+C lets go of him
    python3 bridge/guest.py --watch    the same, but Sora stays KH2's
    python3 bridge/guest.py --script   the fixed input script, to test the exchange. Sora stays KH2's

KH2 must run with our plugin (plugin/run.sh) and Sora must be in a room.
"""
import argparse
import contextlib
import csv
import ctypes
import fcntl
import json
import math
import mmap
import os
from pathlib import Path
import shutil
import signal
import struct
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'tools/collision'), str(ROOT / 'tools')]
import kh2_to_rc2 as conv
import quiet_pack
from controller_test import DIRECTIONS
from rc2 import PAD, RC2

HOST = Path(os.environ.get('KH2_HOST', ROOT / 'build/host'))
DEFAULT = HOST / 'game/ratchet.bridge'
WORLDS = 'zz es tt di hb bb he al mu po lk lm dc wi nm wm ca tr eh'.split()
# Byte layout of bridge/protocol.h. tests/test_bridge.py compares the two.
HEADER = struct.Struct('<4I')
REQUEST = struct.Struct('<I4B2I3f')       # at 36
POSE = struct.Struct('<I4f2iI2B')         # at 68
PLACE = struct.Struct('<3f')              # at 108, number at 104
VIEW = struct.Struct('<2f')               # at 120
EXTRA = struct.Struct('<11fI')            # at 128
LIVE = struct.Struct('<I4B2I3f')          # at 196
GROUPS = struct.Struct('<2QI')            # at 224: the room's collision groups KH2 has on, those it has, its meshes
ROOM_NUMBER = 184                         # driver to guest mod: read KH2_ROOM again
ROOM_APPLIED = 188                        # guest mod to driver: collision installed
MAGIC, VERSION, SIZE = 0x42324b52, 4, 256
# bridge/picture.h, where the plugin makes it (plugin/probe.c)
PICTURES = Path(os.environ.get('KH2_PICTURE', '/dev/shm/ratchet.picture')), HOST / 'game/ratchet.picture'
PICTURE_MAGIC, PICTURE_VERSION, PICTURE_SLOTS = 0x50324b52, 6, 3
PICTURE_WORLD, PICTURE_FLAT = (1920, 1080), (1024, 768)
PICTURE_SIZE = PICTURE_WORLD[0] << 16 | PICTURE_WORLD[1]
PICTURE_SLOT_BYTES = math.prod(PICTURE_WORLD) * 8 + math.prod(PICTURE_FLAT) * 4  # colour and depth, flat layer
PICTURE_BYTES = 4096 + PICTURE_SLOTS * PICTURE_SLOT_BYTES
PICTURE_HEAD = struct.Struct('<5I4fI')    # magic, version, bytes, size, latest, scale, offset, pid
PLACEMENT = struct.Struct('<4f')          # its scale and offset, at 20
GROUND = struct.Struct('<4fI')            # the floor under Ratchet, how far above it he is, for which request; at 40
DRIVE, TURN, HOLD = 1, 2, 4  # HOLD: KH2 stands still while RC2 shows a menu (Quick Select)
FORWARDED = 0xffff & ~(PAD['start'] | PAD['select'] | PAD['r3'])  # KH2's own menus; R3 is RC2's map


def rc2_buttons(kh2):
    """RC2's buttons from KH2's pad. Start is KH2's menu; Select opens Ratchet's own (RC2's Start: his weapons, the
    Shield Charger, Quick Select's ring), and KH2 does not see it while he plays (plugin PAD_KEPT)."""
    return kh2 & FORWARDED | (PAD['start'] if kh2 & PAD['select'] else 0)

# Paired with MemoryBarrier on Win64. Only the aligned publication words
# need atomics. The receiver owns the payload until it publishes its answer.
atomic = ctypes.CDLL('libatomic.so.1')
load32 = atomic.__atomic_load_4
load32.argtypes = [ctypes.c_void_p, ctypes.c_int]
load32.restype = ctypes.c_uint32
store32 = atomic.__atomic_store_4
store32.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_int]
store32.restype = None


class Request:
    def __init__(self, data):
        (self.frame, self.world, self.room, self.control, self.pause, self.buttons, self.valid,
         *self.player) = REQUEST.unpack_from(data, 36)
        v = EXTRA.unpack_from(data, 128)
        self.left, self.right, self.eye, self.target = v[:2], v[2:4], v[4:7], v[7:10]
        self.yaw, self.camera = v[10], v[11]

    @property
    def area(self):
        return self.world, self.room

    @property
    def playing(self):
        return bool(self.valid and not self.control and not self.pause)


class Channel:
    def __init__(self, data):
        self.data = data
        self.header = HEADER.unpack_from(data)
        if self.header[:3] != (MAGIC, VERSION, SIZE) or len(data) != SIZE:
            raise ValueError(f'Unsupported bridge header {self.header}. Restart KH2 with plugin/run.sh')
        self.addr = ctypes.addressof(ctypes.c_ubyte.from_buffer(data))

    def word(self, offset):
        return load32(self.addr + offset, 2)  # acquire

    def wait(self, offset, old, timeout=8, patient=False):
        """Until KH2 changes the word. Patient: also through films and loading, when KH2 calls nobody."""
        end, quiet = time.monotonic() + timeout, False
        while True:
            value = self.word(offset)
            if value != old:
                if HEADER.unpack_from(self.data) != self.header:
                    raise RuntimeError('KH2 session changed')
                return value
            if time.monotonic() >= end and patient and kh2_runs():
                if not quiet:
                    print('KH2 is quiet (a film or loading). Waiting.', flush=True)
                end, quiet = time.monotonic() + 2, True
            if time.monotonic() >= end:
                raise TimeoutError('No new KH2 callback. Check the game window and ratchet-host.log')
            time.sleep(.00025)

    def live(self):
        """(world, room), playing, position, without answering a request."""
        return self.live_groups()[:3]

    def live_groups(self):
        """As live(), and the collision groups KH2 has on, those it has at all and its meshes (0: unknown)."""
        while True:
            before = self.word(192)
            _, world, room, control, pause, _, valid, *at = LIVE.unpack_from(self.data, 196)
            groups = GROUPS.unpack_from(self.data, 224)
            if not before & 1 and self.word(192) == before:
                return (world, room), bool(valid and not control and not pause), at, groups
            time.sleep(.0001)

    def new_room(self):
        """The guest mod reads KH2_ROOM again."""
        store32(self.addr + ROOM_NUMBER, (self.word(ROOM_NUMBER) + 1) & 0xffffffff, 3)

    def place(self, at):
        PLACE.pack_into(self.data, 108, *at)
        store32(self.addr + 104, (self.word(104) + 1) & 0xffffffff, 3)

    def publish(self, seq, tick, pose, flags=0, area=(255, 255)):
        if self.word(32) != seq or self.word(64) == seq:
            raise RuntimeError('Unexpected or duplicate request')
        position, yaw, state, health = pose
        POSE.pack_into(self.data, 68, tick, *position, yaw, state, health, flags, *area)
        store32(self.addr + 64, seq, 3)  # release


def script():
    cases = json.loads((ROOT / 'tests/inputs/controller.json').read_text())
    for case in cases:
        for ticks, *pad in case['steps']:
            buttons, direction = (*pad, '', None)[:2]
            for _ in range(ticks):
                yield case['name'], sum(PAD[b] for b in buttons.split()), DIRECTIONS.get(direction, (128, 128))


def stick(v):
    """Stick bytes RC2 reads as v. It drops 48 steps around 127 on each axis and spreads the next 76 (pad_decode_reading)."""
    if math.hypot(*v) < .1:
        return 128, 128
    return tuple(127 + round(math.copysign(48 + 76 * min(1, abs(a)), a)) if abs(a) > .01 else 127 for a in v)


def turned(left, eye, target, view):
    """The stick as RC2's camera must see it to mean what it means on KH2's screen."""
    ahead = target[0]-eye[0], target[2]-eye[2]  # RC2's x and y
    if math.hypot(*ahead) < 1 or not any(view):
        return left
    a = math.atan2(ahead[1], ahead[0]) - math.atan2(view[1], view[0])
    x, y, c, s = *left, math.cos(a), math.sin(a)
    return x*c + y*s, y*c - x*s  # right and down positive, so a turn to the left is (0, -1) to (-1, 0)


def kh2_yaw(yaw):
    """RC2: degrees from +x towards +y. KH2: radians from +z towards +x. x is x in both, y is KH2's z."""
    return math.remainder(math.pi/2 - math.radians(yaw), 2*math.pi)


def pose(hero, info):
    return conv.to_kh2(hero['position'], info), kh2_yaw(hero['yaw']), hero['state'], hero['health']


def kh2_runs():
    for path in Path('/proc').glob('[0-9]*/cmdline'):
        try:
            if b'KINGDOM HEARTS II FINAL MIX.exe' in path.read_bytes():
                return True
        except OSError:
            pass
    return False


def prepare(area):
    """The room's name and placement, converting it when needed."""
    if area[0] >= len(WORLDS):
        raise ValueError(f'Unknown world {area[0]}')
    name = f'{WORLDS[area[0]]}{area[1]:02d}'
    path = ROOT / f'build/rooms/{name}.bin'
    info = path.with_suffix('.json')
    if path.exists() and info.exists():
        known = json.loads(info.read_text())
        if known.get('mapping') == conv.MAPPING:
            return name, known
    print(f'Converting {name}', flush=True)
    path.parent.mkdir(parents=True, exist_ok=True)
    return name, conv.write_room(name, path)


class RoomState:
    """The room as KH2 has it now: only the groups of its collision KH2 has on (doors, barriers in fights, states of the
    room). Written to one file the guest mod reads at its start and again on each new room number; a change is
    converted on a thread of its own, so Ratchet goes on meanwhile."""

    def __init__(self, name, info, channel, path):
        self.name, self.info, self.channel = name, info, channel
        self.path = path  # one KH2_ROOM path for the lifetime of this guest
        self.groups, self.pending, self.ready, self.warned = None, None, None, False
        self.write(self.wanted(channel.live_groups()[3]))

    def wanted(self, live):
        """The groups to use, None for all (unknown, or another collision than the room's)."""
        on, seen, meshes = live
        if not meshes:
            return None
        if seen != self.info.get('groups', seen):
            if not self.warned:
                print(f'KH2 reports other collision groups ({seen:x}) than {self.name} has ({self.info.get("groups", 0):x}). '
                      'All of them are used.', flush=True)
                self.warned = True
            return None
        return on

    def blob(self, groups):
        if groups is None:
            return (ROOT / f'build/rooms/{self.name}.bin').read_bytes()
        return conv.room_state(self.name, self.info, groups)

    def write(self, groups):
        part = self.path.with_suffix('.part')
        part.write_bytes(self.blob(groups))
        part.replace(self.path)
        self.groups = groups
        on = 'all groups' if groups is None else f'groups {groups:x}'
        print(f'{self.name}: collision with {on}', flush=True)

    def check(self, live):
        """Each few frames while playing: start converting a change, hand over a finished one."""
        if self.ready is not None:
            groups, blob = self.ready
            self.ready = None
            part = self.path.with_suffix('.part')
            part.write_bytes(blob)
            part.replace(self.path)
            self.groups = groups
            self.channel.new_room()
            print(f'{self.name}: KH2 switched its collision to groups {groups:x}', flush=True)
        groups = self.wanted(live)
        if groups is None or groups == self.groups or groups == self.pending:
            return
        self.pending = groups

        def convert():
            blob = self.blob(groups)
            if self.pending == groups:
                self.ready, self.pending = (groups, blob), None
        threading.Thread(target=convert, daemon=True).start()


def picture(pid, info, files=PICTURES):
    """Tells the guest where the room lies for KH2. Returns the running plugin's picture file, None if it has none."""
    for path in files:
        if path.exists() and path.stat().st_size == PICTURE_BYTES:
            with path.open('r+b') as f, mmap.mmap(f.fileno(), 4096) as head:
                known = PICTURE_HEAD.unpack_from(head)
                if known[:4] == (PICTURE_MAGIC, PICTURE_VERSION, PICTURE_BYTES, PICTURE_SIZE) and known[-1] == pid:
                    PLACEMENT.pack_into(head, 20, info['scale'], *info['offset'])
                    return path
    return None


class Shadow:
    """Tells the plugin, through the picture file's head, where the floor under Ratchet is: it draws his shadow there."""
    DEPTH = 40  # RC2 units below his feet that are searched; further down he casts none

    def __init__(self, path):
        with path.open('r+b') as f:
            self.head = mmap.mmap(f.fileno(), 4096)

    def enter(self, info):
        GROUND.pack_into(self.head, 40, 0, 0, 0, 0, 0)
        PLACEMENT.pack_into(self.head, 20, info['scale'], *info['offset'])

    def tell(self, game, hero, info, seq):
        x, y, z = hero['position']
        r = game.cmd('ground', position=[x, y, z + .3], above=0, depth=self.DEPTH)
        if r.get('found'):
            floor = r['position']
            GROUND.pack_into(self.head, 40, *conv.to_kh2(floor, info), max(0., z - floor[2]) * info['scale'], seq)
        else:
            GROUND.pack_into(self.head, 40, 0, 0, 0, 0, 0)

    def close(self):
        GROUND.pack_into(self.head, 40, 0, 0, 0, 0, 0)
        self.head.close()


def shadowed(game):
    return contextlib.closing(game.shadow) if game.shadow else contextlib.nullcontext()


def guest(args, channel, name, info, at, room=None):
    spawn = conv.to_rc2(at, info)
    # The host already forwarded this pad. A second SDL reading would bypass
    # KH2's reaction commands and can open RC2's menu independently.
    env = dict(KH2_BRIDGE=str(args.bridge.resolve()), SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT='0x0000,0x0000')
    if room:
        env['KH2_ROOM'] = str(room.path)
    drawn = None if args.watch else picture(channel.word(12), info)
    if drawn:
        env['KH2_PICTURE'] = str(drawn)
    print('Ratchet is drawn in KH2' if drawn else 'KH2 cannot draw Ratchet (watching, or an older plugin)', flush=True)
    extra = ['--unlock-all-gadgets']
    if args.audio != 'dummy':  # only Ratchet is heard: Oozla's music, speech and level sounds are silenced
        work = Path(os.environ.get('RC2_WORK', ROOT / 'build/rac2'))
        extra += ['--mods', str(quiet_pack.ready(work / 'data', work / 'quiet'))]
    game = RC2(room=name, spawn=(*spawn[:2], spawn[2] + .05), args=extra, env=env,
               video=args.video or ('offscreen' if drawn else 'x11'), log='bridge.log', audio=args.audio)
    game.shadow = Shadow(drawn) if drawn else None
    return game


class RoomError(RuntimeError):
    """The guest could not install this room's collision."""


def installed(game, name):
    if 'KH2 room in place' not in Path(game.log.name).read_text():
        raise RoomError(f'Guest failed to install {name}. See {game.log.name}')


def enter_room(game, channel, room, at):
    """Keep RC2 running. The mod reads the new collision and moves Ratchet in one callback."""
    if game.shadow:
        game.shadow.enter(room.info)
    else:
        # Standalone RC2 window: replace the scenery too, before the next tick.
        shutil.copyfile(ROOT / f'build/rooms/{room.name}.glb', game.work / 'plugins/kh2-guest/room.glb')
    spawn = conv.to_rc2(at, room.info)
    channel.place((*spawn[:2], spawn[2] + .05))
    channel.new_room()
    game.step(left=(128, 128))  # never send the previous room's pose to KH2
    if channel.word(ROOM_APPLIED) != channel.word(ROOM_NUMBER):
        raise RoomError(f'Guest failed to install {room.name}. See {game.log.name}')


def play(game, channel, area, info, flags, steps=None, output=None, room=None):
    """Until Sora leaves the room, or for the given steps. Returns the service times."""
    seq, tick = channel.word(64), channel.word(68)
    times, last, away, placed, rows = [], None, 0, None, None
    shadow = getattr(game, 'shadow', None)
    if output:
        rows = csv.writer(output)
        rows.writerow('request frame world room control pause buttons kh_x kh_y kh_z kh_yaw lx ly '
                      'action tick x y z yaw state hp service_ms stick_x stick_y view'.split())
    while True:
        try:
            action, buttons, left = next(steps) if steps else ('pad', None, None)
        except StopIteration:
            break
        seq = channel.wait(32, seq, patient=not steps)
        start = time.perf_counter()
        r = Request(channel.data)
        tick += 1
        if not r.playing and not steps:
            # A door, scene or menu. Ratchet waits, then goes on from where KH2 puts Sora.
            away += 1
            channel.publish(seq, tick, last or ((0, 0, 0), 0, 0, 0))
            continue
        if not steps:
            if r.area != area:
                channel.publish(seq, tick, last or ((0, 0, 0), 0, 0, 0))
                break
            if away:
                if last and math.dist(r.player, last[0]) > 50:
                    channel.place(conv.to_rc2(r.player, info))
                away = 0
            if room and tick % 6 == 0:
                room.check(channel.live_groups()[3])
            view = VIEW.unpack_from(channel.data, 120)
            buttons = rc2_buttons(r.buttons)
            left = stick(turned(r.left, r.eye, r.target, view) if r.camera else r.left)
        reply = game.cmd('step', ticks=1, buttons=buttons, left=left)
        hero = reply.get('hero')
        if steps and (reply['ran'] != 1 or not hero):
            raise RuntimeError(f'Guest lost control: {reply}')
        if hero:
            last = pose(hero, info)
            if not steps and hero['position'][2] < info['low'][2] - 10:
                print('Ratchet fell out of the room. Back to the last floor.', flush=True)
                channel.place(placed or conv.to_rc2(r.player, info))
            elif hero['state'] in (0, 2) and tick % 30 == 0:
                placed = [*hero['position'][:2], hero['position'][2] + .05]
            if shadow:
                shadow.tell(game, hero, info, seq)
        held = HOLD if flags & DRIVE and reply.get('phase') == 'menu' else 0
        channel.publish(seq, tick, last or ((0, 0, 0), 0, 0, 0), flags | held if last else 0, area)
        times.append((time.perf_counter()-start)*1000)
        if rows and last:
            rows.writerow([seq, r.frame, *r.area, r.control, r.pause, f'{r.buttons:x}', *r.player, r.yaw, *r.left,
                           action, tick, *last[0], *last[1:], round(times[-1], 3), *left,
                           math.atan2(*VIEW.unpack_from(channel.data, 120)[::-1])])
            if len(times) % 60 == 0:
                output.flush()
        if len(times) % 600 == 0:
            print(f'{len(times)} ticks, Ratchet at {tuple(round(v) for v in last[0]) if last else None}', flush=True)
    return times


def summary(times, channel, before):
    if not times:
        return
    count, dropped, bad = [channel.word(o)-v for o, v in zip((20, 24, 28), before)]
    times.sort()
    print(f'{len(times)} ticks, {count} answers taken, {bad} invalid, {dropped} busy frames. '
          f'Guest service median {times[len(times)//2]:.2f} ms, p95 {times[int(len(times)*.95)]:.2f} ms')
    return count, bad


def next_room(channel):
    """Wait for a playable room, including through films and loading."""
    area, playing, at = channel.live()
    while not playing:
        channel.wait(16, channel.word(16), patient=True)
        time.sleep(.05)
        area, playing, at = channel.live()
    return area, at


def session(args, channel):
    """One RC2 game per KH2 session. Equipment, ammo and upgrades belong to that game."""
    game = None
    with contextlib.ExitStack() as stack:
        while True:
            area, at = next_room(channel)
            try:
                name, info = prepare(area)
                room = RoomState(name, info, channel, args.bridge.with_suffix('.room.bin'))
                if game is None:
                    print(f'Starting RC2 in {name}', flush=True)
                    game = stack.enter_context(guest(args, channel, name, info, at, room))
                    stack.enter_context(shadowed(game))
                    game.play()
                    try:
                        installed(game, name)
                    except RoomError:
                        stack.close()  # no usable level yet
                        game = None
                        raise
                    channel.place(conv.to_rc2(channel.live()[2], info))
                else:
                    enter_room(game, channel, room, at)
            except (ValueError, FileNotFoundError, struct.error, RoomError) as e:
                print(f'Cannot use {area}: {e}. KH2 goes on with Sora.', flush=True)
                while channel.live()[0] == area:
                    channel.wait(16, channel.word(16), patient=True)
                    time.sleep(.1)
                continue
            before = [channel.word(o) for o in (20, 24, 28)]
            with (HOST / f'play-{name}.csv').open('w') as out:
                print('Ratchet has control' + ('' if args.watch else ' and takes Sora along'), flush=True)
                times = play(game, channel, area, info, 0 if args.watch else DRIVE | TURN, output=out, room=room)
            summary(times, channel, before)


def scripted(args, channel):
    area, playing, at = channel.live()
    if not playing:
        raise RuntimeError('Sora must be in a room and under control')
    name, info = prepare(area)
    steps = list(script())[:args.ticks]
    with guest(args, channel, name, info, at) as game, shadowed(game):
        game.play()
        installed(game, name)
        before = [channel.word(o) for o in (20, 24, 28)]
        with (HOST / 'exchange.csv').open('w') as out:
            times = play(game, channel, area, info, 0, iter(steps), out)
        channel.wait(32, channel.word(64))  # host has consumed our last pose
        count, bad = summary(times, channel, before)
    if count != len(steps) or bad:
        raise RuntimeError('Not all responses accepted by KH2')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--watch', action='store_true', help='do not move Sora')
    parser.add_argument('--script', action='store_true', help='fixed inputs instead of your pad')
    parser.add_argument('--ticks', type=int, default=998, help='length of --script')
    parser.add_argument('--video', default=os.environ.get('RC2_VIDEO'),
                        help='x11 for an RC2 window, offscreen for none. Without this, a window only if KH2 cannot draw Ratchet')
    parser.add_argument('--bridge', type=Path, default=DEFAULT)
    parser.add_argument('--audio', default=os.environ.get('RC2_AUDIO', 'system'),
                        help="Ratchet's sounds: system (the desktop's output, default) or dummy for none")
    args = parser.parse_args()
    for s in (signal.SIGINT, signal.SIGTERM):  # both let go of Sora and end RC2, also when started in the background
        signal.signal(s, signal.default_int_handler)
    with args.bridge.open('r+b') as f:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with mmap.mmap(f.fileno(), 0) as data:
            channel = Channel(data)
            channel.wait(16, channel.word(16))  # a stale file does not count up
            try:
                if args.script:
                    scripted(args, channel)
                else:
                    session(args, channel)
            except KeyboardInterrupt:
                print('Sora is free again')
            finally:
                del channel.addr


if __name__ == '__main__':
    main()
