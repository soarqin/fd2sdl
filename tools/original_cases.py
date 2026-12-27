"""局部原版机器码对照的输入清单。每个名字只对应一个完整的验证命令。"""
from pathlib import Path


def media_cases(game, cases, binary, home, reference, runs):
    """只保留无需外部实录的命令。重建的输入另用独立名称，不冒充通过了原有实录测试。"""
    for key, command in cases:
        if not any(isinstance(arg, Path) and (arg.is_relative_to(reference) or arg.is_relative_to(runs))
                   for arg in command):
            yield key, command
    probe = binary / f"{game}_event_probe"
    if probe.with_suffix(".exe").is_file():
        probe = probe.with_suffix(".exe")
    for label in (("dispatch",) if game == "fd2" else ("dispatch", "fallen")):
        yield "media-" + label, ["tools/guest_coverage/local.py",game + "-" + label,probe,home,
                                  Path("tools/guest_coverage/scenarios")/(game+".json")]


def fd2_cases(binary, image, reference, runs, work):
    suffix = ".exe" if (binary / "fd2_event_probe.exe").exists() else ""

    def probe(name):
        return binary / f"fd2_{name}_probe{suffix}"

    events = reference / "stage-opcodes"
    source = ["--image", image]
    verify = "tools/verify_fd2_"
    for test, target in (("results", "result"), ("growth", "growth"), ("ai_scores", "strike"),
                         ("counter_gates", "strike"), ("event_cells", "event"),
                         ("event_schedule", "event"), ("event_chests", "event")):
        args = [*source, "--probe", probe(target)]
        if test in ("event_schedule", "event_chests"):
            args.extend(["--references", events])
        yield test, [verify + test + ".py", *args]

    early = runs / "fd2-stages-05-09"
    middle = runs / "fd2-stages-15-19"
    late = runs / "fd2-stages-25-29"
    event = [*source, "--probe", probe("event")]
    opening = reference / "early-stages"
    strikes = [*source, "--probe", probe("strike")]
    yield "strikes", [verify + "strikes.py", *strikes, "--first-end", opening / "end-turn-001-v2",
                      "--third", opening / "turns-002-007-v1", "--village", opening / "village-turns-v1",
                      "--walk", opening / "wait-turn-002-v4", "--east", opening / "wait-turn-003-east-v1"]
    for stage in (8, 9, 12):
        yield f"hp-{stage}", [verify + "event_hp.py", *strikes, "--references", events, "--stage", stage,
                              "--pairs", runs / "fd2-stages-00-04/native-02.json"]
    yield "background", ["tools/static_data/verify_field_background.py", *source, "--output", work / "maps.json"]
    for gate in ("item89", "item211", "item213", "items20", "collection20", "recruit22", "exchange55",
                 "item101", "waves", "waves25", "late-ignored", "pair79", "teleport82"):
        yield gate, [verify + "event_gates.py", *event, "--references", events, "--" + gate]
    for gate, paths in (
        ("book-pair", [middle / "entry-stage15-recruit-01/pair.json"]),
        ("hotel-pair", [early / f"settle-opcode23-{when}-chapter6-01/pair.json" for when in ("early", "late")]),
        ("materials-pairs", [middle / f"entry-stage19-{when}-01" for when in ("late", "early")]),
        ("item26", [late / "entry-stage25-six-01"]),
        ("late-tails", [runs / "fd2-checkpoints/events-02.json"]),
    ):
        yield gate, [verify + "event_gates.py", *event, "--references", events, "--" + gate, *paths]
    yield "ai-chests", [verify + "ai_chests.py", *event, "--entry", early / "entry-opcode32-chapter10-01"]
    yield "chest-commands", [verify + "chest_commands.py", *event, "--source", events / "stage25-58/fixture.sav",
                             "--pairs", runs / "fd2-stages-20-24/linked-chests"]
    yield "recruitment", [verify + "recruitment.py", *event, "--entry",
                          runs / "fd2-stages-10-14/entry-stage14-entry-02"]
    for name, opts in (("movie", []), ("shake", ["--shake"]), ("flashes", ["--flashes"]),
                       ("transition", ["--late-scene", "22"]), ("ending", ["--late-scene", "29"]),
                       ("ani", ["--ani0-probe", binary / ("fd2_scene_cinematic_test" + suffix)])):
        yield name, [verify + "scene_waits.py", *source, *opts]
    for name in ("arrival_owner", "defeat_flow", "scene_water", "descriptor_default", "derived_damage",
                 "x87_boost", "x87_stat_scale", "solid_blit"):
        args = ["tools/ida/verify_fd2_" + name + ".py"]
        if name == "solid_blit":
            args.append(Path("original_game/FD2.EXE"))
        else:
            args.extend(source)
        if name in ("arrival_owner", "defeat_flow"):
            args.extend(["--fdother", "original_game/FDOTHER.DAT"])
        key = "--output" if name in ("arrival_owner", "defeat_flow", "scene_water") else "--json"
        yield name, [*args, key, work / (name + ".json")]
    for name in ("visual", "preparation", "common_event", "dispatch", "inventory", "constructors",
                 "effects", "focus", "opening"):
        args = ["tools/ida/verify_fd2_domains.py", name, image]
        if name in ("preparation", "common_event"):
            args.append(probe(name + "_domain"))
        elif name == "visual":
            args.append(probe(name))
        elif name == "focus":
            args.append(binary / ("fd2_scene_handoff_test" + suffix))
        yield name, args
    yield "dispatch-edges", [verify + "dispatch.py", image]
    yield "stage-flows", [verify + "transitions.py", image, "flows"]
    yield "stage-prefixes", [verify + "transitions.py", image, "prefixes"]
    yield "callbacks", [verify + "callbacks.py", *event, "--reference", reference]


