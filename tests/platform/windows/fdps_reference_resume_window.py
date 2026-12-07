"""Check bidirectional snapshot exchange and track selection using local reference media."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from fdps_intro_window import expect_desktop, skip_opening
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fdps.check_le import read_model, relocate
from run_original_comparison import Capture, driver_call, running

from original_resources import ASSET_SUFFIXES, verify


def check_music_source(log, name, expected_disc, expected_track, expected_path):
    events = re.findall(r"FDPS CD (stopped|source CD[12]/[0-9]{2} [^\r\n]+)", log.read_text(encoding="utf-8"))
    assert events and events[-1] != "stopped", (name, "no active CD playback", events)
    playing = re.fullmatch(r"source CD([12])/([0-9]{2}) (.+)", events[-1])
    assert playing
    disc, track, path = playing.groups()
    assert (int(disc), int(track)) == (expected_disc, expected_track), (name, events)
    actual_path = Path(path).resolve(strict=True)
    assert actual_path == expected_path.resolve(strict=True), (name, path, expected_path)
    return {"name": name, "disc": int(disc), "physical_track": int(track), "path": str(actual_path)}


def expect_title(driver, process, target, log, track, timeout):
    deadline = time.monotonic() + timeout
    while True:
        try:
            source = check_music_source(log, target.stem, *track)
            driver_call(driver, "capture", process, (target, 640, 400))
            return source
        except (AssertionError, FileNotFoundError):
            if process.poll() is not None or time.monotonic() >= deadline:
                raise
        except RuntimeError as error:
            if not any(transient in str(error) for transient in ("no visible window", "geometry changed",
                       "window closed during capture", "window client geometry does not match",
                       "blank or nearly uniform")) or time.monotonic() >= deadline:
                raise
        time.sleep(.15)


def snapshot_labels(plain, disc, cursor):
    turn, count, stage = plain[0x30C3:0x30C6]
    return ((44, 148, f"关卡 {stage}"), (184, 148, f"回合 {turn}"), (324, 148, f"单位 {count}"),
            (694, 148, f"CD{disc}"), (44, 190, f"光标 ({cursor[0]}, {cursor[1]})"))


def run(app, driver, artifacts, install, cd1, cd2, cd1_save, cd2_save):
    protected = (install, cd1, cd2, cd1_save.parent, cd2_save.parent, (ROOT / "original_game").resolve())
    if any(artifacts.is_relative_to(path) for path in protected):
        raise ValueError("Choose an output directory outside the reference media and saves")
    reference = json.loads((ROOT / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    resources = [(install / name, entry) for name, entry in reference["installation"].items()
                 if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    resources += [(disc / "PACK.VFS", reference["disc"][str(number)]["pack"])
                  for number, disc in enumerate((cd1, cd2), 1)]
    saves = [(path, fact(path)) for path in (cd1_save, cd2_save)]
    verify(resources + saves)
    samples = [path.read_bytes() for path, _ in saves]
    snapshots = [decode_save(path) for path, _ in saves]
    _, objects, _, flat, fixups = read_model((install / "FDPS.EXE").read_bytes())
    image = relocate(flat, fixups, {obj.index: obj.relbase for obj in objects})
    tracks = {"menu": (1, 2, cd1 / "audio/track02.ogg")}
    for number, (disc, plain) in enumerate(zip((cd1, cd2), snapshots), 1):
        stage = plain[0x30C5]
        assert stage in (range(18) if number == 1 else range(18, 30)), (number, stage)
        track = image[0x304A0 + 2 * stage] + 1
        tracks[f"cd{number}"] = (number, track, disc / f"audio/track{track:02}.ogg")
    resources += [(path, fact(path)) for _, _, path in tracks.values()]

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-resume-", dir=artifacts))
    save = work / "working.sav"
    save.write_bytes(samples[0])
    config = work / "reference.cfg"
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\n"
                      f"cd2_dir={cd2.as_posix()}\n", encoding="utf-8")
    report = {"exe": fact(app), "driver": fact(driver), "config": fact(config), "preflight": [],
              "sources": [{"path": str(path), "size": entry["size"], "sha256": entry["sha256"]}
                          for path, entry in resources + saves],
              "processes": [], "checkpoints": [], "clicks": [], "keys": [], "written": {},
              "music_checks": [], "passed": False}
    env = {name: value for name, value in os.environ.items() if not name.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=debug", SDL_PREFERRED_LOCALES="zh_CN")
    command = [str(app), "--config", str(config)]
    font = setup_glyphs()
    log = work / "fdpssdl.log"

    def check_resume(path, plain, disc):
        turn, units, stage = plain[0x30C3:0x30C6]
        args = [*command, "--check-resume", str(path)]
        result = subprocess.run(args, cwd=work, env=env, capture_output=True, encoding="utf-8", timeout=15)
        report["preflight"].append({"command": args, "exit_code": result.returncode,
                                    "stdout": result.stdout, "stderr": result.stderr})
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == f"stage={stage} turn={turn} units={units} roster={plain[0x30CC]} disc=CD{disc}"

    try:
        for disc, ((path, _), plain) in enumerate(zip(saves, snapshots), 1):
            check_resume(path, plain, disc)

        with running(command, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def expect(name, *labels, timeout=6):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"],
                               *labels, timeout=timeout)

            def click(x, y):
                background_click(driver, process, report, x, y)

            def expect_music(name, track):
                report["music_checks"].append(check_music_source(log, name, *tracks[track]))

            def check_title(name, timeout=6):
                target = work / f"{name}.bmp"
                report["music_checks"].append(expect_title(driver, process, target, log, tracks["menu"], timeout))
                report["checkpoints"].append({"frame": fact(target), "size": [640, 400]})

            scene = ((37, 482, "存档"), (171, 482, "返回"))
            cursors = [tuple(plain[0x30C8:0x30CA]) for plain in snapshots]
            skip_opening(controls, log)
            check_title("title")
            controls.key("DOWN", fast=True)
            controls.key("DOWN", fast=True)
            controls.key("ENTER")
            expect("continue-cd1", *snapshot_labels(snapshots[0], 1, cursors[0]), *scene)
            expect_music("continue", "cd1")
            assert save.read_bytes() == samples[0]

            for source, target in ((0, 1), (1, 0)):
                prefix = f"cd{target + 1}"
                old_scene = snapshot_labels(snapshots[source], source + 1, cursors[source])
                plain = snapshots[target]
                turn, stage = plain[0x30C3], plain[0x30C5]
                pending = (44, 282, f"目标关卡 {stage}  回合 {turn}"), (44, 314, f"需要 CD{target + 1}")
                save.write_bytes(samples[target])
                click(74, 489)
                expect(f"{prefix}-read-menu", *old_scene, (37, 482, "读取"), (171, 482, "保存"))
                click(74, 489)
                expect(f"{prefix}-pending", *old_scene, *pending)
                click(207, 489)
                expect(f"{prefix}-canceled", *old_scene, (44, 350, "已取消读取"))
                expect_music(f"cancel {prefix}", f"cd{source + 1}")
                assert save.read_bytes() == samples[target]
                click(74, 489)
                expect(f"{prefix}-retried", *old_scene, *pending)
                click(74, 489)
                expect(f"{prefix}-restored", *snapshot_labels(plain, target + 1, cursors[target]), *scene)
                expect_music(f"restore {prefix}", prefix)
                assert save.read_bytes() == samples[target]

                x, y = cursors[target]
                controls.key("LEFT" if x else "RIGHT")
                cursors[target] = (x - 1 if x else x + 1, y)
                moved = snapshot_labels(plain, target + 1, cursors[target])
                expect(f"{prefix}-moved", *moved, *scene)
                click(74, 489)
                expect(f"{prefix}-write-menu", *moved, (171, 482, "保存"))
                click(207, 489)
                expect(f"{prefix}-saved", *moved, (44, 350, "已保存活动快照"))
                expected = plain[:0x30C8] + bytes(cursors[target]) + plain[0x30CA:-4]
                assert decode_save(save)[:-4] == expected, f"{prefix}: bytes outside the cursor changed"
                written = work / f"{prefix}-written.sav"
                written.write_bytes(save.read_bytes())
                report["written"][prefix] = fact(written)
                click(352, 489)
                expect(f"{prefix}-resumed", *moved, *scene)

            click(207, 489)
            expect("back-at-save-page", *moved, (305, 482, "返回"))
            click(352, 489)
            check_title("title-restored")
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        for number, plain in enumerate(snapshots, 1):
            check_resume(Path(report["written"][f"cd{number}"]["path"]), plain, number)
        verify(resources + saves)
        assert fact(config) == report["config"]
        report["passed"] = True
        print(f"{len(report['checkpoints'])} WGC checkpoints, {len(report['music_checks'])} verified CD playback sources, "
              f"two 22987-byte cursor-only save updates, {len(report['sources'])} verified reference inputs")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
