"""驱动本地 DOSBox normal 解释器。只操作本轮子进程和隔离的游戏副本。"""

from array import array
import fcntl
from functools import lru_cache
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import socket
from struct import pack, unpack
import subprocess
import sys
import tempfile
import time

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from original_trace import digest, original
from fdps.check_le import read_model, relocate

ART = ROOT / "build/test-artifacts"
WORK = ART / "runs/original-pc"
REFERENCE = ART / "dosbox-reference" / ("recovered-pc" if os.getenv("FD_FROM_MEDIA") == "1" else "guest-pc")
EMULATOR = WORK / "sources/dosbox-0.74-3"
BINARY = EMULATOR / "src/dosbox"
DEFAULT_PS = Path(os.environ.get("FDPS_INSTALL", "/mnt/d/DOS/FDPS"))
KEYS = "none 1 2 3 4 5 6 7 8 9 0 q w e r t y u i o p a s d f g h j k l z x c v b n m f1 f2 f3 f4 f5 f6 f7 f8 f9 f10 f11 f12 esc tab backspace enter space leftalt rightalt leftctrl rightctrl leftshift rightshift capslock scrolllock numlock grave minus equals backslash leftbracket rightbracket semicolon quote period comma slash extra_lt_gt printscreen pause insert home pageup delete end pagedown left up down right".split()
CONFIG = """[sdl]
fullscreen=false
output=surface
autolock=false
waitonerror=false
[dosbox]
machine=svga_s3
memsize=16
[render]
frameskip=0
scaler=none
[cpu]
core=normal
cycles=fixed {cycles}
[mixer]
nosound=true
[midi]
mididevice=none
[joystick]
joysticktype=none
[autoexec]
{disc}mount C game
C:
{exe}
exit
"""


