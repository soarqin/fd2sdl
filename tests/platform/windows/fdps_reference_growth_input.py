"""按原版成长规则验证存档或选择最后一击的按键时刻。"""
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import pack_into, unpack_from
import time

from PIL import Image

from fdps.index_inputs import iter_resources
from fdps_reference_palette import original_dac_run

TICK_NS = 40_000_603
RETRACE_NS = 800 * 449 * 10**9 // 25_175_000
BLANK_NS = 1600 * 10**9 // 25_175_000


def project_handoff_growth(install, fixture_bytes, native_save_bytes, game_log_text):
    """Project the verified original handoff for the actual level-up seed."""
    from original_resources import verify

    stage = fixture_bytes[0x30c5]
    # 经原版机器码验证的最后一击存档。各项依次为解码摘要、场内位置、角色、小像、等级、经验、奖励。
    cases = {
        3: ("6365f4692a1d160fa7f531a33209e43ff322b559e76c46e62af0b2cb42644cdf", 0, 0, 0, 4, 67, 45),
        23: ("e80c9766554943cee8256c66e0a4b8e94b595b57f74d9685fe715e46dd3d5fdc", 0, 0, 15, 26, 86, 15),
        24: ("67d870449192a36d9ce52a3b1548ff27363ee6ecfab5ca333bb8f603ce7d3f18", 1, 6, 21, 22, 48, 85),
        25: ("4a3b83c73d086d091dfe135408ea3940504bf475477f9415d9d75c7b6516c315", 0, 0, 15, 26, 38, 79),
        27: ("dbed1eaa03f274002a447b45341f85dc7c594d223be7f5a107c52ff074e13c36", 1, 6, 21, 21, 60, 43),
        28: ("e6a3b723ace82296ede8fda292a1c4d1e9bdcef86896753c96a5e0fd3907547a", 0, 0, 15, 22, 96, 46),
    }
    assert stage in cases, ("Unsupported handoff growth", stage)
    digest, actor_slot, character, icon, level, experience, award = cases[stage]
    assert sha256(fixture_bytes).hexdigest() == digest, ("Unrecognized growth fixture", stage)
    assert native_save_bytes[0x30c5] == stage + 1
    hero = 0x12a3 + 80 * actor_slot
    assert (fixture_bytes[hero + 33], fixture_bytes[hero + 60]) == (level, experience)
    assert (native_save_bytes[hero + 33], native_save_bytes[hero + 60]) == (level + 1, experience + award - 100)
    assert fixture_bytes[hero + 8] == native_save_bytes[hero + 8] == character
    assert fixture_bytes[hero + 7] == native_save_bytes[hero + 7] == icon
    bag = fixture_bytes[hero + 10:hero + 26]
    gift = {23: 185, 25: 98}.get(stage)
    if gift is not None:
        # 这两条普通路线的战后奖励占用背包尾格，装备槽保持不变。
        bag = bag[:-2] + bytes((0, gift))
    assert bag == native_save_bytes[hero + 10:hero + 26]
    assert native_save_bytes[hero + 34:hero + 39] == bytes(5)
    roster, = (offset for offset in range(0x08a3, 0x08a3 + 80 * native_save_bytes[0x30cc], 80)
               if native_save_bytes[offset + 8] == character)
    assert roster == 0x08a3 + 80 * actor_slot
    assert native_save_bytes[roster + 7:roster + 9] == native_save_bytes[hero + 7:hero + 9]
    assert native_save_bytes[roster + 33:roster + 39] == native_save_bytes[hero + 33:hero + 39]
    assert native_save_bytes[roster + 60] == native_save_bytes[hero + 60]
    awards = re.findall(rf"^FDPS field experience actor={actor_slot} amount=(\d+) ", game_log_text, re.M)
    assert awards == [str(award)]
    level_ups = re.findall(r"^FDPS field level ready actor=(\d+) level=(\d+) RNG=0x([0-9a-fA-F]{8}) ",
                           game_log_text, re.M)
    (level_actor, level_value, seed_text), = level_ups
    assert (int(level_actor), int(level_value)) == (actor_slot, level + 1)
    seed = int(seed_text, 16)

    archive = install / "MISC.VFS"
    identity_path = Path(__file__).resolve().parents[3] / "docs/fdps/reference-identity.json"
    identity = json.loads(identity_path.read_bytes())
    verify([(archive, identity["installation"][archive.name])])
    growth = dict(iter_resources(archive, ".DAT"))["MISC.VFS/FRILEVUP.DAT"]
    row = growth[11 * icon:11 * (icon + 1)]
    fields = (("attack", 55, (72,)), ("defense", 57, (74,)), ("accuracy", 62, (76, 78)),
              ("max_hp", 66, (64,)), ("max_mp", 70, (68,)))

    projected = bytearray(native_save_bytes)
    state, gains, base_deltas = seed, {}, {}
    # sub_1E370 @0x1e370 按固定顺序抽取半开区间。战后同一装备重算派生值并回满 HP／MP。
    for (name, offset, derived), low, high in zip(fields, row[:10:2], row[1:10:2], strict=True):
        span = high - low
        assert span >= 0
        gain = low
        if span:
            state = (state * 1103515245 + 12345) & 0xffffffff
            gain += ((state >> 16) & 0x7fff) % span
        gains[name] = gain
        native_base = unpack_from("<H", native_save_bytes, hero + offset)[0]
        delta = unpack_from("<H", fixture_bytes, hero + offset)[0] + gain - native_base
        base_deltas[name] = delta
        for field in (offset, *derived):
            value = unpack_from("<H", native_save_bytes, hero + field)[0]
            assert value == unpack_from("<H", native_save_bytes, roster + field)[0]
            if name in ("max_hp", "max_mp"):
                assert value == native_base
            for record in (hero, roster):
                pack_into("<H", projected, record + field, value + delta)

    receipt = {"stage": stage, "actor_slot": actor_slot, "seed": seed, "gains": gains, "base_deltas": base_deltas,
               "modeled_max_hp": unpack_from("<H", projected, hero + 66)[0]}
    return bytes(projected), receipt


