"""从第 27 关同一份存档核对队员施法的范围、窗口、音源和结算。"""
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack_from
from statistics import median
import sys
import tempfile
import time

from PIL import Image, ImageStat

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps.verify_field_damage_session import duel_parameters
from fdps_record_dialogue_pages import captured_frames
from fdps_reference_cel import cel_frame
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_stage17_window import saf_sample_frames
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def cast_frames(recording, frames):
    # 镜头中央的星芒消失后，右下方 11 人才同时出现白色光球。区域亮度仅区分两段，匹配检查整窗。
    groups = {"overlay": {}, "targets": {}}
    star = False
    for digest, path in sorted(frames.items(), key=lambda item: item[1]):
        with Image.open(recording / path) as shot:
            view = shot.convert("RGB")
            middle = ImageStat.Stat(view.crop((280,140,360,240))).mean[0]
            party = ImageStat.Stat(view.crop((390,260,580,380))).mean[0]
        if middle > 90:
            groups["overlay"][digest] = path
            star = True
        elif star and party > 100:
            groups["targets"][digest] = path
    assert all(groups.values())
    return groups


def backdrop_frames(recording, frames):
    # 红云经过中央空地。换敌时第二名敌人的绿甲从左边缘进入画面。
    groups = {"first": {}, "switch": {}, "last": {}}
    for key, path in sorted(frames.items(), key=lambda item: item[1]):
        with Image.open(recording / path) as shot:
            view = shot.convert("RGB")
            if view.getpixel((345,175)) != (36,0,0):
                continue
            edge = view.crop((0,50,35,330))
            entering = any(g > 95 and g > r + 12 and g > b + 3 for r,g,b in edge.getdata())
        if entering:
            assert not groups["last"]
            groups["switch"][key] = path
        else:
            groups["last" if groups["switch"] else "first"][key] = path
    assert all(groups.values())
    return groups


def spell_damage(seed, power, chance=100):
    first = (1103515245 * seed + 12345) & 0xffffffff
    if (first >> 16 & 32767) % 100 >= chance:
        return 0, first
    roll = (1103515245 * first + 12345) & 0xffffffff
    return power*9//10 + power*((roll>>16 & 32767)%100)//1000, roll


def saf_frames(data):
    count, table = unpack_from("<HI", data, 12)
    return [unpack_from("<hhBB", data, unpack_from("<I", data, table+4*i)[0]) for i in range(count)]


