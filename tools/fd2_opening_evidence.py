"""复核 FD2 空档开局的采集顺序、进程身份、整帧和首次存档。"""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops

import original_reference
from fd2_opening_oracle import build_pages, compare_measurements, geometry, measurement, page_match
from fd2_save_checks import decode_save
from run_original_comparison import normalize
from run_original_end_turn import round_assets

ORIGINAL = Path(__file__).resolve().parents[1] / "original_game"

# 仅限本次无存档进程的 START。verify_fd2_opening_records.py 用两种初值
# 重放 112a5 / 10c50 并检查实际写入。活动读档必须另按来源整档复核。
TEMPLATE_UNWRITTEN = frozenset(range(0x28, 0x31))
ROSTER_UNWRITTEN = TEMPLATE_UNWRITTEN.union(range(5), (0x17, 0x19, 0x3d), range(0x32, 0x37))
DEPLOYED_UNWRITTEN = ROSTER_UNWRITTEN.difference(range(5))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def logical_frame(path):
    with Image.open(path) as raw:
        frame = normalize(raw)
        if frame.resize(raw.size, Image.Resampling.NEAREST).tobytes() != raw.convert("RGB").tobytes():
            raise AssertionError(f"non-uniform integer scaling at {path.name}")
        return frame, list(raw.size)


def route(pages):
    # 每一键只允许对应一个已识别的后继画面，启动前的 ESC 另核。
    yield "opening-title", None
    for i, page in enumerate(pages, 1):
        yield f"wait-{i:03d}-stage{page['stage']}-fragment{page['fragment']}", "ENTER"
    yield "first-operable-before-input", "ENTER"
    yield from save_steps()


def save_steps():
    yield "measurement-left-empty", "LEFT"
    yield "measurement-parent", "ENTER"
    yield "measurement-parent-upper", "UP"
    yield "measurement-secondary", "ENTER"
    yield "measurement-save-selected", "LEFT"
    yield "measurement-save-default-yes", "ENTER"
    yield "measurement-saved-browse", "ENTER"


def check_sequence(report, pages, deliveries, kind, exe_sha256):
    if (report["kind"] != kind or report["collected"] is not True or
            report["original_unchanged"] is not True or report["pre_start_save"] is not None or
            report["title_menu_count"] != 1 or report["load_available"] is not False or
            report["exe_sha256"] != exe_sha256):
        raise AssertionError("wrong candidate, save, or incomplete collection")
    return check_window_steps(report, deliveries, list(route(pages)))


def check_window_steps(report, deliveries, steps, *, native_audio_after=None):
    process, = report["processes"]
    pid = process["pid"]
    if not process["cleaned"] or process["forced_cleanup"] or process["exit_code"] != 0:
        raise AssertionError("unclean process exit")
    if report["kind"] == "sdl" and (process["settings_identity"] != "none" or "--no-config" not in process["command"]):
        raise AssertionError("expected default settings")
    points = [p for p in report["checkpoints"] if p["kind"] != "wgc_transient"]
    if [p["name"] for p in points] != [name for name, _ in steps] or any(p["pid"] != pid for p in points):
        raise AssertionError("wrong checkpoint order or PID")
    events = [e for e in report["inputs"] if "key" in e]
    if len(events) != len(deliveries) or not events:
        raise AssertionError("missing input receipt")
    hwnd = events[0]["delivery"]["hwnd"]
    for event, row in zip(events, deliveries):
        receipt = row["delivery"]
        if (not row["accepted"] or not row["transport_ok"] or receipt != event["delivery"] or
                row["time"] != event["time"] or row["key"] != event["key"] or
                receipt["pid"] != pid or row["pid"] != pid or event["pid"] != pid or
                receipt["backend"] != "PostMessageW HWND" or not hwnd or receipt["hwnd"] != hwnd or
                not all(receipt[k] for k in ("ok", "key_down_sent", "key_up_sent",
                                               "foreground_guard_ok", "noactivate_verified"))):
            raise AssertionError("wrong input receipt")
    if any(a["time"] >= b["time"] for a, b in zip(points, points[1:])):
        raise AssertionError("non-increasing checkpoint times")
    if native_audio_after is not None:
        # 所有消息（含录音快捷键）都经过上面的 PID、HWND、投递检查。
        index, = [i for i, (name, _) in enumerate(steps) if name == native_audio_after]
        starts = [i for i, event in enumerate(events) if event["key"] == "HOST_W"]
        if (report["kind"] != "original" or len(starts) != 2 or starts[-1] != len(events)-1
                or not points[index]["time"] <= events[starts[0]]["time"] < points[index+1]["time"]
                or events[-1]["time"] < points[-1]["time"]):
            raise AssertionError("unexpected audio recording input")
        events = [event for event in events if event["key"] != "HOST_W"]
    # 无键检查点（如回合横幅自动消失）也要占据有序时间窗。
    keyed = [(i, key) for i, (_, key) in enumerate(steps) if key is not None]
    skipped = len(events) - len(keyed)
    if skipped < 0 or any(e["key"] != "ESC" or e["time"] > points[0]["time"] for e in events[:skipped]):
        raise AssertionError("unexpected input before START")
    for (i, key), event in zip(keyed, events[skipped:]):
        if event["key"] != key or not points[i-1]["time"] <= event["time"] < points[i]["time"]:
            raise AssertionError(f"input out of order at {steps[i][0]}")
        # WGC 判图可能在消费积压帧。另用宿主同一毫秒时钟检查帧到达顺序。
        if "series_frame" in points[i]:
            down = event["delivery"]["down_tick_ms"]
            if points[i]["series_frame"]["arrival_tick_ms"] <= down:
                raise AssertionError(f"stale WGC response at {steps[i][0]}")
            if ("series_frame" in points[i-1] and
                    points[i-1]["series_frame"]["arrival_tick_ms"] > down):
                raise AssertionError(f"WGC not ready before {steps[i][0]}")
    return points


