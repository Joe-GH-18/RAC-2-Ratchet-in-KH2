"""Prepare a private KH2 test directory. No writes to the Steam library or original prefix."""
import hashlib
import os
from pathlib import Path
import shutil
import zipfile

BASE = Path(__file__).resolve().parents[1]
HOST = Path(os.environ.get("KH2_HOST", BASE / "build/host"))  # another folder for a second, separate copy
STAGE = HOST / "game"
STEAM = Path(os.environ.get("STEAM_ROOT", Path.home()/".local/share/Steam"))
APPS = STEAM / "steamapps"
GAME = Path(os.environ.get("KH2_DIR", APPS / "common/KINGDOM HEARTS -HD 1.5+2.5 ReMIX-"))
EXE = "KINGDOM HEARTS II FINAL MIX.exe"
BUILD = "9002b2de6a1f91a790bd0673de125d1cf833f7942bfec827cdcf6ba64d5849ed"
OPENKH = "51196349e6dce8ae211f0d42a868360f7d70954b8a0c6f1b820265b23c345b16"
DEPS = """avcodec-vgmstream-59 avformat-vgmstream-59 avutil-vgmstream-57 bass bass_vgmstream
libatrac9 libcelt-0061 libcelt-0110 libg719_decode libmpg123-0 libspeex-1 libvorbis swresample-vgmstream-4""".split()


def check(path, expected):
    with path.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != expected:
            raise RuntimeError(f"Unexpected build: {path}")


def prepare():
    check(GAME / EXE, BUILD)
    check(HOST / "openkh.zip", OPENKH)
    if STAGE.is_symlink() or STAGE.resolve() == GAME.resolve():
        raise RuntimeError("The test directory must be separate from Steam")
    mods = STAGE / "mod/kh2/dll"
    mods.mkdir(parents=True, exist_ok=True)
    (STAGE / "dependencies").mkdir(exist_ok=True)
    for name in ("Image", "STEAM"):
        target = STAGE / name
        if not target.is_symlink():
            target.symlink_to(GAME / name, target_is_directory=True)
        if target.resolve() != (GAME / name).resolve():
            raise RuntimeError(f"Wrong game data: {target}")
    for path in [*GAME.glob("*.exe"), GAME / "steam_api64.dll"]:
        shutil.copy2(path, STAGE / path.name)
    with zipfile.ZipFile(HOST / "openkh.zip") as z:
        (STAGE / "version.dll").write_bytes(z.read("openkh/Apps/OpenKH.Panacea.dll"))
        for dep in DEPS:
            (STAGE / "dependencies" / (dep+".dll")).write_bytes(z.read(f"openkh/Apps/{dep}.dll"))
    shutil.copy2(HOST / "ratchet.dll", mods / "ratchet.dll")
    (STAGE / "panacea_settings.txt").write_text("mod_path=./mod\nenable_cache=false\n")
    prefix = HOST / "compat"
    if not prefix.exists():
        shutil.copytree(APPS / "compatdata/2552430", prefix, symlinks=True)
    print(f"Staged KH2 and Panacea in {STAGE}")


if __name__ == "__main__":
    prepare()
