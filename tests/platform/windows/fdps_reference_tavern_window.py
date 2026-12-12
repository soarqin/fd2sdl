"""从标题选原版手工槽，逐项核对酒馆的整窗、声源和存档。"""
from datetime import datetime, timedelta
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack_from
import time

from PIL import Image

from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def ensure_tavern_recording(driver, install, saved_round, native, directory, kind, *, prepared=None, wanted_slots=None):
    if (directory / "SHA256SUMS").is_file():
        return
    from fdps_record_save_menu import run as record_menus
    sources = [Path(row["path"]) for row in native["sources"]]
    emulator, = [p for p in sources if p.name.lower() == "dosbox-x.exe"]
    cue, = [p for p in sources if p.suffix.lower() == ".cue"]
    directory.parent.mkdir(exist_ok=True)
    record_menus(driver, emulator, install, cue, saved_round, directory, tavern=kind, prepared=prepared,
                 wanted_slots=wanted_slots)


def check_tavern(controls, press, log, save, fixture, recording, native, report, cd1, cd2, install, manual):
    commands = [
        ("slot-1", "ENTER", "FDPS interlude LOAD.CEL"),
        ("slot-3", "UP", "FDPS manual slot selection=2"),
        ("village-ready", "ENTER", "FDPS village VILLAGE.CEL selection=0"),
        ("tavern-sign", "RIGHT", "FDPS village selection=1"),
        ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0"),
    ]
    services = native["case"] == "village-tavern-services"
    quitting = native["case"] == "village-tavern-quit"
    late = native["case"] == "village-tavern-late"
    bonus = native["case"] == "village-tavern-bonus"
    church = native["case"] == "village-church-services"
    equip = native["case"] == "village-shop-equip"
    secret = native["case"] == "village-hidden-keys"
    trade = native["case"] == "village-shop-trade"
    ranks = native["case"] == "village-church-no-ranks"
    from fdps_reference_church_services import PROMOTIONS, VILLAGE_CASES
    rank_slot = next((slot for kind, (slot, _) in PROMOTIONS.items() if native["case"] == VILLAGE_CASES[kind]), None)
    growth = rank_slot is not None
    decline = native["case"] == "village-church-decline"
    fixed_save = church or equip or trade or growth or decline
    if equip or secret or trade or ranks or growth or decline:
        if growth or decline:
            from fdps_reference_church_growth import ROUTE as growth_route, DECLINE
            route = DECLINE if decline else growth_route
        elif ranks:
            from fdps_reference_church_services import NO_RANKS as route
        elif trade:
            from fdps_reference_shop_trade import ROUTE as route
        else:
            from fdps_reference_shop_equip import ROUTE, HIDDEN_KEYS
            route = ROUTE if equip else HIDDEN_KEYS
        commands = commands[:-1] + [(name, key, response) for name, key, response, _, _ in route]
    elif church:
        from fdps_reference_church_services import ROUTE
        commands = commands[:-1] + [(name, key, response) for name, key, response, _ in ROUTE]
    elif bonus:
        commands.pop()
        commands += [
            ("bonus-welcome", "ENTER", "FDPS tavern bonus fragment 548"),
            ("bonus-instructions", "ENTER", "FDPS village talk page"),
            ("bonus-start", "ENTER", "FDPS tavern wheel fade BONUS-1.SAF"),
            ("bonus-wheel", None, "FDPS tavern wheel waits for key"),
            ("bonus-reward", "SPACE", "FDPS tavern wheel stopped frame="),
            ("bonus-farewell", "ENTER", "FDPS tavern bonus fragment 553"),
            ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0"),
            ("save-command", "RIGHT", "FDPS shop command selection=1"),
            ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0"),
            ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1"),
            ("return-from-save", "ESC", "FDPS shop commands restored selection=1"),
            ("leave", "ESC", "FDPS village VILLAGE.CEL selection=1"),
            ("reenter", "ENTER", "FDPS tavern BARSHOP.CEL selection=0"),
        ]
    elif services:
        commands += [
            ("save-command", "RIGHT", "FDPS shop command selection=1"),
            ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0"),
            ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1"),
            ("return-from-save", "ESC", "FDPS shop commands restored selection=1"),
            ("load-command", "RIGHT", "FDPS shop command selection=2"),
            ("load-slots", "ENTER", "FDPS interlude LOAD.CEL stage=1 selection=0"),
            ("cancel-load", "ESC", "FDPS shop commands restored selection=2"),
            ("quit-command", "RIGHT", "FDPS shop command selection=3"),
            ("quit-question", "ENTER", "FDPS tavern question 496"),
            ("cancel-quit", "ESC", "FDPS shop commands restored selection=3"),
            ("back-to-load", "LEFT", "FDPS shop command selection=2"),
            ("reopen-load", "ENTER", "FDPS interlude LOAD.CEL stage=1 selection=0"),
            ("loaded-in-village", "ENTER", "FDPS village VILLAGE.CEL selection=1"),
        ]
    elif late:
        commands += [("save-command", "RIGHT", "FDPS shop command selection=1"),
                     ("late-load-command", "RIGHT", "FDPS shop command selection=2"),
                     ("late-load-slots", "ENTER", "FDPS interlude LOAD.CEL stage=1 selection=0"),
                     ("late-slot-2", "DOWN", "FDPS manual slot selection=1"),
                     ("late-chapter", "ENTER", "FDPS opening dialogue 0x108 ")]
    elif quitting:
        commands += [("auto-talk-1", "ENTER", "FDPS village talk page"),
                     ("auto-talk-2", None, "FDPS village talk page"),
                     ("auto-talk-3", None, "FDPS village talk page"),
                     ("auto-return", None, "FDPS shop commands restored selection=0"),
                     ("quit-command", "LEFT", "FDPS shop command selection=3"),
                     ("quit-question", "ENTER", "FDPS tavern question 496"),
                     ("quit-accepted", "ENTER", "FDPS tavern reply 497"),
                     ("quit-disc", None, "FDPS disc prompt waits for CD1"),
                     ("quit-disc-ack", "ENTER", "FDPS disc prompt acknowledged")]
    else:
        commands += [(f"tavern-talk-{i}", "ENTER", "FDPS village talk page") for i in range(1, 4)]
        commands += [("tavern-returning", "ENTER", "FDPS shop commands restored selection=0"),
                     ("tavern-leave", "ESC", "FDPS village VILLAGE.CEL selection=1"),
                     ("tavern-reenter", "ENTER", "FDPS tavern BARSHOP.CEL selection=0")]
    assert [name for name, _, _ in commands] == list(native["states"])
    matches = report["matches"] = {}
    deferred = report["saved_slot_windows"] = {}
    # 标题和村庄入口沿用同一份原版档的独立录制，保留各自的色带与小像时钟。
    alternatives = [(recording, native)]
    other_runs = [manual, recording.with_name("village-tavern"), recording.with_name("village-tavern-services")]
    if fixed_save or secret or ranks:
        other_runs = []
    if bonus:
        other_runs = sorted(recording.glob("take-*"))
        def bonus_setup(base, take):
            config = base / "dosbox.conf"
            verify(reference_entries(base, [config]))
            media = {Path(row["path"]).name.casefold():row["sha256"] for row in take["sources"]
                     if Path(row["path"]).suffix.casefold() in (".exe", ".cue", ".bin", ".vfs")
                     and Path(row["path"]).name.casefold() != "fd2_field_play_input_driver.exe"}
            return media, config.read_text(encoding="utf-8").split("[autoexec]", 1)[0]
        original_setup = bonus_setup(recording, native)
    if late:
        other_runs.append(recording.with_name("village-tavern-slot-phases"))
    for base in other_runs:
        if base == recording or not (base / "SHA256SUMS").is_file():
            continue
        verify(reference_entries(base, [base / "report.json"]))
        take = json.loads((base / "report.json").read_bytes())
        assert take["passed"] and take["fixture"]["sha256"] == native["fixture"]["sha256"]
        assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in take["captures"].values())
        if bonus:
            assert take["case"] in (native["case"], "village-tavern-bonus-stop") and take["guest_date"] == native["guest_date"]
            assert bonus_setup(base, take) == original_setup
        if take["case"] == "village-tavern-slot-phases":
            # 每张图都来自未写入过的同一份档、同一个选中槽。保留完整窗口与原录制的路径。
            assert take["saved"]["sha256"] == take["fixture"]["sha256"]
            for slot, checkpoint in ((1, "late-load-slots"), (2, "late-slot-2")):
                take["states"][checkpoint] = {digest: path for key, frames in take["states"].items()
                                              if key.startswith(f"slot-{slot}-visit-")
                                              for digest, path in frames.items()}
        alternatives.append((base, take))
    initial = written = save.read_bytes()
    captured = {}
    for name, key, response in commands:
        cap = report["checks"][name] = {}
        waiting = name in ("quit-disc", "bonus-wheel")
        if waiting:
            # 两处均保持至下一次按键，进入等键状态后再开始采集。
            press(None, response, 24 if bonus else 9)
        with capture_series(controls, name, cap, size=(640, 400), interval_ms=24,
                            max_ms=35000 if name in ("late-chapter","growth-return") else 18000, frame_limit=1400) as series:
            if trade and name in ("full-with-sword", "short-exchange"):
                from fdps_reference_shop_trade import wait_for_trade_choice
                cap["choice_before_key"] = wait_for_trade_choice(series, recording, native["states"][name])
            start = datetime.now()
            timeout = 32 if name == "growth-return" else 24 if name == "late-chapter" else 9
            delivery = None if waiting else press(key, response, timeout)
            after = 0
            if delivery is not None:
                assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                after = delivery["down_tick_ms"]
            if (bonus or fixed_save) and name == "slot-1-written":
                expected_file = (fixture.stem.lower() if fixed_save else "tavern") + "-slot1.SAV"
                assert save.read_bytes() == (recording / expected_file).read_bytes()
                written = save.read_bytes()
                report["saved"] = fact(save)
            elif name == "slot-1-written":
                actual = decode_save(save)
                expected = bytearray(decode_save(recording / "tavern-slot1.SAV"))
                at = 0x312b + 2560 - 16
                stamp = tuple(unpack_from("<4I", actual, at))
                elapsed = int((datetime.now() - start).total_seconds() // 60) + 2
                possible = [start + timedelta(minutes=i) for i in range(elapsed)]
                assert any((t.minute,t.hour,t.day,t.month) == stamp for t in possible)
                expected[at:at+16] = actual[at:at+16]
                expected[-4:] = sum(expected[:-4]).to_bytes(4, "little")
                assert actual == expected and save.read_bytes() != initial
                written = save.read_bytes()
                report["saved"] = dict(stamp=stamp, **fact(save))
            if services and name in ("slot-1-written", "load-slots", "reopen-load"):
                deferred[name] = {"series": str(series), "after_ms": after}
            time.sleep(.12 if name == "quit-accepted" else 1.3)
            assert save.read_bytes() == written
        if name not in deferred:
            captured[name] = series, after
        if name == "growth-return":
            from fdps_reference_church_growth import growth_capture
            report["growth_pages"] = growth_capture(series, cap, install, rank_slot, evidence=recording, original=native["growth_pages"])
        print(name, flush=True)
    if quitting:
        report["game_exit"] = controls.process.wait(timeout=35)
        assert native["game_exit"] == report["game_exit"] == 0
    # 原版对白会自动翻页。等全部按键和采集结束后再验图，避免磁盘速度影响按键。
    for name, (series, after) in captured.items():
        frames = {}
        owners = {}
        for base, take in alternatives:
            state = "slot-1" if name == "late-load-slots" and name not in take["states"] else name
            refs = take["states"].get(state, {})
            if bonus and name == "bonus-start":
                # 面板收起也会改变整窗。上半屏必须已经开始渐显，且还未进入正常旋转。
                with Image.open(base / next(iter(take["states"]["bonus-instructions"].values()))) as intro:
                    shop = intro.convert("RGB").crop((0, 0, 640, 200)).tobytes()
                fade = {}
                for digest, path in refs.items():
                    if digest in take["states"]["bonus-wheel"]:
                        continue
                    with Image.open(base / path) as screen:
                        if screen.convert("RGB").crop((0, 0, 640, 200)).tobytes() != shop:
                            fade[digest] = path
                refs = fade
            new = {h:base / p for h,p in refs.items() if h not in frames}
            if new:
                verify(reference_entries(base, new.values()))
                frames.update({h:str(p) for h,p in new.items()})
                owners.update(dict.fromkeys(new, base))
        match = match_recorded_frame(series, after, frames, recording, finished=True)
        matches[name] = match
        if (fixed_save or secret or ranks) and not match and name in ("slot-1", "slot-3", "save-slots", "slot-1-written"):
            deferred[name] = {"series": str(series), "after_ms": after}
        if match:
            base = owners[match["rgb_sha256"]]
            match.update(reference=str(base), native=Path(match["native"]).relative_to(base).as_posix())
        if name == "bonus-wheel":
            from fdps_record_tavern_bonus import stop_pose, wheel_pose
            poses = {stop_pose(base, take["states"]) for base, take in alternatives}
            rotation = report["wheel_frames"] = {}
            for digest, path in frames.items():
                pose = wheel_pose(path)
                if pose in poses:
                    rotation.setdefault(pose, {})[digest] = path
            assert rotation.keys() == poses
            for pose, originals in rotation.items():
                found = match_recorded_frame(series, after, originals, recording, finished=True)
                assert found, ("wheel pose", pose)
                rotation[pose] = found
    content = log.read_text(encoding="utf-8")
    assert f"FDPS manual load slot=3 stage={4 if secret else 1} roster={2 if church or equip or trade else 1} funds={29 if trade else 507}" in content
    if growth:
        from fdps.index_inputs import iter_resources
        from fdps_reference_church_growth import check_saved_growth
        from fdps_reference_stage17_window import saf_sample_frames
        report["growth"] = check_saved_growth(fixture, save, install, rank_slot)
        assert report["growth"] == native["growth"]
        assert re.findall(r"FDPS church growth page=(\d+)", content) == ["1","2","3"]
        icon, job = native["growth"]["icon"], native["growth"]["class"]
        assert content.count(f"FDPS church promoted member=0 icon={icon} level=1 class={job}") == 1
        glow = "MAGIC0BB.SAF" if job == 2 else "MAGIC0GG.SAF"
        assert f"FDPS church promotion SAF STAND000.SAF STAND{icon:03d}.SAF {glow}" in content
        source = "MISC.VFS/" + glow
        clip = next(data for path,data in iter_resources(install / "MISC.VFS", ".SAF") if path == source)
        frame_table = unpack_from("<I", clip, 14)[0]
        expected = []
        for frame, sample in saf_sample_frames(clip):
            offset = unpack_from("<I", clip, frame_table+4*frame)[0]
            duration = max(1, unpack_from("<h", clip, offset+2)[0])
            expected.extend([(source,frame,sample)] * duration)
        played = [(path,int(frame),int(sample)) for path,frame,sample in
                  re.findall(r"FDPS church source (\S+) frame=(\d+) sample=(\d+)", content)]
        assert expected and played == expected, (played, expected)
        report["promotion_audio"] = played
    elif decline:
        from fdps_reference_church_growth import check_decline
        assert "FDPS church promotion SAF" not in content and "FDPS church promoted" not in content
        report["decline"] = check_decline(fixture, save)
        assert report["decline"] == native["decline"]
    elif trade:
        from fdps_reference_shop_trade import check_trade
        report["trade"] = check_trade(fixture, save, install)
        assert report["trade"] == native["trade"]
    elif equip:
        from fdps_reference_shop_equip import check_equipment
        report["equipment"] = check_equipment(fixture, save, install)
        assert report["equipment"] == native["equipment"]
    elif church:
        from fdps_reference_church_services import check_transfer
        assert check_transfer(fixture, save) == native["transfer"]
    elif bonus:
        from fdps.index_inputs import iter_resources
        from fdps_reference_stage17_window import saf_sample_frames
        assert content.count("FDPS tavern bonus fragment 548") == 1
        name, reel = next((name, data) for name, data in iter_resources(install / "MISC.VFS", ".SAF")
                          if name == "MISC.VFS/BONUS-1.SAF")
        samples = dict(saf_sample_frames(reel))
        assert samples == dict.fromkeys(range(10), 0)
        played = [int(n) for n in re.findall(r"FDPS field SFX BONUS-1\.SAF frame=(\d+)", content)]
        stopped, = re.findall(r"FDPS tavern wheel stopped frame=(\d+)", content)
        assert len(played) > len(samples) and played == [(i + 1) % len(samples) for i in range(len(played))]
        assert int(stopped) == played[-1]
        report["wheel_audio"] = {"source": name, "sample": 0, "plays": len(played), "stop_frame": played[-1]}
        fragments = [int(n) for n in re.findall(r"FDPS tavern bonus fragment (\d+)", content)]
        assert len(fragments) == 3 and fragments[0] == 548 and 549 <= fragments[1] <= 552 and fragments[2] == 553
        if matches["bonus-reward"]:
            selected = json.loads((Path(matches["bonus-reward"]["reference"]) / "report.json").read_bytes())
            assert selected["bonus"]["displayed_fragment"] == fragments[1]
        report["bonus_fragments"] = fragments
    elif services:
        assert "FDPS manual load slot=1 stage=1 roster=1 funds=507" in content
    else:
        assert written == fixture.read_bytes()
    if late:
        assert "FDPS chapter entry ICONANI.VFS/ICON27.DAT" in content
        stage, roster, funds = unpack_from("<BBI", decode_save(fixture), 0x312b + 2600 + 2560)
        assert stage == 27 and f"FDPS manual load slot=2 stage={stage} roster={roster} funds={funds}" in content
    discs = (recording / "dosbox.log").read_text(errors="replace").split("Drive I: disk 2 of 2 now active")
    assert len(discs) == (2 if quitting else 1)
    native_tracks = [[int(t) for t in re.findall(r"CDROM: Playing track # (\d+)", part)] for part in discs]
    sources = re.findall(r"FDPS CD source CD(\d)/(\d+) ([^\r\n]+)", content)
    # 03 轨约 36 秒。DOSBox-X 的 MSCDEX 记录每次循环，SDL 解码器从同一 Ogg 内部循环。
    first = native_tracks[0][:-1] if late else native_tracks[0]
    assert first[:2] == [2, 3] and all(t == 3 for t in first[2:])
    assert not quitting or native_tracks[1] == [14]
    assert not late or native_tracks[0][-1] == 5
    expected_tracks = [(2, 2), (2, 3)]
    if quitting:
        expected_tracks.append((1, 14))
    elif late:
        expected_tracks.append((2, 5))
    assert [(int(d), int(t)) for d, t, _ in sources] == expected_tracks, sources
    assert all(Path(p).samefile((cd1 if d == "1" else cd2) / "audio" / f"track{t}.ogg") for d, t, p in sources)
    report["tracks"] = native_tracks
    expected_wav = ["BEEP", "SURE", "BEEP"]
    if equip or secret or trade or ranks or growth or decline:
        expected_wav.extend(wav for _, _, _, _, wav in route if wav)
    elif church:
        # 村口、命令与名单移动取 BEEP，四次开关道具面板均取 OPWIN1。
        expected_wav += ["BEEP", "BEEP", "OPWIN1", "OPWIN1", "BEEP", "OPWIN1", "OPWIN1",
                         "BEEP", "BEEP", "OPWIN1", "OPWIN1", "OPWIN1", "BEEP", "OPWIN1",
                         "BEEP", "BEEP", "BEEP", "SURE"]
    elif bonus:
        expected_wav += ["BEEP", "SURE"]
    elif services:
        expected_wav += ["BEEP", "SURE", "BEEP", "BEEP", "BEEP", "SURE"]
    elif quitting:
        expected_wav += ["BEEP"]
    elif late:
        expected_wav += ["BEEP", "BEEP", "BEEP", "SURE"]
    paths = [Path(path) for path in re.findall(r"FDPS WAV source ([^\r\n]+)", content)]
    assert [p.stem for p in paths] == expected_wav, paths
    assert all(p.parent.name == "BASEWAV.VFS" and p.parents[1].samefile(install / "MISC.VFS")
               for p in paths)
    report["wave_sources"] = [p.as_posix() for p in paths]


def check_saved_windows(driver, install, saved_round, recording, save, report):
    native = json.loads((recording / "report.json").read_bytes())
    digest = fact(save)["sha256"]
    reference = saved_round.parent / "village-tavern-saved-slots" / digest
    ensure_tavern_recording(driver, install, saved_round, native, reference, "saved-slots", prepared=save)
    pending = dict(report["saved_slot_windows"])
    def compare(base, phases):
        verify(reference_entries(base, [base / "report.json"]))
        take = json.loads((base / "report.json").read_bytes())
        case = "village-tavern-saved-slot-phases" if phases else "village-tavern-saved-slots"
        assert take["passed"] and take["case"] == case and take["saved"]["sha256"] == take["fixture"]["sha256"] == digest
        archived = base / "slot1.SAV"
        if archived.is_file():
            verify(reference_entries(base, [archived]))
            assert archived.read_bytes() == save.read_bytes()
        assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in take["captures"].values())
        for name, item in list(pending.items()):
            writing = name == "slot-1-written"
            if phases:
                prefix = "save-visit-" if writing else "slot-1-visit-"
                refs = {h:p for state,group in take["states"].items() if state.startswith(prefix) for h,p in group.items()}
            else:
                refs = take["states"]["save-slots" if writing else "slot-1"]
            verify(reference_entries(base, [base / p for p in refs.values()]))
            match = match_recorded_frame(Path(item["series"]), item["after_ms"], refs, base, finished=True)
            if match:
                report["matches"][name] = dict(reference=str(base), **match)
                del pending[name]
    compare(reference, False)
    for extra in sorted(reference.glob("phases-*")):
        if pending:
            compare(extra, True)
    if pending:
        wanted = []
        for name, item in pending.items():
            folder = Path(item["series"])
            digests = set()
            for line in (folder / "frames.jsonl").read_bytes().splitlines():
                row = json.loads(line)
                if row["arrival_tick_ms"] >= item["after_ms"]:
                    with Image.open(folder / row["file"]) as screen:
                        digests.add(sha256(screen.convert("RGB").tobytes()).hexdigest())
            assert digests
            wanted.append((int(name == "slot-1-written"), digests))
        key = sha256(json.dumps([(i, sorted(frames)) for i, frames in wanted]).encode()).hexdigest()
        extra = reference / ("phases-" + key)
        ensure_tavern_recording(driver, install, saved_round, native, extra, "saved-slot-phases",
                                prepared=save, wanted_slots=wanted)
        compare(extra, True)
    assert not pending, (list(pending), reference)
    report["timestamp_reference"] = str(reference)
