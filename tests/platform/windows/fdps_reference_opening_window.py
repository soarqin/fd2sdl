"""Check the genuine empty-save route from the title to the first battle."""
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, expect_desktop, skip_opening, wait_for_wgc_frame
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import compare_checkpoint, reference_rgb, unit_hud_frames
from original_resources import ASSET_SUFFIXES, iter_resources, verify
from run_original_comparison import Capture, running

PAGES = (1, 10, 50, 85)
FIELD = "first-controllable-field"
PAGE = re.compile(r"^FDPS opening dialogue 0x[0-9a-f]+", re.M)
# ICON00.DAT 的第 0x06 指令和 SAF 帧的有效采样号，按原归档顺序。
SAF_SAMPLES = [
    (3, 0, 1), (3, 1, 13), (2, 0, 1), (1, 0, 1), (0, 0, 0),
    (5, 0, 0), (4, 0, 0), (6, 0, 0), (7, 0, 1), (8, 0, 1),
    (1, 0, 1), (2, 0, 1), (0, 0, 0), (1, 0, 1),
    (10, 1, 0), (10, 2, 7), (10, 0, 10), (10, 2, 14),
    (11, 1, 25), (11, 0, 49), (12, 1, 8), (12, 0, 15),
]


def verify_recording(recording, install):
    receipt = recording / "recording.json"
    verify(reference_entries(recording, (receipt,)))
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["case"] == "prologue"
    assert original["new_game"] == {
        "script": "ICON00.DAT", "dialogue_pages": 113, "stage": 0, "turn": 1,
        "unit_count": 23, "cursor": [16, 16], "saved_automatically": False,
    }
    assert len(original["inputs"]) == 114 and all(row["key"] == "ENTER" for row in original["inputs"])
    checkpoints = {name: original["checkpoints"][name]
                   for name in ("opening", FIELD, *(f"prologue-page-{n}" for n in PAGES))}
    sources = reference_entries(recording, (
        receipt, recording / "first-field-actors.bin",
        *(recording / row[field] for row in checkpoints.values() for field in ("wgc", "indices")),
    ))
    verify(sources)
    palettes = dict(iter_resources(install / "MISC.VFS", ".PAL"))
    for name, row in checkpoints.items():
        palette = bytes(palettes[f'MISC.VFS/{row["palette"]}'])
        assert len(palette) == 768 and max(palette) <= 63, name
        indexed = Image.frombytes("P", (320, 200), (recording / row["indices"]).read_bytes())
        indexed.putpalette(bytes((value << 2) | (value >> 4) for value in palette))
        rgb = indexed.convert("RGB").resize(SIZE, Image.Resampling.NEAREST)
        assert rgb.tobytes() == reference_rgb(recording / row["wgc"]).tobytes(), name
    return original, sources


def actor_field_is_initialized(actor, offset):
    # sub_23BC0 @0x23bc0 和 sub_232B0 @0x232b0 未写入状态与行动字段之间的分配器字节。
    # sub_22BE0 @0x22be0 复制主角记录后只初始化部署状态。
    if 0x28 <= offset <= 0x30:
        return False
    if actor[0x08] == 0 and offset in (0x17, 0x19, 0x32, 0x33, 0x34, 0x35, 0x36, 0x3d):
        return False
    # 第二装备槽为空时，原版仅写入空槽标志。
    return not (offset == 0x0d and actor[0x0c] & 0x80)


def verify_actors(expected, actual, report):
    assert len(expected) == len(actual) == 23 * 80
    checked = 0
    differences, uninitialized = [], []
    for i, (a, b) in enumerate(zip(expected, actual, strict=True)):
        slot, offset = divmod(i, 80)
        defined = actor_field_is_initialized(expected[slot * 80:(slot + 1) * 80], offset)
        checked += defined
        if a != b:
            row = {"slot": slot, "offset": f"0x{offset:02x}", "original": a, "sdl": b}
            (differences if defined else uninitialized).append(row)
    report["actors"] = {"compared_bytes": checked, "differences": differences,
                        "uninitialized_differences": uninitialized}
    assert not differences, differences
    return checked


def verify_audio(output, cd1, report):
    tracks = []
    for number, source in re.findall(r"^FDPS CD (?:source CD1/(\d\d) (.+)|stopped)$", output, re.M):
        if number:
            assert Path(source).samefile(cd1 / "audio" / f"track{number}.ogg")
        tracks.append(int(number) if number else None)
    assert tracks == [2, 8, None, 5, None, 6, 9, None, 10, 14], tracks
    samples = [tuple(map(int, cue)) for cue in re.findall(
        r"^FDPS ICONANI\.VFS/ICON(\d{4})\.SAF sample (\d+) frame (\d+)$", output, re.M)]
    assert samples == SAF_SAMPLES, samples
    report["audio_sources"] = {"cd1_tracks": tracks, "saf_samples": samples}


