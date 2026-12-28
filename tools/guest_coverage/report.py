"""在另一进程从原 EXE、逐例凭据及压缩取指表重新计算去重后的机器码覆盖。"""

import argparse
from functools import lru_cache
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import iter_unpack, unpack_from
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/platform")]
from fd2_save_checks import META, decode_save
from fdps.check_le import read_model, relocate
from original_coverage import TABLES, footprints
from original_trace import digest, original
from title_replay import TITLE_HASHES

BASE = 0x10000
ART = ROOT / "build/test-artifacts"
WORK = ART / "runs/original-pc"
REFERENCES = ART / "dosbox-reference/guest-pc"
# 第一段连续运行库函数的起点。仅用于定位缺口，不能据此认定后面的所有字节都是库或死代码。
# FD2 watcom_stack_check -> malloc；FDPS abs -> j___delay -> malloc。
LIBRARY_START = {"fd2": 0x3702F, "fdps": 0x3D364}


def checksum(data):
    return sha256(data).hexdigest()


def check(ok, message):
    if not ok:
        raise ValueError(message)


def read(path):
    return json.loads(path.read_bytes())


def local(path):
    if os.name == "nt" and path.startswith("/mnt/"):
        return Path(path[5] + ":" + path[6:])
    return Path(path)


@lru_cache(maxsize=None)
def asset(path):
    return digest(path)


