"""受控首战败北后，从同一次 WGC 连续采集复核 GAME OVER、片头和标题。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import tempfile

from PIL import ImageChops

from fd2_opening_window import capture_session
from fd2_opening_evidence import ORIGINAL, check_window_steps, logical_frame, read_capture, sha
from fd2_save_checks import decode_save, villager_fixture
from fd2_wait_evidence import range_tiles
from fd2_windows_job import owned_job_required
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import wait_title
from run_original_comparison import archive_entry, decode_image, hashes, title_templates, TOLERANCE
from run_original_end_turn import round_assets, RoundOracle, validate_initial
from run_original_load import focus_cycle_assets, focused_actor, require_source_unchanged
from run_original_result import derive_terminal, result_templates, selection_probe, selection_state
from verify_fd2_reinforcements import check_series

ROOT = Path(__file__).resolve().parents[3]


def screen(template, label):
    def match(frame):
        error = max(high for _, high in ImageChops.difference(template, frame).getextrema())
        if error <= TOLERANCE:
            return dict(kind=label, max_channel_delta=error)
    return match


def villagers(path, assets):
    source = decode_save(path)
    encrypted, plain, changes = villager_fixture(source, path.read_bytes())
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    shape = (ORIGINAL/"FDSHAP.DAT").read_bytes()
    if plain[:1171] != archive_entry(field, 4):
        raise ValueError("stage 1 metadata mismatch")
    terrain = dict(grid=archive_entry(field, 3), tiles=archive_entry(shape, 2), attrs=archive_entry(shape, 3))
    _, ranges = range_tiles(ORIGINAL, plain, terrain, assets, (19, 14))
    actor = dict(raw_actor=0, unit_id=0, world=[20, 14],
                 templates=[image.crop((0, 0, 24, 24)) for image in assets["leader_cursors"]])
    probe = dict(actor_position=(268, 28), position=(244, 28), ranges=ranges)
    manifest = dict(source_encrypted_sha256=sha(path), derived_encrypted_sha256=sha256(encrypted).hexdigest(),
                    changed_plain_bytes=changes, flags_target_raw_actors=list(range(5, 11)), hp_changed=False,
                    synthetic_terminal_state=True, whole_battle_played=False, outcome="villager-defeat")
    return encrypted, manifest, (244, 28), actor, probe


def fixture(entry=None):
    data = (ORIGINAL / "FDOTHER.DAT").read_bytes()
    assets = round_assets(ORIGINAL)
    if entry is None:
        shape = archive_entry((ORIGINAL / "FDFIELD.DAT").read_bytes(), 1)[0]
        base = ORIGINAL / "START.SAV"
        source, focus = validate_initial(base, shape)
        encrypted, plain, manifest = derive_terminal(source, base.read_bytes(), "defeat")
        actor = focus_cycle_assets(ORIGINAL, source, assets)["actors"][manifest["controller_actor"]]
        probe = selection_probe(ORIGINAL, plain, actor["raw_actor"], assets)
    else:
        encrypted, manifest, focus, actor, probe = villagers(entry, assets)
    defeat = result_templates(ORIGINAL, assets)["defeat"]
    titles = title_templates(ORIGINAL / "FDOTHER.DAT")[3]

    def image(index, palette):
        item = decode_image(archive_entry(data, index))
        colors = archive_entry(data, palette)[:768]
        if item.size != (320, 200) or len(colors) != 768 or max(colors) > 63:
            raise ValueError("unexpected intro image or palette")
        item.putpalette([v << 2 for v in colors])
        return item.convert("RGB")

    steps = [
        ("title", None, screen(titles[0], "title")),
        ("continue", "UP", screen(titles[2], "title")),
        ("restored", "ENTER", RoundOracle(assets, focus).closed_browse if entry else
         RoundOracle(assets, focus).initial_browse),
        ("focused", "Z", lambda frame: focused_actor(frame, assets, actor)),
        ("selected", "ENTER", lambda frame: selection_state(frame, assets, actor, probe)),
        ("defeat", "ESC", screen(defeat[0], "defeat")),
        ("game-over", None, screen(defeat[1], "game_over")),
        ("logo", None, screen(image(74, 76), "logo")),
        ("cutaway-450", None, screen(image(100, 99), "cutaway")),
        ("cutaway-10", None, screen(image(75, 76), "cutaway")),
        ("return-title", None, screen(titles[0], "title")),
    ]
    return encrypted, manifest, steps, titles[0]


def drive(args, work, entry=None):
    initial, manifest, steps, title = fixture(entry)
    report = dict(kind="original" if args.dosbox else "sdl", collected=False, fixture=manifest,
                  inputs=[], checkpoints=[], processes=[], measured_save_sha256=sha256(initial).hexdigest())
    before = hashes(ORIGINAL)
    stamp = (ORIGINAL / "START.SAV").stat().st_mtime_ns
    try:
        with capture_session(args, ORIGINAL.resolve(), work, report, initial) as (capture, save):
            saved = save.stat().st_mtime_ns
            wait_title(capture, title, timeout=90)
            # DOSBox-X 在画面静止时不一定再提交帧，尽量保留淡入终帧。
            with series(capture, report, interval_ms=16, max_ms=110000, frame_limit=3600,
                        prefix="defeat") as scope:
                for name, key, predicate in steps:
                    if key:
                        capture.key(key)
                    series_checkpoint(capture, scope, name, predicate, report["checkpoints"], timeout=45,
                                      uniform_pixels=True)
                    require_source_unchanged(save, initial, saved)
                    print(name, flush=True)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = before == hashes(ORIGINAL) and stamp == (ORIGINAL / "START.SAV").stat().st_mtime_ns
        if entry:
            report["original_unchanged"] &= sha(entry) == manifest["source_encrypted_sha256"]
        report["collected"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf8")


def verify(directory, kind, game, entry=None):
    directory = directory.resolve(strict=True)
    report, rows, exe = read_capture(directory, kind, game)
    initial, manifest, steps, _ = fixture(entry)
    if (not report["collected"] or not report["original_unchanged"] or report["kind"] != kind or
            report["exe_sha256"] != exe or report["fixture"] != manifest or
            report["pre_start_save"] != sha256(initial).hexdigest() or
            report["measured_save_sha256"] != report["pre_start_save"]):
        raise AssertionError("incomplete capture, changed fixture or executable")
    points = check_window_steps(report, rows, [(name, key) for name, key, _ in steps])
    frames = check_series(directory, "defeat", report, points[0]["pid"], rows[0]["delivery"]["hwnd"])
    last, images, times = -1, {}, {}
    for i, (name, _, predicate) in enumerate(steps):
        pt = points[i]
        row = pt["series_frame"]
        stored = frames[row["index"]]
        if (row["index"] <= last or pt["raw_sha256"] != stored["sha256"] or
                any(row[k] != stored[k] for k in ("sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns",
                                                  "arrival_tick_ms"))):
            raise AssertionError(f"invalid WGC receipt at {name}")
        frame, size = logical_frame(Path(stored["path"]))
        if (size != pt["raw_size"] or sha256(frame.tobytes()).hexdigest() != pt["rgb_sha256"] or
                not predicate(frame)):
            raise AssertionError(f"invalid resource or changed frame at {name}")
        last = row["index"]
        images[name] = frame
        times[name] = row["wgc_timestamp_100ns"]
    summary = dict(directory=str(directory), report_sha256=sha(directory / "report.json"),
                   exe_sha256=exe, series_frames=len(frames), checkpoints=len(points),
                   after_game_over_ms={name: round((t-times["game-over"])/10000, 3)
                                       for name, t in times.items() if t > times["game-over"]})
    return summary, images


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--reference", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--villagers", type=Path, help="取经核验的第 1 关活动档，只改槽 5–10 隐藏位")
    kind = parser.add_mutually_exclusive_group(required=True)
    kind.add_argument("--dosbox", type=Path)
    kind.add_argument("--game", type=Path)
    args = parser.parse_args()
    owned_job_required()
    if args.dosbox and not (args.bootstrap and args.output):
        parser.error("DOSBox-X recording needs --bootstrap and --output")
    if args.game and not args.reference:
        parser.error("SDL needs an original --reference")
    root = (ROOT / "build/test-artifacts/runs/fd2-defeat").resolve()
    work = args.output.resolve() if args.output else root
    entry = args.villagers.resolve(strict=True) if args.villagers else None
    for path in (ORIGINAL, args.reference, entry.parent if entry else None):
        if path and (work == path.resolve() or path.resolve() in work.parents):
            parser.error("output aliases a read-only source")
    if args.game:
        original, expected = verify(args.reference, "original", None, entry)
    work.mkdir(parents=True, exist_ok=not args.output)
    if not args.output:
        work = Path(tempfile.mkdtemp(prefix="defeat-", dir=root))
    print(work, flush=True)
    drive(args, work, entry)
    measured, images = verify(work, "sdl" if args.game else "original", args.game, entry)
    print(json.dumps(measured), flush=True)
    if args.game:
        from verify_fd2_reinforcements import compare_frames

        frames = compare_frames(expected, images)
        fixed = {"title", "continue", "defeat", "game-over", "logo", "cutaway-450", "cutaway-10", "return-title"}
        different = [item for item in frames["different"] if item["name"] in fixed]
        result = dict(original=original, sdl=measured, frames=frames, fixed_differences=different,
                      scope="controlled defeat, whole fixed frames and ordered resource checks, no timing or audio")
        (work / "comparison.json").write_text(json.dumps(result, indent=2), encoding="utf8")
        if different or frames["original_only"] or frames["sdl_only"]:
            raise AssertionError(f"changed fixed screens: {different}")


if __name__ == "__main__":
    main()