def read_capture(directory, kind, exe, *, traced_counter=False):
    report = json.loads((directory / "report.json").read_text(encoding="utf-8"))
    if traced_counter and kind != "original":
        raise ValueError("only a DOSBox counter reference may use the debugger profile")
    if kind == "original":
        profile = original_reference.verify(directory / ("original-reference.json" if traced_counter else "profile.json"))
        exe_hash = profile["dosbox"]["sha256"]
        command = report["processes"][0]["command"]
        # 调试器需要控制台。该批捕获驱动和调试器都在命令行指定了静音。
        flags = ["-set", "mixer nosound=true"] if traced_counter else ["-noconsole"]
        if (Path(profile["original"]) != ORIGINAL.resolve(strict=True) or
                profile["set_overrides"] != ["mixer nosound=true"] or len(profile["configs"]) != 1 or
                command != [profile["dosbox"]["path"], "-conf", profile["configs"][0]["path"],
                            *flags, "-set", "mixer nosound=true"]):
            raise AssertionError("unverified DOSBox command")
    else:
        exe_hash = sha(exe)
        if report["processes"][0]["command"] != [str(exe.resolve(strict=True)), "--no-config"]:
            raise AssertionError("unverified SDL command")
    deliveries = [json.loads(line) for line in
                  (directory / "input-delivery.jsonl").read_text(encoding="utf-8").splitlines()]
    return report, deliveries, exe_hash


def verify_run(directory, pages, expected, kind, exe):
    report, deliveries, exe_hash = read_capture(directory, kind, exe)
    points = check_sequence(report, pages, deliveries, kind, exe_hash)
    save = directory / "natural-stage0-measured.SAV"
    if sha(save) != report["measured_save_sha256"]:
        raise AssertionError("save digest changed")
    plain = decode_save(save)
    state = measurement(plain, None, report["first_browse"], expected)
    for raw in range(4):
        roster = 0x8a3 + 80*raw
        deployed = 0x12a3 + 80*raw
        if plain[roster+5:roster+80] != plain[deployed+5:deployed+80]:
            raise AssertionError(f"player {raw} changed on deployment outside position, sprite and pose")
    first = points[len(pages) + 1]
    if (state != report["measurement"] or state["camera"] != [0, 13] or
            any(first[k] != report["first_browse"][k] for k in ("focus_screen", "inferred_camera"))):
        raise AssertionError("first battle state changed")
    assets = round_assets(ORIGINAL)
    for i, point in enumerate(points):
        raw = directory / (point["name"] + ".bmp")
        frame, size = logical_frame(raw)
        if (sha(raw) != point["raw_sha256"] or size != point["raw_size"] or
                hashlib.sha256(frame.tobytes()).hexdigest() != point["rgb_sha256"]):
            raise AssertionError(f"frame changed at {point['name']}")
        if 1 <= i <= len(pages):
            detail = page_match(frame, pages[i-1], assets)
            if not detail or any(point[k] != detail[k] for k in (
                    "kind", "stage", "fragment", "token_offset", "reason", "speaker_control",
                    "speaker_argument", "portrait_id", "known_text_pixels")):
                raise AssertionError(f"wrong dialogue at {point['name']}")
    return points, state, plain