def fdps_cases(install, reference, work, binary, runs):
    exe = install / "FDPS.EXE"
    verify = "tools/ida/verify_fdps_"
    for name, args in (
        ("unit_inspect", [exe, reference]), ("field_overview", [install, reference]),
        ("church_ranks", [exe, reference / "village-church-growth"]),
        ("inspect_portrait", [install, reference / "village-inspect-jump"]),
        ("village_keys", [exe]), ("tavern_bonus", [exe, reference / "village-tavern-bonus"]),
        ("duel_spells", [install, reference]),
        ("stage17_victory", [exe, reference / "turn-event-25/turn13/dos/FDE.SAV"]),
    ):
        yield name, [verify + name + ".py", *args]
    # 同一校验器只需一次 MP、伤害和射线穷举，随后逐个实录核对动作顺序。
    items = ["mp", "stat-items", "targeting", "reusable", "special-aim", "quake-rays",
             *(f"damage-{i}" for i in "abcde"), *(f"story-{i}" for i in "abc")]
    yield "field_items", [verify + "field_items.py", install,
                          *(reference / f"field-{item}/fixture.sav" for item in items)]
    common = [verify + "common_victories.py", install, reference]
    yield "common", list(common)
    common.append("--specific")
    for key in ("stage7-objective", "stage9-objective", "stage22-events", "stage23-offer",
                "stage25-bosses", "stage14-rays", "stage14-duel-results"):
        yield key, [*common, "--" + key]
    yield "duel14", [*common, "--stage14-duel-trigger", work / "duel14.sav"]
    for stage in (1, 2, 3, 4, 5, 6, 8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28):
        key = f"strike-{stage:02}"
        options = ["--from-handoff"] if stage in (13, 15, 20) else []
        if stage == 18:
            options = ["--stage18-offer", "--stage18-deployed"]
        elif stage == 23:
            options = ["--stage23-deployed"]
        if stage in (18, 23):
            options.extend(["--duel-results", work / f"stage{stage}-duel-field"])
        yield key, [*common, *options, "--last-strike", str(stage), work / (key + ".SAV")]
    probe = binary / ("fdps_event_probe.exe" if (binary / "fdps_event_probe.exe").exists() else "fdps_event_probe")
    yield "growth", [*common, "--growth-probe", probe]
    yield "lock22", [*common, "--last-strike", "22", work/"lock22.SAV", "--attacker", 4, "--weapon-lock"]
    yield "spell13", [verify + "spell13_round.py", "--round-archive", install, reference, runs]
    yield "grid", [verify + "grid.py", install, probe]
    yield "callbacks", [verify + "callbacks.py", install, reference, probe]
    yield "fallen", [verify + "fallen.py", install, reference, probe]
