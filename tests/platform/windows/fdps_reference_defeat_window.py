"""Compare the real first-chapter loss and every completed GAMEOVER frame."""
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_intro_window import skip_opening
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_first_victory_window import compare_checkpoint, reference_rgb
from fdps_reference_resume_window import check_music_source
from fdps_snapshot_window import capture_series, wait_for_wgc_frame
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def ordered_frames(expected, observed):
    names = {pixels: name for name, pixels in expected}
    assert len(names) == len(expected)
    matches = {}
    for path in observed:
        with Image.open(path) as image:
            assert image.size == SIZE, path
            actual = image.convert("RGB").tobytes()
        name = names.get(actual)
        if name:
            matches.setdefault(name, path.name)
    return matches


def reference_entries(root, paths):
    sums = {name: digest for digest, name in
            (line.split("  ", 1) for line in (root / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    entries = []
    for path in paths:
        assert path.resolve(strict=True).is_relative_to(root), path
        entries.append((path, {"size": path.stat().st_size, "sha256": sums[path.relative_to(root).as_posix()]}))
    return entries


def reference_animation(root, labels):
    background, dac, indexed = (root / name for name in
                                ("BEFORE-GAME-OVER-VRAM.BIN", "defeat-dac-rgb6.bin", "defeat-indexed.bin"))
    index = root / "game-over-series/frames.jsonl"
    frames = [index.parent / json.loads(line)["file"] for line in index.read_bytes().splitlines()]
    entries = reference_entries(root, (background, dac, indexed, index, *frames))
    verify(entries)
    palette, pixels = dac.read_bytes(), indexed.read_bytes()
    assert len(palette) == 768 and max(palette) <= 63 and len(pixels) == 64000 * len(labels)
    palette8 = bytes((value << 2) | (value >> 4) for value in palette)

    def rgb(raw):
        frame = Image.frombytes("P", (320, 200), raw)
        frame.putpalette(palette8)
        return frame.convert("RGB").resize(SIZE, Image.Resampling.NEAREST).tobytes()

    sequence = [(name, rgb(pixels[i * 64000:(i + 1) * 64000])) for i, name in enumerate(labels)]
    matched = ordered_frames([("background", rgb(background.read_bytes())), *sequence], frames)
    assert list(matched) == ["background", *labels], matched
    return sequence, matched, entries


def reference_dialogue(root, original, checks):
    index = root / "loss-path-series/frames.jsonl"
    assert original["series"]["loss-path"]["cleaned"]
    rows = [json.loads(line) for line in index.read_bytes().splitlines()]
    paths = [index.parent / row["file"] for row in rows]
    entries = reference_entries(root, (index, *paths))
    verify(entries)
    first, second, replay = original["inputs"][-3:]
    assert first["key"] == second["key"] == replay["key"] == "ENTER"
    first_key, second_key = (entry["delivery"]["down_tick_ms"] for entry in (first, second))
    assert first_key < second_key
    # 按原版按键时点和对白文字确定页号，再保留用于逐像素比较的整张截图。
    text_area = (276, 262, 554, 372)
    pages = {name: checks[name] for name in ("loss-dialogue-1", "loss-dialogue-2")}
    text = {name: options[0][1].crop(text_area).tobytes() for name, options in pages.items()}
    assert len(set(text.values())) == 2
    seen = {name: {options[0][1].tobytes()} for name, options in pages.items()}
    for row, path in zip(rows, paths):
        if row["arrival_tick_ms"] >= second_key:
            break
        name = "loss-dialogue-1" if row["arrival_tick_ms"] < first_key else "loss-dialogue-2"
        with Image.open(path) as image:
            assert image.size == SIZE, path
            rgb = image.convert("RGB")
        if rgb.crop(text_area).tobytes() == text[name] and rgb.tobytes() not in seen[name]:
            seen[name].add(rgb.tobytes())
            pages[name].append((path, rgb))
    return entries


def run(app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt = recording / "report.json"
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["defeat"] == {
        "result": 1, "turn": 2, "removed": 2, "source": "MISC.VFS/GAMEOVER.SAF"}
    assert original["title_replay"] and original["replay_audio"] == "CD1/FD1.AUD"
    assert original["fall_effect"] == "MISC.VFS/BASEANI.VFS/EXPLO.SAF"
    assert not original["fixture"]["patches"]

    fixture = recording / "dos/FDE.SAV"
    frames = {name: recording / f"{name}-wgc.png" for name in ("title", "loss-wait", "returned-title")}
    for page in (1, 2):
        name = f"loss-dialogue-{page}"
        checkpoint = original["dialogue"][page - 1]
        assert checkpoint["name"] == name and checkpoint["wgc"]["ok"]
        frames[name] = recording / f"{name}-{checkpoint['capture_sample']}-wgc.png"
    config_name = "dosbox.conf"
    sources = reference_entries(recording, (receipt, fixture, recording / config_name, *frames.values()))
    assert sources[1][1]["sha256"] == original["fixture"]["sha256"]
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert any(row["unchanged"] and row["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
               for row in original["sources"])
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    tracks = {track: cd1 / "audio" / f"track{track:02d}.ogg" for track in (2, 14)}
    film_audio = (cd1 / "FD1.AUD").resolve(strict=True)
    sources.extend((path, fact(path)) for path in (app, driver, cd1 / "FD1.VID", film_audio, *tracks.values()))
    verify(sources)
    checks = {name: [(path, reference_rgb(path))] for name, path in frames.items()}
    sources.extend(reference_dialogue(recording, original, checks))
    initial = fixture.read_bytes()
    assert len(initial) == 22987 and tuple(decode_save(fixture)[0x30c3:0x30c6]) == (2, 23, 0)
    labels = [*(f"saf-{i:02d}" for i in range(1, 32)), *(f"fade-{i:02d}" for i in range(16))]
    assert labels == original["indexed_samples"]
    variants = [recording]
    for name in ("alternate-background", "idle-background"):
        alternate = (recording / name).resolve()
        if not alternate.is_dir():
            continue
        assert alternate.parent == recording, alternate
        alternate_receipt = alternate / "report.json"
        metadata = reference_entries(alternate, (alternate_receipt, alternate / config_name))
        verify(metadata)
        other = json.loads(alternate_receipt.read_bytes())
        assert other["defeat"] == original["defeat"] and other["fixture"] == original["fixture"]
        assert other["indexed_samples"] == labels
        assert other["series"]["game-over"]["cleaned"]
        if name == "idle-background":
            assert other["passed"] and not other["rpc"]["register_or_memory_writes_used"]
            assert other["actor_steps_at_confirmation"] % 16 == 0 and other["actor_steps_at_freeze"] % 16 < 4
        assert [row["key"] for row in other["inputs"]] == [row["key"] for row in original["inputs"]]
        local_keys = ("imgmount ", "mount ", "mcp_server=", "logfile=")
        settings = [[line for line in (root / config_name).read_text(encoding="utf-8").splitlines()
                     if not line.lower().startswith(local_keys)] for root in (recording, alternate)]
        assert settings[0] == settings[1]
        keys = {"FDPS.EXE", "MISC.VFS", "DOSBOX-X.EXE", "FDPS1.CUE"}
        identities = [{Path(row["path"]).name.upper(): row["sha256"] for row in result["sources"]
                       if row["unchanged"] and Path(row["path"]).name.upper() in keys}
                      for result in (original, other)]
        assert identities[0] == identities[1] and identities[0].keys() == keys
        sources.extend(metadata)
        variants.append(alternate)
    references = {}
    for variant in variants:
        sequence, matches, entries = reference_animation(variant, labels)
        references[variant] = (sequence, matches)
        sources.extend(entries)
    assert len({sequence[0][1] for sequence, _ in references.values()}) == len(references)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-defeat-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    log, config, save = (work / name for name in ("run.log", "reference.cfg", "FDE.SAV"))
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=debug", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording),
              "sources": [dict(path=str(path), size=entry["size"], sha256=entry["sha256"])
                          for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "passed": False}

    def seen(token, count=1, timeout=15):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(token) >= count:
                return output
            time.sleep(.03)
        raise AssertionError(f"Missing game response {token!r} ({count}): {log}")

    def wait_for_checkpoint(name, folder, *, after_ms=0):
        (source, image), *other = checks[name]
        captured = wait_for_wgc_frame(folder, image, 2.05, after_ms=after_ms,
                                      additional=tuple(expected for _, expected in other))
        if captured is not None and other:
            with Image.open(folder / captured["file"]) as shot:
                rgb = shot.convert("RGB").tobytes()
            source, image = next((path, expected) for path, expected in checks[name]
                                 if expected.tobytes() == rgb)
        return source, image

    def stable(name):
        record = report["series"][name] = {}
        with capture_series(controls, name, record, size=SIZE) as folder:
            source, image = wait_for_checkpoint(name, folder)
        candidates = [folder / row["file"] for row in record["frames"]]
        if compare_checkpoint(name, source, image, work / f"{name}.png", candidates, report):
            for path in candidates:
                path.unlink()

    try:
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen("FDPS CD source CD1/02 ")
            stable("title")
            start_keys = len(report["keys"])
            for key in ("DOWN", "DOWN", "ENTER"):
                controls.key(key, fast=True)
            seen("FDPS first field ready")
            check_music_source(log, "first battlefield", 1, 14, tracks[14])
            for key, token in (
                ("LEFT", "FDPS field cursor (17,16)"), ("ENTER", "FDPS field movement ready at (17,16)"),
                ("ENTER", "FDPS field unit menu ready"), ("DOWN", "FDPS field menu choice=3"),
            ):
                controls.key(key, fast=True)
                seen(token)
            dialogue = "FDPS field defeat dialogue FDETXT01.TXT fragment=15"
            controls.key("ENTER", fast=True)
            seen(dialogue)
            stable("loss-dialogue-1")

            series = report["series"]["game-over"] = {}
            # 第二页的确认沿用同一次采集，避免重启采集窗口改变按键时的地形与小像相位。
            with capture_series(controls, "game-over", series, size=SIZE, interval_ms=8, max_ms=15000) as folder:
                controls.key("ENTER", fast=True)
                page_delivery = series["page_two_delivery"] = controls.trace[-1]["delivery"]
                assert int(page_delivery["hwnd"], 16) == int(series["ready"]["hwnd"], 16)
                seen(dialogue, 2)
                page_two_source, page_two = wait_for_checkpoint("loss-dialogue-2", folder,
                                                               after_ms=page_delivery["down_tick_ms"])
                controls.key("ENTER", fast=True)
                delivery = series["delivery"] = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(series["ready"]["hwnd"], 16)
                seen("FDPS field defeat waits for key", timeout=7)
                wait_for_wgc_frame(folder, reference_rgb(frames["loss-wait"]), .5, after_ms=delivery["down_tick_ms"])
            page_paths = [folder / row["file"] for row in series["frames"]
                          if page_delivery["down_tick_ms"] <= row["arrival_tick_ms"] < delivery["down_tick_ms"]]
            page_matches = compare_checkpoint("loss-dialogue-2", page_two_source, page_two,
                                              work / "loss-dialogue-2.png", page_paths, report)
            paths = [folder / row["file"] for row in series["frames"] if row["arrival_tick_ms"] >= delivery["down_tick_ms"]]
            # 首帧识别冻结时的单位步态，后续各帧沿用同一次原版记录。
            matches = {str(root): ordered_frames(sequence, paths) for root, (sequence, _) in references.items()}
            selected = [root for root in references if labels[0] in matches[str(root)]]
            candidate = matches[str(selected[0])] if len(selected) == 1 else {}
            report["animation"] = dict(recording=str(selected[0]) if candidate else None,
                                       native=references[selected[0]][1] if candidate else None,
                                       candidate=candidate, by_recording=matches)
            compare_checkpoint("loss-wait", frames["loss-wait"], reference_rgb(frames["loss-wait"]),
                               work / "loss-wait.png", paths, report)
            if page_matches and list(candidate) == labels:
                retained = set(candidate.values())
                for row in series["frames"]:
                    if row["file"] not in retained:
                        (folder / row["file"]).unlink()

            replay_start = log.stat().st_size
            controls.key("ENTER", fast=True)
            assert [row["key"] for row in report["keys"][start_keys:]] == [row["key"] for row in original["inputs"]]
            skip_opening(controls, log, log_start=replay_start)
            output = seen("FDPS CD source CD1/02 ", 2)
            stable("returned-title")
            check_music_source(log, "returned title", 1, 2, tracks[2])
            sfx = f"FDPS field SFX {original['fall_effect']} frame=2"
            frozen = "FDPS field defeat background clock="
            cleared = "FDPS field defeat clears dialogue page"
            tokens = ("field round begins turn=2", "poison side=1 unit=2 amount=96 hp=0",
                      "field units removed: 1", sfx, dialogue, frozen, "MISC.VFS/GAMEOVER.SAF begins",
                      "field defeat waits for key")
            order = [output.index(token) for token in tokens]
            assert order == sorted(order) and output.count(dialogue) == 2 and output.count(sfx) == 1
            assert output.count(cleared) == 1 and output.index(dialogue) < output.index(cleared) < output.rindex(dialogue)
            assert output.count(frozen) == 1, output
            assert "field round ready turn=3" not in output
            prefix = "FDPS FMV audio source "
            fmv_audio = [Path(line.split(prefix, 1)[1]) for line in output.splitlines() if prefix in line]
            assert len(fmv_audio) == 2 and all(path.samefile(film_audio) for path in fmv_audio), fmv_audio
            assert save.read_bytes() == initial
            report["state_sequence"] = tokens
            report["audio"] = [str(tracks[14]), sfx, str(film_audio), str(tracks[2])]
            report["save_bytes_equal"] = len(initial)
        verify(sources)
        failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
        assert {row["name"] for row in report["checkpoints"]} == set(frames)
        order_matches = list(candidate) == labels
        print(f"Defeat: {len(frames) - len(failed)}/{len(frames)} exact WGC checkpoints; "
              f"{len(candidate)}/{len(labels)} exact GAMEOVER frames, order matches={order_matches}; "
              f"{len(initial)} unchanged save bytes.",
              flush=True)
        assert not failed and order_matches, (failed, list(candidate))
        report["passed"] = True
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