def compare_runs(reference, candidate, left, right):
    points, original, source = left
    current, sdl, actual = right
    result = compare_measurements(original, sdl)
    result["excluded"] = "motion between checkpoints, timing, audio, RNG and original uninitialized bytes"
    if not points or [p["name"] for p in points] != [p["name"] for p in current]:
        raise AssertionError("unpaired checkpoints")
    result["checkpoints"] = len(points)
    result["frame_differences"] = []
    for a, b in zip(points, current):
        if a["rgb_sha256"] == b["rgb_sha256"]:
            continue
        file = a["name"] + ".bmp"
        diff = ImageChops.difference(logical_frame(reference / file)[0], logical_frame(candidate / file)[0])
        result["frame_differences"].append(dict(name=a["name"], bbox=diff.getbbox(),
            pixels=64000 - sum(count for count, rgb in diff.getcolors(64000) if rgb == (0, 0, 0))))
    # 仅此开局：937 字节地图来源、4 名队员、12 个活动单位、事件和 meta。
    # 保留整档差异，首次分配时的未写字节不能假定两端相同。
    if len(source) != 0x59cb or len(actual) != 0x59cb:
        raise AssertionError("unexpected archive size")
    result["save_differences"] = []
    result["save_regions"] = []
    for name, start, end, policy in (
            ("metadata", 0, 937, "equal"),
            ("short_metadata_tail", 937, 0x8a3, "sdl_ff"),
            ("roster", 0x8a3, 0x8a3 + 4*80, "fresh_records"),
            ("unused_roster", 0x8a3 + 4*80, 0x12a3, "sdl_zero"),
            ("units", 0x12a3, 0x12a3 + 12*80, "fresh_records"),
            ("unused_units", 0x12a3 + 12*80, 0x30a3, "sdl_ff"),
            ("events", 0x30a3, 0x30c3, "equal"),
            ("meta", 0x30c3, 0x30d5, "equal"),
            ("unwritten_meta", 0x30d5, 0x312b, "sdl_ff"),
            ("empty_slots", 0x312b, 0x59c7, "sdl_ff"),
            ("checksum", 0x59c7, 0x59cb, "verified_by_decode_save")):
        # 区间起点和双端明文可还原每个差异的偏移、原值、新值。仅保存在本机回执。
        region = dict(name=name, start=hex(start), end_exclusive=hex(end), policy=policy,
                      differences=0)
        if policy == "fresh_records":
            region["unwritten_sdl_zero"] = []
        for i in range(start, end):
            rule = policy
            if policy == "fresh_records":
                raw, offset = divmod(i-start, 80)
                omitted = ROSTER_UNWRITTEN if name == "roster" else (
                    DEPLOYED_UNWRITTEN if raw < 4 else TEMPLATE_UNWRITTEN)
                rule = "sdl_zero" if offset in omitted else "equal"
                if rule == "sdl_zero":
                    region["unwritten_sdl_zero"].append(hex(i))
            if source[i] != actual[i]:
                region["differences"] += 1
            if ((rule == "equal" and source[i] != actual[i]) or
                    (rule == "sdl_ff" and actual[i] != 255) or
                    (rule == "sdl_zero" and actual[i] != 0)):
                result["save_differences"].append([name, hex(i), source[i], actual[i]])
        if region["differences"]:
            region.update(original=source[start:end].hex(), sdl=actual[start:end].hex())
        result["save_regions"].append(region)
    result["all_save_byte_differences"] = sum(r["differences"] for r in result["save_regions"])
    result["ok"] = not result["frame_differences"] and not result["save_differences"]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--game", type=Path)
    parser.add_argument("--json", action="store_true", help="emit the recomputed comparison to stdout")
    args = parser.parse_args()
    if bool(args.candidate) != bool(args.game):
        parser.error("--candidate and --game must be supplied together")
    pages = build_pages(ORIGINAL, round_assets(ORIGINAL))
    expected = geometry(ORIGINAL)
    baseline = verify_run(args.reference, pages, expected, "original", None)
    if not args.json:
        print("DOSBox-X:", len(baseline[0]), "checkpoints,", len(pages), "dialogue waits")
    if not args.candidate:
        if args.json:
            print(json.dumps({"checkpoints": len(baseline[0]), "waits": len(pages), "state": baseline[1]}))
        return 0
    current = verify_run(args.candidate, pages, expected, "sdl", args.game)
    result = compare_runs(args.reference, args.candidate, baseline, current)
    if args.json:
        result.update(original_report_sha256=sha(args.reference / "report.json"),
                      candidate_report_sha256=sha(args.candidate / "report.json"))
        print(json.dumps(result, indent=2))
    else:
        print("SDL:", len(current[0]), "checkpoints,", len(result["frame_differences"]),
              "frame differences,", len(result["save_differences"]), "save violations,",
              result["all_save_byte_differences"], "different bytes in total")
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
