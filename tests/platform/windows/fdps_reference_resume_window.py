"""Exercise the field save menu and both disc changes with DOSBox-X saves and WGC evidence."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from PIL import Image

from fdps_window_support import capture_series, check_music_source, match_recorded_frame, skip_opening
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_defeat_window import reference_entries
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_g2_battle_oracle import crypt
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def run(app, driver, artifacts, install, cd1, cd2, attack, saved_round, menu_recording, stage14=None):
    protected = (install, cd1, cd2, attack, saved_round, menu_recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs = [(install / name, row) for name, row in identity["installation"].items()
              if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(n)]["pack"]) for n, disc in enumerate((cd1, cd2), 1)]
    cd1_save, cd2_save = attack / "fixture.sav", saved_round / "round3.SAV"
    title, question = attack / "title-wgc.png", saved_round / "save-confirm-1-wgc.png"
    inputs += reference_entries(attack, (cd1_save, title, attack / "report.json"))
    inputs += reference_entries(saved_round, (cd2_save, question, saved_round / "report.json",
                                                saved_round / "SAVE-WRITE-BUFFER.BIN"))
    menu_report = menu_recording / "report.json"
    verify(reference_entries(menu_recording, [menu_report]))
    menus = json.loads(menu_report.read_bytes())
    assert menus["case"] == "field-save-menu" and menus["passed"]
    assert menus["fixture"]["sha256"] == menus["saved"]["sha256"] == fact(cd2_save)["sha256"]
    groups = ("battle-menu", "system-menu", "save-question")
    menu_frames = [menu_recording / name for group in groups for name in menus["states"][group].values()]
    inputs += reference_entries(menu_recording, [menu_report, *menu_frames])
    if stage14:
        assert not artifacts.is_relative_to(stage14)
        receipt = json.loads((stage14 / "report.json").read_bytes())
        assert receipt["passed"] and receipt["case"] == "stage13-handoff"
        assert receipt["next_field"] == {"stage": 14, "turn": 1, "units": 53, "roster": 17, "cursor": [4, 21]}
        original14 = stage14 / "stage14.SAV"
        assert receipt["saved"]["sha256"] == fact(original14)["sha256"]
        states14 = {name: receipt["states"][name] for name in ("field", "field-right")}
        inputs += reference_entries(stage14, [original14, stage14 / "report.json",
                                              *(stage14 / p for group in states14.values() for p in group.values())])
    inputs += [(path, fact(path)) for path in (app, driver, cd1 / "FD1.VID", cd1 / "FD1.AUD",
               cd1 / "audio/track02.ogg", cd1 / "audio/track14.ogg", cd2 / "audio/track05.ogg")]
    verify(inputs)
    reference = json.loads((saved_round / "report.json").read_bytes())
    assert reference["continuous_save_complete"] and reference["isolated_write_verified"]
    checkpoint = next(item for item in reference["checkpoints"] if item.get("name") == "save-confirm")
    assert checkpoint["wgc"]["ok"] and checkpoint["wgc"]["bad_pixels"] == 0
    assert checkpoint["capture_sample"] == 1 and checkpoint["capture_size"] == list(SIZE)
    assert reference["saved"]["sha256"] == fact(cd2_save)["sha256"]
    assert cd2_save.read_bytes() == (saved_round / "SAVE-WRITE-BUFFER.BIN").read_bytes()
    initial = cd1_save.read_bytes()
    original_round = cd2_save.read_bytes()
    first_plain = decode_save(cd1_save)
    assert first_plain[0x30c3:0x30ca] == bytes((1, 23, 0, 8, 10, 16, 16))
    assert decode_save(cd2_save)[0x30c3:0x30ca] == bytes((3, 52, 27, 3, 12, 10, 18))
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="field-save-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    save.write_bytes(initial)
    env = {name: val for name, val in os.environ.items() if not name.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    command = [str(app), "--config", str(config)]
    report = {"passed": False, "processes": [], "keys": [], "steps": [], "audio": [], "saves": [],
              "inputs": [{"path": str(path), **row} for path, row in inputs], "config": fact(config)}

    def readback(stage, disc, expected):
        assert save.read_bytes() == expected
        checked = subprocess.run([*command, "--check-resume", str(save)], cwd=work, env=env,
                                 capture_output=True, text=True, timeout=15, check=True)
        assert checked.stdout.startswith(f"stage={stage} ") and checked.stdout.strip().endswith(f"disc=CD{disc}")
        report["saves"].append({"sha256": fact(save)["sha256"], "result": checked.stdout.strip()})

    try:
        with running(command, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def press(key, response, timeout=8):
                start = log.stat().st_size
                controls.key(key, fast=True)
                deadline = time.monotonic() + timeout
                with log.open("rb") as stream:
                    while process.poll() is None and time.monotonic() < deadline:
                        stream.seek(start)
                        if response.encode() in stream.read():
                            report["steps"].append({"key": key, "response": response})
                            return
                        time.sleep(.02)
                raise AssertionError((key, response, str(log)))

            def save_menu():
                press("ENTER", "FDPS field system menu ready")
                press("ENTER", "FDPS field save menu ready choice=0 disabled=0")

            def ask(direction, choice, fragment):
                press(direction, f"FDPS field menu choice={choice}")
                press("ENTER", f"FDPS field question fragment={fragment}")

            def cross_disc(target, source):
                save.write_bytes(source)
                save_menu()
                ask("RIGHT", 2, 517)
                press("ENTER", f"FDPS disc prompt waits for CD{target}")
                assert save.read_bytes() == source
                # sub_30CC0 rechecks Disk.No on any key, including Esc.
                press("ESC" if target == 1 else "ENTER", "FDPS first field ready", timeout=28)
                report["audio"].append(check_music_source(log, "battle reload", target, 14 if target == 1 else 5,
                                        (cd1 / "audio/track14.ogg") if target == 1 else (cd2 / "audio/track05.ogg")))
                assert save.read_bytes() == source

            skip_opening(controls, log)
            with Image.open(title) as source:
                title_image = source.convert("RGB")
            assert controls.wait(title_image, startup=True).tobytes() == title_image.tobytes()
            controls.key("DOWN", fast=True)
            controls.key("DOWN", fast=True)
            press("ENTER", "FDPS first field ready")
            press("RIGHT", "FDPS field cursor (17,16)")
            save_menu()
            press("ESC", "FDPS field system menu ready")
            press("ENTER", "FDPS field save menu ready")
            ask("LEFT", 1, 499)
            press("ESC", "FDPS first field ready")
            assert save.read_bytes() == initial
            save_menu()
            ask("RIGHT", 2, 517)
            press("ESC", "FDPS first field ready")
            # The old cursor is still at (17,16) after refusing to load.
            press("LEFT", "FDPS field cursor (16,16)")
            press("RIGHT", "FDPS field cursor (17,16)")
            save_menu()
            ask("LEFT", 1, 499)
            press("ENTER", "FDPS first field ready")
            moved = save.read_bytes()
            expected = bytearray(first_plain)
            expected[0x30c8] = 17
            expected[-4:] = sum(expected[:-4]).to_bytes(4, "little")
            readback(0, 1, crypt(expected))

            save.write_bytes(initial)
            save_menu()
            ask("RIGHT", 2, 517)
            press("ENTER", "FDPS first field ready")
            press("RIGHT", "FDPS field cursor (17,16)")
            readback(0, 1, initial)

            # Invalid input must preserve both the on-disk file and the live CD1 field.
            broken = initial[:-1] + bytes((initial[-1] ^ 1,))
            invalid_stage = bytearray(first_plain)
            invalid_stage[0x30c5] = 30
            invalid_stage[-4:] = sum(invalid_stage[:-4]).to_bytes(4, "little")
            for rejected, reason in ((broken, "checksum mismatch"), (crypt(invalid_stage), "Stage 30: original battlefield is unavailable")):
                save.write_bytes(rejected)
                save_menu()
                ask("RIGHT", 2, 517)
                start = log.stat().st_size
                press("ENTER", "FDPS field message fragment=520")
                assert reason.encode() in log.read_bytes()[start:] and save.read_bytes() == rejected
                press("ENTER", "FDPS first field ready")
            press("LEFT", "FDPS field cursor (16,16)")
            press("RIGHT", "FDPS field cursor (17,16)")

            if stage14:
                save.write_bytes(original14.read_bytes())
                save_menu()
                ask("RIGHT", 2, 517)
                press("ENTER", "FDPS first field ready")
                cap = report["stage14"] = {"matches": {}}
                with capture_series(controls, "stage14", cap, size=SIZE, max_ms=40000, frame_limit=1400) as directory:
                    for name, key, x in (("field", "LEFT", 3), ("field-right", "RIGHT", 4)):
                        press(key, f"FDPS field cursor ({x},21)")
                        delivery = controls.trace[-1]["delivery"]
                        assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                        cap["matches"][name] = match_recorded_frame(directory, delivery["down_tick_ms"], states14[name], stage14)
                assert save.read_bytes() == original14.read_bytes()
                keep = {m["candidate"] for m in cap["matches"].values()}
                for path in directory.glob("frame*.png"):
                    assert path.resolve(strict=True).parent == directory
                    if path.name not in keep:
                        path.unlink()

            cross_disc(2, original_round)
            record = report["menus"] = {"matches": {}}
            with capture_series(controls, "save-menu", record, size=SIZE, max_ms=40000, frame_limit=1500) as directory:
                for group, response in zip(groups, ("FDPS field system menu ready choice=0",
                        "FDPS field save menu ready choice=0 disabled=0", "FDPS field question fragment=499"), strict=True):
                    if group == "save-question":
                        press("LEFT", "FDPS field menu choice=1")
                    press("ENTER", response)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                    record["matches"][group] = match_recorded_frame(directory, delivery["down_tick_ms"],
                                                                    menus["states"][group], menu_recording)
            matched = {row["candidate"] for row in record["matches"].values()}
            for row in record["frames"]:
                frame = directory / row["file"]
                assert frame.resolve(strict=True).parent == directory
                if frame.name not in matched:
                    frame.unlink()
            press("ENTER", "FDPS first field ready")
            readback(27, 2, original_round)
            cross_disc(1, moved)
            press("LEFT", "FDPS field cursor (16,16)")
            press("RIGHT", "FDPS field cursor (17,16)")
            press("ENTER", "FDPS field system menu ready")
            ask("DOWN", 3, 493)
            press("ESC", "FDPS field system menu ready choice=3")
            assert save.read_bytes() == moved
            press("UP", "FDPS field menu choice=0")
            press("ENTER", "FDPS field save menu ready")
            ask("DOWN", 3, 496)
            press("ESC", "FDPS field save menu ready choice=0")
            ask("DOWN", 3, 496)
            controls.key("ENTER", fast=True)
            assert process.wait(timeout=6) == 0 and save.read_bytes() == moved
        verify(inputs)
        report["passed"] = True
        print("Field menu: CD1 -> CD2 -> CD1, save/load cancellation, corrupt-file protection, "
              "640x400 original save confirmation and 22987 matching output bytes.", flush=True)
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        if report["passed"]:
            save.unlink()
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve(strict=False) for arg in sys.argv[1:]))