def stage21_target_phases(install, directory, chapter, actor):
    # 首段胜利对白右侧岩壁 (257,84) 使用色表第 248 项。此处只选择输入时刻，
    # 所有页面及下关战场照常逐像素核对。原版七段色带中有相同的岩壁颜色。
    observed = set()
    for frame in chapter["states"]["page-1"].values():
        with Image.open(directory / frame) as image:
            observed.add(image.convert("RGB").getpixel((514, 168)))
    assert len(observed) == 1
    original = (install / "FDPS.EXE").read_bytes()
    groups = set()
    for index in range(7):
        rgb = original_dac_run(original, (0x2b39d, 0x2b3aa, 0x2b3b7), index, 1)
        if tuple((v << 2) | (v >> 4) for v in rgb) in observed:
            groups.add(index)
    assert groups, ("Unknown WIN21 terrain color", observed)
    clock = chapter.get("terrain_clocks", {}).get("victory")
    if clock:
        assert clock["terrain_phase"] // 4 in groups
    # 队员 2 的路线推进 24 格。队员 3 的赠礼路线实跑推进 8 或 9 格，选择两种步数都能到达同色的选敌相位。
    advances = (8, 9) if actor == 3 else (24,)
    return {phase for phase in range(28) if all((phase + step) % 28 // 4 in groups for step in advances)}


def retrace_end(ready, zero):
    phase = (ready - zero) % RETRACE_NS
    return ready - phase + BLANK_NS + (RETRACE_NS if phase >= BLANK_NS else 0)


def member2_fall_tick(strike_ns, vga_zero, wake_ns):
    # ACT019 的四次暴击各停留 50 ms。第一处在出手后第 14 拍，最后一处还原后
    # 画完第 17 帧再经过 17 拍切回战场。中间各帧的合成耗时取自两次实窗的绘制记录。
    tick = 14
    draw = strike_ns + tick * TICK_NS
    for frames in ((22478, 23486, 23486), (23486, 23486), (23486, 23486), (23486,)):
        draw = (draw + 999_999) // 1_000_000 * 1_000_000 + 50_000_000 + wake_ns
        for work_us in frames:
            copied = retrace_end(draw + work_us * 1000, vga_zero) + 1_400_000
            copied_tick = (copied - strike_ns) // TICK_NS
            draw = strike_ns + (tick + 1) * TICK_NS if copied_tick == tick else copied
            tick = (draw - strike_ns) // TICK_NS
    return tick + 17


def growth_input(controls, log, install, before, after, actor, phases=None, *, prepare_capture=False):
    stage = before[0x30c5]
    assert (stage, actor) in ((21, 2), (21, 3), (22, 3), (22, 4)) and after[0x30c5] == stage + 1
    # 最后一击返回战场至倒地首帧就绪的时间，以及出手至升级间的战斗抽取次数。
    first_collapse_ns = 31_762_000 if stage == 21 else {3: 32_585_000, 4: 32_438_000}[actor]
    start = 0x12a3 + 80 * actor
    assert before[start+8] == after[start+8] and after[start+33] == before[start+33] + 1
    gains = tuple(unpack_from("<H", after, start+j)[0] - unpack_from("<H", before, start+j)[0]
                  for j in (55, 57, 62, 66, 70))
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    parameters = tables["MISC.VFS/FRILEVUP.DAT"]
    row = 11 * before[start+7]
    ranges = tuple(zip(parameters[row:row+10:2], parameters[row+1:row+10:2], strict=True))
    status_chance = 0
    if actor == 4:
        # 此触发档装备 167。sub_19F80 在两次连击判定后投定身，命中还要取持续回合。
        assert before[start+10:start+12] == bytes((0x40, 167))
        effect, status_chance = tables["MISC.VFS/ITEM.DAT"][167 * 23 + 9:167 * 23 + 11]
        assert effect == 1 and status_chance == 20
        critical_chance = tables["MISC.VFS/PROMAP.DAT"][(before[start+32] + 1) * 10 + 8]

    def advance(state):
        return (state * 1103515245 + 12345) & 0xffffffff

    def matches(state):
        for (low, high), wanted in zip(ranges, gains, strict=True):
            value = low
            if high > low:
                state = advance(state)
                value += ((state >> 16) & 0x7fff) % (high-low)
            if value != wanted:
                return False
        return True

    # 使用选敌开始时已经写出的时钟与随机流。只在当前目标格正常送入确认键。
    with log.open("rb") as stream:
        header = stream.read()
        anchors = re.findall(rb"FDPS field target ready at .*?RNG=0x([0-9a-f]+).*?time_ns=(\d+) "
                             rb"counter=(\d+)/(\d+) clock_ns=(\d+)", header)
        origin, *sample = anchors[-1]
        now_ns, counter, frequency, origin_ns = map(int, sample)
        offset_ns = counter * 10**9 // frequency - now_ns
        title_tick, title_ns = map(int, re.findall(rb"FDPS title timer tick=(\d+) time_ns=(\d+)", header)[-1])
        vga_zero = title_ns - title_tick * TICK_NS + 2_650_000
        state = int(origin, 16)
        candidates = {}
        rolls = []
        for tick in range(6500):
            rolls.append(((state >> 16) & 0x7fff) % 100)
            if matches(state):
                candidates[tick] = state
            state = advance(state)
        ahead = 65 if prepare_capture else 3
        deadline = time.monotonic() + (210 if prepare_capture else 85)
        while time.monotonic() < deadline and controls.process.poll() is None:
            position = stream.tell()
            line = stream.readline()
            if not line.endswith(b"\n"):
                stream.seek(position)
                time.sleep(.001)
                continue
            draw = re.search(rb"field target draw clock=(\d+) palette=(\d+).*?start_ns=(\d+)", line)
            if not draw:
                continue
            clock, palette, start_ns = map(int, draw.groups())
            # 目标帧的复制可能紧挨下一次读键，提前一帧预约，在下一次合成期间送键。
            frame_ns = 3 * RETRACE_NS if actor == 2 else TICK_NS
            target_start = start_ns + ahead * frame_ns
            confirm_ns = target_start + frame_ns
            confirm = (confirm_ns - origin_ns) // TICK_NS
            # 队员 3、4 在确认后第 12 拍出手。队员 2 的选格跨三次回扫，首张入场图在确认
            # 后第 15 次回扫复制，随后还有八张入场图。
            if actor != 2:
                strike = confirm + 12
                fall = strike + (41 if actor == 4 else 56)
            else:
                first_entry = confirm_ns + 15 * RETRACE_NS + 50_555
                strike = (first_entry - origin_ns) // TICK_NS + 8
                strike_ns = origin_ns + strike * TICK_NS
                durations = {member2_fall_tick(strike_ns, vga_zero, wake) for wake in (0, 1_000_000, 2_500_000)}
                if len(durations) != 1:
                    continue
                fall = strike + durations.pop()
            # 倒地首帧的显存复制若跨过下一次定时中断，整段经验结算也会晚一拍。
            ready = origin_ns + fall * TICK_NS + first_collapse_ns
            copied = retrace_end(ready, vga_zero) + 1_330_000
            # 从首帧复制至升级相隔 37 个时钟中断，另计定时器以外的战斗抽取。
            combat_draws = 5
            if status_chance:
                if strike + 6 >= len(rolls):
                    continue
                locked = rolls[strike + 3] < status_chance
                # 此处 41 拍来自普通命中的 ACT027；暴击的闪光另有停顿。
                if rolls[strike + 5 + locked] < critical_chance:
                    continue
                combat_draws += 1 + locked
            growth_tick = (copied - origin_ns) // TICK_NS + 37 + combat_draws
            expected = candidates.get(growth_tick)
            target_palette = (palette + ahead) % (60 if stage == 22 else 28)
            if expected is None or (phases is not None and target_palette not in phases):
                continue
            if prepare_capture:
                return
            when = offset_ns + target_start + 16_000_000
            if time.perf_counter_ns() >= when:
                continue
            if controls.key("ENTER", fast=True, pulse_ms=30, pulse_at_ns=when) is False:
                continue
            delivery = controls.trace[-1]["delivery"]
            elapsed_draws = (target_start - origin_ns) // TICK_NS - (start_ns - origin_ns) // TICK_NS
            return dict(actor=actor, gains=gains, target_clock=clock + elapsed_draws, target_palette=target_palette,
                        confirm_tick=confirm, growth_tick=growth_tick, target_rng=int(origin, 16), growth_rng=expected,
                        delivery_lag_ns=delivery["down_qpc"] * 10**9 // frequency - when, delivery=delivery)
    raise AssertionError(("No matching target input frame", actor, gains, phases))
