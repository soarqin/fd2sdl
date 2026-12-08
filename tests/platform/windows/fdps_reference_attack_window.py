"""Check a first-battle attack using original media and a local DOSBox-X recording."""
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from fdps_window_support import capture_series, expect_desktop, skip_opening
from launcher_windows_test import ROOT, setup_glyphs
from fd2_app_mix_capture import fact
from fd2_g2_battle_oracle import crypt
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


SIZE = (640, 400)


def pixels(path):
    with Image.open(path) as image:
        assert image.size == SIZE, (path, image.size)
        return image.convert("RGB").tobytes()


def run(app, driver, artifacts, install, cd1, recording, *, short=False):
    if any(artifacts.is_relative_to(path) for path in (install, cd1, recording, (ROOT / "original_game").resolve())):
        raise ValueError("Choose an output directory outside the reference resources and recording")
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    source = recording / "fixture.sav"
    original = json.loads((recording / "report.json").read_text(encoding="utf-8"))
    assert original["passed"] and original["case"] == "first-stage-physical-attack"
    assert original["variant"] == "lethal-stable"
    plain = decode_save(source)
    assert tuple(plain[0x30c3:0x30c6]) == (1, 23, 0)
    sources = [(install / name, entry) for name, entry in identity["installation"].items()
               if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    sources.append((cd1 / "PACK.VFS", identity["disc"]["1"]["pack"]))
    fixture = next(entry for entry in original["sources"] if Path(entry["path"]).name == source.name)
    sources.append((source, {"sha256": fixture["sha256"], "size": source.stat().st_size}))
    target_frames = [recording / "attack-target-wgc.bmp", *sorted((recording / "target-series").glob("frame*.png"))]
    attack_frames = sorted((recording / "fight-series").glob("frame*.png"))
    assert attack_frames
    sources += [(path, fact(path)) for path in (recording / "report.json", recording / "title-wgc.png",
                *target_frames, *attack_frames, cd1 / "FD1.VID", cd1 / "FD1.AUD",
                cd1 / "audio/track02.ogg", cd1 / "audio/track14.ogg")]
    verify(sources)
    initial = source.read_bytes()
    if short:
        # 仅将测试副本的战斗演出关闭，原版夹具及其他字段保持不变。
        shortened = bytearray(plain)
        assert shortened[0x30d1] == 1
        shortened[0x30d1] = 0
        shortened[-4:] = sum(shortened[:-4]).to_bytes(4, "little")
        initial = crypt(shortened)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-attack-", dir=artifacts))
    save = work / "FDE.SAV"
    save.write_bytes(initial)
    config = work / "reference.cfg"
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\n", encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy",
               SDL_LOGGING="audio=trace,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording), "sources": [{"path": str(path), "sha256": entry["sha256"],
                                                       "size": entry["size"]} for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "short": short, "passed": False}
    log = work / "run.log"

    def seen(text, count=1):
        deadline = time.monotonic() + 6
        while process.poll() is None and time.monotonic() < deadline:
            if log.read_text(encoding="utf-8").count(text) >= count:
                return
            time.sleep(.035)
        raise AssertionError(f"Expected game response: {text}")

    def compare_series(name, series, reference, minimum):
        expected = {}
        for path in reference:
            expected.setdefault(pixels(path), path.name)
        matches = {}
        for frame in sorted(series.glob("frame*.png")):
            native = expected.get(pixels(frame))
            if native:
                matches.setdefault(native, frame.name)
        report["series"][name]["exact_pairs"] = matches
        assert len(matches) >= minimum, (name, matches)

    def check_save_lock(controls):
        controls.key("RIGHT", fast=True)
        seen("FDPS field cursor (17,16)")
        controls.key("ENTER", fast=True)
        seen("FDPS field system menu ready")
        controls.key("ENTER", fast=True)
        expect_desktop(driver, process, work / "save-locked.bmp", setup_glyphs(), report["checkpoints"],
                       (44, 231, "单位已行动，暂无法保存"))
        controls.key("TAB")
        controls.key("ENTER")
        assert save.read_bytes() == initial

    try:
        with running([str(app)], work, env, log, driver, report["processes"], settings=config) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            started = time.monotonic()
            skip_opening(controls, log)
            seen("FDPS CD source CD1/02 ")
            with Image.open(recording / "title-wgc.png") as image:
                title = image.convert("RGB")
            assert controls.wait(title, startup=True, timeout=6).tobytes() == title.tobytes()
            report["startup_seconds"] = time.monotonic() - started
            assert [key["key"] for key in report["keys"]] == ["ESC", "ESC"]
            for key in ("DOWN", "DOWN", "ENTER"):
                controls.key(key, fast=True)
            seen("FDPS first field ready")
            seen("FDPS CD source CD1/14 ")
            controls.key("ENTER", fast=True)
            seen("FDPS field movement ready at (16,16)")
            controls.key("ENTER", fast=True)
            seen("FDPS field unit menu ready choice=0")
            report["series"]["target"] = target_record = {}
            with capture_series(controls, "target", target_record, size=SIZE) as series:
                controls.key("ENTER", fast=True)
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(target_record["ready"]["hwnd"], 16)
                seen("FDPS field target ready at (16,15)")
                time.sleep(1.4)
            compare_series("target", series, target_frames, 1)
            controls.key("ESC", fast=True)
            seen("FDPS field unit menu ready choice=0", 2)
            assert "FDPS field attack actor=" not in log.read_text(encoding="utf-8") and save.read_bytes() == initial
            controls.key("ENTER", fast=True)
            seen("FDPS field target ready at (16,15)", 2)

            report["series"]["attack"] = record = {}
            with capture_series(controls, "attack", record, size=SIZE) as series:
                controls.key("ENTER", fast=True)
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                seen("FDPS field encounter finished")
                if short:
                    seen("FDPS field attack committed")
            # 原版连续采集中同时含入场前的战场，独立核对战斗场景的整帧像素。
            arena_frames = []
            for path in attack_frames:
                with Image.open(path) as image:
                    if image.convert("RGB").getpixel((0, 124)) != (0, 0, 0):
                        arena_frames.append(path)
            if short:
                compare_series("attack", series, arena_frames, 0)
                trace = log.read_text(encoding="utf-8")
                assert arena_frames and not record["exact_pairs"] and len(record["frames"]) > 1
                assert "FDPS duel " not in trace and "FDPS field collapse: 1 units" in trace
                lead, enemy = original["exchange"]
                assert f"FDPS field attack actor=0 target=3 HP={lead[1]}/{enemy[1]}->{lead[2]}/{enemy[2]}" in trace
                check_save_lock(controls)
                report["passed"] = True
                return
            compare_series("attack", series, arena_frames, 2)
            trace = log.read_text(encoding="utf-8")
            menu_frames = re.findall(r"FDPS field (unit menu accepted|unit menu restored|target ready at \(16,15\))",
                                     trace)
            # sub_16200 先提交收到按键后的菜单，sub_15D00 收框后提交一次战场，再进入选敌。
            assert menu_frames == ["unit menu accepted", "unit menu restored", "target ready at (16,15)"] * 2, menu_frames
            copies = [(phase, int(radius), int(start), int(copied)) for phase, radius, start, copied in re.findall(
                r"FDPS field unit menu copy phase=(confirm|close) radius=(\d+) start_us=(\d+) copied_us=(\d+)", trace)]
            assert [(phase, radius) for phase, radius, _, _ in copies] == (
                [("confirm", 24), *(("close", radius) for radius in (23, 19, 15, 11, 7, 3))] * 2
            ), copies
            gaps = [start - copies[index - 1][3] for index, (phase, _, start, _) in enumerate(copies) if phase == "close"]
            # command-poll-clock：确认帧写完后约 433 µs 开始收框，此后约 27 µs 开始下一帧。
            assert gaps == ([433] + [27] * 5) * 2, gaps
            record["menu_close_gaps_us"] = gaps
            restores = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field unit menu restore raster start_ns=(\d+) previous_copy_ns=(\d+) copied_ns=(\d+)", trace)]
            assert len(restores) == 2, restores
            assert all(0 < previous and start == previous + 15_000 and copied > start
                       for start, previous, copied in restores), restores
            record["menu_restore_ns"] = restores
            confirmed = re.search(r"FDPS field target confirmed clock=(\d+) palette=\d+ tick=(\d+) ready=(\d+)", trace)
            assert confirmed and int(confirmed[2]) >= int(confirmed[3]), confirmed
            record["confirmed"] = dict(game_tick=int(confirmed[1]), accepted_ms=int(confirmed[2]), ready_ms=int(confirmed[3]))
            copied, = re.finditer(r"FDPS field target confirmation frame copy_ns=(\d+) ready_ns=(\d+)", trace)
            preparation = re.search(r"FDPS duel preparation icons=\d+/\d+ counter=\d+ start_us=(\d+)", trace)
            assert preparation and confirmed.start() < copied.start() < preparation.start()
            copy_ns, ready_ns = map(int, copied.groups())
            # sub_2B4F0 @0x2b9db 在普攻确认后仍提交一次战场，等时钟返回才开始攻防。
            assert copy_ns <= ready_ns <= int(preparation[1]) * 1000 + 999, (copied[0], preparation[0])
            record["confirmation_frame"] = {"copy_ns": copy_ns, "ready_ns": ready_ns, "duel_start_us": int(preparation[1])}
            transitions = re.findall(r"FDPS duel (palette|entry|clear) presented tick=(\d+) until=(\d+)"
                                     r" game_tick=(\d+) scheduled=(\d+)", trace)
            assert [row[0] for row in transitions] == ["palette", *(["entry"] * 9), "clear"], transitions
            times = [(int(start), int(end)) for _, start, end, _, _ in transitions]
            assert times[0][1] == int(transitions[0][4]) <= times[0][0], transitions
            assert times[-1][0] < times[-1][1], transitions
            assert all(end <= next_start for (_, end), (next_start, _) in zip(times, times[1:])), transitions
            focus_copies = re.findall(r"^FDPS field target focus step=1/1 cursor=\(384,360\)"
                                      r" copy_ns=(\d+) ready_ns=(\d+)$", trace, re.MULTILINE)
            sampled = re.findall(r"^FDPS field target ready at \(16,15\).* time_ns=(\d+).* clock_ns=(\d+)$",
                                 trace, re.MULTILINE)
            assert len(focus_copies) == len(sampled) == 2, (focus_copies, sampled)
            focus_timing = [tuple(map(int, copy + ready)) for copy, ready in zip(focus_copies, sampled, strict=True)]
            assert all(0 < copy <= ready <= input_ready for copy, ready, input_ready, _ in focus_timing), focus_timing
            target_record["focus_timing_ns"] = [dict(copy=copy, ready=ready, input_ready=input_ready)
                                                for copy, ready, input_ready, _ in focus_timing]
            rng_boundary_ns = focus_timing[-1][3]
            field_tick_ns = 40_000_603
            copies = [tuple(map(int, row)) for row in re.findall(
                r"FDPS duel entry copy frame=(\d+) work_us=(\d+) retrace_us=(\d+) copied_us=(\d+)"
                r" copied_ns=(\d+)", trace)]
            assert [row[0] for row in copies] == list(range(9)), copies
            # 每张入场画面完成回扫复制。游戏时钟未变时，等到下一次时钟递增。
            previous_tick = None
            for copy, transition in zip(copies, transitions[1:-1]):
                _, composed, retrace, copied, copied_ns = copy
                presented, deadline, _, scheduled = map(int, transition[1:])
                copied_ms = copied_ns // 1_000_000
                assert composed > 0 and copied - retrace == 1400, copy
                assert copied == copied_ns // 1000, copy
                assert scheduled <= copied_ms <= presented, (copy, transition)
                tick = (copied_ns - rng_boundary_ns) // field_tick_ns
                wait = tick == previous_tick
                next_boundary_ns = rng_boundary_ns + (tick + 1) * field_tick_ns
                expected_ns = next_boundary_ns if wait else copied_ns
                expected_ms = (expected_ns + 999_999) // 1_000_000 if wait else copied_ms
                assert deadline == expected_ms, (copy, transition, expected_ms)
                previous_tick = tick + wait
            entry = re.search(r"FDPS field attack entry RNG=0x[0-9a-f]+ tick=(\d+)"
                              r" game_tick=(\d+) draw_ns=(\d+)", trace)
            returned = re.search(r"FDPS field encounter finished tick=(\d+)", trace)
            assert entry and returned, transitions
            polled_ms, game_tick, draw_ns = map(int, entry.groups())
            assert draw_ns == expected_ns, (entry[0], copies[-1], expected_ns)
            confirm_offset = (int(confirmed[2]) * 1_000_000 - rng_boundary_ns) // field_tick_ns
            strike_offset = (draw_ns - rng_boundary_ns) // field_tick_ns
            assert game_tick == int(confirmed[1]) + strike_offset - confirm_offset, (entry[0], confirmed[0])
            sample = trace.index("FDPS field attack source FIGACT.VFS/ACT000.SAF sample 0")
            stopped = trace.index("FDPS duel physical samples stopped", sample)
            assert stopped < trace.index("FDPS duel clear presented", sample) < returned.start(), trace
            assert times[-2][1] <= polled_ms < times[-1][0], transitions
            assert times[-1][1] <= int(returned[1]), transitions
            record["transitions"] = [{"name": name, "presented_ms": int(start), "deadline_ms": int(end),
                                       "game_tick": int(tick), "scheduled_ms": int(scheduled)}
                                     for name, start, end, tick, scheduled in transitions]
            record["entry_copies"] = [dict(frame=frame, composed_us=composed, retrace_us=retrace,
                                          copied_us=copied, copied_ns=copied_ns)
                                      for frame, composed, retrace, copied, copied_ns in copies]
            record["strike_start"] = dict(polled_ms=polled_ms, game_tick=game_tick, draw_ns=draw_ns)
            match = re.search(r"FDPS field attack actor=0 target=3 HP=(\d+)/(\d+)->(\d+)/(\d+)",
                              trace)
            lead, enemy = original["exchange"]
            assert match and tuple(map(int, match.groups())) == (lead[1], enemy[1], lead[2], enemy[2])
            assert save.read_bytes() == initial

            seen("FDPS field attack committed")
            check_save_lock(controls)
        report["passed"] = True
    except BaseException:
        report["passed"] = False
        raise
    finally:
        try:
            verify(sources)
        except (OSError, ValueError):
            report["passed"] = False
            raise
        finally:
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(work)
    print(f"Original-resource WGC: {len(report['series']['target']['exact_pairs'])} exact target frames, "
          f"{len(report['series']['attack']['exact_pairs'])} exact arena frames; attack and save lock matched; "
          f"startup skipped in {report['startup_seconds']:.2f} s")


if __name__ == "__main__":
    owned_job_required()
    args = sys.argv[1:]
    short = bool(args and args[-1] == "--short")
    if short:
        args.pop()
    run(*(Path(arg).resolve() for arg in args), short=short)
