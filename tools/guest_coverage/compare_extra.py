"""只消费 gains 已核验且有新增取指的完整 DOSBox 记录。"""

import os
import re
import shutil
from struct import iter_unpack, pack_into, unpack_from
import subprocess
import zlib

from PIL import Image

from guest_coverage.report import battle_rolls, check, checksum, digest
from guest_coverage.recover import pulses
from fd2_save_checks import META, STRIDE, UNITS, ROSTER_SIZE, SLOT_BASE, SLOT_STRIDE, crypt, decode_save
from fdps.index_inputs import iter_resources
from replay import check_log, work_directory


def image(folder, record, label, mode="RGB"):
    frame, = (f for f in record["frames"] if f["name"] == label)
    with Image.open(folder / frame["file"]) as guest:
        check(guest.size == (320, 200), "incorrect VGA dimensions")
        return checksum(guest.convert(mode).tobytes())


def palette_frame(path, palette):
    frame = Image.frombytes("P", (320, 200), path.read_bytes())
    frame.putpalette(bytes((x << 2) | (x >> 4) for x in palette))
    return checksum(frame.convert("RGB").tobytes())


def uninterrupted_intro(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    keys = [pulses(t)[0][0].upper() for t in record["scenario"]["route"] if not isinstance(t, int)]
    check(keys == ["DOWN", "DOWN", "UP", "DOWN", "DOWN", "UP", "ESC", "SPACE"] and
          all(counts[pc] == 1 for pc in (0x1fb3e, 0x1fb61, 0x1fb84, 0x1fae2, 0x1fba9, 0x10010)),
          "incomplete intro or title selection")
    # 只采集 SDL 实际提交的画面。筛选用的 CRC 不参与最终相等判定。
    targets = []
    for row in record["intro"]:
        with Image.open(folder / row["file"]) as png:
            check(png.size == (320, 200), "wrong intro image size")
            targets.append(png.convert("RGBA").tobytes())
    (wd / "intro.txt").write_text("".join(f"{zlib.crc32(t):08x}\n" for t in targets), encoding="ascii")
    steps = [f"title/{position}={key}" for position, key in zip((0, 1, 2, 1, 2, 0, 2, 2), keys, strict=True)]
    check(record["frames"][-1]["state"][:5] == [0, 1, 12, 8, 15], "wrong active battle")
    steps += ["field/1/8/15/0=IDLE"] * 80 + ["field/1/8/15/0=END"]
    with Image.open(folder / "end.png") as png:
        wait = f"@{zlib.crc32(png.convert('RGBA').tobytes()):08x}"
    log = run("intro", *steps[:-1], steps[-1] + wait)
    check_log(log, steps, ["title items 3"])
    labels = ["ready"] + [f"step{i:04d}" for i in range(len(keys) - 1)]
    for i, label in enumerate(labels):
        check(digest(wd / f"{i:03d}.rgba") == image(folder, record, label, "RGBA"), f"title differs at {i}")
    matched, previous = {}, -1
    # 同一画面有时被原版连续保留几帧。每个 SDL 帧最多计一次，并保持双方的先后顺序。
    pairs = [tuple(map(int, pair)) for pair in re.findall(r"^intro (\d+) (\d+)$", log, re.M)]
    for index, frame in sorted(pairs):
        check((wd / f"intro-{index:03d}.rgba").read_bytes() == targets[index], "false intro frame match")
        if frame > previous:
            matched[record["intro"][index]["name"]] = frame
            previous = frame
    end = image(folder, record, "end", "RGBA")
    check(end in {digest(wd / f"{i:03d}.rgba") for i in range(len(labels), len(steps))}, "intro field differs")
    check(all(f"intro{i:04d}" in matched for i in (10, 20, 35, 52, 67, 75, 84, 93)), "missing intro images")
    return dict(matched=matched, sampled=len(targets), title=len(labels), end=end)


def options(run, folder, record, wd, save):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    turn, x, y = (record["loaded"]["state"][i] for i in (1, 3, 4))
    keys = {i: pulses(token)[0][0].upper() for i, token in enumerate(record["scenario"]["route"])
            if not isinstance(token, int)}
    steps, after = [], {}
    for pos, (index, key) in enumerate([*keys.items(), (-1, "END")]):
        mode = 0 if pos in (0, len(keys)) else 5
        prefix = f"field/{turn}/{x}/{y}/{mode}="
        steps.extend([prefix + "IDLE"] * 20 + [prefix + key])
        after[index] = len(steps)
    log = run("continue", *steps)
    check_log(log, steps, [])
    paths = sorted(wd.glob("*.rgba"))
    check(len(paths) == len(steps), "missing SDL frames")
    expected, frames = [], {}
    samples = record["samples"]
    for before, current in zip(samples, samples[1:]):
        old, new = (row["data"]["values"] for row in (before, current))
        changed, = [i for i in range(4) if old[i] != new[i]]
        expected.append((changed, new[changed]))
        at = current["step"]
        check(keys[at] == "ENTER", "options changed without confirmation")
        first = after[at]
        label = f"step{at:04d}"
        guest = image(folder, record, label, "RGBA")
        matches = [i for i in range(first, first + 21) if digest(paths[i]) == guest]
        check(matches, f"option frame mismatch at {label}")
        frames[label] = dict(sdl=matches[0], rgba=guest)
    actual = [(int(i), int(n)) for i, n in re.findall(r"field option: index=(\d+) value=(\d+)", log)]
    if record["scenario"]["name"] == "options-restore":
        check(expected == [(0, 0), (1, 0), (1, 1), (0, 1)] and samples[0]["data"] == samples[-1]["data"],
              "sound settings were not restored")
    else:
        check(len(expected) == 5, "missing option changes")
    check(expected == actual, "wrong options or event order")
    return dict(changes=expected, frames=frames)


def actor_rows(data):
    raw = bytes.fromhex(data["actors"])
    rows = []
    for i in range(data["count"]):
        b = raw[i * STRIDE:(i + 1) * STRIDE]
        rows.append([i, *b[:2], *b[5:9], int.from_bytes(b[64:66], "little"),
                     int.from_bytes(b[68:70], "little"), *b[10:26], *b[34:40], *b[55:64],
                     int.from_bytes(b[66:68], "little"), *unpack_from("<5H", b, 70)])
    return rows


def field_snapshots(log):
    snapshots = []
    for line in log.splitlines():
        if line.startswith("field snapshot "):
            snapshots.append([])
        elif line.startswith("field actor "):
            snapshots[-1].append(list(map(int, line.split()[2:])))
    return snapshots


def run_at_frames(run, folder, wd, steps, checkpoints):
    """在相应读键点等到指定的原版整帧，不允许用下一次操作的画面替代。"""
    commands = steps.copy()
    expected = {}
    for index, guest_step in checkpoints.items():
        block = [guest_step] if isinstance(guest_step, int) else guest_step
        group = replay_frame_group(folder, (f"step{i:04d}" for i in block), "RGBA")
        commands[index] += "@" + ",".join(f"{crc:08x}" for _, crc in group.values())
        expected[index] = group
    log = run("continue", *commands)
    for index, wanted in expected.items():
        check(digest(wd / f"{index:03d}.rgba") in wanted, f"different field frame {index}")
    return log


def items(run, folder, record, wd, save, counts):
    """从读档走到物品实际提交。菜单关闭或开始选格都不能替代结算。"""
    save.write_bytes((folder / "fixture.sav").read_bytes())
    route = record["scenario"]["route"]
    samples = {s["step"]: s["data"] for s in record["samples"]}
    cursor = samples[-1]["cursor"]
    steps, commits = [], []
    blocked = record["scenario"]["name"] == "items-teleport-blocked"
    blink = record["scenario"]["name"] == "items-late-blink"
    if blink:
        # 0x1ceb1 在单位步态 3 取第 2 帧。先在战场等待，再进入物品列表。
        steps += ["field/1/8/15/0=IDLE"] * 50
    teleport = record["scenario"]["name"] == "items-teleport" or blocked
    # 每次切换角色后，依次进入简表、单位菜单、物品菜单、列表和选格。
    inputs = [("Z", 0), ("ENTER", 0), ("ENTER", 1), ("ENTER", 3),
              ("ENTER", 10), ("UP", 11), ("ENTER", 11), ("ENTER", 12)]
    if blocked:
        inputs += [("LEFT", 15), ("ENTER", 15)]
        check(counts[0x11681] == counts[0x116c4] == 1 and not counts.get(0x116d6) and
              samples[9]["cursor"] == [7, 14] and 10 not in samples and samples[11]["cursor"] == [7, 13] and
              samples[11]["actors"] == samples[-1]["actors"] and actor_rows(samples[12])[1][1:3] == [7, 13],
              "occupied destination did not preserve the pending item")
    if teleport:
        inputs += [("UP", 15), ("ENTER", 15)]
    pos = 0
    for i, token in enumerate(route):
        if isinstance(token, int):
            continue
        key = pulses(token)[0][0].upper()
        expected, mode = inputs[pos]
        if key == "RIGHT" and mode == 3:
            pass  # 可普攻时先把选择移到右边的物品菜单。
        else:
            check(key == expected, f"unexpected item input {i}")
            pos = (pos + 1) % len(inputs)
        point = {1: "summary", 11: "list"}.get(mode, "field")
        prefix = f"{point}/1/{cursor[0]}/{cursor[1]}/{mode}="
        if key == "Z" and commits:
            steps += [prefix + "IDLE"] * 25
        if mode == 11:
            # 列表停留期间 0x16c57 的立绘眨眼与物品效果共用随机流。
            delay = sum(ms for _, ms in pulses(route[i - 1]))
            if key == "UP":
                # 首键的间隔还包含物品页展开。
                delay = max(0, delay - 1100)
            steps += [prefix + "IDLE"] * (delay // 16)
        steps.append(prefix + key)
        if i in samples:
            cursor = samples[i]["cursor"]
        if not pos:
            commit = i
            if blink:
                end = next((j for j in range(i + 1, len(route)) if not isinstance(route[j], int)), len(route))
                changes = [j for j in range(i, end) if j in samples]
                check(len(changes) == 1, "unconfirmed item response during animation")
                commit = changes[0]
            check(commit in samples, "no guest item response")
            commits.append((commit, len(steps)))
    check(not pos and len(commits) == counts[0x20c6f] > 0, "item dispatch count differs")
    prefix = f"field/1/{cursor[0]}/{cursor[1]}/0="
    steps += [prefix + "IDLE"] * 120 + [prefix + "END"]
    checked = {}
    if blocked:
        # 第 10 步在使用者所在格确认，仍应处于选落点状态。
        start = commits[0][1]
        checked = {start - 3: 9, start - 2: 10, start - 1: 11}
    if blink:
        check(counts[0x20f9b] == counts[0x1cd17] == 1 and counts[0x1ceb1] == 10 and
              [s for s, _ in commits] == [59, 229], "wrong hit animation phase")
        targets = {}
        with (wd / "turn.txt").open("w", encoding="ascii") as inputs:
            print(commits[0][1], 0, file=inputs)
            for j in range(8, 60):
                with Image.open(folder / f"step{j:04d}.png") as png:
                    targets[j] = png.convert("RGBA").tobytes()
                print(f"{zlib.crc32(targets[j]):08x}", file=inputs)
        log = run("field-turn", *steps)
    else:
        log = run_at_frames(run, folder, wd, steps, checked)
    check_log(log, steps, [])
    snapshots = field_snapshots(log)
    check(len(snapshots) == len(commits) + 1 and snapshots[0] == actor_rows(samples[-1]), "wrong item start")
    result = dict(uses=len(commits), actors=len(snapshots[0]), changes=[],
                  frames={f"step{j:04d}": i for i, j in checked.items()})
    if blink:
        matches = {}
        for index, frame in re.findall(r"^turn (\d+) (\d+)$", log, re.M):
            j = list(targets)[int(index)]
            check((wd / f"turn-{int(index):03d}.rgba").read_bytes() == targets[j], "wrong item animation")
            matches[j] = int(frame)
        check({8, 18, 21, 25, 29, 36, 37, 38, 39, 40, 41} <= matches.keys() and
              matches[18] < matches[21] < matches[25] < matches[29] < matches[36],
              f"missing item flashes: {matches}")
        result["flashes"] = matches
    for j, (index, start) in enumerate(commits):
        current = actor_rows(samples[index])
        check(snapshots[j + 1] == current, f"inventory, effects or stats differ after item {j + 1}")
        changed = [i for i, unit in enumerate(current) if unit != snapshots[j][i]]
        check(changed and current[j][3] & 128, f"unconfirmed item action {j + 1}")
        result["changes"].append(changed)
        # 传送还需确认落点，单独比对移动前的选格画面。
        if teleport:
            label = f"step{index - 1:04d}"
            check(digest(wd / f"{start - 1:03d}.rgba") == image(folder, record, label, "RGBA"),
                  "wrong teleport destination frame")
            result["frames"][label] = start - 1
        # 行动位先于场景完成重绘。逐帧样本在 0x4e249、0x37761 后再等 30 毫秒。
        label = f"step{index + int(blink):04d}"
        guest = image(folder, record, label, "RGBA")
        limit = start + 26 if j + 1 < len(commits) else len(steps)
        for k in range(start, limit):
            if digest(wd / f"{k:03d}.rgba") == guest:
                result["frames"][label] = k
                break
    check(result["frames"] and (not blocked or "step0012" in result["frames"]) and
          (not blink or {"step0060", "step0230"} <= result["frames"].keys()), "no matching item commit frame")
    return result


def prepare_points(name):
    title, menu, goods, candidates, members = "prepare/0/-1/-1/0", "pick/0", "pick/1", "pick/2", "pick/3"
    ask, notice = "confirm/0", "notice/1"
    shop = [title, "town/0", "town/1", menu]
    if name == "store-limit":
        return (shop + [goods, goods, ask, notice, goods, goods, ask] + [candidates] * 9
                + [notice, goods, menu, "town/1"])
    if name == "store-empty":
        return (shop + [menu, members, notice, members, members] + [goods] * 9
                + [members, menu, menu, menu, notice, members, notice, notice, members, members]
                + [goods] * 5 + [notice, members, notice, members, menu, "town/1"])
    if name == "store-restores":
        return shop + [menu, members, goods, members, menu, "town/1"]
    if name == "store-odd":
        return shop + [menu] + [members] * 4 + [goods] * 5 + [members, menu, "town/1"]
    if name == "store-members-left":
        return shop + [menu] + [members] * 14 + [menu, "town/1"]
    if name == "store-equipment":
        return shop + [menu, menu, members] + ["notice/0"] * 4 + [members, menu, "town/1"]
    if name == "store-sale-carry":
        return shop + [menu, members, goods, goods, ask, members, menu, "town/1"]
    if name in ("store-weapon-back", "store-weapon-up"):
        return shop + [goods, ask] + [candidates] * 4 + [goods, menu, "town/1"]
    if name == "temple-special-89":
        return ([title, *(f"town/{i}" for i in range(5))] + [menu] * 4 + [notice, candidates, ask]
                + [notice] * 5 + ["notice/0", "notice/0", menu, menu, "notice/0", menu])
    if name == "temple-decline":
        return [title, "town/0", "town/1", "town/2", ask, "town/2", "town/3", "town/4",
                menu, menu, notice, members, menu, "town/4"]
    if name == "store-hidden-key":
        return ([title] + ["town/0"] * 11 + ["town/1", "town/2", "town/5", menu,
                goods, ask, members, goods, ask, goods, menu])
    if name == "store-no-recipient":
        return shop + [goods, notice, goods, menu, "town/1"]
    if name == "temple-scroll":
        return ([title, *(f"town/{i}" for i in range(5)), menu, menu, menu, notice] + [candidates] * 8
                + [menu, menu, notice] + [candidates] * 8 + [menu, "town/4"])
    if name == "store-temple-check":
        return ([title, *(f"town/{i}" for i in range(5))] + [menu] * 5 + [members] * 2
                + [menu, menu, notice] + [candidates] * 10 + [menu, "town/4"])
    if name == "hotel-quit":
        return [title, "town/0", "prepare/2/0/-1/0", "prepare/2/3/-1/0", ask, "confirm/1", "prepare/2/3/-1/0", ask]
    raise ValueError(name)


def prepare_service(run, folder, record, wd, save, counts):
    cfg = record["scenario"]
    name, route = cfg["name"], cfg["route"]
    if name == "hotel-clock":
        name = "hotel-quit"
    leave = name == "hotel-quit"
    points = prepare_points(name)
    indices = [0] + [i for i, token in enumerate(route) if not isinstance(token, int)]
    check(len(points) + int(leave) == len(indices) and isinstance(route[0], int), "different town sequence")
    save.write_bytes((folder / "fixture.sav").read_bytes())
    samples = {row["step"]: row["data"] for row in record["samples"]}
    random_states = {}
    steps, expected, commands = [], [], []
    for i, point in enumerate(points):
        key = pulses(route[indices[i + 1]])[0][0].upper() if i + 1 < len(indices) else "END"
        with Image.open(folder / f"step{indices[i]:04d}.png") as guest:
            check(guest.size == (320, 200), "wrong menu frame size")
            rgba = guest.convert("RGBA").tobytes()
        steps.append(f"{point}={key}")
        commands.append(f"{steps[-1]}@{zlib.crc32(rgba):08x}")
        if cfg.get("sample") == "promotion" and point.startswith(("pick/", "notice/", "confirm/")):
            random_states[i] = samples[indices[i]]["rng"]
            commands[-1] += f"#{random_states[i]}"
        expected.append(rgba)
    log = run("prepare-quit" if leave else "prepare", *commands)
    stage = {"store-hidden-key": 13, "store-weapon-back": 2, "store-weapon-up": 2}.get(name, 1)
    check_log(log, steps, [f"prepare load: slot=0 stage={stage} "])
    if name == "store-odd":
        # sub_272D0 和 sub_2810B 每次下移两项，七项时最后一页只绘制五项。
        check(counts[0x27643] == counts[0x27e59] == 1 and counts[0x27304] > 0 and counts[0x28156] > 0 and
              samples[1]["count"] == 7 and all(samples[i]["selection"] == 6 for i in (8, 12)) and
              all(s["roster"] == samples[1]["roster"] and s["gold"] == samples[1]["gold"]
                  for i, s in samples.items() if i >= 1), "missing odd final row or unexpected sale")
    if name == "store-members-left":
        check([counts[p] for p in (0x27e82, 0x27e8f, 0x27816, 0x278e7)] == [7, 6, 1, 1],
              "missing member list boundary or scroll")
    if name == "store-equipment":
        check(counts[0x1bffe] == counts[0x28f35] == 1, "missing equipment menu or return")
    if name == "store-temple-check":
        check(counts[0x26ea7] == counts[0x29f19] == counts[0x29620] == 1 and
              counts[0x2a97f] == counts[0x2a9cb] == 2, "missing menu wrap, roster or promotion scrolling")
    if name == "temple-special-89":
        check(random_states and {int(i): int(v) for i, v in re.findall(r"^menu random (\d+) (\d+)$", log, re.M)}
              == random_states, "wrong promotion random states")
        before, after = (bytes.fromhex(record["samples"][j]["data"]["roster"]) for j in (1, -1))
        check(counts[0x2ab9c] == counts[0x2ac7d] == 1 and before[7] == 0 and before[15] == 89 and
              after[7] == 50 and after[33] == 1 and after[14:22] == before[16:24] and
              before[STRIDE:] == after[STRIDE:], "wrong special promotion or item consumed")
    if name == "store-weapon-up":
        check(counts[0x28626] > 0, "missing improved equipment value")
    if name == "temple-decline":
        check(counts[0x26804] == counts[0x29f2d] == 1 and samples[1]["roster"] == samples[12]["roster"],
              "wrong departure refusal or cancelled transfer")
    if name == "store-sale-carry":
        check(counts[0x26b7b] == 4 and samples[1]["gold"] == 9999 and samples[9]["gold"] == 10224 and
              unpack_from("<H", bytes.fromhex(samples[9]["roster"]), 74) == (4,),
              "wrong sale proceeds, money carry or armor removal")
    if name in ("store-weapon-back", "store-weapon-up"):
        check(counts[0x27f4a] == 1 and counts[0x286d4] > 0 and
              counts[0x280e8] == counts[0x280f4] == 2, "missing weapon preview or cancelled recipient")
    if name == "store-hidden-key":
        tracks = [int(t) for t in re.findall(r"music request: stage=13 track=(\d+) reason=town-preview", log)]
        check(tracks == [*range(1, 10), 0] and counts[0x264cd] == 10 and
              all(counts[pc] == 1 for pc in (0x26566, 0x264bc, 0x28c7d)), "missing music cycle or hidden purchase")
    check([int(x) for x in re.findall(r"^matched (\d+) after", log, re.M)] == list(range(len(points))),
          "incomplete menu replay")
    for i, raw in enumerate(expected):
        check((wd / f"{i:03d}.rgba").read_bytes() == raw, f"different menu pixels at {i}")
    final = (wd / "party.bin").read_bytes()
    check(counts.get(0x19953, 0) == points.count("confirm/0"), "wrong confirmation count")
    if leave:
        check("game exited" in log.splitlines() and counts[0x2942e] == 2 and counts[0x294d2] == 1,
              "missing hotel refusal or exit")
        check(final == decode_save(save)[SLOT_BASE:SLOT_BASE + len(final)] and final, "changed party on exit")
        return dict(exited=True, frames=len(points))
    check(counts.get(0x16c57, 0) == sum(p.startswith("notice/") for p in points) and
          counts[0x26eda] == sum(p.startswith("pick/") for p in points), "wrong picker or notice count")
    current = service = None
    for line in log.splitlines():
        if line.startswith("service "):
            service = list(map(int, line.split()[1:]))
        if not line.startswith("matched "):
            continue
        i = int(line.split()[1])
        current = samples.get(indices[i], current)
        if points[i].startswith(("pick/", "notice/")):
            check(service is not None, "missing service receipt")
            mode, menu, product, _, cursor, slot, _, count, gold, crc = service
            check([count, gold, crc] == [current["count"], current["gold"], zlib.crc32(bytes.fromhex(current["roster"]))],
                  f"changed party or balance at {i}")
            if points[i].startswith("pick/"):
                selected = {8: menu, 1: product, 2: slot}.get(mode, cursor)
                check(selected == current["selection"], f"different selection at {i}")
        service = None
    check(final == bytes.fromhex(current["roster"]), "wrong final roster")
    receipt = dict(frames=len(points), roster_bytes=len(final), gold=current["gold"], selections=counts[0x26eda])
    if random_states:
        receipt.update(menu_rng=random_states, rolls=counts[0x4ebe3])
    return receipt


def hotel_reject(run, folder, record, wd, save, counts):
    raw = (folder / "fixture.sav").read_bytes()
    save.write_bytes(raw)
    decoded = crypt(raw)
    check([decoded[SLOT_BASE + i * SLOT_STRIDE + ROSTER_SIZE] for i in range(2)] == [1, 27]
          and counts[0x2986f] == counts[0x29943] == 1 and not counts.get(0x29974), "wrong hotel load path")
    if record["scenario"]["name"] == "hotel-keypad":
        check(counts[0x16dfe] == 2 and all(counts[pc] == 1 for pc in (0x29cf7, 0x16e11, 0x27050, 0x27063)),
              "missing Insert or Delete at manual slot, hotel or dialogue")
    route = record["scenario"]["route"]
    points = ["prepare/0/-1/-1/0", "town/0", "prepare/2/0/-1/0", "prepare/2/1/-1/0", "prepare/2/2/-1/0"]
    points += ["prepare/1/-1/-1/0"] * 4 + ["prepare/2/2/-1/0", "town/0"]
    check(len(route) == len(points), "unexpected hotel input count")
    steps, commands, frames = [], [], {}
    for i, point in enumerate(points):
        key = pulses(route[i + 1])[0][0].upper() if i + 1 < len(points) else "END"
        steps.append(f"{point}={key}")
        with Image.open(folder / f"step{i:04d}.png") as frame:
            guest = frame.convert("RGBA").tobytes()
        commands.append(steps[-1] + f"@{zlib.crc32(guest):08x}")
        frames[i] = checksum(guest)
    log = run("prepare", *commands)
    check_log(log, steps, ["prepare load: slot=0 stage=1 roster=10 title=1"])
    samples = {s["step"]: s["data"] for s in record["samples"]}
    first = samples[1]
    check(samples[6]["selection"] == 1 and log.count("prepare load:") == 1 and
          all(s[k] == first[k] for i, s in samples.items() if i >= 1 for k in ("roster", "gold", "options", "stage")),
          "rejected slot applied")
    check([line.split()[2:] for line in log.splitlines() if line.startswith("loaded party ")] ==
          [[str(first["gold"]), *map(str, first["options"]), first["roster"]]], "wrong party at hotel")
    for i, expected in frames.items():
        check(digest(wd / f"{i:03d}.rgba") == expected, f"different hotel frame {i}")
    return dict(frames=frames, roster_bytes=first["count"] * STRIDE, rejected_stage=27)


def hotel(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    points = ["prepare/0/-1/-1/0", "town/0", "prepare/2/0/-1/0"]
    scroll = [(0, 0), (2, 0), (4, 0), (6, 2), (8, 4), (6, 4), (4, 4), (2, 2), (0, 0)]
    points.extend(f"prepare/2/-1/{selected}/{start}" for selected, start in scroll)
    points += ["prepare/2/0/-1/0", "prepare/2/1/-1/0", "prepare/2/2/-1/0"]
    points += ["prepare/1/-1/-1/0"] * 5 + ["prepare/2/2/-1/0", "town/0"]
    route = record["scenario"]["route"]
    check(len(points) == len(route) and counts[0x27816] == counts[0x278e7] == 2, "wrong hotel scrolling")
    state = record["samples"][1]["data"]
    check(state["count"] == 10 and state["stage"] == 1, "wrong hotel party")
    menu = {r["step"]: r["data"]["selection"] for r in record["samples"]}
    check([menu.get(i, 0) for i in range(3, 12)] == [s for s, _ in scroll], "wrong guest selection")
    steps, blocks = [], {}
    for i, point in enumerate(points):
        key = pulses(route[i + 1])[0][0].upper() if i + 1 < len(points) else "END"
        start = len(steps)
        if i in (2, 3, 6, 7, 10, 11, 15, 16, 17, 18, 19, 20, 21):
            steps += [point + "=IDLE"] * 40
        steps.append(point + "=" + key)
        blocks[i] = range(start, len(steps))
    log = run("prepare", *steps)
    check_log(log, steps, ["prepare load: slot=0 stage=1 roster=10 title=1",
                           "prepare load: slot=0 stage=1 roster=10 title=0"])
    loaded = [line.split()[2:] for line in log.splitlines() if line.startswith("loaded party ")]
    expected = [str(state["gold"]), *map(str, state["options"]), state["roster"]]
    check(loaded == [expected, expected], "hotel changed the roster, balance or options")
    check(all(all(row["data"][field] == state[field] for field in ("roster", "gold", "options", "stage"))
              for row in record["samples"][1:]), "unexpected change in guest party")
    frames = {}
    for i in (0, 6, 7, 10, 11, 17, 19, 20, 21):
        target = image(folder, record, f"step{i:04d}", "RGBA")
        matched = [n for n in blocks[i] if digest(wd / f"{n:03d}.rgba") == target]
        check(matched, f"hotel frame mismatch at {i}")
        frames[i] = matched[0]
    return dict(roster_bytes=state["count"] * STRIDE, gold=state["gold"], frames=frames)


def system_menu(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    name = record["scenario"]["name"]
    keys = [pulses(t)[0][0].upper() for t in record["scenario"]["route"] if not isinstance(t, int)]
    if record["scenario"]["menu"] in ("idle", "hold-escape") and name.endswith("-exit"):
        check(keys == ["UP", "ENTER"], "wrong title exit keys")
        steps = ["title/0=UP", "title/3=ENTER"]
        blocks = {2: range(1, 2)}
        if name == "opening-key-exit":
            check(counts[0x2a563] == counts[0x30f66] == 1 and
                  counts[0x30f56] == 16 and counts[0x30f5f] == counts[0x30f64] == counts[0x43587] == 15,
                  "wrong number of queued DOS keys before the intro")
            blocks[0] = range(1)
        log = run("title-exit", *steps)
    else:
        choose = name == "choice-exit"
        leave = record["scenario"].get("exit", False)
        refuse = name == "system-refuse"
        expected = ["ENTER", "ENTER", "DOWN", "ENTER"]
        if choose:
            expected += ["RIGHT", "LEFT"]
            check(counts[0x19dd0] == counts[0x19ddf] == counts[0x1a2dc] == 1, "missing left confirmation")
        expected += ["ENTER"] if leave else ["ESC", "RIGHT", "ENTER", "ENTER", "RIGHT", "ENTER", "ENTER"]
        if refuse:
            expected = ["ENTER", "ENTER", "RIGHT", "ENTER", "ESC", "RIGHT",
                        "ENTER", "ENTER", "LEFT", "ENTER", "ESC", "LEFT"]
            check(counts[0x1a157] == 2 and counts[0x1a1e8] == counts[0x19f5f] == counts[0x10010] == 1
                  and not counts.get(0x19f7a) and not counts.get(0x1a20a), "wrong load or save refusal")
        check(keys == expected, "wrong field menu input")
        steps, blocks = [], {}
        for i, key in enumerate(keys):
            choice = i in (4, 10) or (choose and i in (5, 6))
            mode = 0 if i in (0, 5, 6, 11) and not choice else 5
            point = "choice" if choice else "field"
            prefix = f"{point}/1/{8 + int(i >= 6 and not choose)}/15/{mode}="
            start = len(steps)
            waits = 100 if refuse and i == 6 else 75 if choice else 18
            steps += [prefix + "IDLE"] * waits + [prefix + key]
            if i == 4:
                blocks[7] = range(start, len(steps))
            if choose and i in (5, 6):
                blocks[i + 3] = range(start, len(steps))
            if refuse and i == 6:
                blocks[18] = range(start, len(steps))
            if i == 10:
                blocks[25 if refuse else 18] = range(start, len(steps))
        if not leave:
            blocks[36 if refuse else 20] = range(len(steps), len(steps) + 101)
            steps += ["field/1/8/15/0=IDLE"] * 100 + ["field/1/8/15/0=END"]
        log = run("leave" if leave else "continue", *steps)
        if not leave:
            samples = [s["data"] for s in record["samples"]]
            check([s["cursor"] for s in samples] == [[8, 15], [9, 15], [8, 15]], "unconfirmed field cursor")
            states = field_snapshots(log)
            check(len(states) == 3 and states[0] == states[1] == states[2] == actor_rows(samples[-1]),
                  "unexpected unit change on load")
    check_log(log, steps, ["game exited"] if name.endswith("-exit") else [])
    frames = {}
    for i, block in blocks.items():
        target = image(folder, record, f"step{i:04d}", "RGBA")
        matched = [n for n in block if digest(wd / f"{n:03d}.rgba") == target]
        check(matched, f"system frame mismatch at {i}")
        frames[i] = matched[0]
    return dict(exited=name.endswith("-exit"), frames=frames)


def panel_pair(rgba, points):
    frame = Image.frombytes("RGBA", (320, 200), rgba)
    return b"".join(frame.crop((x, y, x + 80, y + 15)).tobytes() for x, y in points)


def field_action(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    script = record["scenario"]["route"]
    keys = [pulses(t)[0][0].upper() for t in script if not isinstance(t, int)]
    first, last = (record["samples"][i]["data"] for i in (0, -1))
    start, end = actor_rows(first), actor_rows(last)
    check(start != end, "no visible unit response")
    name = record["scenario"]["name"]
    story = name == "ai-loss-dialogue"
    if name == "ai-camera-left":
        check(counts[0x1300d] == 11 and counts[0x1305e] == 4 and
              start[11][1:3] == [13, 14] and end[11][1:3] == [2, 13] and last["cursor"] == [1, 14],
              "missing leftward camera tracking")
    if name == "duel-empty-motion":
        raw = bytes.fromhex(first["actors"])
        check(first["turn"] == 1 and last["turn"] == 2 and
              raw[11 * STRIDE + 7] == 133 and unpack_from("<H", raw, 11 * STRIDE + 72)[0] == 1100 and
              raw[38] == 3 and bytes.fromhex(last["actors"])[38] == 2 and
              start[0][7] == 500 and all(a[7] == b[7] for a, b in zip(start, end, strict=True)) and
              counts[0x2ec71] == counts[0x2f7b6] == 1 and not counts.get(0x2ef9e) and
              not counts.get(0x2e724), "empty motion should roll without HP writes or counter")
    if name == "ai-sky":
        raw = bytes.fromhex(first["actors"])
        check(raw[32] == raw[11 * STRIDE + 32] == 19 and counts[0x2e3cd] == 1 and
              [a[7] - b[7] for a, b in zip(start, end, strict=True)] == [10] + [0] * 10 + [10],
              "wrong flying duel or terrain")
    if name in ("ai-full-three", "duel-dither"):
        check(counts[0x2ff01] == 1 and counts[0x2bfd9] == counts[0x2c037] == 127 and
              counts[0x2c03b] == 12 * 127 and start[0][7] - end[0][7] == 477 and
              start[11][8] - end[11][8] == 42, "wrong enemy spell 3 offset or settlement")
        if name == "duel-dither":
            check(first["stage"] == 27 and len(start) == 34 and counts[0x4e8d3] == counts[0x4e938] ==
                  counts[0x4e948] == 8, "missing alternating pixels on battle terrain")
    if name == "ai-air-cast":
        check(counts[0x2ff01] == counts[0x3011c] == 1 and counts[0x30e89] == 3 and
              [a[7] - b[7] for a, b in zip(start, end, strict=True)] == [209, 200, 216] + [0] * 9 and
              start[11][8] - end[11][8] == 30, "wrong flying spell group")
    if name == "ai-venom-fall":
        check(counts[0x1a8ce] == counts[0x1aa1d] == 1 and start[4][7] == 1 and end[4][7] == 0 and
              end[4][3] == 1 and start[0][7] - end[0][7] == 9 and start[11][7] - end[11][7] == 10,
              "wrong poison underflow or defeat")
    if name == "ai-rest-blocked":
        check(counts[0x13bc4] == counts[0x13e51] == counts[0x13f7c] == counts[0x14175] == counts[0x15e67] == 1
              and counts[0x14108] == 4 and all(start[i][1:3] == end[i][1:3] and start[i][7] == 99 and
                                              end[i][7] == 100 for i in (4, 5, 6, 11)),
              "wrong stationary recovery or failed pursuit")
    if name == "ai-walking-rest":
        # map_actor_blit_24x24 @0x1da16 的行走标志选择另一套帧计数器。
        check(counts[0x14060] == counts[0x140b6] == 1 and counts[0x1da16] == counts[0x1dacf] == 2 and
              all(bytes.fromhex(s["actors"])[11 * STRIDE + 4] == 1 for s in (first, last)) and
              start[11][1:3] == end[11][1:3] == [6, 18] and (start[11][7], end[11][7]) == (80, 100),
              "wrong walking-frame recovery")
    if name == "ai-no-enemy":
        # field_ai_move_toward_nearest @0x13e9c 连隐藏单位也会扫描，必须确认全表没有阵营 0。
        check(first["stage"] == 22 and len(start) == 42 and all(unit[4] for unit in start) and
              counts[0x13e9c] == counts[0x13f6e] == counts[0x13f70] == 1 and not counts.get(0x14b78) and
              counts[0x14060] == counts[0x140b6] == 1 and start[18][4] == 1 and
              start[18][1:3] == end[18][1:3] == [6, 18] and (start[18][7], end[18][7]) == (80, 100),
              "unexpected ally target, movement or recovery")
    if name == "ai-seven-spells":
        check(counts[0x15311] == counts[0x1541f] == 7 and
              [a[8] - b[8] for a, b in zip(start, end, strict=True)] == [0, 0, 0, 0, 6, 20, 42, 4, 15, 60, 0, 24],
              "incomplete spell sequence")
    if name == "ai-follow-up":
        check(counts[0x14fba] == 2 and counts[0x13e1a] == counts[0x13e37] == 1, "missing follow-up decision")
    if name == "ai-counter-split":
        source = bytes.fromhex(first["actors"])
        target = bytes.fromhex(last["actors"])
        check(source[38] == 2 and target[38] == 1 and source[STRIDE + 32] == 19 and
              counts[0x1eb05] == 2 and counts[0x1ec2a] == counts[0x1e856] == counts[0x1ecc7] == 3 and
              counts[0x1eb4c] == counts[0x1eff9] == counts[0x1f007] == 1 and
              [a[7] - b[7] for a, b in zip(start, end, strict=True)] == [57, 57, 0, 0, 0, 131] + [0] * 6,
              "wrong restricted counter or experience calculation")
    if name == "ai-counter-chain":
        # 前两次反击分别落空、被防御抵消。第 262 次随机数让第九名敌军连击。
        check(counts[0x1eb05] == 9 and counts[0x1e856] == 18 and counts[0x1ecc7] == 19 and
              counts[0x1e8d4] == counts[0x1ea16] == counts[0x1ef8f] == 1 and counts[0x4ebe3] == 272 and
              [a[7] - b[7] for a, b in zip(start, end, strict=True)] ==
              [228, 114, 126, 104, 0, 0, 101, 99, 101, 107, 99, 102, 101] and
              bytes.fromhex(last["actors"])[60:4 * STRIDE:STRIDE] == bytes([3, 1, 6, 6]),
              "wrong miss, zero damage, double hit or counter experience")
    if name == "ai-heal-ties":
        # field_ai_try_attack @0x14ef0 两组各两人，0x40 分别决定普攻和治疗的取舍。
        source = bytes.fromhex(first["actors"])
        check([source[i * STRIDE + 52] for i in (4, 5, 6, 11)] == [0, 64, 0, 64] and
              counts[0x14fe5] == counts[0x15000] == counts[0x14f99] == 2 and
              counts[0x14fe9] == counts[0x15006] == counts[0x15311] == counts[0x15055] == 1,
              "incomplete physical, spell and item ties")
        check([b[7] - a[7] for a, b in zip(start, end, strict=True)] ==
              [0, -59, 0, -55, 63, -6, 111, 0, 0, 0, 0, -17] and
              end[4][8] == start[4][8] - 3 and end[5][8] == start[5][8] and
              start[6][13:15] == end[11][13:15] == [0, 193] and end[6][13:15] == [128, 255],
              "different tie outcome or consumption")
    if story:
        check(keys[-1] == "ENTER" and script[24][0] == "e" and start[1][7] == 1 and end[1][7] == 0 and
              end[1][3] & 1 and all(counts[pc] == 1 for pc in (0x1b694, 0x1aa1d, 0x12c60, 0x16c57)),
              "missing defeat dialogue")
        keys.pop()
    steps = []
    cell_event = name in ("march-26", "ai-triple-event")
    if cell_event:
        direction = "LEFT" if name == "march-26" else "DOWN"
        check(keys == ["ENTER", direction, "ENTER", "ENTER"] and counts[0x1a30b] == 1 and last["turn"] == 4 and
              bytes.fromhex(first["flags"]) == bytes(32) and
              bytes.fromhex(last["flags"]) == bytes(16) + b"\x01" + bytes(15), "incomplete march event 26")
        if name == "march-26":
            check(counts[0x17127] == counts[0x34cf1] == counts[0x17159] == 1 and
                  start[0][1:3] == [8, 13] and end[0][1:3] == [9, 13], "wrong march landing")
        else:
            check(counts[0x34cf1] == 3 and all(counts[pc] == 1 for pc in (0x1d88a, 0x1d956, 0x1d9e6,
                                                                          0x150b5, 0x1534b)) and
                  [u[1:3] for u in end[28:31]] == [[9, 13], [10, 14], [11, 14]] and
                  end[31][7] == 156 and end[32][7:9] == [104, 297], "wrong three-phase AI movement or healing")
        steps = ["field/3/9/13/0=ENTER", f"field/3/9/13/5={direction}", "field/3/9/13/5=ENTER", "choice/3/9/13/5=ENTER"]
    elif keys == ["ENTER", "DOWN", "ENTER", "ENTER"]:
        # 按键落在战场、菜单、确认框三个读点。确认框从上次按下至本次按下期间仍会眨眼并推进 RNG。
        check(script[5:8] == ["e", 1200, "e"], "changed end-turn timing")
        if story:
            # 首次打开菜单前对齐单位步态，不改变确认框中的等待和随机取数。
            steps += ["field/1/8/15/0=IDLE"] * 12
        for key, mode in zip(keys[:3], (0, 5, 5)):
            prefix = f"field/1/8/15/{mode}="
            steps += [prefix + "IDLE"] * 20 + [prefix + key]
        wait_ms = sum(ms for _, ms in pulses(script[5])) + script[6]
        steps += ["choice/1/8/15/5=IDLE"] * (wait_ms // 16) + ["choice/1/8/15/5=ENTER"]
        if story:
            steps.append("dialog=ENTER")
        check(last["turn"] == 2, "guest did not return to the player")
    elif name == "spell-north":
        check(keys == ["ENTER", "ENTER", "LEFT", "ENTER", "ENTER", "ENTER", "UP", "ENTER"] and
              counts[0x223f5] == 1 and counts[0x22253] == 2 and start[0][1:3] == [7, 1] and
              end[0][1:3] == [7, 0] and end[1][8] == start[1][8] - 20, "wrong top row teleport")
        steps = ["field/1/7/2/0=ENTER", "summary/1/7/2/1=ENTER", "field/1/7/2/3=LEFT",
                 "field/1/7/2/3=ENTER", "list/1/7/2/8=ENTER", "field/1/7/1/9=ENTER",
                 "field/1/7/1/16=UP", "field/1/7/0/16=ENTER"]
    elif name == "spell-east":
        check(keys == ["ENTER", "ENTER", "LEFT", "ENTER", "ENTER", "ENTER", "RIGHT", "ENTER"] and
              counts[0x220d4] > 0 and counts[0x22253] == 2 and start[0][1:3] == [22, 15] and
              end[0][1:3] == [23, 15] and end[1][8] == start[1][8] - 20, "wrong right edge teleport")
        steps = ["field/1/22/16/0=ENTER", "summary/1/22/16/1=ENTER", "field/1/22/16/3=LEFT",
                 "field/1/22/16/3=ENTER", "list/1/22/16/8=ENTER", "field/1/22/15/9=ENTER",
                 "field/1/22/15/16=RIGHT", "field/1/23/15/16=ENTER"]
    elif name == "spell-flight":
        check(keys == ["ENTER", "ENTER", "LEFT", "ENTER", "ENTER", "ENTER", "RIGHT", "RIGHT", "ENTER"]
              and counts[0x116d6] == counts[0x221d5] == 1 and bytes.fromhex(first["actors"])[32] == 19 and
              start[0][1:3] == [7, 15] and end[0][1:3] == [9, 15] and
              end[1][8] == start[1][8] - 20 and end[1][3] & 128, "incorrect flying teleport")
        steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", "field/1/7/16/3=LEFT",
                 "field/1/7/16/3=ENTER", "list/1/7/16/8=ENTER", "field/1/7/15/9=ENTER",
                 "field/1/7/15/16=RIGHT", "field/1/8/15/16=RIGHT", "field/1/9/15/16=ENTER"]
    elif name == "cure-west":
        # sub_22AA8 @0x22af5 恢复目标后浮字队列仍为空，直接返回。
        check(keys == ["ENTER"] * 2 + ["LEFT"] + ["ENTER"] * 2 + ["LEFT"] * 4 + ["ENTER"] and
              [s["data"]["cursor"] for s in record["samples"]] == [[x, 16] for x in (7, 6, 5, 4, 3, 3)] and
              counts[0x22af5] == counts[0x1c916] == counts[0x1e0db] == 1 and not counts.get(0x1df58) and
              start[0][1:3] == [1, 16] and (start[0][7], end[0][7]) == (25, 34) and
              start[1][8] - end[1][8] == 5 and end[1][3] & 128 and
              bytes.fromhex(first["actors"])[37] == 3 and bytes.fromhex(last["actors"])[37] == 0,
              "wrong offscreen poison recovery")
        steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", "field/1/7/16/3=LEFT",
                 "field/1/7/16/3=ENTER", "list/1/7/16/8=ENTER"]
        steps.extend(f"field/1/{x}/16/9=LEFT" for x in (7, 6, 5, 4))
        steps.append("field/1/3/16/9=ENTER")
    elif name in ("map-cast-9", "spell-partial"):
        direct = name == "map-cast-9"
        aim = [7, 15] if direct else [5, 18]
        check(keys == ["ENTER", "ENTER", "LEFT", "ENTER", "UP", "ENTER", "ENTER"] and
              last["cursor"] == aim and end[1][8] == start[1][8] - (30 if direct else 76) and
              end[1][3] & 128 and (start[11][7], end[11][7]) == (1800, 848 if direct else 1059),
              "wrong spell target, hit or MP cost")
        if direct:
            check(counts[0x21507] == counts[0x1c81f] == 1, "missing single spell hit")
        else:
            check(counts[0x21182] == 1 and counts[0x1c75e] == 3 and counts[0x1c81f] == 2 and
                  start[10] == end[10] and start[8][7] == 28 and end[8][7] == 0,
                  "missing partial spell miss")
        steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", "field/1/7/16/3=LEFT",
                 "field/1/7/16/3=ENTER", "list/1/7/16/8=UP", "list/1/7/16/8=ENTER",
                 f"field/1/{aim[0]}/{aim[1]}/9=ENTER"]
    elif keys == ["ENTER", "ENTER", "LEFT", "ENTER", "ENTER", "ENTER"]:
        aim = {"spell-dark": (7, 17), "spell-beam": (7, 19),
               "derived-full-28": (7, 15), "derived-full-29": (7, 16)}.get(name, (5, 19))
        if name in ("derived-full-28", "derived-full-29"):
            pc, cost, damage = (0x2d4c5, 22, 192) if name.endswith("28") else (0x2d031, 26, 137)
            check(counts[pc] == counts[0x2cf30] == counts[0x1e292] == 1 and
                  start[11][7] - end[11][7] == damage and start[1][8] - end[1][8] == cost and
                  tuple(last["cursor"]) == aim, "wrong derived spell settlement")
        automatic = name == "auto-after-cast"
        if name.startswith(("map-cast-", "spell-status-")) or automatic or name in ("math-cast", "spell-immune"):
            spell = {"auto-after-cast": 21, "math-cast": 15, "spell-immune": 11}.get(name)
            if spell is None:
                spell = int(name.rsplit("-", 1)[1])
            aim = (7, {11: 16, 14: 15, 15: 15, 17: 15, 18: 15, 19: 15, 21: 15, 22: 15, 25: 14}[spell])
            caster = bytes.fromhex(first["actors"])[STRIDE:2 * STRIDE]
            check(int.from_bytes(caster[26:31], "little") == 1 << spell and
                  tuple(last["cursor"]) == aim and end[1][8] < start[1][8], "wrong map cast or MP cost")
            if name.startswith("spell-status-"):
                check(start[1][8] - end[1][8] == {17: 5, 18: 5, 19: 8, 22: 8, 25: 24}[spell],
                      "wrong status spell cost")
                if spell == 25:
                    check(counts[0x22c90] == 1 and start[0][3] == 128 and end[0][3] == 0,
                          "missing restored action")
                elif spell == 22:
                    check(counts[0x22e16] == 1 and start[11] == end[11], "status immunity failed")
                else:
                    offset = 34 + spell - 17
                    check(start[0] == end[0] and bytes.fromhex(last["actors"])[offset:3*STRIDE:STRIDE] ==
                          bytes([3, 4, 3]), "repeated boost or missing new boost")
            if name == "spell-immune":
                check(counts[0x2183a] == 1 and counts[0x1c75e] == 3 and counts[0x1c81f] == 2 and
                      bytes.fromhex(first["actors"])[11 * STRIDE + 32] == 19 and
                      start[11] == end[11] and start[8][7] == start[10][7] == 28 and
                      end[8][7] == end[10][7] == 0, "wrong terrain immunity or area damage")
        steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", "field/1/7/16/3=LEFT",
                 "field/1/7/16/3=ENTER", "list/1/7/16/8=ENTER",
                 f"field/1/{aim[0]}/{aim[1]}/9=ENTER"]
        if automatic:
            check(counts[0x135b4] == counts[0x135d4] == counts[0x1a30b] == 1 and last["turn"] == 2 and
                  [row[3] for row in start[:4]] == [128, 0, 128, 128] and
                  [row[3] for row in end[:4]] == [0] * 4, "last caster did not end the round")
        else:
            check(last["turn"] == 1 and end[1][3] & 128, "unconfirmed derived spell")
    else:
        raise ValueError("unsupported field inputs")
    after = len(steps)
    x, y = last["cursor"]
    prefix = f"field/{last['turn']}/{x}/{y}/0="
    steps += [prefix + "IDLE"] * 50 + [prefix + "END"]
    limits = name in ("ai-panel-limits", "ai-ray-limits")
    if limits:
        panels = name == "ai-panel-limits"
        check(counts[0x15055] == counts[0x2dfc8] == counts[0x20c6f] == 2 and
              all(counts[pc] == 1 for pc in ((0x1ec83, 0x1ec98, 0x1ecaf, 0x15256)
                                           if panels else (0x15213, 0x15267))), "missing edge branch")
        check(counts.get(0x1eb05, 0) == (2 if panels else 0) and
              [a[7] - b[7] for a, b in zip(start, end, strict=True)] ==
              ([55, 60, 477, 0, 10, 6] + [0] * 6 if panels else [477] + [0] * 11), "wrong edge damage")
    watch_turn = limits or name in ("ai-heal-ties", "ai-counter-split", "ai-counter-chain", "ai-full-three",
                                    "ai-air-cast", "ai-walking-rest", "duel-empty-motion", "duel-dither")
    if watch_turn:
        # 只在确认结束回合至下次读键之间筛选原版的战斗帧。
        turns = {}
        # 第 15 步的战场画面还会在收场时重现。完整法术只取切入战斗之后的画面。
        first_step = 17 if name in ("ai-full-three", "ai-air-cast", "duel-dither") else 8
        if name == "ai-walking-rest":
            first_step = 47  # 镜头已到达原地恢复的敌军。
        elif name == "duel-empty-motion":
            first_step = 16
        for shot in record["frames"]:
            if shot["name"].startswith("step") and first_step <= (i := int(shot["name"][4:])) < record["samples"][-1]["step"]:
                with Image.open(folder / shot["file"]) as png:
                    turns[i] = png.convert("RGBA").tobytes()
        bars = {49: ((208, 6), (182, 23)), 54: ((226, 127), (110, 174))} if name == "ai-panel-limits" else {}
        if name == "ai-counter-split":
            # 第一场不能反击，第二块区域须保持原地形。第二场同帧显示两条血条。
            bars = {19: ((56, 30), (80, 70)), 25: ((158, 6), (132, 46))}
        with (wd / "turn.txt").open("w", encoding="ascii") as inputs:
            print(after, len(bars), file=inputs)
            for i, points in bars.items():
                print(*points[0], *points[1], 80, 15, f"{zlib.crc32(panel_pair(turns[i], points)):08x}", file=inputs)
            for rgba in turns.values():
                print(f"{zlib.crc32(rgba):08x}", file=inputs)
    if name == "cure-west":
        inputs = [i for i, t in enumerate(script) if not isinstance(t, int)]
        # 每个目标格只在本次移动至下一键之间取帧，保留完整的作用区闪烁。
        log = run_at_frames(run, folder, wd, steps, {i: range(inputs[i-1], inputs[i]) for i in range(5, 10)})
    elif name in ("spell-north", "spell-east"):
        log = run_at_frames(run, folder, wd, steps, {7: 6})
    elif name == "spell-flight":
        log = run_at_frames(run, folder, wd, steps, {7: 6, 8: 7})
    elif cell_event:
        log = run_at_frames(run, folder, wd, steps, {0: 0, 1: 2, 2: 4, 3: 6})
    else:
        log = run("field-story" if story else "field-turn" if watch_turn else "continue", *steps)
    check_log(log, steps, [])
    snapshots = field_snapshots(log)
    check(len(snapshots) >= 2 and snapshots[0] == start, "incorrect initial party")
    check(snapshots[-1] == end, "unit positions, flags, identities, HP, MP, inventory or statuses differ")
    details = {}
    if name == "cure-west":
        details["target_steps"] = inputs[4:9]
    if name == "ai-counter-split":
        # 经验位于 actor_rows 已逐项核对的 55..63 字节里。另核对等级和已学法术。
        growth = re.findall(r"^field growth 1 (\d+) ([0-9a-f]+)$", log, re.M)
        check(growth == [(str(raw[STRIDE + 33]), raw[STRIDE + 26:STRIDE + 31].hex()) for raw in (source, target)],
              "different counter level or spells")
        details.update(level=target[STRIDE + 33], experience=target[STRIDE + 60])
    if cell_event:
        strategies = re.findall(r"^field strategies (\w+)$", log, re.M)
        flags = re.findall(r"^field treasure \d+ \d+ (\w+)$", log, re.M)
        check([strategies[0], strategies[-1]] == [bytes.fromhex(s["actors"])[52::STRIDE].hex()
                                                  for s in (first, last)] and
              [flags[0], flags[-1]] == [first["flags"], last["flags"]], "wrong march strategies or flags")
        details.update(event=26, dispatches=counts[0x34cf1], menu_steps=[0, 2, 4, 6])
    if name == "spell-flight":
        details["target_steps"] = [6, 7]
    if name in ("spell-north", "spell-east"):
        details["target_steps"] = [6]
    if watch_turn:
        pairs = [tuple(map(int, pair)) for pair in re.findall(r"^turn (\d+) (\d+)$", log, re.M)]
        matched, previous = {}, -1
        for index, frame in sorted(pairs):
            step = list(turns)[index]
            check((wd / f"turn-{index:03d}.rgba").read_bytes() == turns[step], "false turn match")
            if frame > previous:
                matched[step] = previous = frame
        if limits:
            check(all(i in matched for i in ((18, 20, 33, 35) if panels else (19, 21, 37, 39, 47, 52))),
                  f"missing ray frames: {matched}")
        elif name == "ai-counter-split":
            check({21, 23, 25, 26, 32, 42} <= matched.keys(), f"missing counter frames: {matched}")
        elif name == "ai-counter-chain":
            check({15, 17, 22, 30, 47, 51, 59, 60, 61, 62, 63, 66} <= matched.keys(),
                  f"missing counter chain frames: {matched}")
        elif name == "ai-full-three":
            check({20, 22, 23, 25, 27} <= matched.keys(), f"missing spell 3 frames: {matched}")
        elif name == "duel-dither":
            check({19, 20, 21, 22, 23, 24, 26, 27, 28} <= matched.keys(), f"missing terrain frames: {matched}")
        elif name == "ai-air-cast":
            check({20, 25} <= matched.keys(), f"missing flying spell frames: {matched}")
        elif name == "ai-walking-rest":
            check({47, 49, 67, 70, 112, 117} <= matched.keys(), f"missing walking-frame recovery: {matched}")
        elif name == "duel-empty-motion":
            check({17, 27, 28, 29, 30} <= matched.keys(), f"missing empty-motion frames: {matched}")
        else:
            check({16, 24, 25, 26, 38, 41} <= matched.keys(), f"missing tie sequence frames: {matched}")
        details["during_turn"] = matched
        if bars:
            seen = {int(i): int(frame) for i, frame in re.findall(r"^pair (\d+) (\d+)$", log, re.M)}
            check(0 in seen and 1 in seen and
                  (seen[0] < matched[23] < seen[1] if name == "ai-counter-split" else matched[35] < seen[0] < seen[1]),
                  f"missing short bars: {seen}")
            for i, (step, points) in enumerate(bars.items()):
                actual = (wd / f"pair-{i:03d}.rgba").read_bytes()
                check(panel_pair(actual, points) == panel_pair(turns[step], points), "different short HP panels")
            details["panel_pairs"] = dict(zip(bars, (seen[0], seen[1])))
    if story:
        dialog = image(folder, record, "step0023", "RGBA")
        check(digest(wd / f"{after - 1:03d}.rgba") == dialog, "defeat dialogue portrait or field mismatch")
        details["dialog_rgba"] = dialog
    # 两端的水面和光标时钟独立，只在结算后、下一次操作前寻找整帧相同的相位。
    hashes = {digest(wd / f"{i:03d}.rgba"): i for i in range(after, len(steps))}
    for frame in reversed(record["frames"]):
        if frame["ms"] < record["samples"][-1]["ms"]:
            break
        guest = image(folder, record, frame["name"], "RGBA")
        if guest in hashes:
            changed = [i for i, row in enumerate(end) if row != start[i]]
            return dict(actors=len(end), changed=changed, guest=frame["name"], sdl=hashes[guest], rgba=guest, **details)
    raise ValueError("no matching frame after the action")


def field_checkpoints(run, folder, wd, steps, stops, messages=(), *, first_only=()):
    # 水面、范围底色、光标和角色同时变化。每次只接受两键间实际出现的整帧。
    args, candidates = [], []
    for step, begin, limit in zip(steps, stops[:-1], stops[1:], strict=True):
        targets = {}
        for j in range(begin, begin + 1 if begin in first_only else limit):
            with Image.open(folder / f"step{j:04d}.png") as png:
                pixels = png.convert("RGBA").tobytes()
            targets[checksum(pixels)] = (j, f"{zlib.crc32(pixels):08x}")
        candidates.append(targets)
        args.append(step + "@" + ",".join(crc for _, crc in targets.values()))
    log = run("continue", *args)
    check_log(log, steps, messages)
    hashes = [digest(wd / f"{i:03d}.rgba") for i in range(len(steps))]
    for i, actual in enumerate(hashes):
        check(actual in candidates[i], f"different field frame {i}")
    return log, dict(frames=hashes, guest_steps=[candidates[i][h][0] for i, h in enumerate(hashes)])


def field_return(run, folder, record, wd, save, counts):
    """从菜单或选格返回后核对行动位、消耗和下一次按键，确认取消确实生效。"""
    save.write_bytes((folder / "fixture.sav").read_bytes())
    name = record["scenario"]["name"]
    route = record["scenario"]["route"]
    stops = [0] + [i for i, key in enumerate(route) if not isinstance(key, int)] + [len(route)]
    samples = {s["step"]: s["data"] for s in record["samples"]}
    first, last = actor_rows(samples[-1]), actor_rows(record["samples"][-1]["data"])
    if name == "focus-last":
        keys = "DELETE Z HOME ESC DOWN UP"
        modes = [0] * 7
        check(counts[0x11b38] == counts[0x18178] == 1 and counts[0x1185e] == 2 and first == last
              and [s["cursor"] for s in samples.values()] == [[8, 15], [8, 14], [8, 15], [8, 14]],
              "missing last-unit focus or stats")
    elif name in ("attack-return", "attack-keypad"):
        keys = "Z ENTER ENTER ENTER ESC ESC ESC RIGHT LEFT"
        if name == "attack-keypad":
            keys = "Z INSERT KPENTER INSERT DELETE DELETE DELETE RIGHT LEFT"
            check(counts[0x12e27] == 2 and all(counts[pc] == 1 for pc in (0x11b25, 0x12e14, 0x179b0, 0x179c3)),
                  "missing field, target or command key normalization")
        modes = [0, 0, 1, 3, 4, 3, 1, 0, 0, 0]
        check(counts[0x18f9c] == 1 and not counts.get(0x1548e) and samples[4]["cursor"] == [8, 14] and
              samples[5]["cursor"] == [7, 14] and first == last, "attack was not cancelled")
    elif name == "spell-empty":
        keys = "ENTER ENTER LEFT ENTER ENTER ESC ESC ESC ESC RIGHT LEFT"
        modes = [0, 1, 3, 3, 8, 9, 8, 3, 1, 0, 0, 0]
        check(counts[0x1d3a1] == 1 and not counts.get(0x21548) and first == last and
              samples[stops[-3]]["cursor"] == [8, 16] and samples[stops[-2]]["cursor"] == [7, 16],
              "no-target cancellation changed the actor or cursor")
    elif name == "give-last":
        keys = "Z ENTER ENTER ENTER LEFT ENTER ENTER ENTER ESC ESC RIGHT LEFT"
        modes = [0, 0, 1, 3, 10, 10, 11, 13, 3, 0, 0, 0, 0]
        check(counts[0x18ec1] == 2 and counts[0x18e7c] == counts[0x1bf40] == counts[0x1bc1e] == 1 and
              first[0][9:11] == last[1][13:15] == [0, 193] and last[0][9:11] == [128, 255] and
              not actor_rows(samples[8])[0][3] & 128 and last[0][3] & 128 and first[2:] == last[2:],
              "wrong transfer, empty inventory or action flag")
    else:
        keys = "Z ENTER ENTER ENTER ENTER UP ENTER ENTER ESC ESC ESC ESC RIGHT LEFT"
        modes = [0, 0, 1, 3, 10, 11, 11, 12, 11, 10, 3, 1, 0, 0, 0]
        check(counts[0x1bdde] == 1 and not counts.get(0x20c6f) and first[0][8] == 19 and first == last and
              samples[7]["cursor"] == [8, 14] and samples[8]["cursor"] == [7, 14],
              "unexpected teleport or consumption")
    check([pulses(route[i])[0][0].upper() for i in stops[1:-1]] == keys.split(), "wrong return route")
    row, steps = samples[-1], []
    for i, mode, key in zip(stops[:-1], modes, keys.split() + ["END"], strict=True):
        row = samples.get(i, row)
        x, y = row["cursor"]
        point = {1: "summary", 8: "list", 11: "list"}.get(mode, "field")
        if name == "focus-last" and key == "ESC":
            point = "detail"
        steps.append(f"{point}/1/{x}/{y}/{mode}={key}")
    # 无目标时对准选格后的第一张范围图，再按 Esc。之后的步态会留在重开的法术列表下。
    log, frames = field_checkpoints(run, folder, wd, steps, stops,
                                    first_only=(stops[5],) if name == "spell-empty" else ())
    check(field_snapshots(log) == [first, last], "different units on return to field")
    return dict(**frames, actors=len(last), acted=bool(last[0][3] & 128))


def tall_map(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    route = record["scenario"]["route"]
    stops = [0] + [i for i, key in enumerate(route) if not isinstance(key, int)] + [len(route)]
    samples = [s["data"] for s in record["samples"]]
    units = actor_rows(samples[0])
    check([pulses(route[i])[0][0] for i in stops[1:-1]] == ["f1", "esc", "right", "left"] and
          counts[0x2005e] == 1 and counts[0x202db] >= 2 and samples[0]["stage"] == 16 and
          [s["cursor"] for s in samples] == [[23, 36], [24, 36], [23, 36]] and
          all(actor_rows(s) == units for s in samples), "wrong large map, focus or party")
    steps = ["field/4/23/36/0=F1", "auxiliary/4/23/36/0=ESC", "field/4/23/36/0=RIGHT",
             "field/4/24/36/0=LEFT", "field/4/23/36/0=END"]
    log, frames = field_checkpoints(run, folder, wd, steps, stops,
                                    ["field auxiliary: opened", "field auxiliary: closed"])
    check(field_snapshots(log) == [units], "wrong initial field party")
    return dict(**frames, actors=len(units), marker_updates=counts[0x202db])


def overview(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    route = record["scenario"]["route"]
    stops = [0] + [i for i, key in enumerate(route) if not isinstance(key, int)] + [len(route)]
    steps = ["field/4/22/36/0=ENTER", "field/4/22/36/5=ENTER", "field/4/22/36/5=ENTER",
             "overview/4/22/36/0=ESC", "field/4/22/36/0=RIGHT", "field/4/23/36/0=LEFT", "field/4/22/36/0=END"]
    check(isinstance(route[0], int) and [pulses(route[i])[0][0].upper() for i in stops[1:-1]] ==
          [s.split("=")[1] for s in steps[:-1]], "wrong overview inputs")
    samples = record["samples"]
    first, moved, back = (s["data"] for s in samples)
    check(counts[0x1b41d] == counts[0x1b5c3] > 0 and first["stage"] == 16 and
          [s["step"] for s in samples] == [-1, *stops[-3:-1]] and first["cursor"] == [22, 36] and
          moved == dict(first, cursor=[23, 36]) and first == back, "wrong stage 16 condition or cursor")
    log, frames = field_checkpoints(run, folder, wd, steps, stops, ["field overview: opened", "field overview: closed"])
    check(field_snapshots(log) == [actor_rows(first), actor_rows(back)], "different units after overview")
    return dict(**frames, actors=back["count"])


def move_revert(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    samples = {s["step"]: s["data"] for s in record["samples"]}
    route = record["scenario"]["route"]
    stops = [0] + [i for i, key in enumerate(route) if not isinstance(key, int)] + [len(route)]
    corner = record["scenario"]["name"] == "move-corner"
    if corner:
        check(counts[0x13214] == 6 and counts[0x1300d] == 1, "missing top-edge movement")
        steps = ["field/1/8/6/0=Z", "field/1/7/5/0=ENTER", "summary/1/7/5/1=UP", "field/1/7/4/1=LEFT",
                 "field/1/6/4/1=ENTER", "field/1/6/4/3=ESC", "summary/1/7/5/1=ESC", "field/1/7/5/0=END"]
    else:
        steps = ["field/1/8/15/0=Z", "field/1/7/14/0=ENTER", "summary/1/7/14/1=LEFT",
                 "field/1/6/14/1=ENTER", "field/1/6/14/3=ESC", "summary/1/7/14/1=ESC", "field/1/7/14/0=END"]
    check(isinstance(route[0], int) and len(stops) == len(steps) + 1 and
          [pulses(route[i])[0][0].upper() for i in stops[1:-1]] ==
          [s.split("=")[1] for s in steps[:-1]], "wrong move inputs")
    first, moved, back = (samples[i] for i in (-1, stops[-4], stops[-3]))
    check(counts[0x18902] == 2 and counts[0x18a95] == counts[0x18ad9] == 1 and
          bytes.fromhex(first["actors"])[7] == 28 and bytes.fromhex(moved["actors"])[:2] == bytes([6, 4 if corner else 14])
          and first["actors"] == back["actors"] and back["cursor"] == [7, 5 if corner else 14],
          "wrong terrain override or rollback")
    log, frames = field_checkpoints(run, folder, wd, steps, stops)
    check(field_snapshots(log) == [actor_rows(first), actor_rows(back)], "different rollback")
    return dict(**frames, actors=back["count"])


def bounty(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    samples = {s["step"]: s["data"] for s in record["samples"]}
    first, notice, final = (samples[i] for i in (-1, 5, 6))
    check([pulses(t)[0][0] for t in record["scenario"]["route"]] == ["none", "z"] + ["enter"] * 5 and
          counts[0x1aa1d] == counts[0x1ab95] == counts[0x1abfd] == 1 and
          first["gold"] == notice["gold"] == 245 and notice["message"] == 1985 and final["gold"] == 2230,
          "missing gold award or premature payment")
    # 先对齐攻击前的步态。奖励框的底图冻结，等键时仅剩头像眨眼。
    steps = ["field/1/8/15/0=IDLE"] * 12
    steps += ["field/1/8/15/0=Z", "field/1/7/14/0=ENTER", "summary/1/7/14/1=ENTER",
              "field/1/7/14/3=ENTER", "field/1/8/14/4=ENTER"]
    args = list(steps)
    frames = {}
    for label, step in (("step0005", "notice/1/8/14/3=ENTER"), ("end", "field/1/8/14/0=END")):
        with Image.open(folder / f"{label}.png") as image:
            pixels = image.convert("RGBA").tobytes()
        frames[len(steps)] = checksum(pixels)
        steps.append(step)
        args.append(f"{step}@{zlib.crc32(pixels):08x}")
    log = run("continue", *args)
    check_log(log, steps, [])
    treasure = [row.split()[2:] for row in log.splitlines() if row.startswith("field treasure ")]
    check(treasure == [[str(d["gold"]), str(d["message"]), d["flags"]] for d in (first, final)],
          "different bounty settlement")
    check(field_snapshots(log) == [actor_rows(first), actor_rows(final)], "bounty units differ")
    for i, expected in frames.items():
        check(digest(wd / f"{i:03d}.rgba") == expected, f"different bounty image {i}")
    return dict(frames=frames, gold=final["gold"], actors=final["count"])


def loot(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    route = record["scenario"]["route"]
    keys = [pulses(t)[0][0] for t in route]
    hidden = record["scenario"]["name"] == "loot-hidden"
    actions = 1 if hidden else 2
    check(keys == ["none"] + ["z", "enter", "enter", "down", "enter", "enter", "enter"] * actions and
          counts[0x190ac] == counts[0x16c57] == actions and counts.get(0x194e3, 0) == (0 if hidden else 2),
          "incomplete chest sequence")
    samples = {r["step"]: r["data"] for r in record["samples"]}
    settlements = [samples[-1], *(samples[7 * i] for i in range(1, actions + 1))]
    if hidden:
        check(bytes.fromhex(settlements[-1]["flags"])[3] == 1 and
              193 in bytes.fromhex(settlements[-1]["actors"])[11:26:2], "missing hidden item")
    else:
        expected = [750, 3750, 6750] if record["scenario"]["name"] == "loot-empty-last" else [750, 750, 5750]
        check([row["gold"] for row in settlements] == expected, "unconfirmed empty chest reward")
    steps, blocks = [], {}
    locations = [f"{d['turn']}/{d['cursor'][0]}/{d['cursor'][1]}" for d in settlements]
    for index, (prev, current) in enumerate(zip(locations, locations[1:])):
        offset = 5 + index * 7
        steps += [f"field/{prev}/0=Z", f"field/{current}/0=ENTER", f"summary/{current}/1=ENTER",
                  f"field/{current}/3=DOWN", f"field/{current}/3=ENTER"]
        # 收起选择按钮后保留最后一次选择框重绘的地图。在单位步态与原版同相时确认。
        waits = (64, 16) if hidden else ((50, 50), (23, 50))[index]
        for i, point in enumerate(("choice", "notice")):
            prefix = f"{point}/{current}/3="
            start = len(steps)
            steps += [prefix + "IDLE"] * waits[i] + [prefix + "ENTER"]
            blocks[f"step{offset + i:04d}"] = range(start, len(steps))
    blocks["end"] = range(len(steps), len(steps) + 71)
    steps += [f"field/{locations[-1]}/0=IDLE"] * 70 + [f"field/{locations[-1]}/0=END"]
    log = run("continue", *steps)
    check_log(log, steps, [])
    treasure = [line.split()[2:] for line in log.splitlines() if line.startswith("field treasure ")]
    check(treasure == [[str(d["gold"]), str(d["message"]), d["flags"]] for d in settlements],
          "wrong gold, message number or chest state")
    check(field_snapshots(log) == [actor_rows(d) for d in settlements], "different units after chest")
    frames = {}
    for label, block in blocks.items():
        expected = image(folder, record, label, "RGBA")
        matched = next((i for i in block if digest(wd / f"{i:03d}.rgba") == expected), None)
        check(matched is not None, f"different loot frame {label}")
        frames[label] = matched
    return dict(frames=frames, balances=[r["gold"] for r in settlements], actors=settlements[-1]["count"])


def list_navigation(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    cfg = record["scenario"]
    keys = [pulses(t)[0][0].upper() for t in cfg["route"]]
    first = record["samples"][0]["data"]
    check(all(row["data"]["actors"] == first["actors"] for row in record["samples"]), "unexpected action")
    if cfg["name"] == "inventory-navigate":
        prefix = ["NONE", "Z", "ENTER", "ENTER", "ENTER", "ENTER"]
        selector, menu, listing = 0x1b9de, "field/1/7/14/10", "list/1/7/14/11"
        steps = ["field/1/8/15/0=Z", "field/1/7/14/0=ENTER", "summary/1/7/14/1=ENTER",
                 "field/1/7/14/3=ENTER"]
        steps += [menu + "=IDLE"] * 17 + [menu + "=ENTER"]
    else:
        prefix = ["ENTER", "ENTER", "LEFT", "ENTER"]
        selector, menu, listing = 0x1d51d, "field/1/7/16/3", "list/1/7/16/8"
        steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", menu + "=LEFT"]
        # 列表保留底图的边缘。打开前在命令栏等待下方单位的下一步态。
        steps += [menu + "=IDLE"] * 4 + [menu + "=ENTER"]
    check(keys[:len(prefix)] == prefix and keys[-1] == "ESC" and
          counts[selector] == counts[0x16c57] == len(keys) - len(prefix), "incomplete list")
    commands, expected = steps.copy(), {}
    for index, key in enumerate([*keys[len(prefix):], "END"], len(prefix)):
        i = len(steps)
        point = listing if index < len(keys) else menu
        steps.append(f"{point}={key}")
        with Image.open(folder / f"step{index-1:04d}.png") as frame:
            expected[i] = frame.convert("RGBA").tobytes()
        commands.append(f"{steps[-1]}@{zlib.crc32(expected[i]):08x}")
    log = run("continue", *commands)
    check_log(log, steps, [])
    check(field_snapshots(log)[0] == actor_rows(first), "wrong list party")
    for i, raw in expected.items():
        check((wd / f"{i:03d}.rgba").read_bytes() == raw, f"wrong list selection at {i}")
    return dict(frames=len(expected), selections=counts[selector])


def growth(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    learn = record["scenario"]["name"] == "spell-learn"
    thirty = record["scenario"]["name"] == "spell-thirty"
    notices = 6 if learn or thirty else 5
    check(counts[0x1e529] == 5 and counts[0x16c57] == notices + 1 and counts.get(0x1d79c, 0) == int(learn),
          "wrong growth or learning branch")
    samples = {row["step"]: row["data"] for row in record["samples"]}
    first, last = samples[-1], samples[6 + notices]
    steps = ["field/1/7/16/0=ENTER", "summary/1/7/16/1=ENTER", "field/1/7/16/3=LEFT",
             "field/1/7/16/3=ENTER", "list/1/7/16/8=ENTER", "field/1/7/15/9=ENTER"]
    blocks = []
    # 升级提示和后续五项成长共用眨眼随机流。只增加正式等键轮，逐次核对按键前的状态。
    for i in range(notices):
        start = len(steps)
        steps += ["notice/1/7/15/0=IDLE"] * (150 if i == 0 else 62) + ["notice/1/7/15/0=ENTER"]
        blocks.append(range(start, len(steps)))
    after = len(steps)
    steps += ["field/1/7/15/0=IDLE"] * 90 + ["field/1/7/15/0=END"]
    log = run("continue", *steps)
    check_log(log, steps, [])
    rng = [int(x) for x in re.findall(r"field random (\d+)", log)]
    check(len(rng) == len(steps) and rng[0] == first["rng"] and rng[after] == last["rng"],
          "wrong random stream before or after growth")
    check(field_snapshots(log) == [actor_rows(first), actor_rows(last)], "wrong growth or combat stats")
    levels = [(int(n), int(lv), mask) for n, lv, mask in re.findall(r"field growth (\d+) (\d+) ([0-9a-f]+)", log)]
    check(levels == [(n, raw[33], raw[26:31].hex()) for data in (first, last)
                     for n, (raw,) in enumerate(iter_unpack("80s", bytes.fromhex(data["actors"])))],
          "wrong level or learned spells")
    unit = bytes.fromhex(last["actors"])[STRIDE:2 * STRIDE]
    if thirty:
        initial = bytes.fromhex(first["actors"])[STRIDE:2 * STRIDE]
        check(counts[0x1e4ff] == 1 and (initial[33], initial[60]) == (29, 98) and
              (unit[33], unit[60]) == (30, 0), "incorrect level 30 reward")
    else:
        check((unit[33], unit[60], unit[26] & 2) == ((9, 1, 2) if learn else (99, 0, 0)), "incorrect reward")
    for i, block in enumerate(blocks):
        check(rng[block.stop - 1] == samples[6 + i]["rng"], f"different random state at notice {i}")
        with Image.open(folder / f"step{6 + i:04d}.png") as frame:
            target = frame.convert("RGBA").crop((0, 112, 320, 200)).tobytes()
        check(any((wd / f"{j:03d}.rgba").read_bytes()[112 * 320 * 4:] == target for j in block),
              f"wrong reward message {i}")
    end = image(folder, record, "end", "RGBA")
    check(any(digest(wd / f"{i:03d}.rgba") == end for i in range(after, len(steps))), "different post-level frame")
    return dict(level=unit[33], experience=unit[60], spells=unit[26:31].hex(), rolls=counts[0x4ebe3],
                notices=notices, end=end)


def recruit_unwritten(home, save):
    # field_unit_stage_template_append @0x10c50 追加的 8 号单位被 0x11506 整条复制到名册。
    # 用本次模板和两种填充值执行原码，先证实哪些字节确实没被读写。
    from ida.verify_f1_boundaries import machine
    from original_trace import original

    image_bytes, _ = original("fd2", home / "FD2.EXE")
    cpu, put, run, (_, _, meta, placement) = machine(image_bytes)
    start = 0x83 + 22 * 26
    template = bytes(decode_save(save)[start:start + 26])
    check(template[1] == 8, "wrong reinforcement")
    cpu.mem_write(meta, bytes(0x83) + template)
    cpu.mem_write(placement, (22 << 16 | 4 << 32).to_bytes(6, "little"))
    for fill in (0xa5, 0x5a):
        put(0x53beb, 0)
        cpu.mem_write(0x53afa, b"\x01")
        probe = run(0x10c50, [0, 0], preload=fill)
        holes = set(range(STRIDE)) - set(probe["writes"])
        check(holes == set(range(40, 49)) and not holes.intersection(probe["reads"])
              and probe["record"][40:49] == bytes([fill]) * 9 and probe["record"][8] == 8,
              "different FD2 constructor writes")
    return holes


def prepare_cancel(run, folder, record, wd, save, counts):
    cfg = record["scenario"]
    title = cfg["name"] == "town-cancel-slot"
    save.write_bytes((folder / "fixture.sav").read_bytes())
    keys = [pulses(t)[0][0].upper() for t in cfg["route"] if not isinstance(t, int)]
    if title:
        check(keys == ["DOWN", "ENTER", "DELETE", "ESC", "ESC", "ESC"] and
              counts[0x29d0a] == counts[0x260a9] == counts[0x25e8d] == 1 and counts[0x29bcb] == 2,
              "wrong empty slot or cancellation")
        keys = keys[:3]
        points = ["prepare/0/-1/-1/0"] * 3 + ["title/0"]
        labels = ["step0000", "step0001", "step0002", "end"]
    else:
        stage = record["samples"][1]["data"]["stage"]
        points = ["prepare/0/-1/-1/0", "town/0", "town/1", "town/2", "confirm/0"]
        if stage == 18:
            check(counts[0x2b301] == counts[0x2b736] == counts[0x2b0b3] == 1, "wrong deployment cancellation")
            points += ["deploy/0", "town/2", "confirm/0"]
        elif stage == 16:
            check(counts[0x2b2d2] == counts[0x2b344] == 1 and
                  bytes.fromhex(record["samples"][1]["data"]["roster"])[5 * STRIDE + 8] == 18,
                  "missing optional member check")
        else:
            check(stage == 20 and counts[0x2b30e] == counts[0x2b380] == 1, "missing required deploy member")
        points += [f"deploy/{n}" for n in range(15)] + ["confirm/0", "town/2"]
        check(len(points) == len(keys) + 1 and counts[0x2b723] == 15, "wrong deployment keys")
        labels = [f"step{i:04d}" for i in range(len(points) + 1) if i != len(points) - 2]
    steps, commands, frames = [], [], {}
    for i, (point, key, label) in enumerate(zip(points, [*keys, "END"], labels, strict=True)):
        steps.append(f"{point}={key}")
        with Image.open(folder / f"{label}.png") as png:
            pixels = png.convert("RGBA").tobytes()
        commands.append(steps[-1] + f"@{zlib.crc32(pixels):08x}")
        frames[i] = checksum(pixels)
    log = run("title-back" if title else "prepare", *commands)
    check_log(log, steps, [])
    for i, value in frames.items():
        check(digest(wd / f"{i:03d}.rgba") == value, f"different prepared frame {i}")
    if title:
        check(frames[3] == image(folder, record, "title", "RGBA") and "prepare load:" not in log,
              "empty slot applied")
        return dict(frames=frames, returned=True)
    first, last = (bytes.fromhex(record["samples"][i]["data"]["roster"]) for i in (1, -1))
    check(len(first) == len(last) == 17 * STRIDE and (wd / "party.bin").read_bytes() == last and
          (first == last if stage in (16, 18) else last[STRIDE+8] == 21 and first[STRIDE+8] == 9),
          "wrong party after cancelling departure")
    return dict(frames=frames, roster_bytes=len(last))


def intro_item(run, folder, record, wd, save, counts):
    # sub_33AF1 @0x33b3f 搜索出战前 16 人携带的 100 号物品，额外对白结束才经过 0x33b70。
    save.write_bytes((folder / "fixture.sav").read_bytes())
    party = record["samples"][-1]["data"]
    units = bytes.fromhex(party["roster"])
    check(party["stage"] == 26 and party["count"] == 27 and units[10:12] == bytes([0, 100]) and
          record["frames"][-1]["state"][:5] == [26, 1, 63, 17, 34] and
          all(counts[pc] == 1 for pc in (0x33af1, 0x24b14, 0x33b6b, 0x33b70, 0x33b92)) and
          [counts[pc] for pc in (0x2b67f, 0x16c57, 0x10c50)] == [15, 4, 47], "wrong item 100 deployment")
    points = ["prepare/0/-1/-1/0", "town/0", "town/1", "town/2", "confirm/0"]
    points += [f"deploy/{i}" for i in range(15)] + ["confirm/0"]
    keys = ["ENTER", "LEFT", "LEFT"] + ["ENTER"] * 18
    # 只统计到停止点的按键。移镜时原版清空键盘队列，SDL 按实际到达的对白等键点投递。
    check(record["frames"][-2]["name"] == "step0027" and
          [pulses(t)[0][0].upper() for t in record["scenario"]["route"][:28] if not isinstance(t, int)] ==
          keys + ["ENTER"] * 5, "wrong stage 26 entry input")
    labels = [f"step{i:04d}" for i in (*range(20), 21)]
    steps = [f"{point}={key}" for point, key in zip(points, keys, strict=True)]
    commands = steps.copy()
    for i, label in enumerate(labels):
        with Image.open(folder / (label + ".png")) as png:
            commands[i] += f"@{zlib.crc32(png.convert('RGBA').tobytes()):08x}"
    dialogs = ["dialog=ENTER"] * 3 + ["dialog=END"]
    log = run("deploy", *commands, *dialogs)
    check_log(log, steps + dialogs, ["prepare load: slot=0 stage=26 roster=27 title=1"])
    labels.extend(["step0024", "step0025", "step0026", "end"])
    frames = [digest(wd / f"{i:03d}.rgba") for i in range(len(labels))]
    check(frames == [image(folder, record, label, "RGBA") for label in labels] and
          (wd / "party.bin").read_bytes() == units, "different stage 26 deployment, dialogue or roster")
    return dict(roster_bytes=len(units), frames=frames, dialogues=len(dialogs))


def deploy_wave(run, folder, record, wd, save, counts):
    # sub_336A0 @0x336a0 在第 1 组增援之后才返回。sub_33E3C @0x33e3c 还要等七次移位。
    save.write_bytes((folder / "fixture.sav").read_bytes())
    first, last = record["samples"][-1]["data"], record["frames"][-1]["state"]
    stage = first["stage"]
    members, choices, dialogs, spawns, actors, x, y = {
        22: (25, 15, 41, 26, 42, 19, 35),
        24: (17, 19, 25, 46, 62, 7, 43),
        29: (30, 19, 29, 7, 27, 22, 23),
    }[stage]
    keys = [pulses(t)[0][0] for t in record["scenario"]["route"] if not isinstance(t, int)]
    moves = [(0, "LEFT"), (15, "UP"), (5, "DOWN"), (15, "RIGHT")] if stage == 24 else []
    prefix = ["enter", "esc"] + [key.lower() for _, key in moves]
    check(keys[:len(prefix)] == prefix and set(keys[len(prefix):]) == {"enter"} and
          [counts[p] for p in (0x19953, 0x2b67f, 0x16c57, 0x10c50)] == [2, choices, dialogs, spawns] and
          (stage != 29 or counts[0x33f78] == 7) and last[:5] == [stage, 1, actors, x, y], "wrong deployment")
    steps = ["prepare/0/-1/-1/0=ENTER", "confirm/0=ESC"]
    steps += [f"deploy/{i}={key}" for i, key in moves]
    steps += [f"deploy/{i}=ENTER" for i in range(choices - len(moves))] + ["confirm/0=ENTER"]
    steps += ["dialog=ENTER"] * dialogs
    if stage == 29:
        # 云层、色带和步态的时钟分别推进。在最后一句对白等键，不改变单位和实发操作。
        steps[-1:-1] = ["dialog=IDLE"] * 13
    after = len(steps)
    steps += [f"field/1/{x}/{y}/0=IDLE"] * 64 + [f"field/1/{x}/{y}/0=END"]
    commands = steps.copy()
    frames = ["ready", "step0001", *(f"step{i:04d}" for i in range(3, 3 + choices)), f"step{4 + choices:04d}"]
    for i, label in enumerate(frames):
        with Image.open(folder / f"{label}.png") as png:
            commands[i] += f"@{zlib.crc32(png.convert('RGBA').tobytes()):08x}"
    if stage in (24, 29):
        with Image.open(folder / "end.png") as png:
            commands[-1] += f"@{zlib.crc32(png.convert('RGBA').tobytes()):08x}"
    log = run("deploy", *commands)
    check_log(log, steps, [f"prepare load: slot=0 stage={stage} roster={members} title=1"])
    snapshots = field_snapshots(log)
    check(first["count"] == members and
          (wd / "party.bin").read_bytes() == bytes.fromhex(first["roster"]) and
          len(snapshots) == 1 and len(snapshots[0]) == last[2], "wrong starting roster or reinforcements")
    hashes = [digest(wd / f"{i:03d}.rgba") for i in range(len(steps))]
    check(hashes[:len(frames)] == [image(folder, record, f, "RGBA") for f in frames],
          "different deployment selections")
    matched = [f["name"] for f in record["frames"] if f["state"][2] and
               image(folder, record, f["name"], "RGBA") in hashes[len(frames):after]]
    panels = {}
    if stage == 29:
        # 对话框以外的云层会继续轮转。分开核对上、下方的整块文字和立绘。
        for step, index, top in ((42, 31, 112), (73, 43, 112), (82, 47, 4)):
            with Image.open(folder / f"step{step:04d}.png") as png:
                rect = (5, top, 315, top + 82)
                target = png.convert("RGBA").crop(rect).tobytes()
            frame = Image.frombytes("RGBA", (320, 200), (wd / f"{index:03d}.rgba").read_bytes())
            check(frame.crop(rect).tobytes() == target, f"different deployment dialogue at {step}")
            panels[step] = checksum(target)
    end = image(folder, record, "end", "RGBA")
    check((matched or panels) and end in hashes[after:], "different intro or battlefield")
    return dict(actors=last[2], selections=choices - len(moves), roster_bytes=members * STRIDE, dialogues=dialogs,
                deployment_frames=len(frames), matched=matched, panels=panels, end=end)


def victory_hotel(run, folder, record, wd, save, counts):
    """序章胜利后留在同一会话，旅馆第一次拒绝退出，第二次确认。"""
    save.write_bytes((folder / "fixture.sav").read_bytes())
    check(record["loaded"]["state"][:5] == [0, 1, 12, 8, 15] and record["frames"][-1]["state"][0] == 1 and
          all(counts[pc] == 1 for pc in (0x25e23, 0x11506, 0x25e2a, 0x294d2, 0x25e59)) and
          counts[0x16c57] == 15 and counts[0x19953] == counts[0x2942e] == 2, "wrong victory or hotel exit")
    steps = ["field/1/8/15/0=Z", "field/1/7/14/0=ENTER", "summary/1/7/14/1=ESC"] + ["dialog=ENTER"] * 15
    commands = steps.copy()
    route = record["scenario"]["route"]
    check(len(route) == 26 and [pulses(t)[0][0] for t in route if not isinstance(t, int)] ==
          ["z", "enter", "esc"] + ["enter"] * 16 + ["left", "enter", "right", "enter", "enter", "enter"],
          "different victory or hotel inputs")
    labels = {}
    # 等待原版第 7、10、15 步的翻页箭头或眨眼相位。
    for i in (7, 10, 15):
        with Image.open(folder / f"step{i:04d}.png") as png:
            commands[i] += f"@{zlib.crc32(png.convert('RGBA').tobytes()):08x}"
    for j, point in enumerate(prepare_points("hotel-quit")[1:], 18):
        key = pulses(record["scenario"]["route"][j + 1])[0][0].upper()
        labels[len(steps)] = f"step{j:04d}"
        steps.append(f"{point}={key}")
        with Image.open(folder / f"step{j:04d}.png") as png:
            commands.append(f"{steps[-1]}@{zlib.crc32(png.convert('RGBA').tobytes()):08x}")
    log = run("victory-quit", *commands)
    check_log(log, steps, ["field battle: victory, stage=0", "settlement 4 1 1 4 0", "game exited"])
    for i, label in labels.items():
        check(digest(wd / f"{i:03d}.rgba") == image(folder, record, label, "RGBA"), f"wrong hotel frame {i}")
    matched = []
    for i in range(3, 18):
        # 对话框外的单位仍在原地踏步。按顺序逐页比较全部文字，另记整帧命中。
        rect = (88, 118, 311, 183) if i in (3, 6, 9, 10, 11, 14, 17) else (9, 7, 231, 71)
        with Image.open(folder / f"step{i:04d}.png") as png:
            expected = png.convert("RGBA")
        actual = Image.frombytes("RGBA", (320, 200), (wd / f"{i:03d}.rgba").read_bytes())
        check(actual.crop(rect).tobytes() == expected.crop(rect).tobytes(), f"different victory dialogue {i}")
        if actual.tobytes() == expected.tobytes():
            matched.append(i)
    check({6, 7, 8, 10, 14, 15, 16} <= set(matched), "missing victory dialogue frames")
    return dict(frames=labels, matched=matched, dialogues=15, exited=True)


def victory_handoff(run, folder, record, wd, save, counts):
    """第 21 关结算、同槽保存、部署和第 22 关增援在同一个游戏会话内完成。"""
    save.write_bytes((folder / "fixture.sav").read_bytes())
    check(record["loaded"]["state"][:5] == [21, 8, 79, 21, 16] and
          record["frames"][-1]["state"][:5] == [22, 1, 42, 19, 35] and
          [counts[p] for p in (0x245d3, 0x11506, 0x26336, 0x25e2f, 0x338bf, 0x25e54)] == [1] * 6 and
          [counts[p] for p in (0x16c57, 0x19953, 0x297f7, 0x2b67f, 0x10c50)] == [56, 2, 3, 15, 26],
          "incomplete campaign handoff")
    keys = [pulses(t)[0][0] for t in record["scenario"]["route"] if not isinstance(t, int)]
    check(keys[:85] == ["z", "enter", "esc"] + ["enter"] * 81 + ["esc"] and set(keys[85:]) == {"enter"},
          "different campaign handoff inputs")
    steps = ["field/8/21/16/0=Z", "field/8/21/16/0=ENTER", "summary/8/21/16/1=ESC"]
    steps += ["dialog=ENTER"] * 15 + ["confirm/0=ENTER"] + ["prepare/0/-1/-1/0=ENTER"] * 3
    slot = len(steps)
    steps += ["prepare/0/-1/-1/0=ESC"] + [f"deploy/{i}=ENTER" for i in range(15)] + ["confirm/0=ENTER"]
    entry = len(steps)
    steps += ["dialog=ENTER"] * 41 + ["field/1/19/35/0=END"]
    commands = steps.copy()
    labels = {slot: "step0085", entry - 1: "step0102", len(steps) - 1: "end"}
    labels.update({slot + 1 + i: f"step{86 + i:04d}" for i in range(15)})
    for i, label in labels.items():
        with Image.open(folder / (label + ".png")) as frame:
            commands[i] += f"@{zlib.crc32(frame.convert('RGBA').tobytes()):08x}"
    log = run("handoff", *commands)
    check_log(log, steps, ["field battle: victory, stage=21", "settlement 4 1 22 22 0"])
    check(log.count("prepare save: slot=0 stage=22 roster=22") == 3, "wrong handoff save count")
    for i, label in labels.items():
        check(digest(wd / f"{i:03d}.rgba") == image(folder, record, label, "RGBA"), f"handoff mismatch {i}")
    samples = {s["step"]: s["data"] for s in record["samples"]}
    for step, filename in ((84, "party.bin"), (101, "deployed.bin")):
        check(samples[step]["stage"] == samples[step]["count"] == 22 and
              (wd / filename).read_bytes() == bytes.fromhex(samples[step]["roster"]), f"wrong roster at {step}")
    check(len(field_snapshots(log)[-1]) == 42, "wrong deployment after handoff")
    return dict(frames=labels, roster_bytes=22 * STRIDE, saves=3, dialogues=56, save_sha256=digest(save))


def watch_credits(run, folder, record, wd, steps, counts):
    # sub_31C49 @0x31e48 把倒数第二张卡映射到槽 0，最后的槽 1 在第 220 帧换文字。
    # 人物卡期间有键时原版会把 j 置为 1，最后一页剧情对白后不再发送按键。
    route = record["scenario"]["route"]
    check(len(route) > 69 and all(isinstance(t, int) for t in route[69:]) and
          counts[0x31e2c] == 21 and counts[0x31e4c] == 19 and counts[0x31e48] == counts[0x31e3d] == 1 and
          counts[0x321ae] == 20 * 221 + 441, "skipped or incomplete credits")
    cards = (91, 100, 109, 118, 127, 136, 146, 155, 164, 174, 183, 192, 201, 210, 219,
             228, 237, 246, 255, 265, 275, 285)
    with (wd / "turn.txt").open("w", encoding="ascii") as out:
        print(len(steps) - 1, 0, file=out)
        for i in cards:
            with Image.open(folder / f"step{i:04d}.png") as png:
                print(f"{zlib.crc32(png.convert('RGBA').tobytes()):08x}", file=out)
    log = run("credits", *steps)
    matches = {}
    for index, frame in re.findall(r"^turn (\d+) (\d+)$", log, re.M):
        i = cards[int(index)]
        check(digest(wd / f"turn-{int(index):03d}.rgba") == image(folder, record, f"step{i:04d}", "RGBA"),
              f"wrong credit frame at {i}")
        matches[i] = int(frame)
    check(list(matches) == list(cards) and len(set(matches.values())) == len(cards),
          f"wrong credit order or missing cards: {matches}")
    return log, matches


def victory(run, home, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    first, final = (record["samples"][i]["data"] for i in (0, -1))
    stage, turn, actors, x, y = record["loaded"]["state"][:5]
    keys = [pulses(t)[0][0] for t in record["scenario"]["route"] if not isinstance(t, int)]
    check(keys[:3] == ["z", "enter", "esc"] and set(keys[3:]) == {"enter"}, "changed victory inputs")
    target = next(f["state"] for f in record["frames"] if f["name"] == ("step0001" if stage == 28 else "step0000"))
    dialogs = counts[0x16c57]
    check(stage == first["stage"] and dialogs == {1: 30, 20: 42, 23: 13, 26: 31, 28: 42, 29: 85}[stage],
          "wrong victory dialogue count")
    # 第 23 关的背景由 sub_24D22 按时钟轮转，战场空等至滚动和步态同相再开始操作。
    steps = [f"field/{turn}/{x}/{y}/0=IDLE"] * (25 if stage == 23 else 0)
    steps += [f"field/{turn}/{x}/{y}/0=Z", f"field/{turn}/{target[3]}/{target[4]}/0=ENTER",
              f"summary/{turn}/{target[3]}/{target[4]}/1=ESC"]
    dialog_start = len(steps)
    steps += ["dialog=ENTER"] * dialogs
    responses = [f"field battle: victory, stage={stage}"]
    if stage in (26, 29):
        terminal = 0x25462 if stage == 26 else 0x25975
        check(final["stage"] == (26 if stage == 26 else 30) and counts[terminal] > 1 and 0x11506 not in counts,
              "not terminal")
        if stage == 29:
            check(all(counts[pc] == 1 for pc in (0x25757, 0x25970, 0x31529, 0x31bde)) and
                  not counts.get(0x25462) and final["count"] == first["count"] == 31, "wrong final cast")
        steps.append("terminal=END")
        responses.append(f"settlement 2 0 0 {final['count']} 0")
    else:
        check(final["stage"] == stage + 1 and counts[0x11506] == 1, "missing roster sync")
        responses.append(f"settlement 4 1 {stage + 1} {final['count']} {final['gold']}")
        if stage in (1, 20):
            if stage == 1:
                check(actors == 27 and counts[0x112a5] == 1 and 0x1c220 not in counts, "wrong villager branch")
            else:
                party = bytes.fromhex(final["roster"])
                items = [party[i+1] for unit in range(final["count"])
                         for i in range(unit * STRIDE + 10, unit * STRIDE + 26, 2) if not party[i] & 128]
                check(counts[0x24336] == 1 and counts[0x112a5] == 2 and final["count"] == first["count"] + 2
                      and items.count(100) == 1 and not set(items).intersection(range(209, 215)),
                      "incomplete item exchange or recruits")
            steps += ["town/0=IDLE"] * 42 + ["town/0=END"]
        else:
            check(counts[0x2968d] == 1 and 0 < counts[0x297f7] < 10 and "result.sav" in record["files"],
                  "missing slot save")
            steps += ["confirm/0=ENTER"] + ["prepare/0/-1/-1/0=ENTER"] * counts[0x297f7] + ["prepare/0/-1/-1/0=END"]
            responses += [f"prepare save: slot=0 stage={stage + 1} roster={final['count']}"] * counts[0x297f7]
    if record["scenario"]["name"] == "victory-credits-26":
        log, credits = watch_credits(run, folder, record, wd, steps, counts)
    else:
        log, credits = run("victory", *steps), {}
    check_log(log, steps, responses)
    party = (wd / "party.bin").read_bytes()
    expected = bytes.fromhex(final["roster"])
    ignored = set()
    if stage == 1:
        check(final["count"] == first["count"] + 1 and expected[-STRIDE + 8] == 8, "missing recruit")
        ignored = {len(expected) - STRIDE + i for i in recruit_unwritten(home, save)}
    check(len(party) == len(expected) and all(a == b or i in ignored for i, (a, b) in enumerate(zip(party, expected))),
          "victory roster mismatch")
    frames = {digest(wd / f"{i:03d}.rgba"): i for i in range(dialog_start, dialog_start + dialogs)}
    matched = {}
    for fr in record["frames"][2:-1]:
        h = image(folder, record, fr["name"], "RGBA")
        if h in frames:
            matched[fr["name"]] = frames[h]
    end = image(folder, record, "end", "RGBA")
    check(matched and digest(wd / f"{len(steps) - 1:03d}.rgba") == end, "victory dialogue or end frame differs")
    if stage == 29:
        check(dialog_start + dialogs - 2 in matched.values() and
              record["frames"][-2]["vga"] == record["frames"][-1]["vga"] and
              record["frames"][-1]["state"][0] == 30, "missing chapter 29 dialogue or terminal screen")
    return dict(stage=stage, next_stage=final["stage"], dialogues=dialogs, frames=matched, end=end, credits=credits,
                roster_bytes=len(party) - len(ignored), unwritten=sorted(ignored), saves=counts.get(0x297f7, 0))


def chapter(run, folder, record, wd):
    run("chapter")
    rgb = palette_frame(wd / "0.idx", (wd / "chapter.pal").read_bytes())
    check(record["frames"][-1]["state"][0] == 0 and rgb == image(folder, record, "end"), "wrong chapter")
    return dict(chapter=0, rgb=rgb)


def revive(run, home, folder, record, wd, save):
    # 以原版交接后的名册为起点，独立核验复活和扣款。战役交接本身不计入这项对照。
    rows = record["samples"]
    start, final = rows[1]["data"], rows[-1]["data"]
    party = bytes.fromhex(start["roster"])
    fallen = [i for i in range(start["count"]) if party[i * STRIDE + 64:i * STRIDE + 66] == b"\0\0"]
    check(fallen and start["count"] == final["count"], "unconfirmed casualties")
    plain = bytearray(decode_save(folder / "fixture.sav"))
    plain[0x8a3:0x8a3 + len(party)] = party
    pack_into("<BI", plain, META + 9, start["count"], start["gold"])
    pack_into("<I", plain, len(plain) - 4, sum(plain[:-4]))
    save.write_bytes(crypt(plain))
    log = run("revive", save)
    cost = [(int(i), int(n)) for i, n in re.findall(r"cost (\d+) (\d+)", log)]
    check([i for i, _ in cost] == fallen, "revived different units")
    remaining = start["gold"] - sum(n for _, n in cost)
    check(re.findall(r"gold (\d+)", log) == [str(final["gold"])] and max(0, remaining) == final["gold"],
          "revival balance mismatch")
    if remaining < 0:
        check(any(s["data"]["gold"] == remaining % 2**32 for s in rows[2:-1]), "unverified pre-clamp cost")
    check((wd / "roster.bin").read_bytes() == bytes.fromhex(final["roster"]), "revived party differs")
    result = dict(cost=cost, gold=final["gold"], roster_bytes=len(party))
    if record["scenario"]["name"] == "revive-after-10":
        pal = dict(iter_resources(home / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"][:768]
        label = f"step{rows[-1]['step']:04d}"
        guest = image(folder, record, label)
        matches = [i for i in range(3) if palette_frame(wd / f"{i}.idx", pal) == guest]
        check(matches, "wrong revival frame")
        result["frame"] = dict(label=label, phase=matches[0], rgb=guest)
    return result


def deployment(raw):
    # 空物品槽的编号和未写入的堆尾不决定部署。演示前十二人只设置策略低四位。
    check(len(raw) == 80 * STRIDE, "wrong demo size")
    units = bytearray(raw)
    for i in range(80):
        n = STRIDE * i
        units[n + 40:n + 49] = bytes(9)
        if i < 12:
            for slot in range(n + 10, n + 26, 2):
                if units[slot] & 128:
                    units[slot + 1] = 0
            units[n + 50:n + 52] = bytes(2)
            units[n + 52] &= 15
            units[n + 53:n + 55] = bytes(2)
            units[n + 61] = 0
    return units


def demo(run, record, counts, wd):
    skip = record["scenario"]["name"] == "demo-exit"
    frames = [e["data"] for e in record["samples"] if "actors" in e["data"]]
    check(frames and frames[0]["cursor"] == [0, 0] and not record["samples"][-1]["data"]["active"],
          "missing deployment or title return")
    slots = counts[0x2ad92]
    check(counts.get(0x2addf, 0) == int(skip) and counts[0x2adea] == (1 if skip else 2)
          and counts.get(0x2adcb, 0) == (0 if skip else 2), "unexpected demo termination")
    check((slots == counts[0x2adbd] == 9) if skip else (slots == 160 and counts[0x2ad84] == 2), "wrong slot loop")
    log = run("demo", str(slots if skip else 0))
    actual = deployment((wd / "actors.bin").read_bytes())
    check(actual == deployment(bytes.fromhex(frames[0]["actors"])), "demo units differ")
    # 跳过时末次取样的第九人还在行走。完整演示取双方交战前的第一次清行动位。
    acted = []
    for frame in frames:
        units = bytes.fromhex(frame["actors"])
        flags = [bool(unit & 128) for unit in units[5:12 * STRIDE:STRIDE]]
        if skip or (acted and not any(flags)):
            destination = units
            if not skip:
                break
        if any(flags):
            acted = flags
    check(acted and (sum(acted) == slots - 1 if skip else not any(flags)), "missing first wave")
    n = slots - 1 if skip else 12
    coords = [(int(i), int(x), int(y)) for i, x, y in re.findall(r"landing (\d+) (\d+) (\d+)", log)]
    check(coords[:n] == [(i + 1, *destination[i * STRIDE:i * STRIDE + 2]) for i in range(n)],
          "first wave landings differ")
    (passes, last, duels), = re.findall(r"end (\d+) (\d+) (\d+)", log)
    check((int(passes), int(last)) == ((2, slots) if skip else (0, 80)), "wrong SDL demo exit")
    return dict(actors=80, landings=n, guest_slots=slots, guest_ai=counts[0x2adbd], sdl_duels=int(duels))


# 只在实际打开的报价、菜单及交易完成页要求逐像素比对。同一操作内允许光标和菜单高亮换相。
SHOP_FRAMES = {
    "village-tab": (2, 3, 4, 5, 6, 7),
    "shop-preview": tuple(range(9, 18)),
    "shop-markers": (*range(9, 13), *range(14, 23)),
    "shop-stat": (*range(10, 24), 25, 26, 27),
    "shop-signed-mp": (*range(10, 24), 25, 26, 27),
    "church-inspect": (*range(8, 18), 20, 21),
    "shop-switch": (5, 6, 7, 8, 9, 13, 14, 15, 16, 18, 19, 20),
    # 试装页一次按键后保持 4 个空等。第 12、24 步可能停在 0x3d55a 整屏复制或
    # 0x56a19 图标解码中途。按每次输入后的整帧和返回命令后的连续四帧核对。
    "shop-armor": (*range(6, 12), *range(13, 24), 25, 26, 27, 28),
    "shop-scroll": (12, 15, 20, 21, 22, 23),
    "shop-sale": (11, 14, 15, 16),
    "shop-pass": (10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21),
    "church-pass": (8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19),
    "weapon-return": (5, 6, 7, 8, 9),
    "shop-credit": (8, 9, 10),
    "shop-blocked": (10, 14),
    "shop-secret": (7, 9, 12, 14, 18, 21),
    "shop-hidden-talk": (7, 8, 9, 12, 13, 14, 15, 16),
    "tavern-save-load": (4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16),
    "tavern-member": tuple(range(2, 12)),
    "tavern-chapter": tuple(range(2, 9)),
    "tavern-quit": (4, 7, 8, 9, 10, 11),
    "church-rank": (7, 8, 10, 11, 12, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26),
    "store-late": (6, 12, 18, 20, 23, 26, 27, 28, 30, 31, 33, 36, 42, 46),
}


def disc_pack(home, wd, number, *, ending=False):
    # sub_31210 @0x31522 检查盘号。只从已核验的数据轨读 PACK.VFS。
    from fdps.dump_cd_audio import load_cue, iso_files, read_mode1, verify_pack_disc

    disc = load_cue(home / f"CD/FDPS{number}.cue")
    folder = wd / "disc" if number == 1 else wd
    if folder != wd:
        folder.mkdir()
    target = folder / "PACK.VFS"
    files = ("PACK.VFS", "END.VID", "END.AUD") if ending else ("PACK.VFS",)
    with disc.image.open("rb") as source:
        entries = iso_files(source, disc.data_track, files)
        for name in files:
            with (folder / name).open("xb") as out:
                for block in read_mode1(source, *entries[name]):
                    out.write(block)
    verify_pack_disc(target, number)
    return digest(target)


def replay_frame_group(folder, labels, mode="RGB"):
    """同一操作内的整帧候选。CRC 仅供回放定位，返回后按完整摘要核对。"""
    frames = {}
    for label in labels:
        with Image.open(folder / (label + ".png")) as png:
            check(png.size == (320, 200), "wrong guest frame size")
            pixels = png.convert(mode).tobytes()
        frames.setdefault(checksum(pixels), (label, zlib.crc32(pixels)))
    check(frames, "missing reference frames")
    return frames


def replay_step_arg(key, delay, group):
    crcs = [crc for _, crc in group.values()]
    return f"{key}={delay},{crcs[0]},0" + "".join(f",{crc}" for crc in crcs[1:])


def first_save(run, home, folder, record, wd, save, counts):
    """从空存档开局。首次保存后的未写区另按两作的初始化规则检查。"""
    from guest_coverage.first_save import verify_first_save

    cfg = record["scenario"]
    fd2 = cfg["game"] == "fd2"
    route = cfg["route"]
    stops = [-1] + [i for i, t in enumerate(route) if not isinstance(t, int)] + [len(route)]
    keys = [pulses(route[i])[0][0] for i in stops[1:-1]]
    check(not save.exists() and keys == ["left", "enter", "enter", "left", "enter", "enter"],
          "unexpected first save input")
    groups = []
    for start, end in zip(stops[:-1], stops[1:], strict=True):
        labels = ("ready" if i == -1 else f"step{i:04d}" for i in range(start, end))
        groups.append(replay_frame_group(folder, labels, "RGBA" if fd2 else "RGB"))
    result = {}
    if fd2:
        check(counts[0x16c57] == 117 and counts[0x19e71] == counts[0x19fcd] == 1,
              "missing opening dialogue or first field save")
        steps = ["title/0=ENTER"] + ["dialog=ENTER"] * 117
        files, args = [], steps.copy()
        for i, (group, mode, key) in enumerate(zip(groups, (0, 0, 5, 5, 5, 5, 0), [*keys, "end"], strict=True)):
            files.append(wd / f"{len(steps):03d}.rgba")
            steps.append(f"{'choice' if i == 5 else 'field'}/1/{6 if i else 7}/14/{mode}={key.upper()}")
            args.append(steps[-1] + "@" + ",".join(f"{crc:08x}" for _, crc in group.values()))
        log = run("first-save", *args)
        check_log(log, steps, [])
        check(digest(wd / "000.rgba") == image(folder, record, "title", "RGBA"), "different empty FD2 title")
        result["pages"] = 117
    else:
        check(counts[0x20e8c] == counts[0x14ed8] == counts[0x1512a] == 1,
              "missing FDPS opening or first field save")
        result["pack_sha256"] = disc_pack(home, wd, 1)
        # 只在同一按键与下一键之间找整帧，保留默认确认按钮和返回战场的检查。
        args = [f"0,{next(iter(groups[0].values()))[1]}"]
        for key, delay, group in zip(keys, (2150, 10700, 15300, 11100, 10000, 11900), groups[1:], strict=True):
            args.append(replay_step_arg("Return" if key == "enter" else key, delay, group))
        log = run("first-save", *args)
        check("opening 113 0 1 23 16 16" in log.splitlines(), "wrong FDPS opening")
        rows = [list(map(int, s.split()[1:])) for s in log.splitlines() if s.startswith("state ")]
        check([row[0] for row in rows] == list(range(-1, 6)) and
              [row[7] for row in rows] == [0, 0, 4, 5, 5, 11, 0], "wrong first save menu")
        files = [wd / f"step{i}.rgb" for i in range(-1, 6)]
        active = decode_save(save)[UNITS:UNITS + 23 * STRIDE]
        for row in rows:
            data = record["samples"][int(row[0] >= 0)]["data"]
            check(row[1:5] == [data[k] for k in ("gold", "count", "tiles", "detail")] and
                  [v * 24 for v in row[5:7]] == data["cursor"] and
                  (wd / f"step{row[0]}.bin").read_bytes() == active, "wrong first field state")
        result["pages"] = 113
    result["frames"] = {}
    for i, (group, file) in enumerate(zip(groups, files, strict=True)):
        check(file.is_file() and digest(file) in group, f"first save frame {i} differs")
        result["frames"][group[digest(file)][0]] = digest(file)
    result.update(verify_first_save(cfg["game"], home, folder, save, record))
    return result


def opening_return(run, home, folder, record, wd, save, counts):
    name = record["scenario"]["name"]
    route = record["scenario"]["route"]
    village = name != "opening-return"
    direct, disc = False, 1
    last = record["frames"][-1]["state"]
    check(counts[0x20c60] == counts[0x20e8c] == 1, "missing chapter")
    if village:
        save.write_bytes((folder / "fixture.sav").read_bytes())
        check(route[:4] == [2450, ["u", 75, 5471], ["e", 75, 8200], ["e", 75, 3100]] and
              all(key == ["e", 75, 390 if name == "depart-19" and i == 86 else 1190]
                  for i, key in enumerate(route[4:], 4)), "wrong village departure")
    if name.startswith("depart-"):
        stage = int(name.removeprefix("depart-"))
        direct = stage in (16, 17, 21, 22, 26, 27, 28, 29)
        disc = 1 if stage < 18 else 2
        # 手工槽的关号、剧本分派入口、原版交还的战场三方都必须一致。
        slot = SLOT_BASE + 2 * SLOT_STRIDE + ROSTER_SIZE
        check(decode_save(save)[slot] == last[0] == stage and last[1] == 1 and 0 < last[2] <= 96 and
              counts[record["scenario"]["required"][0]] == counts[0x21650] == 1,
              "wrong stage or deployment script")
        expected = [stage, 1, last[2], last[3] // 24, last[4] // 24]
        script = "script 0 0 0"
        chapter = record["frames"][-3]["name"]
    elif name == "village-orders":
        check(counts[0x1ff60] == 9 and counts[0x21d9f] == counts[0x10010] == 1, "missing scripted order")
        chapter, expected, script = "step0040", [14, 1, 53, 3, 21], "script 0 1 1"
    elif name == "village-rooms":
        check(counts[0x1ff60] == 13 and counts[0x22600] == counts[0x22743] == counts[0x21937] == 1,
              "missing room selection or spawn")
        chapter, expected, script = "step0084", [11, 1, 10, 7, 9], "script 1 0 0"
    else:
        check(counts[0x1ff60] == 36 and set(route) == {"enter"}, "wrong opening script")
        chapter, expected, script = record["frames"][-3]["name"], [0, 1, 23, 16, 16], "script 0 0 0"
    check(last[:5] == expected[:3] + [v * 24 for v in expected[3:]], "missing first player turn")
    targets = []
    frames = {frame["name"]: frame["file"] for frame in record["frames"]}
    labels = [chapter, "end"] + (["step0001" if direct else "step0002"] if village else [])
    for label in labels:
        with Image.open(folder / frames[label]) as png:
            check(png.size == (320, 200), "wrong opening frame size")
            targets.append(png.convert("RGB").tobytes())
    pack = disc_pack(home, wd, disc)
    hashes = [str(zlib.crc32(raw)) for raw in targets]
    log = run("opening-2" if disc == 2 else "opening", ",".join(hashes[:2]), *hashes[2:],
              *(["direct"] if direct else []))
    pages, *actual = list(map(int, next(row.split()[1:] for row in log.splitlines() if row.startswith("opening "))))
    check(actual == expected and script in log.splitlines() and (pages > 0 if village else pages == 113),
          "wrong opening pages or deployment")
    for i, raw in enumerate(targets):
        check((wd / f"step{i}.rgb").read_bytes() == raw, f"different opening at {i}")
    return dict(pages=pages, pack_sha256=pack, frames=list(map(checksum, targets)),
                checkpoints=labels, stage=last[0], actors=last[2], cursor=last[3:5])


def ending_movie(run, home, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    short = record["scenario"]["name"] == "ending-short"
    leave = record["scenario"]["name"] == "ending-return"
    if leave:
        check(record["scenario"]["exit"] and counts[0x21650] == 1 and counts[0x30f40] == 2 and
              all(counts[pc] == 1 for pc in (0x3b97c, 0x1ba40, 0x1bb5b, 0x1c263, 0x3b981, 0x31231, 0x31238))
              and not counts.get(0x3baca), "missing WIN26 ending return")
    elif short:
        check(counts[0x21650] == 1 and all(counts[pc] == 1 for pc in (0x3b97c, 0x1ba40, 0x1bb5b)),
              "missing WIN26 cast skip")
    else:
        check(record["frames"][-1]["state"][:3] == [64, 1, 16] and counts[0x21650] == 2 and
              all(counts[pc] == 1 for pc in (0x1ba40, 0x1c1bb, 0x1c263, 0x3baca)), "missing final cast or epilogue")
    pack = disc_pack(home, wd, 2, ending=not short)
    targets = []
    for frame in record["frames"]:
        if frame["state"][0] != (26 if short or leave else 29) and frame["name"] != "end":
            continue
        with Image.open(folder / frame["file"]) as png:
            check(png.size == (320, 200), "wrong ending frame size")
            targets.append((frame["name"], png.convert("RGB").tobytes()))
    mode = "ending-return" if leave else "ending-short" if short else "ending"
    log = run(mode, *(str(zlib.crc32(raw)) for _, raw in targets))
    members = [int(i) for i in re.findall(r"^cast (\d+)$", log, re.M)]
    expected = [1, 2, 3, 5] if short else [i for i in range(1, 14) if not (leave and i == 4)]
    check(members == expected, "wrong final cast order")
    matched = {}
    for i, member in re.findall(r"^credit (\d+) (\d+)$", log, re.M):
        label, rgb = targets[int(i)]
        check((wd / f"credit{i}.rgb").read_bytes() == rgb, "different ending pixels")
        matched[label] = int(member)
    if leave:
        check(set(matched.values()) == set(expected) and re.search(r"^ending 13 1 \d+$", log, re.M),
              f"missing movie or cast frames: {sorted(set(matched.values()))}")
        return dict(matched=matched, pack_sha256=pack, exited=True)
    check(set(matched.values()) == ({1, 2, 3, 5} if short else set(range(14))) and matched.get("end") == (5 if short else 0),
          f"missing cast or epilogue: {sorted(set(matched.values()))}")
    return dict(matched=matched, pack_sha256=pack)


def victory_handoff_17(run, home, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    pack = disc_pack(home, wd, 1)
    check(all(counts[pc] == 1 for pc in (0x3adca, 0x3ae53, 0x3ae58, 0x3ae60)) and
          not counts.get(0x3ae43) and record["frames"][-1]["state"][:3] == [18, 1, 12],
          "wrong WIN17 selection or missing return")
    targets = {}
    for step in (8, 10, 40):
        with Image.open(folder / f"step{step:04d}.png") as png:
            targets[step] = png.convert("RGB").tobytes()
    log = run("handoff", *(str(zlib.crc32(raw)) for raw in targets.values()))
    first, synced = record["samples"]
    party = synced["data"]
    check(synced["step"] == 8 and party["count"] == 12 and party["gold"] == 36954 and
          first["data"]["roster"] != party["roster"] and "handoff 19 18 12 36954" in log.splitlines() and
          (wd / "handoff.bin").read_bytes() == bytes.fromhex(party["roster"]), "different WIN17 party or village")
    for i, raw in enumerate(targets.values()):
        check((wd / f"step{i}.rgb").read_bytes() == raw, "different WIN17 dialogue or village frame")
    return dict(pack_sha256=pack, pages=19, stage=18, roster_bytes=party["count"] * STRIDE,
                frames={step: checksum(raw) for step, raw in targets.items()})


def stage26_awards(run, home, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    pack = disc_pack(home, wd, 2)
    rolls = battle_rolls(record)
    check(counts[0x21d6a] == 10 and counts[0x21d74] == counts[0x23980] == 1, "wrong bonus award count")
    (wd / "ticks.txt").write_text("".join(f"{tick}\n" for tick, _ in rolls), encoding="ascii")
    with Image.open(folder / "end.png") as frame:
        rgb = frame.convert("RGB").tobytes()
    panel = rgb[122 * 320 * 3:]
    log = run("awards", str(zlib.crc32(rgb)), str(zlib.crc32(panel)))
    actual = [tuple(map(int, row.split()[1:])) for row in log.splitlines() if row.startswith("roll ")]
    check("unexpected roll" not in log and actual == rolls, "bonus random consumption differs")
    first, last = (row["data"] for row in record["samples"])
    check(first["count"] == last["count"] == 12 and "award 12 25 27" in log.splitlines() and
          (wd / "award.bin").read_bytes() == bytes.fromhex(last["roster"]), "different post-award roster")
    check((wd / "step0.panel").read_bytes() == panel, "different post-award dialogue")
    return dict(rolls=len(rolls), awards=10, roster_bytes=last["count"] * STRIDE,
                pack_sha256=pack, panel=checksum(panel))


def first_hotel(run, folder, record, wd, counts):
    """从过关时的准备名册开始。空槽确认不应加载任何单位，返回后再建第二槽。"""
    party = record["party"]
    check(counts[0x298cf] == counts[0x296ee] == counts[0x297d3] == 1 and not counts.get(0x29974),
          "missing empty file branches")
    slot = bytearray(b"\xff" * SLOT_STRIDE)
    slot[:ROSTER_SIZE] = bytes.fromhex(party["roster"])
    pack_into("<BBI4B", slot, ROSTER_SIZE, party["stage"], party["count"], party["gold"], *party["options"])
    (wd / "town.bin").write_bytes(slot)
    data = decode_save(folder / "result.sav")
    offset = SLOT_BASE + SLOT_STRIDE
    check(data[:-4] == b"\xff" * offset + slot + b"\xff" * (len(data) - 4 - offset - SLOT_STRIDE),
          "wrong guest first hotel save")
    route = record["scenario"]["route"]
    keys = [pulses(t)[0][0].upper() for t in route]
    check(keys == ["NONE", "ENTER", "RIGHT", "RIGHT", "ENTER", "ENTER", "ESC", "LEFT", "ENTER", "DOWN", "ENTER"],
          "wrong first hotel input")
    menu = "prepare/2/{}/-1/0"
    picker = "prepare/1/-1/-1/0"
    points = ["town/0", menu.format(0), menu.format(1), menu.format(2), picker, picker,
              menu.format(2), menu.format(1), picker, picker, picker]
    steps, commands, frames = [], [], {}
    for i, point in enumerate(points):
        steps.append(f"{point}={keys[i+1] if i+1 < len(keys) else 'END'}")
        with Image.open(folder / f"step{i:04d}.png") as png:
            raw = png.convert("RGBA").tobytes()
        frames[i] = checksum(raw)
        commands.append(steps[-1] + f"@{zlib.crc32(raw):08x}")
    log = run("first-hotel", *commands)
    check_log(log, steps, [f"prepare save: slot=1 stage=1 roster={party['count']}"])
    check("prepare load:" not in log, "empty manual slot loaded")
    for i, expected in frames.items():
        check(digest(wd / f"{i:03d}.rgba") == expected, f"different first hotel frame {i}")
    return dict(frames=frames, save_bytes=len(data), save_sha256=digest(folder / "result.sav"))


def first_tavern(run, folder, record, wd, save, counts):
    """从进村时的内存状态开始，只把原版落盘日历作为时钟输入。"""
    party = record["party"]
    check(not save.exists() and counts[0x24830] == 2 and counts[0x248ef] == counts[0x242ce] ==
          counts[0x241e0] == counts[0x24405] == 1, "missing first tavern save")
    actors = bytes.fromhex(party["roster"])
    terrain, battle, music, sound = party["options"]
    data = bytearray(18)
    pack_into("<BI4B", data, 9, party["count"], party["gold"], battle, terrain, music, sound)
    data[2] = party["stage"]
    (wd / "village.bin").write_bytes(data + actors + party["flag"].to_bytes(4, "little"))
    original = decode_save(folder / "result.sav")
    at = SLOT_BASE + SLOT_STRIDE + ROSTER_SIZE
    minute, hour, day, month = unpack_from("<4I", original, at - 16)
    check(original[:at - ROSTER_SIZE] == b"\xff" * (at - ROSTER_SIZE) and
          original[at+10:-4] == b"\xff" * (len(original) - at - 14) and
          original[at-ROSTER_SIZE:at-20] == actors[:-20] and original[at:at+2] == bytes((1, 1)),
          "unexpected first manual initialization")
    route = record["scenario"]["route"]
    keys = [pulses(t)[0][0] for t in route]
    check(keys == ["none", "right", "enter", "right", "enter", "right", "enter"],
          "wrong first tavern input")
    steps, expected = [], {}
    for i, key in enumerate(keys):
        group = replay_frame_group(folder, [f"step{i:04d}"])
        expected[i] = next(iter(group))
        delay = sum(n for _, n in pulses(route[i]))
        steps.append(replay_step_arg("Return" if key == "enter" else key, 10000 if i == 0 else delay, group))
    log = run("first-tavern", f"{month},{day},{hour},{minute}", *steps)
    for i, target in expected.items():
        path = wd / f"step{i}.rgb"
        check(path.is_file() and digest(path) == target, f"different first tavern frame {i}")
    village = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
               if row and row[0] == "village"}
    check([village[i][2] for i in (4, 5, 6)] == [0, 1, 1], "wrong manual slot")
    return dict(frames=expected, save_bytes=save.stat().st_size, save_sha256=digest(save))


def tavern_calendar(folder):
    # sub_241E0 写入的年月日时间随采样时刻变化。将原版四个时钟输入交给 SDL 重新生成整个文件。
    start = SLOT_BASE + SLOT_STRIDE
    end = start + ROSTER_SIZE
    before = decode_save(folder / "fixture.sav")
    after = decode_save(folder / "result.sav")
    check(before[end] == 255 and after[end:end + 2] == bytes((1, 2)) and before[:start] == after[:start]
          and before[end + 10:-4] == after[end + 10:-4], "wrong save destination")
    minute, hour, day, month = unpack_from("<4I", after, end - 16)
    check(minute < 60 and hour < 24 and 1 <= day <= 31 and 1 <= month <= 12, "invalid DOS save timestamp")
    return f"{month},{day},{hour},{minute}"


def battle_history(rows):
    # 两版写回单位表的时机不同，比较每名单位各字段的变化序列，保留连击和回合内撤销的状态。
    history = {}
    for slot, *fields in rows:
        check(len(fields) == 7, "incomplete unit history")
        for offset, value in zip((5, 37, 38, 39, 60, 64, 68), fields):
            changes = history.setdefault((slot, offset), [])
            if not changes or changes[-1] != value:
                changes.append(value)
    return history


DROP_FRAMES = {"drop-refuse": (4, 5), "drop-back": (4, 5, 6, 7)}

# 原版步骤、左上角和尺寸。每个角落的两条血条必须在同一帧的同一矩形中出现。
BATTLE_PANELS = {
    "rest-above": ((100, 60, 170, 43, 6),),
    "quake-miss": ((270, 0, 0, 320, 200),),
    "boost-edge": tuple((step, 0, 0, 320, 200) for step in (140, 150, 170, 210)),
    "cure-edge": ((140, 0, 0, 320, 200),),
    "short-corners": ((110, 36, 9, 63, 23), (180, 228, 9, 66, 23)),
    "short-cap": ((200, 78, 68, 164, 66),),
    "short-forty": ((200, 78, 68, 164, 66),),
    "full-empty-bars": ((30, 171, 8, 145, 9), (30, 6, 175, 145, 9)),
    "full-signed-mp": ((30, 171, 8, 145, 19), (30, 6, 175, 145, 19)),
    "full-defense": ((10, 171, 8, 145, 19), (30, 6, 175, 145, 19), (50, 171, 8, 145, 19)),
    "short-zero-bars": ((30, 128, 108, 43, 6), (30, 60, 170, 43, 6)),
    "short-signed-hp": ((30, 128, 108, 43, 6),),
    "full-double-weapon": ((10, 6, 175, 145, 9), (20, 6, 175, 145, 9),
                           (40, 171, 8, 145, 9), (50, 171, 8, 145, 9)),
    "short-double-weapon": ((110, 60, 170, 43, 6), (120, 60, 170, 43, 6),
                            (140, 128, 108, 43, 6), (147, 128, 108, 43, 6)),
}


def compare_battle(record, log, states, frames, wd, rolls):
    first, final = (record["samples"][i]["data"] for i in (0, -1))
    name = record["scenario"]["name"]
    ray = name in ("item-ray", "item-wrap")
    drop = DROP_FRAMES.get(name, ())
    march = name == "march-event"
    last = max(states)
    physical = name in ("full-empty-bars", "full-double-weapon", "full-signed-mp", "full-defense")
    spell = name == "no-magic-damage"
    check(final["turn"] == first["turn"] + int(not ray and not drop and not physical and not spell) and
          f"battle {final['stage']} {final['turn']}" in log.splitlines(), "incomplete round")
    if drop:
        check(bytes.fromhex(first["actors"])[10:26] == bytes.fromhex(final["actors"])[10:26],
              "discarded item unexpectedly kept")
    elif march:
        check([states[i][6] for i in range(1, 8)] == [4, 4, 11, 11, 4, 11, 0], "different march menu")
        check(all((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(first["actors"]) for i in range(7)),
              "march changed units before confirmation")
    elif ray:
        check([states[i][6] for i in range(1, last + 1)] == [1, 3, 3, 8] + [9] * (last - 6) + [10, 0],
              "wrong item selection or target mode")
    elif physical:
        check([states[i][6] for i in range(1, last + 1)] == [1, 3, 7, 0], "different player attack menu")
    elif spell:
        check([states[i][6] for i in range(1, last + 1)] == [1, 3, 3, 16, 17, 0], "different player spell menu")
    else:
        check([states[i][6] for i in range(last - 3, last + 1)] == [4, 4, 11, 0], "different end-turn menu")
    actual = [tuple(map(int, row.split()[1:])) for row in log.splitlines() if row.startswith("roll ")]
    check("unexpected roll" not in log and actual == rolls, "battle random consumption differs")
    for i, data in ((-1, first), (last, final)):
        check(states[i][:4] == [data[k] for k in ("gold", "count", "tiles", "detail")]
              and [24 * x for x in states[i][4:6]] == data["cursor"], f"battle field differs at {i}")
        check((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(data["actors"]), f"battle units differ at {i}")
    for field in ("rewards", "flags"):
        check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(final[field]), f"battle {field} differ")
    expected = battle_history(
        (slot, *fields) for row in record["samples"]
        for slot, fields in enumerate(iter_unpack("<5xB31xBBB20xB3xH2xH10x", bytes.fromhex(row["data"]["actors"]))))
    history = battle_history(list(map(int, row.split()[1:])) for row in log.splitlines() if row.startswith("unit "))
    check(history == expected, "battle action or status history differs")
    check(set(frames) == {0, last, *drop, *([3, 4, 5, 6] if march else [])},
          f"battle field frames differ: {list(frames)}")
    return dict(turn=final["turn"], actor_bytes=STRIDE * final["count"], rolls=len(rolls),
                unit_changes=sum(len(x) - 1 for x in expected.values()), frames=frames)


def duel_constructor(home, stage, initial, group):
    # 按 sub_3AE80 / sub_3B3D0 的调用参数运行 sub_23830，直接追踪新槽位的读写。
    from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from verify_fdps_callbacks import ACTORS, RETURN, STACK, put, word
    from guest_coverage.templates import fdps_builders
    from struct import pack

    detail = dict(iter_resources(home / "FIELD1.VFS", ".DTL"))[f"FIELD1.VFS/M{stage:02}.DTL"]
    terrain = dict(iter_resources(home / "FIELD2.VFS", ".DAT"))[f"FIELD2.VFS/ATTR{stage:02}0.DAT"]
    base = ACTORS + len(initial)
    count = len(initial) // STRIDE
    holes = set(range(40, 49))
    for fill, (_, _, cpu) in zip((0xa5, 0x5a), fdps_builders(home, [stage, stage]), strict=True):
        cpu.mem_map(0x480000, 0x20000)
        for ptr, addr, data in ((0x60148, 0x480000, detail), (0x69c98, 0x490000, terrain)):
            put(cpu, ptr, addr)
            cpu.mem_write(addr, bytes(data))
        cpu.mem_write(ACTORS, initial + bytes([fill]) * STRIDE)
        put(cpu, 0x60150, count)
        writes, reads = set(), set()

        def track(c, access, address, size, value, data):
            offsets = range(address - base, address - base + size)
            (writes if access == UC_MEM_WRITE else reads).update(offsets)

        cpu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, track, begin=base, end=base + STRIDE - 1)
        sp = STACK + 0xff00
        cpu.mem_write(sp, pack("<4I", RETURN, stage, group, 0))
        cpu.reg_write(UC_X86_REG_ESP, sp)
        cpu.emu_start(0x23830, RETURN, count=500000)
        unit = bytes(cpu.mem_read(base, STRIDE))
        check(cpu.reg_read(UC_X86_REG_EIP) == RETURN and word(cpu, 0x60150) == count + 1 and unit[8] == 35,
              "different duel reinforcement")
        check(set(range(STRIDE)) - writes == holes and not reads.intersection(holes)
              and unit[40:49] == bytes([fill]) * 9, "different duel constructor writes")
    return holes


def compare_duel(home, record, log, states, result, wd, counts):
    samples = {s["step"]: s["data"] for s in record["samples"]}
    first, last = samples[-1], max(samples)
    stage = first["stage"]
    count, group, hidden, refusal, win = {
        18: (77, 2, 0x3b064, 0x3b091, 0x3b0b0),
        23: (82, 7, 0x3b5b9, 0x3b5e6, 0x3b600),
    }[stage]
    refused = record["scenario"]["name"].startswith("duel-refuse")
    check(first["count"] == count and samples[5]["count"] == samples[last]["count"] == count + 1
          and counts[0x1ff60] == 3 and counts.get(hidden, 0) == (0 if refused else count - 1)
          and counts.get(refusal, 0) == counts.get(win, 0) == int(refused)
          and record["frames"][-1]["state"][-1] == 2 * int(refused), "incomplete duel decision")
    check(f"decision {int(refused)} {int(refused)}" in log.splitlines(), "different duel outcome")
    check({5, 6} <= result["frames"].keys() and (refused or last in result["frames"]),
          f"missing duel frame: {list(result['frames'])}")
    first_line = 13 if stage == 18 else 21
    reply = {(18, False): 16, (18, True): 15, (23, False): 23, (23, True): 24}[stage, refused]
    check([states[i][-1] for i in (5, 6, 7 + int(refused))] == [first_line, first_line + 1, reply],
          "wrong duel dialogue sequence")
    holes = duel_constructor(home, stage, bytes.fromhex(samples[3]["actors"]), group)
    for i in (-1, 5, last):
        row = samples[i]
        check(states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")],
              f"duel map or funds differ at {i}")
        src = bytes.fromhex(row["actors"])
        out = (wd / f"step{i}.bin").read_bytes()
        diff = [(j // STRIDE, j % STRIDE, a, b) for j, (a, b) in enumerate(zip(src, out, strict=True))
                if a != b and not (j // STRIDE == count and j % STRIDE in holes)]
        check(not diff, f"duel units differ at {i}: {diff[:6]}")
    for field in ("rewards", "flags"):
        check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(samples[last][field]), f"incorrect {field}")
    check(bytes.fromhex(samples[last]["flags"])[17] == 1 and
          [24 * x for x in states[last][4:6]] == samples[last]["cursor"], "different duel flag or focus")
    result.update(refused=refused, actor_bytes=(count + 1) * STRIDE - len(holes), unwritten=sorted(holes))
    return result


def switch_disc(run, home, folder, record, wd, save, counts):
    """从另一张游戏盘或没有游戏文件的数据盘开始，核对提问、确认、换盘提交和返回战场后的移动。"""
    cfg = record["scenario"]
    disc = record["disc_change"]["after"]
    empty = "empty_disc_sha256" in cfg
    check(cfg["name"] == ("disc-empty-1" if empty else f"disc-switch-{disc}") and cfg["swap_disc"] and
          counts[0x30cc0] == counts[0x30e6c] == counts[0x30e75] == 1, "wrong disc check count")
    if empty:
        check(disc == 1 and all(counts[pc] == 1 for pc in (0x30d5d, 0x30de9, 0x54e0a, 0x54e2e)),
              "missing initial empty disc")
    save.write_bytes((folder / "fixture.sav").read_bytes())
    packs = [disc_pack(home, wd, i) for i in ((1,) if empty else (1, 2))]
    keys = [pulses(t)[0][0] for t in cfg["route"]]
    check(keys[:4] == ["none", "enter", "none", "right"] and
          [key for key in keys[4:] if key != "none"] == ["left"], "unexpected input around disc change")
    back = keys.index("left")
    steps, frames = [], []
    for i, token in enumerate(cfg["route"]):
        with Image.open(folder / f"step{i:04d}.png") as shot:
            rgb = shot.convert("RGB").tobytes()
        frames.append(rgb)
        ms = sum(ms for _, ms in pulses(token))
        if i == 3 and disc == 2:
            # MAP27 在右移后跨时钟绘制影子和单位。给测试进程 8 秒虚拟时间等待同相位整帧。
            ms = max(ms, 8000)
        elif i in (0, 3, back):
            ms = max(ms, 11000)
        elif i > 3:
            ms = max(ms, 2800)
        key = "Return" if keys[i] == "enter" else keys[i]
        panel = zlib.crc32(rgb[122 * 320 * 3:]) if i < 2 else 0
        steps.append(f"{key}={ms},{zlib.crc32(rgb)},{panel}")
    log = run(cfg["name"], *steps)
    responses = [list(map(int, s.split()[1:])) for s in log.splitlines() if s.startswith("disc ")]
    before = 0 if empty else 3 - disc
    check(responses == [[i, before if i < 2 else disc, int(i < 2)] for i in range(len(keys))],
          "missing pending read or wrong inserted disc")
    states = {int(r[1]): list(map(int, r[2:])) for r in map(str.split, log.splitlines()) if r and r[0] == "state"}
    samples = {row["step"]: row["data"] for row in record["samples"]}
    row = samples[-1]
    matched = {}
    for i, rgb in enumerate(frames):
        row = samples.get(i, row)
        check(states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
              [24 * x for x in states[i][4:6]] == row["cursor"], f"changed field at disc step {i}")
        if i >= 2:
            check((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(row["actors"]), f"wrong party at {i}")
        else:
            check((wd / f"step{i}.panel").read_bytes() == rgb[122 * 320 * 3:], f"wrong disc message {i}")
        if (wd / f"step{i}.rgb").exists():
            check((wd / f"step{i}.rgb").read_bytes() == rgb, f"different disc frame {i}")
            matched[i] = checksum(rgb)
    for field in ("flags", "rewards"):
        check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(row[field]), f"wrong disc {field}")
    # 换盘、确认、返回战场、右移和左移都必须匹配指定整帧。中间空等仅作额外记录。
    check({0, 1, 2, 3, back} <= matched.keys(),
          f"missing disc or field frame: {list(matched)}")
    return dict(frames=matched, target_disc=disc, pack_sha256=packs, actor_bytes=row["count"] * STRIDE)


def play_steps(run, home, folder, record, wd, save, counts):
    cfg = record["scenario"]
    name = "tavern-quit" if cfg["name"] == "tavern-clock" else cfg["name"]
    if name == "tavern-muted":
        name = "tavern-save-load"
    if name.startswith("dos-"):
        name = "battle-mdi-exit"
    shop = name in SHOP_FRAMES
    tavern_load = name in ("tavern-member", "tavern-chapter")
    leave = name in ("battle-exit", "battle-ail-exit", "battle-mdi-exit", "battle-cache-exit", "tavern-quit")
    battle = cfg.get("sample") == "battle"
    duel = name.startswith(("duel-invite", "duel-refuse"))
    cures = name == "item-cures"
    reload = name == "field-reload"
    rollback = name == "move-back"
    abort = name in ("attack-abort", "attack-bare")
    focus_steps = {"target-cycle": 11, "cycle-spent": 4, "cursor-outside": 5, "ring-edge": 5}
    track_focus = name in focus_steps
    guarded = name.startswith("gate-")
    poor = name == "trade-poor"
    arrival = guarded or poor
    event_chest = name == "chest-event"
    scroll = name == "spell-list-scroll"
    refused_spell = name in ("spell-empty-area", "spell-self-back")
    map_spell = name in ("spell-transfer", "spell-reactivate") or scroll or refused_spell
    save.write_bytes((folder / "fixture.sav").read_bytes())
    steps, frames, panels = [], {}, {}
    route = cfg["route"]
    groups = {}
    if tavern_load:
        starts = [0] + [i for i, token in enumerate(route) if not isinstance(token, int)]
        check([pulses(route[i])[0][0] for i in starts] == ["none", "up", "enter"] +
              (["tab"] * 3 if name == "tavern-member" else []) +
              ["right", "enter", "right", "right", "enter", "enter"], "wrong tavern load input")
        for i, (a, b) in enumerate(zip(starts, starts[1:] + [len(route)], strict=True)):
            if i in SHOP_FRAMES[name]:
                groups[i] = replay_frame_group(folder, (f"step{j:04d}" for j in range(a, b)))
        route = [route[i] for i in starts]
    if cfg["name"].startswith("dos-"):
        starts = [0] + [i for i, token in enumerate(route) if not isinstance(token, int)]
        check([pulses(route[i])[0][0] for i in starts] ==
              ["none", "enter", "enter", "down", "enter", "right", "enter", "down", "enter", "enter"],
              "different exit menu input")
        if cfg["name"] == "dos-port-exit":
            # 两次确认框都等到文字和选择符出现。按键后的 20 次采样只占一个输入区间。
            for i in (4, 8):
                a, b = starts[i], starts[i + 1]
                check(route[a + 1:b] == [50] * 20, "wrong exit prompt sample count")
                groups[i] = replay_frame_group(folder, (f"step{j:04d}" for j in range(a + 9, b)))
        route = [route[i] for i in starts]
    if guarded or refused_spell or track_focus:
        # 每个按键后可能有多次采样。只在下一键之前匹配，不跨操作借用画面。
        starts = [0] + [i for i, t in enumerate(route) if not isinstance(t, int)]
        size = focus_steps.get(name, 8 if guarded else 13)
        check(len(starts) == size and starts[1] > 0, "wrong field inputs")
        for i, (a, b) in enumerate(zip(starts, starts[1:] + [len(route)], strict=True)):
            if name == "ring-edge" and not i:
                # 首次读键时镜头已滚动一格，显存仍是滚动前的画面。此处核对镜头和单位。
                continue
            groups[i] = replay_frame_group(folder, (f"step{j:04d}" for j in range(a, b)))
        route = [route[i] for i in starts]
    if name in ("ai-gate-13", "ai-no-opponent", "no-magic-damage"):
        first_key = next(i for i, t in enumerate(route) if not isinstance(t, int))
        check(first_key > 0, "missing initial battle wait")
        groups[0] = replay_frame_group(folder, ["ready", *(f"step{i:04d}" for i in range(first_key))])
        route = [sum(route[:first_key]), *route[first_key:]]
    if duel:
        # 原版命中支线提交指令就停止投键，预留的后续确认不属于实测输入。
        route = route[:record["samples"][-1]["step"] + 1]
    if cures:
        # 两次结算后各有九次空等。确认全部画面处在同一操作内，未夹带其他按键。
        cure_frames = (range(10, 20), range(27, 37))
        check(len(route) == 37 and all(pulses(route[block.start])[0][0] == "enter" and
              all(isinstance(route[i], int) for i in block[1:]) for block in cure_frames), "wrong cure timings")
    if battle:
        keys = ["none", "enter", "down", "enter", "enter"]
        if name in ("ai-gate-13", "ai-no-opponent"):
            keys.insert(1, "right")
        if name == "ai-no-opponent":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            expected = bytearray(before)
            expected[19 * STRIDE + 64] = 112
            check(counts[0x126b0] == counts[0x127c0] == counts[0x128e5] == counts[0x120d0] == 1
                  and not counts.get(0x1290c) and before[19 * STRIDE + 64] == 80 and after == expected,
                  "wrong wait after unsuccessful pursuit")
        if name == "ai-gate-13":
            check(counts[0x12bd6] == counts[0x3761f] == 1 and
                  record["samples"][-1]["data"]["count"] == 20, "unexpected gate or ally departure")
        if name == "no-magic-damage":
            keys = ["none", "enter", "enter", "left", "enter", "enter", "enter"]
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x283dc] == counts[0x28460] == 1 and
                  unpack_from("<H", after, 4 * STRIDE + 68) == (570,) and
                  before[14 * STRIDE:] == after[14 * STRIDE:], "wrong clamped spell or MP cost")
        if name == "ai-cure-opponent":
            check(counts[0x271f9] == 1 and unpack_from("<H", bytes.fromhex(
                  record["samples"][-1]["data"]["actors"]), 64) == (1300,), "missing healing from enemy")
        if name == "ai-ally-ray":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x2720b] == 3 and counts[0x2741b] == counts[0x27443] == 1 and
                  [after[i * STRIDE + 3] for i in (5, 6, 8)] == [0, 1, 2] and
                  [unpack_from("<H", data, i * STRIDE + 64)[0]
                   for data in (before, after) for i in (1, 4, 7)] == [1000, 1000, 1000, 446, 720, 722],
                  "wrong ally item targets, directions or map edges")
        if name == "march-event":
            keys = ["none", "enter", "left", "enter", "right", "enter", "enter", "enter"]
            first, final = (record["samples"][j]["data"] for j in (0, -1))
            check(counts[0x14bdd] == 2 and counts[0x14d69] == counts[0x14d17] == counts[0x370e0] == 1 and
                  bytes.fromhex(first["actors"])[:2] == bytes([14, 16]) and
                  bytes.fromhex(final["actors"])[:2] == bytes([15, 16]) and
                  bytes.fromhex(first["flags"]) == bytes(32) and
                  bytes.fromhex(final["flags"]) == bytes(16) + b"\x01" + bytes(15),
                  "wrong march refusal or event dispatch")
        if name == "ai-three-way":
            check(counts[0x12e14] == 1 and all(not counts.get(pc) for pc in (0x12e50, 0x13c90, 0x27180))
                  and record["samples"][0]["data"]["actors"] == record["samples"][-1]["data"]["actors"],
                  "wrong action on three equal scores")
        if name == "ai-walk-fast":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            # sub_2D360 / 2D590 / 2D480 / 2D6A0 分别向下、左、上、右推进。
            skips = [counts[p] for p in (0x2d415, 0x2d62d, 0x2d51e, 0x2d757)]
            cells = [counts[p] for p in (0x2d42f, 0x2d647, 0x2d538, 0x2d771)]
            check(skips == [24, 72, 36, 78] and cells == [4, 12, 2, 12] and counts[0x2d727] > 0 and
                  not any(counts.get(p) for p in (0x2d417, 0x2d62f, 0x2d520, 0x2d759)) and
                  [tuple(buf[i*STRIDE:i*STRIDE+2]) for buf in (before, after) for i in range(4, 8)]
                  == [(3, 17), (21, 18), (4, 12), (16, 17), (15, 17), (10, 18), (4, 16), (16, 11)],
                  "wrong four-direction fast walk")
            check(route[5:199] == [["1", 65, 0]] * 129 + [["2", 65, 0]] * 65,
                  "wrong fast walk key sequence")
            # 两次长按在最后一次确认后的敌方阶段发送。保留完整时长与松键后的尾段。
            route = [*route[:5], 194 * 65, *route[199:]]
        if name == "ai-compare":
            check(counts[0x12da2] == 2 and all(counts[pc] == 1 for pc in
                  (0x12d59, 0x1062d, 0x13c90, 0x12e50, 0x27180)), "missing AI comparison or attack")
        if name == "ai-status-refresh":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x13a6f] > 0 and counts[0x1fbdb] == 5 and before[34:37] == bytes([1, 1, 1])
                  and after[34:37] == bytes(3) and before[72] == 170 and after[72] == 73,
                  "missing spell rejection or stat refresh")
        if name in ("short-double-weapon", "full-double-weapon"):
            full = name == "full-double-weapon"
            if full:
                keys = ["none"] + ["enter"] * 4
            slots = (0, 3 if full else 4)
            first = bytes.fromhex(record["samples"][0]["data"]["actors"])
            check(counts[0x19827 if full else 0x1c43e] == 2 and
                  all(first[n*STRIDE+10:n*STRIDE+12] == bytes([64, 38]) for n in slots),
                  "missing guaranteed double strike")
        if name == "rest-channels":
            first, final = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x30a37] == counts[0x30a64] == counts[0x30a6b] > 0 and counts[0x30a2a] == 22 and
                  counts[0x30a70] + counts[0x30a64] == 22 and counts[0x120d0] == 21 and
                  len(first) == len(final) == 25 * STRIDE and
                  all(unpack_from("<H", first, p)[0] == 151 and unpack_from("<H", final, p)[0] == 191
                      for p in range(4 * STRIDE + 64, len(first), STRIDE)), "wrong recovery with busy channels")
        if name in ("ai-stalled", "ai-half-medicine", "ai-distant-chest"):
            first, final = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            if name == "ai-stalled":
                check(counts[0x101e2] == counts[0x10423] == counts[0x10485] == counts[0x106eb] == 1
                      and counts[0x13e42] == counts[0x13eb5] == counts[0x130b6] == 2
                      and counts[0x120d0] == 5 and final[6 * STRIDE + 5] == 1
                      and all(first[p:p+2] == final[p:p+2] and first[p+64] == 151 and final[p+64] == 191
                              for p in range(4 * STRIDE, 9 * STRIDE, STRIDE)),
                      "wrong stationary pursuit, empty bag, missing chest or retreat")
            elif name == "ai-half-medicine":
                check(counts[0x1336a] == counts[0x1338b] == 2 and counts[0x12656] == counts[0x27180] == 1
                      and unpack_from("<HH", first, 5 * STRIDE + 64) == (300, 600)
                      and unpack_from("<H", final, 5 * STRIDE + 64) == (546,)
                      and final[4 * STRIDE + 14:4 * STRIDE + 16] == b"\x80\xff"
                      and unpack_from("<H", final, 64) == (1410,), "wrong medicine score or unequipped defender")
            else:
                pos = 11 * STRIDE
                check(counts[0x13e10] == counts[0x102f9] == counts[0x10329] == counts[0x120d0] == 1
                      and not counts.get(0x13e42) and first[pos:pos+2] == final[pos:pos+2] == bytes([22, 3])
                      and unpack_from("<H", final, pos + 64) == (396,)
                      and record["samples"][0]["data"]["flags"] == record["samples"][-1]["data"]["flags"],
                      "distant chest taken or recovery skipped")
        if name == "ai-tie-physical":
            actor = 4 * STRIDE
            first, final = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x12d59] == counts[0x12d79] == counts[0x12e50] == 1 and not counts.get(0x13c90)
                  and first[actor + 52] & 64 and first[actor + 68:actor + 70] == final[actor + 68:actor + 70]
                  and unpack_from("<H", final, 64)[0] == 3869 and unpack_from("<H", final, actor + 64)[0] == 116,
                  "wrong physical choice on spell tie")
        if name == "short-corners":
            check(counts[0x1cdc0] == 2 and counts[0x1d642] > 0 and counts[0x1d661] > 0,
                  "missing top edge or right edge HP bar")
        if name == "rest-above":
            first, final = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x1e4e8] == counts[0x1ee98] == counts[0x1cdc0] == 1 and
                  first[STRIDE + 1] == 1 and unpack_from("<HH", first, STRIDE + 64) == (50, 200) and
                  unpack_from("<H", final, STRIDE + 64) == (90,), "missing recovery above camera")
        if name in ("quake-miss", "cure-edge", "boost-edge"):
            first, final = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x13c90] == counts[0x288f0] == 1, "missing map spell")
            if name == "quake-miss":
                check([counts[pc] for pc in (0x1f690, 0x1f700, 0x1f71d, 0x1f73c)] == [3, 1, 2, 2] and
                      counts[0x28424] == 1 and counts[0x28442] == 2 and
                      unpack_from("<H", final, 64) == (2092,), "wrong visible earthquake misses")
            elif name == "cure-edge":
                check([counts[pc] for pc in (0x1f7d0, 0x1f840, 0x1f85d, 0x1f87c)] == [4, 1, 1, 1] and
                      all(first[i * STRIDE + 39] == 4 and final[i * STRIDE + 39] == 0 for i in range(5, 9)),
                      "wrong status removal at screen edge")
            else:
                check([counts[pc] for pc in (0x1fc00, 0x1fc6f, 0x1fc8c, 0x1fcab)] == [15, 3, 6, 6] and
                      all(first[i * STRIDE + j] == 0 and final[i * STRIDE + j] in (2, 3)
                          for i in range(4, 9) for j in range(34, 37)), "wrong stat boosts at screen edge")
        if name == "full-defense":
            keys = ["none"] + ["enter"] * 4
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x19f80] == counts[0x1a286] == 3 and before[5] == 0 and after[5] == 128
                  and before[:5] == after[:5] and before[6:] == after[6:], "wrong zero-damage exchange")
        if name == "full-signed-mp":
            keys = ["none"] + ["enter"] * 4
            raw = bytes.fromhex(record["samples"][0]["data"]["actors"])
            check(counts[0x19274] > 0 and unpack_from("<hh", raw, 68) == (-256, 700),
                  "missing signed MP bar clamp")
        if name == "full-empty-bars":
            keys = ["none"] + ["enter"] * 4
            raw = bytes.fromhex(record["samples"][0]["data"]["actors"])
            check(counts[0x18d60] == 1 and counts[0x19310] == counts[0x19426] > 0 and
                  all(unpack_from("<h", raw, slot * STRIDE + 66)[0] == -1 for slot in (0, 3)),
                  "missing nonpositive duel bar limits")
        if name == "short-zero-bars":
            raw = bytes.fromhex(record["samples"][0]["data"]["actors"])
            check(counts[0x1cdc0] == counts[0x1ce41] == counts[0x1ce51] == 1 and
                  all(unpack_from("<h", raw, slot * STRIDE + 66)[0] == -1 for slot in (1, 4)) and
                  all(counts[pc] > 0 for pc in (0x1cf60, 0x1d02e, 0x1d1a9, 0x1d29e, 0x1d411, 0x1d507)),
                  "missing short battle bar limits")
        if name == "short-signed-hp":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(counts[0x1cb24] == 20 and counts[0x1c9eb] == counts[0x1d990] == 1 and
                  unpack_from("<hh", before, 4 * STRIDE + 64) == (-256, 900) and
                  unpack_from("<H", after, 4 * STRIDE + 64) == (0,) and after[4 * STRIDE + 5] == 1,
                  "wrong short bar or signed casualty")
        if name in ("short-cap", "short-forty"):
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            icon, cap, pc = (9, 99, 0x1e302) if name == "short-cap" else (0, 40, 0x1e311)
            check(before[7] == icon and (before[33], before[60]) == (cap - 1, 99) and
                  (after[33], after[60]) == (cap, 0) and counts[pc] == 1 and counts[0x1e370] == 5,
                  "missing capped growth or experience reset")
        if name == "ai-cross-event":
            # sub_10010 @0x10745 的行动位先于 sub_12960 @0x12a22 的事件分派。
            snapshots = [s["data"] for s in record["samples"]]
            index = next(i for i, s in enumerate(snapshots) if bytes.fromhex(s["flags"])[16])
            before, after = snapshots[index-1:index+1]
            units = bytearray.fromhex(before["actors"])
            check(index > 0 and counts[0x12a22] == counts[0x370e0] == 1 and before["count"] == 35 and
                  units[34 * STRIDE:34 * STRIDE + 2] == bytes([15, 16]) and units[34 * STRIDE + 5] == 128 and
                  bytes.fromhex(before["flags"]) == bytes(32) and bytes.fromhex(after["flags"]) ==
                  bytes(16) + b"\x01" + bytes(15), "missing first-pass enemy arrival")
            for slot in range(6, 35):
                units[slot * STRIDE + 52] &= 0xf0
            check(bytes.fromhex(after["actors"]) == units, "different enemy strategy update")
        if name == "ai-heal-follow":
            check(all(counts[p] == 1 for p in (0x105d9, 0x27180, 0x27276, 0x272d2, 0x262a0, 0x25cc0))
                  and counts[0x1c520] >= 1, "missing item recovery or follow-up")
        if name == "ai-resist":
            check(counts[0x28d58] == counts[0x28d66] == counts[0x29080] == 3, "missing immunity checks")
        if name == "full-venom":
            check([counts[pc] for pc in (0x19f80, 0x1a178, 0x1a1bb)] == [6, 6, 3], "incomplete venom attack")
        if name == "full-spell-13":
            check(counts[0x1a4c0] == 1 and counts[0x1ae8f] == counts[0x1aea5] == counts[0x28ee0] == 2
                  and not counts.get(0x288f0), "missing two-target spell duel")
        if name == "ai-spell-fallen":
            before, after = (bytes.fromhex(record["samples"][j]["data"]["actors"]) for j in (0, -1))
            check(all(counts[pc] == 1 for pc in (0x13c90, 0x1a4c0, 0x274e0, 0x27562, 0x1d990)) and
                  before[STRIDE + 49:STRIDE + 52] == bytes([3, 255, 0]) and before[STRIDE + 5] == 0 and
                  unpack_from("<H", before, STRIDE + 64)[0] == 1 and after[STRIDE + 5] == 1 and
                  unpack_from("<H", after, STRIDE + 64)[0] == 0 and unpack_from("<H", after, 64)[0] == 1164,
                  "missing AI spell casualty or fallen dialogue sentinel")
        if name in ("item-ray", "item-wrap"):
            keys = ["none", "enter", "enter", "right", "enter", "enter", "down", "down", "enter", "enter"]
            if name == "item-wrap":
                keys[6:6] = ["up", "down"]
                check(counts[0x25c30] == 1, "no item wrap")
            check(all(counts[pc] == 1 for pc in (0x25516, 0x13670, 0x26230)), "wrong item ray dispatch")
        if name in DROP_FRAMES:
            back = name == "drop-back"
            keys = ["none"] + ["enter"] * (6 if back else 5) + ["esc", "enter"]
            check(counts[0x1d990] == counts[0x1db5c if back else 0x1dbb8] == 1 and
                  counts.get(0x1dbb8 if back else 0x1db5c, 0) == 0, "wrong drop decision")
        check([pulses(t)[0][0] for t in route[:len(keys)]] == keys
              and all(isinstance(t, int) for t in route[len(keys):]), "unexpected battle sequence")
        rolls = battle_rolls(record)
        (wd / "ticks.txt").write_text("".join(f"{tick}\n" for tick, _ in rolls), encoding="ascii")
        # 合并最后一次确认后的空等。保留所有原始按键，不把取样点作为新输入。
        tail_delay = sum(route[len(keys):])
        route = route[:len(keys)]
    last = len(route) - 1
    for i, token in enumerate(route):
        move = pulses(token)
        key = {"esc": "Escape", "enter": "Return"}.get(move[0][0], move[0][0])
        delay = sum(ms for _, ms in move)
        if tavern_load:
            delay = max(12500 if i == last else 0, delay)
        if name == "battle-ail-exit" and i == 0:
            # 驱动日志改变原版菜单出现的时机，开菜单前让地形调色板对齐。
            delay += 420
        if name == "battle-mdi-exit":
            # 驱动计时回调改变开框前冻结的单位步态，在第一次选择前等到相同画面。
            delay = {0: 2805 if cfg["name"] == "dos-april-exit" else 2450, 4: 4400}.get(i, delay)
            if i in groups:
                delay = 8000
        if duel and name.endswith("-23"):
            # 熔岩换色与单位步态独立。只在战场和待机菜单多等，保持按键和对白顺序。
            delay += {0: 3600, 4: 1360}.get(i, 0)
        if cures and isinstance(token, int):
            delay = max(4200, delay)
        if (name in ("item-ray", "item-wrap", "ai-gate-13", "ai-no-opponent", "no-magic-damage")
                or name in BATTLE_PANELS) and i == 0:
            delay = 11000
        if event_chest and i in (5, 6):
            # 等确认按钮的选中条、小像和收框后的步态转到原版相位。
            delay = 11000
        if name == "church-inspect" and i >= 8:
            delay = 4500 if i <= 17 else 12500
        if name == "church-pass":
            # 在收件人提示框停留后再选择，让两个小像与选中条同时对齐。
            delay = {15: delay + 180, 16: 8900, 17: 8900}.get(i, delay)
        if name == "shop-armor" and (8 <= i <= 22 or i >= 25):
            delay = 2700
        if name == "shop-switch" and 13 <= i <= 16:
            delay = 2300
        if name in ("shop-stat", "shop-signed-mp") and i >= 11:
            delay = 2000 if 17 <= i <= 22 else 3000
        if name == "shop-markers":
            # 先让货单箭头和选中条同步，再等试装页返回上一组队员。
            if 9 <= i <= 20:
                delay = 3900 + (80 if i == 20 else 0)
            elif i in (21, 22):
                delay = 7300
        if guarded:
            delay = (11000, 11000, 11000, 11000, 11140, 12600, 11000, 11000)[i]
            if name == "gate-22" and i == 1:
                # M150 左移后 (18,120) 保留移镜前选区的底色，等同一混色相位再移动。
                delay = 11800
        if track_focus:
            delay = 1 if name == "ring-edge" and i == 0 else 11000
        if name == "boost-edge" and i == 3:
            # 在结束回合的问句多等 430 毫秒，匹配三轮浮字背后的步态和状态图标。
            delay += 430
        if poor:
            # 地形换色与待机后的单位步态分别计时。结算前让光标多停 140 毫秒。
            delay = {1: 11000, 2: 11000, 3: 11000, 4: 11140,
                     5: 12600, 6: 4600, 7: 4600, 18: 11000}.get(i, delay)
        if name == "drop-back":
            # 让背包边缘的战场步态与清单闪烁同时对齐，仍从原提示确认并用 Esc 退出。
            delay = {5: 1955, 6: 7300}.get(i, delay)
        if rollback:
            # 选格时多等 150 毫秒，让命令菜单打开时地图左上方的单位处于同一步态。
            delay = {0: 11000, 1: 11150, 3: 3800, 4: 11000}.get(i, delay)
        if abort:
            # 只在同一输入后的等待期寻找整帧，核对取消选敌前后单位脚下的光标。
            delay = {1: 1490, 2: 6500, 3: 11000, 4: 8900, 5: 8100}.get(i, delay)
        if map_spell:
            if refused_spell:
                delay = max(11000, delay)
            elif i == 0 or (name == "spell-transfer" and i in (8, 9, 10)):
                delay = max(12000, delay)
            elif scroll and i == 3:
                # 法术清单打开后暂停地形换色，在命令菜单对齐清单两边的水面。
                delay += 1360
            elif isinstance(token, int):
                delay = max(4200, delay)
        if battle and i == last:
            delay = max(45000, delay + tail_delay)
        elif not shop and not leave and i == last:
            # 最后一次待机后没有后续操作，留出一段空等供水面、单位和光标对齐。
            delay = max(11000, delay)
        if i in groups:
            steps.append(replay_step_arg(key, delay, groups[i]))
            continue
        full = panel = 0
        if ((shop and i in SHOP_FRAMES[name]) or (leave and i == 4) or (duel and (i == 0 or i >= 5))
                or (battle and i in (0, last, *DROP_FRAMES.get(name, ()))) or cures or reload or rollback or abort or map_spell
                or event_chest or (name == "march-event" and i in (3, 4, 5, 6))
                or (poor and i <= 5)
                or (not shop and not leave and not battle and i in (5, 7, last - 1, last))):
            with Image.open(folder / ("end.png" if battle and i == last else f"step{i:04d}.png")) as frame:
                check(frame.size == (320, 200), "wrong guest frame size")
                rgb = frame.convert("RGB").tobytes()
            frames[i] = rgb
            full = zlib.crc32(rgb)
            if scroll and 4 <= i < 32:
                panels[i] = Image.frombytes("RGB", (320, 200), rgb).crop((15, 0, 306, 200)).tobytes()
                panel = zlib.crc32(panels[i])
            if (not (shop or leave or battle or cures or reload or rollback or abort or map_spell or arrival) and i != last
                    and (not duel or i >= 5) and (not event_chest or i in (4, 5))):
                panels[i] = rgb[122 * 320 * 3:]
                panel = zlib.crc32(panels[i])
        steps.append(f"{key}={delay},{full},{panel}")
    targets, panel_args = [], []
    if name == "ai-walk-fast":
        panel_args.append(f"walk={sum(cells)}")
    for index, x, y, width, height in BATTLE_PANELS.get(name, ()):
        with Image.open(folder / f"step{index:04d}.png") as frame:
            check(frame.size == (320, 200), "wrong panel source")
            pixels = frame.convert("RGB").crop((x, y, x + width, y + height)).tobytes()
        targets.append((index, pixels))
        panel_args.append(f"@{x},{y},{width},{height},{zlib.crc32(pixels)}")
    if panel_args:
        check(battle, "battle panels require an observed turn")
        log = run("battle", *panel_args, *steps)
    elif duel:
        log = run("duel", *steps)
    elif name in DROP_FRAMES:
        log = run("drop", *steps)
    elif cures:
        log = run("cures", *steps)
    elif name == "tavern-save-load":
        log = run("tavern-save", tavern_calendar(folder), *steps)
    elif name in ("tavern-quit", "tavern-chapter") or reload:
        pack_hash = disc_pack(home, wd, 2 if name == "tavern-quit" else 1)
        log = run(name, *steps)
    elif map_spell:
        log = run("spell-list" if scroll else "map-spell", *steps)
    elif abort or arrival or track_focus:
        log = run("move-back", *steps)
    elif name in ("weapon-return", "shop-stat", "shop-signed-mp", "church-inspect"):
        # 和试装一样，转交的队员清单按重绘次数推进步态和选中条。
        log = run("shop-preview", *steps)
    elif name in ("church-rank", "store-late", "item-ray", "item-wrap", "move-back", "shop-preview"):
        log = run("item-ray" if name == "item-wrap" else name, *steps)
    else:
        log = run("shop" if shop else "battle-exit" if leave else cfg["sample"], *steps)
    rows = [list(map(int, s.split()[1:])) for s in log.splitlines() if s.startswith("state ")]
    check([row[0] for row in rows] == list(range(-1, len(steps) - int(leave))), "missing SDL action")
    states = {i: values for i, *values in rows}
    result = {"frames": {}, "panels": {}}
    for i, group in groups.items():
        path = wd / f"step{i}.rgb"
        check(path.is_file() and digest(path) in group, f"different screen after input {i}")
        result["frames"][i] = digest(path)
        result.setdefault("guest_frames", {})[i] = group[digest(path)][0]
    for field, files, suffix in (("frames", frames, "rgb"), ("panels", panels, "panel")):
        for i, raw in files.items():
            path = wd / f"step{i}.{suffix}"
            if path.exists():
                check(path.read_bytes() == raw, f"false frame match at {i}")
                result[field][i] = checksum(raw)
    if battle:
        turn = compare_battle(record, log, states, result["frames"], wd, rolls)
        if name == "ai-ally-ray":
            # 同一射线内按顺序核对原版扫过的光标位置。采样可能隔格，末端必须完全一致。
            trace = [tuple(map(int, s.split()[1:])) for s in log.splitlines() if s.startswith("ray ")]
            endpoints = {}
            for actor, start, stop in ((5, 25, 36), (6, 93, 100), (8, 148, 157)):
                expected = [tuple(s["data"]["cursor"]) for s in record["samples"] if start <= s["step"] <= stop]
                points = [(x, y) for who, x, y in trace if who == actor]
                check(expected and points and points[-1] == expected[-1], f"wrong ray endpoint for unit {actor}")
                stream = iter(points)
                check(all(pt in stream for pt in expected), f"wrong ray path for unit {actor}")
                endpoints[actor] = points[-1]
            turn["ray_endpoints"] = endpoints
        if name == "ai-walk-fast":
            walk = [tuple(map(int, row.split()[1:])) for row in log.splitlines() if row.startswith("walk ")]
            check([sum(row[2] == side for row in walk) for side in range(4)] == cells and
                  all(row[3] == 6 for row in walk), f"unexpected walk redraws: {len(walk)}")
            check(re.findall(r"^walk-key (\w+) (\d+)$", log, re.M) ==
                  [("1", "0"), ("2", "30"), ("released", "30")], "wrong walk key transition")
            turn.update(walk=walk, skipped_substeps=sum(skips))
        if groups:
            turn["guest_frames"] = result["guest_frames"]
        for j, (index, pixels) in enumerate(targets):
            check((wd / f"battle-{j}.rgb").read_bytes() == pixels, f"wrong battle panel {index}")
            turn.setdefault("battle_panels", []).append(dict(step=index, rgb=checksum(pixels)))
        return turn
    if duel:
        return compare_duel(home, record, log, states, result, wd, counts)
    if shop:
        expected = frames.keys() | groups.keys()
        check(result["frames"].keys() == expected, f"shop frame mismatch: {expected - result['frames'].keys()}")
        if tavern_load:
            chapter = name == "tavern-chapter"
            members = {int(i): int(slot) for i, slot in re.findall(r"^member (-?\d+) (\d+)$", log, re.M)}
            rows = {starts.index(s["step"]): s["data"] for s in record["samples"] if s["step"] >= 0}
            check(last == (8 if chapter else 11) and counts[0x35e78] == 1 and
                  rows[2]["count"] == (2 if chapter else 4) and rows[last]["count"] == (17 if chapter else 2),
                  "wrong tavern parties")
            row = rows[2]
            for i in range(2, last + 1):
                row = rows.get(i, row)
                if chapter and i == last:
                    check(all(counts[pc] == 1 for pc in (0x3144d, 0x31458, 0x31463, 0x212d0, 0x21650)) and
                          states[i][2:] == record["frames"][-1]["state"][:3] == [16, 1, 33],
                          "wrong chapter after tavern load")
                    path = wd / "chapter.bin"
                    result.update(pack_sha256=pack_hash, chapter=states[i][2:])
                else:
                    check(row["member"] == members[i] == (0 if chapter or i == last else min(i - 2, 3)),
                          f"wrong selected party member at {i}")
                    path = wd / f"step{i}.bin"
                check(states[i][:2] == [row["gold"], row["count"]] and path.read_bytes().hex() == row["roster"],
                      f"different tavern party at {i}")
            if not chapter:
                check(counts[0x31bfe] == 1 and counts[0x31d39] == 3, "missing member reset")
                result.update(members=[members[i] for i in range(2, last + 1)])
            result.update(roster_bytes=row["count"] * STRIDE)
            return result
        if name == "village-tab":
            members = {int(i): int(slot) for i, slot in re.findall(r"^member (-?\d+) (\d+)$", log, re.M)}
            rows = {s["step"]: s["data"] for s in record["samples"]}
            check(counts[0x31d39] == 5 and rows[2]["count"] == 4 and
                  [pulses(t)[0][0] for t in route] == ["none", "up", "enter"] + ["tab"] * 5 + ["right", "left"],
                  "unexpected village input")
            row = rows[2]
            for i in range(2, last + 1):
                row = rows.get(i, row)
                check(row["member"] == members[i] == min(i - 2, 5) % 4 and
                      states[i][:2] == [row["gold"], row["count"]] and
                      row["roster"] == rows[2]["roster"] == (wd / f"step{i}.bin").read_bytes().hex(),
                      f"village member or party mismatch at {i}")
            return dict(frames=result["frames"], members=[members[i] for i in range(2, 8)], roster_bytes=4 * STRIDE)
        if name in ("shop-preview", "shop-markers"):
            selected = (0, 1, 2, 3, 3, 2, 1, 0) if name == "shop-markers" else (0, 1, 2, 3, 2, 1, 0)
            first_preview = 14 if name == "shop-markers" else 10
            check(counts[0x332df] == counts[0x33312] > 0 and counts[0x332cd] == counts[0x33230] and
                  all(counts[pc] > 0 for pc in ((0x33419, 0x3348e) if name == "shop-markers"
                                               else (0x3342d, 0x334a2))) and
                  [states[first_preview + j][4:] for j in range(len(selected))] == [[i, 3 if i == 3 else 0] for i in selected],
                  "missing restricted member or stat preview")
            if name == "shop-markers":
                check(counts[0x32cd0] == 1 and counts[0x333d1] == counts[0x33419] ==
                      counts[0x3348e] == counts[0x334fe] > 0 and states[17][2] == states[18][2] == 3,
                      "missing stat increase, decrease or restricted member refusal")
        village = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                   if row and row[0] == "village"}
        if name == "tavern-quit":
            check(counts[0x35ed0] == 2 and counts[0x35ef0] == 1 and "game exited" in log.splitlines()
                  and [village[i][-1] for i in (8, 9, 11)] == [0, 1, 0] and states[10][2:4] == [0, 3],
                  "wrong tavern exit sequence")
            return dict(exited=True, frames=result["frames"], pack_sha256=pack_hash)
        if name == "tavern-save-load":
            check(counts[0x241e0] == 1 and counts[0x24490] == 3 and counts[0x35e78] == 1 and
                  [village[i][2] for i in (6, 7, 8, 11, 12, 15)] == [0, 1, 1, 0, 0, 1] and
                  village[13][1] == 1 and village[last][1] == 0, "wrong tavern slot sequence")
            if cfg["name"] == "tavern-muted":
                music = {int(i): (int(option), int(track)) for i, option, track in
                         re.findall(r"^village-music (\d+) (\d+) (\d+)$", log, re.M)}
                saved = decode_save(folder / "result.sav")
                check(counts[0x3131b] == counts[0x30c05] == counts[0x30c1d] == 1 and
                      counts[0x245ea] == 2 and counts[0x30c34] == 1 and
                      all(saved[SLOT_BASE + n * SLOT_STRIDE + ROSTER_SIZE + 8] == 0 for n in (1, 2)) and
                      all(music.get(i) == (0, 0) for i in expected), "CD music changed on tavern save or load")
                result["music_off"] = sorted(expected)
            result.update(save_sha256=digest(save), save_bytes=save.stat().st_size)
        if name == "church-rank":
            check(all(counts[pc] == 1 for pc in (0x348ba, 0x348eb, 0x3490b)) and counts[0x34928] == 3
                  and [village[i][4] for i in range(7, 16)] == [0, 1, 2, 3, 2, 1, 0, 3, 0]
                  and [village[i][3] for i in (18, 20, 22, 25)] == [4, 3, 2, 1],
                  "wrong promotion selection or item consumption")
            result.update(promotions=counts[0x34928])
        if name in ("store-late", "shop-switch"):
            pos = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                   if row and row[0] == "selection"}
        if name == "shop-switch":
            check(counts[0x32710] == 2 and counts[0x32740] == counts[0x3274a] == 1 and
                  [pos[i][:2] for i in (6, 7, 8, 18, 19)] == [[0, 0], [2, 0], [3, 0], [0, 0], [1, 0]],
                  "wrong selection after switching from weapons to items")
        if name == "store-late":
            check(counts[0x339cc] > 0 and counts[0x33727] == 1 and
                  [pos[i][:2] for i in (12, 18, 22, 26)] == [[6, 2], [0, 0], [8, 4], [0, 0]]
                  and [pos[i][2:] for i in (30, 31, 32, 33, 36, 42, 48)] ==
                  [[3, 0], [3, 0], [6, 3], [9, 6], [0, 0], [6, 3], [0, 0]]
                  and states[30][2] == states[31][2] == 4, "wrong stage 23 member restriction or page")
    if leave:
        check("game exited" in log.splitlines() and 4 in result["frames"]
              and [states[i][6] for i in (4, 6, 8)] == [11, 5, 11], "wrong refusal or exit")
        return dict(exited=True, **result)
    samples = {row["step"]: row["data"] for row in record["samples"]}
    if scroll:
        keys = ["none", "enter", "enter", "left", "enter", "up"] + ["down"] * 12 + ["none", "enter"]
        keys += ["up"] * 12 + ["esc"] * 3 + ["right", "left"]
        check([pulses(t)[0][0] for t in route[:len(keys)]] == keys and
              all(isinstance(t, int) for t in route[len(keys):]), "wrong spell browsing keys")
        check([counts[pc] for pc in (0x278e0, 0x281dd, 0x28223, 0x2822a, 0x2827f, 0x2828d)] ==
              [27, 13, 11, 4, 1, 1] and not counts.get(0x288f0), "missing spell scroll or MP rejection")
        positions = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                     if row and row[0] == "spell-list"}
        slot = top = 0
        for i in range(4, 32):
            slot = min(11, max(0, slot + int(keys[i] == "down") - int(keys[i] == "up")))
            top = min(slot, max(top, slot - 7))
            check(positions.get(i) == [12, top, slot, slot], f"different spell selection at {i}")
        row = samples[-1]
        units = bytes.fromhex(row["actors"])
        check(unpack_from("<H", units, 2 * STRIDE + 68)[0] == 7 and samples[35]["cursor"] == [288, 432]
              and samples[36]["cursor"] == [264, 432], "unexpected MP or cursor")
        for i in range(-1, last + 1):
            row = samples.get(i, row)
            check(units == bytes.fromhex(row["actors"]) == (wd / f"step{i}.bin").read_bytes() and
                  states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")], f"unit changed at {i}")
            if i >= 34:
                check(states[i][6] == 0 and [x * 24 for x in states[i][4:6]] == row["cursor"], "spell list still open")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(row[field]), f"wrong list {field}")
        check(set(range(4, 32)) == result["panels"].keys() and {7, 13, 16, 21, 28} <= result["frames"].keys()
              and any(i >= 36 for i in result["frames"]),
              f"missing list frames: {list(result['frames'])} panels: {sorted(panels.keys()-result['panels'].keys())}")
        result.update(actor_bytes=len(units), mp=7, list_steps=len(positions))
    elif refused_spell:
        empty = name == "spell-empty-area"
        point = 7
        before = samples[-1]
        units = bytes.fromhex(before["actors"])
        check(counts[0x27f92 if empty else 0x27fdf] == counts[0x280fa] == counts[0x2811e] == 1
              and not counts.get(0x288f0),
              "missing refusal or unexpected cast")
        check([states[i][6] for i in range(point - 2, point + 4)] == [17, 17, 16, 3, 1, 0],
              f"wrong spell cancellation: {[v[6] for v in states.values()]}")
        focus = {int(i): [int(x), int(y), int(destination)] for i, x, y, destination in
                 re.findall(r"^spell-target (\d+) (\d+) (\d+) (\d+)$", log, re.M)}
        row = before
        for i in range(-1, last + 1):
            row = samples.get(starts[i] if i >= 0 else -1, row)
            check(states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                  (wd / f"step{i}.bin").read_bytes() == units == bytes.fromhex(row["actors"]),
                  f"spell refusal changed field at {i}")
            if i in (5, 6):
                check(focus[i] == row["cursor"] + [0], "wrong spell cursor on refusal")
            if i >= 10:
                check([x * 24 for x in states[i][4:6]] == row["cursor"], "wrong cursor after cancellation")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(before[field]), f"changed {field}")
        check(result["frames"].keys() == set(range(13)), "missing spell cancellation frames")
        result.update(actor_bytes=len(units), refused_at=point)
    elif map_spell:
        transfer = name == "spell-transfer"
        keys = ["none", "enter", "enter", "left", "enter", "enter", "enter"]
        if transfer:
            keys += ["left", "left", "enter", "left", "enter"]
        else:
            keys[6:6] = ["none"] * 9
            check(route[6:15] == [135] * 9, "unexpected spell target waits")
        commit = len(keys) - 1
        check([pulses(t)[0][0] for t in route[:len(keys)]] == keys and
              all(isinstance(t, int) for t in route[len(keys):]), "wrong map spell sequence")
        focus = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                 if row and row[0] == "spell-target"}
        first = bytes.fromhex(samples[-1]["actors"])
        final = bytes.fromhex(samples[commit]["actors"])
        remaining = 550 if transfer else 560
        check(counts[0x288f0] == 1 and unpack_from("<H", first, 2 * STRIDE + 68)[0] == 600 and
              unpack_from("<H", final, 2 * STRIDE + 68)[0] == remaining, "wrong MP cost")
        if transfer:
            check(counts[0x2b6cc] == 2 and all(counts[pc] == 1 for pc in (0x27ff9, 0x2800a, 0x28b65)) and
                  first[:2] == bytes([12, 18]) and final[:2] == bytes([9, 18]) and
                  samples[8]["cursor"] == [240, 432] and samples[10]["cursor"] == [216, 432],
                  "missing rejected or accepted teleport")
        else:
            check(counts[0x28bc9] == counts[0x28c04] == 1 and counts[0x28bfe] == 5 and
                  first[5:4 * STRIDE:STRIDE] == bytes([128, 128, 0, 128]) and
                  final[5:4 * STRIDE:STRIDE] == bytes([0, 0, 128, 0]), "wrong restored actions")
        row = samples[-1]
        for i in range(-1, last + 1):
            row = samples.get(i, row)
            units = bytes.fromhex(row["actors"])
            check(units == (first if i < commit else final) == (wd / f"step{i}.bin").read_bytes() and
                  states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")], f"map spell state differs at {i}")
            if 5 <= i < commit:
                check(focus[i] == row["cursor"] + [int(transfer and i >= 6)], f"different spell target at {i}")
            if i >= commit:
                check(states[i][6] == 0 and [x * 24 for x in states[i][4:6]] == row["cursor"], "wrong spell handoff")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(row[field]), f"wrong spell {field}")
        aimed = {8, 9, 10} <= result["frames"].keys() if transfer else any(5 <= i < commit for i in result["frames"])
        check(aimed and any(i >= commit for i in result["frames"]), f"missing spell frames: {list(result['frames'])}")
        result.update(actor_bytes=len(final), mp=remaining)
    elif guarded:
        # 不满足事件条件时只提交待机的落点、朝向和行动位。
        actor, destination, direction = {
            "gate-22": (0, (2, 12), 1), "gate-28": (0, (19, 1), 2), "gate-35": (8, (19, 6), 1),
            "gate-37": (0, (4, 12), 0), "gate-38": (0, (12, 13), 2),
        }[name]
        before = samples[-1]
        raw = bytearray.fromhex(before["actors"])
        pos = actor * STRIDE
        check(counts[0x160bd] == 1 and raw[pos + 5] == 0 and
              [states[i][6] for i in range(6)] == [0, 1, 1, 3, 3, 0], "wrong wait or arrival menu")
        raw[pos:pos+2] = bytes(destination)
        raw[pos + 3], raw[pos + 5] = direction, 128
        focus = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                 if row and row[0] == "focus"}
        row = before
        for i in range(-1, last + 1):
            row = samples.get(starts[i] if i >= 0 else -1, row)
            current = bytearray((wd / f"step{i}.bin").read_bytes())
            if i in (3, 4):
                # 原版预览已写入单位位置。移植版由 walking_cell 持有，确认待机后才提交。
                check(tuple(focus[i][-2:]) == destination and current[pos:pos+2] ==
                      bytes.fromhex(before["actors"])[pos:pos+2], "wrong movement preview")
                current[pos:pos+2] = bytes(destination)
            check(row["flags"] == before["flags"] and row["rewards"] == before["rewards"]
                  and states[i][:4] == [before[k] for k in ("gold", "count", "tiles", "detail")]
                  and row["gold"] == before["gold"] and current == bytes.fromhex(row["actors"]),
                  f"unexpected arrival change at {i}")
            if i >= 5:
                check(bytes.fromhex(row["actors"]) == raw and [x*24 for x in states[i][4:6]] == row["cursor"],
                      "wrong position or unit state on return")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(before[field]), f"changed {field}")
        check(result["frames"].keys() == set(range(8)), "missing arrival frame")
        result.update(actor_bytes=len(raw), gold=before["gold"])
    elif poor:
        before = bytearray.fromhex(samples[-1]["actors"])
        slot = 9 * STRIDE
        check(before[slot + 8] == 5 and samples[-1]["gold"] == 29999 and
              counts[0x39097] == counts[0x390a2] == counts[0x390b5] == 1 and
              not counts.get(0x390ba) and samples[5]["flags"] == samples[-1]["flags"],
              "incorrect merchant gate")
        before[slot + 1] = 18
        before[slot + 3] = 2
        before[slot + 5] = 128
        check(before == bytes.fromhex(samples[5]["actors"]), "unexpected sale or movement")
        for i in (-1, 5, last - 1, last):
            row = samples[i]
            check(states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                  [24 * x for x in states[i][4:6]] == row["cursor"] and
                  (wd / f"step{i}.bin").read_bytes() == bytes.fromhex(row["actors"]), f"wrong merchant state {i}")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(samples[last][field]), f"wrong merchant {field}")
        check(result["frames"].keys() == frames.keys(), f"missing merchant frames: {frames.keys()-result['frames'].keys()}")
        result.update(actor_bytes=len(before), gold=samples[last]["gold"])
    elif track_focus:
        # sub_2B4F0 @0x2b82d 选敌回绕，sub_2BAE0 @0x2bc67 扫过所有不可行动单位。
        targeting = name == "target-cycle"
        keys = [pulses(t)[0][0] for t in route]
        if targeting:
            check(keys == ["none", "enter", "enter", "enter", "z", "z", "esc", "esc", "esc", "right", "left"]
                  and counts[0x2b822] == 2 and counts[0x2b82d] == counts[0x15f72] == 1 and
                  not counts.get(0x18d60), "wrong attack target cycle")
            modes = [0, 1, 3, 7, 7, 7, 3, 1, 0, 0, 0]
        elif name == "ring-edge":
            cameras = {int(i): [int(x), int(y)] for i, x, y in
                       re.findall(r"^camera (\d+) (\d+) (\d+)$", log, re.M)}
            check(keys == ["none", "enter", "esc", "right", "left"] and
                  counts[0x159ba] == counts[0x159cd] == counts[0x159e3] == 4 * counts[0x15860] and
                  counts[0x14b3c] == 6 and [cameras[0], cameras[1]] == record["cameras"] == [[24, 24], [24, 24]]
                  and result["frames"].keys() == {1, 2, 3, 4},
                  "wrong offscreen system menu")
            result["menu_camera"] = cameras[1]
            modes = [0, 4, 0, 0, 0]
        elif name == "cursor-outside":
            # sub_2CC20 @0x2cc46 先剔除视口外的光标。进入移动选格后直接取消。
            check(keys == ["none", "enter", "esc", "right", "left"] and counts[0x2cc46] > 0 and
                  counts[0x15470] == 1 and not counts.get(0x15d00), "wrong offscreen cursor path")
            modes = [0, 1, 0, 0, 0]
        else:
            check(keys == ["none", "z", "right", "left"] and counts[0x2bc67] == 1,
                  "no exhausted roster scan")
            modes = [0] * 4
        check([states[i][6] for i in range(last + 1)] == modes, "wrong field mode during cursor input")
        focus = {int(row[1]): list(map(int, row[2:4])) for row in map(str.split, log.splitlines())
                 if row and row[0] == "focus"}
        units = bytes.fromhex(samples[-1]["actors"])
        row = samples[-1]
        check(all(all(s[key] == row[key] for key in ("actors", "flags", "rewards", "tiles", "detail", "gold"))
                  for s in samples.values()), "cursor input changed field data")
        for i, start in enumerate(starts):
            row = samples.get(start, row)
            check(bytes.fromhex(row["actors"]) == units == (wd / f"step{i}.bin").read_bytes() and
                  states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                  focus[i] == row["cursor"], f"changed units or wrong cursor at step {i}")
        check(([focus[i] for i in (3, 4, 5)] == [[384, 360], [408, 384], [384, 360]]) if targeting else
              focus[0] == focus[1] == [384, 384], "incorrect focus after cycling")
        result.update(actor_bytes=len(units), focus=focus)
    elif abort:
        bare = name == "attack-bare"
        if bare:
            before = bytes.fromhex(samples[-1]["actors"])
            check(counts[0x15de5] == counts[0x15e23] == 1 and not counts.get(0x15f72) and
                  before[10:26] == bytes([128, 255]) * 8 and before[39] == 2 and
                  bytes.fromhex(samples[3]["actors"]) == before[:5] + bytes([128]) + before[6:] and
                  samples[4]["cursor"] == [336, 336], "wrong forced wait, inventory or silence")
        else:
            check(counts[0x15f72] == 1, "attack target not cancelled")
        check(not counts.get(0x18d60) and
              [pulses(t)[0][0] for t in route] == ["none"] + ["enter"] * 3 + ["esc"] * 3 + ["right", "left"],
              "different attack inputs")
        modes = [0, 1, 3, 0, 0, 0, 0, 0, 0] if bare else [0, 1, 3, 7, 3, 1, 0, 0, 0]
        check([states[i][6] for i in range(9)] == modes, "wrong attack input mode")
        # 选敌时活动存档仍保留落点。读取 fdps_session_cursor 的实时目标格。
        focus = {int(row[1]): list(map(int, row[2:4])) for row in map(str.split, log.splitlines())
                 if row and row[0] == "focus"}
        focus[-1] = [x * 24 for x in states[-1][4:6]]
        row = samples[-1]
        for i in range(-1, last + 1):
            row = samples.get(i, row)
            check(row["actors"] == samples[3 if bare and i >= 3 else -1]["actors"] and
                  row["actors"] == (wd / f"step{i}.bin").read_bytes().hex() and
                  states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                  focus[i] == row["cursor"], f"changed unit or focus after cancel {i}")
        check(result["frames"].keys() == frames.keys(), f"missing cancellation frames: {list(result['frames'])}")
        result.update(actor_bytes=len(bytes.fromhex(row["actors"])))
    elif rollback:
        check(counts[0x156b2] == counts[0x156ee] == 1 and [states[i][6] for i in range(6)] == [0, 1, 1, 3, 1, 0],
              "wrong movement cancellation")
        before, moved, returned = (bytes.fromhex(samples[i]["actors"]) for i in (-1, 3, 4))
        check(moved[:4] == bytes([15, 16, 0, 1]) and before[3] == 2 and returned[3] == 1 and
              before[:3] + before[4:] == returned[:3] + returned[4:], "wrong facing after cancellation")
        focus = {int(row[1]): list(map(int, row[2:])) for row in map(str.split, log.splitlines())
                 if row and row[0] == "focus"}
        focus[-1] = [24 * x for x in states[-1][4:6]]
        data = samples[-1]
        for i in range(-1, last + 1):
            data = samples.get(i, data)
            actual = (wd / f"step{i}.bin").read_bytes()
            if i == 3:
                # SDL 仅在行动完成时提交坐标。从战场取出正在移动的单位和实际显示格。
                check(focus[i][2] == 1 and actual[:2] == before[:2], "missing preview before cancellation")
                actual = bytes(focus[i][3:]) + actual[2:]
            check(states[i][:4] == [data[k] for k in ("gold", "count", "tiles", "detail")] and
                  focus[i][:2] == data["cursor"] and actual == bytes.fromhex(data["actors"]), f"different movement at {i}")
        check((wd / f"step{last}.bin").read_bytes() == returned, "movement changed after rollback")
        check(result["frames"].keys() == frames.keys(), f"missing movement frames: {list(result['frames'])}")
        result.update(actor_bytes=len(returned))
    elif reload:
        check(counts[0x23e20] == counts[0x1539d] == 2 and counts[0x15413] == 1 and
              all(counts[pc] == 1 for pc in (0x14f88, 0x1534a, 0x150c7, 0x15333)) and
              [states[i][6] for i in (5, 7, 11, 12, 16, 19, 21, 25, 26)] == [11, 0, 11, 0, 4, 11, 0, 11, 0],
              "wrong field save or reload confirmation")
        check(samples[1]["cursor"] != samples[-1]["cursor"] and samples[12] == samples[-1] and
              samples[13] == samples[1], "missing field reload")
        row = samples[-1]
        for i in range(-1, last + 1):
            row = samples.get(i, row)
            check(states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                  [x * 24 for x in states[i][4:6]] == row["cursor"] and
                  (wd / f"step{i}.bin").read_bytes() == bytes.fromhex(row["actors"]), f"wrong field reload at {i}")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(row[field]), f"incorrect {field}")
        check({5, 11, 12} <= result["frames"].keys(), f"missing reload frame: {list(result['frames'])}")
        result.update(pack_sha256=pack_hash, actor_bytes=row["count"] * STRIDE, save_bytes=save.stat().st_size,
                      save_sha256=digest(save))
    elif cures:
        check(all(counts[pc] == 2 for pc in (0x262a0, 0x1f7d0, 0x1f910, 0x25cc0))
              and counts[0x2b822] == 1, "incomplete recovery or target cycle")
        check(not any(i in samples for block in cure_frames for i in block[1:]), "guest moved during idle")
        for i, status in ((-1, (4, 3)), (10, (4, 0)), (27, (0, 0))):
            row = samples[i]
            units = bytes.fromhex(row["actors"])
            check(units[STRIDE + 37:STRIDE + 39] == bytes(status), f"wrong original cure at {i}")
            for j in (range(i, i + 10) if i >= 0 else [-1]):
                check(states[j][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                      [x * 24 for x in states[j][4:6]] == row["cursor"] and states[j][6] == 0,
                      f"wrong recovery map or focus at {j}")
                check((wd / f"step{j}.bin").read_bytes() == units, f"wrong recovery units at {j}")
        for field in ("flags", "rewards"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(samples[27][field]), f"incorrect {field}")
        check(all(result["frames"].keys() & set(block) for block in cure_frames),
              f"missing recovery frame: {list(result['frames'])}")
        result.update(actor_bytes=len(units), uses=2)
    elif shop:
        # 包括余额不足、满袋和取消等没有交易的操作，任一时刻都不能提前扣款或换掉装备。
        if name == "shop-armor":
            check(counts[0x333bd] == counts[0x334ea] > 0 and counts[0x33570] == counts[0x3365d] > 0 and
                  [states[i][4] for i in range(8, 23)] == [0] * 5 + [1] * 5 + [0] * 5 and
                  set(samples) == {-1, 2},
                  "wrong armor preview, member or unexpected purchase")
        if name == "weapon-return":
            check(counts[0x3616a] == counts[0x34210] == 1 and set(samples) == {-1, 2},
                  "wrong weapon shop transfer cancellation")
        if name == "church-inspect":
            check(counts[0x35c2c] == counts[0x33f80] == counts[0x16300] == 1 and set(samples) == {-1, 2},
                  "wrong church inspection or modified party")
        if name == "shop-signed-mp":
            actor = bytes.fromhex(samples[2]["roster"])
            check(set(samples) == {-1, 2} and unpack_from("<hh", actor, 68) == (-256, 700)
                  and counts[0x17786] == counts[0x35a05] == 1, "wrong signed MP status gauge")
        if name == "shop-stat":
            actor = bytes.fromhex(samples[2]["roster"])
            check(set(samples) == {-1, 2} and actor[34:37] == bytes([2, 3, 4]) and actor[64:68] == bytes(4)
                  and all(counts[pc] == 1 for pc in (0x35a05, 0x165a7, 0x16695, 0x16711, 0x1674f)),
                  "missing empty HP gauge, boosts or inventory return")
        if name in ("shop-pass", "church-pass"):
            transfer = 18 if name == "church-pass" else 20
            before, after = (bytes.fromhex(samples[i]["roster"]) for i in (2, transfer))
            check(set(samples) == {-1, 2, transfer} and before[10:12] == bytes([64, 2]) and after[10:24] == before[12:26]
                  and after[STRIDE + 10:STRIDE + 12] == bytes([0, 2]) and samples[transfer]["gold"] == samples[2]["gold"]
                  and all(counts[pc] == 1 for pc in (0x34396, 0x343df, 0x25cc0, 0x24d70, 0x25d20)),
                  "missing full bag rejection or transfer")
        current = samples[-1]
        for i, state in states.items():
            current = samples.get(i, current)
            check(state[:2] == [current["gold"], current["count"]], f"wrong shop balance or party size at {i}")
            if current["count"]:
                check((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(current["roster"]),
                      f"wrong shop party at {i}")
        check(current["count"] > 0, "no party loaded")
        result.update(roster_bytes=current["count"] * STRIDE, gold=current["gold"])
    else:
        check(result["panels"].keys() == panels.keys(), "wrong chest dialogue")
        if event_chest:
            check(all(counts[pc] == 1 for pc in (0x184f0, 0x188b8, 0x188d8, 0x370e0))
                  and set(samples) == {-1, 6, 7, 8} and samples[7]["cursor"] == [72, 264]
                  and samples[8]["cursor"] == [48, 264], "missing chest event or cursor response")
            before, after = samples[-1], samples[6]
            check(bytes.fromhex(before["rewards"])[:3] == bytes([2, 7, 0]) and
                  bytes.fromhex(before["flags"]) == bytes(32) and
                  bytes.fromhex(after["flags"]) == bytes(16) + b"\x01" + bytes(15) and
                  all(before[key] == after[key] for key in ("rewards", "tiles", "detail", "gold")),
                  "event chest must keep its original reward and terrain")
            expected = bytearray.fromhex(before["actors"])
            expected[5] |= 128
            for slot in range(6, 35):
                expected[slot * STRIDE + 52] &= 0xf0
            check(bytes.fromhex(after["actors"]) == expected, "wrong strategy change")
            row = before
            for i in range(last + 1):
                row = samples.get(i, row)
                check((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(row["actors"]) and
                      states[i][:4] == [row[k] for k in ("gold", "count", "tiles", "detail")] and
                      [24 * x for x in states[i][4:6]] == row["cursor"], f"chest event differs at {i}")
            check(states[4][-1] == states[5][-1] == 522 and states[6][6:] == [0, 0] and
                  {0, 4, 5, 7, 8} <= result["frames"].keys(), "wrong chest handoff or field frame")
            result["changed_strategies"] = sum(a != b for a, b in zip(bytes.fromhex(before["actors"])[52::STRIDE],
                                                                      expected[52::STRIDE], strict=True))
        if name != "chest-refuse":
            check(last in result["frames"], "different field after chest")
        # SDL 在确认待机时才提交预览坐标。比较读档、换物写回和退出对话后的正式单位表。
        for i in [-1, *([last - 1] if name == "chest-exchange" else []), last]:
            data = samples[i]
            check(states[i][:4] == [data[k] for k in ("gold", "count", "tiles", "detail")],
                  f"chest map or funds differ at {i}")
            check((wd / f"step{i}.bin").read_bytes() == bytes.fromhex(data["actors"]), f"chest actors differ at {i}")
        for field in ("rewards", "flags"):
            check((wd / f"{field}.bin").read_bytes() == bytes.fromhex(samples[last][field]), f"incorrect {field}")
        check(states[last][6:] == [0, 0] and [24 * x for x in states[last][4:6]] == samples[last]["cursor"],
              "chest did not return to the same cell")
        result.update(actor_bytes=samples[last]["count"] * STRIDE, gold=samples[last]["gold"])
    return result


def title_load_cancel(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    check([pulses(t)[0][0] for t in record["scenario"]["route"]] == ["none", "up", "esc", "down", "up"] and
          counts[0x24490] == counts[0x2470c] == counts[0x2a8b5] == 1 and
          not counts.get(0x31210) and not counts.get(0x23e20) and
          all(f["state"][:3] == [0, 0, 0] for f in record["frames"]), "unexpected manual load or chapter entry")
    targets = []
    for i in range(5):
        with Image.open(folder / f"step{i:04d}.png") as frame:
            targets.append(frame.convert("RGB").tobytes())
    check(targets[0] != targets[1] and targets[2] == targets[4] != targets[3], "no response to title input")
    run("title-load-cancel", *(str(zlib.crc32(raw)) for raw in targets[:2]))
    for i, raw in enumerate(targets):
        check((wd / f"step{i}.rgb").read_bytes() == raw, f"different slot or title frame {i}")
    return dict(frames={i: checksum(raw) for i, raw in enumerate(targets)})


def defeat_continue(run, home, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    pack_hash = disc_pack(home, wd, 1)
    route = record["scenario"]["route"]
    check([pulses(t)[0][0] for t in route[:10]] == ["none"] + ["enter"] * 5 + ["esc", "down", "down", "enter"]
          and all(isinstance(t, int) for t in route[10:]) and counts[0x1dd0d] == counts[0x29393] == 1
          and counts[0x2a2b0] == counts[0x23e20] == counts[0x2a8e2] == 2,
          "wrong defeat, title or continue path")
    targets = {}
    for i in (4, 6, 7, 8, 9):
        with Image.open(folder / f"step{i:04d}.png") as frame:
            targets[i] = frame.convert("RGB").tobytes()
    check(checksum(targets[6]) == image(folder, record, "title") and
          checksum(targets[9]) == image(folder, record, "ready") == image(folder, record, "end"),
          "original did not return to the same title and field")
    steps = ["none=11000,0,0"] + ["Return=9200,0,0"] * 3 + [f"Return=38000,{zlib.crc32(targets[4])},0"]
    log = run("defeat-continue", *steps, str(zlib.crc32(targets[9])))
    units = (wd / "step-1.bin").read_bytes()
    check("defeat waiting" in log.splitlines() and checksum(units) == record["loaded"]["actor_sha256"] and
          (wd / "step4.bin").read_bytes() != units == (wd / "step9.bin").read_bytes(), "wrong party on continue")
    for i, raw in targets.items():
        check((wd / f"step{i}.rgb").read_bytes() == raw, f"different defeat or resume frame at {i}")
    return dict(pack_sha256=pack_hash, actor_bytes=len(units), frames={i: checksum(raw) for i, raw in targets.items()})


def defeat(run, folder, record, wd, save, counts):
    save.write_bytes((folder / "fixture.sav").read_bytes())
    route = record["scenario"]["route"]
    first, last = (record["samples"][j]["data"] for j in (0, -1))
    units = bytes.fromhex(last["actors"])
    indices = [i for i, token in enumerate(route) if not isinstance(token, int)]
    check([pulses(route[i])[0][0] for i in indices] == ["enter"] * 4
          and counts[0x1dd0d] == counts[0x1d990] == 1 and not counts.get(0x2db50)
          and record["frames"][-1]["state"][6] == 1 and units[3 * STRIDE + 5] == 1 and units[60] == 75,
          "wrong defeat from type 5 loot")
    steps, groups = [], []
    for i, start in enumerate([0, *indices]):
        key = "none" if i == 0 else "Return"
        delay = (11000, 9200, 9200, 9200, 38000)[i]
        labels = ["end"] if i == 4 else [f"step{j:04d}" for j in range(start, indices[i])]
        group = replay_frame_group(folder, labels)
        groups.append(group)
        steps.append(replay_step_arg(key, delay, group))
    log = run("defeat", *steps)
    check("defeat waiting" in log.splitlines() and
          (wd / "step-1.bin").read_bytes() == bytes.fromhex(first["actors"]) and
          (wd / "step4.bin").read_bytes() == units, "different defeat status")
    frames = {}
    for i, group in enumerate(groups):
        path = wd / f"step{i}.rgb"
        check(path.is_file() and digest(path) in group, f"different defeat screen at {i}")
        frames[group[digest(path)][0]] = digest(path)
    return dict(frames=frames, actor_bytes=len(units), defeat=True)


def driver_diagnostics(game, cfg, debug, counts):
    """核对顶层安装返回值。嵌套调用的结果以 0xfa 缩进，不能当作驱动句柄。"""
    silent = "sbtype=none\n" in cfg["config"]
    calls = [b"AIL_startup()", b"AIL_install_MDI_INI()", b"AIL_install_DIG_INI()", b"AIL_shutdown()"]
    check(all(debug.count(k) == 1 for k in calls) and
          [debug.index(k) for k in calls] == sorted(debug.index(k) for k in calls), "wrong driver lifecycle")
    rows = [row.strip() for row in debug.splitlines() if row.strip().startswith((b"[", b"Result = "))]
    installed = []
    for call in calls[1:3]:
        i = next((i for i, row in enumerate(rows) if row.endswith(call)), len(rows))
        check(i + 1 < len(rows) and re.fullmatch(rb"Result = 0x[0-9a-fA-F]+", rows[i + 1]),
              "missing MDI or DIG install result")
        installed.append(int(rows[i + 1].split()[-1], 16) != 0)
    if "miles" in cfg:
        from guest_coverage.miles import verify_log

        return verify_log(game, cfg["miles"]["profile"], debug, installed)
    check(installed == [not silent, not silent], "wrong MDI or DIG install result")
    check((b"AIL_start_sample(" in debug) != silent and (b"AIL_allocate_sequence_handle(" in debug) != silent,
          "driver calls disagree with installed hardware")
    if "sbbase=240\n" in cfg["config"]:
        check(debug.count(b"AIL_get_IO_environment(") == 2 and b"\xfaResult = 576" in debug,
              "no 0x240 driver port lookup")
    parse, rule = (0x47488, 0x47396) if game == "fd2" else (0x521cd, 0x520c7)
    check(counts[parse] > 0 and counts.get(rule, 0) == (0 if "set TZ=UTC0\n" in cfg["config"] else 2 * counts[parse]),
          "wrong guest time zone rules")
    return dict(drivers_installed=not silent, tz_parses=counts[parse])


def compare(binary, home, parent, folder, record, counts):
    cfg = record["scenario"]
    game, name = cfg["game"], cfg["name"]
    app = "fd2_replay_test" if game == "fd2" else "fdps_launcher_test"
    app = binary / (app + (".exe" if os.name == "nt" else ""))
    wd = work_directory(parent, [home, folder.parent], name + "-")
    save = wd / ("FD2.SAV" if game == "fd2" else "FDE.SAV")
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               FD2SDL_CONFIG="none", FDPSSDL_CONFIG="none", TMP=str(wd), TEMP=str(wd), TMPDIR=str(wd))
    env[game.upper() + "SDL_SAVE_PATH"] = str(save)
    for key in ("FD2SDL_APP_PCM_CAPTURE_DIR", "FD2SDL_FIELD_RNG_SEED"):
        env.pop(key, None)

    def run(*args):
        before = save.read_bytes() if save.exists() else None
        # 两路输出共用一个句柄时，SDL 的警告可能插入尚未写完的随机数记录。
        with (wd / "game.log").open("xb") as output, (wd / "diagnostics.log").open("xb") as diagnostics:
            subprocess.run([app, home, *args], cwd=wd, env=env, stdin=subprocess.DEVNULL,
                           stdout=output, stderr=diagnostics, check=True, timeout=100)
        if name == "first-save":
            check(before is None and save.is_file(), "no first save")
        elif name in ("first-tavern", "first-hotel"):
            check(before is None and save.read_bytes() == (folder / "result.sav").read_bytes(),
                  "different first manual save")
        elif name in ("victory-flash-28", "victory-dark-23", "victory-handoff-21", "tavern-save-load",
                      "tavern-muted", "field-reload"):
            check(before != save.read_bytes() == (folder / "result.sav").read_bytes(), "different final save")
        else:
            check(before == (save.read_bytes() if save.exists() else None), "unexpected save write")
        return "\n".join((wd / file).read_text("utf8", errors="replace") for file in ("game.log", "diagnostics.log"))

    if name == "first-save":
        result = first_save(run, home, folder, record, wd, save, counts)
    elif name == "first-tavern":
        result = first_tavern(run, folder, record, wd, save, counts)
    elif name == "first-hotel":
        result = first_hotel(run, folder, record, wd, counts)
    elif name == "defeat-token":
        result = defeat(run, folder, record, wd, save, counts)
    elif name == "defeat-continue":
        result = defeat_continue(run, home, folder, record, wd, save, counts)
    elif name == "title-load-cancel":
        result = title_load_cancel(run, folder, record, wd, save, counts)
    elif name == "intro-item-26":
        result = intro_item(run, folder, record, wd, save, counts)
    elif name in ("town-cancel-slot", "depart-town-16", "depart-town-18", "depart-town-20"):
        result = prepare_cancel(run, folder, record, wd, save, counts)
    elif game == "fd2" and name == "idle-title-intro":
        result = uninterrupted_intro(run, folder, record, wd, save, counts)
    elif game == "fd2" and name in ("intro-waves-22", "intro-final-29", "intro-scroll-24"):
        result = deploy_wave(run, folder, record, wd, save, counts)
    elif game == "fd2" and name in ("spell-navigate", "inventory-navigate"):
        result = list_navigation(run, folder, record, wd, save, counts)
    elif game == "fd2" and cfg.get("sample") == "growth":
        result = growth(run, folder, record, wd, save, counts)
    elif game == "fd2" and (name.startswith(("store-", "temple-")) or name in ("hotel-quit", "hotel-clock")):
        result = prepare_service(run, folder, record, wd, save, counts)
    elif game == "fd2" and name in ("move-revert", "move-corner"):
        result = move_revert(run, folder, record, wd, save, counts)
    elif game == "fd2" and name == "loot-bounty":
        result = bounty(run, folder, record, wd, save, counts)
    elif name in ("march-26", "ai-triple-event"):
        result = field_action(run, folder, record, wd, save, counts)
    elif game == "fd2" and cfg.get("sample") == "loot":
        result = loot(run, folder, record, wd, save, counts)
    elif game == "fd2" and name == "victory-hotel-exit":
        result = victory_hotel(run, folder, record, wd, save, counts)
    elif game == "fd2" and name == "victory-handoff-21":
        result = victory_handoff(run, folder, record, wd, save, counts)
    elif game == "fd2" and name.startswith("victory-"):
        result = victory(run, home, folder, record, wd, save, counts)
    elif name in ("hotel-reject", "hotel-keypad"):
        result = hotel_reject(run, folder, record, wd, save, counts)
    elif name == "hotel-load":
        result = hotel(run, folder, record, wd, save, counts)
    elif "miles" in cfg or (game == "fd2" and name.startswith("dos-")) or name in (
            "system-reload", "system-refuse", "field-exit", "field-ail-exit", "title-exit", "math-title-exit",
            "choice-exit", "opening-key-exit"):
        result = system_menu(run, folder, record, wd, save, counts)
    elif name in ("system-options", "options-restore"):
        result = options(run, folder, record, wd, save)
    elif name == "map-tall":
        result = tall_map(run, folder, record, wd, save, counts)
    elif name == "overview-16":
        result = overview(run, folder, record, wd, save, counts)
    elif name in ("attack-return", "attack-keypad", "give-last", "teleport-refuse", "spell-empty", "focus-last"):
        result = field_return(run, folder, record, wd, save, counts)
    elif game == "fd2" and name.startswith("items-"):
        result = items(run, folder, record, wd, save, counts)
    elif game == "fd2" and cfg.get("sample") == "actors":
        result = field_action(run, folder, record, wd, save, counts)
    elif name == "opening-chapter":
        result = chapter(run, folder, record, wd)
    elif name in ("opening-return", "village-orders", "village-rooms") or name.startswith("depart-"):
        result = opening_return(run, home, folder, record, wd, save, counts)
    elif name == "award-return":
        result = stage26_awards(run, home, folder, record, wd, save, counts)
    elif name == "objective-no-item":
        result = victory_handoff_17(run, home, folder, record, wd, save, counts)
    elif name in ("ending-movie", "ending-short", "ending-return"):
        result = ending_movie(run, home, folder, record, wd, save, counts)
    elif name in ("revive-after-04", "revive-after-10"):
        result = revive(run, home, folder, record, wd, save)
    elif name in ("demo-exit", "demo-two-passes"):
        result = demo(run, record, counts, wd)
    elif game == "fdps" and name in ("disc-switch-1", "disc-switch-2", "disc-empty-1"):
        result = switch_disc(run, home, folder, record, wd, save, counts)
    elif game == "fdps" and (name.startswith("dos-") or name in SHOP_FRAMES or
                             name in ("battle-exit", "battle-ail-exit", "battle-mdi-exit",
                                      "battle-cache-exit", "tavern-clock", "tavern-muted") or
                             cfg.get("sample") in ("chest", "battle")):
        result = play_steps(run, home, folder, record, wd, save, counts)
    else:
        raise ValueError(f"missing comparison for {name}")
    if "ail.log" in record["files"]:
        debug = (folder / "ail.log").read_bytes()
        calls = [b"AIL_startup()", b"AIL_install_DIG_INI()", b"AIL_start_sample(", b"AIL_shutdown()"]
        if name.startswith("dos-") or "miles" in cfg:
            result.update(driver_diagnostics(game, cfg, debug, counts))
        else:
            check(all(debug.count(k) for k in calls) and debug.index(calls[0]) < debug.index(calls[-1]),
                  "incomplete original audio driver log")
        result.update(ail_sha256=checksum(debug), guest_samples=debug.count(b"AIL_start_sample("))
        if cfg.get("fd2_mdi") and result.get("drivers_installed", True):
            check(debug.count(b"AIL_install_MDI_driver_file(SBPRO2.MDI,") == 1 and
                  re.search(rb"AIL_allocate_sequence_handle\(0x[0-9A-Fa-f]+\)\s+Result = 0x[1-9A-Fa-f]", debug)
                  and counts[0x49f92] == counts[0x40523] == counts[0x497f0] > 0 and counts[0x48f90] > 0,
                  "missing MDI driver, sequence handle or timer service")
            result.update(mdi_service=counts[0x48f90])
        if name in ("hotel-clock", "tavern-clock"):
            parse, rule = (0x47488, 0x47396) if game == "fd2" else (0x521cd, 0x520c7)
            check(counts[rule] == 2 * counts[parse] > 0, "incomplete DOS time zone rules")
            result["tz_parses"] = counts[parse]
    result.update(binary_sha256=digest(app), log_sha256=digest(wd / "game.log"),
                  diagnostics_sha256=digest(wd / "diagnostics.log"))
    shutil.rmtree(wd)
    return result
