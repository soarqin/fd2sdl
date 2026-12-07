"""Compare the CD2 battlefield against a local DOSBox-X run and its original save."""
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from PIL import Image, ImageChops

from fdps_intro_window import skip_opening
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_resume_window import check_music_source
from fdps_snapshot_window import capture_series
from launcher_windows_test import ROOT
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, driver_call, running


SIZE = (640, 400)
PROMPTS = ("disc2-prompt", "disc2-prompt-ack", "disc2-retry-prompt", "disc2-retry-prompt-ack")
PIT_TICK_NS = 40_000_603


def slide(prompt, direction):
    return [f"{prompt}-slide-{direction}-{i}" for i in range(7)]


def indexed_pixels(path):
    data = path.read_bytes()
    assert len(data) == 768 + 320 * 200 and max(data[:768]) <= 63, path
    frame = Image.frombytes("P", (320, 200), data[768:])
    frame.putpalette(bytes((value << 2) | (value >> 4) for value in data[:768]))
    return frame.convert("RGB").resize(SIZE, Image.Resampling.NEAREST).tobytes()


def native_right_frames(recording, original, identity, sources):
    # The world sprites and the status portrait read the original timer separately.
    # Keep the full-frame comparison and include additional observed timer combinations.
    supplement = recording / "stage18-right-wgc"
    receipt = supplement / "report.json"
    if not receipt.is_file():
        return {}
    capture = json.loads(receipt.read_bytes())
    assert capture["passed"] and capture["case"] == "stage18-native-panel-clock"
    assert capture["fixture"]["sha256"] == original["fixture"]["sha256"]
    assert capture["cd_track"] == original["cd_track"]
    program = next(source for source in capture["sources"] if Path(source["path"]).name.upper() == "FDPS.EXE")
    assert program["unchanged"] and program["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
    delivery = capture["inputs"][-1]["delivery"]
    assert capture["inputs"][-1]["key"] == "RIGHT" and delivery["ok"]
    ready = capture["wgc"]["ready"]
    assert (ready["client_width"], ready["client_height"]) == SIZE
    assert (ready["pid"], ready["hwnd"]) == (delivery["pid"], delivery["hwnd"])
    assert any(process["pid"] == ready["pid"] and process["cleaned"] for process in capture["processes"])
    assert any(process["pid"] == ready["pid"] and process["cleaned"] for process in capture["processes"])
    frames = {frame["file"]: frame for frame in capture["wgc"]["frames"]}
    sources.append((receipt, fact(receipt)))
    pixels = {}
    for path in sorted((supplement / "native-right-series").glob("frame*.png")):
        frame = frames[path.name]
        assert frame["index"] > ready["first_index"] and frame["arrival_tick_ms"] >= delivery["up_tick_ms"]
        assert (frame["pid"], frame["hwnd"]) == (ready["pid"], ready["hwnd"])
        with Image.open(path) as image:
            assert image.size == SIZE
            pixels[image.convert("RGB").tobytes()] = f"stage18-right-wgc/{path.name}"
        sources.append((path, fact(path)))
    assert pixels, receipt
    return pixels


def run(app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    if any(artifacts.is_relative_to(path) for path in protected):
        raise ValueError("Choose an output directory outside the reference media and recording")
    receipt = recording / "report.json"
    original = json.loads(receipt.read_text(encoding="utf-8"))
    assert original["passed"] and original["case"] == "stage18-native-disc-swap" and original["cd_track"] == [2, 7]
    assert [entry["marker"] for entry in original["pass_reads"]] == ["1\r\n", "1\r\n", "2\r\n"]
    assert [entry["key"] for entry in original["inputs"]][5:7] == ["ESC", "ENTER"]
    assert original["delay_argument"] == 20000 and len(original["native_delay_seconds"]) == 2
    fixture = (recording / "dos/FDE.SAV").resolve(strict=True)
    assert not artifacts.is_relative_to(fixture.parent)
    assert tuple(decode_save(fixture)[0x30c3:0x30c6]) == (1, 54, 18)
    title = recording / "title-wgc.png"
    checkpoints = ("stage18-resumed", "stage18-right")
    reference = {name: sorted(recording.glob(f"{name}-*.vga")) for name in checkpoints}
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    sources = [(install / name, entry) for name, entry in identity["installation"].items()
               if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    sources += [(path / "PACK.VFS", identity["disc"][str(disc)]["pack"])
                for disc, path in enumerate((cd1, cd2), 1)]
    track = cd2 / "audio/track07.ogg"
    sources += [(p, fact(p)) for p in (receipt, title, track, app, driver, cd1 / "FD1.VID", cd1 / "FD1.AUD")]
    sources.append((fixture, {"size": fixture.stat().st_size, "sha256": original["fixture"]["sha256"]}))
    for name in PROMPTS:
        indexed, window = recording / f"{name}.vga", recording / f"{name}-raw.bmp"
        native = next(item for item in original["checkpoints"] if item.get("name") == name)
        assert native["capture_size"] == list(SIZE) and native["wgc"]["ok"]
        with Image.open(window) as image:
            assert image.size == SIZE and image.convert("RGB").tobytes() == indexed_pixels(indexed), name
        sources += [(p, fact(p)) for p in (window, indexed)]
    transitions = {
        "initial-slide": ["before-check", *slide(PROMPTS[0], "open"), PROMPTS[0]],
        "retry-slide": [PROMPTS[1], *slide(PROMPTS[0], "close"), *slide(PROMPTS[2], "open"), PROMPTS[2]],
        "accepted-slide": [PROMPTS[3], *slide(PROMPTS[2], "close")],
    }
    for name in sorted({frame for sequence in transitions.values() for frame in sequence} - set(PROMPTS)):
        path = recording / f"{name}.vga"
        sources.append((path, fact(path)))
    for name in checkpoints:
        assert len(reference[name]) == 16
        native = next(item for item in original["checkpoints"] if item.get("name") == name)
        indexed = recording / native["indexed"]
        assert indexed in reference[name]
        window = recording / f"{name}-raw.bmp"
        with Image.open(window) as image:
            assert image.size == SIZE and image.convert("RGB").tobytes() == indexed_pixels(indexed), name
        sources += [(p, fact(p)) for p in (window, *reference[name])]
    extra_right = native_right_frames(recording, original, identity, sources)
    verify(sources)
    initial = fixture.read_bytes()
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-cd2-field-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    save = work / "FDE.SAV"
    save.write_bytes(initial)
    inserted = work / "inserted"
    (inserted / "audio").mkdir(parents=True)
    pack = inserted / "PACK.VFS"
    next_pack = work / "next-disc.vfs"
    inserted_track = inserted / "audio" / track.name
    config = work / "reference.cfg"
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={inserted.as_posix()}\n",
                      encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"sources": [dict(path=str(path), sha256=entry["sha256"]) for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "passed": False}
    log = work / "run.log"

    def seen(pattern, count=1, timeout=6):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            if log.read_text(encoding="utf-8").count(pattern) >= count:
                return time.monotonic()
            time.sleep(.035)
        raise AssertionError(f"Expected game response: {pattern}")

    def compare_prompt(name, path=None):
        if path is None:
            path = work / f"{name}.bmp"
            driver_call(driver, "capture", process, (path, *SIZE))
        with Image.open(path) as raw, Image.open(recording / f"{name}-raw.bmp") as expected:
            assert raw.size == expected.size == SIZE
            difference = ImageChops.difference(expected.convert("RGB"), raw.convert("RGB"))
            pixels = sum(color != (0, 0, 0) for color in difference.getdata())
            if pixels:
                difference.save(work / f"{name}-difference.png")
            report["checkpoints"].append(dict(name=name, SDL=str(path.relative_to(work)),
                                               different_pixels=pixels, bounds=difference.getbbox()))
            assert pixels == 0, (name, pixels, difference.getbbox())
        print(f"{name}: 0 differing RGB pixels in 640x400 WGC", flush=True)

    def wait_for_prompt_frame(name, directory):
        expected = indexed_pixels(recording / f"{name}.vga")
        deadline = time.monotonic() + 1.5
        with (directory / "frames.jsonl").open("rb") as index:
            while time.monotonic() < deadline:
                offset = index.tell()
                row = index.readline()
                if not row.endswith(b"\n"):
                    index.seek(offset)
                    time.sleep(.02)
                    continue
                with Image.open(directory / json.loads(row)["file"]) as frame:
                    assert frame.size == SIZE
                    if frame.convert("RGB").tobytes() == expected:
                        return
        raise AssertionError(f"WGC did not capture the complete {name} checkpoint")

    def compare_transition(name, directory, capture):
        expected = [indexed_pixels(recording / f"{frame}.vga") for frame in transitions[name]]
        final = ({indexed_pixels(frame) for frame in reference["stage18-resumed"]}
                 if name == "accepted-slide" else {expected[-1]})
        frames = capture["frames"]
        observed = []
        for frame in frames:
            with Image.open(directory / frame["file"]) as image:
                assert image.size == SIZE
                observed.append(image.convert("RGB").tobytes())
        stop = next((i for i, rgb in enumerate(observed) if rgb in final), len(observed))
        assert stop < len(observed), f"{name} never reached its final frame"
        start = next((i for i in range(stop - 1, -1, -1) if observed[i] == expected[0]), None)
        assert start is not None, f"{name} never captured its starting frame"
        if name != "initial-slide":
            assert frames[start]["arrival_tick_ms"] >= capture["delivery"]["down_tick_ms"]
            compare_prompt(transitions[name][0], directory / frames[start]["file"])
        index = 0
        pairs = []
        for frame, pixels in zip(frames[start:stop], observed[start:stop]):
            candidates = [i for i in range(index, len(expected)) if pixels == expected[i]]
            assert candidates, (name, frame["file"], transitions[name][index])
            index = candidates[0]
            if not pairs or pairs[-1]["DOSBox"] != transitions[name][index]:
                pairs.append(dict(SDL=frame["file"], DOSBox=transitions[name][index]))
        directions = ("open", "close") if name == "retry-slide" else ("close",) if name == "accepted-slide" else ("open",)
        for direction in directions:
            assert sum(f"-slide-{direction}-" in pair["DOSBox"] for pair in pairs) >= 3, pairs
        capture["pairs"] = pairs
        print(f"{name}: {len(pairs)} distinct ordered frames with zero RGB differences", flush=True)

    def compare_field(name, key=None):
        expected = {indexed_pixels(path): path.name for path in reference[name]}
        before = {indexed_pixels(path): path.name for path in reference["stage18-resumed"]} if key else {}
        if name == "stage18-right":
            assert not any(pixels in before for pixels in extra_right)
            expected.update(extra_right)
        capture = report["series"][name] = {}
        with capture_series(controls, name, capture, size=SIZE) as directory:
            if key:
                controls.key(key, fast=True)
                capture["delivery"] = controls.trace[-1]["delivery"]
                assert int(capture["delivery"]["hwnd"], 16) == int(capture["ready"]["hwnd"], 16)
            time.sleep(.8)
        pairs, before_input = [], []
        for frame in capture["frames"]:
            with Image.open(directory / frame["file"]) as image:
                assert image.size == SIZE
                pixels = image.convert("RGB").tobytes()
            match = expected.get(pixels)
            if match:
                if key:
                    assert frame["arrival_tick_ms"] >= capture["delivery"]["down_tick_ms"], frame["file"]
                pairs.append(dict(SDL=frame["file"], DOSBox=match))
            else:
                assert key and not pairs and pixels in before, (name, frame["file"])
                before_input.append(dict(SDL=frame["file"], DOSBox=before[pixels]))
        assert pairs, name
        capture["preceding_state_pairs"] = before_input
        capture["pairs"] = pairs
        print(f"{name}: {len(pairs)} exact 640x400 frame pairs", flush=True)

    try:
        shutil.copyfile(cd1 / "PACK.VFS", pack)
        shutil.copyfile(cd2 / "PACK.VFS", next_pack)
        shutil.copyfile(track, inserted_track)
        verify([(pack, identity["disc"]["1"]["pack"]), (next_pack, identity["disc"]["2"]["pack"]),
                (inserted_track, fact(track))])
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def respond(key, capture, *, at_tick_boundary=False):
                if at_tick_boundary:
                    # The native acknowledgements were a few milliseconds from a tick boundary.
                    # Send an ordinary key at that phase so both actor passes read the same tick.
                    stamps = re.findall(r"FDPS disc prompt waits for CD2 .*next_tick_ns=(\d+)"
                                        r" time_ns=(\d+) counter=(\d+)/(\d+)", log.read_text(encoding="utf-8"))
                    assert stamps, "Missing game clock at the displayed disc prompt"
                    tick_ns, time_ns, counter, frequency = map(int, stamps[-1])
                    boundary_ns = counter * 10**9 // frequency + tick_ns - time_ns
                    lead_ns = time.perf_counter_ns() + 20_000_000 - boundary_ns
                    send_ns = boundary_ns + max(0, (lead_ns + PIT_TICK_NS - 1) // PIT_TICK_NS) * PIT_TICK_NS
                    time.sleep(max(0, (send_ns + 2_000_000 - time.perf_counter_ns()) / 10**9))
                controls.key(key, fast=True, pulse_ms=20 if at_tick_boundary else None)
                capture["delivery"] = controls.trace[-1]["delivery"]
                assert int(capture["delivery"]["hwnd"], 16) == int(capture["ready"]["hwnd"], 16)
                if at_tick_boundary:
                    delivery = capture["delivery"]
                    assert delivery["qpc_valid"] and delivery["qpc_frequency"] == frequency, delivery
                    down_ns = delivery["down_qpc"] * 10**9 // frequency
                    capture["delivery_after_tick_us"] = (down_ns - send_ns) // 1000
                    assert 0 <= capture["delivery_after_tick_us"] < 10_000, capture["delivery_after_tick_us"]

            skip_opening(controls, log)
            seen("FDPS CD source CD1/02 ")
            with Image.open(title) as expected:
                controls.wait(expected.convert("RGB"), timeout=6)
            for key in ("DOWN", "DOWN"):
                controls.key(key, fast=True)
            prompt = "FDPS disc prompt waits for CD2"
            capture = report["series"]["initial-slide"] = {}
            with capture_series(controls, "initial-slide", capture, size=SIZE, interval_ms=1) as directory:
                respond("ENTER", capture)
                seen("FDPS field resume banner finished")
                seen(prompt)
                wait_for_prompt_frame(PROMPTS[0], directory)
            compare_transition("initial-slide", directory, capture)
            seen("FDPS CD stopped")
            compare_prompt(PROMPTS[0])
            capture = report["series"]["retry-slide"] = {}
            with (capture_series(controls, "retry-slide", capture, size=SIZE, interval_ms=1, max_ms=26000) as directory,
                  controls.pulse_session()):
                respond("ESC", capture, at_tick_boundary=True)
                acknowledged = seen("FDPS disc prompt acknowledged")
                rejected = seen("FDPS disc prompt rejected CD2: ", timeout=23)
                seen(prompt, count=2)
                wait_for_prompt_frame(PROMPTS[2], directory)
            compare_transition("retry-slide", directory, capture)
            first_delay = rejected - acknowledged
            assert 19.8 <= first_delay <= 22.5
            assert "CD2 PACK.VFS disc number does not match" in log.read_text(encoding="utf-8")
            compare_prompt(PROMPTS[2])
            assert "FDPS CD source CD2/" not in log.read_text(encoding="utf-8")
            assert save.read_bytes() == initial
            os.replace(next_pack, pack)
            verify([(pack, identity["disc"]["2"]["pack"])])
            capture = report["series"]["accepted-slide"] = {}
            with (capture_series(controls, "accepted-slide", capture, size=SIZE, interval_ms=1, max_ms=26000) as directory,
                  controls.pulse_session()):
                respond("ENTER", capture, at_tick_boundary=True)
                acknowledged = seen("FDPS disc prompt acknowledged", count=2)
                mounted = seen("FDPS CD source CD2/07 ", timeout=23)
                seen("FDPS first field ready")
                time.sleep(.3)
            compare_transition("accepted-slide", directory, capture)
            assert 19.8 <= mounted - acknowledged <= 22.5
            report["delays_seconds"] = [first_delay, mounted - acknowledged]
            trace = log.read_text(encoding="utf-8")
            close_starts = [int(start) for start in re.findall(r"FDPS disc prompt close map start_us=(\d+)", trace)]
            confirmations = [int(start) for start in re.findall(r"FDPS disc prompt acknowledged .*?time_ns=(\d+)", trace)]
            assert len(confirmations) == len(close_starts) == 2
            report["ack_to_close_draw_us"] = [start - ack // 1000 for start, ack in zip(close_starts, confirmations)]
            # Native @0x30dd1 to @0x2084f takes 19,719.6 ms with the reference emulator configuration.
            delays = report["ack_to_close_draw_us"]
            assert all(19_718_000 <= delay <= 19_722_000 for delay in delays), delays
            report["audio"] = check_music_source(log, "stage 18", 2, 7, inserted_track)
            assert fact(inserted_track)["sha256"] == fact(track)["sha256"]
            assert log.read_text(encoding="utf-8").count("FDPS field resume banner finished") == 1
            compare_field("stage18-resumed")
            compare_field("stage18-right", "RIGHT")
            seen("FDPS field cursor source MISC.VFS/BASEWAV.VFS/BEEP.WAV")
        assert save.read_bytes() == initial
        verify(sources)
        for name, capture in report["series"].items():
            kept = {pair["SDL"] for key in ("pairs", "preceding_state_pairs") for pair in capture.get(key, ())}
            directory = work / f"{name}-series"
            for frame in capture["frames"]:
                path = directory / frame["file"]
                assert path.resolve(strict=True).parent == directory
                if path.name not in kept:
                    path.unlink()
            capture["retained_frames"] = sorted(kept)
        report["passed"] = True
        print("CD2/07 playback source matched; original save unchanged", flush=True)
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        for copied in (next_pack, pack, inserted_track):
            copied.unlink(missing_ok=True)
        inserted_track.parent.rmdir()
        inserted.rmdir()
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
