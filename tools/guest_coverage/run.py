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

from guest import ROOT, REFERENCE, model, fingerprint, picture, store, safe_folder
from instrument import observer
from fd2_save_checks import META, STRIDE, UNITS, crypt, decode_save
from recover import FIRST_BATTLE, palette_files, pulses, title_hashes

sys.path.insert(0, str(ROOT / "tests/platform"))
from title_replay import TITLE_HASHES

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


def title(s, fresh=False):
    target = title_hashes(s.game.name, fresh, TITLE_HASHES)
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


def uninterrupted_title(s, path, frames):
    """让 FD2 片头自然播完。直接读取显存，不投递跳过键。"""
    if s.game.name != "fd2":
        raise ValueError("wrong game for FD2 opening")
    for i in range(360):
        s.step(500)
        try:
            raw = s.frame()
        except ValueError:
            continue
        screen = picture(raw)
        if sha(screen.convert("RGBA").tobytes()) == TITLE_HASHES["fd2"][0]:
            return raw
        if screen.getbbox() and len(set(raw[:64000])) >= 3:
            frames.append(checkpoint(s, path, f"intro{i:04d}", raw))
    raise ValueError("missing menu after FD2 opening")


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
        for key, ms in pulses(token):
            s.step(ms, key)
        observe(i)


def until_pc(s, route, observe, address, wait):
    """抵达指定原版入口后停止发键，松开当前键，再推进到可见检查点。"""
    s.watch([address])
    for i, token in enumerate(route):
        for key, ms in pulses(token):
            hit = s.step(ms, key)
            if not hit:
                continue
            if hit != address:
                raise ValueError("unexpected guest trigger")
            s.watch([])
            s.step(wait)
            observe(i)
            return
        observe(i)
    raise ValueError(f"missed stop at {address:#x}")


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


def sample_state(s, mode):
    def read(va):
        return int.from_bytes(s.memory(va, 4), "little")

    if mode == "options" and s.game.name == "fd2":
        # field_options_menu_execute @0x1728c 的音量、音效、演出和镜头开关。
        return dict(values=[s.memory(va, 1)[0] for va in (0x51E61, 0x51E62, 0x53AF9, 0x51AAB)])
    if mode in ("actors", "loot", "growth") and s.game.name == "fd2":
        stage, turn, count, x, y, actors, _ = state(s)
        if not actors or not 0 < count <= 96:
            raise ValueError("no FD2 actors")
        sample = dict(stage=stage, turn=turn, count=count, cursor=[x, y],
                      actors=s.linear(actors, count * STRIDE).hex())
        if mode == "loot":
            # field_special_cell_execute @0x194e3 按最后一次消息数值结算，包括空箱。
            sample.update(gold=read(0x53BF3), message=read(0x53AE1), flags=s.linear(read(0x53AD5), 32).hex())
        if mode == "growth":
            # field_rng_next @0x4ebe3 共享的 WORD。对白眨眼和成长都推进同一个状态。
            sample["rng"] = int.from_bytes(s.memory(0x627B8, 2), "little")
        return sample
    if mode == "promotion" and s.game.name == "fd2":
        # 转职成长与对话眨眼共用 field_rng_next @0x4ebe3，确认时的状态也要对齐。
        return dict(sample_state(s, "town"), rng=int.from_bytes(s.memory(0x627B8, 2), "little"))
    if mode == "town" and s.game.name == "fd2":
        # 旅馆读档 @0x2986f 替换准备期名册，和战场活动表分开。
        count, address = read(0x53BFB), read(0x53BF7)
        if not 0 <= count <= 32 or (count and not address):
            raise ValueError("invalid FD2 town party")
        return dict(stage=read(0x53C03), count=count, gold=read(0x53BF3), selection=read(0x53C57),
                    roster=s.linear(address, count * STRIDE).hex() if count else "",
                    options=[s.memory(p, 1)[0] for p in (0x51AAB, 0x53AF9, 0x51E61, 0x51E62)])
    if mode == "demo" and s.game.name == "fdps":
        # sub_2AC10 的演示队伍仅在活动期间有效，不解引用返回标题后的旧指针。
        stamp = dict(stage=read(0x69CF4), count=read(0x60150), members=read(0x64114),
                     active=s.memory(0x60159, 1)[0] == 0)
        if stamp["active"] and stamp["stage"] == 25 and stamp["members"] == 12 and stamp["count"] == 80:
            stamp["actors"] = s.linear(read(0x69CD8), 80 * STRIDE).hex()
            stamp["cursor"] = [read(0x69CD4), read(0x69CCC)]
        return stamp
    if mode in ("roster", "awards", "members") and s.game.name == "fdps":
        # sub_23980 同步名册，sub_39E70 按名册扣除复活费用。
        count = read(0x64114)
        address = read(0x64108)
        if not 0 <= count <= 32 or (count and not address):
            raise ValueError("invalid party")
        data = dict(count=count, gold=read(0x643A4), roster=s.linear(address, count * STRIDE).hex() if count else "")
        if mode == "members":
            # sub_31BC0 @0x31d39 用 Tab 切换村庄中的队员。尚在读档页时没有队员可选。
            data["member"] = read(0x601A4) if count else None
        return data
    if mode in ("chest", "battle") and s.game.name == "fdps":
        # sub_184F0 的交换路径把原物品写回箱内，只检查箱标志会漏掉这次变更。
        data = field_state(s)
        data.pop("ms")
        data.update(gold=read(0x643A4), rewards=s.linear(read(0x6013C) + 83, 16 * 3).hex())
        return data
    raise ValueError(f"unknown observation {mode}")