def store(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf8")


def safe_folder(path, *inputs):
    path = path.absolute()
    if path.resolve() != path or not (path.is_relative_to(WORK) or path.is_relative_to(REFERENCE)):
        raise ValueError(f"unsafe output: {path}")
    for source in (*inputs, ROOT / "original_game", DEFAULT_PS):
        if path.is_relative_to(source.resolve()) or source.resolve().is_relative_to(path):
            raise ValueError(f"overlapping paths: {source} and {path}")
    path.mkdir(parents=True, exist_ok=True)
    return path


@lru_cache(maxsize=None)
def checked_hash(path, size, stamp):
    return digest(path)


def fingerprint(path):
    st = path.stat()
    return checked_hash(path, st.st_size, st.st_mtime_ns)


@lru_cache(maxsize=2)
def model(game):
    home = (ROOT / "original_game" if game == "fd2" else DEFAULT_PS).resolve(strict=True)
    exe = home / (game.upper() + ".EXE")
    canonical, identity = original(game, exe)
    le, objects, _, raw, fix = read_model(exe.read_bytes())
    if le.entry_object != 1 or len(objects) != 3:
        raise ValueError("unsupported LE model")
    anchor = []
    for obj in (2, 3):
        at, offset = next(
            (s - 0x10000, off)
            for s, (w, target, off) in fix.items()
            if target == obj and w == 4 and 0x10000 <= s < 0x10000 + identity["size"] - 4
        )
        anchor.extend([at, offset])
    return home, canonical, identity, le, objects, raw, fix, anchor


class Game:
    def __init__(self, game, disc=1, cycles=12000, *, bonus_date=False):
        if not __debug__ or sys.byteorder != "little":
            raise ValueError("requires assertions and a little-endian host")
        self.name, self.disc, self.cycles = game, disc, cycles
        self.home, self.canonical, self.identity, self.le, self.objects, self.raw, self.fix, self.anchor = (
            model(game)
        )
        self.length = self.identity["size"]
        self.save = "FD2.SAV" if game == "fd2" else "FDE.SAV"
        self.sources = {}
        self.hashes = {}
        self.play = None
        keyboard = (EMULATOR / "include/keyboard.h").read_text(encoding="latin1")
        assert [
            x.lower() for x in re.findall(r"KBD_(\w+)", keyboard.split("KBD_NONE,")[1])[: len(KEYS) - 1]
        ] == KEYS[1:]
        disc_line = ""
        if game == "fdps":
            media = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
            required = media["installation"]
            for ext in ("bin", "cue"):
                file = self.home / f"CD/FDPS{disc}.{ext}"
                expected = media["disc"][str(disc)][ext]
                if file.resolve(strict=True) != file or fingerprint(file) != expected["sha256"]:
                    raise ValueError(f"wrong disc: {file}")
                self.hashes[file.name] = expected["sha256"]
            disc_line = f'imgmount I "{file}" -t iso\n'
        else:
            required = json.loads((ROOT / "docs/formats/original-reference.json").read_bytes())["files"]
        for name, meta in required.items():
            if name == self.save and os.getenv("FD_FROM_MEDIA") == "1":
                continue
            if fingerprint(self.home / name) != meta["sha256"]:
                raise ValueError(f"wrong source: {name}")
        for src in sorted(self.home.iterdir()):
            if (
                not src.is_file()
                or src.name.upper() == self.save
                or src.name.upper().endswith((".TMP", ".BAK"))
            ):
                continue
            if src.resolve() != src:
                raise ValueError(f"redirected asset {src}")
            self.sources[src.name] = src
            self.hashes[src.name] = fingerprint(src)
        self.config = CONFIG.format(cycles=cycles, disc=disc_line, exe=game.upper() + ".EXE")
        self.clock = None
        if bonus_date:
            # 0.74-3 没有内建 DATE，INT 21h/AH=2Bh 仅改变 DOSBox 内部 dos.date。
            # mov cx,1998 / mov dx,011Ch / mov ah,2Bh / int 21h / ret
            self.clock = bytes.fromhex("b9 ce07 ba 1c01 b4 2b cd21 c3")
            if game != "fdps" or "DAY.COM" in self.hashes:
                raise ValueError("unsupported guest date")
            self.config = self.config.replace(
                "C:\nFDPS.EXE", f"C:\nrem {self.clock.hex()}\nDAY.COM\nFDPS.EXE"
            )

    def __enter__(self):
        safe_folder(WORK)
        self.lock = (WORK / "serial.lock").open("a")
        fcntl.flock(self.lock, fcntl.LOCK_EX)
        self.scratch = tempfile.TemporaryDirectory(dir=WORK, prefix=self.name + "-")
        self.work = Path(self.scratch.name)
        self.directory = self.work / "game"
        self.directory.mkdir()
        (self.work / "dosbox.conf").write_text(self.config, encoding="utf8")
        for name, source in self.sources.items():
            shutil.copyfile(source, self.directory / name)
        return self

    def __exit__(self, *exc):
        try:
            if self.play:
                self.play.close()
        finally:
            try:
                self.scratch.cleanup()
            finally:
                self.lock.close()

    def start(self, fixture):
        if self.play:
            self.play.close()
        # 每次冷启动恢复全部受游戏改写的副本。仅清理本轮副本内的文件。
        for path in self.directory.iterdir():
            if path.resolve() != path or not path.is_file():
                raise ValueError(f"unexpected path {path}")
            if path.name not in self.sources:
                path.unlink()
        for name, source in self.sources.items():
            copy = self.directory / name
            if not copy.exists() or fingerprint(copy) != self.hashes[name]:
                shutil.copyfile(source, copy)
            if fingerprint(copy) != self.hashes[name]:
                raise ValueError(f"changed asset {name}")
        if fixture:
            (self.directory / self.save).write_bytes(fixture)
        if self.clock:
            (self.directory / "DAY.COM").write_bytes(self.clock)
        return Session(self, fixture)


class Session:
    def __init__(self, game, fixture):
        self.game, self.fixture = game, fixture
        self.age, self.n, self.trigger = 0, 0, 0
        self.actions = []
        self.mapping = {}
        self.frames = {}
        self.started = time.monotonic()
        self.conn, remote = socket.socketpair()
        self.conn.settimeout(60)
        env = dict(
            os.environ,
            HOME=str(game.work),
            XDG_CONFIG_HOME=str(game.work),
            SDL_VIDEODRIVER="dummy",
            SDL_AUDIODRIVER="dummy",
            FD_GUEST_FD=str(remote.fileno()),
        )
        self.log = game.work / "guest.log"
        with remote, self.log.open("wb") as log:
            self.proc = subprocess.Popen(
                [BINARY, "-conf", "dosbox.conf", "-noconsole"],
                cwd=game.work,
                env=env,
                pass_fds=(remote.fileno(),),
                stdin=subprocess.DEVNULL,
                stdout=log,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
        game.play = self
        try:
            self.send(game.length, game.le.entry_eip, *game.anchor)
            self.header()
            self.step(5000)
            self.verify()
        except BaseException:
            print(self.log.read_text(errors="replace")[-1400:], file=sys.stderr)
            self.close()
            raise

    def send(self, *args):
        self.conn.sendall(pack("<%dI" % len(args), *args))

    def read(self, n):
        data = bytearray()
        while len(data) < n:
            part = self.conn.recv(n - len(data))
            if not part:
                raise EOFError("guest stopped")
            data.extend(part)
        return bytes(data)

    def words(self, n):
        return unpack("<%dI" % n, self.read(4 * n))

    def header(self):
        self.age, self.trigger, self.n = self.words(3)

    def verify(self):
        g = self.game
        if self.trigger != g.le.entry_eip + 0x10000:
            raise ValueError(f"no LE entry, age={self.age}, trigger={self.trigger:x}")
        self.send(2)
        *addresses, cs, ds = self.words(5)
        block = self.read(g.length)
        spans = sorted((a, a + o.vsize) for a, o in zip(addresses, g.objects, strict=True))
        if (
            not cs
            or not ds
            or any(a < 0x10000 or end > 0x1000000 for a, end in spans)
            or any(x[1] > y[0] for x, y in zip(spans, spans[1:]))
        ):
            raise ValueError(f"invalid LE segments: {spans}")
        bases = dict(enumerate(addresses, 1))
        expected = relocate(g.raw, g.fix, bases, ds)[0x10000 : 0x10000 + g.length]
        if block != expected:
            diff = [(hex(i + 0x10000), v, expected[i]) for i, v in enumerate(block) if v != expected[i]]
            raise ValueError(f"{addresses}, {cs:x}, {ds:x}, {len(diff)} different bytes: {diff[:10]}")
        self.bases = bases
        self.mapping = dict(
            cs=cs, ds=ds, bases=addresses, code_sha256=sha256(block).hexdigest(), entry_ms=self.age
        )

    def step(self, ms, key="none"):
        self.send(1, ms, KEYS.index(key))
        before = self.age
        self.header()
        self.actions.append([before, key, ms, self.age, self.trigger, self.n])
        return self.trigger

    def key(self, key, hold=65, gap=150):
        self.step(hold, key)
        self.step(gap)

    def watch(self, addrs):
        self.send(6, len(addrs), *addrs)

    def recent(self):
        self.send(5)
        return self.words(32)

    def memory(self, va, size):
        for obj in self.game.objects:
            offset = va - obj.relbase
            if 0 <= offset <= obj.vsize - size:
                return self.linear(self.bases[obj.index] + offset, size)
        raise ValueError(f"invalid VA {va:#x}+{size}")

    def linear(self, addr, size):
        self.send(7, addr, size)
        return self.read(size)

    def frame(self):
        self.send(4)
        mode, page = self.words(2)
        data = self.read(64000 + 768)
        if mode != 1 or page or max(data[64000:]) > 63:
            raise ValueError(f"not mode 13h: {mode} page={page}")
        return data

    def collect(self):
        self.send(3)
        counts = array("I", self.read(4 * self.game.length))
        length = self.read(self.game.length)
        points = {0x10000 + i: (c, length[i]) for i, c in enumerate(counts) if c}
        if len(points) != self.n:
            raise ValueError("different hit count")
        return points

    def close(self):
        if self.game.play is not self:
            return
        stopped = False
        try:
            if self.proc.poll() is None:
                self.send(8)
                stopped = self.words(1) == (0x454E4421,)
        except (OSError, EOFError):
            pass
        finally:
            self.conn.close()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait()
            self.game.play = None
        if not stopped or self.proc.returncode:
            raise RuntimeError(f"guest shutdown failed: {self.proc.returncode}")


def picture(data):
    image = Image.frombytes("P", (320, 200), data[:64000])
    image.putpalette(bytes((v << 2) | (v >> 4) for v in data[64000:]))
    return image.convert("RGB")
