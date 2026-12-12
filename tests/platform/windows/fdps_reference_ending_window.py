"""Compare the final strike and ending with cached DOSBox-X window captures."""
from contextlib import nullcontext
import ctypes
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_ending_page24_timing import DIALOGUE_PAGE, FIELD_TICK_NS, TITLE_TIMER, VGA_RETRACE_NS, turn_at_page24_phase
from fdps_window_support import check_music_source, capture_series, check_fmv_audio_source, skip_opening, wait_for_wgc_frame
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb, verify_victory_wait
from fdps_reference_palette import indexed_frame, original_vga_plane
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


# terminal-cross-disc-clock/STRIKE-INPUT-CLOCK.BIN was read at 0x15f97.
# The final sub_2BEB0 copy and wait have already finished at that call.
LAST_STRIKE_PALETTE_PHASE = 13


class TitleInputPhaseMiss(RuntimeError):
    def __init__(self, message, tick_difference=0):
        super().__init__(message)
        self.tick_difference = tick_difference


def confirm_last_strike(controls, log, expected_clock):
    draw = re.compile(r"^FDPS field target (?:painting clock=(\d+) palette_before=(\d+) start_ns=\d+$|draw clock=)",
                      re.MULTILINE)
    deadline = time.monotonic() + 3.5
    while controls.process.poll() is None and time.monotonic() < deadline:
        frames = draw.findall(log.read_text(encoding="utf-8"))
        if frames and frames[-1][1] == str(LAST_STRIKE_PALETTE_PHASE - 2):
            # @0x2b5d5 读键后仍经过 @0x2b9db 提交最后一帧，二者各推进一次换色。
            clock, phase = map(int, frames[-1])
            assert clock == expected_clock, (clock, expected_clock)
            controls.key("ENTER", pulse_ms=8)
            return {"draw_clock": clock, "palette_before": phase}
        time.sleep(.002)
    raise AssertionError(f"No target frame at the original strike palette phase: {log}")


def select_last_strike_target(controls, log, *, complete, load_offset_ns):
    def seen(pattern):
        match = re.compile(pattern, re.MULTILINE).search
        deadline = time.monotonic() + 8
        while controls.process.poll() is None and time.monotonic() < deadline:
            found = match(log.read_text(encoding="utf-8"))
            if found:
                return found
            time.sleep(.001)
        raise AssertionError(f"Missing game response {pattern!r}: {log}")

    tick, _, counter, frequency = map(int, seen(TITLE_TIMER).groups())
    origin = counter * 10**9 // frequency - tick * FIELD_TICK_NS
    for _ in range(2):
        controls.key("DOWN", pulse_ms=4)
        time.sleep(.025)
    # 原版两份选敌取证的地形栏分别在第 163、164 拍读取小像。
    # 用标题的游戏时钟安排读档按键，再按战场换色相位开始选人。
    delay = (origin + 32 * FIELD_TICK_NS + load_offset_ns - time.perf_counter_ns()) / 10**9
    if delay <= -.018:
        raise TitleInputPhaseMiss(f"WGC became ready after the title input phase ({delay:.3f}s)")
    assert delay < 2, delay
    if delay > 0:
        time.sleep(delay)
    controls.key("ENTER", pulse_ms=4)
    loaded = controls.trace[-1]["delivery"]["down_tick_ms"]

    # 同档的两次原版取证在首张战场复制后分别读到 143、144 拍。
    # 若标题按键或 Windows 回合数字播放时间相差一拍，从标题重新取样。
    first_clock = int(seen(r"^FDPS first field ready clock=(\d+)$")[1])
    expected = 142 if complete else 143
    if abs(first_clock - expected) == 1:
        raise TitleInputPhaseMiss(f"First field draw at tick {first_clock}, expected {expected}", first_clock - expected)
    assert first_clock == expected, (first_clock, expected)

    # ending-complete/input-handoff 记录 @0x2bda2 的换色相位为 4。
    seen(r"^FDPS field free copy scheduled palette=4\b")
    controls.key("ENTER", pulse_ms=4)
    selected = controls.trace[-1]["delivery"]["down_tick_ms"]
    seen(r"^FDPS field movement ready at \(9,3\)$")
    seen(r"^FDPS field landing painting ")
    controls.key("ENTER", pulse_ms=4)
    seen(r"^FDPS field unit menu ready choice=0 ")
    next_ms, app_ns, counter, frequency = map(int, seen(
        r"^FDPS field unit menu clock=\d+ next_ms=(\d+) time_ns=(\d+) counter=(\d+) frequency=(\d+)\b").groups())
    # input-handoff 与 target-handoff 分别在第 162、163 拍以相位 8 恢复战场。
    # 结合 Windows 后台按键投递耗时，在下一拍后 28 ms 发送确认。
    send = counter * 10**9 // frequency + next_ms * 10**6 - app_ns + 28_000_000
    delay = (send - time.perf_counter_ns()) / 10**9
    assert -.035 < delay < .08, delay
    if delay > 0:
        time.sleep(delay)
    controls.key("ENTER", pulse_ms=4)
    target_tick = 162 if complete else 163
    seen(rf"^FDPS field target draw clock={target_tick} palette=9 palette_clock={target_tick + 1} actors=5 ")
    return loaded, selected


