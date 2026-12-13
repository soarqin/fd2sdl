"""从原版第 13 回合存档打出最后一击，核对胜利对白、换盘和下一关的战场存档。"""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
from struct import unpack_from
import subprocess
import sys
import tempfile
import time

from PIL import Image

from fdps_window_support import capture_series, check_music_source, reference_entries, skip_opening
from fdps_record_dialogue_pages import captured_frames
from fdps_reference_opening_window import actor_field_is_initialized
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def saf_sample_frames(data):
    count, table = unpack_from("<HI", data, 12)
    for frame in range(count):
        pos = unpack_from("<I", data, table + frame * 4)[0]
        sample = unpack_from("<h", data, pos)[0]
        if sample >= 0:
            yield frame, sample


def attack_effects(install, fixture, output, actor_slot, *, counter_slot=None, collapses=1):
    # sub_18D60 以单位图标选 ACT，sub_14140 @0x142bd 逐帧提交非负音效索引。
    units = decode_save(fixture)
    archive = dict(iter_resources(install / "FIGACT.VFS", ".SAF"))
    expected = []
    for slot in (actor_slot,) if counter_slot is None else (actor_slot, counter_slot):
        icon = units[0x12a3 + slot * 80 + 7]
        name = f"FIGACT.VFS/ACT{icon:03}.SAF"
        expected.extend((name, sample) for _, sample in saf_sample_frames(archive[name]))
    actual = re.findall(r"FDPS field attack source (\S+) sample (\d+)", output)
    assert [(path, int(sample)) for path, sample in actual] == expected, (actual, expected)
    retreat = re.findall(r"FDPS field SFX (\S+) frame=(\d+)", output)
    assert retreat == [("MISC.VFS/BASEANI.VFS/EXPLO.SAF", "2")] * collapses
    return {"attack": actual, "retreat": retreat}


def compare_save(actual, original, fixture, install, report):
    # sub_39BD0 @0x39c45 仅分配条目长度，sub_14EA0 @0x15152 写出固定的 0x8a3 字节。
    stage = original[0x30c5]
    assert actual[0x30c5] == stage
    stage_map = dict(iter_resources(install / "FIELD.VFS", ".DAT"))[f"FIELD.VFS/MAP{stage:02d}.DAT"]
    size = len(stage_map)
    assert size == {2: 0x8a3, 3: 0x3dd, 4: 0x3dd, 5: 0x3c3, 6: 0x105, 7: 0x42b, 8: 0x3a9, 9: 0x563,
                    10: 0x57d, 11: 0xd1, 12: 0x445, 13: 0x445, 14: 0x515, 15: 0x30d, 16: 0x38f,
                    17: 0x71d, 18: 0x76b, 19: 0x619, 20: 0x79f, 21: 0x619, 22: 0x8a3, 23: 0x8a3,
                    24: 0x681, 25: 0x8a3, 26: 0x619, 28: 0x8a3, 29: 0x139}[stage]
    assert actual[:size] == original[:size] == stage_map
    assert actual[size:0x8a3] == bytes(0x8a3 - size)
    if stage == 18:
        attributes = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))["FIELD2.VFS/ATTR180.DAT"]
        assert original[0x770:0x8a3] == attributes[:0x8a3 - 0x770]
    elif stage == 7:
        attributes = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))["FIELD2.VFS/ATTR071.DAT"]
        assert len(attributes) == 785 and original[0x430:0x430 + len(attributes)] == attributes
    adjacent = [i for i in range(size, 0x8a3) if original[i] != actual[i]]
    # sub_232B0 和 sub_23BC0 新建的记录中含有未初始化的分配器字节。沿用存档的区域逐字节比较。
    assert actual[0x312b:0x59a3] == fixture[0x312b:0x59a3]
    # sub_22BE0 只把名册前几项复制到部署槽。其余活动单位由 MAP 模板新建，角色号可以与名册重复。
    carried_roster = fixture[0x30cc]
    carried_actors = min(carried_roster, stage_map[1])
    differences, unchecked = [], []
    for i, (a, b) in enumerate(zip(actual[0x8a3:-4], original[0x8a3:-4], strict=True), 0x8a3):
        if a == b:
            continue
        if 0x08a3 <= i < 0x08a3 + 80 * actual[0x30cc] or 0x12a3 <= i < 0x12a3 + 80 * actual[0x30c4]:
            base = 0x08a3 if i < 0x12a3 else 0x12a3
            unit, offset = divmod(i - base, 80)
            record = original[base + unit * 80:base + (unit + 1) * 80]
            new_record = unit >= (carried_roster if base == 0x08a3 else carried_actors)
            if new_record and not actor_field_is_initialized(record, offset):
                unchecked.append(i)
                continue
        differences.append({"offset": i, "original": b, "sdl": a})
    report["save_comparison"] = {"size": len(actual), "map_resource_bytes": size, "different_adjacent_heap_offsets": adjacent,
                                 "different_uninitialized_offsets": unchecked, "differences": differences}
    assert not differences, differences[:8]


