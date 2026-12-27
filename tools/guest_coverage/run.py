"""用特殊存档在完整 DOSBox 客户程序内取证。调用方给出存档、按键及成功条件。"""

from functools import lru_cache
from hashlib import sha256
from pathlib import Path
import json
import shutil
from struct import pack, unpack_from
import sys
import time
import zlib

from guest import ROOT, REFERENCE, BINARY, model, fingerprint, picture, store, safe_folder
from fd2_save_checks import META, STRIDE, UNITS, crypt, decode_save

sys.path.insert(0, str(ROOT / "tests/platform"))
from title_replay import TITLE_HASHES

ABBR = dict(e="enter", x="esc", s="space", l="left", r="right", u="up", d="down", z="z", t="tab")
TRACE = "<IBI"


def sha(raw):
    return sha256(raw).hexdigest()


def encode(data):
    data = bytearray(data)
    data[-4:] = sum(data[:-4]).to_bytes(4, "little")
    return crypt(data)


@lru_cache(maxsize=2)
def decoder(game):
    # 独立解码实际命中的 x86 指令长度。只用 IDA 的静态区间会漏掉未识别的代码和共享尾部。
    import capstone

    engine = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    image = model(game)[1]

    @lru_cache(maxsize=None)
    def length(pc):
        row = next(engine.disasm_lite(image[pc : pc + 15], pc, 1), None)
        if not row or not 0 < row[1] <= 15:
            raise ValueError(f"cannot decode {pc:#x}")
        return row[1]

    return length


def export(s, folder):
    lengths = decoder(s.game.name)
    hits = s.collect()
    trace = bytearray()
    for pc, (count, match) in hits.items():
        size = lengths(pc)
        if size > match or pc + size > 0x10000 + s.game.length:
            raise ValueError(f"modified game code at {pc:#x}, matched {match}/{size}")
        trace.extend(pack(TRACE, pc, size, count))
    packed = zlib.compress(trace, 2)
    (folder / "pc.z").write_bytes(packed)
    return dict(unique=len(hits), sampled=sum(count for count, _ in hits.values()), sha256=sha(packed))


def state(s):
    def word(at):
        return int.from_bytes(s.memory(at, 4), "little")

    if s.game.name == "fd2":
        slots = [0x53C03, 0x53BEF, 0x53BEB, 0x53AB1, 0x53AB5, 0x53A45, 0x53ECC]
    else:
        slots = [0x69CF4, 0x69CE8, 0x60150, 0x69CD4, 0x69CCC, 0x69CD8, 0x69DA0]
    return [word(a) for a in slots]


def title(s):
    target = TITLE_HASHES["fd2" if s.game.name == "fd2" else "with-save"]
    s.step(4000)
    for i in range(28):
        try:
            data = s.frame()
        except ValueError:
            data = None
        if data and sha(picture(data).convert("RGBA").tobytes()) == target[0]:
            return data
        if i in (0, 2, 4, 7, 9, 14, 20, 22):
            s.key("esc", 80, 920)
        else:
            s.step(1000)
    raise ValueError("title did not match DOSBox-X guest reference")


def active(s, plain):
    stage, turn, count, x, y, actors, outcome = state(s)
    if (stage, turn, count) != (plain[META + 2], plain[META], plain[META + 1]) or not 0 < count <= 96:
        raise ValueError(f"wrong loaded state: {stage} {turn} {count}")
    raw = s.linear(actors, count * STRIDE)
    source = plain[UNITS : UNITS + count * STRIDE]
    # 核对活动表的格、阵营、单位编号、HP。不依赖磁盘副本的存在来判定读档成功。
    for at in range(0, len(raw), STRIDE):
        for off, n in ((0, 2), (6, 3), (64, 2)):
            i = at + off
            if source[i : i + n] != raw[i : i + n]:
                raise ValueError(
                    f"unexpected loaded actor {at // STRIDE} at {off}: {source[i : i + n].hex()} {raw[i : i + n].hex()}"
                )
    return dict(state=[stage, turn, count, x, y, actors, outcome], actor_sha256=sha(raw))


def checkpoint(s, directory, label, raw=None):
    if raw is None:
        raw = s.frame()
    screen = picture(raw)
    if not screen.getbbox() or len(set(raw[:64000])) < 3:
        raise ValueError("blank screen")
    path = directory / (label + ".png")
    screen.save(path, compress_level=1)
    return dict(
        name=label,
        ms=s.age,
        file=path.name,
        sha256=fingerprint(path),
        vga=sha(raw),
        unique=s.n,
        state=state(s),
        tail=s.recent()[-4:],
    )


def commands(s, route, observe):
    for i, token in enumerate(route):
        if isinstance(token, int):
            s.step(token)
        elif isinstance(token, str):
            s.key(ABBR.get(token, token), 80, 460)
        else:
            key, hold, gap = token
            s.key(ABBR.get(key, key), hold, gap)
        observe(i)


def field_state(s):
    # FDPS sub_1D990 的地图、单位和地形标记。另存原始单位，便于与移植版独立对照。
    def pointer(addr):
        return int.from_bytes(s.memory(addr, 4), "little")

    def layer(addr, offset, multiplier):
        base = pointer(addr)
        w, h = unpack_from("<HH", s.linear(base + 7, 4))
        if not 0 < w * h * multiplier <= 64000:
            raise ValueError("unexpected map dimensions")
        return zlib.crc32(s.linear(base + offset, w * h * multiplier))

    stage, turn, count, x, y, actors, _ = state(s)
    if s.game.name != "fdps" or not 0 < count <= 96 or not actors:
        raise ValueError("no active field")
    return dict(
        ms=s.age,
        stage=stage,
        turn=turn,
        count=count,
        cursor=[x, y],
        flags=s.memory(0x640D8, 32).hex(),
        actors=s.linear(actors, count * STRIDE).hex(),
        tiles=layer(0x69CB0, 11, 2),
        detail=layer(0x60148, 16, 1),
    )