def run(app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    program = identity["installation"]["FDPS.EXE"]
    media = [(install / name, entry) for name, entry in identity["installation"].items()
             if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    media.append((cd1 / "PACK.VFS", identity["disc"]["1"]["pack"]))
    verify(media)
    original, sources = verify_recording(recording, install)
    assert any(source["unchanged"] and source["sha256"] == program["sha256"] for source in original["sources"])
    sources.extend(media)
    candidate = fact(app)
    sources.extend(((app, candidate), (driver, fact(driver))))

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="opening-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\n"
                      f"cd2_dir={cd2.as_posix()}\n", encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"passed": False, "keys": [], "processes": [], "series": {}, "checkpoints": [], "save_window": [],
              "candidate": candidate, "reference": fact(recording / "recording.json")}

    def output():
        return log.read_text(encoding="utf-8", errors="replace")

    try:
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def wait(condition, label, timeout=15):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    assert process.poll() is None, (label, process.returncode)
                    log_text = output()
                    if condition(log_text):
                        return log_text
                    time.sleep(.025)
                raise AssertionError(f"Missing game response for {label}: {log}")

            def press(key, message):
                start = len(output())
                controls.key(key, fast=True)
                wait(lambda text: message in text[start:], message)

            def page(number):
                # 第 98 到 99 页间，两段 SAF 占 268 个时钟，另有行走、转身与收框。
                log_text = wait(lambda text: len(PAGE.findall(text)) >= number,
                                f"prologue page {number}", 30 if number == 99 else 15)
                assert len(PAGE.findall(log_text)) == number
                report["dialogue_pages"] = number

            def picture(name, page_number=None):
                reference = recording / original["checkpoints"][name]["wgc"]
                expected = reference_rgb(reference)
                hud = ()
                if name == FIELD:
                    unit = (recording / "first-field-actors.bin").read_bytes()[:80]
                    assert list(unit[:2]) == original["new_game"]["cursor"]
                    hud = unit_hud_frames(install, 0, unit, expected)
                record = report["series"][name] = {}
                with capture_series(controls, name, record, size=SIZE,
                                    interval_ms=8, max_ms=16000) as directory:
                    after_ms = 0
                    if page_number is not None:
                        controls.key("ENTER", fast=True)
                        delivery = controls.trace[-1]["delivery"]
                        assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                        after_ms = delivery["down_tick_ms"]
                        page(page_number)
                    # sub_203D0 @0x203d0 的箭头与 sub_2CDA0 @0x2cda0 的步态有各自的相位，
                    # 短采集可能漏掉两者在原版参照帧中的组合。
                    match = wait_for_wgc_frame(directory, expected, 2.5, after_ms=after_ms, additional=hud)
                candidates = [directory / match["file"]] if match else [
                    directory / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= after_ms]
                if compare_checkpoint(name, reference, expected, work / f"{name}.png", candidates, report,
                                      variants=hud, phase_key="hud_phase"):
                    for row in record["frames"]:
                        path = directory / row["file"]
                        assert path.resolve(strict=True).parent == directory
                        path.unlink()

            skip_opening(controls, log, pulse_ms=4)
            wait(lambda text: "FDPS CD source CD1/02 " in text, "title")
            picture("opening")
            assert not save.exists()
            for number in range(1, original["new_game"]["dialogue_pages"] + 1):
                if number in PAGES:
                    picture(f"prologue-page-{number}", number)
                else:
                    controls.key("ENTER", fast=True)
                    page(number)
                    time.sleep(.145)
                if number % 25 == 0:
                    print(f"Original prologue: {number}/113 pages", flush=True)
            controls.key("ENTER", fast=True)
            handoff = "FDPS opening battle stage=0 turn=1 actors=23 cursor=(16,16)"
            log_text = wait(lambda text: handoff in text and "FDPS first field ready" in text, "first field", 45)
            assert not save.exists()
            verify_audio(log_text, cd1, report)
            picture(FIELD)

            occupied = {tuple(row["cell"]) for row in original["first_field"]["units"] if not row["flags"] & 1}
            assert (16, 17) not in occupied
            # sub_2BAE0 @0x2bae0 在纵向差值超过 144 像素时下卷 24 像素。
            press("DOWN", "FDPS field cursor (16,17) camera (8,11)")
            press("ENTER", "FDPS field system menu ready")
            controls.key("ENTER", fast=True)
            expect_desktop(driver, process, work / "save-window.bmp", None, report["save_window"])
            controls.key("TAB", fast=True)
            controls.key("ENTER", fast=True)
            wait(lambda _: save.is_file(), "active save")
            plain = decode_save(save)
            assert plain[0x30c3:0x30c6] == bytes((1, 23, 0))
            assert plain[0x30c6:0x30ca] == bytes((8, 11, 16, 17))
            checked = verify_actors((recording / "first-field-actors.bin").read_bytes(),
                                    plain[0x12a3:0x12a3 + 23 * 80], report)
        verify(sources)
        unmatched = [row for row in report["checkpoints"] if row["different_pixels"]]
        assert not unmatched, unmatched
        report["passed"] = True
        print(f"Empty save to turn one: 113 pages, {len(report['checkpoints'])} exact 640x400 frames, "
              f"{checked} initialized actor bytes, CD1 source order and {len(SAF_SAMPLES)} SAF sample cues.", flush=True)
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