def movie_pixels(path):
    with Image.open(path) as shot:
        assert shot.size == SIZE, path
        return shot.convert("RGB").tobytes()


def reference_sources(root, paths):
    sums = {name: digest for digest, name in
            (line.split("  ", 1) for line in (root / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    sources = []
    for path in paths:
        assert path.resolve(strict=True).is_relative_to(root), path
        sources.append((path, {"size": path.stat().st_size, "sha256": sums[path.relative_to(root).as_posix()]}))
    return sources


def original_page24_frames(directory, fixture, baseline, primary):
    receipt = directory / "report.json"
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["victory"] == {"result": 2, "stage": 29, "script": "WIN29.DAT"}
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"] and original["last_strike"] == baseline["last_strike"]
    assert original["wgc"]["page24"]["summary"]["backend"] == "WGC-HWND-session"
    names = {"FDPS.EXE", "DOSBOX-X.EXE", "FDPS2.BIN", "FDPS2.CUE", "ICONANI.VFS"}
    def media(run):
        return {Path(s["path"]).name.upper(): s["sha256"] for s in run["sources"]
                if s["unchanged"] and Path(s["path"]).name.upper() in names}
    assert media(original).keys() == names and media(original) == media(baseline)
    files = [receipt]
    frames, paths = [reference_rgb(primary)], [primary]
    seen = {frames[0].tobytes()}
    for name, matches in original["page24_matches"].items():
        assert matches and original["page24_clocks"][name]["camera"] == [216, 0]
        wgc, plane = directory / f"{name}-wgc.png", directory / f"{name}.vga"
        files.extend((wgc, plane))
        raw = plane.read_bytes()
        assert len(raw) == 64768 and max(raw[:768]) <= 63
        pixels = movie_pixels(wgc)
        assert indexed_frame(raw[768:], raw[:768]).tobytes() == pixels
        if pixels not in seen:
            seen.add(pixels)
            frames.append(Image.frombytes("RGB", SIZE, pixels))
            paths.append(wgc)
    assert len(files) == 49
    return frames, paths, reference_sources(directory, files)


def compare_target_sequence(renderer, install, cd2, recording):
    base_receipt, fixture = recording / "report.json", recording / "dos/FDE.SAV"
    directory = recording / "target-frame-clock-sequence"
    assert directory.resolve(strict=True).is_relative_to(recording), directory
    receipt = directory / "report.json"
    sources = reference_sources(recording, (base_receipt, fixture)) + reference_sources(directory, (receipt,))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.append((cd2 / "PACK.VFS", identity["disc"]["2"]["pack"]))
    verify(sources)
    ending = json.loads(base_receipt.read_bytes())
    original = json.loads(receipt.read_bytes())
    assert original["case"] == "original-final-target-sequence" and original["passed"] and ending["passed"]
    assert original["fixture"] == ending["fixture"] and fact(fixture)["sha256"] == original["fixture"]["sha256"]
    assert original["last_strike"] == ending["last_strike"]
    assert not original["rpc"]["register_or_memory_writes_used"]
    assert all(row["cleaned"] for row in original["processes"]) and all(row["unchanged"] for row in original["sources"])
    assert len(original["frames"]) == 16

    lower, upper, rows = [], [], []
    period_ns = 40_000_603
    for index, (name, frame) in enumerate(original["frames"].items()):
        assert name == f"target-draw-{index:02d}"
        vga, window = directory / f"{name}.vga", directory / frame["wgc_matches"][0]
        frame_sources = reference_sources(directory, (vga, window))
        verify(frame_sources)
        sources.extend(frame_sources)
        raw = vga.read_bytes()
        assert len(raw) == 64768 and max(raw[:768]) <= 63
        indexed = Image.frombytes("P", (320, 200), raw[768:])
        indexed.putpalette(bytes((value << 2) | (value >> 4) for value in raw[:768]))
        pixels = indexed.convert("RGB").resize(SIZE, Image.Resampling.NEAREST).tobytes()
        assert pixels == movie_pixels(window), (name, window)
        before, after = frame["before"], frame["after"]
        assert before["camera"] == after["camera"] == [144, 48], name
        assert before["cursor"] == after["cursor"] == [240, 72], name
        for sample in (before, after):
            stamp_ns = round(sample["guest_ms"] * 1_000_000)
            lower.append(stamp_ns - (sample["clock"] + 1) * period_ns + 1)
            upper.append(stamp_ns - sample["clock"] * period_ns)
        tiles, tile_clock = frame["terrain"]
        if index == 0:
            assert tile_clock < before["clock"] <= after["clock"] < tile_clock + 4, name
        rows.append((round(before["guest_ms"] * 1_000_000), before["clock"], before["actor"], before["actor_clock"],
                     after["actor"], after["palette"], frame["range"], tiles, tile_clock))

    print(f"Original final target: {len(rows)}/16 consecutive native VGA frames match their 640x400 WGC captures",
          flush=True)
    # 客体计时只在取点时采样。全段必须用一个与全部取点相符的 PIT 起点。
    clocks = "\n".join(" ".join(map(str, row)) for row in ((max(lower), min(upper)), *rows)) + "\n"
    subprocess.run([str(renderer), str(install), str(cd2), "--final-target-sequence", str(fixture), str(directory)],
                   input=clocks, text=True, check=True, timeout=25)
    verify(sources)


def completed_movie_frames(recording, native_movie):
    directory = recording / "movie-completed"
    assert directory.resolve(strict=True).is_relative_to(recording)
    receipt = directory / "report.json"
    movie = json.loads(receipt.read_bytes())
    assert movie["case"] == "original-end-movie-completed-frames" and movie["passed"]
    assert movie["ending_receipt_sha256"] == fact(recording / "report.json")["sha256"]
    assert set(movie["previous_samples"]) == set(native_movie["content_frames"])
    assert (movie["capture"]["client_width"], movie["capture"]["client_height"]) == SIZE
    assert movie["capture_summary"]["backend"] == "WGC-HWND-session"
    assert any(row["pid"] == movie["capture"]["pid"] and row["cleaned"] for row in movie["processes"])
    indices = set()
    for sample in movie["previous_samples"].values():
        if "full" in sample:
            indices.update(sample["full"])
        else:
            assert sample["bottom"] == sample["top"] + 1, sample
            indices.update((sample["top"], sample["bottom"]))
    assert indices == set(map(int, movie["completed_frames"]))
    frames = [directory / movie["completed_frames"][str(index)] for index in sorted(indices)]
    pixels = dict(zip(sorted(indices), map(movie_pixels, frames)))
    # FD.EXE main @0x10230 在扫描期间复制显存。核对旧采样的两侧都来自重新取证的完整帧。
    stride = SIZE[0] * 3
    for name, sample in movie["previous_samples"].items():
        previous = movie_pixels(recording / "end-movie" / name)
        if "full" in sample:
            assert all(previous == pixels[index] for index in sample["full"]), name
            continue
        top, bottom = pixels[sample["top"]], pixels[sample["bottom"]]
        start, stop = sample["split"]
        start, stop = math.floor(start) * stride, math.ceil(stop) * stride
        assert 0 <= start <= stop <= len(previous), name
        assert previous[:start] == top[:start] and previous[stop:] == bottom[stop:], name
        assert all(previous[i:i + 3] in (top[i:i + 3], bottom[i:i + 3]) for i in range(start, stop, 3)), name
    return frames, movie, reference_sources(directory, (receipt, *frames))


def verify_victory_fade(log):
    # WIN29's first sub_22410 starts 5.31 ms after the final field wait.
    field, = re.findall(r"^FDPS field victory frame presented .* ready_ns=(\d+)$", log, re.MULTILINE)
    map_start = re.search(r"^FDPS opening world .* start_ns=(\d+)\b", log, re.MULTILINE)
    assert map_start
    stages = [tuple(map(int, row)) for row in re.findall(
        r"^FDPS opening fade 0x0 level=(\d+) dac_ns=(\d+) ready_ns=(\d+)$",
        log[:map_start.start()], re.MULTILINE)]
    assert [level for level, _, _ in stages] == list(range(0, 64, 4)), stages
    first_retrace = stages[0][1] - int(field)
    assert 5_310_000 <= first_retrace < 5_310_000 + VGA_RETRACE_NS, first_retrace
    assert all(ready - dac == 21_453_000 for _, dac, ready in stages), stages
    assert all(stage[1] - previous[1] == 2 * VGA_RETRACE_NS
               for previous, stage in zip(stages, stages[1:])), stages
    assert int(map_start[1]) - stages[-1][2] == 352_000, map_start.group()
    return {"levels": len(stages), "field_ready_ns": int(field), "first_dac_ns": stages[0][1],
            "map_start_ns": int(map_start[1])}


def verify_page_turn(log, page):
    pages = list(DIALOGUE_PAGE.finditer(log))
    previous, current, following = (pages[index].start() for index in range(page - 2, page + 1))
    row = r"script=0x[0-9a-f]+ start=(\d+) composed=(\d+) copy=(\d+)"
    before = re.findall(r"FDPS dialogue raster " + row, log[previous:current])
    blank, = re.findall(r"FDPS dialogue blank " + row, log[previous:current])
    after = re.search(r"FDPS dialogue raster " + row, log[current:following])
    last_copy = int(before[-1][2])
    start, composed, copied = map(int, blank)
    first_draw = int(after[1])
    # sub_1FF60 @0x200b7 先提交空框，写完新页的字才进入 sub_203D0 @0x20459。
    assert last_copy <= start < composed < copied < first_draw, (before[-1], blank, after.groups())
    return {"page": page, "last_copy_ns": last_copy, "blank_start_ns": start,
            "blank_composed_ns": composed, "blank_copy_ns": copied, "first_draw_ns": first_draw}


def verify_speaker_close(log, page):
    pages = list(DIALOGUE_PAGE.finditer(log))
    transition = log[pages[page - 1].start():pages[page].start()]
    timings, = re.findall(r"^FDPS dialogue close map_end_ns=(\d+) blend_ns=(\d+)$.*?"
                          r"^FDPS dialogue close first start_ns=(\d+) copy_ns=(\d+)$", transition,
                          re.MULTILINE | re.DOTALL)
    map_end, blend, started, copied = map(int, timings)
    # sub_20820 @0x20854 到 @0x2092f 的清页、视口复制和位图准备约耗时 6281 µs。
    assert blend - map_end == 6_280_000 and blend <= started < copied, timings
    return {"page": page, "map_end_ns": map_end, "blend_ns": blend, "started_ns": started, "copy_ns": copied}


def verify_first_victory_saf(log):
    # ICON0039 的首帧在 DOSBox-X 中重复六次，第二次起每次跨四个 VGA 回扫。
    frames = [tuple(map(int, row)) for row in re.findall(
        r"^FDPS opening SAF copy icon=39 frame=0 repeat=(\d+) start_ns=(\d+) "
        r"composed_ns=(\d+) copy_ns=(\d+)$", log, re.MULTILINE)]
    assert [row[0] for row in frames] == list(range(6)), frames
    assert all(start < composed < copied for _, start, composed, copied in frames), frames
    intervals = [frame[3] - previous[3] for previous, frame in zip(frames, frames[1:])]
    assert intervals == [4 * VGA_RETRACE_NS] * 5, intervals
    return {"clip": "ICON0039.SAF", "repeats": len(frames), "copy_intervals_ns": intervals}


def run(app, driver, artifacts, install, cd1, cd2, recording, page24_recording=None, *, complete, load_offset_ns):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt = recording / "report.json"
    original = json.loads(receipt.read_bytes())
    assert original["passed"]
    ending = original["ending"]
    strike = original["last_strike"]
    assert (strike["attacker"], strike["target"], strike["hp"]) == (4, 18, [1, 0]) and strike["flags"] & 1
    frames = reference_frames(recording, original)
    opening_frames = {"title", "last-strike-field", "last-strike-target", "last-strike-animation"}
    native_keys = [row["key"] for row in original["inputs"]]
    movie_frames, archived_movie, movie_sources = [], [], []
    if complete:
        assert (original["case"], original["scope"]) == ("stage29-native-last-strike", "full-ending")
        assert original["victory"] == {"result": 2, "stage": 29, "script": "WIN29.DAT"}
        assert ending == {"script": "GOODEND.DAT", "victory_pages": 90, "ending_pages": 17, "returned_to_dos": True}
        victory_pages = ending["victory_pages"]
        victory_witnesses = {page: f"WIN29-page-{page}" for page in (1, 24, 48, 72, 90)}
        ending_witnesses = {page: f"GOODEND-page-{page}" for page in (1, 2, 10, 15)}
        first_caption = "cast-0-line-visible"
        assert set(frames) == (opening_frames | set(victory_witnesses.values()) | set(ending_witnesses.values()) |
                               {first_caption, "cast-12-line-visible"})
        fixture = recording / "dos/FDE.SAV"
        assert native_keys[:2] == ["ESC", "ENTER"]
        native_keys = native_keys[2:]
        native_movie = original["ending_movie"]
        assert [name[3:] for name in native_movie["arguments"]] == ["FD.EXE", "FD.EXE", "END.VID", "END.AUD"]
        assert native_movie["post_delay_ms"] == 30000 and native_movie["content_frames"]
        archived_movie = [recording / "end-movie" / name for name in native_movie["content_frames"]]
        movie_frames, movie, movie_sources = completed_movie_frames(recording, native_movie)
    else:
        assert original["case"] == "native-ending-visible"
        assert (ending["stage"], ending["result"], ending["victory_script"], ending["victory_dialogue_pages"]) == (
            29, 2, "WIN29.DAT", 90)
        victory_pages = ending["victory_dialogue_pages"]
        victory_witnesses = {page: f"terminal-win-{page}" for page in (1, 24, 48, 72)}
        first_caption = "first-ending-screen"
        assert set(frames) == opening_frames | set(victory_witnesses.values()) | {first_caption}
        assert frames[first_caption].name == ending["capture"] and original["restored_cursor"]["observed"] == [9, 3]
        fixture = recording / "fixture.sav"

    sources = reference_sources(recording, (receipt, fixture, *frames.values(), *archived_movie)) + movie_sources
    caption_frames = {}
    phase_paths = {}
    if page24_recording:
        assert not complete and not artifacts.is_relative_to(page24_recording)
        name = "terminal-win-24"
        caption_frames[name], phase_paths[name], phase_sources = original_page24_frames(page24_recording, fixture, original, frames[name])
        sources.extend(phase_sources)
    if complete:
        # 原版在最后一名演员字幕出现时连续保存两帧显存。WGC 拍到第一帧，下一帧已开始淡出背景。
        name = "cast-12-line-visible"
        samples = [recording / f"{name}-{i}.vga" for i in range(2)]
        entries = reference_sources(recording, samples)
        verify(entries)
        sources.extend(entries)
        first = reference_rgb(frames[name])
        palette, _ = original_vga_plane(samples[0].read_bytes(), first)
        following = samples[1].read_bytes()
        assert len(following) == 768 + 320 * 200 and following[:768] == palette
        caption_frames[name] = (first, indexed_frame(following[768:], palette))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    program = identity["installation"]["FDPS.EXE"]
    assert any(item["unchanged"] and item["sha256"] == program["sha256"] for item in original["sources"])
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    music = {track: cd2 / "audio" / f"track{track:02d}.ogg" for track in (14, 15, 2)}
    sources.extend((path, fact(path)) for path in (app, driver, *music.values(), cd2 / "FD1.VID", cd2 / "FD1.AUD"))
    if complete:
        assert fact(fixture)["sha256"] == original["fixture"]["sha256"]
        assert movie["decoder"]["sha256"] == identity["installation"]["FD.EXE"]["sha256"]
        sources.append((install / "FD.EXE", movie["decoder"]))
        for name, role in (("END.VID", "video"), ("END.AUD", "audio")):
            entry, = [item for item in original["sources"] if Path(item["path"]).name == name and item["unchanged"]]
            assert movie[role]["sha256"] == entry["sha256"]
            sources.append((cd2 / name, movie[role]))
    verify(sources)
    initial = fixture.read_bytes()
    assert len(initial) == 22987 and tuple(decode_save(fixture)[0x30c3:0x30ca]) == (10, 19, 29, 6, 3, 9, 3)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-ending-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    log, config, save = (work / name for name in ("run.log", "reference.cfg", "FDE.SAV"))
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording), "starting_disc": 2, "title_confirmation_offset_ns": load_offset_ns,
              "sources": [dict(path=str(path), size=entry["size"], sha256=entry["sha256"]) for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "music": [], "passed": False}
    captures = []
    timed_turns = []
    if complete:
        report["page24_input_schedule"] = timed_turns

    def seen(pattern, count=1, timeout=25):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(pattern) >= count:
                return output
            if process.poll() is not None:
                break
            time.sleep(.03)
        raise AssertionError(f"Missing game response {pattern!r} ({count}): {log}")

    def compare(name, seconds=2.05, *, after_enter=None, response_count=1, before_enter=None, after_log=None,
                following_page=None, timeout=16):
        names = (name, following_page) if following_page else (name,)
        images = {key: reference_rgb(frames[key]) for key in names}
        record = report["series"][name] = {}
        matches = {}
        windows = {}
        trigger = 0
        timed_pages = complete and name == "WIN29-page-24"
        # 第 18 页收框后的剧本约 16 秒，第 19–23 页还可各等近 100 次重绘。
        capture_seconds, frame_limit = timeout + seconds + 8, 600
        if timed_pages:
            capture_seconds += 45
            frame_limit = 2800
        elif following_page:
            capture_seconds += 26
            frame_limit = 1400
        with (controls.pulse_session() if before_enter or timed_pages else nullcontext(),
              capture_series(controls, name, record, size=SIZE, interval_ms=8,
                             max_ms=int(capture_seconds * 1000), frame_limit=frame_limit) as folder):
            if before_enter:
                # 选人前启动连续采集，保留读档战场和首次聚焦的画面。
                matches["title"] = wait_for_wgc_frame(folder, reference_rgb(frames["title"]), 2)
                assert matches["title"], "Title did not match the original WGC frame"
                loaded, selected = select_last_strike_target(controls, log, complete=complete, load_offset_ns=load_offset_ns)
                matches["last-strike-field"] = None
                windows["last-strike-field"] = (loaded, selected)
                target_delivery = controls.trace[-1]["delivery"]
                assert int(target_delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                record["target_delivery"] = target_delivery
                target_trigger = target_delivery["down_tick_ms"]
                output = seen("FDPS field target ready at (10,3)")
                assert "FDPS disc prompt" not in output
                report["music"].append(check_music_source(log, "final battlefield", 2, 14, music[14]))
                # WGC 已连续录制。选敌截图随后在本次读键区间核对，读图耗时不能推迟最后一击。
                matches[before_enter] = None
            if after_enter:
                if before_enter == "last-strike-target":
                    record["strike_input_frame"] = confirm_last_strike(controls, log, 165 if complete else 166)
                elif timed_pages:
                    # 先建立 WGC 会话，再从第 18 页进入定时翻页段。采集进程启动时曾使第 23 页少推进一次步态。
                    controls.key("ENTER", pulse_ms=6)
                    for page in range(19, 24):
                        seen("FDPS opening dialogue ", page)
                        timed_turns.append(turn_at_page24_phase(controls, log, page))
                else:
                    controls.key("ENTER", fast=True)
                record["delivery"] = controls.trace[-1]["delivery"]
                assert int(record["delivery"]["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                trigger = record["delivery"]["down_tick_ms"]
                seen(after_enter, response_count, timeout=timeout)
            if after_log:
                seen(after_log, response_count, timeout=timeout)
            matches[name] = wait_for_wgc_frame(folder, images[name], seconds, after_ms=trigger,
                                               additional=caption_frames[name][1:] if name in caption_frames else ())
            if following_page:
                # WGC 在最后一击前即就绪，收录胜利对白首次写入显存的画面。
                seen("FDPS opening dialogue ", timeout=25)
                since = trigger
                if complete:
                    # 对白已经开始，只解码对白附近的 WGC 图像，避免读完此前攻防的所有 PNG。
                    uptime = ctypes.windll.kernel32.GetTickCount64
                    uptime.restype = ctypes.c_ulonglong
                    since = max(since, uptime() - 150)
                matches[following_page] = wait_for_wgc_frame(folder, images[following_page], seconds, after_ms=since)
        windows.update((key, (trigger, float("inf"))) for key in names)
        if before_enter:
            windows[before_enter] = (target_trigger, trigger)
        captures.append((folder, record["frames"], matches, windows))
        if complete and name == "WIN29-page-24" and matches[name]:
            print("WIN29 page 24: exact original 640x400 WGC frame", flush=True)

    def play_pages(pages, witnesses, previous=0):
        for page in range(1, pages + 1):
            if complete and not previous and 19 <= page < 24:
                continue  # 第 24 页检查点用一次连续采集驱动这段翻页。
            witness = witnesses.get(page)
            if page > 1:
                if witness:
                    # 原版转页可在第一帧改变地形和单位，先开始采集再发送确认键。
                    # @0x203b1 允许重绘 100 次。尾声第 10 页的步态和箭头可在两秒后才同相。
                    seconds = 5.5 if witness == "GOODEND-page-10" else 2.05
                    compare(witness, seconds, after_enter="FDPS opening dialogue ", response_count=previous + page)
                else:
                    controls.key("ENTER", fast=True)
            output = seen("FDPS opening dialogue ", previous + page)
            assert output.count("FDPS opening dialogue ") == previous + page, page
            if page == 1 and witness:
                compare(witness)

    def compare_movie():
        record = report["series"]["END-movie"] = {}
        with capture_series(controls, "END-movie", record, size=SIZE, interval_ms=12,
                            max_ms=40000, frame_limit=1400) as folder:
            seen("FDPS FMV audio source ", count=2, timeout=15)
            report["movie_audio"] = check_fmv_audio_source(log, cd2 / "END.AUD", count=2)
            # 结局影片先播放 183 帧黑屏。确认从首段有内容的画面起，所有已取证帧均按序显示。
            time.sleep(19)
        expected = {movie_pixels(path): (index, path.name) for index, path in enumerate(movie_frames)}
        assert len(expected) == len(movie_frames)
        pairs = []
        matched = set()
        for row in record["frames"]:
            path = folder / row["file"]
            original_frame = expected.get(movie_pixels(path))
            if original_frame and original_frame[0] not in matched:
                index, name = original_frame
                matched.add(index)
                pairs.append({"index": index, "DOSBox": name, "SDL": path.name})
        record["pairs"] = pairs
        record["expected"] = [path.name for path in movie_frames]
        record["exact_order"] = [pair["index"] for pair in pairs] == list(range(len(movie_frames)))
        if record["exact_order"]:
            outputs = {pair["SDL"] for pair in pairs}
            for row in record["frames"]:
                if row["file"] not in outputs:
                    (folder / row["file"]).unlink()
    try:
        with running([str(app), "--config", str(config), "--insert-disc", "2"], work, env, log, driver,
                     report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen("FDPS CD source CD2/02 ")
            report["opening_audio"] = check_fmv_audio_source(log, cd2 / "FD1.AUD")
            report["music"].append(check_music_source(log, "title", 2, 2, music[2]))
            start_keys = len(report["keys"])
            compare("last-strike-animation", before_enter="last-strike-target",
                    after_enter="FDPS field units removed: 1", following_page=victory_witnesses.pop(1))
            victory = "FDPS field victory ICONANI.VFS/WIN29.DAT"
            output = seen(victory)
            report["victory_wait"] = verify_victory_wait(output, victory)
            report["victory_fade"] = verify_victory_fade(output)
            confirmed = re.search(r"^FDPS field target confirmed clock=(\d+) palette=(\d+) ", output, re.MULTILINE)
            copied = re.search(r"^FDPS field target confirmation frame copy_ns=(\d+) ready_ns=(\d+) palette=(\d+)$",
                               output, re.MULTILINE)
            assert confirmed and copied and confirmed.start() < copied.start()
            assert int(confirmed[2]) == LAST_STRIKE_PALETTE_PHASE - 1, confirmed.group()
            assert int(copied[3]) == LAST_STRIKE_PALETTE_PHASE, copied.group()
            copy_ns, ready_ns, palette = map(int, copied.groups())
            assert copy_ns <= ready_ns
            report["strike_confirmation"] = {"clock": int(confirmed[1]), "accepted_palette": int(confirmed[2]),
                                             "copy_ns": copy_ns, "ready_ns": ready_ns, "palette": palette}
            hit = re.search(r"FDPS field attack actor=4 target=18 HP=\d+/(\d+)->\d+/(\d+)", output)
            assert hit and [int(hp) for hp in hit.groups()] == strike["hp"], strike
            report["last_strike_hp"] = strike["hp"]
            collapse = [(int(frame), int(clock), int(palette)) for frame, clock, palette in
                        re.findall(r"FDPS field collapse frame=(\d+) clock=(\d+) palette=(\d+)", output)]
            # FDPS.EXE sub_1D6C0 在 13 帧转身之后继续按序提交爆炸帧。
            assert len(collapse) > 13 and [frame for frame, _, _ in collapse] == list(range(len(collapse))), collapse
            report["collapse"] = [dict(frame=frame, clock=clock, palette=palette) for frame, clock, palette in collapse]
            effects = ("FDPS field attack source FIGACT.VFS/ACT018.SAF sample 0",
                       "FDPS field attack source FIGACT.VFS/ACT018.SAF sample 1",
                       "FDPS field SFX MISC.VFS/BASEANI.VFS/EXPLO.SAF frame=2")
            assert all(output.count(effect) == 1 for effect in effects), effects
            report["effects"] = list(effects)
            play_pages(victory_pages, victory_witnesses)
            output = log.read_text(encoding="utf-8")
            report["victory_speaker_close"] = verify_speaker_close(output, 22)
            report["victory_page_turn"] = verify_page_turn(output, 24)
            if complete:
                last_turn = timed_turns[-1]
                actual = report["victory_page_turn"]
                assert actual["last_copy_ns"] == last_turn["outgoing_copy_ns"], (actual, last_turn)
                assert actual["first_draw_ns"] == last_turn["page24_draw_ns"], (actual, last_turn)
            report["victory_saf_timing"] = verify_first_victory_saf(output)
            report["music"].append(check_music_source(log, "final victory dialogue", 2, 15, music[15]))
            compare(first_caption, 3.1, after_enter="FDPS cast caption slot=0", timeout=26)
            report["music"].append(check_music_source(log, "ending cast", 2, 2, music[2]))
            if complete:
                seen("FDPS cast slot=12 ", timeout=190)
                compare("cast-12-line-visible", 3.1, after_log="FDPS cast caption slot=12", timeout=12)
                compare_movie()
                output = seen("FDPS ending movie finished, epilogue delay=30000 ms", timeout=100)
                clocks = re.findall(r"FDPS ending clock (suspended|resumed) tick=(\d+) RNG=(0x[0-9a-f]+)", output)
                assert [phase for phase, _, _ in clocks] == ["suspended", "resumed"] and clocks[0][1:] == clocks[1][1:]
                report["movie_clock"] = {"tick": int(clocks[0][1]), "rng": clocks[0][2]}
                cast = [int(icon) for icon in re.findall(r"FDPS cast slot=\d+ icon=(\d+)", output)]
                captions = [int(slot) for slot in re.findall(r"FDPS cast caption slot=(\d+)", output)]
                assert cast == original["cast"]["icons"] and captions == list(range(len(cast)))
                report["cast"] = cast
                started = time.monotonic()
                seen("FDPS epilogue ICONANI.VFS/GOODEND.DAT", timeout=34)
                report["epilogue_delay_ms"] = round(1000 * (time.monotonic() - started))
                assert report["epilogue_delay_ms"] >= original["ending_movie"]["post_delay_ms"] - 250
                pages = ending["ending_pages"]
                # 在尾声开框前准备 WGC，收录第一轮重绘用初始时钟绘制的箭头。
                compare(ending_witnesses.pop(1), after_log="FDPS opening dialogue ", response_count=victory_pages + 1)
                play_pages(pages, ending_witnesses, previous=victory_pages)
                controls.key("ENTER", fast=True)
                seen("FDPS epilogue ICONANI.VFS/GOODEND.DAT completed")
                assert process.wait(timeout=7) == 0
                report["epilogue_pages"] = pages
            keys = [row["key"] for row in report["keys"][start_keys:]]
            assert keys == native_keys, (keys, native_keys)
            assert save.read_bytes() == initial
            report["dialogue_pages"] = victory_pages
        verify(sources)
        # 输入结束后再读取整段录像和清理截图，避免逐像素比对占用翻页时间。
        for folder, rows, matches, windows in captures:
            exact = True
            for name, match in matches.items():
                if match:
                    paths = [folder / match["file"]]
                else:
                    first, end = windows[name]
                    paths = [folder / row["file"] for row in rows
                             if first <= row["arrival_tick_ms"] < end]
                reference = frames[name]
                phase_key = "native_dialogue_sample" if name in phase_paths else "native_caption_sample"
                exact = compare_checkpoint(name, reference, reference_rgb(reference), work / f"{name}.png",
                                           paths, report, variants=caption_frames.get(name, ()), phase_key=phase_key) and exact
                if name in phase_paths:
                    checkpoint = report["checkpoints"][-1]
                    checkpoint["reference"] = str(phase_paths[name][checkpoint[phase_key]])
            if exact:
                for row in rows:
                    (folder / row["file"]).unlink()
        assert {row["name"] for row in report["checkpoints"]} == set(frames)
        failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
        print(f"Final victory and ending: {len(frames) - len(failed)}/{len(frames)} exact 640x400 WGC checkpoints, "
              f"{report['dialogue_pages']} dialogue pages, {len(music)} CD sources, {len(effects)} effect sources "
              f"and {len(initial)} unchanged save bytes.", flush=True)
        if complete:
            movie = report["series"]["END-movie"]
            print(f"Epilogue: {len(report['cast'])} cast members, {report['epilogue_pages']} dialogue pages, "
                  f"{len(movie['pairs'])}/{len(movie_frames)} exact WGC movie frames, clean game exit.", flush=True)
            if not movie["exact_order"]:
                failed.append("END-movie")
        assert not failed, failed
        report["passed"] = True
    except TitleInputPhaseMiss as miss:
        report["title_input_phase_miss"] = str(miss)
        raise
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    if sys.argv[1] == "--target-sequence":
        compare_target_sequence(*(Path(arg).resolve(strict=True) for arg in sys.argv[2:]))
    else:
        owned_job_required()
        complete = sys.argv[1] == "--complete"
        arguments = [Path(arg).resolve() for arg in sys.argv[2 if complete else 1:]]
        offset = 10_000_000 if complete else 33_000_000
        for attempt in range(3):
            try:
                run(*arguments, complete=complete, load_offset_ns=offset)
                break
            except TitleInputPhaseMiss as miss:
                if attempt == 2:
                    raise
                print(f"{miss}. Restarting from the original save.", flush=True)
                offset -= miss.tick_difference * (FIELD_TICK_NS // 2)