def capture(
    g,
    name,
    fixture,
    route,
    *,
    menu="continue",
    require=(),
    source=None,
    previous_source=None,
    play=commands,
    field=False,
):
    """成功条件包括精确标题、原版存档解码、读档响应和指定的分支。不会把计划中的动作自动算作已到达。"""
    safe_folder(REFERENCE)
    if not name or any(c not in "abcdefghijklmnopqrstuvwxyz0123456789_-" for c in name):
        raise ValueError(name)
    raw = fixture if isinstance(fixture, bytes) else Path(fixture).read_bytes()
    plain = crypt(raw)
    if len(raw) != 0x59CB or sum(plain[:-4]) != int.from_bytes(plain[-4:], "little"):
        raise ValueError("invalid fixture")
    scenario = dict(
        game=g.name,
        name=name,
        exe=g.identity,
        media=g.hashes,
        config=g.config,
        emulator=fingerprint(BINARY),
        source=source or str(fixture),
        fixture_sha256=sha(raw),
        route=route,
        menu=menu,
        required=list(require),
        observer=fingerprint(Path(__file__).with_name("trace.inc")),
        protocol=1,
    )
    if field:
        scenario["field_snapshots"] = True

    def folder(plan):
        key = sha(json.dumps(plan, sort_keys=True).encode())[:16]
        return REFERENCE / f"{g.name}-{name}-{key}"

    path = folder(scenario)
    if previous_source and not path.exists():
        previous = dict(scenario, source=previous_source)
        earlier = folder(previous)
        if earlier.exists():
            path, scenario = earlier, previous
    if path.exists():
        if path.is_symlink() or path.resolve() != path:
            raise ValueError(f"redirected evidence {path}")
        old = json.loads((path / "report.json").read_bytes())
        if (
            old.get("complete")
            and old["scenario"] == json.loads(json.dumps(scenario))
            and all(fingerprint(path / file) == h for file, h in old["files"].items())
        ):
            print("reuse", path.name, flush=True)
            return path
        raise ValueError(f"incomplete prior capture {path}")
    path.mkdir()
    frames = []
    result = dict(scenario=scenario, complete=False, frames=frames)
    (path / "fixture.sav").write_bytes(raw)
    s = None
    try:
        s = g.start(raw)
        result.update(mapping=s.mapping, actions=s.actions, pid=s.proc.pid)
        frames.append(checkpoint(s, path, "title", title(s)))
        select = TITLE_HASHES["fd2" if g.name == "fd2" else "with-save"]
        pos = {"load": 1, "new": 0, "continue": 2}[menu]
        for keypress in ["up"] if g.name == "fd2" and pos == 2 else ["down"] * pos:
            s.key(keypress)
        if sha(picture(s.frame()).convert("RGBA").tobytes()) != select[pos]:
            raise ValueError("title selection did not respond")
        s.key("enter")
        s.step((3800 if g.name == "fd2" else 7250) if menu == "continue" else 3500)
        if menu == "continue":
            result["loaded"] = active(s, plain)
        if field:
            result["field"] = [field_state(s)]
        frames.append(checkpoint(s, path, "ready"))

        def observe(i):
            if field:
                current = field_state(s)
                if any(current[k] != result["field"][-1][k] for k in current if k != "ms"):
                    result["field"].append(current)
            if (
                name.startswith("idle-")
                or s.n - frames[-1]["unique"] >= 140
                or i in (0, 1, 2, 3, 4, 5)
                or i % 10 == 0
            ):
                try:
                    frames.append(checkpoint(s, path, f"step{i:04d}"))
                except ValueError:
                    pass  # 转场黑屏不是可用的画面证据。

        play(s, route, observe)
        if field:
            result["field"].append(field_state(s))
        for _ in range(15):
            try:
                frames.append(checkpoint(s, path, "end"))
                break
            except ValueError:
                s.step(400)
        else:
            raise ValueError("no visible end frame")
        result["trace"] = export(s, path)
        for addr in require:
            if addr not in s.collect():
                raise ValueError(f"required original code not reached: {addr:#x}")
        if s.n <= frames[1]["unique"] or len({f["vga"] for f in frames[1:]}) < 2:
            raise ValueError("no observed game response")
        s.close()
        result["stopped"] = s.proc.returncode
        saved = g.directory / g.save
        if saved.exists() and fingerprint(saved) != sha(raw):
            decode_save(saved)
            shutil.copyfile(saved, path / "result.sav")
        result["complete"] = True
    except Exception as exc:
        result["error"] = repr(exc)
        raise
    finally:
        if s is not None:
            result["seconds"] = round(time.monotonic() - s.started, 3)
            if g.play is s:
                try:
                    s.close()
                except RuntimeError as exc:
                    result["shutdown_error"] = str(exc)
                    result["complete"] = False
            result["exit_code"] = s.proc.returncode
            shutil.copyfile(s.log, path / "guest.log")
        result["files"] = {f.name: fingerprint(f) for f in path.iterdir() if f.is_file()}
        store(path / "report.json", result)
    print("ok", path.name, s.n, s.age, frames[-1]["state"][:5], result["seconds"], flush=True)
    return path
