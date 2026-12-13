"""FD2 片头按第一个闪电后的滚动位置单次跳过，在标题静止期间取音乐。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import time

from PIL import Image

from fd2_opening_window import ROOT, capture_session
from fd2_defeat_window import screen
from fd2_opening_evidence import ORIGINAL, sha
from fd2_settlement_audio import Excerpt, MAX_MS
from fd2_title_input_window import START_SAVE
from fd2_windows_job import owned_job_required
from analyze_fd2_intro_scroll import templates
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import save_checkpoint
from run_original_comparison import archive_entry, decode_image, hashes, title_templates
from run_original_load import require_source_unchanged


ROUTE = [("logo", None), ("flash", None), ("skip", None), ("red", "ESC"),
         ("title", None), ("still", None)]
RED = Image.new("RGB", (320, 200), (255, 0, 0)).tobytes()


def fixture():
    data = (ORIGINAL / "FDOTHER.DAT").read_bytes()
    logo = decode_image(archive_entry(data, 74))
    logo.putpalette([(v << 2) | (v >> 4) for v in archive_entry(data, 76)[:768]])
    initial = (ORIGINAL / "START.SAV").read_bytes()
    if sha256(initial).hexdigest() != START_SAVE or logo.size != (320, 200):
        raise ValueError("不同的标题存档或首图")
    return initial, logo.convert("RGB"), title_templates(ORIGINAL / "FDOTHER.DAT")[3][0], templates(data)


def checks(logo, title, lookup):
    def scroll(palette, low, high):
        def match(frame):
            y, pal = lookup.get(sha256(frame.tobytes()).digest(), (-1, -1))
            if pal == palette and low <= y <= high:
                return dict(kind="scroll", y=y, palette=pal)
        return match

    return dict(logo=screen(logo, "logo"), flash=scroll(102, 510, 520), skip=scroll(101, 496, 500),
                red=lambda f: dict(kind="fade") if f.tobytes() == RED else None,
                title=screen(title, "title"), still=screen(title, "title"))


def collect(args, work, report):
    initial, logo, title, lookup = fixture()
    gates = checks(logo, title, lookup)
    points = report["checkpoints"]
    with capture_session(args, ORIGINAL.resolve(), work, report, initial, audio_limit=MAX_MS) as (cap, save):
        stamp = save.stat().st_mtime_ns
        cap.startup_skip = False
        frame = cap.wait(logo, startup=True, timeout=25)
        save_checkpoint(cap, "logo", frame, gates["logo"](frame), points)
        with series(cap, report, interval_ms=16, max_ms=30000, frame_limit=1800, prefix="intro") as scope:
            for name, key in ROUTE[1:-1]:
                if key:
                    cap.key(key, pulse_ms=100)
                _, detail = series_checkpoint(cap, scope, name, gates[name], points, timeout=12,
                                              uniform_pixels=True)
                print(name, detail, flush=True)
        require_source_unchanged(save, initial, stamp)
        audio = Excerpt(cap, report, "title")
        try:
            audio.checkpoint("title")
            time.sleep(6)
            frame = cap.wait(title, timeout=4)
            save_checkpoint(cap, "still", frame, gates["still"](frame), points)
            audio.finish()
        except BaseException:
            audio.abort()
            raise
        require_source_unchanged(save, initial, stamp)
        report["measured_save_sha256"] = sha(save)


def drive(args):
    owned_job_required()
    work = args.output.resolve()
    base = (ROOT / "build/test-artifacts" / ("dosbox-reference/fd2" if args.dosbox else "runs")).resolve()
    original = ORIGINAL.resolve(strict=True)
    if base not in work.parents or original in work.parents or original == work:
        raise ValueError("须在对应的测试目录下采集")
    report = dict(kind="original" if args.dosbox else "sdl", source={"case": "intro-skip"},
                  collected=False, inputs=[], checkpoints=[], processes=[])
    before = hashes(original)
    stamps = {p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
    work.mkdir(parents=True)
    print(work, flush=True)
    try:
        collect(args, work, report)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = before == hashes(original) and stamps == {
            p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
        report["collected"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf8")
    if not report["collected"]:
        raise ValueError("原件已变")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--dosbox", type=Path)
    target.add_argument("--game", type=Path)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.dosbox and not args.bootstrap:
        parser.error("DOSBox-X requires --bootstrap")
    drive(args)


if __name__ == "__main__":
    main()
