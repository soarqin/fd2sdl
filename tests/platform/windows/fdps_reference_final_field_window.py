"""Compare the final battlefield using the existing CD2 save and owned windows."""
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image, ImageChops

from fdps_intro_window import check_fmv_audio_source, skip_opening
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_cd2_field_window import SIZE, indexed_pixels
from fdps_reference_resume_window import check_music_source
from fdps_snapshot_window import capture_series
from launcher_windows_test import ROOT
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def run(app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt = recording / "report.json"
    original = json.loads(receipt.read_text(encoding="utf-8"))
    assert original["passed"] and original["case"] == "stage29-native-last-strike" and original["cd_track"] == [2, 14]
    assert original["last_strike"]["hp"] == [1, 0] and original["victory"]["script"] == "WIN29.DAT"
    fixture = (recording / "dos/FDE.SAV").resolve(strict=True)
    assert not artifacts.is_relative_to(fixture.parent)
    plain = decode_save(fixture)
    assert tuple(plain[0x30c3:0x30c6]) == (10, 19, 29) and tuple(plain[0x30c8:0x30ca]) == (9, 3)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    checks = [(install / name, entry) for name, entry in identity["installation"].items()
              if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    checks += [(path / "PACK.VFS", identity["disc"][str(disc)]["pack"])
               for disc, path in enumerate((cd1, cd2), 1)]
    track = cd2 / "audio/track14.ogg"
    menu_track = cd2 / "audio/track02.ogg"
    checks += [(path, fact(path)) for path in (receipt, track, menu_track, app, driver, cd2 / "FD1.VID", cd2 / "FD1.AUD")]
    checks.append((fixture, {"size": fixture.stat().st_size, "sha256": original["fixture"]["sha256"]}))
    reference = {}
    names = ("stage29-loaded", "stage29-scrolled", "stage29-returned")
    for name in names:
        files = sorted(recording.glob(f"{name}-*.vga"))
        assert len(files) == 60, (name, len(files))
        row = next(item for item in original["checkpoints"] if item.get("name") == name)
        assert row["capture_size"] == list(SIZE) and row["indexed"] in {path.name for path in files}
        bitmap = recording / f"{name}-raw.bmp"
        with Image.open(bitmap) as image:
            assert image.size == SIZE and image.convert("RGB").tobytes() == indexed_pixels(recording / row["indexed"])
        checks += [(path, fact(path)) for path in (bitmap, *files)]
        reference[name] = {indexed_pixels(path): path.name for path in files}
    verify(checks)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-final-field-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    save = work / "FDE.SAV"
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config = work / "reference.cfg"
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=debug", SDL_PREFERRED_LOCALES="zh_CN")
    log = work / "run.log"
    report = {"starting_disc": 2, "sources": [dict(path=str(path), sha256=entry["sha256"]) for path, entry in checks],
              "processes": [], "keys": [], "series": {}, "passed": False}

    def seen(pattern, timeout=8, count=1):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            if log.read_text(encoding="utf-8").count(pattern) >= count:
                return
            time.sleep(.04)
        raise AssertionError(f"Expected game response: {pattern}")

    def compare(name):
        capture = report["series"][name] = {}
        with capture_series(controls, name, capture, size=SIZE) as directory:
            # Unaided play advances through one full 60-tick terrain color cycle.
            time.sleep(2.7)
        pairs = []
        for frame in capture["frames"]:
            with Image.open(directory / frame["file"]) as image:
                assert image.size == SIZE
                matched = reference[name].get(image.convert("RGB").tobytes())
                if matched:
                    pairs.append(dict(SDL=frame["file"], DOSBox=matched))
        capture["pairs"] = pairs
        if not pairs:
            with Image.open(directory / capture["frames"][0]["file"]) as image, \
                    Image.open(recording / f"{name}-raw.bmp") as expected:
                diff = ImageChops.difference(expected.convert("RGB"), image.convert("RGB"))
                diff.save(work / f"{name}-difference.png")
                raise AssertionError((name, diff.getbbox()))
        print(f"{name}: {len(pairs)} exact 640x400 frame pairs", flush=True)

    try:
        with running([str(app), "--config", str(config), "--insert-disc", "2"], work, env, log, driver,
                     report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen("FDPS CD source CD2/02 ")
            report["opening_audio"] = check_fmv_audio_source(log, cd2 / "FD1.AUD")
            report["menu_audio"] = check_music_source(log, "title", 2, 2, menu_track)
            for key in ("DOWN", "DOWN", "ENTER"):
                controls.key(key, fast=True)
            seen("FDPS first field ready", timeout=25)
            assert "FDPS disc prompt" not in log.read_text(encoding="utf-8")
            report["audio"] = check_music_source(log, "final battlefield", 2, 14, track)
            compare(names[0])
            for direction, rows, checkpoint in (("DOWN", range(4, 11), names[1]), ("UP", range(9, 2, -1), names[2])):
                for y in rows:
                    search = f"FDPS field cursor (9,{y})"
                    count = log.read_text(encoding="utf-8").count(search) + 1
                    controls.key(direction, fast=True)
                    seen(search, count=count)
                final_scenario = original["frames"][f"{checkpoint}-00"]
                assert final_scenario["cursor"] == [216, y * 24]
                camera_x, camera_y = (component // 24 for component in final_scenario["camera"])
                seen(f"FDPS field cursor (9,{y}) camera ({camera_x},{camera_y})")
                compare(checkpoint)
            seen("FDPS field cursor source MISC.VFS/BASEWAV.VFS/BEEP.WAV")
        assert save.read_bytes() == initial
        verify(checks)
        for name, capture in report["series"].items():
            matched = {pair["SDL"] for pair in capture["pairs"]}
            for frame in capture["frames"]:
                if frame["file"] not in matched:
                    (work / (name + "-series") / frame["file"]).unlink()
        report["passed"] = True
        print("CD2/14 playback source matched; original final-chapter save unchanged", flush=True)
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
