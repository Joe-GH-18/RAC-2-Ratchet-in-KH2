"""Drives OpenRAC's RC2 tick by tick, offscreen by default (RC2_VIDEO=x11 for a visible window). Data: build/rac2/data (from the player's disc).
RC2_WORK and RC2_GUEST name another working folder and guest build, so a test does not disturb a running game.

    with RC2(level=1) as g:
        g.play()                                  # until Ratchet has control
        h = g.step(60, left=(128, 0))["hero"]     # run forward for one second
"""
import json, os, queue, shutil, subprocess, sys, threading, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GAME = os.environ.get("RC2_GAME", "/usr/lib/OpenRAC Launcher/openrac/port/build/release/openrac-rac2-ntsc")
PAD = dict(select=0x1, l3=0x2, r3=0x4, start=0x8, up=0x10, right=0x20, down=0x40, left=0x80,
           l2=0x100, r2=0x200, l1=0x400, r1=0x800, triangle=0x1000, circle=0x2000, cross=0x4000, square=0x8000)


class RC2:
    def __init__(self, level=1, args=(), video=None, log="rc2.log", room=None, spawn=None, trace=None, env=None, audio=None):
        w = Path(os.environ.get("RC2_WORK", ROOT / "build/rac2"))
        for d in ("cards", "controls"):
            (w / d).mkdir(parents=True, exist_ok=True)
        (w / "settings.ini").touch()
        self.work, self.log, self.n, self.q = w, open(w / log, "w"), 0, queue.Queue()
        plug = ["--no-mods"]
        extra = env or {}
        # Sound: "dummy" (none, for tests), "system" (the desktop's), or an SDL driver such as "disk".
        audio = audio or os.environ.get("RC2_AUDIO", "dummy")
        env = dict(os.environ, SDL_VIDEODRIVER=video or os.environ.get("RC2_VIDEO", "offscreen"))
        for key in ("SDL_AUDIODRIVER", "SDL_AUDIO_DRIVER"):
            env.pop(key, None)
        if audio != "system":
            env["SDL_AUDIODRIVER"] = env["SDL_AUDIO_DRIVER"] = audio
        for key in ("KH2_ROOM", "KH2_SPAWN", "KH2_TRACE", "KH2_BRIDGE", "KH2_PICTURE", "KH2_VOICES", "KH2_LIGHTS"):
            env.pop(key, None)
        if audio == "system":
            # Use a separate mixer entry. PipeWire otherwise recalls the shared "game"
            # volume (26%, -35 dB here), even with both RC2 sliders at maximum.
            props = env.get("PIPEWIRE_PROPS", "").strip()
            if props.startswith("{") and props.endswith("}"):
                props = props[1:-1]
            env["PIPEWIRE_PROPS"] = "{ " + props + " media.role = RatchetKH2 }"
            env["PULSE_PROP"] = (env.get("PULSE_PROP", "") + " media.role=RatchetKH2").strip()
        if env["SDL_VIDEODRIVER"] == "offscreen":
            # A test never reads the player's controller: they may be playing beside it (seen: Ratchet jumped by himself).
            env["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0000,0x0000"
        env.update(extra)
        if trace:
            path = Path(trace).resolve()
            path.parent.mkdir(parents=True, exist_ok=True)
            env["KH2_TRACE"] = str(path)
        if room or trace:
            mod = w / "plugins/kh2-guest"
            shutil.rmtree(mod, ignore_errors=True)
            shutil.copytree(Path(os.environ.get("RC2_GUEST", ROOT / "build/guest")) / "package/kh2_guest", mod)

            if room:
                if str(ROOT / "tools") not in sys.path:
                    sys.path.insert(0, str(ROOT / "tools"))
                if level == 1 and env.get("KH2_PICTURE") and env.get("KH2_LIGHTING") != "oozla":
                    from kh2_lighting import stage_lighting
                    lights = stage_lighting(w / "data", mod)
                    if lights:
                        env["KH2_LIGHTS"] = lights
            if room:
                from cursor_glb import stage_cursor
                stage_cursor(w / "data", mod)
            if room and audio != "dummy":
                import quiet_pack
                if quiet_pack.stage_voices(w / "data", mod):
                    env["KH2_VOICES"] = "1"
            (w / "plugins/plugins.json").write_text(json.dumps(dict(format=1, mods=[dict(id="kh2-guest", enabled=True)])))
            plug = ["--plugins", w / "plugins/plugins.json"]
        if room:
            shutil.copy(ROOT / f"build/rooms/{room}.glb", mod / "room.glb")
            if spawn:
                env["KH2_SPAWN"] = ",".join(f"{v:.4f}" for v in spawn)
            env["KH2_ROOM"] = extra.get("KH2_ROOM") or str(ROOT / f"build/rooms/{room}.bin")
        self.p = subprocess.Popen(
            [GAME, "--data", w / "data", "--cards", w / "cards", "--settings", w / "settings.ini",
             "--controls", w / "controls", "--skip-movies", "--unlock-all-weapons", "--level", str(level),
             "--control", "--window", *plug, *args],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, cwd=w)
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        try:
            self._answer(None)
        except BaseException:
            self._close()
            raise

    def _read(self):
        for line in self.p.stdout:
            self.log.write(line); self.log.flush()
            if line.startswith("@openrac-control "):
                self.q.put(json.loads(line[17:]))
        self.q.put(None)

    def _answer(self, i, timeout=60):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                j = self.q.get(timeout=1)
            except queue.Empty:
                continue
            if j is None:
                raise RuntimeError(f"RC2 ended ({self.p.poll()}), see {self.log.name}")
            if j.get("id") == i:
                return j
        raise TimeoutError("RC2 did not answer")

    def cmd(self, name, **k):
        self.n += 1
        self.p.stdin.write(json.dumps(dict(id=self.n, cmd=name, **k)) + "\n"); self.p.stdin.flush()
        response = self._answer(self.n)
        if not response.get("ok"):
            raise RuntimeError(f"{name} failed: {response}")
        return response

    def step(self, ticks=1, buttons=(), **sticks):
        return self.cmd("step", ticks=ticks, buttons=sum(PAD[b] for b in buttons), **sticks)

    def play(self, settle=120, max_ticks=20000):
        """Until Ratchet has had control for `settle` ticks in a row."""
        if settle < 1:
            raise ValueError("settle must be positive")
        for _ in range(20):
            self.cmd("wait", until="playing", max_ticks=max_ticks, skip=True)
            for remaining in range(settle, 0, -10):
                s = self.step(min(remaining, 10))
                if s["phase"] != "playing":
                    break
            else:
                return s
        raise RuntimeError(f"no control: {s}")

    def __enter__(self): return self

    def _close(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait()
        self.reader.join()
        self.p.stdin.close()
        self.p.stdout.close()
        self.log.close()

    def __exit__(self, *_):
        try:
            if self.p.poll() is None:
                self.cmd("quit")
                self.p.wait(5)
        except (BrokenPipeError, RuntimeError, TimeoutError, subprocess.TimeoutExpired):
            pass
        finally:
            self._close()