def compare_frames(folder, frames, spans, phases, recording, report):
    for name, intervals in spans.items():
        for row in frames:
            if not any(first <= row["arrival_tick_ms"] < end for first, end in intervals):
                continue
            with Image.open(folder / row["file"]) as candidate:
                assert candidate.size == (640, 400)
                pixels = candidate.convert("RGB").tobytes()
            digest = sha256(pixels).hexdigest()
            if digest in phases[name]:
                native_path = phases[name][digest]
                with Image.open(recording / native_path) as image:
                    assert image.size == (640, 400) and image.convert("RGB").tobytes() == pixels
                report["matches"][name] = {"series": folder.name, "candidate": row["file"], "original": native_path,
                                           "rgb_sha256": digest}
                break
        else:
            report["missing"].append(name)


def run(app, driver, artifacts, install, cd1, cd2, fixture, recording, resume_test):
    inputs_root = (install, cd1, cd2, recording, fixture.parent, (ROOT / "original_game").resolve())
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts").resolve())
    assert not any(artifacts.is_relative_to(path) for path in inputs_root)
    native = json.loads((recording / "report.json").read_bytes())
    assert native["case"] == "stage17-handoff" and native["passed"] and native["swap"]["posted"]
    script = native["victory_script"]
    pages = {"WIN17.DAT": 19, "WIN17-1.DAT": 26}[script]
    assert [entry["page"] for entry in native["responses"]] == list(range(1, pages + 1))
    assert native["fixture"]["sha256"] == fact(fixture)["sha256"]
    reference_save = recording / "stage18.SAV"
    assert native["saved"]["sha256"] == fact(reference_save)["sha256"]
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in native["captures"].values())
    phases = native["states"]
    assert set(phases) == {"actor", "movement", "attack-menu", "target", *(f"page-{i}" for i in range(1, pages + 1)),
                           "village", *(f"chapter-{i}" for i in range(1, 7)), "prompt", "ack", "retry", "retry-ack",
                           "closed", "field", "field-left"}
    source_files = [recording / "report.json", recording / "dosbox.conf", recording / "dosbox.log", reference_save]
    source_files.extend(recording / p for group in phases.values() for p in group.values())
    inputs = reference_entries(recording, source_files)
    phase_root = recording.parent
    phases = {label: {digest: (Path(recording.name) / name).as_posix() for digest, name in group.items()}
              for label, group in phases.items()}
    route = "special" if pages == 26 else "ordinary"
    emulator_config = (recording / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0]

    def media_sources(receipt, identities):
        return {Path(p["path"]).name.upper(): p["sha256"] for p in receipt["sources"]
                if Path(p["path"]).name.upper() in identities}

    for previous, case in ((phase_root / f"stage17-victory-{route}", "stage17-victory-dialogue"),
                           (phase_root / f"stage17-handoff-{route}", "stage17-handoff")):
        if previous == recording or not (previous / "SHA256SUMS").is_file():
            continue
        prior = json.loads((previous / "report.json").read_bytes())
        assert prior["passed"] and prior["case"] == case and prior["victory_script"] == script
        assert (previous / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] == emulator_config
        assert prior["fixture"]["sha256"] == native["fixture"]["sha256"]
        assert prior["attack"] == native["attack"] and [p["page"] for p in prior["responses"]] == list(range(1, pages + 1))
        assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in prior["captures"].values())
        identities = {"FDPS.EXE", "FDPS1.BIN", "DOSBOX-X.EXE"}
        if case == "stage17-handoff":
            identities.add("FDPS2.BIN")
            assert prior["swap"]["posted"] and prior["tracks"] == native["tracks"]
        else:
            assert prior["saved"]["sha256"] == prior["fixture"]["sha256"]
        sources = media_sources(prior, identities)
        assert sources.keys() == identities and sources == media_sources(native, identities)
        inputs += reference_entries(previous, [previous / "report.json", previous / "dosbox.conf",
                                    *(previous / p for group in prior["states"].values() for p in group.values())])
        for label, group in prior["states"].items():
            phases[label].update({digest: (Path(previous.name) / p).as_posix() for digest, p in group.items()})
    # sub_30CC0 的同一循环在第一次和每次错盘后显示同一提示，背景保留当时的小像姿态。
    for initial_label, repeated_label in (("prompt", "retry"), ("ack", "retry-ack")):
        phases[initial_label] = phases[repeated_label] = phases[initial_label] | phases[repeated_label]
    expected_tracks = [(disc, n) for disc, tracks in enumerate(native["tracks"], 1) for n in tracks]
    assert expected_tracks == [(1, 2), (1, 10), (1, 4), (1, 3), (1, 4), (2, 7)]
    inputs.append((fixture, fact(fixture)))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / name, row) for name, row in identity["installation"].items()
               if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    assert any(Path(src["path"]).name.upper() == "FDPS.EXE" and src["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
               for src in native["sources"])
    inputs += [(disc / "PACK.VFS", identity["disc"][str(n)]["pack"]) for n, disc in enumerate((cd1, cd2), 1)]
    inputs += [(p, fact(p)) for p in (app, driver, resume_test, cd1 / "FD1.VID", cd1 / "FD1.AUD", cd2 / "audio/track07.ogg",
                                      *(cd1 / f"audio/track{n:02}.ogg" for n in (2, 3, 4, 10)))]
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="stage17-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    initial = fixture.read_bytes()
    save, cfg, log = (work / name for name in ("FDE.SAV", "game.cfg", "game.log"))
    save.write_bytes(initial)
    inserted = work / "cd2"
    (inserted / "audio").mkdir(parents=True)
    pack, track = inserted / "PACK.VFS", inserted / "audio/track07.ogg"
    cfg.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={inserted.as_posix()}\n",
                   encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy", SDL_LOGGING="app=debug,audio=debug")
    report = {"passed": False, "script": script, "processes": [], "keys": [], "captures": {}, "matches": {}, "missing": [],
              "sources": [{"path": str(path), "sha256": entry["sha256"]} for path, entry in inputs]}
    try:
        shutil.copyfile(cd1 / "PACK.VFS", pack)
        shutil.copyfile(cd2 / "audio/track07.ogg", track)
        with running([str(app), "--config", str(cfg), "--insert-disc", "1"], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def wait(marker, offset=0, timeout=18):
                deadline = time.monotonic() + timeout
                with log.open("rb") as stream:
                    while process.poll() is None and time.monotonic() < deadline:
                        stream.seek(offset)
                        if marker.encode() in stream.read():
                            return
                        time.sleep(.025)
                raise AssertionError((marker, log))

            def press(key, marker, timeout=18):
                pos = log.stat().st_size
                controls.key(key, fast=True)
                wait(marker, pos, timeout)
                return controls.trace[-1]["delivery"]["down_tick_ms"]

            skip_opening(controls, log)
            wait("FDPS CD source CD1/02 ")
            for key in ("DOWN", "DOWN"):
                controls.key(key, fast=True)
            press("ENTER", "FDPS first field ready")
            for x in range(25, 10, -1):
                press("LEFT", f"FDPS field cursor ({x},6)")
            for y in range(7, 10):
                press("DOWN", f"FDPS field cursor (11,{y})")

            def series(name):
                return capture_series(controls, name, report["captures"].setdefault(name, {}), size=(640, 400),
                                      interval_ms=1 if name in ("notice", "swap") else 30,
                                      max_ms=120000, frame_limit=3500)

            spans = report["intervals"] = {"battle": {}, "chapter": {}, "notice": {}, "swap": {}}
            active_interval = None

            def checkpoint(name, key, response, timeout=18, hold=1.4):
                nonlocal active_interval
                start = press(key, response, timeout)
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(report["captures"][batch]["ready"]["hwnd"], 16)
                time.sleep(hold)
                if active_interval is not None:
                    active_interval.append(start)
                active_interval = [start]
                spans[batch].setdefault(name, []).append(active_interval)

            batch = "battle"
            with series(batch):
                checkpoint("actor", "DOWN", "FDPS field cursor (11,10)", hold=3)
                checkpoint("movement", "ENTER", "FDPS field movement ready at (11,10)", hold=3)
                checkpoint("attack-menu", "ENTER", "FDPS field unit menu ready choice=0", hold=3)
                checkpoint("target", "ENTER", "FDPS field target ready at (8,6)", hold=3)
                for i in range(4):
                    checkpoint("attack-menu", "ESC", "FDPS field unit menu ready choice=0", hold=1.2 + .17 * i)
                    checkpoint("target", "ENTER", "FDPS field target ready at (8,6)", hold=1.75 + .14 * i)
                checkpoint("page-1", "ENTER", "FDPS opening dialogue", 50)
                wait(f"FDPS field victory ICONANI.VFS/{script} ")
                for i in range(2, pages + 1):
                    checkpoint(f"page-{i}", "ENTER", "FDPS opening dialogue")
                assert len(re.findall(rb"FDPS opening dialogue ", log.read_bytes())) == pages
            active_interval.append(report["captures"]["battle"]["frames"][-1]["arrival_tick_ms"] + 1)
            active_interval = None
            batch = "chapter"
            with series(batch):
                checkpoint("village", "ENTER", "FDPS village VILLAGE.CEL selection=0", 30, hold=3)
                assert save.read_bytes() == initial
                for i in range(1, 7):
                    checkpoint(f"chapter-{i}", "ENTER", "FDPS opening dialogue", 40)
                wait("FDPS chapter entry ICONANI.VFS/ICON18.DAT")
                assert len(re.findall(rb"FDPS opening dialogue ", log.read_bytes())) == pages + 6
            active_interval.append(report["captures"][batch]["frames"][-1]["arrival_tick_ms"] + 1)

            def displayed_panel(label, folder, index, after):
                # 只用两行文字定位提示出现的时刻。通过条件仍是该时段的整个窗口与原版逐像素一致。
                box = (272, 258, 612, 336)
                with Image.open(phase_root / next(iter(phases[label].values()))) as frame:
                    expected = frame.convert("RGB").crop(box).tobytes()
                for row, full, _ in captured_frames(folder, index, after, time.monotonic() + 12):
                    if full.crop(box).tobytes() == expected:
                        return row["arrival_tick_ms"]
                raise AssertionError((label, "panel never appeared", folder))

            with series("notice") as folder, (folder / "frames.jsonl").open("rb") as index:
                after = press("ENTER", "FDPS disc prompt waits for CD2", 45)
                prompt = displayed_panel("prompt", folder, index, after)
            spans["notice"]["prompt"] = [[prompt, report["captures"]["notice"]["frames"][-1]["arrival_tick_ms"] + 1]]
            with series("swap") as folder, (folder / "frames.jsonl").open("rb") as index:
                ack = press("ESC", "FDPS disc prompt rejected CD2", 30)
                wait("FDPS disc prompt waits for CD2", log.read_bytes().rindex(b"FDPS disc prompt rejected CD2"))
                ack = displayed_panel("ack", folder, index, ack)
                retry = displayed_panel("retry", folder, index, ack + 1)
                assert save.read_bytes() == initial and b"FDPS CD source CD2/" not in log.read_bytes()
                shutil.copyfile(cd2 / "PACK.VFS", pack)
                accepted = press("ENTER", "FDPS first field ready", 40)
                confirmed = displayed_panel("retry-ack", folder, index, accepted)
                report["field_music"] = check_music_source(log, "stage 18", 2, 7, track)
                time.sleep(3)
                moved = press("LEFT", "FDPS field cursor (10,6)")
                time.sleep(3)
            end = report["captures"]["swap"]["frames"][-1]["arrival_tick_ms"] + 1
            spans["swap"].update({"ack": [[ack, retry]], "retry": [[retry, accepted]], "retry-ack": [[confirmed, moved]],
                                  "field": [[accepted, moved]], "field-left": [[moved, end]]})
            for key, response in (("ENTER", "FDPS field system menu ready"), ("ENTER", "FDPS field save menu ready"),
                                  ("LEFT", "FDPS field menu choice=1"), ("ENTER", "FDPS field question fragment=499"),
                                  ("ENTER", "FDPS field active save written")):
                press(key, response)
            actual, expected = decode_save(save), decode_save(reference_save)
            assert actual[0x30c3:0x30d5] == expected[0x30c3:0x30d5]
            assert (219 in [actual[i + 1] for i in range(0x12ad, 0x12bd, 2) if not actual[i] & 0x80]) == (pages == 26)
            report["saved"] = fact(save)
        for batch, marks in spans.items():
            compare_frames(work / (batch + "-series"), report["captures"][batch]["frames"], marks, phases, phase_root, report)
        compare_save(actual, expected, decode_save(fixture), install, report)
        restored = work / "roundtrip.sav"
        subprocess.run([resume_test, "--copy-active", install, cd1, cd2, reference_save, reference_save, restored], check=True, timeout=30)
        assert restored.read_bytes() == reference_save.read_bytes()
        report["roundtrip"] = fact(restored)
        restored.unlink()
        output = log.read_text(encoding="utf-8")
        report["effects"] = attack_effects(install, fixture, output, native["attack"]["unit"])
        played = re.findall(r"FDPS CD source CD([12])/(\d+) ([^\r\n]+)", output)
        assert [(int(d), int(n)) for d, n, _ in played] == expected_tracks
        for d, n, path in played:
            assert Path(path).samefile((cd1 if d == "1" else inserted) / f"audio/track{n}.ogg")
        report["tracks"] = expected_tracks
        verify(inputs)
        print(f"{script}: {pages} victory pages, 6 chapter pages, CD2/07, stage-18 save; "
              f"{len(report['matches'])}/{sum(map(len, spans.values()))} exact 640x400 checkpoints", flush=True)
        assert not report["missing"], report["missing"]
        report["passed"] = True
        keep = {work / row["series"] / row["candidate"] for row in report["matches"].values()}
        for batch in spans:
            folder = work / (batch + "-series")
            for path in folder.glob("frame*.png"):
                assert path.resolve(strict=True).parent == folder
                if path not in keep:
                    path.unlink()
    finally:
        for copy in (pack, track):
            assert copy.resolve().is_relative_to(work)
            copy.unlink(missing_ok=True)
        track.parent.rmdir()
        inserted.rmdir()
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