def duel_frames(recording, native, units, install):
    # 原版在第一拍 L 段扣 MP。用上方 MP 槽定位这次实际刷新，再按原版 SAF 的帧时长区分起手、命中与收尾。
    state = native["states"]
    spell, caster = state["spell"], state["caster"]
    cost = duel_parameters(install, units, caster, state["targets"][0], spell)[4]
    mp, maximum = unpack_from("<HH", units, 80*caster+68)
    def bar_width(value):
        return (125*value+maximum-1)//maximum
    probe = 2*(172+125-(bar_width(mp)+bar_width(mp-cost))//2)
    times = {row["file"]:row["wgc_timestamp_100ns"]//10000 for row in native["captures"]["cast"]["frames"]}
    archive = dict(iter_resources(install / "MISC.VFS", ".SAF"))
    begin, hit, end = (saf_frames(archive[f"MISC.VFS/M{part}{spell:02}.SAF"]) for part in "BLE")
    def length(frames):
        return sum(max(1, f[1]) for f in frames)
    switching = len(state["targets"]) == 2
    last_hit = max(i for i,f in enumerate(hit) if f[3])
    switch_tick = length(hit[:last_hit])+1
    duel = []
    returned = None
    for digest, name in sorted(state["frames"]["cast"].items(), key=lambda row: row[1]):
        stamp = times[Path(name).name]
        with Image.open(recording / name) as shot:
            view = shot.convert("RGB")
            if view.getpixel((14,354)) != (166,89,28) or view.getpixel((50,356)) != (255,182,28):
                if duel and duel[-1][1] and returned is None:
                    returned = stamp
                continue
            bar = view.getpixel((probe,44))
        if bar in ((105,162,227), (109,56,12)):
            duel.append((stamp, bar == (109,56,12), digest, name))
    assert duel and not duel[0][1] and duel[-1][1] and returned is not None
    charged = next(t for t, spent, _, _ in duel if spent)
    groups = {key:{} for key in (("begin","impact","switch","end") if switching else ("begin","impact","end"))}
    for stamp, spent, digest, name in duel:
        dt = stamp-charged
        if not spent and -40*(length(begin)-2) < dt < -40:
            groups["begin"][digest] = name
        elif spent and 35 <= dt < 40*(switch_tick if switching else length(hit))-50:
            groups["impact"][digest] = name
        elif switching and spent and 40*(switch_tick+2) < dt < 40*(switch_tick+14):
            groups["switch"][digest] = name
        elif spent and (0 < returned-stamp < 40*length(end)-60 if switching else dt > 40*length(hit)+50):
            groups["end"][digest] = name
    assert all(groups.values()), {key:len(rows) for key,rows in groups.items()}
    return groups


def press_backdrop(controls, log, wait_for, units, states, report, install):
    # 从正常按键时刻选取相同的命中状态与血条长度，使随机伤害的整窗可以逐像素比较。
    match = re.findall(r"spell target ready at \(\d+,\d+\) RNG=0x(\w+) tick=\d+ time_ns=(\d+) "
                       r"counter=(\d+)/(\d+) clock_ns=(\d+)", log.read_text(encoding="utf-8"))[-1]
    seed = int(match[0], 16)
    sample, counter, frequency, clock = map(int, match[1:])
    anchor = counter * 10**9 // frequency + clock - sample
    target = states["targets"][0]
    hp, maximum = unpack_from("<HH", units, 80*target+64)
    caster, spell = states["caster"], states["spell"]
    power, chance, *_ = duel_parameters(install, units, caster, target, spell)
    poses = dict(iter_resources(install / "FIGHT.VFS", ".SAF"))
    archive = dict(iter_resources(install / "MISC.VFS", ".SAF"))
    magic = saf_frames(poses[f"FIGHT.VFS/MAGIC{units[80*caster+7]:03}.SAF"])
    begin = saf_frames(archive[f"MISC.VFS/MB{spell:02}.SAF"])
    delay = (2 if spell == 29 else 1) + 9 + sum(max(1,f[1]) for f in magic[:magic[0][2]]) + sum(max(1,f[1]) for f in begin)
    def width(damage):
        return (125 * (hp-damage) + maximum-1) // maximum
    expected = states["amounts"][0]
    def same_result(damage):
        return bool(damage) == bool(expected) and width(damage) == width(expected)
    period = 40_000_603
    with controls.pulse_session():
        earliest = (time.perf_counter_ns() - anchor) // period + 3
        amounts = []
        for tick in range(earliest + (2000 if not expected else 250) + delay):
            if tick >= earliest + delay - 2:
                amounts.append(spell_damage(seed, power, chance)[0])
            seed = (1103515245 * seed + 12345) & 0xffffffff
        choices = [i for i in range(2, len(amounts)-2) if same_result(amounts[i]) and same_result(amounts[i+1])]
        assert choices, "No adjacent game ticks reproduce the original hit and HP bar"
        if not expected:
            choices = [i for i in choices if i <= choices[0]+40]
        def rank(i):
            margin = sum(same_result(amounts[j]) for j in (i-1,i+2))
            return margin, spell == 29 and amounts[i] == expected, -i
        i = max(choices, key=rank)
        when = anchor + (earliest + i - 2)*period + 5_000_000
        offset = log.stat().st_size
        time.sleep(max(0, (when-time.perf_counter_ns())/10**9))
        controls.key("ENTER", fast=True, pulse_ms=30)
        delivered = controls.trace[-1]["delivery"]
        assert delivered["qpc_frequency"] == frequency
        report["cast_timing"] = {"original_damage": expected, "predicted_damage": amounts[i],
                                 "delivery_lag_ns": delivered["down_qpc"]*10**9//frequency-when}
    wait_for("FDPS field spell committed", offset)
    return delivered["down_tick_ms"]


def check_backdrop_result(content, install, units, states):
    caster, spell = states["caster"], states["spell"]
    before = unpack_from("<H", units, 80*caster+68)[0]
    _, _, reach, _, cost = duel_parameters(install, units, caster, states["targets"][0], spell)
    assert content.count(f"FDPS field spell MP={before}->{before-cost}") == 1
    assert content.count("FDPS field spell ray source MISC.VFS/BASEWAV.VFS/CHESS.WAV") == (2 if reach >= 16 else 0)
    impacts = re.findall(r"FDPS field spell impact target=(\d+) HP=(\d+)->(\d+) RNG=(\w+)->(\w+)", content)
    assert [int(row[0]) for row in impacts] == states["targets"]
    for (target, hp, remaining, start, end), recorded in zip(impacts, states["amounts"], strict=True):
        slot = int(target)*80
        power, chance, *_ = duel_parameters(install, units, caster, int(target), spell)
        amount, roll = spell_damage(int(start,16), power, chance)
        assert bool(amount) == bool(recorded), (spell, target, amount, recorded)
        assert int(hp) == unpack_from("<H", units, slot+64)[0] and int(remaining) == int(hp)-amount and roll == int(end,16)
    actual = check_backdrop_samples(content, install, units[80*caster+7], spell, len(impacts), "M")
    # 不同确认时刻能得到不同伤害，实窗按实际伤害独立折算奖励。整表测试另重放原版随机状态。
    enemies = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ENEMYDAT.DAT"]
    points = 0
    for target, hp, remaining, _, _ in impacts:
        off = int(target)*80
        maximum = unpack_from("<H", units, off+66)[0]
        points += enemies[(units[off+7]-60)*10+9]*units[off+33]*(int(hp)-int(remaining))//maximum
    xp = points//(units[80*caster+33]+30)
    assert re.findall(r"FDPS field experience actor=(\d+) amount=(\d+) ",content) == ([(str(caster),str(xp))] if xp else [])
    return actual


def check_backdrop_samples(content, install, icon, spell, target_count, side):
    actual = [(name, int(i)) for name,i in re.findall(r"FDPS field spell source (\S+) sample (\d+)", content)]
    archive = dict(iter_resources(install / "MISC.VFS", ".SAF"))
    pose = f"FIGHT.VFS/MAGIC{icon:03}.SAF"
    poses = dict(iter_resources(install / "FIGHT.VFS", ".SAF"))
    begin, hit, end = (f"MISC.VFS/{side}{part}{spell:02}.SAF" for part in "BLE")
    events = []
    def queue(name, frames, tick):
        for sample, duration, _, _ in frames:
            if sample >= 0:
                events.append((tick, name, sample))
            tick += max(1, duration)
        return tick
    magic = saf_frames(poses[pose])
    queue(pose, magic, 0)
    entry = sum(max(1,f[1]) for f in magic[:magic[0][2]])
    tick = queue(begin, saf_frames(archive[begin]), entry)
    hit_frames = saf_frames(archive[hit])
    # sub_1A4C0 按 L 段的命中标志推进每个目标。换敌 16 拍也播放 L 段，末人受击后播至段尾。
    ticks = [(sample if i == 0 else -1, bool(impact and i == 0)) for sample,duration,_,impact in hit_frames
             for i in range(max(1,duration))]
    restart = sum(max(1,f[1]) for f in hit_frames[:hit_frames[0][2]])
    hits = sum(flag for _,flag in ticks)
    assert hits and any(flag for _,flag in ticks[restart:])
    pos = 0
    def next_tick():
        nonlocal pos, tick
        sample, flag = ticks[pos]
        if sample >= 0:
            events.append((tick, hit, sample))
        tick += 1
        pos += 1
        if pos == len(ticks):
            pos = restart
        return flag
    for target in range(target_count):
        if target:
            for _ in range(16):
                next_tick()
        remaining = hits
        while remaining:
            remaining -= next_tick()
    for _ in range(len(ticks) - pos):
        next_tick()
    queue(end, saf_frames(archive[end]), tick)
    expected = [(name,sample) for _,name,sample in sorted(events, key=lambda e:e[0])]
    assert actual == expected, (actual, expected)
    return actual


def target_water_period(folder, frames, key_ms):
    previous, edges = None, []
    for row in frames:
        if not 80 <= key_ms - row["arrival_tick_ms"] <= 1950:
            continue
        path = folder / row["file"]
        if not path.is_file():  # 原版证据只保存每张不同的完整画面。
            continue
        with Image.open(path) as shot:
            water = shot.convert("RGB").crop((76, 378, 84, 386)).tobytes()
        if previous is not None and water != previous:
            edges.append(row["wgc_timestamp_100ns"])
        previous = water
    assert len(edges) >= 5, ("Too few terrain changes before casting", folder, edges)
    return (edges[-1] - edges[0]) / ((len(edges) - 1) * 10000)


def boost_popup_periods(content, original):
    # 第 2 至 22 帧处于同一个绘制循环，排除每轮开始前的半秒停顿。
    draws = [(int(i), int(t)) for i, t in re.findall(
        r"FDPS spell popup step=(\d+) actor_steps=\d+ start_ns=(\d+)", content)]
    assert [i for i, _ in draws] == list(range(22)) * 3
    periods = {}
    for i, (label, rows) in enumerate(zip(("attack", "defense", "accuracy"), original, strict=True)):
        assert [row["tick"] for row in rows] == list(range(22))
        elapsed = (draws[22*i+21][1] - draws[22*i+1][1]) / 1e6
        native = rows[-1]["times"]["0x1f4cb"] - rows[1]["times"]["0x1f4cb"]
        periods[label] = {"original": native / 20, "sdl": elapsed / 20}
        assert abs(elapsed - native) <= 17, (label, periods[label])
    return periods


def reenter_spell(controls, log, marker, wait_for, native, report, selection_offset):
    # 法术列表重画小像，水面色带停在开表时的位置。利用正常等键分别对齐两个时钟。
    with log.open("rb") as src:
        src.seek(selection_offset)
        selection = src.read().decode("utf-8")
    samples = [(int(p), int(s)) for p, s in re.findall(
        r"FDPS spell target composed clock=\d+ palette_before=(\d+) actor_steps=(\d+)", selection)]
    updates = sum((b[0]-a[0]) % 40 for a,b in zip(samples, samples[1:]))
    assert updates > 0
    steps_per_draw = (samples[-1][1] - samples[0][1]) / updates
    cap = native["captures"]["cast"]
    before, effect = cap["before_input"], cap["during_effect"]
    phase = (effect["terrain_phase"] - 9) % 40
    at_input = before["actor_steps"] + round(steps_per_draw * ((phase - before["terrain_phase"]) % 40))
    deadline = time.monotonic() + 60
    with controls.pulse_session(), log.open("rb") as src:
        src.seek(0, 2)
        goal = None
        while controls.process.poll() is None and time.monotonic() < deadline:
            offset = src.tell()
            line = src.readline()
            if not line.endswith(b"\n"):
                src.seek(offset)
                time.sleep(.005)
                continue
            match = re.search(rb"FDPS spell list draw palette=(\d+) actor_steps=(\d+)", line)
            if not match:
                continue
            held, steps = map(int, match.groups())
            if goal is None:
                # 先留够移动选格和连续 WGC 的时间。16 拍待机和按 25 拍轮换的两、三种状态共 1200 拍。
                lead = 55 + (phase - held - 55) % 40
                goal = at_input - round(steps_per_draw * lead)
                period = 1200 if native["states"]["spell"] == 20 else 16
                while goal < steps:
                    goal += period
            if steps >= goal:
                controls.key("ENTER", fast=True, pulse_ms=60)
                report["spell_list_input"] = dict(steps=steps, palette=held, goal=goal, steps_per_draw=steps_per_draw)
                wait_for(marker, offset)
                return
    raise AssertionError("The spell list did not reach the original actor animation")


def press_support(controls, folder, recordings, log, wait_for, report):
    spell = recordings[0][1]["states"]["spell"]
    phases = []
    # sub_29100 重绘八次后固定色带。20 号有末次选格重绘，21 号合法落点立即返回。
    for base, native in recordings:
        cap = native["captures"]["cast"]
        if "before_input" in cap:
            effect = cap["during_effect"]
            palette = (4*(effect["terrain_phase"]//4) + 1 - (9 if spell == 20 else 8)) % 40
            popup_steps = tuple((cap[label]["actor_steps"], count) for label, count in
                                (("attack", 2), ("defense", 2), ("accuracy", 3)) if label in cap)
            phases.append((base.name, cap["before_input"], effect, palette, popup_steps))
    marker = (re.compile(rb"FDPS spell target composed clock=(\d+) palette_before=(\d+) actor_steps=(\d+)") if spell != 21 else
              re.compile(rb"FDPS field spell target draw clock=(\d+) palette=(\d+) .* actor_steps=(\d+)"))
    start = time.monotonic()
    deadline = start + (12 if spell == 20 else 65)
    with controls.pulse_session(), log.open("rb") as src:
        src.seek(0, 2)
        while controls.process.poll() is None and time.monotonic() < deadline:
            offset = src.tell()
            line = src.readline()
            if not line.endswith(b"\n"):
                src.seek(offset)
                time.sleep(.001)
                continue
            found = marker.search(line)
            if not found:
                continue
            clock, phase, steps = map(int,found.groups())
            if spell != 21 and time.monotonic() - start < 2:
                continue
            for name, before, effect, palette, popup_steps in phases:
                if spell != 21:
                    # 当前选格帧仍要复制，读键后有一次末次选格和八次闪光，再固定水面色带。
                    published = (phase + 1) % 40
                    if ((published + 9) % 40) // 4 != effect["terrain_phase"] // 4:
                        continue
                    expected = before["actor_steps"] + (published - before["terrain_phase"] + 20) % 40 - 20
                    distance = steps - expected
                    # 待机第 1、3 相位共用小像。每轮浮字停留期间，须有足够帧显示同一枚原版状态图标。
                    if "render-clock" in name or spell == 33:
                        # 实录在投递前取样。冻结的水色可还原原版取样到选格读键之间的重绘次数。
                        cast_phase = (effect["terrain_phase"] - 9) % 40
                        advance = (cast_phase - before["terrain_phase"]) % 40
                        period = 1200 if spell == 20 else 16
                        if (steps - before["actor_steps"]) % period not in (advance, advance + 1, advance + 2):
                            continue
                    else:
                        if abs((distance + 4) % 8 - 4) > 1:
                            continue
                        if popup_steps:
                            if any(sum((ref+i)//25 % count == (ref+i+distance)//25 % count for i in range(-8,9)) < 10
                                   for ref, count in popup_steps):
                                continue
                        elif abs((distance + 75) % 150 - 75) > 5:
                            continue
                elif phase != palette:
                    continue
                controls.key("ENTER", fast=True, pulse_ms=30)
                report["cast_clocks"] = {"clock": clock, "palette": phase, "actor_steps": steps, "reference": name,
                                         "original_before": before, "original_effect": effect}
                wait_for("FDPS field spell committed", offset)
                return controls.trace[-1]["delivery"]["down_tick_ms"]
    if spell == 20:
        # 待命时两种动作时钟的相位关系可能不同。用真正相同的整窗帧和原版按键间隔再次定位。
        base, native = recordings[0]
        return press_group_heal(controls, folder, base, native, log, wait_for, report, full_window=True)
    raise AssertionError(("No matching original spell input phase", [(name, p, b["actor_steps"]) for name,b,_,p,_ in phases]))


def press_group_heal(controls, folder, recording, native, log, wait_for, report, *, full_window=False):
    # 选格时水色、定身小像和其他队员各自计时。以原版完整选格帧为起点，保留到确认键的间隔。
    down = native["keys"][-1]["delivery"]["down_tick_ms"]
    cap = native["captures"]["cast"]
    rows = cap["frames"]
    frequency = cap["summary"]["qpc_frequency"]
    clock_offset = int(median(row["arrival_qpc"]*10**9//frequency - row["arrival_tick_ms"]*10**6
                              for row in rows if abs(row["arrival_tick_ms"]-down) < 700))
    original_ns = down*10**6 + clock_offset
    by_path = {path:digest for digest,path in native["states"]["frames"]["cast"].items()}
    anchors = {}
    for row in rows:
        path = "cast/" + row["file"]
        delay = original_ns-row["wgc_timestamp_100ns"]*100
        if path in by_path and 100_000_000 <= delay <= 1_600_000_000:
            anchors[by_path[path]] = (path,delay)
    assert anchors
    # 三轮加成浮字保留地形色带。以选区外水格的换色时刻对齐输入，检查点仍比较整窗。
    timed_water = native["states"]["spell"] == 20
    terrain = timed_water and not full_window
    if timed_water:
        if terrain:
            anchors.clear()
        water = (76, 378, 84, 386)
        last = None
        native_edges = []
        for row in rows:
            path = "cast/" + row["file"]
            delay = original_ns - row["wgc_timestamp_100ns"]*100
            if path not in by_path or not 25_000_000 <= delay <= 1_500_000_000:
                continue
            with Image.open(recording / path) as shot:
                current = shot.convert("RGB").crop(water).tobytes()
            if last is not None and current != last:
                if terrain:
                    anchors = {(last, current): (path, delay)}
                native_edges.append(row["wgc_timestamp_100ns"] * 100)
            last = current
        assert len(native_edges) >= 3
        native_period = median(b-a for a,b in zip(native_edges,native_edges[1:]))
    previous = None
    transitions = []
    with controls.pulse_session(), (folder / "frames.jsonl").open("rb") as index:
        for row, view, _ in captured_frames(folder, index, 0, time.monotonic() + 18):
            if timed_water:
                current = view.crop(water).tobytes()
                if previous is not None and current != previous:
                    transitions.append(row["wgc_timestamp_100ns"] * 100)
                if terrain:
                    anchor = anchors.get((previous, current))
                previous = current
            if not terrain:
                anchor = anchors.get(sha256(view.tobytes()).hexdigest())
            if not anchor:
                continue
            path, offset_ns = anchor
            if timed_water:
                if len(transitions) < 3:
                    continue
                period = median(b-a for a,b in zip(transitions,transitions[1:]))
                offset_ns = round(offset_ns * period / native_period)
            with Image.open(recording / path) as shot:
                original = shot.convert("RGB")
                assert (original.crop(water).tobytes() == current if terrain else original.tobytes() == view.tobytes())
            when = row["wgc_timestamp_100ns"]*100 + offset_ns
            delay = when - time.perf_counter_ns()
            if delay < 0:
                continue
            offset = log.stat().st_size
            time.sleep(delay / 10**9)
            controls.key("ENTER", fast=True, pulse_ms=30)
            delivered = controls.trace[-1]["delivery"]
            report["cast_input"] = row["file"]
            report["cast_timing"] = {"reference": recording.name, "full_window": not terrain, "original_frame": path, "offset_ns": offset_ns,
                                     "delivery_lag_ns": delivered["down_qpc"]*10**9//delivered["qpc_frequency"]-when}
            if timed_water:
                report["cast_timing"].update(original_water_period_ns=native_period, candidate_water_period_ns=period)
            wait_for("FDPS field spell committed", offset)
            return delivered["down_tick_ms"]
    raise AssertionError("No full pre-cast DOSBox-X frame reached before the input deadline")


def support_frames(recording, native, install, units):
    states = native["states"]
    cast = states["frames"]["cast"]
    camera_x, camera_y = states["cast_aim"]["camera"]
    def position(cell):
        return 4 + (cell[0]-camera_x)*24, 4 + (cell[1]-camera_y)*24
    if states["spell"] == 21:
        groups = {"departure": {}, "arrival": {}}
        for digest, name in cast.items():
            with Image.open(recording / name) as src:
                view = src.convert("RGB").resize((320,200), Image.Resampling.NEAREST)
                for label, cell in zip(groups,(states["center"],states["destination"]),strict=True):
                    x,y = position(cell)
                    colors = view.crop((x-19,y-19,x+36,y+27)).getcolors(4096)
                    if sum(n for n,(r,g,b) in colors if min(r,g,b)>180) > 350:
                        groups[label][digest] = name
        assert all(groups.values())
        return groups
    misc = install/"MISC.VFS"
    digits = dict(iter_resources(misc, ".CEL"))["MISC.VFS/NUMBER.CEL"]
    dac = dict(iter_resources(misc, ".PAL"))["MISC.VFS/FDE.PAL"]
    palette = [tuple((v<<2)|(v>>4) for v in dac[i:i+3]) for i in range(0,768,3)]
    heights = (15,15,15,15,7,3,1,0,0,1,3,7,15,15,11,9,8,8,9,11,15,15,15,15,15)
    masks = {}
    for glyph in range(59,65):
        tile = cel_frame(digits,glyph)
        masks[glyph] = [(x,y,palette[tile.getpixel((x,y))]) for y in range(tile.height) for x in range(tile.width)
                        if tile.getpixel((x,y)) >= 0]
    # sub_1F340 的字形依序盖写。相邻字形上下错开时，同一像素以最后绘制的字形为准。
    labels = {}
    for label,glyphs in (("attack",(59,60,60)),("defense",(61,62,63)),("accuracy",(61,62,64))):
        labels[label] = [{(offset+dx, -3+heights[tick+i]+dy): color
                          for i,(offset,glyph) in enumerate(zip((1,8,13),glyphs)) for dx,dy,color in masks[glyph]}
                         for tick in range(22)]
    groups = {name: {} for name in ("effect","attack","defense","accuracy")}
    down = native["keys"][-1]["delivery"]["down_tick_ms"]
    times = {"cast/"+row["file"]:row["arrival_tick_ms"]-down for row in native["captures"]["cast"]["frames"]}
    x,y = position(units[80:82])
    for digest, name in cast.items():
        with Image.open(recording / name) as src:
            view = src.convert("RGB").resize((320,200),Image.Resampling.NEAREST)
            colors = view.crop((x-35,y-25,x+30,y+24)).getcolors(4096)
            if 350 <= times[name] <= 1700 and sum(n for n,(r,g,b) in colors if min(r,g,b)>190) > 95:
                groups["effect"][digest] = name
            for label, phases in labels.items():
                if any(all(view.getpixel((x+dx,y+dy)) == color for (dx,dy),color in phase.items()) for phase in phases):
                    groups[label][digest] = name
    assert all(groups.values()), {name:len(group) for name,group in groups.items()}
    return groups


def run(app, driver, artifacts, install, cd1, cd2, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    native = json.loads((recording / "report.json").read_bytes())
    heal = native["case"] == "field-spell33"
    assert native["passed"] and native["case"].removesuffix("-ray") == f"field-spell{native['states']['spell']}"
    assert all(c["summary"]["backend"] == "WGC-HWND-session" for c in native["captures"].values())
    states = native["states"]
    support = states["spell"] in (20,21)
    frames = states["frames"]
    fixture = recording / "fixture.sav"
    names = ["fixture.sav", "report.json", "dosbox.log", "AFTER-ACTORS.BIN",
             *(name for group in frames.values() for name in group.values())]
    clocked = (support or heal) and "before_input" in native["captures"]["cast"]
    align_menu = recording.name in ("field-spell20-render-clock", "field-spell33-clock")
    if clocked:
        cast = native["captures"]["cast"]
        names += [cast[k]["raw"].upper() for k in ("before_input", "during_effect", "attack", "defense", "accuracy") if k in cast]
    inputs = reference_entries(recording, [recording / n for n in names])
    raster = recording.with_name("field-spell20-popup-raster")
    popup_raster = recording.name == "field-spell20-render-clock" and (raster / "SHA256SUMS").is_file()
    if popup_raster:
        inputs += reference_entries(raster, [raster / n for n in ("popup-raster.json", "fixture.sav", "dosbox.conf")])
        assert (raster / "fixture.sav").read_bytes() == fixture.read_bytes()
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, row) for n, row in identity["installation"].items() if n.upper() != "FDE.SAV"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1,cd2), 1)]
    recordings = [(recording, native)]
    alternatives = (("field-spell20-render-clock-b",) if recording.name == "field-spell20-render-clock" else
                    ("field-spell20-effect-clock", "field-spell20-popup-clock", "field-spell20") if clocked and states["spell"] == 20
                    else ("field-spell33-timing", "field-spell33") if heal else ())
    for name in alternatives:
        alternate = recording.with_name(name)
        if alternate == recording or not (alternate / "SHA256SUMS").is_file():
            continue
        second = json.loads((alternate / "report.json").read_bytes())
        other = second["states"]
        assert second["case"] == native["case"] and second["passed"] and second["sources"] == native["sources"]
        assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in second["captures"].values())
        assert all(states[key] == other[key] for key in ("caster","spell","center","targets","experience"))
        assert (alternate / "fixture.sav").read_bytes() == fixture.read_bytes()
        first_actors = (recording / "AFTER-ACTORS.BIN").read_bytes()
        second_actors = (alternate / "AFTER-ACTORS.BIN").read_bytes()
        # 两个原版时钟可投出不同的持续回合。除新施加的 2 或 3 回合计数，整份单位表须相同。
        for i, (first, later) in enumerate(zip(first_actors, second_actors, strict=True)):
            if first != later:
                assert not heal and i//80 in states["targets"] and i%80 in (34,35,36) and {first,later} == {2,3}
        names = ["report.json","dosbox.log","fixture.sav","AFTER-ACTORS.BIN",*other["frames"]["cast"].values(),
                 *other["frames"]["aim"].values()]
        cast = second["captures"]["cast"]
        names += [cast[k]["raw"].upper() for k in ("before_input", "during_effect", "attack", "defense", "accuracy") if k in cast]
        inputs += reference_entries(alternate, [alternate / name for name in names])
        recordings.append((alternate, second))
    verify(inputs)
    units = decode_save(fixture)[0x12a3:]
    if support:
        references = [(base, support_frames(base, take, install, units)) for base, take in recordings]
    elif heal or states["spell"] == 29:
        references = [(base, (cast_frames if heal else backdrop_frames)(base, take["states"]["frames"]["cast"]))
                      for base, take in recordings]
    else:
        references = [(recording, duel_frames(recording, native, units, install))]
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"spell-{states['spell']}-", dir=artifacts)).resolve(strict=True)
    report = {"app": fact(app), "driver": fact(driver), "passed": False, "reference": str(recording),
              "captures": {}, "matches": {}, "processes": [], "keys": []}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=support or clocked) as (controls, press, wait_for, log, save):
            def move(start, end, marker):
                x, y = start
                while x != end[0]:
                    key = "RIGHT" if x < end[0] else "LEFT"
                    x += 1 if x < end[0] else -1
                    press(key, f"FDPS field {marker} ({x},{y})")
                while y != end[1]:
                    key = "DOWN" if y < end[1] else "UP"
                    y += 1 if y < end[1] else -1
                    press(key, f"FDPS field {marker} ({x},{y})")
            caster = 80*states["caster"]
            learned = [i for i in range(40) if units[caster+26+i//8] & (1 << (i%8))]
            count = len(learned)
            move((10,18), units[caster:caster+2], "cursor")
            for key, marker in (("ENTER","movement ready at"), ("ENTER","unit menu ready"), ("LEFT","menu choice=1"),
                                ("ENTER",f"spells ready count={count} selected={learned[0]}")):
                press(key, "FDPS field " + marker)
            for spell in learned[1:learned.index(states["spell"])+1]:
                press("DOWN", f"FDPS field spell selected id={spell}")
            x, y = states["aim"]["cursor"]
            aim = f"FDPS field spell target ready at ({x},{y})"
            cap = report["captures"]["aim"] = {}
            with capture_series(controls, "aim", cap, size=(640,400), interval_ms=18, max_ms=14000) as folder:
                after = press("ENTER", aim)
                assert int(controls.trace[-1]["delivery"]["hwnd"],16) == int(cap["ready"]["hwnd"],16)
                report["matches"]["aim"] = match_recorded_frame(folder, after, frames["aim"], recording)
                aim_folder, aim_after = folder, after
                if (support or clocked) and len(recordings) > 1:
                    time.sleep(2)
            if align_menu:
                move((x, y), states["center"], "target cursor")
                selection_offset = log.stat().st_size
                time.sleep(6)
            press("ESC", f"FDPS field spells ready count={count} selected={states['spell']}")
            assert "FDPS field spell committed" not in log.read_text(encoding="utf-8")
            if align_menu:
                reenter_spell(controls, log, aim, wait_for, native, report, selection_offset)
            else:
                press("ENTER", aim)
            move((x,y), states["center"], "target cursor")
            if states["spell"] == 21:
                cap = report["captures"]["destination"] = {}
                with capture_series(controls, "destination", cap, size=(640,400), interval_ms=18, max_ms=14000) as folder:
                    after = press("ENTER", "FDPS field teleport destination selection")
                    report["matches"]["destination"] = match_recorded_frame(folder, after, frames["destination"], recording)
                controls.key("ENTER")
                move(states["center"], (10,18), "target cursor")
                controls.key("ENTER")
                move((10,18), states["destination"], "target cursor")
            cap = report["captures"]["cast"] = {}
            miss = not (heal or support) and states["amounts"][0] == 0
            capture_ms = 120000 if clocked and states["spell"] == 20 else 100000 if miss or clocked else 30000
            with capture_series(controls, "cast", cap, size=(640,400), interval_ms=16,
                                max_ms=capture_ms, frame_limit=min(3600,capture_ms//25)) as folder:
                if clocked:
                    after = press_support(controls, folder, recordings, log, wait_for, report)
                elif heal or support:
                    after = press_group_heal(controls, folder, recording, native, log, wait_for, report)
                else:
                    after = press_backdrop(controls, log, wait_for, units, states, report, install)
                assert int(controls.trace[-1]["delivery"]["hwnd"],16) == int(cap["ready"]["hwnd"],16)
                time.sleep(.4)
            selection_matches = report["matches"].copy()
            if recording.name == "field-spell20-render-clock":
                chosen = report.get("cast_clocks", {}).get("reference", recording.name)
                water_base, water_take = next((base, take) for base, take in recordings if base.name == chosen)
                native_ms = target_water_period(water_base / "cast", water_take["captures"]["cast"]["frames"],
                                                water_take["keys"][-1]["delivery"]["down_tick_ms"])
                sdl_ms = target_water_period(folder, cap["frames"], after)
                report["target_water_period_ms"] = {"reference": chosen, "original": native_ms, "sdl": sdl_ms}
                assert abs(native_ms - sdl_ms) <= 17, report["target_water_period_ms"]
                if popup_raster:
                    report["popup_period_ms"] = boost_popup_periods(log.read_text(encoding="utf-8"),
                                                                   json.loads((raster / "popup-raster.json").read_bytes()))
            attempts = report["cast_attempts"] = {}
            for (base, groups), (_, take) in zip(references, recordings, strict=True):
                # 每次施放的选格、特效和三轮浮字都要来自同一份原版实录。
                matches = attempts[base.name] = selection_matches.copy()
                if (support or heal) and base != recording:
                    matches["aim"] = match_recorded_frame(aim_folder, aim_after, take["states"]["frames"]["aim"], base, finished=True)
                for name, refs in groups.items():
                    matches[name] = match_recorded_frame(folder, after, refs, base, finished=True)
                if all(matches.values()):
                    report["matches"] = matches
                    report["cast_reference"] = str(base)
                    break
            else:
                report["matches"] = max(attempts.values(), key=lambda attempt: sum(map(bool, attempt.values())))
                raise AssertionError(attempts)
            order = [report["matches"][name]["candidate"] for name in groups]
            assert order == sorted(order) and len(set(order)) == len(order)
            content = log.read_text(encoding="utf-8")
            if heal or support:
                actors = (recording / "AFTER-ACTORS.BIN").read_bytes()
                mp = unpack_from("<H", actors, 80 * states["caster"] + 68)[0]
                results = re.findall(rf"FDPS map spell result id={states['spell']} target=(\d+) hp=(\d+) mp=(\d+) status=\d+,\d+,\d+ exp=(\d+)", content)
                assert [tuple(map(int, row)) for row in results] == [
                    (slot, unpack_from("<H", actors, 80*slot+64)[0], mp, states["experience"]) for slot in states["targets"]]
                archive = dict(iter_resources(install / "MISC.VFS", ".SAF"))
                sources = (["MISC.VFS/EMG33-1.SAF","MISC.VFS/EMG33.SAF"] if heal else
                           [f"MISC.VFS/EMG{states['spell']}.SAF"] * (2 if states["spell"] == 21 else 1))
                expected = [(s, str(i)) for s in sources for i, _ in saf_sample_frames(archive[s])]
                assert re.findall(r"FDPS field SFX (\S+) frame=(\d+)", content) == expected
            else:
                expected = check_backdrop_result(content, install, units, states)
            original = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", (base / "dosbox.log").read_text(errors="replace"))]
            assert played_tracks(content, cd1, cd2, 2) == original and save.read_bytes() == fixture.read_bytes()
            report["tracks"], report["samples"] = original, expected
            report["unchanged_save_sha256"] = fact(save)["sha256"]
        verify(inputs)
        report["passed"] = True
        for name, cap in report["captures"].items():
            folder = (work / (name + "-series")).resolve(strict=True)
            keep = {m["candidate"] for phase, m in report["matches"].items()
                    if (phase if phase in ("aim","destination") else "cast") == name}
            if name == "cast" and "cast_input" in report:
                keep.add(report["cast_input"])
            for path in folder.glob("frame*.png"):
                if path.name not in keep and path.resolve(strict=True).parent == folder:
                    path.unlink()
        save.unlink()
        (work / "game.cfg").unlink()
        print(f"Spell {states['spell']}: {', '.join(report['matches'])} match full DOSBox-X windows and original audio sources.")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(value).resolve() for value in sys.argv[1:]))