def bits(pcs, size):
    # 位图保留指令起点，字节覆盖另作并集。共享尾部和重叠解码均不会重复记字节。
    data = bytearray((size + 7) // 8)
    for address in pcs:
        offset = address - BASE
        data[offset // 8] |= 1 << (offset % 8)
    return int.from_bytes(data, "little")


def compact(groups):
    """贪心选择能重现本批全部取指地址的路线，再删去组合后冗余的路线。"""
    remaining = 0
    for mask in groups.values():
        remaining |= mask
    chosen = []
    while remaining:
        key = max(groups, key=lambda k: (remaining & groups[k]).bit_count())
        remaining &= ~groups[key]
        chosen.append(key)
    for key in reversed(chosen[:]):
        unique = groups[key]
        for other in chosen:
            if other != key:
                unique &= ~groups[other]
        if not unique:
            chosen.remove(key)
    return chosen


def partition(instructions, hits, boundary):
    result = {}
    for name, part in (
        ("before_runtime", {pc for pc in instructions if pc < boundary}),
        ("from_runtime", {pc for pc in instructions if pc >= boundary}),
    ):
        observed = part & hits
        covered = sum(instructions[x] for x in observed)
        total = sum(instructions[x] for x in part)
        check(total > 0, "empty IDA partition")
        result[name] = dict(
            hit=len(observed),
            total=len(part),
            bytes_hit=covered,
            bytes_total=total,
            percent=round(100 * len(observed) / len(part), 3),
            byte_percent=round(100 * covered / total, 3),
        )
    return result


def waiting_for_disc(folder, record):
    # 实录中「请放入 Disk 1」提示框的内区，剔除背景和闪烁箭头。
    from PIL import Image

    if "FDPS2.cue" not in record["scenario"]["media"] or record["scenario"]["menu"] != "continue":
        return False
    if record["loaded"]["state"][0] >= 18:
        return False
    for frame in record["frames"][1:]:
        if record["scenario"].get("swap_disc") and frame["name"] in ("ready", "step0000", "step0001"):
            continue  # 已另核对换盘和确认文字，只允许交还战场之前出现。
        with Image.open(folder / frame["file"]) as png:
            crop = png.convert("RGB").crop((48, 129, 268, 183))
            if checksum(crop.tobytes()) == "f06630154d4aae20a3636aa48419236c8d3a5f7cce3e643dc0df5b80eaaef0bc":
                return True
    return False


def verify_disc_response(route, rows):
    from guest_coverage.recover import pulses

    keys = [pulses(t)[0][0] for t in route]
    check(keys[:4] == ["none", "enter", "none", "right"] and
          [key for key in keys[4:] if key != "none"] == ["left"], "wrong disc acknowledgement or inputs")
    check([s["step"] for s in rows] == [-1, 3, keys.index("left")], "wrong disc sample steps")
    start, moved, back = [s["data"] for s in rows]
    x, y = start["cursor"]
    check(moved == dict(start, cursor=[x + 24, y]) and back == start, "no field response after swap")


def verify_disc_swap(folder, record, hits):
    """原版先询问盘号，收到确认后显示等待文字，再次读盘并交还战场。"""
    from PIL import Image

    cfg = record["scenario"]
    if not cfg.get("swap_disc"):
        check("disc_change" not in record, "unexpected disc change")
        return
    frames = {f["name"]: f for f in record["frames"]}
    target = 1 + int(record["loaded"]["state"][0] >= 18)
    empty = "empty_disc_sha256" in cfg
    check(cfg["game"] == "fdps" and cfg["menu"] == "continue" and cfg.get("sample") == "chest" and
          record.get("disc_change") == dict(before=0 if empty else 3 - target, after=target, ms=frames["step0000"]["ms"]) and
          (folder / "guest.log").read_bytes().count(b"Drive I: disk 2 of 2 now active") == 1,
          "missing DOSBox disc switch")
    expected = {
        1: ("e70c61beb60e62c7a3322a5e382ddf0af87e3fb03cd25ced6f36b30fa392ee01",
            "adb4d584f06d2ee86178d2dd8bdc60f0d9a942d85ba302772b2b1fbf13a2bbf7"),
        2: ("b16eca5326139ad27e529f6a439089079ecaf50c88eee4294f1130aea248c1d5",
            "f9aa77bc206b1b26586e24fb2eb62b0d9ecd1f7e02e1b801c8a6a9546f019f0d"),
    }[target]
    for key, wanted in zip(("step0000", "step0001", "step0002", "end"), (*expected, None, None)):
        with Image.open(folder / frames[key]["file"]) as image:
            digest = checksum(image.convert("RGB").crop((12, 124, 308, 190)).tobytes())
        check(digest == wanted if wanted else digest not in expected, "wrong disc prompt or acknowledgement")
    request, other = (0x30dfd, 0x30d71) if target == 1 else (0x30d71, 0x30dfd)
    check({request, 0x30e6c, 0x30e75} <= hits and other not in hits, "disc check did not complete")
    if empty:
        check(target == 1 and {0x30d5d, 0x30de9, 0x54e0a, 0x54e2e} <= hits, "missing empty drive path")
    else:
        check(hits.isdisjoint({0x30d5d, 0x30de9}), "game disc unreadable")
    verify_disc_response(cfg["route"], record["samples"])


def battle_rolls(record):
    """由原版的时钟、种子和断点还原非中断调用，返回每次取数时的累计时钟及取数后种子。"""
    def advance(state):
        return (state * 1103515245 + 12345) & 0xffffffff

    ready = record["frames"][1]["ms"]
    actions = [a for a in record["actions"] if a[0] >= ready]
    clock = record.get("clock", [])
    check(len(clock) == len(actions) + 1 and clock[0][0] == ready, "missing battle clock")
    _, tick, seed = clock[0]
    check(0 <= tick <= ready, "invalid first battle tick")
    initial = 1
    for _ in range(tick):
        initial = advance(initial)
    check(initial == seed, "wrong random state at load")
    rolls = []
    pending = False
    for action, (ms, current, after) in zip(actions, clock[1:]):
        trigger = action[4]
        check(ms == action[3] and current - tick in (0, 1), "missed battle tick")
        # DOSBox 在毫秒边界暂停，可能已经进入中断但还没写回 rand 的新种子。
        if pending:
            seed = advance(seed)
            pending = False
        if trigger == 0x307a1:
            check(current == tick + 1, "missing clock update")
            pending = seed == after
            if not pending:
                seed = advance(seed)
        elif current != tick:
            # 同毫秒先遇到游戏取数再遇到中断时，只接受能唯一判定顺序的两次取数。
            check(trigger == 0x42cf8 and advance(advance(seed)) == after, "ambiguous interrupt order")
            rolls.append((tick, advance(seed)))
            seed = after
        tick = current
        check(trigger or seed == after, "random change without trigger")
        for _ in range(128):
            if seed == after:
                break
            seed = advance(seed)
            rolls.append((tick, seed))
        check(seed == after, "invalid battle random stream")
    check(not pending and rolls, "incomplete battle random stream")
    return rolls


def verify_growth_rng(rows, calls):
    """从原始初值重放 field_rng_next @0x4ebe3，按实际取指次数核对升级途中的 WORD。"""
    check(rows and 0 < calls < 65536, "missing growth random calls")
    state = 0
    for row in rows:
        while state != row["data"]["rng"]:
            check(calls > 0, "growth random stream mismatch")
            value = (state + 0x9014) & 65535
            state = ((value << 3) | (value >> 13)) & 65535
            calls -= 1
    check(calls == 0, "extra growth random calls")


def verify_intro(record):
    """FD2 不跳片头的完整时序，只有入口、每次 500 ms 的空等和标题稳定期。"""
    intro = record.get("intro", [])
    title, ready = record["frames"][:2]
    entry, *actions = record["actions"]
    check(entry[1] == "none" and entry[4] and title["name"] == "title" and ready["name"] == "ready",
          "wrong intro entry")
    steps = [a for a in actions if a[0] < ready["ms"]]
    check(steps and steps[-1][:5] == [title["ms"], "none", 250, ready["ms"], 0]
          and title["ms"] + 250 == ready["ms"], "wrong intro handoff")
    steps.pop()
    check(0 < len(intro) < len(steps) <= 360 and title["ms"] == steps[-1][3] and
          all(a[3] == b[0] for a, b in zip([entry] + steps, steps)) and
          all(key == "none" and ms == end - start == 500 and not trigger
              for start, key, ms, end, trigger, _ in steps), "interrupted intro")
    previous = -1
    for row in intro:
        index = int(row["name"].removeprefix("intro"))
        check(previous < index < len(steps) - 1 and row["name"] == f"intro{index:04d}"
              and row["file"] == row["name"] + ".png" and row["ms"] == steps[index][3],
              "wrong intro checkpoint")
        previous = index


def verify_first_battle(record):
    from guest_coverage.recover import FIRST_BATTLE

    cfg = record["scenario"]
    title, field = record["frames"][:2]
    fd2 = cfg["game"] == "fd2"
    expected = [0, 1, 12, 7, 14] if fd2 else [0, 1, 23, 384, 384]
    sample = None if cfg.get("menu") == "first-manual" else ("actors" if fd2 else "chest")
    check(cfg.get("sample") == sample and "loaded" not in record and
          field["state"][:5] == expected and field["state"] == record["first_field"]["state"],
          "wrong first battle")
    rows = [a for a in record["actions"] if title["ms"] <= a[0] < field["ms"]]
    stop, delay = FIRST_BATTLE[cfg["game"]]
    check(5 <= len(rows) <= 1904 and [a[1:3] for a in rows[:3]] ==
          [["enter", 65], ["none", 150], ["none", 3500]] and
          all(a[1:3] == (["none", 460] if i % 2 else ["enter", 80]) for i, a in enumerate(rows[3:-1])) and
          all(not a[4] for a in rows[:-2]) and rows[-2][4] == stop and
          rows[-1][1:5] == ["none", delay, field["ms"], 0], "unexpected opening timeline")


def verify_observations(record):
    """把入口断点、采样和画面时间对回实际发键，拒收空记录和提前结束的路线。"""
    from guest_coverage.recover import pulses

    cfg = record["scenario"]
    if cfg.get("menu") == "hold-escape":
        entry, held, released = record["actions"][:3]
        check(cfg["game"] == "fdps" and cfg.get("exit") and held[:5] ==
              [entry[3], "esc", 1500, entry[3] + 1500, 0] and
              released[:5] == [held[3], "none", 4000, held[3] + 4000, 0], "wrong opening key hold")
    manual = cfg.get("menu") == "first-manual"
    if cfg.get("menu") == "first-save" or manual:
        verify_first_battle(record)
    if cfg.get("menu") == "intro":
        check(cfg["game"] == "fd2" and cfg.get("name") == "idle-title-intro", "wrong intro scenario")
        verify_intro(record)
    else:
        check("intro" not in record, "unexpected intro checkpoints")
    stop = cfg.get("stop")
    if not (stop or cfg.get("sample") or cfg.get("exit") or cfg.get("menu") == "intro" or manual):
        return
    ready = record["frames"][1]["ms"]
    if manual:
        from guest_coverage.first_manual import verify
        ready = verify(record)
    if cfg.get("first_input"):
        check(cfg["game"] == "fdps" and cfg["menu"] == "continue" and cfg.get("sample") == "chest" and
              [a[1:5] for a in record["actions"] if a[4] == 0x2bae0] == [["none", 7250, ready, 0x2bae0]],
              "wrong first field input")
    battle = cfg.get("sample") in ("battle", "awards")
    if battle:
        check(cfg["game"] == "fdps" and not stop and cfg.get("random_watch") == [0x307a1, 0x42cf8],
              "missing battle breakpoints")
    steps = {-1: ready}
    actions = iter(a for a in record["actions"] if a[0] >= ready)
    stopped_at = None
    for index, token in enumerate(cfg["route"]):
        for key, ms in pulses(token):
            action = next(actions, None)
            check(action and action[1:3] == [key, ms], "incorrect recorded input")
            if battle:
                until = action[0] + ms
                while action[4]:
                    check(action[4] in cfg["random_watch"], "unexpected random breakpoint")
                    if action[3] == until:
                        break
                    ms = until - action[3]
                    action = next(actions, None)
                    check(action and action[1:3] == [key, ms], "incorrect resumed input")
                check(action[3] == until, "truncated battle input")
                continue
            if action[4]:
                check(stop and action[4] == int(stop[0], 16), "unexpected stop address")
                stopped_at = action[3]
                action = next(actions, None)
                check(action and action[:5] == [stopped_at, "none", stop[1], stopped_at + stop[1], 0],
                      "missing wait after stop")
                break
        steps[index] = action[3]
        if stopped_at is not None:
            break
    check((stopped_at is not None) == bool(stop), "missing observed stop")
    tail = list(actions)
    check(len(tail) < 15 and all(a[1:3] == ["none", 400] and not a[4] for a in tail), "unexpected extra keys")
    tails = {}
    for frame in record["frames"]:
        if frame["name"].startswith("step"):
            check(steps.get(int(frame["name"][4:])) == frame["ms"], "frame at wrong step")
            tails[frame["ms"]] = frame.get("tail", [])
    if cfg.get("exit") and stop:
        # 片尾返回主循环后自动结束。只核对返回前的画面，不在 DOS 提示符上继续投键。
        last_frame = record["frames"][-1]
        check(cfg["game"] == "fdps" and stop[0] == "0x3b981" and not tail and
              not cfg.get("sample") and not cfg.get("field_snapshots") and
              last_frame["name"].startswith("step") and last_frame["name"][4:].isdigit() and
              last_frame["name"] == f"step{int(last_frame['name'][4:]):04d}" and
              last_frame["file"] == last_frame["name"] + ".png" and last_frame["state"][0] == 26 and
              ready < last_frame["ms"] < stopped_at, "missing last visible ending frame or DOS return")
    elif cfg.get("exit"):
        check(not stop and not tail and not cfg.get("sample") and not cfg.get("field_snapshots")
              and record["frames"][-1]["ms"] == steps[len(cfg["route"]) - 2]
              and pulses(cfg["route"][-1])[0][0] == "enter", "missing pre-exit screen or confirmation")
    mode = cfg.get("sample")
    if not mode:
        return
    rows = record.get("samples", [])
    check(len(rows) > 1 and rows[0]["step"] == -1, "missing observations or unchanged state")
    previous, last = -2, None
    for row in rows:
        at, data = row["step"], row["data"]
        check(previous < at and steps.get(at) == row["ms"] and data != last, "invalid observation timeline")
        previous, last = at, data
        if mode == "options":
            check(len(data["values"]) == 4 and set(data["values"]) <= {0, 1}, "invalid options")
        elif mode in ("town", "promotion", "roster", "awards", "members"):
            minimum = 0 if cfg["menu"] == "load" and at == -1 else 1
            check(minimum <= data["count"] <= 32 and 0 <= data["gold"] <= 0xffffffff
                  and len(bytes.fromhex(data["roster"])) == 80 * data["count"], "invalid roster")
            if mode in ("town", "promotion"):
                # sub_25757 的片尾切到 30。只接受从 29 关胜利进入静止终帧的最后一份名册。
                final_cast = (mode == "town" and cfg.get("name") == "victory-credits-29" and
                              cfg["game"] == "fd2" and stop == ["0x25975", 420] and at >= 0 and row is rows[-1] and
                              rows[0]["data"]["stage"] == 29 and record["frames"][-1]["state"][0] == 30)
                check(len(data["options"]) == 4 and set(data["options"]) <= {0, 1} and
                      (0 <= data["stage"] < 30 or (final_cast and data["stage"] == 30)),
                      "invalid town snapshot")
            if mode == "members":
                check(cfg["game"] == "fdps" and cfg["menu"] == "load" and
                      (0 <= data["member"] < data["count"] if data["count"] else data["member"] is None),
                      "invalid village selection")
        elif mode in ("actors", "chest", "battle", "loot", "growth"):
            raw = bytes.fromhex(data["actors"])
            check(0 < data["count"] <= 96 and len(raw) == 80 * data["count"] and len(data["cursor"]) == 2,
                  "invalid actor snapshot")
            entry = "first_field" if cfg.get("menu") == "first-save" else "loaded"
            if at == -1:
                check(checksum(raw) == record[entry]["actor_sha256"], "wrong starting actors")
            elif mode == "battle" and not any(raw[:80]):
                # sub_2DF90 @0x2dffc 清空旧表，直至 0x2e021 才公布副本地址。
                # 首槽突变为全零且取指停在 __STOSB / __STOSD 中时，不能把半张表当作伤亡。
                tail = tails.get(row["ms"])
                clearing = tail and (0x4c380 <= tail[-1] < 0x4c3b1 or 0x4c3b7 <= tail[-1] < 0x4c423)
                check(not clearing or not any(bytes.fromhex(rows[0]["data"]["actors"])[:80]),
                      "actor table sampled during relocation")
            if mode == "loot":
                check(cfg["game"] == "fd2" and len(bytes.fromhex(data["flags"])) == 32 and
                      all(0 <= data[k] <= 0xffffffff for k in ("gold", "message")), "invalid loot snapshot")
            if mode == "growth":
                check(cfg["game"] == "fd2" and 0 <= data["rng"] <= 65535, "invalid growth snapshot")
            if mode in ("chest", "battle"):
                check(len(bytes.fromhex(data["rewards"])) == 48 and len(bytes.fromhex(data["flags"])) == 32
                      and 0 <= data["gold"] <= 0xffffffff and data["stage"] == record[entry]["state"][0],
                      "invalid field snapshot")
        elif mode == "demo":
            check(0 <= data["count"] <= 96 and 0 <= data["members"] <= 32, "invalid demo count")
            if data["active"] and data["count"] == 80:
                check(data["stage"] == 25 and data["members"] == 12 and len(data["cursor"]) == 2
                      and len(bytes.fromhex(data["actors"])) == 80 * 80, "invalid demo actors")
        else:
            raise ValueError(f"unknown observation {mode}")


def verify_dos_profile(case, config, gus=""):
    from guest_coverage.recover import diagnostic_config, dos_settings

    ail, no87, tz = (case.get(k, False) for k in ("ail_log", "no87", "tz_rules"))
    calendar = case.get("guest_time")
    bonus = case.get("bonus", False)
    hardware, clock = diagnostic_config(case.get("sound_card"), calendar, ail, bonus, tz)
    lines = config.splitlines()
    check([s for s in lines if s.lower().startswith("set ")] == dos_settings(ail, no87, tz, calendar),
          "different DOS environment")
    check(config.lower().count("[sblaster]") == int(bool(hardware)) and
          config.lower().count("[gus]") == int(bool(gus)) and
          "joysticktype=none\n" + hardware + gus + "[autoexec]\n" in config, "different sound card settings")
    check(lines.count("DAY.COM") == int(bonus or bool(clock)), "different DOS calendar")
    if clock:
        check(f"\nrem {clock.hex()}\nDAY.COM\n" in config, "different DOS clock setup")


def verify_capture_files(folder, record):
    """录制复用和独立审计共用文件检查。仅核对清单中残留的文件会漏掉整项缺失。"""
    cfg = record["scenario"]
    check(
        record["complete"] is True
        and record["stopped"] == 0
        and record.get("exit_code", 0) == 0
        and record["pid"] > 0,
        "incomplete guest",
    )
    files = record["files"]
    frames = record["frames"]
    check(len(frames) >= 3, "incomplete checkpoints")
    returned = cfg.get("exit", False)
    final_name = f"step{len(cfg['route']) - 2:04d}" if returned else "end"
    if returned and cfg.get("stop"):
        final_name = frames[-1]["name"]
    fresh = cfg["menu"] in ("first-save", "first-manual")
    check(
        {"result.sav" if fresh else "fixture.sav", "pc.z", "guest.log", "title.png", "ready.png",
         final_name + ".png"} <= files.keys(),
        "incomplete evidence",
    )
    for file, h in files.items():
        p = folder / file
        check(p.name == file and p.resolve() == p and p.parent == folder and p.is_file() and digest(p) == h,
              f"bad capture file {file}")
    if "result.sav" in files:
        decode_save(folder / "result.sav")
    if "set AIL_DEBUG=AIL.LOG\n" in cfg["config"]:
        check("ail.log" in files and b"AIL_startup()" in (folder / "ail.log").read_bytes(),
              "missing original AIL log")
    if returned:
        check("returned.txt" in files and (folder / "returned.txt").read_bytes() == b"returned\r\n"
              and cfg["config"].endswith(f"{cfg['game'].upper()}.EXE\necho returned>FDEXIT.OK\n")
              and "result.sav" not in files, "missing or invalid DOS return")
    check(
        [frames[0]["name"], frames[1]["name"], frames[-1]["name"]] == ["title", "ready", final_name]
        and len({f["vga"] for f in frames[1:]}) > 1
        and frames[1]["unique"] < frames[-1]["unique"],
        "unconfirmed response",
    )
    check(files["pc.z"] == record["trace"]["sha256"], "incorrect PC file")
    if not fresh:
        check(files["fixture.sav"] == cfg["fixture_sha256"], "wrong fixture")
    for frame in [*record.get("intro", []), *frames]:
        check(frame["file"] == frame["name"] + ".png" and frame["file"] in files
              and files[frame["file"]] == frame["sha256"],
              "missing or mismatched frame")


class Audit:
    def __init__(self, name, home, binary):
        import capstone

        self.name, self.home = name, home.resolve()
        exe = home / (name.upper() + ".EXE")
        self.image, self.identity = original(name, exe)
        self.le, self.objects, _, self.raw, self.fix = read_model(exe.read_bytes())
        self.size = self.identity["size"]
        self.binary = digest(binary)
        self.observer = digest(Path(__file__).with_name("trace.inc"))
        self.engine = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.lengths = {}
        self.unwritten = {}
        if name == "fd2":
            self.required = read(ROOT / "docs/formats/original-reference.json")["files"]
        else:
            self.discs = read(ROOT / "docs/fdps/reference-identity.json")
            self.required = self.discs["installation"]

    def instruction(self, pc, size):
        if pc not in self.lengths:
            check(
                BASE <= pc < pc + size <= BASE + self.size and 1 <= size <= 15, f"invalid instruction {pc:#x}"
            )
            item = next(self.engine.disasm_lite(self.image[pc : pc + 15], pc, 1), None)
            check(item and item[1] == size, f"decode mismatch at {pc:#x}")
            self.lengths[pc] = size
        check(size == self.lengths[pc], f"conflicting sizes at {pc:#x}")

    @lru_cache(maxsize=None)
    def runtime(self, bases, cs, ds):
        check(len(bases) == 3 and cs and ds, "missing runtime mapping")
        spans = sorted((p, p + o.vsize) for p, o in zip(bases, self.objects, strict=True))
        check(
            spans[0][0] >= BASE
            and spans[-1][1] <= 0x1000000
            and all(a[1] <= b[0] for a, b in zip(spans, spans[1:])),
            "invalid runtime bases",
        )
        code = relocate(self.raw, self.fix, dict(enumerate(bases, 1)), ds)
        return checksum(code[BASE : BASE + self.size])

    def sources(self, cfg, folder):
        binary, probe = self.binary, self.observer
        empty = "empty_disc_sha256" in cfg
        if empty:
            from guest_coverage.recover import empty_iso

            check(cfg.get("swap_disc") and checksum(empty_iso()) == cfg["empty_disc_sha256"],
                  "different empty disc")
        if cfg.get("swap_disc"):
            from guest_coverage.instrument import observer

            check(self.name == "fdps", "unsupported disc change")
            binary = digest(WORK / "sources/swap/dosbox-0.74-3/src/dosbox")
            probe = checksum(observer(True))
        check(
            cfg["exe"] == self.identity
            and cfg["game"] == self.name
            and cfg["emulator"] == binary
            and cfg["observer"] == probe,
            "different probe or game",
        )
        check(cfg["protocol"] == 1 and "core=normal\n" in cfg["config"], "unknown capture protocol")
        key = checksum(json.dumps(cfg, sort_keys=True).encode())[:16]
        check(folder.name == f"{self.name}-{cfg['name']}-{key}", "incorrect scenario identity")
        required = {k: v["sha256"] for k, v in self.required.items()}
        if self.name == "fdps":
            base_save = required.pop("FDE.SAV")
            if not (isinstance(cfg["source"], dict) and "recipe" in cfg["source"]):
                check(asset(self.home / "FDE.SAV") == base_save, "wrong base save")
            (disc,) = [i for i in ("1", "2") if f'FDPS{i}.cue" -t iso' in cfg["config"]]
            discs = [disc]
            if cfg.get("swap_disc"):
                if not empty:
                    discs.insert(0, str(3 - int(disc)))
                mount, = [s for s in cfg["config"].splitlines() if s.startswith("imgmount I ")]
                names = mount.split('"')[1::2]
                if empty:
                    check(names.pop(0) == "empty.iso", "incorrect empty disc path")
                check([p.rsplit("/", 1)[-1] for p in names] == [f"FDPS{d}.cue" for d in discs],
                      "incorrect disc order")
            for number in discs:
                for ext in ("cue", "bin"):
                    required[f"FDPS{number}.{ext}"] = self.discs["disc"][number][ext]["sha256"]
        drivers, gus = {}, ""
        profile = cfg.get("miles")
        if profile is not None:
            from guest_coverage import miles

            check(isinstance(profile, dict) and isinstance(cfg["source"], dict) and "recipe" in cfg["source"]
                  and profile.get("profile"), "unidentified Miles setup")
            overrides, drivers, gus = miles.settings(self.name, self.home, profile["profile"],
                                                     "set AIL_DEBUG=AIL.LOG" in cfg["config"].splitlines(),
                                                     cfg.get("fd2_mdi", False))
            check(profile["ini"] == miles.ini_hashes(overrides), "different Miles startup files")
            required.update({name: asset(path) for name, path in drivers.items()})
        if "fd2_mdi" in cfg:
            from guest_coverage.recover import mdi_assets

            check(cfg["fd2_mdi"] is True and isinstance(cfg["source"], dict) and "recipe" in cfg["source"],
                  "unidentified MDI driver source")
            drivers = mdi_assets(self.name, self.home, "set AIL_DEBUG=AIL.LOG" in cfg["config"].splitlines(), True)
            required.update({name: asset(path) for name, path in drivers.items()})
        check(required.items() <= cfg["media"].items(), "reference files missing or changed")
        for name, h in cfg["media"].items():
            check(Path(name).name == name, "invalid media name")
            base = (
                self.home / "CD"
                if name.lower().endswith((".cue", ".bin")) and name.startswith("FDPS")
                else self.home
            )
            check(asset(drivers.get(name, base / name)) == h, f"wrong media {name}")
        fixture = folder / "fixture.sav"
        src = cfg["source"]
        if cfg["menu"] in ("first-save", "first-manual"):
            check(not fixture.exists() and isinstance(src, dict) and "recipe" in src
                  and checksum(b"") == cfg["fixture_sha256"], "unexpected initial save")
            plain = b""
        else:
            plain = decode_save(fixture)
        if isinstance(src, str):
            check(asset(local(src)) == cfg["fixture_sha256"], "archived fixture mismatch")
        elif "recipe" in src:
            from guest_coverage.recover import inputs, rebuild, recipe_sources, route

            case = inputs(self.name, self.home)[1][cfg["name"]]
            check(
                src in recipe_sources(self.name, cfg["name"], case),
                "different recovery recipe",
            )
            check(
                checksum(rebuild(self.name, self.home, cfg["name"])) == cfg["fixture_sha256"],
                "reconstructed fixture differs from the media",
            )
            check(case.get("miles") == (profile["profile"] if profile else None), "different Miles setup")
            verify_dos_profile(case, cfg["config"], gus)
            check(
                cfg["menu"] == case.get("menu", "continue")
                and cfg["route"] == route(case["keys"])
                and cfg["required"] == [int(pc, 16) for pc in case.get("require", [])]
                and cfg.get("field_snapshots", False) == case.get("field", False)
                and cfg.get("sample") == case.get("sample")
                and cfg.get("first_input", False) == case.get("first_input", False)
                and cfg.get("stop") == case.get("stop")
                and cfg.get("exit", False) == case.get("exit", False)
                and cfg.get("swap_disc", False) == case.get("swap_disc", False)
                and empty == case.get("empty_disc", False)
                and cfg.get("fd2_mdi", False) == case.get("fd2_mdi", False)
                and cfg.get("palette_cache", False) == case.get("palette_cache", False)
                and f"cycles=fixed {case['cycles']}\n" in cfg["config"]
                and (self.name != "fdps" or int(disc) == case["disc"]),
                "input recipe mismatch",
            )
        else:
            path = local(src["file"])
            check(asset(path) == src["sha256"], "save source mismatch")
            if "donor_sha256" in src:
                check(asset(self.home / "FD2.SAV") == src["donor_sha256"], "donor mismatch")
            patched = bytearray(decode_save(path))
            for i, a, b in src["edits"]:
                check(0 <= i < len(patched) - 4 and patched[i] == a and a != b, "invalid fixture edit")
                patched[i] = b
            check(patched[:-4] == plain[:-4], "unexplained changes to original save")
        return plain

    def verify_palette_restart(self, record, hits):
        from guest_coverage.recover import palette_files

        cfg = record["scenario"]
        setup = record.get("palette_setup")
        check(cfg.get("palette_cache") is True and isinstance(cfg["source"], dict) and
              "recipe" in cfg["source"] and setup and setup["hashes"] == palette_files(self.name, True)
              and setup["stopped"] == 0 and setup["pid"] > 0, "invalid palette cache setup")
        first = setup["mapping"]
        check(first["code_sha256"] == self.runtime(tuple(first["bases"]), first["cs"], first["ds"]),
              "palette generation LE program mismatch")
        check({0x2a0ba, 0x2a0e2, 0x2a11e} <= hits and hits.isdisjoint({0x29fe2, 0x2a01e, 0x2a068, 0x2a0a4}),
              "incorrect palette cache restart")

    def guest(self, folder):
        from PIL import Image
        from guest_coverage.recover import title_hashes

        record = read(folder / "report.json")
        cfg = record["scenario"]
        verify_capture_files(folder, record)
        plain = self.sources(cfg, folder)
        m = record["mapping"]
        check(m["code_sha256"] == self.runtime(tuple(m["bases"]), m["cs"], m["ds"]), "LE program mismatch")
        frames = record["frames"]
        returned = cfg.get("exit", False)
        fresh = cfg["menu"] in ("first-save", "first-manual")
        with Image.open(folder / "title.png") as png:
            check(
                png.size == (320, 200)
                and checksum(png.convert("RGBA").tobytes())
                == title_hashes(self.name, fresh, TITLE_HASHES)[0],
                "unexpected title",
            )
        if cfg["menu"] == "continue":
            state = record["loaded"]["state"]
            check(
                state[:3] == [plain[META + 2], plain[META], plain[META + 1]]
                and state == frames[1]["state"]
                and len(record["loaded"]["actor_sha256"]) == 64,
                "incorrect loaded units",
            )
        if cfg.get("field_snapshots"):
            initial, *_, final = record["field"]
            check(
                checksum(bytes.fromhex(initial["actors"])) == record["loaded"]["actor_sha256"]
                and final["ms"] == frames[-1]["ms"],
                "invalid field snapshots",
            )
            for snap in record["field"]:
                check(
                    len(bytes.fromhex(snap["actors"])) == 80 * snap["count"]
                    and len(bytes.fromhex(snap["flags"])) == 32,
                    "invalid field data",
                )
        actions = record["actions"]
        entry = self.le.entry_eip + BASE
        check(actions[0][3:5] == [m["entry_ms"], entry], "wrong Watcom entry")
        tick, previous = 1, 0
        samples = {}
        for start, key, ms, end, trigger, count in actions:
            check(
                tick == start
                and 0 < end - start <= ms
                and count >= previous
                and (trigger or end == start + ms),
                "invalid input timeline",
            )
            tick, previous = end, count
            samples[tick] = count
        for frame in [*record.get("intro", []), *frames]:
            check(
                frame["unique"] == samples[frame["ms"]],
                "missing frame or conflicting instruction counter",
            )
        verify_observations(record)
        trace = record["trace"]
        hits, total, last = set(), 0, 0
        random_counts = {}
        stream = zlib.decompress((folder / "pc.z").read_bytes())
        for pc, size, count in iter_unpack("<IBI", stream):
            check(pc > last and count > 0, "unsorted or empty hit")
            self.instruction(pc, size)
            hits.add(pc)
            if pc in ((0x4ebe3,) if self.name == "fd2" else (0x307a1, 0x42cf8)):
                random_counts[pc] = count
            last = pc
            total += count
        verify_disc_swap(folder, record, hits)
        if "palette_cache" in cfg or "palette_setup" in record:
            self.verify_palette_restart(record, hits)
        if cfg.get("sample") in ("battle", "awards"):
            rolls = battle_rolls(record)
            ticks = record["clock"][-1][1]
            check(random_counts == {0x307a1: ticks, 0x42cf8: ticks + len(rolls)}, "wrong rand hit counts")
        if cfg.get("sample") in ("growth", "promotion"):
            verify_growth_rng(record["samples"], random_counts.get(0x4ebe3, 0))
        check(
            total == trace["sampled"]
            and len(hits) == trace["unique"] == previous
            and set([entry, *cfg["required"]]) <= hits
            and (not returned or ({0x25e97, 0x25eb6, 0x16f0a} if self.name == "fd2" else
                                  {0x29440, 0x293ea, 0x293f3}) <= hits),
            "handler or PC trace mismatch",
        )
        return hits, dict(
            report_sha256=digest(folder / "report.json"),
            trace_sha256=trace["sha256"],
            instructions=len(hits),
            fetches=total,
            guest_ms=tick,
            fixture=cfg["fixture_sha256"],
            initial=frames[1]["state"][:3],
            final=frames[-1]["state"][:3],
        )

    def previous(self, directories):
        # 同一用例只用最后一次指定的实测，允许只重跑变更涉及的探针。
        selected = {}
        for directory in directories:
            by_game = read(directory / "summary.json")
            check(bool(by_game) and by_game.keys() <= {"fd2", "fdps"}, "invalid legacy input")
            if self.name not in by_game:
                continue
            summary = by_game[self.name]
            check(summary["identity"] == self.identity, "other guest executable")
            check(len(summary["cases"]) == summary["total"], "incomplete baseline")
            for name, rec in summary["cases"].items():
                check(Path(name).name == name and name.startswith(self.name + "-"), "invalid case")
                selected[name] = (directory / name, rec)
        hits, cases = set(), {}
        for name, (folder, rec) in selected.items():
            data = read(folder / "case.json")
            check(
                data["status"] == rec["status"] == "passed"
                and data["exit_code"] == 0
                and data["tracer_sha256"] == digest(ROOT / "tools/original_trace.py"),
                f"failed baseline {name}",
            )
            for path, key in (("trace.json", "trace_sha256"), ("output.log", "log_sha256")):
                check(digest(folder / path) == data[key] == rec[key], f"stale {path} in {name}")
            for filename, h in data["inputs"].items():
                p = ROOT / filename
                if p.name == "fd2_le_relocated_relbase.bin":
                    check(h == self.identity["image_sha256"], "different temporary image")
                else:
                    check(asset(p) == h, f"rerun {name}: changed input {filename}")
            trace = read(folder / "trace.json")
            check(trace.get("sources"), f"no source identities for {name}")
            for source, h in trace["sources"].items():
                check(asset(ROOT / source) == h, f"rerun {name}: changed source {source}")
            pcs, span = footprints(trace, self.identity)
            check(len(pcs) == rec["instructions"] and len(span) == rec["code_bytes"], "baseline mismatch")
            for pc, n in trace["instructions"]:
                self.instruction(pc, n)
            hits |= pcs
            cases[name] = data["trace_sha256"]
            if name in ("fdps-fallen", "fdps-media-fallen"):
                for line in (folder / "output.log").read_text(encoding="utf8").splitlines():
                    item = json.loads(line)
                    missing = item["rows"][-1].get("unwritten", {})
                    check(
                        all(offsets == list(range(40, 49)) for offsets in missing.values()),
                        "unknown unit layout",
                    )
                    self.unwritten[str(item["stage"])] = dict(offsets=missing, log_sha256=data["log_sha256"])
        return hits, cases

    def summary(self, pcs, instructions):
        covered = {i for pc in pcs for i in range(pc, pc + self.lengths[pc])}
        tables = {}
        for name, (va, n) in TABLES[self.name].items():
            targets = unpack_from(f"<{n}I", self.image, va)
            tables[name] = dict(
                slots=n,
                distinct=len(set(targets)),
                hit=len(set(targets) & pcs),
                missing=[i for i, pc in enumerate(targets) if pc not in pcs],
            )
        out = dict(
            instructions=len(pcs),
            code_bytes=len(covered),
            object_percent=round(100 * len(covered) / self.size, 3),
            missing_bytes_to_80=max(0, (4 * self.size + 4) // 5 - len(covered)),
            tables=tables,
        )
        if instructions:
            matched = instructions.keys() & pcs
            # IDA 会把 9B WAIT 与相邻的 FNxxx 合并成 Fxxx。两条取指均有证据才签收合并项。
            split = {pc for pc in matched if instructions[pc] != self.lengths[pc]}
            for pc in split:
                check(
                    self.image[pc] == 0x9B
                    and self.lengths[pc] == 1
                    and pc + 1 in pcs
                    and 0xD8 <= self.image[pc + 1] <= 0xDF
                    and self.lengths[pc + 1] + 1 == instructions[pc],
                    f"IDA length conflict at {pc:#x}",
                )
            out["ida"] = dict(
                hit=len(matched),
                total=len(instructions),
                percent=round(100 * len(matched) / len(instructions), 3),
                split_wait=len(split),
                outside=len(pcs - matched) - len(split),
                boundary=hex(LIBRARY_START[self.name]),
                **partition(instructions, matched, LIBRARY_START[self.name]),
            )
        return out

    def run(self, root, legacy, ida, output, *, base_only=False):
        from guest_coverage.recover import extensions

        cases, groups, rejected, all_pcs = {}, {}, {}, set()
        added = extensions(self.name) if base_only else {}
        for path in sorted(root.glob(self.name + "-*")):
            record = read(path / "report.json") if (path / "report.json").exists() else {}
            if record.get("scenario", {}).get("name") in added:
                continue
            if not record.get("complete"):
                rejected[path.name] = record.get("error", "incomplete")
                continue
            try:
                pcs, row = self.guest(path)
                if self.name == "fdps" and waiting_for_disc(path, record):
                    rejected[path.name] = "waiting for disc 1"
                    continue
            except Exception as e:
                raise ValueError(f"invalid evidence {path.name}: {e}") from e
            cases[path.name] = row
            groups[path.name] = bits(pcs, self.size)
            all_pcs |= pcs
        check(cases, "no guest evidence")
        previous, old = self.previous(legacy)
        static = {}
        if ida:
            db = ida / (self.name + "-code.json")
            check(
                db.with_suffix(".bin").read_bytes() == self.image[BASE : BASE + self.size],
                "different IDA code",
            )
            static = dict(read(db)["ins"])
        combined = previous | all_pcs
        for label, pcs in (("guest", all_pcs), ("merged", combined)):
            (output / f"{self.name}-{label}.tsv").write_text(
                "va\tsize\n" + "".join(f"0x{pc:x}\t{self.lengths[pc]}\n" for pc in sorted(pcs)),
                encoding="ascii",
            )
        if static:
            (output / f"{self.name}-missing.tsv").write_text(
                "va\tsize\n"
                + "".join(f"0x{pc:x}\t{static[pc]}\n" for pc in sorted(static.keys() - combined)),
                encoding="ascii",
            )
        return dict(
            identity=self.identity,
            guest=self.summary(all_pcs, static),
            legacy=self.summary(previous, static),
            merged=self.summary(combined, static),
            guest_only=len(all_pcs - previous),
            legacy_only=len(previous - all_pcs),
            compact=compact(groups),
            cases=cases,
            legacy_traces=old,
            unwritten=self.unwritten,
            excluded=rejected,
            guest_ms=sum(row["guest_ms"] for row in cases.values()),
            excluded_as_dead=0,
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, default=REFERENCES)
    parser.add_argument(
        "--complete",
        action="store_true",
        help="require the full media recipe set and all active dispatch tables",
    )
    parser.add_argument(
        "--legacy", type=Path, action="append", default=[], help="original_coverage.py output, oldest first"
    )
    parser.add_argument("--ida", type=Path, help="optional matching IDA exports")
    parser.add_argument("--fdps", type=Path, default=Path(os.getenv("FDPS_INSTALL", "/mnt/d/DOS/FDPS")))
    parser.add_argument("--binary", type=Path, default=WORK / "sources/dosbox-0.74-3/src/dosbox")
    args = parser.parse_args()
    check(
        WORK.resolve() == WORK
        and not WORK.is_relative_to(args.fdps.resolve())
        and not WORK.is_relative_to((ROOT / "original_game").resolve()),
        "unsafe output directory",
    )
    output = Path(tempfile.mkdtemp(dir=WORK, prefix="audit-"))
    summary = {}
    print(output, flush=True)
    for name, home in (("fd2", ROOT / "original_game"), ("fdps", args.fdps)):
        record = Audit(name, home, args.binary).run(args.reference.resolve(), args.legacy, args.ida, output)
        summary[name] = record
        if args.complete:
            from guest_coverage.recover import recipe_path

            required = read(recipe_path(name))["routes"]
            covered = {key[len(name) + 1 : -17] for key in record["cases"]}
            check(not required.keys() - covered, f"{name} incomplete: {sorted(required.keys() - covered)}")
            for key, table in record["guest"]["tables"].items():
                if key != "unused":
                    check(not table["missing"], f"{name} {key}: unobserved slots {table['missing']}")
        print(
            name,
            len(record["cases"]),
            len(record["compact"]),
            len(record["excluded"]),
            record["guest"]["object_percent"],
            record["merged"]["object_percent"],
            flush=True,
        )
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