def battle_clock(s):
    # sub_30790 的中断时钟与 Watcom rand @0x42cf8 读写的 DWORD。
    return [s.age, *(int.from_bytes(s.memory(va, 4), "little") for va in (0x69D64, 0x6039C))]


def battle_commands(s, route, observe, result):
    # 记录同一毫秒内第一处取数位置。时钟中断先经过 call @0x307a1，
    # 其余调用直接命中 rand。断点只切分等待，持续按键和松键时刻保持原样。
    s.watch(result["scenario"]["random_watch"])
    result["clock"] = [battle_clock(s)]
    for i, token in enumerate(route):
        for key, ms in pulses(token):
            until = s.age + ms
            while s.age < until:
                s.step(until - s.age, key)
                result["clock"].append(battle_clock(s))
        observe(i)
    s.watch([])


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
    sample=None,
    first_input=False,
    stop=None,
    palette_cache=False,
):
    """成功条件包括精确标题、原版存档解码、读档响应和指定的分支。不会把计划中的动作自动算作已到达。"""
    safe_folder(REFERENCE)
    if not name or any(c not in "abcdefghijklmnopqrstuvwxyz0123456789_-" for c in name):
        raise ValueError(name)
    raw = fixture if isinstance(fixture, bytes) else Path(fixture).read_bytes()
    manual = menu == "first-manual"
    fresh = menu == "first-save" or manual
    plain = b"" if fresh else crypt(raw)
    if fresh:
        expected = None if manual else ("actors" if g.name == "fd2" else "chest")
        if raw or not source or sample != expected or g.observe_exit:
            raise ValueError("invalid fresh start")
    elif len(raw) != 0x59CB or sum(plain[:-4]) != int.from_bytes(plain[-4:], "little"):
        raise ValueError("invalid fixture")
    scenario = dict(
        game=g.name,
        name=name,
        exe=g.identity,
        media=g.hashes,
        config=g.config,
        emulator=fingerprint(g.binary),
        source=source or str(fixture),
        fixture_sha256=sha(raw),
        route=route,
        menu=menu,
        required=list(require),
        observer=sha(observer(g.swap_disc)),
        protocol=1,
    )
    if field:
        scenario["field_snapshots"] = True
    if sample:
        scenario["sample"] = sample
    if first_input:
        if g.name != "fdps" or menu != "continue" or sample != "chest":
            raise ValueError("first field input needs FDPS continue")
        scenario["first_input"] = True
    if g.fd2_mdi:
        scenario["fd2_mdi"] = True
    if g.driver_profile:
        from miles import ini_hashes

        scenario["miles"] = dict(profile=g.driver_profile, ini=ini_hashes(g.driver_ini))
    if palette_files(g.name, palette_cache):
        scenario["palette_cache"] = True
    if g.swap_disc:
        if menu != "continue" or sample != "chest" or stop or not isinstance(route[0], int):
            raise ValueError("swap only after waiting for the initial field prompt")
        scenario["swap_disc"] = True
        if g.empty_disc:
            scenario["empty_disc_sha256"] = sha(g.empty_disc)
    if sample in ("battle", "awards"):
        scenario["random_watch"] = [0x307A1, 0x42CF8]
    if stop:
        scenario["stop"] = stop
    if g.observe_exit:
        if (stop and (g.name != "fdps" or stop[0] != "0x3b981")) or sample or field:
            raise ValueError("cannot read game memory after exit")
        scenario["exit"] = True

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
    if not fresh:
        (path / "fixture.sav").write_bytes(raw)
    s = None
    try:
        if palette_cache:
            # 第一次仅生成缓存，取指统计从第二个进程的 LE 入口开始。
            s = g.start(raw)
            title(s)
            hits = s.collect()
            writes = (0x29fe2, 0x2a01e, 0x2a068, 0x2a0a4)
            if 0x2a0ba in hits or any(hits.get(pc, (0,))[0] != 1 for pc in writes):
                raise ValueError("missing original palette generation")
            s.close()
            result["palette_setup"] = dict(mapping=s.mapping, pid=s.proc.pid, stopped=s.proc.returncode,
                                           hashes={n: fingerprint(g.directory / n) for n in palette_files(g.name, True)})
            s = None
        s = g.start(raw, palette_cache=palette_cache)
        result.update(mapping=s.mapping, actions=s.actions, pid=s.proc.pid)
        if menu == "hold-escape":
            if g.name != "fdps" or not g.observe_exit:
                raise ValueError("expected FDPS opening and exit")
            # 在原版 LE 入口开始按住 Esc。sub_30F40 在启动影片前清掉 DOS 预读的键。
            s.step(1500, "esc")
        screen = uninterrupted_title(s, path, result.setdefault("intro", [])) if menu == "intro" else title(s, fresh)
        frames.append(checkpoint(s, path, "title", screen))
        select = title_hashes(g.name, fresh, TITLE_HASHES)
        pos = 0 if fresh else {"load": 1, "new": 0, "continue": 2, "idle": 0, "intro": 0, "hold-escape": 0}[menu]
        for keypress in ["up"] if g.name == "fd2" and pos == 2 else ["down"] * pos:
            s.key(keypress)
        if sha(picture(s.frame()).convert("RGBA").tobytes()) != select[pos]:
            raise ValueError("title selection did not respond")
        if menu not in ("idle", "intro", "hold-escape"):
            s.key("enter")
            if first_input:
                # sub_2BAE0 入口。镜头仍在逐格移向存档中的光标。
                s.watch([0x2bae0])
                if s.step(7250) != 0x2bae0:
                    raise ValueError("missing first field input")
                s.watch([])
            else:
                s.step((3800 if g.name == "fd2" else 7250) if menu == "continue" else 3500)
        else:
            s.step(250)
        if menu == "continue":
            result["loaded"] = active(s, plain)
        if fresh:
            until_pc(s, ["enter"] * 950, lambda i: None, *FIRST_BATTLE[g.name])
            start = state(s)
            if (g.directory / g.save).exists() or start[:3] != [0, 1, 12 if g.name == "fd2" else 23]:
                raise ValueError("missing first turn or unexpected existing save")
            result["first_field"] = dict(state=start, actor_sha256=sha(s.linear(start[5], start[2] * STRIDE)))
        if field:
            result["field"] = [field_state(s)]
        frames.append(checkpoint(s, path, "ready"))
        if manual:
            from guest_coverage.first_manual import capture as first_manual
            first_manual(s, result, path)
        if sample:
            result["samples"] = [dict(ms=s.age, step=-1, data=sample_state(s, sample))]
        first_key = next((i for i, token in enumerate(route) if not isinstance(token, int)), len(route))

        def observe(i):
            if stop and g.observe_exit and (g.directory / "FDEXIT.OK").exists():
                return
            if first_input and i <= 1:
                result.setdefault("cameras", []).append([int.from_bytes(s.memory(p, 4), "little")
                                                        for p in (0x69ce4, 0x69ce0)])
            if fresh and (g.directory / g.save).exists() != (i == len(route) - 1):
                raise ValueError(f"incorrect first save boundary at {i}")
            if sample:
                data = sample_state(s, sample)
                if data != result["samples"][-1]["data"]:
                    result["samples"].append(dict(ms=s.age, step=i, data=data))
            if field:
                current = field_state(s)
                if any(current[k] != result["field"][-1][k] for k in current if k != "ms"):
                    result["field"].append(current)
            if (
                name.startswith("idle-") or name == "defeat-continue" or (g.observe_exit and not stop) or manual
                or sample in ("options", "demo", "actors", "chest", "town", "loot", "growth")
                or sample in ("awards", "promotion")
                # 首次移动前的状态栏会轮换显示。保留第一键之前每次空等的画面。
                or (sample == "battle" and i < first_key)
                # 拒绝行军后再次确认，问句会重现。只看取指和单位变化会漏掉这次交互。
                or (sample == "battle" and (not isinstance(route[i], int)
                    or result["samples"][-1]["step"] == i or i == len(route) - 1))
                or (sample in ("roster", "members") and menu == "load")
                or s.n - frames[-1]["unique"] >= 140
                or i in (0, 1, 2, 3, 4, 5)
                or i % 10 == 0
            ):
                try:
                    frames.append(checkpoint(s, path, f"step{i:04d}"))
                except ValueError:
                    pass  # 转场黑屏不是可用的画面证据。
            if g.swap_disc and i == 0:
                if frames[-1]["name"] != "step0000":
                    raise ValueError("missing pre-swap prompt")
                result["disc_change"] = dict(ms=s.swap_disc(), before=0 if g.empty_disc else 3 - g.disc, after=g.disc)

        if stop:
            until_pc(s, route, observe, int(stop[0], 16), stop[1])
        elif sample in ("battle", "awards"):
            battle_commands(s, route, observe, result)
        else:
            play(s, route, observe)
        if field:
            result["field"].append(field_state(s))
        if g.observe_exit:
            marker = g.directory / "FDEXIT.OK"
            if not marker.is_file() or marker.read_bytes().strip() != b"returned":
                raise ValueError("guest did not return to DOS")
            shutil.copyfile(marker, path / "returned.txt")
        else:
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
        if g.ail_log:
            log = g.directory / "AIL.LOG"
            if not log.is_file() or log.resolve() != log or b"AIL_startup()" not in log.read_bytes():
                raise ValueError("missing AIL startup record")
            shutil.copyfile(log, path / "ail.log")
        saved = g.directory / g.save
        if saved.exists() and fingerprint(saved) != sha(raw):
            decode_save(saved)
            shutil.copyfile(saved, path / "result.sav")
        if sample in ("battle", "awards"):
            # 取数顺序或单位表的提交边界不明时，留下原始证据，禁止把该输入标成成功并复用。
            from guest_coverage.report import battle_rolls, verify_observations
            verify_observations(result)
            battle_rolls(result)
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
