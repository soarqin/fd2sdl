"""用原版选格至回场期间的随机数重放道具和法术的伤害与治疗。"""
import json
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fd2_save_checks import decode_save
from fdps.index_inputs import iter_resources


def random_chain(start, end):
    chain = [start]
    while chain[-1] != end and len(chain) <= 4096:
        chain.append((1103515245 * chain[-1] + 12345) & 0xffffffff)
    if chain[-1] != end:
        raise ValueError("Original random states are more than 4096 rolls apart")
    return chain


def replay_seed(start, end, power, amounts):
    chain = random_chain(start, end)
    # 短数列可能对应多个时钟相位。重放一个能逐目标产生全部原版浮字的相位。
    for i in range(len(chain) - len(amounts)):
        if all(9*power//10 + power*((chain[i+j+1] >> 16 & 32767) % 100)//1000 == amount
               for j, amount in enumerate(amounts)):
            return chain[i]
    raise ValueError("No original random state reproduces the recorded number queue")


def item_replay_seed(state):
    if not state["targets"] or len(state["targets"]) != len(state["amounts"]):
        raise ValueError("Expected one damage amount per original item target")
    return replay_seed(state["random_at_aim"], state["random_at_result"], state["power"], state["amounts"])


def duel_parameters(install, units, caster, target, spell):
    tables = dict(iter_resources(Path(install) / "MISC.VFS", ".DAT"))
    power, chance, reach, area, cost, side = unpack_from("<h5B", tables["MISC.VFS/MAGICDAT.DAT"], 7*spell)
    assert side == 0
    if power < 0:
        attack = unpack_from("<h", units, 80*caster+72)[0]
        defense = unpack_from("<h", units, 80*target+74)[0]
        base = max(0, -power*attack//100 - defense)
    else:
        profession = units[80*target+32]
        base = power*tables["MISC.VFS/PROMAP.DAT"][10*(profession+1)+9]//100
    return base, chance, reach, area, cost


def status13_cases(base, install, state):
    units = bytearray(decode_save(base / "fixture.sav")[0x12a3:0x12a3+67*80])
    start = state["before"]["random_state"]
    chain = random_chain(start, state["after"]["random_state"])
    powers = {1: duel_parameters(install, units, 12, 0, 13)[0]}
    other_power, chance, *_ = duel_parameters(install, units, 12, 1, 13)
    units[32] = 38
    powers[38] = duel_parameters(install, units, 12, 0, 13)[0]
    # 同一游戏回合内取不同实际时钟位置，覆盖落空、已有状态、免疫和击倒。
    for case, seed in enumerate(chain[::5][:72]):
        immune, prior, hp = case % 2, 5 if case % 3 == 0 else 0, 1 if case % 4 == 0 else 1600
        units[32] = 38 if immune else 1
        units[37:40] = bytes([prior])*3
        units[64:66] = hp.to_bytes(2, "little")
        initial = bytes(units)
        rng = seed
        def roll():
            nonlocal rng
            rng = (1103515245*rng+12345) & 0xffffffff
            return (rng >> 16) & 32767
        amounts = []
        expected = bytearray(initial)
        for slot in (0, 1):
            off = 80*slot
            power = other_power if slot else powers[initial[32]]
            amount = 0
            if roll()%100 < chance:
                amount = power*9//10 + power*(roll()%100)//1000
            amounts.append(amount)
            remaining = max(0, unpack_from("<H", initial, off+64)[0] - amount)
            expected[off+64:off+66] = remaining.to_bytes(2, "little")
            if amount:
                for status in range(37,40):
                    if roll()%100 < 20 and not (immune and slot == 0):
                        expected[off+status] = 2 + roll()%2
        yield (seed, immune, prior, hp), initial, amounts, rng, expected


def backdrop_seed(base, install, state):
    units = decode_save(base / "fixture.sav")[0x12a3:]
    spell = state["spell"]
    targets = state["targets"]
    if len(targets) != len(state["amounts"]):
        raise ValueError("Expected one damage amount per original spell target")
    rules = [duel_parameters(install, units, state["caster"], slot, spell) for slot in targets]
    chain = random_chain(state["cast_aim"]["random_state"], state["after"]["random_state"])
    if len(targets) == 1:
        power, chance, *_ = rules[0]
        for seed, hit, roll in zip(chain, chain[1:], chain[2:]):
            amount = 0
            if (hit >> 16 & 32767) % 100 < chance:
                amount = 9*power//10 + power*((roll >> 16 & 32767) % 100)//1000
            if amount == state["amounts"][0]:
                return seed, 0
        raise ValueError(f"No original clock phase reproduces spell {spell} damage")
    assert len(targets) == 2 and all(rule[1] == 100 for rule in rules)
    hit = dict(iter_resources(Path(install) / "MISC.VFS", ".SAF"))[f"MISC.VFS/ML{spell:02}.SAF"]
    count, table = unpack_from("<HI", hit, 12)
    frames = [unpack_from("<hhBB", hit, unpack_from("<I", hit, table+4*i)[0]) for i in range(count)]
    last = max(i for i, f in enumerate(frames) if f[3])
    # 首人末次命中当拍、此前完整 SAF 帧、换敌 16 拍。每人各取一次命中和伤害。
    ticks = 1 + sum(f[1] for f in frames[:last]) + 16
    powers = [rule[0] for rule in rules]
    for i in range(len(chain)-ticks-4):
        if all(9*power//10+power*((chain[pos]>>16 & 32767)%100)//1000 == amount
               for power, pos, amount in zip(powers, (i+2, i+ticks+4), state["amounts"])):
            return chain[i], ticks
    raise ValueError("No original clock phase reproduces both spell impacts")


def main(executable, install, disc, scenario, directory):
    base = Path(directory)
    sums = dict(line.split("  ", 1)[::-1] for line in (base / "SHA256SUMS").read_text(encoding="ascii").splitlines())
    def check(name):
        if sha256((base / name).read_bytes()).hexdigest() != sums[name]:
            raise ValueError(f"Original reference changed: {name}")
    check("report.json")
    check("fixture.sav")
    report = json.loads((base / "report.json").read_bytes())
    assert report["passed"] and report["case"] == scenario
    command = [str(Path(executable).resolve(strict=True)), install, disc]
    if scenario in ("field-ai-spell13-map", "field-ai-spell13-duel"):
        rows = []
        for fields, _, amounts, final, actors in status13_cases(base, install, report["states"]):
            result = [*fields, *amounts, final]
            for slot in (0,1):
                result.extend(actors[80*slot+37:80*slot+40])
            rows.append(" ".join(map(str, result)))
        assert len(rows) == 72
        subprocess.run([*command, "--status-spell13", str(base / "fixture.sav")],
                       input="\n".join(rows), text=True, check=True)
        return
    if scenario in ("field-spell20", "field-spell21", "field-spell33"):
        check("AFTER-ACTORS.BIN")
        state = report["states"]
        spell = state["spell"]
        assert scenario == f"field-spell{spell}"
        cast = report["captures"]["cast"]
        raster = base.name.endswith("-popup-raster") or "popup-raster.json" in sums
        target_raster = base.name.endswith("-target-raster") or "target-raster.json" in sums
        if "-render-clock" in base.name or raster or target_raster:
            check("dosbox.conf")
            assert "cycles=fixed 20000" in (base / "dosbox.conf").read_text().splitlines()
        if target_raster:
            check("target-raster.json")
            draws = json.loads((base / "target-raster.json").read_bytes())
            assert len(draws) == 5
            for draw in draws:
                assert draw["0x2c0e6"] < draw["0x2c0f2"] < draw["0x2c0f7"] < draw["0x2cdcc"] < draw["0x2bf32"]
                assert .99 < draw["0x2c0f7"] - draw["0x2c0f2"] < 1.05
        if "-render-clock" in base.name:
            assert all(label in cast for label in ("before_input", "during_effect", "attack", "defense", "accuracy"))
        if "before_input" in cast or raster or base.name.endswith(("-effect-clock", "-popup-clock")):
            snapshots = [("before_input", "BEFORE-INPUT.BIN")]
            if not raster:
                snapshots.append(("during_effect", "DURING-EFFECT.BIN"))
            popups = {}
            if "attack" in cast or raster or base.name.endswith("-popup-clock"):
                assert spell == 20
                queues = {"attack": ([1, 2, 6], [59, 60, 60]), "defense": ([1, 2], [61, 62, 63]),
                          "accuracy": ([1, 2, 6], [61, 62, 64])}
                if raster:
                    check("popup-raster.json")
                    rows = json.loads((base / "popup-raster.json").read_bytes())
                    cast = dict(cast)
                    if len(rows) != len(queues):
                        raise ValueError("Expected one popup sequence per attribute")
                    for (label, queue), frames in zip(queues.items(), rows):
                        assert [frame["tick"] for frame in frames] == list(range(22))
                        copies = [frame["times"]["0x1f4cb"] for frame in frames]
                        # 70 Hz 显示下的每三次回扫，原版提交一帧浮字；时钟中断最多多用约 32 µs。
                        assert all(42.7 < b - a < 42.9 for a, b in zip(copies, copies[1:]))
                        for frame in frames:
                            key = f"{label}-{frame['tick']:02}"
                            cast[key] = frame["state"]
                            popups[key] = queue
                else:
                    popups = queues
                snapshots.extend((key, key.upper() + ".BIN") for key in popups)
            ticks = []
            for key, name in snapshots:
                clock = cast[key]
                assert clock["raw"].upper() == name
                check(name)
                raw = (base / name).read_bytes()
                def word32(va):
                    return unpack_from("<I", raw, va - 0x60150)[0]
                assert len(raw) == 0x69d68 - 0x60150
                assert (word32(0x69cf4), word32(0x60150), word32(0x69cd8)) == (27, 52, state["cast_aim"]["actor_table"])
                assert clock["actor_steps"] == 25 * word32(0x60168) + word32(0x69d1c)
                assert clock["actor_steps"] % 16 == word32(0x69cc8)
                for field, va in (("terrain_phase", 0x69d24), ("terrain_clock", 0x69d20),
                                  ("actor_clock", 0x69d18), ("game_tick", 0x69d64)):
                    assert clock[field] == word32(va), (key, field)
                if key in popups:
                    slots, glyphs = popups[key]
                    count = word32(0x64378)
                    assert count == len(slots) * len(glyphs)
                    for field, va, expected in (("popup_targets", 0x641e8, [s for s in slots for _ in glyphs]),
                                                ("popup_glyphs", 0x642b0, glyphs * len(slots))):
                        at = va - 0x60150
                        assert list(raw[at:at+count]) == clock[field] == expected, (key, field)
                ticks.append(clock["game_tick"])
            assert all(a < b for a, b in zip(ticks, ticks[1:]))
            effect = cast["attack-00" if raster else "during_effect"]
            assert effect["terrain_clock"] < effect["actor_clock"]
    if scenario in ("field-spell20", "field-spell21"):
        seeds = []
        if spell == 20:
            units = decode_save(base / "fixture.sav")[0x12a3:]
            after = (base / "AFTER-ACTORS.BIN").read_bytes()
            chain = random_chain(state["cast_aim"]["random_state"],state["after"]["random_state"])
            offset = 0
            for attr in (34, 35, 36):
                # 两轮浮字间的时钟也会取随机数。在原版的前后快照之间依次找出能重放每轮的起点。
                for i in range(offset,len(chain)-2*len(state["targets"])):
                    end = i
                    for slot in state["targets"]:
                        end += 1
                        old = units[80*slot+attr]
                        if old:
                            duration = old
                        else:
                            end += 1
                            duration = 2 + ((chain[end] >> 16) & 1)
                        if duration != after[80*slot+attr]:
                            break
                    else:
                        seeds.append(chain[i])
                        offset = end
                        break
                else:
                    raise ValueError(f"Original spell 20 has no matching roll for attribute {attr}")
        subprocess.run([*command,"--support-spell",str(base / "fixture.sav"),directory],
                       input=" ".join(map(str,[spell,*seeds])),text=True,check=True)
        return
    if scenario.startswith("field-spell") and scenario != "field-spell33":
        check("AFTER-ACTORS.BIN")
        state = report["states"]
        assert scenario.removesuffix("-ray") == f"field-spell{state['spell']}"
        seed, ticks = backdrop_seed(base, install, state)
        fields = [state["spell"], state["caster"], *state["center"], seed, ticks, len(state["targets"]), *state["targets"]]
        subprocess.run([*command, "--backdrop-spell", str(base / "fixture.sav"), directory],
                       input=" ".join(map(str, fields)), text=True, check=True)
        return
    if scenario == "field-spell33":
        after = state["after"]
        amounts = []
        for i, target in enumerate(state["targets"]):
            slots = slice(4*i, 4*i+4)
            assert after["targets"][slots] == [target]*4
            blank, *digits = after["glyphs"][slots]
            assert blank == 255 and all(39 <= d <= 48 for d in digits)
            amounts.append(int("".join(str(d-39) for d in digits)))
        aim = state["cast_aim"] if "cast_aim" in state else state["aim"]
        seed = replay_seed(aim["random_state"], after["random_state"], 800, amounts)
        subprocess.run([*command, "--group-heal", str(base / "fixture.sav"), directory],
                       input=" ".join(map(str, [seed, *amounts])), text=True, check=True)
        return
    cases = []
    for name, state in report["states"].items():
        check(name + "-ACTORS.BIN")
        effect = state["effect"]
        saf = {1:0, 2:5, 3:8, 7:0, 8:5, 9:8}.get(effect, -1)
        fields = [int(name.removeprefix("ITEM")), state["caster"], state["slot"], *state["cell"],
                  effect, saf, item_replay_seed(state), len(state["targets"])]
        for target, amount in zip(state["targets"], state["amounts"]):
            fields.extend((target, amount))
        cases.append(" ".join(map(str, fields)))
    assert len(cases) == {"field-damage-c": 3, "field-quake-rays": 5}.get(scenario, 6)
    subprocess.run([*command, "--field-damage", str(base / "fixture.sav"), directory],
                   input="\n".join([str(len(cases)), *cases]), text=True, check=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
